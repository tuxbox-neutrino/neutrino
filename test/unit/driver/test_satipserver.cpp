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
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <driver/satip/satipdesc.h>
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
	bool stall;                     // a look at a lend waits until this is taken away
	int stalled;                    // looks that have waited
	int passing;                    // looks that may go on while the stall stays
	uint32_t mute_serial;           // the lend whose mute lets the held ask go; 0: none
	bool mute_done;
	std::string mute_saw;           // the ask that began behind that mute

	FakeBackend()
		: fallback(satip::AskBusy), hold(false), entered(0), serials(0), probe(false), fe(1), shift_khz(0),
		  stall(false), stalled(0), passing(0), mute_serial(0), mute_done(false)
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
		std::unique_lock<std::mutex> g(m);
		std::ostringstream line;
		line << "update " << l.serial << " play=" << play << " pids=";
		for (std::set<uint16_t>::const_iterator it = pids.begin(); it != pids.end(); ++it)
			line << (it == pids.begin() ? "" : ",") << *it;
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
		return states.count(l.serial) && states[l.serial] != Gone;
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

/* A datagram socket on the loopback address. Its steps tell whether they
   went through and assert nothing. */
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

	bool open()
	{
		fd = socket(AF_INET, SOCK_DGRAM, 0);
		struct sockaddr_in a = Client::loopback(0);
		socklen_t len = sizeof(a);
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

/* The UDP sockets of this network namespace that are bound to port: the
   inode of each, and the receive memory the datagrams that wait in it
   take, 0 where none waits. */
std::map<unsigned long, long> udpSockets(int port)
{
	std::map<unsigned long, long> out;
	FILE *f = fopen("/proc/net/udp", "r");
	if (!f)
		return out;
	char line[512];
	while (fgets(line, sizeof(line), f))
	{
		// sl: local remote st tx_queue:rx_queue tr:when retrnsmt uid timeout inode ...; the first line names the columns.
		unsigned local = 0, rx = 0;
		unsigned long inode = 0;
		if (sscanf(line, " %*d: %*8x:%4x %*8x:%*4x %*2x %*8x:%8x %*2x:%*8x %*8x %*u %*d %lu", &local, &rx,
			   &inode) == 3 &&
		    (int) local == port)
			out[inode] = (long) rx;
	}
	fclose(f);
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
	int ssdp_port;
	// The socket the server takes its searches from, 0 where it is not known.
	unsigned long ssdp_inode;
	satip::ServerConfig config;
	FakeBackend backend;
	std::unique_ptr<CSatipServer> server;

	Announced() : ssdp_port(0), ssdp_inode(0)
	{
		{
			// A port that is free once this socket is closed.
			Udp probe;
			ssdp_port = probe.port;
		}
		config = announcedConfig(ssdp_port, rx.port);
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
		const std::map<unsigned long, long> before = udpSockets(config.ssdp_port);
		server.reset(new CSatipServer(backend, config));
		REQUIRE(server->Start(0));
		// The server's socket is the one that is new at the port of the searches.
		const std::map<unsigned long, long> after = udpSockets(config.ssdp_port);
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

	/* The receive memory of the datagrams that wait in the server's
	   socket, 0 for none, -1 where the socket is not known or is gone. */
	long searchBytes() const
	{
		const std::map<unsigned long, long> at = udpSockets(config.ssdp_port);
		const std::map<unsigned long, long>::const_iterator it = at.find(ssdp_inode);
		return ssdp_inode == 0 || it == at.end() ? -1 : it->second;
	}

	/* Nothing waits in the server's socket. */
	bool noSearchWaits() const
	{
		return searchBytes() == 0;
	}

	/* Puts a search from me into the socket of a server whose thread is
	   held: the socket was empty, and the search waits there afterwards. */
	void searchHeld(Udp &me)
	{
		REQUIRE(noSearchWaits());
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
	// Nothing behind it is answered, and the session of the connection is over.
	REQUIRE(c.closed());
	REQUIRE(r.backend.waitCount("end 1", 1, 1000));

	Client d(r.server.Port());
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
	REQUIRE(a.noSearchWaits());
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
		REQUIRE(a.noSearchWaits());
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
		const int held = socket(AF_INET, SOCK_DGRAM, 0);
		struct sockaddr_in any = Client::loopback(a.ssdp_port);
		any.sin_addr.s_addr = htonl(INADDR_ANY);
		REQUIRE(bind(held, (struct sockaddr *) &any, sizeof(any)) == 0);
		a.start();
		Client c(a.server->Port());
		REQUIRE(Client::status(c.ask("OPTIONS", c.base())) == 200);
		REQUIRE(a.rx.silent(1300));
		REQUIRE(httpGet(a.server->Port(), "/desc.xml").compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
		close(held);
	}
}

TEST_CASE("a SAT>IP server shares the port of the searches with a program that shares it", "[driver][satipserver]")
{
	Announced a;
	const int other = socket(AF_INET, SOCK_DGRAM, 0);
	const int on = 1;
	REQUIRE(setsockopt(other, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
	struct sockaddr_in any = Client::loopback(a.ssdp_port);
	any.sin_addr.s_addr = htonl(INADDR_ANY);
	REQUIRE(bind(other, (struct sockaddr *) &any, sizeof(any)) == 0);

	a.start();
	REQUIRE(a.rx.all(300).size() == 3);
	// A search to the group reaches every program on the port.
	Udp me;
	me.toGroup(a.ssdp_port, searchFor(kDeviceType));
	requireAnswer(me.get(1000), a.identity(), satip::SsdpType, a.location());
	close(other);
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

	/* When the lend of device 1 is muted, the held ask goes on and the
	   backend waits for the ask the lend thread takes next. A server that
	   ended the connections one after the other had the second ask of
	   device 1 still in its queue then. */
	r.backend.onMute(1);
	r.server.SetAccess(rulesOf(satip::AccessAll, "", hwKey(1)));
	REQUIRE(r.backend.afterMute(3000) == "ask 11600000");
	REQUIRE(a1.closed());
	REQUIRE(a2.closed());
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
	CHECK(Client::status(owner.ask("PLAY", owner.streamUri(""), owned)) == 454);
}

TEST_CASE("a blocked device at the address of an allowed one cannot steer its session", "[driver][satipserver]")
{
	Neighbours table;
	satip::ServerConfig config = watched();
	config.access = rulesOf(satip::AccessAll, "", hwKey(7));
	Running r(config);
	r.backend.fallback = satip::AskGranted;
	// Two keys on one address: the table knows the blocked device and not the allowed one.
	Client allowed(r.server.Port()), blocked(r.server.Port());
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
