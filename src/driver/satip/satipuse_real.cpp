/*
 * satipuse_real.cpp - the box behind satipuse.h
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup)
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
#include <unistd.h>

#include <driver/satip/satipask.h>
#include <driver/satip/satipfiles.h>
#include <driver/satip/satipuse.h>
#include <driver/satip/satipwatch.h>
#include <system/helpers.h>
#include <xmltree/xmlinterface.h>
#include <zapit/femanager.h>
#include <zapit/getservices.h>
#include <zapit/settings.h>

namespace satip
{

const char kConfFile[] = "/etc/vtuner.conf";
const char kConfRunning[] = "/run/satipclient/vtuner.conf";

namespace
{

// The entries satipclient was started with, in its order.
std::vector<NetTuner> running;

bool isThere(const std::string &path)
{
	return access(path.c_str(), F_OK) == 0;
}

/* The frontend of an entry of running, NULL where it has none or nobody
   knows which. */
CFrontend *frontendOf(size_t entry)
{
	CFEManager *manager = CFEManager::getInstance();
	for (int i = 0; i < manager->getFrontendCount(); ++i)
	{
		CFrontend *fe = manager->getFE(i);
		if (fe && fe->isNetwork() && manager->networkEntry(fe) == (int) entry)
			return fe;
	}
	return NULL;
}

bool isUsed(CFrontend *fe)
{
	return fe && fe->getMode() != CFrontend::FE_MODE_UNUSED;
}

// The satellites in zapit's scan list, which is read here and not taken over.
void scanList(std::vector<Satellite> &out)
{
	xmlDocPtr doc = parseXmlFile(SATELLITES_XML);
	if (!doc)
		return;
	for (xmlNodePtr n = xmlChildrenNode(xmlDocGetRootElement(doc)); n; n = xmlNextNode(n))
	{
		const char *name = xmlGetAttribute(n, "name");
		if (std::string(xmlGetName(n)) != "sat" || !name)
			continue;
		Satellite s;
		s.position = (int16_t) xmlGetSignedNumericAttribute(n, "position", 10);
		s.name = name;
		out.push_back(s);
	}
	xmlFreeDoc(doc);
}

}

bool canUseTuners()
{
#ifdef DYNAMIC_DEMUX
	return false;
#else
	return isThere("/dev/misc/vtuner0") && !find_executable("satipclient").empty();
#endif
}

bool tunersNamed()
{
	std::string text;
	if (!canUseTuners() || !loadConf(kConfFile, text))
		return false;
	VtunerConf conf;
	conf.parse(text);
	return canUseOne(conf.usable());
}

size_t roomForTuners()
{
	int virtual_tuners = 0;
	while (isThere("/dev/misc/vtuner" + std::to_string(virtual_tuners)))
		++virtual_tuners;
	return maxTuners(virtual_tuners, MAX_FE, CFEManager::getInstance()->getOwnFrontendCount());
}

void satellites(std::vector<Satellite> &out)
{
	out.clear();
	if (CFEManager::getInstance()->haveSat())
	{
		satellite_map_t &known = CServiceManager::getInstance()->SatelliteList();
		for (sat_iterator_t it = known.begin(); it != known.end(); ++it)
		{
			if (!CFrontend::isSat(it->second.delsys))
				continue;
			Satellite s;
			s.position = it->first;
			s.name = it->second.name;
			out.push_back(s);
		}
	}
	if (out.empty())
		scanList(out);
}

void proposeSats(NetTuner &t, const std::vector<NetTuner> &others)
{
	std::vector<satipmatch::Sat> own;
	CFEManager *manager = CFEManager::getInstance();
	for (int i = 0; i < manager->getFrontendCount(); ++i)
	{
		CFrontend *fe = manager->getFE(i);
		if (!fe || fe->isNetwork() || !fe->hasSat() || CFrontend::linked(fe->getMode()))
			continue;
		satellite_map_t &sats = fe->getSatellites();
		for (sat_iterator_t it = sats.begin(); it != sats.end(); ++it)
		{
			if (!it->second.configured)
				continue;
			satipmatch::Sat s;
			s.position = it->first;
			s.diseqc = it->second.diseqc;
			own.push_back(s);
		}
	}

	std::vector<int16_t> with_channels;
	satellite_map_t &known = CServiceManager::getInstance()->SatelliteList();
	for (sat_iterator_t it = known.begin(); own.empty() && it != known.end(); ++it)
	{
		ZapitChannelList channels;
		if (CFrontend::isSat(it->second.delsys) &&
		    CServiceManager::getInstance()->GetAllSatelliteChannels(channels, it->first))
			with_channels.push_back(it->first);
	}
	proposeSats(t, others, own, with_channels);
}

void readTuners()
{
	std::string text;
	// Without its service the client reads the file itself.
	const std::string path = isThere(kConfRunning) ? kConfRunning : kConfFile;
	if (!loadConf(path, text))
		printf("[satip] %s is not read, the tuners it names are not used\n", path.c_str());
	VtunerConf conf;
	conf.parse(text);
	running = conf.usable();
	CFEManager::getInstance()->setNetworkEntries(zapitEntries(running));
}

void watchTuners()
{
	std::vector<Watched> servers;
	for (size_t i = 0; i < running.size(); ++i)
	{
		CFrontend *fe = frontendOf(i);
		if (!isUsed(fe))
			continue;
		Watched w;
		w.address = running[i].address;
		w.port = running[i].port;
		w.state = fe->networkState();
		servers.push_back(w);
	}
	std::vector<std::shared_ptr<fenetwork::NetState> > tuners;
	CFEManager *manager = CFEManager::getInstance();
	for (int i = 0; i < manager->getFrontendCount(); ++i)
	{
		CFrontend *fe = manager->getFE(i);
		if (fe && fe->isNetwork())
			tuners.push_back(fe->networkState());
	}
	startWatch(servers, tuners);
}

Standing standingOf(const NetTuner &t)
{
	for (size_t i = 0; i < running.size(); ++i)
	{
		if (!sameTuner(running[i], t))
			continue;
		CFrontend *fe = frontendOf(i);
		struct sockaddr_in addr;
		Running r;
		r.assigned = fe != NULL;
		r.used = isUsed(fe);
		r.asked = addressOf(t.address, t.port, addr);
		r.reachable = fe && fe->reachable();
		CFEManager *manager = CFEManager::getInstance();
		return standing(r, manager->getFrontendCount() - manager->getOwnFrontendCount());
	}
	return StandsAfterRestart;
}

}
