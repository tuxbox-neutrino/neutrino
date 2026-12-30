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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>
#include <neutrino.h>
#include <driver/abstime.h>
#include <driver/rcinput.h>
#include <driver/slide.h>
#include <system/proc_tools.h>
#include <system/set_threadname.h>

#include <algorithm>
#include <chrono>

#define MAX_HEIGHT 576
#define MAX_WIDTH 720
#define MIN_WIDTH 10			/* the driver refuses a window without a width */

#define SLIDE_SPEED 1000		/* window units per second */
#define FRAME_US 20000			/* a step per frame of a 50 Hz output */
#define PAINT_US 500000			/* the longest a slide in waits for ReleaseSlideIn() */
#define HIDDEN_US 2000000		/* the longest the OSD stays away when nobody hides it */

COSDSlider::COSDSlider(int percent, int mode)
{
	quit = false;
	state = SHOWN;
	slideMode = mode;
	if (mode == MID2SIDE)
		slideMax = MAX_WIDTH - MIN_WIDTH;
	else
		slideMax = MAX_HEIGHT * percent / 100;
	slideValue = 0;
	startValue = 0;
	startTime = 0;
}

COSDSlider::~COSDSlider()
{
	StopSlide();
	{
		std::lock_guard<std::mutex> lock(mutex);
		quit = true;
	}
	cond.notify_all();
	if (worker.joinable())
		worker.join();
}

/* mutex held */
void COSDSlider::setValue(int val)
{
	slideValue = val;

	if (slideMode == MID2SIDE)
	{
		proc_put_hex("/proc/stb/fb/dst_width", MAX_WIDTH - val);
		proc_put_hex("/proc/stb/fb/dst_left", val / 2);
	}
	else
	{
		proc_put_hex("/proc/stb/fb/dst_top", val);
	}

	proc_put_hex("/proc/stb/fb/dst_apply", 1);
}

/* mutex held */
void COSDSlider::start(state_t newstate, int from, uint64_t delay)
{
	state = newstate;
	startValue = from;
	startTime = time_monotonic_us() + delay;
	if (slideValue != from)
		setValue(from);
	if (!worker.joinable())
		worker = std::thread(&COSDSlider::run, this);
	cond.notify_all();
}

void COSDSlider::StartSlideIn()
{
	if (!g_settings.widget_fade)
		return;

	std::lock_guard<std::mutex> lock(mutex);
	/* turned round on the way out: on from there */
	start(SLIDE_IN, (state == SLIDE_OUT) ? slideValue : slideMax, PAINT_US);
}

void COSDSlider::ReleaseSlideIn()
{
	std::lock_guard<std::mutex> lock(mutex);
	if (state == SLIDE_IN)
	{
		startTime = std::min(startTime, time_monotonic_us());
		cond.notify_all();
	}
}

bool COSDSlider::StartSlideOut()
{
	/* no slide out either when sliding is off: the caller hides at once */
	if (!g_settings.widget_fade)
	{
		StopSlide();
		return false;
	}

	std::lock_guard<std::mutex> lock(mutex);
	if (state == SLIDE_OUT || state == HIDDEN)
		return false;

	/* from where the window is, also in the middle of a slide in */
	start(SLIDE_OUT, slideValue, 0);
	return true;
}

void COSDSlider::StopSlide()
{
	std::lock_guard<std::mutex> lock(mutex);
	state = SHOWN;
	if (slideValue != 0)
		setValue(0);
}

bool COSDSlider::SlideInDone()
{
	std::lock_guard<std::mutex> lock(mutex);
	return state == SHOWN;
}

bool COSDSlider::SlideOutDone()
{
	std::lock_guard<std::mutex> lock(mutex);
	return state == HIDDEN;
}

uint32_t COSDSlider::GetSlideTime()
{
	return slideMax * 1000 / SLIDE_SPEED;
}

void COSDSlider::run()
{
	set_threadname("n:osdslider");

	std::unique_lock<std::mutex> lock(mutex);
	while (!quit)
	{
		if (state == SHOWN)
		{
			cond.wait(lock);
			continue;
		}

		uint64_t now = time_monotonic_us();
		if (now < startTime)
		{
			/* slide in, still being painted; or slid out, still to be hidden */
			cond.wait_for(lock, std::chrono::microseconds(startTime - now));
			continue;
		}

		if (state == HIDDEN)
		{
			/* the message got lost: rather an infobar left than no OSD at all */
			state = SHOWN;
			setValue(0);
			continue;
		}

		int way = (int) std::min<uint64_t>((now - startTime) * SLIDE_SPEED / 1000000, slideMax);
		int val = (state == SLIDE_IN) ? std::max(startValue - way, 0) : std::min(startValue + way, slideMax);
		if (val != slideValue)
			setValue(val);

		if (state == SLIDE_IN && val == 0)
		{
			state = SHOWN;
			g_RCInput->postMsg(NeutrinoMessages::EVT_SLIDER, AFTER_SLIDEIN);
		}
		else if (state == SLIDE_OUT && val == slideMax)
		{
			state = HIDDEN;
			startTime = now + HIDDEN_US;
			g_RCInput->postMsg(NeutrinoMessages::EVT_SLIDER, AFTER_SLIDEOUT);
		}
		else
			cond.wait_for(lock, std::chrono::microseconds(FRAME_US));
	}
}
