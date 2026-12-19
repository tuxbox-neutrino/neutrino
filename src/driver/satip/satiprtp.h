/*
 * satiprtp.h - RTP and RTCP packets of a SAT>IP stream
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, RTP)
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
 * Builds the packets a SAT>IP client reads: transport stream packets in RTP,
 * and RTCP with the line that tells the tuner's state. The clock comes from
 * the caller. Plain code over bytes: no I/O, no global state.
 */

#ifndef __SATIPRTP_H__
#define __SATIPRTP_H__

#include <stddef.h>
#include <stdint.h>

#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace satip
{

const size_t kTsPacket = 188;
const size_t kRtpHeader = 12;
const size_t kTsPerRtp = 7;
const size_t kRtpMax = kRtpHeader + kTsPerRtp * kTsPacket;
const size_t kRtcpMax = 1400;

/* An RTP packet not yet full goes out after kRtpLingerMs; RTCP goes out
   every kRtcpEveryMs. */
const int64_t kRtpLingerMs = 100;
const int64_t kRtcpEveryMs = 200;

/* 12 bytes: version 2, payload type 33 (MPEG-2 transport stream). */
size_t rtpHeader(unsigned char *out, uint16_t seq, uint32_t ts, uint32_t ssrc);

/* The RTP clock, 90 kHz, at a time in milliseconds. */
uint32_t rtpClock(int64_t ms);

/* What a stream is tuned to, as the client is told. fe counts from 1. */
struct Tuned
{
	int      src;
	int      fe;
	bool     s2;
	uint32_t freq_khz;
	uint32_t sr_ksym;
	uint8_t  pol;
};

/* ver=1.0;src=<src>;tuner=<fe>,<level>,<lock>,<quality>,<MHz>,<pol>,<msys>,,,,<sr>,;pids=<list>
   Level and quality are not measured and always 0. */
std::string sesLine(const Tuned &t, bool lock, const std::set<uint16_t> &pids);

/* A sender report, a source description and the application packet "SES1"
   with ses. wall_ms: milliseconds since 1970 for the report. A line too long
   for max loses PIDs from its end. Returns the length, 0 when max holds not
   even the packet without PIDs. */
size_t rtcp(unsigned char *out, size_t max, uint32_t ssrc, int64_t wall_ms, uint32_t ts, uint32_t packets,
	    uint32_t octets, const std::string &ses);

class Datagrams
{
	public:
		virtual ~Datagrams() {}
		/* False: the datagram did not go out. */
		virtual bool rtp(const unsigned char *p, size_t n) = 0;
		virtual void rtcp(const unsigned char *p, size_t n) = 0;
};

/* Where a sender stands: the sequence number of its next packet, and the
   packets and bytes of transport stream it has sent. */
struct RtpCount
{
	uint16_t seq;
	uint32_t packets;
	uint32_t octets;
	RtpCount() : seq(0), packets(0), octets(0) {}
};

/* The count of the sender of one session. It outlives the RtpOut that
   counts: the next one of the session goes on from it, and another thread
   may read it. */
class SenderCount
{
	public:
		RtpCount get() const
		{
			std::lock_guard<std::mutex> hold(lock);
			return count;
		}
		void set(const RtpCount &c)
		{
			std::lock_guard<std::mutex> hold(lock);
			count = c;
		}

	private:
		mutable std::mutex lock;
		RtpCount count;
};

/* Packs whole transport stream packets into RTP packets of seven and sends
   RTCP in between. Times are a monotonic clock in milliseconds;
   wall_minus_mono_ms is what to add to it for the time of day. It counts on
   from start. */
class RtpOut
{
	public:
		RtpOut(Datagrams &out, uint32_t ssrc, const Tuned &tuned, int64_t wall_minus_mono_ms,
		       const RtpCount &start = RtpCount());

		/* for the line in RTCP */
		void setPids(const std::set<uint16_t> &pids);
		/* n is a multiple of kTsPacket */
		void ts(const unsigned char *p, size_t n, int64_t now_ms);
		/* Sends a packet that waited kRtpLingerMs, and RTCP when due.
		   Without play nothing is sent and a waiting packet is dropped. */
		void tick(int64_t now_ms, bool play);
		/* Forgets the packet being filled. */
		void drop();
		RtpCount count() const { return sent; }

	private:
		void flush(int64_t now_ms);

		Datagrams &out;
		uint32_t ssrc;
		Tuned tuned;
		int64_t wall_minus_mono_ms;
		std::set<uint16_t> pids;
		unsigned char buf[kRtpMax];
		size_t fill;            // transport stream packets in buf
		int64_t started_ms;     // when the first of them came
		RtpCount sent;
		bool rtcp_sent;
		int64_t rtcp_ms;
};

/* How a demux gets from the PIDs it has to the PIDs wanted. reopen: it is
   closed and, when add is not empty, opened again with add, the whole wanted
   set. Otherwise add holds the PIDs to add to the running filter. */
struct PidPlan
{
	bool                  reopen;
	std::vector<uint16_t> add;
};

/* installed empty means no filter runs. A filter starts only with a PID
   that anchorPid accepts; PIDs are added to a running filter, and any
   removal builds it anew. */
PidPlan pidPlan(const std::set<uint16_t> &installed, const std::set<uint16_t> &want);

/* The PID to open a filter with: the lowest one a PES filter takes (not 2
   to 15, below 0x1fff), -1 when there is none. */
int anchorPid(const std::set<uint16_t> &pids);

}

#endif
