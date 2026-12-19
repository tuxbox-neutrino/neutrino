/*
 * test_satipmatch.cpp - a SAT>IP tune request against known transponders
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, transponder match, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped object: which satellite a source number
 * names, which entry of a list a request means, and in which order the
 * channels of a transponder stand in for it.
 */

#include "support/catch.hpp"

#include <driver/satip/satipmatch.h>

#include <vector>

using namespace satipmatch;

namespace
{

Sat sat(int16_t position, int diseqc)
{
	Sat s = { position, diseqc };
	return s;
}

Known known(int16_t position, bool s2, uint32_t freq_khz, uint8_t pol, uint32_t sr, int isi = -1, int gold = 0)
{
	Known k = { position, s2, freq_khz, pol, sr, isi, gold };
	return k;
}

Ask ask(int src, bool s2, uint32_t freq_khz, uint8_t pol, uint32_t sr, int isi = -1, uint32_t gold = 0)
{
	Ask a = { src, s2, freq_khz, pol, sr, isi, gold };
	return a;
}

Service service(uint64_t channel, bool tv, uint16_t sid)
{
	Service s = { channel, tv, sid };
	return s;
}

/* The kernel's rule, to check its reverse against. */
uint32_t goldToRoot(uint32_t gold)
{
	uint32_t x = 1;
	for (uint32_t g = 0; g < gold; g++)
		x = (((x ^ (x >> 7)) & 1) << 17) | (x >> 1);
	return x;
}

const int16_t kAstra = 192;
const int16_t kHotbird = 130;

}

TEST_CASE("a source number counts the satellites by port, then by position", "[satipmatch]")
{
	std::vector<Sat> sats;
	sats.push_back(sat(kAstra, 1));
	sats.push_back(sat(kHotbird, 0));
	sats.push_back(sat(282, 1));

	CHECK(position(sats, 1) == kHotbird);
	CHECK(position(sats, 2) == kAstra);
	CHECK(position(sats, 3) == 282);
}

TEST_CASE("a satellite set up on two tuners counts once, with its lowest port", "[satipmatch]")
{
	std::vector<Sat> sats;
	sats.push_back(sat(kAstra, 2));
	sats.push_back(sat(kHotbird, 1));
	sats.push_back(sat(kAstra, 0));

	CHECK(position(sats, 1) == kAstra);
	CHECK(position(sats, 2) == kHotbird);
	CHECK(position(sats, 3) == kNoPosition);
}

TEST_CASE("a source number outside the satellites names none", "[satipmatch]")
{
	std::vector<Sat> sats;
	sats.push_back(sat(kAstra, 0));

	CHECK(position(sats, 0) == kNoPosition);
	CHECK(position(sats, -1) == kNoPosition);
	CHECK(position(sats, 2) == kNoPosition);
	CHECK(position(std::vector<Sat>(), 1) == kNoPosition);
}

TEST_CASE("a request finds its transponder inside the frequency window", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, false, 11494000, 0, 22000));
	list.push_back(known(kAstra, false, 12188000, 0, 27500));

	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 22000)) == 0);
	CHECK(find(list, kAstra, ask(1, false, 11494000 - kFreqWindowKhz, 0, 22000)) == 0);
	CHECK(find(list, kAstra, ask(1, false, 11494000 + kFreqWindowKhz, 0, 22000)) == 0);
	CHECK(find(list, kAstra, ask(1, false, 11494000 - kFreqWindowKhz - 1, 0, 22000)) == kNone);
	CHECK(find(list, kAstra, ask(1, false, 11494000 + kFreqWindowKhz + 1, 0, 22000)) == kNone);
	CHECK(find(list, kAstra, ask(1, false, 12188000, 0, 27500)) == 1);
}

TEST_CASE("another polarisation, position or an empty list finds nothing", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, false, 11494000, 0, 22000));

	CHECK(find(list, kAstra, ask(1, false, 11494000, 1, 22000)) == kNone);
	CHECK(find(list, kHotbird, ask(1, false, 11494000, 0, 22000)) == kNone);
	CHECK(find(std::vector<Known>(), kAstra, ask(1, false, 11494000, 0, 22000)) == kNone);
}

TEST_CASE("circular polarisation matches by its sense like linear", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, false, 11494000, 2, 22000));

	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 22000)) == 0);
	CHECK(find(list, kAstra, ask(1, false, 11494000, 3, 22000)) == kNone);
}

TEST_CASE("the symbol rate must agree within one percent", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, false, 11494000, 0, 22000));

	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 27500)) == kNone);

	list[0].sr_ksym = 27499;
	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 27500)) == 0);
	list[0].sr_ksym = 27775;
	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 27500)) == 0);
	list[0].sr_ksym = 27776;
	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 27500)) == kNone);
}

TEST_CASE("two carriers in the window are told apart by their symbol rate", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, true, 11494000, 0, 22000));
	list.push_back(known(kAstra, true, 11496000, 0, 4000));

	CHECK(find(list, kAstra, ask(1, true, 11495000, 0, 22000)) == 0);
	CHECK(find(list, kAstra, ask(1, true, 11495000, 0, 4000)) == 1);
}

TEST_CASE("two entries that both fit are not guessed between", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, true, 11494000, 0, 22000));
	list.push_back(known(kAstra, true, 11495000, 0, 22000));

	CHECK(find(list, kAstra, ask(1, true, 11494000, 0, 22000)) == kAmbiguous);
}

TEST_CASE("the system of a request must be the entry's", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, true, 11494000, 0, 22000));

	CHECK(find(list, kAstra, ask(1, false, 11494000, 0, 22000)) == kNone);
	CHECK(find(list, kAstra, ask(1, true, 11494000, 0, 22000)) == 0);
}

TEST_CASE("multistream entries on one carrier are told apart by the stream id", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, true, 12606000, 1, 30000));
	list.push_back(known(kAstra, true, 12606000, 1, 30000, 4, 8));
	list.push_back(known(kAstra, true, 12606000, 1, 30000, 5, 8));

	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000)) == 0);
	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 4, 8)) == 1);
	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 5, 8)) == 2);
	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 6, 8)) == kNone);
}

TEST_CASE("stream id 0 names no entry", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, true, 12606000, 1, 30000));

	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 0)) == kNone);
}

TEST_CASE("the Gold code of a request must be the entry's", "[satipmatch]")
{
	std::vector<Known> list;
	list.push_back(known(kAstra, true, 12606000, 1, 30000, 4, 8));

	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 4, 9)) == kNone);
	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 4, 0)) == kNone);

	/* an entry whose code is no Gold code is never served */
	list[0].gold = -1;
	CHECK(find(list, kAstra, ask(1, true, 12606000, 1, 30000, 4, 8)) == kNone);
}

TEST_CASE("a root code is turned into the Gold code the kernel starts from", "[satipmatch]")
{
	CHECK(rootToGold(1) == 0);
	CHECK(rootToGold(131072) == 1);
	CHECK(rootToGold(goldToRoot(2)) == 2);
	CHECK(rootToGold(goldToRoot(8)) == 8);
	CHECK(rootToGold(goldToRoot(262142)) == 262142);
}

TEST_CASE("a root no Gold code leads to has none", "[satipmatch]")
{
	CHECK(rootToGold(0) == kNoGold);
	CHECK(rootToGold(262144) == kNoGold);
	CHECK(rootToGold(0xffffffff) == kNoGold);
}

TEST_CASE("the same request is the same field by field", "[satipmatch]")
{
	const Ask a = ask(1, true, 11494000, 0, 22000, 4, 8);
	CHECK(same(a, a));

	Ask b = a; b.src = 2;          CHECK_FALSE(same(a, b));
	b = a; b.s2 = false;           CHECK_FALSE(same(a, b));
	b = a; b.freq_khz = 11494001;  CHECK_FALSE(same(a, b));
	b = a; b.pol = 1;              CHECK_FALSE(same(a, b));
	b = a; b.sr_ksym = 22001;      CHECK_FALSE(same(a, b));
	b = a; b.isi = -1;             CHECK_FALSE(same(a, b));
	b = a; b.gold = 9;             CHECK_FALSE(same(a, b));
}

TEST_CASE("radio and data channels stand in before TV channels", "[satipmatch]")
{
	std::vector<Service> s;
	s.push_back(service(10, true, 100));
	s.push_back(service(11, false, 300));
	s.push_back(service(12, true, 50));
	s.push_back(service(13, false, 200));

	order(s);

	REQUIRE(s.size() == 4);
	CHECK(s[0].channel == 13);
	CHECK(s[1].channel == 11);
	CHECK(s[2].channel == 12);
	CHECK(s[3].channel == 10);

	std::vector<Service> none;
	order(none);
	CHECK(none.empty());
}

TEST_CASE("channels with one service id keep a fixed order", "[satipmatch]")
{
	std::vector<Service> s;
	s.push_back(service(21, true, 100));
	s.push_back(service(20, true, 100));

	order(s);

	CHECK(s[0].channel == 20);
	CHECK(s[1].channel == 21);
}

TEST_CASE("the catalog serves a request with the entry of its transponder", "[satipmatch]")
{
	Catalog c;
	c.sats.push_back(sat(kHotbird, 1));
	c.sats.push_back(sat(kAstra, 0));

	Entry e;
	e.known = known(kAstra, false, 11494000, 0, 22000);
	e.services.push_back(service(1, false, 1));
	c.entries.push_back(e);
	e.known = known(kHotbird, false, 11494000, 0, 22000);
	c.entries.push_back(e);
	e.known = known(kAstra, true, 12188000, 0, 27500);
	e.services.clear();
	c.entries.push_back(e);

	CHECK(pick(c, ask(1, false, 11494000, 0, 22000)) == 0);
	CHECK(pick(c, ask(2, false, 11494000, 0, 22000)) == 1);
	/* an entry without channels is still found: the caller sees it has none */
	CHECK(pick(c, ask(1, true, 12188000, 0, 27500)) == 2);
	CHECK(pick(c, ask(3, false, 11494000, 0, 22000)) == kNone);
	CHECK(pick(c, ask(1, false, 10700000, 0, 22000)) == kNone);
	CHECK(pick(Catalog(), ask(1, false, 11494000, 0, 22000)) == kNone);

	c.entries.push_back(c.entries[0]);
	CHECK(pick(c, ask(1, false, 11494000, 0, 22000)) == kAmbiguous);
}
