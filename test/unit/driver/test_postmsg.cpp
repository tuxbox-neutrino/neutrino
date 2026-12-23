/*
 * test_postmsg.cpp - tests for posting a message to the GUI
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (tests)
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

#include "support/catch.hpp"
#include "support/rcfixture.h"

#include <config.h>
#include <global.h>
#include <driver/abstime.h>
#include <driver/shutdown_count.h>
#include <timerd/timermanager.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <new>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

/* rcinput.cpp reaches these from paths this test never runs. Linking the
 * translation units that define them would pull in the whole application. */
SNeutrinoSettings g_settings;
SglobalInfo g_info;
bool checkLongPress(uint32_t) { return false; }
CTimerManager *CTimerManager::getInstance() { return NULL; }
void CTimerManager::cancelShutdownOnWakeup() {}
SHTDCNT::SHTDCNT() {}
SHTDCNT::~SHTDCNT() {}
SHTDCNT *SHTDCNT::getInstance() { static SHTDCNT one; return &one; }
void SHTDCNT::resetSleepTimer() {}

// Reachable from the other test files, see fakes.h.
long test_array_deletes = 0;

/* Array new is the only allocation form a message payload uses, so replacing
 * it here counts the release without disturbing the rest of the suite. */
void *operator new[](size_t n)
{
	void *p = malloc(n ? n : 1);
	if (p == NULL)
		throw std::bad_alloc();
	return p;
}

void operator delete[](void *p) throw()
{
	if (p != NULL)
		test_array_deletes++;
	free(p);
}

namespace
{

/* Moves the socket every CRCInput in this binary binds off the path a second
 * run of it, or a running box, would already hold. Set once for the whole
 * process rather than per case: every case here shares one and the same
 * number to tell it apart with, and Catch runs them all after every static in
 * the binary has already been constructed, this one included. Restored on
 * the way out so nothing is left in /tmp for the run after. */
struct EventSocketPathGuard
{
	std::string path;

	EventSocketPathGuard() : path(std::string(NEUTRINO_UDS_NAME) + "." + std::to_string(getpid()))
	{
		setEventSocketPathForTest(path.c_str());
	}

	~EventSocketPathGuard()
	{
		setEventSocketPathForTest(NEUTRINO_UDS_NAME);
		unlink(path.c_str());
	}
};

EventSocketPathGuard event_socket_path_guard;

} // namespace

TEST_CASE("two suites do not share one socket", "[harness]")
{
	REQUIRE(std::string(currentEventSocketPath()) != std::string(NEUTRINO_UDS_NAME));
	REQUIRE(std::string(currentEventSocketPath()).find(std::to_string(getpid()))
	        != std::string::npos);
}

TEST_CASE("postMsg hands the message and its payload to the named queue", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	unsigned char *low = new unsigned char[8];
	unsigned char *high = new unsigned char[8];
	REQUIRE(rc.postMsg(NeutrinoMessages::EVT_ZAP_SUB_FAILED, (neutrino_msg_data_t) low, false));
	REQUIRE(rc.postMsg(NeutrinoMessages::EVT_ZAP_FAILED, (neutrino_msg_data_t) high, true));

	// the high queue is served first, so the order of arrival names the queue each post took
	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_ZAP_FAILED);
	REQUIRE(gotdata == (neutrino_msg_data_t) high);

	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_ZAP_SUB_FAILED);
	REQUIRE(gotdata == (neutrino_msg_data_t) low);

	delete[] high;
	delete[] low;
}

TEST_CASE("postMsg reports a refused message and frees its payload", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	const long filled = fillQueue(rc, true);
	REQUIRE(filled > 0);
	REQUIRE(filled < 1000000);

	// the low queue is untouched, so a post that names it still fits
	unsigned char *kept = new unsigned char[8];
	long before = test_array_deletes;
	bool taken = rc.postMsg(NeutrinoMessages::EVT_ZAP_FAILED, (neutrino_msg_data_t) kept, false);
	long delta = test_array_deletes - before;
	REQUIRE(taken);
	REQUIRE(delta == 0);

	unsigned char *dropped = new unsigned char[8];
	before = test_array_deletes;
	taken = rc.postMsg(NeutrinoMessages::EVT_ZAP_FAILED, (neutrino_msg_data_t) dropped);
	delta = test_array_deletes - before;
	REQUIRE_FALSE(taken);
	REQUIRE(delta == 1);

	unsigned char *foreign = new unsigned char[8];
	before = test_array_deletes;
	taken = rc.postMsg(NeutrinoMessages::SHOW_INFOBAR, (neutrino_msg_data_t) foreign);
	delta = test_array_deletes - before;
	REQUIRE_FALSE(taken);
	REQUIRE(delta == 0);

	delete[] foreign;
	delete[] kept;
}

TEST_CASE("a full low queue does not refuse a high priority message", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	const long filled = fillQueue(rc, false);
	REQUIRE(filled > 0);
	REQUIRE(filled < 1000000);
	REQUIRE(rc.postMsg(NeutrinoMessages::SHOW_INFOBAR, 0, true));
}

TEST_CASE("the range the queue frees for is the number the tree writes out", "[rcinput]")
{
	/* Six places still write this interval as CRCInput::RC_WithData + 0x10000000 rather
	   than reading the name below, so moving the name would split the tree rather than
	   move it, in a rule whose two halves disagreeing means a payload freed twice or by
	   nobody. Stated here once, against the numbers themselves. */
	/* Read into locals first. The class declares its constants in the class body and
	   defines none of them out of line, so binding one to a reference does not link. */
	const neutrino_msg_t first = CRCInput::RC_WithData;
	const neutrino_msg_t past_last = CRCInput::RC_WithDataEnd;

	REQUIRE(first == 0xA0000000UL);
	REQUIRE(past_last == 0xB0000000UL);
	REQUIRE(past_last == first + 0x10000000UL);
}

TEST_CASE("the queue releases a refused payload at the edges of its own range", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	// A refusal is the only answer that releases anything, so the queue has to
	// be turning everything away before any of this can be seen.
	const long filled = fillQueue(rc, true);
	REQUIRE(filled > 0);
	REQUIRE(filled < 1000000);

	/* Both numbers come from the two names the queue's own condition is
	   written with, so nothing about the range is stated a second time here.
	   What is checked is that rule at both of its edges: the layer above asks
	   the same question to decide whether to release a refused payload, and a
	   rule nobody measures at its edges is one that can be narrowed without
	   anything noticing. */
	struct edge { neutrino_msg_t msg; long released; };
	const edge edges[] = {
		{ CRCInput::RC_WithData - 1,     0 },
		{ CRCInput::RC_WithData,         1 },
		{ CRCInput::RC_WithDataEnd - 1,  1 },
		{ CRCInput::RC_WithDataEnd,      0 }
	};

	for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++)
	{
		unsigned char *block = new unsigned char[8];
		const long before = test_array_deletes;
		const bool taken = rc.postMsg(edges[i].msg, (neutrino_msg_data_t) block);
		const long released = test_array_deletes - before;

		// Measured first, so that whatever the queue left behind is ours to
		// release whether the checks below hold or not.
		if (released == 0)
			delete[] block;

		INFO("edge " << i << ", message " << edges[i].msg);
		REQUIRE_FALSE(taken);
		REQUIRE(released == edges[i].released);
	}
}

namespace
{

/* Two threads wait for messages at the same time, and messages numbered from 1
 * are posted one by one. Returns the numbers both were handed and those left
 * over, in order; 0 stands for a message nobody posted. */
std::vector<long> numbersReadByTwo(CRCInput &rc, bool priority, int count)
{
	std::atomic<bool> stop(false);
	std::vector<long> got[2];
	std::thread readers[2];
	for (int r = 0; r < 2; r++)
		readers[r] = std::thread([&rc, &stop, &got, r]() {
			while (!stop) {
				neutrino_msg_t msg = 0;
				neutrino_msg_data_t data = 0;
				rc.getMsg_ms(&msg, &data, 20);
				if (msg != CRCInput::RC_timeout)
					got[r].push_back(msg == NeutrinoMessages::SHOW_INFOBAR ? (long) data : 0);
			}
		});
	for (int i = 1; i <= count; i++) {
		usleep(1000);
		rc.postMsg(NeutrinoMessages::SHOW_INFOBAR, (neutrino_msg_data_t) i, priority);
	}
	stop = true;
	for (int r = 0; r < 2; r++)
		readers[r].join();

	std::vector<long> all(got[0]);
	all.insert(all.end(), got[1].begin(), got[1].end());
	for (;;) {
		neutrino_msg_t msg = 0;
		neutrino_msg_data_t data = 0;
		rc.getMsg_ms(&msg, &data, 0);
		if (msg == CRCInput::RC_timeout)
			break;
		all.push_back(msg == NeutrinoMessages::SHOW_INFOBAR ? (long) data : 0);
	}
	std::sort(all.begin(), all.end());
	return all;
}

} // namespace

/* A message wakes both threads, and one of them takes it. Whether the other one
 * gets as far as to read is a matter of microseconds, hence the number of them.
 * Where they share one processor it hardly ever does, and the case cannot tell. */
TEST_CASE("a posted message reaches one of two readers and the other one gets none", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	std::vector<long> posted;
	for (int i = 1; i <= 200; i++)
		posted.push_back(i);
	CHECK(numbersReadByTwo(rc, true, 200) == posted);
	CHECK(numbersReadByTwo(rc, false, 200) == posted);
}

/* The late one goes back to its wait: it is not told that its time is up before
 * it is. Here, too, it takes a processor for each to see. */
TEST_CASE("a reader whose message another one took waits until its time is up", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	int early = 0;
	for (int round = 0; round < 30; round++) {
		bool ended_early[2] = { false, false };
		std::thread readers[2];
		for (int r = 0; r < 2; r++)
			readers[r] = std::thread([&rc, &ended_early, r]() {
				neutrino_msg_t msg = 0;
				neutrino_msg_data_t data = 0;
				const uint64_t begin = time_monotonic_us();
				rc.getMsg_ms(&msg, &data, 40);
				ended_early[r] = msg == CRCInput::RC_timeout && time_monotonic_us() - begin < 39 * 1000;
			});
		usleep(10 * 1000);
		rc.postMsg(NeutrinoMessages::SHOW_INFOBAR, 0, round % 2 == 0);
		for (int r = 0; r < 2; r++) {
			readers[r].join();
			early += ended_early[r];
		}
	}
	CHECK(early == 0);
}

TEST_CASE("a message put first comes before the high priority queue", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	REQUIRE(rc.postMsg(NeutrinoMessages::EVT_ZAP_FAILED, 0, true));
	rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, 0);

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 1;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_ON);
	REQUIRE(gotdata == 0);

	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_ZAP_FAILED);
}

TEST_CASE("messages put first come in the order they were put", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, 1);
	rc.postMsgFirst(NeutrinoMessages::SHUTDOWN, 2);
	rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, 3);

	const struct { neutrino_msg_t msg; neutrino_msg_data_t data; } want[] = {
		{ NeutrinoMessages::STANDBY_ON, 1 }, { NeutrinoMessages::SHUTDOWN, 2 }, { NeutrinoMessages::STANDBY_ON, 3 }
	};
	for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++)
	{
		neutrino_msg_t got = 0;
		neutrino_msg_data_t gotdata = 0;
		rc.getMsg_ms(&got, &gotdata, 0);
		INFO("message " << i);
		REQUIRE(got == want[i].msg);
		REQUIRE(gotdata == want[i].data);
	}

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == CRCInput::RC_timeout);
}

TEST_CASE("firstPending tells whether a message put first waits to be read", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	REQUIRE_FALSE(rc.firstPending());
	REQUIRE(rc.postMsg(NeutrinoMessages::EVT_ZAP_FAILED, 0, true));
	REQUIRE_FALSE(rc.firstPending());
	rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, 0);
	rc.postMsgFirst(NeutrinoMessages::STANDBY_OFF, 0);
	REQUIRE(rc.firstPending());

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_ON);
	REQUIRE(rc.firstPending());
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_OFF);
	REQUIRE_FALSE(rc.firstPending());
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_ZAP_FAILED);
	REQUIRE_FALSE(rc.firstPending());
}

TEST_CASE("a message put first arrives while both queues are full", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	REQUIRE(fillQueue(rc, true) > 0);
	REQUIRE(fillQueue(rc, false) > 0);
	rc.postMsgFirst(NeutrinoMessages::SHUTDOWN, 0);

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::SHUTDOWN);
}

TEST_CASE("a message put first hands its payload over unchanged", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	unsigned char *payload = new unsigned char[8];
	const long before = test_array_deletes;
	rc.postMsgFirst(NeutrinoMessages::EVT_START_PLUGIN, (neutrino_msg_data_t) payload);

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_START_PLUGIN);
	REQUIRE(gotdata == (neutrino_msg_data_t) payload);
	REQUIRE(test_array_deletes == before);

	delete[] payload;
}

TEST_CASE("a message put first comes before a timer that ran out", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	const int timer = rc.addTimer(1000, true);
	REQUIRE(timer > 0);
	usleep(20 * 1000);
	rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, 0);

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_ON);

	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_TIMER);
	REQUIRE(gotdata == (neutrino_msg_data_t) timer);
}

TEST_CASE("an unread payload put first is released with the queue", "[rcinput]")
{
	requireFreeEventSocket();

	unsigned char *payload = new unsigned char[8];
	const long before = test_array_deletes;
	{
		CRCInput rc;
		rc.postMsgFirst(NeutrinoMessages::EVT_START_PLUGIN, (neutrino_msg_data_t) payload);
	}
	REQUIRE(test_array_deletes - before == 1);
}

TEST_CASE("the data of an unread message without a payload stays with its owner", "[rcinput]")
{
	requireFreeEventSocket();

	/* STANDBY_ON carries a pointer to a static string when the TV set sent it,
	   which nothing may release. */
	static char cec[] = "cec";
	const long before = test_array_deletes;
	{
		CRCInput rc;
		rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, (neutrino_msg_data_t) cec);
	}
	REQUIRE(test_array_deletes == before);
}

TEST_CASE("a message handed back comes before those put first", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	REQUIRE(rc.postMsg(NeutrinoMessages::EVT_ZAP_FAILED, 0, true));
	rc.postMsgFirst(NeutrinoMessages::STANDBY_ON, 1);
	rc.postMsgFirst(NeutrinoMessages::STANDBY_OFF, 2);

	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_ON);
	rc.putMsgBack(got, gotdata);

	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_ON);
	REQUIRE(gotdata == 1);
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::STANDBY_OFF);
	REQUIRE(gotdata == 2);
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == NeutrinoMessages::EVT_ZAP_FAILED);
	rc.getMsg_ms(&got, &gotdata, 0);
	REQUIRE(got == CRCInput::RC_timeout);
}

TEST_CASE("an unread payload handed back is released with the queue", "[rcinput]")
{
	requireFreeEventSocket();

	unsigned char *payload = new unsigned char[8];
	const long before = test_array_deletes;
	{
		CRCInput rc;
		rc.putMsgBack(NeutrinoMessages::EVT_START_PLUGIN, (neutrino_msg_data_t) payload);
	}
	REQUIRE(test_array_deletes - before == 1);
}

namespace
{

std::atomic<int> ticks(0);
CRCInput *tick_input = NULL;

void countTick()
{
	ticks++;
}

void slowTick()
{
	ticks++;
	usleep(30 * 1000);
}

void lastTick()
{
	ticks++;
	tick_input->setTick(NULL, 0);
}

/* How long a wait took that no message ended, in ms; -1 for one that a
 * message did end. */
long idleWait(CRCInput &rc, int timeout_ms)
{
	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	const int64_t begin = time_monotonic_ms();
	rc.getMsg_ms(&got, &gotdata, timeout_ms);
	return got == CRCInput::RC_timeout ? (long)(time_monotonic_ms() - begin) : -1;
}

} // namespace

TEST_CASE("a tick runs while a reader waits and leaves its timeout alone", "[rcinput][tick]")
{
	requireFreeEventSocket();

	CRCInput rc;

	ticks = 0;
	rc.setTick(countTick, 10 * 1000);
	const long waited = idleWait(rc, 200);
	REQUIRE(waited >= 199);
	REQUIRE(waited < 1000);
	REQUIRE(ticks >= 2);
	REQUIRE(ticks <= 20);

	// a reader that does not wait gets no tick
	usleep(20 * 1000);
	const int before = ticks;
	REQUIRE(idleWait(rc, 0) >= 0);
	REQUIRE(ticks == before);

	rc.setTick(NULL, 0);
	REQUIRE(idleWait(rc, 50) >= 49);
	REQUIRE(ticks == before);
}

TEST_CASE("a tick that takes longer than its interval does not keep the timeout away", "[rcinput][tick]")
{
	requireFreeEventSocket();

	CRCInput rc;

	ticks = 0;
	rc.setTick(slowTick, 1000);
	const long waited = idleWait(rc, 200);
	REQUIRE(waited >= 199);
	REQUIRE(waited < 1000);
	REQUIRE(ticks >= 1);
	rc.setTick(NULL, 0);
}

TEST_CASE("a timer removed meanwhile does not begin the wait anew", "[rcinput]")
{
	requireFreeEventSocket();

	CRCInput rc;

	uint32_t timer = rc.addTimer(300 * 1000, true);
	std::thread remover([&rc, &timer]() {
		usleep(100 * 1000);
		rc.killTimer(timer);
	});
	const long waited = idleWait(rc, 500);
	remover.join();
	REQUIRE(waited >= 499);
	REQUIRE(waited < 750);
}

TEST_CASE("a tick may end itself", "[rcinput][tick]")
{
	requireFreeEventSocket();

	CRCInput rc;

	ticks = 0;
	tick_input = &rc;
	rc.setTick(lastTick, 5 * 1000);
	REQUIRE(idleWait(rc, 100) >= 99);
	REQUIRE(ticks == 1);
	tick_input = NULL;
}

TEST_CASE("timers and messages come through beside a tick", "[rcinput][tick]")
{
	requireFreeEventSocket();

	CRCInput rc;

	ticks = 0;
	rc.setTick(countTick, 10 * 1000);
	const int timer = rc.addTimer(100 * 1000, true);
	neutrino_msg_t got = 0;
	neutrino_msg_data_t gotdata = 0;
	rc.getMsg_ms(&got, &gotdata, 5000);
	REQUIRE(got == NeutrinoMessages::EVT_TIMER);
	REQUIRE(gotdata == (neutrino_msg_data_t) timer);
	REQUIRE(ticks >= 1);

	REQUIRE(rc.postMsg(NeutrinoMessages::STANDBY_ON, 7, false));
	rc.getMsg_ms(&got, &gotdata, 5000);
	REQUIRE(got == NeutrinoMessages::STANDBY_ON);
	REQUIRE(gotdata == 7);
	rc.setTick(NULL, 0);
}
