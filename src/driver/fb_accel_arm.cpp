/*
	Framebuffer acceleration hardware abstraction functions.
	The hardware dependent acceleration functions for bcm graphic chips
	are represented in this class.

	(C) 2017 TangoCash
	Derived from old neutrino-hd framebuffer code / e2 sources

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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <driver/fb_generic.h>
#include <driver/fb_pixel.h>
#include <driver/fb_accel.h>
#include <driver/fb_accel_arm.h>

#include <stdio.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <memory.h>

#include <stdlib.h>
#include <algorithm>

#if ENABLE_ARM_ACC
#include <driver/abstime.h>
#endif

#include <system/helpers.h>
#include <system/proc_tools.h>
#include <system/set_threadname.h>
#include <gui/color.h>

#define LOGTAG "[fb_accel_arm] "

#if ENABLE_ARM_ACC
#define FBIO_SET_MANUAL_BLIT _IOW('F', 0x21, __u8)
#define FBIO_BLIT   0x22
#endif
#define FBIO_ACCEL  0x23

static unsigned int displaylist[1024];
static int ptr;
static bool supportblendingflags = true;

#define P(x, y) do { displaylist[ptr++] = x; displaylist[ptr++] = y; } while (0)
#define C(x) P(x, 0)

static int fb_fd = -1;
static int exec_list(void);

#if ENABLE_ARM_ACC
static bool accumulateoperations = false;

bool bcm_accel_has_alphablending()
{
	return supportblendingflags;
}

int bcm_accel_accumulate()
{
#ifdef SUPPORT_ACCUMULATED_ACCELERATION_OPERATIONS
	accumulateoperations = true;
	return 0;
#else
	return -1;
#endif
}

int bcm_accel_sync()
{
	int retval = 0;
	if (accumulateoperations)
	{
		if (ptr)
		{
			dprintf(DEBUG_NORMAL,"bcm_accel_sync: ptr %d\n", ptr);
			retval = exec_list();
		}
		accumulateoperations = false;
	}
	return retval;
}

void bcm_accel_blit(
		int src_addr, int src_width, int src_height, int src_stride, int src_format,
		int dst_addr, int dst_width, int dst_height, int dst_stride,
		int src_x, int src_y, int width, int height,
		int dst_x, int dst_y, int dwidth, int dheight,
		int pal_addr, int flags)
{
	if (accumulateoperations)
	{
		if (((sizeof(displaylist) / sizeof(displaylist[0]) - ptr) / 2) < 40)
		{
			dprintf(DEBUG_NORMAL,"bcm_accel_blit: not enough space to accumulate\n");
			bcm_accel_sync();
			bcm_accel_accumulate();
		}
	}

	C(0x43); // reset source
	C(0x53); // reset dest
	C(0x5b);  // reset pattern
	C(0x67); // reset blend
	C(0x75); // reset output

	P(0x0, src_addr); // set source addr
	P(0x1, src_stride);  // set source pitch
	P(0x2, src_width); // source width
	P(0x3, src_height); // height
	switch (src_format)
	{
	case 0:
		P(0x4, 0x7e48888); // format: ARGB 8888
		break;
	case 1:
		P(0x4, 0x12e40008); // indexed 8bit
		P(0x78, 256);
		P(0x79, pal_addr);
		P(0x7a, 0x7e48888);
		break;
	}

	C(0x5); // set source surface (based on last parameters)

	P(0x2e, src_x); // define  rect
	P(0x2f, src_y);
	P(0x30, width);
	P(0x31, height);

	C(0x32); // set this rect as source rect

	P(0x0, dst_addr); // prepare output surface
	P(0x1, dst_stride);
	P(0x2, dst_width);
	P(0x3, dst_height);
	P(0x4, 0x7e48888);

	C(0x69); // set output surface

	P(0x2e, dst_x); // prepare output rect
	P(0x2f, dst_y);
	P(0x30, dwidth);
	P(0x31, dheight);

	C(0x6e); // set this rect as output rect

	if (supportblendingflags && flags) P(0x80, flags); /* blend flags... We'd really like some blending support in the drivers, to avoid punching holes in the osd */

	C(0x77);  // do it

	if (!accumulateoperations) exec_list();
}

void bcm_accel_fill(
		int dst_addr, int dst_width, int dst_height, int dst_stride,
		int x, int y, int width, int height,
		unsigned long color)
{
	if (accumulateoperations)
	{
		if (((sizeof(displaylist) / sizeof(displaylist[0]) - ptr) / 2) < 40)
		{
			dprintf(DEBUG_NORMAL,"bcm_accel_fill: not enough space to accumulate\n");
			bcm_accel_sync();
			bcm_accel_accumulate();
		}
	}

	C(0x43); // reset source
	C(0x53); // reset dest
	C(0x5b); // reset pattern
	C(0x67); // reset blend
	C(0x75); // reset output

	// clear dest surface
	P(0x0, 0);
	P(0x1, 0);
	P(0x2, 0);
	P(0x3, 0);
	P(0x4, 0);
	C(0x45);

	// clear src surface
	P(0x0, 0);
	P(0x1, 0);
	P(0x2, 0);
	P(0x3, 0);
	P(0x4, 0);
	C(0x5);

	P(0x2d, color);

	P(0x2e, x); // prepare output rect
	P(0x2f, y);
	P(0x30, width);
	P(0x31, height);
	C(0x6e); // set this rect as output rect

	P(0x0, dst_addr); // prepare output surface
	P(0x1, dst_stride);
	P(0x2, dst_width);
	P(0x3, dst_height);
	P(0x4, 0x7e48888);
	C(0x69); // set output surface

	P(0x6f, 0);
	P(0x70, 0);
	P(0x71, 2);
	P(0x72, 2);
	C(0x73); // select color keying

	C(0x77);  // do it

	if (!accumulateoperations) exec_list();
}
#endif

static int exec_list(void)
{
	int ret;
	struct
	{
		void *ptr;
		int len;
	} l;

	if (fb_fd < 0) return -1;

	l.ptr = displaylist;
	l.len = ptr;
	ret = ioctl(fb_fd, FBIO_ACCEL, &l);
	ptr = 0;
	return ret;
}

CFbAccelARM::CFbAccelARM()
{
#if ENABLE_ARM_ACC
	blit_thread = false;
	blit_pending = false;
	paint_begin = 0;
	painted = false;
#endif
	fb_name  = "armbox framebuffer";
	fb_fd = open(FB_DEVICE, O_RDWR);
	if (fb_fd < 0)
	{
		printf(LOGTAG "[bcm] %s %m", FB_DEVICE);
	}
	if (exec_list())
	{
		printf(LOGTAG "[bcm] interface not available - %m");
		close(fb_fd);
		fb_fd = -1;
	}
	/* now test for blending flags support */
	P(0x80, 0);
	if (exec_list())
	{
		supportblendingflags = false;
	}
#ifdef FORCE_NO_BLENDING_ACCELERATION
	/* hardware doesn't allow us to detect whether the opcode is working */
	supportblendingflags = false;
#endif
#if ENABLE_ARM_ACC
	setManualBlit(true);
	OpenThreads::Thread::start();
#endif
}

CFbAccelARM::~CFbAccelARM()
{
#if ENABLE_ARM_ACC
	if (blit_thread)
	{
		blit_mutex.lock();
		blit_thread = false;
		blit_cond.signal();
		blit_mutex.unlock();
		OpenThreads::Thread::join();
	}
	setManualBlit(false);
#endif
	if (fb_fd >= 0)
	{
		close(fb_fd);
		fb_fd = -1;
	}
}

void CFbAccelARM::setOsdResolutions()
{
	osd_resolution_t res;
	osd_resolutions.clear();
	res.xRes = 1280;
	res.yRes = 720;
	res.bpp  = 32;
	res.mode = OSDMODE_720;
	osd_resolutions.push_back(res);
	if (fullHdAvailable()) {
		res.xRes = 1920;
		res.yRes = 1080;
		res.bpp  = 32;
		res.mode = OSDMODE_1080;
		osd_resolutions.push_back(res);
	}
}

/* original interface: 1 == pixel alpha, 2 == global alpha premultiplied */
void CFbAccelARM::setBlendMode(uint8_t mode)
{
	/* mode = 1 => reset to no extra transparency */
	if (mode == 1)
		setBlendLevel(0);
}

/* level = 100 -> transparent, level = 0 -> nontransparent */
void CFbAccelARM::setBlendLevel(int level)
{
	int value = 255 - (level * 255 / 100);
	proc_put("/proc/stb/video/alpha", value);
}

int CFbAccelARM::setMode(unsigned int nxRes, unsigned int nyRes, unsigned int nbpp)
{
	if (!available&&!active)
		return -1;

	if (osd_resolutions.empty())
		setOsdResolutions();

	unsigned int nxRes_ = nxRes;
	unsigned int nyRes_ = nyRes;
	unsigned int nbpp_  = nbpp;
	if (!fullHdAvailable()) {
		nxRes_ = 1280;
		nyRes_ = 720;
		nbpp_  = 32;
	}
	screeninfo.xres=nxRes_;
	screeninfo.yres=nyRes_;
	screeninfo.xres_virtual=nxRes_;
	screeninfo.yres_virtual=nyRes_*2;
	screeninfo.height=0;
	screeninfo.width=0;
	screeninfo.xoffset=screeninfo.yoffset=0;
	screeninfo.bits_per_pixel=nbpp_;

	if (ioctl(fd, FBIOPUT_VSCREENINFO, &screeninfo)<0)
		perror(LOGTAG "FBIOPUT_VSCREENINFO");

	printf(LOGTAG "SetMode: %dbits, red %d:%d green %d:%d blue %d:%d transp %d:%d\n",
	screeninfo.bits_per_pixel, screeninfo.red.length, screeninfo.red.offset, screeninfo.green.length, screeninfo.green.offset, screeninfo.blue.length, screeninfo.blue.offset, screeninfo.transp.length, screeninfo.transp.offset);
	if ((screeninfo.xres != nxRes_) ||
	    (screeninfo.yres != nyRes_) ||
	    (screeninfo.bits_per_pixel != nbpp_)) {
		printf(LOGTAG "SetMode failed: wanted: %dx%dx%d, got %dx%dx%d\n",
			   nxRes_, nyRes_, nbpp_,
			   screeninfo.xres, screeninfo.yres, screeninfo.bits_per_pixel);
		return -1;
	}

	fb_fix_screeninfo _fix;

	if (ioctl(fd, FBIOGET_FSCREENINFO, &_fix) < 0) {
		perror(LOGTAG "FBIOGET_FSCREENINFO");
		return -1;
	}
	stride = _fix.line_length;
	swidth = stride / sizeof(fb_pixel_t);
	if (ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK) < 0)
		printf(LOGTAG "screen unblanking failed\n");
	xRes = screeninfo.xres;
	yRes = screeninfo.yres;
	bpp  = screeninfo.bits_per_pixel;
	printf(LOGTAG "%dx%dx%d line length %d. using %s graphics accelerator.\n", xRes, yRes, bpp, stride, _fix.id);

	int needmem = stride * yRes * 2;
	if (available >= needmem)
	{
		backbuffer = lfb + swidth * yRes;
#if BOXMODEL_HISILICON
		/* With every FBIO_BLIT the driver of these boxes copies the picture to
		 * there, over what teletext and subtitles are just drawing. They get
		 * memory of their own, enough for the largest resolution. */
		static fb_pixel_t *own_memory = (fb_pixel_t *)malloc(available / 2);
		if (own_memory != NULL)
			backbuffer = own_memory;
#endif
		return 0;
	}
	fprintf(stderr, LOGTAG "not enough FB memory (have %d, need %d)\n", available, needmem);
	backbuffer = lfb; /* will not work well, but avoid crashes */
	return 0; /* dont fail because of this */
}

fb_pixel_t * CFbAccelARM::getBackBufferPointer() const
{
	return backbuffer;
}

int CFbAccelARM::scale2Res(int size)
{
	/*
	   The historic resolution 1280x720 is default for some values/sizes.
	   So let's scale these values to other resolutions.
	*/

#ifdef ENABLE_CHANGE_OSD_RESOLUTION
	if (screeninfo.xres == 1920)
		size += size/2;
#endif

	return size;
}

bool CFbAccelARM::fullHdAvailable()
{
#ifdef ENABLE_CHANGE_OSD_RESOLUTION
	return true;
#endif
	return false;
}

#if ENABLE_ARM_ACC
/* Left to itself the driver also copies the framebuffer to the display when it
 * likes, in the middle of drawing as well. It keeps this setting after the end
 * of the program. */
void CFbAccelARM::setManualBlit(bool on)
{
	__u8 manual = on;
	if (fb_fd >= 0 && ioctl(fb_fd, FBIO_SET_MANUAL_BLIT, &manual) < 0)
		printf(LOGTAG "FBIO_SET_MANUAL_BLIT failed: %m\n");
}

#define BLIT_INTERVAL_MIN 10
#define BLIT_INTERVAL_MAX 50
/* The display shows a copy of the framebuffer. What the GUI thread draws is
 * copied when it is complete, see paintDone(). Other threads and plugins do not
 * tell when they have drawn, for them there is a copy every BLIT_INTERVAL_MAX.
 * That one waits while the GUI thread draws, so that nobody sees half a picture,
 * but only for one more interval: many messages in a row must not hold it up. */
void CFbAccelARM::run()
{
	printf(LOGTAG "run start\n");
	int64_t last_blit = time_monotonic_ms();
	blit_mutex.lock();
	blit_thread = true;
	set_threadname("armfb::autoblit");
	while (blit_thread) {
		int64_t next_blit = last_blit + BLIT_INTERVAL_MIN;
		if (!blit_pending)
			next_blit = std::min(std::max(last_blit, paint_begin) + BLIT_INTERVAL_MAX, last_blit + 2 * BLIT_INTERVAL_MAX);
		const int64_t wait = next_blit - time_monotonic_ms();
		if (wait > 0)
		{
			blit_cond.wait(&blit_mutex, wait);
			continue;
		}
		blit_pending = false;
		last_blit = time_monotonic_ms();
		blit_mutex.unlock();
		_blit();
		blit_mutex.lock();
	}
	blit_mutex.unlock();
	printf(LOGTAG "run end\n");
}

void CFbAccelARM::mark(int, int, int, int)
{
	painted = true;
}

void CFbAccelARM::paintBegin()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(blit_mutex);
	paint_begin = time_monotonic_ms();
}

void CFbAccelARM::paintDone()
{
	if (!painted.exchange(false))
		return;
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(blit_mutex);
	blit_pending = true;
	blit_cond.signal();
}

void CFbAccelARM::_blit()
{
	if (ioctl(fd, FBIO_BLIT) < 0)
		printf("FBIO_BLIT failed\n");
}

void CFbAccelARM::paintRect(const int x, const int y, const int dx, const int dy, const fb_pixel_t col)
{
	if(dx <1 || dy <1 )
		return;

	// Use hardware fill only for very large areas to
	// avoid conflicts with subsequently drawn icons.
	// Here we only accelerate full-screen clears.
	if (fix.smem_start != 0 && x <= 0 && y <= 0 && dx >= (int)xRes && dy >= (int)yRes)
	{
		// Align hardware fill to the same buffer as the CPU code:
		fb_pixel_t *dest_base = getFrameBufferPointer();
		if (dest_base >= lfb && dest_base < (lfb + (available / (int)sizeof(fb_pixel_t))))
		{
			ptrdiff_t offset_pixels = dest_base - lfb;
			int dst_addr = fix.smem_start + (int)(offset_pixels * (ptrdiff_t)sizeof(fb_pixel_t));
			bcm_accel_fill(dst_addr, screeninfo.xres, screeninfo.yres, stride, x, y, dx, dy, col);
			// Full screen is already filled by hardware; just mark the area and return.
			mark(x, y, x+dx, y+dy);
			return;
		}
	}

	int xs = x, ys = y, w = dx, h = dy;
	if (!clipToScreen(xs, ys, w, h))
		return;

	fb_pixel_t *fbp = getFrameBufferPointer() + (swidth * ys) + xs;
	for (int line = 0; line < h; line++)
	{
		fbPixelFill(fbp, col, w);
		fbp += swidth;
	}
	mark(x, y, x+dx, y+dy);
}
#endif
