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
#include <sys/socket.h>
#include <sys/types.h>

#include <algorithm>

#include <driver/satip/satipdesc.h>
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

int64_t clockMs(clockid_t which)
{
	struct timespec t;
	clock_gettime(which, &t);
	return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int64_t monoMs()
{
	return clockMs(CLOCK_MONOTONIC);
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
	c.sessions.max_pids = 64;
	c.idle_conn_s = 10;
	c.rtcp_ms = (unsigned) kRtcpEveryMs;
	c.max_conns = 16;
	c.max_conns_per_peer = 4;
	c.sndbuf = 0;
	return c;
}

}

CSatipServer::CSatipServer(satip::Backend &b, const satip::ServerConfig &c)
	: backend(b), config(c), port(0), started_s(0), started(false), listen_fd(-1), stopping(false),
	  sessions(c.sessions),
	  next_conn(1), lend_stop(false)
{
	wake_fd[0] = wake_fd[1] = -1;
	pthread_mutex_init(&lock, NULL);
	pthread_cond_init(&work, NULL);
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

	// The server thread reads both: they are set before it starts.
	port = ntohs(addr.sin_port);
	started_s = time(NULL);
	stopping = false;
	lend_stop = false;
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
	port = 0;
	started = false;
	printf("[satip] stopped\n");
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

	while (!stopping)
	{
		pfd.clear();
		ids.clear();
		struct pollfd p;
		p.events = POLLIN;
		p.revents = 0;
		p.fd = listen_fd;
		pfd.push_back(p);
		p.fd = wake_fd[0];
		pfd.push_back(p);
		for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		{
			p.fd = it->second.fd;
			// A client that has not taken its answer yet is not read from.
			p.events = it->second.out.empty() ? POLLIN : POLLOUT;
			pfd.push_back(p);
			ids.push_back(it->first);
		}
		if (poll(&pfd[0], pfd.size(), kPollMs) < 0 && errno != EINTR)
			break;

		int64_t now = monoMs();
		if (pfd[1].revents)
		{
			char drain[64];
			while (read(wake_fd[0], drain, sizeof(drain)) > 0)
				;
		}
		if (pfd[0].revents)
			acceptSome(now);
		for (size_t i = 0; i < ids.size(); ++i)
		{
			if (!pfd[i + 2].revents)
				continue;
			std::map<int, Conn>::iterator it = conns.find(ids[i]);
			if (it == conns.end())
				continue;
			Conn &c = it->second;
			if (!c.out.empty())
			{
				flush(c, now);
				if (!c.out.empty())
					continue;
			}
			readFrom(it->first, c, now);
		}

		/* A connection that ended, that took nothing of an answer for too
		   long, or that said nothing for too long while it has no session,
		   takes its sessions with it. One that is to end has its answer
		   first. */
		const int64_t idle_ms = (int64_t) config.idle_conn_s * 1000;
		std::vector<int> gone;
		for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		{
			const Conn &c = it->second;
			bool has_session = false;
			for (std::map<int, Media>::iterator m = media.begin(); m != media.end() && !has_session; ++m)
				has_session = m->second.conn == it->first;
			if (c.out.empty() ? c.close || (!has_session && now - std::max(c.last_request_ms, c.out_ms) >= idle_ms)
					  : now - c.out_ms >= idle_ms)
				gone.push_back(it->first);
		}
		for (size_t i = 0; i < gone.size(); ++i)
			dropConn(gone[i], now);

		std::vector<satip::Step> steps;
		pthread_mutex_lock(&lock);
		sessions.tick(now, steps);
		settleAsksLocked();
		pthread_mutex_unlock(&lock);
		carryOut(steps, now);

		watchLends(now);
		takeAnswers(now);
		queueAsks(now);
		sendNoLock(now);
	}

	// Every session ends; the lend thread gives the tuners back.
	std::vector<int> all;
	for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
		all.push_back(it->first);
	const int64_t now = monoMs();
	for (size_t i = 0; i < all.size(); ++i)
		dropConn(all[i], now);
	for (std::map<int, Media>::iterator m = media.begin(); m != media.end(); ++m)
		release(m->second);
	media.clear();
}

void CSatipServer::acceptSome(int64_t now)
{
	for (int taken = 0; taken < kAcceptsARound && !stopping; ++taken)
	{
		Conn c;
		socklen_t len = sizeof(c.peer);
		c.fd = accept4(listen_fd, (struct sockaddr *) &c.peer, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (c.fd < 0)
			return;

		unsigned same = 0;
		for (std::map<int, Conn>::iterator it = conns.begin(); it != conns.end(); ++it)
			if (it->second.peer.sin_addr.s_addr == c.peer.sin_addr.s_addr)
				++same;
		struct sockaddr_in local;
		len = sizeof(local);
		if (c.peer.sin_family != AF_INET || !satip::lanPeer(c.peer.sin_addr) ||
		    conns.size() >= config.max_conns || same >= config.max_conns_per_peer ||
		    getsockname(c.fd, (struct sockaddr *) &local, &len) < 0)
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
		c.close = false;
		conns[next_conn++] = c;
	}
}

/* The requests that are whole, one after the other, as long as the client
   has taken the answers before them. */
void CSatipServer::parseIn(int id, Conn &c, int64_t now)
{
	while (!c.close && c.out.empty() && !c.in.empty())
	{
		satip::Request rq;
		size_t used = 0;
		const satip::Read got = satip::readRequest(c.in.data(), c.in.size(), rq, used);
		if (got == satip::NeedMore)
			break;
		if (got == satip::Bad || got == satip::TooLong)
		{
			/* Where the next request begins cannot be told any more.
			   The answer is in the words of the protocol the first
			   line is in. */
			reply(id, satip::httpRequestLine(c.in.data(), c.in.size()) ? satip::httpAnswer(400, "", "", 0) :
			      satip::response(400, 0, satip::Headers()), now);
			c.close = true;
			break;
		}
		c.in.erase(0, used);
		if (got == satip::Got)
			handle(id, c, rq, now);
	}
}

void CSatipServer::readFrom(int id, Conn &c, int64_t now)
{
	// What waited behind an answer comes before what is read now.
	parseIn(id, c, now);

	char buf[satip::kMaxRequest];
	// A few reads a round: one client that never stops asking does not keep the others waiting.
	for (int reads = 0; reads < 4 && !c.close && c.out.empty(); ++reads)
	{
		const ssize_t r = recv(c.fd, buf, sizeof(buf), MSG_DONTWAIT);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		if (r <= 0)
		{
			c.close = true;
			break;
		}
		c.in.append(buf, (size_t) r);
		parseIn(id, c, now);
	}
}

void CSatipServer::handle(int id, Conn &c, const satip::Request &rq, int64_t now)
{
	c.last_request_ms = now;

	if (rq.method == satip::HttpGet)
	{
		reply(id, satip::httpAnswer(404, "", "", 0), now);
		c.close = true;
		return;
	}

	satip::Query q;
	const satip::QueryResult qr = satip::parseQuery(rq.uri, q);

	satip::DescribeContext about;
	about.frontends = config.sessions.max_sessions;
	about.started_s = started_s;
	if (rq.method == satip::Describe)
	{
		char address[INET_ADDRSTRLEN] = "";
		inet_ntop(AF_INET, &c.local, address, sizeof(address));
		about.address = address;
		about.base = satip::rtspBase(about.address, port);
	}

	/* A SETUP that may make a session finds its sockets ready; where it
	   makes none, they are closed again. */
	satip::Fresh fresh;
	fresh.server_rtp = 0;
	fresh.server_rtcp = 0;
	int fds[2] = { -1, -1 };
	uint32_t ssrc = 0;
	if (rq.method == satip::Setup && rq.transport == satip::Udp && rq.session.empty() && qr == satip::QueryOk)
	{
		uint64_t number = 0;
		int ports[2] = { 0, 0 };
		if (!randomBytes(&number, sizeof(number)) || !randomBytes(&ssrc, sizeof(ssrc)) ||
		    !makeSockets(c, rq.port_rtp, rq.port_rtcp, fds, ports))
		{
			reply(id, satip::response(503, rq.cseq, satip::Headers()), now);
			return;
		}
		char text[16];
		snprintf(text, sizeof(text), "%010llu", (unsigned long long) (number % 10000000000ULL));
		fresh.session = text;
		fresh.server_rtp = ports[0];
		fresh.server_rtcp = ports[1];
	}

	std::vector<satip::Step> steps;
	pthread_mutex_lock(&lock);
	sessions.request(rq, q, qr, id, fresh, about, now, steps);
	settleAsksLocked();
	pthread_mutex_unlock(&lock);

	bool taken = false;
	for (size_t i = 0; i < steps.size(); ++i)
	{
		if (steps[i].kind != satip::Step::Reply || !steps[i].created || fds[0] < 0)
			continue;
		Media m;
		m.conn = id;
		m.rtp_fd = fds[0];
		m.rtcp_fd = fds[1];
		m.ssrc = ssrc;
		m.count = std::make_shared<satip::SenderCount>();
		m.has_lend = false;
		m.rtcp_due_ms = now;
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
   requests wait as well: no more than one answer waits. */
void CSatipServer::reply(int id, const std::string &text, int64_t now)
{
	std::map<int, Conn>::iterator it = conns.find(id);
	if (it == conns.end() || it->second.close)
		return;
	Conn &c = it->second;
	if (c.out.empty())
		c.out_ms = now;
	c.out += text;
	flush(c, now);
}

/* What the socket takes of the rest. A socket that takes no more ends the
   connection, and the rest with it. */
void CSatipServer::flush(Conn &c, int64_t now)
{
	while (!c.out.empty())
	{
		const ssize_t r = send(c.fd, c.out.data(), c.out.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		if (r <= 0)
		{
			c.out.clear();
			c.close = true;
			return;
		}
		c.out.erase(0, (size_t) r);
		c.out_ms = now;
	}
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
		giveBack(m.lend);
	m.has_lend = false;
}

void CSatipServer::carryOut(const std::vector<satip::Step> &steps, int64_t now)
{
	for (size_t i = 0; i < steps.size(); ++i)
	{
		const satip::Step &s = steps[i];
		if (s.kind == satip::Step::Reply)
		{
			reply(s.conn, satip::response(s.status, s.cseq, s.headers, s.body), now);
			continue;
		}
		std::map<int, Media>::iterator m = media.find(s.stream);
		if (m == media.end())
			continue;
		switch (s.kind)
		{
		case satip::Step::Update:
		{
			satip::View v;
			if (m->second.has_lend && sessions.view(s.stream, v) &&
			    !backend.update(m->second.lend, v.pids, v.play))
			{
				// The box took the tuner meanwhile.
				m->second.has_lend = false;
				sessions.lost(s.stream, true, now);
			}
			break;
		}
		case satip::Step::Drop:
			release(m->second);
			m->second.rtcp_due_ms = now;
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

void CSatipServer::dropConn(int id, int64_t now)
{
	std::map<int, Conn>::iterator it = conns.find(id);
	if (it == conns.end())
		return;
	std::vector<satip::Step> steps;
	pthread_mutex_lock(&lock);
	sessions.closed(id, steps);
	settleAsksLocked();
	pthread_mutex_unlock(&lock);
	carryOut(steps, now);
	close(it->second.fd);
	conns.erase(it);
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
		       state == satip::Backend::Failed ? "the filter could not be set" : "the demux went to something else");
		if (state == satip::Backend::Gone)
			m->second.has_lend = false;
		else
			release(m->second);
		// A filter that failed fails again; the rest is asked for anew.
		sessions.lost(held[i], state != satip::Backend::Failed, now);
		m->second.rtcp_due_ms = now;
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
		if (!sessions.view(d->stream, v) || !backend.update(d->lend, v.pids, v.play))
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
   it as the change of the sessions: a request, an ended connection or a
   session that ran out. An ask that still waits takes the tune data its
   session has now, and the ask of a session that is over leaves the queue.
   So the lend thread tunes for no tune data a client has replaced and for
   no session that is gone, and the queue holds one ask a session at most.
   The ask under way is not reached; its answer is told by its count. */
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

/* RTCP for the sessions that may send and have tune data but no tuner: the
   client reads from it that nothing is locked. It goes on from the counts
   of the session's sender. A session without tune data gets none: there is
   no transponder to tell it about. */
void CSatipServer::sendNoLock(int64_t now)
{
	std::vector<int> playing;
	sessions.playing(playing);
	for (size_t i = 0; i < playing.size(); ++i)
	{
		std::map<int, Media>::iterator m = media.find(playing[i]);
		satip::View v;
		if (m == media.end() || now < m->second.rtcp_due_ms || !sessions.view(playing[i], v))
			continue;
		m->second.rtcp_due_ms = now + config.rtcp_ms;
		unsigned char packet[satip::kRtcpMax];
		const satip::RtpCount sent = m->second.count->get();
		const size_t n = satip::rtcp(packet, sizeof(packet), m->second.ssrc, clockMs(CLOCK_REALTIME),
					     satip::rtpClock(now), sent.packets, sent.octets,
					     satip::sesLine(v.tuned, false, v.pids));
		if (n > 0)
			(void) send(m->second.rtcp_fd, packet, n, MSG_DONTWAIT | MSG_NOSIGNAL);
	}
}
