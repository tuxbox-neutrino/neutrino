/*
 * mtdimage.cpp - an image on its way to a flash partition and back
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <system/mtdimage.h>

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

namespace mtdimage
{

namespace
{

/* All n bytes, or false with the reason as in Result. */
bool readAll(int fd, char *buf, size_t n, int &error)
{
	while (n > 0)
	{
		const ssize_t r = ::read(fd, buf, n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
		{
			error = r < 0 ? errno : 0;
			return false;
		}
		buf += r;
		n -= r;
	}
	return true;
}

bool writeAll(int fd, const char *buf, size_t n, int &error)
{
	while (n > 0)
	{
		const ssize_t w = ::write(fd, buf, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
		{
			error = w < 0 ? errno : 0;
			return false;
		}
		buf += w;
		n -= w;
	}
	return true;
}

bool isBad(const Partition &partition, uint32_t at)
{
	return partition.bad && partition.bad(partition.fd, at);
}

/* Takes at, where the next page would be, past bad blocks and the descriptor
   with it; false when no good block is left. */
bool toGoodBlock(const Partition &partition, uint32_t &at)
{
	if (at % partition.erasesize)
		return true;
	while (at < partition.size && isBad(partition, at))
		at += partition.erasesize;
	return at < partition.size && lseek(partition.fd, at, SEEK_SET) == (off_t) at;
}

} // namespace

uint32_t room(const Partition &partition)
{
	uint32_t good = 0;
	for (uint32_t at = 0; at < partition.size; at += partition.erasesize)
		if (!isBad(partition, at))
			good += partition.erasesize;
	return good;
}

Result write(int image, uint64_t length, const Partition &partition, const Progress &progress)
{
	if (length > room(partition))
		return Result(NoRoom);

	std::vector<char> page(partition.writesize);
	uint32_t at = 0;
	int error = ENOSPC;
	for (uint64_t done = 0; done < length; at += page.size())
	{
		const size_t part = std::min<uint64_t>(page.size(), length - done);
		memset(&page[0] + part, 0, page.size() - part);
		if (!readAll(image, &page[0], part, error))
			return Result(ImageFailed, done, error);
		if (!toGoodBlock(partition, at) || !writeAll(partition.fd, &page[0], page.size(), error))
			return Result(FlashFailed, at, error);
		done += part;
		if (progress)
			progress(done, length);
	}
	return Result(Done);
}

Result read(const Partition &partition, int image, const Progress &progress)
{
	const uint64_t total = room(partition);
	std::vector<char> page(partition.writesize);
	uint32_t at = 0;
	int error = ENOSPC;
	for (uint64_t done = 0; done < total; at += page.size())
	{
		if (!toGoodBlock(partition, at) || !readAll(partition.fd, &page[0], page.size(), error))
			return Result(FlashFailed, at, error);
		if (!writeAll(image, &page[0], page.size(), error))
			return Result(ImageFailed, done, error);
		done += page.size();
		if (progress)
			progress(done, total);
	}
	return Result(Done);
}

} // namespace mtdimage
