/*
 * test_scriptfilehelpers.cpp - what exist() and empty() of the scripts answer
 *
 * Copyright (C) 2026 Tuxbox-Project
 * https://github.com/tuxbox-neutrino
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
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * ScriptFileHelpers::Exist() looks at the name itself, so a link that leads
 * nowhere is one, and a name that is not there is no error.
 */

#include "support/catch.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include <scriptapi/script_filehelpers.h>

namespace
{

/* A folder of the case's own, removed however the case ends. */
struct Folder
{
	std::string dir;

	Folder()
	{
		char made[] = "/tmp/test_scriptfilehelpers_XXXXXX";
		REQUIRE(mkdtemp(made) != NULL);
		dir = made;
	}

	~Folder()
	{
		(void) system(("chmod -R u+rwx " + dir + "; rm -rf " + dir).c_str());
	}

	std::string operator()(const std::string &name) const { return dir + "/" + name; }

	private:
		Folder(const Folder &);
		Folder &operator=(const Folder &);
};

void put(const std::string &path, const std::string &text)
{
	std::ofstream f(path.c_str(), std::ios::binary);
	f << text;
	REQUIRE(f.good());
}

/* 'y' and 'n' for the answer, 'e' for an error. */
char exist(const std::string &path, const char *flags)
{
	bool result = false;
	ScriptFileHelpers::Error error;
	if (!ScriptFileHelpers::Exist(path.c_str(), flags, result, error))
		return 'e';
	return result ? 'y' : 'n';
}

char empty(const std::string &path)
{
	bool result = false;
	ScriptFileHelpers::Error error;
	if (!ScriptFileHelpers::IsEmpty(path.c_str(), result, error))
		return error.msg.empty() ? '?' : 'e';
	return result ? 'y' : 'n';
}

} // namespace

TEST_CASE("a script asks what stands under a name", "[scriptapi][filehelpers]")
{
	Folder f;
	put(f("file"), "x");
	REQUIRE(mkdir(f("dir").c_str(), 0755) == 0);
	REQUIRE(symlink("file", f("link").c_str()) == 0);
	REQUIRE(symlink("dir", f("dirlink").c_str()) == 0);
	REQUIRE(symlink("nowhere", f("dangling").c_str()) == 0);

	CHECK(exist(f("file"), "f") == 'y');
	CHECK(exist(f("dir"), "d") == 'y');
	CHECK(exist(f("link"), "l") == 'y');
	CHECK(exist(f("dirlink"), "l") == 'y');
	CHECK(exist(f("dangling"), "l") == 'y');

	CHECK(exist(f("file"), "l") == 'n');
	CHECK(exist(f("file"), "d") == 'n');
	CHECK(exist(f("link"), "f") == 'n');
	CHECK(exist(f("dirlink"), "d") == 'n');
	CHECK(exist(f("dangling"), "f") == 'n');
	CHECK(exist(f("dangling"), "d") == 'n');

	CHECK(exist(f("none"), "f") == 'n');
	CHECK(exist(f("none"), "l") == 'n');
	CHECK(exist(f("file/none"), "l") == 'n');
	CHECK(exist(f("none"), "x") == 'n');
	CHECK(exist(f("file"), "x") == 'e');
	CHECK(exist(f("file"), "") == 'e');
}

TEST_CASE("a script asks whether a file is empty", "[scriptapi][filehelpers]")
{
	Folder f;
	put(f("file"), "x");
	put(f("nothing"), "");
	REQUIRE(symlink("nothing", f("link").c_str()) == 0);
	REQUIRE(symlink("nowhere", f("dangling").c_str()) == 0);

	CHECK(empty(f("file")) == 'n');
	CHECK(empty(f("nothing")) == 'y');
	CHECK(empty(f("link")) == 'y');
	CHECK(empty(f("none")) == 'e');
	CHECK(empty(f("dangling")) == 'e');
	CHECK(empty(f.dir) == 'e');
}
