/*
 * test_bouquetfreq.cpp - the frequency of a bouquet entry as a frequency id
 *
 * Copyright (C) 2026 Tuxbox-Project (frequency of a bouquet entry, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <zapit/bouquetfreq.h>

using bouquetfreq::id;

TEST_CASE("an id written by Neutrino stays as it is", "[zapit][bouquetfreq]")
{
	CHECK(id(0, false) == 0);
	CHECK(id(11494, false) == 11494);
	CHECK(id(650, false) == 650);
	CHECK(id(1130, true) == 1130);
	CHECK(id(8580, true) == 8580);
	CHECK(id(20185, false) == 20185);
	CHECK(id(21750, false) == 21750);
}

TEST_CASE("a frequency in kHz becomes the id of its transponder", "[zapit][bouquetfreq]")
{
	CHECK(id(11494000, false) == 11494);
	CHECK(id(3400000, false) == 3400);
	CHECK(id(21750000, false) == 21750);
	CHECK(id(650000, false) == 650);
	CHECK(id(47000, true) == 470);
	CHECK(id(113000, true) == 1130);
	CHECK(id(858000, true) == 8580);
}

TEST_CASE("a frequency in Hz becomes the same id as in kHz", "[zapit][bouquetfreq]")
{
	CHECK(id(650000000, false) == 650);
	CHECK(id(177500000, false) == id(177500, false));
	CHECK(id(47000000, true) == 470);
	CHECK(id(113000000, true) == 1130);
	CHECK(id(858000000, true) == 8580);
}
