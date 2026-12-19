/*
 * test_lockwait.cpp - a lock waited for only for a time and while a flag holds
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, lock wait, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases take the lock on a thread of their own until a set moment and
 * let LockWait wait for it on the case's thread. No case depends on how
 * long a thread takes to get going: the moments are on the clock LockWait
 * reads, and a bound on a duration is wide.
 */

#include "support/catch.hpp"

#include <driver/lockwait.h>

#include <pthread.h>
#include <unistd.h>

namespace
{

/* Has the lock when its constructor returns and gives it back at free_at on
   the monotonic clock, or when it ends. */
struct Holder
{
	OpenThreads::Mutex &mutex;
	const int64_t free_at;
	std::atomic<bool> has;
	std::atomic<bool> let_go;
	pthread_t thread;

	Holder(OpenThreads::Mutex &m, int64_t at) : mutex(m), free_at(at), has(false), let_go(false)
	{
		REQUIRE(pthread_create(&thread, NULL, entry, this) == 0);
		while (!has)
			usleep(1000);
	}
	~Holder()
	{
		let_go = true;
		pthread_join(thread, NULL);
	}
	static void *entry(void *self)
	{
		Holder *h = static_cast<Holder *>(self);
		h->mutex.lock();
		h->has = true;
		while (!h->let_go && time_monotonic_ms() < h->free_at)
			usleep(2000);
		h->mutex.unlock();
		return NULL;
	}
};

// Longer than any case waits: such a holder is ended by its case.
const int64_t kHoldsOn = 20000;

// Whether another thread gets the lock now.
struct Probe
{
	OpenThreads::Mutex &mutex;
	bool got;

	explicit Probe(OpenThreads::Mutex &m) : mutex(m), got(false) {}
	static void *entry(void *self)
	{
		Probe *p = static_cast<Probe *>(self);
		p->got = p->mutex.trylock() == 0;
		if (p->got)
			p->mutex.unlock();
		return NULL;
	}
};

bool isFree(OpenThreads::Mutex &m)
{
	Probe p(m);
	pthread_t thread;
	REQUIRE(pthread_create(&thread, NULL, Probe::entry, &p) == 0);
	pthread_join(thread, NULL);
	return p.got;
}

}

TEST_CASE("a free lock is had at once and given back at the end", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	{
		LockWait w(m, running, time_monotonic_ms() + kHoldsOn, 500);
		REQUIRE(w.Held());
		REQUIRE_FALSE(isFree(m));
	}
	REQUIRE(isFree(m));
}

TEST_CASE("a lock that comes free in time is had", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	const int64_t start = time_monotonic_ms();
	Holder other(m, start + 150);
	LockWait w(m, running, start + kHoldsOn, 500);
	REQUIRE(w.Held());
	// not before the holder gave it back
	REQUIRE(time_monotonic_ms() >= start + 150);
}

TEST_CASE("a lock that stays taken is not waited for past the time", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	const int64_t start = time_monotonic_ms();
	Holder other(m, start + kHoldsOn);
	{
		LockWait w(m, running, start + 300, 0);
		REQUIRE_FALSE(w.Held());
	}
	const int64_t took = time_monotonic_ms() - start;
	REQUIRE(took >= 300);
	REQUIRE(took < kHoldsOn / 2);
}

TEST_CASE("a lock that comes free with too little time left is given back", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	const int64_t start = time_monotonic_ms();
	{
		// free 400 ms into a time of 600: less than the 500 asked for is left
		Holder other(m, start + 400);
		LockWait w(m, running, start + 600, 500);
		REQUIRE_FALSE(w.Held());
		REQUIRE(time_monotonic_ms() >= start + 400);
	}
	REQUIRE(isFree(m));
}

TEST_CASE("a free lock is not had with less time than asked for", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	{
		LockWait w(m, running, time_monotonic_ms() + 100, 500);
		REQUIRE_FALSE(w.Held());
	}
	REQUIRE(isFree(m));
}

TEST_CASE("a free lock is not had with the time past", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	{
		LockWait w(m, running, time_monotonic_ms() - 1, 0);
		REQUIRE_FALSE(w.Held());
	}
	REQUIRE(isFree(m));
}

TEST_CASE("a lock is not had and not waited for once the flag is down", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(false);
	{
		LockWait w(m, running, INT64_MAX, 0);
		REQUIRE_FALSE(w.Held());
	}
	REQUIRE(isFree(m));

	const int64_t start = time_monotonic_ms();
	Holder other(m, start + kHoldsOn);
	LockWait w(m, running, INT64_MAX, 0);
	REQUIRE_FALSE(w.Held());
	REQUIRE(time_monotonic_ms() - start < kHoldsOn / 2);
}

TEST_CASE("a wait for the lock ends when the flag goes down", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	struct Stop
	{
		static void *entry(void *flag)
		{
			usleep(60 * 1000);
			*static_cast<std::atomic<bool> *>(flag) = false;
			return NULL;
		}
	};
	const int64_t start = time_monotonic_ms();
	Holder other(m, start + kHoldsOn);
	pthread_t stopper;
	REQUIRE(pthread_create(&stopper, NULL, Stop::entry, &running) == 0);
	{
		LockWait w(m, running, INT64_MAX, 0);
		REQUIRE_FALSE(w.Held());
	}
	// it left with the flag, not with the holder
	REQUIRE(time_monotonic_ms() - start < kHoldsOn / 2);
	pthread_join(stopper, NULL);
}

TEST_CASE("without a time the lock is waited for until it is free", "[driver][lockwait]")
{
	OpenThreads::Mutex m;
	std::atomic<bool> running(true);
	const int64_t start = time_monotonic_ms();
	Holder other(m, start + 250);
	LockWait w(m, running, INT64_MAX, 0);
	REQUIRE(w.Held());
	REQUIRE(time_monotonic_ms() >= start + 250);
}
