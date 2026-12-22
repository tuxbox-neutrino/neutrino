/*
 * test_satipuse.cpp - what the box makes of the tuners other boxes lend it
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <driver/satip/satipuse.h>

#include <string>
#include <vector>

using namespace satip;

namespace
{

NetTuner tuner(const std::string &address, int16_t a = kNoSat, int16_t b = kNoSat, int16_t c = kNoSat, int16_t d = kNoSat)
{
	NetTuner t;
	t.address = address;
	t.sats[0] = a;
	t.sats[1] = b;
	t.sats[2] = c;
	t.sats[3] = d;
	return t;
}

satipmatch::Sat sat(int16_t position, int diseqc)
{
	satipmatch::Sat s;
	s.position = position;
	s.diseqc = diseqc;
	return s;
}

std::vector<int> sats(const NetTuner &t)
{
	return std::vector<int>(t.sats, t.sats + kInputs);
}

std::vector<int> four(int a, int b, int c, int d)
{
	const int v[] = { a, b, c, d };
	return std::vector<int>(v, v + 4);
}

const std::vector<NetTuner> kNoTuners;
const std::vector<satipmatch::Sat> kNoOwn;
const std::vector<int16_t> kNoList;

}

TEST_CASE("satipuse: zapit gets every entry in its order", "[driver][satipuse]")
{
	std::vector<NetTuner> file;
	file.push_back(tuner("192.168.7.20", 192, 130));
	file.back().name = "Living room";
	file.push_back(tuner("192.168.7.21", 235));
	file.back().dvbs = false;
	const std::vector<fenetwork::Entry> z = zapitEntries(file);
	REQUIRE(z.size() == 2);
	CHECK(z[0].dvbs);
	CHECK(z[0].label == "Living room");
	CHECK(z[0].sats[0] == 192);
	CHECK(z[0].sats[1] == 130);
	CHECK(z[0].sats[2] == fenetwork::kNoSat);
	CHECK(z[0].sats[3] == fenetwork::kNoSat);
	CHECK_FALSE(z[1].dvbs);
	CHECK(z[1].label == "192.168.7.21");
	CHECK(zapitEntries(kNoTuners).empty());
}

TEST_CASE("satipuse: what takes a restart", "[driver][satipuse]")
{
	const NetTuner t = tuner("192.168.7.20", 192, 130);
	CHECK(sameTuner(t, t));
	for (int i = 0; i < 6; ++i) {
		INFO("change " << i);
		NetTuner c = t;
		switch (i) {
		case 0: c.index = 1; break;
		case 1: c.dvbs = false; break;
		case 2: c.address = "192.168.7.21"; break;
		case 3: c.port = 555; break;
		case 4: c.name = "n"; break;
		default: c.sats[3] = 282; break;
		}
		CHECK_FALSE(sameTuner(t, c));
		CHECK_FALSE(sameTuner(c, t));
	}
}

TEST_CASE("satipuse: whether zapit can use one of the tuners", "[driver][satipuse]")
{
	std::vector<NetTuner> file;
	CHECK_FALSE(canUseOne(file));
	file.push_back(tuner("192.168.7.20", 192));
	file.back().dvbs = false;
	file.push_back(tuner("192.168.7.21"));
	CHECK_FALSE(canUseOne(file));
	file.push_back(tuner("192.168.7.22", kNoSat, 192));
	CHECK(canUseOne(file));
}

TEST_CASE("satipuse: how a tuner stands", "[driver][satipuse]")
{
	Running r;
	// satipclient got no tuner at all
	CHECK(standing(r, 0) == StandsUnused);
	// it got some, and nothing says whether one belongs to this entry
	CHECK(standing(r, 1) == StandsUnassigned);
	CHECK(standing(r, 3) == StandsUnassigned);

	r.assigned = true;
	CHECK(standing(r, 1) == StandsUnused);
	r.used = true;
	CHECK(standing(r, 1) == StandsNotAsked);
	r.asked = true;
	CHECK(standing(r, 1) == StandsUnreachable);
	r.reachable = true;
	CHECK(standing(r, 1) == StandsReachable);
	// what is not asked is not known to be there
	r.asked = false;
	CHECK(standing(r, 1) == StandsNotAsked);
	r.asked = true;
	r.used = false;
	CHECK(standing(r, 1) == StandsUnused);
}

TEST_CASE("satipuse: how many tuners fit in", "[driver][satipuse]")
{
	CHECK(maxTuners(4, 16, 2) == 4);
	CHECK(maxTuners(8, 16, 2) == 4);
	CHECK(maxTuners(1, 16, 2) == 1);
	CHECK(maxTuners(4, 4, 2) == 2);
	CHECK(maxTuners(4, 4, 4) == 0);
	CHECK(maxTuners(4, 4, 5) == 0);
	CHECK(maxTuners(0, 16, 0) == 0);
	CHECK(maxTuners(4, 4, 0) == 4);
}

TEST_CASE("satipuse: the satellites proposed for a new tuner", "[driver][satipuse]")
{
	std::vector<satipmatch::Sat> own;
	own.push_back(sat(130, 1));
	own.push_back(sat(192, 0));
	own.push_back(sat(192, 0));
	std::vector<int16_t> list;
	list.push_back(235);
	list.push_back(192);

	NetTuner t = tuner("192.168.7.20", 282);
	proposeSats(t, kNoTuners, own, list);
	CHECK(sats(t) == four(192, 130, kNoSat, kNoSat));

	proposeSats(t, kNoTuners, kNoOwn, list);
	CHECK(sats(t) == four(235, kNoSat, kNoSat, kNoSat));

	proposeSats(t, kNoTuners, kNoOwn, kNoList);
	CHECK(sats(t) == four(kNoSat, kNoSat, kNoSat, kNoSat));

	// The fifth has no input.
	own.push_back(sat(282, 2));
	own.push_back(sat(235, 3));
	own.push_back(sat(90, 3));
	proposeSats(t, kNoTuners, own, list);
	CHECK(sats(t) == four(192, 130, 282, 90));
}

TEST_CASE("satipuse: a second tuner of a server has the satellites of the first", "[driver][satipuse]")
{
	std::vector<satipmatch::Sat> own;
	own.push_back(sat(192, 0));
	std::vector<NetTuner> others;
	others.push_back(tuner("192.168.7.19", 90));
	others.push_back(tuner("192.168.7.20", 130, 192));
	others.back().dvbs = false;
	others.push_back(tuner("192.168.7.20"));
	others.push_back(tuner("192.168.7.20", 235, 282));

	NetTuner t = tuner("192.168.7.20");
	proposeSats(t, others, own, kNoList);
	// Neither those of a cable tuner nor those of an entry that names none.
	CHECK(sats(t) == four(235, 282, kNoSat, kNoSat));

	t = tuner("192.168.7.21");
	proposeSats(t, others, own, kNoList);
	CHECK(sats(t) == four(192, kNoSat, kNoSat, kNoSat));

	// Two servers can run at one address, each at a port of its own.
	t = tuner("192.168.7.20");
	t.port = 8554;
	proposeSats(t, others, own, kNoList);
	CHECK(sats(t) == four(192, kNoSat, kNoSat, kNoSat));
	others.back().port = 8554;
	proposeSats(t, others, own, kNoList);
	CHECK(sats(t) == four(235, 282, kNoSat, kNoSat));
}

TEST_CASE("satipuse: a satellite is at the input it was chosen for last", "[driver][satipuse]")
{
	InputSats in(tuner("192.168.7.20", 192, 130));
	CHECK(in.sats[0] == 192);
	CHECK(in.sats[1] == 130);
	CHECK(in.sats[2] == kNoSat);
	CHECK(in.sats[3] == kNoSat);

	in.sats[2] = 282;
	CHECK_FALSE(in.chosen(2));
	in.sats[2] = 192;
	CHECK(in.chosen(2));
	CHECK(in.sats[0] == kNoSat);
	CHECK(in.sats[1] == 130);
	CHECK(in.sats[2] == 192);

	// None is no satellite, and may be at every input.
	in.sats[1] = kNoSat;
	CHECK_FALSE(in.chosen(1));
	CHECK(in.sats[0] == kNoSat);
	CHECK(in.sats[2] == 192);
}

TEST_CASE("satipuse: an input whose list is left without a choice does not count as chosen", "[driver][satipuse]")
{
	InputSats in(tuner("192.168.7.20", 130, 192));
	CHECK_FALSE(in.touched);
	CHECK_FALSE(in.chosen(0));
	CHECK_FALSE(in.touched);

	in.sats[3] = 235;
	CHECK_FALSE(in.chosen(3));
	CHECK(in.touched);
	// It stays so, also where the first ones are chosen again.
	in.sats[3] = kNoSat;
	CHECK_FALSE(in.chosen(3));
	CHECK(in.touched);
}

TEST_CASE("satipuse: stepping past the satellite of another input leaves it there", "[driver][satipuse]")
{
	InputSats in(tuner("192.168.7.20", 130, 192));
	in.sats[3] = 130;
	CHECK(in.chosen(3));
	CHECK(in.sats[0] == kNoSat);
	in.sats[3] = 192;
	CHECK(in.chosen(3));
	CHECK(in.sats[0] == 130);
	CHECK(in.sats[1] == kNoSat);
	in.sats[3] = 235;
	CHECK(in.chosen(3));
	CHECK(in.sats[0] == 130);
	CHECK(in.sats[1] == 192);
	CHECK(in.sats[3] == 235);
	in.sats[3] = 282;
	CHECK_FALSE(in.chosen(3));
	CHECK(in.sats[1] == 192);

	// What an input was given itself since stays.
	in.sats[3] = 192;
	CHECK(in.chosen(3));
	in.sats[1] = 235;
	CHECK_FALSE(in.chosen(1));
	in.sats[3] = 282;
	CHECK_FALSE(in.chosen(3));
	CHECK(in.sats[1] == 235);

	in.sats[3] = 235;
	CHECK(in.chosen(3));
	in.sats[1] = kNoSat;
	CHECK_FALSE(in.chosen(1));
	in.sats[3] = 282;
	CHECK_FALSE(in.chosen(3));
	CHECK(in.sats[1] == kNoSat);

	// Past two inputs that had it one after the other: it goes back the same way.
	in.sats[3] = 130;
	CHECK(in.chosen(3));
	in.sats[2] = 130;
	CHECK(in.chosen(2));
	CHECK(in.sats[3] == kNoSat);
	in.sats[2] = 90;
	CHECK(in.chosen(2));
	CHECK(in.sats[0] == kNoSat);
	CHECK(in.sats[3] == 130);
	in.sats[3] = 282;
	CHECK(in.chosen(3));
	CHECK(in.sats[0] == 130);

	// One that is at a third input by now stays there.
	in.sats[3] = 130;
	CHECK(in.chosen(3));
	in.sats[2] = 130;
	CHECK(in.chosen(2));
	in.sats[3] = 235;
	CHECK_FALSE(in.chosen(3));
	CHECK(in.sats[0] == kNoSat);
	CHECK(in.sats[2] == 130);
}

TEST_CASE("satipuse: an orbital position to read", "[driver][satipuse]")
{
	CHECK(positionText(192) == "19.2\xc2\xb0" "E");
	CHECK(positionText(-8) == "0.8\xc2\xb0" "W");
	CHECK(positionText(-300) == "30.0\xc2\xb0" "W");
	CHECK(positionText(0) == "0.0\xc2\xb0" "E");
}
