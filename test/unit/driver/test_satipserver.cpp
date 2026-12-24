/*
 * test_satipserver.cpp - the SAT>IP server over its sockets
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped server over real sockets on the loopback, with
 * a backend that lends no tuner but records what it is asked.
 */

#include "support/catch.hpp"
#include "support/accept4.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <driver/satip/satipdesc.h>
#include <driver/satip/satiplist.h>
#include <driver/satip/satiprtsp.h>
#include <driver/satip/satipserver.h>
#include <driver/satip/satipssdp.h>

namespace
{

int64_t nowMs()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The transport stream a lend of the fake sends, seven packets: each data
   packet carries it, and the client tells it by kLendMark behind the first
   sync byte. */
const char kLendMark[] = "LEND";
const size_t kLendData = 7 * satip::kTsPacket;

/* A lend of the fake: what the session's sender sends while the lend has the
   turn, from the sockets and the count the ask was given. It takes the turn
   at its first update with play, or a set time later on a thread of its own,
   and then sends the data packets of the start and its first report, which
   names tuner 9 with lock 1. The thread sends the reports on the session's
   beat and empty packets after kRtpEmptyMs, and data packets only where
   data_every_ms says so. Everything it sends goes out under its lock, which
   an update with play false takes: once that returns, it sends nothing. */
struct FakeLend : public satip::Datagrams
{
	int rtp_fd;
	int rtcp_fd;
	std::shared_ptr<satip::SenderCount> count;
	int64_t (*clock)();
	int64_t data_every_ms;
	unsigned first_packets;
	std::unique_ptr<satip::RtpOut> out;

	std::mutex m;
	std::set<uint16_t> pids;
	bool play;
	bool updated;           // an update came
	bool started;           // an update with play came
	bool took;              // it took the turn once
	bool held_back;         // gave the turn up and waits until it may take it back
	bool silent;            // keeps the turn and sends nothing
	bool dead;              // cannot go on: sends nothing
	int64_t take_at_ms;     // nowMs() from which the thread may take the turn
	int64_t data_ms;        // the clock at its last data packet
	std::atomic<bool> stop;
	std::thread thread;

	FakeLend(const satip::Backend::Sender &to, const satip::Tuned &tuned, int64_t (*_clock)(), int64_t _data_every_ms,
		 unsigned _first_packets)
		: rtp_fd(to.rtp_fd), rtcp_fd(to.rtcp_fd), count(to.count), clock(_clock), data_every_ms(_data_every_ms),
		  first_packets(_first_packets), play(false), updated(false), started(false), took(false),
		  held_back(false), silent(false), dead(false), take_at_ms(0), data_ms(0), stop(false)
	{
		out.reset(new satip::RtpOut(*this, to.ssrc, tuned, 0, count->reportEveryMs()));
	}

	~FakeLend()
	{
		stop = true;
		if (thread.joinable())
			thread.join();
		close(rtp_fd);
		close(rtcp_fd);
	}

	Sent rtp(const unsigned char *p, size_t n)
	{
		return satip::sendPacket(rtp_fd, p, n);
	}

	Sent rtcp(const unsigned char *p, size_t n)
	{
		return satip::sendPacket(rtcp_fd, p, n);
	}

	void data(int64_t now)
	{
		unsigned char ts[kLendData];
		memset(ts, 0xff, sizeof(ts));
		for (size_t at = 0; at < sizeof(ts); at += satip::kTsPacket)
			ts[at] = 0x47;
		memcpy(ts + 1, kLendMark, sizeof(kLendMark) - 1);
		out->ts(ts, sizeof(ts), now);
		data_ms = now;
	}

	/* Under m: the turn, and what is due with it. The time is read once
	   the turn is taken. */
	void takeLocked()
	{
		bool after_yield = false;
		const satip::RtpCount from = count->takeForLend(after_yield);
		out->resume(from, after_yield);
		const int64_t now = clock();
		if (!took)
			for (unsigned i = 0; i < std::max(first_packets, 1u); ++i)
				data(now);
		took = true;
		out->tick(now, true);
		count->lendSet(out->count());
	}

	void run()
	{
		while (!stop)
		{
			{
				std::lock_guard<std::mutex> g(m);
				if (play && !dead)
				{
					if (!count->lendHasTurn())
					{
						if (!held_back && nowMs() >= take_at_ms)
							takeLocked();
					}
					else if (!silent)
					{
						const int64_t now = clock();
						if (data_every_ms > 0 && now - data_ms >= data_every_ms)
							data(now);
						out->tick(now, true);
						count->lendSet(out->count());
					}
				}
			}
			usleep(1000);
		}
	}

	/* What an update tells it, under m. An update with play that comes
	   first takes the turn at once, or has the thread take it delay_ms
	   later; one with other pids gives the turn up until let back. */
	void updateLocked(const std::set<uint16_t> &want, bool _play, int64_t delay_ms)
	{
		const bool other = started && want != pids;
		updated = true;
		pids = want;
		out->setPids(pids);
		play = _play;
		if (!play || dead)
			return;
		if (!started)
		{
			started = true;
			take_at_ms = nowMs() + delay_ms;
			if (delay_ms == 0)
				takeLocked();
			thread = std::thread([this] { run(); });
		}
		else if (other && count->lendHasTurn())
			yieldLocked();
	}

	void yieldLocked()
	{
		out->drop();
		held_back = true;
		count->lendYield();
	}
};

struct FakeBackend : public satip::Backend
{
	std::mutex m;
	std::condition_variable changed;
	std::vector<std::string> log;
	std::deque<int> verdicts;       // the answers to the next asks, then fallback
	int fallback;
	bool hold;                      // an ask waits until this is taken away
	int entered;                    // asks begun
	uint32_t serials;
	std::map<uint32_t, State> states;
	std::map<uint32_t, std::shared_ptr<FakeLend> > lends;
	/* count_next.packets: the data packets a lend sends when it first takes
	   the turn, one at least. */
	satip::RtpCount count_next;
	int64_t (*clock)();             // what the lends read the time from
	int64_t data_every_ms;          // the lends send a data packet this often once they have the turn; 0: never
	int64_t takeover_ms;            // how long after its first update with play a lend takes the turn
	bool fail_first;                // the first update of the next lend fails, which ends it
	bool fail_later;                // the next update of a lend that has sent fails, which ends it
	bool log_states;                // a look at a lend is logged as "state <serial>"
	int fe;                         // the frontend a granted ask is served by, counted from 1
	uint32_t shift_khz;             // how far beside the frequency asked for it is tuned
	bool stall;                     // a look at a lend waits until this is taken away
	int stalled;                    // looks that have waited
	int passing;                    // looks that may go on while the stall stays
	uint32_t mute_serial;           // the lend whose mute lets the held ask go; 0: none
	bool mute_done;
	std::string mute_saw;           // the ask that began behind that mute
	std::vector<satipmatch::ListEntry> list;  // what channels() gives, under m

	FakeBackend()
		: fallback(satip::AskBusy), hold(false), entered(0), serials(0), clock(satip::monoMs), data_every_ms(0),
		  takeover_ms(0), fail_first(false), fail_later(false), log_states(false), fe(1), shift_khz(0),
		  stall(false), stalled(0), passing(0), mute_serial(0), mute_done(false)
	{
	}

	~FakeBackend()
	{
		std::map<uint32_t, std::shared_ptr<FakeLend> > left;
		{
			std::lock_guard<std::mutex> g(m);
			left.swap(lends);
		}
	}

	/* Under m: the lend ends with its thread and its sockets. */
	void dropLend(uint32_t serial)
	{
		lends.erase(serial);
	}

	int ask(const satipmatch::Ask &ask, const Sender &to, Lend &out)
	{
		const int rtp_fd = to.rtp_fd, rtcp_fd = to.rtcp_fd;
		std::unique_lock<std::mutex> l(m);
		++entered;
		std::ostringstream line;
		line << "ask " << ask.freq_khz;
		log.push_back(line.str());
		changed.notify_all();
		while (hold)
			changed.wait(l);
		int verdict = fallback;
		if (!verdicts.empty())
		{
			verdict = verdicts.front();
			verdicts.pop_front();
		}
		if (verdict == satip::AskGranted)
		{
			out.channel = 0x1000 + ask.freq_khz;
			out.serial = ++serials;
			out.tuned.src = ask.src;
			out.tuned.fe = fe;
			out.tuned.s2 = ask.s2;
			out.tuned.freq_khz = ask.freq_khz + shift_khz;
			out.tuned.sr_ksym = ask.sr_ksym;
			out.tuned.pol = ask.pol;
			states[out.serial] = Runs;
			// What its reports say: tuner 9, which no frontend of a test has.
			satip::Tuned told = out.tuned;
			told.fe = 9;
			lends[out.serial] = std::make_shared<FakeLend>(to, told, clock, data_every_ms, count_next.packets);
		}
		else
		{
			close(rtp_fd);
			close(rtcp_fd);
		}
		std::ostringstream done;
		done << "asked " << verdict;
		log.push_back(done.str());
		changed.notify_all();
		return verdict;
	}

	/* Tells the lend before the log hears of it: a line with play=1 of its
	   first update stands there once the lend has sent and taken the
	   turn, unless its takeover is delayed. An update set to fail ends the
	   lend first. */
	bool update(const Lend &l, const std::set<uint16_t> &pids, bool play)
	{
		std::unique_lock<std::mutex> g(m);
		std::ostringstream line;
		line << "update " << l.serial << " play=" << play << " pids=";
		for (std::set<uint16_t>::const_iterator it = pids.begin(); it != pids.end(); ++it)
			line << (it == pids.begin() ? "" : ",") << *it;
		bool runs = states.count(l.serial) && states[l.serial] != Gone;
		std::map<uint32_t, std::shared_ptr<FakeLend> >::iterator f = lends.find(l.serial);
		if (runs && f != lends.end())
		{
			FakeLend &lend = *f->second;
			std::unique_lock<std::mutex> h(lend.m);
			const bool first = !lend.updated, sent = lend.took;
			if ((first && fail_first) || (sent && fail_later))
			{
				(first ? fail_first : fail_later) = false;
				h.unlock();
				dropLend(l.serial);
				states[l.serial] = Gone;
				runs = false;
			}
			else
				lend.updateLocked(pids, play, takeover_ms);
		}
		log.push_back(line.str());
		changed.notify_all();
		if (mute_serial && l.serial == mute_serial && !play)
		{
			// Once: the held ask goes on, and the server thread waits here for the ask that begins next.
			mute_serial = 0;
			const int before = entered;
			const size_t from = log.size();
			hold = false;
			changed.notify_all();
			// The first one from here on: the lend thread may be further by the time this thread runs again.
			if (changed.wait_for(g, std::chrono::seconds(2), [&] { return entered > before; }))
				for (size_t i = from; i < log.size() && mute_saw.empty(); ++i)
					if (log[i].compare(0, 4, "ask ") == 0)
						mute_saw = log[i];
			mute_done = true;
			changed.notify_all();
		}
		return runs;
	}

	/* The lend keeps the turn and sends nothing more, as one that hangs in
	   its driver: its state stays Runs. */
	void silence(uint32_t serial)
	{
		std::lock_guard<std::mutex> g(m);
		std::map<uint32_t, std::shared_ptr<FakeLend> >::iterator f = lends.find(serial);
		REQUIRE(f != lends.end());
		std::lock_guard<std::mutex> h(f->second->m);
		f->second->silent = true;
	}

	/* The lend gives the turn up, as for a new filter, until retake(). */
	void yieldTurn(uint32_t serial)
	{
		std::lock_guard<std::mutex> g(m);
		std::map<uint32_t, std::shared_ptr<FakeLend> >::iterator f = lends.find(serial);
		REQUIRE(f != lends.end());
		std::lock_guard<std::mutex> h(f->second->m);
		f->second->yieldLocked();
	}

	/* The lend may take the turn back, which its thread does at once. */
	void retake(uint32_t serial)
	{
		std::lock_guard<std::mutex> g(m);
		std::map<uint32_t, std::shared_ptr<FakeLend> >::iterator f = lends.find(serial);
		REQUIRE(f != lends.end());
		std::lock_guard<std::mutex> h(f->second->m);
		f->second->held_back = false;
	}

	/* Whether the lend has the turn of its session. */
	bool hasTurn(uint32_t serial)
	{
		std::lock_guard<std::mutex> g(m);
		std::map<uint32_t, std::shared_ptr<FakeLend> >::iterator f = lends.find(serial);
		return f != lends.end() && f->second->count->lendHasTurn();
	}

	void holdAsks()
	{
		std::lock_guard<std::mutex> g(m);
		hold = true;
	}

	/* When the lend with this serial is muted, the held ask goes on and
	   the caller of the mute waits for the next ask to begin. */
	void onMute(uint32_t serial)
	{
		std::lock_guard<std::mutex> g(m);
		mute_serial = serial;
		mute_done = false;
		mute_saw.clear();
	}

	/* The ask that began behind that mute; "none" where none did within
	   two seconds, "no mute" where the lend was not muted within ms. */
	std::string afterMute(int ms)
	{
		std::unique_lock<std::mutex> g(m);
		if (!changed.wait_for(g, std::chrono::milliseconds(ms), [&] { return mute_done; }))
			return "no mute";
		return mute_saw.empty() ? "none" : mute_saw;
	}

	State state(const Lend &l)
	{
		std::unique_lock<std::mutex> g(m);
		if (log_states)
		{
			std::ostringstream line;
			line << "state " << l.serial;
			log.push_back(line.str());
		}
		if (stall)
		{
			++stalled;
			changed.notify_all();
			while (stall && passing == 0)
				changed.wait(g);
			if (stall)
				--passing;
		}
		return states.count(l.serial) ? states[l.serial] : Gone;
	}

	/* Holds the server thread where it looks at the lend of a session, once
	   in each of its passes. False when it does not come by within ms. */
	bool stallServer(int ms)
	{
		std::unique_lock<std::mutex> g(m);
		stall = true;
		const int before = stalled;
		return changed.wait_for(g, std::chrono::milliseconds(ms), [&] { return stalled > before; });
	}

	/* Lets the held server thread go on until it looks at the lend again. */
	bool nextPass(int ms)
	{
		std::unique_lock<std::mutex> g(m);
		const int before = stalled;
		++passing;
		changed.notify_all();
		return changed.wait_for(g, std::chrono::milliseconds(ms), [&] { return stalled > before; });
	}

	void end(const Lend &l)
	{
		std::lock_guard<std::mutex> g(m);
		std::ostringstream line;
		line << "end " << l.serial;
		log.push_back(line.str());
		states.erase(l.serial);
		dropLend(l.serial);
		changed.notify_all();
	}

	void channels(std::vector<satipmatch::ListEntry> &out)
	{
		std::lock_guard<std::mutex> g(m);
		out = list;
	}

	void setList(const std::vector<satipmatch::ListEntry> &l)
	{
		std::lock_guard<std::mutex> g(m);
		list = l;
	}

	/* Gone: the box took the lend, which ends with its thread and its
	   sockets before the server can see the state. Failed, Displaced and
	   Recalled: it cannot go on, gives the turn up and sends nothing
	   more. */
	void set(uint32_t serial, State s)
	{
		std::lock_guard<std::mutex> g(m);
		std::map<uint32_t, std::shared_ptr<FakeLend> >::iterator f = lends.find(serial);
		if (s == Gone)
			dropLend(serial);
		else if (s != Runs && f != lends.end())
		{
			std::lock_guard<std::mutex> h(f->second->m);
			f->second->dead = true;
			f->second->yieldLocked();
		}
		states[serial] = s;
	}

	int count(const std::string &prefix)
	{
		std::lock_guard<std::mutex> g(m);
		int n = 0;
		for (size_t i = 0; i < log.size(); ++i)
			if (log[i].compare(0, prefix.size(), prefix) == 0)
				++n;
		return n;
	}

	// The place of the first entry that starts with prefix, -1 for none.
	int at(const std::string &prefix)
	{
		std::lock_guard<std::mutex> g(m);
		for (size_t i = 0; i < log.size(); ++i)
			if (log[i].compare(0, prefix.size(), prefix) == 0)
				return (int) i;
		return -1;
	}

	std::string last(const std::string &prefix)
	{
		std::lock_guard<std::mutex> g(m);
		for (size_t i = log.size(); i > 0; --i)
			if (log[i - 1].compare(0, prefix.size(), prefix) == 0)
				return log[i - 1];
		return "";
	}

	bool waitCount(const std::string &prefix, int n, int ms)
	{
		const int64_t until = nowMs() + ms;
		while (count(prefix) < n)
		{
			if (nowMs() >= until)
				return false;
			usleep(5000);
		}
		return true;
	}

	/* The last entry that starts with prefix: as soon as it is line, or
	   as it is when ms have passed. A server that took the grant of a
	   tuner before it read the PLAY has updated the lend once already,
	   and for a request it hands the answer to the connection before it
	   updates the lend. */
	std::string waitLast(const std::string &prefix, const std::string &line, int ms)
	{
		const int64_t until = nowMs() + ms;
		for (;;)
		{
			const int64_t left = until - nowMs();
			const std::string at = last(prefix);
			if (at == line || left <= 0)
				return at;
			usleep((useconds_t) (left < 5 ? left : 5) * 1000);
		}
	}

	void letGo()
	{
		std::lock_guard<std::mutex> g(m);
		hold = false;
		stall = false;
		changed.notify_all();
	}
};

satip::ServerConfig quick(unsigned sessions = 2)
{
	satip::ServerConfig c = satip::defaultConfig(sessions);
	c.sessions.retry_ms = 300;
	c.rtcp_ms = 40;
	return c;
}

struct Client
{
	int tcp;
	int rtp;
	int rtcp;
	int rtp_port;
	int port;
	int cseq;
	std::string session;
	int stream;
	/* The ports the server sends from, 0 before a SETUP. */
	int server_rtp;
	int server_rtcp;

	/* rcvbuf: the receive buffer of the connection in bytes, set before it
	   is made; 0: as the system sets it. from: the loopback address the
	   connection comes from, 127.0.0.1 where NULL. */
	explicit Client(int server_port, int rcvbuf = 0, const char *from = NULL)
		: tcp(-1), rtp(-1), rtcp(-1), rtp_port(0), port(server_port), cseq(0), stream(-1), server_rtp(0),
		  server_rtcp(0)
	{
		tcp = socket(AF_INET, SOCK_STREAM, 0);
		if (rcvbuf > 0)
			REQUIRE(setsockopt(tcp, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) == 0);
		if (from)
		{
			struct sockaddr_in me = loopback(0);
			me.sin_addr.s_addr = inet_addr(from);
			REQUIRE(bind(tcp, (struct sockaddr *) &me, sizeof(me)) == 0);
		}
		struct sockaddr_in a = loopback(server_port);
		REQUIRE(connect(tcp, (struct sockaddr *) &a, sizeof(a)) == 0);
		// Two ports in a row, as a client names them.
		for (int attempt = 0; attempt < 50 && rtcp < 0; ++attempt)
		{
			rtp = socket(AF_INET, SOCK_DGRAM, 0);
			struct sockaddr_in b = loopback(0);
			socklen_t len = sizeof(b);
			REQUIRE(bind(rtp, (struct sockaddr *) &b, sizeof(b)) == 0);
			REQUIRE(getsockname(rtp, (struct sockaddr *) &b, &len) == 0);
			rtp_port = ntohs(b.sin_port);
			rtcp = socket(AF_INET, SOCK_DGRAM, 0);
			struct sockaddr_in c = loopback(rtp_port + 1);
			if (rtp_port >= 65535 || bind(rtcp, (struct sockaddr *) &c, sizeof(c)) != 0)
			{
				close(rtp);
				close(rtcp);
				rtp = rtcp = -1;
			}
		}
		REQUIRE(rtcp >= 0);
	}

	~Client()
	{
		hangUp();
		if (rtp >= 0)
			close(rtp);
		if (rtcp >= 0)
			close(rtcp);
	}

	void hangUp()
	{
		if (tcp >= 0)
			close(tcp);
		tcp = -1;
	}

	// The port the connection comes from, 0 where it is not known.
	int localPort() const
	{
		struct sockaddr_in a;
		socklen_t len = sizeof(a);
		return getsockname(tcp, (struct sockaddr *) &a, &len) == 0 ? ntohs(a.sin_port) : 0;
	}

	static struct sockaddr_in loopback(int p)
	{
		struct sockaddr_in a;
		memset(&a, 0, sizeof(a));
		a.sin_family = AF_INET;
		a.sin_port = htons((uint16_t) p);
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		return a;
	}

	std::string base() const
	{
		std::ostringstream u;
		u << "rtsp://127.0.0.1:" << port << "/";
		return u.str();
	}

	std::string text(const std::string &method, const std::string &uri, const std::string &headers)
	{
		std::ostringstream r;
		r << method << " " << uri << " RTSP/1.0\r\nCSeq: " << ++cseq << "\r\n" << headers << "\r\n";
		return r.str();
	}

	void sendText(const std::string &t)
	{
		REQUIRE(send(tcp, t.data(), t.size(), MSG_NOSIGNAL) == (ssize_t) t.size());
	}

	// One response with its body, or what came before the peer closed or the time ran out.
	std::string response(int ms = 2000)
	{
		std::string got;
		const int64_t until = nowMs() + ms;
		size_t want = std::string::npos;
		while (got.size() < want)
		{
			struct pollfd p;
			p.fd = tcp;
			p.events = POLLIN;
			const int64_t left = until - nowMs();
			if (left <= 0 || poll(&p, 1, (int) left) <= 0)
				break;
			char c;
			if (recv(tcp, &c, 1, 0) <= 0)
				break;
			got += c;
			if (want == std::string::npos && got.size() >= 4 && got.compare(got.size() - 4, 4, "\r\n\r\n") == 0)
				want = got.size() + (size_t) atoi(header(got, "Content-Length").c_str());
		}
		return got;
	}

	static std::string body(const std::string &response)
	{
		const size_t at = response.find("\r\n\r\n");
		return at == std::string::npos ? "" : response.substr(at + 4);
	}

	// True when the peer has closed the connection within ms.
	bool closed(int ms = 2000)
	{
		struct pollfd p;
		p.fd = tcp;
		p.events = POLLIN;
		char c;
		return poll(&p, 1, ms) > 0 && recv(tcp, &c, 1, 0) == 0;
	}

	std::string ask(const std::string &method, const std::string &uri, const std::string &headers = "")
	{
		sendText(text(method, uri, headers));
		return response();
	}

	static int status(const std::string &response)
	{
		return response.compare(0, 9, "RTSP/1.0 ") == 0 ? atoi(response.c_str() + 9) : -1;
	}

	static std::string header(const std::string &response, const std::string &name)
	{
		const size_t at = response.find("\r\n" + name + ": ");
		if (at == std::string::npos)
			return "";
		const size_t from = at + name.size() + 4;
		return response.substr(from, response.find("\r\n", from) - from);
	}

	std::string transport() const
	{
		std::ostringstream t;
		t << "Transport: RTP/AVP;unicast;client_port=" << rtp_port << "-" << rtp_port + 1 << "\r\n";
		return t.str();
	}

	/* more: headers beside the transport. */
	int setup(const std::string &query, const std::string &more = "")
	{
		const std::string r = ask("SETUP", base() + query, transport() + more);
		if (status(r) == 200)
		{
			session = header(r, "Session");
			session = session.substr(0, session.find(';'));
			stream = atoi(header(r, "com.ses.streamID").c_str());
			const std::string way = header(r, "Transport");
			const size_t at = way.find(";server_port=");
			REQUIRE(at != std::string::npos);
			REQUIRE(sscanf(way.c_str() + at, ";server_port=%d-%d", &server_rtp, &server_rtcp) == 2);
		}
		return status(r);
	}

	/* Closes the RTP or the RTCP port for the server and opens it again. The
	   socket keeps the port and takes only what comes from one other port:
	   its own, or the one the server sends from. */
	void shutPort(int fd)
	{
		const struct sockaddr_in a = loopback(fd == rtp ? rtp_port : rtp_port + 1);
		REQUIRE(connect(fd, (const struct sockaddr *) &a, sizeof(a)) == 0);
	}

	void openPort(int fd)
	{
		const struct sockaddr_in a = loopback(fd == rtp ? server_rtp : server_rtcp);
		REQUIRE(connect(fd, (const struct sockaddr *) &a, sizeof(a)) == 0);
	}

	std::string streamUri(const std::string &query) const
	{
		std::ostringstream u;
		u << base() << "stream=" << stream << query;
		return u.str();
	}

	int play(const std::string &query = "")
	{
		return status(ask("PLAY", streamUri(query), "Session: " + session + "\r\n"));
	}

	int teardown()
	{
		return status(ask("TEARDOWN", streamUri(""), "Session: " + session + "\r\n"));
	}

	/* Names the session of o from here on. */
	void adopt(const Client &o)
	{
		session = o.session;
		stream = o.stream;
	}

	/* The header that names the session of this client. */
	std::string named() const
	{
		return "Session: " + session + "\r\n";
	}

	/* What waits to be read on the connection, in bytes. */
	int waiting() const
	{
		int n = 0;
		return ioctl(tcp, FIONREAD, &n) == 0 ? n : -1;
	}

	/* True while the connection neither ended nor brought anything within ms. */
	bool open(int ms = 100)
	{
		struct pollfd p;
		p.fd = tcp;
		p.events = POLLIN;
		return poll(&p, 1, ms) == 0;
	}

	// One datagram, empty when none came in time.
	static std::string datagram(int fd, int ms)
	{
		struct pollfd p;
		p.fd = fd;
		p.events = POLLIN;
		if (poll(&p, 1, ms) <= 0)
			return "";
		char buf[2048];
		const ssize_t n = recv(fd, buf, sizeof(buf), 0);
		return n > 0 ? std::string(buf, (size_t) n) : "";
	}

	void drain(int fd)
	{
		while (!datagram(fd, 0).empty())
			;
	}

	// What comes on fd within ms.
	static std::vector<std::string> datagrams(int fd, int ms)
	{
		std::vector<std::string> out;
		const int64_t until = nowMs() + ms;
		for (int64_t left = ms; left > 0; left = until - nowMs())
		{
			const std::string d = datagram(fd, (int) left);
			if (!d.empty())
				out.push_back(d);
		}
		return out;
	}

	/* The lock flag of the next RTCP packet, -1 when none came in time. */
	int lock(int ms = 1000)
	{
		return lockOf(datagram(rtcp, ms));
	}

	/* The lock flag an RTCP packet tells, -1 where it tells none. */
	static int lockOf(const std::string &d)
	{
		const size_t at = d.find("tuner=");
		if (at == std::string::npos)
			return -1;
		// tuner=<fe>,<level>,<lock>,...
		size_t comma = d.find(',', at);
		comma = comma == std::string::npos ? comma : d.find(',', comma + 1);
		return comma == std::string::npos ? -1 : atoi(d.c_str() + comma + 1);
	}

	/* Whether an RTCP packet is a report of a lend of the fake. */
	static bool lendReport(const std::string &d)
	{
		return d.find("tuner=9,") != std::string::npos;
	}

	/* The next report the server sent itself: those of a lend before it are
	   passed over. Empty when none came within ms. */
	std::string serverReport(int ms = 1000)
	{
		const int64_t until = nowMs() + ms;
		for (;;)
		{
			const int64_t left = until - nowMs();
			const std::string d = datagram(rtcp, left > 0 ? (int) left : 0);
			if (d.empty() || !lendReport(d))
				return d;
		}
	}

	/* The lock flag of the next report the server sent itself, -1 when none
	   came within ms. */
	int serverLock(int ms = 1000)
	{
		return lockOf(serverReport(ms));
	}
};

/* What a client reads of an RTP packet. lend: a data packet of a lend of the
   fake. */
struct RtpIn
{
	bool     ok;
	int      type;
	uint16_t seq;
	uint32_t ts;
	size_t   payload;
	bool     lend;
};

uint32_t word32(const std::string &d, size_t at)
{
	const unsigned char *p = (const unsigned char *) d.data() + at;
	return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

RtpIn rtpIn(const std::string &d)
{
	RtpIn r;
	r.ok = d.size() >= satip::kRtpHeader && ((unsigned char) d[0] & 0xc0) == 0x80;
	r.type = r.ok ? (unsigned char) d[1] & 0x7f : -1;
	r.seq = r.ok ? (uint16_t) (((unsigned char) d[2] << 8) | (unsigned char) d[3]) : 0;
	r.ts = r.ok ? word32(d, 4) : 0;
	r.payload = r.ok ? d.size() - satip::kRtpHeader : 0;
	r.lend = r.payload == kLendData && d.compare(satip::kRtpHeader + 1, sizeof(kLendMark) - 1, kLendMark) == 0;
	return r;
}

/* The packets and the bytes a sender report counts. */
uint32_t reportPackets(const std::string &d)
{
	return d.size() >= 28 ? word32(d, 20) : 0;
}

uint32_t reportOctets(const std::string &d)
{
	return d.size() >= 28 ? word32(d, 24) : 0;
}

/* The RTP time a sender report was sent at. */
uint32_t reportTime(const std::string &d)
{
	return d.size() >= 28 ? word32(d, 16) : 0;
}

const char kTune[] = "?src=1&freq=11954&pol=h&msys=dvbs&sr=27500&pids=0,17";
const char kOther[] = "?src=1&freq=12188&pol=h&msys=dvbs&sr=27500&pids=0,18";

struct Running
{
	FakeBackend backend;
	CSatipServer server;

	explicit Running(const satip::ServerConfig &c = quick()) : server(backend, c)
	{
		REQUIRE(server.Start(0));
		REQUIRE(server.Port() > 0);
	}

	// The backend has its channel list before the server starts.
	Running(const satip::ServerConfig &c, const std::vector<satipmatch::ListEntry> &list) : server(backend, c)
	{
		backend.setList(list);
		REQUIRE(server.Start(0));
		REQUIRE(server.Port() > 0);
	}

	~Running()
	{
		backend.letGo();
		server.Stop();
	}
};

/* As many OPTIONS as one read of the server takes, numbered from 1. Their
   answers are longer than what the smallest buffers of a connection hold. */
std::string optionsBatch(int &count)
{
	std::string all;
	count = 0;
	for (;;)
	{
		std::ostringstream rq;
		rq << "OPTIONS * RTSP/1.0\r\nCSeq: " << count + 1 << "\r\n\r\n";
		if (all.size() + rq.str().size() > 4000)
			break;
		all += rq.str();
		++count;
	}
	return all;
}

/* A datagram socket, bound to the loopback address or to every address. Its
   steps tell whether they went through and assert nothing. */
struct Datagrams
{
	int fd;
	int port;

	Datagrams() : fd(-1), port(0)
	{
	}

	~Datagrams()
	{
		shut();
	}

	/* A free port on the loopback address, or one that is free on every
	   address. */
	bool open(bool every_address = false)
	{
		fd = socket(AF_INET, SOCK_DGRAM, 0);
		struct sockaddr_in a = Client::loopback(0);
		socklen_t len = sizeof(a);
		if (every_address)
			a.sin_addr.s_addr = htonl(INADDR_ANY);
		if (fd < 0 || bind(fd, (struct sockaddr *) &a, sizeof(a)) != 0 ||
		    getsockname(fd, (struct sockaddr *) &a, &len) != 0)
			return false;
		port = ntohs(a.sin_port);
		return true;
	}

	void shut()
	{
		if (fd >= 0)
			close(fd);
		fd = -1;
	}

	bool send(int to_port, const std::string &text)
	{
		const struct sockaddr_in a = Client::loopback(to_port);
		return sendto(fd, text.data(), text.size(), 0, (const struct sockaddr *) &a, sizeof(a)) ==
		       (ssize_t) text.size();
	}

	/* To the group searches go to, by way of the loopback interface. */
	bool sendGroup(int to_port, const std::string &text)
	{
		struct ip_mreqn via;
		memset(&via, 0, sizeof(via));
		via.imr_ifindex = (int) if_nametoindex("lo");
		if (via.imr_ifindex <= 0 || setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &via, sizeof(via)) != 0)
			return false;
		struct sockaddr_in a = Client::loopback(to_port);
		a.sin_addr.s_addr = inet_addr("239.255.255.250");
		return sendto(fd, text.data(), text.size(), 0, (const struct sockaddr *) &a, sizeof(a)) ==
		       (ssize_t) text.size();
	}

	/* One datagram and the port it came from, empty when none came in time. */
	std::string get(int ms, int *from_port = NULL)
	{
		struct pollfd p;
		p.fd = fd;
		p.events = POLLIN;
		if (poll(&p, 1, ms) <= 0)
			return "";
		char buf[4096];
		struct sockaddr_in from;
		socklen_t len = sizeof(from);
		const ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *) &from, &len);
		if (n <= 0)
			return "";
		if (from_port)
			*from_port = ntohs(from.sin_port);
		return std::string(buf, (size_t) n);
	}

	/* True where no datagram came within ms. One without a byte is one,
	   and a socket that is not open or cannot be asked is not silent. */
	bool silent(int ms)
	{
		if (fd < 0)
			return false;
		const int64_t until = nowMs() + ms;
		for (;;)
		{
			const int64_t left = until - nowMs();
			struct pollfd p;
			p.fd = fd;
			p.events = POLLIN;
			const int ready = poll(&p, 1, left > 0 ? (int) left : 0);
			if (ready == 0)
				return true;
			if (ready > 0 || errno != EINTR)
				return false;
		}
	}

	/* The next n datagrams, fewer where they do not come within ms. For
	   what a held server thread has sent: a datagram may be under way
	   when its sender has gone on. */
	std::vector<std::string> next(size_t n, int ms)
	{
		std::vector<std::string> out;
		const int64_t until = nowMs() + ms;
		while (out.size() < n)
		{
			const int64_t left = until - nowMs();
			const std::string d = get(left > 0 ? (int) left : 0);
			if (d.empty())
				break;
			out.push_back(d);
		}
		return out;
	}

	/* What comes within ms. */
	std::vector<std::string> all(int ms)
	{
		std::vector<std::string> out;
		const int64_t until = nowMs() + ms;
		for (int64_t left = ms; left > 0; left = until - nowMs())
		{
			const std::string d = get((int) left);
			if (!d.empty())
				out.push_back(d);
		}
		return out;
	}
};

/* The same socket for a test case: a step that fails ends the case. */
struct Udp : public Datagrams
{
	Udp()
	{
		REQUIRE(open());
	}

	void to(int to_port, const std::string &text)
	{
		REQUIRE(send(to_port, text));
	}

	void toGroup(int to_port, const std::string &text)
	{
		REQUIRE(sendGroup(to_port, text));
	}
};

/* The UDP sockets of this process that are bound to port: the inode of
   each, and the size of the first datagram that waits in it, 0 where none
   waits or that one is empty. The descriptors are asked, not
   /proc/net/udp: that lists the sockets of every process in the network
   namespace, and a read of it can leave one out while another process
   closes a socket. */
std::map<unsigned long, long> udpSockets(int port)
{
	std::map<unsigned long, long> out;
	DIR *d = opendir("/proc/self/fd");
	if (!d)
		return out;
	while (struct dirent *e = readdir(d))
	{
		if (e->d_name[0] == '.')
			continue;
		const int fd = atoi(e->d_name);
		struct stat st;
		int type = 0, waits = 0;
		socklen_t type_len = sizeof(type);
		struct sockaddr_in a;
		socklen_t len = sizeof(a);
		memset(&a, 0, sizeof(a));
		if (fstat(fd, &st) == 0 && S_ISSOCK(st.st_mode) &&
		    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_len) == 0 && type == SOCK_DGRAM &&
		    getsockname(fd, (struct sockaddr *) &a, &len) == 0 && a.sin_family == AF_INET &&
		    ntohs(a.sin_port) == port && ioctl(fd, FIONREAD, &waits) == 0)
			out[(unsigned long) st.st_ino] = waits;
	}
	closedir(d);
	return out;
}

const char kDeviceType[] = "urn:ses-com:device:SatIPServer:1";

satip::Device testDevice(unsigned tuners = 2)
{
	satip::Device d;
	d.friendly_name = "Neutrino test";
	d.model = "Test box";
	d.version = "1.0";
	d.url = "https://example.org/";
	d.serial = "0123456789ab";
	d.uuid = "4e455554-5249-1e4f-8000-0123456789ab";
	d.tuners = tuners;
	return d;
}

std::string searchFor(const std::string &st)
{
	return "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: " + st +
	       "\r\n\r\n";
}

/* What a server runs with that announces itself on the loopback interface:
   its rounds go to rx_port, searches reach it on ssdp_port. */
satip::ServerConfig announcedConfig(int ssdp_port, int rx_port)
{
	satip::ServerConfig config = quick();
	config.announce = true;
	config.loopback = true;
	config.ssdp_port = ssdp_port;
	config.ssdp_to = Client::loopback(rx_port);
	config.device = testDevice();
	config.identity.uuid = config.device.uuid;
	config.identity.boot_id = 7;
	config.identity.server = "Linux/1.0 UPnP/1.1 Neutrino/test";
	return config;
}

/* A server that announces itself on the loopback interface. Its rounds go
   to rx; searches reach it on ssdp_port. */
struct Announced
{
	Udp rx;
	/* Holds the port of the searches until the server has it: a port
	   given up before could go to a socket of another process. */
	Datagrams port_hold;
	// port_hold keeps the port to itself, so the server cannot bind it.
	bool keep_port;
	int ssdp_port;
	// The socket the server takes its searches from, 0 where it is not known.
	unsigned long ssdp_inode;
	satip::ServerConfig config;
	FakeBackend backend;
	std::unique_ptr<CSatipServer> server;

	Announced() : keep_port(false), ssdp_port(0), ssdp_inode(0)
	{
		REQUIRE(port_hold.open(true));
		ssdp_port = port_hold.port;
		config = announcedConfig(ssdp_port, rx.port);
	}

	/* From here on a socket that shares the port can bind it as well. */
	void sharePort()
	{
		const int on = 1;
		REQUIRE(setsockopt(port_hold.fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
	}

	~Announced()
	{
		if (server)
		{
			backend.letGo();
			server->Stop();
		}
	}

	void start()
	{
		if (!keep_port)
			sharePort();
		const std::map<unsigned long, long> before = udpSockets(config.ssdp_port);
		// Held by now, where the server has a port for searches at all.
		REQUIRE(before.empty() == (config.ssdp_port == 0));
		server.reset(new CSatipServer(backend, config));
		REQUIRE(server->Start(0));
		const std::map<unsigned long, long> after = udpSockets(config.ssdp_port);
		// What was at the port of the searches held it all the while.
		for (std::map<unsigned long, long>::const_iterator it = before.begin(); it != before.end(); ++it)
			REQUIRE(after.count(it->first) == 1);
		// A search could go to this socket instead of the server's.
		if (!keep_port)
			port_hold.shut();
		// The server's socket is the one that is new there.
		size_t fresh = 0;
		for (std::map<unsigned long, long>::const_iterator it = after.begin(); it != after.end(); ++it)
			if (!before.count(it->first))
			{
				ssdp_inode = it->first;
				++fresh;
			}
		if (fresh != 1)
			ssdp_inode = 0;
	}

	/* What the messages of an announcement of d carry. */
	satip::Identity identity(unsigned boot_id, const satip::Device &d) const
	{
		satip::Identity id = config.identity;
		id.boot_id = boot_id;
		id.config_id = satip::configIdOf(d);
		return id;
	}

	satip::Identity identity(unsigned boot_id = 7) const
	{
		return identity(boot_id, config.device);
	}

	std::string location() const
	{
		std::ostringstream u;
		u << "http://127.0.0.1:" << server->Port() << "/desc.xml";
		return u.str();
	}

	/* The answers to one search sent to the server's own address. */
	std::vector<std::string> search(const std::string &st, int ms = 300)
	{
		Udp me;
		me.to(ssdp_port, searchFor(st));
		return me.all(ms);
	}

	/* True where a search sent to the server's own address gets no
	   datagram back within ms. */
	bool unanswered(const std::string &st, int ms = 300)
	{
		Udp me;
		me.to(ssdp_port, searchFor(st));
		return me.silent(ms);
	}

	/* The size of the first datagram that waits in the server's socket, 0
	   where none waits or that one is empty, -1 where the socket is not
	   known or is gone. */
	long searchBytes() const
	{
		const std::map<unsigned long, long> at = udpSockets(config.ssdp_port);
		const std::map<unsigned long, long>::const_iterator it = at.find(ssdp_inode);
		return ssdp_inode == 0 || it == at.end() ? -1 : it->second;
	}

	/* Puts a search from me into the socket of a server whose thread is
	   held: the socket was empty, and the search waits there afterwards. */
	void searchHeld(Udp &me)
	{
		REQUIRE(searchBytes() == 0);
		me.to(ssdp_port, searchFor(kDeviceType));
		const int64_t until = nowMs() + 1000;
		while (searchBytes() <= 0 && nowMs() < until)
			usleep(1000);
		REQUIRE(searchBytes() > 0);
	}
};

/* The three messages of a round, from got[at] on. */
void requireRound(const std::vector<std::string> &got, size_t at, const satip::Identity &id, bool alive,
		  const std::string &location)
{
	REQUIRE(got.size() >= at + 3);
	for (int i = 0; i < satip::kSsdpNames; ++i)
		REQUIRE(got[at + i] == satip::notify(id, i, alive, location));
}

/* An announced server with a session that holds a tuner: its thread looks
   at the backend in each of its passes, where a test holds it to hand it
   several changes at once. The two rounds of the start are over. */
struct Lent : public Announced
{
	std::unique_ptr<Client> client;

	explicit Lent(const satip::Device *d = NULL)
	{
		if (d)
			config.device = *d;
		backend.fallback = satip::AskGranted;
		start();
		client.reset(new Client(server->Port()));
		REQUIRE(client->setup(kTune) == 200);
		REQUIRE(client->play() == 200);
		REQUIRE(backend.waitCount("update", 1, 1000));
		REQUIRE(rx.all(1400).size() == 6);
	}
};

/* Stops a server from a thread of its own while a test holds the server
   thread. */
struct Stopper
{
	FakeBackend &backend;
	std::atomic<long> tid;
	std::thread thread;

	Stopper(CSatipServer &server, FakeBackend &b)
		: backend(b), tid(0), thread([this, &server] { tid = syscall(SYS_gettid); server.Stop(); })
	{
	}

	// Lets the server thread go, which the stop waits for.
	~Stopper()
	{
		backend.letGo();
		thread.join();
	}

	/* True once the thread sleeps: Stop() asks the server thread to end
	   before it waits for it, and does nothing before that it could sleep
	   in. */
	bool waits(int ms)
	{
		const int64_t until = nowMs() + ms;
		while (!sleeps())
		{
			if (nowMs() >= until)
				return false;
			usleep(1000);
		}
		return true;
	}

	bool sleeps() const
	{
		const long id = tid;
		if (id == 0)
			return false;
		char path[64], line[512] = "";
		snprintf(path, sizeof(path), "/proc/self/task/%ld/stat", id);
		FILE *f = fopen(path, "r");
		if (!f)
			return false;
		if (!fgets(line, sizeof(line), f))
			line[0] = '\0';
		fclose(f);
		// The state stands behind the name, which is in brackets and may hold any character.
		const char *name_end = strrchr(line, ')');
		return name_end && name_end[1] == ' ' && name_end[2] == 'S';
	}
};

/* An answer to a search for one of the three names, whatever its date. */
void requireAnswer(const std::string &got, const satip::Identity &id, int which, const std::string &location)
{
	const std::string date = Client::header(got, "DATE");
	REQUIRE(date.size() == 29);
	REQUIRE(got == satip::searchAnswer(id, which, location, date));
}

/* What a GET for path brings, and that the server hangs up behind it. */
std::string httpGet(int port, const std::string &path)
{
	Client c(port);
	c.sendText("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
	const std::string a = c.response();
	REQUIRE(c.closed());
	return a;
}

/* Two descriptions with the same number. */
void sameNumber(satip::Device &a, satip::Device &b)
{
	std::map<unsigned, std::string> seen;
	for (int i = 0; i < 50000; ++i)
	{
		std::ostringstream name;
		name << "Neutrino box " << i;
		satip::Device d = testDevice();
		d.friendly_name = name.str();
		const unsigned id = satip::configIdOf(d);
		if (seen.count(id))
		{
			a = testDevice();
			a.friendly_name = seen[id];
			b = d;
			return;
		}
		seen[id] = d.friendly_name;
	}
	FAIL("no two names with the same number");
}

/* Stands in for the neighbour table of the box. Every connection of a test
   comes from the loopback address, so the device behind one is told by the
   port it comes from. */
std::mutex neighbours_lock;
std::map<int, int> neighbours;           // the port of a peer and the number of its device
std::vector<std::string> neighbours_on;  // the interface each call asked for

bool hwOf(const struct sockaddr_in &peer, const std::string &ifname, unsigned char mac[6])
{
	std::lock_guard<std::mutex> g(neighbours_lock);
	neighbours_on.push_back(ifname);
	const std::map<int, int>::const_iterator it = neighbours.find(ntohs(peer.sin_port));
	if (it == neighbours.end())
		return false;
	const unsigned char of[6] = { 0x02, 0x00, 0x5e, 0x10, 0x00, (unsigned char) it->second };
	memcpy(mac, of, sizeof(of));
	return true;
}

/* The key the server knows the device with that number by. */
std::string hwKey(int device)
{
	char key[32];
	snprintf(key, sizeof(key), "hw:02005e1000%02x", device);
	return key;
}

/* The table for one test case, empty before and after it. */
struct Neighbours
{
	Neighbours()
	{
		clear();
	}

	~Neighbours()
	{
		clear();
	}

	static void clear()
	{
		std::lock_guard<std::mutex> g(neighbours_lock);
		neighbours.clear();
		neighbours_on.clear();
	}

	/* The connection of c comes from the device with that number. To be
	   said before the connection's first SETUP or DESCRIBE. */
	void is(const Client &c, int device)
	{
		std::lock_guard<std::mutex> g(neighbours_lock);
		neighbours[c.localPort()] = device;
	}

	std::vector<std::string> asked()
	{
		std::lock_guard<std::mutex> g(neighbours_lock);
		return neighbours_on;
	}
};

/* A server on the loopback interface that knows a device by what the table
   above tells about its connection. */
satip::ServerConfig watched(unsigned sessions = 2)
{
	satip::ServerConfig c = quick(sessions);
	c.loopback = true;
	c.hw_of = hwOf;
	return c;
}

satip::AccessRules rulesOf(satip::AccessMode mode, const std::string &allowed = "", const std::string &blocked = "")
{
	satip::AccessRules r;
	r.mode = mode;
	if (!allowed.empty())
		r.allowed.insert(allowed);
	if (!blocked.empty())
		r.blocked.insert(blocked);
	return r;
}

std::vector<satip::SeenEvent> taken(CSatipServer &server)
{
	std::vector<satip::SeenEvent> out;
	server.TakeSeen(out);
	return out;
}

struct CountingWatcher : public satip::Watcher
{
	std::atomic<int> calls;

	CountingWatcher() : calls(0)
	{
	}

	void deviceSeen()
	{
		++calls;
	}
};

/* The files this process has open. */
size_t openFiles()
{
	size_t n = 0;
	if (DIR *d = opendir("/proc/self/fd"))
	{
		while (struct dirent *e = readdir(d))
			if (e->d_name[0] >= '0' && e->d_name[0] <= '9')
				++n;
		closedir(d);
	}
	return n;
}

std::string tune(int mhz)
{
	std::ostringstream q;
	q << "?src=1&freq=" << mhz << "&pol=h&msys=dvbs&sr=27500&pids=0";
	return q.str();
}

/* The port of the peer of a connected socket, 0 for any other. */
int peerPort(int fd)
{
	struct sockaddr_in a;
	socklen_t len = sizeof(a);
	if (getpeername(fd, (struct sockaddr *) &a, &len) != 0 || a.sin_family != AF_INET)
		return 0;
	return ntohs(a.sin_port);
}

/* Where the clock of a staged server starts. */
const int64_t kT0 = 1000000;

/* What a case sets about the thread of a staged server through the hooks of
   satip::ServerConfig: its clock, a round it holds before it waits, and how
   much of what it sends to a client's connection goes out. Clients are told
   by the port they come from. One staged server at a time. */
struct Stage
{
	std::mutex m;
	std::condition_variable changed;
	int64_t now;
	// The clock becomes jump_to once a send to the client at jump_port took bytes; 0: none.
	int jump_port;
	int64_t jump_to;
	/* Run in the server thread, with the server's descriptor, once a send
	   to the client at after_port handed over all it was given; 0: none. */
	int after_port;
	std::function<void(int)> after;
	bool hold;
	bool parked;
	// The server thread is in its wait: the round before has ended, clock readings and all.
	bool waiting;
	unsigned long polls;
	// The connections of these clients are readable in the round that is let go.
	std::vector<int> ready;
	// The next round does not see what these clients sent.
	std::vector<int> hidden;
	// What a client's connection may still take of what the server sends; none: all of it.
	std::map<int, long> budget;
	// The clock as each wait began, and the time the server would wait.
	std::vector<std::pair<int64_t, int> > waits;
	// A wait ends only when something is ready, or after two seconds; how long the server would wait is not heeded.
	bool sleepy;

	Stage()
	{
		reset();
	}

	void reset()
	{
		std::lock_guard<std::mutex> g(m);
		now = kT0;
		jump_port = 0;
		jump_to = 0;
		after_port = 0;
		after = nullptr;
		hold = false;
		parked = false;
		waiting = false;
		polls = 0;
		ready.clear();
		hidden.clear();
		budget.clear();
		waits.clear();
		sleepy = false;
		changed.notify_all();
	}

	/* When the server would wake from its last wait without anything
	   ready, on the clock: the clock as that wait began plus its time. */
	int64_t wakeAt()
	{
		std::lock_guard<std::mutex> g(m);
		return waits.empty() ? 0 : waits.back().first + waits.back().second;
	}

	std::vector<std::pair<int64_t, int> > waited()
	{
		std::lock_guard<std::mutex> g(m);
		return waits;
	}

	void sleep(bool on)
	{
		std::lock_guard<std::mutex> g(m);
		sleepy = on;
	}

	/* The server thread goes on as it would without a stage. */
	void letGo()
	{
		std::lock_guard<std::mutex> g(m);
		hold = false;
		budget.clear();
		changed.notify_all();
	}

	/* The clock at t, once the server thread has ended the round it is
	   in: a round that sent an answer the client has read already may
	   still read the clock after it, and does so before the change. */
	void set(int64_t t)
	{
		std::unique_lock<std::mutex> g(m);
		if (!changed.wait_for(g, std::chrono::milliseconds(2000), [&] { return waiting; }))
		{
			g.unlock();
			FAIL("the server thread did not end its round within two seconds");
		}
		now = t;
	}

	/* Waits until the server thread has begun n more rounds. */
	bool rounds(int n, int ms = 2000)
	{
		std::unique_lock<std::mutex> g(m);
		const unsigned long until = polls + (unsigned long) n;
		return changed.wait_for(g, std::chrono::milliseconds(ms), [&] { return polls >= until; });
	}

	/* The clock at t, and a whole round of the server thread run with it. */
	bool passTo(int64_t t)
	{
		set(t);
		return rounds(2);
	}

	/* Holds the server thread before it waits next. False when it does not
	   come there within ms. */
	bool holdRound(int ms = 2000)
	{
		std::unique_lock<std::mutex> g(m);
		hold = true;
		return changed.wait_for(g, std::chrono::milliseconds(ms), [&] { return parked; });
	}

	/* Lets the held round go on with the clock at t, and with the
	   connections of the clients at these ports readable in it. Returns
	   once the server thread has left the hold: a holdRound() right after
	   it holds the next round, not this one again. */
	void release(int64_t t, const std::vector<int> &ports = std::vector<int>())
	{
		std::unique_lock<std::mutex> g(m);
		now = t;
		ready = ports;
		hold = false;
		changed.notify_all();
		changed.wait_for(g, std::chrono::milliseconds(2000), [&] { return !parked; });
	}

	void hide(int port)
	{
		std::lock_guard<std::mutex> g(m);
		hidden.push_back(port);
	}

	/* What the server may still send to the client at port, in bytes. */
	void limit(int port, long bytes)
	{
		std::lock_guard<std::mutex> g(m);
		budget[port] = bytes;
	}

	void unlimit(int port)
	{
		std::lock_guard<std::mutex> g(m);
		budget.erase(port);
	}

	void jumpAfterSend(int port, int64_t t)
	{
		std::lock_guard<std::mutex> g(m);
		jump_port = port;
		jump_to = t;
	}

	void afterSend(int port, std::function<void(int)> f)
	{
		std::lock_guard<std::mutex> g(m);
		after_port = port;
		after = f;
	}
};

Stage stage;

int64_t stagedClock()
{
	std::lock_guard<std::mutex> g(stage.m);
	return stage.now;
}

ssize_t stagedSend(int fd, const void *buf, size_t len, int flags)
{
	const int port = peerPort(fd);
	const size_t given = len;
	{
		std::lock_guard<std::mutex> g(stage.m);
		const std::map<int, long>::const_iterator b = stage.budget.find(port);
		if (b != stage.budget.end())
		{
			if (b->second <= 0)
			{
				errno = EAGAIN;
				return -1;
			}
			if ((long) len > b->second)
				len = (size_t) b->second;
		}
	}
	const ssize_t r = send(fd, buf, len, flags);
	if (r > 0)
	{
		std::lock_guard<std::mutex> g(stage.m);
		const std::map<int, long>::iterator b = stage.budget.find(port);
		if (b != stage.budget.end())
			b->second -= (long) r;
		if (stage.jump_port != 0 && stage.jump_port == port)
		{
			stage.now = stage.jump_to;
			stage.jump_port = 0;
		}
	}
	std::function<void(int)> after;
	if (r > 0 && (size_t) r == given)
	{
		std::lock_guard<std::mutex> g(stage.m);
		if (stage.after_port != 0 && stage.after_port == port)
		{
			after.swap(stage.after);
			stage.after_port = 0;
		}
	}
	if (after)
		after(fd);
	return r;
}

/* A connection the server may send nothing to is not waited for to take
   something: the server would not wait at all then. */
int stagedPoll(struct pollfd *fds, nfds_t n, int timeout)
{
	std::vector<int> want, hide;
	std::set<int> full;
	bool sleepy;
	{
		std::unique_lock<std::mutex> g(stage.m);
		++stage.polls;
		stage.waiting = true;
		stage.waits.push_back(std::make_pair(stage.now, timeout));
		sleepy = stage.sleepy;
		stage.changed.notify_all();
		if (stage.hold)
		{
			stage.parked = true;
			stage.changed.notify_all();
			while (stage.hold)
				stage.changed.wait(g);
			stage.parked = false;
			stage.changed.notify_all();
		}
		want.swap(stage.ready);
		hide.swap(stage.hidden);
		for (std::map<int, long>::const_iterator b = stage.budget.begin(); b != stage.budget.end(); ++b)
			if (b->second <= 0)
				full.insert(b->first);
	}
	std::vector<int> ports(n);
	for (nfds_t i = 0; i < n; ++i)
	{
		ports[i] = peerPort(fds[i].fd);
		if (full.count(ports[i]))
			fds[i].events &= ~POLLOUT;
	}
	int r = 0;
	if (want.empty())
		r = poll(fds, n, sleepy ? 2000 : timeout);
	else
		for (const int64_t until = nowMs() + 2000;;)
		{
			r = poll(fds, n, 0);
			size_t seen = 0;
			for (size_t w = 0; w < want.size(); ++w)
				for (nfds_t i = 0; i < n; ++i)
					if (ports[i] == want[w] && (fds[i].revents & POLLIN))
					{
						++seen;
						break;
					}
			if (r < 0 || seen == want.size() || nowMs() >= until)
				break;
			usleep(1000);
		}
	for (nfds_t i = 0; i < n; ++i)
		if (std::find(hide.begin(), hide.end(), ports[i]) != hide.end())
			fds[i].revents &= ~POLLIN;
	{
		std::lock_guard<std::mutex> g(stage.m);
		stage.waiting = false;
	}
	return r;
}

/* A server on the stage, started. */
struct Staged
{
	FakeBackend backend;
	std::unique_ptr<CSatipServer> server;

	explicit Staged(satip::ServerConfig c = quick())
	{
		stage.reset();
		// One clock for the server and its lends.
		backend.clock = stagedClock;
		c.clock = stagedClock;
		c.send = stagedSend;
		c.poll = stagedPoll;
		server.reset(new CSatipServer(backend, c));
		REQUIRE(server->Start(0));
	}

	~Staged()
	{
		stage.letGo();
		backend.letGo();
		server->Stop();
		stage.reset();
	}

	int port() const
	{
		return server->Port();
	}
};

/* The lowest descriptor this process has free: while it is lowered, the
   limit of open files leaves the process that one number alone. */
struct OneFreeFile
{
	struct rlimit was;
	bool lowered;

	OneFreeFile() : lowered(false)
	{
		REQUIRE(getrlimit(RLIMIT_NOFILE, &was) == 0);
	}

	~OneFreeFile()
	{
		restore();
	}

	void lower()
	{
		const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
		REQUIRE(fd >= 0);
		close(fd);
		struct rlimit low = was;
		low.rlim_cur = (rlim_t) fd + 1;
		REQUIRE(setrlimit(RLIMIT_NOFILE, &low) == 0);
		lowered = true;
	}

	void restore()
	{
		if (lowered)
			setrlimit(RLIMIT_NOFILE, &was);
		lowered = false;
	}
};

} // namespace

TEST_CASE("the SAT>IP server answers OPTIONS and refuses what it does not serve", "[driver][satipserver]")
{
	Running r;
	Client c(r.server.Port());

	const std::string options = c.ask("OPTIONS", c.base());
	REQUIRE(Client::status(options) == 200);
	REQUIRE(Client::header(options, "Public") == "OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN");
	REQUIRE(Client::header(options, "CSeq") == "1");

	REQUIRE(Client::status(c.ask("PAUSE", c.base())) == 501);
	REQUIRE(Client::status(c.ask("DESCRIBE", c.base())) == 404);
	REQUIRE(Client::status(c.ask("SETUP", c.base() + kTune, "Transport: RTP/AVP/TCP;interleaved=0-1\r\n")) == 461);
	REQUIRE(Client::status(c.ask("PLAY", c.base() + "stream=1", "Session: 0000000001\r\n")) == 454);
	REQUIRE(r.backend.count("ask") == 0);
}

TEST_CASE("the SAT>IP server takes connections where the kernel has no accept4()", "[driver][satipserver]")
{
	Accept4Fails missing(ENOSYS);
	Running r;
	Client c(r.server.Port());

	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	REQUIRE(missing.calls() > 0);
}

/* The server's wait is at most 100 ms, and every second round leaves the
   listen socket out: some twenty rounds a second, and without the pause
   many thousands. */
TEST_CASE("a connection the SAT>IP server cannot take does not keep its thread busy", "[driver][satipserver]")
{
	Staged s;
	Client first(s.port());
	REQUIRE(Client::status(first.ask("OPTIONS", first.base())) == 200);

	std::unique_ptr<Client> waiting;
	{
		Accept4Fails full(EMFILE);
		waiting.reset(new Client(s.port()));
		CHECK_FALSE(stage.rounds(200, 1000));
		CHECK(full.calls() > 0);
		CHECK(full.calls() < 100);
		CHECK(Client::status(first.ask("OPTIONS", first.base())) == 200);
	}
	CHECK(Client::status(waiting->ask("OPTIONS", waiting->base())) == 200);
}

TEST_CASE("the SAT>IP server answers SETUP and PLAY before a tuner is there", "[driver][satipserver]")
{
	Running r;
	r.backend.hold = true;
	Client c(r.server.Port());

	const int64_t t0 = nowMs();
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.session.size() == 10);
	REQUIRE(c.stream == 1);
	REQUIRE(c.play() == 200);
	REQUIRE(nowMs() - t0 < 1000);
	// The ask is under way and has not come back.
	REQUIRE(r.backend.waitCount("ask", 1, 1000));
	REQUIRE(r.backend.count("asked") == 0);
	// Meanwhile the client is told that nothing is locked, and is served.
	REQUIRE(c.lock() == 0);
	REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "Session: " + c.session + "\r\n")) == 200);
}

TEST_CASE("a session without a free tuner is asked for again after the pause", "[driver][satipserver]")
{
	Running r;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);

	REQUIRE(r.backend.waitCount("asked 1", 1, 1000));
	const int64_t first = nowMs();
	REQUIRE(c.lock() == 0);
	REQUIRE(r.backend.waitCount("asked 1", 2, 2000));
	// Not before the pause has passed.
	REQUIRE(nowMs() - first >= 250);
	REQUIRE(r.backend.count("update") == 0);
}

TEST_CASE("a transponder that is unknown or does not lock is asked for once", "[driver][satipserver]")
{
	const int verdict = GENERATE(int(satip::AskNotFound), int(satip::AskFailed), int(satip::AskNoAnswer));
	Running r;
	r.backend.fallback = verdict;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);

	REQUIRE(r.backend.waitCount("asked", 1, 1000));
	REQUIRE(c.lock() == 0);
	usleep(700 * 1000);
	REQUIRE(r.backend.count("ask ") == 1);

	// The same tune data again: the client wants another try.
	REQUIRE(c.play(kTune) == 200);
	REQUIRE(r.backend.waitCount("asked", 2, 1000));
	usleep(500 * 1000);
	REQUIRE(r.backend.count("ask ") == 2);
}

TEST_CASE("a granted tuner is told the pids and the play, and the server stops its own RTCP",
	  "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	r.backend.data_every_ms = 20;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);

	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	/* The sockets the ask got reach the client's two ports: a data packet of
	   the lend, behind empty packets of the server, and a report of the
	   lend with lock 1. */
	RtpIn first;
	first.lend = false;
	for (int i = 0; i < 50 && !first.lend; ++i)
	{
		first = rtpIn(Client::datagram(c.rtp, 200));
		REQUIRE(first.ok);
		CHECK((first.lend || first.payload == 0));
	}
	REQUIRE(first.lend);
	std::string d;
	for (int i = 0; i < 50 && !Client::lendReport(d); ++i)
		d = Client::datagram(c.rtcp, 200);
	REQUIRE(Client::lendReport(d));
	CHECK(Client::lockOf(d) == 1);

	// From here the lend sends and reports; the server is silent.
	const std::vector<std::string> rtp = Client::datagrams(c.rtp, 300);
	REQUIRE_FALSE(rtp.empty());
	for (size_t i = 0; i < rtp.size(); ++i)
		CHECK(rtpIn(rtp[i]).lend);
	const std::vector<std::string> reports = Client::datagrams(c.rtcp, 300);
	REQUIRE_FALSE(reports.empty());
	for (size_t i = 0; i < reports.size(); ++i)
		CHECK(Client::lendReport(reports[i]));

	// A change of the pids reaches the lend.
	REQUIRE(c.play("?addpids=100&delpids=17") == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,100", 1000) == "update 1 play=1 pids=0,100");
	REQUIRE(r.backend.count("ask ") == 1);

	REQUIRE(c.teardown() == 200);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	// Muted first, on the server's thread, then given back.
	REQUIRE(r.backend.last("update 1") == "update 1 play=0 pids=");
	REQUIRE(r.backend.at("update 1 play=0") < r.backend.at("end 1"));
	REQUIRE(Client::status(c.ask("PLAY", c.streamUri(""), "Session: " + c.session + "\r\n")) == 454);
}

TEST_CASE("a SETUP without PLAY gets a tuner that stays muted", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));
	REQUIRE(r.backend.last("update 1") == "update 1 play=0 pids=0,17");
	REQUIRE(c.lock(300) == -1);
}

TEST_CASE("a tuner the box takes back is asked for again", "[driver][satipserver]")
{
	Running r;
	r.backend.verdicts.push_back(satip::AskGranted);
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	c.drain(c.rtcp);

	const int64_t t0 = nowMs();
	r.backend.set(1, satip::Backend::Gone);
	// Within a second the client reads from the server that nothing is locked.
	REQUIRE(c.serverLock(1000) == 0);
	REQUIRE(nowMs() - t0 < 1000);
	REQUIRE(r.backend.waitCount("ask ", 2, 2000));
	REQUIRE(nowMs() - t0 >= 250);
	// The lend was gone already: nothing to give back.
	REQUIRE(r.backend.count("end") == 0);
}

TEST_CASE("a lend whose filter failed is given back and not asked for again", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	c.drain(c.rtcp);

	r.backend.set(1, satip::Backend::Failed);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	REQUIRE(c.serverLock(1000) == 0);
	usleep(700 * 1000);
	REQUIRE(r.backend.count("end") == 1);
	REQUIRE(r.backend.count("ask ") == 1);
}

TEST_CASE("a lend whose demux went elsewhere is given back and asked for again", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));

	r.backend.set(1, satip::Backend::Displaced);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	REQUIRE(r.backend.waitCount("ask ", 2, 2000));
	REQUIRE(r.backend.count("end 1") == 1);
}

TEST_CASE("a lend whose tuner the box asked back is given back and asked for again", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	c.drain(c.rtcp);

	r.backend.set(1, satip::Backend::Recalled);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	// Told it has no tuner, and it stays the session it was.
	REQUIRE(c.serverLock(1000) == 0);
	REQUIRE(r.backend.waitCount("ask ", 2, 2000));
	REQUIRE(r.backend.waitCount("update 2", 1, 2000));
	REQUIRE(r.backend.count("end 1") == 1);
}

TEST_CASE("new tune data end the lend before the next is asked for", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));
	c.drain(c.rtcp);

	REQUIRE(c.play(kOther) == 200);
	REQUIRE(r.backend.waitCount("update 2", 1, 2000));
	const int mute = r.backend.at("update 1 play=0");
	const int end = r.backend.at("end 1");
	const int ask = r.backend.at("ask 12188000");
	REQUIRE(mute >= 0);
	REQUIRE(mute < end);
	REQUIRE(end < ask);
	REQUIRE(r.backend.last("update 2") == "update 2 play=1 pids=0,18");
	REQUIRE(r.backend.count("ask ") == 2);
}

TEST_CASE("of two retunes in one segment only the last is asked for", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup("?src=1&freq=10744&pol=h&msys=dvbs&sr=22000") == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));

	const std::string session = "Session: " + c.session + "\r\n";
	c.sendText(c.text("PLAY", c.streamUri(kTune), session) + c.text("PLAY", c.streamUri(kOther), session));
	REQUIRE(Client::status(c.response()) == 200);
	REQUIRE(Client::status(c.response()) == 200);
	REQUIRE(r.backend.waitCount("update 2", 1, 2000));
	REQUIRE(r.backend.count("ask 11954000") == 0);
	REQUIRE(r.backend.count("ask 12188000") == 1);
}

TEST_CASE("an answer the client has overtaken gives its tuner back", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	r.backend.hold = true;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("ask 11954000", 1, 1000));

	// While that ask is under way the client tunes elsewhere.
	REQUIRE(c.play(kOther) == 200);
	usleep(150 * 1000);
	REQUIRE(r.backend.count("ask ") == 1);
	r.backend.letGo();

	REQUIRE(r.backend.waitCount("end 1", 1, 2000));
	REQUIRE(r.backend.waitCount("update 2", 1, 2000));
	REQUIRE(r.backend.last("update 2") == "update 2 play=1 pids=0,18");
	REQUIRE(r.backend.count("update 1 play=1") == 0);
}

TEST_CASE("a client that hangs up gives its tuner back at its timeout", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");

	c.hangUp();
	REQUIRE(stage.passTo(kT0 + 59999));
	CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	REQUIRE(stage.passTo(kT0 + 60000));
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
	usleep(300 * 1000);
	REQUIRE(s.backend.count("end") == 1);
	REQUIRE(s.backend.count("ask ") == 1);
}

TEST_CASE("a session that ends before its turn is not asked for", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	r.backend.hold = true;
	Client a(r.server.Port()), b(r.server.Port());
	table.is(a, 1);
	table.is(b, 2);
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("ask ", 1, 1000));
	// b's ask waits behind a's, which the backend holds
	REQUIRE(b.setup(kOther) == 200);
	usleep(150 * 1000);
	SECTION("it ends with a TEARDOWN")
	{
		REQUIRE(b.teardown() == 200);
	}
	SECTION("its device is blocked while it has no connection")
	{
		b.hangUp();
		usleep(150 * 1000);
		const std::string before = Client::body(a.ask("DESCRIBE", a.base(), "Accept: application/sdp\r\n"));
		REQUIRE(before.find("a=control:stream=2\r\n") != std::string::npos);
		r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(2)));
		const std::string after = Client::body(a.ask("DESCRIBE", a.base(), "Accept: application/sdp\r\n"));
		CHECK(after.find("a=control:stream=1\r\n") != std::string::npos);
		CHECK(after.find("a=control:stream=2\r\n") == std::string::npos);
	}
	SECTION("the server stops while it has no connection")
	{
		b.hangUp();
		usleep(150 * 1000);
		std::thread release([&r]() {
			usleep(200 * 1000);
			r.backend.letGo();
		});
		r.server.Stop();
		release.join();
		CHECK(r.backend.count("ask 12188000") == 0);
		return;
	}
	usleep(150 * 1000);

	r.backend.letGo();
	REQUIRE(r.backend.waitCount("asked ", 1, 1000));
	// a is asked for again after its pause; b never
	REQUIRE(r.backend.waitCount("ask ", 2, 1000));
	REQUIRE(r.backend.count("ask 12188000") == 0);
	REQUIRE(r.backend.count("ask 11954000") == 2);
}

TEST_CASE("an ask that waits takes the tune data that replaced its own", "[driver][satipserver]")
{
	Running r;
	r.backend.hold = true;
	Client a(r.server.Port()), b(r.server.Port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("ask ", 1, 1000));
	// b's ask waits behind a's, which the backend holds
	REQUIRE(b.setup(kOther) == 200);
	usleep(150 * 1000);
	REQUIRE(b.play("?src=1&freq=12345&pol=h&msys=dvbs&sr=27500&pids=0,19") == 200);
	usleep(150 * 1000);

	r.backend.letGo();
	REQUIRE(r.backend.waitCount("ask 12345000", 1, 1000));
	REQUIRE(r.backend.count("ask 12188000") == 0);
}

TEST_CASE("a session without tune data gets empty packets and RTCP without lock, and no tuner is asked for",
	  "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup("") == 200);
	REQUIRE(c.play() == 200);
	const RtpIn empty = rtpIn(Client::datagram(c.rtp, 1000));
	REQUIRE(empty.ok);
	CHECK(empty.payload == 0);
	REQUIRE(c.lock(1000) == 0);
	REQUIRE(r.backend.count("ask ") == 0);

	// tune data with a later PLAY bring the tuner
	REQUIRE(c.play(kTune) == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));
	REQUIRE(r.backend.last("update 1") == "update 1 play=1 pids=0,17");
}

TEST_CASE("the server's own RTCP goes on from what the session's lends have sent", "[driver][satipserver]")
{
	Running r;
	r.backend.verdicts.push_back(satip::AskGranted);
	// Twelve data packets as the lend takes the turn, and no more.
	r.backend.count_next.packets = 12;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	// They are sent and counted once this stands in the log.
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	c.drain(c.rtcp);

	r.backend.set(1, satip::Backend::Gone);
	const std::string report = c.serverReport(1000);
	REQUIRE(report.size() >= 28);
	CHECK(Client::lockOf(report) == 0);
	// Empty packets count as packets without bytes.
	CHECK(reportPackets(report) >= 12);
	CHECK(reportOctets(report) == 12 * 7 * 188);
}

TEST_CASE("a client that falls silent loses its session after the timeout", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sessions.timeout_s = 1;
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));

	const int64_t t0 = nowMs();
	REQUIRE(r.backend.waitCount("end 1", 1, 3000));
	REQUIRE(nowMs() - t0 >= 800);
	REQUIRE(r.backend.count("end") == 1);
	// The connection the session was managed through ends with it.
	REQUIRE(c.closed());
	Client again(r.server.Port());
	again.adopt(c);
	REQUIRE(again.play() == 454);
}

/* The clock of the stage in steps of half a second up to until_ms, or until
   backend's log has an entry that starts with prefix: whether it has. A lend
   sends one packet a step, on its own thread, and a closed port is told at
   every other one: once a second, as a system tells of it. */
bool stepUntil(FakeBackend &backend, const std::string &prefix, int64_t until_ms)
{
	while (stagedClock() < until_ms)
	{
		REQUIRE(stage.passTo(stagedClock() + 500));
		if (backend.waitCount(prefix, 1, 10))
			return true;
	}
	return false;
}

TEST_CASE("a client whose RTP port is closed loses its tuner within seconds", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	REQUIRE_FALSE(stepUntil(s.backend, "end 1", kT0 + 2500));

	c.shutPort(c.rtp);
	REQUIRE(stepUntil(s.backend, "end 1", kT0 + 12500));
	CHECK(stagedClock() >= kT0 + 2500 + satip::kClosedForMs);
	CHECK(stagedClock() <= kT0 + 7500);
	// It ends as one whose time ran out: its connection goes with it.
	CHECK(c.closed());
	Client again(s.port());
	again.adopt(c);
	CHECK(again.play() == 454);
}

TEST_CASE("a session without a tuner ends as well when the client's RTP port is closed", "[driver][satipserver]")
{
	Staged s;
	Client c(s.port());
	REQUIRE(c.setup("") == 200);
	REQUIRE(c.play() == 200);
	c.shutPort(c.rtp);
	while (c.open(0) && stagedClock() < kT0 + 10000)
		REQUIRE(stage.passTo(stagedClock() + 500));
	CHECK(stagedClock() >= kT0 + satip::kClosedForMs);
	CHECK(stagedClock() <= kT0 + 5000);
	CHECK(c.closed());
}

TEST_CASE("a client that opens its RTP port late keeps its session, and so does one without an RTCP port",
	  "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	c.shutPort(c.rtp);
	c.shutPort(c.rtcp);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	REQUIRE_FALSE(stepUntil(s.backend, "end 1", kT0 + 1000));
	c.openPort(c.rtp);
	CHECK_FALSE(stepUntil(s.backend, "end 1", kT0 + 6000));
	CHECK_FALSE(Client::datagram(c.rtp, 1000).empty());
	CHECK(Client::status(c.ask("OPTIONS", c.base(), c.named())) == 200);
}

TEST_CASE("the server's reports pause once one found the RTCP port closed", "[driver][satipserver]")
{
	Staged s;
	Client c(s.port());
	REQUIRE(c.setup("") == 200);
	c.shutPort(c.rtcp);
	REQUIRE(c.play() == 200);
	// The first report finds the port closed, and the second is told so.
	REQUIRE(stage.passTo(kT0 + satip::kRtcpEveryMs));
	c.openPort(c.rtcp);
	const int64_t until = kT0 + satip::kRtcpEveryMs + satip::kReportPauseMs;
	for (int64_t t = kT0 + 2 * satip::kRtcpEveryMs; t < until; t += satip::kRtcpEveryMs)
		REQUIRE(stage.passTo(t));
	REQUIRE(stage.passTo(until - 1));
	CHECK(Client::datagram(c.rtcp, 50).empty());
	REQUIRE(stage.passTo(until));
	CHECK_FALSE(c.serverReport(1000).empty());
}

TEST_CASE("the tuner of a client that is gone goes to the session that waits for one", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sessions.retry_ms = 30000;
	Staged s(config);
	s.backend.verdicts.push_back(satip::AskGranted);
	s.backend.verdicts.push_back(satip::AskBusy);
	s.backend.fallback = satip::AskGranted;
	Client gone(s.port()), waits(s.port());
	REQUIRE(gone.setup(kTune) == 200);
	REQUIRE(gone.play() == 200);
	REQUIRE(s.backend.waitCount("update 1 play=1", 1, 1000));
	REQUIRE(waits.setup(kOther) == 200);
	REQUIRE(waits.play() == 200);
	REQUIRE(s.backend.waitCount("asked 1", 1, 1000));

	gone.shutPort(gone.rtp);
	REQUIRE(stepUntil(s.backend, "end 1", kT0 + 10000));
	// Once the tuner is back, not once the pause is over.
	CHECK(s.backend.waitCount("ask 12188000", 2, 1000));
	CHECK(s.backend.waitLast("update 2", "update 2 play=1 pids=0,18", 1000) == "update 2 play=1 pids=0,18");
}

TEST_CASE("a keep-alive keeps the session", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sessions.timeout_s = 1;
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	for (int i = 0; i < 5; ++i)
	{
		usleep(400 * 1000);
		REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "Session: " + c.session + "\r\n")) == 200);
	}
	REQUIRE(r.backend.count("end") == 0);
}

TEST_CASE("the sessions and the connections of the SAT>IP server are limited", "[driver][satipserver]")
{
	Running r;
	SECTION("a third session is refused")
	{
		Client a(r.server.Port()), b(r.server.Port()), c(r.server.Port());
		REQUIRE(a.setup(kTune) == 200);
		REQUIRE(b.setup(kOther) == 200);
		REQUIRE(c.setup(kTune) == 503);
		// One that ends makes room.
		REQUIRE(a.teardown() == 200);
		REQUIRE(c.setup(kTune) == 200);
	}
	SECTION("a fifth connection of one address is closed")
	{
		Client a(r.server.Port()), b(r.server.Port()), c(r.server.Port()), d(r.server.Port());
		REQUIRE(Client::status(d.ask("OPTIONS", d.base())) == 200);
		Client e(r.server.Port());
		e.sendText(e.text("OPTIONS", e.base(), ""));
		REQUIRE(e.response(1000).empty());
		REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
	}
}

TEST_CASE("a connection without a session ends when it says nothing", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.idle_conn_s = 1;
	Running r(config);
	Client c(r.server.Port());
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	const int64_t t0 = nowMs();
	// The peer closes: a read ends without a byte.
	REQUIRE(c.response(3000).empty());
	REQUIRE(nowMs() - t0 >= 800);
	REQUIRE(nowMs() - t0 < 2500);
	char byte;
	REQUIRE(recv(c.tcp, &byte, 1, MSG_DONTWAIT) == 0);
}

TEST_CASE("the requests behind an answer the client takes slowly wait until it reads", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sndbuf = 1;
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port(), 1);
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("asked ", 1, 1000));

	int sent = 0;
	std::string batch = optionsBatch(sent);
	REQUIRE(sent > 100);
	batch += c.text("TEARDOWN", c.streamUri(""), "Session: " + c.session + "\r\n");
	c.sendText(batch);

	// The server is stuck on a rest: less waits here than all answers are long, and the session is still there.
	usleep(300 * 1000);
	int waiting = 0;
	REQUIRE(ioctl(c.tcp, FIONREAD, &waiting) == 0);
	const size_t one = strlen("RTSP/1.0 200 OK\r\nCSeq: 1\r\nPublic: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n\r\n");
	REQUIRE((size_t) waiting < (size_t) sent * one);
	REQUIRE(r.backend.count("end") == 0);

	// Nothing more is sent: the rest of the requests is answered from what the server holds.
	for (int i = 1; i <= sent; ++i)
	{
		const std::string answer = c.response();
		REQUIRE(Client::status(answer) == 200);
		REQUIRE(atoi(Client::header(answer, "CSeq").c_str()) == i);
	}
	REQUIRE(Client::status(c.response()) == 200);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
}

TEST_CASE("a client with a session that takes no answer loses its connection at once and its tuner at the timeout",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sndbuf = 1;
	config.idle_conn_s = 1;
	Staged s(config);
	s.backend.fallback = satip::AskGranted;
	Client slow(s.port(), 1);
	REQUIRE(slow.setup(kTune) == 200);
	REQUIRE(s.backend.waitCount("asked ", 1, 1000));
	int sent = 0;
	slow.sendText(optionsBatch(sent));

	// The others are served meanwhile.
	Client other(s.port());
	REQUIRE(Client::status(other.ask("OPTIONS", other.base())) == 200);
	usleep(300 * 1000);

	// Past the time a connection may take nothing: it ends, its session does not.
	REQUIRE(stage.passTo(kT0 + 1000));
	int answers = 0;
	while (Client::status(slow.response(500)) == 200)
		++answers;
	REQUIRE(answers > 0);
	REQUIRE(answers < sent);
	char byte;
	REQUIRE(recv(slow.tcp, &byte, 1, MSG_DONTWAIT) == 0);
	CHECK(s.backend.count("end") == 0);
	REQUIRE(stage.passTo(kT0 + 60000));
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
}

TEST_CASE("a client that hangs up while answers wait for it gives its tuner back at its timeout",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sndbuf = 1;
	Staged s(config);
	s.backend.fallback = satip::AskGranted;
	Client c(s.port(), 1);
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(s.backend.waitCount("asked ", 1, 1000));
	int sent = 0;
	c.sendText(optionsBatch(sent));
	usleep(300 * 1000);
	REQUIRE(s.backend.count("end") == 0);

	c.hangUp();
	REQUIRE(stage.passTo(kT0 + 59999));
	CHECK(s.backend.count("end") == 0);
	REQUIRE(stage.passTo(kT0 + 60000));
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
}

TEST_CASE("DESCRIBE over a connection tells what each session is tuned to", "[driver][satipserver]")
{
	const time_t before = time(NULL);
	Running r(quick(3));
	r.backend.fallback = satip::AskGranted;
	r.backend.hold = true;
	r.backend.fe = 2;
	r.backend.shift_khz = 1000;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("ask", 1, 1000));

	satip::Tuned asked;
	asked.src = 1;
	asked.fe = 1;
	asked.s2 = false;
	asked.freq_khz = 11954000;
	asked.sr_ksym = 27500;
	asked.pol = 0;
	std::set<uint16_t> pids;
	pids.insert(0);
	pids.insert(17);

	// Another device asks, while the tuner has not come.
	Client d(r.server.Port());
	std::string a = d.ask("DESCRIBE", d.base(), "Accept: application/sdp\r\n");
	REQUIRE(Client::status(a) == 200);
	REQUIRE(Client::header(a, "Content-Type") == "application/sdp");
	REQUIRE(Client::header(a, "Content-Base") == d.base());
	REQUIRE(Client::header(a, "Session").empty());
	std::string sdp = Client::body(a);
	REQUIRE(Client::header(a, "Content-Length") == std::to_string(sdp.size()));
	// The origin names when the server started.
	REQUIRE(sdp.compare(0, 9, "v=0\r\no=- ") == 0);
	const time_t started = (time_t) atoll(sdp.c_str() + 9);
	REQUIRE(started >= before);
	REQUIRE(started <= time(NULL));
	REQUIRE(sdp.find(" 1 IN IP4 127.0.0.1\r\ns=SatIPServer:1 3\r\nt=0 0\r\n") != std::string::npos);
	REQUIRE(sdp.find("m=video 0 RTP/AVP 33\r\nc=IN IP4 0.0.0.0\r\na=control:stream=1\r\na=fmtp:33 " +
			 satip::sesLine(asked, satip::Signal(), pids) + "\r\na=sendonly\r\n") != std::string::npos);
	// Its RTCP says the same of it.
	c.drain(c.rtcp);
	REQUIRE(Client::datagram(c.rtcp, 1000).find(satip::sesLine(asked, satip::Signal(), pids)) != std::string::npos);

	// The tuner comes: the second frontend, 1 MHz beside what was asked for.
	r.backend.letGo();
	REQUIRE(r.backend.waitCount("update", 1, 1000));
	satip::Tuned got = asked;
	got.fe = 2;
	got.freq_khz += 1000;
	a = d.ask("DESCRIBE", d.base() + "stream=1");
	REQUIRE(Client::status(a) == 200);
	sdp = Client::body(a);
	REQUIRE(Client::header(a, "Content-Length") == std::to_string(sdp.size()));
	REQUIRE(sdp.find("a=fmtp:33 " + satip::sesLine(got, satip::Signal(true), pids) + "\r\n") != std::string::npos);
	REQUIRE(sdp.find("tuner=2,0,1,0,11955,h,dvbs,") != std::string::npos);

	// The answers after one with a body are read from where it ends.
	REQUIRE(Client::status(d.ask("OPTIONS", d.base())) == 200);
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base() + "stream=7")) == 404);
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base() + "desc.xml")) == 404);
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base(), "Accept: text/html\r\n")) == 406);
}

TEST_CASE("a SAT>IP server on any free port names that port from its first answer on", "[driver][satipserver]")
{
	for (int i = 0; i < 50; ++i)
	{
		FakeBackend backend;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		Client c(server.Port());
		REQUIRE(c.setup(kTune) == 200);
		const std::string a = c.ask("DESCRIBE", c.base());
		REQUIRE(Client::status(a) == 200);
		REQUIRE(Client::header(a, "Content-Base") == c.base());
		server.Stop();
		REQUIRE(server.Port() == 0);
	}
}

TEST_CASE("a SAT>IP server that does not run names no port", "[driver][satipserver]")
{
	Running r;
	FakeBackend backend;
	CSatipServer second(backend, quick());
	REQUIRE(second.Port() == 0);
	REQUIRE(second.Start(0));
	REQUIRE(second.Port() > 0);
	second.Stop();
	REQUIRE(second.Port() == 0);
	// The port of the other server is taken.
	REQUIRE(second.Start(0));
	second.Stop();
	REQUIRE_FALSE(second.Start(r.server.Port()));
	REQUIRE(second.Port() == 0);
	REQUIRE_FALSE(second.Running());
}

TEST_CASE("the SAT>IP server answers an HTTP request for what it does not have with 404 and hangs up",
	  "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("update", 1, 1000));

	c.sendText("GET /nothing HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\nOPTIONS * RTSP/1.0\r\nCSeq: 9\r\n\r\n");
	const std::string a = c.response();
	REQUIRE(a.compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
	REQUIRE(Client::header(a, "Connection") == "close");
	// Nothing behind it is answered; the session of the connection lives on.
	REQUIRE(c.closed());
	usleep(200 * 1000);
	CHECK(r.backend.count("end") == 0);

	Client d(r.server.Port());
	d.adopt(c);
	REQUIRE(Client::status(d.ask("OPTIONS", d.base(), d.named())) == 200);
	CHECK(r.backend.last("update 1") == "update 1 play=1 pids=0,17");
}

TEST_CASE("the SAT>IP server refuses an HTTP request it does not take in the words of HTTP", "[driver][satipserver]")
{
	Running r;
	const char *const requests[] = { "GET /desc.xml HTTP/1.1\r\n\r\n",
					 "GET /desc.xml HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n",
					 "GET /desc.xml HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
					 "POST /desc.xml HTTP/1.1\r\nHost: a\r\nContent-Length: 0\r\n\r\n" };
	for (size_t i = 0; i < sizeof(requests) / sizeof(requests[0]); ++i)
	{
		INFO(i);
		Client c(r.server.Port());
		c.sendText(requests[i]);
		REQUIRE(c.response() == "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
		REQUIRE(c.closed());
	}
	// What is no HTTP request is refused in the words of the server's own protocol.
	Client c(r.server.Port());
	c.sendText("OPTIONS * RTSP/1.1\r\nCSeq: 1\r\n\r\n");
	REQUIRE(c.response().compare(0, 13, "RTSP/1.0 400 ") == 0);
	REQUIRE(c.closed());
}

TEST_CASE("the SAT>IP server answers what is no request with 400 and hangs up", "[driver][satipserver]")
{
	Running r;
	Client c(r.server.Port());
	c.sendText(std::string("\x01\x02\x03 nonsense\r\n\r\n", 16));
	REQUIRE(Client::status(c.response()) == 400);
	char byte;
	struct pollfd p;
	p.fd = c.tcp;
	p.events = POLLIN;
	REQUIRE(poll(&p, 1, 1000) == 1);
	REQUIRE(recv(c.tcp, &byte, 1, MSG_DONTWAIT) == 0);
}

TEST_CASE("a request that arrives in pieces is answered once it is whole", "[driver][satipserver]")
{
	Running r;
	Client c(r.server.Port());
	const std::string t = c.text("OPTIONS", c.base(), "");
	c.sendText(t.substr(0, 10));
	usleep(150 * 1000);
	c.sendText(t.substr(10));
	REQUIRE(Client::status(c.response()) == 200);
}

TEST_CASE("stopping the SAT>IP server ends its sessions and waits for the ask under way",
	  "[driver][satipserver]")
{
	SECTION("an open session gives its tuner back once")
	{
		FakeBackend backend;
		backend.fallback = satip::AskGranted;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		Client c(server.Port());
		REQUIRE(c.setup(kTune) == 200);
		REQUIRE(backend.waitCount("update 1", 1, 1000));
		server.Stop();
		REQUIRE(backend.count("end 1") == 1);
		REQUIRE(backend.count("end") == 1);
		REQUIRE_FALSE(server.Running());
		// The connection is closed.
		REQUIRE(c.response(1000).empty());
	}
	SECTION("a session whose connection ended gives its tuner back once")
	{
		FakeBackend backend;
		backend.fallback = satip::AskGranted;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		{
			Client c(server.Port());
			REQUIRE(c.setup(kTune) == 200);
			REQUIRE(backend.waitCount("update 1", 1, 1000));
		}
		usleep(200 * 1000);
		REQUIRE(backend.count("end") == 0);
		server.Stop();
		REQUIRE(backend.count("end 1") == 1);
		REQUIRE(backend.count("end") == 1);
	}
	SECTION("a session without a connection whose ask waits in the queue is not asked for")
	{
		FakeBackend backend;
		backend.hold = true;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		Client a(server.Port());
		REQUIRE(a.setup(kTune) == 200);
		REQUIRE(backend.waitCount("ask ", 1, 1000));
		{
			Client b(server.Port());
			REQUIRE(b.setup(kOther) == 200);
		}
		usleep(150 * 1000);

		std::thread release([&backend]() {
			usleep(200 * 1000);
			backend.letGo();
		});
		server.Stop();
		release.join();
		REQUIRE(backend.count("ask ") == 1);
		REQUIRE(backend.count("ask 12188000") == 0);
	}
	SECTION("the stop returns when the ask does, and its tuner goes back")
	{
		FakeBackend backend;
		backend.fallback = satip::AskGranted;
		backend.hold = true;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		Client c(server.Port());
		REQUIRE(c.setup(kTune) == 200);
		REQUIRE(backend.waitCount("ask ", 1, 1000));

		std::thread release([&backend]() {
			usleep(300 * 1000);
			backend.letGo();
		});
		const int64_t t0 = nowMs();
		server.Stop();
		const int64_t took = nowMs() - t0;
		release.join();
		REQUIRE(took >= 250);
		REQUIRE(took < 2000);
		REQUIRE(backend.count("end 1") == 1);
	}
	SECTION("an ask not begun lapses")
	{
		FakeBackend backend;
		backend.hold = true;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		Client a(server.Port()), b(server.Port());
		REQUIRE(a.setup(kTune) == 200);
		REQUIRE(backend.waitCount("ask ", 1, 1000));
		REQUIRE(b.setup(kOther) == 200);
		usleep(150 * 1000);

		std::thread release([&backend]() {
			usleep(200 * 1000);
			backend.letGo();
		});
		server.Stop();
		release.join();
		REQUIRE(backend.count("ask ") == 1);
	}
	SECTION("it can be started again")
	{
		FakeBackend backend;
		CSatipServer server(backend, quick());
		REQUIRE(server.Start(0));
		server.Stop();
		REQUIRE(server.Start(0));
		Client c(server.Port());
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
		server.Stop();
	}
}

TEST_CASE("the SAT>IP server takes peers of the home network only", "[driver][satipserver]")
{
	struct in_addr a;
	const char *in[] = { "127.0.0.1", "10.1.2.3", "172.16.0.9", "172.31.255.1", "192.168.255.254",
			     // addresses a device gives itself where no server hands them out
			     "169.254.1.1", "169.254.255.254" };
	for (size_t i = 0; i < sizeof(in) / sizeof(in[0]); ++i)
	{
		REQUIRE(inet_pton(AF_INET, in[i], &a) == 1);
		CHECK(satip::lanPeer(a));
	}
	const char *out[] = { "8.8.8.8", "172.32.0.1", "192.169.1.1", "100.64.0.1", "0.0.0.0", "224.0.0.1",
			      "169.253.1.1", "169.255.0.1" };
	for (size_t i = 0; i < sizeof(out) / sizeof(out[0]); ++i)
	{
		REQUIRE(inet_pton(AF_INET, out[i], &a) == 1);
		CHECK_FALSE(satip::lanPeer(a));
	}
}

TEST_CASE("the limits the box runs the SAT>IP server with leave the announcement to its caller",
	  "[driver][satipserver]")
{
	const satip::ServerConfig c = satip::defaultConfig(3);
	REQUIRE_FALSE(c.announce);
	REQUIRE(c.ssdp_port == 0);
	REQUIRE_FALSE(c.loopback);
	REQUIRE(c.icons.empty());
	REQUIRE(c.device.tuners == 3);
	// Its rounds go to the group devices are searched in.
	REQUIRE(c.ssdp_to.sin_family == AF_INET);
	REQUIRE(ntohs(c.ssdp_to.sin_port) == satip::kSsdpPort);
	REQUIRE(c.ssdp_to.sin_addr.s_addr == inet_addr(satip::kSsdpGroup));
	REQUIRE(satip::kSsdpPort == 1900);
	REQUIRE(std::string(satip::kSsdpGroup) == "239.255.255.250");
}

TEST_CASE("the SAT>IP server hands out its description over HTTP on the RTSP port", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.device = testDevice();
	FakeBackend backend;
	CSatipServer server(backend, config);
	REQUIRE(server.Start(0));

	const std::string a = httpGet(server.Port(), "/desc.xml");
	REQUIRE(a.compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
	REQUIRE(Client::header(a, "Content-Type") == "text/xml; charset=\"utf-8\"");
	REQUIRE(Client::header(a, "X-SATIP-RTSP-Port") == std::to_string(server.Port()));
	REQUIRE(Client::header(a, "Connection") == "close");
	const std::string xml = Client::body(a);
	REQUIRE(Client::header(a, "Content-Length") == std::to_string(xml.size()));
	REQUIRE(xml == satip::description(config.device, satip::configIdOf(config.device)));
	REQUIRE(xml.find("DVBS2-2") != std::string::npos);

	// Nothing else is there, not beside the description either.
	REQUIRE(httpGet(server.Port(), "/").compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
	REQUIRE(httpGet(server.Port(), "/desc.xml?x=1").compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
	REQUIRE(httpGet(server.Port(), "/desc.xml/").compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
	// RTSP goes on beside it.
	Client c(server.Port());
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	server.Stop();
}

TEST_CASE("the SAT>IP server hands out the icons it was given", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.device = testDevice();
	satip::Icon png;
	png.path = "/icons/sm.png";
	png.type = "image/png";
	png.data = std::string("\x89PNG\r\n\x1a\n", 8) + std::string(1, '\0') + "rest";
	config.icons.push_back(png);
	FakeBackend backend;
	CSatipServer server(backend, config);
	REQUIRE(server.Start(0));

	const std::string a = httpGet(server.Port(), "/icons/sm.png");
	REQUIRE(a.compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
	REQUIRE(Client::header(a, "Content-Type") == "image/png");
	REQUIRE(Client::header(a, "Content-Length") == "13");
	REQUIRE(Client::header(a, "X-SATIP-RTSP-Port").empty());
	REQUIRE(Client::body(a) == png.data);

	// One the description names but the server was not given.
	REQUIRE(httpGet(server.Port(), "/icons/lr.png").compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
	server.Stop();
}

TEST_CASE("an icon larger than the buffers of a connection reaches a client that reads late",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sndbuf = 1;
	config.device = testDevice();
	satip::Icon jpg;
	jpg.path = "/icons/lr.jpg";
	jpg.type = "image/jpeg";
	for (int i = 0; i < 60000; ++i)
		jpg.data += (char) (i * 7 % 251);
	config.icons.push_back(jpg);
	FakeBackend backend;
	CSatipServer server(backend, config);
	REQUIRE(server.Start(0));

	Client slow(server.Port(), 1);
	slow.sendText("GET /icons/lr.jpg HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
	usleep(300 * 1000);
	// The server is not held up by it.
	Client other(server.Port());
	const int64_t t0 = nowMs();
	REQUIRE(Client::status(other.ask("OPTIONS", other.base())) == 200);
	REQUIRE(nowMs() - t0 < 500);

	const std::string a = slow.response(5000);
	REQUIRE(Client::header(a, "Content-Length") == "60000");
	REQUIRE(Client::body(a) == jpg.data);
	REQUIRE(slow.closed());
	server.Stop();
}

TEST_CASE("a GET that does not end is cut off like any request", "[driver][satipserver]")
{
	Running r;
	Client c(r.server.Port());
	// As much as a request may be long, so the server leaves nothing unread.
	const std::string begin = "GET /desc.xml HTTP/1.1\r\nX: ";
	c.sendText(begin + std::string(satip::kMaxRequest - begin.size(), 'x'));
	REQUIRE(c.response() == satip::httpAnswer(400, "", "", 0));
	REQUIRE(c.closed());
}

TEST_CASE("a SAT>IP server announces itself with two rounds a second apart", "[driver][satipserver]")
{
	Announced a;
	a.start();

	std::vector<std::string> got;
	got.push_back(a.rx.get(1000));
	const int64_t first = nowMs();
	got.push_back(a.rx.get(300));
	got.push_back(a.rx.get(300));
	got.push_back(a.rx.get(2000));
	const int64_t second = nowMs();
	got.push_back(a.rx.get(300));
	got.push_back(a.rx.get(300));
	requireRound(got, 0, a.identity(), true, a.location());
	requireRound(got, 3, a.identity(), true, a.location());
	REQUIRE(second - first >= 900);
	REQUIRE(second - first <= 1600);
	// The round after these is minutes away.
	REQUIRE(a.rx.silent(1500));
}

TEST_CASE("a search right after the start is answered with the port of the server", "[driver][satipserver]")
{
	Announced a;
	a.start();

	// To the group.
	Udp me;
	int from = 0;
	me.toGroup(a.ssdp_port, searchFor(kDeviceType));
	std::string r = me.get(1000, &from);
	requireAnswer(r, a.identity(), satip::SsdpType, a.location());
	REQUIRE(from == a.ssdp_port);
	REQUIRE(me.silent(200));

	// To the server itself.
	me.to(a.ssdp_port, searchFor("upnp:rootdevice"));
	r = me.get(1000, &from);
	requireAnswer(r, a.identity(), satip::SsdpRoot, a.location());
	REQUIRE(from == a.ssdp_port);

	std::vector<std::string> got = a.search("uuid:" + a.config.device.uuid);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(), satip::SsdpUuid, a.location());

	// Not for another device, and not for another kind of device.
	REQUIRE(a.unanswered("uuid:4e455554-5249-1e4f-8000-ffffffffffff"));
	REQUIRE(a.unanswered("urn:schemas-upnp-org:device:MediaServer:1"));
}

TEST_CASE("a search for everything gets the three names of the server", "[driver][satipserver]")
{
	Announced a;
	a.start();
	const std::vector<std::string> got = a.search("ssdp:all");
	REQUIRE(got.size() == 3);
	for (int i = 0; i < satip::kSsdpNames; ++i)
		requireAnswer(got[i], a.identity(), i, a.location());
}

TEST_CASE("what is no search for the server gets no answer and does not stop it answering",
	  "[driver][satipserver]")
{
	Announced a;
	a.start();
	Udp me;

	// Without the header that makes it a search.
	me.to(a.ssdp_port, std::string("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMX: 2\r\nST: ") + kDeviceType +
				   "\r\n\r\n");
	std::string noise;
	for (int i = 0; i < 700; ++i)
		noise += (char) (i * 31 % 256);
	me.to(a.ssdp_port, noise);
	me.to(a.ssdp_port, "");
	// Longer than a message may be, though it begins as a whole search.
	me.to(a.ssdp_port, searchFor(kDeviceType) + std::string(1501 - searchFor(kDeviceType).size(), 'x'));
	me.to(a.ssdp_port, searchFor(kDeviceType) + std::string(3000 - searchFor(kDeviceType).size(), 'x'));
	// What another device announces or answers.
	me.to(a.ssdp_port, satip::notify(a.identity(), satip::SsdpType, true, "http://127.0.0.1:1/desc.xml"));
	me.to(a.ssdp_port, satip::searchAnswer(a.identity(), satip::SsdpType, "http://127.0.0.1:1/desc.xml",
						  "Sat, 19 Dec 2026 20:00:00 GMT"));
	REQUIRE(me.silent(400));

	// As long as a message may be.
	me.to(a.ssdp_port, searchFor(kDeviceType) + std::string(1500 - searchFor(kDeviceType).size(), 'x'));
	requireAnswer(me.get(1000), a.identity(), satip::SsdpType, a.location());
	REQUIRE(me.silent(200));
}

TEST_CASE("the searches answered in a second are limited", "[driver][satipserver]")
{
	Announced a;
	a.start();
	Udp me;
	for (int i = 0; i < 200; ++i)
		me.to(a.ssdp_port, searchFor(i % 4 == 3 ? "ssdp:all" : kDeviceType));
	const std::vector<std::string> got = me.all(700);
	REQUIRE(got.size() == satip::kAnswersPerSecond);
	for (size_t i = 0; i < got.size(); ++i)
		REQUIRE(got[i].compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);

	// RTSP is served through it, and a second later searches are again.
	Client c(a.server->Port());
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	usleep(500 * 1000);
	me.to(a.ssdp_port, searchFor(kDeviceType));
	requireAnswer(me.get(1000), a.identity(), satip::SsdpType, a.location());
}

TEST_CASE("switching the announcement off says goodbye and leaves the sessions alone", "[driver][satipserver]")
{
	Announced a;
	a.backend.fallback = satip::AskGranted;
	a.start();
	Client c(a.server->Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(a.backend.waitCount("update", 1, 1000));
	REQUIRE(a.rx.all(1400).size() == 6);

	a.server->SetAnnounce(false, 0);
	std::vector<std::string> got = a.rx.all(400);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(), false, "");
	// No search is answered, no round follows.
	REQUIRE(a.unanswered(kDeviceType));
	REQUIRE(a.rx.silent(1200));
	// The session and the description are still there.
	REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "Session: " + c.session + "\r\n")) == 200);
	REQUIRE(a.backend.count("end") == 0);
	REQUIRE(httpGet(a.server->Port(), "/desc.xml").compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
	// Switched off once more: nothing.
	a.server->SetAnnounce(false, 0);
	REQUIRE(a.rx.silent(400));

	// On again: a new announcement with its own count.
	a.server->SetAnnounce(true, 8);
	got = a.rx.all(400);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(8), true, a.location());
	got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(8), satip::SsdpType, a.location());
	REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "Session: " + c.session + "\r\n")) == 200);
	REQUIRE(a.backend.count("end") == 0);
	// Switched on once more: the announcement goes on as it is.
	REQUIRE(a.rx.all(1200).size() == 3);
	a.server->SetAnnounce(true, 9);
	REQUIRE(a.rx.silent(400));
	got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(8), satip::SsdpType, a.location());

	// Off once more: the goodbye is the one of this announcement.
	a.server->SetAnnounce(false, 0);
	got = a.rx.all(400);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(8), false, "");
}

TEST_CASE("a server that starts without announcing itself stays silent until told", "[driver][satipserver]")
{
	Announced a;
	a.config.announce = false;
	a.start();
	REQUIRE(a.rx.silent(1300));
	REQUIRE(a.unanswered(kDeviceType));

	a.server->SetAnnounce(true, 12);
	const std::vector<std::string> got = a.rx.all(400);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(12), true, a.location());
	REQUIRE(a.search(kDeviceType).size() == 1);
}

TEST_CASE("a changed description is announced anew, under a new number", "[driver][satipserver]")
{
	Announced a;
	a.start();
	REQUIRE(a.rx.all(1400).size() == 6);

	// One tuner instead of two.
	const satip::Device one = testDevice(1);
	REQUIRE(satip::configIdOf(one) != satip::configIdOf(a.config.device));
	a.server->SetDevice(one, 8);
	std::vector<std::string> got = a.rx.all(400);
	REQUIRE(got.size() == 6);
	requireRound(got, 0, a.identity(7), false, "");
	requireRound(got, 3, a.identity(8, one), true, a.location());

	const std::string xml = Client::body(httpGet(a.server->Port(), "/desc.xml"));
	REQUIRE(xml == satip::description(one, satip::configIdOf(one)));
	REQUIRE(xml.find("DVBS2-1") != std::string::npos);
	got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(8, one), satip::SsdpType, a.location());

	// The same description once more: nothing, and the count stays.
	REQUIRE(a.rx.all(1200).size() == 3);
	a.server->SetDevice(one, 9);
	REQUIRE(a.rx.silent(400));
	got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(8, one), satip::SsdpType, a.location());

	// DESCRIBE counts the tuners as the description does.
	Client c(a.server->Port());
	REQUIRE(c.setup(kTune) == 200);
	const std::string sdp = Client::body(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n"));
	REQUIRE(sdp.find("\r\ns=SatIPServer:1 1\r\n") != std::string::npos);
}

TEST_CASE("an announcement that is replaced and switched off in one go says goodbye as itself",
	  "[driver][satipserver]")
{
	Lent a;
	REQUIRE(a.backend.stallServer(1000));
	// The one of the new description is never heard: the goodbye is the old one's, and the only round.
	a.server->SetDevice(testDevice(1), 8);
	a.server->SetAnnounce(false, 0);
	REQUIRE(a.backend.nextPass(1000));
	const std::vector<std::string> got = a.rx.next(3, 1000);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(7), false, "");
	a.backend.letGo();
	REQUIRE(a.rx.silent(1500));
	REQUIRE(a.unanswered(kDeviceType));
}

TEST_CASE("a search between the goodbye of an announcement and the first round of the next gets no answer",
	  "[driver][satipserver]")
{
	Lent a;
	const satip::Device one = testDevice(1);
	Udp me;
	REQUIRE(a.backend.stallServer(1000));
	// The search waits in the server's socket for the pass that takes the new description.
	a.searchHeld(me);
	a.server->SetDevice(one, 8);
	// That pass says goodbye and reads the search, the one after it sends the first round.
	REQUIRE(a.backend.nextPass(1000));
	REQUIRE(a.searchBytes() == 0);
	std::vector<std::string> got = a.rx.next(3, 1000);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(7), false, "");
	REQUIRE(a.backend.nextPass(1000));
	got = a.rx.next(3, 1000);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(8, one), true, a.location());
	// The thread is held: what the two passes sent has arrived.
	REQUIRE(a.rx.silent(200));
	a.backend.letGo();
	// Once the round is out, a search is answered as the round says.
	got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(8, one), satip::SsdpType, a.location());
	// The one read before it has had no answer, and gets none.
	REQUIRE(me.silent(0));
}

TEST_CASE("a SAT>IP server that stops before the first round of a new announcement takes back the old one alone",
	  "[driver][satipserver]")
{
	Lent a;
	REQUIRE(a.backend.stallServer(1000));
	a.server->SetDevice(testDevice(1), 8);
	// The pass that takes the new description says goodbye for the old one; the stop is asked for within it.
	REQUIRE(a.backend.nextPass(1000));
	{
		Stopper stop(*a.server, a.backend);
		REQUIRE(stop.waits(2000));
	}
	// The server has ended: what it sent is all there is.
	const std::vector<std::string> got = a.rx.all(300);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(7), false, "");
}

TEST_CASE("the count of a switch that changes nothing is not the count of an announcement",
	  "[driver][satipserver]")
{
	Lent a;
	const satip::Device one = testDevice(1);
	REQUIRE(a.backend.stallServer(1000));
	a.server->SetDevice(one, 8);
	// On already: the call changes nothing, and its count is none.
	a.server->SetAnnounce(true, 9);
	REQUIRE(a.backend.nextPass(1000));
	REQUIRE(a.backend.nextPass(1000));
	const std::vector<std::string> got = a.rx.next(6, 1000);
	REQUIRE(got.size() == 6);
	requireRound(got, 0, a.identity(7), false, "");
	requireRound(got, 3, a.identity(8, one), true, a.location());
	// The thread is held: the two passes sent no round beyond these.
	REQUIRE(a.rx.silent(200));
}

TEST_CASE("an announcement none of whose messages goes out is not answered for", "[driver][satipserver]")
{
	Announced a;
	// Nothing is sent to port 0.
	a.config.ssdp_to = Client::loopback(0);
	a.backend.fallback = satip::AskGranted;
	a.start();
	// A session with a tuner, so that the server thread can be held.
	Client client(a.server->Port());
	REQUIRE(client.setup(kTune) == 200);
	REQUIRE(client.play() == 200);
	REQUIRE(a.backend.waitCount("update", 1, 1000));

	Udp me;
	for (int round = 0; round < 2; ++round)
	{
		REQUIRE(a.backend.stallServer(1000));
		a.searchHeld(me);
		// The pass takes the search from the socket and answers nothing.
		REQUIRE(a.backend.nextPass(1000));
		REQUIRE(a.searchBytes() == 0);
		REQUIRE(me.silent(200));
		a.backend.letGo();
		// The second search comes behind further rounds that did not go out.
		if (round == 0)
			usleep(2200000);
	}
	REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) ==
		satip::description(a.config.device, satip::configIdOf(a.config.device)));
}

TEST_CASE("of two descriptions taken in one go the last gets a number the announced one does not have",
	  "[driver][satipserver]")
{
	satip::Device before, after;
	sameNumber(before, after);
	const unsigned number = satip::configIdOf(before);
	REQUIRE(satip::configIdOf(after) == number);
	const satip::Device between = testDevice(1);
	REQUIRE(satip::configIdOf(between) != number);
	REQUIRE(satip::configIdOf(between) != (number + 1) % 16777216);

	Lent a(&before);
	REQUIRE(a.backend.stallServer(1000));
	a.server->SetDevice(between, 8);
	a.server->SetDevice(after, 9);
	REQUIRE(a.backend.nextPass(1000));
	REQUIRE(a.backend.nextPass(1000));
	// The description in between was never there: one goodbye, then the first round of the last.
	const std::vector<std::string> got = a.rx.next(6, 1000);
	// The thread is held: the two passes sent no round beyond these.
	const bool silent = a.rx.silent(200);
	a.backend.letGo();
	REQUIRE(got.size() == 6);
	REQUIRE(silent);
	requireRound(got, 0, a.identity(7), false, "");
	satip::Identity next = a.identity(9);
	next.config_id = (number + 1) % 16777216;
	requireRound(got, 3, next, true, a.location());
	REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) == satip::description(after, next.config_id));
}

TEST_CASE("changes that undo each other in one go leave the announcement as it is", "[driver][satipserver]")
{
	Lent a;
	REQUIRE(a.backend.stallServer(1000));
	a.server->SetAnnounce(false, 0);
	a.server->SetDevice(testDevice(1), 0);
	a.server->SetDevice(a.config.device, 0);
	a.server->SetAnnounce(true, 8);
	a.backend.letGo();

	// Nobody has seen a state in between: no goodbye, no new round, the count as it was.
	REQUIRE(a.rx.silent(1500));
	const std::vector<std::string> got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], a.identity(7), satip::SsdpType, a.location());
	REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) ==
		satip::description(a.config.device, satip::configIdOf(a.config.device)));
}

TEST_CASE("two descriptions with the same number are announced under different ones", "[driver][satipserver]")
{
	satip::Device before, after;
	sameNumber(before, after);
	REQUIRE_FALSE(satip::sameDevice(before, after));
	const unsigned number = satip::configIdOf(before);
	REQUIRE(satip::configIdOf(after) == number);

	Announced a;
	a.config.device = before;
	a.start();
	REQUIRE(a.rx.all(1400).size() == 6);

	a.server->SetDevice(after, 8);
	std::vector<std::string> got = a.rx.all(400);
	REQUIRE(got.size() == 6);
	requireRound(got, 0, a.identity(7), false, "");
	satip::Identity next = a.identity(8);
	next.config_id = (number + 1) % 16777216;
	requireRound(got, 3, next, true, a.location());
	REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) == satip::description(after, next.config_id));
	got = a.search(kDeviceType);
	REQUIRE(got.size() == 1);
	requireAnswer(got[0], next, satip::SsdpType, a.location());
}

TEST_CASE("a description changed while the server is silent is announced when it speaks", "[driver][satipserver]")
{
	Announced a;
	a.config.announce = false;
	a.start();
	const satip::Device one = testDevice(1);
	a.server->SetDevice(one, 0);
	REQUIRE(a.rx.silent(400));
	REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) == satip::description(one, satip::configIdOf(one)));

	a.server->SetAnnounce(true, 3);
	const std::vector<std::string> got = a.rx.all(400);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(3, one), true, a.location());
}

TEST_CASE("a SAT>IP server lends tuners where it cannot announce itself", "[driver][satipserver]")
{
	// No port to announce on.
	{
		Announced a;
		a.config.ssdp_port = 0;
		a.start();
		Client c(a.server->Port());
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
		REQUIRE(a.rx.silent(1300));
		a.server->SetAnnounce(true, 8);
		const satip::Device one = testDevice(1);
		a.server->SetDevice(one, 9);
		REQUIRE(a.rx.silent(400));
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
		// Its description follows what it is told all the same.
		REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) ==
			satip::description(one, satip::configIdOf(one)));
	}
	// The port belongs to a program that does not share it.
	{
		Announced a;
		a.keep_port = true;
		a.start();
		Client c(a.server->Port());
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
		REQUIRE(a.rx.silent(1300));
		REQUIRE(httpGet(a.server->Port(), "/desc.xml").compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
	}
}

namespace
{

/* What binding port on 127.0.0.2, not the address the searches go to,
   brings another socket, one that shares the port or one that does not: 0,
   or the error. */
int bindError(int port, bool shares)
{
	Datagrams d;
	d.fd = socket(AF_INET, SOCK_DGRAM, 0);
	const int on = shares ? 1 : 0;
	REQUIRE(setsockopt(d.fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
	struct sockaddr_in a = Client::loopback(port);
	a.sin_addr.s_addr = inet_addr("127.0.0.2");
	return bind(d.fd, (const struct sockaddr *) &a, sizeof(a)) == 0 ? 0 : errno;
}

} // namespace

TEST_CASE("the port of the searches is taken before and after a SAT>IP server starts", "[driver][satipserver]")
{
	Announced a;
	REQUIRE(bindError(a.ssdp_port, false) == EADDRINUSE);
	REQUIRE(bindError(a.ssdp_port, true) == EADDRINUSE);
	a.start();
	REQUIRE(bindError(a.ssdp_port, false) == EADDRINUSE);
	// The server's socket is the only one left there, and it is the one asked.
	REQUIRE(udpSockets(a.ssdp_port).size() == 1);
	REQUIRE(a.searchBytes() == 0);
	Udp me;
	me.to(a.ssdp_port, searchFor(kDeviceType));
	requireAnswer(me.get(1000), a.identity(), satip::SsdpType, a.location());
}

TEST_CASE("a SAT>IP server shares the port of the searches with a program that shares it", "[driver][satipserver]")
{
	Announced a;
	Datagrams other;
	other.fd = socket(AF_INET, SOCK_DGRAM, 0);
	const int on = 1;
	REQUIRE(setsockopt(other.fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
	struct sockaddr_in any = Client::loopback(a.ssdp_port);
	any.sin_addr.s_addr = htonl(INADDR_ANY);
	a.sharePort();
	REQUIRE(bind(other.fd, (struct sockaddr *) &any, sizeof(any)) == 0);

	a.start();
	REQUIRE(a.rx.all(300).size() == 3);
	// A search to the group reaches every program on the port.
	Udp me;
	me.toGroup(a.ssdp_port, searchFor(kDeviceType));
	requireAnswer(me.get(1000), a.identity(), satip::SsdpType, a.location());
}

TEST_CASE("the rounds of a SAT>IP server reach the group, from the address they name and not far",
	  "[driver][satipserver]")
{
	// A member of the group on the loopback interface, on a port of its own.
	const int rx = socket(AF_INET, SOCK_DGRAM, 0);
	const int on = 1;
	struct sockaddr_in any = Client::loopback(0);
	any.sin_addr.s_addr = htonl(INADDR_ANY);
	socklen_t len = sizeof(any);
	REQUIRE(bind(rx, (struct sockaddr *) &any, sizeof(any)) == 0);
	REQUIRE(getsockname(rx, (struct sockaddr *) &any, &len) == 0);
	struct ip_mreqn group;
	memset(&group, 0, sizeof(group));
	group.imr_multiaddr.s_addr = inet_addr(satip::kSsdpGroup);
	group.imr_ifindex = (int) if_nametoindex("lo");
	REQUIRE(setsockopt(rx, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof(group)) == 0);
	REQUIRE(setsockopt(rx, IPPROTO_IP, IP_RECVTTL, &on, sizeof(on)) == 0);

	Announced a;
	a.config.ssdp_to = any;
	a.config.ssdp_to.sin_addr.s_addr = inet_addr(satip::kSsdpGroup);
	a.start();

	for (int i = 0; i < satip::kSsdpNames; ++i)
	{
		struct pollfd p;
		p.fd = rx;
		p.events = POLLIN;
		REQUIRE(poll(&p, 1, 1000) == 1);
		char buf[2048];
		union
		{
			struct cmsghdr align;
			char           space[CMSG_SPACE(sizeof(int))];
		} control;
		struct sockaddr_in from;
		struct iovec iov;
		iov.iov_base = buf;
		iov.iov_len = sizeof(buf);
		struct msghdr msg;
		memset(&msg, 0, sizeof(msg));
		msg.msg_name = &from;
		msg.msg_namelen = sizeof(from);
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = control.space;
		msg.msg_controllen = sizeof(control.space);
		const ssize_t n = recvmsg(rx, &msg, 0);
		REQUIRE(n > 0);
		REQUIRE(std::string(buf, (size_t) n) == satip::notify(a.identity(), i, true, a.location()));
		REQUIRE(from.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
		REQUIRE(ntohs(from.sin_port) == a.ssdp_port);
		int ttl = -1;
		for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c))
			if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TTL)
				memcpy(&ttl, CMSG_DATA(c), sizeof(ttl));
		REQUIRE(ttl == 2);
	}
	close(rx);
}

TEST_CASE("what a SAT>IP server is told while it does not run is not kept", "[driver][satipserver]")
{
	Announced a;
	a.server.reset(new CSatipServer(a.backend, a.config));
	a.server->SetDevice(testDevice(1), 9);
	a.server->SetAnnounce(false, 0);
	a.sharePort();
	REQUIRE(a.server->Start(0));
	std::vector<std::string> got = a.rx.all(300);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(), true, a.location());
	REQUIRE(Client::body(httpGet(a.server->Port(), "/desc.xml")) ==
		satip::description(a.config.device, satip::configIdOf(a.config.device)));

	a.server->Stop();
	REQUIRE(a.rx.all(300).size() == 3);
	a.server->SetDevice(testDevice(1), 9);
	REQUIRE(a.server->Start(0));
	got = a.rx.all(300);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(), true, a.location());
}

TEST_CASE("a stopped SAT>IP server has said goodbye and given its ports back", "[driver][satipserver]")
{
	Announced a;
	a.start();
	REQUIRE(a.rx.all(300).size() == 3);
	const std::string location = a.location();
	(void) location;
	a.server->Stop();
	const std::vector<std::string> got = a.rx.all(300);
	REQUIRE(got.size() == 3);
	requireRound(got, 0, a.identity(), false, "");

	const int fd = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in any = Client::loopback(a.ssdp_port);
	any.sin_addr.s_addr = htonl(INADDR_ANY);
	REQUIRE(bind(fd, (struct sockaddr *) &any, sizeof(any)) == 0);
	close(fd);

	// Started again, it announces itself again.
	REQUIRE(a.server->Start(0));
	REQUIRE(a.rx.all(300).size() == 3);
	REQUIRE(a.search(kDeviceType).size() == 1);
}

TEST_CASE("a silent SAT>IP server says no goodbye when it stops", "[driver][satipserver]")
{
	Announced a;
	a.start();
	REQUIRE(a.rx.all(1400).size() == 6);
	a.server->SetAnnounce(false, 0);
	REQUIRE(a.rx.all(400).size() == 3);
	a.server->Stop();
	REQUIRE(a.rx.silent(400));
}

namespace
{

const char kMemberships[] = "/proc/sys/net/ipv4/igmp_max_memberships";

/* The groups a socket of this network namespace may join. */
bool setMemberships(const char *value)
{
	FILE *f = fopen(kMemberships, "w");
	if (!f)
		return false;
	const bool put = fputs(value, f) >= 0;
	return fclose(f) == 0 && put;
}

bool loopbackUp()
{
	const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, "lo", sizeof(ifr.ifr_name) - 1);
	bool up = ioctl(fd, SIOCGIFFLAGS, &ifr) == 0;
	if (up)
	{
		ifr.ifr_flags |= IFF_UP;
		up = ioctl(fd, SIOCSIFFLAGS, &ifr) == 0;
	}
	close(fd);
	return up;
}

const int kNoNamespace = 77;

/* Leaves the process without the files it took over, but for keep and the
   three every process has, which lead nowhere from now on. */
void dropFiles(int keep)
{
	const int nowhere = open("/dev/null", O_RDWR);
	for (int fd = 0; fd < 3 && nowhere >= 0; ++fd)
		dup2(nowhere, fd);
	std::vector<int> open_fds;
	if (DIR *d = opendir("/proc/self/fd"))
	{
		while (struct dirent *e = readdir(d))
			if (e->d_name[0] >= '0' && e->d_name[0] <= '9')
				open_fds.push_back(atoi(e->d_name));
		closedir(d);
	}
	for (size_t i = 0; i < open_fds.size(); ++i)
		if (open_fds[i] > 2 && open_fds[i] != keep)
			close(open_fds[i]);
}

/* Runs body in a process of its own, in a network namespace made for it
   that holds the loopback interface and nothing else. body returns NULL, or
   what did not go as it should, and uses nothing that asserts. The process
   itself reports nothing: it writes to none of the files of this one, and
   what it found comes back here. One that has not ended after ms, or whose
   pipe cannot be read, is killed. 0: body went through. kNoNamespace: no
   such namespace is to be had here. Else body failed, and what says how. */
int inOwnNamespace(const char *(*body)(), int ms, std::string &what)
{
	what.clear();
	int result[2];
	if (pipe(result) != 0)
		return -1;
	fflush(NULL);
	const pid_t pid = fork();
	if (pid < 0)
	{
		close(result[0]);
		close(result[1]);
		return -1;
	}
	if (pid == 0)
	{
		dropFiles(result[1]);
		int code = kNoNamespace;
		if (unshare(CLONE_NEWUSER | CLONE_NEWNET) == 0 && loopbackUp() && setMemberships("20"))
		{
			const char *failed;
			try
			{
				failed = body();
			}
			catch (...)
			{
				failed = "a step that is not body's own failed";
			}
			code = failed ? 1 : 0;
			if (failed && write(result[1], failed, strlen(failed)) < 0)
				code = 2;
		}
		_exit(code);
	}
	close(result[1]);
	// The pipe ends when the process does.
	const int64_t until = nowMs() + ms;
	bool ended = false;
	bool late = false;
	while (!ended)
	{
		const int64_t left = until - nowMs();
		struct pollfd p;
		p.fd = result[0];
		p.events = POLLIN;
		const int ready = left > 0 ? poll(&p, 1, (int) left) : 0;
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready <= 0)
		{
			late = ready == 0;
			break;
		}
		char buf[256];
		const ssize_t n = read(result[0], buf, sizeof(buf));
		if (n > 0)
			what.append(buf, (size_t) n);
		else if (n == 0)
			ended = true;
		else if (errno != EINTR)
			break;
	}
	close(result[0]);
	if (!ended)
	{
		// Killed, it ends, and is collected below like one that ended by itself.
		kill(pid, SIGKILL);
		what = late ? "the process did not end in time" : "what the process found could not be read";
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return ended && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

const char *joinsLater()
{
	if (!setMemberships("0"))
		return "the namespace does not take a limit of no group";
	Datagrams rx, probe, asker, me;
	if (!rx.open() || !probe.open() || !asker.open() || !me.open())
		return "no datagram socket on the loopback address";
	// A port that is free once this socket is closed.
	const int ssdp_port = probe.port;
	probe.shut();
	FakeBackend backend;
	CSatipServer server(backend, announcedConfig(ssdp_port, rx.port));
	if (!server.Start(0))
		return "the server did not start";
	if (rx.all(1400).size() != 6)
		return "the two rounds of the start did not come";
	// Asked at its own address the server answers; what goes to the group does not reach it.
	if (!asker.send(ssdp_port, searchFor(kDeviceType)))
		return "a search could not be sent to the server's own address";
	if (asker.all(300).size() != 1)
		return "a search sent to the server's own address got no answer";
	const std::string search = searchFor(kDeviceType);
	if (!me.sendGroup(ssdp_port, search))
		return "a search could not be sent to the group";
	if (!me.silent(500))
		return "a search sent to the group reached a server that had not joined it";

	if (!setMemberships("20"))
		return "the namespace does not take a limit of twenty groups";
	// The interfaces are read again every half minute.
	for (int i = 0; i < 40; ++i)
	{
		if (!me.sendGroup(ssdp_port, search))
			return "a later search could not be sent to the group";
		if (!me.get(1000).empty())
			return NULL;
	}
	return "the group was not joined when the interfaces were read again";
}

}

/* Waits for the half minute after which the interfaces are read again, so it
   runs by hand: ./coreapi_tests "[satipnetns]" */
TEST_CASE("a group the SAT>IP server could not join is joined when the interfaces are read again",
	  "[.][satipnetns]")
{
	std::string what;
	// The steps take three quarters of a minute at most.
	const int code = inOwnNamespace(joinsLater, 120000, what);
	if (code == kNoNamespace)
	{
		WARN("not run: no network namespace of its own is to be had here");
		return;
	}
	INFO(what);
	REQUIRE(code == 0);
}

TEST_CASE("fifty SAT>IP servers in a row name their port in the description and to a search",
	  "[driver][satipserver]")
{
	for (int i = 0; i < 50; ++i)
	{
		Announced a;
		a.start();
		Udp me;
		me.toGroup(a.ssdp_port, searchFor(kDeviceType));
		Client c(a.server->Port());
		c.sendText("GET /desc.xml HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
		REQUIRE(Client::header(c.response(), "X-SATIP-RTSP-Port") == std::to_string(a.server->Port()));
		REQUIRE(Client::header(me.get(1000), "LOCATION") == a.location());
	}
}

TEST_CASE("the limits the box runs the SAT>IP server with let every device borrow", "[driver][satipserver]")
{
	const satip::ServerConfig c = satip::defaultConfig(2);
	CHECK(c.access.mode == satip::AccessAll);
	CHECK(c.access.allowed.empty());
	CHECK(c.access.blocked.empty());
	CHECK(c.watcher == NULL);
	CHECK(c.hw_of == satip::neighbourHw);
}

TEST_CASE("the server takes the shared pid limit", "[driver][satipserver]")
{
	// The channel list names no more pids than a session takes.
	CHECK(satip::defaultConfig(2).sessions.max_pids == satip::kMaxPids);
}

TEST_CASE("a device nobody decided about borrows while every device may, and the server notes it",
	  "[driver][satipserver]")
{
	Neighbours table;
	// Without a watcher: nobody is told, the note waits all the same.
	Running r(watched());
	Client c(r.server.Port());
	table.is(c, 7);
	REQUIRE(Client::status(c.ask("SETUP", c.base() + kTune, c.transport() + "User-Agent: TestPlayer/2.1\r\n")) ==
		200);

	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(7));
	CHECK(seen[0].peer.addr.s_addr == htonl(INADDR_LOOPBACK));
	CHECK(seen[0].agent == "TestPlayer/2.1");
	CHECK(seen[0].refused_ms == -1);
	// What was taken does not come again.
	CHECK(taken(r.server).empty());
}

TEST_CASE("a device the neighbour table does not know is known by its address", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);

	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
	CHECK(seen[0].agent.empty());
	CHECK(table.asked() == std::vector<std::string>(1, "lo"));
}

TEST_CASE("the neighbour table is asked once for a connection, with the interface that has the address it came to",
	  "[driver][satipserver]")
{
	Neighbours table;
	SECTION("a server that does not announce itself")
	{
		Running r(watched());
		Client c(r.server.Port());
		table.is(c, 3);
		REQUIRE(c.setup(kTune) == 200);
		REQUIRE(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) == 200);
		REQUIRE(c.play() == 200);
		CHECK(table.asked() == std::vector<std::string>(1, "lo"));
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(3));
	}
	SECTION("a server that announces itself")
	{
		Announced a;
		a.config.hw_of = hwOf;
		a.start();
		Client c(a.server->Port());
		table.is(c, 3);
		REQUIRE(c.setup(kTune) == 200);
		CHECK(table.asked() == std::vector<std::string>(1, "lo"));
		const std::vector<satip::SeenEvent> seen = taken(*a.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(3));
	}
	SECTION("a connection on an interface that is not one of the home network")
	{
		// The loopback interface does not stand in here, so the local address is on no interface that counts.
		satip::ServerConfig config = quick();
		config.hw_of = hwOf;
		Running r(config);
		Client c(r.server.Port());
		table.is(c, 3);
		REQUIRE(c.setup(kTune) == 200);
		CHECK(table.asked().empty());
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
	}
	SECTION("a server without a way to ask")
	{
		satip::ServerConfig config = watched();
		config.hw_of = NULL;
		Running r(config);
		Client c(r.server.Port());
		table.is(c, 3);
		REQUIRE(c.setup(kTune) == 200);
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
	}
}

TEST_CASE("a device that is not allowed is turned away where only allowed devices may borrow",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	config.device = testDevice();
	Running r(config);
	Client c(r.server.Port());
	table.is(c, 7);
	/* A refusal is told with the clock of the pass that read the request,
	   and that may be the pass that answered the request before it. */
	const int64_t before = nowMs();
	// The server has taken the connection once this is answered.
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	const size_t files = openFiles();
	// Counted for real: without that the comparisons below would tell nothing.
	REQUIRE(files > 0);

	const std::string setup = c.ask("SETUP", c.base() + kTune, c.transport() + "User-Agent: TestPlayer/2.1\r\n");
	const int64_t after = nowMs();
	REQUIRE(Client::status(setup) == 403);
	CHECK(Client::header(setup, "CSeq") == "2");
	CHECK(Client::header(setup, "Session").empty());
	// Nothing is left open for the session it asked for.
	CHECK(openFiles() == files);
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(7));
		CHECK(seen[0].agent == "TestPlayer/2.1");
		CHECK(seen[0].refused_ms >= before);
		CHECK(seen[0].refused_ms <= after);
	}

	const std::string describe = c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n");
	REQUIRE(Client::status(describe) == 403);
	CHECK(Client::header(describe, "CSeq") == "3");
	// The answer does not tell what else is wrong with a request.
	REQUIRE(Client::status(c.ask("SETUP", c.base() + kTune)) == 403);
	REQUIRE(Client::status(c.ask("SETUP", c.base() + "?src=1&freq=none", c.transport())) == 403);
	REQUIRE(Client::status(c.ask("DESCRIBE", c.base() + "stream=9", "Accept: application/sdp\r\n")) == 403);
	REQUIRE(Client::status(c.ask("DESCRIBE", c.base(), "Accept: text/html\r\n")) == 403);
	CHECK(openFiles() == files);

	// What is there for every device stays there.
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	REQUIRE(httpGet(r.server.Port(), "/desc.xml").compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);

	// One note for the device, whatever it sent.
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(7));
	CHECK(seen[0].refused_ms >= after);
	usleep(100 * 1000);
	CHECK(r.backend.count("ask ") == 0);
}

TEST_CASE("what is no request is answered as before for a device that may not borrow", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	Running r(config);
	Client c(r.server.Port());
	table.is(c, 7);
	SECTION("a line without a method")
	{
		c.sendText(" rtsp://127.0.0.1/ RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	}
	SECTION("a request that has no end at the limit")
	{
		// Exactly the limit: nothing is left unread that would reset the connection when the server closes it.
		c.sendText("SETUP " + std::string(satip::kMaxRequest - 6, 'a'));
	}
	REQUIRE(Client::status(c.response()) == 400);
	REQUIRE(c.closed());
	CHECK(taken(r.server).empty());
	CHECK(table.asked().empty());
	CHECK(r.backend.count("ask ") == 0);
}

TEST_CASE("a blocked device is turned away while every other device may borrow", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client blocked(r.server.Port()), other(r.server.Port());
	table.is(blocked, 7);
	table.is(other, 8);

	REQUIRE(blocked.setup(kTune) == 403);
	REQUIRE(other.setup(kOther) == 200);
	REQUIRE(other.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,18", 1000) == "update 1 play=1 pids=0,18");
	CHECK(r.backend.count("ask 11954000") == 0);
	CHECK(taken(r.server).size() == 2);
}

TEST_CASE("an allowed device borrows where only allowed devices may", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed, hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	table.is(c, 7);

	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(seen[0].refused_ms == -1);
}

TEST_CASE("a device that may no longer borrow loses its lend at once, the others play on", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	r.backend.fallback = satip::AskGranted;
	Client a(r.server.Port()), b(r.server.Port());
	table.is(a, 1);
	table.is(b, 2);
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	REQUIRE(b.setup(kOther) == 200);
	REQUIRE(b.play() == 200);
	REQUIRE(r.backend.waitLast("update 2", "update 2 play=1 pids=0,18", 1000) == "update 2 play=1 pids=0,18");

	SECTION("it is blocked")
	{
		r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(1)));
		REQUIRE(a.closed());
	}
	SECTION("only allowed devices may borrow from now on, and nobody decided about it")
	{
		r.server.SetAccess(rulesOf(satip::AccessListed, hwKey(2)));
		REQUIRE(a.closed());
	}
	// Muted first, then given back.
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	CHECK(r.backend.last("update 1") == "update 1 play=0 pids=");
	CHECK(r.backend.at("update 1 play=0 pids=") < r.backend.at("end 1"));

	REQUIRE(b.play() == 200);
	CHECK(r.backend.count("end 2") == 0);
	CHECK(r.backend.last("update 2") == "update 2 play=1 pids=0,18");

	// And it is turned away when it comes again.
	Client again(r.server.Port());
	table.is(again, 1);
	REQUIRE(again.setup(kTune) == 403);
}

TEST_CASE("rules that leave a device its right leave its lend alone", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	r.backend.fallback = satip::AskGranted;
	Client a(r.server.Port());
	table.is(a, 1);
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");

	r.server.SetAccess(rulesOf(satip::AccessAll));
	r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(9)));
	r.server.SetAccess(rulesOf(satip::AccessListed, hwKey(1)));
	// The server thread takes what it was told before it reads a request that was sent after.
	REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
	REQUIRE(a.play() == 200);
	CHECK(r.backend.count("end") == 0);
	CHECK(r.backend.last("update 1") == "update 1 play=1 pids=0,17");
}

TEST_CASE("a device that is blocked loses the sessions of all its connections in one go", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched(4));
	r.backend.fallback = satip::AskGranted;
	// The connection of device 1 that was made first holds a tuner.
	Client a1(r.server.Port());
	table.is(a1, 1);
	REQUIRE(a1.setup(tune(11000)) == 200);
	REQUIRE(a1.play() == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));

	/* The backend holds the ask of device 2. Behind it wait the ask of the
	   second connection of device 1 and then the one of device 3. */
	r.backend.holdAsks();
	Client b(r.server.Port()), a2(r.server.Port()), c(r.server.Port());
	table.is(b, 2);
	table.is(a2, 1);
	table.is(c, 3);
	REQUIRE(b.setup(tune(11200)) == 200);
	REQUIRE(r.backend.waitCount("ask 11200000", 1, 1000));
	REQUIRE(a2.setup(tune(11400)) == 200);
	REQUIRE(c.setup(tune(11600)) == 200);
	// The second connection of device 1 ends; its session and its ask stay.
	a2.hangUp();
	usleep(150 * 1000);
	REQUIRE(Client::body(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")).find("a=control:stream=3\r\n") !=
		std::string::npos);

	/* When the lend of device 1 is muted, the held ask goes on and the
	   backend waits for the ask the lend thread takes next. A server that
	   ended the sessions one after the other had the second ask of device 1
	   still in its queue then. */
	r.backend.onMute(1);
	r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(1)));
	REQUIRE(r.backend.afterMute(3000) == "ask 11600000");
	REQUIRE(a1.closed());
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	REQUIRE(r.backend.waitCount("asked ", 3, 1000));
	usleep(100 * 1000);
	CHECK(r.backend.count("ask 11400000") == 0);
}

TEST_CASE("a tuner granted to a device that was blocked meanwhile goes back", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	r.backend.fallback = satip::AskGranted;
	r.backend.holdAsks();
	Client a(r.server.Port());
	table.is(a, 1);
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.play() == 200);
	// The lend thread has taken the ask; the backend holds it.
	REQUIRE(r.backend.waitCount("ask 11954000", 1, 1000));

	r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(1)));
	REQUIRE(a.closed());
	r.backend.letGo();
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	// No session got it: it never played.
	CHECK(r.backend.count("update 1 play=1") == 0);
	CHECK(r.backend.last("update 1") == "update 1 play=0 pids=");
}

TEST_CASE("the server keeps notes about no more devices than its limit", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	for (int device = 1; device <= 40; ++device)
	{
		Client c(r.server.Port());
		table.is(c, device);
		REQUIRE(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) != 403);
	}
	std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == satip::kMaxSeen);
	// The devices that came first.
	for (size_t i = 0; i < seen.size(); ++i)
		CHECK(satip::peerKey(seen[i].peer) == hwKey((int) i + 1));

	// There is room again once the notes are taken.
	Client c(r.server.Port());
	table.is(c, 40);
	REQUIRE(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) != 403);
	seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(40));
}

TEST_CASE("the watcher is told when a note waits where none did, and not again until the notes are taken",
	  "[driver][satipserver]")
{
	Neighbours table;
	CountingWatcher watcher;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	config.watcher = &watcher;
	Running r(config);
	Client c(r.server.Port()), d(r.server.Port());
	table.is(c, 5);
	table.is(d, 6);

	for (int i = 0; i < 10; ++i)
		REQUIRE(c.setup(kTune) == 403);
	CHECK(watcher.calls == 1);
	// A second device while the note of the first waits.
	REQUIRE(d.setup(kTune) == 403);
	CHECK(watcher.calls == 1);
	CHECK(taken(r.server).size() == 2);

	REQUIRE(d.setup(kTune) == 403);
	CHECK(watcher.calls == 2);
	REQUIRE(c.setup(kTune) == 403);
	CHECK(watcher.calls == 2);
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 2);
	// In the order they came in.
	CHECK(satip::peerKey(seen[0].peer) == hwKey(6));
	CHECK(satip::peerKey(seen[1].peer) == hwKey(5));
}

TEST_CASE("a note keeps the time its device was turned away when the device is let in afterwards",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	Running r(config);
	Client c(r.server.Port());
	table.is(c, 5);

	const int64_t before = nowMs();
	REQUIRE(Client::status(c.ask("SETUP", c.base() + kTune, c.transport() + "User-Agent: First/1\r\n")) == 403);
	const int64_t after = nowMs();
	// The connection of a device that is allowed now stays.
	r.server.SetAccess(rulesOf(satip::AccessListed, hwKey(5)));
	REQUIRE(Client::status(c.ask("SETUP", c.base() + kTune, c.transport() + "User-Agent: Second/2\r\n")) == 200);

	std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(seen[0].refused_ms >= before);
	CHECK(seen[0].refused_ms <= after);
	// What the device calls itself is what it said last.
	CHECK(seen[0].agent == "Second/2");

	// A note of its own for what comes after the notes were taken.
	REQUIRE(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) == 200);
	seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(seen[0].refused_ms == -1);
	CHECK(seen[0].agent.empty());
}

TEST_CASE("a request sent once the rest of a queued answer went out meets the rules changed before it",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	Staged s(config);
	Client c(s.port());
	table.is(c, 5);
	// The answer that turns the SETUP away goes out in two parts.
	stage.limit(c.localPort(), 10);
	c.sendText(c.text("SETUP", c.base() + kTune, c.transport()));
	for (const int64_t until = nowMs() + 1000; c.waiting() < 10 && nowMs() < until;)
		usleep(1000);
	REQUIRE(c.waiting() == 10);
	// The round that sent the first part has ended; the rest waits in the server.
	REQUIRE(stage.holdRound());
	/* Once the rest is out, in the server thread, the device is let in and
	   the client asks again, before that round comes to reading. */
	struct Again
	{
		int fd;
		std::atomic<bool> ran, sent, queued;
		Again() : fd(-1), ran(false), sent(false), queued(false) {}
		~Again()
		{
			if (fd >= 0)
				close(fd);
		}
	};
	// Its own descriptor: the client may close while the server still holds the hook.
	const std::shared_ptr<Again> again = std::make_shared<Again>();
	again->fd = dup(c.tcp);
	REQUIRE(again->fd >= 0);
	const std::string text = c.text("SETUP", c.base() + kTune, c.transport());
	CSatipServer *server = s.server.get();
	stage.afterSend(c.localPort(), [server, again, text](int fd) {
		server->SetAccess(rulesOf(satip::AccessListed, hwKey(5)));
		again->ran = true;
		// No test macro in the server thread; the test checks the flags.
		if (send(again->fd, text.data(), text.size(), MSG_NOSIGNAL | MSG_DONTWAIT) != (ssize_t) text.size())
			return;
		again->sent = true;
		int queued = 0;
		const int64_t until = nowMs() + 1000;
		while (ioctl(fd, FIONREAD, &queued) == 0 && queued < (int) text.size() && nowMs() < until)
			usleep(1000);
		again->queued = queued >= (int) text.size();
	});
	stage.unlimit(c.localPort());
	stage.release(stagedClock());
	REQUIRE(Client::status(c.response()) == 403);
	const int second = Client::status(c.response());
	REQUIRE(again->ran);
	REQUIRE(again->sent);
	REQUIRE(again->queued);
	CHECK(second == 200);
}

TEST_CASE("a device that was turned away keeps its connection while rules come by which it still may not borrow",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	Running r(config);
	Client c(r.server.Port());
	table.is(c, 5);
	REQUIRE(c.setup(kTune) == 403);

	// The same rules again, from a caller that changed nothing.
	r.server.SetAccess(rulesOf(satip::AccessListed));
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	REQUIRE(c.setup(kTune) == 403);
	// Other rules by which it may not borrow either.
	r.server.SetAccess(rulesOf(satip::AccessListed, hwKey(6)));
	REQUIRE(c.setup(kTune) == 403);
	r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(5)));
	REQUIRE(c.setup(kTune) == 403);
	// Its next request on that connection is answered by the rules of then.
	r.server.SetAccess(rulesOf(satip::AccessAll));
	REQUIRE(c.setup(kTune) == 200);
}

TEST_CASE("the notes are in the order of what each device sent last", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	Running r(config);
	Client a(r.server.Port()), b(r.server.Port());
	table.is(a, 5);
	table.is(b, 6);
	REQUIRE(a.setup(kTune) == 403);
	REQUIRE(b.setup(kTune) == 403);
	REQUIRE(a.setup(kTune) == 403);

	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 2);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(6));
	CHECK(satip::peerKey(seen[1].peer) == hwKey(5));

	// A list that takes them in that order has the device that sent last as the one heard of last.
	satip::AccessList list;
	for (size_t i = 0; i < seen.size(); ++i)
		list.seen(satip::peerKey(seen[i].peer), "192.0.2.10", seen[i].agent, seen[i].refused_ms / 1000, 1700000000);
	REQUIRE(list.entries().size() == 2);
	CHECK(list.entries()[0].key == hwKey(5));
}

TEST_CASE("a note that was not taken outlasts the stop of the server and not its next start", "[driver][satipserver]")
{
	Neighbours table;
	FakeBackend backend;
	CSatipServer server(backend, watched());
	REQUIRE(server.Start(0));
	{
		Client c(server.Port());
		table.is(c, 5);
		REQUIRE(c.setup(kTune) == 200);
	}
	server.Stop();

	SECTION("it is there after the stop")
	{
		const std::vector<satip::SeenEvent> seen = taken(server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(5));
	}
	SECTION("the next start clears it")
	{
		REQUIRE(server.Start(0));
		CHECK(taken(server).empty());
		server.Stop();
	}
}

TEST_CASE("a connection that asked for no tuner is not looked up and outlasts every change of the rules",
	  "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	Client c(r.server.Port());
	table.is(c, 5);
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);

	r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(5)));
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	r.server.SetAccess(rulesOf(satip::AccessListed));
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	CHECK(table.asked().empty());
	CHECK(taken(r.server).empty());
}

TEST_CASE("rules handed to a SAT>IP server that does not run are not kept", "[driver][satipserver]")
{
	Neighbours table;
	FakeBackend backend;
	CSatipServer server(backend, watched());
	server.SetAccess(rulesOf(satip::AccessListed));
	REQUIRE(server.Start(0));
	Client c(server.Port());
	table.is(c, 5);
	// It runs with the rules it was made with.
	REQUIRE(c.setup(kTune) == 200);
	server.Stop();
}

TEST_CASE("a blocked device gets 403 for every request that names a session and renews nothing",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.sessions.timeout_s = 2;
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client owner(r.server.Port()), blocked(r.server.Port());
	table.is(owner, 8);
	table.is(blocked, 7);
	REQUIRE(owner.setup(kTune) == 200);
	REQUIRE(owner.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	const std::string owned = "Session: " + owner.session + "\r\n";

	// The id of a live session, one nobody has and an empty header get the same answer, for every method.
	const std::string ids[] = { owner.session, "0123456789", "" };
	for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i)
	{
		const std::string named = "Session: " + ids[i] + "\r\n";
		std::vector<std::string> answers;
		answers.push_back(blocked.ask("OPTIONS", blocked.base(), named));
		answers.push_back(blocked.ask("DESCRIBE", blocked.base(), named + "Accept: application/sdp\r\n"));
		answers.push_back(blocked.ask("SETUP", blocked.base() + kOther, blocked.transport() + named));
		answers.push_back(blocked.ask("PLAY", owner.streamUri(kOther), named));
		answers.push_back(blocked.ask("PAUSE", owner.streamUri(""), named));
		answers.push_back(blocked.ask("TEARDOWN", owner.streamUri(""), named));
		for (size_t j = 0; j < answers.size(); ++j)
		{
			CAPTURE(i, j);
			CHECK(Client::status(answers[j]) == 403);
			CHECK(Client::header(answers[j], "Session").empty());
		}
		// The owner keeps its session alive meanwhile.
		REQUIRE(Client::status(owner.ask("OPTIONS", owner.base(), owned)) == 200);
	}
	// Nothing of it reached the session.
	CHECK(r.backend.count("ask 12188000") == 0);
	CHECK(r.backend.count("end") == 0);
	CHECK(r.backend.last("update 1") == "update 1 play=1 pids=0,17");

	// Named again and again by the blocked device alone, the session ends at its timeout.
	bool ended = false;
	for (const int64_t until = nowMs() + 6000; !ended && nowMs() < until;)
	{
		REQUIRE(Client::status(blocked.ask("PLAY", owner.streamUri(""), owned)) == 403);
		REQUIRE(Client::status(blocked.ask("OPTIONS", blocked.base(), owned)) == 403);
		usleep(100 * 1000);
		ended = r.backend.count("end 1") > 0;
	}
	REQUIRE(ended);
	// The answer does not tell that it is gone.
	CHECK(Client::status(blocked.ask("PLAY", owner.streamUri(""), owned)) == 403);
	// The owner's connection ended with the session; over a new one it is gone.
	CHECK(owner.closed());
	Client again(r.server.Port());
	table.is(again, 8);
	again.adopt(owner);
	CHECK(again.play() == 454);
}

TEST_CASE("a blocked device at the address of an allowed one cannot steer its session", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	// Two keys on one address: two devices behind it, one of them blocked.
	Client allowed(r.server.Port()), blocked(r.server.Port());
	table.is(allowed, 8);
	table.is(blocked, 7);
	REQUIRE(allowed.setup(kTune) == 200);
	REQUIRE(allowed.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	const std::string named = "Session: " + allowed.session + "\r\n";

	CHECK(Client::status(blocked.ask("PLAY", allowed.streamUri("?addpids=100&delpids=17"), named)) == 403);
	CHECK(Client::status(blocked.ask("PLAY", allowed.streamUri(kOther), named)) == 403);
	CHECK(Client::status(blocked.ask("OPTIONS", blocked.base(), named)) == 403);
	CHECK(Client::status(blocked.ask("DESCRIBE", allowed.streamUri(""), named + "Accept: application/sdp\r\n")) ==
	      403);
	CHECK(Client::status(blocked.ask("TEARDOWN", allowed.streamUri(""), named)) == 403);

	// Its session plays on as its owner set it up.
	usleep(100 * 1000);
	CHECK(r.backend.count("ask ") == 1);
	CHECK(r.backend.count("end") == 0);
	CHECK(r.backend.last("update 1") == "update 1 play=1 pids=0,17");
	const std::string describe = allowed.ask("DESCRIBE", allowed.streamUri(""), named + "Accept: application/sdp\r\n");
	REQUIRE(Client::status(describe) == 200);
	CHECK(Client::body(describe).find("a=sendonly") != std::string::npos);
	REQUIRE(allowed.play() == 200);
	REQUIRE(allowed.teardown() == 200);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
}

TEST_CASE("a device the neighbour table learns after the first request is known by its hardware address from then on",
	  "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
	}
	REQUIRE(table.asked().size() == 1);

	// Looked up again at the next request it checks, which leaves no note.
	table.is(c, 4);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	CHECK(table.asked().size() == 2);
	CHECK(taken(r.server).empty());
	REQUIRE(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) == 200);
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(4));
		CHECK(seen[0].peer.addr.s_addr == htonl(INADDR_LOOPBACK));
	}
	// The hardware address stays with the connection: no more look-ups.
	REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "Session: " + c.session + "\r\n")) == 200);
	CHECK(table.asked().size() == 2);

	// Rules that let in that hardware address alone leave the connection its session; its next PLAY passes.
	r.server.SetAccess(rulesOf(satip::AccessListed, hwKey(4)));
	REQUIRE(c.play("?addpids=18") == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17,18", 1000) == "update 1 play=1 pids=0,17,18");
	CHECK(r.backend.count("end") == 0);
	CHECK(table.asked().size() == 2);
}

TEST_CASE("a playing session of a device that turns out to be blocked ends at the next request of its connection, also "
	  "a headless OPTIONS",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
	}

	// The table learns the hardware address of the device behind the connection, which is blocked.
	table.is(c, 7);
	std::string answer;
	SECTION("a PLAY")
	{
		answer = c.ask("PLAY", c.streamUri(""), "Session: " + c.session + "\r\n");
	}
	SECTION("an OPTIONS without a Session header")
	{
		answer = c.ask("OPTIONS", c.base());
	}
	REQUIRE(Client::status(answer) == 403);
	// Muted first, then given back; the connection ends behind its answer.
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	CHECK(r.backend.last("update 1") == "update 1 play=0 pids=");
	CHECK(r.backend.at("update 1 play=0 pids=") < r.backend.at("end 1"));
	REQUIRE(c.closed());
	// A request that is no SETUP or DESCRIBE leaves no note.
	CHECK(taken(r.server).empty());
	CHECK(r.backend.count("ask ") == 1);
}

TEST_CASE("OPTIONS without a session on a connection without one stays unchecked, unnoted and not looked up",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed);
	Running r(config);
	// The table does not know the device: each check of its connection would ask it again.
	Client c(r.server.Port());
	REQUIRE(Client::status(c.ask("SETUP", c.base() + kTune, c.transport() + "User-Agent: TestPlayer/2.1\r\n")) ==
		403);
	REQUIRE(table.asked().size() == 1);

	for (int i = 0; i < 3; ++i)
		REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "User-Agent: Other/1\r\n")) == 200);
	REQUIRE(Client::status(c.ask("PAUSE", c.base(), "User-Agent: Other/1\r\n")) == 501);
	CHECK(table.asked().size() == 1);
	{
		// What the SETUP said stays in the note.
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
		CHECK(seen[0].agent == "TestPlayer/2.1");
		CHECK(seen[0].refused_ms >= 0);
	}

	// A Session header, also an empty one, makes OPTIONS a request that is checked, still without a note.
	REQUIRE(Client::status(c.ask("OPTIONS", c.base(), "Session: \r\nUser-Agent: Other/1\r\n")) == 403);
	CHECK(table.asked().size() == 2);
	CHECK(taken(r.server).empty());
	CHECK(r.backend.count("ask ") == 0);
}

TEST_CASE("a session set up over one connection plays, keeps alive and ends over others", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	const std::string bye = "Connection: close\r\n";
	Client first(s.port());
	REQUIRE(first.setup(kTune, bye) == 200);
	REQUIRE(first.closed());
	{
		Client c(s.port());
		c.adopt(first);
		REQUIRE(Client::status(c.ask("PLAY", c.streamUri(""), c.named() + bye)) == 200);
		REQUIRE(c.closed());
	}
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");

	// Renewed over a third connection, ten seconds before its time runs out.
	stage.set(kT0 + 50000);
	{
		Client c(s.port());
		c.adopt(first);
		const std::string a = c.ask("OPTIONS", c.base(), c.named() + bye);
		REQUIRE(Client::status(a) == 200);
		CHECK(Client::header(a, "Session") == first.session + ";timeout=60");
		REQUIRE(c.closed());
	}
	REQUIRE(stage.passTo(kT0 + 109999));
	CHECK(s.backend.count("end") == 0);
	CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	{
		Client c(s.port());
		c.adopt(first);
		REQUIRE(Client::status(c.ask("TEARDOWN", c.streamUri(""), c.named() + bye)) == 200);
		REQUIRE(c.closed());
	}
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
	CHECK(s.backend.last("update 1") == "update 1 play=0 pids=");
}

TEST_CASE("Connection: close ends the connection after its answer, also after a 403, and leaves what came behind it "
	  "unread",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Staged s(config);
	Client c(s.port());
	const std::string closing = c.text("OPTIONS", c.base(), "Connection: close\r\n");
	c.sendText(closing + c.text("OPTIONS", c.base(), ""));
	const std::string a = c.response();
	REQUIRE(Client::status(a) == 200);
	CHECK(Client::header(a, "CSeq") == "1");
	REQUIRE(c.closed());

	Client d(s.port());
	table.is(d, 7);
	const std::string describe =
		d.text("DESCRIBE", d.base(), "Accept: application/sdp\r\nConnection: Keep-Alive,close\r\n");
	d.sendText(describe + d.text("OPTIONS", d.base(), ""));
	const std::string refused = d.response();
	REQUIRE(Client::status(refused) == 403);
	CHECK(Client::header(refused, "CSeq") == "1");
	REQUIRE(d.closed());
}

TEST_CASE("a request read after the deadline finds its session expired, though an earlier one of the same round found "
	  "it",
	  "[driver][satipserver]")
{
	Staged s;
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	Client c(s.port()), b(s.port());
	b.adopt(a);
	// Another connection of its address finds the session.
	REQUIRE(Client::status(b.ask("OPTIONS", b.base(), b.named())) == 200);

	/* In one round: c is read before b, and the clock reaches the deadline
	   once the answer to c is out. */
	REQUIRE(stage.holdRound());
	c.sendText(c.text("DESCRIBE", c.base(), "Accept: application/sdp\r\n"));
	b.sendText(b.text("OPTIONS", b.base(), b.named()));
	stage.jumpAfterSend(c.localPort(), kT0 + 60000);
	stage.release(kT0 + 59999, { c.localPort(), b.localPort() });
	const std::string described = c.response();
	REQUIRE(Client::status(described) == 200);
	CHECK(Client::body(described).find("a=control:stream=1\r\n") != std::string::npos);
	CHECK(Client::status(b.response()) == 454);
	CHECK(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) == 404);
}

TEST_CASE("a session named from another address is not found", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client owner(s.port());
	REQUIRE(owner.setup(kTune) == 200);
	REQUIRE(owner.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");

	Client away(s.port(), 0, "127.0.0.2");
	away.adopt(owner);
	CHECK(Client::status(away.ask("PLAY", away.streamUri(""), away.named())) == 454);
	CHECK(Client::status(away.ask("OPTIONS", away.base(), away.named())) == 454);
	CHECK(Client::status(away.ask("DESCRIBE", away.streamUri(""), away.named() + "Accept: application/sdp\r\n")) ==
	      454);
	CHECK(Client::status(away.ask("TEARDOWN", away.streamUri(""), away.named())) == 454);
	// Without an id it is described like every session.
	const std::string all = away.ask("DESCRIBE", away.base(), "Accept: application/sdp\r\n");
	REQUIRE(Client::status(all) == 200);
	CHECK(Client::header(all, "Session").empty());
	CHECK(Client::body(all).find("a=control:stream=1\r\na=fmtp:33 ") != std::string::npos);

	// It plays on, and its own address finds it over any connection.
	CHECK(s.backend.count("end") == 0);
	CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	Client home(s.port());
	home.adopt(owner);
	CHECK(Client::status(home.ask("OPTIONS", home.base(), home.named())) == 200);
}

TEST_CASE("a session whose connections ended keeps its tuner until its timeout", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	{
		Client a(s.port()), b(s.port());
		REQUIRE(a.setup(kTune) == 200);
		b.adopt(a);
		REQUIRE(b.play() == 200);
		REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	}
	REQUIRE(stage.passTo(kT0 + 59999));
	CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	REQUIRE(stage.passTo(kT0 + 60000));
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
	CHECK(s.backend.last("update 1") == "update 1 play=0 pids=");
}

TEST_CASE("a connection closes when the last session managed through it times out, after the answer it owes, and "
	  "reads nothing behind it",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.idle_conn_s = 100;
	Staged s(config);
	Client a(s.port()), b(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(b.setup(kOther) == 200);
	// b owes an answer its client does not take, and a request waits behind it.
	stage.limit(b.localPort(), 0);
	const std::string owing = b.text("OPTIONS", b.base(), "");
	b.sendText(owing + b.text("OPTIONS", b.base(), ""));
	REQUIRE(stage.rounds(3));

	REQUIRE(stage.passTo(kT0 + 60000));
	REQUIRE(a.closed());
	CHECK(b.open());
	stage.unlimit(b.localPort());
	const std::string owed = b.response();
	REQUIRE(Client::status(owed) == 200);
	CHECK(Client::header(owed, "CSeq") == "2");
	REQUIRE(b.closed());
}

TEST_CASE("a connection stays ten seconds after the whole answer to the TEARDOWN of its last session; OPTIONS does not "
	  "extend it, a new session on it keeps it",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.idle_conn_s = 1;
	Staged s(config);
	Client a(s.port()), b(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(b.setup(kOther) == 200);
	REQUIRE(a.teardown() == 200);
	REQUIRE(b.teardown() == 200);

	stage.set(kT0 + 5000);
	REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
	REQUIRE(b.setup(kOther) == 200);
	REQUIRE(stage.passTo(kT0 + 9999));
	CHECK(a.open());
	REQUIRE(stage.passTo(kT0 + 10000));
	CHECK(a.closed());
	CHECK(b.open());
	CHECK(b.play() == 200);
}

TEST_CASE("a new connection of a peer at its limit takes the place of its longest silent one, whose session plays on",
	  "[driver][satipserver]")
{
	SECTION("the longest silent one goes; without one that is silent long enough the new one is refused")
	{
		satip::ServerConfig config = quick();
		config.max_conns_per_peer = 2;
		Staged s(config);
		s.backend.fallback = satip::AskGranted;
		Client b(s.port());
		REQUIRE(b.setup(kTune) == 200);
		REQUIRE(b.play() == 200);
		REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
		Client a(s.port());
		a.adopt(b);
		REQUIRE(Client::status(a.ask("OPTIONS", a.base(), a.named())) == 200);

		stage.set(kT0 + 12000);
		REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
		Client c(s.port());
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
		REQUIRE(b.closed());
		CHECK(s.backend.count("end") == 0);
		CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");

		Client d(s.port());
		d.sendText(d.text("OPTIONS", d.base(), ""));
		CHECK(d.response(1000).empty());
		CHECK(Client::status(a.ask("OPTIONS", a.base(), a.named())) == 200);
		REQUIRE(stage.passTo(kT0 + 71999));
		CHECK(s.backend.count("end") == 0);
		CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	}
	SECTION("one that is closing counts and is not taken")
	{
		satip::ServerConfig config = quick();
		config.max_conns_per_peer = 2;
		config.idle_conn_s = 1;
		Staged s(config);
		Client a(s.port());
		REQUIRE(a.setup(kTune) == 200);
		Client d(s.port());
		REQUIRE(Client::status(d.ask("OPTIONS", d.base(), "Connection: close\r\n")) == 200);
		REQUIRE(d.closed());

		stage.set(kT0 + 1500);
		REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
		Client c(s.port());
		c.sendText(c.text("OPTIONS", c.base(), ""));
		CHECK(c.response(1000).empty());
		// Its close makes room.
		REQUIRE(stage.passTo(kT0 + satip::kDrainMs));
		Client e(s.port());
		CHECK(Client::status(e.ask("OPTIONS", e.base())) == 200);
	}
}

TEST_CASE("switching to only allowed devices ends the sessions of several devices without open connections in one go, "
	  "and a late grant goes back",
	  "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched(4));
	r.backend.fallback = satip::AskGranted;
	Client a(r.server.Port()), b(r.server.Port()), d(r.server.Port()), c(r.server.Port());
	table.is(a, 1);
	table.is(b, 2);
	table.is(d, 4);
	table.is(c, 3);
	REQUIRE(a.setup(tune(11000)) == 200);
	REQUIRE(a.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0", 1000) == "update 1 play=1 pids=0");

	/* The ask of device 2 is under way and held; behind it wait the ask of
	   device 4 and then the one of device 3, which may borrow on. */
	r.backend.holdAsks();
	REQUIRE(b.setup(tune(11200)) == 200);
	REQUIRE(r.backend.waitCount("ask 11200000", 1, 1000));
	REQUIRE(d.setup(tune(11400)) == 200);
	REQUIRE(c.setup(tune(11600)) == 200);
	a.hangUp();
	b.hangUp();
	d.hangUp();
	usleep(150 * 1000);
	CHECK(r.backend.count("end") == 0);

	// Muting the lend of device 1 lets the held ask go; the next one is that of device 3.
	r.backend.onMute(1);
	r.server.SetAccess(rulesOf(satip::AccessListed, hwKey(3)));
	REQUIRE(r.backend.afterMute(3000) == "ask 11600000");
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	// The grant for device 2 came after its session had ended: it goes back unused.
	REQUIRE(r.backend.waitCount("end 2", 1, 1000));
	CHECK(r.backend.count("update 2 play=1") == 0);
	REQUIRE(r.backend.waitCount("update 3", 1, 1000));
	usleep(100 * 1000);
	CHECK(r.backend.count("ask 11400000") == 0);
	CHECK(r.backend.count("end 3") == 0);
}

TEST_CASE("a control connection keeps renewing with OPTIONS while another connection describes the session",
	  "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client control(s.port());
	REQUIRE(control.setup(kTune) == 200);
	REQUIRE(control.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");

	stage.set(kT0 + 30000);
	// Connected at the new time: one that has said nothing for ten seconds is closed.
	Client other(s.port());
	other.adopt(control);
	const std::string sdp = other.named() + "Accept: application/sdp\r\n";
	const std::string d = other.ask("DESCRIBE", other.streamUri(""), sdp);
	REQUIRE(Client::status(d) == 200);
	CHECK(Client::header(d, "Session") == control.session + ";timeout=60");
	stage.set(kT0 + 80000);
	REQUIRE(Client::status(control.ask("OPTIONS", control.base())) == 200);
	stage.set(kT0 + 100000);
	REQUIRE(Client::status(other.ask("DESCRIBE", other.streamUri(""), sdp)) == 200);
	stage.set(kT0 + 150000);
	REQUIRE(Client::status(control.ask("OPTIONS", control.base())) == 200);

	REQUIRE(stage.passTo(kT0 + 209999));
	CHECK(s.backend.count("end") == 0);
	CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	REQUIRE(stage.passTo(kT0 + 210000));
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
}

TEST_CASE("headless OPTIONS alone keep a session past its timeout", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.idle_conn_s = 100;
	Staged s(config);
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	for (int i = 1; i <= 3; ++i)
	{
		stage.set(kT0 + i * 50000);
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
	}
	REQUIRE(stage.passTo(kT0 + 209999));
	CHECK(s.backend.count("end") == 0);
	CHECK(s.backend.last("update 1") == "update 1 play=1 pids=0,17");
	CHECK(c.open());
	// Its time runs out after the last of them, and its connection ends with it.
	REQUIRE(stage.passTo(kT0 + 210000));
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
	REQUIRE(c.closed());
}

TEST_CASE("a request behind the one that let the last session expire is not handled", "[driver][satipserver]")
{
	Staged s;
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	Client b(s.port());
	b.adopt(a);
	REQUIRE(Client::status(b.ask("OPTIONS", b.base(), b.named())) == 200);

	REQUIRE(stage.holdRound());
	const std::string expiring = a.text("OPTIONS", a.base(), "");
	a.sendText(expiring + a.text("SETUP", a.base() + kOther, a.transport()));
	b.sendText(b.text("OPTIONS", b.base(), ""));
	stage.release(kT0 + 60000, { a.localPort(), b.localPort() });
	const std::string first = a.response();
	REQUIRE(Client::status(first) == 200);
	CHECK(Client::header(first, "CSeq") == "2");
	REQUIRE(a.closed());
	REQUIRE(b.closed());
	Client c(s.port());
	CHECK(Client::status(c.ask("DESCRIBE", c.base(), "Accept: application/sdp\r\n")) == 404);
}

TEST_CASE("a SETUP that itself lets the last session of its connection expire is answered and makes its session, and "
	  "the connection closes",
	  "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	const std::string first = a.session;
	// A session that ends before its tuner is asked for has no lend to give back.
	REQUIRE(s.backend.waitCount("ask", 1, 1000));
	REQUIRE(stage.holdRound());
	a.sendText(a.text("SETUP", a.base() + kOther, a.transport()));
	stage.release(kT0 + 60000, { a.localPort() });
	const std::string made = a.response();
	REQUIRE(Client::status(made) == 200);
	REQUIRE(a.closed());
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));

	// The new session plays on over a new connection.
	Client b(s.port());
	b.session = Client::header(made, "Session");
	b.session = b.session.substr(0, b.session.find(';'));
	b.stream = atoi(Client::header(made, "com.ses.streamID").c_str());
	CHECK(b.session != first);
	REQUIRE(b.play() == 200);
	REQUIRE(s.backend.waitLast("update 2", "update 2 play=1 pids=0,18", 1000) == "update 2 play=1 pids=0,18");
}

TEST_CASE("the ten seconds after a TEARDOWN start when its answer is out, on every connection of the session",
	  "[driver][satipserver]")
{
	Staged s;
	Client r(s.port());
	REQUIRE(r.setup(kTune) == 200);
	Client a(s.port());
	a.adopt(r);
	REQUIRE(Client::status(a.ask("OPTIONS", a.base(), a.named())) == 200);
	stage.set(kT0 + 1000);
	int64_t out = kT0 + 1000;
	SECTION("the answer goes out whole")
	{
		REQUIRE(r.teardown() == 200);
	}
	SECTION("the answer goes out in parts")
	{
		stage.limit(r.localPort(), 10);
		r.sendText(r.text("TEARDOWN", r.streamUri(""), r.named()));
		for (const int64_t until = nowMs() + 1000; r.waiting() < 10 && nowMs() < until;)
			usleep(1000);
		REQUIRE(r.waiting() == 10);
		out = kT0 + 3000;
		stage.set(out);
		stage.unlimit(r.localPort());
		REQUIRE(Client::status(r.response()) == 200);
	}
	SECTION("the clock moves on while the answer goes out")
	{
		out = kT0 + 4000;
		stage.jumpAfterSend(r.localPort(), out);
		REQUIRE(r.teardown() == 200);
	}
	REQUIRE(stage.passTo(out + 9999));
	CHECK(r.open());
	CHECK(a.open());
	REQUIRE(stage.passTo(out + 10000));
	CHECK(r.closed());
	CHECK(a.closed());
}

TEST_CASE("a TEARDOWN answer that never goes out starts the ten seconds when its connection closes",
	  "[driver][satipserver]")
{
	Staged s;
	Client r(s.port());
	REQUIRE(r.setup(kTune) == 200);
	Client a(s.port());
	a.adopt(r);
	REQUIRE(Client::status(a.ask("OPTIONS", a.base(), a.named())) == 200);
	stage.limit(r.localPort(), 0);
	stage.set(kT0 + 1000);
	r.sendText(r.text("TEARDOWN", r.streamUri(""), r.named()));
	REQUIRE(stage.rounds(3));
	// The answer hangs for as long as a connection may take nothing.
	REQUIRE(stage.passTo(kT0 + 11000));
	REQUIRE(r.closed());
	REQUIRE(stage.passTo(kT0 + 20999));
	CHECK(a.open());
	REQUIRE(stage.passTo(kT0 + 21000));
	CHECK(a.closed());
}

TEST_CASE("the ten seconds of an answer that never goes out start by the clock as its connection closes",
	  "[driver][satipserver]")
{
	Staged s;
	Client r(s.port());
	REQUIRE(r.setup(kTune) == 200);
	Client a(s.port());
	a.adopt(r);
	REQUIRE(Client::status(a.ask("OPTIONS", a.base(), a.named())) == 200);
	Client x(s.port());
	REQUIRE(Client::status(x.ask("OPTIONS", x.base())) == 200);
	stage.limit(r.localPort(), 0);
	stage.set(kT0 + 1000);
	r.sendText(r.text("TEARDOWN", r.streamUri(""), r.named()));
	REQUIRE(stage.rounds(3));
	/* r closes in the round that begins at kT0 + 11000; the answer to x,
	   earlier in that round, moves the clock on. */
	REQUIRE(stage.holdRound());
	x.sendText(x.text("OPTIONS", x.base(), ""));
	stage.jumpAfterSend(x.localPort(), kT0 + 12000);
	stage.release(kT0 + 11000, { x.localPort() });
	REQUIRE(Client::status(x.response()) == 200);
	REQUIRE(r.closed());
	REQUIRE(stage.passTo(kT0 + 21999));
	CHECK(a.open());
	REQUIRE(stage.passTo(kT0 + 22000));
	CHECK(a.closed());
}

TEST_CASE("an older TEARDOWN answer does not set the time of a connection that waits for a younger one",
	  "[driver][satipserver]")
{
	Staged s;
	Client r(s.port());
	REQUIRE(r.setup(kTune) == 200);
	Client a(s.port());
	a.adopt(r);
	REQUIRE(Client::status(a.ask("OPTIONS", a.base(), a.named())) == 200);
	// The answer to the TEARDOWN on r is held.
	stage.limit(r.localPort(), 0);
	stage.set(kT0 + 1000);
	r.sendText(r.text("TEARDOWN", r.streamUri(""), r.named()));
	REQUIRE(stage.rounds(3));
	// a manages a new session, which ends over r2 with an answer that is held as well.
	stage.set(kT0 + 2000);
	REQUIRE(a.setup(kOther) == 200);
	Client r2(s.port());
	r2.adopt(a);
	stage.limit(r2.localPort(), 0);
	stage.set(kT0 + 3000);
	r2.sendText(r2.text("TEARDOWN", r2.streamUri(""), r2.named()));
	REQUIRE(stage.rounds(3));
	// The older answer goes out while a and r2 wait for the younger one, which goes out after it.
	stage.set(kT0 + 5000);
	stage.unlimit(r.localPort());
	REQUIRE(Client::status(r.response()) == 200);
	stage.set(kT0 + 7000);
	stage.unlimit(r2.localPort());
	REQUIRE(Client::status(r2.response()) == 200);

	REQUIRE(stage.passTo(kT0 + 14999));
	CHECK(r.open());
	REQUIRE(stage.passTo(kT0 + 15000));
	CHECK(r.closed());
	CHECK(a.open());
	CHECK(r2.open());
	REQUIRE(stage.passTo(kT0 + 16999));
	CHECK(a.open());
	CHECK(r2.open());
	REQUIRE(stage.passTo(kT0 + 17000));
	CHECK(a.closed());
	CHECK(r2.closed());
}

TEST_CASE("a SETUP just before the end of the ten seconds keeps the connection, one at the end does not",
	  "[driver][satipserver]")
{
	Staged s;
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.teardown() == 200);
	REQUIRE(stage.holdRound());
	a.sendText(a.text("SETUP", a.base() + kOther, a.transport()));
	SECTION("just before")
	{
		stage.release(kT0 + 9999, { a.localPort() });
		REQUIRE(Client::status(a.response()) == 200);
		REQUIRE(stage.passTo(kT0 + 10000));
		CHECK(a.open());
		CHECK(Client::status(a.ask("OPTIONS", a.base())) == 200);
	}
	SECTION("at the end")
	{
		stage.release(kT0 + 10000, { a.localPort() });
		REQUIRE(a.closed());
		Client b(s.port());
		CHECK(Client::status(b.ask("DESCRIBE", b.base(), "Accept: application/sdp\r\n")) == 404);
	}
}

TEST_CASE("what is no request at the end of the ten seconds gets no answer", "[driver][satipserver]")
{
	const std::string what = GENERATE(std::string("\x01\x02\x03 nonsense\r\n\r\n", 16),
					  std::string(satip::kMaxRequest, 'x'));
	Staged s;
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.teardown() == 200);
	REQUIRE(stage.holdRound());
	a.sendText(what);
	stage.release(kT0 + 10000, { a.localPort() });
	CHECK(a.response(1000).empty());
	CHECK(a.closed());
}

TEST_CASE("a connection in its ten seconds that takes up another session of its address stays", "[driver][satipserver]")
{
	Staged s;
	Client b(s.port());
	REQUIRE(b.setup(kOther) == 200);
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	SECTION("it names that session within the ten seconds")
	{
		REQUIRE(a.teardown() == 200);
		stage.set(kT0 + 5000);
		a.adopt(b);
		REQUIRE(a.play() == 200);
		REQUIRE(stage.passTo(kT0 + 10000));
		CHECK(a.open());
		// It renewed that session.
		REQUIRE(stage.passTo(kT0 + 64999));
		CHECK(a.open());
		CHECK(b.open());
		REQUIRE(stage.passTo(kT0 + 65000));
		CHECK(a.closed());
		CHECK(b.closed());
	}
	SECTION("a headless OPTIONS in its place lifts nothing")
	{
		REQUIRE(a.teardown() == 200);
		stage.set(kT0 + 5000);
		REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
		REQUIRE(stage.passTo(kT0 + 10000));
		CHECK(a.closed());
	}
	SECTION("it names that session while it waits for the answer that starts them")
	{
		Client r(s.port());
		r.adopt(a);
		stage.limit(r.localPort(), 0);
		stage.set(kT0 + 1000);
		r.sendText(r.text("TEARDOWN", r.streamUri(""), r.named()));
		REQUIRE(stage.rounds(3));
		stage.set(kT0 + 2000);
		a.adopt(b);
		REQUIRE(a.play() == 200);
		stage.set(kT0 + 3000);
		stage.unlimit(r.localPort());
		REQUIRE(Client::status(r.response()) == 200);
		REQUIRE(stage.passTo(kT0 + 13000));
		CHECK(r.closed());
		CHECK(a.open());
	}
	SECTION("a headless OPTIONS while it waits lifts nothing")
	{
		Client r(s.port());
		r.adopt(a);
		stage.limit(r.localPort(), 0);
		stage.set(kT0 + 1000);
		r.sendText(r.text("TEARDOWN", r.streamUri(""), r.named()));
		REQUIRE(stage.rounds(3));
		stage.set(kT0 + 2000);
		REQUIRE(Client::status(a.ask("OPTIONS", a.base())) == 200);
		stage.set(kT0 + 3000);
		stage.unlimit(r.localPort());
		REQUIRE(Client::status(r.response()) == 200);
		REQUIRE(stage.passTo(kT0 + 12999));
		CHECK(a.open());
		REQUIRE(stage.passTo(kT0 + 13000));
		CHECK(r.closed());
		CHECK(a.closed());
	}
}

TEST_CASE("a new TEARDOWN answer on a connection in its ten seconds starts them anew", "[driver][satipserver]")
{
	Staged s;
	Client b(s.port());
	REQUIRE(b.setup(kOther) == 200);
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.teardown() == 200);
	// Within its ten seconds a ends the session of b; the answer is held past their end.
	stage.set(kT0 + 5000);
	stage.limit(a.localPort(), 0);
	a.adopt(b);
	a.sendText(a.text("TEARDOWN", a.streamUri(""), a.named()));
	REQUIRE(stage.rounds(3));
	REQUIRE(stage.passTo(kT0 + 10000));
	CHECK(a.open());
	stage.set(kT0 + 12000);
	stage.unlimit(a.localPort());
	REQUIRE(Client::status(a.response()) == 200);
	REQUIRE(stage.passTo(kT0 + 21999));
	CHECK(a.open());
	CHECK(b.open());
	REQUIRE(stage.passTo(kT0 + 22000));
	CHECK(a.closed());
	CHECK(b.closed());
}

TEST_CASE("a connection in its ten seconds is not evicted", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.max_conns_per_peer = 2;
	config.idle_conn_s = 1;
	Staged s(config);
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.teardown() == 200);
	stage.set(kT0 + 5000);
	Client b(s.port());
	REQUIRE(Client::status(b.ask("OPTIONS", b.base())) == 200);
	Client c(s.port());
	c.sendText(c.text("OPTIONS", c.base(), ""));
	CHECK(c.response(1000).empty());
	CHECK(a.open());
	REQUIRE(stage.passTo(kT0 + 10000));
	CHECK(a.closed());
}

TEST_CASE("a connection with part of a request or bytes to read is not evicted", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.max_conns_per_peer = 2;
	config.idle_conn_s = 1;
	Staged s(config);
	Client a(s.port()), b(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(b.setup(kOther) == 200);
	// a has begun a request; b's waits unread when the new connection comes.
	const std::string half = a.text("OPTIONS", a.base(), "");
	a.sendText(half.substr(0, 10));
	REQUIRE(stage.rounds(3));
	REQUIRE(stage.holdRound());
	b.sendText(b.text("OPTIONS", b.base(), ""));
	Client c(s.port());
	stage.hide(b.localPort());
	stage.release(kT0 + 5000);
	c.sendText(c.text("OPTIONS", c.base(), ""));
	CHECK(c.response(1000).empty());

	// Both are served; silent again, one of them makes room.
	CHECK(Client::status(b.response()) == 200);
	a.sendText(half.substr(10));
	CHECK(Client::status(a.response()) == 200);
	REQUIRE(stage.passTo(kT0 + 7000));
	Client d(s.port());
	CHECK(Client::status(d.ask("OPTIONS", d.base())) == 200);
}

TEST_CASE("a closing connection sends its whole answer and an EOF though more data waits behind the request",
	  "[driver][satipserver]")
{
	Staged s;
	Client a(s.port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(stage.holdRound());
	// More than a round reads, in the buffer before the request is looked at.
	a.sendText(a.text("TEARDOWN", a.streamUri(""), a.named() + "Connection: close\r\n") + std::string(32 * 1024, 'x'));
	stage.release(kT0, { a.localPort() });
	REQUIRE(Client::status(a.response()) == 200);
	// The end, and no reset.
	REQUIRE(a.closed());
	a.hangUp();
}

namespace
{

/* The server's end of the connection from the client at port, as a
   descriptor of its own: what the server left unread stays countable
   through it after the server closed its descriptor. */
struct ServerEnd
{
	int fd;

	explicit ServerEnd(int client_port) : fd(-1)
	{
		for (int i = 0; i < 1024 && fd < 0; ++i)
		{
			int type = 0;
			socklen_t len = sizeof(type);
			if (getsockopt(i, SOL_SOCKET, SO_TYPE, &type, &len) == 0 && type == SOCK_STREAM &&
			    peerPort(i) == client_port)
				fd = fcntl(i, F_DUPFD_CLOEXEC, 0);
		}
	}

	~ServerEnd()
	{
		if (fd >= 0)
			close(fd);
	}

	// What the server has not read, in bytes.
	int unread() const
	{
		int n = 0;
		return ioctl(fd, FIONREAD, &n) == 0 ? n : -1;
	}

	/* Sends n bytes from the client's descriptor tcp and waits until they
	   have arrived and the server has read all there was, for two seconds
	   at most. */
	bool sendRead(int tcp, size_t n) const
	{
		const std::string bytes(n, 'x');
		if (send(tcp, bytes.data(), n, MSG_NOSIGNAL) != (ssize_t) n)
			return false;
		for (const int64_t until = nowMs() + 2000; nowMs() < until; usleep(1000))
		{
			int in_flight = 0;
			if (ioctl(tcp, SIOCOUTQ, &in_flight) == 0 && in_flight == 0 && unread() == 0)
				return true;
		}
		return false;
	}
};

/* Whether a new connection to port is taken within three seconds. */
bool newConnTaken(int port)
{
	bool taken = false;
	for (const int64_t until = nowMs() + 3000; !taken && nowMs() < until;)
	{
		Client c(port);
		taken = Client::status(c.ask("OPTIONS", c.base())) == 200;
		if (!taken)
			usleep(50 * 1000);
	}
	return taken;
}

} // namespace

TEST_CASE("a client that keeps writing to a closing connection is cut off at the bound", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.max_conns_per_peer = 1;
	Staged s(config);
	Client a(s.port());
	REQUIRE(Client::status(a.ask("OPTIONS", a.base(), "Connection: close\r\n")) == 200);
	REQUIRE(a.closed());
	{
		// While it closes it holds the place of its peer.
		Client b(s.port());
		b.sendText(b.text("OPTIONS", b.base(), ""));
		CHECK(b.response(500).empty());
	}
	SECTION("by the bytes it drops")
	{
		// The clock stands still: only the bytes can close it.
		const ServerEnd end(a.localPort());
		REQUIRE(end.fd >= 0);
		REQUIRE(end.sendRead(a.tcp, 1000));
		REQUIRE(end.sendRead(a.tcp, satip::kDrainBytes - 1001));
		{
			// One byte short of the bound it still holds the place.
			Client b(s.port());
			b.sendText(b.text("OPTIONS", b.base(), ""));
			CHECK(b.response(500).empty());
		}
		// The byte that reaches the bound, with more behind it in one write.
		const std::string last(1001, 'x');
		REQUIRE(send(a.tcp, last.data(), last.size(), MSG_NOSIGNAL) == (ssize_t) last.size());
		CHECK(newConnTaken(s.port()));
		// It read up to the bound and not past it.
		CHECK(end.unread() == 1000);
	}
	SECTION("by the time it drops for")
	{
		for (int i = 0; i < 4; ++i)
			(void) send(a.tcp, "xxxx", 4, MSG_NOSIGNAL);
		REQUIRE(stage.rounds(3));
		REQUIRE(stage.passTo(kT0 + satip::kDrainMs));
		CHECK(newConnTaken(s.port()));
	}
}

TEST_CASE("a server set to report every 0 ms reports on the default beat", "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.rtcp_ms = 0;
	Staged s(config);
	// No tuner is free: the server reports for the session, without lock.
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(c.lock(1000) == 0);
	REQUIRE(stage.rounds(3));
	CHECK(Client::datagram(c.rtcp, 0).empty());
	REQUIRE(stage.passTo(kT0 + satip::kRtcpEveryMs - 1));
	CHECK(Client::datagram(c.rtcp, 0).empty());
	REQUIRE(stage.passTo(kT0 + satip::kRtcpEveryMs));
	CHECK(c.lock(1000) == 0);
}

TEST_CASE("a SETUP whose preparation fails is answered 503 after expiry and renewal", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	stage.set(kT0 + 30000);
	// Connected at the new time: one that has said nothing for ten seconds is closed.
	Client b(s.port());
	REQUIRE(b.setup(kOther) == 200);
	REQUIRE(b.play() == 200);
	REQUIRE(s.backend.waitLast("update 2", "update 2 play=1 pids=0,18", 1000) == "update 2 play=1 pids=0,18");
	// c manages both from here on; b renews its own alone.
	REQUIRE(Client::status(c.ask("OPTIONS", c.base(), b.named())) == 200);
	stage.set(kT0 + 40000);
	REQUIRE(Client::status(b.ask("OPTIONS", b.base())) == 200);

	// At the deadline of the first, a SETUP on c finds no descriptor for its sockets.
	OneFreeFile files;
	REQUIRE(stage.holdRound());
	const std::string request = c.text("SETUP", c.base() + tune(12000), c.transport());
	files.lower();
	c.sendText(request);
	stage.release(kT0 + 90000, { c.localPort() });
	const std::string refused = c.response();
	files.restore();
	REQUIRE(Client::status(refused) == 503);
	CHECK(Client::header(refused, "Session").empty());
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));

	// The second was renewed by it and lives past its old deadline, without another request.
	REQUIRE(stage.passTo(kT0 + 149999));
	CHECK(s.backend.count("end 2") == 0);
	CHECK(s.backend.last("update 2") == "update 2 play=1 pids=0,18");
	REQUIRE(stage.passTo(kT0 + 150000));
	REQUIRE(s.backend.waitCount("end 2", 1, 1000));
}

TEST_CASE("a device first known by its hardware address on a new connection ends its provisional sessions when that "
	  "address is blocked",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	{
		Client a(r.server.Port());
		REQUIRE(a.setup(kTune) == 200);
		REQUIRE(Client::status(a.ask("PLAY", a.streamUri(""), a.named() + "Connection: close\r\n")) == 200);
		REQUIRE(a.closed());
	}
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	// Another connection of the address, known by it as well.
	Client d(r.server.Port());
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base(), "Accept: application/sdp\r\n")) == 200);

	// The table learns the device at that address, which is blocked; a new connection meets it first.
	Client e(r.server.Port());
	table.is(e, 7);
	REQUIRE(Client::status(e.ask("DESCRIBE", e.base(), "Accept: application/sdp\r\n")) == 403);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	CHECK(r.backend.last("update 1") == "update 1 play=0 pids=");
	CHECK(r.backend.at("update 1 play=0 pids=") < r.backend.at("end 1"));
	REQUIRE(d.closed());
	REQUIRE(e.closed());
}

TEST_CASE("a connection switched to the hardware key notes its next DESCRIBE under that key", "[driver][satipserver]")
{
	Neighbours table;
	Running r(watched());
	Client d(r.server.Port());
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base(), "Accept: application/sdp\r\n")) == 404);
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == "ip:127.0.0.1");
	}
	// Another connection of the address is known by its hardware address.
	Client e(r.server.Port());
	table.is(e, 6);
	REQUIRE(Client::status(e.ask("DESCRIBE", e.base(), "Accept: application/sdp\r\n")) == 404);
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(6));
	}
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base(), "Accept: application/sdp\r\nUser-Agent: Later/1\r\n")) == 404);
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(6));
	CHECK(seen[0].agent == "Later/1");
	// Known by its hardware address from then on, it is not looked up again.
	CHECK(table.asked().size() == 2);
}

namespace
{

/* The line of the application packet of an RTCP packet, empty where it has
   none. */
std::string sesOf(const std::string &d)
{
	const size_t at = d.find("SES1");
	if (at == std::string::npos || at + 8 > d.size())
		return "";
	const size_t n = ((size_t) (unsigned char) d[at + 6] << 8) | (unsigned char) d[at + 7];
	return at + 8 + n > d.size() ? "" : d.substr(at + 8, n);
}

/* What came on the RTP port of c within ms, in order. */
void takeRtp(Client &c, std::vector<RtpIn> &got, int ms)
{
	const std::vector<std::string> d = Client::datagrams(c.rtp, ms);
	for (size_t i = 0; i < d.size(); ++i)
		got.push_back(rtpIn(d[i]));
}

/* Reads the RTP port of c until a data packet of the lend came, for a
   second at most. */
void takeUntilLend(Client &c, std::vector<RtpIn> &got)
{
	const int64_t until = nowMs() + 1000;
	while (got.empty() || !got.back().lend)
	{
		const int64_t left = until - nowMs();
		const std::string d = Client::datagram(c.rtp, left > 0 ? (int) left : 0);
		REQUIRE_FALSE(d.empty());
		got.push_back(rtpIn(d));
	}
}

/* Whether the packets are of one sequence: each the one after the one
   before. */
bool oneSequence(const std::vector<RtpIn> &got)
{
	for (size_t i = 0; i < got.size(); ++i)
		if (!got[i].ok || (i > 0 && got[i].seq != (uint16_t) (got[i - 1].seq + 1)))
			return false;
	return true;
}

/* The session of c is set up with kTune and plays before its tuner comes:
   its ask waits until the server has sent an empty packet for it. Then the
   tuner is granted, and its lend is told to play. */
void playBeforeGrant(FakeBackend &backend, Client &c, std::vector<RtpIn> &got)
{
	backend.holdAsks();
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	const RtpIn first = rtpIn(Client::datagram(c.rtp, 1000));
	REQUIRE(first.ok);
	REQUIRE(first.payload == 0);
	got.push_back(first);
	backend.letGo();
	REQUIRE(backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
}

/* The tuning a session without tune data is reported with. */
satip::Tuned untuned()
{
	satip::Tuned t;
	t.src = 1;
	t.fe = 1;
	t.s2 = false;
	t.freq_khz = 0;
	t.sr_ksym = 0;
	t.pol = 0;
	return t;
}

} // namespace

TEST_CASE("a playing session without a tuner gets empty RTP packets", "[driver][satipserver]")
{
	// Without tune data, and with tune data for which no tuner is free.
	const std::string query = GENERATE(std::string(""), std::string(kTune));
	Running r;
	Client c(r.server.Port());
	REQUIRE(c.setup(query) == 200);
	REQUIRE(c.play() == 200);

	std::vector<RtpIn> got;
	const int64_t until = nowMs() + 5000;
	while (got.size() < 5 && nowMs() < until)
	{
		const std::string d = Client::datagram(c.rtp, (int) std::max<int64_t>(until - nowMs(), 0));
		if (!d.empty())
			got.push_back(rtpIn(d));
	}
	REQUIRE(got.size() == 5);
	CHECK(oneSequence(got));
	for (size_t i = 0; i < got.size(); ++i)
	{
		CHECK(got[i].ok);
		CHECK(got[i].type == 33);
		CHECK(got[i].payload == 0);
		if (i > 0)
			CHECK((int32_t) (got[i].ts - got[i - 1].ts) > 0);
	}
	CHECK(r.backend.count("update") == 0);
}

TEST_CASE("a playing session without tune data gets RTCP without lock", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup("") == 200);
	// Before PLAY nothing is sent.
	REQUIRE(c.lock(300) == -1);
	REQUIRE(c.play() == 200);

	// On the first frontend, of no frequency and without lock, and so on the beat.
	const std::string line = satip::sesLine(untuned(), satip::Signal(), std::set<uint16_t>());
	for (int i = 0; i < 3; ++i)
	{
		const std::string report = Client::datagram(c.rtcp, 1000);
		REQUIRE(report.size() >= 28);
		CHECK(sesOf(report) == line);
		CHECK(Client::lockOf(report) == 0);
	}
	CHECK(line == "ver=1.0;src=1;tuner=1,0,0,0,0,h,dvbs,,,,0,;pids=");
	CHECK(r.backend.count("ask ") == 0);
}

TEST_CASE("a session that runs out during the requests of a round gets nothing more in that round",
	  "[driver][satipserver]")
{
	Staged s;
	Client c(s.port());
	REQUIRE(c.setup("") == 200);
	REQUIRE(c.play() == 200);
	REQUIRE_FALSE(Client::datagram(c.rtp, 1000).empty());
	Client x(s.port());
	REQUIRE(Client::status(x.ask("OPTIONS", x.base())) == 200);
	REQUIRE(stage.rounds(3));
	c.drain(c.rtp);
	c.drain(c.rtcp);
	/* The round begins 10 ms before the session's deadline; the answer to
	   x moves the clock to it. */
	REQUIRE(stage.holdRound());
	x.sendText(x.text("OPTIONS", x.base(), ""));
	stage.jumpAfterSend(x.localPort(), kT0 + 60000);
	stage.release(kT0 + 59990, { x.localPort() });
	REQUIRE(Client::status(x.response()) == 200);
	REQUIRE(stage.holdRound());
	CHECK(Client::datagram(c.rtp, 0).empty());
	CHECK(Client::datagram(c.rtcp, 0).empty());
	stage.letGo();
}

TEST_CASE("a held session gets RTP and RTCP from the server until its lend takes the turn", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	r.backend.takeover_ms = 400;
	r.backend.data_every_ms = 30;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	// Granted and told to play; its lend takes the turn a while later.
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");

	std::vector<RtpIn> got;
	takeRtp(c, got, 1000);
	size_t lend = 0;
	while (lend < got.size() && !got[lend].lend)
		++lend;
	REQUIRE(lend > 0);
	REQUIRE(lend < got.size());
	for (size_t i = 0; i < got.size(); ++i)
	{
		INFO("packet " << i << " of " << got.size() << ", the lend's first at " << lend);
		if (i < lend)
			CHECK(got[i].payload == 0);
		else
			CHECK(got[i].lend);
	}
	CHECK(oneSequence(got));

	const std::vector<std::string> reports = Client::datagrams(c.rtcp, 100);
	size_t from = 0;
	while (from < reports.size() && !Client::lendReport(reports[from]))
		++from;
	REQUIRE(from > 0);
	REQUIRE(from < reports.size());
	for (size_t i = 0; i < reports.size(); ++i)
	{
		INFO("report " << i << " of " << reports.size() << ", the lend's first at " << from);
		if (i < from)
			CHECK(Client::lockOf(reports[i]) == 0);
		else
		{
			CHECK(Client::lendReport(reports[i]));
			CHECK(Client::lockOf(reports[i]) == 1);
		}
	}
}

TEST_CASE("empty packets go on across a lend and back with one sequence", "[driver][satipserver]")
{
	Running r;
	// The tuner asked for next is not free: from then on the server sends.
	r.backend.verdicts.push_back(satip::AskGranted);
	r.backend.data_every_ms = 30;
	Client c(r.server.Port());
	std::vector<RtpIn> got;
	bool lent = true;
	SECTION("the box takes the tuner")
	{
		playBeforeGrant(r.backend, c, got);
		takeUntilLend(c, got);
		r.backend.set(1, satip::Backend::Gone);
	}
	SECTION("the client tunes elsewhere")
	{
		playBeforeGrant(r.backend, c, got);
		takeUntilLend(c, got);
		REQUIRE(c.play(kOther) == 200);
		REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	}
	SECTION("the first update of the lend fails")
	{
		r.backend.fail_first = true;
		playBeforeGrant(r.backend, c, got);
		lent = false;
		// What was sent before the failed update, then an empty packet the server sends after it.
		for (std::string d = Client::datagram(c.rtp, 0); !d.empty(); d = Client::datagram(c.rtp, 0))
			got.push_back(rtpIn(d));
		const RtpIn next = rtpIn(Client::datagram(c.rtp, 1000));
		REQUIRE(next.ok);
		CHECK(next.payload == 0);
		CHECK(next.seq == (uint16_t) (got.back().seq + 1));
		got.push_back(next);
	}
	SECTION("an update of the lend fails once it has sent")
	{
		playBeforeGrant(r.backend, c, got);
		takeUntilLend(c, got);
		r.backend.fail_later = true;
		REQUIRE(c.play("?addpids=100") == 200);
		REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17,100", 1000) ==
			"update 1 play=1 pids=0,17,100");
	}
	takeRtp(c, got, 400);

	CHECK(oneSequence(got));
	size_t lend = 0;
	while (lend < got.size() && !got[lend].lend)
		++lend;
	CHECK(lend > 0);
	CHECK((lend < got.size()) == lent);
	// The server sends again behind the lend, or goes on where the lend never sent.
	size_t empty = got.size();
	for (size_t i = lent ? lend : 0; i < got.size(); ++i)
		if (got[i].payload == 0)
		{
			empty = i;
			break;
		}
	REQUIRE(empty < got.size());
	for (size_t i = empty; i < got.size(); ++i)
		CHECK(got[i].payload == 0);
	// Ended with the lend, or never begun: the server does not give back what it did not get.
	CHECK(r.backend.count("end") == (r.backend.count("update 1 play=0") > 0 ? 1 : 0));
}

TEST_CASE("a lend that rebuilds its filter leaves the turn to the server meanwhile", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	s.backend.data_every_ms = 30;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	std::vector<RtpIn> got;
	takeUntilLend(c, got);
	takeRtp(c, got, 100);
	REQUIRE(got.back().lend);
	c.drain(c.rtcp);

	// New pids: the lend gives the turn up while it builds its filter, and waits to be let back.
	REQUIRE(c.play("?addpids=100") == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17,100", 1000) == "update 1 play=1 pids=0,17,100");
	REQUIRE_FALSE(s.backend.hasTurn(1));

	// The clock passes the time of a report and of an empty packet: the server sends both.
	REQUIRE(stage.passTo(kT0 + 40));
	const std::string report = c.serverReport(1000);
	REQUIRE_FALSE(report.empty());
	CHECK(Client::lockOf(report) == 0);
	REQUIRE(stage.passTo(kT0 + 90));
	takeRtp(c, got, 200);
	REQUIRE(got.size() >= 2);
	CHECK(got.back().payload == 0);
	CHECK(got.back().ts == satip::rtpClock(kT0 + 90));

	// Only now the lend takes the turn back, and goes on with the sequence.
	s.backend.retake(1);
	const size_t before = got.size();
	takeUntilLend(c, got);
	CHECK(got.size() == before + 1);
	CHECK(oneSequence(got));
	CHECK(s.backend.hasTurn(1));
}

TEST_CASE("a yield right after a check is followed at once", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	std::vector<RtpIn> got;
	takeUntilLend(c, got);
	// It sent at the start of the clock and sends nothing more for now: it still runs.
	s.backend.silence(1);
	const RtpIn last = got.back();
	CHECK(last.ts == satip::rtpClock(kT0));

	// The check when its next packet is due finds it behind: the next one is 20 ms later.
	REQUIRE(stage.passTo(kT0 + 90));
	CHECK(stage.wakeAt() == kT0 + 110);
	CHECK(Client::datagram(c.rtp, 100).empty());

	// From here the server wakes for what is ready only. The lend gives the turn up.
	stage.sleep(true);
	REQUIRE(stage.rounds(1));
	const int64_t t0 = nowMs();
	s.backend.yieldTurn(1);
	const RtpIn next = rtpIn(Client::datagram(c.rtp, 1500));
	CHECK(nowMs() - t0 < 1000);
	stage.sleep(false);
	REQUIRE(next.ok);
	CHECK(next.payload == 0);
	CHECK(next.seq == (uint16_t) (last.seq + 1));
	// At its own time, not at the next check.
	CHECK(next.ts == satip::rtpClock(kT0 + 90));
	CHECK(next.ts - last.ts <= satip::rtpClock(100));
}

TEST_CASE("a session ended by a block gets no packets from anyone", "[driver][satipserver]")
{
	const bool by_rules = GENERATE(false, true);
	const bool open = GENERATE(false, true);
	INFO((by_rules ? "new rules" : "the hardware address found") << ", " << (open ? "with" : "without")
	     << " its connection");
	Neighbours table;
	satip::ServerConfig config = watched();
	if (!by_rules)
		config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Staged s(config);
	s.backend.fallback = satip::AskGranted;
	s.backend.data_every_ms = 30;
	Client c(s.port());
	// Known by its hardware address where new rules block it, else by its address at first.
	if (by_rules)
		table.is(c, 1);
	std::vector<RtpIn> got;
	playBeforeGrant(s.backend, c, got);
	takeUntilLend(c, got);
	REQUIRE(stage.passTo(kT0 + 30));
	takeRtp(c, got, 100);
	CHECK(got.back().lend);

	if (!open)
	{
		c.hangUp();
		REQUIRE(stage.rounds(2));
	}
	if (by_rules)
		s.server->SetAccess(rulesOf(satip::AccessAll, "", hwKey(1)));
	else if (open)
	{
		table.is(c, 7);
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 403);
	}
	else
	{
		Client e(s.port());
		table.is(e, 7);
		REQUIRE(Client::status(e.ask("DESCRIBE", e.base(), "Accept: application/sdp\r\n")) == 403);
	}
	REQUIRE(s.backend.waitCount("end 1", 1, 1000));
	CHECK(s.backend.last("update 1") == "update 1 play=0 pids=");
	c.drain(c.rtp);
	c.drain(c.rtcp);

	for (int64_t t = kT0 + 100; t <= kT0 + 500; t += 100)
		REQUIRE(stage.passTo(t));
	CHECK(Client::datagram(c.rtp, 100).empty());
	CHECK(Client::datagram(c.rtcp, 100).empty());
}

TEST_CASE("a lend that falls silent is followed by the server at the time its next packet was due",
	  "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	std::vector<RtpIn> got;
	takeUntilLend(c, got);
	const RtpIn last = got.back();
	REQUIRE(stage.passTo(kT0 + 80));
	CHECK(Client::datagram(c.rtp, 50).empty());

	// Gone shortly before its next packet was due: the server reports at once and sends when that is due.
	REQUIRE(stage.passTo(kT0 + 85));
	s.backend.set(1, satip::Backend::Gone);
	REQUIRE(c.serverLock(1000) == 0);
	CHECK(Client::datagram(c.rtp, 200).empty());
	REQUIRE(stage.holdRound());
	stage.release(kT0 + 90);
	// Sent in the round that came at that time: there before the next round waits.
	REQUIRE(stage.holdRound());
	const RtpIn next = rtpIn(Client::datagram(c.rtp, 0));
	stage.letGo();
	REQUIRE(next.ok);
	CHECK(next.payload == 0);
	CHECK(next.seq == (uint16_t) (last.seq + 1));
	CHECK(next.ts == satip::rtpClock(kT0 + 90));
}

TEST_CASE("an overdue lend that still runs is checked every 20 ms, not in a busy loop", "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	s.backend.log_states = true;
	Client c(s.port());
	// With nothing to send and no lend to look at, the server waits its longest.
	REQUIRE(stage.holdRound());
	CHECK(stage.waited().back().second == 100);
	stage.release(kT0);

	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	// The lend sent at the start of the clock and stays at its turn without sending more.
	s.backend.silence(1);
	std::vector<RtpIn> got;
	takeUntilLend(c, got);

	// Woken when its next packet is due, then every 20 ms while it is behind.
	REQUIRE(stage.holdRound());
	CHECK(stage.wakeAt() == kT0 + 90);
	stage.release(kT0 + 90);
	REQUIRE(stage.holdRound());
	CHECK(stage.wakeAt() == kT0 + 110);
	stage.release(kT0 + 110);
	REQUIRE(stage.holdRound());
	CHECK(stage.wakeAt() == kT0 + 130);

	// A request before that wakes a round that looks at the lend, and the time stays.
	const int looks = s.backend.count("state 1");
	c.sendText(c.text("OPTIONS", c.base(), ""));
	stage.release(kT0 + 120, { c.localPort() });
	REQUIRE(Client::status(c.response()) == 200);
	REQUIRE(stage.holdRound());
	CHECK(s.backend.count("state 1") > looks);
	CHECK(stage.wakeAt() == kT0 + 130);

	// A round 70 ms past it looks at once, and the next look is 20 ms from then.
	stage.release(kT0 + 200);
	REQUIRE(stage.holdRound());
	CHECK(stage.wakeAt() == kT0 + 220);
	stage.letGo();

	const std::vector<std::pair<int64_t, int> > waits = stage.waited();
	for (size_t i = 0; i < waits.size(); ++i)
	{
		CHECK(waits[i].second >= 0);
		CHECK(waits[i].second <= 100);
		if (i > 0)
			CHECK_FALSE((waits[i - 1].second == 0 && waits[i].second == 0));
	}
	// The server sent nothing meanwhile: the turn stayed with the lend.
	CHECK(Client::datagram(c.rtp, 50).empty());
}

TEST_CASE("the server goes on after a lend that is gone and after a lend that gave the turn up, each on its own",
	  "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	Client c(s.port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	std::vector<RtpIn> got;
	takeUntilLend(c, got);
	const RtpIn last = got.back();
	CHECK(last.ts == satip::rtpClock(kT0));

	SECTION("gone, seen when its next packet is due")
	{
		REQUIRE(stage.holdRound());
		// What the server reported before the lend had the turn is not what is looked at.
		c.drain(c.rtcp);
		s.backend.set(1, satip::Backend::Gone);
		stage.release(kT0 + 90);
		// The server sends in that round, and reports at once.
		REQUIRE(stage.holdRound());
		const RtpIn next = rtpIn(Client::datagram(c.rtp, 0));
		const std::string report = c.serverReport(0);
		stage.letGo();
		REQUIRE(next.ok);
		CHECK(next.payload == 0);
		CHECK(next.seq == (uint16_t) (last.seq + 1));
		CHECK(next.ts == satip::rtpClock(kT0 + 90));
		CHECK(Client::lockOf(report) == 0);
		CHECK(reportTime(report) == satip::rtpClock(kT0 + 90));
	}
	SECTION("the turn given up for a new filter")
	{
		c.drain(c.rtcp);
		REQUIRE(stage.passTo(kT0 + 30));
		REQUIRE(c.play("?addpids=100") == 200);
		REQUIRE(s.backend.waitLast("update 1", "update 1 play=1 pids=0,17,100", 1000) ==
			"update 1 play=1 pids=0,17,100");
		// The report keeps the beat of the lend's, which reported as it took the turn.
		REQUIRE(stage.passTo(kT0 + 39));
		CHECK(Client::datagram(c.rtcp, 100).empty());
		REQUIRE(stage.passTo(kT0 + 40));
		const std::string report = Client::datagram(c.rtcp, 1000);
		CHECK_FALSE(Client::lendReport(report));
		CHECK(Client::lockOf(report) == 0);
		CHECK(reportTime(report) == satip::rtpClock(kT0 + 40));
		// The empty packet comes 90 ms after the lend's last.
		REQUIRE(stage.passTo(kT0 + 89));
		CHECK(Client::datagram(c.rtp, 100).empty());
		REQUIRE(stage.passTo(kT0 + 90));
		const RtpIn next = rtpIn(Client::datagram(c.rtp, 1000));
		REQUIRE(next.ok);
		CHECK(next.payload == 0);
		CHECK(next.seq == (uint16_t) (last.seq + 1));
		CHECK(next.ts == satip::rtpClock(kT0 + 90));
	}
}

TEST_CASE("the server's first RTCP after a lend counts its packets and the empty ones without octets",
	  "[driver][satipserver]")
{
	Staged s;
	s.backend.fallback = satip::AskGranted;
	s.backend.count_next.packets = 3;
	Client c(s.port());
	std::vector<RtpIn> got;
	playBeforeGrant(s.backend, c, got);
	takeUntilLend(c, got);
	// The lend sends two empty packets of its own, and reports.
	REQUIRE(stage.passTo(kT0 + 90));
	REQUIRE(stage.passTo(kT0 + 180));
	REQUIRE(stage.passTo(kT0 + 200));
	// The server's reports from before the grant are not what is looked at.
	c.drain(c.rtcp);

	s.backend.set(1, satip::Backend::Gone);
	// Its first report, at once: no empty packet is due with it.
	const std::string report = c.serverReport(1000);
	REQUIRE(report.size() >= 28);
	CHECK(Client::lockOf(report) == 0);
	takeRtp(c, got, 100);
	CHECK(oneSequence(got));
	size_t data = 0, empty = 0;
	for (size_t i = 0; i < got.size(); ++i)
		++(got[i].lend ? data : empty);
	CHECK(data == 3);
	CHECK(empty >= 3);
	CHECK(reportPackets(report) == data + empty);
	CHECK(reportOctets(report) == data * kLendData);
}

namespace
{

const char kListRequest[] = "GET /channellist.m3u HTTP/1.1\r\nHost: example.invalid\r\nUser-Agent: TestPlayer/2.1\r\n\r\n";
const char kListType[] = "audio/x-mpegurl; charset=ISO-8859-1";
const char kForbidden[] = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";

/* What comes on fd, read in blocks, until the peer closes or ms are over.
   ended: the peer closed. */
std::string readToEnd(int fd, int ms, bool &ended)
{
	std::string got;
	ended = false;
	const int64_t until = nowMs() + ms;
	for (;;)
	{
		struct pollfd p;
		p.fd = fd;
		p.events = POLLIN;
		const int64_t left = until - nowMs();
		if (left <= 0 || poll(&p, 1, (int) left) <= 0)
			break;
		char block[65536];
		const ssize_t n = recv(fd, block, sizeof(block), 0);
		if (n <= 0)
		{
			ended = n == 0;
			break;
		}
		got.append(block, (size_t) n);
	}
	return got;
}

/* A connection to the server at the loopback address to. */
struct Plain
{
	int fd;

	Plain(const char *to, int port) : fd(socket(AF_INET, SOCK_STREAM, 0))
	{
		REQUIRE(fd >= 0);
		struct sockaddr_in a = Client::loopback(port);
		a.sin_addr.s_addr = inet_addr(to);
		REQUIRE(connect(fd, (struct sockaddr *) &a, sizeof(a)) == 0);
	}

	~Plain()
	{
		close(fd);
	}
};

/* The whole answer to request, sent to the server at to, which closes the
   connection behind it. */
std::string getAt(const char *to, int port, const std::string &request = kListRequest)
{
	Plain p(to, port);
	REQUIRE(send(p.fd, request.data(), request.size(), MSG_NOSIGNAL) == (ssize_t) request.size());
	bool ended = false;
	const std::string a = readToEnd(p.fd, 5000, ended);
	REQUIRE(ended);
	return a;
}

/* The same for the channel list over c, whose device the neighbour table
   may know. */
std::string listOver(Client &c, const std::string &request = kListRequest)
{
	c.sendText(request);
	bool ended = false;
	const std::string a = readToEnd(c.tcp, 5000, ended);
	REQUIRE(ended);
	return a;
}

int httpStatus(const std::string &a)
{
	return a.compare(0, 9, "HTTP/1.1 ") == 0 ? atoi(a.c_str() + 9) : -1;
}

std::string numberText(long n)
{
	std::ostringstream t;
	t << n;
	return t.str();
}

std::string baseAt(const char *address, int port)
{
	return std::string("rtsp://") + address + ":" + numberText(port) + "/";
}

std::vector<satipmatch::ListEntry> twoChannels()
{
	std::vector<satipmatch::ListEntry> l(2);
	l[0].name = "Das Erste HD";
	l[0].query = "src=1&freq=11494&pol=h&msys=dvbs2&sr=22000&pids=0,100,101,102";
	l[1].name = "Radio K\xf6ln, Kultur";
	l[1].query = "src=1&freq=12265.5&pol=h&msys=dvbs&sr=27500&pids=0,200,201";
	return l;
}

std::vector<satipmatch::ListEntry> oneChannel()
{
	std::vector<satipmatch::ListEntry> l(1);
	l[0].name = "ZDF HD";
	l[0].query = "src=2&freq=11362&pol=h&msys=dvbs2&sr=22000&pids=0,6100,6110,6120";
	return l;
}

// The number in the root element of a description.
std::string configIdIn(const std::string &xml)
{
	const std::string open = "configId=\"";
	const size_t from = xml.find(open);
	if (from == std::string::npos)
		return "?";
	const size_t to = xml.find('"', from + open.size());
	return xml.substr(from + open.size(), to - from - open.size());
}

int64_t fixedClock()
{
	return 4242000;
}

/* A send that takes at most 1000 bytes and refuses every third call as a
   full socket would. */
std::atomic<int> chunk_calls(0);
std::atomic<int> chunk_sends(0);
std::atomic<int> chunk_refusals(0);
std::atomic<long> chunk_bytes_after_refusal(0);

ssize_t chunkSend(int fd, const void *buf, size_t len, int flags)
{
	if (++chunk_calls % 3 == 0)
	{
		++chunk_refusals;
		errno = EAGAIN;
		return -1;
	}
	const ssize_t r = send(fd, buf, len < 1000 ? len : 1000, flags);
	if (r > 0)
	{
		++chunk_sends;
		if (chunk_refusals > 0)
			chunk_bytes_after_refusal += r;
	}
	return r;
}

} // namespace

TEST_CASE("the channel list is served with the address the client reached", "[driver][satipserver]")
{
	Running r;
	r.backend.setList(twoChannels());
	const char *const to[] = { "127.0.0.1", "127.0.0.2" };
	for (int i = 0; i < 2; ++i)
	{
		const std::string a = getAt(to[i], r.server.Port());
		const std::string base = baseAt(to[i], r.server.Port());
		REQUIRE(a.compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
		CHECK(Client::header(a, "Content-Type") == kListType);
		CHECK(Client::header(a, "Connection") == "close");
		CHECK(a.find("X-SATIP-RTSP-Port") == std::string::npos);
		const std::string body = Client::body(a);
		CHECK((size_t) atoi(Client::header(a, "Content-Length").c_str()) == body.size());
		CHECK(body == satip::m3u(twoChannels(), base));
		CHECK(body.find("\n" + base + "?src=1&freq=11494&pol=h&msys=dvbs2&sr=22000&pids=0,100,101,102\n") !=
		      std::string::npos);
		CHECK(body.find("#EXTINF:0,2. Radio K\xf6ln, Kultur\n") != std::string::npos);
		// The Host header names no address of the server and counts for nothing.
		CHECK(body.find("example.invalid") == std::string::npos);
	}
}

TEST_CASE("a channel list with a query is not found", "[driver][satipserver]")
{
	Running r;
	r.backend.setList(twoChannels());
	const char *const paths[] = { "/channellist.m3u?x=1", "/channellist.m3u/", "/channellist.M3U", "/channellist" };
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
	{
		const std::string rq = std::string("GET ") + paths[i] + " HTTP/1.1\r\nHost: example.invalid\r\n\r\n";
		CHECK(getAt("127.0.0.1", r.server.Port(), rq) == satip::httpAnswer(404, "", "", 0));
	}
	// What is no channel list notes nothing.
	CHECK(taken(r.server).empty());
}

TEST_CASE("a blocked device gets 403 for the channel list and is noted", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config, twoChannels());
	Client blocked(r.server.Port()), other(r.server.Port());
	table.is(blocked, 7);
	table.is(other, 8);

	const int64_t before = nowMs();
	CHECK(listOver(blocked) == kForbidden);
	const int64_t after = nowMs();
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(7));
		CHECK(seen[0].agent == "TestPlayer/2.1");
		CHECK(seen[0].refused_ms >= before);
		CHECK(seen[0].refused_ms <= after);
	}

	const std::string a = listOver(other);
	REQUIRE(httpStatus(a) == 200);
	CHECK(Client::body(a) == satip::m3u(twoChannels(), baseAt("127.0.0.1", r.server.Port())));
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(8));
	CHECK(seen[0].agent == "TestPlayer/2.1");
	CHECK(seen[0].refused_ms == -1);
}

TEST_CASE("a device found blocked by its hardware address when it asks for the list loses its sessions",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config, twoChannels());
	r.backend.fallback = satip::AskGranted;
	// Known by its address while the table knows nothing of it.
	Client a(r.server.Port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(a.play() == 200);
	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	REQUIRE(taken(r.server).size() == 1);

	// The table learns the device at that address, which is blocked; a request for the list meets it first.
	Client e(r.server.Port());
	table.is(e, 7);
	CHECK(listOver(e) == kForbidden);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(7));
	CHECK(seen[0].refused_ms >= 0);
	// The connection the session was steered through ends as well.
	REQUIRE(a.closed());
}

TEST_CASE("with only allowed devices a new device gets 403 and a note that leads to the question",
	  "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed, hwKey(8));
	config.clock = fixedClock;
	Running r(config, twoChannels());
	Client fresh(r.server.Port()), allowed(r.server.Port());
	table.is(fresh, 7);
	table.is(allowed, 8);

	CHECK(listOver(fresh) == kForbidden);
	{
		const std::vector<satip::SeenEvent> seen = taken(r.server);
		REQUIRE(seen.size() == 1);
		CHECK(satip::peerKey(seen[0].peer) == hwKey(7));
		CHECK(seen[0].agent == "TestPlayer/2.1");
		// The time of the refusal, which the question goes by.
		CHECK(seen[0].refused_ms == fixedClock());
	}

	REQUIRE(httpStatus(listOver(allowed)) == 200);
	const std::vector<satip::SeenEvent> seen = taken(r.server);
	REQUIRE(seen.size() == 1);
	CHECK(satip::peerKey(seen[0].peer) == hwKey(8));
	CHECK(seen[0].refused_ms == -1);
}

TEST_CASE("the description and the icons stay open to a blocked device and note nothing", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessListed, "", hwKey(7));
	config.device = testDevice();
	satip::Icon png;
	png.path = "/icons/sm.png";
	png.type = "image/png";
	png.data = std::string("\x89PNG\r\n\x1a\n", 8);
	config.icons.push_back(png);
	Running r(config, twoChannels());
	const char *const paths[] = { "/desc.xml", "/icons/sm.png" };
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
	{
		Client c(r.server.Port());
		table.is(c, 7);
		const std::string rq = std::string("GET ") + paths[i] +
				       " HTTP/1.1\r\nHost: example.invalid\r\nUser-Agent: TestPlayer/2.1\r\n\r\n";
		const std::string a = listOver(c, rq);
		CHECK(httpStatus(a) == 200);
	}
	CHECK(taken(r.server).empty());
	CHECK(table.asked().empty());
}

TEST_CASE("an empty channel list is a header alone", "[driver][satipserver]")
{
	Running r;
	const std::string a = getAt("127.0.0.1", r.server.Port());
	REQUIRE(httpStatus(a) == 200);
	CHECK(Client::header(a, "Content-Type") == kListType);
	CHECK(Client::header(a, "Content-Length") == "8");
	CHECK(Client::body(a) == "#EXTM3U\n");
}

TEST_CASE("the list is there with the first request", "[driver][satipserver]")
{
	Running r(quick(), twoChannels());
	const std::string a = getAt("127.0.0.1", r.server.Port());
	REQUIRE(httpStatus(a) == 200);
	CHECK(Client::body(a) == satip::m3u(twoChannels(), baseAt("127.0.0.1", r.server.Port())));
}

TEST_CASE("a new list replaces the old one as a whole", "[driver][satipserver]")
{
	Running r(quick(), twoChannels());
	const std::string base = baseAt("127.0.0.1", r.server.Port());
	CHECK(Client::body(getAt("127.0.0.1", r.server.Port())) == satip::m3u(twoChannels(), base));
	r.backend.setList(oneChannel());
	const std::string body = Client::body(getAt("127.0.0.1", r.server.Port()));
	CHECK(body == satip::m3u(oneChannel(), base));
	CHECK(body.find("Das Erste") == std::string::npos);
}

TEST_CASE("description and announcement carry the same config id, and a new list keeps it", "[driver][satipserver]")
{
	Announced a;
	a.backend.setList(twoChannels());
	a.start();
	const std::vector<std::string> notes = a.rx.all(1400);
	REQUIRE(notes.size() == 6);
	const std::string id = numberText(satip::configIdOf(a.config.device));
	for (size_t i = 0; i < notes.size(); ++i)
		CHECK(Client::header(notes[i], "CONFIGID.UPNP.ORG") == id);
	for (int round = 0; round < 2; ++round)
	{
		const std::vector<std::string> got = a.search(kDeviceType);
		REQUIRE(got.size() == 1);
		CHECK(Client::header(got[0], "CONFIGID.UPNP.ORG") == id);
		const std::string xml = Client::body(httpGet(a.server->Port(), "/desc.xml"));
		CHECK(configIdIn(xml) == id);
		CHECK(xml.find(">/channellist.m3u</satip:X_SATIPM3U>") != std::string::npos);
		// The list is the new one, and nothing is announced for it.
		a.backend.setList(oneChannel());
		CHECK(Client::body(getAt("127.0.0.1", a.server->Port())) ==
		      satip::m3u(oneChannel(), baseAt("127.0.0.1", a.server->Port())));
		CHECK(a.rx.silent(400));
	}
}

TEST_CASE("a long channel list goes out whole across many sends", "[driver][satipserver]")
{
	chunk_calls = 0;
	chunk_sends = 0;
	chunk_refusals = 0;
	chunk_bytes_after_refusal = 0;
	std::vector<satipmatch::ListEntry> many(5000);
	for (size_t i = 0; i < many.size(); ++i)
	{
		std::ostringstream name, query;
		name << "Sender " << i + 1;
		query << "src=1&freq=" << 10700 + i % 2000 << "&pol=h&msys=dvbs2&sr=27500&pids=0," << 100 + i % 8000 << ","
		      << 101 + i % 8000;
		many[i].name = name.str();
		many[i].query = query.str();
	}
	satip::ServerConfig config = quick();
	config.clock = fixedClock;
	config.send = chunkSend;
	Running r(config, many);

	const std::string a = getAt("127.0.0.1", r.server.Port());
	REQUIRE(a.compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
	const std::string body = Client::body(a);
	const std::string want = satip::m3u(many, baseAt("127.0.0.1", r.server.Port()));
	REQUIRE(want.size() > 300000);
	CHECK((size_t) atoi(Client::header(a, "Content-Length").c_str()) == want.size());
	CHECK(body.size() == want.size());
	CHECK(body == want);
	CHECK(chunk_sends > 300);
	CHECK(chunk_refusals > 100);
	CHECK(chunk_bytes_after_refusal > 0);
}
