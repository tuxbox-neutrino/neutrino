/*
 * satipstream.cpp - a transponder lent to a device on the network, as a stream
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, lend)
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

#include <inttypes.h>
#include <stdio.h>

#include <algorithm>
#include <map>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <dmx_hal.h>

#include <driver/abstime.h>
#include <driver/satip/satipstream.h>
#include <driver/signalhold.h>
#include <driver/tsgrid.h>
#include <system/set_threadname.h>

namespace
{

/* The lends that exist, by number. An entry is there from the end of the
   constructor to the beginning of the destructor, which waits here for a
   call that has found the lend. Taken before a lend's own lock, and by the
   destructor under whatever its caller holds; nothing else is taken under
   it. */
OpenThreads::Mutex lends_lock;
std::map<uint32_t, CSatipStream *> lends;

/* lends_lock with the program's shutdown signals held: a thread of the box
   that deletes a lend is not interrupted under the lock by the handler that
   takes the program down and waits for threads that need it. */
class LendsLock
{
	public:
		LendsLock() { lends_lock.lock(); }
		~LendsLock() { lends_lock.unlock(); }

	private:
		// held before the lock is taken and until it is given back
		SignalHold hold;
};

}

CSatipStream::CSatipStream(t_channel_id stand_in, uint32_t _serial, int _demux, int _rtp_fd, int _rtcp_fd,
			   uint32_t _ssrc, const satip::Tuned &_tuned,
			   const std::shared_ptr<satip::SenderCount> &_count)
	: CStreamInstance(stand_in), serial(_serial), demux(_demux), source(-1), rtp_fd(_rtp_fd),
	  rtcp_fd(_rtcp_fd), ssrc(_ssrc), tuned(_tuned),
	  count(_count ? _count : std::make_shared<satip::SenderCount>()), play(false),
	  state(CStreamManager::LendRuns)
{
	printf("CSatipStream:: new lend %u on channel %" PRIx64 ", demux %d\n", serial, stand_in, demux);
	uses_ca = false;
	LendsLock l_lock;
	lends[serial] = this;
}

/* The thread is ended here and not by the base class: it runs this class's
   code and uses its sockets. */
CSatipStream::~CSatipStream()
{
	{
		LendsLock l_lock;
		lends.erase(serial);
	}
	Stop();
	// Left over when the thread never ran.
	delete dmx;
	dmx = NULL;
	if (rtp_fd >= 0)
		close(rtp_fd);
	if (rtcp_fd >= 0)
		close(rtcp_fd);
}

/* The device descrambles what it is lent and needs the packets as received:
   where the demux has a descrambler of its own, it is left out, as for a
   stream without CA. */
static bool openDemux(cDemux *d, int buffer)
{
	if (!d->Open(DMX_TP_CHANNEL, NULL, buffer))
		return false;
#ifdef CS_DMX_HAVE_DESCRAMBLE_CTL
	d->SetDescramble(false);
#endif
	return true;
}

bool CSatipStream::Open()
{
	source = cDemux::GetSource(demux);
	dmx = new cDemux(demux);
	return openDemux(dmx, kDemuxBuffer);
}

void CSatipStream::Want(const std::set<uint16_t> &_want, bool _play)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	want = _want;
	play = _play;
}

CStreamManager::LendState CSatipStream::State()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	return state;
}

bool CSatipStream::Update(uint32_t serial, const std::set<uint16_t> &want, bool play)
{
	LendsLock l_lock;
	std::map<uint32_t, CSatipStream *>::iterator it = lends.find(serial);
	if (it == lends.end())
		return false;
	it->second->Want(want, play);
	return true;
}

CStreamManager::LendState CSatipStream::Status(uint32_t serial)
{
	LendsLock l_lock;
	std::map<uint32_t, CSatipStream *>::iterator it = lends.find(serial);
	return it == lends.end() ? CStreamManager::LendGone : it->second->State();
}

/* A full socket buffer drops the packet, and so does every other error: a
   connected datagram socket reports a peer that is gone only now and then,
   so nothing is concluded from it. */
bool CSatipStream::rtp(const unsigned char *p, size_t n)
{
	return send(rtp_fd, p, n, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t) n;
}

void CSatipStream::rtcp(const unsigned char *p, size_t n)
{
	(void) send(rtcp_fd, p, n, MSG_DONTWAIT | MSG_NOSIGNAL);
}

void CSatipStream::Ended(CStreamManager::LendState why)
{
	printf("CSatipStream: lend %u on demux %d ends: %s\n", serial, demux,
	       why == CStreamManager::LendDisplaced ? "the demux has another input" : "the demux could not be set up");
	delete dmx;
	dmx = NULL;
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	state = why;
}

bool CSatipStream::Sourced()
{
	if (cDemux::GetSource(demux) == source)
		return true;
	Ended(CStreamManager::LendDisplaced);
	return false;
}

/* A pid is added to the running filter; a pid that goes makes the demux
   anew, as does the first one. A filter starts only with a pid a PES filter
   takes; without one the demux stays closed and delivers nothing. */
bool CSatipStream::Filter(std::set<uint16_t> &installed, const std::set<uint16_t> &wanted, bool &anew)
{
	anew = false;
	const satip::PidPlan plan = satip::pidPlan(installed, wanted);
	if (!plan.reopen && plan.add.empty())
		return true;
	if (!plan.reopen) {
		for (size_t i = 0; i < plan.add.size(); ++i) {
			if (!dmx->addPid(plan.add[i])) {
				Ended(CStreamManager::LendFailed);
				return false;
			}
			installed.insert(plan.add[i]);
		}
		return true;
	}

	anew = true;
	delete dmx;
	dmx = NULL;
	installed.clear();
	if (plan.add.empty())
		return true;
	const int anchor = satip::anchorPid(wanted);
	dmx = new cDemux(demux);
	bool ok = openDemux(dmx, kDemuxBuffer) && dmx->pesFilter((unsigned short) anchor);
	for (size_t i = 0; ok && i < plan.add.size(); ++i)
		if (plan.add[i] != anchor)
			ok = dmx->addPid(plan.add[i]);
	if (!ok) {
		Ended(CStreamManager::LendFailed);
		return false;
	}
	dmx->Start(true);
	installed = wanted;
	return true;
}

void CSatipStream::run()
{
	printf("CSatipStream::run: lend %u\n", serial);
	set_threadname("n:satipstream");

	struct timespec wall;
	clock_gettime(CLOCK_REALTIME, &wall);
	const int64_t wall_ms = (int64_t) wall.tv_sec * 1000 + wall.tv_nsec / 1000000;
	satip::RtpOut out(*this, ssrc, tuned, wall_ms - time_monotonic_ms(), count->get());

	/* What the filter is set to, empty for no filter, and what the device
	   was last told it gets. */
	std::set<uint16_t> installed;
	std::set<uint16_t> told;
	bool alive = true;

	while (running) {
		std::set<uint16_t> wanted;
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
			wanted = want;
		}
		/* Looked at every round, and so before every change to the
		   filter. A change of the input between this and the driver's
		   next use of it is seen a round later. */
		if (alive)
			alive = Sourced();
		if (alive && wanted != installed) {
			bool anew = false;
			alive = Filter(installed, wanted, anew);
			if (anew || !alive) {
				/* What came through the old filter is not sent on: the
				   part of a packet the last read ended in, and the RTP
				   packet being filled. */
				grid = tsgrid::Collector();
				out.drop();
			}
		}
		// A lend that cannot go on sends nothing more and waits for its end.
		if (!alive) {
			usleep(100000);
			continue;
		}
		// Without a filter there is nothing to read; RTCP still goes out.
		if (installed.empty())
			usleep(100000);

		size_t whole = 0;
		if (!installed.empty()) {
			/* A read need not end on a packet: the part of one it ends
			   in waits at the front of buf. */
			const ssize_t r = dmx->Read(buf + grid.carry(), kReadSize - grid.carry(), 100);
			whole = grid.add(r);
			// An error may come back at once; the next round reads again.
			if (r < 0)
				usleep(10000);
		}
		const int64_t now = time_monotonic_ms();
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
			if (installed != told) {
				told = installed;
				out.setPids(told);
			}
			/* What was read came through the filter for wanted. Where
			   the device has taken a pid of it away since, it is not
			   sent on, and neither is the RTP packet being filled, which
			   holds what came before; the next round builds the filter
			   anew. */
			const bool current = std::includes(want.begin(), want.end(), wanted.begin(), wanted.end());
			if (!current)
				out.drop();
			else if (whole && play)
				out.ts(buf, whole, now);
			out.tick(now, play);
			count->set(out.count());
		}
		if (!installed.empty())
			grid.next(buf);
	}

	printf("CSatipStream::run: exiting lend %u\n", serial);
	delete dmx;
	dmx = NULL;
	delete [] buf;
	buf = NULL;
}
