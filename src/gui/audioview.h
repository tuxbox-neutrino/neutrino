/*
 * audioview.h - what the movie player shows while sound alone plays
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

/* A playback without video gets what radio mode has: the radio picture
   behind everything and the infobar up all the time; above the infobar the
   spectrum of what is heard, 32 bars mirrored on the floor (after evo's
   Spectrum screen). The movie player owns the keys and calls in here.

   The picture is the video plane's when it was shown before the player
   took the video decoder over (an audio file, as radio mode does it for
   web radio); the bars then stand on the transparent OSD. Shown beside
   the running player the plane goes black after a few seconds, so sound
   alone found only after the start gets the picture on the OSD instead:
   whatever leaves the OSD transparent - a window closing, the infobar
   taken down - gets it back with the next fill().

   Web radio in radio mode keeps the radio picture on the video plane;
   there the bars stand on the transparent OSD, painted on the tick of
   CRCInput while the radio plays in the background and the box waits for
   a key.

   The bars are only painted while their area is theirs: no window has
   claimed a part of it (CFrameBuffer::isObscured()), and the pixels looked
   at are transparent, the picture's or what the bars painted last. Else
   they wait. Before each picture of the bars that is one pixel in eight,
   which finds for certain a run of eight foreign pixels, side by side or
   one below the other, inside the area; what has neither a claim nor such
   a run can be painted over. Where the bars alone are taken away, each
   pixel above the infobar is looked at, up to the first that is not theirs.

   When the infobar moves, the bars get a new area above it. The old one and
   its pixels are kept until the bars could be taken off there, and until
   then nothing is painted: a window that covers them brings them back when
   it closes.

   The setting movieplayer_spectrum switches the bars off, picture and
   infobar stay. Without the bars the tap is off as well, so the sound is
   neither decoded a second time nor analysed. */

#ifndef __AUDIOVIEW_H__
#define __AUDIOVIEW_H__

#include <stdint.h>
#include <mutex>
#include <vector>

#include <driver/framebuffer.h>

class CAudioView
{
	public:
		static CAudioView *getInstance();

		/* before a playback starts: the spectrum's tap on, so the analysis
		   sees the file from its start (the player reads far ahead); off
		   where the bars are switched off */
		void prepare();
		/* the playback has video after all: the tap off again */
		void cancel();
		/* sound alone plays in the movie player; osd_pic: the picture on
		   the OSD (the video plane has none) */
		void start(bool osd_pic);
		/* web radio plays in the background: the bars on a tick */
		void startRadio();
		/* the video plane lost its picture (the screensaver takes it
		   away): on the OSD from now on */
		void pictureToOsd();
		/* the playback is over: picture, bars and tap gone; from either
		   the GUI or the background player's thread. Web radio's bars and
		   the tick go on a later tick, in the thread that paints; so do
		   the bars of a file while a window covers them. */
		void stop();

		/* takes over a change of the switch while the playback runs: the
		   tap on or off, and bars still painted go once no window covers
		   them; true: the bars are wanted. To be called from the thread
		   that paints. */
		bool followSwitch();
		/* the picture into what is transparent on the OSD */
		void fill();
		/* one frame of the bars for the moment heard (pts, 90 kHz); none
		   while nothing is known for it */
		void paint(int64_t pts);

	private:
		CAudioView();
		bool loadPicture();
		bool onPicture();
		bool otherScreen();
		bool otherPlace();
		int infobarTop();
		void calcArea();
		void tapOn(bool on);
		bool areaFree(int rows, int step = 1);
		static void radioTick();
		bool endRadio();
		void render(const std::vector<int> &b);
		bool restoreArea();

		CFrameBuffer *frameBuffer;
		std::mutex m;
		bool active;
		bool osd_picture;	// the movie player's: the picture on the OSD
		bool radio;		// web radio's bars, on the tick
		bool painted;
		bool tapped;		// the tap is on, there may be bars
		int x, y, w, h;		// the bars' area: bars and floor
		int bars_h, floor_h;
		int infobar_y;		// the infobar's top the area was fitted to
		int screen_w, screen_h;	// the resolution it was fitted to
		int place_x, place_y, place_w, place_h;	// the OSD position
		std::vector<fb_pixel_t> pic;	// the picture, the OSD's size
		int pic_w, pic_h;
		std::vector<fb_pixel_t> buf;	// the bars' area as painted
		fb_pixel_t acc;		// the theme's accent
		std::vector<fb_pixel_t> grad;	// a bar's colour, bottom to top
		std::vector<int> falpha;	// the floor's opacity, top to bottom
};

#endif
