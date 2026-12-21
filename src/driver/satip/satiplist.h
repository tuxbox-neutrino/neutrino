/*
 * satiplist.h - the channel list a SAT>IP server offers
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, channel list)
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
 * Which channels the server offers as an Extended M3U list, and the line
 * of each: a request this server reads back to exactly the transponder of
 * the channel. Plain code over values: no I/O, no global state.
 *
 * A channel is offered when it is television or radio as a scan counts
 * them, the box keeps it as free to air, its PMT pid, an audio pid and, for
 * television, a video pid are known, its satellite has a source number and
 * its line finds its own transponder in the catalog it was built with.
 * Every channel given is counted once, as offered or by the first of these
 * it fails.
 */

#ifndef __SATIPLIST_H__
#define __SATIPLIST_H__

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <string>
#include <vector>

#include "satipmatch.h"
#include "satipsession.h"

namespace satip
{

/* A channel as the channel list has it. real_type: its service type as
   stored. id: its channel id. entry: the index of its transponder in the
   catalog. transponder: the transponder's id in the channel list. audio:
   the audio pids of its PMT, possibly none; pre_audio: the one the list
   keeps. A pid of 0 is none. */
struct ListSource
{
	std::string           name;
	int                   number;
	uint8_t               real_type;
	bool                  scrambled;
	uint16_t              sid;
	uint64_t              id;
	size_t                entry;
	uint64_t              transponder;
	uint16_t              pmt, pcr, video, teletext, pre_audio;
	std::vector<uint16_t> audio;
};

using satipmatch::ListEntry;

struct ListCount
{
	unsigned taken, other_type, scrambled, no_pids, no_src, ambiguous;
};

enum ServiceKind { KindOther, KindTv, KindRadio };

/* Television and radio as a scan stores them. */
ServiceKind serviceKind(uint8_t real_type);

/* The last full set of pids seen of each channel, for as long as the
   program runs: switching away from a channel clears all of its pids but
   the PMT pid. fill() first, then keep(), on the channels of one build. */
class PidMemory
{
public:
	/* Gives a channel without a full set the one remembered of it, when
	   its transponder and its PMT pid are those it was seen with. */
	void fill(std::vector<ListSource> &in) const;
	/* Remembers each full set, in place of the one before. A channel
	   without one loses its remembered set when its transponder or its
	   PMT pid differ from that set's; one not given is forgotten. */
	void keep(const std::vector<ListSource> &in);

private:
	struct Set
	{
		uint64_t              transponder;
		uint16_t              pmt, pcr, video, teletext, pre_audio;
		std::vector<uint16_t> audio;
	};
	std::map<uint64_t, Set> sets;
};

/* kHz as MHz, with as many decimals as it needs, at most three. */
std::string freqText(uint32_t khz);

/* UTF-8 as Latin-1: a character Latin-1 lacks and an invalid sequence
   become '?', control characters are dropped. */
std::string latin1(const std::string &utf8);

/* The lines for the channels in, television before radio, each by the
   box's number, those without one after them by name, compared byte by
   byte with ASCII letters in either case alike, then by channel id. */
void listEntries(const satipmatch::Catalog &c, const std::vector<ListSource> &in,
                 std::vector<ListEntry> &out, ListCount &count);

/* The list as Extended M3U: the entries numbered from 1, each address made
   of base, which ends in '/', and the entry's query. */
std::string m3u(const std::vector<ListEntry> &entries, const std::string &base);

}

#endif
