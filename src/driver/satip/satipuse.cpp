/*
 * satipuse.cpp - what the box makes of the tuners other boxes lend it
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

#include <algorithm>

#include <driver/satip/satipuse.h>

namespace satip
{

namespace
{

const size_t kMaxTuners = 4;

bool namesSat(const NetTuner &t)
{
	return std::count(t.sats, t.sats + kInputs, kNoSat) < kInputs;
}

}

std::vector<fenetwork::Entry> zapitEntries(const std::vector<NetTuner> &tuners)
{
	std::vector<fenetwork::Entry> out;
	for (size_t i = 0; i < tuners.size(); ++i)
	{
		fenetwork::Entry e;
		e.dvbs = tuners[i].dvbs;
		e.label = tuners[i].name.empty() ? tuners[i].address : tuners[i].name;
		for (int k = 0; k < kInputs && k < fenetwork::kInputs; ++k)
			if (tuners[i].sats[k] != kNoSat)
				e.sats[k] = tuners[i].sats[k];
		out.push_back(e);
	}
	return out;
}

bool canUseOne(const std::vector<NetTuner> &tuners)
{
	const std::vector<fenetwork::Entry> entries = zapitEntries(tuners);
	return std::find_if(entries.begin(), entries.end(), fenetwork::receives) != entries.end();
}

bool sameTuner(const NetTuner &a, const NetTuner &b)
{
	return a.index == b.index && a.dvbs == b.dvbs && a.address == b.address && a.port == b.port && a.name == b.name &&
	       std::equal(a.sats, a.sats + kInputs, b.sats);
}

size_t maxTuners(int virtual_tuners, int places, int own_tuners)
{
	const int room = std::min(virtual_tuners, places - own_tuners);
	return std::min(kMaxTuners, (size_t) std::max(room, 0));
}

void proposeSats(NetTuner &t, const std::vector<NetTuner> &others, const std::vector<satipmatch::Sat> &own,
		 const std::vector<int16_t> &with_channels)
{
	for (size_t i = 0; i < others.size(); ++i)
	{
		if (others[i].dvbs && others[i].address == t.address && others[i].port == t.port && namesSat(others[i]))
		{
			std::copy(others[i].sats, others[i].sats + kInputs, t.sats);
			return;
		}
	}
	for (int i = 0; i < kInputs; ++i)
	{
		const int16_t p = satipmatch::position(own, i + 1);
		t.sats[i] = p == satipmatch::kNoPosition ? kNoSat : p;
	}
	if (!namesSat(t) && !with_channels.empty())
		t.sats[0] = with_channels[0];
}

InputSats::InputSats(const NetTuner &t) : touched(false)
{
	std::copy(t.sats, t.sats + kInputs, sats);
	std::copy(t.sats, t.sats + kInputs, first);
	std::fill(lost, lost + kInputs, kNoSat);
	std::fill(lost_to, lost_to + kInputs, 0);
}

bool InputSats::chosen(int input)
{
	touched = touched || sats[input] != first[input];
	bool changed = false;
	lost[input] = kNoSat;
	for (int i = 0; i < kInputs; ++i)
	{
		if (i == input)
			continue;
		if (lost[i] != kNoSat && lost_to[i] == input && lost[i] != sats[input])
		{
			if (std::count(sats, sats + kInputs, lost[i]) == 0)
			{
				sats[i] = lost[i];
				changed = true;
			}
			lost[i] = kNoSat;
		}
		if (sats[i] == sats[input] && sats[i] != kNoSat)
		{
			lost[i] = sats[i];
			lost_to[i] = input;
			sats[i] = kNoSat;
			changed = true;
		}
	}
	return changed;
}

std::string positionText(int16_t position)
{
	const int tenths = position < 0 ? -position : position;
	char text[16];
	snprintf(text, sizeof(text), "%d.%d\xc2\xb0%c", tenths / 10, tenths % 10, position < 0 ? 'W' : 'E');
	return text;
}

Standing standing(const Running &r, int network_frontends)
{
	if (!r.assigned)
		return network_frontends > 0 ? StandsUnassigned : StandsUnused;
	if (!r.used)
		return StandsUnused;
	if (!r.asked)
		return StandsNotAsked;
	return r.reachable ? StandsReachable : StandsUnreachable;
}

}
