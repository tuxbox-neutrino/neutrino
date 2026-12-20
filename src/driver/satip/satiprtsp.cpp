/*
 * satiprtsp.cpp - RTSP requests of a SAT>IP client, and the answers
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, RTSP)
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

#include "satiprtsp.h"

#include <cstdio>
#include <cstring>

#include <strings.h>

namespace satip
{

namespace
{

const int kMinPort = 1024;
const int kMaxPort = 65535;

std::string trim(const std::string &s)
{
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t'))
		++a;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t'))
		--b;
	return s.substr(a, b - a);
}

/* A decimal number of at most 9 digits, -1 for anything else. */
int number(const std::string &s)
{
	if (s.empty() || s.size() > 9)
		return -1;
	int n = 0;
	for (size_t i = 0; i < s.size(); ++i)
	{
		if (s[i] < '0' || s[i] > '9')
			return -1;
		n = n * 10 + (s[i] - '0');
	}
	return n;
}

bool nameIs(const std::string &name, const char *want)
{
	return strcasecmp(name.c_str(), want) == 0;
}

/* Whether a comma-separated list of tokens, as in a Connection header,
   holds want as a whole token, in any case. */
bool hasToken(const std::string &list, const char *want)
{
	size_t start = 0;
	while (start <= list.size())
	{
		size_t end = list.find(',', start);
		if (end == std::string::npos)
			end = list.size();
		if (nameIs(trim(list.substr(start, end - start)), want))
			return true;
		start = end + 1;
	}
	return false;
}

/* What a client calls itself, from the value of its header as the lines of
   a request are read: no control character but a tab is left in it. */
std::string agentOf(const std::string &value)
{
	std::string out = value.substr(0, kMaxAgent);
	for (size_t i = 0; i < out.size(); ++i)
	{
		const unsigned char c = (unsigned char) out[i];
		if (c < 0x20 || c > 0x7e)
			out[i] = '?';
	}
	return out;
}

void split(const std::string &s, char sep, std::vector<std::string> &out)
{
	size_t at = 0;
	for (;;)
	{
		const size_t end = s.find(sep, at);
		if (end == std::string::npos)
		{
			out.push_back(s.substr(at));
			return;
		}
		out.push_back(s.substr(at, end - at));
		at = end + 1;
	}
}

void readTransport(const std::string &value, Request &out)
{
	std::vector<std::string> part;
	split(value, ';', part);
	for (size_t i = 0; i < part.size(); ++i)
		part[i] = trim(part[i]);

	out.transport = BadTransport;
	if (strcasecmp(part[0].c_str(), "RTP/AVP/TCP") == 0)
	{
		out.transport = Tcp;
		return;
	}
	if (strcasecmp(part[0].c_str(), "RTP/AVP") != 0 && strcasecmp(part[0].c_str(), "RTP/AVP/UDP") != 0)
		return;

	bool unicast = false;
	int rtp = -1, rtcp = -1;
	for (size_t i = 1; i < part.size(); ++i)
	{
		if (strcasecmp(part[i].c_str(), "unicast") == 0)
			unicast = true;
		else if (strncasecmp(part[i].c_str(), "client_port=", 12) == 0)
		{
			const std::string ports = part[i].substr(12);
			const size_t dash = ports.find('-');
			if (dash == std::string::npos)
				return;
			rtp = number(ports.substr(0, dash));
			rtcp = number(ports.substr(dash + 1));
		}
	}
	if (!unicast || rtp < kMinPort || rtcp > kMaxPort || rtcp != rtp + 1)
		return;
	out.transport = Udp;
	out.port_rtp = rtp;
	out.port_rtcp = rtcp;
}

Method methodOf(const std::string &word)
{
	if (word == "OPTIONS")
		return Options;
	if (word == "DESCRIBE")
		return Describe;
	if (word == "SETUP")
		return Setup;
	if (word == "PLAY")
		return Play;
	if (word == "TEARDOWN")
		return Teardown;
	return Other;
}

const char *reason(int status)
{
	switch (status)
	{
		case 200: return "OK";
		case 400: return "Bad Request";
		case 403: return "Forbidden";
		case 404: return "Not Found";
		case 406: return "Not Acceptable";
		case 414: return "Request-URI Too Long";
		case 454: return "Session Not Found";
		case 455: return "Method Not Valid in This State";
		case 461: return "Unsupported Transport";
		case 501: return "Not Implemented";
		case 503: return "Service Unavailable";
		default:  return "Error";
	}
}

}

Read readRequest(const char *buf, size_t len, Request &out, size_t &used)
{
	used = 0;
	if (len == 0)
		return NeedMore;

	/* Interleaved data of the client: '$', a channel, two bytes of length. */
	if (buf[0] == '$')
	{
		if (len < 4)
			return NeedMore;
		const size_t whole = 4 + (((size_t) (unsigned char) buf[2] << 8) | (unsigned char) buf[3]);
		if (whole > kMaxRequest)
			return TooLong;
		if (len < whole)
			return NeedMore;
		used = whole;
		return Skip;
	}

	/* Empty lines between two requests, each a line feed with or without
	   a carriage return before it. A carriage return at the end of what
	   has come waits for its other half. */
	if (buf[0] == '\r' || buf[0] == '\n')
	{
		size_t n = 0;
		while (n < len && (buf[n] == '\r' || buf[n] == '\n'))
		{
			if (buf[n] == '\n')
				++n;
			else if (n + 1 == len)
				break;
			else if (buf[n + 1] != '\n')
				return Bad;
			else
				n += 2;
		}
		if (n == 0)
			return NeedMore;
		used = n;
		return Skip;
	}

	/* The head ends with an empty line. */
	const size_t scan = len < kMaxRequest ? len : kMaxRequest;
	size_t head = 0;
	std::vector<std::string> line;
	size_t start = 0;
	for (size_t i = 0; i < scan && head == 0; ++i)
	{
		const unsigned char c = (unsigned char) buf[i];
		if (c == '\n')
		{
			size_t end = i;
			if (end > start && buf[end - 1] == '\r')
				--end;
			if (end == start)
				head = i + 1;
			else
				line.push_back(std::string(buf + start, end - start));
			start = i + 1;
		}
		else if (c == '\r')
		{
			// only as the first half of a line end
			if (i + 1 < scan && buf[i + 1] != '\n')
				return Bad;
		}
		else if (c != '\t' && (c < 0x20 || c == 0x7f))
			return Bad;
	}
	if (head == 0)
		return len >= kMaxRequest ? TooLong : NeedMore;
	if (line.empty() || line.size() > (size_t) kMaxHeaders + 1)
		return Bad;

	/* METHOD SP URI SP RTSP/1.0, or GET SP PATH SP HTTP/1.0 or HTTP/1.1 */
	const std::string &first = line[0];
	const size_t sp1 = first.find(' ');
	const size_t sp2 = sp1 == std::string::npos ? sp1 : first.find(' ', sp1 + 1);
	if (sp1 == std::string::npos || sp2 == std::string::npos || sp1 == 0 || sp2 == sp1 + 1)
		return Bad;
	const std::string word = first.substr(0, sp1);
	const std::string version = first.substr(sp2 + 1);
	const bool http = version == "HTTP/1.0" || version == "HTTP/1.1";
	if (http ? word != "GET" : version != "RTSP/1.0")
		return Bad;

	out.method = http ? HttpGet : methodOf(word);
	out.uri = first.substr(sp1 + 1, sp2 - sp1 - 1);
	out.cseq = http ? 0 : -1;
	out.session.clear();
	out.has_session = false;
	out.close = false;
	out.transport = NoTransport;
	out.port_rtp = 0;
	out.port_rtcp = 0;
	out.accept.clear();
	out.agent.clear();

	/* Each of these at most once: with two of one, which of them counts
	   is not for this side to pick. An HTTP request has the first two,
	   one of the server's own protocol all but the second. */
	static const char *const kOnce[] = { "Content-Length", "Host", "CSeq", "Session", "Transport" };
	bool had[5] = { false, false, false, false, false };
	bool had_agent = false;
	size_t body = 0;
	for (size_t i = 1; i < line.size(); ++i)
	{
		const size_t colon = line[i].find(':');
		if (colon == std::string::npos || colon == 0)
			return Bad;
		const std::string name = trim(line[i].substr(0, colon));
		const std::string value = trim(line[i].substr(colon + 1));
		for (size_t k = 0; k < 5; ++k)
		{
			// The first in both, the second in HTTP alone, the rest in the server's own protocol alone.
			if (k != 0 && (k == 1) != http)
				continue;
			if (!nameIs(name, kOnce[k]))
				continue;
			if (had[k])
				return Bad;
			had[k] = true;
		}
		// A body in a coding ends where this side cannot tell.
		if (http && nameIs(name, "Transfer-Encoding"))
			return Bad;
		if (nameIs(name, "Accept"))
			out.accept += (out.accept.empty() ? "" : ", ") + value;
		else if (nameIs(name, "User-Agent"))
		{
			if (!had_agent)
				out.agent = agentOf(value);
			had_agent = true;
		}
		else if (nameIs(name, "Connection"))
		{
			if (hasToken(value, "close"))
				out.close = true;
		}
		else if (nameIs(name, "Content-Length"))
		{
			const int n = number(value);
			if (n < 0)
				return Bad;
			body = (size_t) n;
		}
		else if (http)
			continue;
		else if (nameIs(name, "CSeq"))
		{
			out.cseq = number(value);
			if (out.cseq < 0)
				return Bad;
		}
		else if (nameIs(name, "Session"))
		{
			out.session = trim(value.substr(0, value.find(';')));
			out.has_session = true;
		}
		else if (nameIs(name, "Transport"))
			readTransport(value, out);
	}
	if (out.cseq < 0)
		return Bad;
	// HTTP/1.1 does not do without the name of the host.
	if (version == "HTTP/1.1" && !had[1])
		return Bad;

	if (head + body > kMaxRequest)
		return TooLong;
	if (len < head + body)
		return NeedMore;
	used = head + body;
	return Got;
}

bool httpRequestLine(const char *buf, size_t len)
{
	size_t end = 0;
	while (end < len && buf[end] != '\n')
		++end;
	if (end > 0 && buf[end - 1] == '\r')
		--end;
	// Blanks behind the last word are not part of it.
	while (end > 0 && (buf[end - 1] == ' ' || buf[end - 1] == '\t'))
		--end;
	size_t word = end;
	while (word > 0 && buf[word - 1] != ' ')
		--word;
	return word > 0 && end - word >= 5 && memcmp(buf + word, "HTTP/", 5) == 0;
}

std::string rtspBase(const std::string &address, int port)
{
	if (port == 554)
		return "rtsp://" + address + "/";
	char number[16];
	snprintf(number, sizeof(number), ":%d", port);
	return "rtsp://" + address + number + "/";
}

std::string response(int status, int cseq, const Headers &headers, const std::string &body)
{
	char first[96];
	snprintf(first, sizeof(first), "RTSP/1.0 %d %s\r\nCSeq: %d\r\n", status, reason(status), cseq);
	std::string r(first);
	for (size_t i = 0; i < headers.size(); ++i)
		r += headers[i].first + ": " + headers[i].second + "\r\n";
	if (!body.empty())
	{
		char length[40];
		snprintf(length, sizeof(length), "Content-Length: %u\r\n", (unsigned) body.size());
		r += length;
	}
	r += "\r\n";
	return r + body;
}

}
