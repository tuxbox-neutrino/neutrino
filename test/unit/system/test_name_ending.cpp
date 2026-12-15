/*
 * test_name_ending.cpp - the name a fetched picture is kept under
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * A picture named by an address is fetched into a file whose name ends as
 * the last part of the address's path does behind its last dot, the query
 * left out. A last part without a dot gives a name without an ending,
 * whatever dots the host holds. The cases fetch over http from a server of
 * their own on this machine, with nothing counted as this machine while
 * they do, so they reach no network. The addresses name the server
 * "localhost", or "127.0.0.1" where the dots of the host are the point.
 */

#include "support/catch.hpp"
#include "support/fetchserver.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include <system/helpers.h>

namespace
{

/* A folder of the case's own with an empty folder "from" in it; neither path
   holds a dot. Removed however the case ends. */
struct Folder
{
	std::string dir;
	std::string from;

	Folder()
	{
		char made[] = "/tmp/test_name_ending_XXXXXX";
		REQUIRE(mkdtemp(made) != NULL);
		dir = made;
		REQUIRE(dir.find('.') == std::string::npos);
		from = dir + "/from";
		REQUIRE(mkdir(from.c_str(), 0700) == 0);
	}

	~Folder()
	{
		(void) system(("rm -rf " + dir).c_str());
	}

	private:
		Folder(const Folder &);
		Folder &operator=(const Folder &);
};

std::string textOf(const std::string &path)
{
	std::string got;
	FILE *f = fopen(path.c_str(), "rb");
	if (f == NULL)
		return got;
	char buf[256];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		got.append(buf, n);
	fclose(f);
	return got;
}

std::string lastPart(const std::string &path)
{
	return path.substr(path.find_last_of('/') + 1);
}

/* A server of the case's own, with nothing counted as this machine while it
   runs, so that a fetch of a listed address reaches it. */
struct Served
{
	const std::vector<std::string> none;
	FetchServer server;

	Served()
	{
		REQUIRE(server.start("127.0.0.1"));
		setListedFetchRefusedForTest(&none);
	}

	~Served()
	{
		setListedFetchRefusedForTest(NULL);
	}

	std::string url(const std::string &path) const
	{
		return server.url("localhost", path);
	}
};

} // namespace

TEST_CASE("a logo address without a dot that cannot be fetched comes back as it is", "[helpers][name-ending]")
{
	Folder f;
	// in the case's own folder, where nothing of that name was made
	const std::string address = "file://" + f.from + "/gone";
	CHECK(downloadUrlToLogo(address, f.dir, 0x2b66) == address);
	CHECK(access((f.dir + "/2b66").c_str(), F_OK) != 0);
}

TEST_CASE("a logo address without a dot is fetched into a file named by the channel alone", "[helpers][name-ending]")
{
	Served s;
	Folder f;
	s.server.reply("/plain", FetchReply("made up"));
	const std::string got = downloadUrlToLogo(s.url("/plain"), f.dir, 0x2b66);
	CHECK(got == f.dir + "/2b66");
	CHECK(textOf(got) == "made up");
}

TEST_CASE("a logo address that ends in a dot and letters keeps them in the file's name", "[helpers][name-ending]")
{
	Served s;
	Folder f;
	s.server.reply("/logo.png", FetchReply("made up"));
	const std::string got = downloadUrlToLogo(s.url("/logo.png"), f.dir, 0x2b66);
	CHECK(got == f.dir + "/2b66.png");
	CHECK(textOf(got) == "made up");
}

TEST_CASE("a logo address whose host has dots and whose last part has none is fetched into a file named by the channel alone", "[helpers][name-ending]")
{
	Served s;
	Folder f;
	s.server.reply("/logos/123", FetchReply("made up"));
	const std::string got = downloadUrlToLogo(s.server.url("127.0.0.1", "/logos/123"), f.dir, 0x2b66);
	CHECK(got == f.dir + "/2b66");
	CHECK(textOf(got) == "made up");
}

TEST_CASE("a logo address keeps the ending of its path, not one in its query", "[helpers][name-ending]")
{
	Served s;
	Folder f;
	s.server.reply("/logo.png?size=2.5", FetchReply("made up"));
	const std::string got = downloadUrlToLogo(s.url("/logo.png?size=2.5"), f.dir, 0x2b66);
	CHECK(got == f.dir + "/2b66.png");
	CHECK(textOf(got) == "made up");
}

TEST_CASE("an address without a dot is fetched into a file whose name has no dot", "[helpers][name-ending]")
{
	Served s;
	Folder f;
	s.server.reply("/plain", FetchReply("made up"));
	const std::string address = s.url("/plain");
	const std::string got = downloadUrlToRandomFile(address, f.dir);
	CHECK(got != address);
	CHECK(got.compare(0, f.dir.size() + 1, f.dir + "/") == 0);
	CHECK(lastPart(got).find('.') == std::string::npos);
	CHECK(lastPart(got).size() == 10);
	CHECK(textOf(got) == "made up");

	// and so is one from a host with dots
	s.server.reply("/list", FetchReply("made up too"));
	const std::string dotted = s.server.url("127.0.0.1", "/list");
	const std::string fetched = downloadUrlToRandomFile(dotted, f.dir);
	CHECK(fetched != dotted);
	CHECK(fetched.compare(0, f.dir.size() + 1, f.dir + "/") == 0);
	CHECK(lastPart(fetched).find('.') == std::string::npos);
	CHECK(textOf(fetched) == "made up too");

	// and one with an ending keeps it
	s.server.reply("/logo.png", FetchReply("made up as well"));
	const std::string named = downloadUrlToRandomFile(s.url("/logo.png"), f.dir);
	CHECK(named.compare(0, f.dir.size() + 1, f.dir + "/") == 0);
	CHECK(lastPart(named).size() == 10 + 4);
	CHECK(lastPart(named).compare(10, 4, ".png") == 0);
	CHECK(textOf(named) == "made up as well");
}

TEST_CASE("a file name made without an ending does not end in a dot", "[helpers][name-ending]")
{
	Folder f;
	const std::string bare = randomFile("", f.dir, 8);
	CHECK(bare.compare(0, f.dir.size() + 1, f.dir + "/") == 0);
	CHECK(lastPart(bare).size() == 8);
	CHECK(lastPart(bare).find('.') == std::string::npos);

	const std::string named = randomFile("png", f.dir, 8);
	CHECK(lastPart(named).size() == 8 + 4);
	CHECK(lastPart(named).compare(8, 4, ".png") == 0);
}
