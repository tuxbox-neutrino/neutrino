/*
 * test_eventaccept.cpp - the GUI loop and an event it cannot take
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 *
 * Without a free descriptor the connection an event comes in on stays in the
 * queue of the event socket, and the socket stays readable. The loop goes on
 * with everything else it waits for. So does a second thread in the loop when
 * the first one took the event.
 */

#include "support/catch.hpp"
#include "support/nofreefile.h"
#include "support/rcfixture.h"

#include <driver/rcinput.h>
#include <eventserver.h>
#include <timerdclient/timerdclient.h>

#include <atomic>
#include <cstring>

#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{

// An event without a body, as a sender leaves it at the event socket.
void sendSleeptimer()
{
	const int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	REQUIRE(s >= 0);
	struct sockaddr_un a;
	memset(&a, 0, sizeof(a));
	a.sun_family = AF_UNIX;
	strncpy(a.sun_path, currentEventSocketPath(), sizeof(a.sun_path) - 1);
	REQUIRE(connect(s, (struct sockaddr *) &a, sizeof(a)) == 0);
	CEventServer::eventHead head;
	head.eventID = CTimerdClient::EVT_SLEEPTIMER;
	head.initiatorID = CEventServer::INITID_TIMERD;
	head.dataSize = 0;
	REQUIRE(write(s, &head, sizeof(head)) == (ssize_t) sizeof(head));
	close(s);
}

neutrino_msg_t next(CRCInput &rc, int wait_ms, neutrino_msg_data_t *data = NULL)
{
	neutrino_msg_t msg = 0;
	neutrino_msg_data_t with = 0;
	rc.getMsg_ms(&msg, &with, wait_ms);
	if (data)
		*data = with;
	return msg;
}

// A thread that waits for one message, next to another one that does.
struct Reader
{
	CRCInput &rc;
	std::atomic<bool> done;
	pthread_t thread;

	explicit Reader(CRCInput &input) : rc(input), done(false)
	{
		REQUIRE(pthread_create(&thread, NULL, &Reader::entry, this) == 0);
	}

	~Reader()
	{
		pthread_join(thread, NULL);
	}

	static void *entry(void *self)
	{
		Reader *r = (Reader *) self;
		next(r->rc, 20);
		r->done = true;
		return NULL;
	}
};

std::atomic<int> ticks(0);

void countTick()
{
	++ticks;
}

} // namespace

TEST_CASE("an event that cannot be taken does not keep the loop busy and comes later", "[rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	sendSleeptimer();

	NoFreeFile files;
	files.lower();
	const long begin = nowMs(), cpu = cpuMs(pthread_self());
	const neutrino_msg_t got = next(rc, 500);
	const long used = cpuMs(pthread_self()) - cpu, took = nowMs() - begin;
	files.restore();

	CHECK(got == CRCInput::RC_timeout);
	CHECK(took >= 495);
	CHECK(used < 100);
	CHECK(next(rc, 5000) == NeutrinoMessages::SLEEPTIMER);
}

TEST_CASE("an event is taken in the same wait once a descriptor is free", "[rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	sendSleeptimer();

	struct Later
	{
		static void *restore(void *files)
		{
			usleep(250 * 1000);
			((NoFreeFile *) files)->restore();
			return NULL;
		}
	};
	NoFreeFile files;
	pthread_t thread;
	files.lower();
	REQUIRE(pthread_create(&thread, NULL, &Later::restore, &files) == 0);
	const neutrino_msg_t got = next(rc, 10000);
	REQUIRE(pthread_join(thread, NULL) == 0);
	CHECK(got == NeutrinoMessages::SLEEPTIMER);
}

TEST_CASE("a message comes through at once while an event cannot be taken", "[rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	sendSleeptimer();

	NoFreeFile files;
	files.lower();
	const long begin = nowMs();
	int came = 0;
	for (int i = 0; i < 20; i++)
		if (rc.postMsg(CRCInput::RC_ok, 0, false) && next(rc, 5000) == CRCInput::RC_ok)
			came++;
	const long took = nowMs() - begin;
	files.restore();

	CHECK(came == 20);
	CHECK(took < 1000);
}

TEST_CASE("a wait ends in time while an event cannot be taken", "[rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	sendSleeptimer();

	NoFreeFile files;
	files.lower();
	const long begin = nowMs();
	int ended = 0;
	for (int i = 0; i < 20; i++)
		if (next(rc, 10) == CRCInput::RC_timeout)
			ended++;
	const long took = nowMs() - begin;
	files.restore();

	CHECK(ended == 20);
	CHECK(took >= 190);
	CHECK(took < 1000);
}

TEST_CASE("timer and tick keep their time while an event cannot be taken", "[rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	sendSleeptimer();
	const long begin = nowMs();
	const int timer = rc.addTimer((uint64_t) 450 * 1000, true);
	ticks = 0;
	rc.setTick(countTick, 30 * 1000);

	NoFreeFile files;
	files.lower();
	neutrino_msg_data_t data = 0;
	const neutrino_msg_t got = next(rc, 10000, &data);
	const long took = nowMs() - begin;
	files.restore();
	rc.setTick(NULL, 0);

	CHECK(got == NeutrinoMessages::EVT_TIMER);
	CHECK((int) data == timer);
	CHECK(took >= 445);
	CHECK(took < 5000);
	CHECK(ticks >= 5);
}

/* An event wakes both threads, and one of them takes it. Whether the other
   gets as far as to try is a matter of microseconds, hence the rounds. Where
   they share one processor it hardly ever does, and the case cannot tell. */
TEST_CASE("a reader whose event another one took ends its wait in time", "[rcinput]")
{
	requireFreeEventSocket();
	CRCInput rc;
	int round = 0, late = 0;
	while (round < 20 && !late) {
		round++;
		Reader one(rc), other(rc);
		usleep(2 * 1000);
		sendSleeptimer();
		const long begin = nowMs();
		while (!(one.done && other.done) && nowMs() - begin < 5000)
			usleep(1000);
		if (!(one.done && other.done)) {
			late++;
			// the next event lets it go
			sendSleeptimer();
		}
	}
	INFO("round " << round);
	CHECK(late == 0);
}
