/*
 * test_flashfile.cpp - tests for the image file the flash manager holds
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
 * The cases work on real files in a directory of their own.
 */

#include "support/catch.hpp"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <utility>

#include <gui/flash/flash_file.h>

namespace
{

class ScratchDir
{
public:
	ScratchDir()
	{
		char name[] = "/tmp/flashfile-XXXXXX";
		const char *made = mkdtemp(name);
		REQUIRE(made != NULL);
		dir = made;
	}
	~ScratchDir()
	{
		static const char *const names[] = { "image.zip", "other.zip", "link.zip", "sub", "fifo" };
		for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
			remove(at(names[i]).c_str());
		rmdir(dir.c_str());
	}
	std::string at(const char *name) const { return dir + "/" + name; }

private:
	std::string dir;
};

void writeFile(const std::string &path, const char *text)
{
	FILE *fp = fopen(path.c_str(), "w");
	REQUIRE(fp != NULL);
	fputs(text, fp);
	fclose(fp);
}

std::string readFile(const std::string &path)
{
	char buffer[64] = "";
	FILE *fp = fopen(path.c_str(), "r");
	if (fp == NULL)
		return "";
	const size_t got = fread(buffer, 1, sizeof(buffer), fp);
	fclose(fp);
	return std::string(buffer, got);
}

/* The clock of the file system goes in steps of a few milliseconds. */
void nextTimeStamp()
{
	usleep(50000);
}

} // namespace

TEST_CASE("a held image file is unchanged as long as nothing touches it", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	CFlashFile file;
	REQUIRE(file.open(dir.at("image.zip")));
	CHECK(file.path() == dir.at("image.zip"));
	CHECK(readFile(file.readPath()) == "first");
	CHECK(file.unchanged());
}

TEST_CASE("a deleted image file is noticed", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	CFlashFile file;
	REQUIRE(file.open(dir.at("image.zip")));
	unlink(dir.at("image.zip").c_str());
	CHECK_FALSE(file.unchanged());
	CHECK(readFile(file.readPath()) == "first");
}

TEST_CASE("another file of the same size and time in its place is noticed", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	CFlashFile file;
	REQUIRE(file.open(dir.at("image.zip")));

	struct stat st;
	REQUIRE(stat(dir.at("image.zip").c_str(), &st) == 0);
	writeFile(dir.at("other.zip"), "other");
	const struct timespec times[2] = { st.st_atim, st.st_mtim };
	REQUIRE(utimensat(AT_FDCWD, dir.at("other.zip").c_str(), times, 0) == 0);
	REQUIRE(rename(dir.at("other.zip").c_str(), dir.at("image.zip").c_str()) == 0);
	CHECK_FALSE(file.unchanged());
	CHECK(readFile(file.readPath()) == "first");
}

TEST_CASE("the same content written to the image file again is noticed", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	CFlashFile file;
	REQUIRE(file.open(dir.at("image.zip")));
	nextTimeStamp();
	writeFile(dir.at("image.zip"), "first");
	CHECK_FALSE(file.unchanged());
}

TEST_CASE("a link that leads to another image is noticed until it leads back", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	writeFile(dir.at("other.zip"), "other");
	REQUIRE(symlink("image.zip", dir.at("link.zip").c_str()) == 0);
	CFlashFile file;
	REQUIRE(file.open(dir.at("link.zip")));
	CHECK(file.unchanged());

	unlink(dir.at("link.zip").c_str());
	REQUIRE(symlink("other.zip", dir.at("link.zip").c_str()) == 0);
	CHECK_FALSE(file.unchanged());
	CHECK(readFile(file.readPath()) == "first");

	unlink(dir.at("link.zip").c_str());
	REQUIRE(symlink("image.zip", dir.at("link.zip").c_str()) == 0);
	CHECK(file.unchanged());
}

TEST_CASE("a closed image file is held no longer", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	CFlashFile file;
	CHECK_FALSE(file.unchanged());
	CHECK(file.readPath().empty());
	REQUIRE(file.open(dir.at("image.zip")));
	file.close();
	CHECK_FALSE(file.unchanged());
	CHECK(file.readPath().empty());
	CHECK(file.path().empty());
}

TEST_CASE("a moved image file is held by the new owner alone", "[flashfile]")
{
	ScratchDir dir;
	writeFile(dir.at("image.zip"), "first");
	writeFile(dir.at("other.zip"), "other");
	CFlashFile file;
	REQUIRE(file.open(dir.at("image.zip")));

	CFlashFile moved(std::move(file));
	CHECK(moved.unchanged());
	CHECK_FALSE(file.unchanged());

	/* assigned over another one, which is closed by it */
	CFlashFile target;
	REQUIRE(target.open(dir.at("other.zip")));
	const std::string before = target.readPath();
	target = std::move(moved);
	CHECK(target.unchanged());
	CHECK(target.path() == dir.at("image.zip"));
	CHECK(readFile(target.readPath()) == "first");
	CHECK_FALSE(moved.unchanged());
	CHECK(readFile(before) != "other");
}

TEST_CASE("only a regular file is taken as an image", "[flashfile]")
{
	ScratchDir dir;
	REQUIRE(mkdir(dir.at("sub").c_str(), 0700) == 0);
	REQUIRE(mkfifo(dir.at("fifo").c_str(), 0600) == 0);
	CFlashFile file;
	CHECK_FALSE(file.open(dir.at("sub")));
	/* nobody writes to it: a plain open() would wait for that */
	CHECK_FALSE(file.open(dir.at("fifo")));
	CHECK_FALSE(file.open(dir.at("missing.zip")));
	CHECK_FALSE(file.unchanged());
	CHECK(file.readPath().empty());

	/* a refused one leaves nothing of the one held before */
	writeFile(dir.at("image.zip"), "first");
	REQUIRE(file.open(dir.at("image.zip")));
	CHECK_FALSE(file.open(dir.at("sub")));
	CHECK(file.path().empty());
}
