/*
 * test_md5.cpp - the MD5 of a file
 *
 * Copyright (C) 2026 NI-Team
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

#include <cstdio>
#include <string>
#include <unistd.h>

#include "libmd5sum/libmd5sum.h"

namespace
{

// The digest of a file holding text, as 32 lower-case hex digits.
std::string md5Of(const std::string &text)
{
	char path[] = "/tmp/coreapi-md5-XXXXXX";
	const int fd = mkstemp(path);
	REQUIRE(fd >= 0);
	REQUIRE(write(fd, text.data(), text.size()) == (ssize_t) text.size());
	close(fd);
	unsigned char sum[16];
	const int rc = md5_file(path, 1, sum);
	unlink(path);
	REQUIRE(rc == 0);
	std::string hex;
	char two[3];
	for (int i = 0; i < 16; i++)
	{
		snprintf(two, sizeof(two), "%02x", sum[i]);
		hex += two;
	}
	return hex;
}

} // namespace

/* The vectors of RFC 1321, read from a file: the stream, the blocks and the
   bytes left over all run, the last one across more than one block. */
TEST_CASE("md5_file gives the digests of RFC 1321", "[md5]")
{
	CHECK(md5Of("") == "d41d8cd98f00b204e9800998ecf8427e");
	CHECK(md5Of("abc") == "900150983cd24fb0d6963f7d28e17f72");
	CHECK(md5Of("message digest") == "f96b697d7cb7938d525a2f31aaf161d0");
	CHECK(md5Of("12345678901234567890123456789012345678901234567890123456789012345678901234567890")
	      == "57edf4a22be3c955ac49da2e2107b67a");
}
