/*
 * $Id: bouquets.cpp,v 1.101 2004/08/02 08:09:44 thegoodguy Exp $
 *
 * BouquetManager for zapit - d-box2 linux project
 *
 * (C) 2002 by Simplex    <simplex@berlios.de>,
 *             rasc       <rasc@berlios.de>,
 *             thegoodguy <thegoodguy@berlios.de>
 *
 * (C) 2009, 2011-2013 Stefan Seyfried
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */

#include <config.h>

#include <map>
#include <set>

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <dirent.h>

#include <fstream>
#include <iostream>

#include <global.h>
#include <neutrino.h>
#include <driver/pictureviewer/pictureviewer.h>
#include <system/helpers.h>
#include <system/set_threadname.h>

#include <OpenThreads/ScopedLock>

#include "bouquets.h"
#include "bouquetfreq.h"
#include "debug.h"
#include "getservices.h"
#include "settings.h"
#include "zapit.h"
#include <xmlinterface.h>
#include <eitd/xmlutil.h>
#include <coreapi/base/settingswrites.h>

#define M3U_START_MARKER	"#EXTM3U"
#define M3U_INFO_MARKER		"#EXTINF"

#define TVG_URL_MARKER		"tvg-url="
#define X_TVG_URL_MARKER	"x-tvg-url="
#define URL_TVG_MARKER		"url-tvg="
#define X_URL_TVG_MARKER	"x-url-tvg="
#define TVG_ID_MARKER		"tvg-id="
#define TVG_NAME_MARKER		"tvg-name="
#define TVG_LOGO_MARKER		"tvg-logo="
#define TVG_SCRIPT_MARKER	"tvg-script="
#define TVG_SHIFT_MARKER	"tvg-shift="

#define GROUP_PREFIX_MARKER	"group-prefix="
#define GROUP_NAME_MARKER	"group-title="

extern CBouquetManager *g_bouquetManager;
extern CPictureViewer *g_PicViewer;

#define GET_ATTR(node, name, fmt, arg)					\
        do {								\
                const char * ptr = xmlGetAttribute(node, name);		\
                if ((ptr == NULL) || (sscanf(ptr, fmt, &arg) <= 0))	\
                        arg = 0;					\
        }								\
        while (0)

static std::string normalizeWebchannelSource(const std::string &source)
{
	if (source.empty() || source[0] != '/')
		return source;

	char resolved[PATH_MAX];
	if (realpath(source.c_str(), resolved))
		return resolved;

	std::string normalized = source;
	while (normalized.length() > 1 && normalized[normalized.length() - 1] == '/')
		normalized.erase(normalized.length() - 1);
	return normalized;
}

/* Which variant of a list is this? Packaging installs two variants of
   the same list side by side and marks which is which - preferably by
   saying so in the file, as provider="providerA" on the root element.

   Falling back to the file name keeps lists working that state nothing:
   packaging also renames them (sport.xml -> sport-by-providerA.xml), and
   whatever follows the last "-by-" in the stem serves as the tag. That
   is a convention both sides must agree on, which is why the attribute
   exists; a file using some other naming scheme simply has no tag, and
   its bouquet keeps merging as before.

   Either way the tag is free-form, matched against no list of known
   names. Telling two providers apart is the common case, not a
   condition: a user's own sport-by-mine.xml is treated exactly the same
   and needs no registration. Remote sources never carry a tag. */
static std::string webchannelSourceTag(xmlNodePtr root, const std::string &source)
{
	if (source.empty() || source[0] != '/')
		return "";

	const char *declared = root ? xmlGetAttribute(root, "provider") : NULL;
	if (declared && *declared)
		return declared;

	std::string path = source;
	std::string base = getBaseName(path);
	std::string stem = getFileName(base);

	std::string::size_type pos = stem.rfind("-by-");
	if (pos == std::string::npos)
		return "";

	return stem.substr(pos + 4);
}

/* Which distinct source tags declare a bouquet of a given name? Only
   sources that the following load will really use may vote, so remote
   ones (which packaging never renames) and duplicates stay out. An
   untagged local file votes as the empty tag: it never gets a suffix
   itself, but it does make an otherwise unambiguous name ambiguous. */
static void collectWebchannelSourceTags(int mode, const std::list<std::string> &sources,
	std::map<std::string, std::set<std::string> > &tags_by_name)
{
	std::set<std::string> seen;
	for (std::list<std::string>::const_iterator it = sources.begin(); it != sources.end(); ++it)
	{
		std::string filename = (*it);
		if (filename.empty() || filename[0] != '/')
			continue;
		if (!seen.insert(normalizeWebchannelSource(filename)).second)
			continue;

		std::string extension = getFileExt(filename);
		if (strcasecmp("xml", extension.c_str()) != 0)
			continue;
		if (access(filename.c_str(), R_OK) || !file_size(filename.c_str()))
			continue;

		xmlDocPtr parser = parseXmlFile(filename.c_str());
		if (parser == NULL)
			continue;

		xmlNodePtr l0 = xmlDocGetRootElement(parser);
		/* a root without children yields no bouquet later on */
		if (l0 && xmlChildrenNode(l0))
		{
			const char *name = xmlGetAttribute(l0, "name");
			if (!name)
				name = (mode == MODE_WEBTV) ? "WebTV" : "WebRadio";
			tags_by_name[name].insert(webchannelSourceTag(l0, filename));
		}
		xmlFreeDoc(parser);
	}
}

/**** class CBouquet ********************************************************/
// -- servicetype 0 queries TV and Radio Channels
CZapitChannel* CZapitBouquet::getChannelByChannelID(const t_channel_id channel_id, const unsigned char serviceType)
{
	CZapitChannel* result = NULL;

	ZapitChannelList* channels = &tvChannels;

	switch (serviceType) {
		case ST_RESERVED: // ?
		case ST_DIGITAL_TELEVISION_SERVICE:
		case ST_NVOD_REFERENCE_SERVICE:
		case ST_NVOD_TIME_SHIFTED_SERVICE:
			channels = &tvChannels;
			break;

		case ST_DIGITAL_RADIO_SOUND_SERVICE:
			channels = &radioChannels;
			break;
	}

	unsigned int i;
	for (i = 0; (i < channels->size()) && ((*channels)[i]->getChannelID() != channel_id); i++)
	{};

	if (i<channels->size())
		result = (*channels)[i];

	if ((serviceType == ST_RESERVED) && (result == NULL)) {
		result = getChannelByChannelID(channel_id, ST_DIGITAL_RADIO_SOUND_SERVICE);
	}

	return result;
}

void CZapitBouquet::sortBouquet(void)
{
	CServiceManager::ChannelGuard guard;
	sort(tvChannels.begin(), tvChannels.end(), CmpChannelByChName());
	sort(radioChannels.begin(), radioChannels.end(), CmpChannelByChName());
}

void CZapitBouquet::sortBouquetByNumber(void)
{
	CServiceManager::ChannelGuard guard;
	sort(tvChannels.begin(), tvChannels.end(), CmpChannelByChNum());
	sort(radioChannels.begin(), radioChannels.end(), CmpChannelByChNum());
}

/* The channel manager's lock, because what this changes is the length of a list
   that threads other than this one walk. The whole set of these is named where
   they are declared. */
void CZapitBouquet::addService(CZapitChannel* newChannel)
{
	CServiceManager::ChannelGuard guard;
	addServiceLocked(newChannel);
}

void CZapitBouquet::addServiceLocked(CZapitChannel* newChannel)
{
	switch (newChannel->getServiceType())
	{
		case ST_DIGITAL_TELEVISION_SERVICE:
		case ST_NVOD_REFERENCE_SERVICE:
		case ST_NVOD_TIME_SHIFTED_SERVICE:
			tvChannels.push_back(newChannel);
			break;

		case ST_DIGITAL_RADIO_SOUND_SERVICE:
			radioChannels.push_back(newChannel);
			break;
	}
	if (bLocked)
		newChannel->bLockCount++;
}

void CZapitBouquet::removeService(CZapitChannel* oldChannel)
{
	CServiceManager::ChannelGuard guard;
	removeServiceLocked(oldChannel);
}

void CZapitBouquet::removeServiceLocked(CZapitChannel* oldChannel)
{
	if (oldChannel != NULL) {
		ZapitChannelList* channels = &tvChannels;
		switch (oldChannel->getServiceType()) {
			case ST_DIGITAL_TELEVISION_SERVICE:
			case ST_NVOD_REFERENCE_SERVICE:
			case ST_NVOD_TIME_SHIFTED_SERVICE:
				channels = &tvChannels;
				break;

			case ST_DIGITAL_RADIO_SOUND_SERVICE:
				channels = &radioChannels;
				break;
		}

		if (bLocked)
			oldChannel->bLockCount--;
		(*channels).erase(remove(channels->begin(), channels->end(), oldChannel), channels->end());
	}
}

void CZapitBouquet::moveService(const unsigned int oldPosition, const unsigned int newPosition, const unsigned char serviceType)
{
	CServiceManager::ChannelGuard guard;
	moveServiceLocked(oldPosition, newPosition, serviceType);
}

void CZapitBouquet::moveServiceLocked(const unsigned int oldPosition, const unsigned int newPosition, const unsigned char serviceType)
{
	ZapitChannelList* channels = &tvChannels;
	switch (serviceType) {
		case ST_DIGITAL_TELEVISION_SERVICE:
		case ST_NVOD_REFERENCE_SERVICE:
		case ST_NVOD_TIME_SHIFTED_SERVICE:
			channels = &tvChannels;
			break;

		case ST_DIGITAL_RADIO_SOUND_SERVICE:
			channels = &radioChannels;
			break;
	}
	if ((oldPosition < channels->size()) && (newPosition < channels->size())) {
		ZapitChannelList::iterator it = channels->begin();

		advance(it, oldPosition);
		CZapitChannel* tmp = *it;
		channels->erase(it);

		it = channels->begin();
		advance(it, newPosition);
		channels->insert(it, tmp);
	}
}

bool CZapitBouquet::getTvChannels(ZapitChannelList &list, int flags)
{
	list.clear();
	for (ZapitChannelList::iterator it = tvChannels.begin(); it != tvChannels.end(); ++it) {
		if ((*it)->flags & flags)
			list.push_back(*it);
	}
	return (!list.empty());
}

bool CZapitBouquet::getRadioChannels(ZapitChannelList &list, int flags)
{
	list.clear();
	for (ZapitChannelList::iterator it = radioChannels.begin(); it != radioChannels.end(); ++it) {
		if ((*it)->flags & flags)
			list.push_back(*it);
	}
	return (!list.empty());
}

bool CZapitBouquet::getChannels(ZapitChannelList &list, bool tv, int flags)
{
	list.clear();
	ZapitChannelList *current = tv ? &tvChannels : &radioChannels;
	for (ZapitChannelList::iterator it = current->begin(); it != current->end(); ++it) {
		if ((*it)->flags & flags)
			list.push_back(*it);
	}
	return (!list.empty());
}
#if 0
size_t CZapitBouquet::recModeRadioSize(const transponder_id_t transponder_id)
{
	size_t size = 0;

	for (size_t i = 0; i < radioChannels.size(); i++)
		if (transponder_id == radioChannels[i]->getTransponderId())
			size++;

	return size;
}

size_t CZapitBouquet::recModeTVSize(const transponder_id_t transponder_id)
{
	size_t size = 0;

	for (size_t i = 0; i < tvChannels.size(); i++)
		if (transponder_id == tvChannels[i]->getTransponderId())
			size++;

	return size;
}
#endif

CBouquetManager::~CBouquetManager()
{
	clearAll();
}

void CBouquetManager::writeBouquetHeader(FILE * bouq_fd, uint32_t i, const char * bouquetName)
{
//printf("[bouquets] writing bouquet header: %s\n", bouquetName);
	fprintf(bouq_fd, "\t<Bouquet name=\"%s\"", bouquetName);
	if (Bouquets[i]->BqID!=DEFAULT_BQ_ID) fprintf(bouq_fd, " bqID=\"%04x\"", Bouquets[i]->BqID); // optional_attribute > default=0
	if (Bouquets[i]->bHidden!=DEFAULT_BQ_HIDDEN) fprintf(bouq_fd, " hidden=\"%d\"", Bouquets[i]->bHidden ? 1 : 0);
	if (Bouquets[i]->bLocked!=DEFAULT_BQ_LOCKED) fprintf(bouq_fd, " locked=\"%d\"", Bouquets[i]->bLocked ? 1 : 0);
	if (Bouquets[i]->bScanEpg!=DEFAULT_BQ_SCANEPG) fprintf(bouq_fd, " epg=\"%d\"", Bouquets[i]->bScanEpg ? 1 : 0);
	if (Bouquets[i]->bUseCI) fprintf(bouq_fd, " ci=\"1\"");
	fprintf(bouq_fd, ">\n");
}

void CBouquetManager::writeBouquetFooter(FILE * bouq_fd)
{
	fprintf(bouq_fd, "\t</Bouquet>\n");
}

void CBouquetManager::writeChannels(FILE * bouq_fd, ZapitChannelList &list, bool bUser)
{
	for(zapit_list_it_t it = list.begin(); it != list.end(); it++)
		(*it)->dumpBouquetXml(bouq_fd, bUser);
}

void CBouquetManager::writeBouquetChannels(FILE * bouq_fd, uint32_t i, bool bUser)
{
	writeChannels(bouq_fd, Bouquets[i]->tvChannels, bUser);
	writeChannels(bouq_fd, Bouquets[i]->radioChannels, bUser);
}

void CBouquetManager::writeBouquet(FILE * bouq_fd, uint32_t i, bool /* bUser */)
{
	writeBouquetHeader(bouq_fd, i, convert_UTF8_To_UTF8_XML(Bouquets[i]->Name.c_str()).c_str());
	writeBouquetChannels(bouq_fd, i, Bouquets[i]->bUser);
	writeBouquetFooter(bouq_fd);
}

/**** class CBouquetManager *************************************************/
/* One save of the bouquet files at a time. The GUI saves them after a list was
   edited, a scan when it has read a network's channel numbers and when it is
   done, and the channel daemon whenever a client asks it to, and the writer
   gives every save of one file the same side file: a second save started while
   the first was still writing would truncate the first one's side file under
   it, and whichever renamed first would put a half written file in place.
   Nothing else is taken while this is held. */
static OpenThreads::Mutex bouquet_save_mutex;

/* The file is replaced in one step rather than written over, because what a
   half written one costs is not the failed save: it is the next start, which
   reads whatever is lying there and takes a truncated list for the whole list.
   Whether the file is now the one just written, synced to the storage, is
   what this answers. */
bool CBouquetManager::writeBouquetFile(const char * const filename, const bool userBouquets)
{
	// settings put back from an archive wait for the restart that reads them
	coreapi::SettingsWrite may;
	if (!may.allowed())
	{
		printf("CBouquetManager::writeBouquetFile: settings are being put back, %s left alone\n", filename);
		return false;
	}
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(bouquet_save_mutex);
	CAtomicFileWriter out(filename);

	FILE * bouq_fd = out.file();
	if (bouq_fd == NULL)
		return false;

	fprintf(bouq_fd, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<zapit api=\"4\">\n");
	for (unsigned int i = 0; i < Bouquets.size(); i++) {
		if (Bouquets[i] == remainChannels)
			continue;
		if (userBouquets) {
			if (Bouquets[i]->bUser) {
				writeBouquet(bouq_fd, i, true);
			}
		} else {
			DBG("save Bouquets: name %s user: %d\n", Bouquets[i]->Name.c_str(), Bouquets[i]->bUser);
			if(!Bouquets[i]->bUser && !Bouquets[i]->bWebtv && !Bouquets[i]->bWebradio) {
				writeBouquet(bouq_fd, i,false);
			}
		}
	}
	fprintf(bouq_fd, "</zapit>\n");

	return out.commit();
}

bool CBouquetManager::saveBouquets(void)
{
	printf("CBouquetManager::saveBouquets: %s\n", BOUQUETS_XML);
	return writeBouquetFile(BOUQUETS_XML, false);
}

bool CBouquetManager::saveUBouquets(void)
{
	printf("CBouquetManager::saveUBouquets: %s\n", UBOUQUETS_XML);
	return writeBouquetFile(UBOUQUETS_XML, true);
}

void CBouquetManager::saveBouquets(const CZapitClient::bouquetMode bouquetMode, const char * const providerName, t_satellite_position satellitePosition)
{
	if (bouquetMode == CZapitClient::BM_DELETEBOUQUETS) {
		INFO("removing existing bouquets");
		if (satellitePosition != INVALID_SAT_POSITION) {
			if (CFEManager::getInstance()->cableOnly())
				g_bouquetManager->clearAll(false);
			else
				g_bouquetManager->deletePosition(satellitePosition);
			/* Neither gives the counts of the bouquets it drops back, and a scan that ends
			   early never reaches the reload that would. A scan keeps the channel objects. */
			g_bouquetManager->recountLocks();
		}
	}
	if (bouquetMode == CZapitClient::BM_DONTTOUCHBOUQUETS)
		return;

	if (bouquetMode == CZapitClient::BM_CREATESATELLITEBOUQUET) {
		while (Bouquets.size() > 1) {
			BouquetList::iterator it = Bouquets.begin() + 1;
			Bouquets[0]->tvChannels.insert(Bouquets[0]->tvChannels.end(), (*it)->tvChannels.begin(), (*it)->tvChannels.end());
			Bouquets[0]->radioChannels.insert(Bouquets[0]->radioChannels.end(), (*it)->radioChannels.begin(), (*it)->radioChannels.end());
			delete (*it);
			Bouquets.erase(it);
		}
		if( !Bouquets.empty() )
			Bouquets[0]->Name = providerName;
	}

	if ((bouquetMode == CZapitClient::BM_UPDATEBOUQUETS) || (bouquetMode == CZapitClient::BM_DELETEBOUQUETS)) {
		while (!(Bouquets.empty())) {
			CZapitBouquet* bouquet;
			int dest = g_bouquetManager->existsBouquet(Bouquets[0]->Name.c_str(), true);
			DBG("save Bouquets: dest %d for name %s\n", dest, Bouquets[0]->Name.c_str());
			if(dest == -1) {
				bouquet = g_bouquetManager->addBouquet(Bouquets[0]->Name.c_str(), false);
				dest = g_bouquetManager->existsBouquet(Bouquets[0]->Name.c_str(), true);
			}
			else
				bouquet = g_bouquetManager->Bouquets[dest];

			/* list from scanned exist in file */
			for(unsigned int i = 0; i < Bouquets[0]->tvChannels.size(); i++) {
				if(!(g_bouquetManager->existsChannelInBouquet(dest, Bouquets[0]->tvChannels[i]->getChannelID()))) {
					bouquet->addService(Bouquets[0]->tvChannels[i]);
					//Bouquets[0]->tvChannels[i]->pname = (char *) bouquet->Name.c_str();
					DBG("save Bouquets: adding channel %s\n", Bouquets[0]->tvChannels[i]->getName().c_str());
				}
			}
			for(unsigned int i = 0; i < Bouquets[0]->radioChannels.size(); i++) {
				if(!(g_bouquetManager->existsChannelInBouquet(dest, Bouquets[0]->radioChannels[i]->getChannelID()))) {
					bouquet->addService(Bouquets[0]->radioChannels[i]);
					//Bouquets[0]->tvChannels[i]->pname = (char *) bouquet->Name.c_str();
					DBG("save Bouquets: adding channel %s\n", Bouquets[0]->radioChannels[i]->getName().c_str());
				}
			}

			bouquet->sortBouquet();
			delete Bouquets[0];
			Bouquets.erase(Bouquets.begin());
		}
	}
}

void CBouquetManager::sortBouquets(void)
{
	// Reorders the vector in place. Under the lock all the same, because a
	// walk of it beside a sort reads entries that have already moved.
	CServiceManager::ChannelGuard guard;
	sort(Bouquets.begin(), Bouquets.end(), CmpBouquetByChName());
}

void CBouquetManager::parseBouquetsXml(const char *fname, bool bUser)
{
	xmlDocPtr parser;

	parser = parseXmlFile(fname);
	if (parser == NULL)
		return;

	xmlNodePtr root = xmlDocGetRootElement(parser);
	xmlNodePtr search = xmlChildrenNode(root);
	xmlNodePtr channel_node;

	if (search) {
		t_original_network_id original_network_id;
		t_service_id service_id;
		t_transport_stream_id transport_stream_id;
		int16_t satellitePosition;
		freq_id_t freq = 0;

		INFO("reading bouquets from %s", fname);

		/* Copied once, before the holds below, with getString, which takes the
		   catalogue's own lock: this runs on the channel daemon's thread and
		   on a scan's, where getText's pointer can be freed by a language
		   being loaded. */
		const std::string fav_caption = g_Locale->getString(LOCALE_FAVORITES_BOUQUETNAME);

		while ((search = xmlGetNextOccurence(search, "Bouquet")) != NULL) {
			const char * name = xmlGetAttribute(search, "name");
			if(name == NULL)
				name = const_cast<char*>("Unknown");

			CZapitBouquet* newBouquet;
			{
				/* Put into the vector and given its caption and its flags in
				   one hold of the channel lock: threads other than this one
				   walk the vector under it and read the names and the flags
				   off each bouquet, and would otherwise find this one with the
				   name of its file and none of what the file says. Given back
				   before the channels below, whose add takes it itself. */
				CServiceManager::ChannelGuard guard;
				newBouquet = addBouquetLocked(name, bUser);
				// per default in contructor: newBouquet->BqID = 0; //set to default, override if bqID exists
				GET_ATTR(search, "bqID", SCANF_BOUQUET_ID_TYPE, newBouquet->BqID);
				const char* hidden = xmlGetAttribute(search, "hidden");
				const char* locked = xmlGetAttribute(search, "locked");
				const char* scanepg = xmlGetAttribute(search, "epg");
				const char* useci = xmlGetAttribute(search, "ci");
				newBouquet->bHidden = hidden ? (strcmp(hidden, "1") == 0) : false;
				newBouquet->bLocked = locked ? (strcmp(locked, "1") == 0) : false;
				newBouquet->bFav = (strcasecmp(name, DEFAULT_BQ_NAME_FAV) == 0);
				if (newBouquet->bFav)
					newBouquet->bName = fav_caption;
				else
					newBouquet->bName = name;
				newBouquet->bScanEpg = scanepg ? (strcmp(scanepg, "1") == 0) : false;
				newBouquet->bUseCI = useci ? (strcmp(useci, "1") == 0) : false;
			}
			channel_node = xmlChildrenNode(search);
			/* A file may name a channel twice in one bouquet. The bouquet takes
			   it once, from the first entry: a second one would show the channel
			   twice in the list and count it twice for the bouquet's lock,
			   while removing it takes away every entry and counts once. */
			std::set<t_channel_id> in_bouquet;
			while ((channel_node = xmlGetNextOccurence(channel_node, "S")) != NULL) {
				std::string name2;
				name = xmlGetAttribute(channel_node, "n");
				if (name)
					name2 = name;
				std::string uname;
				const char *uName = xmlGetAttribute(channel_node, "un");
				if (uName)
					uname = uName;
				const char *url = xmlGetAttribute(channel_node, "u");
				GET_ATTR(channel_node, "i", SCANF_SERVICE_ID_TYPE, service_id);
				GET_ATTR(channel_node, "on", SCANF_ORIGINAL_NETWORK_ID_TYPE, original_network_id);
				GET_ATTR(channel_node, "s", SCANF_SATELLITE_POSITION_TYPE, satellitePosition);
				GET_ATTR(channel_node, "t", SCANF_TRANSPORT_STREAM_ID_TYPE, transport_stream_id);
				/* Read wide: a frequency in kHz or Hz does not fit the 16
				   bits of the id. A box with cable tuners only takes every
				   entry as cable, since "s" may be wrong there. */
				unsigned int frequency = 0;
				GET_ATTR(channel_node, "frq", "%u", frequency);
				freq = bouquetfreq::id(frequency, SAT_POSITION_CABLE(satellitePosition)
						|| CFEManager::getInstance()->cableOnly());
				bool clock = xmlGetNumericAttribute(channel_node, "l", 10);

				CZapitChannel* chan;
				t_channel_id chid = create_channel_id64(service_id, original_network_id, transport_stream_id,
									satellitePosition, freq, url);
				/* FIXME to load old cable settings with new cable "positions" started from 0xF00 */
				if(!url && (bUser || CFEManager::getInstance()->cableOnly()))
					chan = CServiceManager::getInstance()->FindChannelFuzzy(chid, satellitePosition, freq);
				else
					chan = CServiceManager::getInstance()->FindChannel(chid);
				if (chan != NULL) {
					DBG("%04x %04x %04x %s\n", transport_stream_id, original_network_id, service_id, xmlGetAttribute(channel_node, "n"));
					/* The channel is in the map, and threads other than this
					   one read its lock flag, its user name and its EPG id off
					   it under the channel lock, so they are set under it, and
					   the channel goes into the bouquet in the same hold. */
					CServiceManager::ChannelGuard guard;
					if(bUser && !(uname.empty()))
						chan->setUserName(uname);
					if(!bUser)
						chan->pname = (char *) newBouquet->Name.c_str();
					chan->bLocked = clock;
					chan->bUseCI = newBouquet->bUseCI;
					//remapping epg_id
					t_channel_id new_epgid = reMapEpgID(chan->getChannelID());
					if(new_epgid)
						chan->setEPGid(new_epgid);
					std::string new_epgxml = reMapEpgXML(chan->getChannelID());
					if(!new_epgxml.empty()) {
						char buf[100];
						snprintf(buf, sizeof(buf), "%llx", chan->getChannelID() & 0xFFFFFFFFFFFFULL);
						chan->setEPGmap("#" + new_epgxml + "=" + buf);
					}
					if (in_bouquet.insert(chan->getChannelID()).second)
						newBouquet->addServiceLocked(chan);
					else
						INFO("Skipping second entry of %s in bouquet %s", chan->getName().c_str(), newBouquet->Name.c_str());
				} else if (bUser) {
					if (url) {
						chid = create_channel_id64(0, 0, 0, 0, 0, url);
						chan = new CZapitChannel(name2.c_str(), chid, url, NULL);
					}
					else
						chan = new CZapitChannel(name2, CREATE_CHANNEL_ID64, 1 /*service_type*/,
								satellitePosition, freq);

					/* Put into the map, given what is set on it and added to
					   the bouquet in one hold, as above, so that no reader of
					   the map finds it there without its not-found mark. */
					CServiceManager::ChannelGuard guard;
					CServiceManager::getInstance()->AddChannelLocked(chan);
					chan->flags = CZapitChannel::NOT_FOUND;
					chan->bLocked = clock;
					if(!(uname.empty()))
						chan->setUserName(uname);
					if (in_bouquet.insert(chan->getChannelID()).second)
						newBouquet->addServiceLocked(chan);
					CServiceManager::getInstance()->SetServicesChanged(false);
				}

				channel_node = xmlNextNode(channel_node);
				if(!bUser) {
					/* set satellite position for provider bouquets.
					   reset position to 0, if position not match - means mixed bouquet */
					if (newBouquet->satellitePosition == INVALID_SAT_POSITION)
						newBouquet->satellitePosition = satellitePosition;
					else if (newBouquet->satellitePosition != satellitePosition)
						newBouquet->satellitePosition = 0;
				}
			}
			if(!bUser)
				newBouquet->sortBouquet();
			search = xmlNextNode(search);
		}
		INFO("total: %d bouquets", (int)Bouquets.size());
	}
	xmlFreeDoc(parser);
}

void CBouquetManager::loadBouquets(bool keepProviders)
{
	TIMER_START();
	// From the emptying to the numbering at the end, the list is half built.
	Rebuild rebuild(this);
	if (keepProviders)
		clearAllButProviders();
	else
		clearAll();
	readEPGMapping();

	if (!keepProviders) {
		parseBouquetsXml(BOUQUETS_XML, false);
		sortBouquets();
	}

	CNeutrinoApp::getInstance()->g_settings_xmltv_xml_auto_clear();
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(webchannels_reason_mutex);
		webchannels_active_reason = webchannels_reload_reason;
		webchannels_reload_reason = "reinit";
	}
	webchannels_failed_downloads = 0;
	loadWebtv();
	loadWebradio();
	parseBouquetsXml(UBOUQUETS_XML, true);
	renumServices();
	/* The emptying at the start gave no count back while the channels stayed, so every
	   locked bouquet read in counted itself in a second time. */
	if (this == g_bouquetManager)
		recountLocks();
	CServiceManager::getInstance()->SetCIFilter();
	if(!EpgIDMapping.empty()){
		EpgIDMapping.clear();
	}
	if(!EpgXMLMapping.empty()){
		EpgXMLMapping.clear();
	}
	if (this == g_bouquetManager)
		relinkXMLTVChannels();
	LogoStart();
	TIMER_STOP("[zapit] bouquet loading took");
}

// web false leaves the channels of the web lists without a number
void CBouquetManager::renumChannels(ZapitChannelList &list, int & counter, char * pname, bool web)
{
	for(zapit_list_it_t it = list.begin(); it != list.end(); it++) {
		if(!(*it)->number && (web || !IS_WEBCHAN((*it)->getChannelID())))
			(*it)->number = counter++;

		if(!(*it)->pname && pname)
			(*it)->pname = pname;

		if ((*it)->pname)
			(*it)->has_bouquet = true;
	}
}

void CBouquetManager::makeRemainingChannelsBouquet(void)
{
	ZapitChannelList unusedChannels;
	/* Read before the hold below: a copy taken under the catalogue's own
	   lock, which is better not taken inside this one. */
	const std::string other_caption = g_Locale->getString(LOCALE_BOUQUETNAME_OTHER);

	/* One hold of the channel lock from emptying the bouquet of the remaining
	   channels to the last number handed out. Threads other than this one walk
	   the bouquets, their lists and the channel map under this lock, and a
	   reload or a bouquet added on another thread frees or moves them under it.
	   So this walk takes it as well, and takes it once: the numbers are zeroed
	   first and handed out again bouquet by bouquet, and that bouquet is
	   emptied and filled again, and a reader that took the lock anywhere in
	   between would find nought for every channel not reached yet and the
	   bouquet empty or half filled. Everything below takes the form that does
	   not take the lock again, the lock not being one a thread may take twice,
	   and nothing below reaches for any other lock. */
	CServiceManager::ChannelGuard guard;

	if (remainChannels) {
		/* A locked bouquet counts itself into the lock count of every channel
		   it holds, and the adds below count it in again, so it is taken back
		   here first, as deleting a bouquet does. */
		if (remainChannels->bLocked) {
			for (unsigned int n = 0; n < remainChannels->tvChannels.size(); n++)
				remainChannels->tvChannels[n]->bLockCount--;
			for (unsigned int n = 0; n < remainChannels->radioChannels.size(); n++)
				remainChannels->radioChannels[n]->bLockCount--;
		}
		remainChannels->tvChannels.clear();
		remainChannels->radioChannels.clear();
	}

	/* reset channel number and has_bouquet flag */
	CServiceManager::getInstance()->ResetChannelNumbersLocked();

	//int i = 1, j = 1;
	int i = CServiceManager::getInstance()->GetNextNumberLocked(false);
	int j = CServiceManager::getInstance()->GetNextNumberLocked(true);
	/* Numbers that are kept are saved with the services. The web lists are
	   not, so their channels come last and take none of the others. */
	const bool web_last = CServiceManager::getInstance()->KeepNumbers();
	/* FIXME temp debug */
	printf("############## CBouquetManager::makeRemainingChannelsBouquet: numbers start at: tv %d radio %d ############\n", i, j);
	for (std::vector<CZapitBouquet*>::const_iterator it = Bouquets.begin(); it != Bouquets.end(); ++it) {
		renumChannels((*it)->tvChannels, i, (*it)->bUser ? NULL : (char *) (*it)->Name.c_str(), !web_last);
		renumChannels((*it)->radioChannels, j, (*it)->bUser ? NULL : (char *) (*it)->Name.c_str(), !web_last);
	}

	if (CServiceManager::getInstance()->GetAllUnusedChannels(unusedChannels)) {
		sort(unusedChannels.begin(), unusedChannels.end(), CmpChannelByChName());

		// TODO: use locales
		if (remainChannels == NULL)
			remainChannels = addBouquetLocked(Bouquets.empty() ? DEFAULT_BQ_NAME_ALL : DEFAULT_BQ_NAME_OTHER, false); // UTF-8 encoded
		remainChannels->bOther = true;
		remainChannels->bName = other_caption;

		for (ZapitChannelList::const_iterator it = unusedChannels.begin(); it != unusedChannels.end(); ++it) {
			remainChannels->addServiceLocked(*it);
		}

		renumChannels(remainChannels->tvChannels, i, NULL, !web_last);
		renumChannels(remainChannels->radioChannels, j, NULL, !web_last);
	}

	if (web_last) {
		for (std::vector<CZapitBouquet*>::const_iterator it = Bouquets.begin(); it != Bouquets.end(); ++it) {
			renumChannels((*it)->tvChannels, i);
			renumChannels((*it)->radioChannels, j);
		}
	}
}

void CBouquetManager::renumServices()
{
#if 0
	if(remainChannels)
		deleteBouquet(remainChannels);

	remainChannels = NULL;
#endif
	// Empties the bouquet of the remaining channels and fills it again in
	// the same hold of the channel lock as the numbers.
	makeRemainingChannelsBouquet();
}

/* The vector changes below, and both forms of that move what is already in it:
   an insert shifts the tail and either may take a longer block and copy the lot
   into it. Threads other than this one walk the vector under the channel
   manager's lock, so it is taken here; the Locked form is for a caller that
   holds it already, and gives the bouquet its caption and flags in the same
   hold. */
CZapitBouquet* CBouquetManager::addBouquet(const std::string & name, bool ub, bool myfav, bool to_begin)
{
	CServiceManager::ChannelGuard guard;
	return addBouquetLocked(name, ub, myfav, to_begin);
}

CZapitBouquet* CBouquetManager::addBouquetLocked(const std::string & name, bool ub, bool myfav, bool to_begin)
{
	CZapitBouquet* newBouquet = new CZapitBouquet(myfav ? DEFAULT_BQ_NAME_FAV : name);
	newBouquet->bUser = ub;
	newBouquet->bFav = myfav;
	if (newBouquet->bFav)
		newBouquet->bName = g_Locale->getText(LOCALE_FAVORITES_BOUQUETNAME);
	else
		newBouquet->bName = name;
	newBouquet->satellitePosition = INVALID_SAT_POSITION;

//printf("CBouquetManager::addBouquet: %s, user %s\n", name.c_str(), ub ? "YES" : "NO");
	if(ub) {
		BouquetList::iterator it;
		if (to_begin) {
			it = Bouquets.begin();
		} else {
			for(it = Bouquets.begin(); it != Bouquets.end(); ++it)
				if(!(*it)->bUser)
					break;
		}
		Bouquets.insert(it, newBouquet);
	} else
		Bouquets.push_back(newBouquet);
	return newBouquet;
}

/* Both forms take the lock and neither calls the other, because the lock is not
   one a thread may take twice. What they share is the body below it. */
void CBouquetManager::deleteBouquet(const unsigned int id)
{
	CServiceManager::ChannelGuard guard;
	if (id < Bouquets.size() && Bouquets[id] != remainChannels)
		deleteBouquetLocked(Bouquets[id]);
}

void CBouquetManager::deleteBouquet(const CZapitBouquet* bouquet)
{
	CServiceManager::ChannelGuard guard;
	deleteBouquetLocked(bouquet);
}

void CBouquetManager::deleteBouquetLocked(const CZapitBouquet* bouquet)
{
	if (bouquet != NULL) {
		BouquetList::iterator it = find(Bouquets.begin(), Bouquets.end(), bouquet);

		if (it != Bouquets.end()) {
			if ((*it)->bLocked) {
				ZapitChannelList *channels = &(*it)->tvChannels;
				for(unsigned int i = 0; i < channels->size(); i++)
					((*channels)[i])->bLockCount--;

				channels = &(*it)->radioChannels;
				for(unsigned int i = 0; i < channels->size(); i++)
					((*channels)[i])->bLockCount--;
			}

			forgetNamesLocked(BouquetList(1, *it));
			Bouquets.erase(it);
			delete bouquet;
		}
	}
}

/* Both this and toggleBouquetLock take the channel lock and neither calls the
   other, the lock not being one a thread may take twice; what they share is
   the body below. The flag is read under the lock on other threads, and the
   count this moves on every channel of the bouquet is moved under it by
   addService and removeService as well. Walked beside them without it, a list
   can take a new block under the walk, and a count moved beside one of theirs
   can lose one of the two changes. */
void CBouquetManager::setBouquetLock(const unsigned int id, bool state)
{
	CServiceManager::ChannelGuard guard;
	if (id < Bouquets.size())
		setBouquetLockLocked(Bouquets[id], state);
}

/* The bouquet editor's toggle: the state is read and turned in one hold, with
   the position checked in it, so the turn starts from the state of the bouquet
   it turns. True when there was one to turn. */
bool CBouquetManager::toggleBouquetLock(const unsigned int id)
{
	CServiceManager::ChannelGuard guard;
	if (id >= Bouquets.size())
		return false;
	setBouquetLockLocked(Bouquets[id], !Bouquets[id]->bLocked);
	return true;
}

void CBouquetManager::setBouquetLockLocked(CZapitBouquet* bouquet, bool state)
{
	/* A call that leaves the state as it is changes nothing. The count below
	   is one per locked bouquet a channel sits in, so moving it for a bouquet
	   that was locked already counted it twice, and for one that was open
	   took the unsigned count below nought, which locks the channel until the
	   channels themselves are read in again. */
	if (bouquet->bLocked == state)
		return;
	bouquet->bLocked = state;
        int add = bouquet->bLocked * 2 - 1;

        ZapitChannelList *channels = &bouquet->tvChannels;
        for(unsigned int i = 0; i < channels->size(); i++)
                ((*channels)[i])->bLockCount += add;

        channels = &bouquet->radioChannels;
        for(unsigned int i = 0; i < channels->size(); i++)
                ((*channels)[i])->bLockCount += add;

}

#if 0
int str_compare_withoutspace(char const *s1, char const *s2)
{
	int cmp_result = 0;
	while(isspace(*s1)) ++s1;
	while(isspace(*s2)) ++s2;

	while(!cmp_result && *s1++ && *s2++){
		while(isspace(*s1)) ++s1;
		while(isspace(*s2)) ++s2;
		cmp_result = tolower(*s1) - tolower(*s2);
	}
	return cmp_result;
}
#endif

// -- Find Bouquet-Name, if BQ exists   (2002-04-02 rasc)
// -- Return: Bouqet-ID (found: 0..n)  or -1 (Bouquet does not exist)
int CBouquetManager::existsBouquet(char const * const name, bool ignore_user)
{
	for (unsigned int i = 0; i < Bouquets.size(); i++) {
		if ((!ignore_user || !Bouquets[i]->bUser) && (Bouquets[i]->Name == name))
		{
			return (int)i;
		}
#if 0
		else if (strcasecmp(Bouquets[i]->Name.c_str(), name)==0)
		{
			int lower1 = 0, lower2 =  0;
			int upper1 = 0 ,upper2 = 0;
			std::string str2 = name;
			size_t  pos=0;
			size_t pos2 = Bouquets[i]->Name.find("] ");
			if(pos != std::string::npos){
				pos += pos2;
			}

			while (Bouquets[i]->Name[pos]){
				if(islower(Bouquets[i]->Name[pos])){
					++lower1;
				}
				if(isupper(Bouquets[i]->Name[pos])){
					++upper1;
				}
				if(islower(str2[pos])){
					++lower2;
				}
				if(isupper(str2[pos])){
					++upper2;
				}
				pos++;
			}
			if ( ( upper2 && (lower1 < lower2)) || (lower2==0 && upper1==0 && upper2==lower1) ){
				Bouquets[i]->Name = str2;
			}
			return (int)i;
		}else if(!(str_compare_withoutspace(Bouquets[i]->Name.c_str(), name)) )
		{
			if(strlen(name) > Bouquets[i]->Name.length()){
				Bouquets[i]->Name = name;
			}
			return (int)i;
		}
#endif
	}
	return -1;
}

int CBouquetManager::existsUBouquet(char const * const name, bool myfav)
{
	unsigned int i;

	for (i = 0; i < Bouquets.size(); i++) {
		if(myfav) {
			if (Bouquets[i]->bFav)
				return (int)i;
		}
		else if (Bouquets[i]->bUser && (Bouquets[i]->Name == name))
			return (int)i;
		else if (Bouquets[i]->bUser && (Bouquets[i]->bName == name))
			return (int)i;
	}
	return -1;
}
// -- Check if channel exists in BQ   (2002-04-05 rasc)
// -- Return: True/false
bool CBouquetManager::existsChannelInBouquet( unsigned int bq_id, const t_channel_id channel_id)
{
	bool     status = false;
	CZapitChannel  *ch = NULL;

	// An id equal to the size is one past the last bouquet, so the comparison
	// has to be the strict one every other bounds check here uses.
	if (bq_id < Bouquets.size()) {
		// query TV-Channels  && Radio channels
		ch = Bouquets[bq_id]->getChannelByChannelID(channel_id, 0);
		if (ch)  status = true;
	}
	return status;
}

void CBouquetManager::moveBouquet(const unsigned int oldId, const unsigned int newId)
{
	CServiceManager::ChannelGuard guard;
	if ((oldId < Bouquets.size()) && (newId < Bouquets.size())) {
		BouquetList::iterator it = Bouquets.begin();

		advance(it, oldId);
		CZapitBouquet* tmp = *it;
		Bouquets.erase(it);

		it = Bouquets.begin();
		advance(it, newId);
		Bouquets.insert(it, tmp);
	}
}

void CBouquetManager::forgetChannelsLocked()
{
	for (unsigned int i = 0; i < Bouquets.size(); i++) {
		Bouquets[i]->tvChannels.clear();
		Bouquets[i]->radioChannels.clear();
	}
}

void CBouquetManager::clearAll(bool user)
{
	clearBouquets(user, true);
}

void CBouquetManager::clearAllButProviders()
{
	clearBouquets(true, false);
}

/* Of the bouquets that are not the user's, those of the web channels and the one
   of the remaining channels go in any case: each load makes them anew. */
void CBouquetManager::clearBouquets(bool user, bool providers)
{
	/* Outside the lock: this waits for the logo thread to finish what it is
	   downloading, and that thread reads the channel map. */
	LogoStop();
	LogoList.clear();

	/* This is the destruction a reader on another thread must never be inside
	   of: every bouquet the walk below frees is one such a reader may be
	   holding, and the vector is emptied under it. Threads that walk it hold
	   the channel manager's lock, so it is taken here for the whole of it. */
	CServiceManager::ChannelGuard guard;

	BouquetList tmplist, gone;
	for (unsigned int i =0; i < Bouquets.size(); i++) {
		const CZapitBouquet *bouquet = Bouquets[i];
		bool drop;
		if (bouquet->bUser)
			drop = user;
		else if (bouquet->bWebtv || bouquet->bWebradio || bouquet == remainChannels)
			drop = true;
		else
			drop = providers;
		if (drop)
			gone.push_back(Bouquets[i]);
		else
			tmplist.push_back(Bouquets[i]);
	}
	forgetNamesLocked(gone);
	for (unsigned int i = 0; i < gone.size(); i++)
		delete gone[i];

	Bouquets = tmplist;
	remainChannels = NULL;
}

void CBouquetManager::forgetNamesLocked(const BouquetList &bouquets)
{
	std::set<const char *> names;
	for (unsigned int i = 0; i < bouquets.size(); i++)
		names.insert(bouquets[i]->Name.c_str());
	if (!names.empty())
		CServiceManager::getInstance()->ForgetProvidersLocked(names);
}

void CBouquetManager::recountLocks()
{
	CServiceManager::ChannelGuard guard;
	CServiceManager::getInstance()->ResetLockCountsLocked();
	// Also the channels a bouquet holds beside the map, which the reset above does not reach.
	for (unsigned int i = 0; i < Bouquets.size(); i++) {
		ZapitChannelList *const lists[] = { &Bouquets[i]->tvChannels, &Bouquets[i]->radioChannels };
		for (unsigned int l = 0; l < 2; l++)
			for (unsigned int n = 0; n < lists[l]->size(); n++)
				(*lists[l])[n]->bLockCount = 0;
	}
	for (unsigned int i = 0; i < Bouquets.size(); i++) {
		if (!Bouquets[i]->bLocked)
			continue;
		ZapitChannelList *const lists[] = { &Bouquets[i]->tvChannels, &Bouquets[i]->radioChannels };
		for (unsigned int l = 0; l < 2; l++)
			for (unsigned int n = 0; n < lists[l]->size(); n++)
				(*lists[l])[n]->bLockCount++;
	}
}

void CBouquetManager::deletePosition(t_satellite_position satellitePosition)
{
	// Frees bouquets and writes the vector again, which is what clearAll does
	// and is held against readers for the same reason.
	CServiceManager::ChannelGuard guard;
	BouquetList tmplist, gone;
	for (unsigned int i =0; i < Bouquets.size(); i++) {
		if (satellitePosition == Bouquets[i]->satellitePosition) {
			printf("CBouquetManager::deletePosition: delete [%s]\n", Bouquets[i]->Name.c_str());
			gone.push_back(Bouquets[i]);
		} else
			tmplist.push_back(Bouquets[i]);
	}
	// The channel on screen outlives its satellite, and may show one of them.
	forgetNamesLocked(gone);
	for (unsigned int i = 0; i < gone.size(); i++)
		delete gone[i];
	Bouquets = tmplist;
}

/* One hold of the channel lock from the question to the new bouquet: a
   reinit of the channels from another client asks no edit gate and frees
   the bouquets under this lock. */
bool CBouquetManager::addFavoritesIfMissing()
{
	CServiceManager::ChannelGuard guard;
	if (existsUBouquet(DEFAULT_BQ_NAME_FAV, true) != -1)
		return false;
	addBouquetLocked(DEFAULT_BQ_NAME_FAV, true, true);
	return true;
}

/* The web channel bouquet of that name, a provider bouquet that carries it or
   one made new, marked as web TV or web radio in the same hold of the channel
   lock that finds or adds it. Threads other than this one walk the bouquets
   and read the marks off each one under that lock; a mark set after the hold
   would leave a new bouquet in the vector for a moment as one the box writes
   to its files and lets be changed. */
CZapitBouquet* CBouquetManager::addBouquetIfNotExist(const std::string &name, bool webtv)
{
	CServiceManager::ChannelGuard guard;
	CZapitBouquet* bouquet = NULL;

	int bouquetId = existsBouquet(name.c_str(), true);
	if (bouquetId == -1)
		bouquet = addBouquetLocked(name, false);
	else
		bouquet = Bouquets[bouquetId];

	if (webtv)
		bouquet->bWebtv = true;
	else
		bouquet->bWebradio = true;
	return bouquet;
}

void CBouquetManager::loadWebtv()
{
	loadWebchannels(MODE_WEBTV);
}

void CBouquetManager::loadWebradio()
{
	loadWebchannels(MODE_WEBRADIO);
}

void CBouquetManager::setWebchannelsReloadReason(const std::string &reason)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(webchannels_reason_mutex);
	webchannels_reload_reason = reason;
}

/*
 * Normalize a directory path for exact comparison: resolve symlinks
 * when possible, otherwise just strip trailing slashes.
 */
static std::string webchannelDirKey(const std::string &dir)
{
	char resolved[PATH_MAX];
	if (realpath(dir.c_str(), resolved))
		return resolved;

	std::string normalized = dir;
	while (normalized.length() > 1 && normalized[normalized.length() - 1] == '/')
		normalized.erase(normalized.length() - 1);
	return normalized;
}

// the file types loadWebchannels() reads
int webchannelAutoFileFilter(const struct dirent *entry)
{
	std::string filename = entry->d_name;
	const std::string extension = getFileExt(filename);

	return strcasecmp("xml", extension.c_str()) == 0
		|| strcasecmp("m3u", extension.c_str()) == 0
		|| strcasecmp("m3u8", extension.c_str()) == 0
		|| strcasecmp("tv", extension.c_str()) == 0;
}

/*
 * Build the effective source list for one reload pass: every source of
 * the configured list, wherever it lies, plus a fresh scan of the auto
 * directories while autoloading is on. The configured list holds only
 * what the user entered; a file found by the scan whose name is already
 * listed is loaded once. Works on a zapit-local list only; the GUI-owned
 * g_settings source lists are never written here.
 */
static void buildWebchannelSources(int mode, std::list<std::string> &sources)
{
	const char *dirs[2];
	bool auto_enabled;
	std::list<std::string> *cfg;

	if (mode == MODE_WEBTV)
	{
		dirs[0] = WEBTVDIR_VAR;
		dirs[1] = WEBTVDIR;
		auto_enabled = g_settings.webtv_xml_auto;
		cfg = CZapit::getInstance()->GetWebTVXML();
	}
	else
	{
		dirs[0] = WEBRADIODIR_VAR;
		dirs[1] = WEBRADIODIR;
		auto_enabled = g_settings.webradio_xml_auto;
		cfg = CZapit::getInstance()->GetWebRadioXML();
	}

	std::string dir_keys[2] = { webchannelDirKey(dirs[0]), webchannelDirKey(dirs[1]) };

	if (cfg)
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lists(CZapit::webListsMutex());
		sources.insert(sources.end(), cfg->begin(), cfg->end());
	}

	if (!auto_enabled)
		return;

	struct dirent **filelist;
	char webchannel_file[1024] = {0};
	std::set<std::string> scanned_dirs;
	for (int i = 0; i < 2; i++)
	{
		/* static and var dir may collapse to the same directory */
		if (!scanned_dirs.insert(dir_keys[i]).second)
			continue;

		int file_count = scandir(dirs[i], &filelist, webchannelAutoFileFilter, alphasort);
		if (file_count < 0)
			continue;

		for (int count = 0; count < file_count; count++)
		{
			snprintf(webchannel_file, sizeof(webchannel_file), "%s/%s", dirs[i], filelist[count]->d_name);
			if (file_size(webchannel_file))
			{
				/* same basename means same list, may be shipped in both
				   auto dirs or listed by the user as well */
				bool found = false;
				for (std::list<std::string>::iterator it = sources.begin(); it != sources.end(); ++it)
				{
					std::string base = *it;
					std::string::size_type pos = base.find_last_of('/');
					if (pos != std::string::npos)
						base = base.substr(pos + 1);
					found |= (base == filelist[count]->d_name);
				}
				if (!found)
					sources.push_back(webchannel_file);
			}
			free(filelist[count]);
		}
		free(filelist);
	}
}

/* A guide that a channel list names. A file of the box is taken from a list
   that lies on the box itself only: one fetched from somewhere else must not
   make the box read its own files. */
static void addListedGuide(const std::string &list, const std::string &guide)
{
	if (guide.compare(0, 1, "/") == 0 && list.compare(0, 1, "/") != 0)
	{
		INFO("[webchannels] guide %s refused, %s is no list of the box", guide.c_str(), list.c_str());
		return;
	}
	CNeutrinoApp::getInstance()->g_settings_xmltv_xml_auto_pushback(guide);
}

void CBouquetManager::loadWebchannels(int mode)
{
	const char *tag = (mode == MODE_WEBTV) ? "webtv" : "webradio";
	std::list<std::string> webchannels_sources;
	buildWebchannelSources(mode, webchannels_sources);

	std::map<std::string, std::set<std::string> > tags_by_name;
	collectWebchannelSourceTags(mode, webchannels_sources, tags_by_name);

	int sources_total = 0, sources_loaded = 0, sources_failed = 0, sources_skipped = 0;
	int sources_failed_download = 0;
	int channels_total = 0;
	INFO("[webchannels] reload start reason=%s mode=%s sources=%d", webchannels_active_reason.c_str(), tag, (int)webchannels_sources.size());

	std::set<std::string> loaded_sources;
	for (std::list<std::string>::iterator it = webchannels_sources.begin(); it != webchannels_sources.end(); ++it)
	{
		std::string filename = (*it);
		sources_total++;
		std::string source_key = normalizeWebchannelSource(filename);
		if (!loaded_sources.insert(source_key).second)
		{
			sources_skipped++;
			INFO("Skipping duplicate %s source %s", tag, filename.c_str());
			continue;
		}

		// a list of the box by its file name, any other by its address
		std::string extension = filename.compare(0, 1, "/") == 0 ? getFileExt(filename) : getUrlExt(filename);
		std::string tmp_name = randomFile(extension, LOGODIR_TMP);
		bool remove_tmp = false;
		bool ok = true;
		const char *fail_reason = "";
		int source_channels = 0;

		if (filename.compare(0, 1, "/") == 0)
			tmp_name = filename;
		else
		{
			if (::downloadUrl(filename, tmp_name))
				remove_tmp = true;
			else
			{
				ok = false;
				fail_reason = "download";
				sources_failed_download++;
			}
		}

		if (ok && access(tmp_name.c_str(), R_OK))
		{
			ok = false;
			fail_reason = "unreadable";
		}
		if (ok && !file_size(tmp_name.c_str()))
		{
			ok = false;
			fail_reason = "empty";
		}

		if (ok)
		{
			INFO("Loading %s from %s ...", tag, filename.c_str());

			// check for extension
			bool xml = false;
			bool m3u = false;
			bool e2tv = false;

			if (strcasecmp("xml", extension.c_str()) == 0)
				xml = true;
			if ((strcasecmp("m3u", extension.c_str()) == 0) || (strcasecmp("m3u8", extension.c_str()) == 0))
				m3u = true;
			if (strcasecmp("tv", extension.c_str()) == 0)
				e2tv = true;

			if (!xml && !m3u && !e2tv)
			{
				ok = false;
				fail_reason = "unknown-extension";
			}

			if (xml)
			{
				xmlDocPtr parser = parseXmlFile(tmp_name.c_str());
				if (parser == NULL)
				{
					ok = false;
					fail_reason = "xml-parse";
					goto webchannel_done;
				}

				xmlNodePtr l0 = xmlDocGetRootElement(parser);
				xmlNodePtr l1 = xmlChildrenNode(l0);
				if (l1)
				{
					CZapitBouquet* pbouquet = NULL;
					const char *prov = xmlGetAttribute(l0, "name");
					if (!prov)
						prov = (mode == MODE_WEBTV) ? "WebTV" : "WebRadio";

					/* Bouquets are merged by name, so two sources of the
					   same list end up indistinguishable. Name them apart,
					   but only where they really collide - a name only one
					   source declares stays as its author wrote it. */
					std::string bouquet_name = prov;
					std::string source_tag = webchannelSourceTag(l0, filename);
					if (!source_tag.empty())
					{
						std::map<std::string, std::set<std::string> >::const_iterator tit =
							tags_by_name.find(bouquet_name);
						if (tit != tags_by_name.end() && tit->second.size() > 1)
						{
							bouquet_name += " (" + source_tag + ")";
							INFO("[webchannels] %s: bouquet \"%s\" from %s", tag, bouquet_name.c_str(), filename.c_str());
						}
					}

					pbouquet = addBouquetIfNotExist(bouquet_name, mode == MODE_WEBTV);

					while ((xmlGetNextOccurence(l1, (mode == MODE_WEBTV) ? "webtv" : "webradio")))
					{
						const char *title = xmlGetAttribute(l1, "title");
						const char *url = xmlGetAttribute(l1, "url");
						const char *desc = xmlGetAttribute(l1, "description");
						const char *genre = xmlGetAttribute(l1, "genre");
						const char *epgid = xmlGetAttribute(l1, "epgid");
						const char *xmltv = xmlGetAttribute(l1, "xmltv");
						const char *epgmap = xmlGetAttribute(l1, "epgmap");
						const char *alogo = xmlGetAttribute(l1, "logo");
						const char *script = xmlGetAttribute(l1, "script");
						if(alogo && !strlen(alogo))
						{
							alogo = NULL;//skip 0 len logo
						}
						t_channel_id epg_id = 0;
						if (epgid)
						{
							if (strcmp(epgid, "auto") == 0 && title)
							{
								CZapitChannel * channel = CServiceManager::getInstance()->FindChannelByPattern(title);
								if (channel && !IS_WEBCHAN(channel->getChannelID()))
								{
									epg_id = channel->getChannelID();
									INFO("* auto epg_id found for %s: " PRINTF_CHANNEL_ID_TYPE, title, epg_id);
								}
							}
							else
								epg_id = strtoull(epgid, NULL, 16);
						}

						CZapitBouquet* gbouquet = pbouquet;
						if (genre)
						{
							std::string bname = bouquet_name + " " + genre;
							gbouquet = addBouquetIfNotExist(bname, mode == MODE_WEBTV);
						}
						if (title && url)
						{
							t_channel_id chid = create_channel_id64(0, 0, 0, 0, 0, url);
							if (epg_id == 0) epg_id = chid;
							CZapitChannel * channel = new CZapitChannel(title, chid, url, desc, epg_id, script, mode);
							CServiceManager::getInstance()->AddChannel(channel);
							source_channels++;
							//remapping epg_id
							t_channel_id new_epgid = reMapEpgID(chid);
							if(new_epgid)
								channel->setEPGid(new_epgid);
							if (xmltv)
							{
								addListedGuide(filename, xmltv);
							}
							char buf[100];
							snprintf(buf, sizeof(buf), "%llx", chid & 0xFFFFFFFFFFFFULL);
							std::string new_epgxml = reMapEpgXML(chid);
							if(!new_epgxml.empty()) {
								channel->setEPGmap("#" + new_epgxml + "=" + buf);
							}
							// local epgmap overrides global epgmap
							if (epgmap)
							{
								std::string new_epgmap(epgmap);
								if(!new_epgmap.empty())
									channel->setEPGmap("#" + new_epgmap + "=" + buf);
							}
							std::string helper = "alternate_logos";
							if (alogo && !g_PicViewer->GetLogoName(chid, std::string(title), helper))
							{
								{
									/* Under the channel lock, which the logo lookup reads it
									   with: the channel is in the map already. */
									CServiceManager::ChannelGuard guard;
									channel->setAlternateLogo(std::string(alogo));
								}
								LogoList.push_back(chid);
							}

							{
								/* The mark under the channel lock, which listings
								   of the channel map read it under, and the add in
								   the same hold. */
								CServiceManager::ChannelGuard guard;
								channel->flags = CZapitChannel::UPDATED;
								if (gbouquet)
									gbouquet->addServiceLocked(channel);
							}
						}

						l1 = xmlNextNode(l1);
					}
				}
				xmlFreeDoc(parser);
			}
			else if (m3u)
			{
				std::ifstream infile;
				char cLine[1024];
				std::string epg_url = "";
				std::string title = "";
				std::string prefix = "";
				std::string group = "";
				std::string desc = "";
				std::string epgid = "";
				std::string alogo = "";
				std::string script = "";
				CZapitBouquet* pbouquet = NULL;

				infile.open(tmp_name.c_str(), std::ifstream::in);

				while (infile.good())
				{
					infile.getline(cLine, sizeof(cLine));
					// remove CR
					size_t len = strlen(cLine);
					if (len > 0 && cLine[len - 1] == '\r')
						cLine[len - 1] = 0;
					std::string strLine = cLine;

					if (strLine.empty())
						continue;

					if (strLine.find(M3U_START_MARKER) != std::string::npos)
					{
						epg_url = "";
						epg_url = ReadMarkerValue(strLine, TVG_URL_MARKER);
						if (epg_url.empty())
							epg_url = ReadMarkerValue(strLine, X_TVG_URL_MARKER);
						if (epg_url.empty())
							epg_url = ReadMarkerValue(strLine, URL_TVG_MARKER);
						if (epg_url.empty())
							epg_url = ReadMarkerValue(strLine, X_URL_TVG_MARKER);
						//printf("tvg-url: %s\n", epg_url.c_str());
						if (!epg_url.empty())
						{
							if (epg_url.find_first_of(',') != std::string::npos)
							{
								std::vector<std::string> epg_list = ::split(epg_url, ',');
								for (std::vector<std::string>::iterator it_epg = epg_list.begin(); it_epg != epg_list.end(); it_epg++)
									addListedGuide(filename, *it_epg);
							}
							else
								addListedGuide(filename, epg_url);
						}
					}
					if (strLine.find(M3U_INFO_MARKER) != std::string::npos)
					{
						int fPos = strLine.find_last_of('"') != std::string::npos ? strLine.find_last_of('"') : 0;
						int iColon = (int)strLine.find_first_of(':');
						int iComma = (int)strLine.find_first_of(',',fPos);
						title = "";
						prefix = "";
						group = "";
						desc = "";
						epgid = "";
						alogo = "";
						script = "";

						if (iColon >= 0 && iComma >= 0 && iComma > iColon)
						{
							iComma++;
							iColon++;
							title = strLine.substr(iComma);
							std::string strInfoLine = strLine.substr(iColon, --iComma - iColon);
							prefix = ReadMarkerValue(strInfoLine, GROUP_PREFIX_MARKER);
							group = ReadMarkerValue(strInfoLine, GROUP_NAME_MARKER);
							desc = ReadMarkerValue(strInfoLine, TVG_NAME_MARKER);
							epgid = ReadMarkerValue(strInfoLine, TVG_ID_MARKER);
							alogo = ReadMarkerValue(strInfoLine, TVG_LOGO_MARKER);
							script = ReadMarkerValue(strInfoLine, TVG_SCRIPT_MARKER);
						}

						pbouquet = addBouquetIfNotExist((mode == MODE_WEBTV) ? "WebTV" : "WebRadio", mode == MODE_WEBTV);

					}
					else if (strLine[0] != '#')
					{
						char *url = NULL;
						if ((url = strstr(cLine, "http://")) || (url = strstr(cLine, "https://")) || (url = strstr(cLine, "rtmp://")) || (url = strstr(cLine, "rtsp://")) || (url = strstr(cLine, "rtp://")) || (url = strstr(cLine, "mmsh://")) )
						{
							if (url != NULL)
							{
								if (desc.empty())
									desc = "m3u stream";

								CZapitBouquet* gbouquet = pbouquet;
								if (!group.empty())
								{
									std::string bname = prefix;
									if (bname.compare("") == 0)
									{
										bname = (mode == MODE_WEBTV) ? "WebTV" : "WebRadio";
										bname += ": " + group;
									}
									else if (bname.compare("none") == 0)
										bname = group;
									else
										bname += " " + group;
									gbouquet = addBouquetIfNotExist(bname, mode == MODE_WEBTV);
								}

								t_channel_id chid = create_channel_id64(0, 0, 0, 0, 0, url);
								CZapitChannel * channel = new CZapitChannel(title.c_str(), chid, url, desc.c_str(), chid, script.c_str(), mode);
								CServiceManager::getInstance()->AddChannel(channel);
								source_channels++;
								if (!epgid.empty()) {
									char buf[100];
									snprintf(buf, sizeof(buf), "%llx", chid & 0xFFFFFFFFFFFFULL);
									// keep the tvg-id for later epg injection
									channel->setEPGmap("#" + epgid + "=" + buf);
								}
								//remapping epg_id
								t_channel_id new_epgid = reMapEpgID(chid);
								if(new_epgid)
									channel->setEPGid(new_epgid);
								std::string new_epgxml = reMapEpgXML(chid);
								if(!new_epgxml.empty()) {
									char buf[100];
									snprintf(buf, sizeof(buf), "%llx", chid & 0xFFFFFFFFFFFFULL);
									channel->setEPGmap("#" + new_epgxml + "=" + buf);
								}
								std::string helper = "alternate_logos";
								if (!alogo.empty() && !g_PicViewer->GetLogoName(chid, title, helper))
								{
									{
										/* Under the channel lock, which the logo lookup reads it
										   with: the channel is in the map already. */
										CServiceManager::ChannelGuard guard;
										channel->setAlternateLogo(alogo);
									}
									LogoList.push_back(chid);
								}
								{
									/* The mark under the channel lock, which listings
									   of the channel map read it under, and the add in
									   the same hold. */
									CServiceManager::ChannelGuard guard;
									channel->flags = CZapitChannel::UPDATED;
									if (gbouquet)
										gbouquet->addServiceLocked(channel);
								}
							}
						}
					}
				}
				infile.close();
			}
			else if (e2tv)
			{
				FILE * f = fopen(tmp_name.c_str(), "r");

				std::string title;
				std::string URL;
				std::string url;
				std::string desc;
				std::string group;
				t_channel_id epg_id = 0;
				CZapitBouquet* pbouquet = NULL;

				if(f != NULL)
				{
					while(true)
					{
						char line[1024];
						if (!fgets(line, 1024, f))
							break;

						size_t len = strlen(line);
						if (len < 2)
							// Lines with less than one char aren't meaningful
							continue;

						// strip newline
						line[--len] = 0;

						// strip carriage return (when found)
						if (line[len - 1] == '\r')
							line[len - 1 ] = 0;

						if (strncmp(line, "#NAME", 5) == 0)
						{
							group = line + 6;
						}
						else if (strncmp(line, "#SERVICE", 8) == 0)
						{
							char *url2 = NULL;
							u_int service;
							u_int i1,i2,i3,i4,satpos;
							sscanf (line,"#SERVICE %X:0:%X:%X:%X:%X:%X:0:0:0:%m[^\n]s",&service,&i1,&i2,&i3,&i4,&satpos,&url2);
							if (url2 == NULL)
							{
								url.clear();
								continue;
							}
							url = url2;
							free(url2);
							t_channel_id tmpchid = (((t_channel_id)i3) << 32) | (((t_channel_id)i4) << 16) | (t_channel_id)i2;
							CZapitChannel * tmp_channel = CServiceManager::getInstance()->FindChannel48(tmpchid);
							if (tmp_channel)
							{
								epg_id = tmp_channel->getChannelID();
								//printf("e2 chan: %s\n",tmp_channel->getName().c_str());
							}
						}
						else if (strncmp(line, "#DESCRIPTION", 12) == 0)
						{
							int offs = line[12] == ':' ? 14 : 13;

							title = line + offs;

							desc = "e2 stream";

							pbouquet = addBouquetIfNotExist((mode == MODE_WEBTV) ? "WebTV" : "WebRadio", mode == MODE_WEBTV);

							CZapitBouquet* gbouquet = pbouquet;
							if (!group.empty())
							{
								std::string bname = (mode == MODE_WEBTV) ? "WebTV" : "WebRadio";
								bname += ": " + group;
								gbouquet = addBouquetIfNotExist(bname, mode == MODE_WEBTV);
							}

							if (!url.empty())
							{
								t_channel_id chid = create_channel_id64(0, 0, 0, 0, 0, ::decodeUrl(url).c_str());
								CZapitChannel * channel = new CZapitChannel(title.c_str(), chid, ::decodeUrl(url).c_str(), desc.c_str(), epg_id ? epg_id : chid, NULL, mode);
								CServiceManager::getInstance()->AddChannel(channel);
								source_channels++;
								//remapping epg_id
								t_channel_id new_epgid = reMapEpgID(chid);
								if(new_epgid)
									channel->setEPGid(new_epgid);
								std::string new_epgxml = reMapEpgXML(chid);
								if(!new_epgxml.empty()) {
									char buf[100];
									snprintf(buf, sizeof(buf), "%llx", chid & 0xFFFFFFFFFFFFULL);
									channel->setEPGmap("#" + new_epgxml + "=" + buf);
								}
								{
									/* The mark under the channel lock, which listings
									   of the channel map read it under, and the add in
									   the same hold. */
									CServiceManager::ChannelGuard guard;
									channel->flags = CZapitChannel::UPDATED;
									if (gbouquet)
										gbouquet->addServiceLocked(channel);
								}
							}

						}
					}
					fclose(f);
				}
			}
		}

webchannel_done:
		channels_total += source_channels;
		if (ok)
		{
			sources_loaded++;
			INFO("[webchannels] loaded source=%s channels=%d", filename.c_str(), source_channels);
		}
		else
		{
			sources_failed++;
			INFO("[webchannels] source fail reason=%s %s", fail_reason, filename.c_str());
		}
		if (remove_tmp)
			remove(tmp_name.c_str());
	}

	webchannels_failed_downloads += sources_failed_download;
	INFO("[webchannels] reload done reason=%s mode=%s sources=%d loaded=%d failed=%d skipped=%d channels=%d",
	     webchannels_active_reason.c_str(), tag, sources_total, sources_loaded, sources_failed, sources_skipped, channels_total);
}

bool CBouquetManager::LogoStart()
{
	if (logo_running)
		return false;
	if (LogoList.size() == 0)
		return false;

	logo_running = true;
	return (OpenThreads::Thread::start() == 0);
}

bool CBouquetManager::LogoStop()
{
	if (!logo_running)
		return false;
	logo_running = false;
	return (OpenThreads::Thread::join() == 0);
}

void CBouquetManager::run()
{
	set_threadname(__func__);
	//printf(">>>>>> LogoThread [%s] started...\n",__func__);
	CZapitChannel *cc = NULL;
	std::string ologo;
	std::string nlogo;
	t_channel_id chid = 0;
	std::list<t_channel_id>::iterator it = LogoList.begin();
	while (logo_running && it != LogoList.end())
	{
		chid = (*it);
		/* Each look-up under the channel lock, and no pointer kept past it:
		   a reload frees the channels, and the logo lookup reads the
		   alternate logo with that lock held. The download runs outside
		   it. */
		{
			CServiceManager::ChannelGuard guard;
			cc = CServiceManager::getInstance()->FindChannel(chid);
			if (!logo_running || !cc)
				break;
			ologo = cc->getAlternateLogo();
		}
		if (!logo_running)
			break;
		nlogo = downloadUrlToLogo(ologo, LOGODIR_TMP, chid);
		{
			CServiceManager::ChannelGuard guard;
			cc = CServiceManager::getInstance()->FindChannel(chid);
			if (!logo_running || !cc)
				break;
			cc->setAlternateLogo(nlogo);
		}
		it++;
	}
	LogoList.clear();
	logo_running = false;
	//printf(">>>>>>> LogoThread [%s] stopped...\n",__func__);
}

CBouquetManager::ChannelIterator::ChannelIterator(CBouquetManager* owner, const bool TV)
{
	Owner = owner;
	tv = TV;
	if (Owner->Bouquets.empty())
		c = -2;
	else {
		b = 0;
		c = -1;
		(*this)++;
	}
}

CBouquetManager::ChannelIterator CBouquetManager::ChannelIterator::operator ++(int)
{
	if (c != -2)  // we can add if it's not the end marker
	{
		c++;
		if ((unsigned int) c >= getBouquet()->size()) {
			for (b++; b < Owner->Bouquets.size(); b++)
				if ( !getBouquet()->empty() ) {
					c = 0;
					goto end;
				}
			c = -2;
		}
	}
 end:
	return(*this);
}

CZapitChannel* CBouquetManager::ChannelIterator::operator *()
{
	return (*getBouquet())[c];               // returns junk if we are an end marker !!
}

CBouquetManager::ChannelIterator CBouquetManager::ChannelIterator::FindChannelNr(const unsigned int channel)
{
	c = channel;
	for (b = 0; b < Owner->Bouquets.size(); b++)
		if (getBouquet()->size() > (unsigned int)c)
			goto end;
		else
			c -= getBouquet()->size();
	c = -2;
 end:
	return (*this);
}

#if 0
int CBouquetManager::ChannelIterator::getLowestChannelNumberWithChannelID(const t_channel_id channel_id)
{
	int i = 0;

	for (b = 0; b < Owner->Bouquets.size(); b++)
		for (c = 0; (unsigned int) c < getBouquet()->size(); c++, i++)
			if ((**this)->getChannelID() == channel_id)
			    return (**this)->number -1;
			    //return i;
	return -1; // not found
}
#endif

int CBouquetManager::ChannelIterator::getNrofFirstChannelofBouquet(const unsigned int bouquet_nr)
{
	if (bouquet_nr >= Owner->Bouquets.size())
		return -1;  // not found

	int i = 0;

	for (b = 0; b < bouquet_nr; b++)
		i += getBouquet()->size();

	return i;
}

t_channel_id CBouquetManager::reMapEpgID(t_channel_id channelid)
{
	if(!EpgIDMapping.empty()){
		std::map<t_channel_id, t_channel_id>::iterator it = EpgIDMapping.find(channelid);
		if ( it != EpgIDMapping.end() )
			return it->second;
	}
	return 0;
}

std::string CBouquetManager::reMapEpgXML(t_channel_id channelid)
{
	if(!EpgXMLMapping.empty()){
		std::map<t_channel_id, std::string>::iterator it = EpgXMLMapping.find(channelid);
		if ( it != EpgXMLMapping.end() ){
			INFO("mapping: %012" PRIx64 " to %s", channelid, it->second.c_str());
			return it->second;
		}
	}
	return "";
}

void CBouquetManager::readEPGMapping()
{
	if(!EpgIDMapping.empty())
		EpgIDMapping.clear();

	if(!EpgXMLMapping.empty())
		EpgXMLMapping.clear();

	std::list<std::string> epgmap_dirs;
	epgmap_dirs.push_back(ZAPITDIR);
	epgmap_dirs.push_back(WEBTVDIR);
	epgmap_dirs.push_back(WEBTVDIR_VAR);

	std::list<std::string> epgmaps;
	for (std::list<std::string>::iterator it = epgmap_dirs.begin(); it != epgmap_dirs.end(); ++it)
	{
		DIR *dp;
		struct dirent *d;

		if ((dp = opendir((*it).c_str())) == NULL)
			continue;

		while ((d = readdir(dp)) != NULL)
		{
			std::string f = d->d_name;
			if ((f.compare("epgmap.xml") == 0) || (f.find(".epgmap") != std::string::npos))
				epgmaps.push_back((*it) + "/" + f);
		}
		closedir(dp);
	}

	for (std::list<std::string>::iterator it = epgmaps.begin(); it != epgmaps.end(); ++it)
	{
		INFO("read %s", (*it).c_str());

		xmlDocPtr epgmap_parser = parseXmlFile((*it).c_str());

		if (epgmap_parser != NULL)
		{
			xmlNodePtr epgmap = xmlDocGetRootElement(epgmap_parser);
			if (epgmap)
				epgmap = xmlChildrenNode(epgmap);

			while (epgmap)
			{
				const char *channelid = xmlGetAttribute(epgmap, "channel_id");
				const char *epgid = xmlGetAttribute(epgmap, "new_epg_id");
				const char *xmlepg = xmlGetData(epgmap); // returns empty string, not NULL if nothing found
				t_channel_id channel_id = 0;
				t_channel_id epg_id = 0;
				if (channelid)
					channel_id = strtoull(channelid, NULL, 16);
				if (epgid)
					epg_id = strtoull(epgid, NULL, 16);
				if (channel_id && epg_id)
					EpgIDMapping[channel_id]=epg_id;
				if (channel_id && ((xmlepg != NULL) && (xmlepg[0] != '\0')))
					EpgXMLMapping[channel_id]=xmlepg;
				epgmap = xmlNextNode(epgmap);
			}
		}
		xmlFreeDoc(epgmap_parser);
	}
}

void CBouquetManager::convert_E2_EPGMapping(std::string mapfile_in, std::string mapfile_out)
{
	FILE * outfile = NULL;
	xmlDocPtr epgmap_parser = parseXmlFile(mapfile_in.c_str());

	if (epgmap_parser != NULL)
	{
		outfile = fopen(mapfile_out.c_str(), "w");
		xmlNodePtr epgmap = xmlDocGetRootElement(epgmap_parser);
		if(epgmap)
			epgmap = xmlChildrenNode(epgmap);

		fprintf(outfile,
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<zapit>\n");

		while (epgmap) {
			const char *e2_channelid = xmlGetData(epgmap);
			const char *xmlepg = xmlGetAttribute(epgmap, "id");
			if (e2_channelid[0] != '\0') {
				u_int sid = 0,tsid = 0,onid = 0,sat = 0;
				sscanf(e2_channelid,"1:0:1:%X:%X:%X:%X0000:0:0:0:", &sid, &tsid, &onid, &sat);
				t_channel_id short_channel_id = create_channel_id(sid,onid,tsid);
				CZapitChannel * cc = CServiceManager::getInstance()->FindChannel48(short_channel_id);
				if (cc) {
					if(xmlepg){
						fprintf(outfile,"\t<filter channel_id=\"%012" PRIx64 "\" >%s</filter> --%s\n",cc->getChannelID(), xmlepg, cc->getName().c_str());
					}
				}
			}
			epgmap = xmlNextNode(epgmap);
		}
		fprintf(outfile, "</zapit>\n");
		fclose(outfile);
	}
	xmlFreeDoc(epgmap_parser);
}

void CBouquetManager::dump_EPGMapping(std::string mapfile_out)
{
	FILE * outfile = NULL;
	CBouquetManager::ChannelIterator cit = g_bouquetManager->tvChannelsBegin();

	outfile = fopen(mapfile_out.c_str(), "w");

	fprintf(outfile,
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	"<zapit>\n");

	for (; !(cit.EndOfChannels()); cit++)
	{
		if ((*cit)->getChannelID() != (*cit)->getEpgID())
			fprintf(outfile,"\t<filter channel_id=\"%012" PRIx64 "\" new_epg_id=\"%012" PRIx64 "\" /> --%s\n",(*cit)->getChannelID(), (*cit)->getEpgID(), (*cit)->getName().c_str());

		std::string tvg_id = (*cit)->getEPGmap();
		if (tvg_id.empty())
			continue;

		tvg_id = tvg_id.substr(1,tvg_id.find_first_of("=")-1);
		fprintf(outfile,"\t<filter channel_id=\"%012" PRIx64 "\" >%s</filter> --%s\n",(*cit)->getChannelID(), tvg_id.c_str(), (*cit)->getName().c_str());
	}
	fprintf(outfile, "</zapit>\n");
	fclose(outfile);
}

std::string CBouquetManager::ReadMarkerValue(std::string strLine, const char* strMarkerName)
{
	if (strLine.find(strMarkerName) != std::string::npos)
	{
		strLine = strLine.substr(strLine.find(strMarkerName));
		strLine = strLine.substr(strLine.find_first_of('"')+1);
		strLine = strLine.substr(0,strLine.find_first_of('"'));
		return strLine;
	}

	return std::string("");
}
