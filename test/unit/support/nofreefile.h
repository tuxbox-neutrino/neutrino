/*
 * nofreefile.h - a process that gets no new descriptor
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 */

#ifndef __test_nofreefile_h__
#define __test_nofreefile_h__

#include "catch.hpp"

#include <pthread.h>
#include <sys/resource.h>
#include <time.h>

/* From lower() to restore() the process gets no new descriptor, whichever it
   closes meanwhile: only the three standard ones are below the limit. What
   is open stays usable; a poll() may look at three descriptors at most. */
class NoFreeFile
{
	public:
		NoFreeFile() : lowered(false) {}

		~NoFreeFile()
		{
			restore();
		}

		void lower()
		{
			REQUIRE(getrlimit(RLIMIT_NOFILE, &was) == 0);
			struct rlimit none = was;
			none.rlim_cur = 3;
			REQUIRE(setrlimit(RLIMIT_NOFILE, &none) == 0);
			lowered = true;
		}

		void restore()
		{
			if (lowered)
				setrlimit(RLIMIT_NOFILE, &was);
			lowered = false;
		}

	private:
		struct rlimit was;
		bool lowered;

		NoFreeFile(const NoFreeFile &);
		NoFreeFile &operator=(const NoFreeFile &);
};

/* The processor time a thread has used so far, in milliseconds. One that
   tries again without a break uses all of the time that passes, one that
   waits next to nothing, however slow the machine is. */
inline long cpuMs(pthread_t thread)
{
	clockid_t clock;
	struct timespec t;
	if (pthread_getcpuclockid(thread, &clock) != 0 || clock_gettime(clock, &t) != 0)
		return -1;
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

inline long nowMs()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

#endif
