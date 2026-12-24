/*
 * satipserver.cpp - the SAT>IP server: RTSP connections and their sessions
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server)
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>

#include <algorithm>

#include <driver/acceptcloexec.h>
#include <driver/satip/satipdesc.h>
#include <driver/satip/satiplist.h>
#include <driver/satip/satipquery.h>
#include <driver/satip/satiprtp.h>
#include <driver/satip/satiprtsp.h>
#include <driver/satip/satipserver.h>
#include <system/set_threadname.h>

namespace
{

const int kPollMs = 100;
/* Connections taken in one round; the rest wait in the listen queue. */
const int kAcceptsARound = 8;
/* The room to send into that is asked for the two sockets of a session. A
   lend sends on what its demux has taken in without waiting, and a datagram
   that finds no room is lost: this is more than the demux's buffer. */
const int kSendBuffer = 1024 * 1024;
/* Datagrams taken from the SSDP socket in one round. What waits beyond
   them stays in the buffer of the socket, and is lost where that is full. */
const int kSsdpARound = 32;
/* How often the addresses of the box are read again, and how soon after a
   message could not be sent. */
const int kIfacesEveryMs = 30000;
const int kIfacesAfterErrorMs = 1000;
/* The pause between two rounds of a running announcement, in seconds:
   chosen anew for each, and less than half of what a client keeps a message
   for. */
const unsigned kPauseFromS = 450;
const unsigned kPauseBelowS = 900;
/* The time to live of a round on its way to the group. */
const int kSsdpTtl = 2;

/* The system's limit for SO_SNDBUF can lie below what a lend sends in one
   run. A program that may pass the limit gets what is asked for; any other
   gets what the limit leaves, or the system's default where that fails, and
   may then lose datagrams of a run. */
void roomToSend(int fd)
{
#ifdef SO_SNDBUFFORCE
	if (setsockopt(fd, SOL_SOCKET, SO_SNDBUFFORCE, &kSendBuffer, sizeof(kSendBuffer)) == 0)
		return;
#endif
	(void) setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &kSendBuffer, sizeof(kSendBuffer));
}

/* How soon a lend that has the turn and is behind with its next packet is
   looked at again while it still runs. */
const int64_t kLendCheckMs = 20;

/* The two sockets of a session as the server thread sends on them: without
   waiting; a datagram that finds no room is lost. */
class SessionOut : public satip::Datagrams
{
	public:
		SessionOut(int rtp_socket, int rtcp_socket) : rtp_fd(rtp_socket), rtcp_fd(rtcp_socket) {}

		Sent rtp(const unsigned char *p, size_t n)
		{
			return satip::sendPacket(rtp_fd, p, n);
		}

		Sent rtcp(const unsigned char *p, size_t n)
		{
			return satip::sendPacket(rtcp_fd, p, n);
		}

	private:
		int rtp_fd;
		int rtcp_fd;
};

/* What the reports of a session without tune data name: the first source on
   the first frontend, no transponder. */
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

bool randomBytes(void *p, size_t n)
{
	const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	unsigned char *b = static_cast<unsigned char *>(p);
	while (n > 0)
	{
		const ssize_t r = read(fd, b, n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		b += r;
		n -= (size_t) r;
	}
	close(fd);
	return n == 0;
}

void closeFd(int &fd)
{
	if (fd >= 0)
		close(fd);
	fd = -1;
}

const char *verdictText(int verdict)
{
	switch (verdict)
	{
	case satip::AskGranted:
		return "granted";
	case satip::AskBusy:
		return "no tuner is free";
	case satip::AskNotFound:
		return "nothing to lend for the request";
	case satip::AskFailed:
		return "the tuner did not lock or the lend did not start";
	default:
		return "no answer in time";
	}
}

}

namespace satip
{

ServerConfig defaultConfig(unsigned max_sessions)
{
	ServerConfig c;
	c.sessions.max_sessions = max_sessions;
	c.sessions.timeout_s = 60;
	c.sessions.retry_ms = 5000;
	c.sessions.max_pids = kMaxPids;
	c.idle_conn_s = 10;
	c.rtcp_ms = (unsigned) kRtcpEveryMs;
	c.max_conns = 16;
	c.max_conns_per_peer = 4;
	c.sndbuf = 0;
	c.announce = false;
	c.ssdp_port = 0;
	memset(&c.ssdp_to, 0, sizeof(c.ssdp_to));
	c.ssdp_to.sin_family = AF_INET;
	c.ssdp_to.sin_port = htons((uint16_t) kSsdpPort);
	c.ssdp_to.sin_addr.s_addr = inet_addr(kSsdpGroup);
	c.loopback = false;
	c.device.tuners = max_sessions;
	c.access.mode = AccessAll;
	c.watcher = NULL;
	c.hw_of = neighbourHw;
	c.clock = NULL;
	c.send = NULL;
	c.poll = NULL;
	return c;
}

}

CSatipServer::CSatipServer(satip::Backend &b, const satip::ServerConfig &c)
	: backend(b), config(c), port(0), started_s(0), started(false), listen_fd(-1), stopping(false),
	  sessions(c.sessions),
	  next_conn(1), last_mark(0), ssdp_fd(-1), ifaces_due_ms(0), announcing(false), pause_seed(0),
	  lend_stop(false)
{
	if (!config.clock)
		config.clock = satip::monoMs;
	if (!config.send)
		config.send = ::send;
	if (!config.poll)
		config.poll = ::poll;
	wake_fd[0] = wake_fd[1] = -1;
	pthread_mutex_init(&lock, NULL);
	pthread_cond_init(&work, NULL);
	// A beat of none would make every report due at once.
	if (config.rtcp_ms == 0)
		config.rtcp_ms = (unsigned) satip::kRtcpEveryMs;
}

CSatipServer::~CSatipServer()
{
	Stop();
	pthread_cond_destroy(&work);
	pthread_mutex_destroy(&lock);
}

bool CSatipServer::Start(int want_port)
{
	if (started)
		return false;

	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	const int on = 1;
	bool lend_runs = false;

	listen_fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (listen_fd < 0)
		goto failed;
	setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t) want_port);
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(listen_fd, (struct sockaddr *) &addr, sizeof(addr)) < 0 || listen(listen_fd, 8) < 0 ||
	    getsockname(listen_fd, (struct sockaddr *) &addr, &len) < 0)
	{
		printf("[satip] port %d: %s\n", want_port, strerror(errno));
		goto failed;
	}
	if (pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) < 0)
		goto failed;

	// The server thread reads these: they are set before it starts.
	port = ntohs(addr.sin_port);
	started_s = time(NULL);
	stopping = false;
	lend_stop = false;

	access = config.access;
	pthread_mutex_lock(&lock);
	seen.clear();
	pthread_mutex_unlock(&lock);

	identity = config.identity;
	identity.config_id = satip::configIdOf(config.device);
	device = config.device;
	announcer = satip::Announcer();
	announcing = false;
	heard = identity;
	heard_device = device;
	ifaces.clear();
	unjoined.clear();
	if (!randomBytes(&pause_seed, sizeof(pause_seed)))
		pause_seed = (unsigned) started_s;
	/* The socket is bound and in the group before this returns: a search
	   sent right after it waits in the buffer of the socket. */
	openSsdp();
	if (ssdp_fd >= 0)
	{
		const int64_t now = config.clock();
		readIfaces(now);
		announcing = config.announce;
		announcer.set(announcing, now);
	}
	{
		/* The threads inherit the mask: the program's handler for these
		   signals never runs on one of them. */
		sigset_t block, old;
		sigemptyset(&block);
		sigaddset(&block, SIGTERM);
		sigaddset(&block, SIGINT);
		sigaddset(&block, SIGHUP);
		pthread_sigmask(SIG_BLOCK, &block, &old);
		lend_runs = pthread_create(&lend_thread, NULL, lendEntry, this) == 0;
		const bool server_runs = lend_runs && pthread_create(&server_thread, NULL, serverEntry, this) == 0;
		pthread_sigmask(SIG_SETMASK, &old, NULL);
		if (!server_runs)
			goto failed;
	}
	started = true;
	printf("[satip] serving on port %d, %u sessions\n", port, config.sessions.max_sessions);
	return true;

failed:
	if (lend_runs)
	{
		pthread_mutex_lock(&lock);
		lend_stop = true;
		pthread_cond_signal(&work);
		pthread_mutex_unlock(&lock);
		pthread_join(lend_thread, NULL);
	}
	closeFd(listen_fd);
	closeFd(wake_fd[0]);
	closeFd(wake_fd[1]);
	closeFd(ssdp_fd);
	port = 0;
	return false;
}

void CSatipServer::Stop()
{
	if (!started)
		return;
	stopping = true;
	wake();
	pthread_join(server_thread, NULL);

	pthread_mutex_lock(&lock);
	lend_stop = true;
	pthread_cond_signal(&work);
	pthread_mutex_unlock(&lock);
	pthread_join(lend_thread, NULL);

	// A tuner that came after the server thread had ended goes back here.
	for (std::list<Done>::iterator it = done.begin(); it != done.end(); ++it)
		if (it->verdict == satip::AskGranted)
			backend.end(it->lend);
	done.clear();

	closeFd(listen_fd);
	closeFd(wake_fd[0]);
	closeFd(wake_fd[1]);
	closeFd(ssdp_fd);
	changes.clear();
	port = 0;
	started = false;
	printf("[satip] stopped\n");
}

void CSatipServer::SetAnnounce(bool on, unsigned boot_id)
{
	Change c;
	c.kind = Change::Announce;
	c.on = on;
	c.boot_id = boot_id;
	change(c);
}

void CSatipServer::SetDevice(const satip::Device &d, unsigned boot_id)
{
	Change c;
	c.kind = Change::NewDevice;
	c.on = false;
	c.boot_id = boot_id;
	c.device = d;
	change(c);
}

void CSatipServer::SetAccess(const satip::AccessRules &rules)
{
	Change c;
	c.kind = Change::Access;
	c.on = false;
	c.boot_id = 0;
	c.rules = rules;
	change(c);
}

void CSatipServer::TakeSeen(std::vector<satip::SeenEvent> &out)
{
	out.clear();
	pthread_mutex_lock(&lock);
	for (size_t i = 0; i < seen.size(); ++i)
		out.push_back(seen[i].event);
	seen.clear();
	pthread_mutex_unlock(&lock);
}

void CSatipServer::change(const Change &c)
{
	if (!started)
		return;
	pthread_mutex_lock(&lock);
	changes.push_back(c);
	pthread_mutex_unlock(&lock);
	wake();
}

void CSatipServer::wake()
{
	const char c = 0;
	if (wake_fd[1] >= 0 && write(wake_fd[1], &c, 1) < 0)
	{
		// A full pipe wakes the thread as well.
	}
}

void CSatipServer::post(const Job &j)
{
	pthread_mutex_lock(&lock);
	jobs.push_back(j);
	pthread_cond_signal(&work);
	pthread_mutex_unlock(&lock);
}

void *CSatipServer::lendEntry(void *self)
{
	static_cast<CSatipServer *>(self)->lendLoop();
	return NULL;
}

/* One job after the other. Once the server stops, an ask not begun lapses;
   a tuner still to be given back is given back. */
void CSatipServer::lendLoop()
{
	set_threadname("n:satiplend");
	for (;;)
	{
		pthread_mutex_lock(&lock);
		while (jobs.empty() && !lend_stop)
			pthread_cond_wait(&work, &lock);
		if (jobs.empty())
		{
			pthread_mutex_unlock(&lock);
			return;
		}
		Job j = jobs.front();
		jobs.pop_front();
		pthread_mutex_unlock(&lock);
		const bool lapse = stopping;

		if (j.kind == Job::End)
		{
			backend.end(j.lend);
			continue;
		}
		if (lapse)
		{
			closeFd(j.to.rtp_fd);
			closeFd(j.to.rtcp_fd);
			continue;
		}
		Done d;
		d.stream = j.stream;
		d.gen = j.gen;
		d.verdict = backend.ask(j.ask, j.to, d.lend);
		pthread_mutex_lock(&lock);
		done.push_back(d);
		pthread_mutex_unlock(&lock);
		wake();
	}
}

void *CSatipServer::serverEntry(void *self)
{
	static_cast<CSatipServer *>(self)->serve();
	return NULL;
}

void CSatipServer::serve()
{
	set_threadname("n:satipserver");
	std::vector<struct pollfd> pfd;
	std::vector<int> ids;
	// The connections stand behind the listen socket, the wake pipe and the SSDP socket, where there is one.
	const size_t first_conn = ssdp_fd >= 0 ? 3 : 2;
	int64_t wait = kPollMs;
	/* Whether the wait heeds the listen socket. A connection that cannot be
	   taken, as without a free descriptor, stays in the queue and would end
	   every wait at once: the round after it waits without the socket. */
	bool listening = true;

	for (;;)
	{
		pfd.clear();
		ids.clear();
		struct pollfd p;
		p.events = POLLIN;
		p.revents = 0;
		p.fd = listening ? listen_fd : -1;
		pfd.push_back(p);
		p.fd = wake_fd[0];
		pfd.push_back(p);
		if (ssdp_fd >= 0)
		{
			p.fd = ssdp_fd;
			pfd.push_back(p);
		}
		for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		{
			const Conn &c = it->second;
			p.fd = c.fd;
			// A client that has not taken its answer yet is not read from.
			p.events = c.shut || c.out.empty() ? POLLIN : POLLOUT;
			pfd.push_back(p);
			ids.push_back(it->first);
		}
		if (config.poll(&pfd[0], pfd.size(), (int) wait) < 0 && errno != EINTR)
			break;

		int64_t now = config.clock();
		if (pfd[1].revents)
		{
			char drain[64];
			while (read(wake_fd[0], drain, sizeof(drain)) > 0)
				;
		}
		/* A stop ends the thread here, before the pass takes or sends
		   anything. It is asked for before the thread is woken: one
		   that comes after this look has its wake still to be read,
		   and is seen in the next pass. */
		if (stopping)
			break;
		/* What the caller changed and the rounds that are due come before
		   the searches: an answer names nothing a round has not said. */
		takeChanges(now);
		if (ssdp_fd >= 0)
		{
			announce(now);
			if (pfd[2].revents)
				ssdpIn(now);
		}
		for (size_t i = 0; i < ids.size(); ++i)
		{
			if (!pfd[i + first_conn].revents)
				continue;
			std::map<int, Conn>::iterator it = conns.find(ids[i]);
			if (it == conns.end())
				continue;
			Conn &c = it->second;
			if (c.shut)
			{
				drain(c);
				continue;
			}
			if (c.broken)
				continue;
			const unsigned answered = c.answers;
			if (!c.out.empty())
			{
				flush(c, now);
				if (!c.out.empty())
					continue;
			}
			readFrom(it->first, c, answered);
		}

		/* What runs out, closes, is taken and is sent, and how long to
		   wait, go by the time after the RTSP work of the round. */
		now = config.clock();
		watchClients(now);
		std::vector<satip::Step> steps;
		pthread_mutex_lock(&lock);
		sessions.tick(now, steps);
		settleAsksLocked();
		pthread_mutex_unlock(&lock);
		carryOut(steps, now);

		// A connection that is to go makes its room before new ones are taken.
		closeSome(now);
		listening = !pfd[0].revents || acceptSome(now);

		watchLends(now);
		takeAnswers(now);
		queueAsks(now);
		sendIdle(now);
		wait = satip::waitMs(now, nextDue(now), 0, kPollMs);
	}

	/* Every session ends, whether a connection is open for it or not, and
	   the lend thread gives the tuners back; then the connections close. */
	const int64_t now = config.clock();
	{
		std::vector<satip::Step> steps;
		pthread_mutex_lock(&lock);
		sessions.endAll(steps);
		settleAsksLocked();
		pthread_mutex_unlock(&lock);
		carryOut(steps, now);
	}
	std::vector<int> all;
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		all.push_back(it->first);
	for (size_t i = 0; i < all.size(); ++i)
		closeConn(all[i]);
	for (std::map<int, Media>::iterator m = media.begin(); m != media.end(); ++m)
		release(m->second);
	media.clear();

	/* The announcement ends with the server: what the network has heard of
	   it is taken back. One that ended before has had its byebye round in
	   the pass that ended it. */
	if (ssdp_fd >= 0)
	{
		announcer.set(false, now);
		if (announcer.due(now, 0) == satip::Announcer::ByebyeRound)
			sendRound(false, heard, now);
	}
}

bool CSatipServer::acceptSome(int64_t now)
{
	for (int taken = 0; taken < kAcceptsARound && !stopping; ++taken)
	{
		Conn c;
		socklen_t len = sizeof(c.peer);
		c.fd = acceptCloexec(listen_fd, (struct sockaddr *) &c.peer, &len, true);
		if (c.fd < 0)
			return errno == EAGAIN || errno == EINTR || errno == ECONNABORTED;

		struct sockaddr_in local;
		len = sizeof(local);
		bool take = c.peer.sin_family == AF_INET && satip::lanPeer(c.peer.sin_addr) &&
			    conns.size() < config.max_conns && getsockname(c.fd, (struct sockaddr *) &local, &len) == 0;
		if (take)
		{
			unsigned same = 0;
			for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
				if (it->second.peer.sin_addr.s_addr == c.peer.sin_addr.s_addr)
					++same;
			// A peer at its limit gives up its connection that has been silent longest.
			if (same >= config.max_conns_per_peer)
			{
				const int quiet = evictable(c.peer.sin_addr, now);
				take = quiet >= 0;
				if (take)
					closeConn(quiet);
			}
		}
		if (!take)
		{
			char text[INET_ADDRSTRLEN] = "";
			inet_ntop(AF_INET, &c.peer.sin_addr, text, sizeof(text));
			printf("[satip] connection from %s not taken\n", text);
			close(c.fd);
			continue;
		}
		const int on = 1;
		setsockopt(c.fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
		if (config.sndbuf > 0)
			setsockopt(c.fd, SOL_SOCKET, SO_SNDBUF, &config.sndbuf, sizeof(config.sndbuf));
		c.local = local.sin_addr;
		c.last_request_ms = now;
		c.out_ms = now;
		c.broken = false;
		c.ending = false;
		c.shut = false;
		c.shut_ms = 0;
		c.dropped = 0;
		c.drained = false;
		c.wait_mark = 0;
		c.out_mark = 0;
		c.keep_until = satip::kNoDue;
		c.who_set = false;
		c.refused = false;
		c.answers = 0;
		conns[next_conn++] = c;
	}
	return true;
}

/* The requests that are whole, one after the other, as long as the client
   has taken the answers before them and the connection is not to close.
   Each is handled with the clock as it is when its turn comes; once the
   connection's ten seconds are over, nothing of what came is handled,
   what is no request included. */
void CSatipServer::parseIn(int id, Conn &c)
{
	while (!c.broken && !c.ending && c.out.empty() && !c.in.empty())
	{
		satip::Request rq;
		size_t used = 0;
		const satip::Read got = satip::readRequest(c.in.data(), c.in.size(), rq, used);
		if (got == satip::NeedMore)
			break;
		const int64_t at = config.clock();
		// Its ten seconds are over: the connection closes, what came is not handled.
		if (c.keep_until != satip::kNoDue && at >= c.keep_until)
		{
			c.ending = true;
			break;
		}
		if (got == satip::Bad || got == satip::TooLong)
		{
			/* Where the next request begins cannot be told any more.
			   The answer is in the words of the protocol the first
			   line is in. */
			reply(id, satip::httpRequestLine(c.in.data(), c.in.size()) ? satip::httpAnswer(400, "", "", 0) :
			      satip::response(400, 0, satip::Headers()), at);
			c.ending = true;
			break;
		}
		c.in.erase(0, used);
		if (got != satip::Got)
			continue;
		handle(id, c, rq, at);
		if (rq.close)
			c.ending = true;
		// It manages a session again: nothing runs out for it.
		if (sessions.holds(id))
		{
			c.keep_until = satip::kNoDue;
			c.wait_mark = 0;
		}
	}
}

/* answered: Conn::answers as the round came to the connection. */
void CSatipServer::readFrom(int id, Conn &c, unsigned answered)
{
	// What waited behind an answer comes before what is read now.
	parseIn(id, c);

	char buf[satip::kMaxRequest];
	/* A few reads a round: one client that never stops asking does not
	   keep the others waiting. None once an answer went out in full in
	   this round, the rest of a queued one included: what the client
	   sends after it may follow a change the caller made meanwhile, which
	   takeChanges() takes over at the start of a later round. What is
	   in Conn::in already came before that answer and is handled. */
	for (int reads = 0; reads < 4 && !c.broken && !c.ending && c.out.empty() && c.answers == answered; ++reads)
	{
		const ssize_t r = recv(c.fd, buf, sizeof(buf), MSG_DONTWAIT);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		if (r <= 0)
		{
			c.broken = true;
			break;
		}
		c.in.append(buf, (size_t) r);
		parseIn(id, c);
	}
}

void CSatipServer::handle(int id, Conn &c, const satip::Request &rq, int64_t now)
{
	c.last_request_ms = now;

	if (rq.method == satip::HttpGet)
	{
		std::string answer = satip::httpAnswer(404, "", "", 0);
		bool end_device = false;
		if (rq.uri == satip::kDescriptionPath)
			answer = satip::httpAnswer(200, "text/xml; charset=\"utf-8\"",
						   satip::description(device, identity.config_id), port);
		else if (rq.uri == satip::kChannelListPath)
		{
			/* The list tells which channels the box receives: it goes
			   to a device that may borrow, which is noted for it as
			   for a SETUP. Its lines name the address the client
			   reached, not what its Host header says. */
			bool rekeyed = false;
			if (admit(c, rq.agent, true, now, rekeyed))
			{
				std::vector<satipmatch::ListEntry> lines;
				backend.channels(lines);
				char address[INET_ADDRSTRLEN] = "";
				inet_ntop(AF_INET, &c.local, address, sizeof(address));
				answer = satip::httpAnswer(200, "audio/x-mpegurl; charset=ISO-8859-1",
							   satip::m3u(lines, satip::rtspBase(address, port)), 0);
			}
			else
			{
				answer = satip::httpAnswer(403, "", "", 0);
				end_device = rekeyed;
			}
		}
		else
			for (size_t i = 0; i < config.icons.size(); ++i)
				if (config.icons[i].path == rq.uri)
				{
					answer = satip::httpAnswer(200, config.icons[i].type, config.icons[i].data, 0);
					break;
				}
		reply(id, answer, now);
		c.ending = true;
		if (end_device)
			endRefused(c);
		return;
	}

	/* Who may borrow is settled before anything else of the request is
	   looked at, for every request that can reach a session: SETUP,
	   DESCRIBE, one with a Session header, also an empty one, and any
	   request of a connection a session is managed through, which renews
	   it. A device that may not borrow gets the same answer whatever it
	   asks for and whichever session it names, and nothing is made, found
	   or kept alive for it. The rest reaches no session and is answered
	   for every device without a look-up: a client that sends OPTIONS
	   before its SETUP gets as far as the SETUP. */
	const bool asks = rq.method == satip::Setup || rq.method == satip::Describe;
	if (asks || rq.has_session || sessions.holds(id))
	{
		// What asks for a tuner or a description is what a device is noted for.
		bool rekeyed = false;
		if (!admit(c, rq.agent, asks, now, rekeyed))
		{
			reply(id, satip::response(403, rq.cseq, satip::Headers()), now);
			if (rekeyed)
				endRefused(c);
			return;
		}
	}

	satip::Query q;
	const satip::QueryResult qr = satip::parseQuery(rq.uri, q);

	satip::DescribeContext about;
	about.frontends = device.tuners;
	about.started_s = started_s;
	if (rq.method == satip::Describe)
	{
		char address[INET_ADDRSTRLEN] = "";
		inet_ntop(AF_INET, &c.local, address, sizeof(address));
		about.address = address;
		about.base = satip::rtspBase(about.address, port);
	}

	/* A SETUP that may make a session finds its id, its SSRC and its
	   sockets ready; where it makes none, the sockets are closed again.
	   What cannot be had is answered by the table, where it would make the
	   session: what ran out ends and what the connection manages is renewed
	   all the same. */
	satip::Fresh fresh;
	fresh.server_rtp = 0;
	fresh.server_rtcp = 0;
	fresh.ready = false;
	int fds[2] = { -1, -1 };
	uint32_t ssrc = 0;
	if (rq.method == satip::Setup && !rq.has_session && rq.transport == satip::Udp && qr == satip::QueryOk)
	{
		bool ok = true;
		for (int draw = 0; draw < 4 && ok; ++draw)
		{
			uint64_t number = 0;
			ok = randomBytes(&number, sizeof(number));
			char text[16];
			snprintf(text, sizeof(text), "%010llu", (unsigned long long) (number % 10000000000ULL));
			fresh.session = text;
			if (ok && !sessions.inUse(fresh.session))
				break;
		}
		int ports[2] = { 0, 0 };
		fresh.ready = ok && randomBytes(&ssrc, sizeof(ssrc)) && makeSockets(c, rq.port_rtp, rq.port_rtcp, fds, ports);
		fresh.server_rtp = ports[0];
		fresh.server_rtcp = ports[1];
	}

	satip::Origin from;
	from.conn = id;
	from.addr = c.peer.sin_addr.s_addr;
	from.key = c.key;
	std::vector<satip::Step> steps;
	pthread_mutex_lock(&lock);
	sessions.request(rq, q, qr, from, fresh, about, now, steps);
	settleAsksLocked();
	pthread_mutex_unlock(&lock);

	bool taken = false;
	for (size_t i = 0; i < steps.size(); ++i)
	{
		if (steps[i].kind != satip::Step::Reply || !steps[i].created || fds[0] < 0)
			continue;
		Media m;
		m.rtp_fd = fds[0];
		m.rtcp_fd = fds[1];
		m.ssrc = ssrc;
		m.count = std::make_shared<satip::SenderCount>((int64_t) config.rtcp_ms);
		m.count->setWake(wakeEntry, this);
		m.has_lend = false;
		m.check_ms = satip::kNoDue;
		media[steps[i].stream] = m;
		taken = true;
	}
	if (!taken)
	{
		closeFd(fds[0]);
		closeFd(fds[1]);
	}
	carryOut(steps, now);
}

bool CSatipServer::admit(Conn &c, const std::string &agent, bool noted, int64_t now, bool &rekeyed)
{
	rekeyed = false;
	const bool by_address = c.who_set && !c.who.has_hw;
	const bool settles = !c.who_set || by_address;
	if (settles)
		identify(c);
	const bool may = satip::mayLend(access, c.key);
	/* The hardware address behind an address is known now: what is
	   still known by the address was set up by that device and takes
	   its key. Where the device may not borrow, those sessions end at
	   once, whether a client takes an answer or not. */
	if (settles && c.who.has_hw)
	{
		satip::Peer by;
		by.addr = c.peer.sin_addr;
		const std::string from = satip::peerKey(by);
		std::set<std::string> owners;
		sessions.ownerKeys(owners);
		bool carried = by_address || owners.count(from);
		for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end() && !carried; ++it)
			carried = it->second.who_set && it->second.key == from;
		if (carried)
		{
			std::vector<satip::Step> steps;
			pthread_mutex_lock(&lock);
			sessions.rekey(from, c.key, !may, steps);
			settleAsksLocked();
			pthread_mutex_unlock(&lock);
			carryOut(steps, now);
			for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
				if (it->second.who_set && it->second.key == from)
				{
					it->second.key = c.key;
					it->second.who = c.who;
				}
			rekeyed = true;
		}
	}
	if (noted)
		note(c, agent, may ? -1 : now);
	if (!may && !c.refused)
	{
		char text[INET_ADDRSTRLEN] = "";
		inet_ntop(AF_INET, &c.peer.sin_addr, text, sizeof(text));
		printf("[satip] request from %s not allowed\n", text);
		c.refused = true;
	}
	return may;
}

void CSatipServer::endRefused(const Conn &c)
{
	char text[INET_ADDRSTRLEN] = "";
	inet_ntop(AF_INET, &c.peer.sin_addr, text, sizeof(text));
	// Its connections end behind what they owe: none steers a session any more.
	printf("[satip] connections from %s ended: not allowed\n", text);
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		if (it->second.who_set && it->second.key == c.key)
			it->second.ending = true;
}

/* Who the other end of a connection is: the hardware address the box
   reaches it at where the neighbour table knows one, else its address. The
   table is asked for the interface that has the address the connection
   came to, which on a box with several interfaces need not be the one its
   packets arrive on. The interfaces are read for it here, whether the
   server announces itself or not; where none of them has that address the
   table is not asked. A device known by its address is looked up again at
   each request of its connection that is checked, as the table may learn
   its hardware address later; one known by that keeps it. */
void CSatipServer::identify(Conn &c)
{
	c.who.has_hw = false;
	memset(c.who.mac, 0, sizeof(c.who.mac));
	c.who.addr = c.peer.sin_addr;
	if (config.hw_of)
	{
		std::vector<satip::Iface> at;
		satip::lanIfaces(at, config.loopback);
		const std::string name = satip::ifaceOf(at, c.local);
		c.who.has_hw = !name.empty() && config.hw_of(c.peer, name, c.who.mac);
	}
	c.key = satip::peerKey(c.who);
	c.who_set = true;
}

/* A note about a request that was checked. Until the notes are taken there
   is one for each device: it tells what the device sent last and when it
   was turned away last. The notes stand in the order of what each device
   sent last. A device that finds kMaxSeen others noted gets none. The
   watcher hears of the first note, with the lock free again. */
void CSatipServer::note(const Conn &c, const std::string &agent, int64_t refused_ms)
{
	bool first = false;
	pthread_mutex_lock(&lock);
	size_t at = 0;
	while (at < seen.size() && seen[at].key != c.key)
		++at;
	if (at < seen.size())
	{
		satip::SeenEvent &e = seen[at].event;
		e.peer = c.who;
		e.agent = agent;
		e.refused_ms = std::max(e.refused_ms, refused_ms);
		// Behind the notes of the devices that sent before this request.
		std::rotate(seen.begin() + at, seen.begin() + at + 1, seen.end());
	}
	else if (seen.size() < satip::kMaxSeen)
	{
		first = seen.empty();
		Seen s;
		s.key = c.key;
		s.event.peer = c.who;
		s.event.agent = agent;
		s.event.refused_ms = refused_ms;
		seen.push_back(s);
	}
	pthread_mutex_unlock(&lock);
	if (first && config.watcher)
		config.watcher->deviceSeen();
}

/* Two datagram sockets on the address the client reached, connected to the
   client's ports: nothing is sent anywhere else, whatever a request names.
   The second port is the one after the first where that can be had. */
bool CSatipServer::makeSockets(const Conn &c, int client_rtp, int client_rtcp, int fds[2], int ports[2])
{
	const int client[2] = { client_rtp, client_rtcp };
	for (int attempt = 0; attempt < 8; ++attempt)
	{
		bool ok = true;
		for (int i = 0; i < 2 && ok; ++i)
		{
			struct sockaddr_in a;
			socklen_t len = sizeof(a);
			memset(&a, 0, sizeof(a));
			a.sin_family = AF_INET;
			a.sin_addr = c.local;
			// The last attempt takes any two ports.
			a.sin_port = htons((uint16_t) (i == 1 && attempt < 7 ? ports[0] + 1 : 0));
			fds[i] = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
			ok = fds[i] >= 0 && bind(fds[i], (struct sockaddr *) &a, sizeof(a)) == 0 &&
			     getsockname(fds[i], (struct sockaddr *) &a, &len) == 0;
			if (ok)
			{
				ports[i] = ntohs(a.sin_port);
				ok = ports[i] < 65535 || i == 1;
			}
		}
		for (int i = 0; i < 2 && ok; ++i)
		{
			struct sockaddr_in to = c.peer;
			to.sin_port = htons((uint16_t) client[i]);
			ok = connect(fds[i], (struct sockaddr *) &to, sizeof(to)) == 0;
			roomToSend(fds[i]);
		}
		if (ok)
			return true;
		closeFd(fds[0]);
		closeFd(fds[1]);
	}
	return false;
}

/* A response goes out at once as far as the socket takes it. The rest
   waits for the client, and until it is taken the connection's next
   requests wait as well: no more than one answer waits. A connection that
   is to close takes what it owes still; only a broken one takes nothing.

   keep: the answer to a TEARDOWN, and the connections whose ten seconds
   begin once it is out. Each of them waits for this answer from now on,
   instead of an earlier one, and ten seconds that run for it already are
   lifted until then. */
void CSatipServer::reply(int id, const std::string &text, int64_t now, const std::vector<int> &keep)
{
	uint64_t mark = 0;
	if (!keep.empty())
	{
		mark = ++last_mark;
		for (size_t i = 0; i < keep.size(); ++i)
		{
			std::map<int, Conn>::iterator k = conns.find(keep[i]);
			if (k == conns.end())
				continue;
			k->second.wait_mark = mark;
			k->second.keep_until = satip::kNoDue;
		}
	}
	std::map<int, Conn>::iterator it = conns.find(id);
	if (it == conns.end() || it->second.broken)
	{
		// It never goes out: the connection is closed, or closes in this round.
		if (mark)
			keepFrom(mark);
		return;
	}
	Conn &c = it->second;
	if (c.out.empty())
		c.out_ms = now;
	c.out += text;
	if (mark)
		c.out_mark = mark;
	flush(c, now);
}

/* What the socket takes of the rest. A socket that takes no more breaks the
   connection, and the rest goes with it. */
void CSatipServer::flush(Conn &c, int64_t now)
{
	const bool pending = !c.out.empty();
	while (!c.out.empty())
	{
		const ssize_t r = config.send(c.fd, c.out.data(), c.out.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		if (r <= 0)
		{
			c.out.clear();
			c.broken = true;
			return;
		}
		c.out.erase(0, (size_t) r);
		c.out_ms = now;
	}
	if (pending)
		++c.answers;
	if (c.out_mark)
	{
		const uint64_t mark = c.out_mark;
		c.out_mark = 0;
		keepFrom(mark);
	}
}

/* The answer with this mark is out, or its connection closed before: the
   ten seconds of the connections that wait for it begin now, by the clock
   as it is when that is found. One that manages a session again has
   stopped waiting already. */
void CSatipServer::keepFrom(uint64_t mark)
{
	const int64_t t = config.clock();
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
	{
		Conn &c = it->second;
		if (c.wait_mark != mark)
			continue;
		c.wait_mark = 0;
		if (!c.broken && !sessions.holds(it->first))
			c.keep_until = t + satip::kTeardownKeepMs;
	}
}

/* What a closing connection still gets is read and dropped, until the
   client's end or the bound. */
void CSatipServer::drain(Conn &c)
{
	char buf[satip::kMaxRequest];
	while (!c.drained)
	{
		// Not past the bound.
		const ssize_t r = recv(c.fd, buf, std::min(sizeof(buf), satip::kDrainBytes - c.dropped), MSG_DONTWAIT);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		if (r <= 0)
		{
			c.drained = true;
			return;
		}
		c.dropped += (size_t) r;
		c.drained = c.dropped >= satip::kDrainBytes;
	}
}

/* The connections that close in this round, and the ones whose end goes
   out:
    - a broken one at once;
    - one that sends its end once what it owes is out: after "Connection:
      close", where the last session managed through it ran out, and at the
      end of its ten seconds; it closes once the client's end came, the
      bound of what it drops is reached or kDrainMs have passed;
    - one whose answer the client has taken nothing of for idle_conn_s, at
      once;
    - one that has said nothing and been sent nothing for idle_conn_s, at
      once, while it manages no session and does not wait for its ten
      seconds or run them. */
void CSatipServer::closeSome(int64_t now)
{
	const int64_t idle_ms = (int64_t) config.idle_conn_s * 1000;
	std::vector<int> gone;
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
	{
		Conn &c = it->second;
		if (c.broken)
			gone.push_back(it->first);
		else if (c.shut)
		{
			if (c.drained || now - c.shut_ms >= satip::kDrainMs)
				gone.push_back(it->first);
		}
		else if (!c.out.empty())
		{
			if (now - c.out_ms >= idle_ms)
				gone.push_back(it->first);
		}
		else
		{
			if (c.keep_until != satip::kNoDue && now >= c.keep_until)
				c.ending = true;
			if (c.ending)
			{
				shutdown(c.fd, SHUT_WR);
				c.shut = true;
				c.shut_ms = now;
			}
			else if (!sessions.holds(it->first) && c.wait_mark == 0 && c.keep_until == satip::kNoDue &&
				 now - std::max(c.last_request_ms, c.out_ms) >= idle_ms)
				gone.push_back(it->first);
		}
	}
	for (size_t i = 0; i < gone.size(); ++i)
		closeConn(gone[i]);
}

/* The connection of peer a new one may take the place of: the one silent
   longest, for idle_conn_s at least, that owes no answer, has no request
   begun or waiting to be read, is not closing and neither waits for its
   ten seconds nor runs them. -1 for none. */
int CSatipServer::evictable(const struct in_addr &peer, int64_t now)
{
	const int64_t idle_ms = (int64_t) config.idle_conn_s * 1000;
	int pick = -1;
	int64_t quiet = 0;
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
	{
		const Conn &c = it->second;
		if (c.peer.sin_addr.s_addr != peer.s_addr || c.broken || c.ending || !c.out.empty() || !c.in.empty() ||
		    c.wait_mark != 0 || c.keep_until != satip::kNoDue)
			continue;
		const int64_t since = std::max(c.last_request_ms, c.out_ms);
		if (now - since < idle_ms || (pick >= 0 && since >= quiet))
			continue;
		int waiting = 0;
		if (ioctl(c.fd, FIONREAD, &waiting) != 0 || waiting > 0)
			continue;
		pick = it->first;
		quiet = since;
	}
	return pick;
}

/* The connection leaves the sessions it managed, which go on. An answer to
   a TEARDOWN it had not sent yet starts the ten seconds of the others now. */
void CSatipServer::closeConn(int id)
{
	std::map<int, Conn>::iterator it = conns.find(id);
	if (it == conns.end())
		return;
	const uint64_t mark = it->second.out_mark;
	sessions.forget(id);
	close(it->second.fd);
	conns.erase(it);
	if (mark)
		keepFrom(mark);
}

/* A lend is muted before anything else is done about it, on this thread:
   from here on the client gets nothing more from it. The tuner itself goes
   back on the lend thread. */
void CSatipServer::giveBack(const satip::Backend::Lend &l)
{
	backend.update(l, std::set<uint16_t>(), false);
	Job j;
	j.kind = Job::End;
	j.stream = 0;
	j.gen = 0;
	j.lend = l;
	post(j);
}

void CSatipServer::release(Media &m)
{
	if (m.has_lend)
	{
		giveBack(m.lend);
		toServer(m);
	}
	m.has_lend = false;
}

/* Only where the lend of m sends nothing more: whatever is due for the
   session from now on, the server sends while it plays. */
void CSatipServer::toServer(Media &m)
{
	m.count->backToServer();
	m.check_ms = satip::kNoDue;
}

/* The PIDs and the play of v for the lend of m. False: the lend is gone,
   its thread has ended. Either way, where it sends nothing more from here
   on, the turn is the server's. */
bool CSatipServer::tell(Media &m, const satip::View &v)
{
	const bool runs = backend.update(m.lend, v.pids, v.play);
	if (!runs || !v.play)
		toServer(m);
	return runs;
}

void CSatipServer::carryOut(const std::vector<satip::Step> &steps, int64_t now)
{
	for (size_t i = 0; i < steps.size(); ++i)
	{
		const satip::Step &s = steps[i];
		if (s.kind == satip::Step::Reply)
		{
			reply(s.conn, satip::response(s.status, s.cseq, s.headers, s.body), now, s.keep);
			continue;
		}
		// Where the last session managed through a connection ran out, nothing more is read from it.
		if (s.kind == satip::Step::End)
			for (size_t c = 0; c < s.last_of.size(); ++c)
			{
				std::map<int, Conn>::iterator it = conns.find(s.last_of[c]);
				if (it != conns.end())
					it->second.ending = true;
			}
		std::map<int, Media>::iterator m = media.find(s.stream);
		if (m == media.end())
			continue;
		switch (s.kind)
		{
		case satip::Step::Update:
		{
			satip::View v;
			if (m->second.has_lend && sessions.view(s.stream, v) && !tell(m->second, v))
			{
				// The box took the tuner meanwhile.
				m->second.has_lend = false;
				sessions.lost(s.stream, true, now);
			}
			break;
		}
		case satip::Step::Drop:
			release(m->second);
			break;
		case satip::Step::End:
			release(m->second);
			closeFd(m->second.rtp_fd);
			closeFd(m->second.rtcp_fd);
			media.erase(m);
			break;
		default:
			break;
		}
	}
}

/* Which of the clients that are sent to have closed their RTP port. Their
   sessions run out now, and the table ends them next. */
void CSatipServer::watchClients(int64_t now)
{
	std::vector<int> playing;
	sessions.playingAll(playing);
	for (size_t i = 0; i < playing.size(); ++i)
	{
		const std::map<int, Media>::const_iterator m = media.find(playing[i]);
		if (m == media.end() || !satip::portClosed(m->second.count->get()))
			continue;
		printf("[satip] stream %d: the client has closed its port\n", playing[i]);
		sessions.gone(playing[i], now);
	}
}

/* What became of the tuners the sessions hold. */
void CSatipServer::watchLends(int64_t now)
{
	std::vector<int> held;
	sessions.held(held);
	for (size_t i = 0; i < held.size(); ++i)
	{
		std::map<int, Media>::iterator m = media.find(held[i]);
		if (m == media.end() || !m->second.has_lend)
			continue;
		const satip::Backend::State state = backend.state(m->second.lend);
		if (state == satip::Backend::Runs)
			continue;
		printf("[satip] stream %d: %s\n", held[i],
		       state == satip::Backend::Gone ? "the box took the tuner" :
		       state == satip::Backend::Recalled ? "the box asked for the tuner back" :
		       state == satip::Backend::Failed ? "the filter could not be set" : "the demux went to something else");
		if (state == satip::Backend::Gone)
		{
			// Its thread has ended.
			m->second.has_lend = false;
			toServer(m->second);
		}
		else
			release(m->second);
		// A filter that failed fails again; the rest is asked for anew.
		sessions.lost(held[i], state != satip::Backend::Failed, now);
	}
}

void CSatipServer::takeAnswers(int64_t now)
{
	std::list<Done> got;
	pthread_mutex_lock(&lock);
	got.swap(done);
	pthread_mutex_unlock(&lock);

	for (std::list<Done>::iterator d = got.begin(); d != got.end(); ++d)
	{
		const bool valid = sessions.asked(d->stream, d->gen, d->verdict, d->lend.tuned, now);
		std::map<int, Media>::iterator m = media.find(d->stream);
		if (d->verdict != satip::AskGranted)
		{
			if (valid)
				printf("[satip] stream %d: %s\n", d->stream, verdictText(d->verdict));
			continue;
		}
		if (!valid || m == media.end())
		{
			// For tune data the client has replaced, or a session that ended.
			giveBack(d->lend);
			continue;
		}
		m->second.has_lend = true;
		m->second.lend = d->lend;
		satip::View v;
		if (!sessions.view(d->stream, v) || !tell(m->second, v))
		{
			m->second.has_lend = false;
			sessions.lost(d->stream, true, now);
		}
	}
}

void CSatipServer::queueAsks(int64_t now)
{
	for (;;)
	{
		const int stream = sessions.nextAsk(now);
		if (stream < 0)
			return;
		satip::View v;
		std::map<int, Media>::iterator m = media.find(stream);
		if (m == media.end() || !sessions.view(stream, v))
			continue;
		Job j;
		j.kind = Job::Ask;
		j.stream = stream;
		j.gen = v.gen;
		j.ask = v.ask;
		j.to.ssrc = m->second.ssrc;
		j.to.count = m->second.count;
		j.to.rtp_fd = fcntl(m->second.rtp_fd, F_DUPFD_CLOEXEC, 0);
		j.to.rtcp_fd = fcntl(m->second.rtcp_fd, F_DUPFD_CLOEXEC, 0);
		if (j.to.rtp_fd < 0 || j.to.rtcp_fd < 0)
		{
			closeFd(j.to.rtp_fd);
			closeFd(j.to.rtcp_fd);
			sessions.asked(stream, v.gen, satip::AskBusy, satip::Tuned(), now);
			continue;
		}
		post(j);
	}
}

/* Under the lock the lend thread takes its jobs under, in the same hold of
   it as the change of the sessions: a request, a session that ran out, a
   device that may not borrow, or the stop. An ask that still waits takes
   the tune data its session has now, and the ask of a session that is over
   leaves the queue. So the lend thread tunes for no tune data a client has
   replaced and for no session that is gone, and the queue holds one ask a
   session at most. The ask under way is not reached; its answer is told by
   its count. */
void CSatipServer::settleAsksLocked()
{
	for (std::list<Job>::iterator j = jobs.begin(); j != jobs.end(); )
	{
		satip::View v;
		if (j->kind == Job::Ask && !sessions.view(j->stream, v))
		{
			closeFd(j->to.rtp_fd);
			closeFd(j->to.rtcp_fd);
			j = jobs.erase(j);
			continue;
		}
		if (j->kind == Job::Ask && v.gen != j->gen)
		{
			j->gen = v.gen;
			j->ask = v.ask;
		}
		++j;
	}
}

/* What is due for the playing sessions whose turn the server has: an empty
   RTP packet and a report without lock, which names the transponder the
   session is tuned or asked to, or none where it has no tune data. A session
   whose lend has the turn is left to the lend. */
void CSatipServer::sendIdle(int64_t now)
{
	std::vector<int> playing;
	sessions.playingAll(playing);
	for (size_t i = 0; i < playing.size(); ++i)
	{
		std::map<int, Media>::iterator m = media.find(playing[i]);
		satip::View v;
		if (m == media.end() || !sessions.view(playing[i], v))
			continue;
		SessionOut out(m->second.rtp_fd, m->second.rtcp_fd);
		(void) m->second.count->serverEmpty(out, m->second.ssrc, now);
		(void) m->second.count->serverReport(out, m->second.ssrc, now,
						     satip::sesLine(v.tuner == satip::NoTuner ? untuned() : v.tuned,
								    satip::Signal(), v.pids));
	}
}

/* When the server thread has to wake next for the playing sessions: the
   earliest of what is due for those whose turn it has, and of the checks of
   those whose lend has the turn. A check is due when the lend's next packet
   is due; one at or past that time that finds the lend behind comes again
   kLendCheckMs later. Rounds before a check look at the lends as every round
   does, but do not move it. kNoDue for nothing. */
int64_t CSatipServer::nextDue(int64_t now)
{
	int64_t due = satip::kNoDue;
	std::vector<int> playing;
	sessions.playingAll(playing);
	for (size_t i = 0; i < playing.size(); ++i)
	{
		std::map<int, Media>::iterator it = media.find(playing[i]);
		if (it == media.end())
			continue;
		Media &m = it->second;
		const int64_t own = m.count->dueOf(now);
		if (own != satip::kNoDue)
		{
			m.check_ms = satip::kNoDue;
			due = std::min(due, own);
			continue;
		}
		if (m.check_ms == satip::kNoDue || now >= m.check_ms)
		{
			const satip::RtpCount c = m.count->get();
			const int64_t next = c.last_ms + satip::kRtpEmptyMs;
			m.check_ms = c.any && next > now ? next : now + kLendCheckMs;
		}
		due = std::min(due, m.check_ms);
	}
	return due;
}

/* A lend gave the turn up: the server thread sends for its session as soon
   as something is due, not at its next check. */
void CSatipServer::wakeEntry(void *self)
{
	static_cast<CSatipServer *>(self)->wake();
}

/* The SSDP socket, shared with the other programs of the box that use the
   port. Without it the server runs and is found by its address only. */
void CSatipServer::openSsdp()
{
	if (config.ssdp_port <= 0)
		return;
	const int on = 1;
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((uint16_t) config.ssdp_port);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	ssdp_fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (ssdp_fd < 0 || setsockopt(ssdp_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0 ||
	    bind(ssdp_fd, (struct sockaddr *) &a, sizeof(a)) < 0 ||
	    // Tells the interface a search came in by.
	    setsockopt(ssdp_fd, IPPROTO_IP, IP_PKTINFO, &on, sizeof(on)) < 0 ||
	    setsockopt(ssdp_fd, IPPROTO_IP, IP_MULTICAST_TTL, &kSsdpTtl, sizeof(kSsdpTtl)) < 0)
	{
		printf("[satip] not announced, port %d: %s\n", config.ssdp_port, strerror(errno));
		closeFd(ssdp_fd);
	}
}

/* The home network addresses of the box as they are now. The socket joins
   the group on an interface that came and leaves it on one that has no such
   address any more; an address that came starts the rounds anew. A join
   that failed is tried again each time. */
void CSatipServer::readIfaces(int64_t now)
{
	std::vector<satip::Iface> list;
	satip::lanIfaces(list, config.loopback);
	satip::IfaceChange diff;
	satip::ifaceDiff(ifaces, list, diff);

	struct ip_mreqn group;
	memset(&group, 0, sizeof(group));
	group.imr_multiaddr.s_addr = inet_addr(satip::kSsdpGroup);
	for (size_t i = 0; i < diff.leave.size(); ++i)
	{
		group.imr_ifindex = (int) diff.leave[i];
		(void) setsockopt(ssdp_fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &group, sizeof(group));
	}
	std::vector<unsigned> join = diff.join;
	for (size_t i = 0; i < unjoined.size(); ++i)
		if (std::find(join.begin(), join.end(), unjoined[i]) == join.end() &&
		    std::find(diff.leave.begin(), diff.leave.end(), unjoined[i]) == diff.leave.end())
			join.push_back(unjoined[i]);
	std::vector<unsigned> failed;
	for (size_t i = 0; i < join.size(); ++i)
	{
		group.imr_ifindex = (int) join[i];
		if (setsockopt(ssdp_fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof(group)) == 0)
			continue;
		// Its addresses are announced all the same. Said once for an interface.
		if (std::find(unjoined.begin(), unjoined.end(), join[i]) == unjoined.end())
			printf("[satip] no searches from interface %u: %s\n", join[i], strerror(errno));
		failed.push_back(join[i]);
	}
	unjoined.swap(failed);
	ifaces.swap(list);
	if (!diff.fresh.empty())
		announcer.ifaceAdded(now);
	ifaces_due_ms = now + kIfacesEveryMs;
}

/* The rules from now on. The sessions of every device that loses its right
   to borrow with them end in one hold of the lock the lend thread takes its
   jobs under, whether a connection of the device is open or not: when the
   lock is free again, the queue holds no ask of such a device. An ask the
   lend thread has taken already runs to its end, and its tuner goes back
   when the answer finds no session. Then the connections of those devices
   close. A connection whose device was never settled has no session and
   stays, and so does one whose device might not borrow before either:
   rules that change nothing for a device end nothing of it. */
void CSatipServer::applyAccess(const satip::AccessRules &rules, int64_t now)
{
	std::set<std::string> keys, out;
	sessions.ownerKeys(keys);
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		if (it->second.who_set)
			keys.insert(it->second.key);
	for (std::set<std::string>::const_iterator k = keys.begin(); k != keys.end(); ++k)
		if (satip::mayLend(access, *k) && !satip::mayLend(rules, *k))
			out.insert(*k);
	access = rules;
	if (out.empty())
		return;

	std::vector<satip::Step> steps;
	pthread_mutex_lock(&lock);
	sessions.endKeys(out, steps);
	settleAsksLocked();
	pthread_mutex_unlock(&lock);
	carryOut(steps, now);
	std::vector<int> gone;
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
	{
		if (!it->second.who_set || !out.count(it->second.key))
			continue;
		char text[INET_ADDRSTRLEN] = "";
		inet_ntop(AF_INET, &it->second.peer.sin_addr, text, sizeof(text));
		printf("[satip] connection from %s ended: not allowed\n", text);
		gone.push_back(it->first);
	}
	for (size_t i = 0; i < gone.size(); ++i)
		closeConn(gone[i]);
}

/* What the caller changed since the last pass, as one change: nobody has
   seen a state between two of them. Of several sets of rules the last one
   counts. */
void CSatipServer::takeChanges(int64_t now)
{
	std::list<Change> got;
	pthread_mutex_lock(&lock);
	got.swap(changes);
	pthread_mutex_unlock(&lock);
	if (got.empty())
		return;

	const satip::AccessRules *rules = NULL;
	for (std::list<Change>::iterator c = got.begin(); c != got.end(); ++c)
		if (c->kind == Change::Access)
			rules = &c->rules;
	if (rules)
		applyAccess(*rules, now);

	bool on = announcing;
	satip::Device wanted = device;
	unsigned boot_id = 0;
	for (std::list<Change>::iterator c = got.begin(); c != got.end(); ++c)
	{
		bool changes_it;
		if (c->kind == Change::Access)
			continue;
		if (c->kind == Change::NewDevice)
		{
			changes_it = !satip::sameDevice(wanted, c->device);
			wanted = c->device;
		}
		else
		{
			// Without the socket there is nothing to switch.
			changes_it = ssdp_fd >= 0 && c->on != on;
			if (changes_it)
				on = c->on;
		}
		/* The last count handed over with a change is the one of the
		   announcement that begins; a call that changes nothing has
		   none to give. */
		if (changes_it && c->boot_id)
			boot_id = c->boot_id;
	}
	const bool describes = !satip::sameDevice(device, wanted);
	if (!describes && on == announcing)
		return;

	// A silent server gets its count when it is switched on.
	if (boot_id)
		identity.boot_id = boot_id;
	if (describes)
	{
		/* Neither the number of the description this one replaces nor
		   the one the network has heard last, where that was another
		   description. */
		unsigned taken[2];
		size_t count = 0;
		taken[count++] = identity.config_id;
		if (!satip::sameDevice(heard_device, wanted))
			taken[count++] = heard.config_id;
		device = wanted;
		identity.config_id = satip::freeConfigId(device, taken, count);
	}
	if (on != announcing)
	{
		announcing = on;
		announcer.set(on, now);
	}
	else if (describes)
		announcer.renew(now);
}

/* The round that is due. The byebye of an announcement that ended comes
   first and names what its last alive round that went out said; the round
   of what follows it is due the next time. */
void CSatipServer::announce(int64_t now)
{
	if (now >= ifaces_due_ms)
		readIfaces(now);

	pause_seed = pause_seed * 1103515245u + 12345u;
	const unsigned pause_s = kPauseFromS + (pause_seed >> 16) % (kPauseBelowS - kPauseFromS);
	const satip::Announcer::Due due = announcer.due(now, pause_s);
	if (due == satip::Announcer::ByebyeRound)
		sendRound(false, heard, now);
	else if (due == satip::Announcer::AliveRound && sendRound(true, identity, now))
	{
		announcer.wentOut();
		heard = identity;
		heard_device = device;
	}
}

/* The three messages from every address of the list, each naming the
   address it goes out from. True: one of them went out at least. */
bool CSatipServer::sendRound(bool alive, const satip::Identity &id, int64_t now)
{
	bool all = true, any = false;
	for (size_t i = 0; i < ifaces.size(); ++i)
	{
		const std::string where = location(ifaces[i].addr);
		for (int which = 0; which < satip::kSsdpNames; ++which)
		{
			const bool sent = sendFrom(ifaces[i].index, ifaces[i].addr, config.ssdp_to,
						   satip::notify(id, which, alive, where));
			all = all && sent;
			any = any || sent;
		}
	}
	// An address of the list may be gone.
	if (!all)
		ifaces_due_ms = std::min(ifaces_due_ms, now + kIfacesAfterErrorMs);
	return any;
}

/* The searches that wait. One is answered while the server announces
   itself, to a peer of the home network, with the address of the interface
   it came in by that lies in the peer's network. */
void CSatipServer::ssdpIn(int64_t now)
{
	/* One byte more than a message may have: a longer datagram fills the
	   buffer and is no message by its length, whatever its beginning says. */
	char buf[satip::kMaxSsdp + 1];
	for (int taken = 0; taken < kSsdpARound; ++taken)
	{
		union
		{
			struct cmsghdr align;
			char           space[CMSG_SPACE(sizeof(struct in_pktinfo))];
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
		const ssize_t n = recvmsg(ssdp_fd, &msg, MSG_DONTWAIT);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return;
		satip::SsdpIn in;
		if (!satip::readSsdp(buf, (size_t) n, in) || !in.discover || !satip::lanPeer(from.sin_addr))
			continue;

		/* The address the search was sent to does not tell the interface:
		   for a search to the group it is the group's. */
		unsigned index = 0;
		for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c))
			if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO)
			{
				struct in_pktinfo info;
				memcpy(&info, CMSG_DATA(c), sizeof(info));
				index = (unsigned) info.ipi_ifindex;
			}
		struct in_addr addr;
		if (!satip::addressFor(ifaces, index, from.sin_addr, addr))
			continue;

		std::vector<int> which;
		satip::answersFor(identity, in.st, which);
		/* None while the server is silent, and none where the answers
		   do not all fit. They are counted at the time they go out,
		   which the rounds and the searches before this one may have
		   moved away from the time of the pass. */
		if (!announcer.mayAnswer(config.clock(), (unsigned) which.size()))
			continue;
		const std::string where = location(addr);
		const std::string date = satip::httpDate(time(NULL));
		bool sent = true;
		for (size_t i = 0; i < which.size(); ++i)
			sent = sendFrom(index, addr, from, satip::searchAnswer(identity, which[i], where, date)) && sent;
		// The address the answers go out from may be gone.
		if (!sent)
			ifaces_due_ms = std::min(ifaces_due_ms, now + kIfacesAfterErrorMs);
	}
}

/* One datagram by way of the interface index, with addr as its sender. */
bool CSatipServer::sendFrom(unsigned index, const struct in_addr &addr, const struct sockaddr_in &to,
			    const std::string &text)
{
	union
	{
		struct cmsghdr align;
		char           space[CMSG_SPACE(sizeof(struct in_pktinfo))];
	} control;
	memset(&control, 0, sizeof(control));
	struct sockaddr_in dest = to;
	struct iovec iov;
	iov.iov_base = const_cast<char *>(text.data());
	iov.iov_len = text.size();
	struct msghdr msg;
	memset(&msg, 0, sizeof(msg));
	msg.msg_name = &dest;
	msg.msg_namelen = sizeof(dest);
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = control.space;
	msg.msg_controllen = sizeof(control.space);
	struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
	c->cmsg_level = IPPROTO_IP;
	c->cmsg_type = IP_PKTINFO;
	c->cmsg_len = CMSG_LEN(sizeof(struct in_pktinfo));
	struct in_pktinfo info;
	memset(&info, 0, sizeof(info));
	info.ipi_ifindex = (int) index;
	info.ipi_spec_dst = addr;
	memcpy(CMSG_DATA(c), &info, sizeof(info));
	return sendmsg(ssdp_fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t) text.size();
}

/* Where the description is fetched from by way of addr. */
std::string CSatipServer::location(const struct in_addr &addr) const
{
	char text[INET_ADDRSTRLEN] = "";
	inet_ntop(AF_INET, &addr, text, sizeof(text));
	char url[64];
	snprintf(url, sizeof(url), "http://%s:%d%s", text, port, satip::kDescriptionPath);
	return url;
}
