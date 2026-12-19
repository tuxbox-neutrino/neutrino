/*
 * test_satiprtsp.cpp - reading RTSP requests of a SAT>IP client
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, RTSP, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped object with the bytes a client sends: whole
 * requests as satipclient writes them, requests cut in two, several in one
 * buffer, and bytes that are no request.
 */

#include "support/catch.hpp"

#include <driver/satip/satiprtsp.h>

#include <string>

using namespace satip;

namespace
{

Read read(const std::string &bytes, Request &rq, size_t &used)
{
	return readRequest(bytes.data(), bytes.size(), rq, used);
}

Read read(const std::string &bytes, Request &rq)
{
	size_t used;
	return read(bytes, rq, used);
}

const char *const kSetup =
	"SETUP rtsp://192.168.1.2:554/?src=1&freq=11494&pol=h&ro=0.35&msys=dvbs2&mtype=8psk&plts=on"
	"&sr=22000&fec=23&pids=0,16,17 RTSP/1.0\r\n"
	"CSeq: 1\r\n"
	"Transport: RTP/AVP;unicast;client_port=45000-45001\r\n"
	"\r\n";

}

TEST_CASE("a SETUP with client ports is read whole", "[satiprtsp]")
{
	Request rq;
	size_t used;
	REQUIRE(read(kSetup, rq, used) == Got);
	CHECK(used == std::string(kSetup).size());
	CHECK(rq.method == Setup);
	CHECK(rq.uri == "rtsp://192.168.1.2:554/?src=1&freq=11494&pol=h&ro=0.35&msys=dvbs2&mtype=8psk&plts=on"
			"&sr=22000&fec=23&pids=0,16,17");
	CHECK(rq.cseq == 1);
	CHECK(rq.session.empty());
	CHECK(rq.transport == Udp);
	CHECK(rq.port_rtp == 45000);
	CHECK(rq.port_rtcp == 45001);
}

TEST_CASE("a SETUP for interleaved data names TCP", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("SETUP rtsp://192.168.1.2:554/?src=1&freq=11494&pol=h&msys=dvbs&sr=22000 RTSP/1.0\r\n"
		     "CSeq: 1\r\nTransport: RTP/AVP/TCP;interleaved=0-1\r\n\r\n", rq) == Got);
	CHECK(rq.transport == Tcp);
	CHECK(rq.port_rtp == 0);
}

TEST_CASE("a SETUP with a stream and a session carries both", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("SETUP rtsp://192.168.1.2:554/stream=3?src=1&freq=11494&pol=h&msys=dvbs&sr=22000 RTSP/1.0\r\n"
		     "CSeq: 7\r\nSession: 0123456789\r\nTransport: RTP/AVP;unicast;client_port=1400-1401\r\n\r\n",
		     rq) == Got);
	CHECK(rq.method == Setup);
	CHECK(rq.session == "0123456789");
	CHECK(rq.cseq == 7);
}

TEST_CASE("PLAY, OPTIONS and TEARDOWN are told apart, anything else is Other", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("PLAY rtsp://192.168.1.2:554/stream=3?addpids=100,101&delpids=17 RTSP/1.0\r\n"
		     "CSeq: 4\r\nSession: 0123456789\r\n\r\n", rq) == Got);
	CHECK(rq.method == Play);
	CHECK(rq.transport == NoTransport);

	REQUIRE(read("OPTIONS rtsp://192.168.1.2:554/ RTSP/1.0\r\nCSeq: 5\r\n\r\n", rq) == Got);
	CHECK(rq.method == Options);
	CHECK(rq.session.empty());

	REQUIRE(read("TEARDOWN rtsp://192.168.1.2:554/stream=3 RTSP/1.0\r\nCSeq: 6\r\nSession: 0123456789\r\n\r\n",
		     rq) == Got);
	CHECK(rq.method == Teardown);

	REQUIRE(read("DESCRIBE rtsp://192.168.1.2:554/ RTSP/1.0\r\nCSeq: 8\r\nAccept: application/sdp\r\n\r\n",
		     rq) == Got);
	CHECK(rq.method == Other);
	CHECK(rq.cseq == 8);
}

TEST_CASE("the timeout behind a session id is not part of it", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 5\r\nSession: 0123456789;timeout=60\r\n\r\n", rq) == Got);
	CHECK(rq.session == "0123456789");
}

TEST_CASE("header names are read in any case, line ends may be bare", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("SETUP rtsp://h/?freq=1 RTSP/1.0\ncseq: 12\nSESSION:  77 \n"
		     "transport: RTP/AVP;unicast;client_port=2000-2001\n\n", rq) == Got);
	CHECK(rq.cseq == 12);
	CHECK(rq.session == "77");
	CHECK(rq.transport == Udp);
}

TEST_CASE("a request in two segments waits for its end", "[satiprtsp]")
{
	const std::string whole(kSetup);
	Request rq;
	size_t used;
	for (size_t cut = 0; cut < whole.size(); ++cut)
	{
		INFO("cut at " << cut);
		CHECK(read(whole.substr(0, cut), rq, used) == NeedMore);
	}
	CHECK(read(whole, rq, used) == Got);
}

TEST_CASE("two requests in one segment are read one after the other", "[satiprtsp]")
{
	const std::string first("PLAY rtsp://h/stream=1?freq=1 RTSP/1.0\r\nCSeq: 1\r\nSession: 5\r\n\r\n");
	const std::string second("PLAY rtsp://h/stream=1?freq=2 RTSP/1.0\r\nCSeq: 2\r\nSession: 5\r\n\r\n");
	const std::string both = first + second;

	Request rq;
	size_t used;
	REQUIRE(read(both, rq, used) == Got);
	CHECK(used == first.size());
	CHECK(rq.cseq == 1);
	REQUIRE(read(both.substr(used), rq, used) == Got);
	CHECK(used == second.size());
	CHECK(rq.cseq == 2);
}

TEST_CASE("a body is taken with its request", "[satiprtsp]")
{
	const std::string head("SET_PARAMETER rtsp://h/ RTSP/1.0\r\nCSeq: 3\r\nContent-Length: 5\r\n\r\n");
	Request rq;
	size_t used;
	CHECK(read(head + "abc", rq, used) == NeedMore);
	REQUIRE(read(head + "abcdeOPTIONS", rq, used) == Got);
	CHECK(used == head.size() + 5);
	CHECK(rq.method == Other);
}

TEST_CASE("a frame of interleaved data and empty lines are passed over", "[satiprtsp]")
{
	Request rq;
	size_t used;
	const char frame[] = { '$', 1, 0, 3, 'a', 'b', 'c', 'O' };
	CHECK(readRequest(frame, 3, rq, used) == NeedMore);
	CHECK(readRequest(frame, 6, rq, used) == NeedMore);
	REQUIRE(readRequest(frame, sizeof(frame), rq, used) == Skip);
	CHECK(used == 7);

	REQUIRE(read("\r\n\r\nOPTIONS", rq, used) == Skip);
	CHECK(used == 4);
}

TEST_CASE("a request without an end is too long at the limit", "[satiprtsp]")
{
	Request rq;
	std::string big("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nX: ");
	big.append(kMaxRequest, 'a');
	CHECK(read(big.substr(0, kMaxRequest - 1), rq) == NeedMore);
	CHECK(read(big.substr(0, kMaxRequest), rq) == TooLong);
	CHECK(read(big, rq) == TooLong);

	const char frame[] = { '$', 0, (char) 0xff, (char) 0xff };
	size_t used;
	CHECK(readRequest(frame, sizeof(frame), rq, used) == TooLong);

	CHECK(read("SET_PARAMETER rtsp://h/ RTSP/1.0\r\nCSeq: 3\r\nContent-Length: 5000\r\n\r\n", rq) == TooLong);
}

TEST_CASE("bytes that are no request are refused", "[satiprtsp]")
{
	Request rq;
	CHECK(read(std::string("\x01\x02\x03\x00\xff\r\n\r\n", 9), rq) == Bad);
	CHECK(read("GARBAGE\r\n\r\n", rq) == Bad);
	CHECK(read("OPTIONS  RTSP/1.0\r\nCSeq: 1\r\n\r\n", rq) == Bad);
	CHECK(read("OPTIONS rtsp://h/ HTTP/1.1\r\nCSeq: 1\r\n\r\n", rq) == Bad);
	CHECK(read("OPTIONS rtsp://h/ RTSP/1.0\r\nno colon here\r\n\r\n", rq) == Bad);
	CHECK(read("OPTIONS rtsp://h/ RTSP/1.0\r\nSession: 5\r\n\r\n", rq) == Bad);
	CHECK(read("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: x\r\n\r\n", rq) == Bad);
	CHECK(read("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nContent-Length: -1\r\n\r\n", rq) == Bad);
}

TEST_CASE("a header read here is taken once, a second one of it is refused", "[satiprtsp]")
{
	Request rq;
	const std::string first("PLAY rtsp://h/stream=1 RTSP/1.0\r\n");
	CHECK(read(first + "CSeq: 1\r\nCSeq: 2\r\n\r\n", rq) == Bad);
	CHECK(read(first + "CSeq: 1\r\ncseq: 1\r\n\r\n", rq) == Bad);
	CHECK(read(first + "CSeq: 1\r\nSession: 5\r\nSession: 6\r\n\r\n", rq) == Bad);
	CHECK(read(first + "CSeq: 1\r\nTransport: RTP/AVP;unicast;client_port=2000-2001\r\n"
			   "Transport: RTP/AVP;unicast;client_port=3000-3001\r\n\r\n", rq) == Bad);
	/* the second length would move where the next request begins */
	CHECK(read(first + "CSeq: 1\r\nContent-Length: 0\r\nContent-Length: 40\r\n\r\n", rq) == Bad);

	/* other headers may repeat */
	CHECK(read(first + "CSeq: 1\r\nAccept: a\r\nAccept: b\r\n\r\n", rq) == Got);
}

TEST_CASE("a carriage return stands only before a line feed", "[satiprtsp]")
{
	Request rq;
	CHECK(read("PLAY rtsp://h/stream=1?a\rb RTSP/1.0\r\nCSeq: 1\r\n\r\n", rq) == Bad);
	CHECK(read("PLAY rtsp://h/stream=1 RTSP/1.0\r\nCSeq: 1\r\nUser-Agent: a\rb\r\n\r\n", rq) == Bad);
	CHECK(read("PLAY rtsp://h/stream=1 RTSP/1.0\r\r\nCSeq: 1\r\n\r\n", rq) == Bad);
	/* the last byte so far may be one: what follows decides */
	CHECK(read("PLAY rtsp://h/stream=1 RTSP/1.0\r", rq) == NeedMore);
}

TEST_CASE("an empty line between requests ends as a line in one does", "[satiprtsp]")
{
	Request rq;
	size_t used = 99;
	const std::string lines("\r\n\n\r\nOPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	CHECK(readRequest(lines.data(), lines.size(), rq, used) == Skip);
	CHECK(used == 5);

	const std::string lone("\r\rOPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	CHECK(readRequest(lone.data(), lone.size(), rq, used) == Bad);
	const std::string before("\n\rOPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\n\r\n");
	CHECK(readRequest(before.data(), before.size(), rq, used) == Bad);

	/* a carriage return with nothing behind it yet */
	CHECK(readRequest("\r", 1, rq, used) == NeedMore);
	CHECK(used == 0);
	CHECK(readRequest("\n\r", 2, rq, used) == Skip);
	CHECK(used == 1);
}

TEST_CASE("more header lines than the limit are refused", "[satiprtsp]")
{
	std::string rq_text("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\n");
	for (int i = 1; i < kMaxHeaders; ++i)
		rq_text += "X: y\r\n";
	Request rq;
	CHECK(read(rq_text + "\r\n", rq) == Got);
	CHECK(read(rq_text + "X: y\r\n\r\n", rq) == Bad);
}

TEST_CASE("a transport that is neither is marked as such", "[satiprtsp]")
{
	const std::string head("SETUP rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nTransport: ");
	Request rq;
	const char *const bad[] = {
		"RTP/AVP;multicast;port=5000-5001",
		"RTP/AVP;unicast",
		"RTP/AVP;client_port=5000-5001",
		"RTP/AVP;unicast;client_port=5000",
		"RTP/AVP;unicast;client_port=5000-5002",
		"RTP/AVP;unicast;client_port=80-81",
		"RTP/AVP;unicast;client_port=65535-65536",
		"RTP/AVP;unicast;client_port=a-b",
		"RTP/SAVP;unicast;client_port=5000-5001",
		"",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
	{
		INFO(bad[i]);
		REQUIRE(read(head + bad[i] + "\r\n\r\n", rq) == Got);
		CHECK(rq.transport == BadTransport);
	}
	REQUIRE(read(head + "RTP/AVP/UDP;unicast;destination=10.0.0.1;client_port=65534-65535\r\n\r\n", rq) == Got);
	CHECK(rq.transport == Udp);
	CHECK(rq.port_rtcp == 65535);
}

TEST_CASE("a response carries its status, the sequence number and its headers", "[satiprtsp]")
{
	Headers h;
	h.push_back(std::make_pair("Session", "0123456789;timeout=60"));
	h.push_back(std::make_pair("com.ses.streamID", "3"));
	CHECK(response(200, 7, h) ==
	      "RTSP/1.0 200 OK\r\nCSeq: 7\r\nSession: 0123456789;timeout=60\r\ncom.ses.streamID: 3\r\n\r\n");
	CHECK(response(461, 2, Headers()) == "RTSP/1.0 461 Unsupported Transport\r\nCSeq: 2\r\n\r\n");
	CHECK(response(454, 0, Headers()) == "RTSP/1.0 454 Session Not Found\r\nCSeq: 0\r\n\r\n");
	CHECK(response(599, 1, Headers()) == "RTSP/1.0 599 Error\r\nCSeq: 1\r\n\r\n");
}
