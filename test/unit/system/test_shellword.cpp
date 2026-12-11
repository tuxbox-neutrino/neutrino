/*
 * test_shellword.cpp - tests for a value handed to the shell as one word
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
 * The cases hand each word to /bin/sh and read back how many words it saw
 * and the first of them, so the shell itself says whether it took the value
 * as it is.
 */

#include "support/catch.hpp"

#include <cstdio>
#include <string>

#include <system/helpers.h>

namespace
{

/* What /bin/sh makes of word as the arguments of "set --": the number of
   words and the first, as "<number>|<first>"; status is what pclose
   reports. */
std::string throughShell(const std::string &word, int &status)
{
	const std::string cmd = "set -- " + word + "; printf '%s|%s' \"$#\" \"$1\"";
	FILE *p = popen(cmd.c_str(), "r");
	REQUIRE(p != NULL);
	std::string out;
	char buf[256];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), p)) > 0)
		out.append(buf, n);
	status = pclose(p);
	return out;
}

} // namespace

TEST_CASE("a value is put in single quotes, a quote in it closed, escaped and opened again", "[helpers][shellword]")
{
	CHECK(shellWord("records") == "'records'");
	CHECK(shellWord("") == "''");
	CHECK(shellWord("it's") == "'it'\\''s'");
}

TEST_CASE("the shell reads a quoted value back as one word, unchanged", "[helpers][shellword]")
{
	const char *values[] = {
		"records",
		"it's",
		"$(echo X)",
		"`echo X`",
		"a\"b",
		"a\\\\b",
		"$HOME",
		"x;y",
		" a b ",
		"*",
		""
	};
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
	{
		const std::string v = values[i];
		CAPTURE(v);
		int status = -1;
		CHECK(throughShell(shellWord(v), status) == "1|" + v);
		CHECK(status == 0);
	}
}
