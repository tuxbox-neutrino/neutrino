/*
 * satipsignal.cpp - how well a lent tuner receives, for the device that has it
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, signal of a lend)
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

#include <stdio.h>
#include <time.h>

#include <driver/satip/satipsignal.h>
#include <driver/signalhold.h>
#include <system/set_threadname.h>

namespace satip
{

namespace
{

const unsigned kFull = 65535;
const unsigned kLevelMax = 255;
const unsigned kQualityMax = 15;

// The step out of steps that value reaches on its way to full.
uint8_t stepOf(unsigned value, unsigned steps)
{
	return (uint8_t) ((value * steps + kFull - 1) / kFull);
}

/* The time ms from now, on the clock the gauge waits by. */
struct timespec monotonicIn(int64_t ms)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	t.tv_sec += (time_t) (ms / 1000);
	t.tv_nsec += (long) (ms % 1000) * 1000000L;
	if (t.tv_nsec >= 1000000000L)
	{
		t.tv_sec++;
		t.tv_nsec -= 1000000000L;
	}
	return t;
}

}

Signal signalOf(const Reading &r)
{
	return Signal(true, stepOf(r.strength, kLevelMax), stepOf(r.ratio, kQualityMax));
}

SignalGauge::SignalGauge(ReadFrontend _read, void *_frontend, int64_t _every_ms)
	: read(_read), frontend(_frontend), every_ms(_every_ms), stopping(false), runs(false), value(0)
{
	pthread_mutex_init(&mutex, NULL);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&stopped, &attr);
	pthread_condattr_destroy(&attr);
	if (read == NULL)
		return;
	// The thread inherits the mask: the signals that end the program go to another.
	SignalHold hold;
	runs = pthread_create(&thread, NULL, entry, this) == 0;
	if (!runs)
		printf("[satip] no thread to read the signal of a lent tuner, none is told\n");
}

SignalGauge::~SignalGauge()
{
	if (runs)
	{
		pthread_mutex_lock(&mutex);
		stopping = true;
		pthread_cond_signal(&stopped);
		pthread_mutex_unlock(&mutex);
		pthread_join(thread, NULL);
	}
	pthread_cond_destroy(&stopped);
	pthread_mutex_destroy(&mutex);
}

Signal SignalGauge::last() const
{
	const unsigned v = value;
	return Signal(true, (uint8_t) (v >> 8), (uint8_t) (v & 0xff));
}

void *SignalGauge::entry(void *self)
{
	static_cast<SignalGauge *>(self)->run();
	return NULL;
}

void SignalGauge::run()
{
	set_threadname("n:satipsignal");
	pthread_mutex_lock(&mutex);
	while (!stopping)
	{
		pthread_mutex_unlock(&mutex);
		const Signal s = signalOf(read(frontend));
		value = (unsigned) s.level << 8 | s.quality;
		pthread_mutex_lock(&mutex);
		const struct timespec until = monotonicIn(every_ms);
		while (!stopping && pthread_cond_timedwait(&stopped, &mutex, &until) == 0)
			;
	}
	pthread_mutex_unlock(&mutex);
}

}
