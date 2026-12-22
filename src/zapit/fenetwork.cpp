/*
 * fenetwork.cpp - tuners that another box of the home network lends
 *
 * Copyright (C) 2026 Tuxbox-Project (network tuner)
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

#include "fenetwork.h"

#include <string.h>

namespace fenetwork
{

bool isNetworkName(const char *fe_info_name)
{
	static const char kHead[] = "SAT>IP ";
	return fe_info_name && strncmp(fe_info_name, kHead, sizeof(kHead) - 1) == 0 &&
	       strstr(fe_info_name, "VTUNER") != NULL;
}

bool receives(const Entry &e)
{
	for (int i = 0; e.dvbs && i < kInputs; ++i)
		if (e.sats[i] != kNoSat)
			return true;
	return false;
}

namespace
{

bool sameSetup(const Entry &a, const Entry &b)
{
	bool same = a.dvbs == b.dvbs;
	for (int i = 0; i < kInputs; ++i)
		same = same && a.sats[i] == b.sats[i];
	return same;
}

} // namespace

Assigned assign(const std::vector<Entry> &entries, size_t network_frontends)
{
	Assigned out;
	out.known = entries.size() == network_frontends;
	bool same = !entries.empty();
	for (size_t i = 1; i < entries.size(); ++i)
		same = same && sameSetup(entries[0], entries[i]);
	for (size_t i = 0; i < network_frontends; ++i)
		out.entry.push_back(out.known ? (int) i : same ? 0 : -1);
	return out;
}

std::vector<int> order(const std::vector<Tuner> &by_number, Among among)
{
	std::vector<int> own, network;
	for (size_t i = 0; i < by_number.size(); ++i) {
		const Tuner &t = by_number[i];
		if (!t.network)
			own.push_back((int) i);
		else if (among == OwnUnlessReceived && t.on_tp)
			return std::vector<int>();
		else if (among == AllTuners && (t.reachable || t.locked))
			network.push_back((int) i);
	}
	own.insert(own.end(), network.begin(), network.end());
	return own;
}

bool epgScanFits(int own_enabled, bool standby, bool web, bool live_on_network)
{
	const bool picture_has_one = !standby && !web && !live_on_network;
	return own_enabled > (picture_has_one ? 1 : 0);
}

int epgScanModes(int own_enabled, bool network_enabled)
{
	if (own_enabled < 1)
		return 1;
	return own_enabled + (network_enabled ? 1 : 0) > 1 ? 4 : 2;
}

int epgScanShown(int stored, int modes, int standby_mode)
{
	if (modes >= 4)
		return stored;
	return modes > 1 ? stored & standby_mode : 0;
}

bool retryTune(bool network, bool has_lock, int retries_left)
{
	return retries_left > 0 && (!network || has_lock);
}

void ZapAgain::begins(uint64_t channel_id)
{
	repeats = told != 0 && channel_id == told;
	told = 0;
	waiting = false;
	channel = channel_id;
}

void ZapAgain::failed()
{
	waiting = !repeats;
}

void ZapAgain::answered()
{
	waiting = false;
	told = channel;
}

bool NetIdle::due(const NetUse &u, int64_t now_ms)
{
	const bool tuned = u.tunes != tunes;
	tunes = u.tunes;
	if (tuned)
		given_back = false;
	if (tuned || u.picture || u.pip || u.locked || u.streamed || u.starting || u.scanning || u.testing) {
		used_ms = now_ms;
		return false;
	}
	return !given_back && now_ms - used_ms >= kReleaseMs;
}

} // namespace fenetwork
