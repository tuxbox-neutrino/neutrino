/*
 * test_timerclock.cpp - tests for the moment the timers go by the box's clock
 *
 * Copyright (C) 2026 Tuxbox-Project (timers without the time of a broadcast)
 *
 * License: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include "support/catch.hpp"

#include <string.h>
#include <sys/timex.h>

#include <timerd/timerclock.h>

using timerclock::kBroadcastOnlyS;
using timerclock::known;

TEST_CASE("timerclock: the time of a broadcast counts at once", "[timerd][timerclock]")
{
	CHECK(known(true, 0, TIME_ERROR));
	CHECK(known(true, 0, -1));
	CHECK(known(true, 0, TIME_OK));
}

TEST_CASE("timerclock: a clock that a time service keeps counts where no broadcast comes", "[timerd][timerclock]")
{
	/* Not at once: a program that starts on a box whose clock is kept would
	   have its timers fire before anybody listens to them. */
	CHECK_FALSE(known(false, 0, TIME_OK));
	CHECK_FALSE(known(false, kBroadcastOnlyS - 1, TIME_OK));
	CHECK(known(false, kBroadcastOnlyS, TIME_OK));
	CHECK(known(false, 86400, TIME_OK));
	// Around a leap second the clock is kept as well.
	CHECK(known(false, kBroadcastOnlyS, TIME_INS));
	CHECK(known(false, kBroadcastOnlyS, TIME_DEL));
	CHECK(known(false, kBroadcastOnlyS, TIME_OOP));
	CHECK(known(false, kBroadcastOnlyS, TIME_WAIT));
}

TEST_CASE("timerclock: a clock that nobody keeps never counts", "[timerd][timerclock]")
{
	CHECK_FALSE(known(false, kBroadcastOnlyS, TIME_ERROR));
	CHECK_FALSE(known(false, 86400, TIME_ERROR));
	CHECK_FALSE(known(false, 86400, -1));
}

TEST_CASE("timerclock: the kernel is asked what it says of its clock", "[timerd][timerclock]")
{
	struct timex t;
	memset(&t, 0, sizeof(t));
	const int before = adjtimex(&t);
	const int got = timerclock::kernelState();
	memset(&t, 0, sizeof(t));
	const int after = adjtimex(&t);
	// The state can change between two questions.
	CHECK((got == before || got == after));
}
