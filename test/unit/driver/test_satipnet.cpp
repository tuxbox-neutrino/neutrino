/*
 * test_satipnet.cpp - the addresses and the identity of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, addresses and identity, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases follow a box through runs with interfaces that come and go,
 * compare lists of addresses, and read the interfaces of the machine they
 * run on.
 */

#include "support/catch.hpp"

#include <driver/satip/satipnet.h>

#include <arpa/inet.h>
#include <linux/if.h>
#include <net/if_arp.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

using namespace satip;

namespace
{

const unsigned char kRnd[16] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
				 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff };

Hw hw(const std::string &name, unsigned char last)
{
	Hw h;
	h.name = name;
	const unsigned char mac[6] = { 0x00, 0x1d, 0xec, 0x0a, 0x0b, last };
	memcpy(h.mac, mac, sizeof(mac));
	return h;
}

std::vector<Hw> hws(const Hw *a = NULL, const Hw *b = NULL)
{
	std::vector<Hw> v;
	if (a) v.push_back(*a);
	if (b) v.push_back(*b);
	return v;
}

Iface iface(const std::string &name, unsigned index, const char *addr, const char *mask = "255.255.255.0")
{
	Iface i;
	i.name = name;
	i.index = index;
	inet_pton(AF_INET, addr, &i.addr);
	inet_pton(AF_INET, mask, &i.mask);
	return i;
}

std::vector<Iface> ifaces(const Iface *a = NULL, const Iface *b = NULL, const Iface *c = NULL)
{
	std::vector<Iface> v;
	if (a) v.push_back(*a);
	if (b) v.push_back(*b);
	if (c) v.push_back(*c);
	return v;
}

std::string text(const struct in_addr &a)
{
	char buf[INET_ADDRSTRLEN] = "";
	inet_ntop(AF_INET, &a, buf, sizeof(buf));
	return buf;
}

struct in_addr addr(const char *s)
{
	struct in_addr a;
	inet_pton(AF_INET, s, &a);
	return a;
}

// 8-4-4-4-12 in lower case hex.
bool uuidForm(const std::string &u)
{
	if (u.size() != 36)
		return false;
	for (size_t i = 0; i < u.size(); ++i)
	{
		const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
		const bool hex = (u[i] >= '0' && u[i] <= '9') || (u[i] >= 'a' && u[i] <= 'f');
		if (dash ? u[i] != '-' : !hex)
			return false;
	}
	return true;
}

const Hw kEth = hw("eth0", 0x01);
const Hw kWlan = hw("wlan0", 0x02);
const Hw kUsb = hw("enx001dec0a0b03", 0x03);

// name and address of each
std::vector<std::string> told(const std::vector<Hw> &list)
{
	std::vector<std::string> v;
	for (size_t i = 0; i < list.size(); ++i)
	{
		const unsigned char *m = list[i].mac;
		char mac[16];
		snprintf(mac, sizeof(mac), " %02x%02x%02x%02x%02x%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
		v.push_back(list[i].name + mac);
	}
	return v;
}

/* What hardware() is to tell, read another way: the names from the list of
   the kernel, each asked for its flags and its address. The loopback interface
   is on it everywhere, so a list on which nothing answers could not be read. */
std::vector<std::string> hardwareByName()
{
	std::vector<Hw> list;
	std::ifstream dev("/proc/net/dev");
	const int fd = socket(AF_INET, SOCK_DGRAM, 0);
	size_t answered = 0;
	std::string line;
	while (std::getline(dev, line))
	{
		const size_t colon = line.find(':');
		if (colon == std::string::npos) // the two lines above the list
			continue;
		Hw h;
		h.name = line.substr(0, colon);
		h.name.erase(0, h.name.find_first_not_of(' '));
		struct ifreq rq;
		memset(&rq, 0, sizeof(rq));
		h.name.copy(rq.ifr_name, IFNAMSIZ - 1);
		if (ioctl(fd, SIOCGIFFLAGS, &rq) != 0)
			continue;
		++answered;
		if (rq.ifr_flags & IFF_LOOPBACK)
			continue;
		if (ioctl(fd, SIOCGIFHWADDR, &rq) != 0 || rq.ifr_hwaddr.sa_family != ARPHRD_ETHER)
			continue;
		memcpy(h.mac, rq.ifr_hwaddr.sa_data, sizeof(h.mac));
		if (usableHw(h.mac))
			list.push_back(h);
	}
	if (fd >= 0)
		close(fd);
	REQUIRE(answered > 0);
	std::vector<std::string> v = told(list);
	std::sort(v.begin(), v.end());
	return v;
}

} // namespace

TEST_CASE("the uuid of a box comes from the hardware address of eth0", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(&kEth, &kWlan), kRnd));
	REQUIRE(uuidForm(s.uuid));
	REQUIRE(s.uuid.substr(24) == "001dec0a0b01");
	REQUIRE(s.hw.size() == 2);
	REQUIRE(s.boot == 0);

	// Whatever the order the system names them in.
	State t;
	REQUIRE(identify(t, hws(&kWlan, &kEth), kRnd));
	REQUIRE(t.uuid == s.uuid);
	REQUIRE(t.hw == s.hw);

	// Also beside an interface whose name sorts before it.
	State u;
	REQUIRE(identify(u, hws(&kUsb, &kEth), kRnd));
	REQUIRE(u.uuid == s.uuid);
	REQUIRE(u.hw.size() == 2);
	REQUIRE(u.hw[0] == "001dec0a0b01");

	// Another box, another uuid, the same up to the address.
	State o;
	const Hw other = hw("eth0", 0x09);
	REQUIRE(identify(o, hws(&other), kRnd));
	REQUIRE(o.uuid.substr(24) == "001dec0a0b09");
	REQUIRE(o.uuid.substr(0, 24) == s.uuid.substr(0, 24));
}

TEST_CASE("a box without eth0 takes the first interface by name", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(&kWlan, &kUsb), kRnd));
	REQUIRE(s.uuid.substr(24) == "001dec0a0b03");
	State t;
	REQUIRE(identify(t, hws(&kUsb, &kWlan), kRnd));
	REQUIRE(t.uuid == s.uuid);
}

TEST_CASE("the uuid stays while one of the addresses it stands for is at the box", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(&kEth, &kWlan), kRnd));
	const State first = s;

	REQUIRE_FALSE(identify(s, hws(&kEth, &kWlan), kRnd));
	REQUIRE_FALSE(identify(s, hws(&kEth), kRnd));
	REQUIRE_FALSE(identify(s, hws(&kWlan), kRnd));
	// No interface at all at the moment.
	REQUIRE_FALSE(identify(s, hws(), kRnd));
	REQUIRE_FALSE(identify(s, hws(&kWlan, &kEth), kRnd));
	REQUIRE(s.uuid == first.uuid);
	REQUIRE(s.hw == first.hw);
}

TEST_CASE("an address that comes to a known box is kept with its uuid", "[driver][satipnet]")
{
	// First run with the wireless interface only.
	State s;
	REQUIRE(identify(s, hws(&kWlan), kRnd));
	const std::string uuid = s.uuid;
	REQUIRE(uuid.substr(24) == "001dec0a0b02");
	REQUIRE(s.hw.size() == 1);

	// Then both: the state changes, the uuid does not.
	REQUIRE(identify(s, hws(&kEth, &kWlan), kRnd));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.hw.size() == 2);

	// Then the wired one only.
	REQUIRE_FALSE(identify(s, hws(&kEth), kRnd));
	REQUIRE(s.uuid == uuid);
}

TEST_CASE("no more than sixteen addresses are kept with a uuid", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(&kEth), kRnd));
	const std::string uuid = s.uuid;
	std::vector<Hw> many(1, kEth);
	for (unsigned char i = 0; i < 40; ++i)
		many.push_back(hw(std::string("usb") + (char) ('A' + i), (unsigned char) (0x10 + i)));
	REQUIRE(identify(s, many, kRnd));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.hw.size() == kMaxStateHw);
	REQUIRE_FALSE(identify(s, many, kRnd));

	// A first run with more than sixteen keeps the one the uuid comes from.
	State t;
	REQUIRE(identify(t, many, kRnd));
	REQUIRE(t.hw.size() == kMaxStateHw);
	REQUIRE_FALSE(identify(t, hws(&kEth), kRnd));
	REQUIRE(t.uuid.substr(24) == "001dec0a0b01");
}

TEST_CASE("a state that stands for other hardware gives way to a new uuid", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(&kEth, &kWlan), kRnd));
	s.boot = 41;
	const std::string before = s.uuid;

	const Hw other = hw("eth0", 0x09);
	REQUIRE(identify(s, hws(&other), kRnd));
	REQUIRE(s.uuid != before);
	REQUIRE(s.uuid.substr(24) == "001dec0a0b09");
	REQUIRE(s.hw.size() == 1);
	REQUIRE(s.hw[0] == "001dec0a0b09");
	// The count goes on.
	REQUIRE(s.boot == 41);
}

TEST_CASE("a box without a hardware address gets a uuid of its own that stays", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(), kRnd));
	REQUIRE(uuidForm(s.uuid));
	REQUIRE(s.hw.empty());
	// Made from the sixteen bytes, marked as a random uuid.
	REQUIRE(s.uuid == "00112233-4455-4677-8899-aabbccddeeff");

	const std::string uuid = s.uuid;
	const unsigned char other[16] = { 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9 };
	REQUIRE_FALSE(identify(s, hws(), other));
	REQUIRE_FALSE(identify(s, hws(&kEth, &kWlan), other));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.hw.empty());

	State t;
	REQUIRE(identify(t, hws(), other));
	REQUIRE(uuidForm(t.uuid));
	REQUIRE(t.uuid != uuid);
}

TEST_CASE("a uuid that has not the form of one is replaced", "[driver][satipnet]")
{
	State s;
	s.uuid = "not-a-uuid";
	s.hw.push_back("001dec0a0b01");
	REQUIRE(identify(s, hws(&kEth), kRnd));
	REQUIRE(uuidForm(s.uuid));
	REQUIRE(s.uuid.substr(24) == "001dec0a0b01");
}

TEST_CASE("the state is read back as it was written", "[driver][satipnet]")
{
	State s;
	REQUIRE(identify(s, hws(&kEth, &kWlan), kRnd));
	s.boot = 41;
	const std::string file = writeState(s);
	REQUIRE(file == "uuid=" + s.uuid + "\nhw=001dec0a0b01,001dec0a0b02\nboot=41\n");

	State back;
	REQUIRE(readState(file, back));
	REQUIRE(back.uuid == s.uuid);
	REQUIRE(back.hw == s.hw);
	REQUIRE(back.boot == 41);

	// A uuid made from random bytes has no addresses.
	State r;
	REQUIRE(identify(r, hws(), kRnd));
	r.boot = 2147483647;
	State rback;
	REQUIRE(readState(writeState(r), rback));
	REQUIRE(rback.uuid == r.uuid);
	REQUIRE(rback.hw.empty());
	REQUIRE(rback.boot == 2147483647);

	// Lines in another order, a line of a later version, no line end at the end.
	REQUIRE(readState("boot=7\nlater=x\nuuid=" + s.uuid + "\nhw=001dec0a0b01", back));
	REQUIRE(back.boot == 7);
	REQUIRE(back.hw.size() == 1);
}

TEST_CASE("text that is no state is refused and leaves nothing behind", "[driver][satipnet]")
{
	const std::string uuid = "00112233-4455-4677-8899-aabbccddeeff";
	State s;
	s.uuid = "x";
	s.hw.push_back("y");
	s.boot = 5;
	REQUIRE_FALSE(readState("", s));
	REQUIRE(s.uuid.empty());
	REQUIRE(s.hw.empty());
	REQUIRE(s.boot == 0);

	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\nboot=abc\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\nboot=12x\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\nboot=-1\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\nboot=\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\nboot=2147483648\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\nboot=99999999999999999999\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=\n", s));
	REQUIRE_FALSE(readState("hw=\nboot=1\n", s));
	REQUIRE_FALSE(readState("uuid=00112233-4455-4677-8899-AABBCCDDEEFF\nhw=\nboot=1\n", s));
	REQUIRE_FALSE(readState("uuid=00112233445546778899aabbccddeeff\nhw=\nboot=1\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "x\nhw=\nboot=1\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=001dec0a0b0\nboot=1\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=001DEC0A0B01\nboot=1\n", s));
	REQUIRE_FALSE(readState("uuid=" + uuid + "\nhw=001dec0a0b01,\nboot=1\n", s));
	REQUIRE(s.uuid.empty());
	REQUIRE(s.boot == 0);

	// More addresses than a state keeps.
	std::string many = "uuid=" + uuid + "\nhw=";
	for (int i = 0; i < 17; ++i)
		many += std::string(i ? "," : "") + "001dec0a0b01";
	REQUIRE_FALSE(readState(many + "\nboot=1\n", s));

	REQUIRE(readState("uuid=" + uuid + "\nhw=\nboot=0\n", s));
	REQUIRE(s.boot == 0);
}

TEST_CASE("the count of the announcements goes up and starts again at one", "[driver][satipnet]")
{
	REQUIRE(nextBootId(0) == 1);
	REQUIRE(nextBootId(1) == 2);
	REQUIRE(nextBootId(41) == 42);
	REQUIRE(nextBootId(2147483646) == 2147483647);
	REQUIRE(nextBootId(2147483647) == 1);
	REQUIRE(nextBootId(4294967295u) == 1);
}

TEST_CASE("an interface that comes is joined and its address is new", "[driver][satipnet]")
{
	const Iface eth = iface("eth0", 2, "192.168.1.10");
	const Iface wlan = iface("wlan0", 3, "192.168.2.10");
	IfaceChange c;
	ifaceDiff(ifaces(&eth), ifaces(&eth, &wlan), c);
	REQUIRE(c.join == std::vector<unsigned>(1, 3));
	REQUIRE(c.leave.empty());
	REQUIRE(c.fresh.size() == 1);
	REQUIRE(c.fresh[0].name == "wlan0");
	REQUIRE(text(c.fresh[0].addr) == "192.168.2.10");

	// From nothing: every interface once, every address.
	const Iface second = iface("eth0", 2, "10.0.0.10", "255.0.0.0");
	ifaceDiff(ifaces(), ifaces(&eth, &second, &wlan), c);
	REQUIRE(c.join.size() == 2);
	REQUIRE(c.join[0] == 2);
	REQUIRE(c.join[1] == 3);
	REQUIRE(c.leave.empty());
	REQUIRE(c.fresh.size() == 3);

	// Nothing changed: nothing named, and what the last call named is gone.
	ifaceDiff(ifaces(&eth, &wlan), ifaces(&wlan, &eth), c);
	REQUIRE(c.join.empty());
	REQUIRE(c.leave.empty());
	REQUIRE(c.fresh.empty());
}

TEST_CASE("an interface that goes is left", "[driver][satipnet]")
{
	const Iface eth = iface("eth0", 2, "192.168.1.10");
	const Iface second = iface("eth0", 2, "10.0.0.10", "255.0.0.0");
	const Iface wlan = iface("wlan0", 3, "192.168.2.10");
	IfaceChange c;
	ifaceDiff(ifaces(&eth, &second, &wlan), ifaces(&wlan), c);
	REQUIRE(c.leave == std::vector<unsigned>(1, 2));
	REQUIRE(c.join.empty());
	REQUIRE(c.fresh.empty());

	// One of two addresses goes: the interface stays.
	ifaceDiff(ifaces(&eth, &second, &wlan), ifaces(&eth, &wlan), c);
	REQUIRE(c.leave.empty());
	REQUIRE(c.join.empty());
	REQUIRE(c.fresh.empty());
}

TEST_CASE("a new address on a known interface is new without a join", "[driver][satipnet]")
{
	const Iface eth = iface("eth0", 2, "192.168.1.10");
	const Iface moved = iface("eth0", 2, "192.168.1.77");
	const Iface second = iface("eth0", 2, "10.0.0.10", "255.0.0.0");
	const Iface wlan = iface("wlan0", 3, "192.168.2.10");
	IfaceChange c;

	// Another address in place of the old one.
	ifaceDiff(ifaces(&eth, &wlan), ifaces(&moved, &wlan), c);
	REQUIRE(c.join.empty());
	REQUIRE(c.leave.empty());
	REQUIRE(c.fresh.size() == 1);
	REQUIRE(text(c.fresh[0].addr) == "192.168.1.77");
	REQUIRE(c.fresh[0].index == 2);

	// A second address beside the first.
	ifaceDiff(ifaces(&eth, &wlan), ifaces(&eth, &second, &wlan), c);
	REQUIRE(c.join.empty());
	REQUIRE(c.leave.empty());
	REQUIRE(c.fresh.size() == 1);
	REQUIRE(text(c.fresh[0].addr) == "10.0.0.10");

	// The same address on another interface is new there.
	const Iface elsewhere = iface("wlan0", 3, "192.168.1.10");
	ifaceDiff(ifaces(&eth), ifaces(&elsewhere), c);
	REQUIRE(c.join == std::vector<unsigned>(1, 3));
	REQUIRE(c.leave == std::vector<unsigned>(1, 2));
	REQUIRE(c.fresh.size() == 1);
	REQUIRE(c.fresh[0].index == 3);
}

TEST_CASE("a searcher is answered with the address of its own network", "[driver][satipnet]")
{
	const Iface first = iface("eth0", 2, "192.168.1.10");
	const Iface second = iface("eth0", 2, "10.0.0.10", "255.0.0.0");
	const Iface wlan = iface("wlan0", 3, "192.168.2.10");
	const std::vector<Iface> list = ifaces(&first, &second, &wlan);
	struct in_addr out;

	REQUIRE(addressFor(list, 2, addr("192.168.1.50"), out));
	REQUIRE(text(out) == "192.168.1.10");
	REQUIRE(addressFor(list, 2, addr("10.20.30.40"), out));
	REQUIRE(text(out) == "10.0.0.10");
	// From neither network: the first of the interface.
	REQUIRE(addressFor(list, 2, addr("172.16.0.1"), out));
	REQUIRE(text(out) == "192.168.1.10");
	// The interface counts, not the network alone.
	REQUIRE(addressFor(list, 3, addr("192.168.1.50"), out));
	REQUIRE(text(out) == "192.168.2.10");

	REQUIRE_FALSE(addressFor(list, 4, addr("192.168.1.50"), out));
	REQUIRE_FALSE(addressFor(ifaces(), 2, addr("192.168.1.50"), out));
}

TEST_CASE("a box is not known by an address of zeros or one that names a group", "[driver][satipnet]")
{
	const unsigned char plain[6] = { 0x00, 0x1d, 0xec, 0x0a, 0x0b, 0x01 };
	const unsigned char local[6] = { 0x02, 0x42, 0xac, 0x11, 0x00, 0x02 };
	const unsigned char zeros[6] = { 0, 0, 0, 0, 0, 0 };
	const unsigned char group[6] = { 0x01, 0x00, 0x5e, 0x7f, 0xff, 0xfa };
	const unsigned char all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	const unsigned char nearly[6] = { 0, 0, 0, 0, 0, 0x02 };
	REQUIRE(usableHw(plain));
	REQUIRE(usableHw(local));
	REQUIRE(usableHw(nearly));
	REQUIRE_FALSE(usableHw(zeros));
	REQUIRE_FALSE(usableHw(group));
	REQUIRE_FALSE(usableHw(all));
}

TEST_CASE("the interfaces of this machine are read without the ones no box is known by", "[driver][satipnet]")
{
	// Interfaces may come and go between the two readings.
	std::vector<std::string> list, want;
	for (int round = 0; round < 100 && (round == 0 || list != want); ++round)
	{
		std::vector<Hw> all(1, kEth);
		hardware(all);
		list = told(all);
		want = hardwareByName();
	}
	if (want.empty())
		WARN("no interface besides loopback here: only that none is named is compared");
	REQUIRE(list == want);
}

TEST_CASE("the loopback interface stands in for the network on request only", "[driver][satipnet]")
{
	std::vector<Iface> only(1, iface("stale", 99, "192.168.9.9")), without = only;
	lanIfaces(only, true);
	lanIfaces(without, false);

	// Of the loopback interface the one address every box has, whatever others it carries.
	REQUIRE(only.size() == 1);
	REQUIRE(only[0].name != "stale");
	REQUIRE(only[0].index > 0);
	REQUIRE(text(only[0].addr) == "127.0.0.1");
	REQUIRE(text(only[0].mask) == "255.0.0.0");
	for (size_t i = 0; i < without.size(); ++i)
	{
		REQUIRE(without[i].name != "stale");
		REQUIRE(without[i].index > 0);
		REQUIRE(lanPeer(without[i].addr));
		REQUIRE((ntohl(without[i].addr.s_addr) >> 24) != 127);
	}
}

TEST_CASE("the interface a local address belongs to is named, none for an address no interface has",
	  "[driver][satipnet]")
{
	const Iface first = iface("eth0", 2, "192.168.1.10");
	const Iface second = iface("eth0", 2, "10.0.0.10", "255.0.0.0");
	const Iface wlan = iface("wlan0", 3, "192.168.2.10");
	const std::vector<Iface> list = ifaces(&first, &second, &wlan);

	REQUIRE(ifaceOf(list, addr("192.168.1.10")) == "eth0");
	// The second address of an interface names it as the first does.
	REQUIRE(ifaceOf(list, addr("10.0.0.10")) == "eth0");
	REQUIRE(ifaceOf(list, addr("192.168.2.10")) == "wlan0");
	// The address counts, not the network it is in.
	REQUIRE(ifaceOf(list, addr("192.168.1.11")).empty());
	REQUIRE(ifaceOf(list, addr("127.0.0.1")).empty());
	REQUIRE(ifaceOf(ifaces(), addr("192.168.1.10")).empty());
}

TEST_CASE("a peer without a neighbour entry of an Ethernet address has no hardware address", "[driver][satipnet]")
{
	struct sockaddr_in peer;
	memset(&peer, 0, sizeof(peer));
	peer.sin_family = AF_INET;
	peer.sin_addr = addr("127.0.0.1");
	const unsigned char before[6] = { 1, 2, 3, 4, 5, 6 };
	unsigned char mac[6];
	memcpy(mac, before, 6);

	// The loopback interface has no such addresses.
	REQUIRE_FALSE(neighbourHw(peer, "lo", mac));
	// An interface the machine does not have, none at all, a name longer than an interface has.
	REQUIRE_FALSE(neighbourHw(peer, "nosuchif0", mac));
	REQUIRE_FALSE(neighbourHw(peer, "", mac));
	REQUIRE_FALSE(neighbourHw(peer, "lo0123456789abcd", mac));
	REQUIRE_FALSE(neighbourHw(peer, std::string(300, 'x'), mac));
	REQUIRE(memcmp(mac, before, 6) == 0);
}
