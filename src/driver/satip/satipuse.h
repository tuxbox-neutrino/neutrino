/*
 * satipuse.h - what the box makes of the tuners other boxes lend it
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
 *
 * Stands between the file of satipclient, zapit and the menu: what zapit is
 * told of the file, how many tuners fit in, which satellites are proposed
 * for the inputs of a new one, and how each of them stands.
 */

#ifndef __SATIPUSE_H__
#define __SATIPUSE_H__

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include <driver/satip/satipconf.h>
#include <driver/satip/satipmatch.h>
#include <zapit/fenetwork.h>

namespace satip
{

/* The first part is plain code over values. */

/* The entries as zapit takes them, in the same order. Without a name the
   address stands for the box that lends. */
std::vector<fenetwork::Entry> zapitEntries(const std::vector<NetTuner> &tuners);

// Whether zapit can use a tuner of one of them, see fenetwork::receives().
bool canUseOne(const std::vector<NetTuner> &tuners);

/* Whether nothing is changed from one to the other that takes a restart. The
   name does: zapit shows it. */
bool sameTuner(const NetTuner &a, const NetTuner &b);

/* How many entries the file may have: no more than four, than there are
   virtual tuners, and than zapit has places for beside those of the box. */
size_t maxTuners(int virtual_tuners, int places, int own_tuners);

/* Proposes the satellites at the inputs of a new tuner: those of an entry
   for the same server, else those the box has on its own tuners, by the
   rule by which a server counts them, else the first the box has channels
   of. Most homes have one dish, so the box that lends has them as well. */
void proposeSats(NetTuner &t, const std::vector<NetTuner> &others, const std::vector<satipmatch::Sat> &own,
		 const std::vector<int16_t> &with_channels);

/* The satellites at the inputs of a tuner while they are chosen. A satellite
   is at one input only: the one it was chosen for last. A key that steps
   through the satellites passes those of other inputs, too, so an input gets
   its satellite back when the other one has moved on. */
struct InputSats
{
	int sats[kInputs];
	/* Another one was chosen. The row of an input calls chosen() as well when
	   its list is left without a choice. */
	bool touched;

	explicit InputSats(const NetTuner &t = NetTuner());
	// The satellite at this input was chosen anew. True: another input changed.
	bool chosen(int input);

	private:
		int first[kInputs];   // the satellites it began with
		int lost[kInputs];    // what an input had until another one got it
		int lost_to[kInputs]; // which one that was
};

// An orbital position to read, as "19.2°E".
std::string positionText(int16_t position);

/* How the tuner of an entry stands. */
enum Standing
{
	StandsAfterRestart,  // new or changed since satipclient read the file
	StandsUnused,        // satipclient got no tuner for it, or zapit cannot use that
	StandsUnassigned,    // there are network tuners, and nothing says which is its own
	StandsReachable,
	StandsUnreachable,
	StandsNotAsked       // in use, and its server is named by a host name
};

// What is known of an entry satipclient was started with.
struct Running
{
	bool assigned;   // which frontend is its own
	bool used;       // zapit uses that
	bool asked;      // its server is asked whether it is there
	bool reachable;

	Running() : assigned(false), used(false), asked(false), reachable(false) {}
};
// network_frontends: how many there are, whichever entry they belong to.
Standing standing(const Running &r, int network_frontends);

/* The second part asks the box. */

/* The file satipclient is set up in. Its service hands it a copy, which
   tells what runs now where the file was changed since. */
extern const char kConfFile[];
extern const char kConfRunning[];

/* satipclient and its virtual tuners are there, and the build can use them. */
bool canUseTuners();
/* The file names a tuner the box can use, now or after its next start. The
   only tuner of the box may be switched off then. */
bool tunersNamed();
// How many entries the file may have on this box, see maxTuners().
size_t roomForTuners();

struct Satellite
{
	int16_t     position;
	std::string name;
};

/* The satellites an entry can name, by position: those zapit knows, or those
   of its scan list where it did not read that, as without a satellite tuner. */
void satellites(std::vector<Satellite> &out);

/* The satellites proposed for the inputs of a new tuner, see proposeSats().
   Tuners of the box that are switched off count as well: one is, where the
   dish is at the other box now. */
void proposeSats(NetTuner &t, const std::vector<NetTuner> &others);

/* Reads what satipclient was started with, for zapit, which is to be started
   after that. Called once. */
void readTuners();
/* Asks the servers of the tuners zapit found from now on, and closes a tuner
   whose client has ended, see startWatch(). Called once, when zapit has
   started. */
void watchTuners();

// How the tuner of an entry of the file stands.
Standing standingOf(const NetTuner &t);

}

#endif
