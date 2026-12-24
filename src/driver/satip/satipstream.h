/*
 * satipstream.h - a transponder lent to a device on the network, as a stream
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
 *
 * A lend is a stream of the stream server that has no client of that
 * server. Its thread reads the transport stream demux of the frontend zapit
 * holds for it and sends the packets of the wanted pids as RTP, with RTCP in
 * between, over two connected datagram sockets of its own. Which pids, and
 * whether it sends at all, is told from outside and may change while it runs.
 *
 * It sends only while it has its session's turn (satiprtp.h): it takes the
 * turn in a round in which it plays, and sends empty RTP packets where no
 * data comes, also without pids. It gives the turn to the server before it
 * changes its filter, once it cannot go on and when its thread ends, each
 * time before it closes its demux, and the server sends meanwhile. Playing
 * without the turn, it takes it back in the same round, also after a failed
 * read.
 *
 * It looks at every round whether zapit still leaves it the frontend
 * (streamhold::stands). Asked for it, it cannot go on: it closes its demux,
 * ends the readings of the signal and drops the hold, in that order, and
 * waits for its own end.
 *
 * Its RTCP says "lock" for as long as it runs: the frontend locked when the
 * lend was set up. A signal lost since shows in level and quality, which a
 * thread of its own reads off the frontend (satipsignal.h).
 *
 * The thread touches its demux, its hold, its two sockets and the instance's
 * lock, and nothing else of the box.
 */

#ifndef __satipstream_h__
#define __satipstream_h__

#include <memory>
#include <set>
#include <stdint.h>

#include <driver/satip/satiprtp.h>
#include <driver/satip/satipsignal.h>
#include <driver/streamts.h>

class CSatipStream : public CStreamInstance, private satip::Datagrams
{
	public:
		/* stand_in: the channel the stream is entered under. serial: the
		   number the lend is found by. demux: the demux zapit set to the
		   held frontend. The sockets are closed when the lend is deleted.
		   count: where the sender of the session stands and whose turn
		   it is; the lend counts on from it while it has the turn and
		   keeps it up to date. read: reads the held frontend for its
		   signal, NULL for none. */
		CSatipStream(t_channel_id stand_in, uint32_t serial, int demux, int rtp_fd, int rtcp_fd,
			     uint32_t ssrc, const satip::Tuned &tuned,
			     const std::shared_ptr<satip::SenderCount> &count, satip::ReadFrontend read);
		~CSatipStream();

		bool IsLend() const { return true; }
		uint32_t Serial() const { return serial; }
		/* Opens the demux, without a filter. */
		bool Open();

		/* The two calls below find a lend by its number among those that
		   exist, under a lock of their own: they wait for no setup and no
		   stop of the stream server, only for a round of the lend's
		   thread. */

		/* The pids to send and whether to send. Every packet goes out under
		   the lock this takes: once it returns with play false, nothing
		   more is sent. False: no such lend. */
		static bool Update(uint32_t serial, const std::set<uint16_t> &want, bool play);
		/* LendGone: no such lend. */
		static CStreamManager::LendState Status(uint32_t serial);

	private:
		void run();
		Sent rtp(const unsigned char *p, size_t n);
		Sent rtcp(const unsigned char *p, size_t n);
		void Want(const std::set<uint16_t> &want, bool play);
		CStreamManager::LendState State();
		/* Whether the demux still has the input the lend started with. */
		bool Sourced();
		/* Changes the filter of the demux by plan. False once the lend
		   cannot go on; state says why. */
		bool Filter(const satip::PidPlan &plan);
		void Ended(CStreamManager::LendState why);

		uint32_t serial;
		int demux;
		/* The input the demux had when the lend started. Another one later
		   means the box gave the demux to something else. */
		int source;
		int rtp_fd;
		int rtcp_fd;
		uint32_t ssrc;
		satip::Tuned tuned;
		std::shared_ptr<satip::SenderCount> count;
		const satip::ReadFrontend read;
		/* Under mutex. */
		std::set<uint16_t> want;
		bool play;
		CStreamManager::LendState state;
};

#endif
