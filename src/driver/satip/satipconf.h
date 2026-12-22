/*
 * satipconf.h - the tuners a box borrows, in the file of satipclient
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
 *
 * satipclient registers a virtual tuner for each entry of its file,
 * /etc/vtuner.conf, and serves it from the SAT>IP server the entry names.
 * This reads the file by the rules of the client, so that the box counts
 * the tuners it will get as the client does, and changes it entry by entry.
 * Two keys are the box's own, and the client passes them over: name, the
 * name of the server, and sats, the satellites at its inputs. Plain code
 * over values: the caller reads and writes the file.
 */

#ifndef __SATIPCONF_H__
#define __SATIPCONF_H__

#include <stdint.h>

#include <string>
#include <vector>

namespace satip
{

/* No satellite at an input. */
const int16_t kNoSat = INT16_MIN;
const int kInputs = 4;
const int kDefaultPort = 554;
/* The characters a name in the file may have. */
const size_t kMaxConfName = 32;

/* An entry the client starts a session for. */
struct NetTuner
{
	int         index;          // the number of the entry
	bool        dvbs;           // else a cable or terrestrial one
	std::string address;        // as the file has it, which may be a host name
	int         port;           // 0: the file names none that is right
	std::string name;           // "" where the file has none
	int16_t     sats[kInputs];  // orbital position in tenths of a degree, west negative, for src=1 to 4

	NetTuner() : index(0), dvbs(true), port(kDefaultPort)
	{
		for (int i = 0; i < kInputs; ++i)
			sats[i] = kNoSat;
	}
};

/* An IPv4 address of the home network, a port, one satellite at least and
   none twice, and a name that confName() leaves as it is. */
bool validTuner(const NetTuner &t);

/* raw without what divides the file (, : =), control characters and bytes
   that are no UTF-8, without blanks at its ends, cut to kMaxConfName
   characters. */
std::string confName(const std::string &raw);

class VtunerConf
{
	public:
		void parse(const std::string &text);

		/* The entries the client starts a session for, whatever they
		   receive, in the order it starts them: each takes one virtual
		   tuner. */
		std::vector<NetTuner> usable() const;

		/* A satellite tuner under the lowest number no entry has, one of
		   another program included; the index of t does not matter.
		   False, and nothing changed: t is not valid, or max entries are
		   usable already. */
		bool add(const NetTuner &t, size_t max);

		/* Address, port, name and satellites of a usable entry. What the
		   file says of it besides stays, in one line where it took
		   several. False, and nothing changed: t is not valid, or there
		   is no such entry. */
		bool change(int index, const NetTuner &t);

		/* Every line of the entry. False where it has none. */
		bool remove(int index);

		std::string text() const;

	private:
		std::vector<std::string> lines;
};

}

#endif
