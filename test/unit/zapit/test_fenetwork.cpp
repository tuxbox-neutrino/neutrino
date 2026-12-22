/*
 * test_fenetwork.cpp - tuners that another box of the home network lends
 *
 * Copyright (C) 2026 Tuxbox-Project (network tuner, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <zapit/fenetwork.h>
#include <driver/satip/satipconf.h>

#include <string>
#include <vector>

using namespace fenetwork;

namespace
{

Entry entry(bool dvbs, int16_t a, int16_t b = kNoSat, const std::string &label = "")
{
	Entry e;
	e.dvbs = dvbs;
	e.sats[0] = a;
	e.sats[1] = b;
	e.label = label;
	return e;
}

typedef std::vector<int> Ints;

} // namespace

TEST_CASE("fenetwork: a network tuner is known by the name its client gives it", "[zapit][fenetwork]")
{
	CHECK(isNetworkName("SAT>IP DVB-S2 VTUNER"));
	CHECK(isNetworkName("SAT>IP DVB-C VTUNER"));
	CHECK(isNetworkName("SAT>IP DVB-T VTUNER"));
	CHECK_FALSE(isNetworkName("SAT>IP"));
	CHECK_FALSE(isNetworkName("SAT>IP DVB-S2"));
	CHECK_FALSE(isNetworkName("VTUNER SAT>IP "));
	CHECK_FALSE(isNetworkName("Si2166D"));
	CHECK_FALSE(isNetworkName("Broadcom BCM45308X FBC"));
	CHECK_FALSE(isNetworkName("USB VTUNER"));
	CHECK_FALSE(isNetworkName(""));
	CHECK_FALSE(isNetworkName(NULL));
}

TEST_CASE("fenetwork: no satellite is the same value as in the file", "[zapit][fenetwork]")
{
	CHECK(kNoSat == satip::kNoSat);
	CHECK(kInputs == satip::kInputs);
	// An entry nobody filled in receives nothing.
	CHECK_FALSE(receives(Entry()));
	CHECK(receives(entry(true, 192)));
	CHECK(receives(entry(true, kNoSat, 130)));
	CHECK_FALSE(receives(entry(true, kNoSat)));
	CHECK_FALSE(receives(entry(false, 192)));
}

TEST_CASE("fenetwork: as many tuners as entries belong to them in turn", "[zapit][fenetwork]")
{
	std::vector<Entry> v;
	v.push_back(entry(true, 192, kNoSat, "Attic"));
	v.push_back(entry(false, kNoSat));
	v.push_back(entry(true, 130));
	const Assigned a = assign(v, 3);
	CHECK(a.known);
	CHECK(a.entry == Ints({ 0, 1, 2 }));

	const Assigned none = assign(std::vector<Entry>(), 0);
	CHECK(none.known);
	CHECK(none.entry.empty());
}

TEST_CASE("fenetwork: a tuner too few or too many leaves open which entry each has", "[zapit][fenetwork]")
{
	std::vector<Entry> v;
	v.push_back(entry(true, 192));
	v.push_back(entry(true, 130));
	CHECK_FALSE(assign(v, 1).known);
	CHECK(assign(v, 1).entry == Ints({ -1 }));
	CHECK_FALSE(assign(v, 3).known);
	CHECK(assign(v, 3).entry == Ints({ -1, -1, -1 }));
	CHECK_FALSE(assign(std::vector<Entry>(), 1).known);
	CHECK(assign(std::vector<Entry>(), 1).entry == Ints({ -1 }));
	CHECK_FALSE(assign(v, 0).known);
	CHECK(assign(v, 0).entry.empty());
}

TEST_CASE("fenetwork: entries with the same satellites serve any tuner", "[zapit][fenetwork]")
{
	std::vector<Entry> v;
	v.push_back(entry(true, 192, 130, "Attic"));
	v.push_back(entry(true, 192, 130, "Cellar"));
	const Assigned a = assign(v, 1);
	CHECK_FALSE(a.known);
	CHECK(a.entry == Ints({ 0 }));

	// The inputs count, not only which satellites there are.
	v.push_back(entry(true, 130, 192));
	CHECK(assign(v, 2).entry == Ints({ -1, -1 }));
	v.pop_back();
	// A cable entry may be the one whose session failed, or not.
	v.push_back(entry(false, kNoSat));
	CHECK(assign(v, 2).entry == Ints({ -1, -1 }));
}

namespace
{

Tuner own(bool locked = false, bool on_tp = false)
{
	Tuner t;
	t.locked = locked;
	t.on_tp = on_tp;
	return t;
}

Tuner lent(bool reachable, bool locked = false, bool on_tp = false)
{
	Tuner t = own(locked, on_tp);
	t.network = true;
	t.reachable = reachable;
	return t;
}

} // namespace

TEST_CASE("fenetwork: the tuners of the box come first", "[zapit][fenetwork][order]")
{
	std::vector<Tuner> v;
	v.push_back(lent(true));
	v.push_back(own());
	v.push_back(lent(true));
	v.push_back(own(true));
	CHECK(order(v, AllTuners) == Ints({ 1, 3, 0, 2 }));
	CHECK(order(v, OwnTuners) == Ints({ 1, 3 }));
	CHECK(order(v, OwnUnlessReceived) == Ints({ 1, 3 }));
	CHECK(order(std::vector<Tuner>(), AllTuners).empty());
}

TEST_CASE("fenetwork: a network tuner nobody answers for is taken by no new user", "[zapit][fenetwork][order]")
{
	std::vector<Tuner> v;
	v.push_back(own(true));
	v.push_back(lent(false));
	CHECK(order(v, AllTuners) == Ints({ 0 }));

	// In use it stays, for what shares its transponder.
	v[1].locked = true;
	CHECK(order(v, AllTuners) == Ints({ 0, 1 }));

	// Free it is out also when it was tuned to the transponder.
	v[1].locked = false;
	v[1].on_tp = true;
	CHECK(order(v, AllTuners) == Ints({ 0 }));
}

TEST_CASE("fenetwork: no tuner of the box is tied to a transponder a network tuner receives", "[zapit][fenetwork][order]")
{
	std::vector<Tuner> v;
	v.push_back(own());
	v.push_back(own());
	v.push_back(lent(true, false, true));
	CHECK(order(v, OwnUnlessReceived).empty());
	CHECK(order(v, AllTuners) == Ints({ 0, 1, 2 }));

	// In use, or out of reach by now: the transponder comes from it still.
	v[2] = lent(false, true, true);
	CHECK(order(v, OwnUnlessReceived).empty());

	// An own tuner on the transponder as well does not change that.
	v[0] = own(true, true);
	CHECK(order(v, OwnUnlessReceived).empty());

	// On another transponder the network tuner is no matter.
	v[2] = lent(true, true, false);
	CHECK(order(v, OwnUnlessReceived) == Ints({ 0, 1 }));
}

TEST_CASE("fenetwork: a recording the network tuner failed gets one of the box all the same", "[zapit][fenetwork][order]")
{
	// It locked and gave no channel, so it receives the transponder.
	std::vector<Tuner> v;
	v.push_back(own());
	v.push_back(lent(true, false, true));
	v.push_back(own(true));
	CHECK(order(v, OwnTuners) == Ints({ 0, 2 }));

	// The same while something else uses the network tuner.
	v[1] = lent(true, true, true);
	CHECK(order(v, OwnTuners) == Ints({ 0, 2 }));
}

TEST_CASE("fenetwork: the guide is scanned on tuners of the box only", "[zapit][fenetwork][epgscan]")
{
	const bool kStandby = true, kWeb = true, kLiveLent = true;
	for (int standby = 0; standby < 2; ++standby)
		for (int web = 0; web < 2; ++web)
			for (int lent = 0; lent < 2; ++lent)
				CHECK_FALSE(epgScanFits(0, standby, web, lent));

	CHECK(epgScanFits(1, kStandby, !kWeb, !kLiveLent));
	CHECK(epgScanFits(1, !kStandby, kWeb, !kLiveLent));
	// The picture has the only one.
	CHECK_FALSE(epgScanFits(1, !kStandby, !kWeb, !kLiveLent));
	CHECK(epgScanFits(2, !kStandby, !kWeb, !kLiveLent));
	// The picture comes over the network, so the only one is left for the scan.
	CHECK(epgScanFits(1, !kStandby, !kWeb, kLiveLent));
}

TEST_CASE("fenetwork: the menu offers the scans the tuners allow", "[zapit][fenetwork][epgscan]")
{
	CHECK(epgScanModes(0, false) == 1);
	CHECK(epgScanModes(0, true) == 1);
	CHECK(epgScanModes(1, false) == 2);
	CHECK(epgScanModes(1, true) == 4);
	CHECK(epgScanModes(2, false) == 4);
	CHECK(epgScanModes(2, true) == 4);
}

TEST_CASE("fenetwork: the menu shows the mode that works now", "[zapit][fenetwork][epgscan]")
{
	const int kOff = 0, kLive = 1, kStandby = 2, kAlways = 3;

	for (int stored = kOff; stored <= kAlways; ++stored) {
		CHECK(epgScanShown(stored, 4, kStandby) == stored);
		CHECK(epgScanShown(stored, 1, kStandby) == kOff);
	}
	CHECK(epgScanShown(kOff, 2, kStandby) == kOff);
	CHECK(epgScanShown(kLive, 2, kStandby) == kOff);
	CHECK(epgScanShown(kStandby, 2, kStandby) == kStandby);
	CHECK(epgScanShown(kAlways, 2, kStandby) == kStandby);
}

namespace
{

// A tuner that a zap tuned at 1000 and left at 2000.
struct Left
{
	NetIdle idle;
	NetUse  use;

	Left()
	{
		use.tunes = 1;
		use.picture = true;
		idle.due(use, 1000);
		idle.due(use, 2000);
		use.picture = false;
	}
};

} // namespace

TEST_CASE("fenetwork: a tuner nobody uses goes back after a while, once", "[zapit][fenetwork][release]")
{
	Left l;
	CHECK_FALSE(l.idle.due(l.use, 2000 + kReleaseMs - 1));
	CHECK(l.idle.due(l.use, 2000 + kReleaseMs));
	// Not switched off: asked for again.
	CHECK(l.idle.due(l.use, 3000 + kReleaseMs));
	l.idle.released();
	CHECK_FALSE(l.idle.due(l.use, 4000 + kReleaseMs));
	CHECK_FALSE(l.idle.due(l.use, 4000 + 10 * kReleaseMs));

	// The next tune starts it all over.
	const int64_t again = 5000 + 10 * kReleaseMs;
	l.use.tunes++;
	CHECK_FALSE(l.idle.due(l.use, again));
	CHECK_FALSE(l.idle.due(l.use, again + kReleaseMs - 1));
	CHECK(l.idle.due(l.use, again + kReleaseMs));
}

TEST_CASE("fenetwork: a tuner that was never tuned has nothing to give back", "[zapit][fenetwork][release]")
{
	NetIdle idle;
	NetUse use;
	CHECK_FALSE(idle.due(use, 0));
	CHECK_FALSE(idle.due(use, 100 * kReleaseMs));
	use.scanning = true;
	CHECK_FALSE(idle.due(use, 101 * kReleaseMs));
	use.scanning = false;
	CHECK_FALSE(idle.due(use, 200 * kReleaseMs));
}

TEST_CASE("fenetwork: every single user keeps the tuner", "[zapit][fenetwork][release]")
{
	bool NetUse::*const users[] = { &NetUse::picture, &NetUse::pip, &NetUse::locked, &NetUse::streamed,
					&NetUse::starting, &NetUse::scanning, &NetUse::testing };
	for (size_t i = 0; i < sizeof(users) / sizeof(users[0]); ++i) {
		INFO("user " << i);
		Left l;
		l.use.*users[i] = true;
		CHECK_FALSE(l.idle.due(l.use, 2000 + kReleaseMs));
		CHECK_FALSE(l.idle.due(l.use, 2000 + 5 * kReleaseMs));
		// And its end counts from when it was seen last.
		l.use.*users[i] = false;
		CHECK_FALSE(l.idle.due(l.use, 2000 + 6 * kReleaseMs - 1));
		CHECK(l.idle.due(l.use, 2000 + 6 * kReleaseMs));
	}
}

TEST_CASE("fenetwork: a zap away and back in time keeps the tuner", "[zapit][fenetwork][release]")
{
	Left l;
	CHECK_FALSE(l.idle.due(l.use, 2000 + kReleaseMs - 1000));
	l.use.picture = true;
	CHECK_FALSE(l.idle.due(l.use, 2000 + kReleaseMs));
	CHECK_FALSE(l.idle.due(l.use, 2000 + 2 * kReleaseMs));
}

TEST_CASE("fenetwork: a tune alone counts as a use", "[zapit][fenetwork][release]")
{
	NetIdle idle;
	NetUse use;
	use.tunes = 4;
	CHECK_FALSE(idle.due(use, 50000));
	use.tunes = 5;
	CHECK_FALSE(idle.due(use, 50000 + kReleaseMs - 1));
	CHECK_FALSE(idle.due(use, 50000 + kReleaseMs + 5));
	CHECK(idle.due(use, 50000 + 2 * kReleaseMs - 1));
}

TEST_CASE("fenetwork: a tune over the network that gets no lock is not tried again", "[zapit][fenetwork][retry]")
{
	for (int left = -1; left < 4; ++left) {
		INFO("left " << left);
		CHECK(retryTune(false, false, left) == (left > 0));
		CHECK(retryTune(false, true, left) == (left > 0));
		CHECK_FALSE(retryTune(true, false, left));
		// With a lock the tables are missing, and they may come.
		CHECK(retryTune(true, true, left) == (left > 0));
	}
}

TEST_CASE("fenetwork: a zap that a silent box failed is made again once that box answers", "[zapit][fenetwork][again]")
{
	ZapAgain a;
	CHECK_FALSE(a.waits());
	a.begins(7);
	CHECK_FALSE(a.waits());
	a.failed();
	CHECK(a.waits());
	a.answered();
	CHECK_FALSE(a.waits());

	// That zap may find the box silent as well, one that only answers while
	// it does not tune: it is not made a third time.
	a.begins(7);
	a.failed();
	CHECK_FALSE(a.waits());

	// The next one is the viewer's.
	a.begins(7);
	a.failed();
	CHECK(a.waits());
}

TEST_CASE("fenetwork: only the last zap is made again", "[zapit][fenetwork][again]")
{
	ZapAgain a;
	a.begins(7);
	a.failed();
	// The one after it got its channel, or failed for another reason.
	a.begins(8);
	CHECK_FALSE(a.waits());

	// Told to zap to 8 again, somebody zapped to 7 first.
	a.failed();
	a.answered();
	a.begins(7);
	a.failed();
	CHECK(a.waits());
	// And 8 is a new zap by now.
	a.begins(8);
	a.failed();
	CHECK(a.waits());
}

TEST_CASE("fenetwork: a picture that is lost is waited for, whichever zap brought it", "[zapit][fenetwork][again]")
{
	ZapAgain a;
	a.begins(7);
	a.lost();
	CHECK(a.waits());
	a.answered();

	// The zap made again brought it, and it is lost once more.
	a.begins(7);
	CHECK_FALSE(a.waits());
	a.lost();
	CHECK(a.waits());
	a.answered();

	// That one was made again as well: it still fails only once.
	a.begins(7);
	a.failed();
	CHECK_FALSE(a.waits());
}
