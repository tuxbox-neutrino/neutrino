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
