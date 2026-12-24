/*
 * test_m3u.cpp - tests for the entries of an m3u playlist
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
 */

#include "support/catch.hpp"

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <system/m3u.h>

namespace
{

std::vector<m3u::Entry> entriesOf(const std::string &text)
{
	std::istringstream in(text);
	std::vector<m3u::Entry> list;
	m3u::Entry entry;
	while (m3u::next(in, entry))
		list.push_back(entry);
	return list;
}

} // namespace

TEST_CASE("an m3u entry has its title, length and target", "[m3u]")
{
	const std::vector<m3u::Entry> list = entriesOf(
		"#EXTM3U\n"
		"#EXTINF:90,First film\n"
		"clips/A.ts\n"
		"#EXTINF:45,Love, twice\n"
		"http://host/b.mp4?x=1,2\n");

	REQUIRE(list.size() == 2);
	CHECK(list[0].title == "First film");
	CHECK(list[0].duration == 90);
	CHECK(list[0].target == "clips/A.ts");
	CHECK(list[1].title == "Love, twice");
	CHECK(list[1].duration == 45);
	CHECK(list[1].target == "http://host/b.mp4?x=1,2");
}

TEST_CASE("an m3u entry without a title line has no title", "[m3u]")
{
	SECTION("in a list of files only")
	{
		const std::vector<m3u::Entry> list = entriesOf("A.ts\nB.ts\n");
		REQUIRE(list.size() == 2);
		CHECK(list[0].title.empty());
		CHECK(list[0].target == "A.ts");
		CHECK(list[1].title.empty());
		CHECK(list[1].target == "B.ts");
	}
	SECTION("behind one that has a title")
	{
		const std::vector<m3u::Entry> list = entriesOf(
			"#EXTINF:90,First film\nA.ts\nB.ts\n#EXTINF:45,Third film\nC.ts\n");
		REQUIRE(list.size() == 3);
		CHECK(list[1].title.empty());
		CHECK(list[1].duration == 0);
		CHECK(list[1].target == "B.ts");
		CHECK(list[2].title == "Third film");
	}
	SECTION("whose title line has none")
	{
		const std::vector<m3u::Entry> list = entriesOf(
			"#EXTINF:90,First film\nA.ts\n"
			"#EXTINF:30\nB.ts\n#EXTINF:30,\nC.ts\n#EXTINF:30, \t\nD.ts\n"
			"#EXTINF:30 tvg-name=\"a quote left open,b\nE.ts\n");
		REQUIRE(list.size() == 5);
		for (size_t i = 1; i < list.size(); i++)
		{
			CAPTURE(i);
			CHECK(list[i].title.empty());
			CHECK(list[i].duration == 30);
		}
	}
}

TEST_CASE("the title of an m3u entry starts behind the attributes", "[m3u]")
{
	const std::vector<m3u::Entry> list = entriesOf(
		"#EXTINF:-1 tvg-id=\"one\" tvg-name=\"One, two\" group-title=\"a,b\",Station one\n"
		"http://host/1\n"
		"#EXTINF:12.5,Station two\nhttp://host/2\n"
		"#EXTINF:-1, Station three\nhttp://host/3\n"
		"#EXTINF:0,Say \"a, b\"\nhttp://host/4\n"
		"#EXTINF:0,\tStation five\nhttp://host/5\n");

	REQUIRE(list.size() == 5);
	CHECK(list[0].title == "Station one");
	CHECK(list[0].duration == 0);
	CHECK(list[1].title == "Station two");
	CHECK(list[1].duration == 12);
	CHECK(list[2].title == "Station three");
	CHECK(list[3].title == "Say \"a, b\"");
	CHECK(list[4].title == "Station five");
}

TEST_CASE("lines between the title and the target of an m3u entry are passed over", "[m3u]")
{
	const std::vector<m3u::Entry> list = entriesOf(
		"#EXTINF:90,First film\n#EXTGRP:Films\n\n \t \n#EXTVLCOPT:network-caching=1000\nA.ts\n");

	REQUIRE(list.size() == 1);
	CHECK(list[0].title == "First film");
	CHECK(list[0].target == "A.ts");
}

TEST_CASE("of several title lines before an m3u entry the last one counts", "[m3u]")
{
	std::vector<m3u::Entry> list = entriesOf(
		"#EXTINF:90,First film\n#EXTINF:45,Second film\nB.ts\n");
	REQUIRE(list.size() == 1);
	CHECK(list[0].title == "Second film");
	CHECK(list[0].duration == 45);

	list = entriesOf("#EXTINF:90,First film\n#EXTINF:45\nB.ts\n");
	REQUIRE(list.size() == 1);
	CHECK(list[0].title.empty());
	CHECK(list[0].duration == 45);
}

TEST_CASE("the line ends of an m3u and a byte order mark are no part of an entry", "[m3u]")
{
	SECTION("CR LF")
	{
		const std::vector<m3u::Entry> list = entriesOf(
			"#EXTM3U\r\n\r\n#EXTINF:90,First film\r\nA.ts\r\nB.ts\r\n");
		REQUIRE(list.size() == 2);
		CHECK(list[0].title == "First film");
		CHECK(list[0].target == "A.ts");
		CHECK(list[1].target == "B.ts");
	}
	SECTION("no line end at the end of the list")
	{
		const std::vector<m3u::Entry> list = entriesOf("A.ts\nB.ts");
		REQUIRE(list.size() == 2);
		CHECK(list[1].target == "B.ts");
	}
	SECTION("byte order mark before an entry")
	{
		const std::vector<m3u::Entry> list = entriesOf("\xef\xbb\xbf" "A.ts\n");
		REQUIRE(list.size() == 1);
		CHECK(list[0].target == "A.ts");
	}
	SECTION("byte order mark before a title")
	{
		const std::vector<m3u::Entry> list = entriesOf("\xef\xbb\xbf" "#EXTINF:90,First film\nA.ts\n");
		REQUIRE(list.size() == 1);
		CHECK(list[0].title == "First film");
	}
}

TEST_CASE("a long line of an m3u does not end the list", "[m3u]")
{
	const std::string address = "http://host/" + std::string(5000, 'x');
	const std::string logo = "tvg-logo=\"" + std::string(5000, 'y') + "\"";
	const std::vector<m3u::Entry> list = entriesOf(
		"#EXTINF:-1 " + logo + ",Station one\n" + address + "\nB.ts\n");

	REQUIRE(list.size() == 2);
	CHECK(list[0].title == "Station one");
	CHECK(list[0].target == address);
	CHECK(list[1].target == "B.ts");
}

TEST_CASE("an m3u line of any size is read whole", "[m3u]")
{
	for (size_t power = 256; power <= 16384; power *= 2)
		for (size_t size = power - 2; size <= power + 2; size++)
		{
			CAPTURE(size);
			const std::string target(size, 'x');
			std::vector<m3u::Entry> list = entriesOf(target + "\nB.ts\n");
			REQUIRE(list.size() == 2);
			CHECK(list[0].target == target);
			CHECK(list[1].target == "B.ts");

			list = entriesOf("A.ts\n" + target);
			REQUIRE(list.size() == 2);
			CHECK(list[1].target == target);
		}
}

TEST_CASE("an m3u line longer than a megabyte is passed over", "[m3u]")
{
	const size_t longest = 1024 * 1024;

	CHECK(entriesOf(std::string(longest, 'x') + "\nB.ts\n").size() == 2);

	const size_t sizes[] = { longest + 1, 3 * longest };
	for (size_t size : sizes)
	{
		CAPTURE(size);
		const std::string line(size, 'x');
		const std::vector<m3u::Entry> list = entriesOf("A.ts\n" + line + "\nB.ts\n");
		REQUIRE(list.size() == 2);
		CHECK(list[0].target == "A.ts");
		CHECK(list[1].target == "B.ts");
		CHECK(entriesOf(line).empty());
	}
}

TEST_CASE("an m3u that cannot be read has no entries", "[m3u]")
{
	m3u::Entry entry;

	// opens, and fails with the first read
	std::ifstream directory("/");
	CHECK_FALSE(m3u::next(directory, entry));

	std::ifstream missing("/no/such/list.m3u");
	CHECK_FALSE(m3u::next(missing, entry));
}

TEST_CASE("an m3u without entries has none", "[m3u]")
{
	CHECK(entriesOf("").empty());
	CHECK(entriesOf("#EXTM3U\n# nothing here\n\n").empty());
	CHECK(entriesOf("#EXTINF:90,A title and nothing behind it\n").empty());
}

TEST_CASE("the name of an m3u entry comes from its target", "[m3u]")
{
	SECTION("the last part of a path")
	{
		CHECK(m3u::nameOf("A.ts") == "A.ts");
		CHECK(m3u::nameOf("../clips/First_film.ts") == "First film.ts");
		CHECK(m3u::nameOf("/media/hdd/What now?.ts") == "What now?.ts");
		CHECK(m3u::nameOf("/media/hdd/clips/") == "clips");
	}
	SECTION("the last part of an address, without its query")
	{
		CHECK(m3u::nameOf("http://host/live/one.m3u8?token=a/b") == "one.m3u8");
		CHECK(m3u::nameOf("http://host/live/?token=a") == "live");
	}
	SECTION("the host of an address without a path")
	{
		CHECK(m3u::nameOf("http://host:8001") == "host:8001");
		CHECK(m3u::nameOf("http://host:8001/") == "host:8001");
		CHECK(m3u::nameOf("http://host:8001/?id=7") == "host:8001");
	}
	SECTION("the target itself when nothing else is left")
	{
		CHECK(m3u::nameOf("/") == "/");
		CHECK(m3u::nameOf("http://") == "http://");
		CHECK(m3u::nameOf("").empty());
	}
}
