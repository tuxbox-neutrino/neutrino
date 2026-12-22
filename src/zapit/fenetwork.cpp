/*
 * fenetwork.cpp - tuners that another box of the home network lends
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
 */

#include "fenetwork.h"

#include <string.h>

namespace fenetwork
{

bool isNetworkName(const char *fe_info_name)
{
	static const char kHead[] = "SAT>IP ";
	return fe_info_name && strncmp(fe_info_name, kHead, sizeof(kHead) - 1) == 0 &&
	       strstr(fe_info_name, "VTUNER") != NULL;
}

bool receives(const Entry &e)
{
	for (int i = 0; e.dvbs && i < kInputs; ++i)
		if (e.sats[i] != kNoSat)
			return true;
	return false;
}

namespace
{

bool sameSetup(const Entry &a, const Entry &b)
{
	bool same = a.dvbs == b.dvbs;
	for (int i = 0; i < kInputs; ++i)
		same = same && a.sats[i] == b.sats[i];
	return same;
}

} // namespace

Assigned assign(const std::vector<Entry> &entries, size_t network_frontends)
{
	Assigned out;
	out.known = entries.size() == network_frontends;
	bool same = !entries.empty();
	for (size_t i = 1; i < entries.size(); ++i)
		same = same && sameSetup(entries[0], entries[i]);
	for (size_t i = 0; i < network_frontends; ++i)
		out.entry.push_back(out.known ? (int) i : same ? 0 : -1);
	return out;
}

} // namespace fenetwork
