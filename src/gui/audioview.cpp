/*
 * audioview.cpp - what the movie player shows while sound alone plays
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions, fixes)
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

#include <gui/audioview.h>

#include <global.h>
#include <driver/audiospectrum.h>
#include <driver/pictureviewer/pictureviewer.h>
#include <driver/rcinput.h>
#include <gui/color.h>
#include <gui/infoviewer.h>
#include <gui/movieplayer.h>
#include <gui/screensaver.h>

#include <cs_api.h>

#include <algorithm>
#include <cstring>

extern CPictureViewer *g_PicViewer;

// web radio's bars: 20 a second
#define RADIO_FRAME_US (50 * 1000)

// before each picture of the bars one pixel in 8 of their area is looked at
#define AREA_STEP 8

CAudioView *CAudioView::getInstance()
{
	static CAudioView *instance = new CAudioView();
	return instance;
}

CAudioView::CAudioView()
{
	frameBuffer = CFrameBuffer::getInstance();
	active = false;
	osd_picture = false;
	radio = false;
	painted = false;
	tapped = false;
	x = y = w = h = 0;
	bars_h = floor_h = 0;
	infobar_y = -1;
	pic_w = pic_h = 0;
	acc = 0;
}

/* the switch in the settings; its member exists only where the player
   hands out the sound */
static bool barsWanted()
{
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	return g_settings.movieplayer_spectrum != 0;
#else
	return true;
#endif
}

void CAudioView::tapOn(bool on)
{
	tapped = on;
	if (on)
		CAudioSpectrum::getInstance()->attach();
	else
		CAudioSpectrum::getInstance()->detach();
}

void CAudioView::prepare()
{
	std::lock_guard<std::mutex> l(m);
	tapOn(barsWanted());
}

void CAudioView::cancel()
{
	std::lock_guard<std::mutex> l(m);
	if (!active)
		tapOn(false);
}

void CAudioView::start(bool osd_pic)
{
	std::lock_guard<std::mutex> l(m);
	// what web radio left for a tick that did not come yet
	if (!active && painted && areaFree())
		frameBuffer->paintBackgroundBoxRel(x, y, w, h);
	active = true;
	osd_picture = osd_pic;
	painted = false;
	w = 0; // fitted again to the infobar
	buf.clear();
}

void CAudioView::startRadio()
{
	std::lock_guard<std::mutex> l(m);
	active = true;
	osd_picture = false;
	if (!painted) {
		w = 0;
		buf.clear();
	}
	if (!radio)
		g_RCInput->setTick(radioTick, RADIO_FRAME_US);
	radio = true;
}

void CAudioView::pictureToOsd()
{
	std::lock_guard<std::mutex> l(m);
	if (!active || radio)
		return;
	osd_picture = true;
	painted = false;
	buf.clear();
}

void CAudioView::stop()
{
	std::lock_guard<std::mutex> l(m);
	if (!active)
		return;
	tapOn(false);
	active = false;
	if (radio) {
		radio = false;
		return;
	}
	if (osd_picture) {
		// the picture and the bars off the OSD; whatever is up on it goes too
		frameBuffer->paintBackground();
		frameBuffer->blit();
	} else if (painted && areaFree()) {
		frameBuffer->paintBackgroundBoxRel(x, y, w, h);
		frameBuffer->blit();
	}
	painted = false;
}

bool CAudioView::followSwitch()
{
	std::lock_guard<std::mutex> l(m);
	if (!active)
		return false;
	const bool on = barsWanted();
	if (on != tapped)
		tapOn(on);
	// under a window or a plugin the bars stay for now, and go with a later call
	if (!on && painted && frameBuffer->getActive() && areaFree())
		restoreArea();
	return on;
}

/* true: the radio is off. Its bars go, and with them the tick; while a
   window covers part of them, the tick stays and tries again. */
bool CAudioView::endRadio()
{
	std::lock_guard<std::mutex> l(m);
	if (radio)
		return false;
	// the screensaver cleared the OSD when it started
	if (!active && painted && !CScreenSaver::getInstance()->isActive()) {
		if (!areaFree())
			return true;
		frameBuffer->paintBackgroundBoxRel(x, y, w, h);
		frameBuffer->blit();
	}
	if (!active)
		painted = false;
	g_RCInput->setTick(NULL, 0);
	return true;
}

void CAudioView::radioTick()
{
	if (getInstance()->endRadio())
		return;
	// the screensaver has the OSD to itself, transparent or not
	if (CScreenSaver::getInstance()->isActive())
		return;
	if (!getInstance()->followSwitch())
		return;
	uint64_t pts = 0;
	if (CMoviePlayerGui::GetAudioPts(pts))
		getInstance()->paint((int64_t)pts);
}

/* the radio picture, scaled to the OSD and opaque */
bool CAudioView::loadPicture()
{
	int sw = frameBuffer->getScreenWidth(true), sh = frameBuffer->getScreenHeight(true);
	if (!pic.empty() && pic_w == sw && pic_h == sh)
		return true;
	pic.clear();
	std::string name = frameBuffer->getIconPath("mp3.jpg");
	fb_pixel_t *img = name.empty() ? NULL : g_PicViewer->getImage(name, sw, sh);
	if (!img)
		return false;
	pic.assign(img, img + (size_t)sw * sh);
	cs_free_uncached(img);
	for (size_t i = 0; i < pic.size(); i++)
		pic[i] |= 0xff000000;
	pic_w = sw;
	pic_h = sh;
	return true;
}

void CAudioView::fill()
{
	std::lock_guard<std::mutex> l(m);
	if (!active || !osd_picture || !frameBuffer->getActive() || !loadPicture())
		return;
	fb_pixel_t *fb = frameBuffer->getFrameBufferPointer();
	int stride = frameBuffer->getStride() / sizeof(fb_pixel_t);
	bool changed = false;
	for (int j = 0; j < pic_h; j++) {
		fb_pixel_t *d = fb + (size_t)j * stride;
		const fb_pixel_t *s = &pic[(size_t)j * pic_w];
		for (int i = 0; i < pic_w; i++) {
			if (d[i] == 0) {
				d[i] = s[i];
				changed = true;
			}
		}
	}
	if (changed)
		frameBuffer->blit();
}

/* 60 % of the screen's width, the bars 30 % of its height, the floor a
   third of that; in the room above the infobar, half its height below
   the centre */
void CAudioView::calcArea()
{
	int sx = frameBuffer->getScreenX(), sy = frameBuffer->getScreenY();
	int sw = frameBuffer->getScreenWidth(), sh = frameBuffer->getScreenHeight();
	int top = g_InfoViewer ? g_InfoViewer->BoxStartY : 0;
	if (top <= sy)
		top = sy + sh * 3 / 4;
	infobar_y = top;

	w = sw * 60 / 100;
	x = sx + (sw - w) / 2;
	bars_h = sh * 30 / 100;
	floor_h = bars_h / 3;
	int gap = std::max(2, sh / 200);
	h = bars_h + gap + floor_h;
	int room = top - sy;
	if (h > room - 2 * gap) {
		// a tall infobar: everything a bit smaller
		h = std::max(30, room - 2 * gap);
		floor_h = h / 4;
		bars_h = h - floor_h - gap;
	}
	// half its height below the centre, but never on the infobar
	y = sy + (room - h) / 2 + h / 2;
	y = std::max(sy + gap, std::min(y, top - gap - h));
	buf.clear();

	/* the theme's accent, lighter towards the top; the floor the accent
	   fading out downwards */
	acc = COL_MENUCONTENTSELECTED_PLUS_0;
	int ar = (acc >> 16) & 0xff, ag = (acc >> 8) & 0xff, ab = acc & 0xff;
	grad.resize(bars_h);
	for (int j = 0; j < bars_h; j++) {
		float t = bars_h > 1 ? 0.6f * j / (bars_h - 1) : 0;
		int r = ar + (int)((255 - ar) * t), g = ag + (int)((255 - ag) * t), b = ab + (int)((255 - ab) * t);
		grad[j] = 0xff000000 | (r << 16) | (g << 8) | b;
	}
	falpha.resize(floor_h);
	for (int j = 0; j < floor_h; j++) {
		float t = 1.f - (float)j / floor_h;
		falpha[j] = (int)(0.35f * 256 * t * t);
	}
}

/* nothing else on the bars' area: each pixel looked at is transparent, the
   picture's or the bars' as painted last; the first one that is not ends
   the look. Reading the screen's memory is slow on some boxes, so a step
   above 1 reads one pixel in step, in each row one place further right
   than in the row above. What it then finds for certain is a run of step
   foreign pixels, side by side or one below the other, all of them inside
   the area; what has no such run can go unseen. */
bool CAudioView::areaFree(int step)
{
	if (w <= 0 || h <= 0)
		return false;
	const fb_pixel_t *fb = frameBuffer->getFrameBufferPointer();
	int stride = frameBuffer->getStride() / sizeof(fb_pixel_t);
	bool have_buf = buf.size() == (size_t)w * h;
	bool have_pic = osd_picture && !pic.empty();
	for (int j = 0; j < h; j++) {
		const fb_pixel_t *d = fb + (size_t)(y + j) * stride + x;
		const fb_pixel_t *b = have_buf ? &buf[(size_t)j * w] : NULL;
		const fb_pixel_t *p = have_pic ? &pic[(size_t)(y + j) * pic_w + x] : NULL;
		for (int i = j % step; i < w; i += step) {
			fb_pixel_t v = d[i];
			if (v == 0 || (b && v == b[i]) || (p && v == p[i]))
				continue;
			return false;
		}
	}
	return true;
}

/* the picture (or nothing) back where the bars were */
void CAudioView::restoreArea()
{
	if (!painted || w <= 0)
		return;
	painted = false;
	if (!areaFree())
		return;
	if (osd_picture && !pic.empty()) {
		fb_pixel_t *fb = frameBuffer->getFrameBufferPointer();
		int stride = frameBuffer->getStride() / sizeof(fb_pixel_t);
		for (int j = 0; j < h && y + j < pic_h; j++)
			memcpy(fb + (size_t)(y + j) * stride + x, &pic[(size_t)(y + j) * pic_w + x], w * sizeof(fb_pixel_t));
	} else
		frameBuffer->paintBackgroundBoxRel(x, y, w, h);
	frameBuffer->blit();
}

static inline fb_pixel_t blend(fb_pixel_t bg, fb_pixel_t fg, int a)
{
	int r = (((fg >> 16) & 0xff) * a + ((bg >> 16) & 0xff) * (256 - a)) >> 8;
	int g = (((fg >> 8) & 0xff) * a + ((bg >> 8) & 0xff) * (256 - a)) >> 8;
	int b = ((fg & 0xff) * a + (bg & 0xff) * (256 - a)) >> 8;
	return 0xff000000 | (r << 16) | (g << 8) | b;
}

void CAudioView::render(const std::vector<int> &b)
{
	int n = (int)b.size();
	int gap = std::max(1, w * 6 / 1000);
	int bw = (w - (n - 1) * gap) / n;
	int x0 = (w - (n * bw + (n - 1) * gap)) / 2;
	int floor_y = h - floor_h;
	bool on_pic = osd_picture && !pic.empty();
	buf.resize((size_t)w * h);
	// the picture under it all, or nothing over the video plane's
	if (on_pic) {
		for (int j = 0; j < h; j++)
			memcpy(&buf[(size_t)j * w], &pic[(size_t)(y + j) * pic_w + x], w * sizeof(fb_pixel_t));
	} else
		std::fill(buf.begin(), buf.end(), 0);
	fb_pixel_t rgb = acc & 0x00ffffff;
	for (int i = 0; i < n; i++) {
		int v = std::max(2, std::min(100, b[i]));
		int bh = std::max(1, bars_h * v / 100);
		int bx = x0 + i * (bw + gap);
		// the bar, standing on the line between bars and floor
		for (int j = 0; j < bh; j++) {
			fb_pixel_t *p = &buf[(size_t)(bars_h - 1 - j) * w + bx];
			std::fill(p, p + bw, grad[j]);
		}
		// its mirror image on the floor
		int mh = std::min(floor_h, bh);
		for (int j = 0; j < mh; j++) {
			fb_pixel_t *p = &buf[(size_t)(floor_y + j) * w + bx];
			if (on_pic) {
				for (int k = 0; k < bw; k++)
					p[k] = blend(p[k], acc, falpha[j]);
			} else
				std::fill(p, p + bw, ((fb_pixel_t)std::min(255, falpha[j]) << 24) | rgb);
		}
	}
	frameBuffer->blit2FB(buf.data(), w, h, x, y, 0, 0, true);
	frameBuffer->blit();
	painted = true;
}

void CAudioView::paint(int64_t pts)
{
	std::lock_guard<std::mutex> l(m);
	if (!active || !tapped || !frameBuffer->getActive())
		return;
	if (osd_picture && pic.empty())
		return;
	int top = g_InfoViewer ? g_InfoViewer->BoxStartY : 0;
	if (w == 0 || (top > 0 && top != infobar_y)) {
		restoreArea();
		calcArea();
	}
	std::vector<int> b;
	if (pts <= 0 || !CAudioSpectrum::getInstance()->bands(pts, b))
		return;
	/* the bars wait while a window has claimed a part of their area, be it
	   its smallest corner, or areaFree() finds a foreign pixel; the lock
	   keeps another thread from claiming a part before they are painted */
	std::lock_guard<std::recursive_mutex> lock(frameBuffer->overlay_paint_mutex);
	if (frameBuffer->isObscured(x, y, w, h) || !areaFree(AREA_STEP))
		return;
	render(b);
}
