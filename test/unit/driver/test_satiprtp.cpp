/*
 * test_satiprtp.cpp - RTP and RTCP packets of a SAT>IP stream
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, RTP, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped object: packets are compared byte by byte,
 * the RTCP packet is read back the way a SAT>IP client reads it, and the
 * packer, the server's side of the count and the turn between them run over
 * recorded sinks with a clock the case sets. What a socket tells of a closed
 * port is asked of real ones on the loopback interface.
 */

#include "support/catch.hpp"

#include <driver/satip/satiprtp.h>

#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <set>
#include <string>
#include <utility>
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
	Sent answer;                    // what becomes of an RTP packet
	size_t tried;                   // RTP packets handed to the socket, taken or not
	Sink() : answer(Taken), tried(0) {}
	Sent rtp(const unsigned char *p, size_t n)
	{
		++tried;
		if (answer == Taken)
			rtps.push_back(Bytes(p, p + n));
		return answer;
	}
	Sent rtcp(const unsigned char *p, size_t n)
	{
		rtcps.push_back(Bytes(p, p + n));
		return Taken;
	}
};

/* The system of a client whose ports are closed, the RTP port only where
   rtp_open says so. It answers from the time next on, one packet a second,
   whichever port that went to, and the socket the packet went out of tells
   of it at its next send, which it does not take. */
struct ClosedPorts : public Datagrams
{
	int64_t now, next;
	bool rtp_open;
	size_t packets, reports;        // handed to the sockets, taken or not
	bool rtp_told, rtcp_told;       // an answer its socket has yet to tell of
	explicit ClosedPorts(int64_t from, bool open = false)
		: now(0), next(from), rtp_open(open), packets(0), reports(0), rtp_told(false), rtcp_told(false)
	{
	}
	Sent send(bool open, bool &told)
	{
		if (told)
		{
			told = false;
			return PortClosed;
		}
		if (!open && now >= next)
		{
			told = true;
			next = now + 1000;
		}
		return Taken;
	}
	Sent rtp(const unsigned char *, size_t)
	{
		++packets;
		return send(rtp_open, rtp_told);
	}
	Sent rtcp(const unsigned char *, size_t)
	{
		++reports;
		return send(false, rtcp_told);
	}
};

uint16_t seqOf(const Bytes &p)
{
	return (uint16_t) ((p[2] << 8) | p[3]);
}

uint32_t stampOf(const Bytes &p)
{
	return get32(&p[4]);
}

/* sender report: RTP time, packets, octets */
uint32_t reportStamp(const Bytes &r)
{
	return get32(&r[16]);
}

uint32_t reportPackets(const Bytes &r)
{
	return get32(&r[20]);
}

uint32_t reportOctets(const Bytes &r)
{
	return get32(&r[24]);
}

/* A count after one packet at last_ms and one report at report_ms. */
RtpCount countAt(uint16_t seq, int64_t last_ms, int64_t report_ms)
{
	RtpCount c;
	c.seq = seq;
	c.packets = seq;
	c.last_ms = last_ms;
	c.any = true;
	c.report_ms = report_ms;
	c.reported = true;
	return c;
}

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

TEST_CASE("the line tells source, tuner, signal, transponder and PIDs", "[satiprtp]")
{
	CHECK(sesLine(tuned(), Signal(true, 183, 14), pidsOf(0, 17, 100)) ==
	      "ver=1.0;src=1;tuner=2,183,1,14,11494,h,dvbs2,,,,22000,;pids=0,17,100");
	CHECK(sesLine(tuned(), Signal(true, 255, 15), pidsOf(0)) ==
	      "ver=1.0;src=1;tuner=2,255,1,15,11494,h,dvbs2,,,,22000,;pids=0");
	CHECK(sesLine(tuned(), Signal(true), pidsOf(0, 17, 100)) ==
	      "ver=1.0;src=1;tuner=2,0,1,0,11494,h,dvbs2,,,,22000,;pids=0,17,100");

	Tuned t = { 3, 1, false, 11493750, 27500, 1 };
	CHECK(sesLine(t, Signal(), std::set<uint16_t>()) == "ver=1.0;src=3;tuner=1,0,0,0,11493.75,v,dvbs,,,,27500,;pids=");
	t.freq_khz = 12187500;
	t.pol = 3;
	CHECK(sesLine(t, Signal(), pidsOf(8191)) == "ver=1.0;src=3;tuner=1,0,0,0,12187.5,r,dvbs,,,,27500,;pids=8191");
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
	size_t n = rtcp(p, sizeof(p), 1, 0, 0, 0, 0, sesLine(tuned(), Signal(true, 183, 14), pidsOf(0, 17)));
	Seen seen = readAsClient(p, n);
	REQUIRE(seen.app);
	CHECK(seen.level == 183);
	CHECK(seen.lock == 1);
	CHECK(seen.quality == 14);

	n = rtcp(p, sizeof(p), 1, 0, 0, 0, 0, sesLine(tuned(), Signal(), pidsOf(0, 17)));
	seen = readAsClient(p, n);
	CHECK(seen.level == 0);
	CHECK(seen.lock == 0);
	CHECK(seen.quality == 0);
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
	const std::string line = sesLine(tuned(), Signal(true), pids);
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
	RtpOut out(sink, 0x01020304, tuned(), 0, kRtcpEveryMs);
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
	RtpOut out(sink, 1, tuned(), 0, kRtcpEveryMs);
	const Bytes ts = tsPackets(0, 16);

	out.ts(ts.data(), ts.size(), 500);
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[0][3] == 0);
	CHECK(sink.rtps[1][3] == 1);
	CHECK(sink.rtps[1][kRtpHeader + 1] == 7);

	/* the two left over wait until the session has been quiet for as long
	   as an empty packet waits, and go out in its place */
	out.tick(589, true);
	CHECK(sink.rtps.size() == 2);
	out.tick(590, true);
	REQUIRE(sink.rtps.size() == 3);
	CHECK(sink.rtps[2].size() == kRtpHeader + 2 * kTsPacket);
	CHECK(sink.rtps[2][3] == 2);
	CHECK(sink.rtps[2][kRtpHeader + 1] == 14);
	CHECK(get32(&sink.rtps[2][4]) == rtpClock(590));
}

TEST_CASE("RTCP goes out every 200 ms while playing, with the counts so far", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 9, tuned(), 5000, kRtcpEveryMs);
	out.setPids(pidsOf(0, 17));

	/* an empty packet at once, nothing having gone out before, then the
	   report that counts it */
	out.tick(1000, true);
	REQUIRE(sink.rtcps.size() == 1);
	CHECK(reportPackets(sink.rtcps[0]) == 1);
	CHECK(reportOctets(sink.rtcps[0]) == 0);

	const Bytes ts = tsPackets(0, 7);
	out.ts(ts.data(), ts.size(), 1100);
	out.tick(1100, true);
	// an empty packet 90 ms after the data
	out.tick(1199, true);
	CHECK(sink.rtcps.size() == 1);
	out.tick(1200, true);
	REQUIRE(sink.rtcps.size() == 2);
	REQUIRE(sink.rtps.size() == 3);

	const Bytes &r = sink.rtcps[1];
	CHECK(get32(&r[4]) == 9);
	CHECK(get32(&r[8]) == 2208988800U + 6);   // wall clock: 1200 + 5000 ms
	CHECK(get32(&r[16]) == rtpClock(1200));
	CHECK(get32(&r[20]) == 3);
	CHECK(get32(&r[24]) == 7 * kTsPacket);
	const Seen seen = readAsClient(r.data(), r.size());
	CHECK(seen.lock == 1);
	CHECK(seen.line == "ver=1.0;src=1;tuner=2,0,1,0,11494,h,dvbs2,,,,22000,;pids=0,17");
}

TEST_CASE("the reports of a lend tell the signal set last, and a lock before the first", "[satiprtp]")
{
	Sink s;
	RtpOut out(s, 7, tuned(), 0, kRtcpEveryMs);
	out.tick(1000, true);
	out.setSignal(Signal(true, 183, 14));
	out.tick(1200, true);
	out.setSignal(Signal(true, 1, 0));
	out.setSignal(Signal(true, 218, 12));
	out.tick(1400, true);
	out.tick(1600, true);

	const int want[4][2] = { { 0, 0 }, { 183, 14 }, { 218, 12 }, { 218, 12 } };
	REQUIRE(s.rtcps.size() == 4);
	for (size_t i = 0; i < 4; ++i)
	{
		INFO("report " << i);
		const Seen seen = readAsClient(&s.rtcps[i][0], s.rtcps[i].size());
		CHECK(seen.level == want[i][0]);
		CHECK(seen.lock == 1);
		CHECK(seen.quality == want[i][1]);
	}
}

TEST_CASE("a sender counts on from where the one before it stood", "[satiprtp]")
{
	Sink sink;
	RtpCount start;
	CHECK(start.seq == 0);
	CHECK(start.packets == 0);
	CHECK(start.octets == 0);
	CHECK(start.last_ms == 0);
	CHECK_FALSE(start.any);
	CHECK(start.report_ms == 0);
	CHECK_FALSE(start.reported);
	start.seq = 0xffff;
	start.packets = 40;
	start.octets = 40 * 7 * kTsPacket;
	RtpOut out(sink, 9, tuned(), 0, kRtcpEveryMs, start);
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

	SenderCount kept(kRtcpEveryMs);
	CHECK(kept.get().packets == 0);
	bool after_yield = true;
	kept.takeForLend(after_yield);
	CHECK(kept.lendSet(end));
	CHECK(kept.get().seq == 1);
	CHECK(kept.get().octets == 42 * 7 * kTsPacket);
}

TEST_CASE("a packet that does not go out leaves a gap and is not counted", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 9, tuned(), 0, kRtcpEveryMs);
	const Bytes ts = tsPackets(0, 7);

	out.ts(ts.data(), ts.size(), 1000);
	sink.answer = Datagrams::Lost;
	out.ts(ts.data(), ts.size(), 1010);
	sink.answer = Datagrams::Taken;
	out.ts(ts.data(), ts.size(), 1020);

	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[0][3] == 0);
	CHECK(sink.rtps[1][3] == 2);
	const RtpCount end = out.count();
	CHECK(end.seq == 3);
	CHECK(end.packets == 2);
	CHECK(end.octets == 2 * 7 * kTsPacket);
}

/* Whether the port counts as closed after a packet at each of these times
   that a closed port refused. */
bool closedAfter(const std::vector<int64_t> &refusals)
{
	Sink sink;
	sink.answer = Datagrams::PortClosed;
	RtpCount c;
	unsigned char packet[kRtpMax];
	for (size_t i = 0; i < refusals.size(); ++i)
		CHECK_FALSE(sendRtp(sink, c, packet, 0, 9, refusals[i]));
	return portClosed(c);
}

TEST_CASE("the port of a client counts as closed after three refusals over a second and a half", "[satiprtp]")
{
	CHECK_FALSE(portClosed(RtpCount()));
	// As a system tells of it: a few in one go, then one a second.
	CHECK_FALSE(closedAfter({ 1, 2, 3, 4, 5, 6 }));
	CHECK_FALSE(closedAfter({ 1, 2, 3, 4, 5, 6, 1000 }));
	CHECK(closedAfter({ 1, 2, 3, 4, 5, 6, 1000, 2000 }));
	CHECK(closedAfter({ 1, 1001, 2001 }));

	CHECK_FALSE(closedAfter({ 1, 2, 1500 }));
	CHECK(closedAfter({ 1, 2, 1501 }));
	// Two are too few, however far apart.
	CHECK_FALSE(closedAfter({ 1, 2900 }));
}

TEST_CASE("a refusal long after the last one begins a new run", "[satiprtp]")
{
	CHECK(closedAfter({ 1, 3001, 6001 }));
	CHECK_FALSE(closedAfter({ 1, 3001, 6002 }));
	// The new run has to be as long as any.
	CHECK_FALSE(closedAfter({ 1, 2, 3, 4000, 4001, 5499 }));
	CHECK(closedAfter({ 1, 2, 3, 4000, 4001, 5500 }));
}

TEST_CASE("packets the socket takes between two refusals leave their run as it is", "[satiprtp]")
{
	Sink sink;
	RtpCount c;
	unsigned char packet[kRtpMax];
	for (int64_t t = 1000; t <= 3000; t += 10)
	{
		sink.answer = t % 1000 ? Datagrams::Taken : Datagrams::PortClosed;
		CHECK_FALSE(portClosed(c));
		sendRtp(sink, c, packet, 0, 9, t);
	}
	CHECK(portClosed(c));
	CHECK(c.seq == 201);
	CHECK(c.packets == 198);
}

TEST_CASE("a packet that finds no room says nothing about the port", "[satiprtp]")
{
	Sink sink;
	RtpCount c;
	unsigned char packet[kRtpMax];
	sink.answer = Datagrams::Lost;
	for (int64_t t = 1000; t <= 60000; t += 100)
		sendRtp(sink, c, packet, 0, 9, t);
	CHECK_FALSE(portClosed(c));
}

TEST_CASE("the run of refusals goes on across a change of sender", "[satiprtp]")
{
	Sink sink;
	sink.answer = Datagrams::PortClosed;
	SenderCount kept(kRtcpEveryMs);
	REQUIRE(kept.serverEmpty(sink, 9, 1000));
	REQUIRE(kept.serverEmpty(sink, 9, 1500));
	CHECK_FALSE(portClosed(kept.get()));

	bool after_yield = false;
	RtpOut out(sink, 9, tuned(), 0, kRtcpEveryMs);
	RtpCount from = kept.takeForLend(after_yield);
	out.resume(from, after_yield);
	const Bytes ts = tsPackets(0, 7);
	out.ts(ts.data(), ts.size(), 2499);
	REQUIRE(kept.lendSet(out.count()));
	CHECK_FALSE(portClosed(kept.get()));
	kept.lendYield();
	REQUIRE(kept.serverEmpty(sink, 9, 2600));
	CHECK(portClosed(kept.get()));
	CHECK(sink.tried == 4);
}

TEST_CASE("the reports leave it to the RTP port to be told that a client has ended", "[satiprtp]")
{
	/* Without data an empty packet goes out every 90 ms and a report every
	   200, every fifth of them right when the next answer can come. Whenever
	   the client's system is back, its RTP port counts as closed within
	   three and a half seconds. */
	int64_t longest = 0;
	size_t kept = 0;
	for (int64_t from = 1; from <= 1000; from += 7)
	{
		ClosedPorts client(from);
		RtpOut out(client, 9, tuned(), 0, kRtcpEveryMs);
		int64_t t = 0;
		while (t < from + 60000 && !portClosed(out.count()))
		{
			client.now = ++t;
			out.tick(t, true);
		}
		longest = std::max(longest, t - from);
		kept += !portClosed(out.count());
	}
	CHECK(kept == 0);
	CHECK(longest <= 3500);
}

TEST_CASE("a client without an RTCP port gets a report now and then and is not taken for gone", "[satiprtp]")
{
	ClosedPorts client(1, true);
	RtpOut out(client, 9, tuned(), 0, kRtcpEveryMs);
	for (int64_t t = 1; t <= 37000; ++t)
	{
		client.now = t;
		out.tick(t, true);
	}
	CHECK_FALSE(portClosed(out.count()));
	CHECK(out.count().closed == 0);
	// As ever: one every 90 ms.
	CHECK(client.packets == 412);
	// One that goes out, one that is told of it, and then none for three and a half seconds.
	CHECK(client.reports == 20);
}

TEST_CASE("a refused report holds back those of the same turn only", "[satiprtp]")
{
	ClosedPorts client(1000, true);
	SenderCount kept(kRtcpEveryMs);
	client.now = 1000;
	REQUIRE(kept.serverReport(client, 9, 1000, "line"));
	client.now = 1200;
	REQUIRE(kept.serverReport(client, 9, 1200, "line"));
	CHECK_FALSE(kept.serverReport(client, 9, 1400, "line"));
	REQUIRE(kept.serverEmpty(client, 9, 1400));
	// Only the empty packet is due before the report.
	CHECK(kept.dueOf(1400) == 1490);

	/* The first report of a lend tells the client of the lock, and the
	   client may have opened its port since. */
	bool after_yield = false;
	RtpOut out(client, 9, tuned(), 0, kRtcpEveryMs);
	RtpCount from = kept.takeForLend(after_yield);
	out.resume(from, after_yield);
	CHECK_FALSE(after_yield);
	const size_t reports = client.reports;
	for (int64_t t = 1500; t <= 2500; ++t)
	{
		client.now = t;
		out.tick(t, true);
	}
	// One every 200 ms, the first at once. The last, at 2300, is refused.
	CHECK(client.reports == reports + 5);

	// After a yield, as when the PIDs change, the pause goes on.
	REQUIRE(kept.lendSet(out.count()));
	kept.lendYield();
	from = kept.takeForLend(after_yield);
	out.resume(from, after_yield);
	CHECK(after_yield);
	for (int64_t t = 2501; t <= 3000; ++t)
	{
		client.now = t;
		out.tick(t, true);
	}
	CHECK(client.reports == reports + 5);

	// The first of the server after the lend tells of the tuner that went.
	REQUIRE(kept.lendSet(out.count()));
	kept.backToServer();
	CHECK(kept.dueOf(3001) == 3001);
	CHECK(kept.serverReport(client, 9, 3001, "line"));
}

TEST_CASE("a closed port is told apart from a socket that cannot send", "[satiprtp]")
{
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	const int open = socket(AF_INET, SOCK_DGRAM, 0), fd = socket(AF_INET, SOCK_DGRAM, 0);
	REQUIRE(open >= 0);
	REQUIRE(fd >= 0);
	socklen_t len = sizeof(a);
	REQUIRE(bind(open, (struct sockaddr *) &a, sizeof(a)) == 0);
	REQUIRE(getsockname(open, (struct sockaddr *) &a, &len) == 0);
	REQUIRE(connect(fd, (struct sockaddr *) &a, sizeof(a)) == 0);

	const unsigned char packet[] = "packet";
	CHECK(sendPacket(fd, packet, sizeof(packet)) == Datagrams::Taken);
	CHECK(sendPacket(fd, packet, sizeof(packet)) == Datagrams::Taken);
	// More than a datagram can hold.
	const std::vector<unsigned char> huge(70000);
	CHECK(sendPacket(fd, huge.data(), huge.size()) == Datagrams::Lost);
	CHECK(sendPacket(-1, packet, sizeof(packet)) == Datagrams::Lost);

	/* From here on it takes nothing but what comes from itself: for the
	   packets of any other socket its port is closed. */
	REQUIRE(connect(open, (struct sockaddr *) &a, sizeof(a)) == 0);
	CHECK(sendPacket(fd, packet, sizeof(packet)) == Datagrams::Taken);
	struct pollfd p;
	p.fd = fd;
	p.events = 0;
	REQUIRE(poll(&p, 1, 2000) == 1);
	CHECK(sendPacket(fd, packet, sizeof(packet)) == Datagrams::PortClosed);
	// Told once: the next one goes out again.
	CHECK(sendPacket(fd, packet, sizeof(packet)) == Datagrams::Taken);
	close(fd);
	close(open);
}

TEST_CASE("without play nothing is sent and a waiting packet is dropped", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 1, tuned(), 0, kRtcpEveryMs);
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
	RtpOut out(sink, 1, tuned(), 0, kRtcpEveryMs);
	const Bytes old = tsPackets(0, 4);
	const Bytes next = tsPackets(100, 7);

	out.ts(old.data(), old.size(), 100);
	out.drop();
	out.ts(next.data(), next.size(), 110);
	REQUIRE(sink.rtps.size() == 1);
	REQUIRE(sink.rtps[0].size() == kRtpMax);
	for (unsigned i = 0; i < 7; ++i)
		CHECK(sink.rtps[0][kRtpHeader + i * kTsPacket + 1] == 100 + i);
	/* after a long quiet, playing brings an empty packet, not what was
	   dropped */
	out.tick(1000, true);
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[1].size() == kRtpHeader);
	CHECK(seqOf(sink.rtps[1]) == 1);
}

TEST_CASE("a playing sender without data sends an empty packet 90 ms after the last packet", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 7, tuned(), 0, kRtcpEveryMs);

	for (int64_t t = 1000; t < 1300; t += 10)
		out.tick(t, false);
	CHECK(sink.rtps.empty());
	CHECK(sink.rtcps.empty());

	/* nothing went out before: the first at once, then one every 90 ms */
	for (int64_t t = 1300; t <= 2200; t += 10)
		out.tick(t, true);
	REQUIRE(sink.rtps.size() == 11);
	for (size_t i = 0; i < sink.rtps.size(); ++i)
	{
		INFO("packet " << i);
		CHECK(sink.rtps[i].size() == kRtpHeader);
		CHECK(seqOf(sink.rtps[i]) == i);
		CHECK(stampOf(sink.rtps[i]) == rtpClock(1300 + 90 * (int64_t) i));
	}

	/* while data flows, every packet carries it */
	const Bytes ts = tsPackets(0, 7);
	for (int64_t t = 2210; t <= 2600; t += 10)
	{
		out.ts(ts.data(), ts.size(), t);
		out.tick(t, true);
	}
	REQUIRE(sink.rtps.size() == 11 + 40);
	for (size_t i = 11; i < sink.rtps.size(); ++i)
		CHECK(sink.rtps[i].size() == kRtpMax);

	/* when it stops, the next empty packet 90 ms after the last data */
	for (int64_t t = 2610; t <= 2770; t += 10)
		out.tick(t, true);
	REQUIRE(sink.rtps.size() == 52);
	CHECK(sink.rtps[51].size() == kRtpHeader);
	CHECK(stampOf(sink.rtps[51]) == rtpClock(2690));

	/* and none without play */
	for (int64_t t = 2780; t <= 3200; t += 10)
		out.tick(t, false);
	CHECK(sink.rtps.size() == 52);
}

TEST_CASE("an empty packet is a bare header and counts as a packet without octets", "[satiprtp]")
{
	Sink sink;
	RtpCount c;
	c.seq = 0x1234;
	c.packets = 5;
	c.octets = 5 * 7 * kTsPacket;
	unsigned char packet[kRtpMax];
	CHECK(sendRtp(sink, c, packet, 0, 0x01020304, 1000));
	REQUIRE(sink.rtps.size() == 1);
	REQUIRE(sink.rtps[0].size() == kRtpHeader);
	unsigned char want[kRtpHeader];
	rtpHeader(want, 0x1234, rtpClock(1000), 0x01020304);
	CHECK(memcmp(sink.rtps[0].data(), want, kRtpHeader) == 0);
	CHECK(sink.rtps[0][1] == 33);
	CHECK(c.seq == 0x1235);
	CHECK(c.packets == 6);
	CHECK(c.octets == 5 * 7 * kTsPacket);
	CHECK(c.any);
	CHECK(c.last_ms == 1000);

	/* a data packet goes the same way */
	const Bytes ts = tsPackets(0, 7);
	memcpy(packet + kRtpHeader, ts.data(), ts.size());
	CHECK(sendRtp(sink, c, packet, ts.size(), 0x01020304, 1010));
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[1].size() == kRtpMax);
	CHECK(seqOf(sink.rtps[1]) == 0x1235);
	CHECK(c.packets == 7);
	CHECK(c.octets == 6 * 7 * kTsPacket);

	/* the report of a sender that sent only empty packets */
	Sink quiet;
	RtpOut out(quiet, 7, tuned(), 0, kRtcpEveryMs);
	for (int64_t t = 1000; t <= 1200; t += 10)
		out.tick(t, true);
	REQUIRE(quiet.rtps.size() == 3);
	REQUIRE(quiet.rtcps.size() == 2);
	CHECK(reportPackets(quiet.rtcps[1]) == 3);
	CHECK(reportOctets(quiet.rtcps[1]) == 0);
}

TEST_CASE("a refused empty packet leaves a gap, counts nothing and is tried again 90 ms later", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 7, tuned(), 0, kRtcpEveryMs);
	out.tick(1000, true);
	REQUIRE(sink.tried == 1);

	sink.answer = Datagrams::Lost;
	for (int64_t t = 1010; t <= 1090; t += 10)
		out.tick(t, true);
	CHECK(sink.tried == 2);
	sink.answer = Datagrams::Taken;
	for (int64_t t = 1100; t < 1180; t += 10)
		out.tick(t, true);
	CHECK(sink.tried == 2);
	out.tick(1180, true);
	CHECK(sink.tried == 3);

	REQUIRE(sink.rtps.size() == 2);
	CHECK(seqOf(sink.rtps[0]) == 0);
	CHECK(seqOf(sink.rtps[1]) == 2);
	CHECK(stampOf(sink.rtps[1]) == rtpClock(1180));
	CHECK(out.count().seq == 3);
	CHECK(out.count().packets == 2);

	out.tick(1200, true);
	REQUIRE(sink.rtcps.size() == 2);
	CHECK(reportPackets(sink.rtcps[1]) == 2);
	CHECK(reportOctets(sink.rtcps[1]) == 0);
}

TEST_CASE("a waiting data packet goes out instead of an empty one", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 7, tuned(), 0, kRtcpEveryMs);
	const Bytes full = tsPackets(0, 7);
	const Bytes part = tsPackets(50, 3);

	out.ts(full.data(), full.size(), 1000);
	out.tick(1000, true);
	out.ts(part.data(), part.size(), 1010);
	for (int64_t t = 1010; t < 1090; t += 10)
		out.tick(t, true);
	REQUIRE(sink.rtps.size() == 1);

	out.tick(1090, true);
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[1].size() == kRtpHeader + 3 * kTsPacket);
	CHECK(sink.rtps[1][kRtpHeader + 1] == 50);
	CHECK(seqOf(sink.rtps[1]) == 1);
	CHECK(stampOf(sink.rtps[1]) == rtpClock(1090));

	/* the empty one comes 90 ms after it */
	for (int64_t t = 1100; t < 1180; t += 10)
		out.tick(t, true);
	CHECK(sink.rtps.size() == 2);
	out.tick(1180, true);
	REQUIRE(sink.rtps.size() == 3);
	CHECK(sink.rtps[2].size() == kRtpHeader);
}

TEST_CASE("nextDue names the earliest of linger, empty packet and RTCP, and nothing without play", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 7, tuned(), 0, 200);
	CHECK(out.nextDue(false) == kNoDue);
	// nothing went out yet: due at once
	CHECK(out.nextDue(true) < 1000);

	out.tick(1000, true);
	REQUIRE(sink.rtps.size() == 1);
	REQUIRE(sink.rtcps.size() == 1);
	CHECK(out.nextDue(true) == 1090);
	CHECK(out.nextDue(false) == kNoDue);

	/* the report first: 950 + 200 before 1100 + 90 */
	out.resume(countAt(1, 1100, 950), true);
	CHECK(out.nextDue(true) == 1150);

	/* the linger first: a part read at 1040, before the last packet's
	   time, waits until 1140 */
	const Bytes part = tsPackets(0, 3);
	out.ts(part.data(), part.size(), 1040);
	CHECK(out.nextDue(true) == 1140);
	CHECK(out.nextDue(false) == kNoDue);

	/* the empty packet first */
	out.drop();
	out.resume(countAt(1, 1100, 1100), true);
	CHECK(out.nextDue(true) == 1190);
}

TEST_CASE("waitMs keeps the wait between its bounds", "[satiprtp]")
{
	CHECK(waitMs(1000, 1050, 0, 100) == 50);
	CHECK(waitMs(1000, 1100, 0, 100) == 100);
	CHECK(waitMs(1000, 1250, 0, 100) == 100);
	CHECK(waitMs(1000, 1000, 0, 100) == 0);
	CHECK(waitMs(1000, 990, 0, 100) == 0);
	CHECK(waitMs(1000, 1000, 1, 100) == 1);
	CHECK(waitMs(1000, 500, 1, 100) == 1);
	CHECK(waitMs(1000, INT64_MIN, 1, 100) == 1);
	CHECK(waitMs(1000, 1001, 1, 100) == 1);
	CHECK(waitMs(1000, 1002, 1, 100) == 2);
	CHECK(waitMs(1000, 1007, 1, 10) == 7);
	CHECK(waitMs(1000, 1030, 1, 10) == 10);
	CHECK(waitMs(1000, kNoDue, 0, 100) == 100);
	CHECK(waitMs(1000, kNoDue, 1, 10) == 10);
	CHECK(waitMs(-5, kNoDue, 0, 100) == 100);
	CHECK(waitMs(kNoDue - 5, kNoDue, 0, 100) == 5);
}

TEST_CASE("a lend without a filter does not sleep while it plays without the turn", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 7, tuned(), 0, kRtcpEveryMs);
	CHECK(idleWaitMs(true, false, 1000, out.nextDue(true)) == 0);
	CHECK(idleWaitMs(true, false, 1000, kNoDue) == 0);

	/* with the turn: until what is due next, between 1 and 100 ms */
	out.tick(1000, true);
	REQUIRE(out.nextDue(true) == 1090);
	CHECK(idleWaitMs(true, true, 1000, out.nextDue(true)) == 90);
	CHECK(idleWaitMs(true, true, 1089, out.nextDue(true)) == 1);
	CHECK(idleWaitMs(true, true, 1090, out.nextDue(true)) == 1);
	CHECK(idleWaitMs(true, true, 1500, out.nextDue(true)) == 1);
	CHECK(idleWaitMs(true, true, 900, out.nextDue(true)) == 100);
	CHECK(idleWaitMs(true, false, 1000, out.nextDue(true)) == 0);

	/* without play: 100 ms */
	CHECK(idleWaitMs(false, true, 1000, out.nextDue(false)) == 100);
	CHECK(idleWaitMs(false, false, 1000, out.nextDue(false)) == 100);
}

TEST_CASE("a lend whose read failed does not pause while it plays without the turn", "[satiprtp]")
{
	/* playing without the turn: none, it takes the turn in the same round */
	CHECK(readErrorWaitMs(true, false, 1000, 1005) == 0);
	CHECK(readErrorWaitMs(true, false, 1000, kNoDue) == 0);

	/* at its turn: until its next due time, at least 1 ms, at most 10 ms */
	CHECK(readErrorWaitMs(true, true, 1000, 1005) == 5);
	CHECK(readErrorWaitMs(true, true, 1000, 1090) == kLendErrorWaitMs);
	CHECK(readErrorWaitMs(true, true, 1000, 990) == kLendWaitMinMs);

	/* without play: the longest */
	CHECK(readErrorWaitMs(false, false, 1000, kNoDue) == kLendErrorWaitMs);
	CHECK(readErrorWaitMs(false, true, 1000, kNoDue) == kLendErrorWaitMs);
}

TEST_CASE("the lend takes the turn with the count and the time of the last packet", "[satiprtp]")
{
	Sink server, lend;
	SenderCount sc(kRtcpEveryMs);
	CHECK_FALSE(sc.lendHasTurn());
	CHECK(sc.serverEmpty(server, 7, 1000));
	REQUIRE(server.rtps.size() == 1);

	/* taken at 1040: its first packet comes at 1090 */
	bool after_yield = true;
	const RtpCount c = sc.takeForLend(after_yield);
	CHECK_FALSE(after_yield);
	CHECK(sc.lendHasTurn());
	CHECK(c.any);
	CHECK(c.last_ms == 1000);
	CHECK(c.seq == 1);
	CHECK(c.packets == 1);
	RtpOut out(lend, 7, tuned(), 0, sc.reportEveryMs());
	out.resume(c, after_yield);
	for (int64_t t = 1040; t < 1090; t += 10)
		out.tick(t, true);
	CHECK(lend.rtps.empty());
	out.tick(1090, true);
	REQUIRE(lend.rtps.size() == 1);
	CHECK(lend.rtps[0].size() == kRtpHeader);
	CHECK(seqOf(lend.rtps[0]) == 1);
	CHECK(stampOf(lend.rtps[0]) == rtpClock(1090));

	/* taken long after: at once */
	Sink server2, lend2;
	SenderCount late(kRtcpEveryMs);
	CHECK(late.serverEmpty(server2, 7, 1000));
	const RtpCount c2 = late.takeForLend(after_yield);
	RtpOut out2(lend2, 7, tuned(), 0, late.reportEveryMs());
	out2.resume(c2, after_yield);
	out2.tick(1500, true);
	REQUIRE(lend2.rtps.size() == 1);
	CHECK(seqOf(lend2.rtps[0]) == 1);
	CHECK(stampOf(lend2.rtps[0]) == rtpClock(1500));
}

TEST_CASE("the server sends no empty packet while the lend has the turn, and a late write of the lend after the "
	  "turn came back is dropped", "[satiprtp]")
{
	Sink server, lend;
	SenderCount sc(kRtcpEveryMs);
	const std::string line = sesLine(tuned(), Signal(), pidsOf(0));
	CHECK(sc.dueOf(1000) == 1000);
	CHECK(sc.serverEmpty(server, 7, 1000));
	CHECK(sc.serverReport(server, 7, 1000, line));
	CHECK(sc.dueOf(1000) == 1090);
	CHECK_FALSE(sc.serverEmpty(server, 7, 1089));

	bool after_yield = false;
	const RtpCount c = sc.takeForLend(after_yield);
	CHECK(sc.dueOf(1100) == kNoDue);
	for (int64_t t = 1090; t <= 1500; t += 10)
	{
		CHECK_FALSE(sc.serverEmpty(server, 7, t));
		CHECK_FALSE(sc.serverReport(server, 7, t, line));
	}
	CHECK(server.tried == 1);
	CHECK(server.rtcps.size() == 1);

	RtpOut out(lend, 7, tuned(), 0, sc.reportEveryMs());
	out.resume(c, after_yield);
	out.tick(1500, true);
	CHECK(sc.lendSet(out.count()));
	CHECK(sc.get().seq == 2);
	CHECK(sc.get().last_ms == 1500);

	sc.backToServer();
	CHECK_FALSE(sc.lendHasTurn());
	RtpCount later = out.count();
	later.seq += 5;
	later.last_ms = 1600;
	CHECK_FALSE(sc.lendSet(later));
	CHECK(sc.get().seq == 2);
	CHECK(sc.get().last_ms == 1500);

	/* the server goes on from the count the lend left while it had the turn */
	CHECK(sc.dueOf(1500) == 1500);
	CHECK(sc.serverEmpty(server, 7, 1590));
	REQUIRE(server.rtps.size() == 2);
	CHECK(seqOf(server.rtps[1]) == 2);
}

TEST_CASE("the RTP timestamp goes on across a change of sender", "[satiprtp]")
{
	/* both senders on the wire one client reads */
	Sink wire;
	SenderCount sc(kRtcpEveryMs);
	CHECK(sc.serverEmpty(wire, 7, 1000));
	// right before the lend takes the turn
	CHECK(sc.serverEmpty(wire, 7, 1090));

	bool after_yield = true;
	RtpCount c = sc.takeForLend(after_yield);
	RtpOut out(wire, 7, tuned(), 0, sc.reportEveryMs());
	out.resume(c, after_yield);
	out.tick(1095, true);
	const Bytes ts = tsPackets(0, 7);
	out.ts(ts.data(), ts.size(), 1100);
	out.tick(1100, true);
	for (int64_t t = 1110; t <= 1190; t += 10)
		out.tick(t, true);
	CHECK(sc.lendSet(out.count()));
	sc.lendYield();

	/* the server after the lend's yield */
	CHECK_FALSE(sc.serverEmpty(wire, 7, 1279));
	CHECK(sc.serverEmpty(wire, 7, 1280));

	/* and the lend again after the server gave it back */
	c = sc.takeForLend(after_yield);
	out.resume(c, after_yield);
	out.tick(1370, true);
	CHECK(sc.lendSet(out.count()));
	sc.backToServer();
	CHECK(sc.serverEmpty(wire, 7, 1460));

	const int64_t at[] = { 1000, 1090, 1100, 1190, 1280, 1370, 1460 };
	REQUIRE(wire.rtps.size() == sizeof(at) / sizeof(at[0]));
	for (size_t i = 0; i < wire.rtps.size(); ++i)
	{
		INFO("packet " << i);
		CHECK(seqOf(wire.rtps[i]) == i);
		CHECK(stampOf(wire.rtps[i]) == rtpClock(at[i]));
	}
}

TEST_CASE("a sender whose clock reading is older than the last packet stamps the time of the last packet",
	  "[satiprtp]")
{
	/* two empty packets read at 990 and 980 after one at 1000 */
	Sink sink;
	RtpCount c;
	unsigned char packet[kRtpMax];
	CHECK(sendRtp(sink, c, packet, 0, 7, 1000));
	CHECK(sendRtp(sink, c, packet, 0, 7, 990));
	CHECK(sendRtp(sink, c, packet, 0, 7, 980));
	REQUIRE(sink.rtps.size() == 3);
	CHECK(stampOf(sink.rtps[1]) == rtpClock(1000));
	CHECK(stampOf(sink.rtps[2]) == rtpClock(1000));
	CHECK(c.last_ms == 1000);
	sink.answer = Datagrams::Lost;
	CHECK_FALSE(sendRtp(sink, c, packet, 0, 7, 970));
	CHECK(c.last_ms == 1000);
	CHECK(c.seq == 4);
	CHECK(c.packets == 3);

	/* data packets of a lend whose reading is older than the server's
	   last packet */
	Sink wire;
	RtpOut out(wire, 7, tuned(), 0, kRtcpEveryMs);
	out.resume(countAt(4, 1000, 1000), true);
	const Bytes ts = tsPackets(0, 7);
	out.ts(ts.data(), ts.size(), 990);
	out.ts(ts.data(), ts.size(), 980);
	REQUIRE(wire.rtps.size() == 2);
	CHECK(stampOf(wire.rtps[0]) == rtpClock(1000));
	CHECK(stampOf(wire.rtps[1]) == rtpClock(1000));
	CHECK(out.count().last_ms == 1000);
	CHECK(out.nextDue(true) == 1090);
	wire.answer = Datagrams::Lost;
	out.ts(ts.data(), ts.size(), 970);
	CHECK(out.count().last_ms == 1000);
	CHECK(out.count().seq == 7);
	CHECK(out.nextDue(true) == 1090);
}

TEST_CASE("a lend that yields drops its waiting packet and leaves the count to the server", "[satiprtp]")
{
	Sink wire;
	SenderCount sc(kRtcpEveryMs);
	bool after_yield = true;
	RtpCount c = sc.takeForLend(after_yield);
	RtpOut out(wire, 7, tuned(), 0, sc.reportEveryMs());
	out.resume(c, after_yield);

	const Bytes full = tsPackets(0, 7);
	const Bytes part = tsPackets(50, 3);
	out.ts(full.data(), full.size(), 1000);
	out.tick(1000, true);
	CHECK(sc.lendSet(out.count()));
	out.ts(part.data(), part.size(), 1010);
	out.tick(1010, true);
	CHECK(sc.lendSet(out.count()));
	REQUIRE(wire.rtps.size() == 1);

	out.drop();
	sc.lendYield();
	CHECK_FALSE(sc.lendHasTurn());
	CHECK(sc.get().seq == 1);
	CHECK(sc.get().last_ms == 1000);

	CHECK_FALSE(sc.serverEmpty(wire, 7, 1089));
	CHECK(sc.serverEmpty(wire, 7, 1090));
	REQUIRE(wire.rtps.size() == 2);
	CHECK(wire.rtps[1].size() == kRtpHeader);
	CHECK(seqOf(wire.rtps[1]) == 1);

	/* what was dropped does not come back with the turn */
	c = sc.takeForLend(after_yield);
	CHECK(after_yield);
	out.resume(c, after_yield);
	for (int64_t t = 1100; t <= 1180; t += 10)
		out.tick(t, true);
	REQUIRE(wire.rtps.size() == 3);
	CHECK(wire.rtps[2].size() == kRtpHeader);
	CHECK(seqOf(wire.rtps[2]) == 2);
	CHECK(stampOf(wire.rtps[2]) == rtpClock(1180));
}

TEST_CASE("the server reports only while it has the turn; the lend reports at once when it takes the turn from "
	  "the server and keeps the beat when it takes it back after its own yield", "[satiprtp]")
{
	Sink server, lend;
	SenderCount sc(40);
	REQUIRE(sc.reportEveryMs() == 40);
	const std::string line = sesLine(tuned(), Signal(), pidsOf(0));

	CHECK(sc.serverEmpty(server, 7, 1000));
	CHECK(sc.serverReport(server, 7, 1000, line));
	CHECK_FALSE(sc.serverReport(server, 7, 1039, line));
	CHECK(sc.dueOf(1039) == 1040);
	CHECK(sc.serverReport(server, 7, 1040, line));
	REQUIRE(server.rtcps.size() == 2);
	CHECK(readAsClient(server.rtcps[1].data(), server.rtcps[1].size()).lock == 0);
	CHECK(reportPackets(server.rtcps[1]) == 1);
	CHECK(reportOctets(server.rtcps[1]) == 0);
	CHECK(reportStamp(server.rtcps[1]) == rtpClock(1040));

	/* from the server: the lend's first report at once, not at 1080 */
	bool after_yield = true;
	RtpCount c = sc.takeForLend(after_yield);
	CHECK_FALSE(after_yield);
	RtpOut out(lend, 7, tuned(), 0, sc.reportEveryMs());
	out.resume(c, after_yield);
	out.tick(1050, true);
	REQUIRE(lend.rtcps.size() == 1);
	CHECK(readAsClient(lend.rtcps[0].data(), lend.rtcps[0].size()).lock == 1);
	CHECK_FALSE(sc.serverReport(server, 7, 1080, line));
	out.tick(1089, true);
	CHECK(lend.rtcps.size() == 1);
	out.tick(1090, true);
	CHECK(lend.rtcps.size() == 2);
	CHECK(sc.lendSet(out.count()));

	/* the lend's yield: the server keeps the beat */
	sc.lendYield();
	CHECK(sc.dueOf(1100) == 1130);
	CHECK_FALSE(sc.serverReport(server, 7, 1129, line));
	CHECK(sc.serverReport(server, 7, 1130, line));
	REQUIRE(server.rtcps.size() == 3);

	/* back after its own yield: the lend keeps it too */
	c = sc.takeForLend(after_yield);
	CHECK(after_yield);
	out.resume(c, after_yield);
	out.tick(1140, true);
	out.tick(1169, true);
	CHECK(lend.rtcps.size() == 2);
	out.tick(1170, true);
	CHECK(lend.rtcps.size() == 3);
	CHECK(sc.lendSet(out.count()));

	/* back to the server: its report at once, and then the lend's at once */
	sc.backToServer();
	CHECK(sc.dueOf(1175) == 1175);
	CHECK(sc.serverReport(server, 7, 1175, line));
	REQUIRE(server.rtcps.size() == 4);
	c = sc.takeForLend(after_yield);
	CHECK_FALSE(after_yield);
	out.resume(c, after_yield);
	out.tick(1180, true);
	CHECK(lend.rtcps.size() == 4);
	CHECK(server.rtcps.size() == 4);
}

TEST_CASE("a report is stamped no earlier than the session's last report and last packet, whoever sent them",
	  "[satiprtp]")
{
	const std::string line = sesLine(tuned(), Signal(), pidsOf(0));
	bool after_yield = true;

	/* The lend reports at 1040, after its packet at 1000; the server's
	   clock reads 1005 when it reports after the lend. */
	Sink lend, server;
	SenderCount sc(40);
	RtpCount c = sc.takeForLend(after_yield);
	RtpOut out(lend, 7, tuned(), 0, sc.reportEveryMs());
	out.resume(c, after_yield);
	out.tick(1000, true);
	out.tick(1040, true);
	REQUIRE(lend.rtps.size() == 1);
	REQUIRE(lend.rtcps.size() == 2);
	CHECK(reportStamp(lend.rtcps[1]) == rtpClock(1040));
	CHECK(sc.lendSet(out.count()));
	sc.backToServer();
	CHECK(sc.serverReport(server, 7, 1005, line));
	REQUIRE(server.rtcps.size() == 1);
	CHECK(reportStamp(server.rtcps[0]) == rtpClock(1040));
	CHECK(sc.get().report_ms == 1040);
	// the beat goes on from the report's time
	CHECK_FALSE(sc.serverReport(server, 7, 1079, line));
	CHECK(sc.serverReport(server, 7, 1080, line));
	CHECK(reportStamp(server.rtcps[1]) == rtpClock(1080));

	/* The lend's last packet came after its last report. */
	Sink lend2, server2;
	SenderCount sc2(kRtcpEveryMs);
	c = sc2.takeForLend(after_yield);
	RtpOut out2(lend2, 7, tuned(), 0, sc2.reportEveryMs());
	out2.resume(c, after_yield);
	out2.tick(1000, true);
	out2.tick(1090, true);
	REQUIRE(lend2.rtps.size() == 2);
	REQUIRE(lend2.rtcps.size() == 1);
	CHECK(sc2.lendSet(out2.count()));
	sc2.backToServer();
	CHECK(sc2.serverReport(server2, 7, 1050, line));
	REQUIRE(server2.rtcps.size() == 1);
	CHECK(reportStamp(server2.rtcps[0]) == rtpClock(1090));
}

TEST_CASE("a beat of reports of 0 ms or less is the default beat", "[satiprtp]")
{
	const int64_t beat = GENERATE(0, -40);
	INFO("beat " << beat);
	SenderCount sc(beat);
	CHECK(sc.reportEveryMs() == kRtcpEveryMs);
	Sink server;
	const std::string line = sesLine(tuned(), Signal(), pidsOf(0));
	CHECK(sc.serverReport(server, 7, 1000, line));
	CHECK_FALSE(sc.serverReport(server, 7, 1000, line));
	CHECK_FALSE(sc.serverReport(server, 7, 1000 + kRtcpEveryMs - 1, line));
	CHECK(sc.serverReport(server, 7, 1000 + kRtcpEveryMs, line));
	CHECK(server.rtcps.size() == 2);
}

namespace
{

/* What a yield calls: it counts the calls and, from another thread, takes
   the count's lock, which that thread gets in time only when the call is
   not made under it. The other thread is waited for after the yield. */
struct Waker
{
	SenderCount *sc;
	int calls;
	bool unlocked;
	std::future<bool> turn;
};

void wakeUp(void *ctx)
{
	Waker *w = static_cast<Waker *>(ctx);
	++w->calls;
	SenderCount *sc = w->sc;
	w->turn = std::async(std::launch::async, [sc] { return sc->lendHasTurn(); });
	w->unlocked = w->turn.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
}

}

TEST_CASE("a yield wakes the server", "[satiprtp]")
{
	SenderCount sc(kRtcpEveryMs);
	Waker w;
	w.sc = &sc;
	w.calls = 0;
	w.unlocked = false;
	sc.setWake(wakeUp, &w);

	/* no turn, no yield */
	sc.lendYield();
	CHECK(w.calls == 0);

	bool after_yield = false;
	sc.takeForLend(after_yield);
	sc.lendYield();
	CHECK(w.calls == 1);
	CHECK(w.unlocked);
	REQUIRE(w.turn.valid());
	CHECK_FALSE(w.turn.get());

	sc.lendYield();
	CHECK(w.calls == 1);

	/* the server taking the turn back wakes nobody */
	sc.takeForLend(after_yield);
	sc.backToServer();
	CHECK(w.calls == 1);

	sc.takeForLend(after_yield);
	sc.lendYield();
	CHECK(w.calls == 2);
	CHECK(w.unlocked);
	if (w.turn.valid())
		CHECK_FALSE(w.turn.get());
}

typedef std::vector<uint16_t> Pids;

TEST_CASE("PIDs join a running filter and leave it", "[satiprtp]")
{
	PidPlan p = pidPlan(pidsOf(0, 17), pidsOf(0, 17), true);
	CHECK(p.empty());

	p = pidPlan(pidsOf(0, 17), pidsOf(0, 17, 100), true);
	CHECK_FALSE(p.empty());
	CHECK_FALSE(p.open);
	CHECK_FALSE(p.close);
	CHECK(p.add == Pids({ 100 }));
	CHECK(p.remove.empty());

	p = pidPlan(pidsOf(0, 17, 100), pidsOf(0, 100), true);
	CHECK_FALSE(p.empty());
	CHECK_FALSE(p.open);
	CHECK_FALSE(p.close);
	CHECK(p.add.empty());
	CHECK(p.remove == Pids({ 17 }));

	// Also where none of the old ones stays.
	p = pidPlan(pidsOf(17, 18), pidsOf(100, 101), true);
	CHECK_FALSE(p.open);
	CHECK_FALSE(p.close);
	CHECK(p.add == Pids({ 100, 101 }));
	CHECK(p.remove == Pids({ 17, 18 }));
}

TEST_CASE("a filter is opened for the first PID and closed with the last", "[satiprtp]")
{
	const std::set<uint16_t> none;

	PidPlan p = pidPlan(none, pidsOf(17, 100), true);
	CHECK_FALSE(p.empty());
	CHECK(p.open);
	CHECK_FALSE(p.close);
	CHECK(p.add == Pids({ 17, 100 }));
	CHECK(p.remove.empty());

	p = pidPlan(pidsOf(17, 100), none, true);
	CHECK_FALSE(p.empty());
	CHECK_FALSE(p.open);
	CHECK(p.close);
	CHECK(p.add.empty());
	CHECK(p.remove.empty());

	CHECK(pidPlan(none, none, true).empty());
}

TEST_CASE("a filter passes PID 0 as long as it runs", "[satiprtp]")
{
	const std::set<uint16_t> none;

	PidPlan p = pidPlan(none, pidsOf(0, 17), true);
	CHECK(p.open);
	CHECK(p.add == Pids({ 17 }));
	p = pidPlan(none, pidsOf(0), true);
	CHECK(p.open);
	CHECK(p.add.empty());

	// It neither joins nor leaves.
	CHECK(pidPlan(pidsOf(0, 17), pidsOf(17), true).empty());
	CHECK(pidPlan(pidsOf(17), pidsOf(0, 17), true).empty());
	CHECK(pidPlan(pidsOf(0), none, true).close);
}

TEST_CASE("a demux that takes no PID away is opened anew for one that goes", "[satiprtp]")
{
	PidPlan p = pidPlan(pidsOf(0, 17, 100), pidsOf(0, 100, 101), false);
	CHECK(p.open);
	CHECK_FALSE(p.close);
	CHECK(p.add == Pids({ 100, 101 }));
	CHECK(p.remove.empty());

	p = pidPlan(pidsOf(0, 17), pidsOf(0, 17, 100), false);
	CHECK_FALSE(p.open);
	CHECK(p.add == Pids({ 100 }));
	CHECK(pidPlan(pidsOf(0, 17), pidsOf(17), false).empty());
	CHECK(pidPlan(pidsOf(0, 17), std::set<uint16_t>(), false).close);
}

/* Demux classes by what they offer a program: the call, the call for their
   friends alone, none. */
struct OpenDemux
{
	Pids gone;
	void removePid(unsigned short pid) { gone.push_back(pid); }
};

class ClosedDemux
{
	public:
		Pids gone;

	private:
		void removePid(unsigned short pid) { gone.push_back(pid); }
};

struct BareDemux
{
	Pids gone;
};

TEST_CASE("a PID is taken out of the filter where the demux offers that to a program", "[satiprtp]")
{
	OpenDemux open;
	CHECK(bool(RemovePid<OpenDemux>::kThere));
	RemovePid<OpenDemux>::call(open, 100);
	CHECK(open.gone == Pids({ 100 }));

	ClosedDemux closed;
	CHECK_FALSE(bool(RemovePid<ClosedDemux>::kThere));
	RemovePid<ClosedDemux>::call(closed, 100);
	CHECK(closed.gone.empty());

	BareDemux bare;
	CHECK_FALSE(bool(RemovePid<BareDemux>::kThere));
	RemovePid<BareDemux>::call(bare, 100);
	CHECK(bare.gone.empty());
}

/* One packet for each pair: its PID and the number it is told by, in byte 4. */
Bytes packetsOf(const std::vector<std::pair<int, int> > &list)
{
	Bytes b(list.size() * kTsPacket, 0xff);
	for (size_t i = 0; i < list.size(); ++i)
	{
		unsigned char *p = &b[i * kTsPacket];
		p[0] = 0x47;
		p[1] = (unsigned char) (0x40 | (list[i].first >> 8));
		p[2] = (unsigned char) list[i].first;
		p[4] = (unsigned char) list[i].second;
	}
	return b;
}

/* The numbers of the packets in the first n bytes from p. */
std::vector<int> numbersIn(const unsigned char *p, size_t n)
{
	std::vector<int> v;
	for (size_t at = 0; at < n; at += kTsPacket)
		v.push_back(p[at + 4]);
	return v;
}

typedef std::vector<int> Numbers;

TEST_CASE("the packets of the PIDs wanted are picked, in their order", "[satiprtp]")
{
	const Bytes ts = packetsOf({ { 0, 0 }, { 0x1fff, 1 }, { 0x100, 2 }, { 0x101, 3 }, { 0x100, 4 }, { 0, 5 },
				     { 1, 6 }, { 0x100, 7 } });

	Bytes b = ts;
	REQUIRE(pickPids(b.data(), b.size(), pidsOf(0x100)) == 3 * kTsPacket);
	CHECK(numbersIn(b.data(), 3 * kTsPacket) == Numbers({ 2, 4, 7 }));
	b.resize(3 * kTsPacket);
	CHECK(b == packetsOf({ { 0x100, 2 }, { 0x100, 4 }, { 0x100, 7 } }));

	b = ts;
	REQUIRE(pickPids(b.data(), b.size(), pidsOf(0, 0x101)) == 3 * kTsPacket);
	CHECK(numbersIn(b.data(), 3 * kTsPacket) == Numbers({ 0, 3, 5 }));

	b = ts;
	CHECK(pickPids(b.data(), b.size(), std::set<uint16_t>()) == 0);
	CHECK(pickPids(b.data(), 0, pidsOf(0)) == 0);
	b = packetsOf({ { 17, 1 }, { 17, 2 } });
	CHECK(pickPids(b.data(), b.size(), pidsOf(17)) == b.size());
	CHECK(b == packetsOf({ { 17, 1 }, { 17, 2 } }));
}

TEST_CASE("a PID that goes leaves the RTP packet being filled, the others stay", "[satiprtp]")
{
	Sink sink;
	RtpOut out(sink, 9, tuned(), 0, kRtcpEveryMs);
	out.setPids(pidsOf(17, 100, 101));
	const Bytes ts = packetsOf({ { 100, 0 }, { 17, 1 }, { 101, 2 }, { 100, 3 }, { 17, 4 } });
	out.ts(ts.data(), ts.size(), 1000);
	CHECK(sink.rtps.empty());

	out.setPids(pidsOf(100, 101));
	const Bytes more = packetsOf({ { 101, 5 }, { 100, 6 }, { 100, 7 }, { 101, 8 } });
	out.ts(more.data(), more.size(), 1010);
	REQUIRE(sink.rtps.size() == 1);
	REQUIRE(sink.rtps[0].size() == kRtpMax);
	CHECK(numbersIn(&sink.rtps[0][kRtpHeader], 7 * kTsPacket) == Numbers({ 0, 2, 3, 5, 6, 7, 8 }));

	// Nothing of a PID that went is left to go out.
	const Bytes last = packetsOf({ { 100, 9 } });
	out.ts(last.data(), last.size(), 1020);
	out.setPids(pidsOf(101));
	out.tick(2000, true);
	REQUIRE(sink.rtps.size() == 2);
	CHECK(sink.rtps[1].size() == kRtpHeader);
}

TEST_CASE("what waits to be sent stays while the lend gives its turn up", "[satiprtp]")
{
	Sink lend, server;
	SenderCount kept(kRtcpEveryMs);
	RtpOut out(lend, 9, tuned(), 0, kRtcpEveryMs);
	bool after_yield = false;
	RtpCount from = kept.takeForLend(after_yield);
	out.resume(from, after_yield);
	const Bytes ts = packetsOf({ { 100, 1 }, { 17, 2 }, { 100, 3 } });
	out.setPids(pidsOf(17, 100));
	out.ts(ts.data(), ts.size(), 1000);
	kept.lendSet(out.count());

	kept.lendYield();
	CHECK(kept.serverEmpty(server, 9, 1010));
	from = kept.takeForLend(after_yield);
	CHECK(after_yield);
	out.resume(from, after_yield);
	out.setPids(pidsOf(100));
	const Bytes more = packetsOf({ { 100, 4 }, { 100, 5 }, { 100, 6 }, { 100, 7 }, { 100, 8 } });
	out.ts(more.data(), more.size(), 1020);
	REQUIRE(lend.rtps.size() == 1);
	CHECK(seqOf(lend.rtps[0]) == 1);
	CHECK(numbersIn(&lend.rtps[0][kRtpHeader], 7 * kTsPacket) == Numbers({ 1, 3, 4, 5, 6, 7, 8 }));
}
