/*
 * test_filehelpers.cpp - what the file helpers answer and what they did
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
 * CFileHelpers::cp(), createDir() and removeDir() answer true only when what
 * was asked for is there, and touch nothing the caller did not name.
 */

#include "support/catch.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include <fcntl.h>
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
		char made[] = "/tmp/test_filehelpers_XXXXXX";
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

std::string get(const std::string &path)
{
	std::ifstream f(path.c_str(), std::ios::binary);
	std::ostringstream s;
	s << f.rdbuf();
	return s.str();
}

/* What stands under the name itself: '-' nothing, 'f' file, 'd' directory,
 * 'l' link, '?' anything else. */
char kind(const std::string &path)
{
	struct stat st;
	if (lstat(path.c_str(), &st) != 0)
		return '-';
	return S_ISREG(st.st_mode) ? 'f' : S_ISDIR(st.st_mode) ? 'd' : S_ISLNK(st.st_mode) ? 'l' : '?';
}

std::string linkTo(const std::string &path)
{
	char buf[512];
	ssize_t n = readlink(path.c_str(), buf, sizeof(buf));
	return std::string(buf, n > 0 ? n : 0);
}

bool copy(const std::string &from, const std::string &to, const char *flags = "")
{
	CFileHelpers fh;
	fh.setConsoleQuiet(true);
	return fh.cp(from.c_str(), to.c_str(), flags);
}

std::string copyError(const std::string &from, const std::string &to, const char *flags = "")
{
	CFileHelpers fh;
	fh.setConsoleQuiet(true);
	if (fh.cp(from.c_str(), to.c_str(), flags))
		return "";
	helpersDebugInfo di;
	fh.readDebugInfo(&di);
	return di.msg;
}

} // namespace

TEST_CASE("a link to a directory is removed, not what it points to", "[helpers][removedir]")
{
	Folder f;
	REQUIRE(mkdir(f("data").c_str(), 0755) == 0);
	put(f("data/keep"), "x");
	REQUIRE(symlink("data", f("link").c_str()) == 0);

	SECTION("named as it is")
	{
		CHECK(CFileHelpers::removeDir(f("link").c_str()));
	}
	SECTION("with slashes at the end")
	{
		CHECK(CFileHelpers::removeDir(f("link//").c_str()));
	}
	CHECK(kind(f("link")) == '-');
	CHECK(get(f("data/keep")) == "x");
}

TEST_CASE("a directory goes with all that is in it, links in it do not lead out", "[helpers][removedir]")
{
	Folder f;
	REQUIRE(mkdir(f("data").c_str(), 0755) == 0);
	put(f("data/keep"), "x");
	REQUIRE(CFileHelpers::createDir(f("tree/one/two").c_str()));
	put(f("tree/file"), "x");
	put(f("tree/one/two/file"), "x");
	REQUIRE(symlink("../data", f("tree/out").c_str()) == 0);
	REQUIRE(symlink("nowhere", f("tree/dangling").c_str()) == 0);

	CHECK(CFileHelpers::removeDir(f("tree/").c_str()));
	CHECK(kind(f("tree")) == '-');
	CHECK(get(f("data/keep")) == "x");
}

TEST_CASE("removing what is not there is no failure, a file is", "[helpers][removedir]")
{
	Folder f;
	put(f("file"), "x");
	CHECK(CFileHelpers::removeDir(f("none").c_str()));
	CFileHelpers::getInstance()->setConsoleQuiet(true);
	CHECK_FALSE(CFileHelpers::removeDir(f("file").c_str()));
	CHECK(kind(f("file")) == 'f');
}

TEST_CASE("a directory that could not be removed is reported", "[helpers][removedir]")
{
	Folder f;
	REQUIRE(CFileHelpers::createDir(f("tree/locked").c_str()));
	put(f("tree/locked/file"), "x");
	put(f("tree/other"), "x");
	// The mode of a directory does not keep root from writing into it.
	if (geteuid() == 0)
		return;
	REQUIRE(chmod(f("tree/locked").c_str(), 0555) == 0);

	CFileHelpers::getInstance()->setConsoleQuiet(true);
	CHECK_FALSE(CFileHelpers::removeDir(f("tree").c_str()));
	helpersDebugInfo di;
	CFileHelpers::getInstance()->readDebugInfo(&di);
	CHECK(di.msg.find("tree/locked/file") != std::string::npos);
	CHECK(kind(f("tree/locked/file")) == 'f');
	// The rest went all the same.
	CHECK(kind(f("tree/other")) == '-');
}

TEST_CASE("a directory is not made where a file stands", "[helpers][createdir]")
{
	Folder f;
	put(f("file"), "x");
	REQUIRE(symlink("nowhere", f("dangling").c_str()) == 0);
	REQUIRE(mkdir(f("there").c_str(), 0755) == 0);
	REQUIRE(symlink("there", f("link").c_str()) == 0);
	CFileHelpers::getInstance()->setConsoleQuiet(true);

	CHECK_FALSE(CFileHelpers::createDir(f("file").c_str()));
	CHECK_FALSE(CFileHelpers::createDir(f("file/sub").c_str()));
	CHECK_FALSE(CFileHelpers::createDir(f("dangling").c_str()));
	CHECK(get(f("file")) == "x");

	CHECK(CFileHelpers::createDir(f("there").c_str()));
	CHECK(CFileHelpers::createDir(f("link").c_str()));
	CHECK(CFileHelpers::createDir(f("link/a//b/").c_str()));
	CHECK(kind(f("there/a/b")) == 'd');
}

TEST_CASE("a file is copied with its mode, over a file and into a directory", "[helpers][cp]")
{
	Folder f;
	std::string text(200000, 'x');
	text[70000] = '\0';
	put(f("src"), text);
	REQUIRE(chmod(f("src").c_str(), 0700) == 0);
	put(f("old"), "old");
	REQUIRE(mkdir(f("dir").c_str(), 0755) == 0);
	REQUIRE(symlink("dir", f("dirlink").c_str()) == 0);

	CHECK(copy(f("src"), f("new")));
	CHECK(copy(f("src"), f("old")));
	CHECK(copy(f("src"), f("dir/")));
	CHECK(get(f("new")) == text);
	CHECK(get(f("old")) == text);
	CHECK(get(f("dir/src")) == text);
	struct stat st;
	REQUIRE(stat(f("old").c_str(), &st) == 0);
	CHECK((st.st_mode & 0777) == 0700);

	// A link to a directory is a way into it and stays one.
	CHECK(copy(f("old"), f("dirlink")));
	CHECK(kind(f("dirlink")) == 'l');
	CHECK(get(f("dir/old")) == text);
}

TEST_CASE("a copy that was not made is reported", "[helpers][cp]")
{
	Folder f;
	put(f("src"), "text");
	CHECK(copyError(f("src"), f("none/file")).find("none/file") != std::string::npos);
	CHECK_FALSE(copy(f("none"), f("file")));

	// A directory of that name stands in the way.
	REQUIRE(CFileHelpers::createDir(f("dir/src").c_str()));
	CHECK_FALSE(copy(f("src"), f("dir")));
	CHECK(kind(f("dir/src")) == 'd');

	if (geteuid() != 0)
	{
		put(f("secret"), "x");
		put(f("old"), "old");
		REQUIRE(chmod(f("secret").c_str(), 0) == 0);
		CHECK_FALSE(copy(f("secret"), f("old")));
		// What could not be replaced stays.
		CHECK(get(f("old")) == "old");
	}
}

TEST_CASE("a file copied onto itself stays", "[helpers][cp]")
{
	Folder f;
	put(f("src"), "text");
	REQUIRE(symlink("src", f("link").c_str()) == 0);

	CHECK_FALSE(copy(f("src"), f("src")));
	CHECK(get(f("src")) == "text");
	CHECK_FALSE(copy(f("src"), f.dir));
	CHECK(get(f("src")) == "text");
	CHECK_FALSE(copy(f("link"), f("src")));
	CHECK(get(f("src")) == "text");

	// The link gives way to a copy, the file it named stays.
	CHECK(copy(f("src"), f("link")));
	CHECK(kind(f("link")) == 'f');
	CHECK(get(f("link")) == "text");
	CHECK(get(f("src")) == "text");
}

TEST_CASE("a file without a size of its own is copied with what it holds", "[helpers][cp]")
{
	Folder f;
	CHECK(copy("/proc/version", f("version")));
	CHECK(get(f("version")) == get("/proc/version"));
	CHECK_FALSE(get(f("version")).empty());
}

TEST_CASE("a link is followed, or copied as one", "[helpers][cp]")
{
	Folder f;
	put(f("src"), "text");
	REQUIRE(symlink("src", f("link").c_str()) == 0);
	put(f("old"), "old");
	REQUIRE(symlink("nowhere", f("dangling").c_str()) == 0);

	CHECK(copy(f("link"), f("copy")));
	CHECK(kind(f("copy")) == 'f');
	CHECK(get(f("copy")) == "text");

	CHECK(copy(f("link"), f("newlink"), "d"));
	CHECK(copy(f("link"), f("old"), "d"));
	CHECK(copy(f("link"), f("dangling"), "a"));
	CHECK(linkTo(f("newlink")) == "src");
	CHECK(linkTo(f("old")) == "src");
	CHECK(linkTo(f("dangling")) == "src");

	CHECK_FALSE(copy(f("link"), f("none/link"), "d"));

	// One that leads nowhere as well, but there is no file to copy behind it.
	REQUIRE(symlink("nowhere", f("lost").c_str()) == 0);
	CHECK(copy(f("lost"), f("newlost"), "d"));
	CHECK(linkTo(f("newlost")) == "nowhere");
	CHECK_FALSE(copy(f("lost"), f("newlost")));
	CHECK(linkTo(f("newlost")) == "nowhere");
	CHECK_FALSE(copy(f("lost"), f("lost"), "d"));
	CHECK(linkTo(f("lost")) == "nowhere");
}

TEST_CASE("a link copied onto itself or onto what it names is refused", "[helpers][cp]")
{
	Folder f;
	put(f("src"), "text");
	REQUIRE(symlink("src", f("link").c_str()) == 0);

	CHECK_FALSE(copy(f("link"), f("link"), "d"));
	CHECK_FALSE(copy(f("link"), f.dir, "a"));
	CHECK_FALSE(copy(f("link"), f("src"), "d"));
	CHECK(linkTo(f("link")) == "src");
	CHECK(kind(f("src")) == 'f');
	CHECK(get(f("src")) == "text");
}

TEST_CASE("a file copied onto a link that leads nowhere takes its place", "[helpers][cp]")
{
	Folder f;
	put(f("src"), "text");
	REQUIRE(symlink("nowhere", f("dangling").c_str()) == 0);

	CHECK(copy(f("src"), f("dangling")));
	CHECK(kind(f("dangling")) == 'f');
	CHECK(get(f("dangling")) == "text");
	CHECK(kind(f("nowhere")) == '-');
}

TEST_CASE("a link that cannot be replaced is not followed", "[helpers][cp]")
{
	Folder f;
	put(f("src"), "text");
	put(f("other"), "other");
	// The mode of a directory does not keep root from writing into it.
	if (geteuid() == 0)
		return;
	REQUIRE(mkdir(f("fixed").c_str(), 0755) == 0);
	REQUIRE(symlink("../nowhere", f("fixed/dangling").c_str()) == 0);
	REQUIRE(symlink("../other", f("fixed/live").c_str()) == 0);
	REQUIRE(chmod(f("fixed").c_str(), 0555) == 0);

	CHECK(copyError(f("src"), f("fixed/dangling")).find(strerror(EACCES)) != std::string::npos);
	CHECK(kind(f("nowhere")) == '-');
	CHECK(copyError(f("src"), f("fixed/live")).find(strerror(EACCES)) != std::string::npos);
	CHECK(get(f("other")) == "other");
}

/* The file system of the message queues stands in for a FAT storage: files can
 * be made and removed in it, links cannot. */
TEST_CASE("a file stays where no link can take its place", "[helpers][cp]")
{
	const std::string queues = "/dev/mqueue";
	Folder f;
	const std::string name = f.dir.substr(f.dir.find_last_of("/") + 1);
	const std::string there = queues + "/" + name;
	const int fd = open(there.c_str(), O_CREAT | O_EXCL | O_RDONLY, 0600);
	if (fd < 0)
		return;
	close(fd);
	REQUIRE(mkdir(f("tree").c_str(), 0755) == 0);
	REQUIRE(symlink("nowhere", f("tree/" + name).c_str()) == 0);

	CHECK_FALSE(copy(f("tree"), queues, "r"));
	CHECK(kind(there) == 'f');
	unlink(there.c_str());
}

TEST_CASE("a tree is copied, and again over the copy", "[helpers][cp]")
{
	Folder f;
	REQUIRE(CFileHelpers::createDir(f("tree/one/two").c_str()));
	put(f("tree/file"), "x");
	put(f("tree/one/two/file"), "y");
	REQUIRE(symlink("file", f("tree/link").c_str()) == 0);
	REQUIRE(symlink("nowhere", f("tree/dangling").c_str()) == 0);

	CHECK_FALSE(copy(f("tree"), f("copy")));
	CHECK(kind(f("copy")) == '-');
	CHECK(copy(f("tree"), f("copy"), "r"));
	CHECK(copy(f("tree"), f("copy"), "a"));
	CHECK(get(f("copy/file")) == "x");
	CHECK(get(f("copy/one/two/file")) == "y");
	CHECK(linkTo(f("copy/link")) == "file");
	CHECK(linkTo(f("copy/dangling")) == "nowhere");
}

TEST_CASE("a link to a tree is followed like the tree itself", "[helpers][cp]")
{
	Folder f;
	REQUIRE(mkdir(f("tree").c_str(), 0755) == 0);
	put(f("tree/file"), "x");
	REQUIRE(symlink("tree", f("link").c_str()) == 0);

	CHECK_FALSE(copy(f("link"), f("copy")));
	CHECK(kind(f("copy")) == '-');
	CHECK(copy(f("link"), f("copy"), "r"));
	CHECK(kind(f("copy")) == 'd');
	CHECK(get(f("copy/file")) == "x");
}

TEST_CASE("a tree that was copied in part is reported", "[helpers][cp]")
{
	Folder f;
	REQUIRE(mkdir(f("tree").c_str(), 0755) == 0);
	put(f("tree/file"), "x");
	REQUIRE(mkfifo(f("tree/fifo").c_str(), 0600) == 0);

	CHECK(copyError(f("tree"), f("copy"), "r").find("tree/fifo") != std::string::npos);
	// The rest is there all the same.
	CHECK(get(f("copy/file")) == "x");

	put(f("inway"), "x");
	CHECK_FALSE(copy(f("tree"), f("inway"), "r"));
	CHECK(get(f("inway")) == "x");
}

TEST_CASE("a tree is not copied into itself", "[helpers][cp]")
{
	Folder f;
	REQUIRE(CFileHelpers::createDir(f("tree/sub").c_str()));
	put(f("tree/file"), "x");
	REQUIRE(symlink("tree/sub", f("in").c_str()) == 0);

	CHECK_FALSE(copy(f("tree"), f("tree"), "r"));
	CHECK_FALSE(copy(f("tree"), f("tree/new/deep"), "r"));
	CHECK_FALSE(copy(f("tree"), f("in/new"), "r"));
	CHECK(kind(f("tree/new")) == '-');
	CHECK(kind(f("tree/sub/new")) == '-');
	CHECK(get(f("tree/file")) == "x");

	// All there is lies in the root directory. Nothing can be made in /proc, so
	// a copy that is tried after all ends at once.
	CHECK(copyError("/.", "/proc/none", "r").find("into itself") != std::string::npos);
	CHECK(copyError("//", "/proc/none", "r").find("into itself") != std::string::npos);
	if (geteuid() != 0)
		CHECK(copyError("/.", "/test_filehelpers_none", "r").find("into itself") != std::string::npos);

	// A name that only begins the same is another tree.
	CHECK(copy(f("tree"), f("tree2"), "r"));
	CHECK(get(f("tree2/file")) == "x");
}
