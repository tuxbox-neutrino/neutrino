/*
 * lockwait.h - a lock waited for only for a time and while a flag holds
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server)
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

#ifndef __lockwait_h__
#define __lockwait_h__

#include <atomic>
#include <stdint.h>
#include <unistd.h>

#include <OpenThreads/Mutex>

#include <driver/abstime.h>

/* Takes a lock for its own lifetime, but waits for it no longer than until
   on the monotonic clock, and not once running is false: for a thread that
   another waits for, where the lock's holder may hold it for long or for
   good. The lock had too late is not had: with running false, or with less
   than need_ms left of the time, it is given back at once. */
class LockWait
{
	public:
		LockWait(OpenThreads::Mutex &m, const std::atomic<bool> &running, int64_t until, int64_t need_ms)
			: mutex(m), held(false)
		{
			while (!(held = mutex.trylock() == 0) && running && time_monotonic_ms() < until)
				usleep(20000);
			if (held && (!running || until - time_monotonic_ms() < need_ms)) {
				mutex.unlock();
				held = false;
			}
		}
		~LockWait()
		{
			if (held)
				mutex.unlock();
		}
		bool Held() const { return held; }

	private:
		LockWait(const LockWait &);
		LockWait &operator=(const LockWait &);
		OpenThreads::Mutex &mutex;
		bool held;
};

#endif
