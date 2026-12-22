/*
 * satipssdp.cpp - the SSDP messages of a SAT>IP server and when they are due
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, SSDP messages)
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
#include <time.h>

#include "satipssdp.h"

namespace satip
{

const char kSsdpGroup[] = "239.255.255.250";

namespace
{

const char kDeviceType[] = "urn:ses-com:device:SatIPServer:1";
const char kRootDevice[] = "upnp:rootdevice";
const char kGroup[] = "239.255.255.250:1900";
/* How long a client keeps what a message says, in seconds. */
const int kMaxAge = 1800;

std::string number(unsigned n)
{
	char text[16];
	snprintf(text, sizeof(text), "%u", n);
	return text;
}

/* What a message announces or answers for, and the name that is unique to
   this device with it. */
void names(const Identity &id, int which, std::string &target, std::string &usn)
{
	const std::string uuid = "uuid:" + id.uuid;
	switch (which)
	{
	case SsdpRoot:
		target = kRootDevice;
		usn = uuid + "::" + kRootDevice;
		break;
	case SsdpUuid:
		target = uuid;
		usn = uuid;
		break;
	default:
		target = kDeviceType;
		usn = uuid + "::" + kDeviceType;
		break;
	}
}

std::string ids(const Identity &id)
{
	return "BOOTID.UPNP.ORG: " + number(id.boot_id) + "\r\nCONFIGID.UPNP.ORG: " + number(id.config_id) + "\r\n";
}

char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
}

bool blank(char c)
{
	return c == ' ' || c == '\t';
}

/* A character the name of a header is made of. */
bool nameChar(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c != '\0' && strchr("!#$%&'*+-.^_`|~", c) != NULL);
}

/* The start line of a datagram, and those from there to the empty one that
   ends the headers. */
bool linesOf(const char *buf, size_t len, std::string &start, std::vector<std::string> &lines)
{
	if (!buf || len == 0 || len > kMaxSsdp)
		return false;
	// To its last byte: no control character but the tab, and CR and LF only as a pair.
	for (size_t i = 0; i < len; ++i)
	{
		const unsigned char c = (unsigned char) buf[i];
		if (c == '\r')
		{
			if (i + 1 == len || buf[i + 1] != '\n')
				return false;
		}
		else if (c == '\n')
		{
			if (i == 0 || buf[i - 1] != '\r')
				return false;
		}
		else if (c != '\t' && (c < 0x20 || c == 0x7f))
			return false;
	}

	const std::string text(buf, len);
	const size_t end = text.find("\r\n\r\n");
	if (end == std::string::npos)
		return false;
	const size_t first = text.find("\r\n");
	start = text.substr(0, first);
	for (size_t at = first + 2; at < end + 2;)
	{
		const size_t stop = text.find("\r\n", at);
		lines.push_back(text.substr(at, stop - at));
		at = stop + 2;
	}
	return true;
}

bool isHeader(const std::string &line)
{
	const size_t colon = line.find(':');
	if (colon == std::string::npos || colon == 0)
		return false;
	for (size_t i = 0; i < colon; ++i)
		if (!nameChar(line[i]))
			return false;
	return true;
}

/* The value of the one line that has the header name. False: there is none,
   or more than one. */
bool onlyValue(const std::vector<std::string> &lines, const char *name, std::string &value)
{
	int had = 0;
	for (size_t i = 0; i < lines.size(); ++i)
		had += headerValue(lines[i], name, value);
	return had == 1;
}

}

bool headerValue(const std::string &line, const char *name, std::string &value)
{
	const size_t n = strlen(name);
	if (line.size() <= n || line[n] != ':')
		return false;
	for (size_t i = 0; i < n; ++i)
		if (lower(line[i]) != lower(name[i]))
			return false;
	size_t from = n + 1, to = line.size();
	while (from < to && blank(line[from]))
		++from;
	while (to > from && blank(line[to - 1]))
		--to;
	value = line.substr(from, to - from);
	return true;
}

bool readSsdp(const char *buf, size_t len, SsdpIn &out)
{
	out.kind = SsdpOther;
	out.discover = false;
	out.st.clear();
	std::string start;
	std::vector<std::string> lines;
	if (!linesOf(buf, len, start, lines))
		return false;
	if (start == "M-SEARCH * HTTP/1.1")
		out.kind = SsdpSearch;
	else if (start == "NOTIFY * HTTP/1.1")
		out.kind = SsdpNotify;
	else if (start.compare(0, 9, "HTTP/1.1 ") == 0)
		out.kind = SsdpOther;
	else
		return false;
	if (out.kind != SsdpSearch)
		return true;

	/* Every line up to the empty one a header, and the two that decide
	   the answer at most once: with two of one, which of them counts is
	   not for this side to pick. */
	bool had_man = false, had_st = false;
	for (size_t i = 0; i < lines.size(); ++i)
	{
		if (!isHeader(lines[i]))
			return false;
		std::string value;
		if (headerValue(lines[i], "MAN", value))
		{
			if (had_man)
				return false;
			had_man = true;
			out.discover = value == "\"ssdp:discover\"";
		}
		else if (headerValue(lines[i], "ST", value))
		{
			if (had_st)
				return false;
			had_st = true;
			out.st = value;
		}
	}
	return true;
}

std::string notify(const Identity &id, int which, bool alive, const std::string &location)
{
	std::string target, usn;
	names(id, which, target, usn);
	std::string m = "NOTIFY * HTTP/1.1\r\nHOST: ";
	m += kGroup;
	m += "\r\n";
	if (alive)
		m += "CACHE-CONTROL: max-age=" + number(kMaxAge) + "\r\nLOCATION: " + location + "\r\n";
	m += "NT: " + target + "\r\nNTS: " + (alive ? "ssdp:alive" : "ssdp:byebye") + "\r\n";
	if (alive)
		m += "SERVER: " + id.server + "\r\n";
	m += "USN: " + usn + "\r\n" + ids(id) + "\r\n";
	return m;
}

std::string searchAnswer(const Identity &id, int which, const std::string &location, const std::string &date)
{
	std::string target, usn;
	names(id, which, target, usn);
	return "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=" + number(kMaxAge) + "\r\nDATE: " + date +
	       "\r\nEXT:\r\nLOCATION: " + location + "\r\nSERVER: " + id.server + "\r\nST: " + target +
	       "\r\nUSN: " + usn + "\r\n" + ids(id) + "\r\n";
}

std::string searchRequest(int mx)
{
	return std::string("M-SEARCH * HTTP/1.1\r\nHOST: ") + kGroup + "\r\nMAN: \"ssdp:discover\"\r\nMX: " +
	       number((unsigned) mx) + "\r\nST: " + kDeviceType + "\r\n\r\n";
}

bool readAnswer(const char *buf, size_t len, SsdpAnswer &out)
{
	out.location.clear();
	out.usn.clear();
	std::string start, st;
	std::vector<std::string> lines;
	if (!linesOf(buf, len, start, lines) || (start != "HTTP/1.1 200" && start.compare(0, 13, "HTTP/1.1 200 ") != 0))
		return false;
	for (size_t i = 0; i < lines.size(); ++i)
		if (!isHeader(lines[i]))
			return false;
	if (!onlyValue(lines, "ST", st) || st != kDeviceType)
		return false;
	if (!onlyValue(lines, "USN", out.usn))
		out.usn.clear();
	return onlyValue(lines, "LOCATION", out.location) && !out.location.empty();
}

void answersFor(const Identity &id, const std::string &st, std::vector<int> &which)
{
	which.clear();
	if (st == "ssdp:all")
	{
		for (int i = 0; i < kSsdpNames; ++i)
			which.push_back(i);
		return;
	}
	for (int i = 0; i < kSsdpNames; ++i)
	{
		std::string target, usn;
		names(id, i, target, usn);
		if (st == target)
			which.push_back(i);
	}
}

Announcer::Announcer() : on(false), heard(false), byebye(false), start_rounds(0), next_ms(0), first(0)
{
	for (unsigned i = 0; i < kAnswersPerSecond; ++i)
	{
		sent_ms[i] = 0;
		sent[i] = false;
	}
}

void Announcer::set(bool want, int64_t now_ms)
{
	if (want == on)
		return;
	on = want;
	if (on)
	{
		start_rounds = 2;
		next_ms = now_ms;
	}
	else
		end();
}

void Announcer::renew(int64_t now_ms)
{
	if (!on)
		return;
	end();
	start_rounds = 2;
	next_ms = now_ms;
}

/* What the network has heard is taken back; an announcement none of whose
   rounds went out has left nothing there. */
void Announcer::end()
{
	if (heard)
		byebye = true;
	heard = false;
}

Announcer::Due Announcer::due(int64_t now_ms, unsigned next_s)
{
	if (byebye)
	{
		byebye = false;
		return ByebyeRound;
	}
	if (!on || now_ms < next_ms)
		return Nothing;
	if (start_rounds > 0)
		--start_rounds;
	// Named while nobody has heard the announcement, the round has the next a second after it.
	next_ms = now_ms + (start_rounds > 0 || !heard ? 1000 : (int64_t) next_s * 1000);
	return AliveRound;
}

void Announcer::wentOut()
{
	if (on)
		heard = true;
}

void Announcer::ifaceAdded(int64_t now_ms)
{
	start_rounds = 2;
	next_ms = now_ms;
}

/* The answers go out in the order they are allowed, so the entries from
   first on are the oldest: the new ones take their places when each of
   those is a second old. */
bool Announcer::mayAnswer(int64_t now_ms, unsigned datagrams)
{
	if (!on || !heard || datagrams > kAnswersPerSecond)
		return false;
	for (unsigned i = 0; i < datagrams; ++i)
	{
		const unsigned at = (first + i) % kAnswersPerSecond;
		if (sent[at] && now_ms - sent_ms[at] < 1000)
			return false;
	}
	for (unsigned i = 0; i < datagrams; ++i)
	{
		sent_ms[first] = now_ms;
		sent[first] = true;
		first = (first + 1) % kAnswersPerSecond;
	}
	return true;
}

std::string httpDate(time_t t)
{
	static const char *const days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
	static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
					      "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	struct tm tm;
	if (!gmtime_r(&t, &tm))
		return std::string();
	char text[40];
	snprintf(text, sizeof(text), "%s, %02d %s %04d %02d:%02d:%02d GMT", days[tm.tm_wday % 7], tm.tm_mday,
		 months[tm.tm_mon % 12], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
	return text;
}

}
