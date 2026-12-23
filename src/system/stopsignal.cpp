/*
 * stopsignal.cpp - takes the program down after SIGTERM or SIGINT
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include <system/stopsignal.h>
#include <system/set_threadname.h>

#include <atomic>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

namespace
{

/* In this order: from Ending on somebody takes the program down. */
enum State
{
	Off,		// install() was not called
	Starting,	// before ready()
	Running,
	Bare,		// goes on after a teardown, with nothing left to take down
	Ending,		// a teardown that said begin()
	Stopping,	// the owner's, after a signal
	Late		// the watching thread took over
};

// read and written in the signal handler
static_assert(ATOMIC_INT_LOCK_FREE == 2 && ATOMIC_BOOL_LOCK_FREE == 2, "a signal handler takes no lock");
std::atomic<int> state(Off);
std::atomic<bool> noted(false);
std::atomic<bool> critical(false);
std::atomic<int> guests(0);

pthread_t owner;
pid_t program;
int wake[2] = { -1, -1 };
sem_t told;
stopsignal::Teardown end_fn;
stopsignal::Teardown late_fn;
stopsignal::Limits limits;

const int kPollMs = 20;

int64_t nowMs()
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t) now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void setAction(int signum, void (*handler)(int))
{
	struct sigaction action;
	action.sa_handler = handler;
	action.sa_flags = SA_RESTART;
	sigemptyset(&action.sa_mask);
	sigaddset(&action.sa_mask, SIGTERM);
	sigaddset(&action.sa_mask, SIGINT);
	sigaction(signum, &action, NULL);
}

void onSignal(int signum)
{
	const int saved = errno;
	if (getpid() != program)
	{
		/* A child between fork() and exec has this handler still. After
		   vfork() it runs in the memory of the program and must not note
		   the signal there; the signal ends the child once this returns. */
		setAction(signum, SIG_DFL);
		kill(getpid(), signum);
	}
	else if (!noted.exchange(true))
	{
		sem_post(&told);
		// a teardown closes descriptors: the number may be another file's
		if (state.load() < Ending)
		{
			const char byte = 0;
			if (write(wake[1], &byte, 1) != 1)
			{
				// the select() this interrupts or the watching thread sees to it
			}
		}
	}
	errno = saved;
}

bool onOwner()
{
	return pthread_equal(pthread_self(), owner);
}

/* The watching thread ends the process. */
void park()
{
	while (true)
		pause();
}

void *takeOver(void *)
{
	set_threadname("n:stoplate");
	// the owner may have come to a checkpoint meanwhile
	int now = Running;
	if (state.compare_exchange_strong(now, Late))
	{
		printf("[neutrino] signal: no message loop within %d ms, stopping beside it\n", limits.checkpoint_ms);
		late_fn();
		_exit(0);
	}
	return NULL;
}

void *watch(void *)
{
	set_threadname("n:stopsignal");
	while (sem_wait(&told) == -1 && errno == EINTR)
		;
	const int64_t begun = nowMs();
	bool sent = false; // the thread that takes over
	while (true)
	{
		const int64_t passed = nowMs() - begun;
		int now = state.load();
		// nothing to take down, not yet or not any more
		if (((now == Starting && passed >= limits.ready_ms) || now == Bare) && state.compare_exchange_strong(now, Late))
			_exit(0);
		if (now == Running && passed >= limits.checkpoint_ms && !sent)
		{
			/* This one prints nothing, as the thread that hangs may have the
			   lock of stdout, and takes nothing down: it keeps the time.
			   Where no thread can be started it tries again, and the owner
			   can still come to a checkpoint. */
			pthread_t thread;
			sent = pthread_create(&thread, NULL, takeOver, NULL) == 0;
		}
		if (passed >= limits.total_ms && !critical.load())
			_exit(0);
		usleep(kPollMs * 1000);
	}
	return NULL;
}

/* The teardown on the owner, after a signal. The state is set before the
   guests are counted, and Guest does it the other way round: one of the two
   sees the other. */
void runEnd()
{
	if (guests.load() > 0)
		late_fn();
	else
		end_fn();
	_exit(0);
}

}

namespace stopsignal
{

void install(Teardown end, Teardown late, const Limits &l)
{
	end_fn = end;
	late_fn = late;
	limits = l;
	owner = pthread_self();
	program = getpid();
	sem_init(&told, 0, 0);
	if (pipe2(wake, O_NONBLOCK | O_CLOEXEC) != 0)
	{
		perror("[neutrino] stopsignal: pipe2");
		wake[0] = wake[1] = -1;
	}
	state = Starting;

	/* The watching thread takes no signal: what its handlers interrupt is
	   the thread that has to see to it. */
	sigset_t all, old;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &old);
	pthread_t thread;
	if (pthread_create(&thread, NULL, watch, NULL) == 0)
		pthread_detach(thread);
	else
		perror("[neutrino] stopsignal: pthread_create");
	pthread_sigmask(SIG_SETMASK, &old, NULL);

	setAction(SIGTERM, onSignal);
	setAction(SIGINT, onSignal);
}

void ready()
{
	int now = Starting;
	if (!noted.load())
		state.compare_exchange_strong(now, Running);
	/* Straight to the end: in the state Running the watching thread would
	   find the time for a checkpoint used up by the start. */
	else if (state.compare_exchange_strong(now, Stopping))
		runEnd();
	checkpoint();
}

void checkpoint()
{
	if (!noted.load() || !onOwner())
		return;
	int now = Running;
	if (state.compare_exchange_strong(now, Stopping))
		runEnd();
	if (now == Bare)
		_exit(0);
	if (now == Late)
		park();
}

Guest::Guest()
{
	guests++;
	// until the process ends, or goes on after a teardown
	while (state.load() >= Ending)
		usleep(kPollMs * 1000);
}

Guest::~Guest()
{
	guests--;
}

Critical::Critical()
{
	// in this order: a signal that is not seen here finds the flag set
	critical = true;
	if (noted.load())
		_exit(0);
}

Critical::~Critical()
{
	// ahead of the new state, in which another teardown could begin
	if (noted.load())
		_exit(0);
	int now = Ending;
	state.compare_exchange_strong(now, Bare);
	critical = false;
}

void begin()
{
	int now = state.load();
	while (now != Off && now < Ending && !state.compare_exchange_weak(now, Ending))
		;
	// ahead of the watching thread, which had not seen this signal yet
	if (now == Bare && noted.load())
		_exit(0);
	// a client script can come here while the owner is at it
	if (now == Late || (now == Stopping && !onOwner()))
		park();
}

bool pending()
{
	return noted.load();
}

bool ending()
{
	return noted.load() || state.load() >= Ending;
}

bool release()
{
	setAction(SIGTERM, SIG_DFL);
	setAction(SIGINT, SIG_DFL);
	return noted.load();
}

int wakeFd()
{
	const int now = state.load();
	return (now == Running || now == Bare) && onOwner() ? wake[0] : -1;
}

void waitFor(sem_t *sem)
{
	// Not sem_timedwait(): it follows the clock the broadcast time sets.
	while (sem_trywait(sem) == -1)
	{
		checkpoint();
		usleep(kPollMs * 1000);
	}
}

}
