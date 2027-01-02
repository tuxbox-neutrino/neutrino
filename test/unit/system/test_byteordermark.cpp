/*
 * test_byteordermark.cpp - tests for a byte order mark before a line
 *
 * Copyright (C) 2027 Tuxbox-Project (tests)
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
 * Some editors put a byte order mark, EF BB BF, in front of a text file. It
 * belongs to none of the keys of a .cfg file, so the first line is read as if
 * it was not there. Anywhere else, or cut short, it is text like any other.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

TEST_CASE("a byte order mark before a line is no part of it", "[helpers][byteordermark]")
{
	CHECK(withoutByteOrderMark("\xef\xbb\xbf" "type=3") == "type=3");
	CHECK(withoutByteOrderMark("\xef\xbb\xbf") == "");
}

TEST_CASE("a line without the mark stays as it is", "[helpers][byteordermark]")
{
	CHECK(withoutByteOrderMark("type=3") == "type=3");
	CHECK(withoutByteOrderMark("") == "");
}

TEST_CASE("only the whole mark at the start counts", "[helpers][byteordermark]")
{
	CHECK(withoutByteOrderMark("\xef\xbb" "type=3") == "\xef\xbb" "type=3");
	CHECK(withoutByteOrderMark("name=\xef\xbb\xbf") == "name=\xef\xbb\xbf");
}
