/*
 * test_cutstring.cpp - tests how cutString() shortens a text to a width
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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
 *
 * The font of the suite is ten pixels wide for each character and stops at
 * one that is not whole, as the font of the program does.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

TEST_CASE("a text that fits is not cut", "[cutstring]")
{
	CHECK(cutString("Wohnzimmer", 0, 100) == "Wohnzimmer");
	CHECK(cutString(" Wohnzimmer ", 0, 100) == "Wohnzimmer");
}

TEST_CASE("a text that is too wide ends in dots within the width", "[cutstring]")
{
	CHECK(cutString("Wohnzimmer", 0, 90) == "Wohnzi...");
	CHECK(cutString("Wohnzimmer oben", 0, 140) == "Wohnzimmer...");
}

TEST_CASE("a text is cut between its characters", "[cutstring]")
{
	// two bytes
	CHECK(cutString("Obergescho\xc3\x9f links", 0, 140) == "Obergescho\xc3\x9f...");
	CHECK(cutString("Obergescho\xc3\x9f links", 0, 130) == "Obergescho...");
	// three
	CHECK(cutString("Miete \xe2\x82\xac 500", 0, 90) == "Miete...");
	// and four
	CHECK(cutString("Kino \xf0\x9f\x8e\xac oben", 0, 80) == "Kino...");
}
