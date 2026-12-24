/*
 * picjpeg.h - what decoding a JPEG may take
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
 * A JPEG can come in several scans, each of them with a part of every pixel. The
 * library puts them together before it gives the first line. For that it takes up
 * to about six bytes for each pixel in the file, also when the picture is scaled
 * down while it is decoded.
 *
 * The header goes behind jpeglib.h.
 */

#ifndef __pictureviewer_picjpeg_h__
#define __pictureviewer_picjpeg_h__

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "picsize.h"

/* Cameras and programs write up to 14. */
static const int picJpegScans = 100;

static void picJpegMessage(j_common_ptr)
{
	printf("[JPEG] Gave up a picture whose scans take too much time or memory.\n");
}

static inline void picJpegGiveUp(j_common_ptr cinfo)
{
	cinfo->err->output_message = picJpegMessage;
	cinfo->err->error_exit(cinfo);
}

/* The library calls it for each line of blocks in each scan. */
static void picJpegProgress(j_common_ptr cinfo)
{
	if (((j_decompress_ptr) cinfo)->input_scan_number > picJpegScans)
		picJpegGiveUp(cinfo);
}

static inline uint64_t picJpegBlocks(unsigned blocks, int factor)
{
	return ((uint64_t) blocks + factor - 1) / factor * factor;
}

/* What the library keeps of a picture until it has all its scans: the blocks of
   each component, rounded up to its sampling factors. */
static inline uint64_t picJpegMemory(j_decompress_ptr cinfo)
{
	uint64_t values = 0;
	if (jpeg_has_multiple_scans(cinfo))
		for (int i = 0; i < cinfo->num_components; ++i)
		{
			const jpeg_component_info &c = cinfo->comp_info[i];
			values += picJpegBlocks(c.width_in_blocks, c.h_samp_factor) * picJpegBlocks(c.height_in_blocks, c.v_samp_factor) * DCTSIZE2;
		}
	return values * sizeof(JCOEF);
}

/* To be called between the header and the start of the decoding, for a picture
   whose pixels take that many bytes. Beyond the limits it ends in error_exit. */
static inline void picJpegLimit(j_decompress_ptr cinfo, struct jpeg_progress_mgr *progress, size_t pixels)
{
	memset(progress, 0, sizeof(*progress));
	progress->progress_monitor = picJpegProgress;
	cinfo->progress = progress;

	const uint64_t kept = picJpegMemory(cinfo);
	const size_t left = picFreeMemory();
	if (kept > 0 && (left <= pixels || left - pixels < kept))
		picJpegGiveUp((j_common_ptr) cinfo);
}

#endif
