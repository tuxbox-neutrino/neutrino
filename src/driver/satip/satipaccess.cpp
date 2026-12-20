/*
 * satipaccess.cpp - which devices may borrow a tuner of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, access)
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

#include <stdio.h>
#include <string.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#include <algorithm>

#include "satipaccess.h"
#include "satipdesc.h"

namespace satip
{

namespace
{

const char kHead[] = "satip-access 1";
const char kClient[] = "client";

const size_t kNone = (size_t) -1;
/* The characters of the name a device gets from its User-Agent. */
const size_t kMaxAgentName = 24;
/* 2020-01-01 00:00:00 UTC; a clock that shows an earlier time is not set. */
const int64_t kFirstWallS = 1577836800;
/* Enough for any time a list holds, and no number past int64_t. */
const size_t kMaxSeenDigits = 18;

bool lowerHex(const std::string &s, size_t from, size_t n)
{
	if (s.size() < from + n)
		return false;
	for (size_t i = from; i < from + n; ++i)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return false;
	return true;
}

/* An IPv4 address as inet_ntop() writes it. */
bool dottedForm(const std::string &s)
{
	struct in_addr a;
	char back[INET_ADDRSTRLEN];
	return inet_pton(AF_INET, s.c_str(), &a) == 1 && inet_ntop(AF_INET, &a, back, sizeof(back)) &&
	       s == back;
}

/* s without control characters (up to U+001F, U+007F to U+009F) and bytes
   that begin no character, cut to kMaxName bytes at a whole character. */
std::string cleanName(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size();)
	{
		const size_t n = utf8Char(s, i);
		if (n == 0)
		{
			++i;
			continue;
		}
		const unsigned char c = (unsigned char) s[i];
		const bool control = n == 1 ? (c < 0x20 || c == 0x7f)
					    : (n == 2 && c == 0xc2 && (unsigned char) s[i + 1] < 0xa0);
		if (!control)
		{
			if (out.size() + n > kMaxName)
				break;
			out.append(s, i, n);
		}
		i += n;
	}
	return out;
}

/* A time in seconds as the list writes it: decimal digits, no sign and no
   leading zero. 0 or a time a set clock shows. */
bool readSeen(const std::string &s, int64_t &out)
{
	if (s.empty() || s.size() > kMaxSeenDigits || (s.size() > 1 && s[0] == '0'))
		return false;
	int64_t n = 0;
	for (size_t i = 0; i < s.size(); ++i)
	{
		if (s[i] < '0' || s[i] > '9')
			return false;
		n = n * 10 + (s[i] - '0');
	}
	if (n != 0 && n < kFirstWallS)
		return false;
	out = n;
	return true;
}

void split(const std::string &line, char sep, std::vector<std::string> &out)
{
	out.clear();
	size_t at = 0;
	for (;;)
	{
		const size_t end = line.find(sep, at);
		if (end == std::string::npos)
		{
			out.push_back(line.substr(at));
			return;
		}
		out.push_back(line.substr(at, end - at));
		at = end + 1;
	}
}

/* An entry from the fields of a client line. False: a field is not right. */
bool readEntry(const std::vector<std::string> &f, AccessEntry &e)
{
	if (f.size() != 7 || !keyForm(f[1]) || f[2].size() != 1 || (f[3] != "0" && f[3] != "1" && f[3] != "2") ||
	    !readSeen(f[4], e.seen_s) || !dottedForm(f[5]) || cleanName(f[6]) != f[6])
		return false;
	switch (f[2][0])
	{
	case 'a': e.decision = Allowed;   break;
	case 'b': e.decision = Blocked;   break;
	case 'u': e.decision = Undecided; break;
	default:  return false;
	}
	e.key = f[1];
	// A question that was only being prepared was not put.
	e.asked = f[3] == "1";
	e.addr = f[5];
	e.name = f[6];
	return true;
}

char decisionCode(Decision d)
{
	return d == Allowed ? 'a' : d == Blocked ? 'b' : 'u';
}

}

Peer::Peer() : has_hw(false)
{
	memset(mac, 0, sizeof(mac));
	addr.s_addr = 0;
}

bool seenTime(int64_t seen_s, struct tm &out)
{
	const time_t when = (time_t) seen_s;
	// Not where the number does not fit the clock, nor where its year fits no date.
	return seen_s > 0 && (int64_t) when == seen_s && localtime_r(&when, &out) != NULL;
}

std::string peerKey(const Peer &p)
{
	if (p.has_hw)
	{
		char key[32];
		snprintf(key, sizeof(key), "hw:%02x%02x%02x%02x%02x%02x", p.mac[0], p.mac[1], p.mac[2], p.mac[3],
			 p.mac[4], p.mac[5]);
		return key;
	}
	char addr[INET_ADDRSTRLEN];
	if (!inet_ntop(AF_INET, &p.addr, addr, sizeof(addr)))
		return "";
	return std::string("ip:") + addr;
}

bool keyForm(const std::string &key)
{
	if (key.compare(0, 3, "hw:") == 0)
		return key.size() == 15 && lowerHex(key, 3, 12);
	if (key.compare(0, 3, "ip:") == 0)
		return dottedForm(key.substr(3));
	return false;
}

bool mayLend(const AccessRules &r, const std::string &key)
{
	if (r.blocked.count(key))
		return false;
	return r.mode == AccessAll || r.allowed.count(key);
}

std::string nameFrom(const std::string &agent)
{
	std::string out;
	for (size_t i = 0; i < agent.size() && out.size() < kMaxAgentName; ++i)
	{
		const unsigned char c = (unsigned char) agent[i];
		// A space, '/', '(' and every byte that is no printable ASCII end the name.
		if (c <= 0x20 || c >= 0x7f || c == '/' || c == '(')
			break;
		out += (char) c;
	}
	return out;
}

AccessList::AccessList()
	: urgent(false), background(false), tried(false), tried_s(0), asked_any(false), asked_s(0)
{
}

bool AccessList::read(const std::string &text, unsigned &skipped)
{
	skipped = 0;
	list.clear();
	track.clear();
	others.clear();
	preparing.clear();
	urgent = background = false;
	if (text.size() > kMaxAccessFile)
		return false;
	bool head = false;
	std::vector<std::string> fields;
	size_t at = 0;
	while (at < text.size())
	{
		size_t end = text.find('\n', at);
		if (end == std::string::npos)
			end = text.size();
		const std::string line = text.substr(at, end - at);
		at = end + 1;
		if (!head)
		{
			if (line != kHead)
				return false;
			head = true;
			continue;
		}
		split(line, '\t', fields);
		if (fields[0] != kClient)
		{
			others.push_back(line);
			continue;
		}
		AccessEntry e;
		if (!readEntry(fields, e) || find(e.key) != kNone || list.size() >= kMaxEntries ||
		    (e.decision == Undecided && undecided() >= kMaxUndecided))
		{
			++skipped;
			continue;
		}
		list.push_back(e);
		Track &t = track[e.key];
		t.filed_s = e.seen_s;
	}
	return head;
}

std::string AccessList::write() const
{
	std::string text = std::string(kHead) + "\n";
	for (size_t i = 0; i < list.size(); ++i)
	{
		const AccessEntry &e = list[i];
		char seen[24];
		snprintf(seen, sizeof(seen), "%lld", (long long) e.seen_s);
		text += std::string(kClient) + "\t" + e.key + "\t" + decisionCode(e.decision) + "\t" +
			(!e.asked ? "0" : e.key == preparing ? "2" : "1") + "\t" + seen + "\t" + e.addr + "\t" +
			e.name + "\n";
	}
	// The entries come first; lines of another kind as long as the text stays within its size.
	for (size_t i = 0; i < others.size(); ++i)
	{
		if (text.size() + others[i].size() + 1 > kMaxAccessFile)
			break;
		text += others[i] + "\n";
	}
	return text;
}

void AccessList::seen(const std::string &key, const std::string &addr, const std::string &agent,
		      int64_t refused_mono_s, int64_t wall_s)
{
	// What the list could not write and read back is not taken.
	if (!keyForm(key) || !dottedForm(addr))
		return;
	size_t at = find(key);
	if (at == kNone)
	{
		if (!makeRoom())
			return;
		AccessEntry e;
		e.key = key;
		e.name = nameFrom(agent);
		e.decision = Undecided;
		e.asked = false;
		e.seen_s = 0;
		list.insert(list.begin(), e);
		track[key] = Track();
		background = true;
		at = 0;
	}
	// Last heard of first.
	std::rotate(list.begin(), list.begin() + at, list.begin() + at + 1);
	AccessEntry &e = list[0];
	Track &t = track[key];
	e.addr = addr;
	if (refused_mono_s >= 0 && refused_mono_s > t.refused_s)
		t.refused_s = refused_mono_s;
	if (wall_s >= kFirstWallS)
	{
		e.seen_s = wall_s;
		if (t.filed_s == 0 || wall_s - t.filed_s > kSeenStepS)
			background = true;
	}
}

bool AccessList::decide(const std::string &key, Decision d)
{
	const size_t at = find(key);
	if (at == kNone || (d != Undecided && d != Allowed && d != Blocked))
		return false;
	AccessEntry &e = list[at];
	if (d == Undecided)
	{
		if (e.decision == Undecided && !e.asked)
			return false;
		if (e.decision != Undecided && !roomToWait())
			return false;
		e.asked = false;
	}
	else if (e.decision == d)
		return false;
	e.decision = d;
	if (preparing == key)
	{
		// The question was not put.
		preparing.clear();
		e.asked = false;
	}
	urgent = true;
	return true;
}

bool AccessList::rename(const std::string &key, const std::string &name)
{
	const size_t at = find(key);
	if (at == kNone)
		return false;
	const std::string clean = cleanName(name);
	if (clean == list[at].name)
		return false;
	list[at].name = clean;
	urgent = true;
	return true;
}

bool AccessList::remove(const std::string &key)
{
	const size_t at = find(key);
	if (at == kNone)
		return false;
	list.erase(list.begin() + at);
	track.erase(key);
	if (preparing == key)
		preparing.clear();
	urgent = true;
	return true;
}

const std::vector<AccessEntry> &AccessList::entries() const
{
	return list;
}

bool AccessList::full() const
{
	return (list.size() >= kMaxEntries || undecided() >= kMaxUndecided) && victim() == kNone;
}

bool AccessList::roomToWait() const
{
	return undecided() < kMaxUndecided;
}

void AccessList::rules(AccessMode mode, AccessRules &out) const
{
	out.mode = mode;
	out.allowed.clear();
	out.blocked.clear();
	for (size_t i = 0; i < list.size(); ++i)
	{
		if (list[i].decision == Allowed)
			out.allowed.insert(list[i].key);
		else if (list[i].decision == Blocked)
			out.blocked.insert(list[i].key);
	}
}

bool AccessList::question(int64_t mono_s, AccessEntry &out) const
{
	if (asked_any && mono_s - asked_s < kAskGapS)
		return false;
	size_t best = kNone;
	int64_t best_s = 0;
	for (size_t i = 0; i < list.size(); ++i)
	{
		const AccessEntry &e = list[i];
		if (e.decision != Undecided || e.asked)
			continue;
		const std::map<std::string, Track>::const_iterator t = track.find(e.key);
		if (t == track.end() || t->second.refused_s < 0 || mono_s - t->second.refused_s > kAskFreshS)
			continue;
		if (best == kNone || t->second.refused_s < best_s)
		{
			best = i;
			best_s = t->second.refused_s;
		}
	}
	if (best == kNone)
		return false;
	out = list[best];
	return true;
}

void AccessList::asking(const std::string &key, int64_t mono_s)
{
	const size_t at = find(key);
	if (at == kNone)
		return;
	list[at].asked = true;
	preparing = key;
	asked_any = true;
	asked_s = mono_s;
	urgent = true;
}

bool AccessList::fresh(const std::string &key, int64_t mono_s) const
{
	if (key.empty() || preparing != key || find(key) == kNone)
		return false;
	const std::map<std::string, Track>::const_iterator t = track.find(key);
	return t != track.end() && t->second.refused_s >= 0 && mono_s - t->second.refused_s <= kAskFreshS;
}

bool AccessList::showing(const std::string &key, int64_t mono_s)
{
	if (!fresh(key, mono_s))
		return false;
	preparing.clear();
	asked_s = mono_s;
	urgent = true;
	return true;
}

void AccessList::unasked(const std::string &key)
{
	const size_t at = find(key);
	if (key.empty() || preparing != key || at == kNone)
		return;
	preparing.clear();
	list[at].asked = false;
	background = true;
}

bool AccessList::storeDue(int64_t mono_s) const
{
	return urgent || (background && (!tried || mono_s - tried_s >= kStoreGapS));
}

bool AccessList::storePending() const
{
	return urgent || background;
}

void AccessList::stored(int64_t mono_s, bool ok)
{
	tried = true;
	tried_s = mono_s;
	if (ok)
	{
		urgent = background = false;
		for (size_t i = 0; i < list.size(); ++i)
			track[list[i].key].filed_s = list[i].seen_s;
		return;
	}
	if (urgent)
	{
		urgent = false;
		background = true;
	}
}

size_t AccessList::find(const std::string &key) const
{
	for (size_t i = 0; i < list.size(); ++i)
		if (list[i].key == key)
			return i;
	return kNone;
}

size_t AccessList::undecided() const
{
	size_t n = 0;
	for (size_t i = 0; i < list.size(); ++i)
		if (list[i].decision == Undecided)
			++n;
	return n;
}

size_t AccessList::victim() const
{
	for (size_t i = list.size(); i-- > 0;)
		if (list[i].decision == Undecided && !list[i].asked)
			return i;
	return kNone;
}

bool AccessList::makeRoom()
{
	if (list.size() < kMaxEntries && undecided() < kMaxUndecided)
		return true;
	const size_t at = victim();
	if (at == kNone)
		return false;
	track.erase(list[at].key);
	list.erase(list.begin() + at);
	return true;
}

}
