/*
 * fb_pixel.h - runs of pixels in the framebuffer
 *
 * Copyright (C) 2026 Tuxbox-Project (framebuffer pixel runs)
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
 * The framebuffer and the memory of cs_malloc_uncached() are not cached:
 * every load and every store is an access of its own that the processor
 * waits for. So the number of accesses decides about the speed, not the
 * number of pixels. These functions move pixels in runs that are as long as
 * possible; what has to be calculated is calculated in normal memory.
 *
 * n is the number of pixels, nothing happens if it is less than 1. None of
 * the functions checks the borders of the screen.
 */

#ifndef __fb_pixel_h__
#define __fb_pixel_h__

#include <stdint.h>

/* one colour */
void fbPixelFill(uint32_t *dst, uint32_t col, int n);

/* uncached memory to normal memory */
void fbPixelRead(uint32_t *dst, const uint32_t *src, int n);

/* normal memory to uncached memory */
void fbPixelWrite(uint32_t *dst, const uint32_t *src, int n);

/* uncached memory to uncached memory; the two may overlap */
void fbPixelCopy(uint32_t *dst, const uint32_t *src, int n);

/* any memory to uncached memory, pixels with the value 0 are left out */
void fbPixelCopyKeyed(uint32_t *dst, const uint32_t *src, int n);

/* any memory to uncached memory, mixed by the alpha value of the source */
void fbPixelBlend(uint32_t *dst, const uint32_t *src, int n);

/* the 256 grey values of a glyph in the color col on ground, for fbPixelGlyph() */
void fbPixelGlyphColors(uint32_t *colors, uint32_t col, uint32_t ground);

/* a line of w grey values, every one of them spread to the right over some more
   pixels: dst gets w + spread values, a little more is written behind them */
#define FB_PIXEL_BOLD_MAX	(256 + 64 + 4)	/* bytes for the widest glyph */
void fbPixelEmbolden(uint8_t *dst, const uint8_t *src, int w, int spread);

/* a glyph of w x h pixels, mask holds its grey values: 0 is left out, the others
   are looked up in colors. pitch and stride are the bytes of a line in mask and
   in the framebuffer */
void fbPixelGlyph(uint32_t *dst, int stride, const uint8_t *mask, int pitch, int w, int h, const uint32_t *colors);

/* the same, but col is mixed with what the framebuffer holds */
void fbPixelGlyphBlend(uint32_t *dst, int stride, const uint8_t *mask, int pitch, int w, int h, uint32_t col);

/* three bytes red, green, blue per pixel to uncached memory. Pixels get the
   alpha value of alpha (bits 31..24), black ones get the value of black */
void fbPixelFromRGB(uint32_t *dst, const uint8_t *src, int n, uint32_t alpha, uint32_t black);

/* four bytes red, green, blue, alpha per pixel to uncached memory */
void fbPixelFromRGBA(uint32_t *dst, const uint8_t *src, int n);

#endif
