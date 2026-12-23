/*
 * satipsession.cpp - the sessions of a SAT>IP server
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
 */

#include "satipsession.h"

#include <cstdio>

#include <strings.h>

namespace satip
{

namespace
{

Step reply(int conn, int cseq, int status)
{
	Step s;
	s.kind = Step::Reply;
	s.conn = conn;
	s.cseq = cseq;
	s.status = status;
	s.stream = -1;
	s.created = false;
	s.timed_out = false;
	return s;
}

Step about(Step::Kind kind, int stream, int conn)
{
	Step s;
	s.kind = kind;
	s.conn = conn;
	s.cseq = 0;
	s.status = 0;
	s.stream = stream;
	s.created = false;
	s.timed_out = false;
	return s;
}

std::string decimal(long long n)
{
	char s[24];
	snprintf(s, sizeof(s), "%lld", n);
	return s;
}

/* The place of the first c in s from at on and before end that is not
   within a quoted string; end where there is none. */
size_t outsideQuotes(const std::string &s, size_t at, size_t end, char c)
{
	bool quoted = false;
	for (; at < end; ++at)
	{
		// What follows a backslash within a quoted string is not its end.
		if (quoted && s[at] == '\\')
			++at;
		else if (s[at] == '"')
			quoted = !quoted;
		else if (!quoted && s[at] == c)
			return at;
	}
	return end;
}

/* True when the parameters behind the type of an Accept entry give it a
   quality of nothing: q=0, with or without zeros behind a point. */
bool qualityZero(const std::string &params)
{
	size_t at = 0;
	while (at < params.size())
	{
		const size_t end = outsideQuotes(params, at, params.size(), ';');
		size_t a = at, b = end;
		while (a < b && (params[a] == ' ' || params[a] == '\t'))
			++a;
		while (b > a && (params[b - 1] == ' ' || params[b - 1] == '\t'))
			--b;
		at = end + 1;
		if (b - a < 3 || (params[a] != 'q' && params[a] != 'Q') || params[a + 1] != '=' || params[a + 2] != '0')
			continue;
		size_t i = a + 3;
		if (i < b && params[i] == '.')
			++i;
		while (i < b && params[i] == '0')
			++i;
		if (i == b)
			return true;
	}
	return false;
}

/* True when the list of an Accept header takes SDP, or the request had no
   such header. The entry that names the type most closely counts: the type
   itself before any type of its group, and that before any type at all.
   With a quality of nothing it refuses the type; where two entries name it
   as closely, one that takes it is enough. A comma or a semicolon within a
   quoted string separates nothing. */
bool takesSdp(const std::string &accept)
{
	if (accept.empty())
		return true;
	int closest = 0;
	bool takes = false;
	size_t at = 0;
	while (at <= accept.size())
	{
		const size_t end = outsideQuotes(accept, at, accept.size(), ',');
		size_t a = at, b = outsideQuotes(accept, at, end, ';');
		const std::string params = b < end ? accept.substr(b + 1, end - b - 1) : std::string();
		while (a < b && (accept[a] == ' ' || accept[a] == '\t'))
			++a;
		while (b > a && (accept[b - 1] == ' ' || accept[b - 1] == '\t'))
			--b;
		const std::string type = accept.substr(a, b - a);
		const int close = strcasecmp(type.c_str(), "application/sdp") == 0 ? 3 :
				  strcasecmp(type.c_str(), "application/*") == 0 ? 2 : type == "*/*" ? 1 : 0;
		at = end + 1;
		if (close == 0 || close < closest)
			continue;
		const bool entry_takes = !qualityZero(params);
		takes = close > closest ? entry_takes : takes || entry_takes;
		closest = close;
	}
	return takes;
}

}

Sessions::Sessions(const Config &c)
	: config(c), next_stream(1), last_asked(0)
{
}

Sessions::Table::iterator Sessions::find(const std::string &id, uint32_t addr)
{
	if (id.empty())
		return sessions.end();
	for (Table::iterator it = sessions.begin(); it != sessions.end(); ++it)
		if (it->second.id == id && it->second.addr == addr)
			return it;
	return sessions.end();
}

bool Sessions::inUse(const std::string &id) const
{
	for (Table::const_iterator it = sessions.begin(); it != sessions.end(); ++it)
		if (it->second.id == id)
			return true;
	return false;
}

Step Sessions::ended(int stream, const Session &s, bool timed_out)
{
	Step e = about(Step::End, stream, -1);
	e.timed_out = timed_out;
	e.conns.assign(s.conns.begin(), s.conns.end());
	return e;
}

void Sessions::expire(int64_t now_ms, std::vector<Step> &out)
{
	const size_t first = out.size();
	bool tuner = false;
	for (Table::iterator it = sessions.begin(); it != sessions.end();)
	{
		if (now_ms < it->second.deadline_ms)
		{
			++it;
			continue;
		}
		out.push_back(ended(it->first, it->second, true));
		tuner = tuner || it->second.tuner == Held;
		sessions.erase(it++);
	}
	/* A tuner is free and its client will not ask for the next one, as one
	   that ends its session to set up another does. */
	if (tuner)
		for (Table::iterator it = sessions.begin(); it != sessions.end(); ++it)
		{
			if (it->second.tuner == Waiting)
				it->second.retry_ms = now_ms;
			it->second.freed = it->second.in_flight;
		}
	// Once all of them have ended: a connection that manages one of the rest is not left.
	for (size_t i = first; i < out.size(); ++i)
		for (size_t c = 0; c < out[i].conns.size(); ++c)
			if (!holds(out[i].conns[c]))
				out[i].last_of.push_back(out[i].conns[c]);
}

void Sessions::forget(int conn)
{
	for (Table::iterator it = sessions.begin(); it != sessions.end(); ++it)
		it->second.conns.erase(conn);
}

void Sessions::ownerKeys(std::set<std::string> &out) const
{
	for (Table::const_iterator it = sessions.begin(); it != sessions.end(); ++it)
		out.insert(it->second.key);
}

void Sessions::endKeys(const std::set<std::string> &keys, std::vector<Step> &out)
{
	for (Table::iterator it = sessions.begin(); it != sessions.end();)
	{
		if (!keys.count(it->second.key))
		{
			++it;
			continue;
		}
		out.push_back(ended(it->first, it->second, false));
		sessions.erase(it++);
	}
}

void Sessions::endAll(std::vector<Step> &out)
{
	for (Table::iterator it = sessions.begin(); it != sessions.end(); ++it)
		out.push_back(ended(it->first, it->second, false));
	sessions.clear();
}

void Sessions::rekey(const std::string &from, const std::string &to, bool end, std::vector<Step> &out)
{
	for (Table::iterator it = sessions.begin(); it != sessions.end();)
	{
		if (it->second.key != from)
		{
			++it;
			continue;
		}
		if (!end)
		{
			it->second.key = to;
			++it;
			continue;
		}
		out.push_back(ended(it->first, it->second, false));
		sessions.erase(it++);
	}
}

bool Sessions::apply(int stream, Session &s, const Query &q, bool play, std::vector<Step> &after)
{
	const bool stale = s.stale || q.has_tune;
	bool changed = false;
	if (q.namesPids())
	{
		std::set<uint16_t> pids = s.pids;
		if (!applyPids(pids, q, stale, config.max_pids))
			return false;
		changed = pids != s.pids;
		s.pids.swap(pids);
		s.stale = false;
	}
	else
		s.stale = stale;

	bool dropped = false;
	if (q.has_tune)
	{
		if (s.tuner == NoTuner || !satipmatch::same(s.ask, q.ask))
		{
			if (s.tuner == Held)
			{
				after.push_back(about(Step::Drop, stream, -1));
				dropped = true;
			}
			s.ask = q.ask;
			++s.gen;
			s.tuner = Wanted;
		}
		else if (s.tuner == NoSignal)
			s.tuner = Wanted;
	}

	if (play != s.play)
	{
		s.play = play;
		changed = true;
	}
	if (changed && s.tuner == Held && !dropped)
		after.push_back(about(Step::Update, stream, -1));
	return true;
}

Tuned Sessions::tunedOf(const Session &s)
{
	if (s.tuner == Held)
		return s.granted;
	Tuned t;
	t.src = s.ask.src;
	t.fe = 1;
	t.s2 = s.ask.s2;
	t.freq_khz = s.ask.freq_khz;
	t.sr_ksym = s.ask.sr_ksym;
	t.pol = s.ask.pol;
	return t;
}

Step Sessions::describe(const Request &rq, const Query &q, int conn, Table::const_iterator own,
			const DescribeContext &d) const
{
	Table::const_iterator from = sessions.begin(), to = sessions.end();
	if (q.stream >= 0)
	{
		from = sessions.find(q.stream);
		to = from;
		if (to != sessions.end())
			++to;
	}
	if (from == to)
		return reply(conn, rq.cseq, 404);

	Step r = reply(conn, rq.cseq, 200);
	r.headers.push_back(std::make_pair("Content-Type", "application/sdp"));
	r.headers.push_back(std::make_pair("Content-Base", d.base));
	if (own != sessions.end())
		r.headers.push_back(std::make_pair("Session", own->second.id + ";timeout=" + decimal(config.timeout_s)));

	// The second number of the origin: the sessions made since the start.
	r.body = "v=0\r\no=- " + decimal(d.started_s) + " " + decimal(next_stream - 1) + " IN IP4 " + d.address +
		 "\r\ns=SatIPServer:1 " + decimal(d.frontends) + "\r\nt=0 0\r\n";
	for (Table::const_iterator it = from; it != to; ++it)
	{
		const Session &s = it->second;
		r.body += "m=video 0 RTP/AVP 33\r\nc=IN IP4 0.0.0.0\r\na=control:stream=" + decimal(it->first) + "\r\n";
		if (s.tuner != NoTuner)
			r.body += "a=fmtp:33 " + sesLine(tunedOf(s), Signal(s.tuner == Held), s.pids) + "\r\n";
		r.body += s.play ? "a=sendonly\r\n" : "a=inactive\r\n";
	}
	return r;
}

void Sessions::request(const Request &rq, const Query &q, QueryResult qr, const Origin &from, const Fresh &fresh,
		       const DescribeContext &d, int64_t now_ms, std::vector<Step> &out)
{
	const int conn = from.conn;
	const std::string timeout = ";timeout=" + decimal(config.timeout_s);
	const int64_t deadline = now_ms + (int64_t) config.timeout_s * 1000;

	// What ran out is over before anything is looked up.
	expire(now_ms, out);

	// Any request keeps the sessions managed through its connection alive.
	for (Table::iterator it = sessions.begin(); it != sessions.end(); ++it)
		if (it->second.conns.count(conn))
			it->second.deadline_ms = deadline;

	// A method the server does not know names nothing, whatever its header says.
	if (rq.method == Other || rq.method == HttpGet)
	{
		out.push_back(reply(conn, rq.cseq, 501));
		return;
	}

	/* The session a request names is found by its id and the address that
	   set it up; from another address the id is unknown. A header that is
	   there but empty names none. Found, the session is renewed and is
	   managed through the connection from then on. */
	Table::iterator it = sessions.end();
	if (rq.has_session)
	{
		it = find(rq.session, from.addr);
		if (it == sessions.end())
		{
			out.push_back(reply(conn, rq.cseq, 454));
			return;
		}
		it->second.deadline_ms = deadline;
		it->second.conns.insert(conn);
	}

	if (rq.method == Options)
	{
		Step r = reply(conn, rq.cseq, 200);
		r.headers.push_back(std::make_pair("Public", "OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN"));
		if (it != sessions.end())
			r.headers.push_back(std::make_pair("Session", it->second.id + timeout));
		out.push_back(r);
		return;
	}

	if (rq.method == Describe && !takesSdp(rq.accept))
	{
		out.push_back(reply(conn, rq.cseq, 406));
		return;
	}

	// Nothing but the server and its streams is described, whatever is asked of it.
	if (rq.method == Describe && q.other_path)
	{
		out.push_back(reply(conn, rq.cseq, 404));
		return;
	}

	if (qr != QueryOk)
	{
		out.push_back(reply(conn, rq.cseq, qr == QueryBad ? 400 : 403));
		return;
	}

	if (rq.method == Describe)
	{
		out.push_back(describe(rq, q, conn, it, d));
		return;
	}

	if (rq.method == Setup)
	{
		/* The transport of a session is not replaced. */
		if (it != sessions.end())
		{
			out.push_back(reply(conn, rq.cseq, 455));
			return;
		}
		if (rq.transport != Udp)
		{
			out.push_back(reply(conn, rq.cseq, 461));
			return;
		}
		// Also where what the caller had to hold ready for it is missing, or its id is taken.
		if (sessions.size() >= config.max_sessions || !fresh.ready || inUse(fresh.session))
		{
			out.push_back(reply(conn, rq.cseq, 503));
			return;
		}

		Session s;
		s.id = fresh.session;
		s.addr = from.addr;
		s.key = from.key;
		s.conns.insert(conn);
		s.client_rtp = rq.port_rtp;
		s.client_rtcp = rq.port_rtcp;
		s.deadline_ms = deadline;
		s.ask = q.ask;
		s.gen = 0;
		s.play = false;
		s.stale = false;
		s.tuner = NoTuner;
		s.granted = Tuned();
		s.in_flight = false;
		s.freed = false;
		s.retry_ms = 0;

		const int stream = next_stream;
		std::vector<Step> after;
		if (!apply(stream, s, q, false, after))
		{
			out.push_back(reply(conn, rq.cseq, 503));
			return;
		}
		++next_stream;
		sessions[stream] = s;

		Step r = reply(conn, rq.cseq, 200);
		r.stream = stream;
		r.created = true;
		r.headers.push_back(std::make_pair("Session", s.id + timeout));
		r.headers.push_back(std::make_pair("com.ses.streamID", decimal(stream)));
		r.headers.push_back(std::make_pair("Transport",
			"RTP/AVP;unicast;client_port=" + decimal(s.client_rtp) + "-" + decimal(s.client_rtcp) +
			";server_port=" + decimal(fresh.server_rtp) + "-" + decimal(fresh.server_rtcp)));
		out.push_back(r);
		return;
	}

	/* PLAY and TEARDOWN need the session and name its stream. */
	if (it == sessions.end())
	{
		out.push_back(reply(conn, rq.cseq, 454));
		return;
	}
	const int stream = it->first;
	if (q.stream != stream)
	{
		out.push_back(reply(conn, rq.cseq, 404));
		return;
	}

	if (rq.method == Teardown)
	{
		Step r = reply(conn, rq.cseq, 200);
		r.headers.push_back(std::make_pair("Session", it->second.id));
		const Step e = ended(stream, it->second, false);
		sessions.erase(it);
		for (size_t c = 0; c < e.conns.size(); ++c)
			if (!holds(e.conns[c]))
				r.keep.push_back(e.conns[c]);
		out.push_back(r);
		out.push_back(e);
		return;
	}

	std::vector<Step> after;
	if (!apply(stream, it->second, q, true, after))
	{
		out.push_back(reply(conn, rq.cseq, 503));
		return;
	}
	Step r = reply(conn, rq.cseq, 200);
	r.headers.push_back(std::make_pair("Session", it->second.id + timeout));
	r.headers.push_back(std::make_pair("RTP-Info", "url=" + rq.uri.substr(0, rq.uri.find('?'))));
	out.push_back(r);
	out.insert(out.end(), after.begin(), after.end());
}

int Sessions::nextAsk(int64_t now_ms)
{
	Table::iterator pick = sessions.end();
	for (int pass = 0; pass < 2 && pick == sessions.end(); ++pass)
	{
		for (Table::iterator it = sessions.begin(); it != sessions.end(); ++it)
		{
			/* first the sessions behind the one asked last, then the rest */
			if ((it->first > last_asked) != (pass == 0))
				continue;
			const Session &s = it->second;
			if (s.in_flight)
				continue;
			if (s.tuner == Wanted || (s.tuner == Waiting && now_ms >= s.retry_ms))
			{
				pick = it;
				break;
			}
		}
	}
	if (pick == sessions.end())
		return -1;
	pick->second.in_flight = true;
	pick->second.freed = false;
	last_asked = pick->first;
	return pick->first;
}

bool Sessions::asked(int stream, unsigned gen, int verdict, const Tuned &granted, int64_t now_ms)
{
	Table::iterator it = sessions.find(stream);
	if (it == sessions.end())
		return false;
	Session &s = it->second;
	s.in_flight = false;
	if (s.gen != gen)
		return false;

	if (verdict == AskGranted)
	{
		s.tuner = Held;
		s.granted = granted;
	}
	else if (verdict == AskBusy)
	{
		s.tuner = Waiting;
		s.retry_ms = s.freed ? now_ms : now_ms + config.retry_ms;
	}
	else
		s.tuner = NoSignal;
	return true;
}

void Sessions::lost(int stream, bool retry, int64_t now_ms)
{
	Table::iterator it = sessions.find(stream);
	if (it == sessions.end() || it->second.tuner != Held)
		return;
	if (retry)
	{
		it->second.tuner = Waiting;
		it->second.retry_ms = now_ms + config.retry_ms;
	}
	else
		it->second.tuner = NoSignal;
}

void Sessions::gone(int stream, int64_t now_ms)
{
	const Table::iterator it = sessions.find(stream);
	if (it != sessions.end())
		it->second.deadline_ms = now_ms;
}

void Sessions::tick(int64_t now_ms, std::vector<Step> &out)
{
	expire(now_ms, out);
}

bool Sessions::view(int stream, View &out) const
{
	Table::const_iterator it = sessions.find(stream);
	if (it == sessions.end())
		return false;
	out.ask = it->second.ask;
	out.gen = it->second.gen;
	out.play = it->second.play;
	out.pids = it->second.pids;
	out.tuner = it->second.tuner;
	out.tuned = tunedOf(it->second);
	return true;
}

bool Sessions::holds(int conn) const
{
	for (Table::const_iterator it = sessions.begin(); it != sessions.end(); ++it)
		if (it->second.conns.count(conn))
			return true;
	return false;
}

void Sessions::playingAll(std::vector<int> &out) const
{
	for (Table::const_iterator it = sessions.begin(); it != sessions.end(); ++it)
		if (it->second.play)
			out.push_back(it->first);
}

void Sessions::held(std::vector<int> &out) const
{
	for (Table::const_iterator it = sessions.begin(); it != sessions.end(); ++it)
		if (it->second.tuner == Held)
			out.push_back(it->first);
}

}
