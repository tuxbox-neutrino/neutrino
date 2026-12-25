/*
 * test_mtdimage.cpp - tests for the way of an image to a flash partition and back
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

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <system/mtdimage.h>

/* The flash is a file: four blocks of four pages, erased, so full of 0xff. */
namespace
{

const uint32_t kPage = 2048;
const uint32_t kBlock = 4 * kPage;
const uint32_t kSize = 4 * kBlock;

std::set<uint32_t> bad_blocks;

bool isBad(int, uint32_t offset)
{
	return bad_blocks.count(offset / kBlock) != 0;
}

class File
{
	public:
		explicit File(const std::string &content) : f(tmpfile())
		{
			REQUIRE(f != NULL);
			REQUIRE(::write(fd(), content.data(), content.size()) == (ssize_t) content.size());
			REQUIRE(lseek(fd(), 0, SEEK_SET) == 0);
		}
		~File() { fclose(f); }
		int fd() const { return fileno(f); }
		std::string content() const
		{
			std::string all;
			char buf[4096];
			off_t at = 0;
			ssize_t n;
			while ((n = pread(fd(), buf, sizeof(buf), at)) > 0)
			{
				all.append(buf, n);
				at += n;
			}
			return all;
		}
	private:
		File(const File &);
		File &operator=(const File &);
		FILE *f;
};

// No two pages of it are the same.
std::string image(size_t length)
{
	std::string s(length, '\0');
	for (size_t i = 0; i < length; i++)
		s[i] = (char) ((i / kPage + 1) ^ (i % 251));
	return s;
}

std::string erased(size_t length)
{
	return std::string(length, '\xff');
}

mtdimage::Partition partition(int fd, std::set<uint32_t> bad = std::set<uint32_t>())
{
	bad_blocks = bad;
	mtdimage::Partition p;
	p.fd = fd;
	p.size = kSize;
	p.erasesize = kBlock;
	p.writesize = kPage;
	p.bad = isBad;
	return p;
}

struct Steps
{
	std::vector<uint64_t> done;
	uint64_t total;

	Steps() : total(0) {}
	mtdimage::Progress slot()
	{
		return [this](uint64_t d, uint64_t t) { done.push_back(d); total = t; };
	}
};

} // namespace

TEST_CASE("an image is written page by page, its last page filled up", "[mtdimage]")
{
	const std::string img = image(5 * kPage + 100);
	File from(img), flash(erased(kSize));
	Steps steps;

	const mtdimage::Result r = mtdimage::write(from.fd(), img.size(), partition(flash.fd()), steps.slot());

	CHECK(r.outcome == mtdimage::Done);
	CHECK((flash.content() == img + std::string(kPage - 100, '\0') + erased(kSize - 6 * kPage)));
	REQUIRE(steps.done.size() == 6);
	CHECK(steps.done.front() == kPage);
	CHECK(steps.done.back() == img.size());
	CHECK(steps.total == img.size());
}

TEST_CASE("an image is written around the bad blocks", "[mtdimage]")
{
	File flash(erased(kSize));

	SECTION("in the middle")
	{
		const std::string img = image(kBlock + 2 * kPage);
		File from(img);

		const mtdimage::Result r = mtdimage::write(from.fd(), img.size(), partition(flash.fd(), {1, 2}), mtdimage::Progress());

		CHECK(r.outcome == mtdimage::Done);
		CHECK((flash.content() == img.substr(0, kBlock) + erased(2 * kBlock) + img.substr(kBlock) + erased(2 * kPage)));
	}

	SECTION("at the begin and at the end")
	{
		const std::string img = image(2 * kBlock);
		File from(img);

		const mtdimage::Result r = mtdimage::write(from.fd(), img.size(), partition(flash.fd(), {0, 3}), mtdimage::Progress());

		CHECK(r.outcome == mtdimage::Done);
		CHECK((flash.content() == erased(kBlock) + img + erased(kBlock)));
	}
}

TEST_CASE("a flash that has no bad blocks is not asked for them", "[mtdimage]")
{
	const std::string img = image(kSize);
	File from(img), flash(erased(kSize));
	mtdimage::Partition p = partition(flash.fd(), {0, 1, 2, 3});
	p.bad = NULL;

	CHECK(mtdimage::room(p) == kSize);
	CHECK(mtdimage::write(from.fd(), img.size(), p, mtdimage::Progress()).outcome == mtdimage::Done);
	CHECK((flash.content() == img));
}

TEST_CASE("an image that comes in pieces is written whole", "[mtdimage]")
{
	const std::string img = image(3 * kPage + 7);
	File flash(erased(kSize));
	int ends[2];
	REQUIRE(pipe(ends) == 0);
	std::thread sender([&img, &ends]() {
		for (size_t at = 0; at < img.size(); at += 700)
		{
			const size_t n = std::min((size_t) 700, img.size() - at);
			if (::write(ends[1], img.data() + at, n) != (ssize_t) n)
				break;
			usleep(1000);
		}
		close(ends[1]);
	});

	const mtdimage::Result r = mtdimage::write(ends[0], img.size(), partition(flash.fd()), mtdimage::Progress());
	sender.join();
	close(ends[0]);

	CHECK(r.outcome == mtdimage::Done);
	CHECK((flash.content().substr(0, img.size()) == img));
}

TEST_CASE("a page that cannot be written ends the writing", "[mtdimage]")
{
	const std::string img = image(6 * kPage);
	File from(img);
	// a file that takes no byte behind its end stands for the page that fails
	const int fd = memfd_create("flash", MFD_ALLOW_SEALING);
	REQUIRE(fd >= 0);
	REQUIRE(ftruncate(fd, 2 * kBlock - kPage) == 0);
	REQUIRE(fcntl(fd, F_ADD_SEALS, F_SEAL_GROW) == 0);
	Steps steps;

	mtdimage::Result r = mtdimage::write(from.fd(), img.size(), partition(fd), steps.slot());
	CHECK(r.outcome == mtdimage::Done);

	SECTION("and is named with the reason")
	{
		REQUIRE(lseek(from.fd(), 0, SEEK_SET) == 0);
		REQUIRE(lseek(fd, 0, SEEK_SET) == 0);
		steps = Steps();
		r = mtdimage::write(from.fd(), img.size(), partition(fd, {0}), steps.slot());
		CHECK(r.outcome == mtdimage::FlashFailed);
		CHECK(r.offset == 2 * kBlock - kPage);
		CHECK(r.error == EPERM);
		REQUIRE(steps.done.size() == 3);
		CHECK(steps.done.back() == 3 * kPage);
	}
	close(fd);
}

TEST_CASE("an image that ends early is not written as if it were whole", "[mtdimage]")
{
	const std::string img = image(2 * kPage + 10);
	File from(img), flash(erased(kSize));

	const mtdimage::Result r = mtdimage::write(from.fd(), img.size() + 1, partition(flash.fd(), {0}), mtdimage::Progress());

	CHECK(r.outcome == mtdimage::ImageFailed);
	CHECK(r.offset == 2 * kPage);
	CHECK(r.error == 0);
	CHECK((flash.content() == erased(kBlock) + img.substr(0, 2 * kPage) + erased(kSize - kBlock - 2 * kPage)));
}

TEST_CASE("the bad blocks take from the room of a partition", "[mtdimage]")
{
	File flash(erased(kSize));
	CHECK(mtdimage::room(partition(flash.fd())) == kSize);
	CHECK(mtdimage::room(partition(flash.fd(), {3})) == kSize - kBlock);
	CHECK(mtdimage::room(partition(flash.fd(), {0, 1, 2, 3})) == 0);
}

TEST_CASE("an image without enough room leaves the flash alone", "[mtdimage]")
{
	const std::string img = image(3 * kBlock + 1);
	File from(img), flash(erased(kSize));

	const mtdimage::Result r = mtdimage::write(from.fd(), img.size(), partition(flash.fd(), {1}), mtdimage::Progress());

	CHECK(r.outcome == mtdimage::NoRoom);
	CHECK((flash.content() == erased(kSize)));
	CHECK(mtdimage::write(from.fd(), 3 * kBlock, partition(flash.fd(), {1}), mtdimage::Progress()).outcome == mtdimage::Done);
}

TEST_CASE("a partition is read without its bad blocks", "[mtdimage]")
{
	const std::string content = image(kSize);
	File flash(content), to("");
	Steps steps;

	const mtdimage::Result r = mtdimage::read(partition(flash.fd(), {0, 2}), to.fd(), steps.slot());

	CHECK(r.outcome == mtdimage::Done);
	CHECK((to.content() == content.substr(kBlock, kBlock) + content.substr(3 * kBlock)));
	REQUIRE(steps.done.size() == 8);
	CHECK(steps.done.back() == 2 * kBlock);
	CHECK(steps.total == 2 * kBlock);
}

TEST_CASE("a page that cannot be read ends the reading and is named", "[mtdimage]")
{
	const std::string content = image(kBlock + kPage);
	File flash(content), to("");

	const mtdimage::Result r = mtdimage::read(partition(flash.fd()), to.fd(), mtdimage::Progress());

	CHECK(r.outcome == mtdimage::FlashFailed);
	CHECK(r.offset == kBlock + kPage);
	CHECK(r.error == 0);
	CHECK((to.content() == content));
}

TEST_CASE("a file that takes no more ends the reading", "[mtdimage]")
{
	File flash(image(kSize));
	const int full = open("/dev/full", O_WRONLY);
	REQUIRE(full >= 0);

	const mtdimage::Result r = mtdimage::read(partition(flash.fd()), full, mtdimage::Progress());
	close(full);

	CHECK(r.outcome == mtdimage::ImageFailed);
	CHECK(r.offset == 0);
	CHECK(r.error == ENOSPC);
}
