/*
 * test_tostring.cpp - tests that to_string() works with and without the
 * std:: prefix in a file that includes system/helpers.h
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
 * system/helpers.h makes std::to_string() callable as to_string() in the
 * global namespace. A file that includes it can also call
 * std::to_string() by its full name and give a class a member named
 * to_string.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

namespace {

struct Labelled
{
	std::string to_string() const { return "labelled"; }
};

}

TEST_CASE("to_string() converts numbers with and without the std prefix", "[helpers][to_string]")
{
	CHECK(std::to_string(42) == "42");
	CHECK(to_string(42u) == "42");
	CHECK(to_string(-7L) == "-7");
	CHECK(::to_string(7ULL) == "7");
}

TEST_CASE("a member named to_string is its own function", "[helpers][to_string]")
{
	Labelled l;
	CHECK(l.to_string() == "labelled");
	CHECK(to_string(1) == "1");
}
