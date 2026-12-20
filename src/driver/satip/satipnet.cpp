/*
 * satipnet.cpp - the addresses and the identity of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, addresses and identity)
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
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <netpacket/packet.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>

#include <httpd/netmatch.h>

#include "satipnet.h"

namespace satip
{

namespace
{

/* The form of a time-based uuid, whose last group is a hardware address. */
const char kUuidPrefix[] = "4e455554-5249-1e4f-8000-";

const unsigned kMaxBootId = 2147483647u;

bool lowerHex(const std::string &s, size_t from, size_t n)
{
	if (s.size() < from + n)
		return false;
	for (size_t i = from; i < from + n; ++i)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return false;
	return true;
}

/* 8-4-4-4-12 hex digits in lower case. */
bool uuidForm(const std::string &u)
{
	return u.size() == 36 && lowerHex(u, 0, 8) && u[8] == '-' && lowerHex(u, 9, 4) && u[13] == '-' &&
	       lowerHex(u, 14, 4) && u[18] == '-' && lowerHex(u, 19, 4) && u[23] == '-' && lowerHex(u, 24, 12);
}

std::string hex(const unsigned char *bytes, size_t n)
{
	std::string out;
	char two[3];
	for (size_t i = 0; i < n; ++i)
	{
		snprintf(two, sizeof(two), "%02x", bytes[i]);
		out += two;
	}
	return out;
}

bool byName(const Hw &a, const Hw &b)
{
	return a.name < b.name;
}

bool has(const std::vector<std::string> &list, const std::string &s)
{
	return std::find(list.begin(), list.end(), s) != list.end();
}

bool hasIndex(const std::vector<unsigned> &list, unsigned index)
{
	return std::find(list.begin(), list.end(), index) != list.end();
}

bool onIface(const std::vector<Iface> &list, unsigned index)
{
	for (size_t i = 0; i < list.size(); ++i)
		if (list[i].index == index)
			return true;
	return false;
}

/* The private networks, and the addresses a device gives itself where no
   server hands them out. */
std::vector<httpd::NetPrefix> lanPrefixes()
{
	std::vector<httpd::NetPrefix> lan = httpd::defaultLanPrefixes();
	httpd::NetPrefix self;
	if (httpd::parsePrefix("169.254.0.0/16", &self))
		lan.push_back(self);
	return lan;
}

}

bool lanPeer(const struct in_addr &addr)
{
	static const std::vector<httpd::NetPrefix> lan = lanPrefixes();
	char text[INET_ADDRSTRLEN];
	if (!inet_ntop(AF_INET, &addr, text, sizeof(text)))
		return false;
	return httpd::addressInAnyPrefix(text, lan);
}

void lanIfaces(std::vector<Iface> &out, bool loopback)
{
	out.clear();
	struct ifaddrs *all = NULL;
	if (getifaddrs(&all) != 0)
		return;
	for (struct ifaddrs *a = all; a; a = a->ifa_next)
	{
		if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !a->ifa_netmask || !a->ifa_name)
			continue;
		if (!(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_RUNNING))
			continue;
		if (((a->ifa_flags & IFF_LOOPBACK) != 0) != loopback)
			continue;
		Iface i;
		i.name = a->ifa_name;
		i.index = if_nametoindex(a->ifa_name);
		i.addr = ((const struct sockaddr_in *) a->ifa_addr)->sin_addr;
		i.mask = ((const struct sockaddr_in *) a->ifa_netmask)->sin_addr;
		if (i.index == 0 || !lanPeer(i.addr))
			continue;
		if (loopback && i.addr.s_addr != htonl(INADDR_LOOPBACK))
			continue;
		out.push_back(i);
	}
	freeifaddrs(all);
}

void ifaceDiff(const std::vector<Iface> &before, const std::vector<Iface> &now, IfaceChange &out)
{
	out.join.clear();
	out.leave.clear();
	out.fresh.clear();
	for (size_t i = 0; i < now.size(); ++i)
	{
		if (!onIface(before, now[i].index) && !hasIndex(out.join, now[i].index))
			out.join.push_back(now[i].index);
		bool known = false;
		for (size_t j = 0; j < before.size() && !known; ++j)
			known = before[j].index == now[i].index && before[j].addr.s_addr == now[i].addr.s_addr;
		if (!known)
			out.fresh.push_back(now[i]);
	}
	for (size_t i = 0; i < before.size(); ++i)
		if (!onIface(now, before[i].index) && !hasIndex(out.leave, before[i].index))
			out.leave.push_back(before[i].index);
}

bool addressFor(const std::vector<Iface> &ifaces, unsigned index, const struct in_addr &peer,
		struct in_addr &out)
{
	bool found = false;
	for (size_t i = 0; i < ifaces.size(); ++i)
	{
		const Iface &f = ifaces[i];
		if (f.index != index)
			continue;
		if ((peer.s_addr & f.mask.s_addr) == (f.addr.s_addr & f.mask.s_addr))
		{
			out = f.addr;
			return true;
		}
		if (!found)
			out = f.addr;
		found = true;
	}
	return found;
}

std::string ifaceOf(const std::vector<Iface> &ifaces, const struct in_addr &local)
{
	for (size_t i = 0; i < ifaces.size(); ++i)
		if (ifaces[i].addr.s_addr == local.s_addr)
			return ifaces[i].name;
	return std::string();
}

bool usableHw(const unsigned char mac[6])
{
	static const unsigned char zeros[6] = { 0, 0, 0, 0, 0, 0 };
	return memcmp(mac, zeros, 6) != 0 && !(mac[0] & 1);
}

void hardware(std::vector<Hw> &out)
{
	out.clear();
	struct ifaddrs *all = NULL;
	if (getifaddrs(&all) != 0)
		return;
	for (struct ifaddrs *a = all; a; a = a->ifa_next)
	{
		if (!a->ifa_addr || a->ifa_addr->sa_family != AF_PACKET || !a->ifa_name)
			continue;
		if (a->ifa_flags & IFF_LOOPBACK)
			continue;
		const struct sockaddr_ll *ll = (const struct sockaddr_ll *) a->ifa_addr;
		if (ll->sll_hatype != ARPHRD_ETHER || ll->sll_halen != 6)
			continue;
		if (!usableHw(ll->sll_addr))
			continue;
		Hw h;
		h.name = a->ifa_name;
		memcpy(h.mac, ll->sll_addr, 6);
		out.push_back(h);
	}
	freeifaddrs(all);
	std::sort(out.begin(), out.end(), byName);
}

bool neighbourHw(const struct sockaddr_in &peer, const std::string &ifname, unsigned char mac[6])
{
	struct arpreq rq;
	memset(&rq, 0, sizeof(rq));
	if (ifname.empty() || ifname.size() >= sizeof(rq.arp_dev))
		return false;
	struct sockaddr_in pa;
	memset(&pa, 0, sizeof(pa));
	pa.sin_family = AF_INET;
	pa.sin_addr = peer.sin_addr;
	memcpy(&rq.arp_pa, &pa, sizeof(pa));
	memcpy(rq.arp_dev, ifname.c_str(), ifname.size());

	// The table is asked through a socket of the family; nothing is sent.
	const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	const bool known = ioctl(fd, SIOCGARP, &rq) == 0;
	close(fd);
	if (!known || !(rq.arp_flags & ATF_COM) || rq.arp_ha.sa_family != ARPHRD_ETHER)
		return false;
	unsigned char got[6];
	memcpy(got, rq.arp_ha.sa_data, sizeof(got));
	if (!usableHw(got))
		return false;
	memcpy(mac, got, sizeof(got));
	return true;
}

bool readState(const std::string &text, State &out)
{
	State s;
	bool has_uuid = false, has_boot = false, ok = true;
	size_t at = 0;
	while (at < text.size() && ok)
	{
		size_t end = text.find('\n', at);
		if (end == std::string::npos)
			end = text.size();
		const std::string line = text.substr(at, end - at);
		at = end + 1;
		if (line.compare(0, 5, "uuid=") == 0)
		{
			s.uuid = line.substr(5);
			has_uuid = ok = uuidForm(s.uuid);
		}
		else if (line.compare(0, 3, "hw=") == 0)
		{
			s.hw.clear();
			size_t from = 3;
			while (from < line.size() && ok)
			{
				size_t comma = line.find(',', from);
				const bool last = comma == std::string::npos;
				if (last)
					comma = line.size();
				const std::string one = line.substr(from, comma - from);
				// A comma is followed by an address.
				ok = one.size() == 12 && lowerHex(one, 0, 12) && s.hw.size() < kMaxStateHw &&
				     (last || comma + 1 < line.size());
				s.hw.push_back(one);
				from = comma + 1;
			}
		}
		else if (line.compare(0, 5, "boot=") == 0)
		{
			const std::string digits = line.substr(5);
			unsigned long long n = 0;
			ok = !digits.empty() && digits.size() <= 10;
			for (size_t i = 0; i < digits.size() && ok; ++i)
			{
				ok = digits[i] >= '0' && digits[i] <= '9';
				n = n * 10 + (unsigned) (digits[i] - '0');
			}
			ok = ok && n <= kMaxBootId;
			s.boot = (unsigned) n;
			has_boot = ok;
		}
	}
	if (!ok || !has_uuid || !has_boot)
	{
		out = State();
		return false;
	}
	out = s;
	return true;
}

std::string writeState(const State &s)
{
	std::string text = "uuid=" + s.uuid + "\nhw=";
	for (size_t i = 0; i < s.hw.size(); ++i)
		text += (i ? "," : "") + s.hw[i];
	char boot[16];
	snprintf(boot, sizeof(boot), "%u", s.boot);
	return text + "\nboot=" + boot + "\n";
}

bool identify(State &s, const std::vector<Hw> &hw, const unsigned char rnd[16])
{
	std::vector<Hw> sorted = hw;
	std::sort(sorted.begin(), sorted.end(), byName);
	// The one the uuid comes from stands first, so it is among those that are kept.
	for (size_t i = 0; i < sorted.size(); ++i)
		if (sorted[i].name == "eth0")
		{
			std::rotate(sorted.begin(), sorted.begin() + i, sorted.begin() + i + 1);
			break;
		}
	std::vector<std::string> now;
	for (size_t i = 0; i < sorted.size(); ++i)
		now.push_back(hex(sorted[i].mac, 6));

	if (uuidForm(s.uuid))
	{
		if (s.hw.empty() || now.empty())
			return false;
		bool known = false;
		for (size_t i = 0; i < now.size() && !known; ++i)
			known = has(s.hw, now[i]);
		if (known)
		{
			bool changed = false;
			for (size_t i = 0; i < now.size() && s.hw.size() < kMaxStateHw; ++i)
				if (!has(s.hw, now[i]))
				{
					s.hw.push_back(now[i]);
					changed = true;
				}
			return changed;
		}
	}

	if (now.empty())
	{
		// The marks of a uuid made from random numbers.
		unsigned char b[16];
		memcpy(b, rnd, sizeof(b));
		b[6] = (unsigned char) ((b[6] & 0x0f) | 0x40);
		b[8] = (unsigned char) ((b[8] & 0x3f) | 0x80);
		s.uuid = hex(b, 4) + "-" + hex(b + 4, 2) + "-" + hex(b + 6, 2) + "-" + hex(b + 8, 2) + "-" + hex(b + 10, 6);
		s.hw.clear();
		return true;
	}
	s.uuid = kUuidPrefix + now[0];
	if (now.size() > kMaxStateHw)
		now.resize(kMaxStateHw);
	s.hw = now;
	return true;
}

unsigned nextBootId(unsigned stored)
{
	return stored == 0 || stored >= kMaxBootId ? 1 : stored + 1;
}

}
