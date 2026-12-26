/*
 * (C) 2001 by fnbrd,
 * Copyright (C) 2008-2009, 2012-2013 Stefan Seyfried
 *
 * Copyright (C) 2011-2012 CoolStream International Ltd
 *
 * License: GPLv2
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation;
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include <atomic>
#include <system/helpers.h>

#include <system/helpers.h>

#include <xmltree/xmlinterface.h>
#include <zapit/client/zapittools.h>
#include <zapit/bouquets.h>
#include <zapit/getservices.h>

#include <driver/abstime.h>

#include "xmlutil.h"
#include "eitd.h"
#include "debug.h"
#include <system/set_threadname.h>

void addEvent(const SIevent &evt, const time_t zeit, bool cn = false);
extern MySIeventsOrderServiceUniqueKeyFirstStartTimeEventUniqueKey mySIeventsOrderServiceUniqueKeyFirstStartTimeEventUniqueKey;
extern pthread_rwlock_t eventsLock;
extern bool dvb_time_update;
extern CBouquetManager *g_bouquetManager;

std::string epg_filter_dir = ZAPITDIR "/epgfilter.xml";
std::string dvbtime_filter_dir = ZAPITDIR "/dvbtimefilter.xml";
bool epg_filter_is_whitelist = false;
bool epg_filter_except_current_next = false;

inline void readLockEvents(void)
{
	pthread_rwlock_rdlock(&eventsLock);
}
inline void unlockEvents(void)
{
	pthread_rwlock_unlock(&eventsLock);
}

struct EPGFilter
{
	t_original_network_id onid;
	t_transport_stream_id tsid;
	t_service_id sid;
	EPGFilter *next;
};

struct ChannelBlacklist
{
	t_channel_id chan;
	t_channel_id mask;
	ChannelBlacklist *next;
};

struct ChannelNoDVBTimelist
{
	t_channel_id chan;
	t_channel_id mask;
	ChannelNoDVBTimelist *next;
};

static EPGFilter *CurrentEPGFilter = NULL;
static ChannelBlacklist *CurrentBlacklist = NULL;
static ChannelNoDVBTimelist *CurrentNoDVBTime = NULL;

bool checkEPGFilter(t_original_network_id onid, t_transport_stream_id tsid, t_service_id sid)
{
	EPGFilter *filterptr = CurrentEPGFilter;
	while (filterptr)
	{
		if (((filterptr->onid == onid) || (filterptr->onid == 0)) &&
				((filterptr->tsid == tsid) || (filterptr->tsid == 0)) &&
				((filterptr->sid == sid) || (filterptr->sid == 0)))
			return true;
		filterptr = filterptr->next;
	}
	return false;
}

bool checkBlacklist(t_channel_id channel_id)
{
	ChannelBlacklist *blptr = CurrentBlacklist;
	while (blptr)
	{
		if (blptr->chan == (channel_id & blptr->mask))
			return true;
		blptr = blptr->next;
	}
	return false;
}

bool checkNoDVBTimelist(t_channel_id channel_id)
{
	ChannelNoDVBTimelist *blptr = CurrentNoDVBTime;
	while (blptr)
	{
		if (blptr->chan == (channel_id & blptr->mask))
			return true;
		blptr = blptr->next;
	}
	return false;
}

void addEPGFilter(t_original_network_id onid, t_transport_stream_id tsid, t_service_id sid)
{
	if (!checkEPGFilter(onid, tsid, sid))
	{
		debug(DEBUG_INFO, "Add EPGFilter for onid=\"%04x\" tsid=\"%04x\" service_id=\"%04x\"", onid, tsid, sid);
		EPGFilter *node = new EPGFilter;
		node->onid = onid;
		node->tsid = tsid;
		node->sid = sid;
		node->next = CurrentEPGFilter;
		CurrentEPGFilter = node;
	}
}

void clearEPGFilter()
{
	EPGFilter *filterptr = CurrentEPGFilter;
	while (filterptr)
	{
		EPGFilter *filternext = filterptr->next;
		delete filterptr;
		filterptr = filternext;
	}
	CurrentEPGFilter = NULL;
}

static void addBlacklist(t_original_network_id onid, t_transport_stream_id tsid, t_service_id sid)
{
	t_channel_id channel_id =
		CREATE_CHANNEL_ID(sid, onid, tsid);
	t_channel_id mask =
		CREATE_CHANNEL_ID(
				(sid ? 0xFFFF : 0), (onid ? 0xFFFF : 0), (tsid ? 0xFFFF : 0)
				);
	if (!checkBlacklist(channel_id))
	{
		debug(DEBUG_ERROR, "Add Channel Blacklist for channel 0x%012" PRIx64 ", mask 0x%012" PRIx64, channel_id, mask);
		ChannelBlacklist *node = new ChannelBlacklist;
		node->chan = channel_id;
		node->mask = mask;
		node->next = CurrentBlacklist;
		CurrentBlacklist = node;
	}
}

static void addNoDVBTimelist(t_original_network_id onid, t_transport_stream_id tsid, t_service_id sid)
{
	t_channel_id channel_id =
		CREATE_CHANNEL_ID(sid, onid, tsid);
	t_channel_id mask =
		CREATE_CHANNEL_ID(
				(sid ? 0xFFFF : 0), (onid ? 0xFFFF : 0), (tsid ? 0xFFFF : 0)
				);
	if (!checkNoDVBTimelist(channel_id))
	{
		debug(DEBUG_ERROR, "Add channel 0x%012" PRIx64 ", mask 0x%012" PRIx64 " to NoDVBTimelist", channel_id, mask);
		ChannelNoDVBTimelist *node = new ChannelNoDVBTimelist;
		node->chan = channel_id;
		node->mask = mask;
		node->next = CurrentNoDVBTime;
		CurrentNoDVBTime = node;
	}
}

bool readEPGFilter(void)
{
	xmlDocPtr filter_parser = parseXmlFile(epg_filter_dir.c_str());

	t_original_network_id onid = 0;
	t_transport_stream_id tsid = 0;
	t_service_id sid = 0;

	if (filter_parser != NULL)
	{
		debug(DEBUG_INFO, "Reading EPGFilters");

		xmlNodePtr filter = xmlDocGetRootElement(filter_parser);
		if (xmlGetNumericAttribute(filter, "is_whitelist", 10) == 1)
			epg_filter_is_whitelist = true;
		if (xmlGetNumericAttribute(filter, "except_current_next", 10) == 1)
			epg_filter_except_current_next = true;
		filter = xmlChildrenNode(filter);

		while (filter) {

			onid = xmlGetNumericAttribute(filter, "onid", 16);
			tsid = xmlGetNumericAttribute(filter, "tsid", 16);
			sid  = xmlGetNumericAttribute(filter, "serviceID", 16);
			if (xmlGetNumericAttribute(filter, "blacklist", 10) == 1)
				addBlacklist(onid, tsid, sid);
			else
				addEPGFilter(onid, tsid, sid);

			filter = xmlNextNode(filter);
		}
	}
	xmlFreeDoc(filter_parser);
	return (CurrentEPGFilter != NULL);
}

void readDVBTimeFilter(void)
{
	xmlDocPtr filter_parser = parseXmlFile(dvbtime_filter_dir.c_str());

	t_original_network_id onid = 0;
	t_transport_stream_id tsid = 0;
	t_service_id sid = 0;

	if (filter_parser != NULL)
	{
		debug(DEBUG_INFO, "Reading DVBTimeFilters");

		xmlNodePtr filter = xmlDocGetRootElement(filter_parser);
		filter = xmlChildrenNode(filter);

		while (filter) {

			onid = xmlGetNumericAttribute(filter, "onid", 16);
			tsid = xmlGetNumericAttribute(filter, "tsid", 16);
			sid  = xmlGetNumericAttribute(filter, "serviceID", 16);
			addNoDVBTimelist(onid, tsid, sid);

			filter = xmlNextNode(filter);
		}
		xmlFreeDoc(filter_parser);
	}
	else
	{
		dvb_time_update = true;
	}
}

void deleteOldfileEvents(const char *epgdir)
{
	std::string indexname = std::string(epgdir) + "/index.xml";
	xmlDocPtr filter_parser = parseXmlFile(indexname.c_str());
	std::string filename;
	std::string file;

	if (filter_parser != NULL)
	{
		xmlNodePtr filter = xmlDocGetRootElement(filter_parser);
		filter = xmlChildrenNode(filter);

		while (filter) {
			const char * name = xmlGetAttribute(filter, "name");
			if(name){
				filename=name;
				file = epgdir;
				file +="/";
				file +=filename;
				unlink(file.c_str());
				filter = xmlNextNode(filter);
			}
		}
		xmlFreeDoc(filter_parser);
	}
}

bool readEventsFromFile(std::string &epgname, int &ev_count)
{
	xmlDocPtr event_parser = NULL;
	xmlNodePtr service;
	xmlNodePtr event;
	t_original_network_id onid = 0;
	t_transport_stream_id tsid = 0;
	t_service_id sid = 0;

	if (!(event_parser = parseXmlFile(epgname.c_str()))) {
		debug(DEBUG_INFO, "unable to open %s for reading", epgname.c_str());
		return false;
	}
	service = xmlDocGetRootElement(event_parser);
	service = xmlChildrenNode(service);

	while (service) {
		onid = xmlGetNumericAttribute(service, "original_network_id", 16);
		tsid = xmlGetNumericAttribute(service, "transport_stream_id", 16);
		sid = xmlGetNumericAttribute(service, "service_id", 16);
		if(!onid || !tsid || !sid){
			service = xmlNextNode(service);
			continue;
		}
		event = xmlChildrenNode(service);

		while (event) {
			SIevent e(onid,tsid,sid,xmlGetNumericAttribute(event, "id", 16));
			uint8_t tid = xmlGetNumericAttribute(event, "tid", 16);
			std::string contentClassification, userClassification;
			if(tid)
				e.table_id = tid;
			e.table_id |= 0x80; /* make sure on-air data has a lower table_id */

			xmlNodePtr node;

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "name"))) {
				const char *s = xmlGetAttribute(node, "string");
				if (s)
					e.setName(ZapitTools::UTF8_to_Latin1(xmlGetAttribute(node, "lang")), s);
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "text"))) {
				const char *s = xmlGetAttribute(node, "string");
				if (s)
					e.setText(ZapitTools::UTF8_to_Latin1(xmlGetAttribute(node, "lang")), s);
				node = xmlNextNode(node);
			}
			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "item"))) {
#ifdef USE_ITEM_DESCRIPTION
				const char *s = xmlGetAttribute(node, "string");
				if (s)
					e.item = s;
#endif
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "item_description"))) {
#ifdef USE_ITEM_DESCRIPTION
				const char *s = xmlGetAttribute(node, "string");
				if (s)
					e.itemDescription = s;
#endif
				node = xmlNextNode(node);
			}
			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "extended_text"))) {
				const char *l = xmlGetAttribute(node, "lang");
				const char *s = xmlGetAttribute(node, "string");
				if (l && s)
					e.appendExtendedText(ZapitTools::UTF8_to_Latin1(l), s);
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "time"))) {
				e.times.insert(SItime(xmlGetNumericAttribute(node, "start_time", 10),
							xmlGetNumericAttribute(node, "duration", 10)));
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "content"))) {
				const char cl = xmlGetNumericAttribute(node, "class", 16);
				contentClassification += cl;
				const char cl2 = xmlGetNumericAttribute(node, "user", 16);
				userClassification += cl2;
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "component"))) {
				SIcomponent c;
				c.streamContent = xmlGetNumericAttribute(node, "stream_content", 16);
				c.componentType = xmlGetNumericAttribute(node, "type", 16);
				c.componentTag = xmlGetNumericAttribute(node, "tag", 16);
				const char *s = xmlGetAttribute(node, "text");
				if (s)
					c.setComponent(s);
				//e.components.insert(c);
				e.components.push_back(c);
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "parental_rating"))) {
				const char *s = xmlGetAttribute(node, "country");
				if (s)
#if 0
					e.ratings.insert(SIparentalRating(ZapitTools::UTF8_to_Latin1(s),
								(unsigned char) xmlGetNumericAttribute(node, "rating", 10)));
#endif
				e.ratings.push_back(SIparentalRating(ZapitTools::UTF8_to_Latin1(s),
							(unsigned char) xmlGetNumericAttribute(node, "rating", 10)));
				node = xmlNextNode(node);
			}

			node = xmlChildrenNode(event);
			while ((node = xmlGetNextOccurence(node, "linkage"))) {
				SIlinkage l;
				l.linkageType = xmlGetNumericAttribute(node, "type", 16);
				l.transportStreamId = xmlGetNumericAttribute(node, "transport_stream_id", 16);
				l.originalNetworkId = xmlGetNumericAttribute(node, "original_network_id", 16);
				l.serviceId = xmlGetNumericAttribute(node, "service_id", 16);
				const char *s = xmlGetAttribute(node, "linkage_descriptor");
				if (s)
					l.name = s;
				e.linkage_descs.insert(e.linkage_descs.end(), l);
				node = xmlNextNode(node);
			}

			if (!contentClassification.empty()) {
#ifdef FULL_CONTENT_CLASSIFICATION
				ssize_t off = e.classifications.reserve(2 * contentClassification.size());
				if (off > -1)
					for (unsigned i = 0; i < contentClassification.size(); i++)
						off = e.classifications.set(off, contentClassification.at(i), userClassification.at(i));
#else
				e.classifications.content = contentClassification.at(0);
				e.classifications.user = userClassification.at(0);
#endif
			}
			addEvent(e, 0);
			ev_count++;

			event = xmlNextNode(event);
		}

		service = xmlNextNode(service);
	}
	xmlFreeDoc(event_parser);
	return true;
}

static std::atomic<int> readers_running(0);
static std::atomic<bool> first_read_owed(false);

void readerStarting()
{
	++readers_running;
}

void readerNotStarted()
{
	--readers_running;
}

void holdUntilFirstRead()
{
	first_read_owed = true;
}

bool readersIdle()
{
	return readers_running == 0 && !first_read_owed;
}

// a reader's end, on each way: counted, it counts itself out
static void readerEnds(bool counted = true)
{
	first_read_owed = false;
	if (counted)
		--readers_running;
}

namespace
{
// counts an XMLTV read as a reader at work for as long as it lasts
struct XMLTVReadAtWork
{
	XMLTVReadAtWork() { ++readers_running; }
	~XMLTVReadAtWork() { --readers_running; }
};
}

/* An XMLTV time, "YYYYMMDDhhmmss +hhmm", as seconds since the epoch: the wall
   clock of the zone it names, UTC without one. The digits may end early, so
   they are cut off first, or the zone would be read as seconds. mktime() is no
   help here, it reads the fields as local time and puts the local offset into
   tm_gmtoff, so that only sources written in UTC came out right. */
static time_t xmltvTime(const char *s)
{
	struct tm t;
	char sign = '+';
	int offset_h = 0;
	int offset_m = 0;

	memset(&t, 0, sizeof(t));
	t.tm_mday = 1;
	char digits[15];
	int zone = 0;
	if (s && sscanf(s, " %14[0-9]%n", digits, &zone) == 1)
	{
		sscanf(digits, "%4d%2d%2d%2d%2d%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec);
		sscanf(s + zone, " %c%2d%2d", &sign, &offset_h, &offset_m);
	}
	t.tm_year -= 1900;
	t.tm_mon -= 1;
	return timegm(&t) - (sign == '-' ? -1 : 1) * (offset_h * 60 * 60 + offset_m * 60);
}

bool readEventsFromXMLTV(std::string &epgname, int &ev_count, bool delete_after)
{
	/* counted while it reads its file, one of the box or the one fetched,
	   and puts its events in, and only then: the fetch before it, with its
	   tries, can take an hour */
	XMLTVReadAtWork at_work;
	xmlDocPtr event_parser = NULL;
	xmlNodePtr tv;
	xmlNodePtr programme;
	t_original_network_id onid = 0;
	t_transport_stream_id tsid = 0;
	t_service_id sid = 0;
	std::map<std::string,t_channel_id> cache_epgid;
	// seconds this reading waits for channels that are being read in anew
	int patience = 60;

	if (!(event_parser = parseXmlFile(epgname.c_str())))
	{
		debug(DEBUG_ERROR, "%s cannot be read, unpacked or parsed", epgname.c_str());
		if (delete_after)
		{
			if (unlink(epgname.c_str()))
				printf("Failed to delete file: %s\n", epgname.c_str());
		}
		return false;
	}

	tv = xmlDocGetRootElement(event_parser);
	programme = xmlChildrenNode(tv);

	while ((programme = xmlGetNextOccurence(programme,"programme")))
	{
		const char *chan = xmlGetAttribute(programme, "channel");
		const char *start = xmlGetAttribute(programme, "start");
		const char *stop  = xmlGetAttribute(programme, "stop");

		// a programme without one of them is no event
		if (chan == NULL || start == NULL || stop == NULL)
		{
			programme = xmlNextNode(programme);
			continue;
		}

		const time_t start_time = xmltvTime(start);
		const time_t duration = xmltvTime(stop) - start_time;

		t_channel_id epgid = 0;
		time_t current_time;
		time(&current_time);
		double time_diff = difftime(current_time, start_time + duration);

		// just loads events if they end is in the future
		if (time_diff < 0)
		{
			std::string tchan = chan;
			if (cache_epgid[tchan] != 0)
			{
				epgid = cache_epgid[chan];
			}
			if (epgid == 0)
			{
				bool whole = true;
				epgid = getepgid(tchan, whole);
				while (!whole && patience > 0)
				{
					sleep(1);
					--patience;
					epgid = getepgid(tchan, whole);
				}
				if (epgid == 0)
					epgid = 1;//skip check channels not found in channellist
				if (whole)
					cache_epgid[tchan] = epgid;
			}

		}
		if (epgid != 0 && epgid != 1)
		{
			//debug(DEBUG_NORMAL, "\e[1;34m%s - %d - %s 0x%012" PRIx64 "(%ld) (%ld)\e[0m",__func__, __LINE__,chan, epgid, start_time, duration);
			onid = GET_ORIGINAL_NETWORK_ID_FROM_CHANNEL_ID(epgid);
			tsid = GET_TRANSPORT_STREAM_ID_FROM_CHANNEL_ID(epgid);
			sid  = GET_SERVICE_ID_FROM_CHANNEL_ID(epgid);

			SIevent e(onid, tsid, sid, ev_count+0x8000);
			e.table_id = 0x50;
			e.times.insert(SItime(start_time, duration));
			xmlNodePtr node;
			node = xmlChildrenNode(programme);
			while ((node = xmlGetNextOccurence(node, "title")))
			{
				const char *title = xmlGetData(node);
				if(title != NULL)
					e.setName(std::string(ZapitTools::UTF8_to_Latin1("deu")), std::string(title));
				node = xmlNextNode(node);
			}
			node = xmlChildrenNode(programme);
			while ((node = xmlGetNextOccurence(node, "sub-title")))
			{
				const char *subtitle = xmlGetData(node);
				if(subtitle != NULL)
					e.setText(std::string(ZapitTools::UTF8_to_Latin1("deu")), std::string(subtitle));
				node = xmlNextNode(node);
			}
			node = xmlChildrenNode(programme);
			int cnt = 1;
			while ((node = xmlGetNextOccurence(node, "desc")))
			{
				const char *description = xmlGetData(node);
				if (description != NULL)
				{
					std::string desc = std::string(description);
					std::string nline = "";
					if (cnt > 1)
						nline = '\n';
					e.appendExtendedText(std::string(ZapitTools::UTF8_to_Latin1("deu")), nline + desc);
					cnt++;
				}
				node = xmlNextNode(node);
			}
			debug(DEBUG_INFO, "XML DEBUG: %s channel 0x%012" PRIx64, chan, epgid);

			addEvent(e, 0);

			ev_count++;
		}
		programme = xmlNextNode(programme);
	}

	xmlFreeDoc(event_parser);

	if (delete_after)
	{
		if (unlink(epgname.c_str()))
			printf("Failed to delete file: %s\n", epgname.c_str());
	}

	return true;
}

/* The ID a channel has in the XMLTV guides, out of its EPG map ("#ID=channel"),
   and the channel the map names. */
static std::string xmltvID(CZapitChannel *channel, t_channel_id &epgid)
{
	const std::string map = channel->getEPGmap();
	const std::size_t end = map.rfind('=');
	if (map.empty() || map[0] != '#' || end == std::string::npos)
		return "";
	epgid = 0;
	sscanf(map.c_str() + end, "=%" SCNx64, &epgid);
	return map.substr(1, end - 1);
}

/* Which channel the events of an XMLTV ID were put under. Several channels can
   carry the same ID (SD and HD, say): the events are kept once, under the first
   of them, and the others point there by their EPG ID. A reload of the channels
   makes them all anew, so this outlives it. Held under the channel lock. */
static std::map<std::string, t_channel_id> xmltv_owners;

/* Which channels were pointed to an owner, and the EPG ID each had before: its
   own, or one the user mapped it to. Only such a link is ever taken back. */
struct XMLTVLink
{
	t_channel_id to;
	t_channel_id from;
};
static std::map<t_channel_id, XMLTVLink> xmltv_links;

// false for the owner itself
static bool linkToOwner(CZapitChannel *channel, t_channel_id owner)
{
	if ((channel->getChannelID() & 0xFFFFFFFFFFFFULL) == owner)
		return false;

	const t_channel_id now = channel->getEpgID();
	XMLTVLink &link = xmltv_links[channel->getChannelID()];
	// linked already: the one to go back to stays
	if (link.to != now)
		link.from = now;
	link.to = owner;
	channel->setEPGid(owner);
	return true;
}

static void unlinkFromOwner(CZapitChannel *channel)
{
	const std::map<t_channel_id, XMLTVLink>::iterator link = xmltv_links.find(channel->getChannelID());
	if (link == xmltv_links.end())
		return;
	// the lists may have given it another one since
	if (channel->getEpgID() == link->second.to)
		channel->setEPGid(link->second.from);
	xmltv_links.erase(link);
}

/* The channel the events of an XMLTV ID go to, 0 when none carries the ID.
   whole is false while the channels are being read in anew: they say nothing
   about the ID then. */
t_channel_id getepgid(const std::string &epg_name, bool &whole)
{
	whole = true;
	if (epg_name.empty())
		return 0;

	/* The walk runs on an XMLTV reader thread of sectionsd; a reload of the
	   channels frees the channels and the bouquets under this lock, and
	   rebuilding() alone cannot keep one from starting after it was asked. */
	CServiceManager::ChannelGuard guard;

	const std::map<std::string, t_channel_id>::const_iterator known = xmltv_owners.find(epg_name);
	const t_channel_id before = known != xmltv_owners.end() ? known->second : 0;
	t_channel_id owner = 0;
	std::vector<CZapitChannel *> sharing;

	/* The whole ID: "ntv" is not the channel of "ntv-mir". Compared before the
	   map is taken apart, as this runs for each channel and each ID of a guide. */
	const std::string start = "#" + epg_name + "=";

	CBouquetManager::ChannelIterator cit = g_bouquetManager->tvChannelsBegin();
	for (int m = CZapitClient::MODE_TV; m < CZapitClient::MODE_ALL; m++)
	{
		if (m == CZapitClient::MODE_RADIO)
			cit = g_bouquetManager->radioChannelsBegin();

		for (; g_bouquetManager->rebuilding() || !(cit.EndOfChannels()); cit++)
		{
			if(g_bouquetManager->rebuilding())
			{
				whole = false;
				return 0;
			}

			const std::string map = (*cit)->getEPGmap();
			if (map.compare(0, start.size(), start) != 0 || map.rfind('=') != start.size() - 1)
				continue;
			t_channel_id mapped = 0;
			sscanf(map.c_str() + start.size(), "%" SCNx64, &mapped);
			if (mapped == 0)
				continue;

			// the owner so far, else the first channel
			if (owner == 0 || mapped == before)
				owner = mapped;
			sharing.push_back(*cit);
		}
	}
	if (owner == 0)
		return 0;

	xmltv_owners[epg_name] = owner;
	for (size_t i = 0; i < sharing.size(); i++)
	{
		// a new owner may still point to the one before
		if (!linkToOwner(sharing[i], owner))
			unlinkFromOwner(sharing[i]);
	}
	return owner;
}

/* After the channels were read in anew: those that share an XMLTV ID are
   pointed to the events read already, which else came back only with the next
   reading of the guide. An owner that carries another ID now is forgotten, as
   the events of two IDs would come under one channel else. One that is not in
   the list stays, its events are all there is until the next reading of the
   guide, which finds a new owner. */
void relinkXMLTVChannels()
{
	CServiceManager::ChannelGuard guard;
	if (xmltv_owners.empty())
		return;

	std::map<t_channel_id, std::string> ids;
	std::vector<std::pair<CZapitChannel *, std::string> > channels;

	CBouquetManager::ChannelIterator cit = g_bouquetManager->tvChannelsBegin();
	for (int m = CZapitClient::MODE_TV; m < CZapitClient::MODE_ALL; m++)
	{
		if (m == CZapitClient::MODE_RADIO)
			cit = g_bouquetManager->radioChannelsBegin();

		for (; !(cit.EndOfChannels()); cit++)
		{
			t_channel_id mapped = 0;
			const std::string id = xmltvID(*cit, mapped);
			if (id.empty())
				continue;
			ids[mapped] = id;
			channels.push_back(std::make_pair(*cit, id));
		}
	}

	std::map<std::string, t_channel_id>::iterator owner = xmltv_owners.begin();
	while (owner != xmltv_owners.end())
	{
		const std::map<t_channel_id, std::string>::const_iterator id = ids.find(owner->second);
		if (id != ids.end() && id->second != owner->first)
			xmltv_owners.erase(owner++);
		else
			++owner;
	}

	for (size_t i = 0; i < channels.size(); i++)
	{
		CZapitChannel *channel = channels[i].first;
		owner = xmltv_owners.find(channels[i].second);
		/* not every channel is made anew: one that stayed may still point to
		   the owner of the ID it had */
		if (owner == xmltv_owners.end() || !linkToOwner(channel, owner->second))
			unlinkFromOwner(channel);
	}
}

static int my_filter(const struct dirent *entry)
{
	int len = strlen(entry->d_name);
	if (len > 3 && entry->d_name[len-3] == 'x' && entry->d_name[len-2] == 'm' && entry->d_name[len-1] == 'l')
		return 1;
	return 0;
}

bool readEventsFromDir(std::string &epgdir, int &ev_count)
{
	struct dirent **namelist;
	int n = scandir(epgdir.c_str(), &namelist, my_filter, NULL);
	debug(DEBUG_NORMAL, "Reading data from directory %s, file count %d", epgdir.c_str(), n);
	if (n <= 0)
		return false;

	for (int i = 0; i < n; i++) {
		std::string epgname = epgdir + namelist[i]->d_name;
		readEventsFromFile(epgname, ev_count);
		free(namelist[i]);
	}
	free(namelist);
	return true;
}

void *insertEventsfromFile(void * data)
{
	set_threadname(__func__);
	std::string indexname;
	std::string filename;
	std::string epgname;
	xmlNodePtr eventfile;
	int ev_count = 0;
	if (!data) {
		readerEnds();
		return NULL;
	}
	std::string epg_dir = (char *) data;
	indexname = epg_dir + "index.xml";

	int64_t now = time_monotonic_ms();
	xmlDocPtr index_parser = parseXmlFile(indexname.c_str());

	if (index_parser == NULL) {
		readEventsFromDir(epg_dir, ev_count);
		debug(DEBUG_NORMAL, "Reading data finished after %" PRId64 " ms (%d events) from %s",
				time_monotonic_ms()-now, ev_count, epg_dir.c_str());
		readerEnds();
		return NULL;
	}
	debug(DEBUG_NORMAL, "Reading data from file: %s", indexname.c_str());

	eventfile = xmlDocGetRootElement(index_parser);
	eventfile = xmlChildrenNode(eventfile);

	while (eventfile) {
		const char * name = xmlGetAttribute(eventfile, "name");
		if(name)
			filename=name;

		epgname = epg_dir + filename;
		readEventsFromFile(epgname, ev_count);

		debug(DEBUG_DEBUG, "Reading data finished after %" PRId64 " ms (%d events) from %s",
			time_monotonic_ms()-now, ev_count, epgname.c_str());

		eventfile = xmlNextNode(eventfile);
	}

	xmlFreeDoc(index_parser);

	readerEnds();

	return NULL;
}

void *insertEventsfromXMLTV(void * data)
{
	set_threadname(__func__);
	int ev_count = 0;
	if (!data)
	{
		readerEnds(false);
		return NULL;
	}
	// The caller's own source (readXMLTVCommand), so it is freed here.
	XMLTVSource *source = (XMLTVSource *) data;
	std::string url = source->url;
	const bool listed = source->listed;
	free(source->url);
	delete source;
	// a guide of the box by its file name, any other by its address
	const std::string ext = url.compare(0, 1, "/") == 0 ? getFileExt(url) : getUrlExt(url);
	std::string tmp_name = randomFile(ext, "/tmp", 8);

	int64_t now = time_monotonic_ms();

	/* A source that cannot be fetched, unpacked or parsed is discarded, the
	   events read before stay. What could not be fetched is asked for again
	   soon: the first read comes at boot, when the network may not be up yet.
	   A guide that came broken, or a file of the box that cannot be read, is
	   tried once more after five minutes. After that it waits for the next
	   hourly read (EVT_RELOAD_XMLTV). */
	static const unsigned int kFetchWaits[] = { 30, 60, 120 };
	static const unsigned int kBrokenWait = 5 * 60;
	size_t unfetched = 0;
	bool broken = false;
	bool ok = false;

	while (true)
	{
		bool fetched = true;
		bool refused = false;

		/* A source a channel list names is never read as a path of the box: it
		   is only fetched, and downloadListedUrl takes http and https only. */
		if (!listed && url.compare(0, 1, "/") == 0)
		{
			ok = readEventsFromXMLTV(url, ev_count);
		}
		else
		{
			/* A guide for many channels is tens of megabytes, and downloadUrl's
			   minute for the whole transfer ended it half way on a slow line:
			   it gets a quarter of an hour. */
			fetched = listed ? ::downloadListedUrl(url, tmp_name, AGENT, 15 * 60, &refused, DOWNLOAD_LIMIT_GUIDE)
					 : ::downloadUrl(url, tmp_name, AGENT, 15 * 60, DOWNLOAD_LIMIT_GUIDE);
			ok = fetched && readEventsFromXMLTV(tmp_name, ev_count, true);
		}
		// a fetch the rules refused is refused again, any other failure may pass
		if (ok || refused)
			break;

		unsigned int wait;
		if (!fetched && unfetched < sizeof(kFetchWaits) / sizeof(kFetchWaits[0]))
			wait = kFetchWaits[unfetched++];
		else if (fetched && !broken)
		{
			wait = kBrokenWait;
			broken = true;
		}
		else
			break;
		debug(DEBUG_ERROR, "Guide %s discarded, trying again in %u s", url.c_str(), wait);
		sleep(wait);
		now = time_monotonic_ms();
	}

	if (!ok)
	{
		debug(DEBUG_ERROR, "Guide %s discarded, next try with the hourly read", url.c_str());
		readerEnds(false);
		return NULL;
	}

	debug(DEBUG_NORMAL, "Reading data finished after %" PRId64 " ms (%d events) from %s",
	       time_monotonic_ms()-now, ev_count, url.c_str());

	readerEnds(false);

	return NULL;
}

static void write_epg_xml_header(FILE * fd, const t_original_network_id onid, const t_transport_stream_id tsid, const t_service_id sid)
{
	fprintf(fd,
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<!--\n"
		"  This file was automatically generated by the sectionsd.\n"
		"  It contains all event entries which have been cached\n"
		"  at time the box was shut down.\n"
		"-->\n"
		"<dvbepg>\n");
	fprintf(fd,"\t<service original_network_id=\"%04x\" transport_stream_id=\"%04x\" service_id=\"%04x\">\n",onid,tsid,sid);
}

static void write_index_xml_header(FILE * fd)
{
	fprintf(fd,
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<!--\n"
		"  This file was automatically generated by the sectionsd.\n"
		"  It contains all event entries which have been cached\n"
		"  at time the box was shut down.\n"
		"-->\n"
		"<dvbepgfiles>\n");
}

static void write_epgxml_footer(FILE *fd)
{
	fprintf(fd, "\t</service>\n");
	fprintf(fd, "</dvbepg>\n");
}

static void write_indexxml_footer(FILE *fd)
{
	fprintf(fd, "</dvbepgfiles>\n");
}

void writeEventsToFile(const char *epgdir)
{
	if(check_dir(epgdir)){
		return;
	}

	FILE * indexfile = NULL;
	FILE * eventfile = NULL;
	std::string filename("");
	std::string tmpname("");
	char eventname[17] = "";
	t_original_network_id onid = 0;
	t_transport_stream_id tsid = 0;
	t_service_id sid = 0;
	deleteOldfileEvents(epgdir);

	tmpname  = (std::string)epgdir + "/index.tmp";

	if (!(indexfile = fopen(tmpname.c_str(), "w"))) {
		debug(DEBUG_NORMAL, "unable to open %s for writing", tmpname.c_str());
		return;
	}

	debug(DEBUG_NORMAL, "Writing Information to file: %s", tmpname.c_str());

	write_index_xml_header(indexfile);

	readLockEvents();

	MySIeventsOrderServiceUniqueKeyFirstStartTimeEventUniqueKey::iterator e =
		mySIeventsOrderServiceUniqueKeyFirstStartTimeEventUniqueKey.begin();
	for (; e != mySIeventsOrderServiceUniqueKeyFirstStartTimeEventUniqueKey.end(); ++e) {
		if ( (onid != (*e)->original_network_id) || (tsid != (*e)->transport_stream_id) || (sid != (*e)->service_id) ) {
			if (eventfile != NULL) {
				write_epgxml_footer(eventfile);
				fclose(eventfile);
			}
			onid = (*e)->original_network_id;
			tsid = (*e)->transport_stream_id;
			sid = (*e)->service_id;
			snprintf(eventname, 17, "%04x%04x%04x.xml", tsid, onid, sid);
			filename  = (std::string)epgdir + "/" + (std::string)eventname;
			if (!(eventfile = fopen(filename.c_str(), "w"))) {
				goto _done;
			}
			fprintf(indexfile, "\t<eventfile name=\"%s\"/>\n", eventname);
			write_epg_xml_header(eventfile, onid, tsid, sid);
		}
		(*e)->saveXML(eventfile);
	}
	if (eventfile != NULL) {
		write_epgxml_footer(eventfile);
		fclose(eventfile);
	}
_done:
	unlockEvents();
	write_indexxml_footer(indexfile);
	fclose(indexfile);

	filename  = (std::string)epgdir + "/index.xml";
	rename(tmpname.c_str(), filename.c_str());

	// sync();
	debug(DEBUG_NORMAL, "Writing Information finished");
	return ;
}
