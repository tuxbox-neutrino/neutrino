/*
 * test_stopsignal.cpp - who takes the program down after SIGTERM or SIGINT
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
 *
 * Every case runs in a child process: the module takes the two signals of
 * the process it is installed in and ends that process. The child writes one
 * letter for each thing that happens, and its exit code tells which way it
 * ended.
 */

#include "support/catch.hpp"
#include "support/rcfixture.h"

#include <driver/rcinput.h>
#include <system/stopsignal.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <string>

namespace
{

int out = -1;

void say(char letter)
{
	if (write(out, &letter, 1) != 1)
		_exit(99);
}

bool onMainThread()
{
	return syscall(SYS_gettid) == getpid();
}

void nap(int ms)
{
	struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
	while (nanosleep(&t, &t) == -1 && errno == EINTR)
		;
}

long long nowMs()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void await(const std::atomic<bool> &flag)
{
	while (!flag)
		nap(1);
}

void awaitSignal()
{
	while (!stopsignal::pending())
		nap(1);
}

/* Until thread tid of this process waits in the kernel, seen twice in a row:
   a lock on its way there is over in between. */
void awaitAsleep(pid_t tid)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/task/%d/stat", (int) tid);
	for (int seen = 0; seen < 2; nap(5))
	{
		char stat[256] = "";
		FILE *f = fopen(path, "r");
		if (!f)
			_exit(97);
		if (!fgets(stat, sizeof(stat), f))
			stat[0] = 0;
		fclose(f);
		// after the name, which stands in brackets
		const char *state = strrchr(stat, ')');
		seen = state && strncmp(state, ") S", 3) == 0 ? seen + 1 : 0;
	}
}

// E on the thread that runs the message loops, e on any other.
void end()
{
	say(onMainThread() ? 'E' : 'e');
	_exit(5);
}

void endNested()
{
	say('E');
	raise(SIGINT);
	stopsignal::checkpoint();
	say('n');
	_exit(5);
}

void late()
{
	say(onMainThread() ? 'l' : 'L');
}

std::atomic<bool> late_begun(false);
std::atomic<bool> asked(false);
std::atomic<bool> guest_in(false);
std::atomic<bool> guest_may_go(false);

// Goes on until another thread has asked for something, and a while longer.
void lateSlow()
{
	say('L');
	late_begun = true;
	await(asked);
	nap(200);
	say('d');
}

void lateStuck()
{
	say('L');
	while (true)
		pause();
}

stopsignal::Limits limits(int checkpoint_ms, int ready_ms, int total_ms)
{
	stopsignal::Limits l;
	l.checkpoint_ms = checkpoint_ms;
	l.ready_ms = ready_ms;
	l.total_ms = total_ms;
	return l;
}

// Long enough to play no part.
stopsignal::Limits none()
{
	return limits(20000, 20000, 20000);
}

struct Result
{
	std::string said;
	int code;	// exit code, or minus the signal that ended it
	long long took;	// from the first signal on
};

/* Runs body in a child. It says R once it can be stopped; the signal is sent
   then. Without a signal the child ends by itself. A child that does not end
   is killed and reports SIGKILL. */
Result run(void (*body)(), int signum = 0)
{
	Result r;
	r.code = 0;
	r.took = 0;
	int fd[2];
	REQUIRE(pipe(fd) == 0);
	const pid_t pid = fork();
	REQUIRE(pid >= 0);
	if (pid == 0)
	{
		close(fd[0]);
		out = fd[1];
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		body();
		_exit(0);
	}
	close(fd[1]);
	fcntl(fd[0], F_SETFL, O_NONBLOCK);
	long long sent = nowMs();
	const long long started = sent;
	bool ready = false;
	int status = 0;
	while (true)
	{
		char c;
		while (read(fd[0], &c, 1) == 1)
		{
			r.said += c;
			if (c == 'R' && !ready)
			{
				ready = true;
				sent = nowMs();
				if (signum)
					kill(pid, signum);
			}
		}
		if (waitpid(pid, &status, WNOHANG) == pid)
			break;
		if (nowMs() - started > 15000)
			kill(pid, SIGKILL);
		nap(2);
	}
	r.took = nowMs() - sent;
	char c;
	while (read(fd[0], &c, 1) == 1)
		r.said += c;
	close(fd[0]);
	r.code = WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status);
	return r;
}

// What a message loop does with the descriptor.
void loop()
{
	while (true)
	{
		stopsignal::checkpoint();
		const int fd = stopsignal::wakeFd();
		fd_set set;
		FD_ZERO(&set);
		FD_SET(fd, &set);
		select(fd + 1, &set, NULL, NULL, NULL);
	}
}

void looping()
{
	stopsignal::install(end, late, none());
	stopsignal::ready();
	say('R');
	loop();
}

void limitThreads(bool none)
{
	struct rlimit l;
	if (getrlimit(RLIMIT_NPROC, &l) != 0)
		_exit(96);
	l.rlim_cur = none ? 0 : l.rlim_max;
	if (setrlimit(RLIMIT_NPROC, &l) != 0)
		_exit(96);
}

/* From here on this process gets no further thread, until the next one lets it
   again. As root it still does: what is tried then runs with the threads the
   module starts and ends the same way. */
void noFurtherThread()
{
	limitThreads(true);
}

void threadsAgain()
{
	limitThreads(false);
}

std::atomic<bool> main_waits(false);

/* Leaves SIGTERM to a new thread, which says R once the calling one, that of
   the message loops, waits in the kernel. It sets main_waits right before. */
void leaveSignalToAnother()
{
	sigset_t term;
	sigemptyset(&term);
	sigaddset(&term, SIGTERM);
	pthread_sigmask(SIG_BLOCK, &term, NULL);
	pthread_t other;
	if (pthread_create(&other, NULL, [](void *) -> void * {
			sigset_t term;
			sigemptyset(&term);
			sigaddset(&term, SIGTERM);
			pthread_sigmask(SIG_UNBLOCK, &term, NULL);
			await(main_waits);
			awaitAsleep(getpid());
			say('R');
			while (true)
				pause();
			return NULL;
		}, NULL) != 0)
		_exit(98);
}

}

TEST_CASE("a signal ends the program on the thread of the message loops", "[stopsignal]")
{
	const Result term = run(looping, SIGTERM);
	CHECK(term.said == "RE");
	CHECK(term.code == 5);
	const Result interrupt = run(looping, SIGINT);
	CHECK(interrupt.said == "RE");
	CHECK(interrupt.code == 5);
}

TEST_CASE("a signal another thread takes wakes the message loop", "[stopsignal]")
{
	const Result r = run([]() {
		stopsignal::install(end, late, none());
		stopsignal::ready();
		leaveSignalToAnother();
		main_waits = true;
		loop();
	}, SIGTERM);
	CHECK(r.said == "RE");
	CHECK(r.code == 5);
}

TEST_CASE("a second signal and a checkpoint inside the teardown begin no second one", "[stopsignal]")
{
	const Result r = run([]() {
		stopsignal::install(endNested, late, none());
		stopsignal::ready();
		say('R');
		loop();
	}, SIGTERM);
	CHECK(r.said == "REn");
	CHECK(r.code == 5);
}

TEST_CASE("no other thread runs the teardown at a checkpoint", "[stopsignal]")
{
	const Result r = run([]() {
		stopsignal::install(end, late, none());
		stopsignal::ready();
		raise(SIGTERM);
		pthread_t other;
		pthread_create(&other, NULL, [](void *) -> void * {
			stopsignal::checkpoint();
			say(stopsignal::pending() ? 'p' : '-');
			say(stopsignal::wakeFd() == -1 ? 'w' : '-');
			return NULL;
		}, NULL);
		pthread_join(other, NULL);
		stopsignal::checkpoint();
	});
	CHECK(r.said == "pwE");
	CHECK(r.code == 5);
}

TEST_CASE("without a checkpoint in time the watching thread stops the program beside it", "[stopsignal]")
{
	const Result r = run([]() {
		stopsignal::install(end, late, limits(200, 20000, 20000));
		stopsignal::ready();
		say('R');
		nap(10000);
	}, SIGTERM);
	CHECK(r.said == "RL");
	CHECK(r.code == 0);
	CHECK(r.took >= 200);
	CHECK(r.took < 5000);
}

TEST_CASE("a checkpoint after the watching thread took over waits for the end", "[stopsignal]")
{
	SECTION("a checkpoint")
	{
		const Result r = run([]() {
			stopsignal::install(end, lateSlow, limits(100, 20000, 20000));
			stopsignal::ready();
			say('R');
			await(late_begun);
			asked = true;
			stopsignal::checkpoint();
			say('x');
		}, SIGTERM);
		CHECK(r.said == "RLd");
		CHECK(r.code == 0);
	}
	SECTION("a teardown of its own")
	{
		const Result r = run([]() {
			stopsignal::install(end, lateSlow, limits(100, 20000, 20000));
			stopsignal::ready();
			say('R');
			await(late_begun);
			asked = true;
			stopsignal::begin();
			say('x');
		}, SIGTERM);
		CHECK(r.said == "RLd");
		CHECK(r.code == 0);
	}
}

TEST_CASE("a client script begins no second teardown beside the one after a signal", "[stopsignal]")
{
	const Result r = run([]() {
		stopsignal::install(end, lateSlow, none());
		stopsignal::ready();
		pthread_t script;
		if (pthread_create(&script, NULL, [](void *) -> void * {
				stopsignal::Guest guest;
				guest_in = true;
				await(late_begun);
				asked = true;
				stopsignal::begin();
				say('x');
				return NULL;
			}, NULL) != 0)
			_exit(98);
		await(guest_in);
		say('R');
		loop();
	}, SIGTERM);
	CHECK(r.said == "RLd");
	CHECK(r.code == 0);
}

TEST_CASE("a teardown that hangs ends with the process", "[stopsignal]")
{
	SECTION("beside the message loop")
	{
		const Result r = run([]() {
			stopsignal::install(end, lateStuck, limits(1, 20000, 1500));
			stopsignal::ready();
			say('R');
			nap(10000);
		}, SIGTERM);
		CHECK(r.said == "RL");
		CHECK(r.code == 0);
		CHECK(r.took >= 1500);
		CHECK(r.took < 5000);
	}
	SECTION("on its thread")
	{
		const Result r = run([]() {
			stopsignal::install(lateStuck, late, limits(20000, 20000, 1500));
			stopsignal::ready();
			say('R');
			loop();
		}, SIGTERM);
		CHECK(r.said == "RL");
		CHECK(r.code == 0);
		CHECK(r.took >= 1500);
		CHECK(r.took < 5000);
	}
}

TEST_CASE("a signal during the start", "[stopsignal]")
{
	SECTION("waits for the objects the teardown needs")
	{
		const Result r = run([]() {
			/* The time for a checkpoint counts from the signal on and is
			   over before ready(), which serves the signal at once. */
			stopsignal::install(end, late, limits(1, 20000, 20000));
			say('R');
			awaitSignal();
			nap(100);
			stopsignal::checkpoint();
			say(stopsignal::pending() ? 'p' : '-');
			say(stopsignal::wakeFd() == -1 ? 'w' : '-');
			stopsignal::ready();
			say('x');
		}, SIGTERM);
		CHECK(r.said == "RpwE");
		CHECK(r.code == 5);
	}
	SECTION("ends a start that takes too long, without a teardown")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(1, 200, 20000));
			say('R');
			nap(10000);
		}, SIGTERM);
		CHECK(r.said == "R");
		CHECK(r.code == 0);
		CHECK(r.took >= 200);
		CHECK(r.took < 5000);
	}
}

namespace
{
void *guestLetIn(void *)
{
	say('g');
	asked = true;
	stopsignal::Guest guest;
	say('i');
	return NULL;
}

void *guestThatStays(void *)
{
	stopsignal::Guest guest;
	guest_in = true;
	while (true)
		pause();
	return NULL;
}

void *guestThatEnds(void *)
{
	stopsignal::Guest guest;
	return NULL;
}

// h when it is done, o once it is let out
void *guestUntilTold(void *)
{
	{
		stopsignal::Guest guest;
		guest_in = true;
		await(guest_may_go);
		say('h');
		asked = true;
	}
	say('o');
	return NULL;
}

pthread_t start(void *(*body)(void *))
{
	pthread_t thread;
	if (pthread_create(&thread, NULL, body, NULL) != 0)
		_exit(98);
	return thread;
}

// It is done, and has had the time to leave.
void guestWantsOut()
{
	guest_may_go = true;
	await(asked);
	nap(100);
}

void sayBeside()
{
	say(stopsignal::beside() ? 'b' : '-');
}
}

TEST_CASE("while another thread uses the GUI the program is stopped beside it", "[stopsignal]")
{
	SECTION("a client script runs")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(guestThatStays);
			await(guest_in);
			pthread_join(start(guestThatEnds), NULL);
			say('R');
			loop();
		}, SIGTERM);
		CHECK(r.said == "Rl");
		CHECK(r.code == 0);
	}
	SECTION("it has ended")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			pthread_join(start(guestThatEnds), NULL);
			say('R');
			loop();
		}, SIGTERM);
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
	}
	SECTION("none begins once a teardown has")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			pthread_t other;
			pthread_create(&other, NULL, guestLetIn, NULL);
			await(asked);
			nap(100);
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "g-");
		CHECK(r.code == 7);
	}
	SECTION("one before a teardown is let in, also without install()")
	{
		const Result r = run([]() {
			pthread_t other;
			pthread_create(&other, NULL, guestLetIn, NULL);
			pthread_join(other, NULL);
			stopsignal::install(end, late, none());
			stopsignal::ready();
			pthread_create(&other, NULL, guestLetIn, NULL);
			pthread_join(other, NULL);
			_exit(7);
		});
		CHECK(r.said == "gigi");
		CHECK(r.code == 7);
	}
	SECTION("none is let in between the signal and the teardown")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			raise(SIGTERM);
			start(guestLetIn);
			await(asked);
			nap(100);
			stopsignal::checkpoint();
		});
		CHECK(r.said == "gE");
		CHECK(r.code == 5);
	}
	SECTION("none leaves once a teardown has begun")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(guestUntilTold);
			await(guest_in);
			stopsignal::begin();
			guestWantsOut();
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "hb");
		CHECK(r.code == 7);
	}
	SECTION("nor between the signal and the teardown")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(guestUntilTold);
			await(guest_in);
			raise(SIGTERM);
			guestWantsOut();
			stopsignal::checkpoint();
		});
		CHECK(r.said == "hl");
		CHECK(r.code == 0);
	}
	SECTION("it leaves where the program goes on after the teardown")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			const pthread_t other = start(guestUntilTold);
			await(guest_in);
			stopsignal::begin();
			guestWantsOut();
			{
				stopsignal::Critical writing;
				nap(100);
				say('w');
			}
			pthread_join(other, NULL);
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "hwo-");
		CHECK(r.code == 7);
	}
	SECTION("it leaves after a teardown of its own that the program goes on after")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			pthread_join(start([](void *) -> void * {
				{
					stopsignal::Guest guest;
					stopsignal::begin();
					stopsignal::Critical writing;
					say('w');
				}
				say('o');
				return NULL;
			}), NULL);
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "wo-");
		CHECK(r.code == 7);
	}
	SECTION("the thread that takes the program down comes and goes as it likes")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			pthread_join(start([](void *) -> void * {
				{
					stopsignal::Guest guest;
					stopsignal::begin();
				}
				say('o');
				stopsignal::Guest another;
				say('i');
				return NULL;
			}), NULL);
			// as it was when that teardown began
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "oib");
		CHECK(r.code == 7);
	}
	SECTION("cancelled while it is kept, it ends once it is let out")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			const pthread_t other = start(guestUntilTold);
			await(guest_in);
			stopsignal::begin();
			guestWantsOut();
			pthread_cancel(other);
			nap(100);
			sayBeside();
			{
				stopsignal::Critical writing;
			}
			void *how = NULL;
			pthread_join(other, &how);
			say(how == PTHREAD_CANCELED ? 'c' : '?');
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "hbc-");
		CHECK(r.code == 7);
	}
	SECTION("the thread of the message loops is none")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::Guest guest;
			sayBeside();
			say('R');
			loop();
		}, SIGTERM);
		CHECK(r.said == "-RE");
		CHECK(r.code == 5);
	}
	SECTION("nor is that thread kept in a teardown of its own")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			{
				stopsignal::Guest guest;
				stopsignal::begin();
			}
			stopsignal::Guest another;
			say('x');
			_exit(7);
		});
		CHECK(r.said == "x");
		CHECK(r.code == 7);
	}
}

TEST_CASE("a teardown is told whether it runs beside another thread in the GUI", "[stopsignal]")
{
	SECTION("on the thread of the message loops, for as long as there is a guest")
	{
		const Result r = run([]() {
			sayBeside();
			stopsignal::install(end, late, none());
			sayBeside();
			stopsignal::ready();
			const pthread_t other = start(guestUntilTold);
			await(guest_in);
			sayBeside();
			guest_may_go = true;
			pthread_join(other, NULL);
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "--bho-");
		CHECK(r.code == 7);
	}
	SECTION("on any other thread")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			pthread_join(start([](void *) -> void * {
				sayBeside();
				stopsignal::begin();
				sayBeside();
				return NULL;
			}), NULL);
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "bb-");
		CHECK(r.code == 7);
	}
	SECTION("and which of the two threads it is on")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			say(stopsignal::onLoopThread() ? 'm' : '?');
			pthread_join(start([](void *) -> void * {
				say(stopsignal::onLoopThread() ? '?' : 'o');
				return NULL;
			}), NULL);
			_exit(7);
		});
		CHECK(r.said == "mo");
		CHECK(r.code == 7);
	}
}

namespace
{
// t at its end, which is that of the process
void *takesDown(void *)
{
	stopsignal::begin();
	asked = true;
	nap(200);
	say('t');
	_exit(7);
	return NULL;
}

// w at its end, after which the program goes on
void *takesDownAndGoesOn(void *)
{
	stopsignal::begin();
	asked = true;
	stopsignal::Critical writing;
	nap(200);
	say('w');
	return NULL;
}

void *takesDownForever(void *)
{
	stopsignal::begin();
	asked = true;
	while (true)
		pause();
	return NULL;
}
}

TEST_CASE("the message loops stand still while another thread takes the program down", "[stopsignal]")
{
	SECTION("until the process ends")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(takesDown);
			await(asked);
			stopsignal::checkpoint();
			say('x');
		});
		CHECK(r.said == "t");
		CHECK(r.code == 7);
	}
	SECTION("or goes on")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(takesDownAndGoesOn);
			await(asked);
			stopsignal::checkpoint();
			say('g');
			_exit(7);
		});
		CHECK(r.said == "wg");
		CHECK(r.code == 7);
	}
	SECTION("also after one of their own")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
			}
			start(takesDown);
			await(asked);
			stopsignal::checkpoint();
			say('x');
		});
		CHECK(r.said == "t");
		CHECK(r.code == 7);
	}
	SECTION("once, and no longer than a teardown may take")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(20000, 20000, 1000));
			stopsignal::ready();
			start(takesDownForever);
			await(asked);
			const long long begun = nowMs();
			stopsignal::checkpoint();
			say(nowMs() - begun >= 1000 ? 'g' : '-');
			for (int i = 0; i < 20; i++)
				stopsignal::checkpoint();
			say(nowMs() - begun < 10000 ? 'g' : '-');
			_exit(7);
		});
		CHECK(r.said == "gg");
		CHECK(r.code == 7);
	}
	SECTION("for as long again in the next one")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(20000, 20000, 1000));
			stopsignal::ready();
			for (int i = 0; i < 2; i++)
			{
				asked = false;
				start([](void *) -> void * {
					stopsignal::begin();
					asked = true;
					stopsignal::Critical writing;
					nap(700);
					say('w');
					return NULL;
				});
				await(asked);
				stopsignal::checkpoint();
				say('g');
			}
			_exit(7);
		});
		CHECK(r.said == "wgwg");
		CHECK(r.code == 7);
	}
	SECTION("also where the one before took longer")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(20000, 20000, 500));
			stopsignal::ready();
			start([](void *) -> void * {
				stopsignal::begin();
				asked = true;
				{
					stopsignal::Critical writing;
					await(guest_may_go);
					say('w');
				}
				stopsignal::begin();
				guest_in = true;
				stopsignal::Critical writing;
				nap(200);
				say('w');
				return NULL;
			});
			await(asked);
			stopsignal::checkpoint();
			say('g');
			guest_may_go = true;
			await(guest_in);
			stopsignal::checkpoint();
			say('g');
			_exit(7);
		});
		CHECK(r.said == "gwwg");
		CHECK(r.code == 7);
	}
}

namespace
{
void sayPlays()
{
	say('0' + stopsignal::playsBeside());
	say(stopsignal::playsHere() ? 'h' : '-');
}

void *playUntilTold(void *)
{
	stopsignal::Guest play(stopsignal::Guest::Play);
	guest_in = true;
	await(guest_may_go);
	return NULL;
}
}

TEST_CASE("a teardown knows the plays of scripts", "[stopsignal]")
{
	SECTION("on other threads, for as long as they last")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			sayPlays();
			const pthread_t other = start(playUntilTold);
			await(guest_in);
			sayPlays();
			guest_may_go = true;
			pthread_join(other, NULL);
			sayPlays();
			_exit(7);
		});
		CHECK(r.said == "0-1-0-");
		CHECK(r.code == 7);
	}
	SECTION("a script that plays nothing is none")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(guestUntilTold);
			await(guest_in);
			sayPlays();
			_exit(7);
		});
		CHECK(r.said == "0-");
		CHECK(r.code == 7);
	}
	SECTION("on the thread that asks they are its own")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(playUntilTold);
			await(guest_in);
			pthread_join(start([](void *) -> void * {
				{
					stopsignal::Guest play(stopsignal::Guest::Play);
					sayPlays();
				}
				sayPlays();
				return NULL;
			}), NULL);
			_exit(7);
		});
		CHECK(r.said == "1h1-");
		CHECK(r.code == 7);
	}
	SECTION("that of the message loops is counted for no other")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			{
				stopsignal::Guest play(stopsignal::Guest::Play);
				sayPlays();
				pthread_join(start([](void *) -> void * {
					sayPlays();
					return NULL;
				}), NULL);
			}
			sayPlays();
			_exit(7);
		});
		CHECK(r.said == "0h0-0-");
		CHECK(r.code == 7);
	}
	SECTION("one that comes while it is at work is not let in, and not waited for")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			start([](void *) -> void * {
				asked = true;
				stopsignal::Guest play(stopsignal::Guest::Play);
				say('x');
				return NULL;
			});
			await(asked);
			nap(100);
			sayPlays();
			_exit(7);
		});
		CHECK(r.said == "0-");
		CHECK(r.code == 7);
	}
	SECTION("one that ended is not waited for, though its thread is kept")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start([](void *) -> void * {
				playUntilTold(NULL);
				say('x');
				return NULL;
			});
			await(guest_in);
			stopsignal::begin();
			sayPlays();
			guest_may_go = true;
			nap(100);
			sayPlays();
			sayBeside();
			_exit(7);
		});
		CHECK(r.said == "1-0-b");
		CHECK(r.code == 7);
	}
}

TEST_CASE("one thread takes the program down, not two side by side", "[stopsignal]")
{
	SECTION("that of the message loops is second")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(takesDown);
			await(asked);
			stopsignal::begin();
			say('x');
		});
		CHECK(r.said == "t");
		CHECK(r.code == 7);
	}
	SECTION("a client script is second")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			start([](void *) -> void * {
				asked = true;
				stopsignal::begin();
				say('x');
				return NULL;
			});
			await(asked);
			nap(200);
			_exit(7);
		});
		CHECK(r.said == "");
		CHECK(r.code == 7);
	}
	SECTION("the second begins where the program goes on after the first")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(takesDownAndGoesOn);
			await(asked);
			stopsignal::begin();
			say(stopsignal::ending() ? 'b' : '-');
			// its own: it does not stand in its way
			stopsignal::begin();
			stopsignal::checkpoint();
			say('g');
			_exit(7);
		});
		CHECK(r.said == "wbg");
		CHECK(r.code == 7);
	}
}

TEST_CASE("a teardown without a signal goes on to its own end", "[stopsignal]")
{
	SECTION("a signal begins no second one")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(50, 50, 20000));
			stopsignal::ready();
			stopsignal::begin();
			say(stopsignal::wakeFd() == -1 ? 'w' : '-');
			say('R');
			awaitSignal();
			nap(200);
			stopsignal::checkpoint();
			stopsignal::begin();
			say(stopsignal::pending() ? 'p' : '-');
			_exit(7);
		}, SIGTERM);
		CHECK(r.said == "wRp");
		CHECK(r.code == 7);
	}
	SECTION("it is ended when it takes too long after the signal")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(50, 50, 300));
			stopsignal::ready();
			stopsignal::begin();
			say('R');
			nap(10000);
			_exit(7);
		}, SIGTERM);
		CHECK(r.said == "R");
		CHECK(r.code == 0);
		CHECK(r.took >= 300);
		CHECK(r.took < 5000);
	}
}

TEST_CASE("a write that must not be cut short ends a teardown, and the program can go on", "[stopsignal]")
{
	SECTION("a signal before it ends the process ahead of it")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			raise(SIGTERM);
			say('b');
			stopsignal::Critical writing;
			say('x');
		});
		CHECK(r.said == "b");
		CHECK(r.code == 0);
	}
	SECTION("a signal during it ends the process after it")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(50, 50, 100));
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
				say('R');
				awaitSignal();
				nap(300);
				say('w');
			}
			say('x');
		}, SIGTERM);
		CHECK(r.said == "Rw");
		CHECK(r.code == 0);
		CHECK(r.took >= 300);
		CHECK(r.took < 5000);
	}
	SECTION("one that is never destroyed keeps a signal off to the end")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(50, 50, 100));
			stopsignal::ready();
			stopsignal::begin();
			stopsignal::Critical *writing = new stopsignal::Critical;
			say('R');
			awaitSignal();
			nap(300);
			stopsignal::checkpoint();
			say(writing ? 'w' : '-');
			_exit(7);
		}, SIGTERM);
		CHECK(r.said == "Rw");
		CHECK(r.code == 7);
	}
	SECTION("a signal after it ends the process at once, without a teardown")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
			}
			stopsignal::checkpoint();
			say(stopsignal::wakeFd() == -1 ? '-' : 'w');
			say('R');
			nap(10000);
			say('x');
		}, SIGTERM);
		CHECK(r.said == "wR");
		CHECK(r.code == 0);
		CHECK(r.took < 5000);
	}
	SECTION("a client script waits for its end and is let in then")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			pthread_t script;
			{
				stopsignal::Critical writing;
				if (pthread_create(&script, NULL, guestLetIn, NULL) != 0)
					_exit(98);
				await(asked);
				nap(100);
				say('w');
			}
			pthread_join(script, NULL);
			_exit(7);
		});
		CHECK(r.said == "gwi");
		CHECK(r.code == 7);
	}
	SECTION("the next teardown has its time limit again")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(50, 50, 300));
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
			}
			stopsignal::begin();
			say('R');
			nap(10000);
			_exit(7);
		}, SIGTERM);
		CHECK(r.said == "R");
		CHECK(r.code == 0);
		CHECK(r.took >= 300);
		CHECK(r.took < 5000);
	}
	SECTION("outside a teardown it leaves the program as it is")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			{
				stopsignal::Critical writing;
			}
			say('R');
			loop();
		}, SIGTERM);
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
	}
}

TEST_CASE("without the watching thread the checkpoints still see to a signal", "[stopsignal]")
{
	SECTION("in the message loop")
	{
		const Result r = run([]() {
			noFurtherThread();
			looping();
		}, SIGTERM);
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
	}
	SECTION("after a write that must not be cut short")
	{
		const Result r = run([]() {
			noFurtherThread();
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
			}
			say('R');
			awaitSignal();
			stopsignal::checkpoint();
			say('x');
		}, SIGTERM);
		CHECK(r.said == "R");
		CHECK(r.code == 0);
	}
	SECTION("in the message loop the program went on with after it")
	{
		const Result r = run([]() {
			noFurtherThread();
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
			}
			say('R');
			loop();
		}, SIGTERM);
		CHECK(r.said == "R");
		CHECK(r.code == 0);
	}
	SECTION("ahead of the next teardown")
	{
		const Result r = run([]() {
			noFurtherThread();
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			{
				stopsignal::Critical writing;
			}
			say('R');
			awaitSignal();
			stopsignal::begin();
			say('x');
		}, SIGTERM);
		CHECK(r.said == "R");
		CHECK(r.code == 0);
	}
}

TEST_CASE("without a thread for the teardown beside the message loop the program still ends", "[stopsignal]")
{
	SECTION("in time")
	{
		const Result r = run([]() {
			stopsignal::install(end, lateStuck, limits(1, 20000, 1500));
			noFurtherThread();
			stopsignal::ready();
			say('R');
			nap(10000);
		}, SIGTERM);
		CHECK(r.code == 0);
		CHECK(r.took >= 1500);
		CHECK(r.took < 5000);
	}
	SECTION("at a checkpoint that comes late")
	{
		const Result r = run([]() {
			stopsignal::install(end, end, limits(1, 20000, 20000));
			noFurtherThread();
			stopsignal::ready();
			say('R');
			awaitSignal();
			nap(200);
			loop();
		}, SIGTERM);
		CHECK(r.code == 5);
		CHECK(r.took < 5000);
	}
	SECTION("beside it, once there is a thread again")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, limits(1, 20000, 20000));
			noFurtherThread();
			stopsignal::ready();
			say('R');
			awaitSignal();
			nap(200);
			threadsAgain();
			nap(10000);
		}, SIGTERM);
		CHECK(r.said == "RL");
		CHECK(r.code == 0);
		CHECK(r.took < 5000);
	}
}

TEST_CASE("a signal to a child that has not started its program yet stays with the child", "[stopsignal]")
{
	SECTION("fork")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			const pid_t child = fork();
			if (child == 0)
			{
				kill(getpid(), SIGTERM);
				_exit(9);
			}
			int status = 0;
			waitpid(child, &status, 0);
			say(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM ? 'c' : '-');
			say(stopsignal::pending() ? '-' : 'q');
			raise(SIGTERM);
			stopsignal::checkpoint();
		});
		CHECK(r.said == "cqE");
		CHECK(r.code == 5);
	}
	SECTION("vfork")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			const pid_t child = vfork();
			if (child == 0)
			{
				kill(getpid(), SIGTERM);
				_exit(9);
			}
			int status = 0;
			waitpid(child, &status, 0);
			say(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM ? 'c' : '-');
			say(stopsignal::pending() ? '-' : 'q');
			raise(SIGTERM);
			stopsignal::checkpoint();
		});
		CHECK(r.said == "cqE");
		CHECK(r.code == 5);
	}
}

TEST_CASE("a thread is told when the program is on its way out", "[stopsignal]")
{
	SECTION("in a teardown without a signal, until the program goes on after it")
	{
		const Result r = run([]() {
			say(stopsignal::ending() ? 'y' : 'n');
			stopsignal::install(end, late, none());
			say(stopsignal::ending() ? 'y' : 'n');
			stopsignal::ready();
			say(stopsignal::ending() ? 'y' : 'n');
			stopsignal::begin();
			say(stopsignal::ending() ? 'y' : 'n');
			{
				stopsignal::Critical write;
				say(stopsignal::ending() ? 'y' : 'n');
			}
			say(stopsignal::ending() ? 'y' : 'n');
			_exit(7);
		});
		CHECK(r.said == "nnnyyn");
		CHECK(r.code == 7);
	}
	SECTION("from the signal on, ahead of the teardown")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			raise(SIGTERM);
			say(stopsignal::ending() ? 'y' : 'n');
			_exit(7);
		});
		CHECK(r.said == "y");
		CHECK(r.code == 7);
	}
}

TEST_CASE("before the process image is replaced no signal is lost", "[stopsignal]")
{
	SECTION("one that came is told")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			raise(SIGINT);
			say(stopsignal::release() ? 'y' : '-');
			_exit(7);
		});
		CHECK(r.said == "y");
		CHECK(r.code == 7);
	}
	SECTION("one that comes later ends the process")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			stopsignal::begin();
			say(stopsignal::release() ? '-' : 'n');
			say('R');
			nap(10000);
		}, SIGTERM);
		CHECK(r.said == "nR");
		CHECK(r.code == -SIGTERM);
	}
}

namespace
{
sem_t gate;
}

TEST_CASE("the wait for a semaphore gives way to a stop", "[stopsignal]")
{
	SECTION("a signal ends it")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			sem_init(&gate, 0, 0);
			say('R');
			stopsignal::waitFor(&gate);
			say('x');
		}, SIGTERM);
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
	}
	SECTION("a post ends it, once for each")
	{
		// Without install(), as in a program that takes no signals.
		REQUIRE(sem_init(&gate, 0, 1) == 0);
		stopsignal::waitFor(&gate);
		int left = -1;
		REQUIRE(sem_getvalue(&gate, &left) == 0);
		CHECK(left == 0);
		pthread_t other;
		REQUIRE(pthread_create(&other, NULL, [](void *) -> void * {
			nap(50);
			sem_post(&gate);
			return NULL;
		}, NULL) == 0);
		stopsignal::waitFor(&gate);
		REQUIRE(sem_getvalue(&gate, &left) == 0);
		CHECK(left == 0);
		pthread_join(other, NULL);
		sem_destroy(&gate);
	}
}

namespace
{
CRCInput *input;
std::atomic<int> script_tid(0);

void readLong()
{
	neutrino_msg_t msg = 0;
	neutrino_msg_data_t data = 0;
	input->getMsg_ms(&msg, &data, 10000);
	say(msg == CRCInput::RC_timeout ? 't' : 'm');
}

const int kNobody = -1;
std::atomic<int> turn(kNobody);

/* A guest of this kind says what it gets, each time it is its turn: l where it
   is asked to leave, m for another message, . once there is none left. */
template <stopsignal::Guest::Kind kind> void *reads(void *)
{
	stopsignal::Guest guest(kind);
	while (true)
	{
		while (turn != kind)
			nap(1);
		neutrino_msg_t msg = 0;
		neutrino_msg_data_t data = 0;
		while (msg != CRCInput::RC_timeout)
		{
			input->getMsg_ms(&msg, &data, 50);
			say(msg == NeutrinoMessages::LEAVE_ALL ? 'l' : msg == NeutrinoMessages::SHOW_INFOBAR ? 'm' : '.');
		}
		turn = kNobody;
	}
	return NULL;
}

/* One that was put first, one sent with each priority, and another message. */
void letRead(stopsignal::Guest::Kind kind, neutrino_msg_data_t data)
{
	input->putMsgBack(NeutrinoMessages::LEAVE_ALL, data);
	input->postMsg(NeutrinoMessages::LEAVE_ALL, data);
	input->postMsg(NeutrinoMessages::LEAVE_ALL, data, false);
	input->postMsg(NeutrinoMessages::SHOW_INFOBAR, 0);
	turn = kind;
	while (turn != kNobody)
		nap(1);
}
}

TEST_CASE("the input loop is left for a stop, and only by the thread it belongs to", "[stopsignal][rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	input = &rc;

	SECTION("its thread waits for input")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			say('R');
			readLong();
		}, SIGTERM);
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
		CHECK(r.took < 5000);
	}
	SECTION("its thread waits, and another one takes the signal")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			leaveSignalToAnother();
			main_waits = true;
			readLong();
		}, SIGTERM);
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
		CHECK(r.took < 5000);
	}
	SECTION("the signal came before it waits")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			raise(SIGTERM);
			say('R');
			readLong();
		});
		CHECK(r.said == "RE");
		CHECK(r.code == 5);
	}
	SECTION("another thread waits on, and gets its message")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			pthread_t script;
			pthread_create(&script, NULL, [](void *) -> void * {
				neutrino_msg_t msg = 0;
				neutrino_msg_data_t data = 0;
				say('s');
				script_tid = syscall(SYS_gettid);
				input->getMsg_ms(&msg, &data, 10000);
				say(msg == NeutrinoMessages::SHOW_INFOBAR ? 'm' : '-');
				return NULL;
			}, NULL);
			while (!script_tid)
				nap(1);
			awaitAsleep(script_tid);
			pthread_kill(script, SIGTERM);
			awaitSignal();
			nap(50);
			say(stopsignal::pending() ? 'p' : '-');
			input->postMsg(NeutrinoMessages::SHOW_INFOBAR, 0);
			pthread_join(script, NULL);
			stopsignal::checkpoint();
		});
		CHECK(r.said == "spmE");
		CHECK(r.code == 5);
	}
	SECTION("its thread gets no message any more once another takes the program down")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start([](void *) -> void * {
				await(main_waits);
				awaitAsleep(getpid());
				stopsignal::begin();
				input->postMsg(NeutrinoMessages::SHOW_INFOBAR, 0);
				nap(200);
				say('d');
				_exit(7);
				return NULL;
			});
			main_waits = true;
			readLong();
		});
		CHECK(r.said == "d");
		CHECK(r.code == 7);
	}
	SECTION("nor one that was put first")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			input->postMsgFirst(NeutrinoMessages::SHOW_INFOBAR, 0);
			start(takesDown);
			await(asked);
			readLong();
		});
		CHECK(r.said == "t");
		CHECK(r.code == 7);
	}
	SECTION("a teardown asks the thread a script plays on to leave, and no other")
	{
		const Result r = run([]() {
			stopsignal::install(end, late, none());
			stopsignal::ready();
			start(reads<stopsignal::Guest::Script>);
			start(reads<stopsignal::Guest::Play>);
			letRead(stopsignal::Guest::Script, 1);
			letRead(stopsignal::Guest::Play, 1);
			stopsignal::begin();
			letRead(stopsignal::Guest::Script, 1);
			letRead(stopsignal::Guest::Play, 1);
			// without data it is no request of a teardown
			letRead(stopsignal::Guest::Script, 0);
			_exit(7);
		});
		CHECK(r.said == "m.llml.m.llml.llml.");
		CHECK(r.code == 7);
	}
	input = NULL;
}
