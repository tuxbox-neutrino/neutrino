/*
 * test_safemkdir.cpp - tests for the directory safe_mkdir() makes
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
 * safe_mkdir() asks mkdir() for a directory once statfs() has read the file
 * system of its parent, and that is not jffs2. Slashes at the end of the
 * path name the same directory, as many as there are. A path without a
 * slash before its last part, or whose parent does not exist, makes
 * nothing.
 */

#include "support/catch.hpp"

#include <cstdlib>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include <system/helpers.h>

namespace
{

/* A folder of the case's own, removed however the case ends. */
struct Folder
{
	std::string dir;

	Folder()
	{
		char made[] = "/tmp/test_safemkdir_XXXXXX";
		REQUIRE(mkdtemp(made) != NULL);
		dir = made;
	}

	~Folder()
	{
		(void) system(("rm -rf " + dir).c_str());
	}

	private:
		Folder(const Folder &);
		Folder &operator=(const Folder &);
};

bool isDir(const std::string &path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

} // namespace

TEST_CASE("a directory named with more than one slash at the end is made", "[helpers][safe_mkdir]")
{
	Folder f;
	CHECK(safe_mkdir(f.dir + "/two//") == 0);
	CHECK(isDir(f.dir + "/two"));
	CHECK(safe_mkdir(f.dir + "/three///") == 0);
	CHECK(isDir(f.dir + "/three"));
}

TEST_CASE("a directory named with one slash at the end or none is made", "[helpers][safe_mkdir]")
{
	Folder f;
	CHECK(safe_mkdir(f.dir + "/one/") == 0);
	CHECK(isDir(f.dir + "/one"));
	CHECK(safe_mkdir(f.dir + "/none") == 0);
	CHECK(isDir(f.dir + "/none"));
}

TEST_CASE("a directory whose parent does not exist is not made", "[helpers][safe_mkdir]")
{
	Folder f;
	CHECK(safe_mkdir(f.dir + "/gone/child") == -1);
	CHECK(safe_mkdir(f.dir + "/gone/child//") == -1);
	CHECK(!isDir(f.dir + "/gone"));
}

TEST_CASE("a path that names no parent makes nothing", "[helpers][safe_mkdir]")
{
	CHECK(safe_mkdir("") == -1);
	CHECK(safe_mkdir("/") == -1);
	CHECK(safe_mkdir("//") == -1);
	CHECK(safe_mkdir("plain") == -1);
	CHECK(safe_mkdir("plain//") == -1);
}
