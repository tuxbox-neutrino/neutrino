/*
 * test_basicsocket.cpp - the waits of a socket exchange and a signal handler
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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

#include "support/catch.hpp"

#include "connection/basicsocket.h"

#include <atomic>
#include <cstring>
#include <vector>

#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

namespace
{

std::atomic<int> handled(0);

void onSignal(int)
{
	handled++;
}

void nap(int ms)
{
	struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&t, NULL);
}

long long nowMs()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The other end of the exchange: interrupts the waiting thread a few times,
   then does its part, unless it is to do none. */
struct Peer
{
	pthread_t waiting;
	int fd;
	size_t size;
	bool reads;
	bool idle;
};

void *peer(void *arg)
{
	Peer *p = (Peer *) arg;
	// idle: nothing but signals for 3 s, or until the other end is shut down
	char c;
	for (int i = 0; i < (p->idle ? 150 : 5) && (!p->idle || recv(p->fd, &c, 1, MSG_DONTWAIT) == -1); i++)
	{
		nap(20);
		pthread_kill(p->waiting, SIGUSR1);
	}
	nap(20);
	std::vector<char> buffer(p->size, 'x');
	for (size_t done = 0; !p->idle && done < p->size; )
	{
		const ssize_t n = p->reads ? read(p->fd, &buffer[0], p->size - done)
					   : send(p->fd, &buffer[0], p->size - done, MSG_NOSIGNAL);
		if (n <= 0)
			break;
		done += n;
	}
	return NULL;
}

struct Exchange
{
	int fd[2];
	struct sigaction before;
	pthread_t thread;
	Peer other;

	Exchange(size_t size, bool reads, bool idle)
	{
		REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
		struct sigaction action;
		memset(&action, 0, sizeof(action));
		action.sa_handler = onSignal;
		// also with SA_RESTART a select() is not gone on with
		action.sa_flags = SA_RESTART;
		sigaction(SIGUSR1, &action, &before);
		handled = 0;
		other.waiting = pthread_self();
		other.fd = fd[1];
		other.size = size;
		other.reads = reads;
		other.idle = idle;
		REQUIRE(pthread_create(&thread, NULL, peer, &other) == 0);
	}
	~Exchange()
	{
		// an exchange given up leaves the other end waiting
		shutdown(fd[0], SHUT_RDWR);
		pthread_join(thread, NULL);
		sigaction(SIGUSR1, &before, NULL);
		close(fd[0]);
		close(fd[1]);
	}
};

const timeval kLong = { 10, 0 };

}

TEST_CASE("a signal handler that runs does not end an exchange", "[basicsocket]")
{
	SECTION("while the answer is waited for")
	{
		Exchange e(100, false, false);
		char buffer[100];
		CHECK(receive_data(e.fd[0], buffer, sizeof(buffer), kLong));
		CHECK(handled > 0);
	}
	SECTION("while the other side takes nothing")
	{
		// more than the socket holds
		const std::vector<char> much(4 * 1024 * 1024, 'y');
		Exchange e(much.size(), true, false);
		CHECK(send_data(e.fd[0], &much[0], much.size(), kLong));
		CHECK(handled > 0);
	}
}

TEST_CASE("signal handlers do not put the end of a wait off", "[basicsocket]")
{
	Exchange e(1, false, true);
	// from the first one on they come every 20 ms
	while (handled == 0)
		nap(1);
	handled = 0;
	const timeval little = { 0, 300 * 1000 };
	const long long begun = nowMs();
	char byte;
	SECTION("a deadline")
	{
		struct timespec deadline;
		deadline.tv_sec = (begun + 300) / 1000;
		deadline.tv_nsec = (begun + 300) % 1000 * 1000000L;
		CHECK_FALSE(receive_data(e.fd[0], &byte, 1, kLong, &deadline));
	}
	SECTION("the time one piece may take")
	{
		CHECK_FALSE(receive_data(e.fd[0], &byte, 1, little));
	}
	const long long took = nowMs() - begun;
	// the clock of select() is coarser
	CHECK(took >= 290);
	CHECK(took < 2000);
	CHECK(handled > 0);
}
