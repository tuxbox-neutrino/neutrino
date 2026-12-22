/*
 * satipssdp.h - the SSDP messages of a SAT>IP server and when they are due
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, SSDP messages)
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
 * Builds the messages that announce the server and answer a search, reads
 * what arrives on the SSDP port, and says when a round of messages is due.
 * Plain code over values: no I/O, no global state, the time comes from the
 * caller.
 */

#ifndef __SATIPSSDP_H__
#define __SATIPSSDP_H__

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include <string>
#include <vector>

namespace satip
{

/* What the messages of one announcement have in common. */
struct Identity
{
	std::string uuid;       // without the "uuid:" in front
	unsigned    boot_id;
	unsigned    config_id;
	std::string server;     // the value of SERVER

	Identity() : boot_id(0), config_id(0) {}
};

enum SsdpKind { SsdpSearch, SsdpNotify, SsdpOther };

struct SsdpIn
{
	SsdpKind    kind;
	bool        discover;   // a search with MAN: "ssdp:discover"
	std::string st;         // what a search looks for
};

/* Where devices are announced and searched for. */
extern const char kSsdpGroup[];
const int kSsdpPort = 1900;

/* A longer datagram is no message for this server. */
const size_t kMaxSsdp = 1500;

/* False: no SSDP message for this server. That is a datagram with a
   control character other than tab, CR and LF anywhere in it, or with a CR
   or an LF that is not half of a CR LF pair; one without the empty line
   that ends the headers; one with none of the three start lines; and a
   search with a line before that empty one that is no header (a name of
   the characters such a name is made of, then a colon) or with MAN or ST
   twice. What stands behind the empty line is checked for its characters
   like the rest and not read as headers. */
bool readSsdp(const char *buf, size_t len, SsdpIn &out);

/* The value of a header line when its name is name, in any case, without
   the white space around it. */
bool headerValue(const std::string &line, const char *name, std::string &value);

/* The three names a device is announced and found under. */
enum { SsdpRoot = 0, SsdpUuid = 1, SsdpType = 2, kSsdpNames = 3 };

/* One of the three messages of a round. A byebye names no location. */
std::string notify(const Identity &id, int which, bool alive, const std::string &location);

/* The answer to a search, for one of the three names. */
std::string searchAnswer(const Identity &id, int which, const std::string &location, const std::string &date);

/* The answers a search for st gets: none, one or all three. */
void answersFor(const Identity &id, const std::string &st, std::vector<int> &which);

/* A search for SAT>IP servers, which spread their answers over mx seconds. */
std::string searchRequest(int mx);

// What the answer of a server to such a search says.
struct SsdpAnswer
{
	std::string location;   // where its description is
	std::string usn;        // the name that is unique to it, "" for none
};

/* False: not the answer of a SAT>IP server. The rules of readSsdp() hold for
   it as they do for a search, with ST and LOCATION in the place of MAN and
   ST: it has both, and each once. */
bool readAnswer(const char *buf, size_t len, SsdpAnswer &out);

/* The time as the DATE of an answer names it. */
std::string httpDate(time_t t);

/* The answers to searches that go out in any one second, counted in
   datagrams. */
const unsigned kAnswersPerSecond = 20;

/* When the rounds of an announcement are due, and whether a search may be
   answered. An announcement starts with two rounds a second apart and goes
   on in the pauses the caller chooses. A round that is named while no round
   of the announcement has gone out has the next one a second after it. */
class Announcer
{
	public:
		Announcer();

		/* on: an announcement begins now. off: the running one ends;
		   one byebye round is due where an alive round of it went
		   out. */
		void set(bool on, int64_t now_ms);
		/* The description changed: the running announcement ends as
		   with set(), then one of the new description begins. Nothing
		   while off. */
		void renew(int64_t now_ms);

		enum Due { Nothing, AliveRound, ByebyeRound };
		/* What to send now; named once. next_s: the pause before the
		   round after this one, where that is not a second. */
		Due due(int64_t now_ms, unsigned next_s);

		/* The alive round due() named last went out, from one address
		   at least: the network has heard the announcement. Nothing
		   while off. */
		void wentOut();

		/* An address came: the two rounds of a start are due again.
		   Nothing while off. */
		void ifaceAdded(int64_t now_ms);

		/* Whether a search may get its datagrams answers now: at most
		   kAnswersPerSecond datagrams a second, none while off and
		   none before an alive round of the announcement went out. */
		bool mayAnswer(int64_t now_ms, unsigned datagrams);

	private:
		void end();

		bool     on;
		bool     heard;         // an alive round of the running announcement went out
		bool     byebye;        // a byebye round is due
		int      start_rounds;  // of the two rounds of a start, those still to come
		int64_t  next_ms;       // when the next alive round is due
		/* When the last answers went out, the oldest at first. */
		int64_t  sent_ms[kAnswersPerSecond];
		bool     sent[kAnswersPerSecond];
		unsigned first;
};

}

#endif
