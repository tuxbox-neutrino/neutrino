/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
		      2003 thegoodguy

	Copyright (C) 2009-2012,2017-2018 Stefan Seyfried <seife@tuxboxcvs.slipkontur.de>
	mute icon & info clock handling
	Copyright (C) 2013 M. Liebmann (micha-bbg)

	Copyright (C) 2026 Tuxbox-Project (fixes)

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public
	License along with this program; if not, write to the
	Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
	Boston, MA  02110-1301, USA.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <driver/fb_generic.h>
#include <driver/fb_accel.h>
#include <driver/fb_pixel.h>

#include <algorithm>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <memory.h>
#include <math.h>
#include <endian.h>

#include <linux/kd.h>

#include <gui/audiomute.h>
#include <gui/color.h>
#include <gui/color_custom.h>
#include <gui/osd_helpers.h>
#include <gui/pictureviewer.h>
#include <system/debug.h>
#include <system/helpers.h>
#include <global.h>
#include <video_hal.h>
#include <cs_api.h>

#include <driver/display.h>
#include <driver/abstime.h>

extern cVideo * videoDecoder;
extern CPictureViewer * g_PicViewer;

#define ICON_CACHE_SIZE 1024*1024*2 // 2mb
#define BACKGROUNDIMAGEWIDTH 720
#define LOGTAG "[fb_generic] "

void CFrameBuffer::waitForIdle(const char *func)
{
#if HAVE_ARM_HARDWARE
/*
 * On ARM systems (e.g. hd51) we try to wait for
 * vertical sync before critical framebuffer operations
 * to reduce tearing / artifacts while scrolling.
 *
 * This is only used when
 *  - HAVE_ARM_HARDWARE is defined and
 *  - FBIO_WAITFORVSYNC is provided by the kernel and
 *  - NEUTRINO_NO_FB_VSYNC is NOT set.
 */
	static int vsync_state = -1; // -1: unknown, 0: disabled/unavailable, 1: active
	static int64_t last_wait_ms = 0; // last successful (or attempted) VSYNC wait

	if (vsync_state == 0)
		return;

	if (vsync_state == -1) {
		const char *no_vsync = getenv("NEUTRINO_NO_FB_VSYNC");
		if (no_vsync && no_vsync[0]) {
			vsync_state = 0;
			return;
		}

#ifdef FBIO_WAITFORVSYNC
		vsync_state = 1;
#else
		vsync_state = 0;
		return;
#endif
	}

#ifdef FBIO_WAITFORVSYNC
	if (fd >= 0) {
		int64_t now = time_monotonic_ms();
		/* at most roughly once per frame block for VSYNC */
		if (last_wait_ms && (now - last_wait_ms) < 10)
			return;

		unsigned int arg = 0;
		if (ioctl(fd, FBIO_WAITFORVSYNC, &arg) < 0) {
			static bool warned = false;
			if (!warned) {
				fprintf(stderr, LOGTAG "FBIO_WAITFORVSYNC failed [%s]\n", func ? func : "");
				warned = true;
			}
			vsync_state = 0;
		} else
			last_wait_ms = now;
	}
#endif
#else
	(void)func;
#endif
}

/*******************************************************************************/

static uint8_t * virtual_fb = NULL;
inline unsigned int make16color(uint16_t r, uint16_t g, uint16_t b, uint16_t t,
				  uint32_t  /*rl*/ = 0, uint32_t  /*ro*/ = 0,
				  uint32_t  /*gl*/ = 0, uint32_t  /*go*/ = 0,
				  uint32_t  /*bl*/ = 0, uint32_t  /*bo*/ = 0,
				  uint32_t  /*tl*/ = 0, uint32_t  /*to*/ = 0)
{
	return ((t << 24) & 0xFF000000) | ((r << 8) & 0xFF0000) | ((g << 0) & 0xFF00) | (b >> 8 & 0xFF);
}

CFrameBuffer::CFrameBuffer()
: active ( true )
{
	fb_name = "generic framebuffer";
	iconBasePath = "";
	available  = 0;
	lfb = lbb  = NULL;
	xRes = yRes = stride = swidth = bpp = 0;
	cache_size = 0;
	icon_cache_clears = 0;
	cmap.start = 0;
	cmap.len = 256;
	cmap.red = red;
	cmap.green = green;
	cmap.blue  = blue;
	cmap.transp = trans;
	backgroundColor = 0;
	useBackgroundPaint = false;
	background = NULL;
	backupBackground = NULL;
	backgroundFilename = "";
	locked = false;
	fd  = -1;
	// 	tty = 0;
	/*
	TM_BLACK: Transparency when black content ('pseudo' transparency)
	TM_NONE:  No 'pseudo' transparency
	TM_INI:   Transparency depends on g_settings.infobar_alpha ???
	*/
	m_transparent_default = CFrameBuffer::TM_BLACK;
	m_transparent = m_transparent_default;
	q_circle = NULL;
	initQCircle();
//FIXME: test
	memset(red, 0, 256*sizeof(__u16));
	memset(green, 0, 256*sizeof(__u16));
	memset(blue, 0, 256*sizeof(__u16));
	memset(trans, 0, 256*sizeof(__u16));
	fbAreaActiv = false;
	fb_no_check = false;
	do_paint_mute_icon = true;
}

CFrameBuffer* CFrameBuffer::getInstance()
{
	static CFrameBuffer* frameBuffer = NULL;

	if (!frameBuffer) {
		const char *no_accel = getenv("NEUTRINO_NO_FB_ACCEL");
		bool disable_all_accel = (no_accel && no_accel[0]);

#if HAVE_CST_HARDWARE
		if (!disable_all_accel) {
#ifdef BOXMODEL_CST_HD1
			frameBuffer = new CFbAccelCSHD1();
#endif
#ifdef BOXMODEL_CST_HD2
		if (!frameBuffer)
			frameBuffer = new CFbAccelCSHD2();
#endif
		}
#endif

#if HAVE_GENERIC_HARDWARE
		if (!disable_all_accel && !frameBuffer)
			frameBuffer = new CFbAccelGLFB();
#endif

#if HAVE_ARM_HARDWARE
		if (!disable_all_accel && !frameBuffer) {
			const char *no_arm = getenv("NEUTRINO_NO_ARM_ACCEL");
			if (!no_arm || !no_arm[0]) {
				frameBuffer = new CFbAccelARM();
			} else {
				printf("[neutrino] ARM framebuffer acceleration disabled by NEUTRINO_NO_ARM_ACCEL\n");
			}
		}
#endif

#if HAVE_MIPS_HARDWARE
		if (!disable_all_accel && !frameBuffer)
			frameBuffer = new CFbAccelMIPS();
#endif
		if (!frameBuffer)
			frameBuffer = new CFrameBuffer();
		printf("[neutrino] %s Instance created\n", frameBuffer->fb_name);
	}
	return frameBuffer;
}

void CFrameBuffer::init(const char * const fbDevice)
{
	int tr = 0xFF;

	fd = open(fbDevice, O_RDWR|O_CLOEXEC);

	if (fd<0) {
		perror(fbDevice);
		goto nolfb;
	}

	if (ioctl(fd, FBIOGET_VSCREENINFO, &screeninfo)<0) {
		perror("FBIOGET_VSCREENINFO");
		goto nolfb;
	}

	if (ioctl(fd, FBIOGET_FSCREENINFO, &fix)<0) {
		perror("FBIOGET_FSCREENINFO");
		goto nolfb;
	}

	available=fix.smem_len;
	printf(LOGTAG "[%s] framebuffer %dk video mem\n", fix.id, available/1024);
	lbb = lfb = (fb_pixel_t*)mmap(0, available, PROT_WRITE|PROT_READ, MAP_SHARED, fd, 0);
	if (lfb == MAP_FAILED) {
		perror("mmap");
		goto nolfb;
	}

	/* Google Material Colors */
	paletteSetColor(0x01,			0x010101, tr); // what's this?
	paletteSetColor(COL_WHITE0,		0xFFFFFF, tr);
	paletteSetColor(COL_BLACK0,		0x000000, tr);
	paletteSetColor(COL_DARK_RED0,		0xb71c1c, tr); // red		900
	paletteSetColor(COL_RED0,		0xf44336, tr); // red		500
	paletteSetColor(COL_LIGHT_RED0,		0xe57373, tr); // red		300
	paletteSetColor(COL_DARK_GREEN0,	0x1b5e20, tr); // green		900
	paletteSetColor(COL_GREEN0,		0x4caf50, tr); // green		500
	paletteSetColor(COL_LIGHT_GREEN0,	0x81c784, tr); // green		300
	paletteSetColor(COL_DARK_YELLOW0,	0xf9a825, tr); // yellow	800
	paletteSetColor(COL_YELLOW0,		0xffeb3b, tr); // yellow	500
	paletteSetColor(COL_LIGHT_YELLOW0,	0xfff176, tr); // yellow	300
	paletteSetColor(COL_DARK_BLUE0,		0x1a237e, tr); // indigo	900
	paletteSetColor(COL_BLUE0,		0x3f51b5, tr); // indigo	500
	paletteSetColor(COL_LIGHT_BLUE0,	0x7986cb, tr); // indigo	300
	paletteSetColor(COL_DARK_GRAY0,		0x424242, tr); // grey		800
	paletteSetColor(COL_GRAY0,		0x9e9e9e, tr); // grey		500
	paletteSetColor(COL_LIGHT_GRAY0,	0xe0e0e0, tr); // grey		300

	paletteSetColor(COL_BACKGROUND,		0x000000, 0x0);

	paletteSet();

	useBackground(false);
	m_transparent = m_transparent_default;

	return;

nolfb:
	printf("framebuffer not available.\n");
	lbb = lfb = NULL;
}

CFrameBuffer::~CFrameBuffer()
{
	clearIconCache();

	if (background) {
		delete[] background;
		background = NULL;
	}

	if (backupBackground) {
		delete[] backupBackground;
		backupBackground = NULL;
	}

	if (q_circle) {
		delete[] q_circle;
		q_circle = NULL;
	}

	if (lfb && (lfb != (fb_pixel_t *)-1)) {
		munmap(lfb, available);
		lfb = (fb_pixel_t *)-1;
	}

	if (virtual_fb) {
		delete[] virtual_fb;
		virtual_fb = NULL;
	}

	//v_fbarea.clear();
	if (fd >= 0) {
		close(fd);
		fd = -1;
	}
}

int CFrameBuffer::getFileHandle() const
{
	return fd;
}

unsigned int CFrameBuffer::getStride() const
{
	return stride;
}

unsigned int CFrameBuffer::getScreenWidth(const bool& real) const
{
	if(real)
		return xRes;
	else
		return g_settings.screen_EndX - g_settings.screen_StartX;
}

unsigned int CFrameBuffer::getScreenHeight(const bool& real) const
{
	if(real)
		return yRes;
	else
		return g_settings.screen_EndY - g_settings.screen_StartY;
}

unsigned int CFrameBuffer::getWindowWidth(bool force_small)
{
	int percent = force_small ? WINDOW_SIZE_SMALL : g_settings.window_width;
	// always reduce a possible detailsline
	return (g_settings.screen_EndX - g_settings.screen_StartX - 2*DETAILSLINE_WIDTH) * percent / 100;
}

unsigned int CFrameBuffer::getWindowHeight(bool force_small)
{
	int percent = force_small ? WINDOW_SIZE_SMALL : g_settings.window_height;
	return (g_settings.screen_EndY - g_settings.screen_StartY) * percent / 100;
}

unsigned int CFrameBuffer::getScreenX()
{
	return g_settings.screen_StartX;
}

unsigned int CFrameBuffer::getScreenY()
{
	return g_settings.screen_StartY;
}

fb_pixel_t * CFrameBuffer::getFrameBufferPointer() const
{
	if (active || (virtual_fb == NULL))
		return lbb;
	else
		return (fb_pixel_t *) virtual_fb;
}

/* dummy if not implemented in CFbAccel */
fb_pixel_t * CFrameBuffer::getBackBufferPointer() const
{
	return getFrameBufferPointer();
}

bool CFrameBuffer::getActive() const
{
	return (active || (virtual_fb != NULL));
}

void CFrameBuffer::setActive(bool enable)
{
	active = enable;
}

CFrameBuffer::HardwareDraw::HardwareDraw()
	: fb(CFrameBuffer::getInstance()), was_active(false)
{
	fb->mutex.lock();
	was_active = fb->active;
	fb->active = false;
	fb->waitForBlitter();
}

CFrameBuffer::HardwareDraw::~HardwareDraw()
{
	fb->active = was_active;
	fb->mutex.unlock();
}

t_fb_var_screeninfo *CFrameBuffer::getScreenInfo()
{
	return &screeninfo;
}

int CFrameBuffer::setMode(unsigned int /*nxRes*/, unsigned int /*nyRes*/, unsigned int /*nbpp*/)
{
	if (!available&&!active)
		return -1;

	xRes = screeninfo.xres;
	yRes = screeninfo.yres;
	bpp  = screeninfo.bits_per_pixel;
	fb_fix_screeninfo _fix;

	if (ioctl(fd, FBIOGET_FSCREENINFO, &_fix)<0) {
		perror("FBIOGET_FSCREENINFO");
		return -1;
	}

	stride = _fix.line_length;
	swidth = stride / sizeof(fb_pixel_t);
	printf("FB: %dx%dx%d line length %d. %s accelerator.\n", xRes, yRes, bpp, stride,
		"Not using graphics"
	);

	//memset(getFrameBufferPointer(), 0, stride * yRes);
	paintBackground();
	if (ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK) < 0) {
		printf("screen unblanking failed\n");
	}

	return 0;
}

void CFrameBuffer::setOsdResolutions()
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

size_t CFrameBuffer::getIndexOsdResolution(uint32_t mode)
{
	if (osd_resolutions.size() == 1)
		return 0;

	for (size_t i = 0; i < osd_resolutions.size(); i++) {
		if (osd_resolutions[i].mode == mode)
			return i;
	}
	return 0;
}

#if 0
//never used
void CFrameBuffer::setTransparency( int /*tr*/ )
{
}
#endif
void CFrameBuffer::setBlendMode(uint8_t /*mode*/)
{
}

void CFrameBuffer::setBlendLevel(int /*level*/)
{
}

#if 0
//never used
void CFrameBuffer::setAlphaFade(int in, int num, int tr)
{
	for (int i=0; i<num; i++) {
		cmap.transp[in+i]=tr;
	}
}
#endif
void CFrameBuffer::paletteFade(int i, __u32 rgb1, __u32 rgb2, int level)
{
	__u16 *r = cmap.red+i;
	__u16 *g = cmap.green+i;
	__u16 *b = cmap.blue+i;

	*r= ((rgb2&0xFF0000)>>16)*level;
	*g= ((rgb2&0x00FF00)>>8 )*level;
	*b= ((rgb2&0x0000FF)    )*level;
	*r+=((rgb1&0xFF0000)>>16)*(255-level);
	*g+=((rgb1&0x00FF00)>>8 )*(255-level);
	*b+=((rgb1&0x0000FF)    )*(255-level);
}

void CFrameBuffer::paletteGenFade(int in, __u32 rgb1, __u32 rgb2, int num, int tr)
{
	for (int i=0; i<num; i++) {
		paletteFade(in+i, rgb1, rgb2, i*(255/(num-1)));
		cmap.transp[in+i]=tr;
		tr--; //FIXME
	}
}

void CFrameBuffer::paletteSetColor(int i, __u32 rgb, int tr)
{
	cmap.red[i]	=(rgb&0xFF0000)>>8;
	cmap.green[i]	=(rgb&0x00FF00)   ;
	cmap.blue[i]	=(rgb&0x0000FF)<<8;
	cmap.transp[i]	= tr;
}

void CFrameBuffer::paletteSet(struct fb_cmap *map)
{
	if(map == NULL)
		map = &cmap;

	/* The color table below is worked out in standby as well: what is painted
	 * after waking takes its colors from there. Only the device is left alone
	 * while the screen is off. */
	if(active && bpp == 8) {
		//printf("Set palette for %dbit\n", bpp);
		ioctl(fd, FBIOPUTCMAP, map);
	}

	uint32_t  rl, ro, gl, go, bl, bo, tl, to;

	rl = screeninfo.red.length;
	ro = screeninfo.red.offset;
	gl = screeninfo.green.length;
	go = screeninfo.green.offset;
	bl = screeninfo.blue.length;
	bo = screeninfo.blue.offset;
	tl = screeninfo.transp.length;
	to = screeninfo.transp.offset;
	for (int i = 0; i < 256; i++) {
		realcolor[i] = make16color(cmap.red[i], cmap.green[i], cmap.blue[i], cmap.transp[i],
					   rl, ro, gl, go, bl, bo, tl, to);
	}
	OnAfterSetPallette();
}

/* Builds a box in a buffer with lines of w_align pixels, offs_align of them in
   front of the box. The colors come from gradientData if there is one, from col
   otherwise; what the box does not cover gets the value 0. The buffer is not
   cached: every line is written once, from left to right. */
void CFrameBuffer::paintBoxLines2Buf(fb_pixel_t *buf, int dx, int dy, int w_align, int offs_align, int radius, int type, const fb_pixel_t col, const gradientData_t *gradientData)
{
	const bool round = type && radius > 0;
	if (round)
		radius = limitRadius(dx, dy, radius);

	for (int line = 0; line < dy; line++) {
		int ofl = 0, ofr = 0;
		if (round)
			calcCorners(NULL, &ofl, &ofr, dy, line, radius, type);

		const int start = offs_align + ofl;
		const int len   = std::max(dx - ofl - ofr, 0);

		fbPixelFill(buf, 0, start);
		if (gradientData == NULL)
			fbPixelFill(buf + start, col, len);
		else if (gradientData->direction == gradientVertical)
			fbPixelFill(buf + start, gradientData->gradientBuf[line], len);
		else
			fbPixelWrite(buf + start, gradientData->gradientBuf, len);
		fbPixelFill(buf + start + len, 0, w_align - start - len);
		buf += w_align;
	}
}

fb_pixel_t* CFrameBuffer::paintBoxRel2Buf(const int dx, const int dy, const int w_align, const int offs_align, const fb_pixel_t col, fb_pixel_t* buf/* = NULL*/, int radius/* = 0*/, int type/* = CORNER_ALL*/)
{
	if (!getActive())
		return buf;
	if (dx < 1 || dy < 1) {
		dprintf(DEBUG_INFO, "[CFrameBuffer] [%s - %d]: radius %d, dx %d dy %d\n", __func__, __LINE__, radius, dx, dy);
		return buf;
	}

	if (buf == NULL) {
		buf = (fb_pixel_t*) cs_malloc_uncached(w_align*dy*sizeof(fb_pixel_t));
		if (buf == NULL) {
			dprintf(DEBUG_NORMAL, "[%s #%d] Error cs_malloc_uncached\n", __func__, __LINE__);
			return NULL;
		}
	}
	paintBoxLines2Buf(buf, dx, dy, w_align, offs_align, radius, type, col, NULL);
	return buf;
}

fb_pixel_t* CFrameBuffer::paintBoxRel(const int x, const int y, const int dx, const int dy,
				      const fb_pixel_t /*col*/, gradientData_t *gradientData,
				      int radius, int type)
{
	if (!getActive())
		return NULL;

	if (dx < 1 || dy < 1 || gradientData->gradientBuf == NULL) {
		dprintf(DEBUG_INFO, "[CFrameBuffer] [%s - %d]: radius %d, dx %d dy %d, gradient %p\n", __func__, __LINE__, radius, dx, dy, gradientData->gradientBuf);
		return NULL;
	}

	checkFbArea(x, y, dx, dy, true);

	int _dx = dx;
	int w_align;
	int offs_align;

#ifdef BOXMODEL_CST_HD2
	if (_dx%4 != 0) {
		w_align = getWidth4FB_HW_ACC(x, _dx, true);
		if (w_align < _dx)
			_dx = w_align;
		offs_align = w_align - _dx;
		if ((x - offs_align) < 0)
			offs_align = 0;
	}
	else {
		w_align    = _dx;
		offs_align = 0;
	}
#else
	w_align    = _dx;
	offs_align = 0;
#endif

	fb_pixel_t* boxBuf    = (fb_pixel_t*) cs_malloc_uncached(w_align*dy*sizeof(fb_pixel_t));
	if (boxBuf == NULL) {
		dprintf(DEBUG_NORMAL, "[%s #%d] Error cs_malloc_uncached\n", __func__, __LINE__);
		checkFbArea(x, y, dx, dy, false);
		return NULL;
	}
	paintBoxLines2Buf(boxBuf, _dx, dy, w_align, offs_align, radius, type, 0, gradientData);
	gradientData->boxBuf  = boxBuf;
	gradientData->x       = x - offs_align;
	gradientData->dx      = w_align;

	if ((gradientData->mode & pbrg_noPaint) == pbrg_noPaint) {
		checkFbArea(x, y, dx, dy, false);
		return boxBuf;
	}

	blitBox2FB(boxBuf, w_align, dy, x-offs_align, y);

	if ((gradientData->mode & pbrg_noFree) == pbrg_noFree) {
		checkFbArea(x, y, dx, dy, false);
		return boxBuf;
	}

	cs_free_uncached(boxBuf);
	gradientData->boxBuf = NULL;

	checkFbArea(x, y, dx, dy, false);
	return NULL;
}

void CFrameBuffer::paintBoxRel(const int x, const int y, const int dx, const int dy, const fb_pixel_t col, int radius, int type)
{
	/* draw a filled rectangle (with additional round corners) */

	if (!getActive())
		return;

	if (dx < 1 || dy < 1) {
		dprintf(DEBUG_DEBUG, "[CFrameBuffer] [%s - %d]: radius %d, start x %d y %d end x %d y %d\n", __func__, __LINE__, radius, x, y, x+dx, y+dy);
		return;
	}

	checkFbArea(x, y, dx, dy, true);
	waitForBlitter();

	const bool round = type && radius > 0;
	if (round)
		radius = limitRadius(dx, dy, radius);

	for (int line = 0; line < dy; line++) {
		int ofl = 0, ofr = 0;
		if (round)
			calcCorners(NULL, &ofl, &ofr, dy, line, radius, type);
		paintHLineRelInternal(x + ofl, dx - ofl - ofr, y + line, col);
	}
	checkFbArea(x, y, dx, dy, false);
}

/* cuts a rectangle to what is on the screen, false: nothing of it is */
bool CFrameBuffer::clipToScreen(int &x, int &y, int &dx, int &dy) const
{
	if (dx < 1 || dy < 1)
		return false;
	if (x < 0) {
		dx += x;
		x = 0;
	}
	if (y < 0) {
		dy += y;
		y = 0;
	}
	dx = std::min(dx, (int)xRes - x);
	dy = std::min(dy, (int)yRes - y);
	return dx > 0 && dy > 0;
}

bool CFrameBuffer::clipPicture(int width, int height, int &x, int &y, int &xp, int &yp, int &dx, int &dy) const
{
	if (xp < 0 || yp < 0 || xp >= width || yp >= height) {
		printf(LOGTAG "%s: invalid parameters, width: %d <= xp: %d or height: %d <= yp: %d\n", __func__, width, xp, height, yp);
		return false;
	}

	const int x0 = x, y0 = y;
	dx = width - xp;
	dy = height - yp;
	if (!clipToScreen(x, y, dx, dy))
		return false;
	xp += x - x0;
	yp += y - y0;
	return true;
}

void CFrameBuffer::paintVLineRelInternal(int x, int y, int dy, const fb_pixel_t col)
{
	if (dy <= 0)
		return;

	// clip to visible framebuffer area to avoid out-of-bounds writes
	if (x < 0 || x >= (int)xRes)
		return;

	int y0 = y;
	int y1 = y + dy;
	if (y1 <= 0 || y0 >= (int)yRes)
		return;
	if (y0 < 0)
		y0 = 0;
	if (y1 > (int)yRes)
		y1 = (int)yRes;

	fb_pixel_t *pos = getFrameBufferPointer() + x + swidth * y0;
	for (int count = 0; count < (y1 - y0); count++) {
		*pos = col;
		pos += swidth;
	}
}

void CFrameBuffer::paintVLineRel(int x, int y, int dy, const fb_pixel_t col)
{
	if (!getActive())
		return;

	waitForBlitter();
	paintVLineRelInternal(x, y, dy, col);
	mark(x, y, x, y + dy);
}

void CFrameBuffer::paintHLineRelInternal(int x, int dx, int y, const fb_pixel_t col)
{
	if (dx <= 0)
		return;

	// clip to visible framebuffer area to avoid out-of-bounds writes
	if (y < 0 || y >= (int)yRes)
		return;

	int x0 = x;
	int x1 = x + dx;
	if (x1 <= 0 || x0 >= (int)xRes)
		return;
	if (x0 < 0)
		x0 = 0;
	if (x1 > (int)xRes)
		x1 = (int)xRes;

	fbPixelFill(getFrameBufferPointer() + x0 + swidth * y, col, x1 - x0);
}

void CFrameBuffer::paintHLineRel(int x, int dx, int y, const fb_pixel_t col)
{
	if (!getActive())
		return;

	waitForBlitter();
	paintHLineRelInternal(x, dx, y, col);
	mark(x, y, x + dx, y);
}

void CFrameBuffer::setIconBasePath(const std::string & iconPath)
{
	iconBasePath = iconPath;
}

std::string CFrameBuffer::getIconPath(std::string icon_name, std::string file_type)
{
	/* pictures that are not there are asked for with an empty name, and that would
	   be looked for in every directory and with every file type */
	if (icon_name.empty())
		return "";

	if ((icon_name.find("/", 0) != std::string::npos) && file_exists(icon_name))
		return icon_name;

	std::vector<std::string> filetypes = { ".svg", ".png", ".jpg" };
	std::string icon = icon_name;

	std::string::size_type pos = icon.find_last_of(".");
	if (pos != std::string::npos && file_type.empty())
	{
		if (std::find(filetypes.begin(), filetypes.end(), icon_name.substr(pos)) != filetypes.end())
		{
			icon_name = icon.substr(0, pos);
			file_type = icon.substr(pos + 1);
		}
	}

	if (!file_type.empty())
	{
		filetypes.clear();
		filetypes.push_back("." + file_type);
	}

	/* Copied under the lock: the screensaver, the hourglass's timer and the
	   stream server's loading hint, among others, look icons up off the box's
	   loop. */
	const std::string theme_dir_name = settingsText(g_settings.theme_name);
	std::vector<std::string> dir =
	{
		THEMESDIR_VAR "/" + theme_dir_name + "/icons",
		THEMESDIR "/" + theme_dir_name + "/icons",
		ICONSDIR_VAR,
		iconBasePath
	};

	for (unsigned int t = 0; t < filetypes.size(); t++)
	{
		for (unsigned int i = 0; i < dir.size(); i++)
		{
			icon = std::string(dir[i]) + "/" + icon_name + filetypes[t];
			if (file_exists(icon))
				return icon;
		}
	}

	// nothing found, return empty string
	return "";
}

void CFrameBuffer::getIconSize(const char * const filename, int* width, int *height)
{
	*width = 0;
	*height = 0;

	if(filename == NULL)
		return;
	//check for full path, icon don't have full path, or ?
	if (filename[0]== '/'){
		return;
	}

	/* FIXME offset seems never used in code, always default = 1 ? */
	rawIcon icon;
	if(loadIcon(filename, 1, icon)) {
		*width = icon.width;
		*height = icon.height;
	}
}

bool CFrameBuffer::paintIcon8(const std::string & filename, const int x, const int y, const unsigned char offset)
{
	if (!getActive())
		return false;

//printf("%s(file, %d, %d, %d)\n", __FUNCTION__, x, y, offset);

	struct rawHeader header;
	uint16_t	 width, height;
	int	      lfd;

	lfd = open((iconBasePath + "/" + filename).c_str(), O_RDONLY);

	if (lfd == -1) {
		printf("paintIcon8: error while loading icon: %s/%s\n", iconBasePath.c_str(), filename.c_str());
		return false;
	}

	ssize_t r = read(lfd, &header, sizeof(struct rawHeader));
	if(r <= 0)
	{
		close(lfd);
		return false;
	}

	width  = (header.width_hi  << 8) | header.width_lo;
	height = (header.height_hi << 8) | header.height_lo;

	if (width > 768) {
		/* this is not going to happen, but check anyway */
		printf("%s: icon %s too wide (%d)\n", __func__, filename.c_str(), (int)width);
		close(lfd);
		return false;
	}
	unsigned char pixbuf[768];

	if (x < 0 || y < 0 || x + width > (int)xRes || y + height > (int)yRes) {
		printf("%s: icon %s does not fit on the screen (%d, %d)\n", __func__, filename.c_str(), x, y);
		close(lfd);
		return false;
	}
	waitForBlitter();

	fb_pixel_t *d = getFrameBufferPointer() + x + swidth * y;
	fb_pixel_t * d2;
	for (int count=0; count<height; count ++ ) {
		r = read(lfd, &pixbuf[0], width );
		if(r <= 0){
			close(lfd);
			return false;
		}
		unsigned char *pixpos = &pixbuf[0];
		d2 = d;
		for (int count2=0; count2<width; count2 ++ ) {
			unsigned char color = *pixpos;
			if (color != header.transp) {
//printf("icon8: col %d transp %d real %08X\n", color+offset, header.transp, realcolor[color+offset]);
				paintPixel(d2, color + offset);
			}
			d2++;
			pixpos++;
		}
		d += swidth;
	}
	close(lfd);
	mark(x, y, x + width, y + height);
	return true;
}

/* Keeps an icon for the next time, as long as the cache has room for it.
   clears is the value of icon_cache_clears from before the icon was loaded: if the
   cache has been cleared since, the icon may be one of the previous theme. */
void CFrameBuffer::cacheIcon(const std::string & filename, const rawIcon & icon, const unsigned int clears)
{
	const int dsize = icon.width*icon.height*sizeof(fb_pixel_t);

	std::lock_guard<std::mutex> lock(icon_cache_mutex);
	if(clears != icon_cache_clears || cache_size+dsize >= ICON_CACHE_SIZE)
		return;

	/* another thread may have been faster with the same icon */
	if(icon_cache.insert(std::pair <std::string, rawIcon> (filename, icon)).second) {
		cache_size += dsize;
		//printf("Cached %s, cache size %d\n", filename.c_str(), cache_size);
	}
}

/* Gives an icon out of the cache or loads it. The pixels stay as long as somebody
   holds the icon, so one that found no room in the cache has its size and can be
   painted like any other.
   offset is a color offset (probably only useful with palette) */
bool CFrameBuffer::loadIcon(const std::string & filename, const unsigned char offset, rawIcon & icon)
{
	struct rawHeader header;
	int	 width = 0, height = 0;
	fb_pixel_t * data;
	bool cached;
	unsigned int clears;

	/* we cache and check original name */
	{
		std::lock_guard<std::mutex> lock(icon_cache_mutex);
		std::map<std::string, rawIcon>::iterator it = icon_cache.find(filename);
		cached = it != icon_cache.end();
		if(cached)
			icon = it->second;
		clears = icon_cache_clears;
	}

	if(!cached) {
		if (!getActive())
			return false;

		std::string newname = getIconPath(filename);
		//printf("CFrameBuffer::loadIcon: check for %s\n", newname.c_str());fflush(stdout);

		data = g_PicViewer->getIcon(newname, &width, &height);
		if (width < 1 || height < 1){
			return false;
		}

		if(data) {
			//printf("CFrameBuffer::loadIcon: %s found, data %x size %d x %d\n", newname.c_str(), data, width, height);fflush(stdout);
			icon.width = width;
			icon.height = height;
			icon.data.reset(data, cs_free_uncached);
			cacheIcon(filename, icon, clears);
			return true;
		}

		newname = getIconPath(filename, "raw");

		int lfd = open(newname.c_str(), O_RDONLY);

		if (lfd == -1) {
			//printf("paintIcon: error while loading icon: %s\n", newname.c_str());
			return false;
		}

		ssize_t s = read(lfd, &header, sizeof(struct rawHeader));
		if (s < 0) {
			perror("read");
			close(lfd);
			return false;
		}

		if (s < (ssize_t) sizeof(rawHeader)){
			printf("paintIcon: error while loading icon: %s, header too small\n", newname.c_str());
			close(lfd);
			return false;
		}


		icon.width = width  = (header.width_hi  << 8) | header.width_lo;
		icon.height = height = (header.height_hi << 8) | header.height_lo;
		if (!width || !height) {
			printf("paintIcon: error while loading icon: %s, wrong dimensions (%dHx%dW)\n", newname.c_str(), height, width);
			close(lfd);
			return false;
		}

		int dsize = width*height*sizeof(fb_pixel_t);

		data = (fb_pixel_t*) cs_malloc_uncached(dsize);
		icon.data.reset(data, cs_free_uncached);

		unsigned char pixbuf[768];
		for (int count = 0; count < height; count ++ ) {
			s = read(lfd, &pixbuf[0], width >> 1 );
			if(s <= 0)
			{
				break;
			}
			unsigned char *pixpos = &pixbuf[0];
			for (int count2 = 0; count2 < width >> 1; count2 ++ ) {
				unsigned char compressed = *pixpos;
				unsigned char pix1 = (compressed & 0xf0) >> 4;
				unsigned char pix2 = (compressed & 0x0f);
				if (pix1 != header.transp)
					*data++ = realcolor[pix1+offset];
				else
					*data++ = 0;
				if (pix2 != header.transp)
					*data++ = realcolor[pix2+offset];
				else
					*data++ = 0;
				pixpos++;
			}
		}
		close(lfd);

		cacheIcon(filename, icon, clears);
	}
	return true;
}

/* paint icon at position x/y,
   if height h is given, center vertically between y and y+h
   offset is a color offset (probably only useful with palette) */
bool CFrameBuffer::paintIcon(const std::string & filename, const int x, const int y,
			     const int h, const unsigned char offset, bool paint, bool paintBg, const fb_pixel_t colBg)
{
	if (!getActive())
		return false;

	rawIcon icon;
	if(!loadIcon(filename, offset, icon))
		return false;

	if(!paint)
		return true;

	const int width = icon.width, height = icon.height;
	int  yy = y;
	if (h != 0)
		yy += (h - height) / 2;

	checkFbArea(x, yy, width, height, true);
	if (paintBg)
		paintBoxRel(x, yy, width, height, colBg);
	blit2FB(icon.data.get(), width, height, x, yy);
	checkFbArea(x, yy, width, height, false);
	return true;
}

void CFrameBuffer::clearIconCache()
{
	std::lock_guard<std::mutex> lock(icon_cache_mutex);
	icon_cache_clears++;
	icon_cache.clear();
	/* The accounted bytes go with the entries. Without this the counter kept
	 * the bytes of everything it had just freed, so it only ever climbed while
	 * the map started over empty. Once the gap to ICON_CACHE_SIZE was smaller
	 * than an icon, that icon was no longer cached and every paint re-read it
	 * from disk. */
	cache_size = 0;
}

void CFrameBuffer::loadPal(const std::string & filename, const unsigned char offset, const unsigned char endidx)
{
	if (!getActive())
		return;

//printf("%s()\n", __FUNCTION__);

	struct rgbData rgbdata;
	int	    lfd;

	lfd = open((iconBasePath + "/" + filename).c_str(), O_RDONLY);

	if (lfd == -1) {
		printf("error while loading palette: %s/%s\n", iconBasePath.c_str(), filename.c_str());
		return;
	}

	int pos = 0;
	int readb = read(lfd, &rgbdata,  sizeof(rgbdata) );
	while(readb) {
		__u32 rgb = (rgbdata.r<<16) | (rgbdata.g<<8) | (rgbdata.b);
		int colpos = offset+pos;
		if( colpos>endidx)
			break;

		paletteSetColor(colpos, rgb, 0xFF);
		readb = read(lfd, &rgbdata,  sizeof(rgbdata) );
		pos++;
	}
	paletteSet(&cmap);
	close(lfd);
}

void CFrameBuffer::paintPixel(const int x, const int y, const fb_pixel_t col)
{
	if (!getActive())
		return;

	waitForBlitter();
	setPixel(x, y, col);
}

/* a corner has to fit into the box and into the table of initQCircle() */
int CFrameBuffer::limitRadius(const int& dx, const int& dy, const int& radius) const
{
	return std::min(std::min(dx, dy), std::min(radius, 540));
}

void CFrameBuffer::initQCircle()
{
	/* this table contains the x coordinates for a quarter circle (the bottom right quarter) with fixed
	   radius of 540 px which is the half of the max HD graphics size of 1080 px. So with that table we
	   ca draw boxes with round corners and als circles by just setting dx = dy = radius (max 540). */
	static const int _q_circle[541] = {
		540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540, 540,
		540, 540, 540, 540, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539, 539,
		539, 538, 538, 538, 538, 538, 538, 538, 538, 538, 538, 538, 538, 537, 537, 537, 537, 537, 537, 537,
		537, 537, 536, 536, 536, 536, 536, 536, 536, 536, 535, 535, 535, 535, 535, 535, 535, 535, 534, 534,
		534, 534, 534, 534, 533, 533, 533, 533, 533, 533, 532, 532, 532, 532, 532, 532, 531, 531, 531, 531,
		531, 531, 530, 530, 530, 530, 529, 529, 529, 529, 529, 529, 528, 528, 528, 528, 527, 527, 527, 527,
		527, 526, 526, 526, 526, 525, 525, 525, 525, 524, 524, 524, 524, 523, 523, 523, 523, 522, 522, 522,
		522, 521, 521, 521, 521, 520, 520, 520, 519, 519, 519, 518, 518, 518, 518, 517, 517, 517, 516, 516,
		516, 515, 515, 515, 515, 514, 514, 514, 513, 513, 513, 512, 512, 512, 511, 511, 511, 510, 510, 510,
		509, 509, 508, 508, 508, 507, 507, 507, 506, 506, 506, 505, 505, 504, 504, 504, 503, 503, 502, 502,
		502, 501, 501, 500, 500, 499, 499, 499, 498, 498, 498, 497, 497, 496, 496, 496, 495, 495, 494, 494,
		493, 493, 492, 492, 491, 491, 490, 490, 490, 489, 489, 488, 488, 487, 487, 486, 486, 485, 485, 484,
		484, 483, 483, 482, 482, 481, 481, 480, 480, 479, 479, 478, 478, 477, 477, 476, 476, 475, 475, 474,
		473, 473, 472, 472, 471, 471, 470, 470, 469, 468, 468, 467, 466, 466, 465, 465, 464, 464, 463, 462,
		462, 461, 460, 460, 459, 459, 458, 458, 457, 456, 455, 455, 454, 454, 453, 452, 452, 451, 450, 450,
		449, 449, 448, 447, 446, 446, 445, 445, 444, 443, 442, 441, 441, 440, 440, 439, 438, 437, 436, 436,
		435, 435, 434, 433, 432, 431, 431, 430, 429, 428, 427, 427, 426, 425, 425, 424, 423, 422, 421, 421,
		420, 419, 418, 417, 416, 416, 415, 414, 413, 412, 412, 411, 410, 409, 408, 407, 406, 405, 404, 403,
		403, 402, 401, 400, 399, 398, 397, 397, 395, 394, 393, 393, 392, 391, 390, 389, 388, 387, 386, 385,
		384, 383, 382, 381, 380, 379, 378, 377, 376, 375, 374, 373, 372, 371, 369, 368, 367, 367, 365, 364,
		363, 362, 361, 360, 358, 357, 356, 355, 354, 353, 352, 351, 350, 348, 347, 346, 345, 343, 342, 341,
		340, 339, 337, 336, 335, 334, 332, 331, 329, 328, 327, 326, 324, 323, 322, 321, 319, 317, 316, 315,
		314, 312, 310, 309, 308, 307, 305, 303, 302, 301, 299, 297, 296, 294, 293, 291, 289, 288, 287, 285,
		283, 281, 280, 278, 277, 275, 273, 271, 270, 268, 267, 265, 263, 261, 259, 258, 256, 254, 252, 250,
		248, 246, 244, 242, 240, 238, 236, 234, 232, 230, 228, 225, 223, 221, 219, 217, 215, 212, 210, 207,
		204, 202, 200, 197, 195, 192, 190, 187, 184, 181, 179, 176, 173, 170, 167, 164, 160, 157, 154, 150,
		147, 144, 140, 136, 132, 128, 124, 120, 115, 111, 105, 101,  95,  89,  83,  77,  69,  61,  52,  40,
		 23};
	if (q_circle == NULL)
		q_circle = new int[sizeof(_q_circle) / sizeof(int)];
	memcpy(q_circle, _q_circle, sizeof(_q_circle));
}

bool CFrameBuffer::calcCorners(int *ofs, int *ofl, int *ofr, const int& dy, const int& line, const int& radius, const int& type)
{
/* just an multiplicator for all math to reduce rounding errors */
#define MUL 32768
	int scl, _ofs = 0;
	bool ret = false;
	if (ofl != NULL) *ofl = 0;
	if (ofr != NULL) *ofr = 0;
	int scf = (540 * MUL) / ((radius < 1) ? 1 : radius);
	/* one of the top corners */
	if (line < radius && (type & CORNER_TOP)) {
		/* uper round corners */
		scl = scf * (radius - line) / MUL;
		if ((scf * (radius - line) % MUL) >= (MUL / 2)) /* round up */
			scl++;
		_ofs =  radius - (q_circle[scl] * MUL / scf);
		if (ofl != NULL) *ofl = (type & CORNER_TOP_LEFT) ? _ofs : 0;
		if (ofr != NULL) *ofr = (type & CORNER_TOP_RIGHT) ? _ofs : 0;
	}
	/* one of the bottom corners */
	else if ((line >= dy - radius) && (type & CORNER_BOTTOM)) {
		/* lower round corners */
		scl = scf * (radius - (dy - (line + 1))) / MUL;
		if ((scf * (radius - (dy - (line + 1))) % MUL) >= (MUL / 2)) /* round up */
			scl++;
		_ofs =  radius - (q_circle[scl] * MUL / scf);
		if (ofl != NULL) *ofl = (type & CORNER_BOTTOM_LEFT) ? _ofs : 0;
		if (ofr != NULL) *ofr = (type & CORNER_BOTTOM_RIGHT) ? _ofs : 0;
	}
	else
		ret = true;
	if (ofs != NULL) *ofs = _ofs;
	return ret;
}

void CFrameBuffer::paintBoxFrame(const int x, const int y, const int dx, const int dy, const int px, const fb_pixel_t col, int radius, int type)
{
	if (!getActive())
		return;

	if (dx < 1 || dy < 1) {
		dprintf(DEBUG_NORMAL, "[CFrameBuffer] [%s - %d]: radius %d, start x %d y %d end x %d y %d\n",  __func__, __LINE__, radius, x, y, x+dx, y+dy);
		return;
	}

	const bool round = type && radius > 0;
	if (round)
		radius = limitRadius(dx, dy, radius);

	const bool corner_tl = round && (type & CORNER_TOP_LEFT);
	const bool corner_tr = round && (type & CORNER_TOP_RIGHT);
	const bool corner_bl = round && (type & CORNER_BOTTOM_LEFT);
	const bool corner_br = round && (type & CORNER_BOTTOM_RIGHT);
	const int  rad_tl = corner_tl ? radius - 1 : 0;
	const int  rad_tr = corner_tr ? radius - 1 : 0;
	const int  rad_bl = corner_bl ? radius - 1 : 0;
	const int  rad_br = corner_br ? radius - 1 : 0;

	paintBoxRel(x + rad_tl , y          , dx - rad_tl - rad_tr, px                  , col); // top horizontal
	paintBoxRel(x + rad_bl , y + dy - px, dx - rad_bl - rad_br, px                  , col); // bottom horizontal
	paintBoxRel(x          , y + rad_tl , px                  , dy - rad_tl - rad_bl, col); // left vertical
	paintBoxRel(x + dx - px, y + rad_tr , px                  , dy - rad_tr - rad_br, col); // right vertical

	if (round) {
		int line = 0;
		waitForIdle("CFrameBuffer::paintBoxFrame");
		while (line < dy) {
			int ofs = 0, ofs_i = 0;
			// inner box
			if ((line >= px) && (line < (dy - px)))
				ofs_i = calcCornersOffset(dy - 2*px, line-px, radius-px, type);
			// outer box
			ofs = calcCornersOffset(dy, line, radius, type);

			int _x     = x + ofs;
			int _x_end = x + dx;
			int _y     = y + line;
			if ((line < px) || (line >= (dy - px))) {
				// left
				if (((corner_tl) && (line < radius)) || ((corner_bl) && (line >= dy - radius)))
					paintHLineRelInternal(_x, radius - ofs, _y, col);
				// right
				if (((corner_tr) && (line < radius)) || ((corner_br) && (line >= dy - radius)))
					paintHLineRelInternal(_x_end - radius, radius - ofs, _y, col);
			}
			else if (line < (dy - px)) {
				int _dx = (ofs_i-ofs) + px;
				// left
				if (((corner_tl) && (line < radius)) || ((corner_bl) && (line >= dy - radius)))
					paintHLineRelInternal(_x, _dx, _y, col);
				// right
				if (((corner_tr) && (line < radius)) || ((corner_br) && (line >= dy - radius)))
					paintHLineRelInternal(_x_end - ofs_i - px, _dx, _y, col);
			}
			if ((line == radius) && (dy > 2*radius))
				// line outside the rounded corners
				line = dy - radius;
			else
				line++;
		}
	}
}

void CFrameBuffer::paintLine(int xa, int ya, int xb, int yb, const fb_pixel_t col)
{
	if (!getActive())
		return;

	int dx = abs (xa - xb);
	int dy = abs (ya - yb);
	int x;
	int y;
	int End;
	int step;

	waitForBlitter();

	if ( dx > dy )
	{
		int	p = 2 * dy - dx;
		int	twoDy = 2 * dy;
		int	twoDyDx = 2 * (dy-dx);

		if ( xa > xb )
		{
			x = xb;
			y = yb;
			End = xa;
			step = ya < yb ? -1 : 1;
		}
		else
		{
			x = xa;
			y = ya;
			End = xb;
			step = yb < ya ? -1 : 1;
		}

		setPixel(x, y, col);

		while( x < End )
		{
			x++;
			if ( p < 0 )
				p += twoDy;
			else
			{
				y += step;
				p += twoDyDx;
			}
			setPixel(x, y, col);
		}
	}
	else
	{
		int	p = 2 * dx - dy;
		int	twoDx = 2 * dx;
		int	twoDxDy = 2 * (dx-dy);

		if ( ya > yb )
		{
			x = xb;
			y = yb;
			End = ya;
			step = xa < xb ? -1 : 1;
		}
		else
		{
			x = xa;
			y = ya;
			End = yb;
			step = xb < xa ? -1 : 1;
		}

		setPixel(x, y, col);

		while( y < End )
		{
			y++;
			if ( p < 0 )
				p += twoDx;
			else
			{
				x += step;
				p += twoDxDy;
			}
			setPixel(x, y, col);
		}
	}
	mark(xa, ya, xb, yb);
}
#if 0
//never used
void CFrameBuffer::setBackgroundColor(const fb_pixel_t color)
{
	backgroundColor = color;
}

bool CFrameBuffer::loadPictureToMem(const std::string & filename, const uint16_t width, const uint16_t height, const uint16_t pstride, fb_pixel_t * memp)
{
	struct rawHeader header;
	int	      lfd;

//printf("%s(%d, %d, memp)\n", __FUNCTION__, width, height);

	lfd = open((iconBasePath + "/" + filename).c_str(), O_RDONLY );

	if (lfd == -1)
	{
		printf("error while loading icon: %s/%s\n", iconBasePath.c_str(), filename.c_str());
		return false;
	}

	read(lfd, &header, sizeof(struct rawHeader));

	if ((width  != ((header.width_hi  << 8) | header.width_lo)) ||
	    (height != ((header.height_hi << 8) | header.height_lo)))
	{
		printf("error while loading icon: %s - invalid resolution = %hux%hu\n", filename.c_str(), width, height);
		close(lfd);
		return false;
	}

	if ((pstride == 0) || (pstride == width * sizeof(fb_pixel_t)))
		read(lfd, memp, height * width * sizeof(fb_pixel_t));
	else
		for (int i = 0; i < height; i++)
			read(lfd, ((uint8_t *)memp) + i * pstride, width * sizeof(fb_pixel_t));

	close(lfd);
	return true;
}

bool CFrameBuffer::loadPicture2Mem(const std::string & filename, fb_pixel_t * memp)
{
	return loadPictureToMem(filename, BACKGROUNDIMAGEWIDTH, 576, 0, memp);
}

bool CFrameBuffer::loadPicture2FrameBuffer(const std::string & filename)
{
	if (!getActive())
		return false;

	return loadPictureToMem(filename, BACKGROUNDIMAGEWIDTH, 576, getStride(), getFrameBufferPointer());
}

bool CFrameBuffer::savePictureFromMem(const std::string & filename, const fb_pixel_t * const memp)
{
	struct rawHeader header;
	uint16_t	 width, height;
	int	      lfd;

	width = BACKGROUNDIMAGEWIDTH;
	height = 576;

	header.width_lo  = width  &  0xFF;
	header.width_hi  = width  >>    8;
	header.height_lo = height &  0xFF;
	header.height_hi = height >>    8;
	header.transp    =	      0;

	lfd = open((iconBasePath + "/" + filename).c_str(), O_WRONLY | O_CREAT, 0644);

	if (lfd==-1)
	{
		printf("error while saving icon: %s/%s", iconBasePath.c_str(), filename.c_str() );
		return false;
	}

	write(lfd, &header, sizeof(struct rawHeader));

	write(lfd, memp, width * height * sizeof(fb_pixel_t));

	close(lfd);
	return true;
}

bool CFrameBuffer::loadBackground(const std::string & filename, const unsigned char offset)
{
	if ((backgroundFilename == filename) && (background))
		return true;

	if (background)
		delete[] background;

	background = new fb_pixel_t[BACKGROUNDIMAGEWIDTH * 576];

	if (!loadPictureToMem(filename, BACKGROUNDIMAGEWIDTH, 576, 0, background))
	{
		delete[] background;
		background=0;
		return false;
	}

	if (offset != 0)//pic-offset
	{
		fb_pixel_t * bpos = background;
		int pos = BACKGROUNDIMAGEWIDTH * 576;
		while (pos > 0)
		{
			*bpos += offset;
			bpos++;
			pos--;
		}
	}

	fb_pixel_t * dest = background + BACKGROUNDIMAGEWIDTH * 576;
	uint8_t    * src  = ((uint8_t * )background)+ BACKGROUNDIMAGEWIDTH * 576;
	for (int i = 576 - 1; i >= 0; i--)
		for (int j = BACKGROUNDIMAGEWIDTH - 1; j >= 0; j--)
		{
			dest--;
			src--;
			paintPixel(dest, *src);
		}
	backgroundFilename = filename;

	return true;
}

bool CFrameBuffer::loadBackgroundPic(const std::string & filename, bool show)
{
	if ((backgroundFilename == filename) && (background))
		return true;

//printf("loadBackgroundPic: %s\n", filename.c_str());
	if (background){
		delete[] background;
		background = NULL;
	}
	background = g_PicViewer->getImage(iconBasePath + "/" + filename, BACKGROUNDIMAGEWIDTH, 576);

	if (background == NULL) {
		background=0;
		return false;
	}

	backgroundFilename = filename;
	if(show) {
		useBackgroundPaint = true;
		paintBackground();
	}
	return true;
}
#endif
void CFrameBuffer::useBackground(bool ub)
{
	useBackgroundPaint = ub;
	if(!useBackgroundPaint) {
		delete[] background;
		background=NULL;
	}
}

bool CFrameBuffer::getuseBackground(void)
{
	return useBackgroundPaint;
}

void CFrameBuffer::saveBackgroundImage(void)
{
	if (backupBackground != NULL){
		delete[] backupBackground;
		backupBackground = NULL;
	}
	backupBackground = background;
	//useBackground(false); // <- necessary since no background is available
	useBackgroundPaint = false;
	background = NULL;
}

void CFrameBuffer::restoreBackgroundImage(void)
{
	fb_pixel_t * tmp = NULL;

	if (backupBackground != NULL)
	{
		tmp = background;
		background = backupBackground;
		backupBackground = NULL;
	}
	else
		useBackground(false); // <- necessary since no background is available

	if (tmp != NULL){
		delete[] tmp;
		tmp = NULL;
	}
}

void CFrameBuffer::paintBackgroundBoxRel(int x, int y, int dx, int dy)
{
	if (!getActive())
		return;

	checkFbArea(x, y, dx, dy, true);
	if(!useBackgroundPaint || background == NULL)
	{
		paintBoxRel(x, y, dx, dy, backgroundColor);
	}
	else
	{
		fb_pixel_t * fbpos = getFrameBufferPointer() + x + swidth * y;
		fb_pixel_t * bkpos = background + x + BACKGROUNDIMAGEWIDTH * y;
		for(int count = 0;count < dy; count++)
		{
			memmove(fbpos, bkpos, dx * sizeof(fb_pixel_t));
			fbpos += swidth;
			bkpos += BACKGROUNDIMAGEWIDTH;
		}
	}
	checkFbArea(x, y, dx, dy, false);
}

void CFrameBuffer::paintBackground()
{
	if (!getActive())
		return;

	checkFbArea(0, 0, xRes, yRes, true);
	if (useBackgroundPaint && (background != NULL))
	{
		for (int i = 0; i < 576; i++)
			memmove(getFrameBufferPointer() + i * swidth, (background + i * BACKGROUNDIMAGEWIDTH), BACKGROUNDIMAGEWIDTH * sizeof(fb_pixel_t));
	}
	else
	{
		paintBoxRel(0, 0, xRes, yRes, backgroundColor);
	}
	checkFbArea(0, 0, xRes, yRes, false);
}

bool CFrameBuffer::SaveScreen(int x, int y, int dx, int dy, fb_pixel_t * const memp)
{
	if (dx < 1 || dy < 1)
		return getActive();

	int xs = x, ys = y, w = dx, h = dy;
	const bool visible = clipToScreen(xs, ys, w, h);

	/* The caller keeps what it gets here and may put it back later, so what can
	 * not be read is handed over empty: the parts that are not on the screen,
	 * and all of it while the frame buffer is off. That is in standby, and on
	 * the CST boxes during a hardware draw as well. */
	const bool readable = getActive();
	if (!readable || !visible || w < dx || h < dy)
		memset(memp, 0, (size_t)dx * dy * sizeof(fb_pixel_t));
	if (!readable || !visible)
		return readable;

	checkFbArea(x, y, dx, dy, true);
	waitForBlitter();
	const fb_pixel_t *fbpos = getFrameBufferPointer() + xs + swidth * ys;
	fb_pixel_t *bkpos = memp + (xs - x) + dx * (ys - y);
	for (int count = 0; count < h; count++) {
		fbPixelRead(bkpos, fbpos, w);
		fbpos += swidth;
		bkpos += dx;
	}
	checkFbArea(x, y, dx, dy, false);
	return true;
}

void CFrameBuffer::RestoreScreen(const int& x, const int& y, const int& dx, const int& dy, fb_pixel_t * const memp)
{
	if (!getActive())
		return;

	if (dx > (int)xRes || dy > (int)yRes)
	{
		dprintf(DEBUG_NORMAL, "\033[31m[CFrameBuffer]\[%s - %d], dimension error dx [%d]  dy [%d] \033[0m\n", __func__, __LINE__, dx, dy);
		return;
	}

	int xs = x, ys = y, w = dx, h = dy;
	if (!clipToScreen(xs, ys, w, h))
		return;

	checkFbArea(x, y, dx, dy, true);
	waitForBlitter();
	fb_pixel_t *fbpos = getFrameBufferPointer() + xs + swidth * ys;
	const fb_pixel_t *bkpos = memp + (xs - x) + dx * (ys - y);
	for (int count = 0; count < h; count++)
	{
		fbPixelWrite(fbpos, bkpos, w);
		fbpos += swidth;
		bkpos += dx;
	}
	mark(x, y, x + dx, y + dy);
	checkFbArea(x, y, dx, dy, false);
}

void CFrameBuffer::Clear()
{
	paintBackground();
	//memset(getFrameBufferPointer(), 0, stride * yRes);
}

bool CFrameBuffer::showFrame(const std::string & filename, int fallback_mode)
{
	std::string picture = getIconPath(filename);
	bool ret = false;

	if (picture.empty())
	{
		dprintf(DEBUG_NORMAL,"[CFrameBuffer]\[%s - %d], image not found: %s\n", __func__, __LINE__, filename.c_str());
		return ret;
	}

	if (!(fallback_mode & SHOW_FRAME_FALLBACK_MODE_IMAGE_UNSCALED))
	{
		if (videoDecoder)
		{
			if (videoDecoder->ShowPicture(picture.c_str()))
				ret = true;
		}
		else
			dprintf(DEBUG_NORMAL,"[CFrameBuffer]\[%s - %d], no videoplayer instance available\n", __func__, __LINE__);
	}

	if (!ret)
	{
		if (fallback_mode)
		{
			if (fallback_mode & (SHOW_FRAME_FALLBACK_MODE_IMAGE | SHOW_FRAME_FALLBACK_MODE_IMAGE_UNSCALED) && !picture.empty())
			{
				if (fallback_mode & SHOW_FRAME_FALLBACK_MODE_IMAGE_UNSCALED)
				{
					SetTransparent(TM_NONE);
					ret = g_PicViewer->ShowImage(picture.c_str(), false);
					SetTransparentDefault();
				}
				else
					ret = g_PicViewer->DisplayImage(picture, 0, 0, getScreenWidth(true), getScreenHeight(true), TM_NONE);
			}
			else
				ret = false;

			if (!ret && (fallback_mode & SHOW_FRAME_FALLBACK_MODE_BLACKSCREEN))
			{
				paintBoxRel(0, 0, getScreenWidth(true), getScreenHeight(true), COL_BLACK, 0);
				ret = true;
			}

			if (fallback_mode & SHOW_FRAME_FALLBACK_MODE_CALLBACK)
			{
				if (!OnFallbackShowFrame.empty())
				{
					OnFallbackShowFrame();
					OnFallbackShowFrame.clear();
					ret = true;
				}
				else
				{
					dprintf(DEBUG_NORMAL,"[CFrameBuffer]\[%s - %d], fallback mode SHOW_FRAME_FALLBACK_MODE_CALLBACK is enabled but empty, callback ignored...\n", __func__, __LINE__);
					ret = false;
				}
			}
		}
		else
		{
			dprintf(DEBUG_NORMAL,"[CFrameBuffer]\[%s - %d], fallback mode is disabled, ignore black screen, image paint and callback actions: %s\n", __func__, __LINE__, picture.c_str());
			ret = false;
		}
	}

	return ret;
}


void CFrameBuffer::stopFrame()
{
	videoDecoder->StopPicture();
}

bool CFrameBuffer::Lock()
{
	if(locked)
		return false;
	locked = true;
	return true;
}

void CFrameBuffer::Unlock()
{
	locked = false;
}

void * CFrameBuffer::int_convertRGB2FB(unsigned char *rgbbuff, unsigned long x, unsigned long y, int transp, bool alpha)
{
	if (!x || !y || x > INT_MAX / sizeof(fb_pixel_t) / y) {
		printf("convertRGB2FB%s: Error: invalid dimensions (%luX x %luY)\n",
		       ((alpha) ? " (Alpha)" : ""), x, y);
		return NULL;
	}

	const int count = x * y;

	fb_pixel_t *fbbuff = (fb_pixel_t *) cs_malloc_uncached(count * sizeof(fb_pixel_t));
	if(fbbuff == NULL) {
		printf("convertRGB2FB%s: Error: cs_malloc_uncached\n", ((alpha) ? " (Alpha)" : ""));
		return NULL;
	}

	if (alpha) {
		fbPixelFromRGBA(fbbuff, rgbbuff, count);
	} else {
		switch (m_transparent) {
			case CFrameBuffer::TM_BLACK:
				fbPixelFromRGB(fbbuff, rgbbuff, count, 0xFF000000, 0);
				break;
			case CFrameBuffer::TM_INI:
				fbPixelFromRGB(fbbuff, rgbbuff, count, (uint32_t)transp << 24, (uint32_t)transp << 24);
				break;
			case CFrameBuffer::TM_NONE:
			default:
				fbPixelFromRGB(fbbuff, rgbbuff, count, 0xFF000000, 0xFF000000);
				break;
		}
	}
	return (void *) fbbuff;
}

void * CFrameBuffer::convertRGB2FB(unsigned char *rgbbuff, unsigned long x, unsigned long y, int transp)
{
	return int_convertRGB2FB(rgbbuff, x, y, transp, false);
}

void * CFrameBuffer::convertRGBA2FB(unsigned char *rgbbuff, unsigned long x, unsigned long y)
{
	return int_convertRGB2FB(rgbbuff, x, y, 0, true);
}

void CFrameBuffer::fbCopyArea(uint32_t width, uint32_t height, uint32_t dst_x, uint32_t dst_y, uint32_t src_x, uint32_t src_y)
{
	fb_pixel_t *fromBuf = getFrameBufferPointer();
	fb_pixel_t *toBuf = fromBuf;

	/* the lines from yRes on are those of the backbuffer */
	if (src_y >= yRes) {
		fromBuf = getBackBufferPointer();
		src_y  -= yRes;
	}
	if (dst_y >= yRes) {
		toBuf   = getBackBufferPointer();
		dst_y  -= yRes;
	}
	if ((fromBuf == NULL) || (toBuf == NULL))
		return;
	if (std::max(src_x, dst_x) >= xRes || std::max(src_y, dst_y) >= yRes)
		return;

	const int w_ = std::min(width, xRes - std::max(src_x, dst_x));
	const int h_ = std::min(height, yRes - std::max(src_y, dst_y));
	fb_pixel_t *src_p = fromBuf + src_y*swidth + src_x;
	fb_pixel_t *dst_p = toBuf + dst_y*swidth + dst_x;
	int step = swidth;

	if (dst_p == src_p)	/* self copy? */
		return;
	if (dst_p > src_p) {
		/* the two may overlap: from the last line on, so that no line is
		   written before it has been read */
		src_p += (h_ - 1) * step;
		dst_p += (h_ - 1) * step;
		step = -step;
	}

	waitForBlitter();
	for (int i = 0; i < h_; i++) {
		fbPixelCopy(dst_p, src_p, w_);
		dst_p += step;
		src_p += step;
	}
}

/*
 * source surface:
 *  |<-------width----------------------->|
 *  |<---------xp------------>|           |
 *  +-------------------------+-----------+----
 *  |                         |           | ^ ^
 *  |                         |           | | |
 *  |                         |           | y h
 *  |                         |           | p e
 *  |                         |           | v i
 *  |                         +-----------+-- g
 *  |                         |###########|   h
 *  |                         |###########|   t
 *  |                         |###########|   |
 *  |                         |###########|   v
 *  +-------------------------+-----------+----
 *  xoff, yoff is the offset into the *target* (framebuffer) surface.
 *  transp == false (default): alpha blend src and dst, transp == true => just copy over src to dest
 */
void CFrameBuffer::blit2FB(void *fbbuff, uint32_t width, uint32_t height, uint32_t xoff, uint32_t yoff, uint32_t xp, uint32_t yp, bool transp)
{
	if (!getActive())
		return;

	int x = xoff, y = yoff, xs = xp, ys = yp, dx, dy;
	if (!clipPicture(width, height, x, y, xs, ys, dx, dy))
		return;

	waitForBlitter();
	fb_pixel_t *d = getFrameBufferPointer() + x + swidth * y;
	const fb_pixel_t *pixpos = (const fb_pixel_t *)fbbuff + xs + width * ys;
	for (int count = 0; count < dy; count++) {
		if (transp)
			fbPixelCopy(d, pixpos, dx);
		else
			fbPixelBlend(d, pixpos, dx);
		d += swidth;
		pixpos += width;
	}
}

void CFrameBuffer::blitBox2FB(const fb_pixel_t* boxBuf, const uint32_t& width, const uint32_t& height, const uint32_t& xoff, const uint32_t& yoff)
{
	if (!getActive())
		return;

	if(width <1 || height <1 || !boxBuf )
		return;

	int x = xoff, y = yoff, xs = 0, ys = 0, dx, dy;
	if (!clipPicture(width, height, x, y, xs, ys, dx, dy))
		return;

	waitForBlitter();
	fb_pixel_t *d = getFrameBufferPointer() + x + swidth * y;
	const fb_pixel_t *pixpos = boxBuf + xs + width * ys;
	for (int line = 0; line < dy; line++) {
		//don't paint backgroundcolor (*pixpos = 0x00000000)
		fbPixelCopyKeyed(d, pixpos, dx);
		d += swidth;
		pixpos += width;
	}
}

void CFrameBuffer::displayRGB(unsigned char *rgbbuff, int x_size, int y_size, int x_pan, int y_pan, int x_offs, int y_offs, bool clearfb, int transp)
{
	void *fbbuff = NULL;

	if(rgbbuff == NULL)
		return;

	/* correct panning */
	if(x_pan > x_size - (int)xRes) x_pan = 0;
	if(y_pan > y_size - (int)yRes) y_pan = 0;

	/* correct offset */
	if(x_offs + x_size > (int)xRes) x_offs = 0;
	if(y_offs + y_size > (int)yRes) y_offs = 0;

	/* blit buffer 2 fb */
	fbbuff = convertRGB2FB(rgbbuff, x_size, y_size, transp);
	if(fbbuff==NULL)
		return;

	/* ClearFB if image is smaller */
	/* if(x_size < (int)xRes || y_size < (int)yRes) */
	if(clearfb)
		CFrameBuffer::getInstance()->Clear();

	blit2FB(fbbuff, x_size, y_size, x_offs, y_offs, x_pan, y_pan);
	cs_free_uncached(fbbuff);
}

// ## AudioMute / Clock ######################################

void CFrameBuffer::setFbArea(int element, int _x, int _y, int _dx, int _dy)
{
	std::lock_guard<std::mutex> lock(fbarea_mutex);

	if (_x == 0 && _y == 0 && _dx == 0 && _dy == 0) {
		// delete area
		for (fbarea_iterator_t it = v_fbarea.begin(); it != v_fbarea.end(); ++it) {
			if (it->element == element) {
				v_fbarea.erase(it);
				break;
			}
		}
		if (v_fbarea.empty()) {
			fbAreaActiv = false;
		}
	}
	else {
		// change area
		bool found = false;
		for (unsigned int i = 0; i < v_fbarea.size(); i++) {
			if (v_fbarea[i].element == element) {
				v_fbarea[i].x = _x;
				v_fbarea[i].y = _y;
				v_fbarea[i].dx = _dx;
				v_fbarea[i].dy = _dy;
				found = true;
				break;
			}
		}
		// set new area
		if (!found) {
			fb_area_t area;
			area.x = _x;
			area.y = _y;
			area.dx = _dx;
			area.dy = _dy;
			area.element = element;
			v_fbarea.push_back(area);
		}
		fbAreaActiv = true;
	}
}

int CFrameBuffer::checkFbAreaElement(const int& _x, const int& _y, const int& _dx, const int& _dy, const fb_area_t *area)
{
	if (fb_no_check)
		return FB_PAINTAREA_MATCH_NO;

	if (_y > area->y + area->dy)
		return FB_PAINTAREA_MATCH_NO;
	if (_x + _dx < area->x)
		return FB_PAINTAREA_MATCH_NO;
	if (_x > area->x + area->dx)
		return FB_PAINTAREA_MATCH_NO;
	if (_y + _dy < area->y)
		return FB_PAINTAREA_MATCH_NO;
	return FB_PAINTAREA_MATCH_OK;
}

bool CFrameBuffer::_checkFbArea(const int& _x, const int& _y, const int& _dx, const int& _dy, const bool& prev)
{
	static bool firstMutePaint = true;
	bool mute_icon = false;

	/* The lock is for the list only. hide() and paint() below take
	 * overlay_paint_mutex, and other threads hold that one when they get here:
	 * with both locks at a time the two would wait for each other. */
	{
		std::lock_guard<std::mutex> lock(fbarea_mutex);
		for (size_t i = 0; i < v_fbarea.size(); i++) {
			if (v_fbarea[i].element == FB_PAINTAREA_MUTEICON1 &&
			    checkFbAreaElement(_x, _y, _dx, _dy, &v_fbarea[i]) == FB_PAINTAREA_MATCH_OK)
				mute_icon = true;
		}
	}

	if (mute_icon && do_paint_mute_icon) {
//		waitForIdle();
		fb_no_check = true;
		if (prev) {
			firstMutePaint = false;
			CAudioMute::getInstance()->hide();
		}
		else {
			if (!firstMutePaint)
				CAudioMute::getInstance()->paint();
		}
		fb_no_check = false;
	}

	return true;
}

/* dummy, can be implemented in CFbAccel */
void CFrameBuffer::mark(int , int , int , int )
{
}

void CFrameBuffer::addOverlay(const void *owner, int x, int y, int dx, int dy)
{
	/* An empty or inverted rectangle covers nothing, and keeping it would only
	 * produce an entry that never matches anything sensible. */
	if (dx <= 0 || dy <= 0)
		return;

	std::lock_guard<std::mutex> lock(overlays_mutex);

	for (size_t i = 0; i < overlays.size(); i++) {
		if (overlays[i].owner == owner) {
			overlays[i].x1 = x;
			overlays[i].y1 = y;
			overlays[i].x2 = x + dx;
			overlays[i].y2 = y + dy;
			return;
		}
	}

	overlay_t o;
	o.owner = owner;
	o.x1 = x;
	o.y1 = y;
	o.x2 = x + dx;
	o.y2 = y + dy;
	overlays.push_back(o);
}

void CFrameBuffer::removeOverlay(const void *owner)
{
	std::lock_guard<std::mutex> lock(overlays_mutex);

	for (size_t i = 0; i < overlays.size(); i++) {
		if (overlays[i].owner == owner) {
			overlays.erase(overlays.begin() + i);
			return;
		}
	}
}

bool CFrameBuffer::isObscured(int x, int y, int dx, int dy)
{
	/* nothing to cover */
	if (dx <= 0 || dy <= 0)
		return false;

	std::lock_guard<std::mutex> lock(overlays_mutex);

	if (overlays.empty())
		return false;

	const int x2 = x + dx;
	const int y2 = y + dy;

	for (size_t i = 0; i < overlays.size(); i++) {
		const overlay_t &o = overlays[i];
		/* rectangles that share no area are irrelevant */
		if (o.x2 <= x || o.x1 >= x2 || o.y2 <= y || o.y1 >= y2)
			continue;
		return true;
	}
	return false;
}

uint32_t CFrameBuffer::getWidth4FB_HW_ACC(const uint32_t /*x*/, const uint32_t w, const bool /*max*/)
{
	return w;
}

void CFrameBuffer::blit()
{
#ifdef ENABLE_GRAPHLCD
	cGLCD::Blit();
#endif
}
