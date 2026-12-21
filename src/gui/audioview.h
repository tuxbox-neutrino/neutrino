/*
 * audioview.h - what the movie player shows while sound alone plays
 *
 * Copyright (C) 2026 NI-Team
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

/* A playback without video gets what radio mode has: the radio picture
   behind everything and the infobar up all the time; above the infobar the
   spectrum of what is heard, 32 bars mirrored on the floor (after evo's
   Spectrum screen). The movie player owns the keys and calls in here.

   The picture is the OSD's, not the video plane's: while libeplayer3 plays
   sound alone the video decoder does not keep a still picture (it shows
   for a few seconds, then the plane goes black; evo draws its backdrop
   itself for the same reason). Whatever leaves the OSD transparent - a
   window closing, the infobar taken down - gets the picture back with the
   next fill(). */

#ifndef __AUDIOVIEW_H__
#define __AUDIOVIEW_H__

#include <stdint.h>
#include <vector>

#include <driver/framebuffer.h>

class CAudioView
{
	public:
		static CAudioView *getInstance();

		/* before a playback starts: the spectrum's tap on, so the analysis
		   sees the file from its start (the player reads far ahead) */
		void prepare();
		/* the playback has video after all: the tap off again */
		void cancel();
		/* sound alone plays: the picture */
		void start();
		/* the playback is over: picture, bars and tap gone */
		void stop();
		bool isActive() const { return active; }

		/* the picture into what is transparent on the OSD */
		void fill();
		/* one frame of the bars for the moment heard (pts, 90 kHz); none
		   while nothing is known for it */
		void paint(int64_t pts);

	private:
		CAudioView();
		bool loadPicture();
		void calcArea();
		void render(const std::vector<int> &b);
		void restoreArea();

		CFrameBuffer *frameBuffer;
		bool active;
		bool painted;
		int x, y, w, h;		// the bars' area: bars and floor
		int bars_h, floor_h;
		int infobar_y;		// the infobar's top the area was fitted to
		std::vector<fb_pixel_t> pic;	// the picture, the OSD's size
		int pic_w, pic_h;
		std::vector<fb_pixel_t> buf;	// the bars' area as painted
		fb_pixel_t acc;		// the theme's accent
		std::vector<fb_pixel_t> grad;	// a bar's colour, bottom to top
		std::vector<int> falpha;	// the floor's opacity, top to bottom
};

#endif
