/*
 * test_satipquery.cpp - the parameters of a SAT>IP request
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, request parameters, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped object with the URIs a client sends and with
 * ones no client should send, and follow the set of PIDs through requests.
 */

#include "support/catch.hpp"

#include <driver/satip/satipquery.h>

#include <set>
#include <string>
#include <vector>

using namespace satip;

namespace
{

std::vector<uint16_t> list(uint16_t a, uint16_t b = 0xffff, uint16_t c = 0xffff, uint16_t d = 0xffff)
{
	std::vector<uint16_t> v(1, a);
	if (b != 0xffff) v.push_back(b);
	if (c != 0xffff) v.push_back(c);
	if (d != 0xffff) v.push_back(d);
	return v;
}

std::set<uint16_t> setOf(const std::vector<uint16_t> &v)
{
	return std::set<uint16_t>(v.begin(), v.end());
}

QueryResult parse(const std::string &query, Query &q)
{
	return parseQuery("rtsp://192.168.1.2:554/" + query, q);
}

QueryResult parse(const std::string &query)
{
	Query q;
	return parse(query, q);
}

const char *const kTune = "src=1&freq=11494&pol=h&msys=dvbs2&sr=22000";

}

TEST_CASE("the tune data of a SETUP are read as the client writes them", "[satipquery]")
{
	Query q;
	REQUIRE(parse("?src=2&freq=11494&pol=v&ro=0.35&msys=dvbs2&mtype=8psk&plts=on&sr=22000&fec=23"
		      "&pids=0,16,17", q) == QueryOk);
	CHECK(q.stream == -1);
	CHECK(q.has_tune);
	CHECK(q.ask.src == 2);
	CHECK(q.ask.s2);
	CHECK(q.ask.freq_khz == 11494000);
	CHECK(q.ask.pol == 1);
	CHECK(q.ask.sr_ksym == 22000);
	CHECK(q.ask.isi == -1);
	CHECK(q.ask.gold == 0);
	CHECK(q.pids_set);
	CHECK(q.pids == list(0, 16, 17));
	CHECK(q.namesPids());
}

TEST_CASE("a frequency may carry a decimal part", "[satipquery]")
{
	Query q;
	REQUIRE(parse("?freq=11493.75&pol=h&msys=dvbs&sr=22000", q) == QueryOk);
	CHECK(q.ask.freq_khz == 11493750);
	CHECK_FALSE(q.ask.s2);
	CHECK(q.ask.src == 1);
	REQUIRE(parse("?freq=12187.5&pol=h&msys=dvbs&sr=27500", q) == QueryOk);
	CHECK(q.ask.freq_khz == 12187500);

	CHECK(parse("?freq=11494.&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?freq=.5&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?freq=0&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?freq=abc&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?freq=1000000&pol=h&msys=dvbs&sr=22000") == QueryBad);
}

TEST_CASE("the four polarisations are told apart", "[satipquery]")
{
	Query q;
	REQUIRE(parse("?freq=11494&pol=h&msys=dvbs&sr=22000", q) == QueryOk);
	CHECK(q.ask.pol == 0);
	REQUIRE(parse("?freq=11494&pol=l&msys=dvbs&sr=22000", q) == QueryOk);
	CHECK(q.ask.pol == 2);
	REQUIRE(parse("?freq=11494&pol=r&msys=dvbs&sr=22000", q) == QueryOk);
	CHECK(q.ask.pol == 3);
	CHECK(parse("?freq=11494&pol=x&msys=dvbs&sr=22000") == QueryBad);
}

TEST_CASE("a stream id in the path is read with and without a query", "[satipquery]")
{
	Query q;
	REQUIRE(parseQuery("rtsp://192.168.1.2:554/stream=5?addpids=100,101&delpids=17", q) == QueryOk);
	CHECK(q.stream == 5);
	CHECK_FALSE(q.has_tune);
	CHECK_FALSE(q.pids_set);
	CHECK(q.addpids == list(100, 101));
	CHECK(q.delpids == list(17));
	CHECK(q.namesPids());

	REQUIRE(parseQuery("rtsp://192.168.1.2/stream=12", q) == QueryOk);
	CHECK(q.stream == 12);
	CHECK_FALSE(q.namesPids());

	REQUIRE(parseQuery("/stream=7?pids=none", q) == QueryOk);
	CHECK(q.stream == 7);
	CHECK(q.pids_set);
	CHECK(q.pids.empty());
	CHECK(q.namesPids());

	REQUIRE(parseQuery("rtsp://192.168.1.2:554/", q) == QueryOk);
	CHECK(q.stream == -1);
	REQUIRE(parseQuery("rtsp://192.168.1.2:554", q) == QueryOk);
	CHECK(q.stream == -1);
	REQUIRE(parseQuery("*", q) == QueryOk);
	CHECK(q.stream == -1);

	CHECK(parseQuery("rtsp://192.168.1.2/stream=", q) == QueryBad);
	CHECK(parseQuery("rtsp://192.168.1.2/stream=x?pids=0", q) == QueryBad);
}

TEST_CASE("a path that names neither the server nor a stream is told from one that does", "[satipquery]")
{
	Query q;
	const char *const known[] = { "rtsp://192.168.1.2:554/", "rtsp://192.168.1.2:554", "rtsp://192.168.1.2/stream=3",
				      "rtsp://192.168.1.2/?src=1&freq=11954&pol=h&msys=dvbs&sr=27500&pids=0",
				      "rtsp://192.168.1.2/stream=3?addpids=100", "/", "", "/stream=3" };
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
	{
		INFO(known[i]);
		REQUIRE(parseQuery(known[i], q) == QueryOk);
		CHECK_FALSE(q.other_path);
	}
	const char *const other[] = { "rtsp://192.168.1.2:554/desc.xml", "/desc.xml", "*", "rtsp://192.168.1.2/stream",
				      "rtsp://192.168.1.2/a/stream=3", "rtsp://192.168.1.2/icons/sm.png?pids=0" };
	for (size_t i = 0; i < sizeof(other) / sizeof(other[0]); ++i)
	{
		INFO(other[i]);
		REQUIRE(parseQuery(other[i], q) == QueryOk);
		CHECK(q.other_path);
		CHECK(q.stream == -1);
	}
	// The path is told whatever the query is.
	CHECK(parseQuery("rtsp://192.168.1.2/desc.xml?freq=x", q) == QueryBad);
	CHECK(q.other_path);
	CHECK(parseQuery("rtsp://192.168.1.2/desc.xml?freq=474&msys=dvbt&pol=h&sr=1", q) == QueryRefused);
	CHECK(q.other_path);
	// A scheme stands before the path: what looks like one behind the question mark belongs to the query.
	const char *const queried[] = { "/desc.xml?x=http://192.168.1.3/", "desc.xml?x=http://192.168.1.3/",
					"/desc.xml?x=rtsp://192.168.1.3/stream=5" };
	for (size_t i = 0; i < sizeof(queried) / sizeof(queried[0]); ++i)
	{
		INFO(queried[i]);
		parseQuery(queried[i], q);
		CHECK(q.other_path);
		CHECK(q.stream == -1);
	}
	parseQuery("/stream=3?x=rtsp://192.168.1.3/stream=5", q);
	CHECK(q.stream == 3);
	parseQuery("/?x=rtsp://192.168.1.3/desc.xml", q);
	CHECK_FALSE(q.other_path);
	parseQuery("rtsp://192.168.1.2/stream=3?x=rtsp://192.168.1.3/stream=5", q);
	CHECK(q.stream == 3);
	// The name of the server ends at the first slash or question mark behind the scheme.
	const char *const bare[] = { "rtsp://192.168.1.2?x=/stream=5", "rtsp://192.168.1.2:554?x=rtsp://192.168.1.3/stream=5",
				     "rtsp://192.168.1.2?x=/desc.xml" };
	for (size_t i = 0; i < sizeof(bare) / sizeof(bare[0]); ++i)
	{
		INFO(bare[i]);
		parseQuery(bare[i], q);
		CHECK_FALSE(q.other_path);
		CHECK(q.stream == -1);
	}
	REQUIRE(parseQuery("rtsp://192.168.1.2:554?pids=0,17", q) == QueryOk);
	CHECK_FALSE(q.other_path);
	CHECK(q.stream == -1);
	CHECK(q.pids_set);
	CHECK(q.pids.size() == 2);
	// The flag of one request does not stay for the next.
	REQUIRE(parseQuery("rtsp://192.168.1.2/", q) == QueryOk);
	CHECK_FALSE(q.other_path);
}

TEST_CASE("a multistream request carries its stream id and Gold code", "[satipquery]")
{
	Query q;
	REQUIRE(parse(std::string("?") + kTune + "&isi=4&plsc=8", q) == QueryOk);
	CHECK(q.ask.isi == 4);
	CHECK(q.ask.gold == 8);

	REQUIRE(parse(std::string("?") + kTune + "&isi=4&plsm=gold&plsc=262142", q) == QueryOk);
	CHECK(q.ask.gold == 262142);

	REQUIRE(parse(std::string("?") + kTune + "&isi=4&plsm=root&plsc=1", q) == QueryOk);
	CHECK(q.ask.gold == 0);
	REQUIRE(parse(std::string("?") + kTune + "&plsc=131072&plsm=root&isi=0", q) == QueryOk);
	CHECK(q.ask.gold == 1);
	CHECK(q.ask.isi == 0);

	CHECK(parse(std::string("?") + kTune + "&isi=256") == QueryBad);
	CHECK(parse(std::string("?") + kTune + "&isi=4&plsc=262143") == QueryBad);
	CHECK(parse(std::string("?") + kTune + "&isi=4&plsm=root&plsc=0") == QueryBad);
	CHECK(parse(std::string("?") + kTune + "&isi=4&plsm=other&plsc=1") == QueryBad);
	CHECK(parse(std::string("?") + kTune + "&isi=4&plsm=combo&plsc=1") == QueryRefused);
}

TEST_CASE("what this server does not serve is refused, not called malformed", "[satipquery]")
{
	CHECK(parse("?freq=474&msys=dvbt&pol=h&sr=6900") == QueryRefused);
	CHECK(parse("?freq=346&msys=dvbc&pol=h&sr=6900") == QueryRefused);
	CHECK(parse(std::string("?") + kTune + "&pids=all") == QueryRefused);
	CHECK(parse(std::string("?") + kTune + "&plsc=1&plsm=combo") == QueryRefused);
}

TEST_CASE("cable and terrestrial are refused as a client asks for them", "[satipquery]")
{
	/* no polarisation, terrestrial no symbol rate either */
	CHECK(parse("?freq=346&msys=dvbc&mtype=256qam&sr=6900&pids=0,16,17") == QueryRefused);
	CHECK(parse("?freq=114&msys=dvbc2&mtype=256qam&sr=6900") == QueryRefused);
	CHECK(parse("?freq=474&bw=8&msys=dvbt&tmode=8k&mtype=64qam&gi=14&fec=23&pids=0") == QueryRefused);
	CHECK(parse("?freq=474.5&bw=8&msys=dvbt2&tmode=32k&plp=0") == QueryRefused);

	/* a value that is malformed for any system still is */
	CHECK(parse("?freq=abc&msys=dvbc&sr=6900") == QueryBad);
	CHECK(parse("?freq=474&msys=dvbt&pids=9000") == QueryBad);

	/* a system that is none */
	CHECK(parse("?freq=474&msys=atsc&pol=h&sr=6900") == QueryBad);
	CHECK(parse("?freq=11494&pol=h&msys=&sr=22000") == QueryBad);
	CHECK(parse("?freq=11494&pol=h&msys=DVBS&sr=22000") == QueryBad);
}

TEST_CASE("tune data need frequency, polarisation, symbol rate and system", "[satipquery]")
{
	CHECK(parse("?pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?freq=11494&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?freq=11494&pol=h&sr=22000") == QueryBad);
	CHECK(parse("?freq=11494&pol=h&msys=dvbs") == QueryBad);
	CHECK(parse("?freq=11494&pol=h&msys=dvbs&sr=0") == QueryBad);

	/* a source alone tunes nothing */
	Query q;
	REQUIRE(parse("?src=1&pids=0", q) == QueryOk);
	CHECK_FALSE(q.has_tune);
}

TEST_CASE("keys this server does not use are passed over, a tuner number is only checked", "[satipquery]")
{
	Query q;
	REQUIRE(parse(std::string("?fe=2&") + kTune + "&fec=34&mtype=qpsk&ro=0.35&plts=off&foo=bar&&", q) == QueryOk);
	CHECK(q.has_tune);
	CHECK(q.ask.src == 1);

	CHECK(parse(std::string("?fe=0&") + kTune) == QueryBad);
	CHECK(parse(std::string("?fe=256&") + kTune) == QueryBad);
}

TEST_CASE("malformed parameters are told as such", "[satipquery]")
{
	CHECK(parse("?src=0&freq=11494&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?src=256&freq=11494&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?src=1&src=2&freq=11494&pol=h&msys=dvbs&sr=22000") == QueryBad);
	CHECK(parse("?foo=1&foo=1") == QueryBad);
	CHECK(parse("?pids=8192") == QueryBad);
	CHECK(parse("?pids=") == QueryBad);
	CHECK(parse("?pids=0,,17") == QueryBad);
	CHECK(parse("?pids=0,17,") == QueryBad);
	CHECK(parse("?addpids=-1") == QueryBad);
	CHECK(parse("?delpids=x") == QueryBad);
	CHECK(parse("?pids") == QueryBad);
	CHECK(parse("?=5") == QueryBad);
	CHECK(parse("?pids=8191") == QueryOk);
}

TEST_CASE("the set of PIDs follows delpids, then addpids", "[satipquery]")
{
	std::set<uint16_t> pids = setOf(list(0, 16, 17));
	Query q;

	REQUIRE(parse("stream=1?addpids=100,17&delpids=17,16", q) == QueryOk);
	REQUIRE(applyPids(pids, q, false, 64));
	CHECK(pids == setOf(list(0, 17, 100)));

	REQUIRE(parse("stream=1?pids=5,6&addpids=7&delpids=5", q) == QueryOk);
	REQUIRE(applyPids(pids, q, false, 64));
	CHECK(pids == setOf(list(6, 7)));

	REQUIRE(parse("stream=1?pids=none", q) == QueryOk);
	REQUIRE(applyPids(pids, q, false, 64));
	CHECK(pids.empty());
}

TEST_CASE("a reset starts the set from nothing", "[satipquery]")
{
	std::set<uint16_t> pids = setOf(list(0, 16, 17));
	Query q;
	REQUIRE(parse("stream=1?addpids=100", q) == QueryOk);
	REQUIRE(applyPids(pids, q, true, 64));
	CHECK(pids == setOf(list(100)));

	/* without a PID parameter a reset still empties */
	REQUIRE(parse("stream=1", q) == QueryOk);
	REQUIRE(applyPids(pids, q, true, 64));
	CHECK(pids.empty());
}

TEST_CASE("the limit counts the set after the request and leaves it on excess", "[satipquery]")
{
	std::set<uint16_t> pids = setOf(list(1, 2, 3));
	Query q;

	REQUIRE(parse("stream=1?addpids=4", q) == QueryOk);
	CHECK_FALSE(applyPids(pids, q, false, 3));
	CHECK(pids == setOf(list(1, 2, 3)));

	/* one out, one in stays inside */
	REQUIRE(parse("stream=1?addpids=4&delpids=1", q) == QueryOk);
	REQUIRE(applyPids(pids, q, false, 3));
	CHECK(pids == setOf(list(2, 3, 4)));

	REQUIRE(parse("stream=1?pids=1,2,3,4", q) == QueryOk);
	CHECK_FALSE(applyPids(pids, q, false, 3));
	CHECK(pids == setOf(list(2, 3, 4)));
}
