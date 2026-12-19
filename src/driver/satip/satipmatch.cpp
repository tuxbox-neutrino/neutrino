/*
 * satipmatch.cpp - a SAT>IP tune request against the transponders the box knows
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, transponder match)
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

#include "satipmatch.h"

#include <algorithm>
#include <map>
#include <utility>

namespace satipmatch
{

namespace
{

/* The LFSR of the scrambling sequence has 18 bits and never holds 0. */
const uint32_t kRootStates = (1u << 18) - 1;

uint32_t distance(uint32_t a, uint32_t b)
{
	return a > b ? a - b : b - a;
}

bool before(const Service &a, const Service &b)
{
	if (a.tv != b.tv)
		return !a.tv;
	if (a.sid != b.sid)
		return a.sid < b.sid;
	return a.channel < b.channel;
}

template <class List, class Get>
int findIn(const List &list, int16_t position, const Ask &ask, Get get)
{
	int hit = kNone;
	for (size_t i = 0; i < list.size(); ++i)
	{
		if (!matches(get(list[i]), position, ask))
			continue;
		if (hit != kNone)
			return kAmbiguous;
		hit = (int) i;
	}
	return hit;
}

const Known &ofKnown(const Known &k)
{
	return k;
}

const Known &ofEntry(const Entry &e)
{
	return e.known;
}

}

int16_t position(const std::vector<Sat> &sats, int src)
{
	if (src < 1)
		return kNoPosition;

	std::map<int16_t, int> port;
	for (size_t i = 0; i < sats.size(); ++i)
	{
		std::map<int16_t, int>::iterator it = port.find(sats[i].position);
		if (it == port.end())
			port[sats[i].position] = sats[i].diseqc;
		else if (sats[i].diseqc < it->second)
			it->second = sats[i].diseqc;
	}

	std::vector<std::pair<int, int16_t> > byPort;
	for (std::map<int16_t, int>::const_iterator it = port.begin(); it != port.end(); ++it)
		byPort.push_back(std::make_pair(it->second, it->first));
	std::sort(byPort.begin(), byPort.end());

	if ((size_t) src > byPort.size())
		return kNoPosition;
	return byPort[src - 1].second;
}

bool matches(const Known &k, int16_t position, const Ask &ask)
{
	if (k.position != position || k.s2 != ask.s2)
		return false;
	if ((k.pol & 1) != (ask.pol & 1))
		return false;
	if (distance(k.freq_khz, ask.freq_khz) > kFreqWindowKhz)
		return false;
	if ((uint64_t) distance(k.sr_ksym, ask.sr_ksym) * 100 > (uint64_t) ask.sr_ksym * kRatePercent)
		return false;
	/* The list keeps stream id 0 as none, so a request for 0 would be
	   answered with the plain carrier. */
	if (ask.isi == 0 || k.isi != ask.isi)
		return false;
	return k.gold >= 0 && (uint32_t) k.gold == ask.gold;
}

int find(const std::vector<Known> &known, int16_t position, const Ask &ask)
{
	return findIn(known, position, ask, ofKnown);
}

int pick(const Catalog &c, const Ask &ask)
{
	const int16_t p = position(c.sats, ask.src);
	if (p == kNoPosition)
		return kNone;
	return findIn(c.entries, p, ask, ofEntry);
}

bool same(const Ask &a, const Ask &b)
{
	return a.src == b.src && a.s2 == b.s2 && a.freq_khz == b.freq_khz && a.pol == b.pol &&
	       a.sr_ksym == b.sr_ksym && a.isi == b.isi && a.gold == b.gold;
}

uint32_t rootToGold(uint32_t root)
{
	if (root == 0 || root > kRootStates)
		return kNoGold;
	uint32_t x = 1;
	for (uint32_t g = 0; g < kRootStates; ++g)
	{
		if (x == root)
			return g;
		x = (((x ^ (x >> 7)) & 1) << 17) | (x >> 1);
	}
	return kNoGold;
}

void order(std::vector<Service> &services)
{
	std::sort(services.begin(), services.end(), before);
}

}
