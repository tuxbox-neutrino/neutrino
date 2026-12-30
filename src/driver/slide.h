/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2022 TangoCash

	License: GPLv2

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef __slide_f__
#define __slide_f__

#include <inttypes.h>
#include <condition_variable>
#include <mutex>
#include <thread>

/*
 * Slides the whole OSD in and out by the output window of the framebuffer.
 *
 * The window is moved by a thread of its own and by the time passed, not by
 * timers of the message loop: whatever the loop does meanwhile (another window
 * that swallows the timers, a slow handler), a slide always gets to its end.
 * The end is told by EVT_SLIDER.
 */
class COSDSlider
{
	private:
		enum state_t
		{
			SHOWN,		/* window full, nothing to do */
			SLIDE_IN,
			SLIDE_OUT,
			HIDDEN		/* slid out, the caller has to hide and call StopSlide() */
		};

		std::thread worker;
		std::mutex mutex;
		std::condition_variable cond;
		bool quit;

		state_t state;
		int slideMode;
		int slideMax;
		int slideValue;		/* where the window is: 0 = full, slideMax = out */
		int startValue;		/* where the running slide began */
		uint64_t startTime;	/* when it began, SLIDE_IN: may lie ahead, see StartSlideIn() */

		void setValue(int val);
		void start(state_t newstate, int from, uint64_t delay);
		void run();

	public:
		COSDSlider(int percent = 100, int mode = BOTTOM2TOP);
		virtual ~COSDSlider();

		/* takes the OSD away, it slides in once it is painted: ReleaseSlideIn() */
		void StartSlideIn();
		void ReleaseSlideIn();
		/* true: slide out started, AFTER_SLIDEOUT follows */
		bool StartSlideOut();
		/* back to the full window at once */
		void StopSlide();
		/* for EVT_SLIDER: a message may be left over from an earlier slide */
		bool SlideInDone();
		bool SlideOutDone();
		/* the longest a slide takes, ms */
		uint32_t GetSlideTime();

		/* data of EVT_SLIDER */
		enum
		{
			AFTER_SLIDEIN   = 2,
			AFTER_SLIDEOUT  = 4
		};

		enum
		{
			MID2SIDE,
			BOTTOM2TOP
		};
};
#endif
