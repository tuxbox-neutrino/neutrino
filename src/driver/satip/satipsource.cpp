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

#include <global.h>
#include <hardware_caps.h>

#include <driver/satip/satipbackend.h>
#include <driver/satip/satipfiles.h>
#include <driver/satip/satipserver.h>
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

/* The satellites set up at the frontends. A linked frontend takes its
   satellites from its master. Returns how many frontends have one. */
unsigned buildSats(std::vector<satipmatch::Sat> &out)
{
	out.clear();
	unsigned with = 0;
	CFEManager *manager = CFEManager::getInstance();
	for (int i = 0; i < manager->getFrontendCount(); ++i) {
		CFrontend *fe = manager->getFE(i);
		if (!fe || !fe->hasSat() || fe->getMode() == CFrontend::FE_MODE_UNUSED || CFrontend::linked(fe->getMode()))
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

/* A scan rewrites the channel list while it runs; its end comes here
   again. */
void refresh()
{
	if (CServiceScan::getInstance()->Scanning())
		return;
	satipmatch::Catalog c;
	frontends = buildCatalog(c);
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

unsigned buildCatalog(satipmatch::Catalog &out)
{
	const unsigned with = buildSats(out.sats);
	out.entries.clear();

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
		backend = new ZapitBackend();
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
