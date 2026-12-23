/*
 * satiprtp.cpp - RTP and RTCP packets of a SAT>IP stream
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
 */

#include "satiprtp.h"

#include <errno.h>
#include <sys/socket.h>
#include <time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace satip
{

namespace
{

const unsigned char kRtpVersion = 0x80;
const unsigned char kPayloadMp2t = 33;
const unsigned char kRtcpSr = 200;
const unsigned char kRtcpSdes = 202;
const unsigned char kRtcpApp = 204;
const char kCname[] = "neutrino";
/* seconds from 1900 to 1970 */
const uint64_t kNtpEpoch = 2208988800ULL;

void put16(unsigned char *p, uint16_t v)
{
	p[0] = (unsigned char) (v >> 8);
	p[1] = (unsigned char) v;
}

void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char) (v >> 24);
	p[1] = (unsigned char) (v >> 16);
	p[2] = (unsigned char) (v >> 8);
	p[3] = (unsigned char) v;
}

size_t padded(size_t n)
{
	return (n + 3) & ~(size_t) 3;
}

std::string megahertz(uint32_t khz)
{
	char s[24];
	if (khz % 1000 == 0)
		snprintf(s, sizeof(s), "%u", khz / 1000);
	else
	{
		snprintf(s, sizeof(s), "%u.%03u", khz / 1000, khz % 1000);
		size_t n = strlen(s);
		while (s[n - 1] == '0')
			s[--n] = 0;
	}
	return s;
}

}

size_t rtpHeader(unsigned char *out, uint16_t seq, uint32_t ts, uint32_t ssrc)
{
	out[0] = kRtpVersion;
	out[1] = kPayloadMp2t;
	put16(out + 2, seq);
	put32(out + 4, ts);
	put32(out + 8, ssrc);
	return kRtpHeader;
}

uint32_t rtpClock(int64_t ms)
{
	return (uint32_t) ((uint64_t) ms * 90);
}

std::string sesLine(const Tuned &t, const Signal &s, const std::set<uint16_t> &pids)
{
	static const char pol[] = { 'h', 'v', 'l', 'r' };
	char head[160];
	snprintf(head, sizeof(head), "ver=1.0;src=%d;tuner=%d,%u,%d,%u,%s,%c,%s,,,,%u,;pids=", t.src, t.fe,
		 (unsigned) s.level, s.lock ? 1 : 0, (unsigned) s.quality, megahertz(t.freq_khz).c_str(),
		 pol[t.pol & 3], t.s2 ? "dvbs2" : "dvbs", t.sr_ksym);
	std::string line(head);
	for (std::set<uint16_t>::const_iterator it = pids.begin(); it != pids.end(); ++it)
	{
		char pid[8];
		snprintf(pid, sizeof(pid), it == pids.begin() ? "%u" : ",%u", (unsigned) *it);
		line += pid;
	}
	return line;
}

size_t rtcp(unsigned char *out, size_t max, uint32_t ssrc, int64_t wall_ms, uint32_t ts, uint32_t packets,
	    uint32_t octets, const std::string &ses)
{
	const size_t sr = 28;
	const size_t sdes = 8 + padded(2 + (sizeof(kCname) - 1) + 1);
	const size_t app = 16;

	/* A line that does not fit ends before the PID that would cross max. */
	std::string line = ses;
	if (sr + sdes + app > max)
		return 0;
	const size_t room = (max - sr - sdes - app) & ~(size_t) 3;
	if (line.size() > room)
	{
		const size_t list = line.find(";pids=");
		const size_t keep = list == std::string::npos ? 0 : list + 6;
		size_t cut = line.rfind(',', room);
		if (cut == std::string::npos || cut < keep)
			cut = keep;
		if (cut > room)
			return 0;
		line.resize(cut);
	}

	unsigned char *p = out;

	p[0] = kRtpVersion;
	p[1] = kRtcpSr;
	put16(p + 2, (uint16_t) (sr / 4 - 1));
	put32(p + 4, ssrc);
	const uint64_t wall = wall_ms < 0 ? 0 : (uint64_t) wall_ms;
	put32(p + 8, (uint32_t) (wall / 1000 + kNtpEpoch));
	put32(p + 12, (uint32_t) (((wall % 1000) << 32) / 1000));
	put32(p + 16, ts);
	put32(p + 20, packets);
	put32(p + 24, octets);
	p += sr;

	memset(p, 0, sdes);
	p[0] = kRtpVersion | 1;
	p[1] = kRtcpSdes;
	put16(p + 2, (uint16_t) (sdes / 4 - 1));
	put32(p + 4, ssrc);
	p[8] = 1;
	p[9] = (unsigned char) (sizeof(kCname) - 1);
	memcpy(p + 10, kCname, sizeof(kCname) - 1);
	p += sdes;

	const size_t text = padded(line.size());
	memset(p, 0, app + text);
	p[0] = kRtpVersion;
	p[1] = kRtcpApp;
	put16(p + 2, (uint16_t) ((app + text) / 4 - 1));
	put32(p + 4, ssrc);
	memcpy(p + 8, "SES1", 4);
	put16(p + 14, (uint16_t) line.size());
	memcpy(p + 16, line.data(), line.size());
	p += app + text;

	return (size_t) (p - out);
}

namespace
{

/* When the next empty packet is due; at_once where none went out yet. */
int64_t emptyDue(const RtpCount &c, int64_t at_once)
{
	return c.any ? c.last_ms + kRtpEmptyMs : at_once;
}

/* When the next report is due; at_once where none went out in the current
   beat. Not before the pause behind a refused one is over. */
int64_t reportDue(const RtpCount &c, int64_t every_ms, int64_t at_once)
{
	return std::max(c.reported ? c.report_ms + every_ms : at_once, c.report_from_ms);
}

/* A new beat of the reports. Its first one says that the tuner came or went
   and is due at once, whatever became of the one before: the client may have
   opened its port since. */
void newBeat(RtpCount &c)
{
	c.reported = false;
	c.report_from_ms = INT64_MIN;
}

/* A report of where c stands, at t = the latest of now_ms, the session's
   last report and its last packet, so that a sender whose clock reading is
   older than what another sender sent last does not report back in time.
   Its time of day and its RTP time are both of t, and the beat goes on from
   t. */
void sendReport(Datagrams &out, RtpCount &c, uint32_t ssrc, int64_t now_ms, int64_t wall_minus_mono_ms,
		const std::string &line)
{
	int64_t t = std::max(now_ms, c.report_ms);
	if (c.any)
		t = std::max(t, c.last_ms);
	unsigned char packet[kRtcpMax];
	const size_t n = rtcp(packet, sizeof(packet), ssrc, t + wall_minus_mono_ms, rtpClock(t), c.packets, c.octets,
			      line);
	if (n > 0 && out.rtcp(packet, n) == Datagrams::PortClosed)
		c.report_from_ms = t + kReportPauseMs;
	c.reported = true;
	c.report_ms = t;
}

int64_t clockMs(clockid_t which)
{
	struct timespec t;
	clock_gettime(which, &t);
	return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

}

int64_t monoMs()
{
	return clockMs(CLOCK_MONOTONIC);
}

int64_t wallMinusMonoMs()
{
	return clockMs(CLOCK_REALTIME) - monoMs();
}

int64_t waitMs(int64_t now_ms, int64_t due_ms, int64_t lo_ms, int64_t cap_ms)
{
	if (due_ms <= now_ms)
		return lo_ms;
	// positive, and without overflow for any two times, kNoDue included
	const uint64_t left = (uint64_t) due_ms - (uint64_t) now_ms;
	if (left >= (uint64_t) cap_ms)
		return cap_ms;
	return (int64_t) left < lo_ms ? lo_ms : (int64_t) left;
}

int64_t idleWaitMs(bool play, bool has_turn, int64_t now_ms, int64_t due_ms)
{
	if (play && !has_turn)
		return 0;
	return waitMs(now_ms, due_ms, kLendWaitMinMs, kLendWaitMaxMs);
}

int64_t readErrorWaitMs(bool play, bool has_turn, int64_t now_ms, int64_t due_ms)
{
	if (play && !has_turn)
		return 0;
	return waitMs(now_ms, due_ms, kLendWaitMinMs, kLendErrorWaitMs);
}

Datagrams::Sent sendPacket(int fd, const unsigned char *p, size_t n)
{
	const ssize_t r = send(fd, p, n, MSG_DONTWAIT | MSG_NOSIGNAL);
	if (r == (ssize_t) n)
		return Datagrams::Taken;
	return r < 0 && errno == ECONNREFUSED ? Datagrams::PortClosed : Datagrams::Lost;
}

bool portClosed(const RtpCount &c)
{
	return c.closed >= kClosedTimes && c.closed_ms - c.closed_from_ms >= kClosedForMs;
}

bool sendRtp(Datagrams &out, RtpCount &c, unsigned char *packet, size_t payload, uint32_t ssrc, int64_t now_ms)
{
	const int64_t t = c.any && c.last_ms > now_ms ? c.last_ms : now_ms;
	rtpHeader(packet, c.seq++, rtpClock(t), ssrc);
	const Datagrams::Sent sent = out.rtp(packet, kRtpHeader + payload);
	if (sent == Datagrams::Taken)
	{
		++c.packets;
		c.octets += (uint32_t) payload;
	}
	else if (sent == Datagrams::PortClosed)
	{
		if (c.closed == 0 || t - c.closed_ms > kClosedGapMs)
		{
			c.closed = 0;
			c.closed_from_ms = t;
		}
		++c.closed;
		c.closed_ms = t;
	}
	c.last_ms = t;
	c.any = true;
	return sent == Datagrams::Taken;
}

SenderCount::SenderCount(int64_t _report_every_ms)
	: report_every_ms(_report_every_ms > 0 ? _report_every_ms : kRtcpEveryMs), lend_turn(false), yielded(false),
	  wake(NULL), wake_ctx(NULL)
{
}

RtpCount SenderCount::get() const
{
	std::lock_guard<std::mutex> hold(lock);
	return count;
}

void SenderCount::setWake(void (*fn)(void *), void *ctx)
{
	std::lock_guard<std::mutex> hold(lock);
	wake = fn;
	wake_ctx = ctx;
}

RtpCount SenderCount::takeForLend(bool &after_yield)
{
	std::lock_guard<std::mutex> hold(lock);
	after_yield = yielded;
	yielded = false;
	lend_turn = true;
	return count;
}

bool SenderCount::lendSet(const RtpCount &c)
{
	std::lock_guard<std::mutex> hold(lock);
	if (!lend_turn)
		return false;
	count = c;
	return true;
}

void SenderCount::lendYield()
{
	void (*fn)(void *) = NULL;
	void *ctx = NULL;
	{
		std::lock_guard<std::mutex> hold(lock);
		if (!lend_turn)
			return;
		lend_turn = false;
		yielded = true;
		fn = wake;
		ctx = wake_ctx;
	}
	// what the server does when woken may look at the count
	if (fn)
		fn(ctx);
}

bool SenderCount::lendHasTurn() const
{
	std::lock_guard<std::mutex> hold(lock);
	return lend_turn;
}

void SenderCount::backToServer()
{
	std::lock_guard<std::mutex> hold(lock);
	/* The client last heard of the lend, or of a turn the lend gave up
	   for a while: the server tells it at once how things stand. */
	if (lend_turn || yielded)
		newBeat(count);
	lend_turn = false;
	yielded = false;
}

bool SenderCount::serverEmpty(Datagrams &out, uint32_t ssrc, int64_t now_ms)
{
	std::lock_guard<std::mutex> hold(lock);
	if (lend_turn || now_ms < emptyDue(count, now_ms))
		return false;
	unsigned char head[kRtpHeader];
	(void) sendRtp(out, count, head, 0, ssrc, now_ms);
	return true;
}

bool SenderCount::serverReport(Datagrams &out, uint32_t ssrc, int64_t now_ms, const std::string &line)
{
	std::lock_guard<std::mutex> hold(lock);
	if (lend_turn || now_ms < reportDue(count, report_every_ms, now_ms))
		return false;
	sendReport(out, count, ssrc, now_ms, wallMinusMonoMs(), line);
	return true;
}

int64_t SenderCount::dueOf(int64_t now_ms) const
{
	std::lock_guard<std::mutex> hold(lock);
	if (lend_turn)
		return kNoDue;
	const int64_t due = std::min(emptyDue(count, now_ms), reportDue(count, report_every_ms, now_ms));
	return due < now_ms ? now_ms : due;
}

RtpOut::RtpOut(Datagrams &_out, uint32_t _ssrc, const Tuned &_tuned, int64_t _wall_minus_mono_ms,
	       int64_t _report_every_ms, const RtpCount &start)
	: out(_out), ssrc(_ssrc), tuned(_tuned), wall_minus_mono_ms(_wall_minus_mono_ms),
	  report_every_ms(_report_every_ms), signal(true), fill(0), started_ms(0), sent(start)
{
}

void RtpOut::setPids(const std::set<uint16_t> &_pids)
{
	if (_pids == pids)
		return;
	pids = _pids;
	fill = pickPids(buf + kRtpHeader, fill * kTsPacket, pids) / kTsPacket;
}

void RtpOut::setSignal(const Signal &s)
{
	signal = s;
}

void RtpOut::flush(int64_t now_ms)
{
	if (fill == 0)
		return;
	(void) sendRtp(out, sent, buf, fill * kTsPacket, ssrc, now_ms);
	fill = 0;
}

void RtpOut::ts(const unsigned char *p, size_t n, int64_t now_ms)
{
	for (size_t at = 0; at + kTsPacket <= n; at += kTsPacket)
	{
		if (fill == 0)
			started_ms = now_ms;
		memcpy(buf + kRtpHeader + fill * kTsPacket, p + at, kTsPacket);
		if (++fill == kTsPerRtp)
			flush(now_ms);
	}
}

void RtpOut::tick(int64_t now_ms, bool play)
{
	if (!play)
	{
		fill = 0;
		return;
	}
	const bool empty_due = now_ms >= emptyDue(sent, now_ms);
	if (fill > 0 && (empty_due || now_ms - started_ms >= kRtpLingerMs))
		flush(now_ms);
	else if (empty_due)
	{
		unsigned char head[kRtpHeader];
		(void) sendRtp(out, sent, head, 0, ssrc, now_ms);
	}
	if (now_ms >= reportDue(sent, report_every_ms, now_ms))
		sendReport(out, sent, ssrc, now_ms, wall_minus_mono_ms, sesLine(tuned, signal, pids));
}

void RtpOut::drop()
{
	fill = 0;
}

void RtpOut::resume(const RtpCount &c, bool after_yield)
{
	sent = c;
	if (!after_yield)
		newBeat(sent);
}

int64_t RtpOut::nextDue(bool play) const
{
	if (!play)
		return kNoDue;
	int64_t due = std::min(emptyDue(sent, INT64_MIN), reportDue(sent, report_every_ms, INT64_MIN));
	if (fill > 0)
		due = std::min(due, started_ms + kRtpLingerMs);
	return due;
}

namespace
{

/* The PIDs of what that are not in there, without kFilterPid. */
std::vector<uint16_t> missingIn(const std::set<uint16_t> &there, const std::set<uint16_t> &what)
{
	std::vector<uint16_t> pids;
	for (std::set<uint16_t>::const_iterator it = what.begin(); it != what.end(); ++it)
		if (*it != kFilterPid && there.count(*it) == 0)
			pids.push_back(*it);
	return pids;
}

}

PidPlan pidPlan(const std::set<uint16_t> &installed, const std::set<uint16_t> &want, bool takes_away)
{
	PidPlan plan;
	plan.open = false;
	plan.close = want.empty() && !installed.empty();
	if (want.empty())
		return plan;

	plan.remove = missingIn(want, installed);
	plan.open = installed.empty() || (!takes_away && !plan.remove.empty());
	if (plan.open)
		plan.remove.clear();
	plan.add = missingIn(plan.open ? std::set<uint16_t>() : installed, want);
	return plan;
}

size_t pickPids(unsigned char *p, size_t n, const std::set<uint16_t> &pids)
{
	size_t kept = 0;
	for (size_t at = 0; at + kTsPacket <= n; at += kTsPacket)
	{
		const uint16_t pid = (uint16_t) ((p[at + 1] & 0x1f) << 8 | p[at + 2]);
		if (pids.count(pid) == 0)
			continue;
		if (kept != at)
			memcpy(p + kept, p + at, kTsPacket);
		kept += kTsPacket;
	}
	return kept;
}

}
