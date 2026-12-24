/*
 * picsize.h - the size of a picture, checked before it is decoded
 *
 * Copyright (C) 2026 Tuxbox-Project
 *
 * License: GPL-2.0-or-later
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
 * A loader reads the file twice: once for the size, for which the caller makes
 * the buffer, and once to decode it into that buffer. What it finds the second
 * time has to fit the buffer, or it makes one of its own.
 */

#ifndef __pictureviewer_picsize_h__
#define __pictureviewer_picsize_h__

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sysinfo.h>

/* The longest side: a JPEG or GIF file cannot hold a longer one, and two of them
   multiplied fit 32 bits. */
static const int picMaxSide = 65535;

/* Whether a picture of w x h pixels is decoded or scaled to: a pixel takes up to
   four bytes, and the bytes are counted as int. */
static inline bool picSizeOk(int w, int h)
{
	return w >= 1 && w <= picMaxSide && h >= 1 && h <= picMaxSide && (int64_t) w * h <= INT_MAX / 4;
}

/* Where step i of to lies on a side of from pixels. */
static inline int picScaled(int i, int from, int to)
{
	return (unsigned) i * from / to;
}

/* A pixel of a picture scaled down is the mean of the pixels it stands for. What
   is summed up of each is at most largest, and the sum has 32 bits. Where they do
   not hold that of all the pixels, only every so many of their lines count: 1 for
   all of them, 2 for every other one and so on. They always hold one line, as
   largest goes up to a color times its alpha. */
static_assert(UINT_MAX / (255 * 255) >= picMaxSide + 2u, "a line of the longest picture has to fit the sum");
static inline int picLineStep(int from_w, int from_h, int to_w, int to_h, unsigned largest)
{
	const unsigned lines = from_h / to_h + 2;
	const unsigned most = UINT_MAX / largest / (from_w / to_w + 2);
	return (lines + most - 1) / most;
}

/* How many bytes the system can give without taking them from a program. */
static inline size_t picFreeMemory()
{
	struct sysinfo info;
	if (sysinfo(&info) != 0)
		return (size_t) -1;

	// the files in a tmpfs count as cached, but their memory cannot be taken
	size_t cached = 0, shared = 0;
	FILE *f = fopen("/proc/meminfo", "r");
	if (f)
	{
		char line[128];
		while (fgets(line, sizeof(line), f))
			if (sscanf(line, "Cached: %zu kB", &cached) != 1 && sscanf(line, "Shmem: %zu kB", &shared) == 1)
				break;
		fclose(f);
	}
	cached = cached > shared ? cached - shared : 0;
	// more than a size_t holds is as good as its largest value
	const uint64_t bytes = ((uint64_t) info.freeram + info.freeswap + info.bufferram) * info.mem_unit + (uint64_t) cached * 1024;
	return bytes < (size_t) -1 ? (size_t) bytes : (size_t) -1;
}

/* A new *buffer for w x h pixels of that many bytes each. False, with the old
   one left as it is, for a size that is not decoded or without the memory. */
static inline bool picNewBuffer(unsigned char **buffer, int w, int h, int bytes)
{
	unsigned char *fresh = picSizeOk(w, h) ? (unsigned char *) malloc((size_t) w * h * bytes) : NULL;
	if (fresh == NULL)
		return false;
	free(*buffer);
	*buffer = fresh;
	return true;
}

#endif
