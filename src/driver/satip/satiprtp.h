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
 * and RTCP with the line that tells the tuner's state.
 *
 * One clock, monoMs(), serves the server's thread and every lend's: it
 * stamps the RTP packets and the RTP time of the sender reports and sets
 * every time here at which something is due. Times are passed in by the
 * caller; a clock is read only by monoMs(), by wallMinusMonoMs() and by a
 * report of the server, for its time of day.
 *
 * A session has one sender at a time, the one whose turn it is: the server
 * or the lend that serves it. The turn and the count of what was sent are
 * kept together in the session's SenderCount, under one lock, so that the
 * server checks the turn, sends and counts while no lend can take the turn
 * in between. Whoever has the turn sends the session's RTP and RTCP, and no
 * one else does. A lend takes the turn when it plays; it gives it to the
 * server before it changes its filter and when it cannot go on, and wakes
 * the server for it. The server takes it back only where the lend sends
 * nothing more.
 *
 * While a session plays and no data packet goes out, its sender sends an
 * empty RTP packet, the bare header, kRtpEmptyMs after the last packet of
 * the session, whoever sent that: the client sees that the server still
 * sends (SAT>IP asks for one at least every 100 ms). A data packet that
 * waits to be filled goes out in its place. The reports keep one beat per
 * session, whoever sends them, and none is stamped before the session's last
 * report or last packet.
 *
 * A client that ends without a word closes its ports, and its system says so
 * for a packet that finds the RTP port closed. The count keeps the run of
 * these refusals, whoever sent the packets, and portClosed() tells when the
 * client counts as gone.
 */

#ifndef __SATIPRTP_H__
#define __SATIPRTP_H__

#include <stddef.h>
#include <stdint.h>

#include <mutex>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

namespace satip
{

const size_t kTsPacket = 188;
const size_t kRtpHeader = 12;
const size_t kTsPerRtp = 7;
const size_t kRtpMax = kRtpHeader + kTsPerRtp * kTsPacket;
const size_t kRtcpMax = 1400;

/* An RTP packet not yet full goes out after kRtpLingerMs, and at the latest
   when an empty packet would be due. A playing session gets an empty packet
   kRtpEmptyMs after its last packet. RTCP goes out every kRtcpEveryMs where
   the server sets nothing else. */
const int64_t kRtpLingerMs = 100;
const int64_t kRtpEmptyMs = 90;
const int64_t kRtcpEveryMs = 200;

/* When the RTP port of a client counts as closed: after kClosedTimes
   refusals or more in a run whose first and last are kClosedForMs apart. A
   refusal more than kClosedGapMs after the last one begins a new run. A
   system tells of a closed port a few times in one go and then about once a
   second, so it takes about two seconds: a client that opens its port only
   a moment after it asked for the stream is not taken for one that is
   gone. */
const unsigned kClosedTimes = 3;
const int64_t kClosedForMs = 1500;
const int64_t kClosedGapMs = 3000;

/* How long no report goes out once one found the RTCP port of the client
   closed. A system tells of a closed port once a second whichever port the
   packet went to. While only empty packets go out, a report can be the
   first to ask every time, and of the RTP port nothing is ever told. The
   pause leaves all the answers portClosed() needs to the RTP packets. A
   client that did not open its RTCP port misses nothing. The first report
   after the tuner came or went does not wait for its end: the client may
   have opened the port since. */
const int64_t kReportPauseMs = 3500;

/* A time that never comes: nothing is due. */
const int64_t kNoDue = INT64_MAX;

/* How long a lend waits for its demux or sleeps without one, at least and
   at most: at least a millisecond, because a demux asked to wait for no
   time may not wait at all. */
const int64_t kLendWaitMinMs = 1;
const int64_t kLendWaitMaxMs = 100;
/* The longest pause of a lend after a failed read of its demux, which may
   fail again at once. */
const int64_t kLendErrorWaitMs = 10;

/* CLOCK_MONOTONIC in milliseconds. */
int64_t monoMs();

/* What to add to monoMs() for the time of day, in milliseconds. */
int64_t wallMinusMonoMs();

/* How long to wait at now_ms for due_ms: due_ms - now_ms, held between lo_ms
   and cap_ms (0 <= lo_ms <= cap_ms). A time that has passed gives lo_ms,
   kNoDue gives cap_ms. */
int64_t waitMs(int64_t now_ms, int64_t due_ms, int64_t lo_ms, int64_t cap_ms);

/* How long a lend without a filter sleeps: not at all while it plays
   without the turn, which it then takes in the same round; else until
   due_ms, the lend's next due time, between kLendWaitMinMs and
   kLendWaitMaxMs. */
int64_t idleWaitMs(bool play, bool has_turn, int64_t now_ms, int64_t due_ms);

/* How long a lend pauses after a failed read: not at all while it plays
   without the turn, which it then takes in the same round; else until
   due_ms, its next due time, between kLendWaitMinMs and kLendErrorWaitMs. */
int64_t readErrorWaitMs(bool play, bool has_turn, int64_t now_ms, int64_t due_ms);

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

/* What the client is told of the signal: whether the tuner is locked, the
   level up to 255 and the quality up to 15. */
struct Signal
{
	bool    lock;
	uint8_t level;
	uint8_t quality;
	explicit Signal(bool _lock = false, uint8_t _level = 0, uint8_t _quality = 0)
		: lock(_lock), level(_level), quality(_quality)
	{
	}
};

/* ver=1.0;src=<src>;tuner=<fe>,<level>,<lock>,<quality>,<MHz>,<pol>,<msys>,,,,<sr>,;pids=<list> */
std::string sesLine(const Tuned &t, const Signal &s, const std::set<uint16_t> &pids);

/* A sender report, a source description and the application packet "SES1"
   with ses. wall_ms: milliseconds since 1970 for the report. A line too long
   for max loses PIDs from its end. Returns the length, 0 when max holds not
   even the packet without PIDs. */
size_t rtcp(unsigned char *out, size_t max, uint32_t ssrc, int64_t wall_ms, uint32_t ts, uint32_t packets,
	    uint32_t octets, const std::string &ses);

class Datagrams
{
	public:
		/* What became of a packet: the socket took it; it did not,
		   because an earlier one found its port of the client closed; or
		   it did not go out for any other reason. */
		enum Sent { Taken, PortClosed, Lost };

		virtual ~Datagrams() {}
		virtual Sent rtp(const unsigned char *p, size_t n) = 0;
		virtual Sent rtcp(const unsigned char *p, size_t n) = 0;
};

/* Hands a packet to fd, a connected datagram socket, without waiting: one
   that finds no room is lost. */
Datagrams::Sent sendPacket(int fd, const unsigned char *p, size_t n);

/* Where the sender of a session stands: the sequence number of its next
   packet, the packets and bytes of transport stream the socket took, the
   time of the last packet handed to the socket, whether it took that one or
   refused it (last_ms, where any says there was one), the time of its last
   report (report_ms, where reported says one went out in the current beat;
   without, the next report is due at once), the time before which none of
   this beat goes out (report_from_ms), and the run of refusals by a closed
   RTP port: how many, the first and the last (closed, 0 for none,
   closed_from_ms and closed_ms). */
struct RtpCount
{
	uint16_t seq;
	uint32_t packets;
	uint32_t octets;
	int64_t  last_ms;
	bool     any;
	int64_t  report_ms;
	bool     reported;
	int64_t  report_from_ms;
	unsigned closed;
	int64_t  closed_from_ms;
	int64_t  closed_ms;
	RtpCount()
		: seq(0), packets(0), octets(0), last_ms(0), any(false), report_ms(0), reported(false),
		  report_from_ms(INT64_MIN), closed(0), closed_from_ms(0), closed_ms(0)
	{
	}
};

/* Whether the RTP port of the client counts as closed, see kClosedTimes. */
bool portClosed(const RtpCount &c);

/* Sends one RTP packet, the one way every RTP packet goes: packet holds room
   for the header, then payload bytes of transport stream; payload 0 makes an
   empty packet. Its time is t = max(now_ms, c.last_ms), so that no packet is
   stamped before the one before it, whichever sender sent that. The
   sequence number rises in any case: a packet the socket refused leaves a
   gap, as one lost on the way does. packets and octets count only what the
   socket took. last_ms becomes t in any case, so that the next empty packet
   is due kRtpEmptyMs later, after a refusal too. A refusal by a closed port
   goes on with the run of them or begins one, at t. False: refused. */
bool sendRtp(Datagrams &out, RtpCount &c, unsigned char *packet, size_t payload, uint32_t ssrc, int64_t now_ms);

/* The count of the sender of one session and whose turn it is to send, the
   server's or the lend's; the server's at first. It outlives every lend of
   the session. The server's thread and a lend's use it; each call is one
   hold of its lock. */
class SenderCount
{
	public:
		/* report_every_ms: the beat of the session's reports, for the
		   server and for its lends; 0 or less takes kRtcpEveryMs, as a
		   beat of none would make every report due at once. */
		explicit SenderCount(int64_t report_every_ms);

		RtpCount get() const;
		int64_t reportEveryMs() const { return report_every_ms; }
		/* What a yield of a lend calls, with ctx, outside the lock. fn
		   lives longer than every lend of the session. */
		void setWake(void (*fn)(void *), void *ctx);

		/* The turn goes to the lend, with the count to go on from.
		   after_yield: the turn comes back after the lend gave it up
		   itself, and the beat of the reports goes on; otherwise the
		   server had it, and the lend's first report is due at once. */
		RtpCount takeForLend(bool &after_yield);
		/* The lend's count, taken while the lend has the turn and
		   dropped once the turn went back to the server. False: dropped. */
		bool lendSet(const RtpCount &c);
		/* The lend gives the turn to the server and wakes it; nothing
		   where the lend does not have the turn. */
		void lendYield();
		bool lendHasTurn() const;

		/* The turn goes back to the server, called only where the lend
		   sends nothing more. Where the lend had the turn or had given it
		   up for a while, the server's next report is due at once;
		   otherwise, and in a second call, nothing changes. */
		void backToServer();
		/* Where the server has the turn and an empty packet is due, sends
		   one to out by sendRtp(). True: one was due. */
		bool serverEmpty(Datagrams &out, uint32_t ssrc, int64_t now_ms);
		/* Where the server has the turn and a report is due, sends one
		   with line to out. True: one was due. */
		bool serverReport(Datagrams &out, uint32_t ssrc, int64_t now_ms, const std::string &line);
		/* When the server has to send next: now_ms where something is due
		   already, kNoDue while the lend has the turn. */
		int64_t dueOf(int64_t now_ms) const;

	private:
		mutable std::mutex lock;
		RtpCount count;
		const int64_t report_every_ms;
		bool lend_turn;
		/* The server has the turn because the lend gave it up. */
		bool yielded;
		void (*wake)(void *);
		void *wake_ctx;
};

/* What a lend sends: packs whole transport stream packets into RTP packets
   of seven and sends empty packets and RTCP in between, as long as it plays.
   The lend calls it only while it has the session's turn. Times are
   monoMs(); wall_minus_mono_ms is what to add for the time of day, and
   report_every_ms is the session's beat of reports. It counts on from
   start, or from where resume() puts it. */
class RtpOut
{
	public:
		RtpOut(Datagrams &out, uint32_t ssrc, const Tuned &tuned, int64_t wall_minus_mono_ms,
		       int64_t report_every_ms, const RtpCount &start = RtpCount());

		/* The PIDs the device gets from now on, for the line in RTCP. A
		   packet of another one is taken out of the packet being
		   filled. */
		void setPids(const std::set<uint16_t> &pids);
		/* The signal the reports tell from now on; before the first call,
		   a lock and no more. */
		void setSignal(const Signal &s);
		/* n is a multiple of kTsPacket */
		void ts(const unsigned char *p, size_t n, int64_t now_ms);
		/* Sends what is due: a waiting packet once it waited kRtpLingerMs
		   or once an empty packet would be due, else an empty packet when
		   one is due; then RTCP when due. Without play nothing is sent and
		   a waiting packet is dropped. */
		void tick(int64_t now_ms, bool play);
		/* Forgets the packet being filled. Called before a yield: what was
		   read before it does not go out later. */
		void drop();
		/* Goes on from c, as takeForLend() handed it over: the next empty
		   packet is due kRtpEmptyMs after c's last packet, at once where
		   that has passed. after_yield as there: the beat of the reports
		   goes on; otherwise the first report is due at once. */
		void resume(const RtpCount &c, bool after_yield);
		/* When tick() has to send next: the earliest of the waiting
		   packet's linger, the empty packet and the report; INT64_MIN where
		   something is due at once, kNoDue without play. */
		int64_t nextDue(bool play) const;
		RtpCount count() const { return sent; }

	private:
		void flush(int64_t now_ms);

		Datagrams &out;
		uint32_t ssrc;
		Tuned tuned;
		int64_t wall_minus_mono_ms;
		int64_t report_every_ms;
		std::set<uint16_t> pids;
		Signal signal;
		unsigned char buf[kRtpMax];
		size_t fill;            // transport stream packets in buf
		int64_t started_ms;     // when the first of them came
		RtpCount sent;
};

/* The PID the filter of a demux is opened with, and which it passes as long
   as it runs, wanted or not: what a filter was opened with cannot be taken
   out of it, and this one is there on every transponder and small. */
const uint16_t kFilterPid = 0;

/* What brings a demux from the PIDs it has to the PIDs wanted. open: its
   filter is opened, in place of one that runs. close: its filter is closed.
   add and remove: what joins the filter and what leaves it while it runs;
   kFilterPid is in neither. */
struct PidPlan
{
	bool                  open;
	bool                  close;
	std::vector<uint16_t> add;
	std::vector<uint16_t> remove;
	bool empty() const { return !open && !close && add.empty() && remove.empty(); }
};

/* A filter runs while any PID is wanted; installed empty means none does.
   takes_away: whether a PID can be taken out of a filter that runs. Without
   that the filter is opened anew for one that goes, and what the others
   bring meanwhile is lost. */
PidPlan pidPlan(const std::set<uint16_t> &installed, const std::set<uint16_t> &want, bool takes_away);

/* The call that takes a PID out of a running filter, removePid(), of the
   demux class of a HAL. libcoolstream's class has none, and in an older
   libstb-hal it is private: then kThere is false and call() does nothing. */
template <typename Demux>
class RemovePid
{
		template <typename D>
		static auto probe(D *d) -> decltype(d->removePid(0), std::true_type());
		static std::false_type probe(...);

		template <typename D>
		static void call(D &d, uint16_t pid, std::true_type) { d.removePid(pid); }
		template <typename D>
		static void call(D &, uint16_t, std::false_type) {}

	public:
		static const bool kThere = decltype(probe((Demux *) 0))::value;
		static void call(Demux &d, uint16_t pid) { call(d, pid, std::integral_constant<bool, kThere>()); }
};

/* Moves the packets of these PIDs to the front of p, in their order. Answers
   how many bytes they are; n is a multiple of kTsPacket. */
size_t pickPids(unsigned char *p, size_t n, const std::set<uint16_t> &pids);

}

#endif
