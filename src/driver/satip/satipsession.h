/*
 * satipsession.h - the sessions of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, sessions)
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
 * The table of sessions decides and carries nothing out: a request goes in,
 * the steps to take come out. The clock, the session id and the server's
 * ports come from the caller. One thread uses a table.
 *
 * A session keeps three things apart: its transport (from SETUP), its
 * tuner, and whether it may send (PLAY). It belongs to the address that set
 * it up, not to a connection: a request from that address finds it by its
 * id over any connection, and from another address the id is as unknown as
 * one never handed out. The connections a session is managed through are
 * the one of its SETUP and every one a request named it on; the set grows
 * and does not move. A connection that closes leaves it, and nothing ends
 * with a connection. A session ends with TEARDOWN, when its time runs out,
 * when the device that set it up may not borrow any more, and with the
 * server. The time of one whose client is found gone runs out at once.
 *
 * Its time runs out timeout_s after the last request that renewed it: any
 * request that names it, except one of a method the server does not know,
 * and any request on a connection it is managed through. A request that
 * names its session renews it before anything else of the request is
 * looked at. A session whose time has run out (now at or past its
 * deadline) ends at the next tick() or request(), the latter before it
 * looks at the request; it is never found or renewed again. The steps a
 * request asks for come in this order: the ends of the sessions that ran
 * out, the reply, the rest.
 *
 * The tuner of a session:
 *  - NoTuner: no tune data yet.
 *  - Wanted: to be asked for, see nextAsk().
 *  - Held: a tuner serves it.
 *  - Waiting: none was free, or the box took it back; asked again after
 *    Config::retry_ms, or at once when a session with a tuner runs out.
 *  - NoSignal: the transponder is unknown or did not lock; asked again only
 *    when the client sends tune data.
 *
 * Tune data are counted (View::gen), so the answer to an ask is told from
 * one that the client has overtaken with new tune data.
 *
 * A request with tune data makes the set of PIDs stale: it stays in use
 * until a request names PIDs, and that request starts from the empty set.
 * A client that retunes without naming PIDs either wants the same ones or
 * none; keeping them serves both, as a client drops what it did not ask
 * for.
 *
 * DESCRIBE lists every session, or the one its address names, as SDP: any
 * device that reaches the server reads what the others receive. A session
 * is described as its RTCP describes it: with a tuner as that tuner is
 * tuned, else as it was asked for, on the first frontend and without lock.
 * One without tune data has no such line.
 */

#ifndef __SATIPSESSION_H__
#define __SATIPSESSION_H__

#include <stdint.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "satipmatch.h"
#include "satipquery.h"
#include "satiprtp.h"
#include "satiprtsp.h"

namespace satip
{

enum Tuner { NoTuner, Wanted, Held, Waiting, NoSignal };

/* The most PIDs a session may hold; a line of the channel list names no
   more. */
const unsigned kMaxPids = 64;

struct Step
{
	/* Reply: write the response to conn. Update: PIDs or play of a
	   session with a tuner changed. Drop: the session's tuner is given
	   back, the session goes on. End: the session is over. */
	enum Kind { Reply, Update, Drop, End } kind;
	/* Reply: the connection of the request. -1 for the others. */
	int     conn;
	int     cseq;
	int     status;
	Headers headers;
	/* Reply: the session a SETUP made, when created. Else the session
	   the step is about. */
	int     stream;
	bool    created;
	/* Reply: what follows the head of the response. */
	std::string body;
	/* Reply to a TEARDOWN that ended its session: the connections the
	   session was managed through that manage no session after it, the
	   one of the request among them where that is so. Their last ten
	   seconds begin once this reply is out. */
	std::vector<int> keep;
	/* End: whether the session's time ran out, and the connections it
	   was managed through. last_of: where its time ran out, those of
	   them that manage no session once every session that ran out with
	   it has ended, taken before the request that found it run out does
	   anything else. */
	bool             timed_out;
	std::vector<int> conns;
	std::vector<int> last_of;
};

struct Config
{
	unsigned max_sessions;
	unsigned timeout_s;
	unsigned retry_ms;
	unsigned max_pids;
};

/* What the caller holds ready for a SETUP without a Session header.
   ready: false where it could not be had; such a SETUP is answered 503
   where it would make its session. */
struct Fresh
{
	std::string session;
	int         server_rtp;
	int         server_rtcp;
	bool        ready;
};

/* Where a request comes from: its connection, the IPv4 address of the
   peer in network order, and the key the device is known by there. */
struct Origin
{
	int         conn;
	uint32_t    addr;
	std::string key;
};

struct View
{
	satipmatch::Ask    ask;
	unsigned           gen;
	bool               play;
	std::set<uint16_t> pids;
	Tuner              tuner;
	/* Held: as the tuner is tuned. Else as asked for, on frontend 1. */
	Tuned              tuned;
};

/* What a DESCRIBE tells of the server. base: where its streams are reached,
   see rtspBase(). address: its own on the connection asked on. frontends:
   the number of tuners it says it has. started_s: when it started. */
struct DescribeContext
{
	std::string base;
	std::string address;
	unsigned    frontends;
	int64_t     started_s;
};

/* The answers to an ask, as zapit's stream hold gives them, and none. */
enum { AskGranted = 0, AskBusy = 1, AskNotFound = 2, AskFailed = 3, AskNoAnswer = 4 };

class Sessions
{
	public:
		explicit Sessions(const Config &c);

		void request(const Request &rq, const Query &q, QueryResult qr, const Origin &from, const Fresh &fresh,
			     const DescribeContext &d, int64_t now_ms, std::vector<Step> &out);
		/* Whether a session has this id. */
		bool inUse(const std::string &id) const;

		/* The next session to ask a tuner for, by turns: -1 for none. It
		   is not named again until asked() tells the answer. */
		int nextAsk(int64_t now_ms);
		/* The answer for the tune data counted gen; granted is read with
		   AskGranted and tells what the tuner is tuned to. False when
		   the session is gone or has other tune data by now: the answer
		   is void, and a tuner that came with it is given back. */
		bool asked(int stream, unsigned gen, int verdict, const Tuned &granted, int64_t now_ms);
		/* The tuner of a session in Held is gone. retry: the box took
		   it; else its filter failed. */
		void lost(int stream, bool retry, int64_t now_ms);

		/* The client of a session is gone: its time runs out at now_ms,
		   and the next tick() or request() ends it. */
		void gone(int stream, int64_t now_ms);
		/* Ends the sessions whose time has run out. */
		void tick(int64_t now_ms, std::vector<Step> &out);
		/* conn is closed: it leaves the connections of every session,
		   and nothing ends. */
		void forget(int conn);
		/* The keys of the devices that set up the sessions there are. */
		void ownerKeys(std::set<std::string> &out) const;
		/* Ends the sessions set up by a device with one of these keys. */
		void endKeys(const std::set<std::string> &keys, std::vector<Step> &out);
		void endAll(std::vector<Step> &out);
		/* The sessions of a provisional key take the key found for
		   their address; with end, they end at once. */
		void rekey(const std::string &from, const std::string &to, bool end, std::vector<Step> &out);

		bool view(int stream, View &out) const;
		/* Whether a live session is managed through conn. */
		bool holds(int conn) const;
		/* Every session that may send, whatever its tuner, NoTuner and
		   Held included. */
		void playingAll(std::vector<int> &out) const;
		/* Sessions in Held. */
		void held(std::vector<int> &out) const;
		size_t count() const { return sessions.size(); }

	private:
		struct Session
		{
			std::string        id;
			/* The address and the key of the device that set it
			   up, and the connections it is managed through. */
			uint32_t           addr;
			std::string        key;
			std::set<int>      conns;
			int                client_rtp;
			int                client_rtcp;
			int64_t            deadline_ms;
			satipmatch::Ask    ask;
			unsigned           gen;
			bool               play;
			std::set<uint16_t> pids;
			bool               stale;
			Tuner              tuner;
			Tuned              granted;
			bool               in_flight;
			/* A tuner came back while it is being asked for: that
			   there is none may be older than this. */
			bool               freed;
			int64_t            retry_ms;
		};
		typedef std::map<int, Session> Table;

		/* The session with this id that the address set up. */
		Table::iterator find(const std::string &id, uint32_t addr);
		/* Ends the sessions whose time has run out, each with the
		   connections that manage none after them. Where one of them
		   had a tuner, those that wait for one are asked for next, and
		   one that is being asked for is once more if there was none. */
		void expire(int64_t now_ms, std::vector<Step> &out);
		/* The end of a session that leaves the table. */
		static Step ended(int stream, const Session &s, bool timed_out);
		/* False: more PIDs than allowed, nothing changed. */
		bool apply(int stream, Session &s, const Query &q, bool play, std::vector<Step> &after);
		Step describe(const Request &rq, const Query &q, int conn, Table::const_iterator own,
			      const DescribeContext &d) const;
		/* See View::tuned. */
		static Tuned tunedOf(const Session &s);

		Config config;
		Table sessions;
		int next_stream;
		int last_asked;
};

}

#endif
