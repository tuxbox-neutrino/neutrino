/*
 * test_ccpicturesize.cpp - the size a picture is drawn at
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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
 *
 * ccPictureSize gives the size a picture component takes for the size of
 * its file and the size it is asked for. These cases drive the shipped
 * object.
 */

#include "support/catch.hpp"

#include <gui/components/cc_picture_size.h>

namespace
{

struct Size
{
	int dx;
	int dy;
};

Size sized(int dx_orig, int dy_orig, int w, int h)
{
	Size s = { -1, -1 };
	ccPictureSize(dx_orig, dy_orig, w, h, &s.dx, &s.dy);
	return s;
}

} // namespace

TEST_CASE("a picture asked for at no size keeps its own size", "[gui]")
{
	Size s = sized(400, 300, 0, 0);
	CHECK(s.dx == 400);
	CHECK(s.dy == 300);
}

TEST_CASE("a picture asked for at both sides takes them", "[gui]")
{
	Size s = sized(400, 300, 120, 100);
	CHECK(s.dx == 120);
	CHECK(s.dy == 100);
}

TEST_CASE("a side asked as 0 follows the aspect ratio of the picture", "[gui]")
{
	Size s = sized(400, 300, 0, 150);
	CHECK(s.dx == 200);
	CHECK(s.dy == 150);

	s = sized(400, 300, 200, 0);
	CHECK(s.dx == 200);
	CHECK(s.dy == 150);

	// cut to whole pixels
	s = sized(400, 300, 0, 101);
	CHECK(s.dx == 134);
	CHECK(s.dy == 101);

	s = sized(400, 300, 101, 0);
	CHECK(s.dx == 101);
	CHECK(s.dy == 75);
}

TEST_CASE("a side asked as 0 stays 0 for a picture with a side of 0 or less", "[gui]")
{
	// a file whose size cannot be read
	Size s = sized(0, 0, 0, 135);
	CHECK(s.dx == 0);
	CHECK(s.dy == 135);

	s = sized(0, 0, 200, 0);
	CHECK(s.dx == 200);
	CHECK(s.dy == 0);

	s = sized(0, 0, 0, 0);
	CHECK(s.dx == 0);
	CHECK(s.dy == 0);

	// a header that gives one side or both as 0 or less
	s = sized(400, 0, 0, 135);
	CHECK(s.dx == 0);
	CHECK(s.dy == 135);

	s = sized(0, 300, 200, 0);
	CHECK(s.dx == 200);
	CHECK(s.dy == 0);

	s = sized(400, -300, 0, 135);
	CHECK(s.dx == 0);
	CHECK(s.dy == 135);

	s = sized(400, -300, 200, 0);
	CHECK(s.dx == 200);
	CHECK(s.dy == 0);

	s = sized(-400, 300, 0, 135);
	CHECK(s.dx == 0);
	CHECK(s.dy == 135);

	s = sized(-400, 300, 200, 0);
	CHECK(s.dx == 200);
	CHECK(s.dy == 0);

	s = sized(-400, -300, 0, 135);
	CHECK(s.dx == 0);
	CHECK(s.dy == 135);

	s = sized(-400, -300, 200, 0);
	CHECK(s.dx == 200);
	CHECK(s.dy == 0);
}
