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

#include <stdio.h>

#include <map>

#include <global.h>

#include <driver/satip/satipbackend.h>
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
   satellites from its master. */
void buildSats(std::vector<satipmatch::Sat> &out)
{
	out.clear();
	CFEManager *frontends = CFEManager::getInstance();
	for (int i = 0; i < frontends->getFrontendCount(); ++i) {
		CFrontend *fe = frontends->getFE(i);
		if (!fe || !fe->hasSat() || fe->getMode() == CFrontend::FE_MODE_UNUSED || CFrontend::linked(fe->getMode()))
			continue;
		satellite_map_t &satellites = fe->getSatellites();
		for (sat_iterator_t it = satellites.begin(); it != satellites.end(); ++it) {
			if (!it->second.configured)
				continue;
			satipmatch::Sat s;
			s.position = it->first;
			s.diseqc = it->second.diseqc;
			out.push_back(s);
		}
	}
}

/* A scan rewrites the channel list while it runs; its end comes here
   again. */
void refresh()
{
	if (CServiceScan::getInstance()->Scanning())
		return;
	satipmatch::Catalog c;
	buildCatalog(c);
	served = c.sats;
	backend->setCatalog(c);
}

}

void buildCatalog(satipmatch::Catalog &out)
{
	buildSats(out.sats);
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
	// Before the first request can ask for it.
	refresh();
	int sessions = g_settings.satip_server_sessions;
	sessions = sessions < 1 ? 1 : sessions > 4 ? 4 : sessions;
	server = new CSatipServer(*backend, defaultConfig((unsigned) sessions));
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

void catalogChanged()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> o_lock(owner);
	if (server)
		refresh();
}

}
