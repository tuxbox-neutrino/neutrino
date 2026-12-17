/*
 * test_screenshotname.cpp - tests for the name of a picture of the screen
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
 * A picture of the screen is written to /tmp/<name>.png, with the name a
 * script or a web request gives. A name that names a file directly in /tmp
 * is taken; one with a slash or an ASCII control character in it, or an
 * empty one, is refused, and so is one beginning with neutrino- and the
 * name lcd4linux, the names of the pictures the box takes or reads itself.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

TEST_CASE("a plain picture name is taken", "[helpers][screenshotname]")
{
	CHECK(screenshotNameOk("screenshot"));
	CHECK(screenshotNameOk("freeze"));
	CHECK(screenshotNameOk("mein bild"));
	// .png is appended to every name: here it is part of the name
	CHECK(screenshotNameOk("x.png"));
	CHECK(screenshotNameOk("bild-\xc3\xa4"));
}

TEST_CASE("a picture name with a slash, or an empty one, is refused", "[helpers][screenshotname]")
{
	CHECK_FALSE(screenshotNameOk(""));
	CHECK_FALSE(screenshotNameOk("a/b"));
	CHECK_FALSE(screenshotNameOk("../x"));
	CHECK_FALSE(screenshotNameOk("/"));
	CHECK_FALSE(screenshotNameOk("x/"));
}

TEST_CASE("a picture name with an ASCII control character is refused", "[helpers][screenshotname]")
{
	// every byte below 0x20, a NUL among them, inside a name
	for (int c = 0; c < 0x20; c++) {
		INFO("byte " << c);
		CHECK_FALSE(screenshotNameOk(std::string("a") + (char) c + "b"));
	}
	CHECK_FALSE(screenshotNameOk("a\n"));
	CHECK_FALSE(screenshotNameOk("\x1b[31m"));
	CHECK_FALSE(screenshotNameOk("a\x7f"));
}

TEST_CASE("every other byte may stand in a picture name", "[helpers][screenshotname]")
{
	// each byte from 0x20 to 0xff but the slash and 0x7f, inside a name
	for (int c = 0x20; c < 0x100; c++) {
		if (c == '/' || c == 0x7f)
			continue;
		INFO("byte " << c);
		CHECK(screenshotNameOk(std::string("a") + (char) c + "b"));
	}
}

TEST_CASE("the names of the box's own pictures are refused", "[helpers][screenshotname]")
{
	// the pictures of REST and MCP, the one being taken, and a display's
	CHECK_FALSE(screenshotNameOk("neutrino-screenshot"));
	CHECK_FALSE(screenshotNameOk("neutrino-screenshot-taking"));
	CHECK_FALSE(screenshotNameOk("neutrino-display-lcd4linux"));
	CHECK_FALSE(screenshotNameOk("neutrino-display-graphlcd"));
	CHECK_FALSE(screenshotNameOk("neutrino-"));
	// the picture LCD4Linux draws, which the display capture copies
	CHECK_FALSE(screenshotNameOk("lcd4linux"));
	// only the beginning counts, and lcd4linux only as the whole name
	CHECK(screenshotNameOk("lcd4linux2"));
	CHECK(screenshotNameOk("my-lcd4linux"));
	CHECK(screenshotNameOk("neutrino"));
	CHECK(screenshotNameOk("my-neutrino-screenshot"));
	CHECK(screenshotNameOk("Neutrino-screenshot"));
}

TEST_CASE("a picture name of dots alone names a file in /tmp", "[helpers][screenshotname]")
{
	// between /tmp/ and .png they make /tmp/..png and /tmp/...png
	CHECK(screenshotNameOk("."));
	CHECK(screenshotNameOk(".."));
}
