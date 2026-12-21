/*
 * test_satiplist.cpp - the channel list a SAT>IP server offers
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, channel list, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive the shipped object: which channels the list offers and
 * how each one left out is counted, the line of each and whether the
 * server reads it back to the channel's own transponder, the pids a line
 * names, the names, the order and the text of the list.
 */

#include "support/catch.hpp"

#include <driver/satip/satiplist.h>
#include <driver/satip/satipquery.h>

#include <set>
#include <string>
#include <vector>

using namespace satip;

namespace
{

const int16_t kAstra = 192;
const int16_t kHotbird = 130;

satipmatch::Sat sat(int16_t position, int diseqc)
{
	satipmatch::Sat s = { position, diseqc };
	return s;
}

satipmatch::Entry entry(int16_t position, bool s2, uint32_t freq_khz, uint8_t pol, uint32_t sr,
                        int isi = -1, int gold = 0)
{
	satipmatch::Entry e;
	satipmatch::Known k = { position, s2, freq_khz, pol, sr, isi, gold };
	e.known = k;
	return e;
}

/* One satellite on port 0 with two transponders: 11836 H (DVB-S) at 0 and
   12188 V (DVB-S2) at 1. */
satipmatch::Catalog astra()
{
	satipmatch::Catalog c;
	c.sats.push_back(sat(kAstra, 0));
	c.entries.push_back(entry(kAstra, false, 11836000, 0, 27500));
	c.entries.push_back(entry(kAstra, true, 12188000, 1, 27500));
	return c;
}

/* A free television channel with a full set of pids, on the transponder at
   index at of the catalog, whose id in the channel list is 1000 + at. */
ListSource tv(uint64_t id, size_t at, const std::string &name, int number = 0)
{
	ListSource s;
	s.name = name;
	s.number = number;
	s.real_type = 0x01;
	s.scrambled = false;
	s.sid = (uint16_t) id;
	s.id = id;
	s.entry = at;
	s.transponder = 1000 + at;
	s.pmt = 0x100;
	s.video = 0x101;
	s.pcr = 0x101;
	s.teletext = 0;
	s.pre_audio = 0x102;
	s.audio.push_back(0x102);
	return s;
}

ListSource radio(uint64_t id, size_t at, const std::string &name, int number = 0)
{
	ListSource s = tv(id, at, name, number);
	s.real_type = 0x02;
	s.video = 0;
	s.pcr = 0x102;
	return s;
}

/* What switching away from a channel leaves of its pids: the PMT pid. */
void reset(ListSource &s)
{
	s.video = 0;
	s.pcr = 0;
	s.teletext = 0;
	s.pre_audio = 0;
	s.audio.clear();
}

struct Built
{
	std::vector<ListEntry> out;
	ListCount              count;
};

Built build(const satipmatch::Catalog &c, const std::vector<ListSource> &in)
{
	Built b;
	listEntries(c, in, b.out, b.count);
	return b;
}

/* One build as the source makes it: the memory first, then the list. */
Built build(PidMemory &memory, const satipmatch::Catalog &c, std::vector<ListSource> in)
{
	memory.fill(in);
	memory.keep(in);
	return build(c, in);
}

unsigned total(const ListCount &n)
{
	return n.taken + n.other_type + n.scrambled + n.no_pids + n.no_src + n.ambiguous;
}

const ListEntry *named(const Built &b, const std::string &name)
{
	for (size_t i = 0; i < b.out.size(); ++i)
		if (b.out[i].name == name)
			return &b.out[i];
	return NULL;
}

/* The pids a line names, read as the server reads them. */
std::set<uint16_t> pidsOf(const ListEntry &e)
{
	Query q;
	REQUIRE(parseQuery("/?" + e.query, q) == QueryOk);
	return std::set<uint16_t>(q.pids.begin(), q.pids.end());
}

bool has(const std::string &text, const std::string &part)
{
	return text.find(part) != std::string::npos;
}

std::set<uint16_t> pids(uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
	std::set<uint16_t> s;
	s.insert(a);
	s.insert(b);
	s.insert(c);
	s.insert(d);
	return s;
}

}

TEST_CASE("a frequency reads back as it was written", "[driver][satiplist]")
{
	const uint32_t khz[] = { 11954000, 11953500, 10714250, 12188001 };
	const char *text[] = { "11954", "11953.5", "10714.25", "12188.001" };
	for (size_t i = 0; i < 4; ++i)
	{
		CAPTURE(khz[i]);
		CHECK(freqText(khz[i]) == text[i]);
		Query q;
		REQUIRE(parseQuery("/?freq=" + freqText(khz[i]) + "&src=1&pol=h&msys=dvbs&sr=27500&pids=0", q) == QueryOk);
		CHECK(q.ask.freq_khz == khz[i]);
	}
}

TEST_CASE("latin1 keeps what Latin-1 has and marks the rest", "[driver][satiplist]")
{
	CHECK(latin1("K\xc3\xb6ln") == "K\xf6ln");
	CHECK(latin1("Caf\xc3\xa9 \xc2\xbd") == "Caf\xe9 \xbd");
	CHECK(latin1("5 \xe2\x82\xac") == "5 ?");
	CHECK(latin1("\xf0\x9f\x93\xba TV") == "? TV");
	// Invalid: a byte that starts nothing, a lone continuation, a sequence
	// cut short, an overlong form, a surrogate.
	CHECK(latin1("a\xff" "b") == "a?b");
	CHECK(latin1("a\x80" "b") == "a?b");
	CHECK(latin1("a\xc3") == "a?");
	CHECK(latin1("a\xe2\x82" "b") == "a?b");
	CHECK(latin1("\xc0\xaf") == "??");
	CHECK(latin1("\xed\xa0\x80") == "???");
	// Control characters, C1 included, are dropped.
	CHECK(latin1("A\x01" "B\tC\nD\x7f" "E") == "ABCDE");
	CHECK(latin1("Das \xc2\x86" "Erste\xc2\x87") == "Das Erste");
}

TEST_CASE("each reason to leave a channel out is counted once", "[driver][satiplist]")
{
	satipmatch::Catalog c = astra();
	// At 2: a satellite no tuner has, so no source number names it.
	c.entries.push_back(entry(kHotbird, false, 11766000, 0, 27500));

	std::vector<ListSource> in;
	ListSource data = tv(1, 0, "Data");
	data.real_type = 0x0c;
	in.push_back(data);
	ListSource pay = tv(2, 0, "Pay");
	pay.scrambled = true;
	in.push_back(pay);
	ListSource fast = tv(3, 0, "Fastscan");
	fast.pmt = 0;
	in.push_back(fast);
	ListSource mute = tv(4, 0, "Mute");
	mute.audio.clear();
	mute.pre_audio = 0;
	in.push_back(mute);
	ListSource blind = tv(5, 0, "Blind");
	blind.video = 0;
	in.push_back(blind);
	in.push_back(tv(6, 2, "Elsewhere"));
	in.push_back(tv(7, 0, "Free"));

	Built b = build(c, in);
	CHECK(b.count.taken == 1);
	CHECK(b.count.other_type == 1);
	CHECK(b.count.scrambled == 1);
	CHECK(b.count.no_pids == 3);
	CHECK(b.count.no_src == 1);
	CHECK(b.count.ambiguous == 0);
	CHECK(total(b.count) == in.size());
	REQUIRE(b.out.size() == 1);
	CHECK(b.out[0].name == "Free");
}

TEST_CASE("service kinds follow the scan", "[driver][satiplist]")
{
	const uint8_t television[] = { 0x01, 0x11, 0x16, 0x19, 0x1f, 0x82, 0x86, 0x87, 0x9a, 0xc3, 0xc5, 0xc6, 0xd3 };
	for (size_t i = 0; i < sizeof(television); ++i)
	{
		CAPTURE((int) television[i]);
		CHECK(serviceKind(television[i]) == KindTv);
	}
	CHECK(serviceKind(0x02) == KindRadio);
	CHECK(serviceKind(0x0a) == KindRadio);
	CHECK(serviceKind(0x0c) == KindOther);
	CHECK(serviceKind(0x00) == KindOther);

	std::vector<ListSource> in;
	ListSource sd = tv(1, 0, "Advanced SD");
	sd.real_type = 0x16;
	in.push_back(sd);
	ListSource data = tv(2, 0, "Data");
	data.real_type = 0x0c;
	in.push_back(data);
	Built b = build(astra(), in);
	REQUIRE(b.out.size() == 1);
	CHECK(b.out[0].name == "Advanced SD");
	CHECK(b.count.other_type == 1);
}

TEST_CASE("audio comes from the PMT list, else from the stored pid", "[driver][satiplist]")
{
	std::vector<ListSource> in;
	ListSource two = tv(1, 0, "Two");
	two.audio.clear();
	two.audio.push_back(0x110);
	two.audio.push_back(0x111);
	two.pre_audio = 0x1ff;
	in.push_back(two);
	ListSource stored = tv(2, 0, "Stored");
	stored.audio.clear();
	stored.pre_audio = 0x1fe;
	in.push_back(stored);
	ListSource invalid = tv(3, 0, "Invalid");
	invalid.audio.clear();
	invalid.audio.push_back(0);
	invalid.audio.push_back(8191);
	invalid.pre_audio = 0x1fd;
	in.push_back(invalid);

	Built b = build(astra(), in);
	REQUIRE(b.out.size() == 3);
	REQUIRE(named(b, "Two") != NULL);
	REQUIRE(named(b, "Stored") != NULL);
	REQUIRE(named(b, "Invalid") != NULL);

	std::set<uint16_t> p = pidsOf(*named(b, "Two"));
	CHECK(p.count(0x110) == 1);
	CHECK(p.count(0x111) == 1);
	CHECK(p.count(0x1ff) == 0);
	p = pidsOf(*named(b, "Stored"));
	CHECK(p.count(0x1fe) == 1);
	p = pidsOf(*named(b, "Invalid"));
	CHECK(p.count(0x1fd) == 1);
	CHECK(p.count(8191) == 0);
}

TEST_CASE("a remembered set fills a channel whose pids were reset", "[driver][satiplist]")
{
	const satipmatch::Catalog c = astra();
	const ListSource seen = tv(1, 0, "Seen");

	SECTION("the same transponder and PMT pid, even at another index of the catalog")
	{
		PidMemory memory;
		Built first = build(memory, c, std::vector<ListSource>(1, seen));
		REQUIRE(first.out.size() == 1);

		ListSource left = seen;
		reset(left);
		Built again = build(memory, c, std::vector<ListSource>(1, left));
		REQUIRE(again.out.size() == 1);
		CHECK(again.out[0].query == first.out[0].query);

		// The same transponder, now the second entry of a catalog in
		// another order.
		satipmatch::Catalog turned;
		turned.sats = c.sats;
		turned.entries.push_back(c.entries[1]);
		turned.entries.push_back(c.entries[0]);
		left.entry = 1;
		Built moved = build(memory, turned, std::vector<ListSource>(1, left));
		REQUIRE(moved.out.size() == 1);
		CHECK(moved.out[0].query == first.out[0].query);
	}

	SECTION("another transponder at the same index")
	{
		PidMemory memory;
		build(memory, c, std::vector<ListSource>(1, seen));
		ListSource left = seen;
		reset(left);
		left.transponder = 2000;
		Built b = build(memory, c, std::vector<ListSource>(1, left));
		CHECK(b.out.empty());
		CHECK(b.count.no_pids == 1);
	}

	SECTION("another PMT pid without video and audio, and the old set is gone after it")
	{
		PidMemory memory;
		build(memory, c, std::vector<ListSource>(1, seen));
		ListSource moved = seen;
		reset(moved);
		moved.pmt = 0x200;
		Built b = build(memory, c, std::vector<ListSource>(1, moved));
		CHECK(b.out.empty());
		CHECK(b.count.no_pids == 1);

		ListSource back = seen;
		reset(back);
		b = build(memory, c, std::vector<ListSource>(1, back));
		CHECK(b.out.empty());
		CHECK(b.count.no_pids == 1);
	}

	SECTION("another PMT pid with a full set replaces the old one")
	{
		PidMemory memory;
		build(memory, c, std::vector<ListSource>(1, seen));
		ListSource renewed = seen;
		renewed.pmt = 0x200;
		renewed.video = 0x201;
		renewed.pcr = 0x201;
		renewed.audio.clear();
		renewed.audio.push_back(0x202);
		Built b = build(memory, c, std::vector<ListSource>(1, renewed));
		REQUIRE(b.out.size() == 1);
		CHECK(pidsOf(b.out[0]) == pids(0, 0x200, 0x201, 0x202));

		ListSource left = renewed;
		reset(left);
		b = build(memory, c, std::vector<ListSource>(1, left));
		REQUIRE(b.out.size() == 1);
		CHECK(pidsOf(b.out[0]) == pids(0, 0x200, 0x201, 0x202));
	}

	SECTION("a full set seen now wins over the remembered one")
	{
		PidMemory memory;
		build(memory, c, std::vector<ListSource>(1, seen));
		ListSource changed = seen;
		changed.audio.clear();
		changed.audio.push_back(0x103);
		Built b = build(memory, c, std::vector<ListSource>(1, changed));
		REQUIRE(b.out.size() == 1);
		CHECK(pidsOf(b.out[0]) == pids(0, 0x100, 0x101, 0x103));
	}

	SECTION("a channel missing from a build is forgotten")
	{
		PidMemory memory;
		build(memory, c, std::vector<ListSource>(1, seen));
		build(memory, c, std::vector<ListSource>(1, tv(2, 1, "Other")));
		ListSource left = seen;
		reset(left);
		Built b = build(memory, c, std::vector<ListSource>(1, left));
		CHECK(b.out.empty());
		CHECK(b.count.no_pids == 1);
	}
}

TEST_CASE("src is the smallest index that names the satellite", "[driver][satiplist]")
{
	satipmatch::Catalog c;
	c.sats.push_back(sat(kAstra, 1));
	c.sats.push_back(sat(kHotbird, 0));
	c.sats.push_back(sat(kAstra, 3));
	c.entries.push_back(entry(kAstra, false, 11836000, 0, 27500));
	c.entries.push_back(entry(kHotbird, false, 11766000, 0, 27500));

	std::vector<ListSource> in;
	in.push_back(tv(1, 0, "On Astra"));
	in.push_back(tv(2, 1, "On Hotbird"));
	Built b = build(c, in);
	REQUIRE(named(b, "On Astra") != NULL);
	REQUIRE(named(b, "On Hotbird") != NULL);
	CHECK(named(b, "On Astra")->query.compare(0, 6, "src=2&") == 0);
	CHECK(named(b, "On Hotbird")->query.compare(0, 6, "src=1&") == 0);
}

TEST_CASE("every line reads back to its own transponder", "[driver][satiplist]")
{
	satipmatch::Catalog c = astra();
	c.entries.push_back(entry(kAstra, true, 10714250, 2, 22000));
	// Two transponders 2 MHz apart with the same polarisation: a request
	// for either finds both.
	c.entries.push_back(entry(kAstra, false, 12603000, 0, 22000));
	c.entries.push_back(entry(kAstra, false, 12605000, 0, 22000));

	std::vector<ListSource> in;
	const char *names[] = { "A", "B", "C", "D", "E" };
	for (size_t at = 0; at < 5; ++at)
		in.push_back(tv(10 + at, at, names[at]));
	Built b = build(c, in);
	CHECK(b.count.taken == 3);
	CHECK(b.count.ambiguous == 2);
	REQUIRE(b.out.size() == 3);

	for (size_t at = 0; at < 3; ++at)
	{
		CAPTURE(at);
		const ListEntry *e = named(b, names[at]);
		REQUIRE(e != NULL);
		Query q;
		REQUIRE(parseQuery("/?" + e->query, q) == QueryOk);
		CHECK(q.has_tune);
		CHECK(satipmatch::pick(c, q.ask) == (int) at);
		CHECK(std::set<uint16_t>(q.pids.begin(), q.pids.end()) == pids(0, 0x100, 0x101, 0x102));
	}
}

TEST_CASE("a line that finds another transponder than its own is left out", "[driver][satiplist]")
{
	// The first carries a code no request can name, so the request of its
	// line finds the one 2 MHz beside it.
	satipmatch::Catalog c;
	c.sats.push_back(sat(kAstra, 0));
	c.entries.push_back(entry(kAstra, true, 11300000, 0, 27500, -1, -1));
	c.entries.push_back(entry(kAstra, true, 11302000, 0, 27500, -1, 0));

	std::vector<ListSource> in;
	in.push_back(tv(1, 0, "Unknown code"));
	in.push_back(tv(2, 1, "Beside"));
	Built b = build(c, in);
	CHECK(named(b, "Unknown code") == NULL);
	CHECK(named(b, "Beside") != NULL);
	CHECK(b.count.ambiguous == 1);
	CHECK(b.count.taken == 1);
}

TEST_CASE("a line reads back against the catalog it came with, and a changed satellite order makes a new list", "[driver][satiplist]")
{
	satipmatch::Catalog first;
	first.sats.push_back(sat(kAstra, 0));
	first.sats.push_back(sat(kHotbird, 1));
	first.entries.push_back(entry(kAstra, false, 11836000, 0, 27500));
	first.entries.push_back(entry(kHotbird, false, 11766000, 0, 27500));
	satipmatch::Catalog second = first;
	second.sats[0].diseqc = 1;
	second.sats[1].diseqc = 0;

	std::vector<ListSource> in;
	in.push_back(tv(1, 0, "Astra channel"));
	in.push_back(tv(2, 1, "Hotbird channel"));
	Built a = build(first, in);
	Built b = build(second, in);
	REQUIRE(a.out.size() == 2);
	REQUIRE(b.out.size() == 2);
	CHECK(named(a, "Astra channel")->query != named(b, "Astra channel")->query);

	const satipmatch::Catalog *catalogs[] = { &first, &second };
	const Built *lists[] = { &a, &b };
	for (size_t i = 0; i < 2; ++i)
	{
		CAPTURE(i);
		for (size_t at = 0; at < 2; ++at)
		{
			const ListEntry *e = named(*lists[i], at == 0 ? "Astra channel" : "Hotbird channel");
			Query q;
			REQUIRE(parseQuery("/?" + e->query, q) == QueryOk);
			CHECK(satipmatch::pick(*catalogs[i], q.ask) == (int) at);
		}
	}
}

TEST_CASE("a Gold code goes into the line with or without a stream id", "[driver][satiplist]")
{
	satipmatch::Catalog c;
	c.sats.push_back(sat(kAstra, 0));
	c.entries.push_back(entry(kAstra, true, 11000000, 0, 27500, -1, 0));
	c.entries.push_back(entry(kAstra, true, 11100000, 0, 27500, -1, 131));
	c.entries.push_back(entry(kAstra, true, 11200000, 0, 27500, 5, 131));
	c.entries.push_back(entry(kAstra, true, 11300000, 0, 27500, -1, -1));

	std::vector<ListSource> in;
	in.push_back(tv(1, 0, "Plain"));
	in.push_back(tv(2, 1, "Gold"));
	in.push_back(tv(3, 2, "Stream"));
	in.push_back(tv(4, 3, "Unknown code"));
	Built b = build(c, in);
	REQUIRE(named(b, "Plain") != NULL);
	REQUIRE(named(b, "Gold") != NULL);
	REQUIRE(named(b, "Stream") != NULL);

	CHECK_FALSE(has(named(b, "Plain")->query, "plsc="));
	CHECK_FALSE(has(named(b, "Plain")->query, "isi="));
	CHECK(has(named(b, "Gold")->query, "plsm=gold&plsc=131&"));
	CHECK_FALSE(has(named(b, "Gold")->query, "isi="));
	CHECK(has(named(b, "Stream")->query, "isi=5&"));
	CHECK(has(named(b, "Stream")->query, "plsm=gold&plsc=131&"));
	CHECK(named(b, "Unknown code") == NULL);
	CHECK(b.count.ambiguous == 1);
}

TEST_CASE("pids keep the required ones first and stay within the limit", "[driver][satiplist]")
{
	ListSource s = tv(1, 0, "Many");
	s.pmt = 0x20;
	s.video = 0x21;
	s.pcr = 0x22;
	s.teletext = 0x23;
	s.audio.clear();
	for (uint16_t p = 0x100; p < 0x100 + 70; ++p)
		s.audio.push_back(p);

	Built b = build(astra(), std::vector<ListSource>(1, s));
	REQUIRE(b.out.size() == 1);
	Query q;
	REQUIRE(parseQuery("/?" + b.out[0].query, q) == QueryOk);
	CHECK(q.pids.size() == kMaxPids);
	for (size_t i = 1; i < q.pids.size(); ++i)
		CHECK(q.pids[i - 1] < q.pids[i]);

	const std::set<uint16_t> p(q.pids.begin(), q.pids.end());
	CHECK(p.size() == kMaxPids);
	// Required: PAT, PMT, the first audio, the video; then the PCR and as
	// many more audio pids as fit, the teletext last.
	CHECK(p.count(0) == 1);
	CHECK(p.count(0x20) == 1);
	CHECK(p.count(0x21) == 1);
	CHECK(p.count(0x100) == 1);
	CHECK(p.count(0x22) == 1);
	CHECK(p.count(0x13b) == 1);
	CHECK(p.count(0x13c) == 0);
	CHECK(p.count(0x145) == 0);
	CHECK(p.count(0x23) == 0);

	// A session takes the set, and refuses it with one valid pid more.
	std::set<uint16_t> held;
	CHECK(applyPids(held, q, true, kMaxPids));
	CHECK(held == p);
	Query more = q;
	more.pids.push_back(0x1000);
	std::set<uint16_t> refused;
	CHECK_FALSE(applyPids(refused, more, true, kMaxPids));
}

TEST_CASE("television comes before radio, each by the box's number, those without one by name and then id, numbered 1 to N", "[driver][satiplist]")
{
	std::vector<ListSource> in;
	in.push_back(radio(1, 1, "Bayern 3", 1));
	in.push_back(tv(2, 0, "ZDF", 2));
	in.push_back(tv(3, 0, "Das Erste", 1));
	in.push_back(tv(0x30, 0, "arte"));
	in.push_back(tv(0x20, 0, "ARTE"));
	in.push_back(tv(4, 0, "Zz"));
	in.push_back(radio(5, 1, "Antenne"));

	Built b = build(astra(), in);
	const char *order[] = { "Das Erste", "ZDF", "ARTE", "arte", "Zz", "Bayern 3", "Antenne" };
	REQUIRE(b.out.size() == 7);
	for (size_t i = 0; i < 7; ++i)
	{
		CAPTURE(i);
		CHECK(b.out[i].name == order[i]);
	}

	const std::string text = m3u(b.out, "rtsp://192.0.2.1/");
	CHECK(has(text, "\n#EXTINF:0,1. Das Erste\n"));
	CHECK(has(text, "\n#EXTINF:0,3. ARTE\n"));
	CHECK(has(text, "\n#EXTINF:0,7. Antenne\n"));
}

TEST_CASE("a name is trimmed, and one left empty is named by its service id", "[driver][satiplist]")
{
	std::vector<ListSource> in;
	in.push_back(tv(28106, 0, "  \x01 ZDF \t "));
	in.push_back(tv(28107, 0, " \x02 "));
	Built b = build(astra(), in);
	REQUIRE(b.out.size() == 2);
	CHECK(named(b, "ZDF") != NULL);
	CHECK(named(b, "SID 28107") != NULL);
}

TEST_CASE("the m3u is one header and two lines per entry", "[driver][satiplist]")
{
	std::vector<ListEntry> e(2);
	e[0].name = "Das Erste";
	e[0].query = "src=1&freq=11836&pol=h&msys=dvbs&sr=27500&pids=0,256,257,258";
	e[1].name = "Radio, Eins";
	e[1].query = "src=1&freq=12188&pol=v&msys=dvbs2&sr=27500&pids=0,256,258";

	CHECK(m3u(e, "rtsp://192.0.2.1/") ==
	      "#EXTM3U\n"
	      "#EXTINF:0,1. Das Erste\n"
	      "rtsp://192.0.2.1/?src=1&freq=11836&pol=h&msys=dvbs&sr=27500&pids=0,256,257,258\n"
	      "#EXTINF:0,2. Radio, Eins\n"
	      "rtsp://192.0.2.1/?src=1&freq=12188&pol=v&msys=dvbs2&sr=27500&pids=0,256,258\n");
	CHECK(m3u(e, "rtsp://192.0.2.1:8554/") ==
	      "#EXTM3U\n"
	      "#EXTINF:0,1. Das Erste\n"
	      "rtsp://192.0.2.1:8554/?src=1&freq=11836&pol=h&msys=dvbs&sr=27500&pids=0,256,257,258\n"
	      "#EXTINF:0,2. Radio, Eins\n"
	      "rtsp://192.0.2.1:8554/?src=1&freq=12188&pol=v&msys=dvbs2&sr=27500&pids=0,256,258\n");
	CHECK(m3u(std::vector<ListEntry>(), "rtsp://192.0.2.1/") == "#EXTM3U\n");
}
