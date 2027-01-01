/*
	Framebuffer acceleration hardware abstraction functions.
	The hardware dependent acceleration functions for coolstream GXA chips
	are represented in this class.

	(C) 2017-2018 Stefan Seyfried
	Derived from old neutrino-hd framebuffer code

	License: GPL

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include "fb_accel_cs_hdx_inc.h"

#include <algorithm>
#include <sched.h>

#include <driver/abstime.h>
#include <driver/fb_pixel.h>

/* The processor draws, unless neutrino is built with -DUSE_NEVIS_GXA. The GXA,
   the blitter of the HD1, writes in bursts into the memory the display reads the
   menus from: with a 1080p50 stream and a HD PiP the display gets its lines too
   late then, and the menu flickers. Only init() asks for the switch, everything
   else looks at gxa_base, which also stays empty if /dev/mem can not be opened. */

/*******************************************************************************/
#define GXA_BASE		0xE0600000
#define GXA_SIZE		0x00040000

#define GXA_POINT(x, y)         ((((y) & 0x0FFF) << 16) | ((x) & 0x0FFF))
#define GXA_POINT_MAX		0x0FFF
#define GXA_SRC_BMP_SEL(x)      ((x) << 8)
#define GXA_DST_BMP_SEL(x)      ((x) << 5)
#define GXA_PARAM_COUNT(x)      ((x) << 2)

#define GXA_CMD_REG		0x001C
#define GXA_FG_COLOR_REG	0x0020
#define GXA_BG_COLOR_REG        0x0024
#define GXA_CFG_REG             0x0030
#define GXA_BLT_CONTROL_REG     0x0034
#define GXA_LINE_CONTROL_REG    0x0038
#define GXA_BLEND_CFG_REG       0x003C
#define GXA_BMP_TYPE_REG(x)     (0x0040 + (x) * 8)
#define GXA_BMP_ADDR_REG(x)     (0x0044 + (x) * 8)
#define GXA_DEPTH_REG		0x00F4
#define GXA_CFG2_REG            0x00FC
#define GXA_KEY_HIGH_REG        0x0138
#define GXA_KEY_LOW_REG         0x013C

/* The bitmaps 0, 1, 2 and 7 are those of the graphics driver in the kernel,
   which works for the library (screenshots, for example). */
#define GXA_BMP_SCREEN		3
#define GXA_BMP_PICTURE		4
#define GXA_BMP_COLOR		6	/* no memory behind it, only the background color */

#define GXA_BMP_32BPP		(3 << 16)
#define GXA_BMP_FILL		(1 << 27)

#define GXA_CMD_BLT             0x00010800
#define GXA_CMD_NOT_ALPHA       0x00011000
#define GXA_CMD_NOT_TEXT        0x00018000
#define GXA_CMD_KEY             0x00002000	/* leaves out the pixels with the value of the key registers */

/* The address says what to do, the values that are written there are the parameters */
#define GXA_CMD_QMARK		(0x00001000 | GXA_PARAM_COUNT(1))
#define GXA_CMD_COLOR_BOX	(GXA_CMD_BLT | GXA_CMD_NOT_TEXT | GXA_CMD_NOT_ALPHA | GXA_PARAM_COUNT(2) | \
				 GXA_SRC_BMP_SEL(GXA_BMP_COLOR) | GXA_DST_BMP_SEL(GXA_BMP_SCREEN))
#define GXA_CMD_PICTURE		(GXA_CMD_BLT | GXA_CMD_NOT_TEXT | GXA_PARAM_COUNT(3) | \
				 GXA_SRC_BMP_SEL(GXA_BMP_PICTURE) | GXA_DST_BMP_SEL(GXA_BMP_SCREEN))
#define GXA_CMD_LINE		(GXA_CMD_NOT_TEXT | GXA_CMD_NOT_ALPHA | GXA_PARAM_COUNT(2) | \
				 GXA_SRC_BMP_SEL(GXA_BMP_SCREEN) | GXA_DST_BMP_SEL(GXA_BMP_SCREEN))

/* The queue takes 64 commands, this bit is set as long as 32 or more are in it */
#define GXA_DEPTH_HALF_FULL	0x40000000
#define GXA_QUEUE_HALF		32

/* All that fits into the queue is done in less than 100 ms */
#define GXA_TIMEOUT_MS		200
/* How often a register is read before other threads get the processor: about
   7 us, which is what most of the waiting takes */
#define GXA_POLLS		32

#define LOGTAG "[fb_accel_cs_hd1] "

static inline unsigned int readReg(volatile uint8_t *base, unsigned int offset)
{
	return *(volatile unsigned int *)(base + offset);
}

static inline void writeReg(volatile uint8_t *base, unsigned int offset, unsigned int value)
{
	*(volatile unsigned int *)(base + offset) = value;
}

/* waits until the bits of a register have the value, but not for a GXA that hangs */
static bool waitForReg(volatile uint8_t *base, unsigned int offset, unsigned int bits, unsigned int value, const char *func)
{
	int64_t start = 0;

	for (int count = 0; (readReg(base, offset) & bits) != value; count++) {
		if (count < GXA_POLLS)
			continue;

		const int64_t now = time_monotonic_ms();
		if (start == 0)
			start = now;
		else if (now - start > GXA_TIMEOUT_MS) {
			fprintf(stderr, LOGTAG "no answer from the GXA [%s]\n", func ? func : "");
			return false;
		}
		/* usleep is too coarse, because of CONFIG_HZ=100 in kernel
		   so use sched_yield to at least give other threads a chance to run */
		sched_yield();
	}
	return true;
}

/* Room for some commands in the queue, up to 32 at a time. Everything that goes
   to the GXA asks here first. This function and those that use it are called with
   the mutex held. */
bool CFbAccelCSHD1::waitForSpace(int commands)
{
	/* what the processor has written to the framebuffer or to a picture
	   may still be in its write buffer: the GXA must not be ahead of that */
	asm volatile("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");

	if (queue_space < commands) {
		if (!waitForReg(gxa_base, GXA_DEPTH_REG, GXA_DEPTH_HALF_FULL, 0, __func__))
			return false;
		/* nobody else fills the queue, so the level need not be read again
		   until these are used up */
		queue_space = GXA_QUEUE_HALF;
	}
	queue_space -= commands;
	return true;
}

/* this adds a tagged marker into the GXA queue. Once this comes out
   of the other end of the queue, all commands before it are finished */
void CFbAccelCSHD1::putMarker()
{
	if (!waitForSpace(1))
		return;
	last_mark = (last_mark + 1) & 0x0000001F; /* bit 0x20 crashes the kernel, if set */
	writeReg(gxa_base, GXA_CMD_QMARK, last_mark);
}

/* wait until the last marker comes out of the GXA command queue */
void CFbAccelCSHD1::waitForMarker(const char *func)
{
	waitForReg(gxa_base, GXA_CMD_REG, 0xFF000000, last_mark << 24, func);
}

void CFbAccelCSHD1::add_gxa_sync_marker(void)
{
	if (gxa_base == NULL)
		return;

	std::lock_guard<std::recursive_mutex> lock(mutex);
	putMarker();
}

void CFbAccelCSHD1::waitForIdle(const char *func)
{
	if (gxa_base == NULL)
		return;

	std::lock_guard<std::recursive_mutex> lock(mutex);
	waitForMarker(func);
}

CFbAccelCSHD1::CFbAccelCSHD1()
{
	fb_name = "Coolstream HD1 framebuffer";
	backbuffer = NULL;
	devmem_fd = -1;
	gxa_base = NULL;
	queue_space = 0;
	last_mark = 0;
}

void CFbAccelCSHD1::init(const char * const)
{
fprintf(stderr, ">FBACCEL::INIT\n");
	CFrameBuffer::init();
	if (lfb == NULL) {
		printf(LOGTAG "CFrameBuffer::init() failed.\n");
		return; /* too bad... */
	}
	available = fix.smem_len;
	printf(LOGTAG "%dk video mem\n", available / 1024);
	fbPixelFill(lfb, 0, available / sizeof(fb_pixel_t));
	lbb = lfb;	/* the memory area to draw to... */

#if USE_NEVIS_GXA
	/* Open /dev/mem for HW-register access */
	devmem_fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
	if (devmem_fd < 0) {
		perror("CFbAccel open /dev/mem");
	} else {
		/* mmap the GXA's base address */
		void *regs = mmap(0, GXA_SIZE, PROT_READ|PROT_WRITE, MAP_SHARED, devmem_fd, GXA_BASE);
		if (regs == MAP_FAILED)
			perror("CFbAccel mmap /dev/mem");
		else
			gxa_base = (volatile uint8_t *)regs;
	}
#endif
	printf(LOGTAG "drawing with the %s\n", gxa_base ? "GXA" : "CPU");
	setupGXA();
};

CFbAccelCSHD1::~CFbAccelCSHD1()
{
	if (gxa_base != NULL)
		munmap((void *)gxa_base, GXA_SIZE);
	if (devmem_fd != -1)
		close(devmem_fd);
}

/* a box in the background color. The GXA knows nothing about the borders of the
   screen: what goes beyond them lands on the other side or in foreign memory. */
void CFbAccelCSHD1::fillArea(int x, int y, int dx, int dy)
{
	if (!clipToScreen(x, y, dx, dy) || !waitForSpace(2))
		return;

	writeReg(gxa_base, GXA_CMD_COLOR_BOX, GXA_POINT(x, y));		/* destination pos */
	writeReg(gxa_base, GXA_CMD_COLOR_BOX, GXA_POINT(dx, dy));	/* destination size */
}

/* a box with round corners, if there is a type. The marker behind it is what
   waitForIdle() waits for, the GXA draws while the processor goes on. */
void CFbAccelCSHD1::fillBox(int x, int y, int dx, int dy, const fb_pixel_t col, int radius, int type)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);

	if (!waitForSpace(1))
		return;
	writeReg(gxa_base, GXA_BG_COLOR_REG, col);

	if (type && radius > 0) {
		radius = limitRadius(dx, dy, radius);

		int line = 0;
		while (line < dy) {
			int ofl, ofr, height = 1;

			/* the lines between the round corners are one box */
			if (calcCorners(NULL, &ofl, &ofr, dy, line, radius, type))
				height = ((type & CORNER_BOTTOM) ? dy - radius : dy) - line;
			fillArea(x + ofl, y + line, dx - ofl - ofr, height);
			line += height;
		}
	} else
		fillArea(x, y, dx, dy);

	putMarker();
}

void CFbAccelCSHD1::paintLine(int xa, int ya, int xb, int yb, const fb_pixel_t col)
{
	/* lines that leave the screen are drawn by the processor, see fillArea() */
	const bool inside = std::min(xa, xb) >= 0 && std::max(xa, xb) < (int)xRes &&
			    std::min(ya, yb) >= 0 && std::max(ya, yb) < (int)yRes;

	if (gxa_base == NULL || !inside) {
		CFrameBuffer::paintLine(xa, ya, xb, yb, col);
		return;
	}
	if (!getActive())
		return;

	std::lock_guard<std::recursive_mutex> lock(mutex);
	if (!waitForSpace(3))
		return;
	writeReg(gxa_base, GXA_FG_COLOR_REG, col);
	writeReg(gxa_base, GXA_CMD_LINE, GXA_POINT(xb, yb));	/* end point */
	writeReg(gxa_base, GXA_CMD_LINE, GXA_POINT(xa, ya));	/* start point */
	putMarker();
}

void CFbAccelCSHD1::paintHLineRel(int x, int dx, int y, const fb_pixel_t col)
{
	if (gxa_base == NULL)
		CFrameBuffer::paintHLineRel(x, dx, y, col);
	else if (getActive())
		fillBox(x, y, dx, 1, col);
}

void CFbAccelCSHD1::paintVLineRel(int x, int y, int dy, const fb_pixel_t col)
{
	if (gxa_base == NULL)
		CFrameBuffer::paintVLineRel(x, y, dy, col);
	else if (getActive())
		fillBox(x, y, 1, dy, col);
}

void CFbAccelCSHD1::paintBoxRel(const int x, const int y, const int dx, const int dy, const fb_pixel_t col, int radius, int type)
{
	/* draw a filled rectangle (with additional round corners) */

	if (gxa_base == NULL) {
		CFrameBuffer::paintBoxRel(x, y, dx, dy, col, radius, type);
		return;
	}
	if (!getActive())
		return;

	if (dx < 1 || dy < 1) {
		dprintf(DEBUG_DEBUG, "[CFbAccelCSHD1] [%s - %d]: radius %d, start x %d y %d end x %d y %d\n", __func__, __LINE__, radius, x, y, x+dx, y+dy);
		return;
	}

	checkFbArea(x, y, dx, dy, true);
	fillBox(x, y, dx, dy, col, radius, type);
	checkFbArea(x, y, dx, dy, false);
}

void CFbAccelCSHD1::fbCopyArea(uint32_t width, uint32_t height, uint32_t dst_x, uint32_t dst_y, uint32_t src_x, uint32_t src_y)
{
	if ((width == 0) || (height == 0))
		return;

	uint32_t  w_, h_;
	w_ = (width > xRes) ? xRes : width;
	h_ = (height > yRes) ? yRes : height;

	int mode = CS_FBCOPY_FB2FB;
	uint32_t src_y_ = src_y;
	if (src_y >= yRes) {
		mode = CS_FBCOPY_BB2FB;
		src_y_ -= yRes;
	}
	fbCopy(NULL, w_, h_, dst_x, dst_y, src_x, src_y_, mode);
//	printf("\033[31m>>>>\033[0m%s hw blit w: %d, h: %d, dst_x: %d, dst_y: %d, src_x: %d, src_y: %d\n", __func_ext__, w_, h_, dst_x, dst_y, src_x, src_y);
}

/* Lets the GXA copy a picture to the screen, false: it can not do that. It waits
   for the end of the copy, as the callers free the picture or draw the next one
   into it right after this. */
bool CFbAccelCSHD1::copyPicture(const fb_pixel_t *picture, int width, int height, int x, int y, int xp, int yp, unsigned int mode)
{
	if (gxa_base == NULL || width > GXA_POINT_MAX || height > GXA_POINT_MAX)
		return false;

	/* The GXA needs the physical address. That is known for the framebuffer
	   itself, where the back buffer is, and for cs_malloc_uncached(). */
	unsigned int addr;
	if (picture >= lfb && picture + width * height <= lfb + available / sizeof(fb_pixel_t))
		addr = fix.smem_start + (picture - lfb) * sizeof(fb_pixel_t);
	else
		addr = (unsigned int)cs_phys_addr((void *)picture);
	if (addr == 0)
		return false;

	int dx, dy;
	if (!clipPicture(width, height, x, y, xp, yp, dx, dy))
		return true;

	std::lock_guard<std::recursive_mutex> lock(mutex);
	if (!waitForSpace(5))
		return true;
	writeReg(gxa_base, GXA_BMP_TYPE_REG(GXA_BMP_PICTURE), GXA_BMP_32BPP | width);
	writeReg(gxa_base, GXA_BMP_ADDR_REG(GXA_BMP_PICTURE), addr);
	writeReg(gxa_base, GXA_CMD_PICTURE | mode, GXA_POINT(x, y));	/* destination pos */
	writeReg(gxa_base, GXA_CMD_PICTURE | mode, GXA_POINT(dx, dy));	/* source size */
	writeReg(gxa_base, GXA_CMD_PICTURE | mode, GXA_POINT(xp, yp));	/* source pos */
	putMarker();
	waitForMarker(__func__);
	return true;
}

void CFbAccelCSHD1::blit2FB(void *fbbuff, uint32_t width, uint32_t height, uint32_t xoff, uint32_t yoff, uint32_t xp, uint32_t yp, bool transp)
{
	if (!getActive())
		return;

	if (!copyPicture((const fb_pixel_t *)fbbuff, width, height, xoff, yoff, xp, yp, transp ? GXA_CMD_NOT_ALPHA : 0))
		CFrameBuffer::blit2FB(fbbuff, width, height, xoff, yoff, xp, yp, transp);
}

void CFbAccelCSHD1::blitBox2FB(const fb_pixel_t* boxBuf, const uint32_t& width, const uint32_t& height, const uint32_t& xoff, const uint32_t& yoff)
{
	if (!getActive())
		return;

	if(width <1 || height <1 || !boxBuf )
		return;

	/* what is 0 in the buffer lies outside of the round corners */
	if (!copyPicture(boxBuf, width, height, xoff, yoff, 0, 0, GXA_CMD_NOT_ALPHA | GXA_CMD_KEY))
		CFrameBuffer::blitBox2FB(boxBuf, width, height, xoff, yoff);
}

void CFbAccelCSHD1::setupGXA()
{
	if (gxa_base == NULL)
		return;

	std::lock_guard<std::recursive_mutex> lock(mutex);

	// We (re)store the GXA regs here in case DFB override them and was not
	// able to restore them. The graphics driver in the kernel does not
	// restore them either.
	queue_space = 0;
	if (!waitForSpace(10))
		return;
	writeReg(gxa_base, GXA_BMP_TYPE_REG(GXA_BMP_SCREEN), GXA_BMP_32BPP | (unsigned int)screeninfo.xres);
	writeReg(gxa_base, GXA_BMP_ADDR_REG(GXA_BMP_SCREEN), (unsigned int) fix.smem_start);
	writeReg(gxa_base, GXA_BMP_TYPE_REG(GXA_BMP_COLOR), GXA_BMP_32BPP | GXA_BMP_FILL);
	writeReg(gxa_base, GXA_BLEND_CFG_REG, 0x00089064);
	//	TODO check mono-flip, bit 8
	writeReg(gxa_base, GXA_CFG_REG, 0x100 | (1 << 12) | (1 << 29));
	writeReg(gxa_base, GXA_CFG2_REG, 0x1FF);
	writeReg(gxa_base, GXA_BLT_CONTROL_REG, 0);
	writeReg(gxa_base, GXA_LINE_CONTROL_REG, 0x00000404);	/* X is major axis, skip last pixel */
	writeReg(gxa_base, GXA_KEY_HIGH_REG, 0);
	writeReg(gxa_base, GXA_KEY_LOW_REG, 0);
	putMarker();
}

void CFbAccelCSHD1::setOsdResolutions()
{
	/* FIXME: Infos available in driver? */
	osd_resolution_t res;
	osd_resolutions.clear();
	res.xRes = 1280;
	res.yRes = 720;
	res.bpp  = 32;
	res.mode = OSDMODE_720;
	osd_resolutions.push_back(res);
}

int CFbAccelCSHD1::setMode(unsigned int, unsigned int, unsigned int)
{
	if (!available&&!active)
		return -1;

	if (osd_resolutions.empty())
		setOsdResolutions();

	fb_fix_screeninfo _fix;

	if (ioctl(fd, FBIOGET_FSCREENINFO, &_fix) < 0) {
		perror("FBIOGET_FSCREENINFO");
		return -1;
	}
	stride = _fix.line_length;
	swidth = stride / sizeof(fb_pixel_t);
	if (ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK) < 0)
		printf("screen unblanking failed\n");
	xRes = screeninfo.xres;
	yRes = screeninfo.yres;
	bpp  = screeninfo.bits_per_pixel;
	printf(LOGTAG "%dx%dx%d line length %d. using %s graphics accelerator.\n", xRes, yRes, bpp, stride, _fix.id);

	if (videoDecoder != NULL)
		videoDecoder->updateOsdScreenInfo();

	int needmem = stride * yRes * 2;
	if (available >= needmem)
	{
		backbuffer = lfb + swidth * yRes;
		return 0;
	}
	fprintf(stderr, LOGTAG "not enough FB memory (have %d, need %d)\n", available, needmem);
	backbuffer = lfb; /* will not work well, but avoid crashes */
	return 0; /* dont fail because of this */
}

fb_pixel_t * CFbAccelCSHD1::getBackBufferPointer() const
{
	return backbuffer;
}

void CFbAccelCSHD1::setBlendMode(uint8_t mode)
{
	if (ioctl(fd, FBIO_SETBLENDMODE, mode))
		printf("FBIO_SETBLENDMODE failed.\n");
}

void CFbAccelCSHD1::setBlendLevel(int level)
{
	unsigned char value = 0xFF;
	if (level >= 0 && level <= 100)
		value = convertSetupAlpha2Alpha(level);

	if (ioctl(fd, FBIO_SETOPACITY, value))
		printf("FBIO_SETOPACITY failed.\n");
}
