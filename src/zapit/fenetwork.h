/*
 * fenetwork.h - tuners that another box of the home network lends
 *
 * Copyright (C) 2026 Tuxbox-Project (network tuner)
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
 * satipclient registers a virtual frontend for each entry of its file. To
 * zapit such a network tuner is one more frontend that differs in a few
 * rules, and these rules stand here as plain code over values, without a
 * frontend object, so that they can be run where no tuner is.
 */

#ifndef __zapit_fenetwork_h__
#define __zapit_fenetwork_h__

#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <string>
#include <vector>

namespace fenetwork
{

/* Whether FE_GET_INFO names a frontend of satipclient. The name is the
   driver's own, without what /proc/bus/nim_sockets adds to it. */
bool isNetworkName(const char *fe_info_name);

const int16_t kNoSat = INT16_MIN;
const int kInputs = 4;

/* What an entry of the client's file says about its tuner, of those the
   client starts a session for. */
struct Entry
{
	bool        dvbs;           // else a cable or terrestrial one
	int16_t     sats[kInputs];  // orbital position by input, kNoSat for none
	std::string label;          // the name of the box that lends it, for the screen

	Entry() : dvbs(false)
	{
		for (int i = 0; i < kInputs; ++i)
			sats[i] = kNoSat;
	}
};

/* Whether zapit can use a tuner of this entry: a satellite one with a
   satellite at one input at least. */
bool receives(const Entry &e);

/* Which entry each network frontend belongs to. The client opens one
   session after the other, in the order of its entries, and the kernel
   gives each the lowest free number, so with as many frontends as entries
   the first belongs to the first (known). Any other number means that a
   session failed or the file is another one, and nothing says which. Then
   the frontends share the setup of the entries where that is the same in
   all of them, and have none else. */
struct Assigned
{
	bool             known;
	std::vector<int> entry;  // for each frontend its place in entries, -1 for none

	Assigned() : known(false) {}
};
Assigned assign(const std::vector<Entry> &entries, size_t network_frontends);

/* What is known about the box behind a network tuner. The frontend shares it
   with whoever asks that box, so that neither has to outlive the other. */
struct NetState
{
	std::atomic<bool> reachable;

	NetState() : reachable(true) {}
};

// One frontend as a search for a channel's tuner sees it.
struct Tuner
{
	bool network;
	bool reachable;  // the server of a network tuner answers
	bool locked;     // in use
	bool on_tp;      // receives the channel's transponder at the moment

	Tuner() : network(false), reachable(true), locked(false), on_tp(false) {}
};

// The tuners a search goes through.
enum Among
{
	AllTuners = 0,      // those of the box, then those over the network
	OwnTuners,          // those of the box
	OwnUnlessReceived   // these too, but none while a network tuner receives the transponder
};

/* The places in by_number in the order a search takes them: the tuners of
   the box, then those over the network, so that a free one of the box always
   comes first. A network tuner nobody answers for is left out while it is
   free: a tune would only wait for its timeout. In use it stays, as sharing
   its transponder tunes nothing.

   OwnUnlessReceived is for what needs no tuner of its own, as the scan of
   the guide: a transponder that comes over the network is not tied to a
   second tuner then. OwnTuners is for a recording that got no channel from a
   network tuner. That one may receive the transponder all the same. */
std::vector<int> order(const std::vector<Tuner> &by_number, Among among);

/* Whether the guide can be scanned now. It takes a tuner of the box, and
   beside a picture that has one of them a second. web: the picture is a
   stream from the internet; live_on_network: it comes from a network tuner. */
bool epgScanFits(int own_enabled, bool standby, bool web, bool live_on_network);

/* How many of the modes off, standby, live and always the menu offers, in
   that order: without a tuner of the box only the first, with a single
   tuner the first two. */
int epgScanModes(int own_enabled, bool network_enabled);

/* The mode the menu shows of these: the stored one, or what is left of it
   where the menu offers less. standby_mode is the mode's bit for standby. */
int epgScanShown(int stored, int modes, int standby_mode);

} // namespace fenetwork

#endif
