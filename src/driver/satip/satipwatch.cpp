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

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#include <netinet/in.h>

#include <algorithm>
#include <atomic>

#include <driver/satip/satipask.h>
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

/* The answer is read to its end, so that the server does not find the
   connection cut off while it still sends. */
bool wholeAnswer(const std::string &answer)
{
	return answer.find("\r\n\r\n") != std::string::npos;
}

bool ask(const std::string &address, int port, int whole_ms, int wake)
{
	const int64_t end_ms = monoMs() + whole_ms;
	struct sockaddr_in addr;
	if (!addressOf(address, port, addr))
		return false;
	char request[128];
	snprintf(request, sizeof(request), "OPTIONS rtsp://%s:%d/ RTSP/1.0\r\nCSeq: 1\r\n\r\n", address.c_str(), port);
	std::string answer;
	return converse(addr, request, wholeAnswer, kMaxAnswer, wake, end_ms, answer) &&
	       (answer.compare(0, 13, "RTSP/1.0 200 ") == 0 || answer.compare(0, 13, "RTSP/1.0 200\r") == 0);
}

typedef std::vector<std::shared_ptr<fenetwork::NetState> > Tuners;

class Watch
{
	public:
		Watch(const std::vector<Watched> &s, const Tuners &t) : servers(s), tuners(t), plan(s.size()), stopping(false)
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
				// Before each question and each wait: zapit may be held up until it is done.
				for (size_t i = 0; i < tuners.size(); ++i)
					if (tuners[i]->device.closeIfGone())
						printf("[satip] a network tuner is gone, satipclient has ended\n");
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
		Tuners               tuners;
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

bool startWatch(const std::vector<Watched> &servers, const Tuners &tuners)
{
	if (watch != NULL)
		return false;
	std::vector<Watched> asked;
	for (size_t i = 0; i < servers.size(); ++i)
	{
		struct sockaddr_in addr;
		if (servers[i].state && addressOf(servers[i].address, servers[i].port, addr))
			asked.push_back(servers[i]);
	}
	if (asked.empty() && tuners.empty())
		return false;
	watch = new Watch(asked, tuners);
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
