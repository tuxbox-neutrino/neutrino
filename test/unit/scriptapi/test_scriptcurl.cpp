/*
 * test_scriptcurl.cpp - what a script hears about the file of its download
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 *
 * The output file of a download is written through a buffer, and what is left
 * in it reaches the storage only when the file is closed. The full storage of
 * these cases is /dev/full, which takes no byte. It stands behind a link in a
 * folder of the case's own, so that a download which removes its file removes
 * the link. The source is a file on this machine.
 */

#include "support/catch.hpp"

#include <scriptapi/script_curl.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

namespace
{

// More than any buffer of a FILE holds, so that a part is written earlier.
const size_t kLong = 1024 * 1024;

/* A folder of the case's own. Removed however the case ends. */
struct Folder
{
	std::string dir;

	Folder()
	{
		char made[] = "/tmp/test_scriptcurl_XXXXXX";
		REQUIRE(mkdtemp(made) != NULL);
		dir = made;
	}

	~Folder()
	{
		chmod(dir.c_str(), 0700);
		unlink((dir + "/from").c_str());
		unlink((dir + "/to").c_str());
		rmdir(dir.c_str());
	}

	private:
		Folder(const Folder &);
		Folder &operator=(const Folder &);
};

void put(const std::string &path, const std::string &text)
{
	FILE *f = fopen(path.c_str(), "wb");
	REQUIRE(f != NULL);
	REQUIRE(fwrite(text.data(), 1, text.size(), f) == text.size());
	REQUIRE(fclose(f) == 0);
}

std::string textOf(const std::string &path)
{
	std::string got;
	FILE *f = fopen(path.c_str(), "rb");
	REQUIRE(f != NULL);
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		got.append(buf, n);
	fclose(f);
	return got;
}

bool exists(const std::string &path)
{
	struct stat st;
	return lstat(path.c_str(), &st) == 0;
}

// Downloads the source of the folder into a file.
int fetchTo(const Folder &f, const std::string &path, std::string &answer)
{
	ScriptCurlParams params;
	params.url = "file://" + f.dir + "/from";
	params.outputfile = path;
	params.silent = true;
	return ScriptCurl::Download(params, answer);
}

int fetch(const Folder &f, std::string &answer)
{
	return fetchTo(f, f.dir + "/to", answer);
}

bool holds(const std::string &text, const std::string &part)
{
	return text.find(part) != std::string::npos;
}

/* The output file of the folder under a name of more than 2000 characters. */
std::string longPath(const Folder &f)
{
	std::string path = f.dir;
	for (int i = 0; i < 1000; ++i)
		path += "/.";
	return path + "/to";
}

} // namespace

TEST_CASE("a script's download that is written to its end is a success", "[scriptapi][curl]")
{
	const size_t sizes[] = { 0, 1, 1000, kLong };
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
	{
		INFO("size " << sizes[i]);
		Folder f;
		const std::string text(sizes[i], 'x');
		put(f.dir + "/from", text);

		std::string answer = "untouched";
		CHECK(fetch(f, answer) == ScriptCurl::OK);
		CHECK(answer == "");
		CHECK(textOf(f.dir + "/to") == text);
	}
}

TEST_CASE("a script hears that the storage took no part of its download", "[scriptapi][curl]")
{
	// the first two fit into the buffer, so only closing the file fails
	const size_t sizes[] = { 1, 1000, kLong };
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
	{
		INFO("size " << sizes[i]);
		Folder f;
		put(f.dir + "/from", std::string(sizes[i], 'x'));
		REQUIRE(symlink("/dev/full", (f.dir + "/to").c_str()) == 0);

		std::string answer;
		CHECK(fetch(f, answer) == ScriptCurl::ERR_CURL);
		CHECK(answer != "");
		CHECK_FALSE(exists(f.dir + "/to"));
	}
	CHECK(exists("/dev/full"));
}

TEST_CASE("the message about an unwritten download names file and reason", "[scriptapi][curl]")
{
	Folder f;
	put(f.dir + "/from", "short");
	REQUIRE(symlink("/dev/full", (f.dir + "/to").c_str()) == 0);

	std::string answer;
	REQUIRE(fetch(f, answer) == ScriptCurl::ERR_CURL);
	CHECK(holds(answer, f.dir + "/to"));
	CHECK(holds(answer, strerror(ENOSPC)));
	CHECK_FALSE(holds(answer, "remove"));
}

TEST_CASE("the message about a download keeps its reason behind a long path", "[scriptapi][curl]")
{
	Folder f;
	put(f.dir + "/from", "short");
	const std::string path = longPath(f);
	REQUIRE(symlink("/dev/full", (f.dir + "/to").c_str()) == 0);

	std::string answer;
	REQUIRE(fetchTo(f, path, answer) == ScriptCurl::ERR_CURL);
	CHECK(holds(answer, path + ": " + strerror(ENOSPC)));

	// a folder that is not there
	REQUIRE(fetchTo(f, path + "/file", answer) == ScriptCurl::ERR_CREATE_FILE);
	CHECK(holds(answer, path + "/file"));
}

TEST_CASE("a script hears that the file of a failed download is still there", "[scriptapi][curl]")
{
	// the system's user may remove a file anywhere
	if (geteuid() == 0)
		return;

	Folder f;
	put(f.dir + "/from", "short");
	REQUIRE(symlink("/dev/full", (f.dir + "/to").c_str()) == 0);
	REQUIRE(chmod(f.dir.c_str(), 0500) == 0);

	std::string answer;
	REQUIRE(fetch(f, answer) == ScriptCurl::ERR_CURL);
	CHECK(exists(f.dir + "/to"));
	CHECK(holds(answer, strerror(ENOSPC)));
	CHECK(holds(answer, "can't remove " + f.dir + "/to: " + strerror(EACCES)));

	// the transfer itself fails: its reason stays in front
	REQUIRE(chmod((f.dir + "/from").c_str(), 0) == 0);
	REQUIRE(fetch(f, answer) == ScriptCurl::ERR_CURL);
	CHECK(exists(f.dir + "/to"));
	const std::string::size_type at = answer.find("; can't remove " + f.dir + "/to: " + strerror(EACCES));
	REQUIRE(at != std::string::npos);
	CHECK(at > 0);
}
