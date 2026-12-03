/*
 * test_configfile.cpp - tests for saving a settings file
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fstream>
#include <pthread.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <configfile.h>

namespace
{

/* A directory of its own under /tmp, emptied and removed again at the end of
   the case. */
class ScratchDir
{
	public:
		ScratchDir()
		{
			char tmpl[] = "/tmp/coreapi-cfg-XXXXXX";
			char *made = mkdtemp(tmpl);
			path = made != NULL ? made : "";
		}

		~ScratchDir()
		{
			if (path.empty())
				return;
			std::vector<std::string> left = entries();
			for (size_t i = 0; i < left.size(); i++)
			{
				const std::string p = path + "/" + left[i];
				if (rmdir(p.c_str()) != 0)
					unlink(p.c_str());
			}
			rmdir(path.c_str());
		}

		std::vector<std::string> entries() const
		{
			std::vector<std::string> out;
			DIR *d = opendir(path.c_str());
			if (d == NULL)
				return out;
			while (struct dirent *e = readdir(d))
			{
				if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
					out.push_back(e->d_name);
			}
			closedir(d);
			return out;
		}

		std::string path;
};

std::string contentOf(const std::string &file)
{
	std::ifstream in(file.c_str());
	std::ostringstream all;
	all << in.rdbuf();
	return all.str();
}

/* Two writers of one file, each with a settings object of its own, as two
   threads of the program that save the same file are. A case cannot assert
   below a pthread entry point, so each writer only counts what it saw. */
struct Writer
{
	std::string target;
	std::string value;
	int rounds;
	std::atomic<int> refused;

	Writer() : rounds(0), refused(0) {}
};

void *saveRepeatedly(void *arg)
{
	Writer *w = static_cast<Writer *>(arg);
	for (int i = 0; i < w->rounds; i++)
	{
		CConfigFile cfg('=');
		cfg.setString("who", w->value);
		cfg.setString("padding", std::string(4096, 'p'));
		if (!cfg.saveConfig(w->target))
			++w->refused;
	}
	return NULL;
}

/* What the next fchmod of this process answers instead of setting the mode, once;
   nought for none. A file system that keeps no mode per file, as FAT on a stick,
   refuses it with EPERM. */
volatile int g_refuse_mode = 0;

} // anonymous namespace

extern "C" int fchmod(int fd, mode_t mode)
{
	// Initialised once and safely, the case of two saves calling this from two threads.
	static int (*const real_fchmod)(int, mode_t) = (int (*)(int, mode_t))dlsym(RTLD_NEXT, "fchmod");
	if (g_refuse_mode != 0)
	{
		errno = g_refuse_mode;
		g_refuse_mode = 0;
		return -1;
	}
	return real_fchmod(fd, mode);
}

/* The file that is renamed into place cannot be, because the name it goes to
   is a directory: the save has to say so, and keep the change marked so the
   next save tries again. */
TEST_CASE("a save whose file cannot be put in place answers false and keeps the change", "[configfile]")
{
	ScratchDir dir;
	REQUIRE_FALSE(dir.path.empty());
	const std::string target = dir.path + "/neutrino.conf";
	REQUIRE(mkdir(target.c_str(), 0755) == 0);

	CConfigFile cfg('=');
	cfg.setString("language", "deutsch");
	REQUIRE(cfg.getModifiedFlag());

	CHECK_FALSE(cfg.saveConfig(target));
	CHECK(cfg.getModifiedFlag());
	// nothing is left beside the file that was not written
	CHECK(dir.entries() == std::vector<std::string>(1, "neutrino.conf"));
}

TEST_CASE("a save that lands answers true, clears the mark and leaves nothing beside the file", "[configfile]")
{
	ScratchDir dir;
	REQUIRE_FALSE(dir.path.empty());
	const std::string target = dir.path + "/neutrino.conf";

	CConfigFile cfg('=');
	cfg.setString("language", "deutsch");
	cfg.setInt32("repeat_blocker", 450);
	REQUIRE(cfg.getModifiedFlag());

	REQUIRE(cfg.saveConfig(target));
	CHECK_FALSE(cfg.getModifiedFlag());
	CHECK(contentOf(target) == "language=deutsch\nrepeat_blocker=450\n");

	struct stat st;
	REQUIRE(stat(target.c_str(), &st) == 0);
	CHECK((st.st_mode & 07777) == 0644);
	CHECK(dir.entries() == std::vector<std::string>(1, "neutrino.conf"));
}

/* Two saves of one file at the same time must not take each other's half
   written file, and neither may be told it failed when its file did land. */
TEST_CASE("two saves of one file at the same time both land", "[configfile]")
{
	ScratchDir dir;
	REQUIRE_FALSE(dir.path.empty());
	const std::string target = dir.path + "/neutrino.conf";

	Writer a, b;
	a.target = b.target = target;
	a.value = "first";
	b.value = "second";
	a.rounds = b.rounds = 200;

	pthread_t ta, tb;
	REQUIRE(pthread_create(&ta, NULL, saveRepeatedly, &a) == 0);
	REQUIRE(pthread_create(&tb, NULL, saveRepeatedly, &b) == 0);
	pthread_join(ta, NULL);
	pthread_join(tb, NULL);

	CHECK(a.refused == 0);
	CHECK(b.refused == 0);
	const std::string padding = "padding=" + std::string(4096, 'p') + "\n";
	const std::string got = contentOf(target);
	CHECK((got == padding + "who=first\n" || got == padding + "who=second\n"));
	CHECK(dir.entries() == std::vector<std::string>(1, "neutrino.conf"));
}

/* A stick or a share for the backups may keep no mode per file and refuse to set
   one: the data lands all the same, so that is no failed save. */
TEST_CASE("a save to a file system that keeps no modes still lands", "[configfile]")
{
	ScratchDir dir;
	REQUIRE_FALSE(dir.path.empty());
	const std::string target = dir.path + "/neutrino.conf";

	CConfigFile cfg('=');
	cfg.setString("language", "deutsch");
	g_refuse_mode = EPERM;
	CHECK(cfg.saveConfig(target));
	// the refusal was reached, not left waiting for some later call
	CHECK(g_refuse_mode == 0);
	g_refuse_mode = 0;
	CHECK_FALSE(cfg.getModifiedFlag());
	CHECK(contentOf(target) == "language=deutsch\n");
	CHECK(dir.entries() == std::vector<std::string>(1, "neutrino.conf"));
}

TEST_CASE("a mode that cannot be set for another reason fails the save", "[configfile]")
{
	ScratchDir dir;
	REQUIRE_FALSE(dir.path.empty());
	const std::string target = dir.path + "/neutrino.conf";

	CConfigFile cfg('=');
	cfg.setString("language", "deutsch");
	g_refuse_mode = EIO;
	CHECK_FALSE(cfg.saveConfig(target));
	CHECK(g_refuse_mode == 0);
	g_refuse_mode = 0;
	CHECK(cfg.getModifiedFlag());
	CHECK(dir.entries().empty());
}
