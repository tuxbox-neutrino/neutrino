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

} // namespace fenetwork

#endif
