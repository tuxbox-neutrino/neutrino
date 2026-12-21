/*
 * test_lendask.cpp - a lend's ask of zapit for a frontend
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, tests)
 *
 * License: GPL-2.0-or-later
 *
 * zapit is a model here: it says how long it takes to come to a question
 * and how long to answer a hold, on a clock that only it moves.
 */

#include "support/catch.hpp"

#include <map>
#include <set>
#include <vector>

#include <driver/lendask.h>
#include <driver/satip/satipsession.h>

namespace
{

struct Model : public lendask::Zapit
{
	int64_t now;
	/* How long zapit is at another command before it comes to a question. */
	int64_t behind_ms;
	/* How long a hold takes, and what it answers. */
	int64_t tune_ms;
	int verdict;
	uint32_t id;
	int fe;

	/* The exchange of a hold breaks off after this long, without an
	   answer; -1: it does not. */
	int64_t breaks_ms;

	int reached;
	int holds;
	unsigned hold_budget;

	Model() : now(1000), behind_ms(0), tune_ms(0), verdict(streamholdcmd::Granted), id(7), fe(1),
		  breaks_ms(-1), reached(0), holds(0), hold_budget(0) {}

	int64_t nowMs() { return now; }
	bool reach(unsigned left_ms)
	{
		++reached;
		if (behind_ms > (int64_t) left_ms) {
			behind_ms -= left_ms;
			now += left_ms;
			return false;
		}
		now += behind_ms;
		behind_ms = 0;
		return true;
	}
	bool hold(unsigned left_ms, int &v, uint32_t &hold_id, int &fenumber)
	{
		++holds;
		hold_budget = left_ms;
		if (breaks_ms >= 0 && breaks_ms < (int64_t) left_ms) {
			now += breaks_ms;
			return false;
		}
		/* What is ahead of the hold in zapit takes of its time as well. */
		const int64_t takes = behind_ms + tune_ms;
		if (takes > (int64_t) left_ms) {
			now += left_ms;
			return false;
		}
		now += takes;
		v = verdict;
		hold_id = id;
		fenumber = fe;
		return true;
	}
};

const int64_t kWhole = 3500;

lendask::Answer askAt(Model &m, int64_t gone_ms = 0)
{
	return lendask::ask(m, m.now + kWhole - gone_ms, kWhole);
}

} // namespace

TEST_CASE("lendask: a hold zapit grants is the answer", "[lendask]")
{
	Model m;
	m.tune_ms = 900;
	const lendask::Answer a = askAt(m);
	CHECK(a.verdict == streamholdcmd::Granted);
	CHECK(a.hold_id == 7);
	CHECK(a.fenumber == 1);
	CHECK_FALSE(a.zapit_busy);
	CHECK(m.reached == 1);
	CHECK(m.holds == 1);
	CHECK(m.hold_budget == 3500);
}

TEST_CASE("lendask: zapit's refusal is passed on", "[lendask]")
{
	Model m;
	m.id = 0;
	SECTION("busy says that zapit has no frontend")
	{
		m.verdict = streamholdcmd::Busy;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK(a.zapit_busy);
	}
	SECTION("a channel zapit no longer knows is busy, to be asked again")
	{
		m.verdict = streamholdcmd::NotFound;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK_FALSE(a.zapit_busy);
	}
	SECTION("a frontend that did not tune")
	{
		m.verdict = streamholdcmd::Failed;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Failed);
		CHECK_FALSE(a.zapit_busy);
	}
	SECTION("a grant without a hold is a failure")
	{
		m.verdict = streamholdcmd::Granted;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Failed);
		CHECK(a.hold_id == 0);
		CHECK(a.fenumber == -1);
	}
}

TEST_CASE("lendask: no answer with the whole time to tune is no answer", "[lendask]")
{
	Model m;
	m.tune_ms = 6000;
	const lendask::Answer a = askAt(m);
	CHECK(a.verdict == lendask::kNoAnswer);
	CHECK(a.hold_id == 0);
	CHECK_FALSE(a.zapit_busy);
	CHECK(m.holds == 1);
}

TEST_CASE("lendask: zapit at another command for all of the time is busy", "[lendask]")
{
	Model m;
	m.behind_ms = 6000;
	const lendask::Answer a = askAt(m);
	CHECK(a.verdict == streamholdcmd::Busy);
	CHECK_FALSE(a.zapit_busy);
	CHECK(m.reached == 1);
	CHECK(m.holds == 0);
}

TEST_CASE("lendask: a hold that had only the rest of the time ends busy, not without an answer", "[lendask]")
{
	Model m;
	m.behind_ms = 2000;
	m.tune_ms = 6000;
	const lendask::Answer a = askAt(m);
	CHECK(a.verdict == streamholdcmd::Busy);
	CHECK(m.holds == 1);
	CHECK(m.hold_budget == 1500);
}

TEST_CASE("lendask: a frontend that did not tune in the rest of the time ends busy", "[lendask]")
{
	Model m;
	m.id = 0;
	m.verdict = streamholdcmd::Failed;
	m.tune_ms = 1400;
	SECTION("after a wait for zapit")
	{
		m.behind_ms = 2000;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK_FALSE(a.zapit_busy);
		CHECK(m.holds == 1);
		CHECK(m.hold_budget == 1500);
	}
	SECTION("after what the setup spent before the ask")
	{
		const lendask::Answer a = askAt(m, lendask::kWaitSlackMs + 1);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK_FALSE(a.zapit_busy);
	}
	SECTION("within the slack it is the transponder's")
	{
		const lendask::Answer a = askAt(m, lendask::kWaitSlackMs);
		CHECK(a.verdict == streamholdcmd::Failed);
	}
	SECTION("a grant without a hold counts the same")
	{
		m.verdict = streamholdcmd::Granted;
		m.behind_ms = 2000;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK(a.hold_id == 0);
	}
}

TEST_CASE("lendask: the other refusals count the same however little time the hold had", "[lendask]")
{
	Model m;
	m.id = 0;
	m.behind_ms = 2000;
	SECTION("busy")
	{
		m.verdict = streamholdcmd::Busy;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK(a.zapit_busy);
	}
	SECTION("a channel zapit no longer knows is busy, to be asked again")
	{
		m.verdict = streamholdcmd::NotFound;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK_FALSE(a.zapit_busy);
	}
}

TEST_CASE("lendask: an exchange that breaks off before its time says nothing of the transponder", "[lendask]")
{
	Model m;
	m.tune_ms = 6000;
	SECTION("at once")
	{
		m.breaks_ms = 0;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK_FALSE(a.zapit_busy);
		CHECK(m.holds == 1);
	}
	SECTION("more than the slack before the end")
	{
		m.breaks_ms = kWhole - lendask::kWaitSlackMs - 1;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
	}
	SECTION("within the slack of the end it is no answer")
	{
		m.breaks_ms = kWhole - lendask::kWaitSlackMs;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == lendask::kNoAnswer);
	}
}

TEST_CASE("lendask: a hold that had the rest of the time and locks in it is granted", "[lendask]")
{
	Model m;
	m.behind_ms = 2000;
	m.tune_ms = 900;
	const lendask::Answer a = askAt(m);
	CHECK(a.verdict == streamholdcmd::Granted);
	CHECK(a.hold_id == 7);
}

TEST_CASE("lendask: zapit is not asked to tune with too little left", "[lendask]")
{
	Model m;
	SECTION("after the wait for zapit")
	{
		m.behind_ms = kWhole - lendask::kHoldMinMs + 1;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK(m.reached == 1);
		CHECK(m.holds == 0);
	}
	SECTION("just enough left")
	{
		m.behind_ms = kWhole - lendask::kHoldMinMs;
		m.tune_ms = 100;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Granted);
		CHECK(m.hold_budget == (unsigned) lendask::kHoldMinMs);
	}
	SECTION("with the time gone before the ask")
	{
		const lendask::Answer a = askAt(m, kWhole);
		CHECK(a.verdict == streamholdcmd::Busy);
		CHECK(m.reached == 0);
		CHECK(m.holds == 0);
	}
}

TEST_CASE("lendask: what the setup spent before the ask counts as a wait past the slack", "[lendask]")
{
	Model m;
	m.tune_ms = 6000;
	SECTION("within the slack: no answer")
	{
		const lendask::Answer a = askAt(m, lendask::kWaitSlackMs);
		CHECK(a.verdict == lendask::kNoAnswer);
	}
	SECTION("past the slack: busy")
	{
		const lendask::Answer a = askAt(m, lendask::kWaitSlackMs + 1);
		CHECK(a.verdict == streamholdcmd::Busy);
	}
	SECTION("the wait for zapit counts the same")
	{
		m.behind_ms = lendask::kWaitSlackMs + 1;
		const lendask::Answer a = askAt(m);
		CHECK(a.verdict == streamholdcmd::Busy);
	}
}

namespace
{

/* zapit's probe as a pick meets it: each channel's verdict, and how long
   an answer takes, on a clock that only it moves. */
struct Probes : public lendask::Probe
{
	int64_t now;
	std::map<uint64_t, int> verdicts;
	int64_t answer_ms;
	// Channels whose exchange breaks off after answer_ms, without an answer.
	std::set<uint64_t> silent;
	// Channels answered this long after the time a probe was given.
	std::map<uint64_t, int64_t> late;
	std::vector<uint64_t> asked;
	std::vector<unsigned> given;

	Probes() : now(1000), answer_ms(2) {}

	int64_t nowMs() { return now; }
	bool probe(uint64_t channel, unsigned left_ms, int &verdict)
	{
		asked.push_back(channel);
		given.push_back(left_ms);
		if (late.count(channel)) {
			now += left_ms + late[channel];
			verdict = verdicts.count(channel) ? verdicts[channel] : streamholdcmd::Busy;
			return true;
		}
		if (answer_ms > (int64_t) left_ms) {
			now += left_ms;
			return false;
		}
		now += answer_ms;
		if (silent.count(channel))
			return false;
		verdict = verdicts.count(channel) ? verdicts[channel] : streamholdcmd::Busy;
		return true;
	}
};

const uint64_t kA = 0x11, kB = 0x12, kC = 0x13;

std::vector<uint64_t> channels(uint64_t a, uint64_t b = 0, uint64_t c = 0)
{
	std::vector<uint64_t> out(1, a);
	if (b)
		out.push_back(b);
	if (c)
		out.push_back(c);
	return out;
}

} // namespace

TEST_CASE("lendask: the pick is the first channel zapit would give a frontend", "[lendask][pick]")
{
	Probes z;
	z.verdicts[kA] = streamholdcmd::Busy;
	z.verdicts[kB] = streamholdcmd::Granted;
	z.verdicts[kC] = streamholdcmd::Granted;
	const lendask::Pick p = lendask::pick(z, channels(kA, kB, kC), z.now + kWhole);
	CHECK(p.index == 1);
	CHECK(p.fallback == 0);
	// The channels after it are not asked.
	CHECK(z.asked == channels(kA, kB));
	CHECK(p.spent_ms == 2 * z.answer_ms);
}

TEST_CASE("lendask: a channel zapit no longer knows is passed over", "[lendask][pick]")
{
	Probes z;
	z.verdicts[kA] = streamholdcmd::NotFound;
	SECTION("for the next one zapit would give a frontend")
	{
		z.verdicts[kB] = streamholdcmd::Granted;
		const lendask::Pick p = lendask::pick(z, channels(kA, kB), z.now + kWhole);
		CHECK(p.index == 1);
		CHECK(p.fallback == 1);
	}
	SECTION("and is not the one to hold where zapit would give none")
	{
		z.verdicts[kB] = streamholdcmd::Busy;
		const lendask::Pick p = lendask::pick(z, channels(kA, kB), z.now + kWhole);
		CHECK(p.index == -1);
		CHECK(p.fallback == 1);
	}
	SECTION("where zapit knows none of them, there is none to hold")
	{
		z.verdicts[kB] = streamholdcmd::NotFound;
		const lendask::Pick p = lendask::pick(z, channels(kA, kB), z.now + kWhole);
		CHECK(p.index == -1);
		CHECK(p.fallback == -1);
	}
}

TEST_CASE("lendask: where zapit would give none a frontend, the first it knows is the one to hold", "[lendask][pick]")
{
	Probes z;
	z.verdicts[kA] = streamholdcmd::Busy;
	z.verdicts[kB] = streamholdcmd::Failed;
	const lendask::Pick p = lendask::pick(z, channels(kA, kB), z.now + kWhole);
	CHECK(p.index == -1);
	CHECK(p.fallback == 0);
	CHECK(z.asked == channels(kA, kB));
}

TEST_CASE("lendask: a probe without an answer ends the pick", "[lendask][pick]")
{
	Probes z;
	z.verdicts[kB] = streamholdcmd::Granted;
	SECTION("the channel not answered is the one to hold")
	{
		z.silent.insert(kA);
		const lendask::Pick p = lendask::pick(z, channels(kA, kB), z.now + kWhole);
		CHECK(p.index == -1);
		CHECK(p.fallback == 0);
		CHECK(z.asked == channels(kA));
	}
	SECTION("also after one zapit no longer knows")
	{
		z.verdicts[kA] = streamholdcmd::NotFound;
		z.silent.insert(kB);
		const lendask::Pick p = lendask::pick(z, channels(kA, kB, kC), z.now + kWhole);
		CHECK(p.index == -1);
		CHECK(p.fallback == 1);
		CHECK(z.asked == channels(kA, kB));
	}
}

TEST_CASE("lendask: the probes take none of the time the hold needs after them", "[lendask][pick]")
{
	Probes z;
	z.answer_ms = 20;
	z.verdicts[kA] = streamholdcmd::Busy;
	z.verdicts[kB] = streamholdcmd::Granted;
	// The hold's least time, after an answer to ask()'s first question within the slack.
	const int64_t need = lendask::kHoldMinMs + lendask::kWaitSlackMs;
	SECTION("a probe is given what is left above it, and the hold is still asked")
	{
		const int64_t until = z.now + need + 30;
		const lendask::Pick p = lendask::pick(z, channels(kA, kB), until);
		CHECK(p.index == -1);
		CHECK(p.fallback == 0);
		REQUIRE(z.asked == channels(kA, kB));
		CHECK(z.given[0] == 30);
		CHECK(z.given[1] == 10);
		CHECK(until - z.now == need);
		CHECK(p.spent_ms == 30);
		Model m;
		m.now = z.now;
		m.behind_ms = lendask::kWaitSlackMs;
		const lendask::Answer a = lendask::ask(m, until, kWhole - p.spent_ms);
		CHECK(m.holds == 1);
		CHECK(a.verdict == streamholdcmd::Granted);
	}
	SECTION("with nothing left above it none is probed")
	{
		const lendask::Pick p = lendask::pick(z, channels(kA, kB), z.now + need - 20);
		CHECK(p.index == -1);
		CHECK(p.fallback == 0);
		CHECK(z.asked.empty());
		CHECK(p.spent_ms == 0);
	}
}

TEST_CASE("lendask: the probes of a pick take kPickMaxMs at most", "[lendask][pick]")
{
	Probes z;
	z.answer_ms = 30;
	z.verdicts[kC] = streamholdcmd::Granted;
	const int64_t start = z.now;
	const lendask::Pick p = lendask::pick(z, channels(kA, kB, kC), z.now + kWhole);
	CHECK(p.index == -1);
	CHECK(p.fallback == 0);
	// The second probe is given what is left of the pick's time, and ends with it.
	REQUIRE(z.asked == channels(kA, kB));
	CHECK(z.given[0] == lendask::kPickMaxMs);
	CHECK(z.given[1] == lendask::kPickMaxMs - 30);
	CHECK(z.now - start == lendask::kPickMaxMs);
	CHECK(p.spent_ms == lendask::kPickMaxMs);
}

TEST_CASE("lendask: a transponder that does not lock is one after a pick as well", "[lendask][pick]")
{
	/* The setup spent 80 ms before the pick, within kWaitSlackMs, and the
	   probes 25 more: told the probes' time, the hold has the whole time. */
	Probes z;
	const int64_t until = z.now + kWhole;
	z.now += 80;
	z.answer_ms = 25;
	z.verdicts[kA] = streamholdcmd::Granted;
	const lendask::Pick p = lendask::pick(z, channels(kA), until);
	REQUIRE(p.index == 0);
	REQUIRE(p.spent_ms == 25);
	Model m;
	m.now = z.now;
	SECTION("with zapit's answer that the frontend did not tune")
	{
		m.verdict = streamholdcmd::Failed;
		const lendask::Answer a = lendask::ask(m, until, kWhole - p.spent_ms);
		CHECK(a.verdict == streamholdcmd::Failed);
	}
	SECTION("with no answer by the end of the time")
	{
		m.tune_ms = 6000;
		const lendask::Answer a = lendask::ask(m, until, kWhole - p.spent_ms);
		CHECK(a.verdict == lendask::kNoAnswer);
	}
	SECTION("not where the setup spent more than the slack before the pick")
	{
		m.now += lendask::kWaitSlackMs - 80 + 1;
		m.verdict = streamholdcmd::Failed;
		const lendask::Answer a = lendask::ask(m, until, kWhole - p.spent_ms);
		CHECK(a.verdict == streamholdcmd::Busy);
	}
}

TEST_CASE("lendask: an answer after a probe's time is none, and the time past it a wait", "[lendask][pick]")
{
	Probes z;
	z.verdicts[kA] = streamholdcmd::Granted;
	z.verdicts[kB] = streamholdcmd::Granted;
	z.late[kA] = 180;
	const int64_t start = z.now;
	const int64_t until = z.now + kWhole;
	const lendask::Pick p = lendask::pick(z, channels(kA, kB), until);
	CHECK(p.index == -1);
	CHECK(p.fallback == 0);
	CHECK(z.asked == channels(kA));
	CHECK(z.now - start == lendask::kPickMaxMs + 180);
	CHECK(p.spent_ms == lendask::kPickMaxMs);
	// The hold after it had less than the whole time: its refusal is busy.
	Model m;
	m.now = z.now;
	m.verdict = streamholdcmd::Failed;
	const lendask::Answer a = lendask::ask(m, until, kWhole - p.spent_ms);
	CHECK(a.verdict == streamholdcmd::Busy);
}

TEST_CASE("lendask: a late answer that zapit no longer knows the channel is none as well", "[lendask][pick]")
{
	Probes z;
	z.verdicts[kA] = streamholdcmd::NotFound;
	z.verdicts[kB] = streamholdcmd::NotFound;
	z.late[kB] = 10;
	const lendask::Pick p = lendask::pick(z, channels(kA, kB, kC), z.now + kWhole);
	CHECK(p.index == -1);
	CHECK(p.fallback == 1);
	CHECK(z.asked == channels(kA, kB));
}

TEST_CASE("lendask: an empty list has no pick and none to hold", "[lendask][pick]")
{
	Probes z;
	const lendask::Pick p = lendask::pick(z, std::vector<uint64_t>(), z.now + kWhole);
	CHECK(p.index == -1);
	CHECK(p.fallback == -1);
	CHECK(z.asked.empty());
}

TEST_CASE("lendask: the values of the answers are the ones the SAT>IP sessions read", "[lendask]")
{
	CHECK(int(streamholdcmd::Granted) == int(satip::AskGranted));
	CHECK(int(streamholdcmd::Busy) == int(satip::AskBusy));
	CHECK(int(streamholdcmd::NotFound) == int(satip::AskNotFound));
	CHECK(int(streamholdcmd::Failed) == int(satip::AskFailed));
	CHECK(lendask::kNoAnswer == int(satip::AskNoAnswer));
}
