/*
 * test_recordname.cpp - tests for the file name of a recording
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
 * Bytes above 0x7f stand in literals of their own ("x\xc4\xaf" "y"), so
 * that a hex escape cannot take the next character in. Without UTF-8 on the
 * file system, C4 AF becomes '/', C4 A0 a space, C4 80 a null byte and
 * C0 AE a dot.
 */

#include "support/catch.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include <system/recordname.h>

namespace
{

const size_t kRoom = 1024;
const std::string kDir = "/media/hdd/movie";

std::string times(const std::string &s, size_t n)
{
	std::string out;
	for (size_t i = 0; i < n; i++)
		out += s;
	return out;
}

recordname::Parts parts(const std::string &dir, const std::string &channel,
			const std::string &stem, bool utf8)
{
	recordname::Parts p;
	p.dir = dir;
	p.channel = channel;
	p.stem = stem;
	p.utf8 = utf8;
	return p;
}

/* A folder of the case's own. Removed however the case ends. */
struct Folder
{
	std::string dir;

	Folder()
	{
		char made[] = "/tmp/test_recordname_XXXXXX";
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

} // namespace

TEST_CASE("a value keeps no slash, colon or control byte", "[recordname]")
{
	CHECK(recordname::clean("a/b:c", true) == "a_b_c");
	CHECK(recordname::clean("x\x01" "y", true) == "x_y");
	CHECK(recordname::clean(std::string("x\0y", 3), true) == "x_y");
}

TEST_CASE("a value is converted to Latin-1 piece by piece between its control bytes", "[recordname]")
{
	CHECK(recordname::clean("\xc3\xa4", false) == "\xe4");
	CHECK(recordname::clean("x\xc4\x80" "y", false) == "x_y");
	CHECK(recordname::clean(std::string("x\0y", 3), false) == "x_y");
	CHECK(recordname::clean(std::string("x\xc3\0y", 4), false) == "x_y");
	CHECK(recordname::clean("x\xc3\x01" "y", false) == "x_y");
	// a slash and a space the conversion makes are replaced as before
	CHECK(recordname::clean("x\xc4\xaf" "y", false) == "x_y");
	CHECK(recordname::clean("\xc4\xa0", false) == "_");
}

TEST_CASE("a field is cut to 255 bytes, in UTF-8 at a character boundary", "[recordname]")
{
	const std::string a300 = times("\xc3\xa4", 300);
	CHECK(recordname::field(a300, true) == times("\xc3\xa4", 127));
	CHECK(recordname::field(a300, false) == std::string(255, '\xe4'));
	// a cut after the third byte of a four-byte character drops all three
	const std::string four = std::string(252, 'x') + "\xf0\x9f\x98\x80" "y";
	CHECK(recordname::field(four, true) == std::string(252, 'x'));
}

TEST_CASE("a character the value was cut in is dropped at its end", "[recordname]")
{
	CHECK(recordname::field("News \xc3", true) == "News_");
	CHECK(recordname::field("News\xf0\x9f\x98", true) == "News");
	CHECK(recordname::field("News\xc3\xa4", true) == "News\xc3\xa4");
	CHECK(recordname::field("\xc3", true) == "");
}

TEST_CASE("a name leaves room for a number, _temp and the ending", "[recordname]")
{
	const size_t room = 255 - std::string("_999_temp.xml").size();
	const std::string tmpl = "%C_%T_%I_%d_%t";
	const std::string end = "_20261211_200000";
	// the info goes first, and the date and the time stay
	const std::string info = recordname::expand(tmpl, "ZDF", "News", std::string(255, 'i'), "20261211", "200000", true);
	CHECK(info == "ZDF_News_" + std::string(room - 9 - end.size(), 'i') + end);
	// then the title, then the channel
	const std::string title = recordname::expand(tmpl, "ZDF", std::string(255, 't'), "i", "20261211", "200000", true);
	CHECK(title == "ZDF_" + std::string(room - 5 - end.size(), 't') + "_" + end);
	const std::string channel = recordname::expand("%C_%T_%d_%t", std::string(255, 'c'), "News", "", "20261211", "200000", true);
	CHECK(channel == std::string(room - 1 - end.size(), 'c') + "_" + end);
	// a cut never leaves half a character
	const std::string umlaut = recordname::expand("%C_%T_%d_%t", std::string(186, 'A'), times("\xc3\xa4", 40), "", "20261211", "200000", true);
	CHECK(umlaut == std::string(186, 'A') + "_" + times("\xc3\xa4", 19) + end);
	// a template that is too long by itself is cut at its end
	CHECK(recordname::expand(std::string(300, 'x'), "", "", "", "", "", true) == std::string(room, 'x'));
	// a name that fits stays whole
	CHECK(recordname::expand("%T", "", std::string(room, 't'), "", "", "", true) == std::string(room, 't'));
}

TEST_CASE("an empty template becomes channel, title, date and time", "[recordname]")
{
	CHECK(recordname::expand(recordname::defaultTemplate(""), "ZDF HD", "News", "",
				 "20261211", "200000", true) == "ZDF_HD_News_20261211_200000");
}

TEST_CASE("an empty channel, title or info is named so", "[recordname]")
{
	CHECK(recordname::expand("%C_%T_%I", "", "", "", "", "", true) == "no_channel_no_title_no_info");
}

TEST_CASE("a placeholder is filled each time it stands in the template", "[recordname]")
{
	CHECK(recordname::expand("%C%C", "ZDF", "", "", "", "", true) == "ZDFZDF");
}

TEST_CASE("a slash in the template is replaced, its spaces stay", "[recordname]")
{
	CHECK(recordname::expand("a/b %T", "", "x", "", "", "", true) == "a_b x");
}

TEST_CASE("without UTF-8 the channel is converted once", "[recordname]")
{
	CHECK(recordname::expand("%C_%T", "ZDF \xc3\xa4", "x", "", "", "", false) == "ZDF_\xe4" "_x");
}

TEST_CASE("without UTF-8 no slash comes out of title or template", "[recordname]")
{
	CHECK(recordname::expand("%T", "", "x\xc4\xaf" "y", "", "", "", false) == "x_y");
	CHECK(recordname::expand("t\xc4\xaf" "%T", "", "x", "", "", "", false) == "t_x");
}

TEST_CASE("an empty template gives an empty name", "[recordname]")
{
	CHECK(recordname::expand("", "ZDF", "x", "i", "20261211", "200000", true) == "");
}

TEST_CASE("a control byte behind a lead byte in the template is no character", "[recordname]")
{
	CHECK(recordname::expand("t\xc3\x01" "%T", "", "x", "", "", "", false) == "t_x");
}

TEST_CASE("a channel's folder is its cleaned name, not cut", "[recordname]")
{
	CHECK(recordname::channelFolder("ZDF", true) == "ZDF");
	CHECK(recordname::channelFolder("a/b", true) == "a_b");
	CHECK(recordname::channelFolder("\xc3\xa4", false) == "\xe4");
	CHECK(recordname::channelFolder(std::string(300, 'a'), true).size() == 300);
}

TEST_CASE("a channel name of dots or of nothing gives no folder", "[recordname]")
{
	CHECK(recordname::channelFolder(".", true) == "");
	CHECK(recordname::channelFolder("..", true) == "");
	CHECK(recordname::channelFolder("...", true) == "");
	CHECK(recordname::channelFolder("", true) == "");
	CHECK(recordname::channelFolder("\xc0\xae\xc0\xae", false) == "");
}

TEST_CASE("a missing folder is made, an existing one is taken", "[recordname]")
{
	Folder f;
	const std::string path = f.dir + "/ZDF";
	CHECK(recordname::makeFolder(path));
	struct stat st;
	REQUIRE(stat(path.c_str(), &st) == 0);
	CHECK(S_ISDIR(st.st_mode));
	CHECK(recordname::makeFolder(path));
}

TEST_CASE("a file of the folder's name is no folder and stays", "[recordname]")
{
	Folder f;
	const std::string path = f.dir + "/ZDF";
	FILE *file = fopen(path.c_str(), "w");
	REQUIRE(file != NULL);
	fputs("x", file);
	fclose(file);
	CHECK_FALSE(recordname::makeFolder(path));
	struct stat st;
	REQUIRE(stat(path.c_str(), &st) == 0);
	CHECK(S_ISREG(st.st_mode));
	CHECK(st.st_size == 1);
}

TEST_CASE("a folder whose parent is missing is not made", "[recordname]")
{
	Folder f;
	CHECK_FALSE(recordname::makeFolder(f.dir + "/missing/ZDF"));
	struct stat st;
	CHECK(stat((f.dir + "/missing").c_str(), &st) != 0);
}

TEST_CASE("a recording goes into its folder under its name", "[recordname]")
{
	const std::string stem = "ZDF_x_20261211_200000";
	CHECK(recordname::recordingPath(parts(kDir, "ZDF", stem, true), kRoom) == kDir + "/" + stem);
	CHECK(recordname::recordingPath(parts(kDir + "/", "ZDF", stem, true), kRoom) == kDir + "/" + stem);
}

TEST_CASE("a recording goes into its channel's folder, a timeshift file gets _temp", "[recordname]")
{
	const std::string stem = "ZDF_x_20261211_200000";
	recordname::Parts p = parts(kDir, "ZDF", stem, true);
	p.want_folder = true;
	p.folder_made = true;
	CHECK(recordname::recordingPath(p, kRoom) == kDir + "/ZDF/" + stem);

	recordname::Parts t = parts(kDir, "ZDF", stem, true);
	t.temp = true;
	CHECK(recordname::recordingPath(t, kRoom) == kDir + "/" + stem + "_temp");
}

TEST_CASE("without UTF-8 a converted channel leaves the folder whole", "[recordname]")
{
	const std::string stem = recordname::expand("%C_%T", "ZDF \xc3\xa4", "x", "", "", "", false);
	CHECK(recordname::recordingPath(parts(kDir, "ZDF \xc3\xa4", stem, false), kRoom)
	      == kDir + "/ZDF_\xe4" "_x");
}

TEST_CASE("an empty channel name leaves the folder whole", "[recordname]")
{
	const std::string stem = recordname::expand(recordname::defaultTemplate(""), "", "x", "",
						    "20261211", "200000", true);
	CHECK(recordname::recordingPath(parts(kDir, "", stem, true), kRoom)
	      == kDir + "/no_channel_x_20261211_200000");
}

TEST_CASE("a channel folder of dots is not used", "[recordname]")
{
	const std::string stem = "x_20261211_200000";
	recordname::Parts p = parts(kDir, "..", stem, true);
	p.want_folder = true;
	p.folder_made = true;
	CHECK(recordname::recordingPath(p, kRoom) == kDir + "/" + stem);
}

TEST_CASE("a channel folder that could not be made is not used", "[recordname]")
{
	const std::string stem = "ZDF_x_20261211_200000";
	recordname::Parts p = parts(kDir, "ZDF", stem, true);
	p.want_folder = true;
	p.folder_made = false;
	CHECK(recordname::recordingPath(p, kRoom) == kDir + "/" + stem);
}

TEST_CASE("a path that does not fit the room with its null byte gives no path", "[recordname]")
{
	const std::string dir = "/" + std::string(999, 'd');
	CHECK(recordname::recordingPath(parts(dir, "ZDF", std::string(100, 's'), true), kRoom) == "");

	// dir, '/' and the stem: kRoom - 1 bytes fit, kRoom bytes do not
	const std::string fits(kRoom - 1 - dir.size() - 1, 's');
	CHECK(recordname::recordingPath(parts(dir, "ZDF", fits, true), kRoom) == dir + "/" + fits);
	const std::string over(kRoom - dir.size() - 1, 's');
	CHECK(recordname::recordingPath(parts(dir, "ZDF", over, true), kRoom) == "");
}

TEST_CASE("without UTF-8 a slash from the title does not reach the path", "[recordname]")
{
	const std::string stem = recordname::expand("%T", "ZDF", "x\xc4\xaf" "y", "", "", "", false);
	CHECK(recordname::recordingPath(parts(kDir, "ZDF", stem, false), kRoom) == kDir + "/x_y");
}

TEST_CASE("_temp is cut at the end of the room", "[recordname]")
{
	const size_t lengths[] = { kRoom - 6, kRoom - 3, kRoom - 1, kRoom };
	const std::string suffixes[] = { "_temp", "_t", "", "" };
	for (size_t i = 0; i < 4; i++)
	{
		const std::string stem(lengths[i] - kDir.size() - 1, 's');
		const std::string path = kDir + "/" + stem;
		REQUIRE(path.size() == lengths[i]);
		recordname::Parts p = parts(kDir, "ZDF", stem, true);
		p.temp = true;
		CAPTURE(lengths[i]);
		if (lengths[i] < kRoom)
			CHECK(recordname::recordingPath(p, kRoom) == path + suffixes[i]);
		else
			CHECK(recordname::recordingPath(p, kRoom) == "");
	}
}

TEST_CASE("a channel name that fills the room leaves the recording folder whole", "[recordname]")
{
	const std::string dir = "/" + std::string(999, 'd');
	const std::string channel(22, 'c');
	REQUIRE(dir.size() + 1 + channel.size() == kRoom - 1);
	const std::string stem(20, 's');
	CHECK(recordname::recordingPath(parts(dir, channel, stem, true), kRoom) == dir + "/" + stem);
}

TEST_CASE("only a file of a timeshift counts as one", "[recordname]")
{
	const char *const timeshift[] = { "ZDF_20261228_201500_temp.ts", "ZDF_20261228_201500_temp.xml", "_temp.ts", "_temp.xml",
		"a_temp.ts_temp.ts" };
	for (const char *name : timeshift)
	{
		CAPTURE(name);
		CHECK(recordname::isTimeshiftFile(name));
	}
	// seven and eight characters are one less than the two endings have
	const char *const others[] = { "", ".", "..", "a.ts", "film.ts", "movie.ts", "abc.mkv", "abcd.xml", "film.txt", "temp.ts",
		"temp.xml", "123456789", "ZDF.ts", "ZDF_temp.ts.bak", "ZDF_temp.jpg", "ZDF_temporary.ts" };
	for (const char *name : others)
	{
		CAPTURE(name);
		CHECK_FALSE(recordname::isTimeshiftFile(name));
	}
}
