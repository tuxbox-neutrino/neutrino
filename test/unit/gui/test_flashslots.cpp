/*
 * test_flashslots.cpp - tests for the program that reads what the slots hold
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
 * The slots are directories in a scratch directory that stands for the
 * partition. Mounting one needs a system of its own and is not tested here.
 */

#include "support/catch.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <gui/flash/flash_slots.h>

using flash_rules::SlotImage;
using flash_slots::readDirectory;
using flash_slots::readPartition;

namespace
{

int removeEntry(const char *path, const struct stat *, int, struct FTW *)
{
	return remove(path);
}

/* A partition with an empty slot directory linuxrootfs2. */
class Partition
{
public:
	Partition() : base(-1)
	{
		char name[] = "/tmp/flashslots-XXXXXX";
		const char *made = mkdtemp(name);
		REQUIRE(made != NULL);
		dir = made;
		base = open(made, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		REQUIRE(base >= 0);
		addDir("linuxrootfs2");
	}
	~Partition()
	{
		close(base);
		chmod(at("linuxrootfs2").c_str(), 0755);
		nftw(dir.c_str(), removeEntry, 8, FTW_DEPTH | FTW_PHYS);
	}

	std::string at(const std::string &name) const { return dir + "/" + name; }

	/* Makes the directory and those above it. */
	void addDir(const std::string &name) const
	{
		for (size_t slash = name.find('/'); slash != std::string::npos; slash = name.find('/', slash + 1))
			mkdir(at(name.substr(0, slash)).c_str(), 0755);
		mkdir(at(name).c_str(), 0755);
	}

	void addFile(const std::string &name, const std::string &text) const
	{
		const size_t slash = name.rfind('/');
		if (slash != std::string::npos)
			addDir(name.substr(0, slash));
		FILE *fp = fopen(at(name).c_str(), "w");
		REQUIRE(fp != NULL);
		REQUIRE(fwrite(text.data(), 1, text.length(), fp) == text.length());
		REQUIRE(fclose(fp) == 0);
	}

	/* Whether the list of a directory tells which entries are directories. */
	bool listTellsTypes() const
	{
		DIR *list = opendir(dir.c_str());
		REQUIRE(list != NULL);
		bool tells = true;
		const struct dirent *entry;
		while ((entry = readdir(list)) != NULL)
			tells = tells && entry->d_type != DT_UNKNOWN;
		closedir(list);
		return tells;
	}

	SlotImage read(const std::string &directory = "linuxrootfs2") const
	{
		return readDirectory(base, directory);
	}

	int base;

private:
	Partition(const Partition &);
	Partition &operator=(const Partition &);

	std::string dir;
};

const std::string kImageVersion = "distro=tuxbox\nimageversion=4.0.35.562\n";

size_t openDescriptors()
{
	size_t count = 0;
	DIR *dir = opendir("/proc/self/fd");
	REQUIRE(dir != NULL);
	while (readdir(dir) != NULL)
		++count;
	closedir(dir);
	return count;
}

} // namespace

TEST_CASE("a slot is named by the first file that names its image", "[flashslots]")
{
	Partition p;

	SECTION("etc/image-version")
	{
		p.addFile("linuxrootfs2/etc/image-version", kImageVersion);
		p.addFile("linuxrootfs2/.version", "creator=other\nimageversion=1\n");
		const SlotImage slot = p.read();
		CHECK(slot.state == SlotImage::IMAGE);
		CHECK(slot.title == "tuxbox 4.0.35.562");
	}
	SECTION("var/etc/image-version")
	{
		p.addFile("linuxrootfs2/var/etc/image-version", kImageVersion);
		const SlotImage slot = p.read();
		CHECK(slot.state == SlotImage::IMAGE);
		CHECK(slot.title == "tuxbox 4.0.35.562");
	}
	SECTION("usr/lib/enigma.info")
	{
		p.addFile("linuxrootfs2/usr/lib/enigma.info", "distro=openatv\nimageversion='7.5'\n");
		const SlotImage slot = p.read();
		CHECK(slot.state == SlotImage::IMAGE);
		CHECK(slot.title == "openatv 7.5");
	}
	SECTION(".version")
	{
		p.addFile("linuxrootfs2/.version", "creator=NG\nimageversion=3.20\n");
		const SlotImage slot = p.read();
		CHECK(slot.state == SlotImage::IMAGE);
		CHECK(slot.title == "NG 3.20");
	}
	SECTION("a file without a name is passed over")
	{
		p.addFile("linuxrootfs2/etc/image-version", "build=1\n");
		p.addFile("linuxrootfs2/usr/lib/enigma.info", "distro=openatv\nimageversion='7.5'\n");
		const SlotImage slot = p.read();
		CHECK(slot.state == SlotImage::IMAGE);
		CHECK(slot.title == "openatv 7.5");
	}
	SECTION("a file that is far too long")
	{
		p.addFile("linuxrootfs2/etc/image-version", kImageVersion + std::string(200000, 'x') + "\n");
		const SlotImage slot = p.read();
		CHECK(slot.state == SlotImage::IMAGE);
		CHECK(slot.title == "tuxbox 4.0.35.562");
	}
}

TEST_CASE("a slot is empty only when nothing is in it", "[flashslots]")
{
	Partition p;
	struct stat st;
	REQUIRE(stat(p.at("linuxrootfs2").c_str(), &st) == 0);
	if (st.st_nlink != 2)
	{
		/* As on btrfs. The slots lie on ext4, which does. */
		WARN("the file system of /tmp does not count the links of a directory");
		CHECK(p.read().state == SlotImage::UNKNOWN);
		return;
	}
	CHECK(p.read().state == SlotImage::EMPTY);
	if (p.listTellsTypes())
		CHECK(p.read("linuxrootfs3").state == SlotImage::EMPTY);
	else
	{
		/* As on XFS made with ftype=0. */
		WARN("the file system of /tmp does not tell the types of entries");
		CHECK(p.read("linuxrootfs3").state == SlotImage::UNKNOWN);
	}

	const char *const entries[] = { "linuxrootfs2/etc", "linuxrootfs2/lost+found", "linuxrootfs2/.hidden" };
	for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i)
	{
		INFO(entries[i]);
		p.addDir(entries[i]);
		CHECK(p.read().state == SlotImage::UNKNOWN);
		REQUIRE(rmdir(p.at(entries[i]).c_str()) == 0);
	}
	p.addFile("linuxrootfs2/.file", "");
	CHECK(p.read().state == SlotImage::UNKNOWN);
}

TEST_CASE("no link of a foreign system is followed", "[flashslots]")
{
	Partition p;
	p.addFile("other/etc/image-version", kImageVersion);
	SlotImage slot;

	SECTION("the slot")
	{
		REQUIRE(symlink("other", p.at("linuxrootfs4").c_str()) == 0);
		slot = p.read("linuxrootfs4");
	}
	SECTION("a directory in it")
	{
		REQUIRE(symlink("../other/etc", p.at("linuxrootfs2/etc").c_str()) == 0);
		slot = p.read();
	}
	SECTION("the file")
	{
		p.addDir("linuxrootfs2/etc");
		REQUIRE(symlink("../../other/etc/image-version", p.at("linuxrootfs2/etc/image-version").c_str()) == 0);
		slot = p.read();
	}
	CHECK(slot.state == SlotImage::UNKNOWN);
	CHECK(slot.title.empty());
}

TEST_CASE("what is no plain file is not read", "[flashslots]")
{
	Partition p;
	p.addDir("linuxrootfs2/etc");
	REQUIRE(mkfifo(p.at("linuxrootfs2/etc/image-version").c_str(), 0644) == 0);
	const time_t start = time(NULL);
	CHECK(p.read().state == SlotImage::UNKNOWN);
	CHECK(time(NULL) - start <= 1);

	/* a file in the place of the slot */
	p.addFile("linuxrootfs3", kImageVersion);
	CHECK(p.read("linuxrootfs3").state == SlotImage::UNKNOWN);
}

TEST_CASE("a slot that cannot be read is unknown", "[flashslots]")
{
	Partition p;
	const char *const names[] = { "", ".", "..", "../linuxrootfs2", "linuxrootfs2/etc", "/linuxrootfs2" };
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
	{
		INFO(names[i]);
		CHECK(p.read(names[i]).state == SlotImage::UNKNOWN);
	}
	CHECK(readDirectory(-1, "linuxrootfs2").state == SlotImage::UNKNOWN);

	/* root may read it all the same */
	if (geteuid() != 0)
	{
		REQUIRE(chmod(p.at("linuxrootfs2").c_str(), 0) == 0);
		CHECK(p.read().state == SlotImage::UNKNOWN);
	}
}

TEST_CASE("a partition that cannot be read leaves its slots unknown", "[flashslots]")
{
	Partition p;
	p.addFile("disk", std::string(4096, '\0'));
	const std::vector<std::string> directories = { "linuxrootfs1", "linuxrootfs2", "linuxrootfs3" };
	const std::string devices[] = { p.at("disk"), p.at("missing"), "/dev/null", "" };
	const size_t before = openDescriptors();
	for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); ++i)
	{
		INFO(devices[i]);
		std::vector<SlotImage> images(1);
		images[0].state = SlotImage::EMPTY;
		readPartition(devices[i], directories, images);
		REQUIRE(images.size() == 3);
		for (size_t k = 0; k < images.size(); ++k)
			CHECK(images[k].state == SlotImage::UNKNOWN);
	}
	CHECK(openDescriptors() == before);
}
