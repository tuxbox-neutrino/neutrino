/*
 * test_flashunpack.cpp - tests for following what the ofgwrite handoff unpacks
 *
 * Copyright (C) 2027 Tuxbox-Project (tests)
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
 * The directories have the names and the depth the handoff gives them.
 */

#include "support/catch.hpp"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <string>

#include <gui/flash/flash_unpack.h>

namespace
{

int removeEntry(const char *path, const struct stat *, int, struct FTW *)
{
	return remove(path);
}

/* A place for the archive and the other one the handoff can take. */
class Places
{
public:
	Places()
	{
		char name[] = "/tmp/flashunpack-XXXXXX";
		const char *made = mkdtemp(name);
		REQUIRE(made != NULL);
		base = made;
		folder("stick");
		folder("other");
	}
	~Places() { nftw(base.c_str(), removeEntry, 8, FTW_DEPTH | FTW_PHYS); }

	std::string at(const std::string &name) const { return base + "/" + name; }
	std::string archive() const { return at("stick/image.zip"); }

	void folder(const std::string &name) const { REQUIRE(mkdir(at(name).c_str(), 0755) == 0); }
	void file(const std::string &name, size_t size) const
	{
		FILE *fp = fopen(at(name).c_str(), "w");
		REQUIRE(fp != NULL);
		const std::string content(size, 'x');
		CHECK(fwrite(content.data(), 1, size, fp) == size);
		fclose(fp);
	}

private:
	std::string base;
};

} // namespace

TEST_CASE("the bar for the unpacking follows the files in the new directory", "[flashunpack]")
{
	const Places places;
	CFlashUnpack unpack(places.archive(), 1000, places.at("other"));
	CHECK(unpack.percent() == 0);

	places.folder("stick/ofgwrite-handoff-aB3xYz");
	CHECK(unpack.percent() == 0);
	places.folder("stick/ofgwrite-handoff-aB3xYz/zgemma");
	places.folder("stick/ofgwrite-handoff-aB3xYz/zgemma/h7");
	places.file("stick/ofgwrite-handoff-aB3xYz/zgemma/h7/kernel.bin", 250);
	CHECK(unpack.percent() == 25);
	places.file("stick/ofgwrite-handoff-aB3xYz/zgemma/h7/rootfs.tar.bz2", 745);
	CHECK(unpack.percent() == 99);
	places.file("stick/ofgwrite-handoff-aB3xYz/imageversion", 5);
	CHECK(unpack.percent() == 100);
	places.file("stick/ofgwrite-handoff-aB3xYz/more", 500);
	CHECK(unpack.percent() == 100);
}

TEST_CASE("a directory an earlier flash left behind does not count", "[flashunpack]")
{
	const Places places;
	places.folder("stick/ofgwrite-handoff-old");
	places.file("stick/ofgwrite-handoff-old/rootfs.tar.bz2", 1000);
	places.folder("other/ofgwrite-handoff-old");
	places.file("other/ofgwrite-handoff-old/rootfs.tar.bz2", 1000);
	CFlashUnpack unpack(places.archive(), 1000, places.at("other"));
	CHECK(unpack.percent() == 0);

	places.folder("stick/something-new");
	places.file("stick/something-new/file", 1000);
	places.file("stick/ofgwrite-handoff-file", 1000);
	CHECK(unpack.percent() == 0);

	places.folder("stick/ofgwrite-handoff-new");
	places.file("stick/ofgwrite-handoff-new/rootfs.tar.bz2", 400);
	CHECK(unpack.percent() == 40);
}

TEST_CASE("unpacking in the other place is followed as well", "[flashunpack]")
{
	const Places places;
	CFlashUnpack unpack(places.archive(), 1000, places.at("other"));
	places.folder("other/ofgwrite-handoff-new");
	places.file("other/ofgwrite-handoff-new/rootfs.tar.bz2", 300);
	CHECK(unpack.percent() == 30);
}

TEST_CASE("the bar for the unpacking never goes back", "[flashunpack]")
{
	const Places places;
	CFlashUnpack unpack(places.archive(), 1000, places.at("other"));
	places.folder("stick/ofgwrite-handoff-new");
	places.file("stick/ofgwrite-handoff-new/rootfs.tar.bz2", 800);
	REQUIRE(unpack.percent() == 80);
	places.file("stick/ofgwrite-handoff-new/rootfs.tar.bz2", 100);
	CHECK(unpack.percent() == 80);
	remove(places.at("stick/ofgwrite-handoff-new/rootfs.tar.bz2").c_str());
	remove(places.at("stick/ofgwrite-handoff-new").c_str());
	CHECK(unpack.percent() == 80);
}

TEST_CASE("without the size of all files there is no bar for the unpacking", "[flashunpack]")
{
	const Places places;
	CFlashUnpack unpack(places.archive(), 0, places.at("other"));
	CHECK(unpack.percent() == -1);
	places.folder("stick/ofgwrite-handoff-new");
	places.file("stick/ofgwrite-handoff-new/rootfs.tar.bz2", 800);
	CHECK(unpack.percent() == -1);
}
