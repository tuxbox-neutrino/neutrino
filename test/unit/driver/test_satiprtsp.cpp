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

#include <string.h>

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

TEST_CASE("the methods the server knows are told apart, anything else is Other", "[satiprtsp]")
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
	CHECK(rq.method == Describe);
	CHECK(rq.cseq == 8);
	CHECK(rq.uri == "rtsp://192.168.1.2:554/");

	REQUIRE(read("GET_PARAMETER rtsp://192.168.1.2:554/ RTSP/1.0\r\nCSeq: 9\r\n\r\n", rq) == Got);
	CHECK(rq.method == Other);
	CHECK(rq.cseq == 9);
	// A method of that name in RTSP is none of HTTP.
	REQUIRE(read("GET rtsp://192.168.1.2:554/desc.xml RTSP/1.0\r\nCSeq: 10\r\n\r\n", rq) == Got);
	CHECK(rq.method == Other);
}

TEST_CASE("what a client accepts is read from any spelling of the header's name", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("DESCRIBE rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nAccept: application/sdp\r\n\r\n", rq) == Got);
	CHECK(rq.accept == "application/sdp");
	REQUIRE(read("DESCRIBE rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\naCCEPT:  text/plain \r\n\r\n", rq) == Got);
	CHECK(rq.accept == "text/plain");
	// None named: nothing left over from the request before.
	REQUIRE(read("DESCRIBE rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\n\r\n", rq) == Got);
	CHECK(rq.accept.empty());
	// Named twice: both count.
	REQUIRE(read("DESCRIBE rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nAccept: text/plain\r\nAccept: application/sdp\r\n\r\n",
		     rq) == Got);
	CHECK(rq.accept == "text/plain, application/sdp");
}

TEST_CASE("the name a client gives itself is read from its User-Agent header", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("SETUP rtsp://h/?src=1 RTSP/1.0\r\nCSeq: 1\r\nUser-Agent: TestClient/1.0 (box)\r\n\r\n", rq) == Got);
	CHECK(rq.agent == "TestClient/1.0 (box)");
	// None named: nothing left over from the request before.
	REQUIRE(read(kSetup, rq) == Got);
	CHECK(rq.agent.empty());
}

TEST_CASE("the User-Agent header is read in any spelling of its name, in an HTTP request as well", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read("DESCRIBE rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nuser-agent:  lower \r\n\r\n", rq) == Got);
	CHECK(rq.agent == "lower");
	REQUIRE(read("DESCRIBE rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nUSER-AGENT:UPPER\r\n\r\n", rq) == Got);
	CHECK(rq.agent == "UPPER");
	REQUIRE(read("GET /desc.xml HTTP/1.1\r\nHost: h\r\nUser-agent: Player/3\r\n\r\n", rq) == Got);
	CHECK(rq.agent == "Player/3");
}

TEST_CASE("a client name past the limit is cut to it", "[satiprtsp]")
{
	Request rq;
	const std::string first("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nUser-Agent: ");
	REQUIRE(read(first + std::string(kMaxAgent, 'a') + "\r\n\r\n", rq) == Got);
	CHECK(rq.agent == std::string(kMaxAgent, 'a'));
	REQUIRE(read(first + std::string(kMaxAgent, 'a') + "b\r\n\r\n", rq) == Got);
	CHECK(rq.agent == std::string(kMaxAgent, 'a'));
	REQUIRE(read(first + std::string(300, 'c') + "\r\n\r\n", rq) == Got);
	CHECK(rq.agent == std::string(kMaxAgent, 'c'));
}

TEST_CASE("bytes of a client name that are no printable ASCII become question marks", "[satiprtsp]")
{
	Request rq;
	const std::string first("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nUser-Agent: ");
	REQUIRE(read(first + "K\xc3\xbc" "che\tTV\x80 ~\xff!\r\n\r\n", rq) == Got);
	CHECK(rq.agent == "K??che?TV? ~?!");
	// Cut first: a byte past the limit does not count.
	REQUIRE(read(first + std::string(kMaxAgent - 1, 'a') + "\xc3\xbc\r\n\r\n", rq) == Got);
	CHECK(rq.agent == std::string(kMaxAgent - 1, 'a') + "?");
}

TEST_CASE("of two User-Agent headers the first one names the client", "[satiprtsp]")
{
	Request rq;
	const std::string first("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\n");
	REQUIRE(read(first + "User-Agent: first\r\nUser-Agent: second\r\n\r\n", rq) == Got);
	CHECK(rq.agent == "first");
	// Also where the first one is empty.
	REQUIRE(read(first + "User-Agent:\r\nUser-Agent: second\r\n\r\n", rq) == Got);
	CHECK(rq.agent.empty());
}

TEST_CASE("an HTTP GET is read with its path, any other HTTP request is refused", "[satiprtsp]")
{
	Request rq;
	size_t used = 0;
	const std::string get = "GET /desc.xml HTTP/1.1\r\nHost: 192.168.1.2:554\r\nUser-Agent: any\r\n"
				"Accept: */*\r\n\r\n";
	REQUIRE(read(get + "OPTIONS", rq, used) == Got);
	CHECK(used == get.size());
	CHECK(rq.method == HttpGet);
	CHECK(rq.uri == "/desc.xml");
	CHECK(rq.cseq == 0);
	CHECK(rq.session.empty());
	CHECK(rq.transport == NoTransport);

	REQUIRE(read("GET /icons/sm.png HTTP/1.0\r\n\r\n", rq) == Got);
	CHECK(rq.method == HttpGet);
	CHECK(rq.uri == "/icons/sm.png");
	// What only RTSP reads means nothing here, however often it comes.
	REQUIRE(read("GET / HTTP/1.1\r\nHost: box\r\nCSeq: 7\r\nCSeq: x\r\nSession: a\r\nSession: b\r\n"
		     "Transport: RTP/AVP;unicast;client_port=5000-5001\r\n\r\n", rq) == Got);
	CHECK(rq.method == HttpGet);
	CHECK(rq.cseq == 0);
	CHECK(rq.session.empty());
	CHECK(rq.transport == NoTransport);
	// The length of a body counts as in RTSP.
	REQUIRE(read("GET / HTTP/1.0\r\nContent-Length: 2\r\n\r\nabGET", rq, used) == Got);
	CHECK(used == 39);
	CHECK(read("GET / HTTP/1.0\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\nab", rq) == Bad);

	CHECK(read("GET /desc.xml HTTP/1.1\r\nHost: 192.168.1.2:554\r\n", rq) == NeedMore);
	CHECK(read("POST /desc.xml HTTP/1.1\r\nContent-Length: 0\r\n\r\n", rq) == Bad);
	CHECK(read("HEAD /desc.xml HTTP/1.1\r\n\r\n", rq) == Bad);
	CHECK(read("get /desc.xml HTTP/1.1\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/2.0\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.1x\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.0\r\nno colon here\r\n\r\n", rq) == Bad);

	// Without an end it is too long at the same limit as a request of the server's own protocol.
	std::string endless = "GET /desc.xml HTTP/1.1\r\nX: ";
	endless.resize(kMaxRequest, 'x');
	CHECK(read(endless, rq) == TooLong);
	endless.resize(kMaxRequest - 1);
	CHECK(read(endless, rq) == NeedMore);
}

TEST_CASE("an HTTP GET names its host once and carries no coded body", "[satiprtsp]")
{
	Request rq;
	// HTTP/1.1 asks for the header, HTTP/1.0 does without it.
	CHECK(read("GET /desc.xml HTTP/1.1\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.1\r\nUser-Agent: any\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.1\r\nhost: box\r\n\r\n", rq) == Got);
	CHECK(read("GET /desc.xml HTTP/1.1\r\nHost:\r\n\r\n", rq) == Got);
	CHECK(read("GET /desc.xml HTTP/1.0\r\n\r\n", rq) == Got);
	CHECK(read("GET /desc.xml HTTP/1.0\r\nHost: box\r\n\r\n", rq) == Got);
	// Two of them: which one counts is not for this side to pick.
	CHECK(read("GET /desc.xml HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.1\r\nHost: a\r\nHOST: a\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.0\r\nHost: a\r\nHost: b\r\n\r\n", rq) == Bad);
	// A body in a coding is none this side reads: where the request ends cannot be told.
	CHECK(read("GET /desc.xml HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.1\r\nHost: a\r\ntransfer-encoding: identity\r\n\r\n", rq) == Bad);
	CHECK(read("GET /desc.xml HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n", rq) == Bad);
	// In the server's own protocol neither header is read.
	CHECK(read("OPTIONS rtsp://h/ RTSP/1.0\r\nCSeq: 1\r\nHost: a\r\nHost: b\r\n"
		   "Transfer-Encoding: chunked\r\n\r\n", rq) == Got);
}

TEST_CASE("what begins like an HTTP request is told from the rest", "[satiprtsp]")
{
	const std::string get = "GET /desc.xml HTTP/1.1\r\nX: y\r\n\r\n";
	CHECK(httpRequestLine(get.data(), get.size()));
	// Whatever it asks for and in whichever version, with or without the rest.
	const std::string post = "POST /a b HTTP/2.0\nrest";
	CHECK(httpRequestLine(post.data(), post.size()));
	const std::string open = "HEAD / HTTP/1.0";
	CHECK(httpRequestLine(open.data(), open.size()));
	CHECK(httpRequestLine(open.data(), open.size() - 3));
	// Blanks behind the last word are not part of it.
	const std::string padded = "GET /desc.xml HTTP/1.1 \t\r\nX: y\r\n\r\n";
	CHECK(httpRequestLine(padded.data(), padded.size()));

	const char *const others[] = { "OPTIONS rtsp://h/ RTSP/1.0\r\nX: HTTP/1.1\r\n\r\n", "GET /desc.xml\r\n\r\n",
				       "HTTP/1.1\r\n\r\n", "GET /HTTP/1.1\r\n\r\n", "GET / http/1.1\r\n\r\n",
				       "\r\nGET / HTTP/1.1\r\n\r\n", "\x01\x02 nonsense\r\n\r\n", "GET / HTTP/1.1 x\r\n\r\n",
				       "   \r\n\r\n", "" };
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
	{
		INFO(i);
		CHECK_FALSE(httpRequestLine(others[i], strlen(others[i])));
	}
	CHECK_FALSE(httpRequestLine(get.data(), 0));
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
	CHECK(response(406, 3, Headers()) == "RTSP/1.0 406 Not Acceptable\r\nCSeq: 3\r\n\r\n");
}

TEST_CASE("a response with a body names its length", "[satiprtsp]")
{
	Headers h;
	h.push_back(std::make_pair("Content-Type", "application/sdp"));
	CHECK(response(200, 7, h, "v=0\r\ns=x\r\n") ==
	      "RTSP/1.0 200 OK\r\nCSeq: 7\r\nContent-Type: application/sdp\r\nContent-Length: 10\r\n\r\nv=0\r\ns=x\r\n");
	// No body, no length.
	CHECK(response(200, 7, h, "") == "RTSP/1.0 200 OK\r\nCSeq: 7\r\nContent-Type: application/sdp\r\n\r\n");
}

TEST_CASE("Connection: close is read in any case, with or without the blank", "[satiprtsp]")
{
	const char *const headers[] = {
		"Connection: close\r\n",
		"Connection:close\r\n",
		"connection: Close\r\n",
		"CONNECTION:   CLOSE \t\r\n",
	};
	for (size_t i = 0; i < sizeof(headers) / sizeof(headers[0]); ++i)
	{
		Request rq;
		REQUIRE(read(std::string("OPTIONS rtsp://192.0.2.1/ RTSP/1.0\r\nCSeq: 2\r\n") + headers[i] + "\r\n", rq) == Got);
		CHECK(rq.close);
	}
	// In an HTTP request as well.
	Request get;
	REQUIRE(read("GET /desc.xml HTTP/1.0\r\nConnection: close\r\n\r\n", get) == Got);
	CHECK(get.close);
}

TEST_CASE("close among other tokens counts, keep-alive does not", "[satiprtsp]")
{
	const std::string head = "OPTIONS rtsp://192.0.2.1/ RTSP/1.0\r\nCSeq: 2\r\n";
	Request rq;
	REQUIRE(read(head + "Connection: keep-alive, close\r\n\r\n", rq) == Got);
	CHECK(rq.close);
	REQUIRE(read(head + "Connection: Upgrade,close\r\n\r\n", rq) == Got);
	CHECK(rq.close);
	REQUIRE(read(head + "Connection: keep-alive\r\nConnection: close\r\n\r\n", rq) == Got);
	CHECK(rq.close);
	REQUIRE(read(head + "Connection: Keep-Alive\r\n\r\n", rq) == Got);
	CHECK_FALSE(rq.close);
	// A token is a whole word.
	REQUIRE(read(head + "Connection: closed, unclose\r\n\r\n", rq) == Got);
	CHECK_FALSE(rq.close);
	REQUIRE(read(head + "Connection:\r\n\r\n", rq) == Got);
	CHECK_FALSE(rq.close);
}

TEST_CASE("a request without the header keeps its connection", "[satiprtsp]")
{
	Request rq;
	REQUIRE(read(kSetup, rq) == Got);
	CHECK_FALSE(rq.close);
	// What one request said does not stay with the next one read into the same place.
	REQUIRE(read("OPTIONS rtsp://192.0.2.1/ RTSP/1.0\r\nCSeq: 2\r\nConnection: close\r\n\r\n", rq) == Got);
	REQUIRE(rq.close);
	REQUIRE(read("OPTIONS rtsp://192.0.2.1/ RTSP/1.0\r\nCSeq: 3\r\n\r\n", rq) == Got);
	CHECK_FALSE(rq.close);
}

TEST_CASE("an empty Session header is a header, not none", "[satiprtsp]")
{
	const std::string head = "PLAY rtsp://192.0.2.1/stream=1 RTSP/1.0\r\nCSeq: 4\r\n";
	Request rq;
	REQUIRE(read(head + "Session:\r\n\r\n", rq) == Got);
	CHECK(rq.has_session);
	CHECK(rq.session.empty());
	REQUIRE(read(head + "Session: ;timeout=60\r\n\r\n", rq) == Got);
	CHECK(rq.has_session);
	CHECK(rq.session.empty());
	REQUIRE(read(head + "Session: 0123456789;timeout=60\r\n\r\n", rq) == Got);
	CHECK(rq.has_session);
	CHECK(rq.session == "0123456789");
	REQUIRE(read(head + "\r\n", rq) == Got);
	CHECK_FALSE(rq.has_session);
	CHECK(rq.session.empty());
}

TEST_CASE("the base of the server's addresses names the port only when it is not the usual one", "[satiprtsp]")
{
	CHECK(rtspBase("192.168.1.2", 554) == "rtsp://192.168.1.2/");
	CHECK(rtspBase("192.168.1.2", 8554) == "rtsp://192.168.1.2:8554/");
	CHECK(rtspBase("10.0.0.1", 1) == "rtsp://10.0.0.1:1/");
}
