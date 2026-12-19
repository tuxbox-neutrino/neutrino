/*
 * test_satiprtp.cpp - RTP and RTCP packets of a SAT>IP stream
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, RTP, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped object: packets are compared byte by byte,
 * the RTCP packet is read back the way a SAT>IP client reads it, and the
 * packer runs over a recorded sink with a clock the case sets.
 */

#include "support/catch.hpp"

#include <driver/satip/satiprtp.h>

#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace satip;

namespace
{

typedef std::vector<unsigned char> Bytes;

uint32_t get32(const unsigned char *p)
{
	return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

std::set<uint16_t> pidsOf(uint16_t a, uint16_t b = 0xffff, uint16_t c = 0xffff)
{
	std::set<uint16_t> s;
	s.insert(a);
	if (b != 0xffff) s.insert(b);
	if (c != 0xffff) s.insert(c);
	return s;
}

Tuned tuned()
{
	Tuned t = { 1, 2, true, 11494000, 22000, 0 };
	return t;
}

/* What a client takes from an RTCP packet, the way satipclient walks it:
   packet type and length from the first word of each part, in the
   application part the string length from the word behind the name, the
   string from byte 16, and in it the three numbers behind ";tuner=" after
   the tuner's own. */
struct Seen
{
	bool app;
	std::string line;
	int level, lock, quality;
};

Seen readAsClient(const unsigned char *packet, size_t size)
{
	Seen seen = { false, std::string(), -1, -1, -1 };
	size_t done = 0;
	while (done + 4 <= size)
	{
		const uint32_t word = get32(packet + done);
		const unsigned pt = (word >> 16) & 0xff;
		const size_t length = word & 0xffff;
		if (pt == 204 && length > 1)
		{
			const size_t n = get32(packet + done + 12) & 0xffff;
			seen.app = true;
			seen.line.assign((const char *) packet + done + 16, n);
			const size_t at = seen.line.find(";tuner=");
			if (at != std::string::npos)
				sscanf(seen.line.c_str() + at, ";tuner=%*d,%d,%d,%d", &seen.level, &seen.lock,
				       &seen.quality);
		}
		done += (length + 1) * 4;
	}
	REQUIRE(done == size);
	return seen;
}

struct Sink : public Datagrams
{
	std::vector<Bytes> rtps, rtcps;
	bool refuse;                    // the socket takes no RTP
	Sink() : refuse(false) {}
	bool rtp(const unsigned char *p, size_t n)
	{
		if (!refuse)
			rtps.push_back(Bytes(p, p + n));
		return !refuse;
	}
	void rtcp(const unsigned char *p, size_t n) { rtcps.push_back(Bytes(p, p + n)); }
};

/* k transport stream packets, each filled with its number from first on. */
Bytes tsPackets(unsigned first, unsigned k)
{
	Bytes b;
	for (unsigned i = 0; i < k; ++i)
	{
		Bytes p(kTsPacket, (unsigned char) (first + i));
		p[0] = 0x47;
		b.insert(b.end(), p.begin(), p.end());
	}
	return b;
}

}

TEST_CASE("an RTP header is twelve bytes of version 2 and payload type 33", "[satiprtp]")
{
	unsigned char h[kRtpHeader];
	REQUIRE(rtpHeader(h, 0x1234, 0x89abcdef, 0x01020304) == kRtpHeader);
	const unsigned char want[kRtpHeader] = { 0x80, 33, 0x12, 0x34, 0x89, 0xab, 0xcd, 0xef, 1, 2, 3, 4 };
	CHECK(memcmp(h, want, sizeof(want)) == 0);
}

TEST_CASE("the RTP clock runs at 90 kHz and wraps", "[satiprtp]")
{
	CHECK(rtpClock(0) == 0);
	CHECK(rtpClock(1000) == 90000);
	CHECK(rtpClock(47721859) == (uint32_t) (47721859ULL * 90));
}

TEST_CASE("the line tells source, tuner, lock, transponder and PIDs", "[satiprtp]")
{
	CHECK(sesLine(tuned(), true, pidsOf(0, 17, 100)) ==
	      "ver=1.0;src=1;tuner=2,0,1,0,11494,h,dvbs2,,,,22000,;pids=0,17,100");

	Tuned t = { 3, 1, false, 11493750, 27500, 1 };
	CHECK(sesLine(t, false, std::set<uint16_t>()) == "ver=1.0;src=3;tuner=1,0,0,0,11493.75,v,dvbs,,,,27500,;pids=");
	t.freq_khz = 12187500;
	t.pol = 3;
	CHECK(sesLine(t, false, pidsOf(8191)) == "ver=1.0;src=3;tuner=1,0,0,0,12187.5,r,dvbs,,,,27500,;pids=8191");
}

TEST_CASE("an RTCP packet is a sender report, a description and the application part", "[satiprtp]")
{
	unsigned char p[kRtcpMax];
	const std::string line("ver=1.0;src=1;tuner=1,0,1,0,11494,h,dvbs2,,,,22000,;pids=0");
	REQUIRE(line.size() == 58);
	/* 1.5 s after 1970 */
	const size_t n = rtcp(p, sizeof(p), 0x0a0b0c0d, 1500, 0x11223344, 5, 6580, line);

	const unsigned char sr[28] = {
		0x80, 200, 0, 6, 0x0a, 0x0b, 0x0c, 0x0d,
		0x83, 0xaa, 0x7e, 0x81, 0x80, 0x00, 0x00, 0x00,   // 2208988801 s, half a second
		0x11, 0x22, 0x33, 0x44, 0, 0, 0, 5, 0, 0, 0x19, 0xb4,
	};
	const unsigned char sdes[20] = {
		0x81, 202, 0, 4, 0x0a, 0x0b, 0x0c, 0x0d,
		1, 8, 'n', 'e', 'u', 't', 'r', 'i', 'n', 'o', 0, 0,
	};
	const unsigned char app[16] = {
		0x80, 204, 0, 18, 0x0a, 0x0b, 0x0c, 0x0d,
		'S', 'E', 'S', '1', 0, 0, 0, 58,
	};
	REQUIRE(n == sizeof(sr) + sizeof(sdes) + sizeof(app) + 60);
	CHECK(memcmp(p, sr, sizeof(sr)) == 0);
	CHECK(memcmp(p + 28, sdes, sizeof(sdes)) == 0);
	CHECK(memcmp(p + 48, app, sizeof(app)) == 0);
	CHECK(memcmp(p + 64, line.data(), line.size()) == 0);
	CHECK(p[64 + 58] == 0);
	CHECK(p[64 + 59] == 0);
}

TEST_CASE("a client reads level, lock and quality from the packet", "[satiprtp]")
{
	unsigned char p[kRtcpMax];
	size_t n = rtcp(p, sizeof(p), 1, 0, 0, 0, 0, sesLine(tuned(), true, pidsOf(0, 17)));
	Seen seen = readAsClient(p, n);
	REQUIRE(seen.app);
	CHECK(seen.level == 0);
	CHECK(seen.lock == 1);
	CHECK(seen.quality == 0);

	n = rtcp(p, sizeof(p), 1, 0, 0, 0, 0, sesLine(tuned(), false, pidsOf(0, 17)));
	seen = readAsClient(p, n);
	CHECK(seen.lock == 0);
}

TEST_CASE("a line of any length ends on a word boundary and is read back whole", "[satiprtp]")
{
	unsigned char p[kRtcpMax];
	for (size_t extra = 0; extra < 8; ++extra)
	{
		const std::string line = "ver=1.0;src=1;tuner=1,0,1,0,11494,h,dvbs,,,,22000,;pids=0" + std::string(extra, '1');
		INFO("line of " << line.size());
		const size_t n = rtcp(p, sizeof(p), 1, 0, 0, 0, 0, line);
		REQUIRE(n > 0);
		CHECK(n % 4 == 0);
		CHECK(readAsClient(p, n).line == line);
	}
}

TEST_CASE("a line too long for the packet loses PIDs from its end", "[satiprtp]")
{
	std::set<uint16_t> pids;
	for (uint16_t pid = 1000; pid < 1400; ++pid)
		pids.insert(pid);
	const std::string line = sesLine(tuned(), true, pids);
	REQUIRE(line.size() > kRtcpMax);

	unsigned char p[kRtcpMax];
	const size_t n = rtcp(p, sizeof(p), 1, 0, 0, 0, 0, line);
	REQUIRE(n > 0);
	REQUIRE(n <= sizeof(p));
	const Seen seen = readAsClient(p, n);
	CHECK(seen.lock == 1);
	/* a prefix of the line that ends with a whole PID */
	CHECK(line.compare(0, seen.line.size(), seen.line) == 0);
	CHECK(line[seen.line.size()] == ',');
	CHECK(seen.line.size() > 1000);

	/* no room for a single PID: the list is empty, the tuner's state stays */
	const size_t small = rtcp(p, 28 + 20 + 16 + 60, 1, 0, 0, 0, 0, line);
	REQUIRE(small > 0);
	CHECK(readAsClient(p, small).line == "ver=1.0;src=1;tuner=2,0,1,0,11494,h,dvbs2,,,,22000,;pids=");
	CHECK(rtcp(p, 28 + 20 + 16 + 32, 1, 0, 0, 0, 0, line) == 0);
	CHECK(rtcp(p, 40, 1, 0, 0, 0, 0, line) == 0);
}

TEST_CASE("seven transport stream packets make one RTP packet", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 0x01020304, tuned(), 0);
	const Bytes ts = tsPackets(1, 7);

	out.ts(ts.data(), 6 * kTsPacket, 1000);
	CHECK(sink.rtps.empty());
	out.ts(ts.data() + 6 * kTsPacket, kTsPacket, 1010);
	REQUIRE(sink.rtps.size() == 1);
	REQUIRE(sink.rtps[0].size() == kRtpMax);
	CHECK(sink.rtps[0][1] == 33);
	CHECK(get32(&sink.rtps[0][4]) == rtpClock(1010));
	CHECK(get32(&sink.rtps[0][8]) == 0x01020304);
	CHECK(memcmp(&sink.rtps[0][kRtpHeader], ts.data(), ts.size()) == 0);
}

TEST_CASE("sequence numbers rise by one and many packets split by seven", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 1, tuned(), 0);
	const Bytes ts = tsPackets(0, 16);

	out.ts(ts.data(), ts.size(), 500);
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[0][3] == 0);
	CHECK(sink.rtps[1][3] == 1);
	CHECK(sink.rtps[1][kRtpHeader + 1] == 7);

	/* the two left over wait */
	out.tick(599, true);
	CHECK(sink.rtps.size() == 2);
	out.tick(600, true);
	REQUIRE(sink.rtps.size() == 3);
	CHECK(sink.rtps[2].size() == kRtpHeader + 2 * kTsPacket);
	CHECK(sink.rtps[2][3] == 2);
	CHECK(sink.rtps[2][kRtpHeader + 1] == 14);
	CHECK(get32(&sink.rtps[2][4]) == rtpClock(600));
}

TEST_CASE("RTCP goes out every 200 ms while playing, with the counts so far", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 9, tuned(), 5000);
	out.setPids(pidsOf(0, 17));

	out.tick(1000, true);
	REQUIRE(sink.rtcps.size() == 1);
	out.tick(1199, true);
	CHECK(sink.rtcps.size() == 1);

	const Bytes ts = tsPackets(0, 7);
	out.ts(ts.data(), ts.size(), 1100);
	out.tick(1200, true);
	REQUIRE(sink.rtcps.size() == 2);

	const Bytes &r = sink.rtcps[1];
	CHECK(get32(&r[4]) == 9);
	CHECK(get32(&r[8]) == 2208988800U + 6);   // wall clock: 1200 + 5000 ms
	CHECK(get32(&r[16]) == rtpClock(1200));
	CHECK(get32(&r[20]) == 1);
	CHECK(get32(&r[24]) == 7 * kTsPacket);
	const Seen seen = readAsClient(r.data(), r.size());
	CHECK(seen.lock == 1);
	CHECK(seen.line == "ver=1.0;src=1;tuner=2,0,1,0,11494,h,dvbs2,,,,22000,;pids=0,17");
}

TEST_CASE("a sender counts on from where the one before it stood", "[satiprtp]")
{
	Sink sink;
	RtpCount start;
	start.seq = 0xffff;
	start.packets = 40;
	start.octets = 40 * 7 * kTsPacket;
	RtpOut out(sink, 9, tuned(), 0, start);
	CHECK(out.count().seq == 0xffff);

	const Bytes ts = tsPackets(0, 14);
	out.ts(ts.data(), ts.size(), 1000);
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[0][2] == 0xff);
	CHECK(sink.rtps[0][3] == 0xff);
	// the sequence number wraps
	CHECK(sink.rtps[1][2] == 0);
	CHECK(sink.rtps[1][3] == 0);

	out.tick(1000, true);
	REQUIRE(sink.rtcps.size() == 1);
	CHECK(get32(&sink.rtcps[0][20]) == 42);
	CHECK(get32(&sink.rtcps[0][24]) == 42 * 7 * kTsPacket);

	const RtpCount end = out.count();
	CHECK(end.seq == 1);
	CHECK(end.packets == 42);
	CHECK(end.octets == 42 * 7 * kTsPacket);

	SenderCount kept;
	CHECK(kept.get().packets == 0);
	kept.set(end);
	CHECK(kept.get().seq == 1);
	CHECK(kept.get().octets == 42 * 7 * kTsPacket);
}

TEST_CASE("a packet that does not go out leaves a gap and is not counted", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 9, tuned(), 0);
	const Bytes ts = tsPackets(0, 7);

	out.ts(ts.data(), ts.size(), 1000);
	sink.refuse = true;
	out.ts(ts.data(), ts.size(), 1010);
	sink.refuse = false;
	out.ts(ts.data(), ts.size(), 1020);

	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[0][3] == 0);
	CHECK(sink.rtps[1][3] == 2);
	const RtpCount end = out.count();
	CHECK(end.seq == 3);
	CHECK(end.packets == 2);
	CHECK(end.octets == 2 * 7 * kTsPacket);
}

TEST_CASE("without play nothing is sent and a waiting packet is dropped", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 1, tuned(), 0);
	const Bytes ts = tsPackets(0, 3);

	out.ts(ts.data(), ts.size(), 100);
	out.tick(300, false);
	out.tick(600, false);
	CHECK(sink.rtps.empty());
	CHECK(sink.rtcps.empty());

	/* what waited is gone: the next packet starts with new data */
	const Bytes more = tsPackets(50, 7);
	out.ts(more.data(), more.size(), 700);
	REQUIRE(sink.rtps.size() == 1);
	CHECK(sink.rtps[0][kRtpHeader + 1] == 50);
	out.tick(700, true);
	CHECK(sink.rtcps.size() == 1);
}

TEST_CASE("drop forgets the packet being filled", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 1, tuned(), 0);
	const Bytes old = tsPackets(0, 4);
	const Bytes next = tsPackets(100, 7);

	out.ts(old.data(), old.size(), 100);
	out.drop();
	out.ts(next.data(), next.size(), 110);
	REQUIRE(sink.rtps.size() == 1);
	REQUIRE(sink.rtps[0].size() == kRtpMax);
	for (unsigned i = 0; i < 7; ++i)
		CHECK(sink.rtps[0][kRtpHeader + i * kTsPacket + 1] == 100 + i);
	out.tick(1000, true);
	CHECK(sink.rtps.size() == 1);
}

TEST_CASE("a filter opens with a PID a PES filter takes", "[satiprtp]")
{
	CHECK(anchorPid(pidsOf(0, 17)) == 0);
	CHECK(anchorPid(pidsOf(5, 200)) == 200);
	CHECK(anchorPid(pidsOf(1, 2)) == 1);
	CHECK(anchorPid(pidsOf(15, 16)) == 16);
	CHECK(anchorPid(pidsOf(3)) == -1);
	CHECK(anchorPid(pidsOf(0x1fff)) == -1);
	CHECK(anchorPid(std::set<uint16_t>()) == -1);
}

TEST_CASE("PIDs are added to a running filter, a removal builds it anew", "[satiprtp]")
{
	const std::set<uint16_t> none;

	PidPlan p = pidPlan(pidsOf(0, 17), pidsOf(0, 17));
	CHECK_FALSE(p.reopen);
	CHECK(p.add.empty());

	p = pidPlan(pidsOf(0, 17), pidsOf(0, 17, 100));
	CHECK_FALSE(p.reopen);
	REQUIRE(p.add.size() == 1);
	CHECK(p.add[0] == 100);

	p = pidPlan(pidsOf(0, 17, 100), pidsOf(0, 100));
	CHECK(p.reopen);
	REQUIRE(p.add.size() == 2);
	CHECK(p.add[0] == 0);
	CHECK(p.add[1] == 100);

	p = pidPlan(pidsOf(0, 17), pidsOf(100, 101));
	CHECK(p.reopen);
	CHECK(p.add.size() == 2);

	p = pidPlan(pidsOf(0, 17), none);
	CHECK(p.reopen);
	CHECK(p.add.empty());

	p = pidPlan(none, pidsOf(17, 0));
	CHECK(p.reopen);
	REQUIRE(p.add.size() == 2);
	CHECK(p.add[0] == 0);

	p = pidPlan(none, none);
	CHECK_FALSE(p.reopen);
	CHECK(p.add.empty());
}

TEST_CASE("a set no filter can open with installs nothing until an anchor comes", "[satiprtp]")
{
	const std::set<uint16_t> none;

	PidPlan p = pidPlan(none, pidsOf(3));
	CHECK_FALSE(p.reopen);
	CHECK(p.add.empty());

	/* PID 3 was never installed: with the anchor the whole set is built */
	p = pidPlan(none, pidsOf(3, 200));
	CHECK(p.reopen);
	REQUIRE(p.add.size() == 2);
	CHECK(p.add[0] == 3);
	CHECK(p.add[1] == 200);

	/* the anchor goes: the filter is closed and stays closed */
	p = pidPlan(pidsOf(3, 200), pidsOf(3));
	CHECK(p.reopen);
	CHECK(p.add.empty());
}
