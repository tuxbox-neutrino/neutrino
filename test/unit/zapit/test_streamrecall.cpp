/*
 * test_streamrecall.cpp - zapit's wait for the streams on a frontend to end
 *
 * Copyright (C) 2026 Tuxbox-Project (stream recall, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The streams are a model here: each frontend has a number of readers, and
 * each of them lets go at a time of its own, on a clock that only the wait
 * itself moves.
 */

#include "support/catch.hpp"

#include <zapit/streamrecall.h>

#include <map>
#include <vector>

namespace
{

int fe_a;
int fe_b;
void *const A = &fe_a;
void *const B = &fe_b;

struct Box : public streamrecall::Ops
{
	int64_t clock;
	bool serving_now;
	int64_t stop_at;                                // -1: zapit runs on
	std::map<void *, std::vector<int64_t> > until;  // when each reader has let go
	std::map<void *, int> asked;
	std::map<void *, int64_t> first_ask;
	unsigned longest_pause;
	int pauses;

	Box() : clock(1000), serving_now(true), stop_at(-1), longest_pause(0), pauses(0) {}

	int64_t nowMs() { return clock; }
	bool serving() { return serving_now && (stop_at < 0 || clock < stop_at); }
	size_t recall(void *fe)
	{
		if (asked[fe]++ == 0)
			first_ask[fe] = clock;
		size_t left = 0;
		const std::vector<int64_t> &u = until[fe];
		for (size_t i = 0; i < u.size(); ++i)
			if (clock < u[i])
				left++;
		return left;
	}
	void pause(unsigned ms)
	{
		pauses++;
		if (ms > longest_pause)
			longest_pause = ms;
		clock += ms;
	}
};

std::vector<void *> both()
{
	std::vector<void *> v;
	v.push_back(A);
	v.push_back(B);
	return v;
}

} // namespace

TEST_CASE("frontends nobody reads are free at once", "[zapit][streamrecall]")
{
	Box box;
	REQUIRE(streamrecall::run(box, both(), 2000));
	REQUIRE(box.asked[A] == 1);
	REQUIRE(box.asked[B] == 1);
	REQUIRE(box.pauses == 0);

	REQUIRE(streamrecall::run(box, std::vector<void *>(), 2000));
	REQUIRE(box.pauses == 0);
}

TEST_CASE("a wait ends soon after the last reader has let go", "[zapit][streamrecall]")
{
	Box box;
	box.until[A].push_back(1040);
	box.until[A].push_back(1100);
	box.until[B].push_back(1070);
	REQUIRE(streamrecall::run(box, both(), 2000));
	REQUIRE(box.clock >= 1100);
	REQUIRE(box.clock <= 1110);
	REQUIRE(box.longest_pause <= 10);
}

TEST_CASE("every frontend is asked for before anything waits", "[zapit][streamrecall]")
{
	Box box;
	box.until[A].push_back(1500);
	box.until[B].push_back(1500);
	REQUIRE(streamrecall::run(box, both(), 2000));
	REQUIRE(box.first_ask[A] == 1000);
	REQUIRE(box.first_ask[B] == 1000);
}

TEST_CASE("a reader that does not let go is waited for as long as the budget says", "[zapit][streamrecall]")
{
	Box box;
	box.until[A].push_back(1000000);
	REQUIRE_FALSE(streamrecall::run(box, both(), 2000));
	REQUIRE(box.clock >= 3000);
	REQUIRE(box.clock <= 3010);

	// One that lets go with the last look still counts.
	Box late;
	late.until[A].push_back(3000);
	REQUIRE(streamrecall::run(late, both(), 2000));
}

TEST_CASE("the wait ends with zapit", "[zapit][streamrecall]")
{
	Box box;
	box.until[A].push_back(1000000);
	box.stop_at = 1200;
	REQUIRE_FALSE(streamrecall::run(box, both(), 2000));
	REQUIRE(box.clock <= 1210);

	Box stopped;
	stopped.serving_now = false;
	stopped.until[A].push_back(1000000);
	REQUIRE_FALSE(streamrecall::run(stopped, both(), 2000));
	REQUIRE(stopped.pauses == 0);
}
