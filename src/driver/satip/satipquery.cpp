/*
 * satipquery.cpp - the parameters of a SAT>IP request
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, request parameters)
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

#include "satipquery.h"

#include <cstring>

namespace satip
{

namespace
{

const int kMaxFreqMhz = 99999;
const uint32_t kMaxGold = 262142;

/* A decimal number of at most 9 digits, -1 for anything else. */
long number(const std::string &s)
{
	if (s.empty() || s.size() > 9)
		return -1;
	long n = 0;
	for (size_t i = 0; i < s.size(); ++i)
	{
		if (s[i] < '0' || s[i] > '9')
			return -1;
		n = n * 10 + (s[i] - '0');
	}
	return n;
}

/* MHz with an optional decimal part, as kHz; 0 for anything else. */
uint32_t freqKhz(const std::string &s)
{
	const size_t dot = s.find('.');
	const long mhz = number(s.substr(0, dot));
	if (mhz < 1 || mhz > kMaxFreqMhz)
		return 0;
	long khz = 0;
	if (dot != std::string::npos)
	{
		std::string frac = s.substr(dot + 1);
		if (number(frac) < 0)
			return 0;
		frac.resize(3, '0');
		khz = number(frac);
	}
	return (uint32_t) (mhz * 1000 + khz);
}

bool pidList(const std::string &s, std::vector<uint16_t> &out)
{
	size_t at = 0;
	for (;;)
	{
		const size_t end = s.find(',', at);
		const long pid = number(s.substr(at, end == std::string::npos ? end : end - at));
		if (pid < 0 || pid > kMaxPid)
			return false;
		out.push_back((uint16_t) pid);
		if (end == std::string::npos)
			return true;
		at = end + 1;
	}
}

int polOf(const std::string &s)
{
	if (s == "h" || s == "H")
		return 0;
	if (s == "v" || s == "V")
		return 1;
	if (s == "l" || s == "L")
		return 2;
	if (s == "r" || s == "R")
		return 3;
	return -1;
}

}

QueryResult parseQuery(const std::string &uri, Query &out)
{
	out.stream = -1;
	out.other_path = false;
	out.has_tune = false;
	memset(&out.ask, 0, sizeof(out.ask));
	out.ask.src = 1;
	out.ask.isi = -1;
	out.pids_set = false;
	out.pids.clear();
	out.addpids.clear();
	out.delpids.clear();

	/* rtsp://host[:port][/[stream=N]][?query], or the path alone. A scheme
	   stands before the first slash and the first question mark; the name
	   of the server behind it ends at the next of the two. */
	std::string path = uri;
	const size_t scheme = path.find("://");
	if (scheme != std::string::npos && scheme < path.find_first_of("/?"))
	{
		const size_t end = path.find_first_of("/?", scheme + 3);
		path = end == std::string::npos ? std::string() : path.substr(end);
	}
	std::string query;
	const size_t mark = path.find('?');
	if (mark != std::string::npos)
	{
		query = path.substr(mark + 1);
		path.resize(mark);
	}
	if (!path.empty() && path[0] == '/')
		path.erase(0, 1);
	if (path.compare(0, 7, "stream=") == 0)
	{
		const long n = number(path.substr(7));
		if (n < 0)
			return QueryBad;
		out.stream = (int) n;
	}
	else
		out.other_path = !path.empty();

	bool refused = false, other_system = false;
	bool has_freq = false, has_pol = false, has_sr = false, has_msys = false;
	bool has_plsc = false, root = false;
	long plsc = 0;
	std::set<std::string> seen;

	size_t at = 0;
	while (at < query.size())
	{
		size_t end = query.find('&', at);
		if (end == std::string::npos)
			end = query.size();
		const std::string item = query.substr(at, end - at);
		at = end + 1;
		if (item.empty())
			continue;

		const size_t eq = item.find('=');
		if (eq == std::string::npos || eq == 0)
			return QueryBad;
		const std::string key = item.substr(0, eq);
		const std::string value = item.substr(eq + 1);
		if (!seen.insert(key).second)
			return QueryBad;

		if (key == "src" || key == "fe")
		{
			const long n = number(value);
			if (n < 1 || n > 255)
				return QueryBad;
			if (key == "src")
				out.ask.src = (int) n;
		}
		else if (key == "freq")
		{
			out.ask.freq_khz = freqKhz(value);
			if (out.ask.freq_khz == 0)
				return QueryBad;
			has_freq = true;
		}
		else if (key == "pol")
		{
			const int pol = polOf(value);
			if (pol < 0)
				return QueryBad;
			out.ask.pol = (uint8_t) pol;
			has_pol = true;
		}
		else if (key == "sr")
		{
			const long n = number(value);
			if (n < 1)
				return QueryBad;
			out.ask.sr_ksym = (uint32_t) n;
			has_sr = true;
		}
		else if (key == "msys")
		{
			if (value == "dvbs2")
				out.ask.s2 = true;
			else if (value == "dvbt" || value == "dvbt2" || value == "dvbc" || value == "dvbc2")
				other_system = true;
			else if (value != "dvbs")
				return QueryBad;
			has_msys = true;
		}
		else if (key == "isi")
		{
			const long n = number(value);
			if (n < 0 || n > 255)
				return QueryBad;
			out.ask.isi = (int) n;
		}
		else if (key == "plsc")
		{
			plsc = number(value);
			if (plsc < 0)
				return QueryBad;
			has_plsc = true;
		}
		else if (key == "plsm")
		{
			if (value == "root")
				root = true;
			else if (value == "combo")
				refused = true;
			else if (value != "gold")
				return QueryBad;
		}
		else if (key == "pids")
		{
			if (value == "all")
				refused = true;
			else if (value != "none" && !pidList(value, out.pids))
				return QueryBad;
			out.pids_set = true;
		}
		else if (key == "addpids")
		{
			if (!pidList(value, out.addpids))
				return QueryBad;
		}
		else if (key == "delpids")
		{
			if (!pidList(value, out.delpids))
				return QueryBad;
		}
	}

	if (has_plsc)
	{
		const uint32_t gold = root ? satipmatch::rootToGold((uint32_t) plsc) : (uint32_t) plsc;
		if (gold > kMaxGold)
			return QueryBad;
		out.ask.gold = gold;
	}

	/* Cable and terrestrial name other things than a satellite transponder:
	   what is missing of one says nothing about them. */
	if (other_system)
		return QueryRefused;

	if (has_freq || has_pol || has_sr || has_msys)
	{
		if (!(has_freq && has_pol && has_sr && has_msys))
			return QueryBad;
		out.has_tune = true;
	}
	return refused ? QueryRefused : QueryOk;
}

bool applyPids(std::set<uint16_t> &pids, const Query &q, bool reset, size_t max)
{
	std::set<uint16_t> next;
	if (q.pids_set)
		next.insert(q.pids.begin(), q.pids.end());
	else if (!reset)
		next = pids;
	for (size_t i = 0; i < q.delpids.size(); ++i)
		next.erase(q.delpids[i]);
	next.insert(q.addpids.begin(), q.addpids.end());
	if (next.size() > max)
		return false;
	pids.swap(next);
	return true;
}

}
