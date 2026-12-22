/*
 * satipfind.cpp - the SAT>IP servers in the home network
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

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#include <algorithm>

#include <driver/satip/satipask.h>
#include <driver/satip/satipdesc.h>
#include <driver/satip/satipfind.h>
#include <driver/satip/satipnet.h>
#include <driver/satip/satiprtp.h>
#include <driver/signalhold.h>
#include <system/set_threadname.h>

namespace satip
{

namespace
{

const size_t kMaxHead = 4096;
const size_t kMaxBody = 65536;
const size_t kMaxPath = 1024;
const size_t kMaxName = 64;
const int kMaxDatagrams = 64;
/* The seconds over which the servers are to spread their answers. */
const int kSpread = 2;
const int kTtl = 2;

bool digits(const std::string &s, size_t max)
{
	return !s.empty() && s.size() <= max && s.find_first_not_of("0123456789") == std::string::npos;
}

/* The port text says, 0 for none. */
int portOf(const std::string &text)
{
	const int port = digits(text, 5) ? atoi(text.c_str()) : 0;
	return port < 65536 ? port : 0;
}

std::string trimmed(const std::string &s)
{
	const size_t from = s.find_first_not_of(' ');
	return from == std::string::npos ? "" : s.substr(from, s.find_last_not_of(' ') + 1 - from);
}

/* A text of the description to show or compare: its white space as blanks
   and none around it, without other control characters and bytes that are no
   UTF-8 character, in fewer than kMaxName bytes. */
std::string plain(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size();)
	{
		const unsigned char c = (unsigned char) s[i];
		const size_t n = utf8Char(s, i);
		if (c == '\t' || c == '\n' || c == '\r')
			out += ' ';
		// U+0080 to U+009F are control characters as well.
		else if (c >= 0x20 && c != 0x7f && !(c == 0xc2 && n == 2 && (unsigned char) s[i + 1] < 0xa0))
			out.append(s, i, n);
		i += n ? n : 1;
	}
	out = trimmed(out);
	size_t end = 0;
	for (size_t n; end < out.size() && end + (n = utf8Char(out, end)) < kMaxName;)
		end += n;
	return trimmed(out.substr(0, end));
}

/* The bytes of a character. What is no character comes out as bytes that
   plain() leaves out. */
std::string utf8Of(unsigned long code)
{
	std::string s;
	if (code < 0x80)
		return std::string(1, (char) code);
	if (code > 0x10ffff)
		return s;
	if (code < 0x800)
		s += (char) (0xc0 | code >> 6);
	else
	{
		if (code < 0x10000)
			s += (char) (0xe0 | code >> 12);
		else
		{
			s += (char) (0xf0 | code >> 18);
			s += (char) (0x80 | (code >> 12 & 0x3f));
		}
		s += (char) (0x80 | (code >> 6 & 0x3f));
	}
	s += (char) (0x80 | (code & 0x3f));
	return s;
}

/* Text between two tags with its references resolved. An unknown one stays
   as it is. */
std::string resolved(const std::string &s)
{
	static const struct { const char *name; char c; } kNamed[] = {
		{ "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }
	};
	std::string out;
	for (size_t i = 0; i < s.size(); ++i)
	{
		const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
		const std::string name = end == std::string::npos || end - i > 10 ? "" : s.substr(i + 1, end - i - 1);
		std::string is;
		for (size_t n = 0; n < sizeof(kNamed) / sizeof(kNamed[0]); ++n)
			if (name == kNamed[n].name)
				is = kNamed[n].c;
		if (name.size() > 2 && name[0] == '#' && name[1] == 'x' &&
		    name.find_first_not_of("0123456789abcdefABCDEF", 2) == std::string::npos)
			is = utf8Of(strtoul(name.c_str() + 2, NULL, 16));
		else if (name.size() > 1 && name[0] == '#' && digits(name.substr(1), 8))
			is = utf8Of(strtoul(name.c_str() + 1, NULL, 10));
		if (is.empty())
			out += s[i];
		else
		{
			out += is;
			i = end;
		}
	}
	return out;
}

/* What of a description is read: the texts of these elements of the device,
   the first of each name. */
struct Texts
{
	enum { Name, Udn, Cap, kCount };
	std::string text[kCount];
	bool        had[kCount];

	Texts() { std::fill(had, had + kCount, false); }

	static int of(const std::string &name)
	{
		return name == "friendlyName" ? Name : name == "UDN" ? Udn : name == "X_SATIPCAP" ? Cap : kCount;
	}
};

/* The end of the tag that begins at x[at], which is its ">". One within
   quotes belongs to the value of an attribute. */
size_t tagEnd(const std::string &x, size_t at)
{
	char quote = '\0';
	for (; at < x.size(); ++at)
	{
		if (quote)
			quote = x[at] == quote ? '\0' : quote;
		else if (x[at] == '"' || x[at] == '\'')
			quote = x[at];
		else if (x[at] == '>')
			return at;
	}
	return std::string::npos;
}

/* Reads the first device element of x up to its end; false when there is
   none, or no end of it. A device within it is passed over. */
bool readDevice(const std::string &x, Texts &out)
{
	int depth = 0;        // the elements that are open
	int device = 0;       // depth within the device, 0 before it
	int into = Texts::kCount;
	for (size_t at = 0; at < x.size();)
	{
		size_t end;
		if (x[at] != '<')
		{
			end = std::min(x.find('<', at), x.size());
			if (into != Texts::kCount)
				out.text[into] += resolved(x.substr(at, end - at));
			at = end;
			continue;
		}
		if (x.compare(at, 4, "<!--") == 0)
			end = x.find("-->", at + 4);
		else if (x.compare(at, 9, "<![CDATA[") == 0)
		{
			end = x.find("]]>", at + 9);
			if (end != std::string::npos && into != Texts::kCount)
				out.text[into] += x.substr(at + 9, end - at - 9);
		}
		else
			end = tagEnd(x, at);
		if (end == std::string::npos)
			return false;
		const char kind = x[at + 1];
		if (kind == '/')
		{
			if (depth == device)
				return depth > 0;
			if (--depth == device)
				into = Texts::kCount;
		}
		else if (kind != '!' && kind != '?')
		{
			std::string name = x.substr(at + 1, x.find_first_of(" \t\r\n/>", at + 1) - at - 1);
			name = name.substr(name.find(':') + 1);
			const bool empty = x[end - 1] == '/';
			const int is = device > 0 && depth == device ? Texts::of(name) : (int) Texts::kCount;
			if (is != Texts::kCount && !out.had[is])
			{
				out.had[is] = true;
				into = empty ? (int) Texts::kCount : is;
			}
			if (!empty)
				++depth;
			if (!empty && device == 0 && name == "device")
				device = depth;
		}
		at = kind == '!' ? x.find('>', end) + 1 : end + 1;
	}
	return false;
}

/* The satellite tuners among those a server names, which may name them card
   by card. */
int satTuners(const std::string &cap)
{
	int tuners = 0;
	for (size_t at = 0; at <= cap.size();)
	{
		const size_t end = std::min(cap.find(',', at), cap.size());
		const std::string one = trimmed(cap.substr(at, end - at));
		if (one.compare(0, 6, "DVBS2-") == 0 && digits(one.substr(6), 3))
			tuners += atoi(one.c_str() + 6);
		at = end + 1;
	}
	return tuners;
}

bool wholeDescription(const std::string &answer)
{
	return answer.find("</root>") != std::string::npos;
}

/* Something that answered, and where its description is. */
struct Candidate
{
	struct in_addr from;
	int            port;
	std::string    path;
};

bool known(const std::vector<Candidate> &list, const Candidate &c)
{
	for (size_t i = 0; i < list.size(); ++i)
		if (list[i].from.s_addr == c.from.s_addr && list[i].port == c.port && list[i].path == c.path)
			return true;
	return false;
}

bool hasAddress(const std::vector<Iface> &ifaces, const struct in_addr &addr)
{
	for (size_t i = 0; i < ifaces.size(); ++i)
		if (ifaces[i].addr.s_addr == addr.s_addr)
			return true;
	return false;
}

/* Sends the search from every address. False: it went out from none. */
bool search(int fd, const std::vector<Iface> &ifaces, int port)
{
	struct sockaddr_in group;
	const std::string request = searchRequest(kSpread);
	bool sent = false;
	addressOf(kSsdpGroup, port, group);
	for (size_t i = 0; i < ifaces.size(); ++i)
		sent |= setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &ifaces[i].addr, sizeof(ifaces[i].addr)) == 0 &&
			sendto(fd, request.data(), request.size(), 0, (struct sockaddr *) &group, sizeof(group)) > 0;
	return sent;
}

/* Reads one datagram; true: it is the answer of a server. */
bool answered(int fd, Candidate &c)
{
	char buf[kMaxSsdp + 1];
	struct sockaddr_in from;
	socklen_t len = sizeof(from);
	const ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *) &from, &len);
	SsdpAnswer a;
	if (n <= 0 || len != sizeof(from) || !lanPeer(from.sin_addr) || !readAnswer(buf, (size_t) n, a))
		return false;
	c.from = from.sin_addr;
	return readLocation(a.location, c.from, c.port, c.path);
}

/* Collects those that answer. A second search goes out for the datagrams
   that get lost, early enough for the answers to come in time. False: none
   went out. */
bool collect(const std::vector<Iface> &ifaces, int wake, const FindConfig &config, int64_t end_ms,
	     std::vector<Candidate> &out)
{
	const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	const int64_t again_ms = monoMs() + config.collect_ms / 3;
	end_ms = std::min(end_ms, monoMs() + config.collect_ms);
	const bool sent = setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &kTtl, sizeof(kTtl)) == 0 &&
			  search(fd, ifaces, config.search_port);
	int left = kMaxDatagrams;
	for (int round = 0; sent && round < 2; ++round)
	{
		if (round == 1 && monoMs() >= again_ms)
			search(fd, ifaces, config.search_port);
		while (left > 0 && out.size() < kMaxFound && waitFor(fd, POLLIN, wake, round == 0 ? again_ms : end_ms))
		{
			Candidate c;
			--left;
			if (answered(fd, c) && (config.loopback || !hasAddress(ifaces, c.from)) && !known(out, c))
				out.push_back(c);
		}
	}
	close(fd);
	return sent;
}

bool describe(const Candidate &c, int wake, int64_t end_ms, Found &out)
{
	char address[INET_ADDRSTRLEN];
	struct sockaddr_in to;
	std::string answer;
	if (!inet_ntop(AF_INET, &c.from, address, sizeof(address)) || !addressOf(address, c.port, to))
		return false;
	const std::string request = "GET " + c.path + " HTTP/1.0\r\nHost: " + address + ":" + std::to_string(c.port) +
				    "\r\nConnection: close\r\n\r\n";
	if (!converse(to, request, wholeDescription, kMaxHead + kMaxBody + 1, wake, end_ms, answer) ||
	    !readDescription(answer, out))
		return false;
	out.address = address;
	return true;
}

bool hasUuid(const std::vector<Found> &list, const std::string &uuid)
{
	for (size_t i = 0; i < list.size(); ++i)
		if (!uuid.empty() && list[i].uuid == uuid)
			return true;
	return false;
}

}

bool readLocation(const std::string &url, const struct in_addr &from, int &port, std::string &path)
{
	char address[INET_ADDRSTRLEN];
	const std::string scheme = "http://";
	if (strncasecmp(url.c_str(), scheme.c_str(), scheme.size()) != 0 ||
	    !inet_ntop(AF_INET, &from, address, sizeof(address)))
		return false;
	for (size_t i = 0; i < url.size(); ++i)
		if (url[i] <= ' ' || url[i] > '~')
			return false;
	const size_t slash = std::min(url.find('/', scheme.size()), url.size());
	const std::string at = url.substr(scheme.size(), slash - scheme.size());
	const size_t colon = std::min(at.find(':'), at.size());
	port = colon == at.size() ? 80 : portOf(at.substr(colon + 1));
	path = slash == url.size() ? "/" : url.substr(slash);
	return at.compare(0, colon, address) == 0 && port > 0 && path.size() <= kMaxPath;
}

bool readDescription(const std::string &http_answer, Found &out)
{
	out = Found();
	const size_t head = http_answer.find("\r\n\r\n");
	if (head == std::string::npos || head > kMaxHead || http_answer.size() - head - 4 > kMaxBody)
		return false;
	if ((http_answer.compare(0, 9, "HTTP/1.1 ") != 0 && http_answer.compare(0, 9, "HTTP/1.0 ") != 0) ||
	    http_answer.compare(9, 3, "200") != 0 || (http_answer[12] != ' ' && http_answer[12] != '\r'))
		return false;
	out.port = 554;
	for (size_t at = 0; at < head;)
	{
		const size_t end = http_answer.find("\r\n", at);
		std::string value;
		if (headerValue(http_answer.substr(at, end - at), "X-SATIP-RTSP-Port", value) && portOf(value) > 0)
			out.port = portOf(value);
		at = end + 2;
	}

	Texts t;
	if (!readDevice(http_answer.substr(head + 4), t))
		return false;
	out.name = plain(t.text[Texts::Name]);
	out.uuid = plain(t.text[Texts::Udn]);
	if (out.uuid.compare(0, 5, "uuid:") == 0)
		out.uuid.erase(0, 5);
	out.tuners = t.had[Texts::Cap] ? satTuners(plain(t.text[Texts::Cap])) : 1;
	return out.tuners > 0;
}

bool find(std::vector<Found> &out, int wake, const FindConfig &config)
{
	out.clear();
	const int64_t end_ms = monoMs() + config.whole_ms;
	std::vector<Iface> ifaces;
	std::vector<Candidate> list;
	lanIfaces(ifaces, config.loopback);
	if (!collect(ifaces, wake, config, end_ms, list))
		return false;
	for (size_t i = 0; i < list.size() && !wokenUp(wake) && monoMs() < end_ms; ++i)
	{
		Found f;
		if (describe(list[i], wake, std::min(end_ms, monoMs() + config.fetch_ms), f) && !hasUuid(out, f.uuid))
			out.push_back(f);
	}
	return !wokenUp(wake);
}

Search::~Search()
{
	std::vector<Found> none;
	finish(none);
	for (int i = 0; i < 2; ++i)
		if (wake_fd[i] >= 0)
			close(wake_fd[i]);
}

bool Search::start(const FindConfig &c)
{
	if (wake_fd[0] >= 0 || pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) < 0)
		return false;
	config = c;
	// The thread inherits the mask: the program's handler never runs on it.
	SignalHold hold;
	started = pthread_create(&thread, NULL, entry, this) == 0;
	return started;
}

void *Search::entry(void *self)
{
	set_threadname("n:satipfind");
	Search *s = static_cast<Search *>(self);
	s->complete = find(s->found, s->wake_fd[0], s->config);
	s->over = true;
	return NULL;
}

bool Search::finish(std::vector<Found> &out)
{
	out.clear();
	if (!started)
		return false;
	if (!over && write(wake_fd[1], "", 1) < 0)
	{
		// Only a full pipe refuses, and nothing else writes to this one.
	}
	pthread_join(thread, NULL);
	started = false;
	if (complete)
		out.swap(found);
	return complete;
}

}
