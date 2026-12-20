/*
 * satipnet.h - the addresses and the identity of a SAT>IP server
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
 *
 * Which addresses of the box lie in the home network and how their list
 * changed, and the name a box keeps as a server: a uuid that is derived
 * from a hardware address once and then stays, with the count of its
 * announcements. The only I/O here is reading the interfaces of the box
 * and asking its neighbour table for the hardware address of a peer; what
 * is kept between runs is text the caller reads and writes.
 */

#ifndef __SATIPNET_H__
#define __SATIPNET_H__

#include <string>
#include <vector>

#include <netinet/in.h>

namespace satip
{

/* Whether a peer may connect: an address of the home network, which is a
   private one or one a device gave itself. */
bool lanPeer(const struct in_addr &addr);

/* One home network address of an interface. */
struct Iface
{
	std::string    name;
	unsigned       index;
	struct in_addr addr;
	struct in_addr mask;
};

/* One entry for each home network address of an IPv4 interface that is up
   and has a carrier, in the order the system names them. loopback: the
   address 127.0.0.1 of the loopback interface alone, which then stands in
   for all others. */
void lanIfaces(std::vector<Iface> &out, bool loopback);

/* What changed between two lists: the interfaces that came and went, by
   index, and the entries whose address is new, on a known interface or on a
   new one. */
struct IfaceChange
{
	std::vector<unsigned> join;
	std::vector<unsigned> leave;
	std::vector<Iface>    fresh;
};
void ifaceDiff(const std::vector<Iface> &before, const std::vector<Iface> &now, IfaceChange &out);

/* Among the addresses of the interface index the one whose network holds
   peer, else its first. False: the interface is not in the list. */
bool addressFor(const std::vector<Iface> &ifaces, unsigned index, const struct in_addr &peer,
		struct in_addr &out);

/* The name of the interface that has the address local; "" for none. */
std::string ifaceOf(const std::vector<Iface> &ifaces, const struct in_addr &local);

/* An interface with a hardware address a box can be known by. */
struct Hw
{
	std::string   name;
	unsigned char mac[6];
};

/* Whether a box can be known by a hardware address: not by one of zeros
   only, and not by one with the group bit. */
bool usableHw(const unsigned char mac[6]);

/* Every interface of the box with such an address, whatever its state,
   without the loopback. Sorted by name. */
void hardware(std::vector<Hw> &out);

/* The hardware address the box reaches peer by on the interface ifname.
   False: none known, not a complete one, or not one a device can be known
   by; mac is then left as it was. */
bool neighbourHw(const struct sockaddr_in &peer, const std::string &ifname, unsigned char mac[6]);

/* What a server keeps between runs. */
struct State
{
	std::string              uuid;  // without the "uuid:" in front
	std::vector<std::string> hw;    // the hardware addresses the uuid stands for, twelve hex digits each
	unsigned                 boot;  // the count of the last announcement

	State() : boot(0) {}
};

const size_t kMaxStateHw = 16;

/* False for text that is no state; out is then empty with boot 0. */
bool readState(const std::string &text, State &out);
std::string writeState(const State &s);

/* Settles the uuid of the box. It stays while s.hw is empty (the uuid was
   made from rnd), while the box has no hardware address at the moment, or
   while one address of s.hw is among hw; in the last case the addresses of
   hw that s.hw lacks are added, up to kMaxStateHw. Else it is derived anew
   from the address of eth0, or of the first interface by name, and s.hw
   becomes the addresses of hw; a box without one gets a uuid from rnd and
   an empty s.hw. True: s changed. */
bool identify(State &s, const std::vector<Hw> &hw, const unsigned char rnd[16]);

/* The count of the next announcement: stored + 1, and 1 for 0 and after
   2147483647. */
unsigned nextBootId(unsigned stored);

}

#endif
