/*
 * wiring.cpp - what the MCP endpoint is connected to
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (drain for good, without a lock)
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

#include "httpd/mcp/wiring.h"

#include "httpd/mcp/applynotes.h"
#include "httpd/mcp/callrunner.h"

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

#include <cstddef>

#include <time.h>

namespace httpd
{
namespace mcp
{

namespace
{

OpenThreads::Mutex &wiringLock()
{
	static OpenThreads::Mutex m;
	return m;
}

Wiring &current()
{
	static Wiring w = { NULL, NULL };
	return w;
}

void set(const Wiring &w)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(wiringLock());
	current() = w;
}

/* Milliseconds on the monotonic clock, wide enough for a box that has run for months;
   clock_gettime may be called by a signal handler. */
long long msNow()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long) t.tv_sec * 1000LL + t.tv_nsec / 1000000L;
}

} // namespace

bool install(const Wiring &w)
{
	if (callsEnded())
		return false;
	watchApplyFailures();
	set(w);
	closeCalls(false);
	return true;
}

void uninstall()
{
	const Wiring none = { NULL, NULL };
	set(none);
}

bool installed(Wiring *out)
{
	// The end is marked without this lock, so it is read first and on its own.
	if (callsEnded())
		return false;
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(wiringLock());
	const Wiring &w = current();
	if (w.tools == NULL || w.verify == NULL)
		return false;
	if (out != NULL)
		*out = w;
	return true;
}

/* The end marked in the call runner is what unwires: installed() reads it before the wiring,
   so nothing here needs the lock the wiring is kept under. */
bool drain(unsigned bound_ms)
{
	endCalls();
	const long long start = msNow();
	while (runningCalls() > 0 && msNow() - start < (long long) bound_ms)
	{
		// nanosleep and not usleep: a signal handler may be the caller
		const struct timespec nap = { 0, 10 * 1000000L };
		nanosleep(&nap, NULL);
	}
	return runningCalls() == 0;
}

void holdWiringLockForTest(bool hold)
{
	if (hold)
		wiringLock().lock();
	else
		wiringLock().unlock();
}

} // namespace mcp
} // namespace httpd
