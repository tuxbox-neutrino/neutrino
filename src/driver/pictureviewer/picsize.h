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
#include <stdlib.h>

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

/* A pixel of a picture scaled down is the mean of the pixels it stands for. Their
   colors are summed up in 32 bits, which hold those of 2^24 pixels. Where it
   stands for more, only every so many of their lines count: 1 for all of them,
   2 for every other one and so on. */
static inline int picLineStep(int from_w, int from_h, int to_w, int to_h)
{
	return 1 + (int64_t) (from_w / to_w + 2) * (from_h / to_h + 2) / (1 << 24);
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
