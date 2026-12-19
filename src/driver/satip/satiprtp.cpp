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

std::string sesLine(const Tuned &t, bool lock, const std::set<uint16_t> &pids)
{
	static const char pol[] = { 'h', 'v', 'l', 'r' };
	char head[160];
	snprintf(head, sizeof(head), "ver=1.0;src=%d;tuner=%d,0,%d,0,%s,%c,%s,,,,%u,;pids=", t.src, t.fe,
		 lock ? 1 : 0, megahertz(t.freq_khz).c_str(), pol[t.pol & 3], t.s2 ? "dvbs2" : "dvbs", t.sr_ksym);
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

RtpOut::RtpOut(Datagrams &_out, uint32_t _ssrc, const Tuned &_tuned, int64_t _wall_minus_mono_ms,
	       const RtpCount &start)
	: out(_out), ssrc(_ssrc), tuned(_tuned), wall_minus_mono_ms(_wall_minus_mono_ms), fill(0), started_ms(0),
	  sent(start), rtcp_sent(false), rtcp_ms(0)
{
}

void RtpOut::setPids(const std::set<uint16_t> &_pids)
{
	pids = _pids;
}

void RtpOut::flush(int64_t now_ms)
{
	if (fill == 0)
		return;
	/* A packet that does not go out leaves a gap in the sequence, as one
	   lost on the way does, and is not counted as sent. */
	rtpHeader(buf, sent.seq++, rtpClock(now_ms), ssrc);
	if (out.rtp(buf, kRtpHeader + fill * kTsPacket))
	{
		++sent.packets;
		sent.octets += (uint32_t) (fill * kTsPacket);
	}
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
	if (fill > 0 && now_ms - started_ms >= kRtpLingerMs)
		flush(now_ms);
	if (rtcp_sent && now_ms - rtcp_ms < kRtcpEveryMs)
		return;
	unsigned char packet[kRtcpMax];
	const size_t n = rtcp(packet, sizeof(packet), ssrc, now_ms + wall_minus_mono_ms, rtpClock(now_ms),
			      sent.packets, sent.octets, sesLine(tuned, true, pids));
	if (n > 0)
		out.rtcp(packet, n);
	rtcp_sent = true;
	rtcp_ms = now_ms;
}

void RtpOut::drop()
{
	fill = 0;
}

int anchorPid(const std::set<uint16_t> &pids)
{
	for (std::set<uint16_t>::const_iterator it = pids.begin(); it != pids.end(); ++it)
		if ((*it < 0x0002 || *it > 0x000f) && *it < 0x1fff)
			return *it;
	return -1;
}

PidPlan pidPlan(const std::set<uint16_t> &installed, const std::set<uint16_t> &want)
{
	PidPlan plan;
	plan.reopen = false;
	if (installed == want)
		return plan;

	bool grows = !installed.empty();
	for (std::set<uint16_t>::const_iterator it = installed.begin(); grows && it != installed.end(); ++it)
		grows = want.count(*it) > 0;
	if (grows)
	{
		for (std::set<uint16_t>::const_iterator it = want.begin(); it != want.end(); ++it)
			if (installed.count(*it) == 0)
				plan.add.push_back(*it);
		return plan;
	}

	/* Nothing runs and nothing can start: left as it is. */
	const bool startable = anchorPid(want) >= 0;
	if (installed.empty() && !startable)
		return plan;

	plan.reopen = true;
	if (startable)
		plan.add.assign(want.begin(), want.end());
	return plan;
}

}
