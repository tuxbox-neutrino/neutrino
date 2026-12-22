/*
 * satipwatch.cpp - whether the servers a box borrows tuners from answer
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup)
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
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <atomic>

#include <driver/satip/satiprtp.h>
#include <driver/satip/satipwatch.h>
#include <driver/signalhold.h>
#include <system/set_threadname.h>

namespace satip
{

namespace
{

const int kProbeMs = 1000;
const int64_t kAnsweredMs = 30000;
const int64_t kSilentMs = 10000;
// So often, and so long, a server is asked whose silence is new.
const int64_t kNewSilentMs = 2000;
const int64_t kNewSilenceMs = 60000;
/* How often the wishes of the frontends are looked at. With the time a
   question takes it stays below the two seconds after which zapit gives up
   waiting for the tables: a zap that fails then knows that the box is gone. */
const int64_t kLookMs = 500;
// What is read of an answer at most.
const size_t kMaxAnswer = 4096;

bool ipv4(const std::string &address, int port, struct sockaddr_in &out)
{
	memset(&out, 0, sizeof(out));
	out.sin_family = AF_INET;
	out.sin_port = htons((uint16_t) port);
	return port > 0 && port < 65536 && inet_pton(AF_INET, address.c_str(), &out.sin_addr) == 1;
}

/* Waits for events on fd until end_ms. False when the time is up or
   something came in on wake. */
bool ready(int fd, short events, int wake, int64_t end_ms)
{
	for (;;)
	{
		const int64_t left = end_ms - monoMs();
		if (left <= 0)
			return false;
		// poll() passes over a wake of -1
		struct pollfd p[2] = { { fd, events, 0 }, { wake, POLLIN, 0 } };
		const int n = poll(p, 2, (int) left);
		if (n < 0 && errno != EINTR)
			return false;
		if (n > 0)
			return p[1].revents == 0;
	}
}

bool converse(int fd, const struct sockaddr_in &addr, const std::string &request, int wake, int64_t end_ms)
{
	if (connect(fd, (const struct sockaddr *) &addr, sizeof(addr)) < 0)
	{
		int error = 0;
		socklen_t len = sizeof(error);
		if (errno != EINPROGRESS || !ready(fd, POLLOUT, wake, end_ms) ||
		    getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) < 0 || error != 0)
			return false;
	}
	// a new connection has room for a request this short
	if (send(fd, request.data(), request.size(), MSG_NOSIGNAL) != (ssize_t) request.size())
		return false;

	/* The answer is read to its end, so that the server does not find the
	   connection cut off while it still sends. The first line decides. */
	std::string answer;
	char buf[512];
	while (answer.size() < kMaxAnswer && answer.find("\r\n\r\n") == std::string::npos && ready(fd, POLLIN, wake, end_ms))
	{
		const ssize_t n = recv(fd, buf, sizeof(buf), 0);
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (n <= 0)
			break;
		answer.append(buf, n);
	}
	return answer.compare(0, 13, "RTSP/1.0 200 ") == 0 || answer.compare(0, 13, "RTSP/1.0 200\r") == 0;
}

bool ask(const std::string &address, int port, int whole_ms, int wake)
{
	const int64_t end_ms = monoMs() + whole_ms;
	struct sockaddr_in addr;
	if (!ipv4(address, port, addr))
		return false;
	const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	char request[128];
	snprintf(request, sizeof(request), "OPTIONS rtsp://%s:%d/ RTSP/1.0\r\nCSeq: 1\r\n\r\n", address.c_str(), port);
	const bool there = converse(fd, addr, request, wake, end_ms);
	close(fd);
	return there;
}

class Watch
{
	public:
		explicit Watch(const std::vector<Watched> &s) : servers(s), plan(s.size()), stopping(false)
		{
			wake_fd[0] = wake_fd[1] = -1;
		}
		~Watch()
		{
			for (int i = 0; i < 2; ++i)
				if (wake_fd[i] >= 0)
					close(wake_fd[i]);
		}

		bool start()
		{
			if (pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) < 0)
				return false;
			// The thread inherits the mask: the program's handler never runs on it.
			SignalHold hold;
			return pthread_create(&thread, NULL, entry, this) == 0;
		}

		void stop()
		{
			stopping = true;
			if (write(wake_fd[1], "", 1) < 0)
			{
				// Only a full pipe refuses, and that wakes the thread as well.
			}
			pthread_join(thread, NULL);
		}

	private:
		static void *entry(void *self)
		{
			static_cast<Watch *>(self)->run();
			return NULL;
		}

		void run()
		{
			set_threadname("n:satipwatch");
			while (!stopping)
			{
				for (size_t i = 0; i < servers.size(); ++i)
					if (servers[i].state->probe_wanted.exchange(false))
						plan.want(i);
				const int i = plan.next(monoMs());
				if (i < 0)
				{
					struct pollfd p = { wake_fd[0], POLLIN, 0 };
					poll(&p, 1, (int) kLookMs);
					continue;
				}
				const Watched &w = servers[i];
				const bool there = ask(w.address, w.port, kProbeMs, wake_fd[0]);
				if (stopping)
					break;
				plan.asked(i, there, monoMs());
				if (w.state->reachable.exchange(there) != there)
					printf("[satip] %s:%d %s\n", w.address.c_str(), w.port,
					       there ? "answers again, its tuners are used"
						     : "does not answer, its tuners are left out");
			}
		}

		std::vector<Watched> servers;
		ProbePlan            plan;
		std::atomic<bool>    stopping;
		int                  wake_fd[2];
		pthread_t            thread;
};

Watch *watch = NULL;

} // namespace

bool probe(const std::string &address, int port, int whole_ms)
{
	return ask(address, port, whole_ms, -1);
}

void ProbePlan::want(size_t server)
{
	if (server < due_ms.size() && std::find(wanted.begin(), wanted.end(), server) == wanted.end())
		wanted.push_back(server);
}

int ProbePlan::next(int64_t now_ms)
{
	if (!wanted.empty())
	{
		const size_t server = wanted.front();
		wanted.pop_front();
		return (int) server;
	}
	const std::vector<int64_t>::iterator first = std::min_element(due_ms.begin(), due_ms.end());
	return first == due_ms.end() || *first > now_ms ? -1 : (int) (first - due_ms.begin());
}

void ProbePlan::asked(size_t server, bool answered, int64_t now_ms)
{
	if (server >= due_ms.size())
		return;
	if (answered)
	{
		silent_ms[server] = -1;
		due_ms[server] = now_ms + kAnsweredMs;
		return;
	}
	if (silent_ms[server] < 0)
		silent_ms[server] = now_ms;
	due_ms[server] = now_ms + (now_ms - silent_ms[server] < kNewSilenceMs ? kNewSilentMs : kSilentMs);
}

bool startWatch(const std::vector<Watched> &servers)
{
	if (watch != NULL)
		return false;
	std::vector<Watched> asked;
	for (size_t i = 0; i < servers.size(); ++i)
	{
		struct sockaddr_in addr;
		if (servers[i].state && ipv4(servers[i].address, servers[i].port, addr))
			asked.push_back(servers[i]);
	}
	if (asked.empty())
		return false;
	watch = new Watch(asked);
	if (watch->start())
		return true;
	delete watch;
	watch = NULL;
	return false;
}

void stopWatch()
{
	if (watch == NULL)
		return;
	watch->stop();
	delete watch;
	watch = NULL;
}

}
