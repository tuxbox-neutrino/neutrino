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
 * tuner, and whether it may send (PLAY). It belongs to the connection it
 * was set up on and ends with it.
 *
 * The tuner of a session:
 *  - NoTuner: no tune data yet.
 *  - Wanted: to be asked for, see nextAsk().
 *  - Held: a tuner serves it.
 *  - Waiting: none was free, or the box took it back; asked again after
 *    Config::retry_ms.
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
 * DESCRIBE lists the sessions of every connection, or the one its address
 * names, as SDP: any device that reaches the server reads what the others
 * receive. A session is described as its RTCP describes it: with a tuner as
 * that tuner is tuned, else as it was asked for, on the first frontend and
 * without lock. One without tune data has no such line.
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

struct Step
{
	/* Reply: write the response to conn. Update: PIDs or play of a
	   session with a tuner changed. Drop: the session's tuner is given
	   back, the session goes on. End: the session is over. */
	enum Kind { Reply, Update, Drop, End } kind;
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
};

struct Config
{
	unsigned max_sessions;
	unsigned timeout_s;
	unsigned retry_ms;
	unsigned max_pids;
};

/* What the caller holds ready for a SETUP. */
struct Fresh
{
	std::string session;
	int         server_rtp;
	int         server_rtcp;
};

struct View
{
	satipmatch::Ask    ask;
	unsigned           gen;
	bool               play;
	std::set<uint16_t> pids;
	Tuner              tuner;
	int                conn;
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

		void request(const Request &rq, const Query &q, QueryResult qr, int conn, const Fresh &fresh,
			     const DescribeContext &d, int64_t now_ms, std::vector<Step> &out);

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

		void closed(int conn, std::vector<Step> &out);
		void tick(int64_t now_ms, std::vector<Step> &out);

		bool view(int stream, View &out) const;
		/* Whether a session of the table belongs to conn. */
		bool holds(int conn) const;
		/* Sessions that may send and have tune data but no tuner. */
		void playing(std::vector<int> &out) const;
		/* Sessions in Held. */
		void held(std::vector<int> &out) const;
		size_t count() const { return sessions.size(); }

	private:
		struct Session
		{
			std::string        id;
			int                conn;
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
			int64_t            retry_ms;
		};
		typedef std::map<int, Session> Table;

		Table::iterator find(const std::string &id, int conn);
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
