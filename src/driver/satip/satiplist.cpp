/*
 * satiplist.cpp - the channel list a SAT>IP server offers
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, channel list)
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

#include "satiplist.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <set>

#include "satipquery.h"

namespace satip
{

namespace
{

/* 0 is the PAT, which every line names anyway; 8191 is the null packet. */
bool validPid(uint16_t pid)
{
	return pid >= 1 && pid < kMaxPid;
}

/* The audio pids of the PMT list that are valid, else the stored one. */
std::vector<uint16_t> audioOf(const ListSource &s)
{
	std::vector<uint16_t> out;
	for (size_t i = 0; i < s.audio.size(); ++i)
		if (validPid(s.audio[i]))
			out.push_back(s.audio[i]);
	if (out.empty() && validPid(s.pre_audio))
		out.push_back(s.pre_audio);
	return out;
}

/* A PMT pid, an audio pid and, for television, a video pid. */
bool fullSet(const ListSource &s)
{
	if (!validPid(s.pmt) || audioOf(s).empty())
		return false;
	return serviceKind(s.real_type) != KindTv || validPid(s.video);
}

void addPid(std::vector<uint16_t> &pids, uint16_t pid)
{
	if (!validPid(pid) || pids.size() >= kMaxPids)
		return;
	if (std::find(pids.begin(), pids.end(), pid) == pids.end())
		pids.push_back(pid);
}

/* The PAT, the PMT, the first audio and the video first, so that no limit
   takes one of them; then the PCR, the other audio pids and the teletext
   for as long as the limit lets them in. */
std::vector<uint16_t> linePids(const ListSource &s, ServiceKind kind)
{
	const std::vector<uint16_t> audio = audioOf(s);
	std::vector<uint16_t> pids(1, 0);
	addPid(pids, s.pmt);
	addPid(pids, audio[0]);
	if (kind == KindTv)
		addPid(pids, s.video);
	addPid(pids, s.pcr);
	for (size_t i = 1; i < audio.size(); ++i)
		addPid(pids, audio[i]);
	addPid(pids, s.teletext);
	std::sort(pids.begin(), pids.end());
	return pids;
}

/* The source number of each satellite: the first that names it. */
std::map<int16_t, int> sourceNumbers(const std::vector<satipmatch::Sat> &sats)
{
	std::map<int16_t, int> out;
	for (int src = 1; ; ++src)
	{
		const int16_t p = satipmatch::position(sats, src);
		if (p == satipmatch::kNoPosition)
			break;
		out.insert(std::make_pair(p, src));
	}
	return out;
}

std::string lineQuery(int src, const satipmatch::Known &k, const std::vector<uint16_t> &pids)
{
	static const char *const pol[] = { "h", "v", "l", "r" };
	char buf[48];
	std::string q;
	snprintf(buf, sizeof(buf), "src=%d&freq=", src);
	q += buf;
	q += freqText(k.freq_khz);
	q += "&pol=";
	q += pol[k.pol & 3];
	q += k.s2 ? "&msys=dvbs2" : "&msys=dvbs";
	snprintf(buf, sizeof(buf), "&sr=%u", (unsigned) k.sr_ksym);
	q += buf;
	if (k.isi >= 0)
	{
		snprintf(buf, sizeof(buf), "&isi=%d", k.isi);
		q += buf;
	}
	// A code of -1 is none a request can name; such a line does not read
	// back.
	if (k.gold > 0)
	{
		snprintf(buf, sizeof(buf), "&plsm=gold&plsc=%d", k.gold);
		q += buf;
	}
	q += "&pids=";
	for (size_t i = 0; i < pids.size(); ++i)
	{
		snprintf(buf, sizeof(buf), i ? ",%u" : "%u", (unsigned) pids[i]);
		q += buf;
	}
	return q;
}

/* Whether the server reads the line as the transponder at entry with
   exactly these pids. */
bool readsBack(const satipmatch::Catalog &c, const std::string &query,
               const std::vector<uint16_t> &pids, size_t entry)
{
	Query q;
	if (parseQuery("/?" + query, q) != QueryOk || !q.has_tune || !q.pids_set)
		return false;
	if (std::set<uint16_t>(q.pids.begin(), q.pids.end()) != std::set<uint16_t>(pids.begin(), pids.end()))
		return false;
	return satipmatch::pick(c, q.ask) == (int) entry;
}

std::string lineName(const ListSource &s)
{
	const std::string name = latin1(s.name);
	const char *const blank = " \xa0";
	const size_t first = name.find_first_not_of(blank);
	if (first != std::string::npos)
		return name.substr(first, name.find_last_not_of(blank) - first + 1);
	char buf[16];
	snprintf(buf, sizeof(buf), "SID %u", (unsigned) s.sid);
	return buf;
}

/* ASCII letters only: other bytes, UTF-8 included, stay as they are. */
std::string lowered(const std::string &s)
{
	std::string out(s);
	for (size_t i = 0; i < out.size(); ++i)
		if (out[i] >= 'A' && out[i] <= 'Z')
			out[i] = (char) (out[i] - 'A' + 'a');
	return out;
}

struct Row
{
	ServiceKind kind;
	int         number;
	std::string key;
	uint64_t    id;
	ListEntry   entry;
};

bool before(const Row &a, const Row &b)
{
	if (a.kind != b.kind)
		return a.kind == KindTv;
	if ((a.number > 0) != (b.number > 0))
		return a.number > 0;
	if (a.number != b.number)
		return a.number < b.number;
	if (a.key != b.key)
		return a.key < b.key;
	return a.id < b.id;
}

}

ServiceKind serviceKind(uint8_t real_type)
{
	switch (real_type)
	{
		case 0x01: case 0x11: case 0x16: case 0x19: case 0x1f: case 0x82:
		case 0x86: case 0x87: case 0x9a: case 0xc3: case 0xc5: case 0xc6:
		case 0xd3:
			return KindTv;
		case 0x02: case 0x0a:
			return KindRadio;
		default:
			return KindOther;
	}
}

void PidMemory::fill(std::vector<ListSource> &in) const
{
	for (size_t i = 0; i < in.size(); ++i)
	{
		ListSource &s = in[i];
		if (fullSet(s))
			continue;
		std::map<uint64_t, Set>::const_iterator it = sets.find(s.id);
		if (it == sets.end() || it->second.transponder != s.transponder || it->second.pmt != s.pmt)
			continue;
		s.pcr = it->second.pcr;
		s.video = it->second.video;
		s.teletext = it->second.teletext;
		s.pre_audio = it->second.pre_audio;
		s.audio = it->second.audio;
	}
}

void PidMemory::keep(const std::vector<ListSource> &in)
{
	std::map<uint64_t, Set> next;
	for (size_t i = 0; i < in.size(); ++i)
	{
		const ListSource &s = in[i];
		if (fullSet(s))
		{
			Set &set = next[s.id];
			set.transponder = s.transponder;
			set.pmt = s.pmt;
			set.pcr = s.pcr;
			set.video = s.video;
			set.teletext = s.teletext;
			set.pre_audio = s.pre_audio;
			set.audio = s.audio;
			continue;
		}
		std::map<uint64_t, Set>::const_iterator it = sets.find(s.id);
		if (it != sets.end() && it->second.transponder == s.transponder && it->second.pmt == s.pmt)
			next[s.id] = it->second;
	}
	sets.swap(next);
}

std::string freqText(uint32_t khz)
{
	char buf[24];
	if (khz % 1000 == 0)
		snprintf(buf, sizeof(buf), "%u", (unsigned) (khz / 1000));
	else
	{
		snprintf(buf, sizeof(buf), "%u.%03u", (unsigned) (khz / 1000), (unsigned) (khz % 1000));
		size_t end = strlen(buf);
		while (buf[end - 1] == '0')
			buf[--end] = '\0';
	}
	return buf;
}

std::string latin1(const std::string &utf8)
{
	std::string out;
	const size_t n = utf8.size();
	size_t i = 0;
	while (i < n)
	{
		const unsigned char lead = (unsigned char) utf8[i];
		uint32_t cp;
		size_t len;
		unsigned char low = 0x80, high = 0xbf;
		if (lead < 0x80)
		{
			cp = lead;
			len = 1;
		}
		else if (lead >= 0xc2 && lead <= 0xdf)
		{
			cp = lead & 0x1f;
			len = 2;
		}
		else if (lead >= 0xe0 && lead <= 0xef)
		{
			cp = lead & 0x0f;
			len = 3;
			if (lead == 0xe0)
				low = 0xa0;    // no overlong form
			else if (lead == 0xed)
				high = 0x9f;   // no surrogate
		}
		else if (lead >= 0xf0 && lead <= 0xf4)
		{
			cp = lead & 0x07;
			len = 4;
			if (lead == 0xf0)
				low = 0x90;    // no overlong form
			else if (lead == 0xf4)
				high = 0x8f;   // nothing past U+10FFFF
		}
		else
		{
			// A continuation byte on its own, or a byte that starts nothing.
			out += '?';
			++i;
			continue;
		}

		size_t got = 1;
		for (; got < len && i + got < n; ++got)
		{
			const unsigned char c = (unsigned char) utf8[i + got];
			if (c < (got == 1 ? low : 0x80) || c > (got == 1 ? high : 0xbf))
				break;
			cp = (cp << 6) | (c & 0x3f);
		}
		i += got;
		// A sequence cut short stands for one character it cannot name.
		if (got < len)
		{
			out += '?';
			continue;
		}
		if (cp < 0x20 || (cp >= 0x7f && cp < 0xa0))
			continue;
		out += cp <= 0xff ? (char) cp : '?';
	}
	return out;
}

void listEntries(const satipmatch::Catalog &c, const std::vector<ListSource> &in,
                 std::vector<ListEntry> &out, ListCount &count)
{
	ListCount n = { 0, 0, 0, 0, 0, 0 };
	const std::map<int16_t, int> sources = sourceNumbers(c.sats);
	std::vector<Row> rows;
	for (size_t i = 0; i < in.size(); ++i)
	{
		const ListSource &s = in[i];
		const ServiceKind kind = serviceKind(s.real_type);
		if (kind == KindOther)
		{
			++n.other_type;
			continue;
		}
		if (s.scrambled)
		{
			++n.scrambled;
			continue;
		}
		if (!fullSet(s))
		{
			++n.no_pids;
			continue;
		}
		if (s.entry >= c.entries.size())
		{
			++n.ambiguous;
			continue;
		}
		const satipmatch::Known &k = c.entries[s.entry].known;
		const std::map<int16_t, int>::const_iterator src = sources.find(k.position);
		if (src == sources.end())
		{
			++n.no_src;
			continue;
		}
		const std::vector<uint16_t> pids = linePids(s, kind);
		const std::string query = lineQuery(src->second, k, pids);
		if (!readsBack(c, query, pids, s.entry))
		{
			++n.ambiguous;
			continue;
		}
		Row r;
		r.kind = kind;
		r.number = s.number > 0 ? s.number : 0;
		r.key = lowered(s.name);
		r.id = s.id;
		r.entry.name = lineName(s);
		r.entry.query = query;
		rows.push_back(r);
		++n.taken;
	}
	std::sort(rows.begin(), rows.end(), before);

	out.clear();
	out.reserve(rows.size());
	for (size_t i = 0; i < rows.size(); ++i)
		out.push_back(rows[i].entry);
	count = n;
}

std::string m3u(const std::vector<ListEntry> &entries, const std::string &base)
{
	size_t size = 8;
	for (size_t i = 0; i < entries.size(); ++i)
		size += 24 + entries[i].name.size() + base.size() + entries[i].query.size();
	std::string out;
	out.reserve(size);
	out += "#EXTM3U\n";
	char number[16];
	for (size_t i = 0; i < entries.size(); ++i)
	{
		snprintf(number, sizeof(number), "%u", (unsigned) (i + 1));
		out += "#EXTINF:0,";
		out += number;
		out += ". ";
		out += entries[i].name;
		out += '\n';
		out += base;
		out += '?';
		out += entries[i].query;
		out += '\n';
	}
	return out;
}

}
