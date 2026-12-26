/*
 * test_xmltvtime.cpp - tests for the times in an XMLTV guide
 *
 * Copyright (C) 2026 Tuxbox-Project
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
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include "support/catch.hpp"

#include <eitd/xmltvtime.h>

// 2026-12-26 13:00:00 UTC
static const time_t kOnePm = 1798290000;

TEST_CASE("an XMLTV time is the wall clock of the zone it names", "[xmltvtime]")
{
	REQUIRE(xmltvTime("20261226130000 +0000") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 +0100") == kOnePm - 3600);
	REQUIRE(xmltvTime("20261226130000 -0500") == kOnePm + 5 * 3600);
	REQUIRE(xmltvTime("20261226130000 +0530") == kOnePm - 5 * 3600 - 1800);
	REQUIRE(xmltvTime("20261226130000+0100") == kOnePm - 3600);
	REQUIRE(xmltvTime(" 20261226130000\t+0100 ") == kOnePm - 3600);
}

TEST_CASE("the zone of an XMLTV time may have a colon or no minutes", "[xmltvtime]")
{
	REQUIRE(xmltvTime("20261226130000 +01:00") == kOnePm - 3600);
	REQUIRE(xmltvTime("20261226130000 +05:30") == kOnePm - 5 * 3600 - 1800);
	REQUIRE(xmltvTime("20261226130000 -03:30") == kOnePm + 3 * 3600 + 1800);
	REQUIRE(xmltvTime("20261226130000 +01") == kOnePm - 3600);
	// what follows the hours is no part of the zone
	REQUIRE(xmltvTime("20261226130000 +01-30") == kOnePm - 3600);
	REQUIRE(xmltvTime("20261226130000 +01 30") == kOnePm - 3600);
	REQUIRE(xmltvTime("20261226130000 +01: 30") == kOnePm - 3600);
}

TEST_CASE("an XMLTV time without a signed zone is UTC", "[xmltvtime]")
{
	REQUIRE(xmltvTime("20261226130000") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 UTC") == kOnePm);
	REQUIRE(xmltvTime("20261226130000Z") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 +") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 0200") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 + 0100") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 +-0100") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 +:30") == kOnePm);
	REQUIRE(xmltvTime("20261226130000 -:30") == kOnePm);
}

TEST_CASE("an XMLTV time may end early", "[xmltvtime]")
{
	REQUIRE(xmltvTime("202612261300") == kOnePm);
	REQUIRE(xmltvTime("202612261300 +0100") == kOnePm - 3600);
	REQUIRE(xmltvTime("2026122613 -0500") == kOnePm + 5 * 3600);
	REQUIRE(xmltvTime("20261226") == kOnePm - 13 * 3600);
	// 1 December and 1 January 2026, 00:00:00 UTC
	REQUIRE(xmltvTime("202612") == 1796083200);
	REQUIRE(xmltvTime("2026") == 1767225600);
}

TEST_CASE("what is no XMLTV time is negative", "[xmltvtime]")
{
	REQUIRE(xmltvTime(NULL) < 0);
	REQUIRE(xmltvTime("") < 0);
	REQUIRE(xmltvTime("tomorrow") < 0);
	// the zone does not turn it into a time
	REQUIRE(xmltvTime("00000000000000 -0500") == -1);
	REQUIRE(xmltvTime("19000101000000 -0500") == -1);
	REQUIRE(xmltvTime("19691231235959 -0500") == -1);
}
