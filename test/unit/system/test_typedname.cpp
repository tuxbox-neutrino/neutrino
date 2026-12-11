/*
 * test_typedname.cpp - tests for the file name typed into a dialog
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
 * A name typed for a playlist, a theme, a key layout or the settings becomes
 * a file in a known folder. What is left of it names a file in that folder
 * and nowhere else, or it is empty and nothing is saved.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

TEST_CASE("a typed name loses its slashes", "[helpers][typedname]")
{
	CHECK(typedFileName("a/b") == "ab");
	CHECK(typedFileName("../../etc/x") == "....etcx");
}

TEST_CASE("a typed name loses its control characters", "[helpers][typedname]")
{
	CHECK(typedFileName("a\tb\n") == "ab");
}

TEST_CASE("spaces at both ends of a typed name are dropped", "[helpers][typedname]")
{
	CHECK(typedFileName("  name  ") == "name");
}

TEST_CASE("a typed suffix is dropped once from the end", "[helpers][typedname]")
{
	CHECK(typedFileName("list.m3u", ".m3u") == "list");
	CHECK(typedFileName("list.m3u.m3u", ".m3u") == "list.m3u");
	// only at the end: elsewhere in the name it stays
	CHECK(typedFileName("mix.m3u.alt", ".m3u") == "mix.m3u.alt");
	CHECK(typedFileName("mix.m3u.alt.m3u", ".m3u") == "mix.m3u.alt");
}

TEST_CASE("a space before a typed suffix stays, and no suffix drops nothing", "[helpers][typedname]")
{
	CHECK(typedFileName("a .theme", ".theme") == "a ");
	CHECK(typedFileName("keys_box.conf") == "keys_box.conf");
}

TEST_CASE("a name of nothing but dots, or of nothing, gives no name", "[helpers][typedname]")
{
	CHECK(typedFileName(".") == "");
	CHECK(typedFileName("..") == "");
	CHECK(typedFileName("../") == "");
	CHECK(typedFileName("...") == "");
	CHECK(typedFileName("") == "");
	CHECK(typedFileName(".theme", ".theme") == "");
	CHECK(typedFileName("..theme", ".theme") == "");
}
