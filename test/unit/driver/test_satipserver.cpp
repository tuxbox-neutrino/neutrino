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

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <driver/satip/satipserver.h>

namespace
{

int64_t nowMs()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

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
	bool probe;                     // a granted ask sends one datagram on each socket
	satip::RtpCount count_next;     // when set: what the next ask leaves the sender's count at
	int fe;                         // the frontend a granted ask is served by, counted from 1
	uint32_t shift_khz;             // how far beside the frequency asked for it is tuned

	FakeBackend()
		: fallback(satip::AskBusy), hold(false), entered(0), serials(0), probe(false), fe(1), shift_khz(0)
	{
	}

	int ask(const satipmatch::Ask &ask, const Sender &to, Lend &out)
	{
		const int rtp_fd = to.rtp_fd, rtcp_fd = to.rtcp_fd;
		std::unique_lock<std::mutex> l(m);
		if (count_next.packets)
			to.count->set(count_next);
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
			if (probe)
			{
				(void) send(rtp_fd, "R", 1, MSG_DONTWAIT);
				(void) send(rtcp_fd, "C", 1, MSG_DONTWAIT);
			}
		}
		close(rtp_fd);
		close(rtcp_fd);
		std::ostringstream done;
		done << "asked " << verdict;
		log.push_back(done.str());
		changed.notify_all();
		return verdict;
	}

	bool update(const Lend &l, const std::set<uint16_t> &pids, bool play)
	{
		std::lock_guard<std::mutex> g(m);
		std::ostringstream line;
		line << "update " << l.serial << " play=" << play << " pids=";
		for (std::set<uint16_t>::const_iterator it = pids.begin(); it != pids.end(); ++it)
			line << (it == pids.begin() ? "" : ",") << *it;
		log.push_back(line.str());
		changed.notify_all();
		return states.count(l.serial) && states[l.serial] != Gone;
	}

	State state(const Lend &l)
	{
		std::lock_guard<std::mutex> g(m);
		return states.count(l.serial) ? states[l.serial] : Gone;
	}

	void end(const Lend &l)
	{
		std::lock_guard<std::mutex> g(m);
		std::ostringstream line;
		line << "end " << l.serial;
		log.push_back(line.str());
		states.erase(l.serial);
		changed.notify_all();
	}

	void set(uint32_t serial, State s)
	{
		std::lock_guard<std::mutex> g(m);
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

	/* rcvbuf: the receive buffer of the connection in bytes, set before it
	   is made; 0: as the system sets it. */
	explicit Client(int server_port, int rcvbuf = 0)
		: tcp(-1), rtp(-1), rtcp(-1), rtp_port(0), port(server_port), cseq(0), stream(-1)
	{
		tcp = socket(AF_INET, SOCK_STREAM, 0);
		if (rcvbuf > 0)
			REQUIRE(setsockopt(tcp, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) == 0);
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

	int setup(const std::string &query)
	{
		const std::string r = ask("SETUP", base() + query, transport());
		if (status(r) == 200)
		{
			session = header(r, "Session");
			session = session.substr(0, session.find(';'));
			stream = atoi(header(r, "com.ses.streamID").c_str());
		}
		return status(r);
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

	/* The lock flag of the next RTCP packet, -1 when none came in time. */
	int lock(int ms = 1000)
	{
		const std::string d = datagram(rtcp, ms);
		const size_t at = d.find("tuner=");
		if (at == std::string::npos)
			return -1;
		// tuner=<fe>,<level>,<lock>,...
		size_t comma = d.find(',', at);
		comma = comma == std::string::npos ? comma : d.find(',', comma + 1);
		return comma == std::string::npos ? -1 : atoi(d.c_str() + comma + 1);
	}
};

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
	r.backend.probe = true;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);

	REQUIRE(r.backend.waitLast("update 1", "update 1 play=1 pids=0,17", 1000) == "update 1 play=1 pids=0,17");
	// The sockets the ask got reach the client's two ports.
	REQUIRE(Client::datagram(c.rtp, 1000) == "R");
	std::string d;
	for (int i = 0; i < 50 && d != "C"; ++i)
		d = Client::datagram(c.rtcp, 200);
	REQUIRE(d == "C");

	// From here the lend reports; the server is silent.
	usleep(100 * 1000);
	c.drain(c.rtcp);
	REQUIRE(c.lock(300) == -1);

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
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));
	c.drain(c.rtcp);

	const int64_t t0 = nowMs();
	r.backend.set(1, satip::Backend::Gone);
	// Within a second the client reads that nothing is locked.
	REQUIRE(c.lock(1000) == 0);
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
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));

	r.backend.set(1, satip::Backend::Failed);
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	REQUIRE(c.lock(1000) == 0);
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

TEST_CASE("a client that hangs up gives its tuner back at once", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));

	c.hangUp();
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
	usleep(300 * 1000);
	REQUIRE(r.backend.count("end") == 1);
	REQUIRE(r.backend.count("ask ") == 1);
}

TEST_CASE("a session that ends before its turn is not asked for", "[driver][satipserver]")
{
	Running r;
	r.backend.hold = true;
	Client a(r.server.Port()), b(r.server.Port());
	REQUIRE(a.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("ask ", 1, 1000));
	// b's ask waits behind a's, which the backend holds
	REQUIRE(b.setup(kOther) == 200);
	usleep(150 * 1000);
	REQUIRE(b.teardown() == 200);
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

TEST_CASE("a session without tune data plays nothing and is told nothing", "[driver][satipserver]")
{
	Running r;
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port());
	REQUIRE(c.setup("") == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(c.lock(400) == -1);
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
	r.backend.count_next.seq = 12;
	r.backend.count_next.packets = 12;
	r.backend.count_next.octets = 12 * 7 * 188;
	Client c(r.server.Port());
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(c.play() == 200);
	REQUIRE(r.backend.waitCount("update 1", 1, 1000));
	c.drain(c.rtcp);

	r.backend.set(1, satip::Backend::Gone);
	std::string report;
	for (int i = 0; i < 20 && report.size() < 28; ++i)
		report = Client::datagram(c.rtcp, 200);
	REQUIRE(report.size() >= 28);
	// the sender report: packets at byte 20, bytes at 24
	const unsigned char *p = (const unsigned char *) report.data();
	REQUIRE((((uint32_t) p[20] << 24) | ((uint32_t) p[21] << 16) | ((uint32_t) p[22] << 8) | p[23]) == 12);
	REQUIRE((((uint32_t) p[24] << 24) | ((uint32_t) p[25] << 16) | ((uint32_t) p[26] << 8) | p[27]) == 12 * 7 * 188);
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
	REQUIRE(Client::status(c.ask("PLAY", c.streamUri(""), "Session: " + c.session + "\r\n")) == 454);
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

TEST_CASE("a client with a session that takes no answer loses its connection and its tuner",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sndbuf = 1;
	config.idle_conn_s = 1;
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client slow(r.server.Port(), 1);
	REQUIRE(slow.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("asked ", 1, 1000));
	int sent = 0;
	slow.sendText(optionsBatch(sent));

	// The others are served meanwhile.
	Client other(r.server.Port());
	REQUIRE(Client::status(other.ask("OPTIONS", other.base())) == 200);

	// Past the time a connection may take nothing: its session ends with it.
	REQUIRE(r.backend.waitCount("end 1", 1, 2500));
	int answers = 0;
	while (Client::status(slow.response(500)) == 200)
		++answers;
	REQUIRE(answers > 0);
	REQUIRE(answers < sent);
	char byte;
	REQUIRE(recv(slow.tcp, &byte, 1, MSG_DONTWAIT) == 0);
}

TEST_CASE("a client that hangs up while answers wait for it gives its tuner back at once",
	  "[driver][satipserver]")
{
	satip::ServerConfig config = quick();
	config.sndbuf = 1;
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	Client c(r.server.Port(), 1);
	REQUIRE(c.setup(kTune) == 200);
	REQUIRE(r.backend.waitCount("asked ", 1, 1000));
	int sent = 0;
	c.sendText(optionsBatch(sent));
	usleep(300 * 1000);
	REQUIRE(r.backend.count("end") == 0);

	c.hangUp();
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));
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
			 satip::sesLine(asked, false, pids) + "\r\na=sendonly\r\n") != std::string::npos);
	// Its RTCP says the same of it.
	c.drain(c.rtcp);
	REQUIRE(Client::datagram(c.rtcp, 1000).find(satip::sesLine(asked, false, pids)) != std::string::npos);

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
	REQUIRE(sdp.find("a=fmtp:33 " + satip::sesLine(got, true, pids) + "\r\n") != std::string::npos);
	REQUIRE(sdp.find("tuner=2,0,1,0,11955,h,dvbs,") != std::string::npos);

	// The answers after one with a body are read from where it ends.
	REQUIRE(Client::status(d.ask("OPTIONS", d.base())) == 200);
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base() + "stream=7")) == 404);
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
	// Nothing behind it is answered, and the session of the connection is over.
	REQUIRE(c.closed());
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));

	Client d(r.server.Port());
	REQUIRE(Client::status(d.ask("DESCRIBE", d.base() + "desc.xml")) == 404);
	REQUIRE(Client::status(d.ask("OPTIONS", d.base())) == 200);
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
	const char *in[] = { "127.0.0.1", "10.1.2.3", "172.16.0.9", "172.31.255.1", "192.168.255.254" };
	for (size_t i = 0; i < sizeof(in) / sizeof(in[0]); ++i)
	{
		REQUIRE(inet_pton(AF_INET, in[i], &a) == 1);
		CHECK(satip::lanPeer(a));
	}
	const char *out[] = { "8.8.8.8", "172.32.0.1", "192.169.1.1", "100.64.0.1", "0.0.0.0", "224.0.0.1" };
	for (size_t i = 0; i < sizeof(out) / sizeof(out[0]); ++i)
	{
		REQUIRE(inet_pton(AF_INET, out[i], &a) == 1);
		CHECK_FALSE(satip::lanPeer(a));
	}
}
