/*
 * test_statfsunit.cpp - tests for the unit statfs_block_unit() gives the
 * block counts of statfs()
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
 * statfs() counts the blocks of a filesystem in its fragment size f_frsize;
 * f_bsize is the size the filesystem prefers for a transfer and can be
 * larger. The unit is f_frsize, and f_bsize only where a filesystem reports
 * no fragment size; a filesystem with neither above zero has no unit (0).
 * On a real filesystem the block count times the unit is the size
 * statvfs() gives, and get_fs_usage() reports that unit.
 */

#include "support/catch.hpp"

#include <cstring>
#include <stdint.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>

#include <system/helpers.h>

TEST_CASE("the blocks of statfs are counted in the fragment size", "[helpers][statfs]")
{
	struct statfs s;
	memset(&s, 0, sizeof(s));
	s.f_bsize = 131072;
	s.f_frsize = 4096;
	CHECK(statfs_block_unit(s) == 4096);
}

TEST_CASE("without a fragment size the block size is the unit", "[helpers][statfs]")
{
	struct statfs s;
	memset(&s, 0, sizeof(s));
	s.f_bsize = 4096;
	CHECK(statfs_block_unit(s) == 4096);
}

TEST_CASE("a filesystem that reports no size above zero gives no unit", "[helpers][statfs]")
{
	struct statfs s;
	memset(&s, 0, sizeof(s));
	CHECK(statfs_block_unit(s) == 0);
	s.f_frsize = -1;
	s.f_bsize = -1;
	CHECK(statfs_block_unit(s) == 0);
}

TEST_CASE("the blocks of / in that unit are the size statvfs reports", "[helpers][statfs]")
{
	struct statfs s;
	struct statvfs v;
	REQUIRE(statfs("/", &s) == 0);
	REQUIRE(statvfs("/", &v) == 0);
	CHECK((uint64_t) s.f_blocks * statfs_block_unit(s)
	      == (uint64_t) v.f_blocks * (uint64_t) v.f_frsize);
}

TEST_CASE("get_fs_usage reports the unit its block counts are in", "[helpers][statfs]")
{
	uint64_t total = 0, used = 0;
	long unit = 0;
	REQUIRE(get_fs_usage("/", total, used, &unit));
	struct statvfs v;
	REQUIRE(statvfs("/", &v) == 0);
	CHECK((uint64_t) unit == (uint64_t) v.f_frsize);
	CHECK(total == (uint64_t) v.f_blocks);
}
