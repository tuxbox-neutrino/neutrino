/*
 * test_snrscale.cpp - a signal to noise ratio in decibels as a share
 *
 * Copyright (C) 2026 Tuxbox-Project (signal to noise ratio in decibels, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <zapit/snrscale.h>

#include <stdint.h>

using snrscale::share;

TEST_CASE("a ratio in decibels is a share of what counts as full on its way", "[zapit][snrscale]")
{
	const delivery_system_t sat[] = { DVB_S, DVB_S2, DVB_S2X };
	for (delivery_system_t by : sat)
	{
		CHECK(share(4000, by) == 65535 / 4);
		CHECK(share(8000, by) == 65535 / 2);
		CHECK(share(16000, by) == 65535);
	}
	const delivery_system_t terrestrial[] = { DVB_T, DVB_T2 };
	for (delivery_system_t by : terrestrial)
	{
		CHECK(share(14500, by) == 65535 / 2);
		CHECK(share(29000, by) == 65535);
	}
	const delivery_system_t cable[] = { DVB_C, DVB_C2 };
	for (delivery_system_t by : cable)
	{
		CHECK(share(21000, by) == 65535 / 2);
		CHECK(share(42000, by) == 65535);
	}
}

TEST_CASE("a frontend that was told no way of sending yet counts as one for satellite", "[zapit][snrscale]")
{
	CHECK(share(8000, UNKNOWN_DS) == 65535 / 2);
	CHECK(share(16000, UNKNOWN_DS) == 65535);
}

TEST_CASE("a ratio in decibels above full is full", "[zapit][snrscale]")
{
	CHECK(share(16001, DVB_S2) == 65535);
	CHECK(share(45000, DVB_C) == 65535);
	CHECK(share(INT64_MAX, DVB_T2) == 65535);
}

TEST_CASE("at 0 dB and below the share is 0", "[zapit][snrscale]")
{
	CHECK(share(0, DVB_S2) == 0);
	CHECK(share(-1, DVB_S2) == 0);
	CHECK(share(-1500, DVB_S2) == 0);
	CHECK(share(INT64_MIN, DVB_T2) == 0);
}
