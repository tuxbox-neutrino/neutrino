/*
 * satipaccess.h - which devices may borrow a tuner of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, access)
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
 * The rules a server lends by, and the list of the devices it has seen
 * with what the user decided about each: allowed, blocked or none yet. A
 * blocked device never lends; one without a decision lends while every
 * device may. The list stays small whatever comes from the network, and it
 * tells when to ask the user about a device and when to write the list.
 * Plain code over values: the caller reads the clocks, reads and writes
 * the file and passes times and text in.
 */

#ifndef __satipaccess_h__
#define __satipaccess_h__

#include <stdint.h>
#include <time.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include <netinet/in.h>

namespace satip
{

/* The other end of a connection: its hardware address where the box knows
   a complete one, and its address. A peer nothing was set in has neither. */
struct Peer
{
	bool           has_hw;
	unsigned char  mac[6];
	struct in_addr addr;

	Peer();
};

/* "hw:" and twelve lower hex digits, or "ip:" and the dotted address. */
std::string peerKey(const Peer &p);
/* Whether key has one of the two forms of peerKey(). */
bool keyForm(const std::string &key);

enum Decision { Undecided, Allowed, Blocked };
enum AccessMode { AccessAll, AccessListed };

/* What a server goes by: the setting and the keys with a decision. Rules
   nothing was set in let every device borrow. */
struct AccessRules
{
	AccessMode            mode;
	std::set<std::string> allowed;
	std::set<std::string> blocked;

	AccessRules() : mode(AccessAll) {}
};

/* A blocked key never lends. Every other key lends with AccessAll, only an
   allowed one with AccessListed. */
bool mayLend(const AccessRules &r, const std::string &key);

struct AccessEntry
{
	std::string key, name, addr;
	Decision    decision;
	bool        asked;
	int64_t     seen_s;   // wall clock, 0: not known
};

const size_t kMaxEntries = 64, kMaxUndecided = 16, kMaxName = 40;
const size_t kMaxAccessFile = 16 * 1024;
const int kAskFreshS = 600, kAskGapS = 60, kStoreGapS = 60, kSeenStepS = 86400;

/* The local time of a time last seen. False where seen_s names none or one
   the clock of the box cannot tell: a file may hold any number. */
bool seenTime(int64_t seen_s, struct tm &out);

/* The name a device gets from what it calls itself; "" where nothing is left. */
std::string nameFrom(const std::string &agent);

/* The list as text, one line for each entry behind a line that names the
   format:

     satip-access 1
     client<TAB>key<TAB>a|b|u<TAB>0|1|2<TAB>seen<TAB>address<TAB>name

   a, b and u stand for allowed, blocked and no decision, 0 and 1 for
   whether the user was asked. 2 stands in a file written while a question
   was being prepared and reads as 0: that question was not put. A line
   whose first field is not "client" is kept as it is and written behind
   the entries, while the text stays within kMaxAccessFile. */
class AccessList
{
	public:
		AccessList();
		/* False: text is no list; the list is then empty. skipped: client lines passed over,
		   those that are not right, name a key again or go past a limit of the list. */
		bool read(const std::string &text, unsigned &skipped);
		std::string write() const;
		/* A request the check looked at. refused_mono_s: when the device was turned away last,
		   -1 for never. wall_s 0: the clock is not set. The device moves to the front. A new
		   one is named by nameFrom(); where a limit is reached it takes the place of the entry
		   without a decision and not asked about that was heard of longest ago, and without
		   such an entry it is not listed. The time last seen is taken from a clock that shows
		   2020 or later. A new entry, and a time last seen more than kSeenStepS past the one
		   the file holds, wait to be written in the background. A key or an address of
		   another form is not taken. */
		void seen(const std::string &key, const std::string &addr, const std::string &agent,
			  int64_t refused_mono_s, int64_t wall_s);
		/* By the menu, or by an answer, which passes Allowed or Blocked only. Undecided: asked
		   is cleared, so the device may be asked about again. A question that was being
		   prepared about the device is not put, and asked is cleared as well. True: the entry
		   changed. False as well for Undecided on an entry with a decision while kMaxUndecided
		   entries have none. */
		bool decide(const std::string &key, Decision d);
		/* The name with its control characters and the bytes that are no UTF-8 character
		   left out, cut to kMaxName bytes at a whole character. True: the entry changed. */
		bool rename(const std::string &key, const std::string &name);
		/* True: there was such an entry. */
		bool remove(const std::string &key);
		const std::vector<AccessEntry> &entries() const;   // last heard of first
		/* No entry could make room for a new device. */
		bool full() const;
		/* An entry with a decision may be set back to Undecided. */
		bool roomToWait() const;
		void rules(AccessMode mode, AccessRules &out) const;
		/* The device to ask about now: one without a decision, not asked about yet and turned
		   away at most kAskFreshS ago, the one turned away longest ago first; none while the
		   last question is less than kAskGapS ago. Whether the screen and the setting allow
		   a question is for the caller to tell. */
		bool question(int64_t mono_s, AccessEntry &out) const;
		/* A question about key is being prepared: the entry counts as asked about, and the
		   file is to tell of the preparation before anything of the question shows. The gap
		   to the next question runs from now, also where this one is taken back. */
		void asking(const std::string &key, int64_t mono_s);
		/* Whether the question being prepared about key may still be put at mono_s: the device
		   was turned away at most kAskFreshS before. */
		bool fresh(const std::string &key, int64_t mono_s) const;
		/* The question about key is on the screen, after asking() and the write. True: it was
		   put, which the file is to tell next, and the gap to the next question runs from
		   now. False, and nothing changes: fresh() is false by now. */
		bool showing(const std::string &key, int64_t mono_s);
		/* The question that was being prepared about key is not put: the entry counts as not
		   asked about again. The file tells no more than a preparation, so this waits to be
		   written in the background. */
		void unasked(const std::string &key);
		/* Whether the file is to be written now: something a user did or a question waits, or
		   something else waits and kStoreGapS have passed since the last attempt. */
		bool storeDue(int64_t mono_s) const;
		/* Whether anything waits to be written at all, for the stop. */
		bool storePending() const;
		/* An attempt was made. ok false: what waited goes on waiting and is tried again like
		   a write nobody asked for. */
		void stored(int64_t mono_s, bool ok);

	private:
		/* What an entry carries besides what the file holds of it. */
		struct Track
		{
			int64_t refused_s;   // monotonic clock, -1: never turned away
			int64_t filed_s;     // the last seen time the file holds, 0: none

			Track() : refused_s(-1), filed_s(0) {}
		};

		size_t find(const std::string &key) const;
		size_t undecided() const;
		/* The entry without a decision and not asked about that was heard of longest ago. */
		size_t victim() const;
		/* False: a new device finds no room. */
		bool makeRoom();

		std::vector<AccessEntry>     list;
		std::map<std::string, Track> track;
		std::vector<std::string>     others;      // lines of another kind, in their order
		bool                         urgent;      // a user's change or a question waits to be written
		bool                         background;  // something else waits to be written
		bool                         tried;
		int64_t                      tried_s;     // the last attempt to write
		bool                         asked_any;
		int64_t                      asked_s;     // the last question, put or only prepared
		std::string                  preparing;   // the key a question is being prepared about, or ""
};

}

#endif
