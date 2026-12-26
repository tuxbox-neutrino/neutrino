/*
 * fb_pixel.cpp - runs of pixels in the framebuffer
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
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <driver/fb_pixel.h>

#include <algorithm>
#include <endian.h>
#include <string.h>

/* pixels that are worked on in normal memory at a time */
#define PIXEL_CHUNK 128

#ifdef BOXMODEL_CST_HD1
/*
 * The ARM1176 of the HD1 needs about 80 ns to store and 170 ns to load from
 * uncached memory, for one register as well as for eight, as long as the
 * access stays within 32 bytes. Beyond that border it takes twice as long.
 * So the uncached side is brought to a 32 byte border with one access and
 * then moved on in steps of eight registers. Compared with one pixel per
 * access that fills 7 times, reads 4 times and writes 3 times as fast.
 */

/* pixels up to the next 32 byte border, not more than n */
static inline int pixelsToBorder(const void *p, int n)
{
	return std::min((int)((-(uintptr_t)p >> 2) & 7), n);
}

/* 7, 6, .. 1 pixels, each with 16 bytes of code: the first instruction in
   front of it, add pc, picks the one that fits */
#define MOVE_PIXELS(next) \
	"	ldmia	%[s]!, {r3-r9}\n	stmia	%[d]!, {r3-r9}\n	b	" next "\n	nop\n" \
	"	ldmia	%[s]!, {r3-r8}\n	stmia	%[d]!, {r3-r8}\n	b	" next "\n	nop\n" \
	"	ldmia	%[s]!, {r3-r7}\n	stmia	%[d]!, {r3-r7}\n	b	" next "\n	nop\n" \
	"	ldmia	%[s]!, {r3-r6}\n	stmia	%[d]!, {r3-r6}\n	b	" next "\n	nop\n" \
	"	ldmia	%[s]!, {r3-r5}\n	stmia	%[d]!, {r3-r5}\n	b	" next "\n	nop\n" \
	"	ldmia	%[s]!, {r3-r4}\n	stmia	%[d]!, {r3-r4}\n	b	" next "\n	nop\n" \
	"	ldr	r3, [%[s]], #4\n	str	r3, [%[d]], #4\n	b	" next "\n	nop\n"

#define FILL_PIXELS(next) \
	"	stmia	%[d]!, {r3-r9}\n	b	" next "\n" \
	"	stmia	%[d]!, {r3-r8}\n	b	" next "\n" \
	"	stmia	%[d]!, {r3-r7}\n	b	" next "\n" \
	"	stmia	%[d]!, {r3-r6}\n	b	" next "\n" \
	"	stmia	%[d]!, {r3-r5}\n	b	" next "\n" \
	"	stmia	%[d]!, {r3-r4}\n	b	" next "\n" \
	"	str	r3, [%[d]], #4\n	b	" next "\n"

/* moves head pixels, then eight at a time, then what is left */
static void movePixels(uint32_t *d, const uint32_t *s, int n, int head)
{
	asm volatile(
		"	sub	%[n], %[n], %[h]\n"
		"	rsb	%[h], %[h], #7\n"
		"	add	pc, pc, %[h], lsl #4\n"
		"	nop\n"
		MOVE_PIXELS("1f")
		"1:	subs	%[n], %[n], #8\n"
		"	blt	3f\n"
		"2:	pld	[%[s], #96]\n"
		"	ldmia	%[s]!, {r3-r10}\n"
		"	subs	%[n], %[n], #8\n"
		"	stmia	%[d]!, {r3-r10}\n"
		"	bge	2b\n"
		"3:	and	%[h], %[n], #7\n"
		"	rsb	%[h], %[h], #7\n"
		"	add	pc, pc, %[h], lsl #4\n"
		"	nop\n"
		MOVE_PIXELS("4f")
		"4:\n"
		: [d] "+r" (d), [s] "+r" (s), [n] "+r" (n), [h] "+r" (head)
		:
		: "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
}

void fbPixelFill(uint32_t *dst, uint32_t col, int n)
{
	if (n < 1)
		return;

	int head = pixelsToBorder(dst, n);
	asm volatile(
		"	mov	r3, %[c]\n"
		"	mov	r4, %[c]\n"
		"	mov	r5, %[c]\n"
		"	mov	r6, %[c]\n"
		"	mov	r7, %[c]\n"
		"	mov	r8, %[c]\n"
		"	mov	r9, %[c]\n"
		"	sub	%[n], %[n], %[h]\n"
		"	rsb	%[h], %[h], #7\n"
		"	add	pc, pc, %[h], lsl #3\n"
		"	nop\n"
		FILL_PIXELS("1f")
		"1:	mov	r10, r3\n"
		"	subs	%[n], %[n], #8\n"
		"	blt	3f\n"
		"2:	stmia	%[d]!, {r3-r10}\n"
		"	subs	%[n], %[n], #8\n"
		"	bge	2b\n"
		"3:	and	%[h], %[n], #7\n"
		"	rsb	%[h], %[h], #7\n"
		"	add	pc, pc, %[h], lsl #3\n"
		"	nop\n"
		FILL_PIXELS("4f")
		"4:\n"
		: [d] "+r" (dst), [n] "+r" (n), [h] "+r" (head)
		: [c] "r" (col)
		: "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
}

void fbPixelRead(uint32_t *dst, const uint32_t *src, int n)
{
	if (n > 0)
		movePixels(dst, src, n, pixelsToBorder(src, n));
}

void fbPixelWrite(uint32_t *dst, const uint32_t *src, int n)
{
	if (n > 0)
		movePixels(dst, src, n, pixelsToBorder(dst, n));
}

/* 1 to 8 pixels with one access, two if a 32 byte border lies between them */
static inline void moveShort(uint32_t *dst, const uint32_t *src, int n)
{
	asm volatile(
		"	rsb	%[n], %[n], #8\n"
		"	add	pc, pc, %[n], lsl #4\n"
		"	nop\n"
		"	ldmia	%[s], {r3-r10}\n"
		"	stmia	%[d], {r3-r10}\n"
		"	b	1f\n"
		"	nop\n"
		MOVE_PIXELS("1f")
		"1:\n"
		: [d] "+r" (dst), [s] "+r" (src), [n] "+r" (n)
		:
		: "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
}

static inline uint32_t loadWord(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, sizeof(v));
	return v;
}

static inline void storeWord(uint8_t *p, uint32_t v)
{
	memcpy(p, &v, sizeof(v));
}

/* the larger one of each of the four grey values */
static inline uint32_t maxGrey(uint32_t a, uint32_t b)
{
	uint32_t r;

	asm("uqsub8	%0, %2, %1\n"
	    "	uadd8	%0, %0, %1"
	    : "=&r" (r) : "r" (a), "r" (b) : "cc");
	return r;
}

void fbPixelEmbolden(uint8_t *dst, const uint8_t *src, int w, int spread)
{
	uint8_t line[FB_PIXEL_BOLD_MAX];	/* src with zeros behind its end */
	int i;

	for (i = 0; i + 4 <= w; i += 4) {
		const uint32_t v = loadWord(src + i);
		storeWord(line + i, v);
		storeWord(dst + i, v);
	}
	if (i < w) {
		uint32_t v = 0;
		for (int j = w - 1; j >= i; j--)
			v = v << 8 | src[j];
		storeWord(line + i, v);
		storeWord(dst + i, v);
		i += 4;
	}
	for (; i < w + spread; i += 4)
		storeWord(dst + i, 0);

	for (int shift = 1; shift <= spread; shift++) {
		for (i = 0; i < w; i += 4)
			storeWord(dst + shift + i, maxGrey(loadWord(dst + shift + i), loadWord(line + i)));
	}
}

/* one more pixel of a run into reg. The run ends in front of a 0 and at the
   end of the line (index 0): both leave the zero flag set */
#define NEXT_PIXEL(reg, stop) \
	"	cmp	r2, #0\n" \
	"	ldrneb	r12, [r1, r2]\n" \
	"	addne	r2, r2, #1\n" \
	"	cmpne	r12, #0\n" \
	"	beq	" stop "\n" \
	"	ldr	" reg ", [r3, r12, lsl #2]\n"

#define STORE_RUN(label, regs) \
	label ":	stmia	lr, {" regs "}\n" \
	"	b	1b\n"

/* Text is most of what the menus draw. The runs of a glyph are gathered in
   registers and stored with one instruction.
   r0, r1: end of the line in the framebuffer and in the glyph, r2: index of the
   pixel, from -w up to 0, r3: colors, lr: start of the run, r4 to r11: the run
   stack: -w, stride, pitch, h */
__attribute__((naked)) void fbPixelGlyph(uint32_t * /*dst*/, int /*stride*/, const uint8_t * /*mask*/, int /*pitch*/,
					 int /*w*/, int /*h*/, const uint32_t * /*colors*/)
{
	asm(
		"	push	{r4-r11, lr}\n"
		"	ldr	r12, [sp, #36]\n"	/* w */
		"	ldr	r6, [sp, #40]\n"	/* h */
		"	mov	r5, r3\n"
		"	mov	r4, r1\n"
		"	ldr	r3, [sp, #44]\n"	/* colors */
		"	add	r0, r0, r12, lsl #2\n"
		"	add	r1, r2, r12\n"
		"	rsb	r2, r12, #0\n"
		"	push	{r2, r4, r5, r6}\n"
		"	cmp	r12, #1\n"
		"	cmpge	r6, #1\n"
		"	blt	4f\n"
		/* the gap in front of a run */
		"1:	cmp	r2, #0\n"
		"	beq	3f\n"
		"	ldrb	r12, [r1, r2]\n"
		"	add	lr, r0, r2, lsl #2\n"
		"	add	r2, r2, #1\n"
		"	cmp	r12, #0\n"
		"	beq	1b\n"
		"	ldr	r4, [r3, r12, lsl #2]\n"
		NEXT_PIXEL("r5", "21f")
		NEXT_PIXEL("r6", "22f")
		NEXT_PIXEL("r7", "23f")
		NEXT_PIXEL("r8", "24f")
		NEXT_PIXEL("r9", "25f")
		NEXT_PIXEL("r10", "26f")
		NEXT_PIXEL("r11", "27f")
		"	stmia	lr, {r4-r11}\n"
		"	b	1b\n"
		STORE_RUN("21", "r4")
		STORE_RUN("22", "r4-r5")
		STORE_RUN("23", "r4-r6")
		STORE_RUN("24", "r4-r7")
		STORE_RUN("25", "r4-r8")
		STORE_RUN("26", "r4-r9")
		STORE_RUN("27", "r4-r10")
		/* next line */
		"3:	ldmia	sp, {r2, r4, r5, r6}\n"
		"	add	r0, r0, r4\n"
		"	add	r1, r1, r5\n"
		"	subs	r6, r6, #1\n"
		"	str	r6, [sp, #12]\n"
		"	bne	1b\n"
		"4:	add	sp, sp, #16\n"
		"	pop	{r4-r11, pc}\n");
}

#define COPY_RUN(regs) \
	"	ldmia	r12, {" regs "}\n	stmia	lr, {" regs "}\n	b	8f\n	nop\n"

/* Text on a gradient or a picture: every pixel is mixed with its own ground. A
   line is worked through in parts between two 32 byte borders, 8 pixels at most:
   the ground is loaded with one instruction, mixed on the stack, and every run is
   stored with one instruction. The alpha value is the sum of that of the ground
   and the grey value, a ground of 0 counts as a grey, half transparent one.
   r0: pixel in the framebuffer, or the border in front of it, r1: glyph, r2: end
   of the line, r3 to r5: red and blue, green, rounding, r6: grey value, r7 to r9:
   mixing, r10: pixel on the stack, r11: bytes left in the part, r12: start of the
   run; stack: 0 the ground, 32 r3 to r5, 44 dst, 48 stride, 52 mask, 56 pitch, 96 w,
   100 h, 104 col */
__attribute__((naked)) void fbPixelGlyphBlend(uint32_t * /*dst*/, int /*stride*/, const uint8_t * /*mask*/, int /*pitch*/,
					      int /*w*/, int /*h*/, uint32_t /*col*/)
{
	asm(
		"	push	{r4-r11, lr}\n"
		"	sub	sp, sp, #60\n"
		"	ldr	r12, [sp, #104]\n"
		"	mov	r8, #0x80\n"
		"	uxtb16	r6, r12\n"
		"	uxtb	r7, r12, ror #8\n"
		"	orr	r8, r8, r8, lsl #16\n"
		"	add	lr, sp, #32\n"
		"	stmia	lr, {r6-r8}\n"
		"	str	r1, [sp, #48]\n"
		"	str	r3, [sp, #56]\n"
		"	msr	CPSR_s, #0x000a0000\n"	/* sel: alpha and green, red and blue */
		"	ldr	r3, [sp, #96]\n"
		"	ldr	r4, [sp, #100]\n"
		"	mov	r1, r2\n"
		"	cmp	r3, #1\n"
		"	cmpge	r4, #1\n"
		"	blt	12f\n"
		/* a line */
		"1:	str	r0, [sp, #44]\n"
		"	str	r1, [sp, #52]\n"
		"	add	r2, r0, r3, lsl #2\n"
		/* a part of it */
		"2:	orr	r11, r0, #31\n"
		"	and	r10, r0, #31\n"
		"	add	r11, r11, #1\n"
		"	add	r10, r10, sp\n"
		"	cmp	r11, r2\n"
		"	movhi	r11, r2\n"
		"	sub	r11, r11, r0\n"
		"3:	ldrb	r6, [r1], #1\n"
		"	cmp	r6, #0\n"
		"	bne	4f\n"
		"	add	r10, r10, #4\n"
		"	subs	r11, r11, #4\n"
		"	bne	3b\n"
		"	b	11f\n"
		"4:	bic	r0, r0, #31\n"
		"	ldmia	r0, {r3-r5, r7-r9, r12, lr}\n"
		"	stmia	sp, {r3-r5, r7-r9, r12, lr}\n"
		"	add	r3, sp, #32\n"
		"	ldmia	r3, {r3-r5}\n"
		/* a run */
		"5:	mov	r12, r10\n"
		"6:	ldr	r7, [r10]\n"
		"	subs	r11, r11, #4\n"
		"	mov	lr, r6\n"
		"	ldrneb	r6, [r1], #1\n"
		"	moveq	r6, #0\n"
		"	cmp	r7, #0\n"
		"	orreq	r7, r5, r5, lsl #8\n"
		"	uxtb16	r8, r7\n"
		"	uxtb16	r7, r7, ror #8\n"
		"	sub	r9, r3, r8\n"
		"	orr	r8, r5, r8, lsl #8\n"
		"	mla	r8, r9, lr, r8\n"
		"	sub	r9, r4, r7\n"
		"	orr	r7, r5, r7, lsl #8\n"
		"	smlabb	r7, r9, lr, r7\n"
		"	mov	r8, r8, lsr #8\n"
		"	adds	r7, r7, lr, lsl #24\n"
		"	orrcs	r7, r7, #0xff000000\n"
		"	cmp	r6, #0\n"
		"	sel	r7, r7, r8\n"
		"	str	r7, [r10], #4\n"
		"	bne	6b\n"
		"	sub	r3, r10, r12\n"
		"	sub	lr, r12, sp\n"
		"	rsb	r3, r3, #32\n"
		"	add	lr, lr, r0\n"
		"	add	pc, pc, r3, lsl #2\n"
		"	nop\n"
		COPY_RUN("r3-r10")
		COPY_RUN("r3-r9")
		COPY_RUN("r3-r8")
		COPY_RUN("r3-r7")
		COPY_RUN("r3-r6")
		COPY_RUN("r3-r5")
		COPY_RUN("r3-r4")
		"	ldr	r3, [r12]\n"
		"	str	r3, [lr]\n"
		"8:	cmp	r11, #0\n"
		"	beq	11f\n"
		"	add	r3, sp, #32\n"
		"	ldmia	r3, {r3-r5}\n"
		/* the gap behind it */
		"9:	add	r10, r10, #4\n"
		"	subs	r11, r11, #4\n"
		"	beq	11f\n"
		"	ldrb	r6, [r1], #1\n"
		"	cmp	r6, #0\n"
		"	beq	9b\n"
		"	b	5b\n"
		/* next part, next line */
		"11:	orr	r0, r0, #31\n"
		"	add	r0, r0, #1\n"
		"	cmp	r0, r2\n"
		"	blo	2b\n"
		"	add	r12, sp, #44\n"
		"	ldmia	r12, {r0, r1, r2, r3}\n"	/* dst, stride, mask, pitch */
		"	ldr	r4, [sp, #100]\n"
		"	add	r0, r0, r1\n"
		"	add	r1, r2, r3\n"
		"	ldr	r3, [sp, #96]\n"
		"	subs	r4, r4, #1\n"
		"	str	r4, [sp, #100]\n"
		"	bne	1b\n"
		"12:	add	sp, sp, #60\n"
		"	pop	{r4-r11, pc}\n");
}

void fbPixelCopy(uint32_t *dst, const uint32_t *src, int n)
{
	uint32_t buf[PIXEL_CHUNK];

	/* a target behind the source is copied from its end on, so that no pixel
	   is written before it has been read */
	const bool backwards = dst > src && dst < src + n;

	for (int done = 0; done < n; ) {
		const int len = std::min(n - done, PIXEL_CHUNK);
		const int pos = backwards ? n - done - len : done;

		fbPixelRead(buf, src + pos, len);
		fbPixelWrite(dst + pos, buf, len);
		done += len;
	}
}

#else
void fbPixelFill(uint32_t *dst, uint32_t col, int n)
{
	if (n > 0)
		std::fill_n(dst, n, col);
}

void fbPixelRead(uint32_t *dst, const uint32_t *src, int n)
{
	if (n > 0)
		memcpy(dst, src, n * sizeof(uint32_t));
}

void fbPixelWrite(uint32_t *dst, const uint32_t *src, int n)
{
	if (n > 0)
		memcpy(dst, src, n * sizeof(uint32_t));
}

void fbPixelCopy(uint32_t *dst, const uint32_t *src, int n)
{
	if (n > 0)
		memmove(dst, src, n * sizeof(uint32_t));
}

static inline void moveShort(uint32_t *dst, const uint32_t *src, int n)
{
	for (int i = 0; i < n; i++)
		dst[i] = src[i];
}

void fbPixelEmbolden(uint8_t *dst, const uint8_t *src, int w, int spread)
{
	for (int i = 0; i < w + spread; i++) {
		uint8_t grey = 0;
		for (int j = std::max(i - spread, 0); j <= i && j < w; j++)
			grey = std::max(grey, src[j]);
		dst[i] = grey;
	}
}

void fbPixelGlyph(uint32_t *dst, int stride, const uint8_t *mask, int pitch, int w, int h, const uint32_t *colors)
{
	for (; h > 0; h--) {
		for (int i = 0; i < w; i++) {
			if (mask[i])
				dst[i] = colors[mask[i]];
		}
		mask += pitch;
		dst = (uint32_t *)((uint8_t *)dst + stride);
	}
}
#endif

/* most runs in icons and text are short */
static inline void readRun(uint32_t *dst, const uint32_t *src, int n)
{
	if (n <= 8)
		moveShort(dst, src, n);
	else
		fbPixelRead(dst, src, n);
}

static inline void writeRun(uint32_t *dst, const uint32_t *src, int n)
{
	if (n <= 8)
		moveShort(dst, src, n);
	else
		fbPixelWrite(dst, src, n);
}

void fbPixelCopyKeyed(uint32_t *dst, const uint32_t *src, int n)
{
	uint32_t buf[PIXEL_CHUNK];

	for (; n > 0; n -= PIXEL_CHUNK, src += PIXEL_CHUNK, dst += PIXEL_CHUNK) {
		const int len = std::min(n, PIXEL_CHUNK);
		uint32_t *p = buf, *const end = buf + len;

		fbPixelRead(buf, src, len);
		while (p < end) {
			if (!*p) {
				p++;
				continue;
			}
			uint32_t *const start = p;
			while (end - p >= 4 && p[0] && p[1] && p[2] && p[3])
				p += 4;
			while (p < end && *p)
				p++;
			writeRun(dst + (start - buf), start, p - start);
		}
	}
}

/* d + (s - d) * a / 256 for the two channels in bits 23..16 and 7..0, rounded;
   the result is in bits 31..24 and 15..8. A negative difference in the lower
   channel borrows from the upper one, the sum with d gives it back. */
static inline uint32_t mixTwo(uint32_t s, uint32_t d, uint32_t a)
{
	return (s - d) * a + (d << 8) + 0x00800080;
}

/* As the blitter of the HD1 does it: the alpha value of the result is that of
   both layers, one on top of the other. */
static inline uint32_t mixPixel(uint32_t s, uint32_t d)
{
	const uint32_t a = s >> 24;
	const uint32_t rb = mixTwo(s & 0x00ff00ff, d & 0x00ff00ff, a);
	const uint32_t ag = mixTwo(((s >> 8) & 0xff) | 0x00ff0000, (d >> 8) & 0x00ff00ff, a);

	return ((rb >> 8) & 0x00ff00ff) | (ag & 0xff00ff00);
}

void fbPixelBlend(uint32_t *dst, const uint32_t *src, int n)
{
	uint32_t buf[PIXEL_CHUNK], ground[PIXEL_CHUNK];

	for (; n > 0; n -= PIXEL_CHUNK, src += PIXEL_CHUNK, dst += PIXEL_CHUNK) {
		const int len = std::min(n, PIXEL_CHUNK);
		uint32_t *p = buf, *const end = buf + len;

		fbPixelRead(buf, src, len);
		while (p < end) {
			if (!(*p >> 24)) {
				p++;
				continue;
			}
			uint32_t *const start = p;
			while (p < end) {
				/* the inside of a picture: nothing to calculate */
				while (end - p >= 4 && (p[0] & p[1] & p[2] & p[3]) >= 0xff000000)
					p += 4;
				while (p < end && *p >= 0xff000000)
					p++;
				if (p == end || !(*p >> 24))
					break;
				/* only what is half transparent needs the ground */
				uint32_t *const first = p;
				do
					p++;
				while (p < end && *p >> 24 && *p < 0xff000000);
				readRun(ground, dst + (first - buf), p - first);
				const uint32_t *g = ground;
				for (uint32_t *q = first; q < p; q++)
					*q = mixPixel(*q, *g++);
			}
			writeRun(dst + (start - buf), start, p - start);
		}
	}
}

void fbPixelGlyphColors(uint32_t *colors, uint32_t col, uint32_t ground)
{
	/* mixTwo() for the grey values 0, 1, 2 ..: the same is added every time */
	const uint32_t rb_ground = ground & 0x00ff00ff, g_ground = (ground >> 8) & 0xff;
	const uint32_t rb_step = (col & 0x00ff00ff) - rb_ground, g_step = ((col >> 8) & 0xff) - g_ground;
	uint32_t rb = (rb_ground << 8) + 0x00800080, g = (g_ground << 8) + 0x80;
	uint32_t a = ground >> 24;

	for (int i = 0; i < 256; i++) {
		if (!(i & 7))
			__builtin_prefetch(colors + i + 32);
		colors[i] = a << 24 | ((rb >> 8) & 0x00ff00ff) | (g & 0x0000ff00);
		rb += rb_step;
		g += g_step;
		if (a < 0xff)
			a++;
	}
}

#ifndef BOXMODEL_CST_HD1
void fbPixelGlyphBlend(uint32_t *dst, int stride, const uint8_t *mask, int pitch, int w, int h, uint32_t col)
{
	uint32_t buf[PIXEL_CHUNK];

	/* wider than any glyph of the font cache, but the caller need not know that */
	for (; w > PIXEL_CHUNK; w -= PIXEL_CHUNK, dst += PIXEL_CHUNK, mask += PIXEL_CHUNK)
		fbPixelGlyphBlend(dst, stride, mask, pitch, PIXEL_CHUNK, h, col);

	const uint32_t col_rb = col & 0x00ff00ff, col_g = (col >> 8) & 0xff;

	for (; h > 0; h--) {
		const uint8_t *m = mask, *end = mask + w;

		/* the ground is read once, from the first to the last pixel of the line */
		while (end > m && !end[-1])
			end--;
		while (m < end && !*m)
			m++;
		if (m < end)
			readRun(buf, dst + (m - mask), end - m);

		uint32_t *p = buf;
		while (m < end) {
			uint32_t *const start = p, *const d = dst + (m - mask);
			for (; m < end && *m; m++) {
				/* text on nothing gets a grey, half transparent ground */
				const uint32_t g = *p ? *p : 0x80808080, a = (g >> 24) + *m;
				const uint32_t rb = mixTwo(col_rb, g & 0x00ff00ff, *m);
				const uint32_t gr = mixTwo(col_g, (g >> 8) & 0xff, *m);

				*p++ = (a > 0xff ? 0xff000000 : a << 24) | ((rb >> 8) & 0x00ff00ff) | (gr & 0x0000ff00);
			}
			writeRun(d, start, p - start);
			for (; m < end && !*m; m++)
				p++;
		}
		mask += pitch;
		dst = (uint32_t *)((uint8_t *)dst + stride);
	}
}
#endif

static inline uint32_t loadBigEndian(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, sizeof(v));
	return be32toh(v);
}

static inline uint32_t addAlpha(uint32_t rgb, uint32_t alpha, uint32_t black)
{
	return rgb ? rgb | alpha : black;
}

void fbPixelFromRGB(uint32_t *dst, const uint8_t *src, int n, uint32_t alpha, uint32_t black)
{
	uint32_t buf[PIXEL_CHUNK];

	for (; n > 0; n -= PIXEL_CHUNK, dst += PIXEL_CHUNK) {
		const int len = std::min(n, PIXEL_CHUNK);
		int i = 0;

		/* twelve bytes are four pixels */
		for (; i + 4 <= len; i += 4, src += 12) {
			const uint32_t v0 = loadBigEndian(src), v1 = loadBigEndian(src + 4), v2 = loadBigEndian(src + 8);

			__builtin_prefetch(src + 64);
			buf[i]     = addAlpha(v0 >> 8, alpha, black);
			buf[i + 1] = addAlpha((v0 << 16 | v1 >> 16) & 0x00ffffff, alpha, black);
			buf[i + 2] = addAlpha((v1 << 8 | v2 >> 24) & 0x00ffffff, alpha, black);
			buf[i + 3] = addAlpha(v2 & 0x00ffffff, alpha, black);
		}
		for (; i < len; i++, src += 3)
			buf[i] = addAlpha(src[0] << 16 | src[1] << 8 | src[2], alpha, black);
		fbPixelWrite(dst, buf, len);
	}
}

void fbPixelFromRGBA(uint32_t *dst, const uint8_t *src, int n)
{
	uint32_t buf[PIXEL_CHUNK];

	for (; n > 0; n -= PIXEL_CHUNK, dst += PIXEL_CHUNK) {
		const int len = std::min(n, PIXEL_CHUNK);

		for (int i = 0; i < len; i++, src += 4) {
			const uint32_t v = loadBigEndian(src);

			if (!(i & 7))
				__builtin_prefetch(src + 64);
			buf[i] = v << 24 | v >> 8;
		}
		fbPixelWrite(dst, buf, len);
	}
}
