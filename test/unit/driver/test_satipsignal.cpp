/*
 * test_satipsignal.cpp - how well a lent tuner receives, for its client
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, signal of a lend, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <driver/satip/satipsignal.h>

#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using namespace satip;

namespace
{

Reading reading(unsigned strength, unsigned ratio)
{
	return Reading((uint16_t) strength, (uint16_t) ratio);
}

/* A frontend and its driver: what it reads, and whether a reading is held up
   until release(). */
class Tuner
{
	public:
		Tuner() : slow(false), under_way(false), term_held(false), int_held(false) {}

		void set(const Reading &r)
		{
			std::lock_guard<std::mutex> held(lock);
			now = r;
		}
		// The next reading takes until release(). How many have begun so far.
		size_t holdUp()
		{
			std::lock_guard<std::mutex> held(lock);
			slow = true;
			return began.size();
		}
		void release()
		{
			std::lock_guard<std::mutex> held(lock);
			slow = false;
			changed.notify_all();
		}
		// Waits for the reading number n to have begun.
		bool begun(size_t n)
		{
			std::unique_lock<std::mutex> held(lock);
			return changed.wait_for(held, std::chrono::seconds(20), [&]() { return began.size() >= n; });
		}
		size_t count()
		{
			std::lock_guard<std::mutex> held(lock);
			return began.size();
		}
		bool busy()
		{
			std::lock_guard<std::mutex> held(lock);
			return under_way;
		}
		std::vector<int64_t> times()
		{
			std::lock_guard<std::mutex> held(lock);
			return began;
		}
		bool stopsHeld()
		{
			std::lock_guard<std::mutex> held(lock);
			return term_held && int_held;
		}

		static Reading read(void *self)
		{
			return static_cast<Tuner *>(self)->take();
		}

	private:
		Reading take()
		{
			std::unique_lock<std::mutex> held(lock);
			sigset_t mask;
			pthread_sigmask(SIG_SETMASK, NULL, &mask);
			term_held = sigismember(&mask, SIGTERM) == 1;
			int_held = sigismember(&mask, SIGINT) == 1;
			began.push_back(monoMs());
			under_way = true;
			changed.notify_all();
			// not for ever: a case that failed has to end as well
			changed.wait_for(held, std::chrono::seconds(40), [&]() { return !slow; });
			under_way = false;
			return now;
		}

		std::mutex lock;
		std::condition_variable changed;
		Reading now;
		bool slow, under_way, term_held, int_held;
		std::vector<int64_t> began;
};

// Waits for the gauge to tell level.
bool tells(const SignalGauge &g, unsigned level)
{
	const int64_t until = monoMs() + 20000;
	while (g.last().level != level && monoMs() < until)
		usleep(1000);
	return g.last().level == level;
}

}

TEST_CASE("strength and ratio are told in the steps of the line, rounded up", "[satipsignal]")
{
	const unsigned strengths[][2] = { { 0, 0 }, { 1, 1 }, { 257, 1 }, { 258, 2 }, { 46848, 183 }, { 55808, 218 },
					  { 65278, 254 }, { 65279, 255 }, { 65535, 255 } };
	for (const auto &c : strengths)
	{
		INFO("strength " << c[0]);
		CHECK((unsigned) signalOf(reading(c[0], 0)).level == c[1]);
		CHECK((unsigned) signalOf(reading(c[0], 0)).quality == 0);
	}
	const unsigned ratios[][2] = { { 0, 0 }, { 1, 1 }, { 4369, 1 }, { 4370, 2 }, { 51117, 12 }, { 57015, 14 },
				       { 61166, 14 }, { 61167, 15 }, { 65535, 15 } };
	for (const auto &c : ratios)
	{
		INFO("ratio " << c[0]);
		CHECK((unsigned) signalOf(reading(0, c[0])).quality == c[1]);
		CHECK((unsigned) signalOf(reading(0, c[0])).level == 0);
	}
}

TEST_CASE("a client is told no signal only where nothing is read, and more for a stronger one", "[satipsignal]")
{
	Signal before(true);
	bool none = true, rising = true, near = true;
	for (unsigned v = 0; v <= 65535; ++v)
	{
		const Signal s = signalOf(reading(v, v));
		none = none && (s.level == 0) == (v == 0) && (s.quality == 0) == (v == 0);
		rising = rising && s.level >= before.level && s.quality >= before.quality && s.quality <= 15;
		// what satipclient makes of the level
		const unsigned back = s.level * 65535u / 255;
		near = near && back >= v && back < v + 257;
		before = s;
	}
	CHECK(none);
	CHECK(rising);
	CHECK(near);
}

TEST_CASE("a frontend that reads nothing is told as a lock without a signal", "[satipsignal]")
{
	const Signal s = signalOf(Reading());
	CHECK(s.lock);
	CHECK((unsigned) s.level == 0);
	CHECK((unsigned) s.quality == 0);

	const SignalGauge g(NULL, NULL);
	CHECK(g.last().lock);
	CHECK((unsigned) g.last().level == 0);
	CHECK((unsigned) g.last().quality == 0);
}

TEST_CASE("a frontend is read at once and then a pause apart", "[satipsignal]")
{
	Tuner t;
	t.set(reading(46848, 57015));
	{
		const SignalGauge g(Tuner::read, &t, 50);
		REQUIRE(tells(g, 183));
		CHECK(g.last().lock);
		CHECK((unsigned) g.last().quality == 14);
		t.set(reading(55808, 51117));
		REQUIRE(tells(g, 218));
		CHECK((unsigned) g.last().quality == 12);
		// the values of a frontend that lost its signal go
		t.set(Reading());
		REQUIRE(tells(g, 0));
		CHECK(g.last().lock);
		CHECK((unsigned) g.last().quality == 0);
		REQUIRE(t.begun(5));
	}
	const std::vector<int64_t> at = t.times();
	for (size_t i = 1; i < at.size(); ++i)
	{
		INFO("reading " << i);
		CHECK(at[i] - at[i - 1] >= 50);
	}

	// a pause of a second where nothing else is said
	Tuner slowly;
	const SignalGauge g(Tuner::read, &slowly);
	REQUIRE(slowly.begun(1));
	const int64_t first = slowly.times()[0];
	REQUIRE(slowly.begun(2));
	CHECK(slowly.times()[1] - first >= 1000);
}

TEST_CASE("a driver that takes its time holds nobody up who asks for the last reading", "[satipsignal]")
{
	Tuner t;
	t.set(reading(46848, 57015));
	const SignalGauge g(Tuner::read, &t, 10);
	REQUIRE(tells(g, 183));

	const size_t n = t.holdUp();
	REQUIRE(t.begun(n + 1));
	t.set(reading(55808, 51117));
	// goes on as soon as it is asked for below, or else after ten seconds
	std::atomic<bool> asked(false);
	std::thread later([&]() {
		for (int i = 0; i < 1000 && !asked; ++i)
			usleep(10000);
		t.release();
	});
	const Signal s = g.last();
	const bool busy = t.busy();
	asked = true;
	later.join();
	CHECK((unsigned) s.level == 183);
	CHECK((unsigned) s.quality == 14);
	CHECK(busy);
	CHECK(tells(g, 218));
}

TEST_CASE("the end of a gauge waits for a reading under way and no other begins", "[satipsignal]")
{
	Tuner t;
	t.holdUp();
	std::unique_ptr<SignalGauge> g(new SignalGauge(Tuner::read, &t, 10));
	REQUIRE(t.begun(1));

	std::atomic<bool> ended(false);
	std::thread end([&]() {
		g.reset();
		ended = true;
	});
	usleep(100000);
	CHECK_FALSE(ended);
	t.release();
	end.join();
	CHECK_FALSE(t.busy());

	const size_t n = t.count();
	usleep(100000);
	CHECK(t.count() == n);

	// one that waits for its next reading ends without it
	Tuner other;
	const int64_t before = monoMs();
	{
		const SignalGauge waits(Tuner::read, &other, 60000);
		REQUIRE(other.begun(1));
	}
	CHECK(other.count() == 1);
	CHECK(monoMs() - before < 30000);
}

TEST_CASE("the signals that end the program do not come to the thread that reads", "[satipsignal]")
{
	sigset_t before, after;
	pthread_sigmask(SIG_SETMASK, NULL, &before);
	Tuner t;
	{
		const SignalGauge g(Tuner::read, &t, 10);
		REQUIRE(t.begun(1));
	}
	pthread_sigmask(SIG_SETMASK, NULL, &after);
	CHECK(t.stopsHeld());
	const int all[] = { SIGTERM, SIGINT };
	for (int s : all)
		CHECK(sigismember(&before, s) == sigismember(&after, s));
}
