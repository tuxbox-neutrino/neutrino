/*
 * satipsignal.h - how well a lent tuner receives, for the device that has it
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
 *
 * A driver may take its time for a reading, above all while it tunes another
 * tuner. The thread of a lend has none to give: the buffer of its demux holds
 * less than a tenth of a second of a full transponder. So the frontend is
 * read on a thread of its own, and the lend takes the last reading.
 */

#ifndef __satipsignal_h__
#define __satipsignal_h__

#include <stdint.h>

#include <pthread.h>

#include <atomic>

#include <driver/satip/satiprtp.h>

namespace satip
{

/* The pause between two readings of a lent frontend. */
const int64_t kSignalEveryMs = 1000;

/* What a frontend reads: the strength and the signal to noise ratio as parts
   of 65535, 0 where it reads none. */
struct Reading
{
	uint16_t strength;
	uint16_t ratio;
	explicit Reading(uint16_t _strength = 0, uint16_t _ratio = 0) : strength(_strength), ratio(_ratio) {}
};

/* Reads the frontend a lend holds. */
typedef Reading (*ReadFrontend)(void *frontend);

/* A reading as a client is told it, with lock: the strength as the level and
   the ratio as the quality, each rounded up, so that a weak signal is not
   told as none. */
Signal signalOf(const Reading &r);

class SignalGauge
{
	public:
		/* Reads frontend by read, at once and then every_ms after each
		   reading. With read NULL, or without a thread, no signal is told. */
		SignalGauge(ReadFrontend read, void *frontend, int64_t every_ms = kSignalEveryMs);
		/* Returns once a reading under way has ended. None begins after. */
		~SignalGauge();

		/* What a client is told by the last reading, with lock. Waits for
		   none. */
		Signal last() const;

	private:
		SignalGauge(const SignalGauge &);
		SignalGauge &operator=(const SignalGauge &);
		static void *entry(void *self);
		void run();

		const ReadFrontend read;
		void *const frontend;
		const int64_t every_ms;
		pthread_mutex_t mutex;
		pthread_cond_t stopped;
		bool stopping;          // under mutex
		bool runs;
		pthread_t thread;
		std::atomic<unsigned> value;    // the level above the eight bits of the quality
};

}

#endif
