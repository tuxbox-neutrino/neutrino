/*
 * test_satipconf.cpp - the tuners a box borrows, in the file of satipclient
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <driver/satip/satipconf.h>

#include <string>
#include <vector>

using namespace satip;

namespace
{

const char *const kPlain = "0=vtuner_type:satip_client,ipaddr:192.168.7.20,port:554,tuner_type:DVB-S\n";

NetTuner tuner(const std::string &address, int16_t a, int16_t b = kNoSat, int16_t c = kNoSat, int16_t d = kNoSat)
{
	NetTuner t;
	t.address = address;
	t.sats[0] = a;
	t.sats[1] = b;
	t.sats[2] = c;
	t.sats[3] = d;
	return t;
}

std::vector<NetTuner> read(const std::string &text)
{
	VtunerConf c;
	c.parse(text);
	return c.usable();
}

// The one usable entry text has.
NetTuner one(const std::string &text)
{
	const std::vector<NetTuner> v = read(text);
	REQUIRE(v.size() == 1);
	return v[0];
}

std::vector<int> indexes(const std::vector<NetTuner> &v)
{
	std::vector<int> out;
	for (size_t i = 0; i < v.size(); ++i)
		out.push_back(v[i].index);
	return out;
}

std::vector<int> sats(const NetTuner &t)
{
	return std::vector<int>(t.sats, t.sats + 4);
}

std::vector<int> four(int a, int b = kNoSat, int c = kNoSat, int d = kNoSat)
{
	std::vector<int> v;
	v.push_back(a);
	v.push_back(b);
	v.push_back(c);
	v.push_back(d);
	return v;
}

}

TEST_CASE("satipconf: an entry of the client alone has neither name nor satellites", "[satipconf]")
{
	const std::vector<NetTuner> v = read(kPlain);
	REQUIRE(v.size() == 1);
	CHECK(v[0].index == 0);
	CHECK(v[0].dvbs);
	CHECK(v[0].address == "192.168.7.20");
	CHECK(v[0].port == 554);
	CHECK(v[0].name == "");
	CHECK(sats(v[0]) == four(kNoSat));
}

TEST_CASE("satipconf: a line counts as the client splits it", "[satipconf]")
{
	const std::string a = "vtuner_type:satip_client,ipaddr:192.168.7.20,tuner_type:DVB-S";
	// Two fields, the first of them read as a number: "#0" and "" are 0 like "0".
	CHECK(indexes(read("0=" + a)) == std::vector<int>(1, 0));
	CHECK(indexes(read("7=" + a)) == std::vector<int>(1, 7));
	CHECK(indexes(read("#0=" + a)) == std::vector<int>(1, 0));
	CHECK(indexes(read("=" + a)) == std::vector<int>(1, 0));
	// An empty last field is none.
	CHECK(indexes(read("0=" + a + "=")) == std::vector<int>(1, 0));
	CHECK(read("0=" + a + "=b").empty());
	CHECK(read("0=").empty());
	CHECK(read("#0=\n\n# a remark\n").empty());
	CHECK(read("").empty());
	// Without a port the client asks at 554.
	CHECK(one("0=" + a).port == 554);
	CHECK(one("0=" + a + ",port:8554").port == 8554);
	CHECK(one("0=" + a + ",port:").port == 554);
	CHECK(one("0=" + a + ",port:none").port == 0);
	CHECK(one("0=" + a + ",port:70000").port == 0);
}

TEST_CASE("satipconf: only an entry the client starts a session for is usable", "[satipconf]")
{
	CHECK(read("0=ipaddr:192.168.7.20,tuner_type:DVB-S").empty());
	CHECK(read("0=vtuner_type:usb_tuner,ipaddr:192.168.7.20,tuner_type:DVB-S").empty());
	CHECK(read("0=vtuner_type:satip_client,tuner_type:DVB-S").empty());
	CHECK(read("0=vtuner_type:satip_client,ipaddr:,tuner_type:DVB-S").empty());
	CHECK(read("0=vtuner_type:satip_client,ipaddr:192.168.7.20").empty());
	// A type the client does not know is the first of its table.
	const std::vector<NetTuner> v = read("0=vtuner_type:satip_client,ipaddr:192.168.7.20,tuner_type:DVB-X");
	REQUIRE(v.size() == 1);
	CHECK(v[0].dvbs);
}

TEST_CASE("satipconf: several lines of one entry add up", "[satipconf]")
{
	const std::vector<NetTuner> v = read("1=vtuner_type:satip_client,ipaddr:192.168.7.20\n"
					     "1=tuner_type:DVB-S,ipaddr:192.168.7.21,name:Attic\n");
	REQUIRE(v.size() == 1);
	CHECK(v[0].index == 1);
	CHECK(v[0].address == "192.168.7.21");
	CHECK(v[0].name == "Attic");
}

TEST_CASE("satipconf: every delivery system takes a virtual tuner, in the order of the numbers", "[satipconf]")
{
	const std::vector<NetTuner> v = read("5=vtuner_type:satip_client,ipaddr:192.168.7.22,tuner_type:DVB-S\n"
					     "2=vtuner_type:satip_client,ipaddr:192.168.7.21,tuner_type:DVB-C\n"
					     "0=vtuner_type:satip_client,ipaddr:192.168.7.20,tuner_type:DVB-S\n");
	REQUIRE(v.size() == 3);
	CHECK(v[0].address == "192.168.7.20");
	CHECK(v[0].dvbs);
	CHECK(v[1].address == "192.168.7.21");
	CHECK_FALSE(v[1].dvbs);
	CHECK(v[2].address == "192.168.7.22");
	CHECK(v[2].dvbs);
}

TEST_CASE("satipconf: the satellites stand by input, in tenths of a degree", "[satipconf]")
{
	const std::string a = "0=vtuner_type:satip_client,ipaddr:192.168.7.20,tuner_type:DVB-S,sats:";
	CHECK(sats(one(a + "192")) == four(192));
	CHECK(sats(one(a + "192/130")) == four(192, 130));
	CHECK(sats(one(a + "-/192")) == four(kNoSat, 192));
	CHECK(sats(one(a + "-50")) == four(-50));
	CHECK(sats(one(a + "192/130/235/282")) == four(192, 130, 235, 282));
	// What is no position is no satellite, a fifth has no input, and a second time counts for nothing.
	CHECK(sats(one(a + "192/130/235/282/90")) == four(192, 130, 235, 282));
	CHECK(sats(one(a + "19.2/abc/1801/-1801")) == four(kNoSat));
	CHECK(sats(one(a + "192x//130")) == four(kNoSat, kNoSat, 130));
	CHECK(sats(one(a + "192/192/130")) == four(192, kNoSat, 130));
}

TEST_CASE("satipconf: a new entry takes the lowest number no entry has", "[satipconf]")
{
	VtunerConf c;
	c.parse("0=vtuner_type:satip_client,ipaddr:192.168.7.20,tuner_type:DVB-S\n"
		"1=vtuner_type:usb_tuner,ipaddr:192.168.7.21\n"
		"3=vtuner_type:satip_client,ipaddr:192.168.7.22,tuner_type:DVB-C\n");
	NetTuner t = tuner("192.168.7.30", 192, 130);
	t.port = 8554;
	t.name = "Living room";
	REQUIRE(c.add(t, 3));
	CHECK(c.text() == "0=vtuner_type:satip_client,ipaddr:192.168.7.20,tuner_type:DVB-S\n"
			  "1=vtuner_type:usb_tuner,ipaddr:192.168.7.21\n"
			  "3=vtuner_type:satip_client,ipaddr:192.168.7.22,tuner_type:DVB-C\n"
			  "2=vtuner_type:satip_client,tuner_type:DVB-S,ipaddr:192.168.7.30,port:8554,"
			  "name:Living room,sats:192/130\n");
	const std::vector<NetTuner> v = c.usable();
	REQUIRE(v.size() == 3);
	CHECK(v[1].index == 2);
	CHECK(v[1].name == "Living room");
	CHECK(v[1].port == 8554);
	CHECK(sats(v[1]) == four(192, 130));

	// max counts what takes a virtual tuner, not every entry.
	CHECK_FALSE(c.add(t, 3));
	CHECK(c.usable().size() == 3);
	CHECK(c.add(t, 4));
	CHECK(indexes(c.usable()) == std::vector<int>({ 0, 2, 3, 4 }));
}

TEST_CASE("satipconf: nothing that does not hold is written", "[satipconf]")
{
	VtunerConf c;
	c.parse(kPlain);
	CHECK_FALSE(c.add(tuner("192.168.7.30", kNoSat), 4));
	CHECK_FALSE(c.change(0, tuner("example.org", 192)));
	CHECK_FALSE(c.change(1, tuner("192.168.7.30", 192)));
	CHECK_FALSE(c.remove(1));
	CHECK(c.text() == kPlain);
}

TEST_CASE("satipconf: a change keeps what the entry says besides", "[satipconf]")
{
	VtunerConf c;
	c.parse("# mine\n"
		"0=vtuner_type:satip_client,ipaddr:192.168.7.20,fe:2,tcpdata:1\n"
		"9=vtuner_type:other,x\n"
		"0=tuner_type:DVB-S,tcpdata:0,ipaddr:192.168.7.21,ca_caids:1833;09C4\n");
	NetTuner t = c.usable()[0];
	t.address = "192.168.7.22";
	t.sats[1] = -50;
	REQUIRE(c.change(0, t));
	// One line, read from the left as the client reads it: tcpdata stays set.
	CHECK(c.text() == "# mine\n"
			  "0=vtuner_type:satip_client,ipaddr:192.168.7.22,fe:2,tcpdata:1,tuner_type:DVB-S,"
			  "tcpdata:0,ca_caids:1833;09C4,port:554,sats:-/-50\n"
			  "9=vtuner_type:other,x\n");
	// A name that is taken away leaves no key behind.
	t.name = "Attic";
	REQUIRE(c.change(0, t));
	CHECK(c.usable()[0].name == "Attic");
	t.name = "";
	REQUIRE(c.change(0, t));
	CHECK(c.text().find("name") == std::string::npos);
	CHECK(c.usable()[0].name == "");
}

TEST_CASE("satipconf: a remark with a = in it belongs to no entry", "[satipconf]")
{
	// The client reads entry 0 there as well, and finds nothing it says.
	const std::string remark = "# aerial=living room, second floor\n";
	VtunerConf c;
	c.parse(remark + kPlain);
	NetTuner t = c.usable()[0];
	t.sats[0] = 192;
	REQUIRE(c.change(0, t));
	CHECK(c.text() == remark + "0=vtuner_type:satip_client,ipaddr:192.168.7.20,port:554,"
				   "tuner_type:DVB-S,sats:192\n");
	REQUIRE(c.remove(0));
	CHECK(c.text() == remark);
	CHECK_FALSE(c.remove(0));
}

TEST_CASE("satipconf: a removed entry leaves no line, the others stay", "[satipconf]")
{
	VtunerConf c;
	c.parse("0=vtuner_type:satip_client,ipaddr:192.168.7.20\n"
		"\n"
		"1=vtuner_type:other,x:y\n"
		"0=tuner_type:DVB-S\n"
		"junk");
	REQUIRE(c.remove(0));
	CHECK(c.text() == "\n1=vtuner_type:other,x:y\njunk\n");
	CHECK(c.usable().empty());
}

TEST_CASE("satipconf: the text reads back to the same entries", "[satipconf]")
{
	VtunerConf c;
	c.parse(kPlain);
	NetTuner t = tuner("10.0.0.7", 282, kNoSat, -50, 130);
	t.name = "Caf\xc3\xa9";
	REQUIRE(c.add(t, 4));
	VtunerConf again;
	again.parse(c.text());
	CHECK(again.text() == c.text());
	const std::vector<NetTuner> a = c.usable(), b = again.usable();
	REQUIRE(a.size() == 2);
	REQUIRE(b.size() == 2);
	for (size_t i = 0; i < 2; ++i)
	{
		CHECK(a[i].index == b[i].index);
		CHECK(a[i].address == b[i].address);
		CHECK(a[i].port == b[i].port);
		CHECK(a[i].name == b[i].name);
		CHECK(sats(a[i]) == sats(b[i]));
	}
	// Parsing starts afresh.
	again.parse("");
	CHECK(again.text() == "");
	CHECK(again.usable().empty());
}

TEST_CASE("satipconf: a tuner needs an address of the home network, a port and a satellite", "[satipconf]")
{
	CHECK(validTuner(tuner("192.168.7.20", 192)));
	CHECK(validTuner(tuner("10.1.2.3", kNoSat, kNoSat, kNoSat, -300)));
	CHECK_FALSE(validTuner(tuner("", 192)));
	CHECK_FALSE(validTuner(tuner("8.8.8.8", 192)));
	CHECK_FALSE(validTuner(tuner("192.168.7", 192)));
	CHECK_FALSE(validTuner(tuner("192.168.7.20 ", 192)));
	CHECK_FALSE(validTuner(tuner("box.lan", 192)));
	CHECK_FALSE(validTuner(tuner("192.168.7.20", kNoSat)));
	CHECK_FALSE(validTuner(tuner("192.168.7.20", 192, 130, 192)));
	CHECK_FALSE(validTuner(tuner("192.168.7.20", 1801)));
	NetTuner t = tuner("192.168.7.20", 192);
	t.port = 0;
	CHECK_FALSE(validTuner(t));
	t.port = 65535;
	CHECK(validTuner(t));
	t.port = 65536;
	CHECK_FALSE(validTuner(t));
	t.port = 554;
	t.name = "a,b";
	CHECK_FALSE(validTuner(t));
}

TEST_CASE("satipconf: a name holds nothing the file is divided by", "[satipconf]")
{
	CHECK(confName("Living room") == "Living room");
	CHECK(confName("a,b:c=d") == "abcd");
	CHECK(confName(" box\n2\t\x7f ") == "box2");
	CHECK(confName(",:=") == "");
	CHECK(confName(std::string(40, 'x')) == std::string(32, 'x'));
	// Counted in characters, and none is cut in two.
	std::string umlauts, want;
	for (int i = 0; i < 40; ++i)
		umlauts += "\xc3\xa4";
	for (int i = 0; i < 32; ++i)
		want += "\xc3\xa4";
	CHECK(confName(umlauts) == want);
}
