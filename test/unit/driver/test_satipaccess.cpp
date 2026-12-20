/*
 * test_satipaccess.cpp - which devices may borrow a tuner of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, access, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases drive a list of devices with made-up keys, addresses and times
 * and read it back from the text it writes.
 */

#include "support/catch.hpp"

#include <driver/satip/satipaccess.h>

#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <new>
#include <set>
#include <string>
#include <vector>

using namespace satip;

namespace
{

// A time the clock of a box that is set can show (November 2023).
const int64_t kWall = 1700000000;
// 2020-01-01 00:00:00 UTC.
const int64_t kYear2020 = 1577836800;

std::string hwKey(unsigned n)
{
	char key[32];
	snprintf(key, sizeof(key), "hw:02005e10%04x", n);
	return key;
}

// n from 1 to 254.
std::string ipKey(unsigned n)
{
	char key[32];
	snprintf(key, sizeof(key), "ip:192.0.2.%u", n);
	return key;
}

// A request the check looked at.
void see(AccessList &l, const std::string &key, int64_t refused = -1, int64_t wall = kWall,
	 const std::string &addr = "192.0.2.10", const std::string &agent = "TestClient/1.0")
{
	l.seen(key, addr, agent, refused, wall);
}

// The devices first to first + count - 1 seen one after the other, each decided as d.
void seeMany(AccessList &l, unsigned first, unsigned count, Decision d = Undecided)
{
	for (unsigned i = first; i < first + count; ++i)
	{
		see(l, hwKey(i));
		if (d != Undecided)
			REQUIRE(l.decide(hwKey(i), d));
	}
}

const AccessEntry *entryOf(const AccessList &l, const std::string &key)
{
	for (size_t i = 0; i < l.entries().size(); ++i)
		if (l.entries()[i].key == key)
			return &l.entries()[i];
	return NULL;
}

// The entry of key, which has to be there.
const AccessEntry &entry(const AccessList &l, const std::string &key)
{
	const AccessEntry *e = entryOf(l, key);
	REQUIRE(e != NULL);
	return *e;
}

const AccessEntry &front(const AccessList &l)
{
	REQUIRE_FALSE(l.entries().empty());
	return l.entries().front();
}

const AccessEntry &last(const AccessList &l)
{
	REQUIRE_FALSE(l.entries().empty());
	return l.entries().back();
}

std::vector<std::string> keysOf(const AccessList &l)
{
	std::vector<std::string> keys;
	for (size_t i = 0; i < l.entries().size(); ++i)
		keys.push_back(l.entries()[i].key);
	return keys;
}

size_t waiting(const AccessList &l)
{
	size_t n = 0;
	for (size_t i = 0; i < l.entries().size(); ++i)
		n += l.entries()[i].decision == Undecided;
	return n;
}

bool sameEntry(const AccessEntry &a, const AccessEntry &b)
{
	return a.key == b.key && a.name == b.name && a.addr == b.addr && a.decision == b.decision &&
	       a.asked == b.asked && a.seen_s == b.seen_s;
}

bool sameList(const std::vector<AccessEntry> &a, const std::vector<AccessEntry> &b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); ++i)
		if (!sameEntry(a[i], b[i]))
			return false;
	return true;
}

std::string clientLine(const std::string &key, const char *decision, const char *asked, const std::string &seen_s,
		       const std::string &addr, const std::string &name)
{
	return "client\t" + key + "\t" + decision + "\t" + asked + "\t" + seen_s + "\t" + addr + "\t" + name + "\n";
}

const char kHead[] = "satip-access 1\n";

}

TEST_CASE("a peer is known by its hardware address where the box has one, else by its address",
	  "[driver][satipaccess]")
{
	Peer p;
	memset(&p, 0, sizeof(p));
	REQUIRE(inet_pton(AF_INET, "192.0.2.10", &p.addr) == 1);
	const unsigned char mac[6] = { 0x02, 0x00, 0x5e, 0x10, 0x00, 0xab };
	memcpy(p.mac, mac, sizeof(mac));

	p.has_hw = true;
	REQUIRE(peerKey(p) == "hw:02005e1000ab");
	REQUIRE(keyForm(peerKey(p)));

	p.has_hw = false;
	REQUIRE(peerKey(p) == "ip:192.0.2.10");
	REQUIRE(keyForm(peerKey(p)));

	REQUIRE(keyForm("ip:10.0.0.1"));
	REQUIRE(keyForm("ip:255.255.255.255"));
	REQUIRE(keyForm("hw:0123456789ab"));
}

TEST_CASE("a peer nothing was set in has no hardware address and no address", "[driver][satipaccess]")
{
	// Over bytes that are not zero, so that what is not set shows.
	alignas(Peer) unsigned char raw[sizeof(Peer)];
	memset(raw, 0xff, sizeof(raw));
	const Peer *p = new (raw) Peer;
	REQUIRE_FALSE(p->has_hw);
	REQUIRE(peerKey(*p) == "ip:0.0.0.0");
	for (size_t i = 0; i < sizeof(p->mac); ++i)
		REQUIRE(p->mac[i] == 0);
}

TEST_CASE("upper case letters and wrong lengths make no key", "[driver][satipaccess]")
{
	REQUIRE_FALSE(keyForm("hw:02005E1000AB"));
	REQUIRE_FALSE(keyForm("hw:02005e1000aB"));
	REQUIRE_FALSE(keyForm("HW:02005e1000ab"));
	REQUIRE_FALSE(keyForm("IP:192.0.2.10"));
	REQUIRE_FALSE(keyForm("hw:02005e1000a"));
	REQUIRE_FALSE(keyForm("hw:02005e1000abc"));
	REQUIRE_FALSE(keyForm("hw:"));
	REQUIRE_FALSE(keyForm("hw:02:00:5e:10:00:ab"));
	REQUIRE_FALSE(keyForm("hw:02005e1000ag"));
	REQUIRE_FALSE(keyForm("ip:"));
	REQUIRE_FALSE(keyForm("ip:192.0.2"));
	REQUIRE_FALSE(keyForm("ip:192.0.2.10.1"));
	REQUIRE_FALSE(keyForm("ip:192.0.2.256"));
	REQUIRE_FALSE(keyForm("ip:192.0.2.010"));
	REQUIRE_FALSE(keyForm("ip:192.0.2.10 "));
	REQUIRE_FALSE(keyForm(" ip:192.0.2.10"));
	REQUIRE_FALSE(keyForm(std::string("ip:192.0.2.10\0", 14)));
	REQUIRE_FALSE(keyForm(std::string("hw:02005e1000ab\0", 16)));
	REQUIRE_FALSE(keyForm(""));
	REQUIRE_FALSE(keyForm("192.0.2.10"));
	REQUIRE_FALSE(keyForm("02005e1000ab"));
}

TEST_CASE("rules nothing was set in let every device borrow", "[driver][satipaccess]")
{
	alignas(AccessRules) unsigned char raw[sizeof(AccessRules)];
	memset(raw, 0xff, sizeof(raw));
	AccessRules *r = new (raw) AccessRules;
	REQUIRE(r->mode == AccessAll);
	REQUIRE(mayLend(*r, hwKey(1)));
	r->~AccessRules();
}

TEST_CASE("a blocked device never lends, with all devices every other one does", "[driver][satipaccess]")
{
	const std::string allowed = hwKey(1), blocked = hwKey(2), waits = hwKey(3), unknown = ipKey(4);
	AccessRules r;
	r.allowed.insert(allowed);
	r.blocked.insert(blocked);
	// An entry without a decision is in neither set, like a device the list does not know.

	r.mode = AccessAll;
	REQUIRE(mayLend(r, allowed));
	REQUIRE_FALSE(mayLend(r, blocked));
	REQUIRE(mayLend(r, waits));
	REQUIRE(mayLend(r, unknown));

	r.mode = AccessListed;
	REQUIRE(mayLend(r, allowed));
	REQUIRE_FALSE(mayLend(r, blocked));
	REQUIRE_FALSE(mayLend(r, waits));
	REQUIRE_FALSE(mayLend(r, unknown));

	// A key in both sets is blocked.
	r.blocked.insert(allowed);
	r.mode = AccessAll;
	REQUIRE_FALSE(mayLend(r, allowed));
	r.mode = AccessListed;
	REQUIRE_FALSE(mayLend(r, allowed));
}

TEST_CASE("a device is named by the start of what it calls itself", "[driver][satipaccess]")
{
	REQUIRE(nameFrom("LibVLC/3.0.21 (LIVE555 Streaming Media v2016.11.28)") == "LibVLC");
	REQUIRE(nameFrom("TVHeadend/4.3") == "TVHeadend");
	REQUIRE(nameFrom("Kodi Linux") == "Kodi");
	REQUIRE(nameFrom("Client(x)") == "Client");
	REQUIRE(nameFrom("SatClient") == "SatClient");
	REQUIRE(nameFrom("") == "");
	REQUIRE(nameFrom("/1.0") == "");
	REQUIRE(nameFrom(" Lead/1.0") == "");
	REQUIRE(nameFrom("(x)") == "");
}

TEST_CASE("a name from what a device calls itself is printable ASCII of at most 24 characters",
	  "[driver][satipaccess]")
{
	// A control character ends the name; at the start it leaves nothing.
	REQUIRE(nameFrom("Bad\tName/1.0") == "Bad");
	REQUIRE(nameFrom("Bad\r\nInjected: x") == "Bad");
	REQUIRE(nameFrom(std::string("Nul\0Byte", 8)) == "Nul");
	REQUIRE(nameFrom("Del\x7f" "ete") == "Del");
	REQUIRE(nameFrom("\x1b[31mRed") == "");
	REQUIRE(nameFrom("\t") == "");

	REQUIRE(nameFrom(std::string(300, 'A')) == std::string(24, 'A'));
	REQUIRE(nameFrom(std::string(24, 'B') + "/1.0") == std::string(24, 'B'));
	REQUIRE(nameFrom(std::string(23, 'C') + "/1.0") == std::string(23, 'C'));

	// UTF-8 is no printable ASCII.
	REQUIRE(nameFrom("Ger\xc3\xa4t/1.0") == "Ger");
	REQUIRE(nameFrom("\xc3\xa4\xc3\xb6\xc3\xbc/1.0") == "");
}

TEST_CASE("a device seen is listed first without a decision and keeps its name", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1, kWall, "192.0.2.10", "LibVLC/3.0.21 (LIVE555)");
	REQUIRE(l.entries().size() == 1);
	AccessEntry e = front(l);
	REQUIRE(e.key == hwKey(1));
	REQUIRE(e.name == "LibVLC");
	REQUIRE(e.addr == "192.0.2.10");
	REQUIRE(e.decision == Undecided);
	REQUIRE_FALSE(e.asked);
	REQUIRE(e.seen_s == kWall);

	see(l, ipKey(20), -1, kWall + 10, "192.0.2.20", "TVHeadend/4.3");
	REQUIRE(keysOf(l) == std::vector<std::string>{ ipKey(20), hwKey(1) });
	REQUIRE(front(l).name == "TVHeadend");

	// The first comes again, from another address and with another agent.
	see(l, hwKey(1), -1, kWall + 20, "192.0.2.11", "Kodi/20.0");
	REQUIRE(keysOf(l) == std::vector<std::string>{ hwKey(1), ipKey(20) });
	e = entry(l, hwKey(1));
	REQUIRE(e.addr == "192.0.2.11");
	REQUIRE(e.seen_s == kWall + 20);
	REQUIRE(e.name == "LibVLC");

	// Neither a decision nor a name the user gave changes.
	REQUIRE(l.decide(ipKey(20), Allowed));
	REQUIRE(l.rename(ipKey(20), "Wohnzimmer"));
	see(l, ipKey(20), -1, kWall + 30, "192.0.2.20", "Other/1.0");
	REQUIRE(keysOf(l) == std::vector<std::string>{ ipKey(20), hwKey(1) });
	e = front(l);
	REQUIRE(e.name == "Wohnzimmer");
	REQUIRE(e.decision == Allowed);
	REQUIRE(e.seen_s == kWall + 30);

	// An agent that leaves nothing gives no name.
	see(l, hwKey(2), -1, kWall, "192.0.2.12", "");
	REQUIRE(front(l).name == "");
}

TEST_CASE("a request without a key or an address of the right form is not listed", "[driver][satipaccess]")
{
	AccessList l;
	see(l, "hw:02005E100001");
	see(l, "ip:192.0.2");
	see(l, "");
	see(l, hwKey(1), -1, kWall, "192.0.2");
	see(l, hwKey(1), -1, kWall, "192.0.2.10\tx");
	see(l, hwKey(1), -1, kWall, "");
	REQUIRE(l.entries().empty());
	REQUIRE_FALSE(l.storePending());

	// A listed device keeps its address.
	see(l, hwKey(1), -1, kWall, "192.0.2.10");
	see(l, hwKey(1), -1, kWall + 10, "x");
	REQUIRE(front(l).addr == "192.0.2.10");
	REQUIRE(front(l).seen_s == kWall);
}

TEST_CASE("a seventeenth device without a decision takes the place of the oldest one not asked about",
	  "[driver][satipaccess]")
{
	AccessList l;
	// Older than all others, with a decision.
	seeMany(l, 100, 1, Allowed);
	seeMany(l, 101, 1, Blocked);
	// 0 is heard of longest ago, 15 last.
	seeMany(l, 0, 16);
	l.asking(hwKey(0), 100);
	REQUIRE(waiting(l) == 16);

	see(l, hwKey(200));
	REQUIRE(l.entries().size() == 18);
	REQUIRE(front(l).key == hwKey(200));
	REQUIRE(entryOf(l, hwKey(1)) == NULL);
	REQUIRE(entryOf(l, hwKey(0)) != NULL);
	REQUIRE(entryOf(l, hwKey(100)) != NULL);
	REQUIRE(entryOf(l, hwKey(101)) != NULL);
	REQUIRE(waiting(l) == 16);

	see(l, hwKey(201));
	REQUIRE(entryOf(l, hwKey(2)) == NULL);
	REQUIRE(entryOf(l, hwKey(0)) != NULL);

	// A device heard of again is no longer the oldest.
	see(l, hwKey(3));
	see(l, hwKey(202));
	REQUIRE(entryOf(l, hwKey(3)) != NULL);
	REQUIRE(entryOf(l, hwKey(4)) == NULL);
	REQUIRE(l.entries().size() == 18);
	REQUIRE(waiting(l) == 16);
}

TEST_CASE("a new device is not listed while all sixteen without a decision were asked about",
	  "[driver][satipaccess]")
{
	AccessList l;
	seeMany(l, 0, 16);
	for (unsigned i = 0; i < 16; ++i)
		l.asking(hwKey(i), 100);
	l.stored(100, true);
	const std::vector<AccessEntry> before = l.entries();

	see(l, hwKey(50), 200);
	REQUIRE(sameList(l.entries(), before));
	REQUIRE(entryOf(l, hwKey(50)) == NULL);
	REQUIRE_FALSE(l.storePending());
	AccessEntry q;
	REQUIRE_FALSE(l.question(200, q));
}

TEST_CASE("in a list of 64 the one entry without a decision and not asked about gives way",
	  "[driver][satipaccess]")
{
	AccessList l;
	seeMany(l, 0, 30, Allowed);
	seeMany(l, 30, 1);
	seeMany(l, 31, 33, Blocked);
	REQUIRE(l.entries().size() == 64);

	see(l, hwKey(99));
	REQUIRE(l.entries().size() == 64);
	REQUIRE(front(l).key == hwKey(99));
	REQUIRE(entryOf(l, hwKey(30)) == NULL);
	for (unsigned i = 0; i < 64; ++i)
		if (i != 30)
			REQUIRE(entryOf(l, hwKey(i)) != NULL);
}

TEST_CASE("a new device is not listed while 64 entries have a decision", "[driver][satipaccess]")
{
	AccessList l;
	seeMany(l, 0, 32, Allowed);
	seeMany(l, 32, 32, Blocked);
	l.stored(100, true);
	const std::vector<AccessEntry> before = l.entries();

	see(l, hwKey(99), 200);
	REQUIRE(sameList(l.entries(), before));
	REQUIRE_FALSE(l.storePending());
}

TEST_CASE("the list tells whether a new device would find room", "[driver][satipaccess]")
{
	AccessList l;
	REQUIRE_FALSE(l.full());
	seeMany(l, 0, 16);
	REQUIRE_FALSE(l.full());
	for (unsigned i = 0; i < 15; ++i)
		l.asking(hwKey(i), 100);
	REQUIRE_FALSE(l.full());
	l.asking(hwKey(15), 100);
	REQUIRE(l.full());
	REQUIRE(l.decide(hwKey(0), Allowed));
	REQUIRE_FALSE(l.full());
	see(l, hwKey(16));
	REQUIRE_FALSE(l.full());
	l.asking(hwKey(16), 100);
	REQUIRE(l.full());

	AccessList m;
	seeMany(m, 0, 64, Blocked);
	REQUIRE(m.full());
	REQUIRE(m.decide(hwKey(5), Undecided));
	REQUIRE_FALSE(m.full());
	m.asking(hwKey(5), 100);
	REQUIRE(m.full());
	REQUIRE(m.remove(hwKey(6)));
	REQUIRE_FALSE(m.full());
}

TEST_CASE("a decision that changes nothing is refused", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1));
	see(l, hwKey(2));
	REQUIRE(l.decide(hwKey(1), Allowed));
	l.stored(100, true);

	REQUIRE_FALSE(l.decide(hwKey(1), Allowed));
	REQUIRE(l.decide(hwKey(1), Blocked));
	l.stored(100, true);
	REQUIRE_FALSE(l.decide(hwKey(1), Blocked));
	// No decision and not asked about: nothing to set back.
	REQUIRE_FALSE(l.decide(hwKey(2), Undecided));
	REQUIRE_FALSE(l.decide(hwKey(3), Allowed));
	REQUIRE_FALSE(l.decide(hwKey(3), Undecided));
	REQUIRE_FALSE(l.storePending());
	REQUIRE(entry(l, hwKey(1)).decision == Blocked);
	REQUIRE(entry(l, hwKey(2)).decision == Undecided);
}

TEST_CASE("setting an entry asked about back to no decision allows another question", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 100);
	l.asking(hwKey(1), 100);
	REQUIRE(entry(l, hwKey(1)).asked);

	REQUIRE(l.decide(hwKey(1), Undecided));
	REQUIRE_FALSE(entry(l, hwKey(1)).asked);
	REQUIRE(entry(l, hwKey(1)).decision == Undecided);

	see(l, hwKey(1), 300);
	AccessEntry q;
	REQUIRE(l.question(300, q));
	REQUIRE(q.key == hwKey(1));
}

TEST_CASE("an entry with a decision goes back to waiting only while fewer than sixteen wait",
	  "[driver][satipaccess]")
{
	AccessList l;
	seeMany(l, 100, 1, Allowed);
	seeMany(l, 0, 15);
	REQUIRE(l.roomToWait());
	REQUIRE(l.decide(hwKey(100), Undecided));
	REQUIRE(entry(l, hwKey(100)).decision == Undecided);
	REQUIRE(waiting(l) == 16);
	REQUIRE_FALSE(l.roomToWait());

	AccessList m;
	seeMany(m, 100, 1, Allowed);
	seeMany(m, 0, 16);
	REQUIRE_FALSE(m.roomToWait());
	m.stored(100, true);
	const std::vector<AccessEntry> before = m.entries();
	REQUIRE_FALSE(m.decide(hwKey(100), Undecided));
	REQUIRE(sameList(m.entries(), before));
	REQUIRE_FALSE(m.storePending());

	// An entry without a decision is cleared of its question all the same.
	m.asking(hwKey(0), 100);
	REQUIRE(m.decide(hwKey(0), Undecided));

	// One fewer waiting makes room again.
	REQUIRE(m.decide(hwKey(1), Blocked));
	REQUIRE(m.roomToWait());
	REQUIRE(m.decide(hwKey(100), Undecided));
}

TEST_CASE("whatever the list went through, it is read back from its text as it was", "[driver][satipaccess]")
{
	const char *const names[] = { "Wohnzimmer", "K\xc3\xbc" "che", "Tab\there", "\xe2\x82\xac", "", "x\x01y",
				      "a name that is longer than forty bytes in all" };
	const char *const addrs[] = { "192.0.2.10", "192.0.2.200", "198.51.100.7" };
	AccessList l;
	uint32_t r = 20261220u;
	int64_t mono = 0;
	size_t most = 0, most_waiting = 0;
	for (int step = 0; step < 3000; ++step)
	{
		r = r * 1103515245u + 12345u;
		const unsigned pick = (r >> 16) % 200;
		const std::string key = pick % 2 ? hwKey(pick) : ipKey(pick + 1);
		// A device of the list, or one of the pool while the list is empty.
		const std::string listed = l.entries().empty() ? key : l.entries()[pick % l.entries().size()].key;
		r = r * 1103515245u + 12345u;
		const unsigned op = (r >> 16) % 12;
		const unsigned arg = (r >> 24) % 7;
		mono += 7;
		if (op < 5)
			see(l, key, op == 0 ? mono : -1, op == 1 ? 0 : kWall + mono * 1000, addrs[arg % 3],
			    names[arg]);
		else if (op < 8)
			l.decide(listed, (Decision) (arg % 3));
		else if (op == 8)
			l.rename(listed, names[arg]);
		else if (op == 9 && arg == 0)
			l.remove(key);
		else if (op <= 10)
		{
			// A question that shows, or one that is taken back.
			l.asking(listed, mono);
			if (!(arg % 2 && l.showing(listed, mono)))
				l.unasked(listed);
		}
		else
			l.stored(mono, arg % 2);
		REQUIRE(l.entries().size() <= kMaxEntries);
		REQUIRE(waiting(l) <= kMaxUndecided);
		most = std::max(most, l.entries().size());
		most_waiting = std::max(most_waiting, waiting(l));

		AccessList back;
		unsigned skipped = 99;
		REQUIRE(back.read(l.write(), skipped));
		REQUIRE(skipped == 0);
		REQUIRE(sameList(back.entries(), l.entries()));
	}
	// The run went up to both limits.
	REQUIRE(most == kMaxEntries);
	REQUIRE(most_waiting == kMaxUndecided);
}

TEST_CASE("a name is cut at a whole character and has no control characters", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1));
	REQUIRE(l.rename(hwKey(1), "Wohnzimmer\tTV\r\n"));
	REQUIRE(entry(l, hwKey(1)).name == "WohnzimmerTV");
	REQUIRE_FALSE(l.rename(hwKey(1), "WohnzimmerTV"));
	REQUIRE_FALSE(l.rename(hwKey(2), "Kitchen"));

	std::string umlauts, euros;
	for (int i = 0; i < 20; ++i)
		umlauts += "\xc3\xa4";
	for (int i = 0; i < 14; ++i)
		euros += "\xe2\x82\xac";
	// Forty bytes stay whole.
	REQUIRE(l.rename(hwKey(1), umlauts));
	REQUIRE(entry(l, hwKey(1)).name == umlauts);
	// 41 bytes: the last character goes as a whole.
	REQUIRE(l.rename(hwKey(1), "x" + umlauts));
	REQUIRE(entry(l, hwKey(1)).name == "x" + umlauts.substr(0, 38));
	REQUIRE(l.rename(hwKey(1), euros));
	REQUIRE(entry(l, hwKey(1)).name == euros.substr(0, 39));
	// Control characters go before the name is cut.
	REQUIRE(l.rename(hwKey(1), std::string(10, '\x01') + std::string(40, 'y')));
	REQUIRE(entry(l, hwKey(1)).name == std::string(40, 'y'));
	// C1 control characters, DEL, a byte that begins no character, a character cut short.
	REQUIRE(l.rename(hwKey(1), "a\xc2\x85" "b\x7f" "c\xff" "d\xc3" "e"));
	REQUIRE(entry(l, hwKey(1)).name == "abcde");
	REQUIRE(l.rename(hwKey(1), std::string("nul\0byte", 8)));
	REQUIRE(entry(l, hwKey(1)).name == "nulbyte");
	REQUIRE(l.rename(hwKey(1), "K\xc3\xbc" "che \xe2\x82\xac"));
	REQUIRE(entry(l, hwKey(1)).name == "K\xc3\xbc" "che \xe2\x82\xac");
	// Nothing left: the name is empty.
	REQUIRE(l.rename(hwKey(1), "\t\n"));
	REQUIRE(entry(l, hwKey(1)).name == "");
}

TEST_CASE("a removed entry is gone with what the list knew of it", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000, kWall, "192.0.2.10", "First/1.0");
	see(l, hwKey(2));
	REQUIRE(l.remove(hwKey(1)));
	REQUIRE(keysOf(l) == std::vector<std::string>{ hwKey(2) });
	REQUIRE_FALSE(l.remove(hwKey(1)));
	REQUIRE_FALSE(l.remove(hwKey(3)));

	// It comes back as a new device, without its earlier refusal.
	see(l, hwKey(1), -1, kWall, "192.0.2.10", "Second/1.0");
	REQUIRE(front(l).name == "Second");
	AccessEntry q;
	REQUIRE_FALSE(l.question(1000, q));
}

TEST_CASE("the rules name the decisions only", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1));
	see(l, hwKey(2));
	see(l, hwKey(3));
	see(l, hwKey(4));
	REQUIRE(l.decide(hwKey(1), Allowed));
	REQUIRE(l.decide(hwKey(2), Blocked));
	l.asking(hwKey(4), 100);

	AccessRules r;
	r.mode = AccessAll;
	r.allowed.insert(hwKey(9));
	r.blocked.insert(hwKey(9));
	l.rules(AccessListed, r);
	REQUIRE(r.mode == AccessListed);
	REQUIRE(r.allowed == std::set<std::string>{ hwKey(1) });
	REQUIRE(r.blocked == std::set<std::string>{ hwKey(2) });

	l.rules(AccessAll, r);
	REQUIRE(r.mode == AccessAll);
	REQUIRE(r.allowed == std::set<std::string>{ hwKey(1) });
	REQUIRE(r.blocked == std::set<std::string>{ hwKey(2) });

	AccessList empty;
	empty.rules(AccessListed, r);
	REQUIRE(r.allowed.empty());
	REQUIRE(r.blocked.empty());
}

TEST_CASE("no question about a device that was not turned away", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1);
	AccessEntry q;
	REQUIRE_FALSE(l.question(100, q));
	REQUIRE_FALSE(l.question(700, q));

	see(l, hwKey(2), 150);
	REQUIRE(l.question(150, q));
	REQUIRE(q.key == hwKey(2));
}

TEST_CASE("no question 601 s after the refusal, also where the request is taken only then",
	  "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	AccessEntry q;
	REQUIRE_FALSE(l.question(1601, q));
	REQUIRE(l.question(1600, q));
	REQUIRE(q.key == hwKey(1));
	REQUIRE(l.question(1000, q));
}

TEST_CASE("no question about a device that was asked about", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1);
	l.asking(hwKey(1), 0);
	see(l, hwKey(1), 1000);
	AccessEntry q;
	REQUIRE_FALSE(l.question(1000, q));

	// The time since the last question is not what holds it.
	see(l, hwKey(2), 1000);
	REQUIRE(l.question(1000, q));
	REQUIRE(q.key == hwKey(2));
}

TEST_CASE("no question within 60 s of the last one", "[driver][satipaccess]")
{
	AccessList l;
	// No question before: none to wait for.
	see(l, hwKey(1), 10);
	see(l, hwKey(2), 20);
	AccessEntry q;
	REQUIRE(l.question(20, q));
	REQUIRE(q.key == hwKey(1));
	l.asking(hwKey(1), 20);
	REQUIRE_FALSE(l.question(20, q));
	REQUIRE_FALSE(l.question(79, q));
	REQUIRE(l.question(80, q));
	REQUIRE(q.key == hwKey(2));
}

TEST_CASE("of two devices the one turned away longer ago is asked about first", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	see(l, hwKey(2), 1100);
	AccessEntry q;
	REQUIRE(l.question(1200, q));
	REQUIRE(q.key == hwKey(1));

	AccessList m;
	see(m, hwKey(2), 1100);
	see(m, hwKey(1), 1000);
	REQUIRE(m.question(1200, q));
	REQUIRE(q.key == hwKey(1));

	// The older refusal is no longer fresh: the other one is asked about.
	REQUIRE(m.question(1601, q));
	REQUIRE(q.key == hwKey(2));
}

TEST_CASE("no question about a device with a decision", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	REQUIRE(l.decide(hwKey(1), Blocked));
	AccessEntry q;
	REQUIRE_FALSE(l.question(1000, q));
	REQUIRE(l.decide(hwKey(1), Allowed));
	REQUIRE_FALSE(l.question(1000, q));
}

TEST_CASE("a write just before does not hold a question up", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	AccessEntry q;
	l.stored(1000, true);
	REQUIRE(l.question(1000, q));
	l.stored(1000, false);
	REQUIRE(l.question(1000, q));

	// The gap runs from the last question, not from the last write.
	see(l, hwKey(2), 1000);
	l.asking(hwKey(1), 1000);
	l.stored(1060, true);
	REQUIRE(l.question(1060, q));
	REQUIRE(q.key == hwKey(2));
}

TEST_CASE("a question that would show only 601 s after the refusal is not put and may come again",
	  "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	AccessEntry q;
	REQUIRE(l.question(1600, q));
	l.asking(hwKey(1), 1600);
	REQUIRE(entry(l, hwKey(1)).asked);
	l.stored(1600, true);
	// The write took its time. Nothing changes by that alone.
	REQUIRE_FALSE(l.showing(hwKey(1), 1601));
	REQUIRE(entry(l, hwKey(1)).asked);
	REQUIRE_FALSE(l.storePending());
	l.unasked(hwKey(1));
	REQUIRE_FALSE(entry(l, hwKey(1)).asked);
	// That waits to be written, without haste.
	REQUIRE(l.storePending());
	REQUIRE_FALSE(l.storeDue(1601));
	REQUIRE(l.storeDue(1660));

	// The next refusal brings the question back.
	see(l, hwKey(1), 1700);
	REQUIRE(l.question(1700, q));
	REQUIRE(q.key == hwKey(1));
	l.asking(hwKey(1), 1700);
	REQUIRE(l.showing(hwKey(1), 2300));
	REQUIRE(entry(l, hwKey(1)).asked);

	// A device the list does not hold has no question.
	REQUIRE_FALSE(l.showing(hwKey(9), 2300));
}

TEST_CASE("the file tells a question that was being prepared from one that was put", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	l.stored(1000, true);
	l.asking(hwKey(1), 1000);
	// At once, before anything of the question shows.
	REQUIRE(l.storeDue(1000));
	REQUIRE(l.write() == std::string(kHead) + clientLine(hwKey(1), "u", "2", "1700000000", "192.0.2.10", "TestClient"));
	l.stored(1000, true);

	// The run ends here: the question was not put, so it may come.
	AccessList after;
	unsigned skipped = 9;
	REQUIRE(after.read(l.write(), skipped));
	REQUIRE(skipped == 0);
	REQUIRE_FALSE(entry(after, hwKey(1)).asked);
	REQUIRE(after.write() == std::string(kHead) + clientLine(hwKey(1), "u", "0", "1700000000", "192.0.2.10", "TestClient"));
	see(after, hwKey(1), 50);
	AccessEntry q;
	REQUIRE(after.question(50, q));

	// It shows: written at once again, and from then on it was put.
	REQUIRE(l.showing(hwKey(1), 1001));
	REQUIRE(l.storeDue(1001));
	REQUIRE(l.write() == std::string(kHead) + clientLine(hwKey(1), "u", "1", "1700000000", "192.0.2.10", "TestClient"));
	AccessList put;
	REQUIRE(put.read(l.write(), skipped));
	REQUIRE(entry(put, hwKey(1)).asked);
	see(put, hwKey(1), 50);
	REQUIRE_FALSE(put.question(50, q));
}

TEST_CASE("a question taken back leaves the file as it tells that already", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	l.stored(1000, true);
	l.asking(hwKey(1), 1000);
	l.stored(1000, true);
	l.unasked(hwKey(1));
	REQUIRE_FALSE(entry(l, hwKey(1)).asked);
	REQUIRE_FALSE(l.storeDue(1000));
	REQUIRE(l.storeDue(1060));
	REQUIRE(l.write() == std::string(kHead) + clientLine(hwKey(1), "u", "0", "1700000000", "192.0.2.10", "TestClient"));

	// The gap to the next try runs from this one.
	AccessEntry q;
	REQUIRE_FALSE(l.question(1059, q));
	REQUIRE(l.question(1060, q));
	REQUIRE(q.key == hwKey(1));

	// Nothing shows without a question being prepared.
	REQUIRE_FALSE(l.showing(hwKey(1), 1060));
	REQUIRE_FALSE(entry(l, hwKey(1)).asked);
}

TEST_CASE("only a question that is being prepared is taken back", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	see(l, hwKey(2), 1000);
	l.asking(hwKey(1), 1000);
	REQUIRE(l.showing(hwKey(1), 1000));
	l.stored(1000, true);
	// It was put: it stays so.
	l.unasked(hwKey(1));
	REQUIRE(entry(l, hwKey(1)).asked);
	REQUIRE_FALSE(l.storePending());
	// Nor is one taken back that was never prepared, or that the list does not hold.
	l.unasked(hwKey(2));
	l.unasked(hwKey(9));
	REQUIRE_FALSE(entry(l, hwKey(2)).asked);
	REQUIRE_FALSE(l.storePending());

	// A decision, and a removal, end a preparation.
	l.asking(hwKey(2), 1100);
	REQUIRE(l.decide(hwKey(2), Blocked));
	REQUIRE_FALSE(l.showing(hwKey(2), 1100));
	REQUIRE(l.write().find("\t2\t") == std::string::npos);
	see(l, hwKey(3), 1200);
	l.asking(hwKey(3), 1200);
	REQUIRE(l.remove(hwKey(3)));
	see(l, hwKey(3), 1300);
	REQUIRE_FALSE(l.showing(hwKey(3), 1300));
	REQUIRE_FALSE(entry(l, hwKey(3)).asked);
}

TEST_CASE("a decision that ends a preparation leaves the device as not asked about", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	see(l, hwKey(2), 1000);
	l.stored(1000, true);
	l.asking(hwKey(1), 1000);
	REQUIRE(l.decide(hwKey(1), Blocked));
	REQUIRE_FALSE(entry(l, hwKey(1)).asked);
	REQUIRE(l.write().find(clientLine(hwKey(1), "b", "0", "1700000000", "192.0.2.10", "TestClient")) != std::string::npos);
	l.asking(hwKey(2), 1100);
	REQUIRE(l.decide(hwKey(2), Allowed));
	REQUIRE_FALSE(entry(l, hwKey(2)).asked);
	REQUIRE(l.write().find(clientLine(hwKey(2), "a", "0", "1700000000", "192.0.2.10", "TestClient")) != std::string::npos);

	// A question that was put stays put with the answer to it.
	see(l, hwKey(3), 1200);
	l.asking(hwKey(3), 1200);
	REQUIRE(l.showing(hwKey(3), 1200));
	REQUIRE(l.decide(hwKey(3), Allowed));
	REQUIRE(entry(l, hwKey(3)).asked);
	REQUIRE(l.write().find(clientLine(hwKey(3), "a", "1", "1700000000", "192.0.2.10", "TestClient")) != std::string::npos);
}

TEST_CASE("a question being prepared may be put while the refusal is at most 600 s old", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	see(l, hwKey(2), 1000);
	// Nothing is being prepared yet.
	REQUIRE_FALSE(l.fresh(hwKey(1), 1000));
	l.asking(hwKey(1), 1000);
	REQUIRE(l.fresh(hwKey(1), 1000));
	REQUIRE(l.fresh(hwKey(1), 1600));
	REQUIRE_FALSE(l.fresh(hwKey(1), 1601));
	REQUIRE_FALSE(l.fresh(hwKey(2), 1000));
	REQUIRE_FALSE(l.fresh(hwKey(9), 1000));
	REQUIRE_FALSE(l.fresh("", 1000));
	// The look changes nothing.
	REQUIRE(entry(l, hwKey(1)).asked);
	REQUIRE(l.write().find("\t2\t") != std::string::npos);
	REQUIRE(l.showing(hwKey(1), 1600));
	// Put: nothing is being prepared any more.
	REQUIRE_FALSE(l.fresh(hwKey(1), 1600));
}

TEST_CASE("the gap to the next question runs from when the last one showed", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 990);
	see(l, hwKey(2), 1000);
	AccessEntry q;
	REQUIRE(l.question(1000, q));
	REQUIRE(q.key == hwKey(1));
	l.asking(hwKey(1), 1000);
	// The write before the question took half a minute.
	REQUIRE(l.showing(hwKey(1), 1030));
	REQUIRE_FALSE(l.question(1060, q));
	REQUIRE_FALSE(l.question(1089, q));
	REQUIRE(l.question(1090, q));
	REQUIRE(q.key == hwKey(2));
}

TEST_CASE("a later request without a refusal leaves the earlier refusal", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), 1000);
	see(l, hwKey(1), -1);
	AccessEntry q;
	REQUIRE(l.question(1300, q));
	REQUIRE(l.question(1600, q));
	REQUIRE_FALSE(l.question(1601, q));

	// Nor does a refusal older than the one known.
	see(l, hwKey(1), 900);
	REQUIRE(l.question(1600, q));
	// A later one counts.
	see(l, hwKey(1), 1500);
	REQUIRE(l.question(2100, q));
}

TEST_CASE("a request without a refusal early in the run makes no device to ask about", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1);
	AccessEntry q;
	REQUIRE_FALSE(l.question(5, q));
	REQUIRE_FALSE(l.question(0, q));
	REQUIRE_FALSE(l.question(600, q));
}

TEST_CASE("what the user did and a question are written at once, also just after another write",
	  "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1);
	see(l, hwKey(2), -1);
	see(l, hwKey(3), -1);
	l.stored(0, true);
	REQUIRE_FALSE(l.storePending());
	REQUIRE_FALSE(l.storeDue(0));

	// A write of a new entry, then at once each change of the user.
	see(l, hwKey(4), -1);
	REQUIRE(l.storeDue(1000));
	l.stored(1000, true);
	REQUIRE_FALSE(l.storeDue(1000));
	REQUIRE(l.decide(hwKey(1), Allowed));
	REQUIRE(l.storePending());
	REQUIRE(l.storeDue(1000));
	l.stored(1000, true);
	REQUIRE(l.rename(hwKey(1), "Wohnzimmer"));
	REQUIRE(l.storeDue(1001));
	l.stored(1001, true);
	REQUIRE(l.remove(hwKey(2)));
	REQUIRE(l.storeDue(1002));
	l.stored(1002, true);
	l.asking(hwKey(3), 1003);
	REQUIRE(l.storeDue(1003));
	l.stored(1003, true);
	REQUIRE_FALSE(l.storePending());

	// A new entry that waits does not hold back what the user did.
	see(l, hwKey(5), -1);
	REQUIRE_FALSE(l.storeDue(1004));
	REQUIRE(l.decide(hwKey(5), Blocked));
	REQUIRE(l.storeDue(1004));
	l.stored(1004, true);
	REQUIRE_FALSE(l.storePending());
}

TEST_CASE("a new entry is written 60 s after the last attempt, the first one of a run at once",
	  "[driver][satipaccess]")
{
	AccessList l;
	REQUIRE_FALSE(l.storePending());
	see(l, hwKey(1), -1);
	REQUIRE(l.storePending());
	REQUIRE(l.storeDue(1000));
	l.stored(1000, true);

	see(l, hwKey(2), -1);
	REQUIRE(l.storePending());
	REQUIRE_FALSE(l.storeDue(1010));
	REQUIRE_FALSE(l.storeDue(1059));
	REQUIRE(l.storeDue(1060));

	// The gap runs from an attempt of any kind.
	REQUIRE(l.decide(hwKey(1), Allowed));
	l.stored(1030, true);
	see(l, hwKey(3), -1);
	REQUIRE_FALSE(l.storeDue(1089));
	REQUIRE(l.storeDue(1090));
	l.stored(1090, false);
	see(l, hwKey(4), -1);
	REQUIRE_FALSE(l.storeDue(1149));
	REQUIRE(l.storeDue(1150));

	// Seen again without a new day: nothing to write.
	AccessList m;
	see(m, hwKey(1), -1);
	m.stored(0, true);
	see(m, hwKey(1), -1, kWall + 100);
	REQUIRE_FALSE(m.storePending());
}

TEST_CASE("the time last seen alone is written once it is a day ahead of the one in the file",
	  "[driver][satipaccess]")
{
	AccessList l;
	unsigned skipped = 0;
	REQUIRE(l.read(std::string(kHead) + clientLine(hwKey(1), "a", "0", "1700000000", "192.0.2.10", "A") +
		       clientLine(hwKey(2), "u", "0", "0", "192.0.2.11", "B"),
		       skipped));
	REQUIRE_FALSE(l.storePending());

	// An hour at a time for a day: the list shows it, the file need not know.
	for (int64_t t = kWall + 3600; t <= kWall + kSeenStepS; t += 3600)
		see(l, hwKey(1), -1, t);
	REQUIRE(entry(l, hwKey(1)).seen_s == kWall + kSeenStepS);
	REQUIRE_FALSE(l.storePending());
	// A second more than a day ahead of the file.
	see(l, hwKey(1), -1, kWall + kSeenStepS + 1);
	REQUIRE(l.storePending());
	REQUIRE(l.storeDue(100));
	l.stored(100, true);
	REQUIRE_FALSE(l.storePending());

	// From there the next day counts.
	see(l, hwKey(1), -1, kWall + 2 * kSeenStepS + 1);
	REQUIRE_FALSE(l.storePending());
	see(l, hwKey(1), -1, kWall + 2 * kSeenStepS + 2);
	REQUIRE(l.storePending());
	l.stored(200, true);

	// A time where the file has none.
	see(l, hwKey(2), -1, kWall);
	REQUIRE(l.storePending());
	l.stored(300, true);
	see(l, hwKey(2), -1, kWall + 10);
	REQUIRE_FALSE(l.storePending());
}

TEST_CASE("a write that failed waits and is tried again like one nobody asked for", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1);
	l.stored(0, false);
	REQUIRE(l.storePending());
	REQUIRE_FALSE(l.storeDue(0));
	REQUIRE_FALSE(l.storeDue(59));
	REQUIRE(l.storeDue(60));

	// What the user did as well.
	l.stored(100, true);
	REQUIRE(l.decide(hwKey(1), Allowed));
	REQUIRE(l.storeDue(100));
	l.stored(100, false);
	REQUIRE(l.storePending());
	REQUIRE_FALSE(l.storeDue(100));
	REQUIRE_FALSE(l.storeDue(159));
	REQUIRE(l.storeDue(160));
	// Until the user does something again.
	REQUIRE(l.rename(hwKey(1), "Wohnzimmer"));
	REQUIRE(l.storeDue(101));
	l.stored(101, false);
	REQUIRE_FALSE(l.storeDue(102));
	// Or a question is put.
	see(l, hwKey(2), 102);
	l.asking(hwKey(2), 102);
	REQUIRE(l.storeDue(102));
	l.stored(103, true);
	REQUIRE_FALSE(l.storePending());
}

TEST_CASE("a clock that is not set leaves the time last seen as it was", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1, kWall);
	see(l, hwKey(1), -1, 0);
	REQUIRE(entry(l, hwKey(1)).seen_s == kWall);
	see(l, hwKey(1), -1, kYear2020 - 1);
	REQUIRE(entry(l, hwKey(1)).seen_s == kWall);
	see(l, hwKey(1), -1, -5);
	REQUIRE(entry(l, hwKey(1)).seen_s == kWall);

	see(l, hwKey(2), -1, 0);
	REQUIRE(entry(l, hwKey(2)).seen_s == 0);
	see(l, hwKey(3), -1, 86400);
	REQUIRE(entry(l, hwKey(3)).seen_s == 0);
	l.stored(150, true);
	see(l, hwKey(2), -1, kYear2020 - 1);
	REQUIRE_FALSE(l.storePending());
	see(l, hwKey(2), -1, kYear2020);
	REQUIRE(entry(l, hwKey(2)).seen_s == kYear2020);
	REQUIRE(l.storePending());
}

TEST_CASE("a time last seen that the clock of the box cannot tell is no time", "[driver][satipaccess]")
{
	struct tm t;
	REQUIRE(seenTime(kWall, t));
	REQUIRE(t.tm_year + 1900 == 2023);
	REQUIRE_FALSE(seenTime(0, t));
	REQUIRE_FALSE(seenTime(-5, t));
	// The longest number a line of the file may hold.
	REQUIRE_FALSE(seenTime(999999999999999999LL, t));
}

TEST_CASE("the list is read back from its text in the same order", "[driver][satipaccess]")
{
	AccessList l;
	see(l, hwKey(1), -1, kWall, "192.0.2.10", "LibVLC/3.0");
	see(l, ipKey(20), -1, 0, "192.0.2.20", "");
	see(l, hwKey(3), 100, kWall + 5, "198.51.100.3", "TVHeadend/4.3");
	see(l, hwKey(4), -1, kWall + 6, "192.0.2.14", "Kodi");
	REQUIRE(l.decide(hwKey(1), Allowed));
	REQUIRE(l.decide(ipKey(20), Blocked));
	l.asking(hwKey(3), 100);
	REQUIRE(l.showing(hwKey(3), 100));
	REQUIRE(l.rename(hwKey(4), "K\xc3\xbc" "che"));
	const std::string text = l.write();
	REQUIRE(text == std::string(kHead) +
			clientLine(hwKey(4), "u", "0", "1700000006", "192.0.2.14", "K\xc3\xbc" "che") +
			clientLine(hwKey(3), "u", "1", "1700000005", "198.51.100.3", "TVHeadend") +
			clientLine(ipKey(20), "b", "0", "0", "192.0.2.20", "") +
			clientLine(hwKey(1), "a", "0", "1700000000", "192.0.2.10", "LibVLC"));

	AccessList back;
	unsigned skipped = 99;
	REQUIRE(back.read(text, skipped));
	REQUIRE(skipped == 0);
	REQUIRE(sameList(back.entries(), l.entries()));
	REQUIRE(back.write() == text);
	// A list read is nothing to write.
	REQUIRE_FALSE(back.storePending());

	AccessList none;
	REQUIRE(none.write() == kHead);
	REQUIRE(back.read(kHead, skipped));
	REQUIRE(back.entries().empty());
}

TEST_CASE("text without the line that names the format is no list", "[driver][satipaccess]")
{
	AccessList l;
	unsigned skipped = 99;
	const std::string one = clientLine(hwKey(1), "a", "0", "0", "192.0.2.10", "A");
	REQUIRE(l.read(std::string(kHead) + one, skipped));
	REQUIRE(l.entries().size() == 1);

	REQUIRE_FALSE(l.read(one, skipped));
	REQUIRE(l.entries().empty());
	REQUIRE(skipped == 0);
	REQUIRE_FALSE(l.read("", skipped));
	REQUIRE_FALSE(l.read("satip-access 2\n" + one, skipped));
	REQUIRE_FALSE(l.read("satip-access 1\r\n" + one, skipped));
	REQUIRE_FALSE(l.read("\nsatip-access 1\n" + one, skipped));
	REQUIRE_FALSE(l.read("satip-access\n" + one, skipped));
	REQUIRE(l.entries().empty());
	REQUIRE(l.write() == kHead);
}

TEST_CASE("a client line that is not right is passed over and counted", "[driver][satipaccess]")
{
	const std::string good = clientLine(hwKey(1), "a", "0", "1700000000", "192.0.2.10", "A");
	const std::string good2 = clientLine(ipKey(2), "u", "1", "0", "192.0.2.2", "");
	const std::string bad[] = {
		"client\t" + hwKey(3) + "\ta\t0\t0\t192.0.2.10\n",
		clientLine("hw:02005E100004", "a", "0", "0", "192.0.2.10", "B"),
		clientLine("mac:02005e100005", "a", "0", "0", "192.0.2.10", "B"),
		clientLine(hwKey(6), "x", "0", "0", "192.0.2.10", "B"),
		clientLine(hwKey(7), "a", "0", "0", "192.0.2.10", "Tab\tName"),
		clientLine(hwKey(8), "a", "3", "0", "192.0.2.10", "B"),
		clientLine(hwKey(21), "a", "", "0", "192.0.2.10", "B"),
		clientLine(hwKey(22), "a", "10", "0", "192.0.2.10", "B"),
		clientLine(hwKey(9), "a", "0", "abc", "192.0.2.10", "B"),
		clientLine(hwKey(10), "a", "0", "-5", "192.0.2.10", "B"),
		clientLine(hwKey(11), "a", "0", "", "192.0.2.10", "B"),
		clientLine(hwKey(12), "a", "0", "1000", "192.0.2.10", "B"),
		clientLine(hwKey(13), "a", "0", "01700000000", "192.0.2.10", "B"),
		clientLine(hwKey(14), "a", "0", "99999999999999999999", "192.0.2.10", "B"),
		clientLine(hwKey(15), "a", "0", "0", "192.0.2", "B"),
		clientLine(hwKey(16), "a", "0", "0", "", "B"),
		clientLine(hwKey(17), "a", "0", "0", "192.0.2.10", std::string(41, 'n')),
		clientLine(hwKey(18), "a", "0", "0", "192.0.2.10", "Bell\x07"),
		clientLine(hwKey(19), "a", "0", "0", "192.0.2.10", "Half\xc3"),
		clientLine(hwKey(20), "ab", "0", "0", "192.0.2.10", "B"),
		"client\n",
		"client\t\t\t\t\t\t\n",
		// The same key once more.
		clientLine(hwKey(1), "b", "0", "0", "192.0.2.10", "Again"),
	};
	const unsigned bad_count = sizeof(bad) / sizeof(bad[0]);
	std::string text = std::string(kHead) + good;
	for (unsigned i = 0; i < bad_count; ++i)
		text += bad[i];
	text += good2;

	AccessList l;
	unsigned skipped = 0;
	REQUIRE(l.read(text, skipped));
	REQUIRE(skipped == bad_count);
	REQUIRE(keysOf(l) == std::vector<std::string>{ hwKey(1), ipKey(2) });
	REQUIRE(entry(l, hwKey(1)).decision == Allowed);
	REQUIRE(entry(l, hwKey(1)).name == "A");
	REQUIRE(entry(l, ipKey(2)).asked);
	REQUIRE(l.write() == std::string(kHead) + good + good2);
}

TEST_CASE("lines of another kind are written as they were, behind the entries", "[driver][satipaccess]")
{
	const std::string box1 = "box\tpaired-one\t42", box2 = "box\tpaired-two\t43";
	const std::string text = std::string(kHead) + box1 + "\n" +
				 clientLine(hwKey(1), "a", "0", "0", "192.0.2.10", "A") + "clientx\tsomething\n" + "\n" +
				 clientLine(hwKey(2), "b", "0", "0", "192.0.2.11", "B") + box2 + "\n";
	AccessList l;
	unsigned skipped = 99;
	REQUIRE(l.read(text, skipped));
	REQUIRE(skipped == 0);
	REQUIRE(l.entries().size() == 2);
	const std::string entries = clientLine(hwKey(1), "a", "0", "0", "192.0.2.10", "A") +
				    clientLine(hwKey(2), "b", "0", "0", "192.0.2.11", "B");
	REQUIRE(l.write() == std::string(kHead) + entries + box1 + "\n" + "clientx\tsomething\n" + "\n" + box2 + "\n");

	// They follow the entries through changes.
	see(l, hwKey(3), -1, 0, "192.0.2.12", "C/1");
	REQUIRE(l.write() == std::string(kHead) + clientLine(hwKey(3), "u", "0", "0", "192.0.2.12", "C") + entries +
				     box1 + "\n" + "clientx\tsomething\n" + "\n" + box2 + "\n");
}

TEST_CASE("lines of another kind are kept while the text stays within its size", "[driver][satipaccess]")
{
	// Lines of 100 bytes with their end, up to the size of a file.
	std::string text = kHead;
	std::vector<std::string> lines;
	for (unsigned i = 0; text.size() + 100 <= kMaxAccessFile; ++i)
	{
		char head[16];
		snprintf(head, sizeof(head), "box\t%04u\t", i);
		lines.push_back(head + std::string(99 - strlen(head), 'p'));
		text += lines.back() + "\n";
	}
	AccessList l;
	unsigned skipped = 99;
	REQUIRE(l.read(text, skipped));
	REQUIRE(l.write() == text);

	// Ten entries push the last lines out, the first ones stay in their order.
	for (unsigned i = 0; i < 10; ++i)
		see(l, hwKey(i));
	const std::string now = l.write();
	REQUIRE(now.size() <= kMaxAccessFile);
	REQUIRE(l.read(now, skipped));
	REQUIRE(skipped == 0);
	REQUIRE(l.entries().size() == 10);
	const std::string tail = now.substr(now.find("box\t"));
	std::string kept;
	size_t n = 0;
	while (kept.size() < tail.size())
		kept += lines[n++] + "\n";
	REQUIRE(kept == tail);
	REQUIRE(n < lines.size());
	REQUIRE(now.size() + 100 > kMaxAccessFile);
}

TEST_CASE("a 65th entry and a 17th without a decision are passed over", "[driver][satipaccess]")
{
	std::string text = kHead;
	for (unsigned i = 0; i < 65; ++i)
		text += clientLine(hwKey(i), i % 2 ? "a" : "b", "0", "0", "192.0.2.10", "");
	AccessList l;
	unsigned skipped = 0;
	REQUIRE(l.read(text, skipped));
	REQUIRE(skipped == 1);
	REQUIRE(l.entries().size() == 64);
	REQUIRE(last(l).key == hwKey(63));
	REQUIRE(entryOf(l, hwKey(64)) == NULL);

	text = kHead;
	for (unsigned i = 0; i < 17; ++i)
		text += clientLine(hwKey(i), "u", i % 2 ? "1" : "0", "0", "192.0.2.10", "");
	text += clientLine(hwKey(17), "a", "0", "0", "192.0.2.10", "");
	REQUIRE(l.read(text, skipped));
	REQUIRE(skipped == 1);
	REQUIRE(l.entries().size() == 17);
	REQUIRE(waiting(l) == 16);
	REQUIRE(entryOf(l, hwKey(16)) == NULL);
	REQUIRE(entryOf(l, hwKey(17)) != NULL);
}

TEST_CASE("text larger than a list file is no list", "[driver][satipaccess]")
{
	const std::string one = clientLine(hwKey(1), "a", "0", "0", "192.0.2.10", "A");
	std::string text = std::string(kHead) + one + "box\t";
	text += std::string(kMaxAccessFile - 1 - text.size(), 'p') + "\n";
	REQUIRE(text.size() == kMaxAccessFile);

	AccessList l;
	unsigned skipped = 99;
	REQUIRE(l.read(text, skipped));
	REQUIRE(l.entries().size() == 1);
	REQUIRE(l.write() == text);

	REQUIRE_FALSE(l.read(text + "x", skipped));
	REQUIRE(l.entries().empty());
	REQUIRE(l.write() == kHead);
}

TEST_CASE("zero bytes and lines without an end break nothing", "[driver][satipaccess]")
{
	AccessList l;
	unsigned skipped = 99;
	// The last line has no end.
	const std::string one = clientLine(hwKey(1), "a", "0", "0", "192.0.2.10", "A");
	REQUIRE(l.read(std::string(kHead) + one.substr(0, one.size() - 1), skipped));
	REQUIRE(skipped == 0);
	REQUIRE(l.entries().size() == 1);
	REQUIRE(l.write() == std::string(kHead) + one);
	REQUIRE(l.read("satip-access 1", skipped));
	REQUIRE(l.entries().empty());

	// A line cut short.
	REQUIRE(l.read(std::string(kHead) + one + "client\t" + hwKey(2) + "\ta\t0", skipped));
	REQUIRE(skipped == 1);
	REQUIRE(l.entries().size() == 1);

	// Zero bytes in an entry, in a line of another kind, in the head.
	const std::string zero_name = clientLine(hwKey(3), "a", "0", "0", "192.0.2.10", std::string("A\0B", 3));
	const std::string zero_key = clientLine(std::string("hw:02005e10\0\0\0\0", 15), "a", "0", "0", "192.0.2.10", "");
	const std::string zero_other = std::string("box\t\0\0\t1", 8);
	REQUIRE(l.read(std::string(kHead) + zero_name + zero_key + one + zero_other + "\n", skipped));
	REQUIRE(skipped == 2);
	REQUIRE(keysOf(l) == std::vector<std::string>{ hwKey(1) });
	REQUIRE(l.write() == std::string(kHead) + one + zero_other + "\n");

	REQUIRE_FALSE(l.read(std::string("satip-access 1\0\n", 16) + one, skipped));
	REQUIRE_FALSE(l.read(std::string(64, '\0'), skipped));
	REQUIRE(l.entries().empty());
}
