/*
 * satipsource.cpp - the box's SAT>IP server and what it may lend
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, box)
 *
 * License: GPL-2.0-or-later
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
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <map>

#include <arpa/inet.h>

#include <global.h>
#include <hardware_caps.h>
#include <neutrino.h>
#include <neutrinoMessages.h>

#include <driver/satip/satipbackend.h>
#include <driver/satip/satipfiles.h>
#include <driver/satip/satipserver.h>
#include <driver/satip/satipsignal.h>
#include <driver/satip/satipsource.h>
#include <driver/signalhold.h>
#include <driver/streamts.h>
#include <zapit/femanager.h>
#include <zapit/getservices.h>
#include <zapit/scan.h>

namespace satip
{

namespace
{

ZapitBackend *backend = NULL;
CSatipServer *server = NULL;
/* One at a time works on the server or hands it a catalog: the GUI thread,
   or the program's handler for SIGTERM and SIGINT, which stops the server on
   whatever thread it interrupts. Taken with the two signals held, so that
   the handler never runs on the thread that has it. */
OpenThreads::Mutex owner;
// The satellites of the catalog the server has. Under owner.
std::vector<satipmatch::Sat> served;
// The frontends those satellites come from. Under owner.
unsigned frontends = 0;
// The last full set of pids of each channel the list has seen. Under owner.
PidMemory pid_memory;

/* What the running server was started with and told since. Under owner. */
// The lends at a time.
unsigned limit = 0;
// Whether it announces itself.
bool announced = false;
Device device;
// What the server keeps between its runs, and from one start to the next.
State state;
// The file did not take the state the last time.
bool state_lost = false;

const char kStateFile[] = CONFIGDIR "/satip_server.state";
const char kIconDir[] = DATADIR "/neutrino/satip";

/* The devices the server has seen. Under owner, with its file. */
AccessList devices;
// Read from the file, which happens once in a run of the program.
bool devices_read = false;
// The setting the server goes by.
AccessMode applied = AccessAll;
/* When the log last said that the file did not take the list, and that a
   device found no room in it; -1: not yet. */
int64_t store_told_s = -1;
int64_t full_told_s = -1;

const char kAccessFile[] = CONFIGDIR "/satip_access.list";
// The pause between two lines of the log about the same trouble, in seconds.
const int64_t kTellEveryS = 3600;

/* Tells the main loop that the server has a note. Called on the server
   thread, which the stop of the server waits for with owner held: neither
   owner nor anything else of this file is taken here, and nothing is
   waited for, the console included, as that stop may run in a signal
   handler on a thread that holds the lock of the input. A message that
   finds that lock held, no room, or no input any more while the program
   closes, is not sent again: the main loop takes the notes by itself with
   its next turn, the list of devices when it is shown, and the stop of
   the server what is left. */
class SeenPost : public Watcher
{
	public:
		void deviceSeen()
		{
			CNeutrinoApp::offerToScreens(NeutrinoMessages::EVT_SATIP_ACCESS, 0);
		}
};
SeenPost seen_post;

// The clock the server tells the time of a refusal by.
int64_t monoS()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

AccessMode settingMode()
{
	return g_settings.satip_server_access == 1 ? AccessListed : AccessAll;
}

/* Writes the list where that is due; at_stop: whatever waits, without
   regard to the pause between two writes. A write that fails is said once
   an hour, and at the stop always. */
void storeDevices(bool at_stop)
{
	const int64_t now = monoS();
	if (!(at_stop ? devices.storePending() : devices.storeDue(now)))
		return;
	const bool ok = storeAccess(kAccessFile, devices);
	devices.stored(now, ok);
	if (ok || (!at_stop && store_told_s >= 0 && now - store_told_s < kTellEveryS))
		return;
	store_told_s = now;
	printf("[satip] %s is not written, what changed in the list of devices may not outlast this run\n", kAccessFile);
}

/* The notes the server has into the list. Returns how many there were. */
size_t takeNotes()
{
	std::vector<SeenEvent> seen;
	server->TakeSeen(seen);
	const int64_t now = monoS();
	const int64_t wall = time(NULL);
	for (size_t i = 0; i < seen.size(); ++i) {
		const std::string key = peerKey(seen[i].peer);
		char addr[INET_ADDRSTRLEN] = "";
		inet_ntop(AF_INET, &seen[i].peer.addr, addr, sizeof(addr));
		devices.seen(key, addr, seen[i].agent, seen[i].refused_ms < 0 ? -1 : seen[i].refused_ms / 1000, wall);
		// A device that found no room is not in the list.
		bool listed = false;
		const std::vector<AccessEntry> &all = devices.entries();
		for (size_t k = 0; k < all.size() && !listed; ++k)
			listed = all[k].key == key;
		if (!listed && devices.full() && (full_told_s < 0 || now - full_told_s >= kTellEveryS)) {
			full_told_s = now;
			printf("[satip] the list of devices is full, a new device is not listed\n");
		}
	}
	return seen.size();
}

/* The rules the list makes with the applied setting, to the server. */
void sendRules()
{
	if (!server)
		return;
	AccessRules rules;
	devices.rules(applied, rules);
	server->SetAccess(rules);
}

int goldOf(const FrontendParameters &p)
{
	uint32_t gold = satipmatch::kNoGold;
	if (p.pls_mode == PLS_Gold)
		gold = p.pls_code;
	else if (p.pls_mode == PLS_Root)
		gold = satipmatch::rootToGold(p.pls_code);
	return gold == satipmatch::kNoGold ? -1 : (int) gold;
}

/* The service types that carry television, as a scan stores them and as
   older lists have them. */
bool television(CZapitChannel &c)
{
	return c.getServiceType(true) == ST_DIGITAL_TELEVISION_SERVICE || c.isHD() || c.isUHD();
}

/* The satellites set up at the frontends of the box: what another box lends
   it is not lent on. A linked frontend takes its satellites from its master.
   Returns how many frontends have one. */
unsigned buildSats(std::vector<satipmatch::Sat> &out)
{
	out.clear();
	unsigned with = 0;
	CFEManager *manager = CFEManager::getInstance();
	for (int i = 0; i < manager->getFrontendCount(); ++i) {
		CFrontend *fe = manager->getFE(i);
		if (!fe || fe->isNetwork() || !fe->hasSat() || fe->getMode() == CFrontend::FE_MODE_UNUSED ||
		    CFrontend::linked(fe->getMode()))
			continue;
		const size_t before = out.size();
		satellite_map_t &satellites = fe->getSatellites();
		for (sat_iterator_t it = satellites.begin(); it != satellites.end(); ++it) {
			if (!it->second.configured)
				continue;
			satipmatch::Sat s;
			s.position = it->first;
			s.diseqc = it->second.diseqc;
			out.push_back(s);
		}
		with += out.size() > before;
	}
	return with;
}

/* What the frontend of a lend receives. Called on a thread of the lend and
   not on the GUI thread; the frontend is only read, as for the signal
   bars. */
Reading readFrontend(void *frontend)
{
	const CFrontend *fe = static_cast<const CFrontend *>(frontend);
	return Reading(fe->getSignalStrength(), fe->getSignalNoiseRatio());
}

/* A scan rewrites the channel list while it runs; its end comes here
   again. */
void refresh()
{
	if (CServiceScan::getInstance()->Scanning())
		return;
	satipmatch::Catalog c;
	std::vector<ListSource> sources;
	frontends = buildCatalog(c, &sources);
	pid_memory.fill(sources);
	pid_memory.keep(sources);
	ListCount n;
	listEntries(c, sources, c.list, n);

	std::string src;
	for (int i = 1; ; ++i) {
		const int16_t p = satipmatch::position(c.sats, i);
		if (p == satipmatch::kNoPosition)
			break;
		char one[24];
		snprintf(one, sizeof(one), "%s%d:%d", i > 1 ? "," : "", i, (int) p);
		src += one;
	}
	printf("[satip] channel list: taken=%u other_type=%u scrambled=%u no_pids=%u no_src=%u ambiguous=%u src=%s\n",
		n.taken, n.other_type, n.scrambled, n.no_pids, n.no_src, n.ambiguous, src.c_str());

	served = c.sats;
	backend->setCatalog(c);
}

/* Said once for each time the file stops taking the state. */
void stateWritten(bool written)
{
	if (!written && !state_lost)
		printf("[satip] %s is not written for good, the count of the announcements may not outlast this run\n",
		       kStateFile);
	state_lost = !written;
}

/* An announcement begins: its count, written down. */
unsigned countAnnouncement()
{
	stateWritten(nextAnnouncement(kStateFile, state));
	return state.boot;
}

/* Bytes for the uuid of a box no hardware address tells apart. */
void randomBytes(unsigned char out[16])
{
	size_t got = 0;
	if (FILE *f = fopen("/dev/urandom", "rb")) {
		got = fread(out, 1, 16, f);
		fclose(f);
	}
	if (got == 16)
		return;
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	const uint64_t parts[2] = { (uint64_t) now.tv_sec, ((uint64_t) getpid() << 32) | (uint64_t) now.tv_nsec };
	memcpy(out, parts, 16);
}

BoxNames boxNames()
{
	BoxNames b;
	// A name that does not fit is cut without an end.
	char host[256] = "";
	if (gethostname(host, sizeof(host)) == 0) {
		host[sizeof(host) - 1] = 0;
		b.host = host;
	}
	if (hw_caps_t *caps = get_hwcaps()) {
		b.vendor = caps->boxvendor;
		b.model = caps->boxname;
	}
	b.version = PACKAGE_VERSION;
	b.url = PACKAGE_URL;
	return b;
}

}

unsigned buildCatalog(satipmatch::Catalog &out, std::vector<ListSource> *list)
{
	const unsigned with = buildSats(out.sats);
	out.entries.clear();
	out.list.clear();
	if (list)
		list->clear();

	// A reload frees the channels and the transponders under this lock.
	CServiceManager::ChannelGuard guard;
	std::map<transponder_id_t, size_t> place;
	transponder_list_t &transponders = CServiceManager::getInstance()->GetTransponders();
	for (transponder_list_t::iterator it = transponders.begin(); it != transponders.end(); ++it) {
		const FrontendParameters &p = it->second.feparams;
		if (p.delsys != DVB_S && p.delsys != DVB_S2 && p.delsys != DVB_S2X)
			continue;
		satipmatch::Entry e;
		e.known.position = it->second.satellitePosition;
		e.known.s2 = p.delsys != DVB_S;
		e.known.freq_khz = p.frequency;
		e.known.pol = p.polarization;
		e.known.sr_ksym = p.symbol_rate / 1000;
		e.known.isi = p.plp_id == NO_STREAM_ID_FILTER ? -1 : (int) p.plp_id;
		e.known.gold = goldOf(p);
		place[it->first] = out.entries.size();
		out.entries.push_back(e);
	}

	tallchans *channels = CServiceManager::getInstance()->GetAllChannels();
	for (tallchans_iterator it = channels->begin(); it != channels->end(); ++it) {
		CZapitChannel &c = it->second;
		if (IS_WEBCHAN(it->first) || !(c.flags & CZapitChannel::PRESENT))
			continue;
		std::map<transponder_id_t, size_t>::iterator at = place.find(c.getTransponderId());
		if (at == place.end())
			continue;
		satipmatch::Service s;
		s.channel = it->first;
		s.tv = television(c);
		s.sid = c.getServiceId();
		out.entries[at->second].services.push_back(s);
		if (!list)
			continue;
		/* A scan marks a channel it no longer finds as removed and may
		   leave its mark as new beside it: the list offers neither. */
		if (c.flags & CZapitChannel::REMOVED)
			continue;
		// Copied here: the list is made after this lock is given back.
		ListSource l;
		l.name = c.getName();
		l.number = c.number;
		l.real_type = c.getServiceType(true);
		l.scrambled = c.scrambled != 0;
		l.sid = c.getServiceId();
		l.id = it->first;
		l.entry = at->second;
		l.transponder = c.getTransponderId();
		l.pmt = c.getPmtPid();
		/* The other pids only where the channel vouches for them: a new
		   PMT pid takes that away until its PMT is read. A channel without
		   them may get the set the pid memory keeps for this PMT pid. */
		l.pcr = l.video = l.teletext = l.pre_audio = 0;
		if (c.getPidsFlag()) {
			l.pcr = c.getPcrPid();
			l.video = c.getVideoPid();
			l.teletext = c.getTeletextPid();
			l.pre_audio = c.getPreAudioPid();
			// Index 0xff would name the current track.
			for (unsigned i = 0; i < c.getAudioChannelCount() && i < 0xff; ++i) {
				CZapitAudioChannel *a = c.getAudioChannel((unsigned char) i);
				if (a)
					l.audio.push_back(a->pid);
			}
		}
		list->push_back(l);
	}
	for (size_t i = 0; i < out.entries.size(); ++i)
		satipmatch::order(out.entries[i].services);
	return with;
}

void sourceNames(std::vector<std::string> &out)
{
	out.clear();
	std::vector<satipmatch::Sat> sats;
	{
		SignalHold hold;
		OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
		if (server)
			sats = served;
		else
			buildSats(sats);
	}
	for (int src = 1; ; ++src) {
		const int16_t position = satipmatch::position(sats, src);
		if (position == satipmatch::kNoPosition)
			return;
		out.push_back(CServiceManager::getInstance()->GetSatelliteName(position));
	}
}

bool startServer(std::string &reason)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	reason.clear();
	if (server || !g_settings.satip_server)
		return server != NULL;
#ifdef DYNAMIC_DEMUX
	/* With dynamic demux only the channel knows the demux of a lend, so a
	   lend would have to read it under the lock of the channel list. The
	   stop of the server waits for a lend that is being set up, and the
	   thread the shutdown signal interrupted may hold that lock: the stop
	   could wait for ever. Such a build does not lend. */
	reason = "the build uses dynamic demux";
	printf("[satip] not started: %s\n", reason.c_str());
	return false;
#endif
	if (g_settings.satip_server_port < 1 || g_settings.satip_server_port > 65535) {
		reason = "the port is none";
		printf("[satip] not started: %s\n", reason.c_str());
		return false;
	}
	// A lend is a stream of the stream server.
	if (!CStreamManager::getInstance()->Running()) {
		reason = "the stream server does not run";
		printf("[satip] not started: %s\n", reason.c_str());
		return false;
	}
	if (!backend)
		backend = new ZapitBackend(readFrontend);
	const int sessions = g_settings.satip_server_sessions;
	limit = sessions < 1 ? 1 : sessions > 4 ? 4 : (unsigned) sessions;
	// Before the first request can ask for it.
	refresh();

	ServerConfig config = defaultConfig(limit);
	config.ssdp_port = kSsdpPort;
	announced = g_settings.satip_server_announce != 0;
	config.announce = announced;
	std::vector<Hw> hw;
	hardware(hw);
	unsigned char rnd[16];
	randomBytes(rnd);
	// What an earlier run of the server left in state counts with the file.
	stateWritten(startState(kStateFile, hw, rnd, announced, !state_lost, state));
	config.identity.uuid = state.uuid;
	config.identity.boot_id = state.boot;
	config.identity.server = "Linux/1.0 UPnP/1.1 Neutrino/" PACKAGE_VERSION;
	device = deviceOf(boxNames(), state.uuid, advertisedTuners(limit, frontends));
	config.device = device;
	loadIcons(kIconDir, config.icons);

	if (!devices_read) {
		unsigned skipped = 0;
		if (!loadAccess(kAccessFile, devices, skipped))
			printf("[satip] %s is no list of devices, the list starts empty\n", kAccessFile);
		else if (skipped)
			printf("[satip] %s: %u lines about devices passed over\n", kAccessFile, skipped);
		devices_read = true;
	}
	applied = settingMode();
	devices.rules(applied, config.access);
	config.watcher = &seen_post;

	server = new CSatipServer(*backend, config);
	if (!server->Start(g_settings.satip_server_port)) {
		delete server;
		server = NULL;
		reason = "the server does not start on the port";
		printf("[satip] not started: %s\n", reason.c_str());
		return false;
	}
	return true;
}

void stopServer()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (!server)
		return;
	server->Stop();
	// What the server noted and the main loop did not come to take.
	const size_t rest = takeNotes();
	if (rest)
		printf("[satip] %u notes about devices found at the stop\n", (unsigned) rest);
	storeDevices(true);
	delete server;
	server = NULL;
}

bool serverRunning()
{
	return serverPort() != 0;
}

int serverPort()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	return server ? server->Port() : 0;
}

void setAnnounce(bool on)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (!server || on == announced)
		return;
	announced = on;
	server->SetAnnounce(on, on ? countAnnouncement() : 0);
}

void accessTake()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (server)
		takeNotes();
	storeDevices(false);
}

void accessApply()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	applied = settingMode();
	sendRules();
}

void accessEntries(std::vector<AccessEntry> &out)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	out = devices.entries();
}

bool accessFull()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	return devices.full();
}

bool accessRoomToWait()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	return devices.roomToWait();
}

bool accessDecide(const std::string &key, Decision d)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (!devices.decide(key, d))
		return false;
	// The server first: a write may take its time, and a block holds from now.
	sendRules();
	storeDevices(false);
	return true;
}

bool accessRename(const std::string &key, const std::string &name)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (!devices.rename(key, name))
		return false;
	storeDevices(false);
	return true;
}

bool accessRemove(const std::string &key)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (!devices.remove(key))
		return false;
	// A device that is not in the list is one nobody decided about.
	sendRules();
	storeDevices(false);
	return true;
}

bool accessQuestion(AccessEntry &out)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (server)
		takeNotes();
	storeDevices(false);
	return server && applied == AccessListed && devices.question(monoS(), out);
}

bool accessAsking(const std::string &key)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	devices.asking(key, monoS());
	storeDevices(false);
	// By the clock of now: the write took its time.
	if (devices.fresh(key, monoS()))
		return true;
	devices.unasked(key);
	return false;
}

bool accessShowing(const std::string &key, bool key_came)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	// By the clock of now: the drawing took its time.
	if (key_came || !devices.showing(key, monoS()))
	{
		devices.unasked(key);
		return false;
	}
	storeDevices(false);
	return true;
}

void catalogChanged()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (!server)
		return;
	refresh();
	// Fewer or more tuners make another description, which is announced anew.
	const unsigned tuners = advertisedTuners(limit, frontends);
	if (tuners == device.tuners)
		return;
	device.tuners = tuners;
	server->SetDevice(device, announced ? countAnnouncement() : 0);
}

}
