/*
 * mtdimage.h - an image on its way to a flash partition and back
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

#ifndef __mtdimage_h__
#define __mtdimage_h__

#include <stdint.h>

#include <functional>

namespace mtdimage
{

struct Partition
{
	int fd;
	uint32_t size;
	uint32_t erasesize;	// of a block
	uint32_t writesize;	// of a page
	bool (*bad)(int fd, uint32_t offset);	// is the block at offset a bad one? NULL: there are none

	Partition() : fd(-1), size(0), erasesize(0), writesize(0), bad(0) {}
};

enum Outcome
{
	Done,
	ImageFailed,	// the file of the image could not be read or written
	FlashFailed,	// the partition could not be read or written
	NoRoom		// the image does not fit, nothing was written
};

struct Result
{
	Outcome outcome;
	uint32_t offset;	// where it failed, in that file or partition
	int error;		// errno, 0 when the file or the partition was at its end

	Result(Outcome o, uint32_t at = 0, int e = 0) : outcome(o), offset(at), error(e) {}
};

/* Called after each page with the bytes of the image that are done. */
typedef std::function<void (uint64_t done, uint64_t total)> Progress;

/* The bytes the good blocks of a partition hold. */
uint32_t room(const Partition &partition);

/* Writes length bytes from image, in pages, to the good blocks of a partition
   that is erased, and fills the last page up with zeros. Both start where their
   descriptors stand, the partition at its begin. Stops at the first page that
   fails. */
Result write(int image, uint64_t length, const Partition &partition, const Progress &progress);

/* Reads the good blocks of a partition into image, likewise. */
Result read(const Partition &partition, int image, const Progress &progress);

} // namespace mtdimage

#endif
