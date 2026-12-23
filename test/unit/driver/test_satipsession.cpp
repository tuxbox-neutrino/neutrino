/*
 * test_satipsession.cpp - the sessions of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, sessions, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped table with requests as text, the way they
 * come off a connection, and read the steps it asks for.
 */

#include "support/catch.hpp"

#include <arpa/inet.h>

#include <driver/satip/satiprtp.h>
#include <driver/satip/satipsession.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace satip;

namespace
{

const char *const kAstra = "src=1&freq=11494&pol=h&msys=dvbs2&sr=22000";
const char *const kOther = "src=1&freq=12188&pol=h&msys=dvbs&sr=27500";
const char *const kUdp = "Transport: RTP/AVP;unicast;client_port=45000-45001\r\n";
/* The address a connection comes from where a case names none, and another. */
const char *const kHome = "192.0.2.10";
const char *const kAway = "192.0.2.20";

struct Table
{
	Sessions sessions;
	int64_t now;
	int cseq;
	int ids;
	std::vector<Step> steps;
	DescribeContext ctx;
	/* The address and the key of a connection, where a case sets them. */
	std::map<int, std::string> peers;
	std::map<int, std::string> keys;
	/* Whether the next SETUP finds its id, SSRC and sockets ready. */
	bool ready;

	explicit Table(unsigned max_sessions = 2)
		: sessions(config(max_sessions)), now(1000), cseq(0), ids(0), ready(true)
	{
		ctx.base = "rtsp://192.168.1.2/";
		ctx.address = "192.168.1.2";
		ctx.frontends = 2;
		ctx.started_s = 1700000000;
	}

	static Config config(unsigned max_sessions)
	{
		Config c = { max_sessions, 60, 5000, 64 };
		return c;
	}

	/* conn comes from addr, and its device is known by key there; by
	   "ip:" and the address where key is empty. */
	void from(int conn, const std::string &addr, const std::string &key = "")
	{
		peers[conn] = addr;
		keys[conn] = key.empty() ? "ip:" + addr : key;
	}

	Origin origin(int conn) const
	{
		Origin o;
		o.conn = conn;
		const std::map<int, std::string>::const_iterator p = peers.find(conn);
		const std::string addr = p == peers.end() ? kHome : p->second;
		o.addr = inet_addr(addr.c_str());
		const std::map<int, std::string>::const_iterator k = keys.find(conn);
		o.key = k == keys.end() ? "ip:" + addr : k->second;
		return o;
	}

	/* One request on conn; the steps it asked for are in steps, the
	   status of its reply is returned. */
	int send(int conn, const std::string &method, const std::string &target, const std::string &headers = "")
	{
		char num[24];
		snprintf(num, sizeof(num), "%d", ++cseq);
		const std::string text = method + " rtsp://192.168.1.2:554/" + target + " RTSP/1.0\r\nCSeq: " + num +
					 "\r\n" + headers + "\r\n";
		Request rq;
		size_t used;
		REQUIRE(readRequest(text.data(), text.size(), rq, used) == Got);
		Query q;
		const QueryResult qr = parseQuery(rq.uri, q);
		snprintf(num, sizeof(num), "%010d", ++ids);
		Fresh fresh = { num, 50000, 50001, ready };
		steps.clear();
		sessions.request(rq, q, qr, origin(conn), fresh, ctx, now, steps);
		const Step &r = reply();
		CHECK(r.conn == conn);
		return r.status;
	}

	/* The one reply among the steps, to the request sent last. What comes
	   before it ends sessions that ran out, and no end behind it is one
	   of a session that ran out. */
	const Step &reply() const
	{
		size_t at = steps.size();
		for (size_t i = 0; i < steps.size(); ++i)
			if (steps[i].kind == Step::Reply)
			{
				REQUIRE(at == steps.size());
				at = i;
			}
		REQUIRE(at < steps.size());
		REQUIRE(steps[at].cseq == cseq);
		for (size_t i = 0; i < at; ++i)
		{
			CHECK(steps[i].kind == Step::End);
			CHECK(steps[i].timed_out);
		}
		for (size_t i = at + 1; i < steps.size(); ++i)
			CHECK_FALSE((steps[i].kind == Step::End && steps[i].timed_out));
		return steps[at];
	}

	std::string header(const std::string &name) const
	{
		const Step &r = reply();
		for (size_t i = 0; i < r.headers.size(); ++i)
			if (r.headers[i].first == name)
				return r.headers[i].second;
		return "";
	}

	/* A session on conn with tune data, set up and playing: its stream. */
	int playing(int conn, const std::string &query = kAstra)
	{
		REQUIRE(setup(conn, query) == 200);
		REQUIRE(reply().created);
		const int stream = reply().stream;
		REQUIRE(play(conn, stream) == 200);
		return stream;
	}

	std::map<int, std::string> id;

	int setup(int conn, const std::string &query)
	{
		const int status = send(conn, "SETUP", query.empty() ? "" : "?" + query, kUdp);
		if (status == 200)
		{
			const std::string s = header("Session");
			id[reply().stream] = s.substr(0, s.find(';'));
		}
		return status;
	}

	/* A request on conn that names the session of stream. */
	int options(int conn, int stream)
	{
		return send(conn, "OPTIONS", "", "Session: " + id[stream] + "\r\n");
	}

	int play(int conn, int stream, const std::string &query = "")
	{
		char target[32];
		snprintf(target, sizeof(target), "stream=%d", stream);
		if (id.find(stream) == id.end())
		{
			/* set up through send(): the id is the last one handed out */
			char num[24];
			snprintf(num, sizeof(num), "%010d", ids);
			id[stream] = num;
		}
		return send(conn, "PLAY", std::string(target) + (query.empty() ? "" : "?" + query),
			    "Session: " + id[stream] + "\r\n");
	}

	int teardown(int conn, int stream)
	{
		char target[32];
		snprintf(target, sizeof(target), "stream=%d", stream);
		return send(conn, "TEARDOWN", target, "Session: " + id[stream] + "\r\n");
	}

	View view(int stream) const
	{
		View v;
		REQUIRE(sessions.view(stream, v));
		return v;
	}

	bool has(Step::Kind kind, int stream) const
	{
		for (size_t i = 0; i < steps.size(); ++i)
			if (steps[i].kind == kind && steps[i].stream == stream)
				return true;
		return false;
	}

	/* What the session asked for, as it is tuned to on the first frontend. */
	Tuned requested(int stream) const
	{
		const View v = view(stream);
		Tuned t;
		t.src = v.ask.src;
		t.fe = 1;
		t.s2 = v.ask.s2;
		t.freq_khz = v.ask.freq_khz;
		t.sr_ksym = v.ask.sr_ksym;
		t.pol = v.ask.pol;
		return t;
	}

	/* The session's ask is answered: it holds a tuner. */
	void grant(int stream)
	{
		REQUIRE(sessions.nextAsk(now) == stream);
		REQUIRE(sessions.asked(stream, view(stream).gen, AskGranted, requested(stream), now));
		REQUIRE(view(stream).tuner == Held);
	}

	/* The body of the last reply as its lines. */
	std::vector<std::string> lines() const
	{
		std::vector<std::string> out;
		const std::string &b = reply().body;
		size_t at = 0;
		while (at < b.size())
		{
			const size_t end = b.find("\r\n", at);
			if (end == std::string::npos)
			{
				out.push_back("no line end: " + b.substr(at));
				break;
			}
			out.push_back(b.substr(at, end - at));
			at = end + 2;
		}
		return out;
	}
};

Tuned anyTuned()
{
	Tuned t;
	t.src = 1;
	t.fe = 1;
	t.s2 = false;
	t.freq_khz = 0;
	t.sr_ksym = 0;
	t.pol = 0;
	return t;
}

/* The sessions of a table that end when its clock reaches at, in the order
   of their numbers; the table itself is left as it is. */
std::vector<int> endingAt(const Sessions &sessions, int64_t at)
{
	Sessions probe = sessions;
	std::vector<Step> out;
	probe.tick(at, out);
	std::vector<int> streams;
	for (size_t i = 0; i < out.size(); ++i)
	{
		CHECK(out[i].kind == Step::End);
		CHECK(out[i].timed_out);
		streams.push_back(out[i].stream);
	}
	return streams;
}

std::vector<int> listOf(int a = -1, int b = -1, int c = -1)
{
	std::vector<int> v;
	if (a >= 0) v.push_back(a);
	if (b >= 0) v.push_back(b);
	if (c >= 0) v.push_back(c);
	return v;
}

size_t count(const std::vector<std::string> &lines, const std::string &line)
{
	size_t n = 0;
	for (size_t i = 0; i < lines.size(); ++i)
		n += lines[i] == line;
	return n;
}

std::set<uint16_t> pidsOf(uint16_t a, uint16_t b = 0xffff)
{
	std::set<uint16_t> s;
	s.insert(a);
	if (b != 0xffff) s.insert(b);
	return s;
}

}

TEST_CASE("OPTIONS needs no session and names the methods", "[satipsession]")
{
	Table t;
	REQUIRE(t.send(1, "OPTIONS", "") == 200);
	CHECK(t.header("Public") == "OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN");
	CHECK(t.reply().body.empty());
	CHECK(t.sessions.count() == 0);
}

TEST_CASE("a SETUP makes a session and tells its id, stream and ports", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.steps.size() == 1);
	CHECK(t.reply().created);
	CHECK(t.reply().stream == 1);
	CHECK(t.header("Session") == "0000000001;timeout=60");
	CHECK(t.header("com.ses.streamID") == "1");
	CHECK(t.header("Transport") == "RTP/AVP;unicast;client_port=45000-45001;server_port=50000-50001");

	const View v = t.view(1);
	CHECK(v.tuner == Wanted);
	CHECK_FALSE(v.play);
	CHECK(v.ask.freq_khz == 11494000);
	CHECK(t.sessions.holds(1));
	CHECK_FALSE(t.sessions.holds(2));
	CHECK(t.sessions.count() == 1);
}

TEST_CASE("a SETUP alone lets nothing be sent, PLAY does", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	std::vector<int> playing;
	t.sessions.playingAll(playing);
	CHECK(playing.empty());

	REQUIRE(t.play(1, 1) == 200);
	CHECK(t.header("Session") == "0000000001;timeout=60");
	CHECK(t.header("RTP-Info") == "url=rtsp://192.168.1.2:554/stream=1");
	CHECK(t.view(1).play);
	t.sessions.playingAll(playing);
	REQUIRE(playing.size() == 1);
	CHECK(playing[0] == 1);
}

TEST_CASE("a SETUP without tune data makes a session without a tuner", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, "") == 200);
	CHECK(t.view(1).tuner == NoTuner);
	CHECK(t.sessions.nextAsk(t.now) == -1);

	/* it plays without a tuner: the server sends for it */
	REQUIRE(t.play(1, 1) == 200);
	std::vector<int> playing;
	t.sessions.playingAll(playing);
	REQUIRE(playing.size() == 1);
	CHECK(playing[0] == 1);
	CHECK(t.view(1).tuner == NoTuner);

	REQUIRE(t.play(1, 1, kAstra) == 200);
	CHECK(t.view(1).tuner == Wanted);
	CHECK(t.sessions.nextAsk(t.now) == 1);
}

TEST_CASE("a SETUP that fails leaves no session", "[satipsession]")
{
	Table t;
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra, "Transport: RTP/AVP/TCP;interleaved=0-1\r\n") == 461);
	CHECK_FALSE(t.reply().created);
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra, "Transport: RTP/AVP;multicast\r\n") == 461);
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra) == 461);
	CHECK(t.send(1, "SETUP", "?freq=11494", kUdp) == 400);
	CHECK(t.send(1, "SETUP", "?freq=474&msys=dvbt&pol=h&sr=1", kUdp) == 403);
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra + "&pids=all", kUdp) == 403);
	CHECK(t.sessions.count() == 0);
}

TEST_CASE("sessions past the limit are refused", "[satipsession]")
{
	Table t(2);
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	CHECK(t.setup(3, kAstra) == 503);
	CHECK_FALSE(t.reply().created);
	CHECK(t.sessions.count() == 2);

	REQUIRE(t.teardown(1, 1) == 200);
	CHECK(t.setup(3, kAstra) == 200);
}

TEST_CASE("the transport of a session is not replaced", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(1, "SETUP", std::string("stream=1?") + kOther, std::string("Session: 0000000001\r\n") + kUdp) == 455);
	CHECK(t.view(1).ask.freq_khz == 11494000);
	CHECK(t.sessions.count() == 1);
}

TEST_CASE("a session belongs to the address that set it up", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	t.from(2, kAway);
	CHECK(t.send(2, "PLAY", "stream=1", "Session: 0000000001\r\n") == 454);
	CHECK(t.send(2, "TEARDOWN", "stream=1", "Session: 0000000001\r\n") == 454);
	CHECK(t.send(2, "OPTIONS", "", "Session: 0000000001\r\n") == 454);
	CHECK_FALSE(t.sessions.holds(2));
	CHECK(t.send(1, "PLAY", "stream=1", "Session: 9999999999\r\n") == 454);
	CHECK(t.send(1, "PLAY", "stream=1") == 454);
	CHECK(t.sessions.count() == 1);
	CHECK_FALSE(t.view(1).play);
}

TEST_CASE("PLAY and TEARDOWN must name the stream of the session", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(1, "PLAY", "stream=2", "Session: 0000000001\r\n") == 404);
	CHECK(t.send(1, "PLAY", "", "Session: 0000000001\r\n") == 404);
	CHECK(t.send(1, "TEARDOWN", "stream=7", "Session: 0000000001\r\n") == 404);
	CHECK(t.sessions.count() == 1);
}

TEST_CASE("TEARDOWN ends the session", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	REQUIRE(t.teardown(1, stream) == 200);
	REQUIRE(t.steps.size() == 2);
	CHECK(t.steps[1].kind == Step::End);
	CHECK(t.steps[1].stream == stream);
	CHECK(t.sessions.count() == 0);
	CHECK(t.send(1, "PLAY", "stream=1", "Session: 0000000001\r\n") == 454);
}

TEST_CASE("any other method is not implemented", "[satipsession]")
{
	Table t;
	CHECK(t.send(1, "PAUSE", "") == 501);
	CHECK(t.send(1, "GET_PARAMETER", "") == 501);
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(1, "PAUSE", "stream=1", "Session: 0000000001\r\n") == 501);
	CHECK(t.sessions.count() == 1);

	// A request of HTTP has no place here, should one come this far.
	const std::string text = "GET /stream=1 HTTP/1.1\r\nHost: 192.168.1.2\r\n\r\n";
	Request get;
	size_t used;
	REQUIRE(readRequest(text.data(), text.size(), get, used) == Got);
	Query q;
	const QueryResult qr = parseQuery(get.uri, q);
	const Fresh fresh = { "0000000099", 50000, 50001, true };
	std::vector<Step> steps;
	t.sessions.request(get, q, qr, t.origin(1), fresh, t.ctx, t.now, steps);
	REQUIRE(steps.size() == 1);
	CHECK(steps[0].status == 501);
	CHECK(steps[0].body.empty());
}

TEST_CASE("a session ends when its time runs out", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	std::vector<Step> out;

	t.now += 59999;
	t.sessions.tick(t.now, out);
	CHECK(out.empty());

	t.now += 1;
	t.sessions.tick(t.now, out);
	REQUIRE(out.size() == 1);
	CHECK(out[0].kind == Step::End);
	CHECK(out[0].stream == 1);
	CHECK(out[0].timed_out);
	CHECK(out[0].conns == listOf(1));
	CHECK(out[0].last_of == listOf(1));
	CHECK(t.sessions.count() == 0);
}

TEST_CASE("a session whose client is gone runs out at once", "[satipsession]")
{
	Table t(3);
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	REQUIRE(t.setup(2, kOther) == 200);

	t.now += 100;
	t.sessions.gone(1, t.now);
	t.sessions.gone(3, t.now);
	// Of no session.
	t.sessions.gone(99, t.now);
	CHECK(t.sessions.count() == 3);
	std::vector<Step> out;
	t.sessions.tick(t.now, out);
	REQUIRE(out.size() == 2);
	CHECK(out[0].kind == Step::End);
	CHECK(out[0].stream == 1);
	CHECK(out[0].timed_out);
	CHECK(out[0].conns == listOf(1));
	CHECK(out[0].last_of == listOf(1));
	CHECK(out[1].stream == 3);
	CHECK(out[1].timed_out);
	// The connection still manages the session beside it.
	CHECK(out[1].last_of.empty());
	CHECK(t.sessions.count() == 1);

	// A request comes too late for it as for any that ran out.
	t.sessions.gone(2, t.now);
	CHECK(t.play(2, 2) == 454);
	CHECK(t.has(Step::End, 2));
}

TEST_CASE("any request on its connection keeps a session alive", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	std::vector<Step> out;

	t.now += 50000;
	/* an OPTIONS without a session, and a request that is refused */
	REQUIRE(t.send(1, "OPTIONS", "") == 200);
	t.now += 50000;
	t.sessions.tick(t.now, out);
	REQUIRE(out.size() == 1);
	CHECK(out[0].stream == 2);

	REQUIRE(t.send(1, "GET_PARAMETER", "") == 501);
	t.now += 59999;
	out.clear();
	t.sessions.tick(t.now, out);
	CHECK(out.empty());
}

TEST_CASE("a connection that goes takes no session along", "[satipsession]")
{
	Table t(3);
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	REQUIRE(t.setup(1, kOther) == 200);

	t.sessions.forget(1);
	CHECK(t.sessions.count() == 3);
	CHECK_FALSE(t.sessions.holds(1));
	CHECK(t.sessions.holds(2));
	t.sessions.forget(7);
	CHECK(t.sessions.count() == 3);

	// Another connection of the address takes them up.
	CHECK(t.play(4, 1) == 200);
	CHECK(t.play(4, 3) == 200);
	CHECK(t.sessions.holds(4));
	CHECK(t.view(1).play);
	CHECK(t.view(3).play);
}

TEST_CASE("a granted ask gives the session its tuner", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	/* not named again while its answer is out */
	CHECK(t.sessions.nextAsk(t.now) == -1);

	REQUIRE(t.sessions.asked(stream, t.view(stream).gen, AskGranted, anyTuned(), t.now));
	CHECK(t.view(stream).tuner == Held);
	CHECK(t.sessions.nextAsk(t.now + 100000) == -1);

	// It plays on with its tuner; whether the server sends for it is the turn's matter.
	std::vector<int> list;
	t.sessions.playingAll(list);
	REQUIRE(list.size() == 1);
	CHECK(list[0] == stream);
	list.clear();
	t.sessions.held(list);
	REQUIRE(list.size() == 1);
	CHECK(list[0] == stream);
}

TEST_CASE("a busy tuner is asked for again after the wait", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	REQUIRE(t.sessions.asked(stream, t.view(stream).gen, AskBusy, anyTuned(), t.now));
	CHECK(t.view(stream).tuner == Waiting);

	CHECK(t.sessions.nextAsk(t.now + 4999) == -1);
	CHECK(t.sessions.nextAsk(t.now + 5000) == stream);

	std::vector<int> list;
	t.sessions.playingAll(list);
	REQUIRE(list.size() == 1);
	CHECK(list[0] == stream);
}

/* A table where the first session holds a tuner, the second waits for one
   since now and the third has no transponder. */
struct Waited
{
	Table t;
	int held, waits, none;

	Waited() : t(4)
	{
		held = t.playing(1);
		t.grant(held);
		waits = t.playing(2);
		REQUIRE(t.sessions.nextAsk(t.now) == waits);
		REQUIRE(t.sessions.asked(waits, t.view(waits).gen, AskBusy, anyTuned(), t.now));
		none = t.playing(3);
		REQUIRE(t.sessions.nextAsk(t.now) == none);
		REQUIRE(t.sessions.asked(none, t.view(none).gen, AskNotFound, anyTuned(), t.now));
		t.now += 1000;
		REQUIRE(t.sessions.nextAsk(t.now) == -1);
	}

	/* What is asked for when the session has run out. */
	int askedAfter(int gone)
	{
		std::vector<Step> out;
		t.sessions.gone(gone, t.now);
		t.sessions.tick(t.now, out);
		REQUIRE(out.size() == 1);
		return t.sessions.nextAsk(t.now);
	}
};

TEST_CASE("a session that waits for a tuner is asked for at once when one with a tuner runs out", "[satipsession]")
{
	{
		Waited w;
		CHECK(w.askedAfter(w.held) == w.waits);
		CHECK(w.t.sessions.nextAsk(w.t.now) == -1);
		// Still busy: it waits as long as ever.
		REQUIRE(w.t.sessions.asked(w.waits, w.t.view(w.waits).gen, AskBusy, anyTuned(), w.t.now));
		CHECK(w.t.sessions.nextAsk(w.t.now + 4999) == -1);
		CHECK(w.t.sessions.nextAsk(w.t.now + 5000) == w.waits);
	}
	{
		// No tuner came back.
		Waited w;
		CHECK(w.askedAfter(w.none) == -1);
	}
	{
		/* It is being asked for as the tuner comes back: what that says may
		   be older, and it is asked for once more. */
		Waited w;
		w.t.now += 4000;
		REQUIRE(w.t.sessions.nextAsk(w.t.now) == w.waits);
		REQUIRE(w.askedAfter(w.held) == -1);
		REQUIRE(w.t.sessions.asked(w.waits, w.t.view(w.waits).gen, AskBusy, anyTuned(), w.t.now));
		CHECK(w.t.sessions.nextAsk(w.t.now) == w.waits);
		REQUIRE(w.t.sessions.asked(w.waits, w.t.view(w.waits).gen, AskBusy, anyTuned(), w.t.now));
		CHECK(w.t.sessions.nextAsk(w.t.now + 4999) == -1);
		CHECK(w.t.sessions.nextAsk(w.t.now + 5000) == w.waits);
	}
	{
		// So is one that is asked for the first time.
		Waited w;
		const int fresh = w.t.playing(4, kOther);
		REQUIRE(w.t.sessions.nextAsk(w.t.now) == fresh);
		REQUIRE(w.askedAfter(w.held) == w.waits);
		REQUIRE(w.t.sessions.asked(fresh, w.t.view(fresh).gen, AskBusy, anyTuned(), w.t.now));
		CHECK(w.t.sessions.nextAsk(w.t.now) == fresh);
	}
}

TEST_CASE("a tuner a client gives back is not offered at once to a session that waits", "[satipsession]")
{
	/* A client that changes the channel may end its session and set up
	   another right after it. */
	{
		Waited w;
		REQUIRE(w.t.teardown(1, w.held) == 200);
		CHECK(w.t.sessions.nextAsk(w.t.now) == -1);
		const int next = w.t.playing(1, kOther);
		CHECK(w.t.sessions.nextAsk(w.t.now) == next);
	}
	{
		Waited w;
		REQUIRE(w.t.play(1, w.held, kOther) == 200);
		REQUIRE(w.t.has(Step::Drop, w.held));
		CHECK(w.t.sessions.nextAsk(w.t.now) == w.held);
		CHECK(w.t.sessions.nextAsk(w.t.now) == -1);
	}
}

TEST_CASE("no signal, no transponder and no answer wait for the client", "[satipsession]")
{
	const int verdicts[] = { AskNotFound, AskFailed, AskNoAnswer };
	for (size_t i = 0; i < 3; ++i)
	{
		INFO("verdict " << verdicts[i]);
		Table t;
		const int stream = t.playing(1);
		REQUIRE(t.sessions.nextAsk(t.now) == stream);
		REQUIRE(t.sessions.asked(stream, t.view(stream).gen, verdicts[i], anyTuned(), t.now));
		CHECK(t.view(stream).tuner == NoSignal);
		CHECK(t.sessions.nextAsk(t.now + 100000) == -1);

		/* the same tune data again are a new try */
		REQUIRE(t.play(1, stream, kAstra) == 200);
		CHECK(t.view(stream).tuner == Wanted);
		CHECK(t.sessions.nextAsk(t.now) == stream);
	}
}

TEST_CASE("the same tune data leave a tuner that is held or asked for", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	t.grant(stream);
	const unsigned gen = t.view(stream).gen;

	REQUIRE(t.play(1, stream, kAstra) == 200);
	CHECK(t.view(stream).tuner == Held);
	CHECK(t.view(stream).gen == gen);
	CHECK_FALSE(t.has(Step::Drop, stream));
	CHECK(t.sessions.nextAsk(t.now) == -1);
}

TEST_CASE("new tune data give the tuner back and ask anew", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	t.grant(stream);
	const unsigned gen = t.view(stream).gen;

	REQUIRE(t.play(1, stream, kOther) == 200);
	REQUIRE(t.steps.size() == 2);
	CHECK(t.steps[1].kind == Step::Drop);
	CHECK(t.steps[1].stream == stream);
	CHECK(t.view(stream).tuner == Wanted);
	CHECK(t.view(stream).gen == gen + 1);
	CHECK(t.view(stream).ask.freq_khz == 12188000);
	CHECK(t.sessions.nextAsk(t.now) == stream);

	/* it tells its state again until the new tuner comes */
	std::vector<int> list;
	t.sessions.playingAll(list);
	CHECK(list.size() == 1);
}

TEST_CASE("an answer the client has overtaken is void", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	const unsigned gen = t.view(stream).gen;

	REQUIRE(t.play(1, stream, kOther) == 200);
	CHECK_FALSE(t.has(Step::Drop, stream));
	CHECK(t.sessions.nextAsk(t.now) == -1);

	CHECK_FALSE(t.sessions.asked(stream, gen, AskGranted, anyTuned(), t.now));
	CHECK(t.view(stream).tuner == Wanted);
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	CHECK(t.sessions.asked(stream, gen + 1, AskGranted, anyTuned(), t.now));
	CHECK(t.view(stream).tuner == Held);
}

TEST_CASE("an answer for a session that is gone is void", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	const unsigned gen = t.view(stream).gen;
	REQUIRE(t.teardown(1, stream) == 200);
	CHECK_FALSE(t.sessions.asked(stream, gen, AskGranted, anyTuned(), t.now));
}

TEST_CASE("two sessions that want a tuner are asked for by turns", "[satipsession]")
{
	Table t;
	const int a = t.playing(1);
	const int b = t.playing(2);

	REQUIRE(t.sessions.nextAsk(t.now) == a);
	REQUIRE(t.sessions.asked(a, t.view(a).gen, AskBusy, anyTuned(), t.now));
	REQUIRE(t.sessions.nextAsk(t.now) == b);
	REQUIRE(t.sessions.asked(b, t.view(b).gen, AskBusy, anyTuned(), t.now));

	/* both due at once: the one asked longer ago comes first, each time */
	t.now += 5000;
	REQUIRE(t.sessions.nextAsk(t.now) == a);
	REQUIRE(t.sessions.asked(a, t.view(a).gen, AskBusy, anyTuned(), t.now - 5000));
	REQUIRE(t.sessions.nextAsk(t.now) == b);
	REQUIRE(t.sessions.asked(b, t.view(b).gen, AskBusy, anyTuned(), t.now - 5000));
	REQUIRE(t.sessions.nextAsk(t.now) == a);
}

TEST_CASE("a tuner the box took is asked for again, a failed filter is not", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	t.grant(stream);

	t.sessions.lost(stream, true, t.now);
	CHECK(t.view(stream).tuner == Waiting);
	CHECK(t.sessions.nextAsk(t.now + 4999) == -1);
	REQUIRE(t.sessions.nextAsk(t.now + 5000) == stream);
	REQUIRE(t.sessions.asked(stream, t.view(stream).gen, AskGranted, anyTuned(), t.now));

	t.sessions.lost(stream, false, t.now);
	CHECK(t.view(stream).tuner == NoSignal);
	CHECK(t.sessions.nextAsk(t.now + 100000) == -1);

	/* only a tuner that is held can be lost */
	t.sessions.lost(stream, true, t.now);
	CHECK(t.view(stream).tuner == NoSignal);
	t.sessions.lost(99, true, t.now);
}

TEST_CASE("tune data without PIDs keep the set, the next PIDs start from nothing", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, std::string(kAstra) + "&pids=0,17") == 200);
	CHECK(t.view(1).pids == pidsOf(0, 17));

	/* the client retunes and names no PIDs: the same ones, or none */
	REQUIRE(t.play(1, 1, kOther) == 200);
	CHECK(t.view(1).pids == pidsOf(0, 17));

	REQUIRE(t.play(1, 1, "addpids=5") == 200);
	CHECK(t.view(1).pids == pidsOf(5));

	/* without tune data in between, PIDs add up */
	REQUIRE(t.play(1, 1, "addpids=6") == 200);
	CHECK(t.view(1).pids == pidsOf(5, 6));
}

TEST_CASE("PIDs named with the tune data replace the set at once", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, std::string(kAstra) + "&pids=0,17") == 200);
	REQUIRE(t.play(1, 1, std::string(kOther) + "&addpids=100") == 200);
	CHECK(t.view(1).pids == pidsOf(100));

	REQUIRE(t.play(1, 1, std::string(kAstra) + "&pids=0,16") == 200);
	CHECK(t.view(1).pids == pidsOf(0, 16));

	/* the same tune data again make the set stale as well */
	REQUIRE(t.play(1, 1, kAstra) == 200);
	REQUIRE(t.play(1, 1, "delpids=16") == 200);
	CHECK(t.view(1).pids.empty());
}

TEST_CASE("more PIDs than allowed are refused and change nothing", "[satipsession]")
{
	Table t;
	std::string pids;
	for (int pid = 100; pid < 164; ++pid)
	{
		char one[8];
		snprintf(one, sizeof(one), pid == 100 ? "%d" : ",%d", pid);
		pids += one;
	}
	REQUIRE(t.setup(1, std::string(kAstra) + "&pids=" + pids) == 200);
	REQUIRE(t.view(1).pids.size() == 64);
	t.id[1] = "0000000001";
	t.grant(1);

	CHECK(t.play(1, 1, std::string(kOther) + "&addpids=200") == 200);
	REQUIRE(t.play(1, 1, kAstra) == 200);
	const View before = t.view(1);

	CHECK(t.play(1, 1, "pids=" + pids + ",200") == 503);
	CHECK(t.steps.size() == 1);
	CHECK(t.view(1).pids == before.pids);
	CHECK(t.view(1).gen == before.gen);

	/* refused with tune data: the tune data do not apply either */
	CHECK(t.play(1, 1, std::string(kOther) + "&pids=" + pids + ",200") == 503);
	CHECK(t.view(1).ask.freq_khz == before.ask.freq_khz);
	CHECK(t.view(1).gen == before.gen);

	CHECK(t.setup(2, std::string(kAstra) + "&pids=" + pids + ",200") == 503);
	CHECK(t.sessions.count() == 1);
}

TEST_CASE("a change of PIDs or play is passed on only to a held tuner", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, std::string(kAstra) + "&pids=0") == 200);
	t.id[1] = "0000000001";
	REQUIRE(t.play(1, 1, "addpids=17") == 200);
	CHECK_FALSE(t.has(Step::Update, 1));

	t.grant(1);
	REQUIRE(t.play(1, 1, "addpids=18") == 200);
	REQUIRE(t.steps.size() == 2);
	CHECK(t.steps[1].kind == Step::Update);
	CHECK(t.steps[1].stream == 1);

	/* nothing changed: nothing to pass on */
	REQUIRE(t.play(1, 1, "addpids=18") == 200);
	CHECK(t.steps.size() == 1);
	REQUIRE(t.play(1, 1) == 200);
	CHECK(t.steps.size() == 1);
}

TEST_CASE("the first PLAY of a session whose tuner came early is passed on", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, std::string(kAstra) + "&pids=0") == 200);
	t.id[1] = "0000000001";
	t.grant(1);

	REQUIRE(t.play(1, 1) == 200);
	REQUIRE(t.steps.size() == 2);
	CHECK(t.steps[1].kind == Step::Update);
	CHECK(t.view(1).play);
}

TEST_CASE("DESCRIBE finds nothing where no session is", "[satipsession]")
{
	Table t;
	CHECK(t.send(1, "DESCRIBE", "") == 404);
	CHECK(t.reply().body.empty());
	CHECK(t.header("Content-Type").empty());

	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(1, "DESCRIBE", "stream=9") == 404);
	CHECK(t.send(2, "DESCRIBE", "stream=9") == 404);
	CHECK(t.reply().body.empty());
	CHECK(t.send(2, "DESCRIBE", "stream=1") == 200);

	REQUIRE(t.teardown(1, 1) == 200);
	CHECK(t.send(2, "DESCRIBE", "stream=1") == 404);
	CHECK(t.send(2, "DESCRIBE", "") == 404);
}

TEST_CASE("DESCRIBE lists every session of the server in the order of their numbers", "[satipsession]")
{
	Table t;
	const int a = t.playing(1, std::string(kAstra) + "&pids=0,17");
	REQUIRE(t.setup(2, std::string(kOther) + "&pids=18") == 200);
	const int b = t.reply().stream;
	REQUIRE(b == a + 1);

	// From a connection that has no session of its own.
	REQUIRE(t.send(3, "DESCRIBE", "") == 200);
	CHECK(t.header("Content-Type") == "application/sdp");
	CHECK(t.header("Content-Base") == "rtsp://192.168.1.2/");
	CHECK(t.header("Session").empty());
	CHECK(t.steps.size() == 1);

	std::vector<std::string> want;
	want.push_back("v=0");
	want.push_back("o=- 1700000000 2 IN IP4 192.168.1.2");
	want.push_back("s=SatIPServer:1 2");
	want.push_back("t=0 0");
	want.push_back("m=video 0 RTP/AVP 33");
	want.push_back("c=IN IP4 0.0.0.0");
	want.push_back("a=control:stream=1");
	want.push_back("a=fmtp:33 " + sesLine(t.requested(a), Signal(), pidsOf(0, 17)));
	want.push_back("a=sendonly");
	want.push_back("m=video 0 RTP/AVP 33");
	want.push_back("c=IN IP4 0.0.0.0");
	want.push_back("a=control:stream=2");
	want.push_back("a=fmtp:33 " + sesLine(t.requested(b), Signal(), pidsOf(18)));
	want.push_back("a=inactive");
	CHECK(t.lines() == want);

	// The same from a connection with a session, without naming it.
	REQUIRE(t.send(1, "DESCRIBE", "") == 200);
	CHECK(t.lines() == want);
	CHECK(t.header("Session").empty());
}

TEST_CASE("DESCRIBE with a stream in its address describes that one", "[satipsession]")
{
	Table t;
	t.playing(1);
	REQUIRE(t.setup(2, kOther) == 200);

	REQUIRE(t.send(3, "DESCRIBE", "stream=2") == 200);
	const std::vector<std::string> lines = t.lines();
	CHECK(count(lines, "m=video 0 RTP/AVP 33") == 1);
	CHECK(count(lines, "a=control:stream=2") == 1);
	CHECK(count(lines, "a=control:stream=1") == 0);
	CHECK(count(lines, "a=inactive") == 1);
	REQUIRE(lines.size() == 9);
	CHECK(lines[0] == "v=0");
	CHECK(lines[2] == "s=SatIPServer:1 2");
}

TEST_CASE("a session without tune data is described without a tuning", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, "") == 200);
	REQUIRE(t.send(1, "DESCRIBE", "") == 200);
	std::vector<std::string> want;
	want.push_back("v=0");
	want.push_back("o=- 1700000000 1 IN IP4 192.168.1.2");
	want.push_back("s=SatIPServer:1 2");
	want.push_back("t=0 0");
	want.push_back("m=video 0 RTP/AVP 33");
	want.push_back("c=IN IP4 0.0.0.0");
	want.push_back("a=control:stream=1");
	want.push_back("a=inactive");
	CHECK(t.lines() == want);
}

TEST_CASE("a session with a tuner is described as that tuner is tuned", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1, std::string(kAstra) + "&pids=0,17");
	// While it waits: the first frontend, what was asked for, no lock.
	CHECK(t.view(stream).tuned.fe == 1);
	CHECK(t.view(stream).tuned.freq_khz == t.requested(stream).freq_khz);

	// The second frontend, on the transponder of the channel list 1 MHz beside the one asked for.
	Tuned got = t.requested(stream);
	got.fe = 2;
	got.freq_khz += 1000;
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	REQUIRE(t.sessions.asked(stream, t.view(stream).gen, AskGranted, got, t.now));
	CHECK(t.view(stream).tuned.fe == 2);
	CHECK(t.view(stream).tuned.freq_khz == got.freq_khz);

	REQUIRE(t.send(2, "DESCRIBE", "") == 200);
	CHECK(count(t.lines(), "a=fmtp:33 " + sesLine(got, Signal(true), pidsOf(0, 17))) == 1);
	CHECK(count(t.lines(), "a=sendonly") == 1);

	// The box took the tuner: as before it came.
	t.sessions.lost(stream, true, t.now);
	CHECK(t.view(stream).tuned.fe == 1);
	REQUIRE(t.send(2, "DESCRIBE", "") == 200);
	CHECK(count(t.lines(), "a=fmtp:33 " + sesLine(t.requested(stream), Signal(), pidsOf(0, 17))) == 1);
	CHECK(count(t.lines(), "a=sendonly") == 1);
}

TEST_CASE("a tuning that came for tune data the client has replaced is not kept", "[satipsession]")
{
	Table t;
	const int stream = t.playing(1);
	REQUIRE(t.sessions.nextAsk(t.now) == stream);
	const unsigned gen = t.view(stream).gen;
	REQUIRE(t.play(1, stream, kOther) == 200);

	Tuned old = t.requested(stream);
	old.fe = 2;
	old.freq_khz = 11494000;
	CHECK_FALSE(t.sessions.asked(stream, gen, AskGranted, old, t.now));
	CHECK(t.view(stream).tuned.fe == 1);
	CHECK(t.view(stream).tuned.freq_khz == 12188000);
}

TEST_CASE("DESCRIBE in a session names it and keeps it alive", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	const std::string id = t.id[1];
	std::vector<Step> out;

	// From another connection of the address, which it is managed through from then on.
	t.now += 50000;
	REQUIRE(t.send(2, "DESCRIBE", "", "Session: " + id + "\r\n") == 200);
	CHECK(t.header("Session") == id + ";timeout=60");
	CHECK(t.sessions.holds(2));
	t.now += 59999;
	t.sessions.tick(t.now, out);
	CHECK(out.empty());

	CHECK(t.send(1, "DESCRIBE", "", "Session: 9999999999\r\n") == 454);
	// The session of another address is not this one's.
	t.from(3, kAway);
	CHECK(t.send(3, "DESCRIBE", "", "Session: " + id + "\r\n") == 454);
	CHECK_FALSE(t.sessions.holds(3));
	// An unknown session comes before anything else that is wrong.
	CHECK(t.send(1, "DESCRIBE", "stream=9", "Session: 9999999999\r\nAccept: text/plain\r\n") == 454);
}

TEST_CASE("DESCRIBE answers in the one form it has, or says that it has no other", "[satipsession]")
{
	Table t;
	// Also where there is nothing to describe.
	CHECK(t.send(1, "DESCRIBE", "", "Accept: text/plain\r\n") == 406);
	CHECK(t.send(1, "DESCRIBE", "stream=9", "Accept: text/plain\r\n") == 406);

	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(2, "DESCRIBE", "") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: */*\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/*\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: text/plain, application/sdp\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: text/plain\r\nAccept: Application/SDP;q=0.5\r\n") == 200);

	CHECK(t.send(2, "DESCRIBE", "", "Accept: text/plain\r\n") == 406);
	CHECK(t.reply().body.empty());
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdpx\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: text/*, image/png\r\n") == 406);
}

TEST_CASE("DESCRIBE goes by the entry of the Accept header that names its form most closely", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);

	// A quality of nothing refuses the form.
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;q=0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp; q=0.000\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;level=1 ; Q=0.0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/*;q=0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: */*;q=0\r\n") == 406);
	// The form itself counts before any form of its group, and that before any form at all.
	CHECK(t.send(2, "DESCRIBE", "", "Accept: */*, application/sdp;q=0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;q=0, application/*\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/*;q=0, */*;q=1\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: */*\r\nAccept: application/sdp;q=0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: */*;q=0, application/sdp\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/*;q=0, application/sdp;q=0.1\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: text/plain;q=0, */*;q=0.001\r\n") == 200);
	// Any other quality takes it, and so does a parameter that is none.
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;q=0.001\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;q=1.0\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;xq=0\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;q=0x\r\n") == 200);
	// A comma or a semicolon within a quoted string separates nothing.
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;note=\"a,b\";q=0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;note=\"a\\\",b\";q=0\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: text/plain;note=\"a, application/sdp;q=1\"\r\n") == 406);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;note=\"a;q=0\"\r\n") == 200);
	CHECK(t.send(2, "DESCRIBE", "", "Accept: application/sdp;note=\"a;q=0\", text/plain\r\n") == 200);
}

TEST_CASE("DESCRIBE describes the server or one stream and nothing else", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(2, "DESCRIBE", "") == 200);
	CHECK(t.send(2, "DESCRIBE", "stream=1") == 200);

	CHECK(t.send(2, "DESCRIBE", "desc.xml") == 404);
	CHECK(t.reply().body.empty());
	CHECK(t.send(2, "DESCRIBE", "stream") == 404);
	CHECK(t.send(2, "DESCRIBE", "x/stream=1") == 404);
	CHECK(t.send(2, "DESCRIBE", "icons/sm.png") == 404);
	// A form the server does not have comes before what it does not know.
	CHECK(t.send(2, "DESCRIBE", "desc.xml", "Accept: text/xml\r\n") == 406);
	// What it does not know has no query to be read.
	CHECK(t.send(2, "DESCRIBE", "desc.xml?freq=11494") == 404);
	CHECK(t.send(2, "DESCRIBE", "desc.xml?freq=474&msys=dvbt&pol=h&sr=1") == 404);
}

TEST_CASE("DESCRIBE names the server as it is handed over", "[satipsession]")
{
	Table t;
	t.ctx.base = "rtsp://10.0.0.7:8554/";
	t.ctx.address = "10.0.0.7";
	t.ctx.frontends = 3;
	t.ctx.started_s = 42;
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kOther) == 200);
	REQUIRE(t.teardown(2, 2) == 200);

	REQUIRE(t.send(1, "DESCRIBE", "") == 200);
	CHECK(t.header("Content-Base") == "rtsp://10.0.0.7:8554/");
	const std::vector<std::string> lines = t.lines();
	REQUIRE(lines.size() == 9);
	// Two sessions were made so far; one is left.
	CHECK(lines[1] == "o=- 42 2 IN IP4 10.0.0.7");
	CHECK(lines[2] == "s=SatIPServer:1 3");
	CHECK(count(lines, "m=video 0 RTP/AVP 33") == 1);
}

TEST_CASE("DESCRIBE with a query the server does not read is refused like any request", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(2, "DESCRIBE", "?freq=11494") == 400);
	CHECK(t.send(2, "DESCRIBE", "?freq=474&msys=dvbt&pol=h&sr=1") == 403);
	CHECK(t.reply().body.empty());
}

TEST_CASE("a session is found from every connection of the address that set it up", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	const std::string id = t.id[1];

	// Each reply goes to the connection of its request.
	CHECK(t.play(2, 1) == 200);
	CHECK(t.view(1).play);
	CHECK(t.options(3, 1) == 200);
	CHECK(t.header("Session") == id + ";timeout=60");
	CHECK(t.send(4, "DESCRIBE", "", "Session: " + id + "\r\n") == 200);
	CHECK(t.header("Session") == id + ";timeout=60");
	CHECK(t.send(5, "SETUP", std::string("stream=1?") + kOther, "Session: " + id + "\r\n" + kUdp) == 455);
	CHECK(t.view(1).ask.freq_khz == 11494000);
	CHECK(t.teardown(6, 1) == 200);
	CHECK(t.sessions.count() == 0);
}

namespace
{

/* What one request on conn 5 or 6 of the other address leaves, which names
   id: its reply and the steps, which connections manage a session, and when
   each session ends. The home address has its session on conn 1; with
   assigned, the other address has one on conn 5, made 10 s later. */
std::string fromAway(const std::string &method, const std::string &id, bool assigned)
{
	Table t(3);
	REQUIRE(t.setup(1, kAstra) == 200);
	t.from(5, kAway);
	t.from(6, kAway);
	t.now += 10000;
	if (assigned)
		REQUIRE(t.setup(5, kOther) == 200);
	t.now += 20000;
	const int conn = assigned ? 5 : 6;
	const std::string target = method == "SETUP" ? std::string("?") + kOther : "stream=1";
	const std::string headers = "Session: " + id + "\r\n" + (method == "SETUP" ? kUdp : "");
	std::ostringstream out;
	out << t.send(conn, method, target, headers);
	const Step &r = t.reply();
	for (size_t i = 0; i < r.headers.size(); ++i)
		out << " " << r.headers[i].first << "=" << r.headers[i].second;
	out << " body=" << r.body.size() << " steps";
	for (size_t i = 0; i < t.steps.size(); ++i)
		out << " " << t.steps[i].kind << "/" << t.steps[i].stream;
	out << " holds";
	for (int c = 1; c <= 6; ++c)
		out << " " << t.sessions.holds(c);
	out << " count " << t.sessions.count() << " view " << t.view(1).play;
	// The home session ends where nothing renewed it, the other where its connection did.
	const int64_t at[] = { 60999, 61000, 70999, 71000, 90999, 91000 };
	for (size_t i = 0; i < sizeof(at) / sizeof(at[0]); ++i)
	{
		const std::vector<int> ending = endingAt(t.sessions, at[i]);
		out << " @" << at[i] << ":";
		for (size_t j = 0; j < ending.size(); ++j)
			out << ending[j] << ",";
	}
	return out.str();
}

}

TEST_CASE("a session named from another address is treated as unknown, for every method", "[satipsession]")
{
	const char *const methods[] = { "OPTIONS", "DESCRIBE", "SETUP", "PLAY", "TEARDOWN", "PAUSE" };
	for (size_t m = 0; m < sizeof(methods) / sizeof(methods[0]); ++m)
		for (int assigned = 0; assigned < 2; ++assigned)
		{
			CAPTURE(methods[m], assigned);
			// The home session has the first id handed out.
			const std::string foreign = fromAway(methods[m], "0000000001", assigned != 0);
			const std::string unknown = fromAway(methods[m], "9999999999", assigned != 0);
			CHECK(foreign == unknown);
			// It renews nothing of the home session, which ends where it would have.
			CHECK(foreign.find(" @60999: @61000:1, ") != std::string::npos);
		}

	// From the home address the same id is the session's.
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.options(2, 1) == 200);
	CHECK(t.sessions.holds(2));
}

TEST_CASE("a request renews the session it names and those managed through its connection", "[satipsession]")
{
	Table t(3);
	const int64_t t0 = t.now;
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kOther) == 200);
	REQUIRE(t.setup(3, kAstra) == 200);

	t.now += 30000;
	REQUIRE(t.options(1, 2) == 200);
	CHECK(endingAt(t.sessions, t0 + 59999).empty());
	CHECK(endingAt(t.sessions, t0 + 60000) == listOf(3));
	CHECK(endingAt(t.sessions, t.now + 59999) == listOf(3));
	CHECK(endingAt(t.sessions, t.now + 60000) == listOf(1, 2, 3));

	/* The connection that named the second one manages it from then on: a
	   request on it without a name renews both, after the third ended. */
	t.now += 30000;
	REQUIRE(t.send(1, "OPTIONS", "") == 200);
	REQUIRE(t.steps.size() == 2);
	CHECK(t.steps[0].stream == 3);
	CHECK(endingAt(t.sessions, t.now + 59999).empty());
	CHECK(endingAt(t.sessions, t.now + 60000) == listOf(1, 2));
}

TEST_CASE("a second connection that names a session does not take the renewal from the first", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	t.now += 10000;
	REQUIRE(t.options(2, 1) == 200);
	CHECK(t.sessions.holds(1));
	CHECK(t.sessions.holds(2));

	// Requests that name nothing, on either connection.
	t.now += 40000;
	REQUIRE(t.send(1, "OPTIONS", "") == 200);
	CHECK(endingAt(t.sessions, t.now + 59999).empty());
	CHECK(endingAt(t.sessions, t.now + 60000) == listOf(1));
	t.now += 40000;
	REQUIRE(t.send(2, "OPTIONS", "") == 200);
	CHECK(endingAt(t.sessions, t.now + 59999).empty());
	CHECK(endingAt(t.sessions, t.now + 60000) == listOf(1));
}

TEST_CASE("a session ends when now reaches its deadline, and a request at that moment finds it no more",
	  "[satipsession]")
{
	Table t;
	const int64_t t0 = t.now;
	REQUIRE(t.setup(1, kAstra) == 200);
	std::vector<Step> out;
	t.sessions.tick(t0 + 59999, out);
	CHECK(out.empty());
	CHECK(endingAt(t.sessions, t0 + 60000) == listOf(1));

	t.now = t0 + 60000;
	CHECK(t.play(1, 1) == 454);
	// The end comes first, then the reply.
	REQUIRE(t.steps.size() == 2);
	CHECK(t.steps[0].kind == Step::End);
	CHECK(t.steps[0].stream == 1);
	CHECK(t.steps[0].timed_out);
	CHECK(t.steps[0].conns == listOf(1));
	CHECK(t.steps[0].last_of == listOf(1));
	CHECK(t.steps[1].kind == Step::Reply);
	CHECK(t.sessions.count() == 0);
	CHECK_FALSE(t.sessions.holds(1));
}

TEST_CASE("a session outlives every connection until its timeout", "[satipsession]")
{
	Table t;
	const int64_t t0 = t.now;
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.play(1, 1) == 200);
	t.sessions.forget(1);
	CHECK_FALSE(t.sessions.holds(1));
	CHECK(t.sessions.count() == 1);
	CHECK(endingAt(t.sessions, t0 + 59999).empty());

	// A connection that comes later takes it up and goes as well.
	t.now += 30000;
	REQUIRE(t.options(2, 1) == 200);
	t.sessions.forget(2);
	std::vector<Step> out;
	t.sessions.tick(t.now + 59999, out);
	CHECK(out.empty());
	t.sessions.tick(t.now + 60000, out);
	REQUIRE(out.size() == 1);
	CHECK(out[0].stream == 1);
	CHECK(out[0].timed_out);
	CHECK(out[0].conns.empty());
	CHECK(out[0].last_of.empty());
}

TEST_CASE("a SETUP with an id in use is refused", "[satipsession]")
{
	Table t;
	REQUIRE(t.setup(1, kAstra) == 200);
	// The next SETUP finds the same id ready.
	t.ids = 0;
	CHECK(t.setup(2, kOther) == 503);
	CHECK_FALSE(t.reply().created);
	CHECK(t.steps.size() == 1);
	CHECK(t.sessions.count() == 1);
	CHECK(t.sessions.inUse("0000000001"));
	CHECK_FALSE(t.sessions.inUse("0000000002"));
	CHECK_FALSE(t.sessions.inUse(""));
}

TEST_CASE("holds follows the connections a session is managed through", "[satipsession]")
{
	Table t;
	CHECK_FALSE(t.sessions.holds(1));
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.sessions.holds(1));
	// A request that names nothing leaves a connection without a session.
	REQUIRE(t.send(2, "OPTIONS", "") == 200);
	CHECK_FALSE(t.sessions.holds(2));
	REQUIRE(t.play(2, 1) == 200);
	CHECK(t.sessions.holds(2));
	t.sessions.forget(1);
	CHECK_FALSE(t.sessions.holds(1));
	CHECK(t.sessions.holds(2));
	REQUIRE(t.teardown(3, 1) == 200);
	CHECK_FALSE(t.sessions.holds(2));
	CHECK_FALSE(t.sessions.holds(3));

	// Nor after its time ran out.
	REQUIRE(t.setup(4, kAstra) == 200);
	std::vector<Step> out;
	t.sessions.tick(t.now + 60000, out);
	CHECK_FALSE(t.sessions.holds(4));
}

TEST_CASE("a TEARDOWN names the connections it leaves without a session", "[satipsession]")
{
	Table t(3);
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kOther) == 200);
	// Conn 2 manages both, conn 3 the first.
	REQUIRE(t.options(2, 1) == 200);
	REQUIRE(t.options(3, 1) == 200);

	REQUIRE(t.teardown(4, 1) == 200);
	REQUIRE(t.steps.size() == 2);
	std::vector<int> keep = t.steps[0].keep;
	std::sort(keep.begin(), keep.end());
	CHECK(keep == listOf(1, 3, 4));
	CHECK(t.steps[1].kind == Step::End);
	CHECK_FALSE(t.steps[1].timed_out);
	std::vector<int> conns = t.steps[1].conns;
	std::sort(conns.begin(), conns.end());
	CHECK(conns == std::vector<int>({ 1, 2, 3, 4 }));
	CHECK(t.steps[1].last_of.empty());

	// Only a TEARDOWN that ends its session names any.
	CHECK(t.play(1, 2) == 200);
	CHECK(t.reply().keep.empty());
	CHECK(t.send(1, "TEARDOWN", "stream=7", "Session: " + t.id[2] + "\r\n") == 404);
	CHECK(t.reply().keep.empty());
}

TEST_CASE("ending a key ends the sessions of that device only", "[satipsession]")
{
	Table t(4);
	t.from(1, kHome, "hw:02005e100001");
	t.from(2, kHome, "hw:02005e100002");
	t.from(3, kHome, "hw:02005e100001");
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	REQUIRE(t.setup(3, kOther) == 200);
	// A request of another device names the first session: it stays its device's.
	REQUIRE(t.options(2, 1) == 200);

	std::set<std::string> keys;
	t.sessions.ownerKeys(keys);
	CHECK(keys == std::set<std::string>({ "hw:02005e100001", "hw:02005e100002" }));

	std::vector<Step> out;
	t.sessions.endKeys(std::set<std::string>({ "hw:02005e100009" }), out);
	CHECK(out.empty());
	t.sessions.endKeys(std::set<std::string>({ "hw:02005e100001" }), out);
	REQUIRE(out.size() == 2);
	CHECK(out[0].kind == Step::End);
	CHECK(out[0].stream == 1);
	CHECK_FALSE(out[0].timed_out);
	CHECK(out[0].last_of.empty());
	CHECK(out[1].stream == 3);
	CHECK(t.sessions.count() == 1);
	CHECK(t.view(2).tuner == Wanted);
	CHECK_FALSE(t.sessions.holds(1));
	CHECK(t.sessions.holds(2));
}

TEST_CASE("ending all ends every session", "[satipsession]")
{
	Table t(3);
	t.from(2, kAway);
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	t.sessions.forget(1);
	std::vector<Step> out;
	t.sessions.endAll(out);
	REQUIRE(out.size() == 2);
	CHECK(out[0].kind == Step::End);
	CHECK(out[0].stream == 1);
	CHECK(out[1].stream == 2);
	CHECK_FALSE(out[1].timed_out);
	CHECK(out[1].conns == listOf(2));
	CHECK(t.sessions.count() == 0);
	CHECK_FALSE(t.sessions.holds(2));
}

TEST_CASE("a session header the client left empty is answered 454 and makes no session", "[satipsession]")
{
	Table t;
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra, std::string("Session: \r\n") + kUdp) == 454);
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra, std::string("Session:\r\n") + kUdp) == 454);
	CHECK(t.sessions.count() == 0);
	REQUIRE(t.setup(1, kAstra) == 200);
	CHECK(t.send(1, "OPTIONS", "", "Session: \r\n") == 454);
	CHECK(t.send(1, "DESCRIBE", "", "Session: \r\n") == 454);
	CHECK(t.send(1, "PLAY", "stream=1", "Session: \r\n") == 454);
	CHECK(t.send(1, "TEARDOWN", "stream=1", "Session: \r\n") == 454);
	CHECK(t.sessions.count() == 1);
	CHECK_FALSE(t.view(1).play);
}

TEST_CASE("with Other only the sessions managed through the connection are renewed, whatever id it names",
	  "[satipsession]")
{
	Table t;
	const int64_t t0 = t.now;
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kOther) == 200);
	// Conn 3 manages the first from here on.
	REQUIRE(t.options(3, 1) == 200);

	t.now += 30000;
	CHECK(t.send(3, "PAUSE", "stream=2", "Session: " + t.id[2] + "\r\n") == 501);
	CHECK(t.send(4, "GET_PARAMETER", "", "Session: " + t.id[2] + "\r\n") == 501);
	CHECK(t.send(4, "GET_PARAMETER", "", "Session: 9999999999\r\n") == 501);
	CHECK_FALSE(t.sessions.holds(4));
	CHECK(endingAt(t.sessions, t0 + 60000) == listOf(2));
	CHECK(endingAt(t.sessions, t.now + 60000) == listOf(1, 2));
	// Conn 3 does not manage the second from then on.
	t.now += 20000;
	REQUIRE(t.send(3, "OPTIONS", "") == 200);
	CHECK(endingAt(t.sessions, t0 + 60000) == listOf(2));
	CHECK(endingAt(t.sessions, t.now + 59999) == listOf(2));
}

TEST_CASE("a SETUP whose preparation failed is answered 503 after expiry and renewal", "[satipsession]")
{
	Table t(3);
	const int64_t t0 = t.now;
	// Conn 1 manages both; conn 2 renews the second 10 s later.
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kOther) == 200);
	REQUIRE(t.options(1, 2) == 200);
	t.now = t0 + 10000;
	REQUIRE(t.send(2, "OPTIONS", "") == 200);
	CHECK(endingAt(t.sessions, t0 + 60000) == listOf(1));

	// What the SETUP would have needed was not to be had.
	t.now = t0 + 60000;
	t.ready = false;
	// A Session header without a session comes before it.
	CHECK(t.send(1, "SETUP", std::string("?") + kAstra, std::string("Session: 9999999999\r\n") + kUdp) == 454);
	CHECK(t.steps.size() == 2);
	CHECK(t.setup(1, kAstra) == 503);
	CHECK(t.steps.size() == 1);
	CHECK_FALSE(t.reply().created);
	CHECK(t.sessions.count() == 1);
	// The second one was renewed by both.
	CHECK(endingAt(t.sessions, t0 + 70000).empty());
	CHECK(endingAt(t.sessions, t0 + 120000) == listOf(2));

	// The first one ended before the reply, and conn 1 still manages the second.
	Table u(3);
	REQUIRE(u.setup(1, kAstra) == 200);
	REQUIRE(u.setup(2, kOther) == 200);
	REQUIRE(u.options(1, 2) == 200);
	u.now = t0 + 10000;
	REQUIRE(u.send(2, "OPTIONS", "") == 200);
	u.now = t0 + 60000;
	u.ready = false;
	CHECK(u.setup(1, kAstra) == 503);
	REQUIRE(u.steps.size() == 2);
	CHECK(u.steps[0].kind == Step::End);
	CHECK(u.steps[0].stream == 1);
	CHECK(u.steps[0].timed_out);
	CHECK(u.steps[0].last_of.empty());
	CHECK(u.steps[1].kind == Step::Reply);
	CHECK(u.sessions.holds(1));
}

TEST_CASE("rekey moves the sessions of a provisional key and no others", "[satipsession]")
{
	Table t(4);
	t.from(2, kHome, "hw:02005e100001");
	t.from(3, kAway);
	REQUIRE(t.setup(1, kAstra) == 200);
	REQUIRE(t.setup(2, kAstra) == 200);
	REQUIRE(t.setup(3, kAstra) == 200);

	std::vector<Step> out;
	t.sessions.rekey("ip:192.0.2.10", "hw:02005e100007", false, out);
	CHECK(out.empty());
	CHECK(t.sessions.count() == 3);
	std::set<std::string> keys;
	t.sessions.ownerKeys(keys);
	CHECK(keys == std::set<std::string>({ "hw:02005e100001", "hw:02005e100007", "ip:192.0.2.20" }));
	t.sessions.endKeys(std::set<std::string>({ "hw:02005e100007" }), out);
	REQUIRE(out.size() == 1);
	CHECK(out[0].stream == 1);

	// With end they end at once.
	out.clear();
	REQUIRE(t.setup(4, kAstra) == 200);
	t.sessions.rekey("ip:192.0.2.10", "hw:02005e100008", true, out);
	REQUIRE(out.size() == 1);
	CHECK(out[0].kind == Step::End);
	CHECK(out[0].stream == 4);
	CHECK_FALSE(out[0].timed_out);
	CHECK(out[0].conns == listOf(4));
	CHECK(t.sessions.count() == 2);
	keys.clear();
	t.sessions.ownerKeys(keys);
	CHECK(keys == std::set<std::string>({ "hw:02005e100001", "ip:192.0.2.20" }));
}
