/*
 * test_netdevice.cpp - the device of a tuner that another box lends
 *
 * Copyright (C) 2026 Tuxbox-Project (network tuner, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <zapit/fenetwork.h>
#include <zapit/netdevice.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <sys/resource.h>
#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

using fenetwork::NetDevice;
using fenetwork::NetState;

namespace
{

// The driver of the cases: what it says of a device, and how often it is asked.
std::atomic<bool> away(false);
std::atomic<int>  asked(0);

bool isAway(int)
{
	asked++;
	return away;
}

bool alwaysAway(int)
{
	return true;
}

/* The device is the end of a pipe that is written to: at the other end it
   shows when the last file of it is closed, as the driver sees it. */
struct Pipe
{
	int reads, device;

	Pipe()
	{
		int p[2];
		REQUIRE(pipe2(p, O_NONBLOCK | O_CLOEXEC) == 0);
		reads = p[0];
		device = p[1];
		away = false;
		asked = 0;
	}
	~Pipe() { close(reads); }
	bool isClosed() const
	{
		char c;
		const ssize_t n = read(reads, &c, 1);
		REQUIRE((n == 0 || (n < 0 && errno == EAGAIN)));
		return n == 0;
	}
};

bool isOpen(int fd)
{
	return fcntl(fd, F_GETFD) != -1;
}

bool isNull(int fd)
{
	struct stat is, null;
	REQUIRE(fstat(fd, &is) == 0);
	REQUIRE(stat("/dev/null", &null) == 0);
	return S_ISCHR(is.st_mode) && is.st_rdev == null.st_rdev;
}

} // namespace

TEST_CASE("netdevice: a frontend the driver takes away is closed, and its number stays taken", "[zapit][netdevice]")
{
	Pipe p;
	NetDevice d(isAway);
	CHECK_FALSE(d.gone());
	d.opened(p.device);
	CHECK_FALSE(d.closeIfGone());
	CHECK(asked == 1);
	CHECK_FALSE(d.gone());
	CHECK_FALSE(p.isClosed());

	away = true;
	CHECK(d.closeIfGone());
	CHECK(d.gone());
	CHECK(p.isClosed());
	REQUIRE(isOpen(p.device));
	CHECK(isNull(p.device));
	CHECK(fcntl(p.device, F_GETFD) == FD_CLOEXEC);

	// It is said once, and nobody is asked about /dev/null.
	CHECK(asked == 2);
	CHECK_FALSE(d.closeIfGone());
	CHECK(asked == 2);

	// The frontend closes what it opened, and opens the next one.
	d.close();
	CHECK_FALSE(isOpen(p.device));
	CHECK(d.gone());
	Pipe next;
	d.opened(next.device);
	CHECK_FALSE(d.gone());
	CHECK_FALSE(d.closeIfGone());
	CHECK(asked == 1);
	d.close();
	CHECK(next.isClosed());
}

TEST_CASE("netdevice: one that is not there is gone, one that is closed is not", "[zapit][netdevice]")
{
	Pipe p;
	NetDevice d(isAway);
	d.opened(p.device);
	d.close();
	CHECK(p.isClosed());
	CHECK_FALSE(isOpen(p.device));
	CHECK_FALSE(d.gone());
	// Nor is it asked for while it is closed.
	away = true;
	CHECK_FALSE(d.closeIfGone());
	CHECK(asked == 0);
	CHECK_FALSE(d.gone());

	d.opened(-1);
	CHECK(d.gone());
	CHECK_FALSE(d.closeIfGone());
	CHECK(asked == 0);
	d.close();
	CHECK(d.gone());

	Pipe back;
	d.opened(back.device);
	CHECK_FALSE(d.gone());
	d.close();
	CHECK(back.isClosed());
}

TEST_CASE("netdevice: where no file is free, the device is closed at the next look", "[zapit][netdevice]")
{
	Pipe p;
	NetDevice d(isAway);
	d.opened(p.device);
	away = true;

	struct rlimit all, none;
	REQUIRE(getrlimit(RLIMIT_NOFILE, &all) == 0);
	const int free = dup(p.reads);
	REQUIRE(free >= 0);
	close(free);
	none = all;
	none.rlim_cur = free;
	REQUIRE(setrlimit(RLIMIT_NOFILE, &none) == 0);
	const bool closed = d.closeIfGone();
	REQUIRE(setrlimit(RLIMIT_NOFILE, &all) == 0);
	CHECK_FALSE(closed);
	CHECK_FALSE(d.gone());
	CHECK_FALSE(p.isClosed());

	CHECK(d.closeIfGone());
	CHECK(d.gone());
	CHECK(p.isClosed());
	d.close();
}

TEST_CASE("netdevice: only a driver that says so has taken a frontend away", "[zapit][netdevice]")
{
	Pipe p;
	CHECK_FALSE(NetDevice::taken(p.device));
	CHECK_FALSE(NetDevice::taken(-1));
	NetDevice d;
	d.opened(p.device);
	CHECK_FALSE(d.closeIfGone());
	CHECK_FALSE(p.isClosed());
	d.close();
	CHECK(p.isClosed());
}

/* The number of a device its frontend has closed is free for any file. One
   thread opens and closes devices, and right after that a file which gets the
   number, while the other finds every device taken away. */
TEST_CASE("netdevice: no other file is closed in place of the device", "[zapit][netdevice]")
{
	NetDevice d(alwaysAway);
	std::atomic<bool> begun(false), stop(false);
	std::thread looks([&]() {
		begun = true;
		while (!stop)
			d.closeIfGone();
	});
	while (!begun)
		std::this_thread::yield();
	int wrong = 0, met = 0;
	// On a busy machine it takes more rounds until both meet at a device.
	for (int i = 0; i < 3000 || (met == 0 && i < 300000); ++i) {
		int p[2];
		if (pipe2(p, O_CLOEXEC) < 0)
			break;
		d.opened(p[1]);
		std::this_thread::yield();
		met += d.gone();
		d.close();
		const int other = dup(p[0]);
		std::this_thread::yield();
		struct stat is, was;
		if (other != p[1] || fstat(other, &is) || fstat(p[0], &was) || is.st_ino != was.st_ino)
			wrong++;
		if (other != p[1])
			close(p[1]);
		close(other);
		close(p[0]);
	}
	stop = true;
	looks.join();
	CHECK(wrong == 0);
	CHECK(met > 0);
}

namespace
{

/* How many threads ask the driver at the same moment, and the most there ever
   were. A question takes a while, so that others come meanwhile. */
std::atomic<int> asking(0), most(0);

bool asksDriver(int)
{
	const int now = ++asking;
	int seen = most;
	while (now > seen && !most.compare_exchange_weak(seen, now))
	{
	}
	usleep(200);
	asking--;
	return false;
}

bool termHeld()
{
	sigset_t now;
	REQUIRE(pthread_sigmask(SIG_SETMASK, NULL, &now) == 0);
	return sigismember(&now, SIGTERM) == 1;
}

} // namespace

TEST_CASE("netdevice: one thread at a time asks the driver of a network tuner", "[zapit][netdevice]")
{
	Pipe p;
	NetDevice d(asksDriver);
	d.opened(p.device);
	asking = 0;
	most = 0;
	std::vector<std::thread> threads;
	for (int i = 0; i < 4; ++i)
		threads.push_back(std::thread([&]() {
			for (int j = 0; j < 50; ++j)
			{
				NetDevice::Turn turn(&d);
				asksDriver(p.device);
			}
		}));
	for (int j = 0; j < 50; ++j)
		CHECK_FALSE(d.closeIfGone());
	for (size_t i = 0; i < threads.size(); ++i)
		threads[i].join();
	CHECK(most == 1);
	d.close();

	// A tuner of the box itself has no device here: its threads do not wait for each other.
	NetDevice::Turn first(NULL);
	NetDevice::Turn second(NULL);
	CHECK_FALSE(termHeld());
}

TEST_CASE("netdevice: the device is closed whoever has the turn to ask", "[zapit][netdevice]")
{
	Pipe p;
	NetDevice d(isAway);
	d.opened(p.device);
	std::promise<void> done;
	std::future<void> closed = done.get_future();
	std::thread closes;
	bool in_time;
	{
		NetDevice::Turn turn(&d);
		closes = std::thread([&]() {
			d.close();
			done.set_value();
		});
		in_time = closed.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
	}
	closes.join();
	CHECK(in_time);
	CHECK(p.isClosed());
}

TEST_CASE("netdevice: a turn holds the signals back that end the program, and leaves errno alone", "[zapit][netdevice]")
{
	Pipe p;
	NetDevice d(isAway);
	d.opened(p.device);
	REQUIRE_FALSE(termHeld());
	{
		NetDevice::Turn turn(&d);
		CHECK(termHeld());
		errno = ENODEV;
	}
	CHECK(errno == ENODEV);
	CHECK_FALSE(termHeld());
	d.close();
}

TEST_CASE("netdevice: a network tuner is of use while its box answers and its frontend is there", "[zapit][netdevice]")
{
	Pipe p;
	NetState s(isAway);
	// Before it is opened for the first time too, as nothing is known yet.
	CHECK(s.usable());
	s.device.opened(p.device);
	CHECK(s.usable());
	s.reachable = false;
	CHECK_FALSE(s.usable());
	s.reachable = true;
	CHECK(s.usable());
	away = true;
	CHECK(s.device.closeIfGone());
	CHECK_FALSE(s.usable());
	s.device.close();
	CHECK_FALSE(s.usable());
	s.reachable = false;
	CHECK_FALSE(s.usable());
}

namespace
{

// Demux classes by whether they can tie a source to its frontend anew.
struct RenewingDemux
{
	static std::vector<int> renewed;
	static bool RenewSource(int source)
	{
		renewed.push_back(source);
		return true;
	}
};
std::vector<int> RenewingDemux::renewed;

struct BareDemux
{
};

} // namespace

TEST_CASE("netdevice: the demux is tied to the frontend anew where the library offers that", "[zapit][netdevice]")
{
	RenewingDemux::renewed.clear();
	CHECK(bool(fenetwork::RenewSource<RenewingDemux>::kThere));
	fenetwork::RenewSource<RenewingDemux>::call(1);
	CHECK(RenewingDemux::renewed == std::vector<int>({ 1 }));

	CHECK_FALSE(bool(fenetwork::RenewSource<BareDemux>::kThere));
	fenetwork::RenewSource<BareDemux>::call(1);
}
