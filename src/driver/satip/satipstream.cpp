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
#include <iterator>
#include <map>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <dmx_hal.h>

#include <driver/satip/satipstream.h>
#include <driver/signalhold.h>
#include <driver/tsgrid.h>
#include <system/set_threadname.h>
#include <zapit/streamhold.h>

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
			   const std::shared_ptr<satip::SenderCount> &_count, satip::ReadFrontend _read)
	: CStreamInstance(stand_in), serial(_serial), demux(_demux), source(-1), rtp_fd(_rtp_fd),
	  rtcp_fd(_rtcp_fd), ssrc(_ssrc), tuned(_tuned),
	  count(_count ? _count : std::make_shared<satip::SenderCount>(satip::kRtcpEveryMs)), read(_read),
	  play(false), state(CStreamManager::LendRuns)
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

/* A full socket buffer drops the packet, and so does every other error. What
   the socket tells of a closed port goes into the count, and the server
   draws its conclusion from there. */
satip::Datagrams::Sent CSatipStream::rtp(const unsigned char *p, size_t n)
{
	return satip::sendPacket(rtp_fd, p, n);
}

satip::Datagrams::Sent CSatipStream::rtcp(const unsigned char *p, size_t n)
{
	return satip::sendPacket(rtcp_fd, p, n);
}

/* Only the state: the demux is closed by run() once the lend has given the
   session's turn to the server, which sends meanwhile. */
void CSatipStream::Ended(CStreamManager::LendState why)
{
	printf("CSatipStream: lend %u on demux %d ends: %s\n", serial, demux,
	       why == CStreamManager::LendRecalled ? "zapit needs its frontend" :
	       why == CStreamManager::LendDisplaced ? "the demux has another input" : "the demux could not be set up");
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

/* Pids join and leave the filter while it runs, so that the others go on
   without a gap. */
bool CSatipStream::Filter(const satip::PidPlan &plan)
{
	if (plan.open || plan.close) {
		delete dmx;
		dmx = NULL;
	}
	if (plan.close)
		return true;
	bool ok = true;
	if (plan.open) {
		dmx = new cDemux(demux);
		ok = openDemux(dmx, kDemuxBuffer) && dmx->pesFilter(satip::kFilterPid);
	}
	for (size_t i = 0; ok && i < plan.remove.size(); ++i)
		satip::RemovePid<cDemux>::call(*dmx, plan.remove[i]);
	for (size_t i = 0; ok && i < plan.add.size(); ++i)
		ok = dmx->addPid(plan.add[i]);
	if (!ok) {
		Ended(CStreamManager::LendFailed);
		return false;
	}
	if (plan.open)
		dmx->Start(true);
	return true;
}

void CSatipStream::run()
{
	printf("CSatipStream::run: lend %u\n", serial);
	set_threadname("n:satipstream");

	/* It sends only while it has the session's turn, which it takes in
	   the sending part of a round in which it plays, with the count to go
	   on from. */
	satip::RtpOut out(*this, ssrc, tuned, satip::wallMinusMonoMs(), count->reportEveryMs());

	/* Its thread ends with this one, or before the hold is dropped: once
	   the lend is stopped or has given the frontend back, nothing reads the
	   frontend for it. */
	std::unique_ptr<const satip::SignalGauge> gauge(new satip::SignalGauge(read, frontend));

	/* The pids the filter was brought to, empty for no filter. */
	std::set<uint16_t> installed;
	bool alive = true;

	while (running) {
		std::set<uint16_t> wanted;
		bool playing;
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
			wanted = want;
			playing = play;
		}
		/* Looked at every round, and so before every change to the
		   filter. A change of the input between this and the driver's
		   next use of it is seen a round later; the frontend stays as it
		   is until the hold is dropped. */
		if (alive && !streamhold::stands(hold_id)) {
			Ended(CStreamManager::LendRecalled);
			alive = false;
		}
		if (alive)
			alive = Sourced();
		if (alive && wanted != installed) {
			const satip::PidPlan plan = satip::pidPlan(installed, wanted,
								   satip::RemovePid<cDemux>::kThere);
			if (!plan.empty()) {
				/* The server sends for the session while the filter is
				   changed, which may take longer than an empty packet
				   may wait. */
				count->lendYield();
				alive = Filter(plan);
				// the last read may have ended in a packet of the demux that is gone
				if (plan.open || plan.close)
					grid = tsgrid::Collector();
			}
			installed = wanted;
		}
		/* A lend that cannot go on leaves the session to the server,
		   sends nothing more and waits for its end. Its demux is closed
		   once the server has the turn, and the frontend given back once
		   nothing of the lend reads it. */
		if (!alive) {
			out.drop();
			count->lendYield();
			delete dmx;
			dmx = NULL;
			gauge.reset();
			streamhold::drop(hold_id);
			usleep(100000);
			continue;
		}
		/* Without a filter there is nothing to read. Playing without the
		   turn, it goes on at once and takes it; otherwise it sleeps
		   until something is due, and without play the longest. */
		if (installed.empty()) {
			const int64_t wait = satip::idleWaitMs(playing, count->lendHasTurn(), satip::monoMs(),
							       out.nextDue(playing));
			if (wait > 0)
				usleep((useconds_t) wait * 1000);
		}

		size_t whole = 0;
		if (!installed.empty()) {
			/* A read need not end on a packet: the part of one it ends
			   in waits at the front of buf. It waits no longer than
			   until something is due. */
			const int64_t wait = satip::waitMs(satip::monoMs(), out.nextDue(playing), satip::kLendWaitMinMs,
							   satip::kLendWaitMaxMs);
			const ssize_t r = dmx->Read(buf + grid.carry(), kReadSize - grid.carry(), (int) wait);
			whole = grid.add(r);
			// An error may come back at once; the next round reads again.
			if (r < 0) {
				const int64_t pause = satip::readErrorWaitMs(playing, count->lendHasTurn(), satip::monoMs(),
									     out.nextDue(playing));
				if (pause > 0)
					usleep((useconds_t) pause * 1000);
			}
		}
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
			/* Taken right before sending: once the lend has the turn,
			   the server sends no more, so nothing that may block lies
			   between. The time is read after it and so is not older
			   than the server's last packet. */
			if (play && !count->lendHasTurn()) {
				bool after_yield = false;
				const satip::RtpCount from = count->takeForLend(after_yield);
				out.resume(from, after_yield);
			}
			const int64_t now = satip::monoMs();
			/* What goes out is of the pids the filter passes and the
			   device wants by now: it may have taken one away since the
			   round began. */
			std::set<uint16_t> gets;
			std::set_intersection(installed.begin(), installed.end(), want.begin(), want.end(),
					      std::inserter(gets, gets.end()));
			out.setPids(gets);
			out.setSignal(gauge->last());
			if (play)
				out.ts(buf, satip::pickPids(buf, whole, gets), now);
			out.tick(now, play);
			// taken only while the lend has the turn
			if (play)
				count->lendSet(out.count());
		}
		if (!installed.empty())
			grid.next(buf);
	}

	printf("CSatipStream::run: exiting lend %u\n", serial);
	// The server sends for the session while the demux is closed.
	out.drop();
	count->lendYield();
	delete dmx;
	dmx = NULL;
	delete [] buf;
	buf = NULL;
}
