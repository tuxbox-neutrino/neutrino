/*
 * test_mysystem_local.cpp - my_system returns at once and hands on no
 * descriptor from 3 up
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * With "&" my_system hands the command to a shell that starts it in the
 * background and ends at once, and the call waits for that shell alone:
 * it comes back while the command is still running. The child closes
 * every descriptor from 3 up before it execs, fast also where the soft
 * limit of descriptors is high, and where the kernel has close_range()
 * also those above that limit.
 */

#include "support/catch.hpp"

#include <system/helpers.h>

#include <errno.h>
#include <fcntl.h>
#include <string>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace
{

long long nowMs()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The command the child runs: true when the descriptor is gone, and only
   where /proc/self/fd is there to tell it. */
std::string closedProbe(int fd)
{
	return "test -d /proc/self/fd && test ! -e /proc/self/fd/" + std::to_string(fd);
}

} // anonymous namespace

TEST_CASE("a background call returns before its child is done", "[mysystemlocal]")
{
	const long long began = nowMs();
	int ret = my_system(4, "/bin/sh", "-c", "sleep 2", "&");
	const long long took = nowMs() - began;

	REQUIRE(ret == 0);
	// The child sleeps two seconds; a call that waited for it cannot get
	// under this line. Generous against a loaded host, far under the sleep.
	REQUIRE(took < 1000);
}

TEST_CASE("a call closes the descriptors it would hand on, also under a high limit", "[mysystemlocal]")
{
	/* A descriptor without close-on-exec that the command must not get,
	   on the first free number from 100 up. */
	int fd = open("/dev/null", O_RDONLY);
	REQUIRE(fd >= 0);
	const int high_fd = fcntl(fd, F_DUPFD, 100);
	close(fd);
	REQUIRE(high_fd >= 100);
	const std::string probe = closedProbe(high_fd);

	/* The soft limit as high as the hard one lets it, at most a million:
	   a loop over every descriptor up to it took over a second. */
	struct rlimit old;
	REQUIRE(getrlimit(RLIMIT_NOFILE, &old) == 0);
	struct rlimit high = old;
	const rlim_t cap = 1024 * 1024;
	high.rlim_cur = (old.rlim_max == RLIM_INFINITY || old.rlim_max > cap) ? cap : old.rlim_max;
	const bool raised = high.rlim_cur > old.rlim_cur && setrlimit(RLIMIT_NOFILE, &high) == 0;

	const long long began = nowMs();
	int ret = my_system(3, "/bin/sh", "-c", probe.c_str());
	const long long took = nowMs() - began;

	if (raised)
		setrlimit(RLIMIT_NOFILE, &old);
	close(high_fd);

	REQUIRE(ret == 0);
	REQUIRE(took < 1000);
}

TEST_CASE("a call closes a descriptor above the soft limit as well", "[mysystemlocal]")
{
#if !defined(SYS_close_range)
	WARN("this build has no close_range(): the loop below the soft limit is all there is");
#else
	/* Without close_range() in the kernel, or with the call refused, the
	   loop below the soft limit is all there is. */
	int d = open("/dev/null", O_RDONLY);
	REQUIRE(d >= 0);
	if (syscall(SYS_close_range, (unsigned) d, (unsigned) d, 0U) != 0) {
		const int err = errno;
		close(d);
		WARN(std::string("close_range() is not available here: ") + strerror(err));
		return;
	}

	int fd = open("/dev/null", O_RDONLY);
	REQUIRE(fd >= 0);
	const int high_fd = fcntl(fd, F_DUPFD, 100);
	close(fd);
	REQUIRE(high_fd >= 100);
	const std::string probe = closedProbe(high_fd);

	/* The soft limit down to that descriptor's number: a loop over the
	   descriptors below the limit leaves it open, close_range() does not. */
	struct rlimit old;
	REQUIRE(getrlimit(RLIMIT_NOFILE, &old) == 0);
	struct rlimit low = old;
	low.rlim_cur = high_fd;
	const bool lowered = setrlimit(RLIMIT_NOFILE, &low) == 0;
	int ret = -1;
	if (lowered) {
		ret = my_system(3, "/bin/sh", "-c", probe.c_str());
		setrlimit(RLIMIT_NOFILE, &old);
	}
	close(high_fd);

	REQUIRE(lowered);
	REQUIRE(ret == 0);
#endif
}
