/*
 * test_satipssdp.cpp - the SSDP messages of a SAT>IP server and when they are due
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, SSDP messages, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases compare the messages with the form the SAT>IP specification
 * gives them, read searches the way clients write them and datagrams that
 * are none, and follow the rounds of an announcement through time.
 */

#include "support/catch.hpp"

#include <driver/satip/satipssdp.h>

#include <string>
#include <vector>

using namespace satip;

namespace
{

const char kUuid[] = "50c958a8-e839-4b96-b7ae-8f9d989e136c";
const char kLocation[] = "http://192.168.178.21:554/desc.xml";

Identity identity()
{
	Identity id;
	id.uuid = kUuid;
	id.boot_id = 2318;
	id.config_id = 7;
	id.server = "Linux/1.0 UPnP/1.1 Neutrino/1.0";
	return id;
}

bool read(const std::string &datagram, SsdpIn &in)
{
	return readSsdp(datagram.data(), datagram.size(), in);
}

std::vector<int> answers(const std::string &st)
{
	std::vector<int> which(1, 99);
	answersFor(identity(), st, which);
	return which;
}

std::vector<int> list(int a = -1, int b = -1, int c = -1)
{
	std::vector<int> v;
	if (a >= 0) v.push_back(a);
	if (b >= 0) v.push_back(b);
	if (c >= 0) v.push_back(c);
	return v;
}

/* The alive round that is due, as one that goes out. */
bool alive(Announcer &a, int64_t now_ms, unsigned next_s)
{
	if (a.due(now_ms, next_s) != Announcer::AliveRound)
		return false;
	a.wentOut();
	return true;
}

} // namespace

TEST_CASE("the three alive messages of a round name the device as the specification does", "[driver][satipssdp]")
{
	REQUIRE(notify(identity(), SsdpRoot, true, kLocation) ==
		"NOTIFY * HTTP/1.1\r\n"
		"HOST: 239.255.255.250:1900\r\n"
		"CACHE-CONTROL: max-age=1800\r\n"
		"LOCATION: http://192.168.178.21:554/desc.xml\r\n"
		"NT: upnp:rootdevice\r\n"
		"NTS: ssdp:alive\r\n"
		"SERVER: Linux/1.0 UPnP/1.1 Neutrino/1.0\r\n"
		"USN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c::upnp:rootdevice\r\n"
		"BOOTID.UPNP.ORG: 2318\r\n"
		"CONFIGID.UPNP.ORG: 7\r\n"
		"\r\n");
	REQUIRE(notify(identity(), SsdpUuid, true, kLocation) ==
		"NOTIFY * HTTP/1.1\r\n"
		"HOST: 239.255.255.250:1900\r\n"
		"CACHE-CONTROL: max-age=1800\r\n"
		"LOCATION: http://192.168.178.21:554/desc.xml\r\n"
		"NT: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c\r\n"
		"NTS: ssdp:alive\r\n"
		"SERVER: Linux/1.0 UPnP/1.1 Neutrino/1.0\r\n"
		"USN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c\r\n"
		"BOOTID.UPNP.ORG: 2318\r\n"
		"CONFIGID.UPNP.ORG: 7\r\n"
		"\r\n");
	REQUIRE(notify(identity(), SsdpType, true, kLocation) ==
		"NOTIFY * HTTP/1.1\r\n"
		"HOST: 239.255.255.250:1900\r\n"
		"CACHE-CONTROL: max-age=1800\r\n"
		"LOCATION: http://192.168.178.21:554/desc.xml\r\n"
		"NT: urn:ses-com:device:SatIPServer:1\r\n"
		"NTS: ssdp:alive\r\n"
		"SERVER: Linux/1.0 UPnP/1.1 Neutrino/1.0\r\n"
		"USN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c::urn:ses-com:device:SatIPServer:1\r\n"
		"BOOTID.UPNP.ORG: 2318\r\n"
		"CONFIGID.UPNP.ORG: 7\r\n"
		"\r\n");
}

TEST_CASE("a byebye names the device and the announcement it ends, nothing else", "[driver][satipssdp]")
{
	REQUIRE(notify(identity(), SsdpRoot, false, kLocation) ==
		"NOTIFY * HTTP/1.1\r\n"
		"HOST: 239.255.255.250:1900\r\n"
		"NT: upnp:rootdevice\r\n"
		"NTS: ssdp:byebye\r\n"
		"USN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c::upnp:rootdevice\r\n"
		"BOOTID.UPNP.ORG: 2318\r\n"
		"CONFIGID.UPNP.ORG: 7\r\n"
		"\r\n");
	REQUIRE(notify(identity(), SsdpType, false, "") ==
		"NOTIFY * HTTP/1.1\r\n"
		"HOST: 239.255.255.250:1900\r\n"
		"NT: urn:ses-com:device:SatIPServer:1\r\n"
		"NTS: ssdp:byebye\r\n"
		"USN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c::urn:ses-com:device:SatIPServer:1\r\n"
		"BOOTID.UPNP.ORG: 2318\r\n"
		"CONFIGID.UPNP.ORG: 7\r\n"
		"\r\n");
}

TEST_CASE("the answer to a search names what was looked for and the device", "[driver][satipssdp]")
{
	REQUIRE(searchAnswer(identity(), SsdpType, kLocation, "Sat, 19 Dec 2026 20:00:00 GMT") ==
		"HTTP/1.1 200 OK\r\n"
		"CACHE-CONTROL: max-age=1800\r\n"
		"DATE: Sat, 19 Dec 2026 20:00:00 GMT\r\n"
		"EXT:\r\n"
		"LOCATION: http://192.168.178.21:554/desc.xml\r\n"
		"SERVER: Linux/1.0 UPnP/1.1 Neutrino/1.0\r\n"
		"ST: urn:ses-com:device:SatIPServer:1\r\n"
		"USN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c::urn:ses-com:device:SatIPServer:1\r\n"
		"BOOTID.UPNP.ORG: 2318\r\n"
		"CONFIGID.UPNP.ORG: 7\r\n"
		"\r\n");

	const std::string root = searchAnswer(identity(), SsdpRoot, kLocation, "x");
	REQUIRE(root.find("\r\nST: upnp:rootdevice\r\n") != std::string::npos);
	REQUIRE(root.find("\r\nUSN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c::upnp:rootdevice\r\n") != std::string::npos);
	const std::string uuid = searchAnswer(identity(), SsdpUuid, kLocation, "x");
	REQUIRE(uuid.find("\r\nST: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c\r\n") != std::string::npos);
	REQUIRE(uuid.find("\r\nUSN: uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c\r\n") != std::string::npos);
}

TEST_CASE("a search gets the answers its target names", "[driver][satipssdp]")
{
	REQUIRE(answers("urn:ses-com:device:SatIPServer:1") == list(SsdpType));
	REQUIRE(answers("upnp:rootdevice") == list(SsdpRoot));
	REQUIRE(answers(std::string("uuid:") + kUuid) == list(SsdpUuid));
	REQUIRE(answers("ssdp:all") == list(SsdpRoot, SsdpUuid, SsdpType));

	REQUIRE(answers("uuid:5a0c857b-add1-42d0-8673-b5ca60df4a63").empty());
	REQUIRE(answers("urn:schemas-upnp-org:device:MediaServer:1").empty());
	REQUIRE(answers("urn:ses-com:device:SatIPServer:2").empty());
	REQUIRE(answers(kUuid).empty());
	REQUIRE(answers("").empty());
}

TEST_CASE("a search is read whatever the case, the order and the spacing of its headers", "[driver][satipssdp]")
{
	SsdpIn in;
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\n"
		     "HOST: 239.255.255.250:1900\r\n"
		     "MAN: \"ssdp:discover\"\r\n"
		     "MX: 2\r\n"
		     "ST: urn:ses-com:device:SatIPServer:1\r\n"
		     "USER-AGENT: Linux/1.0 UPnP/1.1 IDL4K/1.0\r\n"
		     "\r\n", in));
	REQUIRE(in.kind == SsdpSearch);
	REQUIRE(in.discover);
	REQUIRE(in.st == "urn:ses-com:device:SatIPServer:1");

	// No MX, as a search sent to one address has none.
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\n"
		     "st:ssdp:all\r\n"
		     "Host:192.168.178.21:1900\r\n"
		     "DEVICEID.SES.COM: 1\r\n"
		     "Man:   \"ssdp:discover\"  \r\n"
		     "\r\n", in));
	REQUIRE(in.kind == SsdpSearch);
	REQUIRE(in.discover);
	REQUIRE(in.st == "ssdp:all");

	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nsT: \t upnp:rootdevice \t\r\nmAN: \"ssdp:discover\"\r\n\r\n", in));
	REQUIRE(in.st == "upnp:rootdevice");
	REQUIRE(in.discover);
}

TEST_CASE("a search without the mark of a discovery is read as one not to answer", "[driver][satipssdp]")
{
	SsdpIn in;
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nST: ssdp:all\r\n\r\n", in));
	REQUIRE(in.kind == SsdpSearch);
	REQUIRE_FALSE(in.discover);

	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:other\"\r\nST: ssdp:all\r\n\r\n", in));
	REQUIRE_FALSE(in.discover);
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nMAN: ssdp:discover\r\nST: ssdp:all\r\n\r\n", in));
	REQUIRE_FALSE(in.discover);

	// A header that only ends like MAN is not it.
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nX-MAN: \"ssdp:discover\"\r\nST: ssdp:all\r\n\r\n", in));
	REQUIRE_FALSE(in.discover);

	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\n\r\n", in));
	REQUIRE(in.discover);
	REQUIRE(in.st.empty());
}

TEST_CASE("a search that says a thing twice or holds a line that is no header is refused", "[driver][satipssdp]")
{
	SsdpIn in;
	// Which of two targets or marks counts is not for the server to pick.
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nST: upnp:rootdevice\r\n\r\n",
			   in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nst: ssdp:all\r\nMAN: \"ssdp:discover\"\r\nSt: ssdp:all\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:other\"\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\n\r\n",
			   in));
	// Other headers may come twice.
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nX: 1\r\nMAN: \"ssdp:discover\"\r\nX: 2\r\nST: ssdp:all\r\n\r\n", in));
	REQUIRE(in.discover);
	REQUIRE(in.st == "ssdp:all");

	// A line without a name and a colon.
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nno header\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\n: ssdp:all\r\nST: ssdp:all\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST : ssdp:all\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\n ST: ssdp:all\r\n\r\n", in));
	// A name is one word of the characters a name is made of.
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX Bad: v\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX\tBad: v\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX(1): v\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX\xc3\xa4: v\r\n\r\n", in));
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX-a_1.b~!: v\r\n\r\n", in));
	REQUIRE(in.discover);

	// Bytes of no text, and a line end that is none.
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: a\x01" "b\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: a\x7f" "b\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: a\rb\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: a\nb\r\n\r\n", in));
	// A tab and bytes above ASCII are text.
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: a\tb \xc3\xa4\r\n\r\n", in));
	REQUIRE(in.discover);
}

TEST_CASE("the messages of other devices are told from a search", "[driver][satipssdp]")
{
	SsdpIn in;
	REQUIRE(read(notify(identity(), SsdpRoot, true, kLocation), in));
	REQUIRE(in.kind == SsdpNotify);
	REQUIRE_FALSE(in.discover);
	REQUIRE(read(notify(identity(), SsdpRoot, false, ""), in));
	REQUIRE(in.kind == SsdpNotify);

	REQUIRE(read(searchAnswer(identity(), SsdpType, kLocation, "x"), in));
	REQUIRE(in.kind == SsdpOther);
	REQUIRE_FALSE(in.discover);
	REQUIRE(in.st.empty());
}

TEST_CASE("a datagram that is no message is refused", "[driver][satipssdp]")
{
	SsdpIn in;
	REQUIRE_FALSE(read("", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nST: ssdp:all\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\nMAN: \"ssdp:discover\"\nST: ssdp:all\n\n", in));
	REQUIRE_FALSE(read("GET /desc.xml HTTP/1.1\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH / HTTP/1.1\r\n\r\n", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.0\r\nMAN: \"ssdp:discover\"\r\n\r\n", in));
	REQUIRE_FALSE(read(" M-SEARCH * HTTP/1.1\r\n\r\n", in));
	REQUIRE_FALSE(read("\r\n\r\n", in));

	// A byte that is none of a text.
	const std::string with_nul("M-SEARCH * HTTP/1.1\r\nST: ssdp:all\r\nX: a\0b\r\n\r\n", 45);
	REQUIRE(with_nul.compare(41, 4, "\r\n\r\n") == 0);
	REQUIRE_FALSE(read(with_nul, in));

	// As long as a datagram may be, and without the end of its headers.
	std::string endless = "M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: ";
	endless.resize(kMaxSsdp, 'x');
	REQUIRE_FALSE(read(endless, in));

	// As long as a datagram may be, and one byte longer, whatever it begins with.
	std::string fits = "M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\nX: ";
	fits.resize(kMaxSsdp - 4, 'x');
	std::string longer = fits + "x\r\n\r\n";
	fits += "\r\n\r\n";
	REQUIRE(fits.size() == kMaxSsdp);
	REQUIRE(read(fits, in));
	REQUIRE(in.discover);
	REQUIRE_FALSE(read(longer, in));

	// What follows the end of the headers is not read; it is text all the same.
	REQUIRE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\n\r\nno header", in));
	REQUIRE(in.discover);
	REQUIRE(in.st == "ssdp:all");
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\n\r\nno\x01text", in));
	REQUIRE_FALSE(read("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\nST: ssdp:all\r\n\r\nno\nline", in));

	REQUIRE_FALSE(readSsdp(NULL, 0, in));
}

TEST_CASE("an announcement starts with two rounds a second apart and goes on in the caller's pauses",
	  "[driver][satipssdp]")
{
	Announcer a;
	REQUIRE(a.due(5000, 600) == Announcer::Nothing);

	a.set(true, 5000);
	REQUIRE(alive(a, 5000, 600));
	// Named once.
	REQUIRE(a.due(5000, 600) == Announcer::Nothing);
	REQUIRE(a.due(5999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 6000, 600));
	REQUIRE(a.due(6000, 600) == Announcer::Nothing);

	// The pause named with the second round holds for the third.
	REQUIRE(a.due(6000 + 599999, 450) == Announcer::Nothing);
	REQUIRE(alive(a, 6000 + 600000, 450));
	REQUIRE(a.due(606000 + 449999, 900) == Announcer::Nothing);
	REQUIRE(alive(a, 606000 + 450000, 900));
	REQUIRE(a.due(1056000 + 899999, 450) == Announcer::Nothing);
	REQUIRE(alive(a, 1056000 + 900000, 450));
}

TEST_CASE("a round that is named late does not bring the next one closer", "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 1000);
	REQUIRE(alive(a, 1400, 600));
	REQUIRE(a.due(2000, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 2400, 600));
}

TEST_CASE("switching the announcement off makes one byebye round due", "[driver][satipssdp]")
{
	Announcer a;
	// Off without having been on: nothing.
	a.set(false, 100);
	REQUIRE(a.due(100, 600) == Announcer::Nothing);

	a.set(true, 1000);
	REQUIRE(alive(a, 1000, 600));
	// On while on changes nothing.
	a.set(true, 1500);
	REQUIRE(a.due(1500, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 2000, 600));

	a.set(false, 3000);
	REQUIRE(a.due(3000, 600) == Announcer::ByebyeRound);
	REQUIRE(a.due(3000, 600) == Announcer::Nothing);
	REQUIRE(a.due(3000 + 900000, 600) == Announcer::Nothing);
	a.set(false, 3000 + 900000);
	REQUIRE(a.due(3000 + 900000, 600) == Announcer::Nothing);
}

TEST_CASE("off and on again at once ends the one announcement before the next begins", "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 1000);
	REQUIRE(alive(a, 1000, 600));
	REQUIRE(alive(a, 2000, 600));

	a.set(false, 5000);
	a.set(true, 5000);
	REQUIRE(a.due(5000, 600) == Announcer::ByebyeRound);
	REQUIRE(alive(a, 5000, 600));
	REQUIRE(a.due(5000, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 6000, 600));
	REQUIRE(a.due(6000 + 599999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 6000 + 600000, 600));
}

TEST_CASE("a changed description ends the announcement and begins a new one", "[driver][satipssdp]")
{
	Announcer a;
	// Nothing while off.
	a.renew(500);
	REQUIRE(a.due(500, 600) == Announcer::Nothing);

	a.set(true, 1000);
	REQUIRE(alive(a, 1000, 600));
	REQUIRE(alive(a, 2000, 600));

	a.renew(50000);
	REQUIRE(a.due(50000, 600) == Announcer::ByebyeRound);
	REQUIRE(alive(a, 50000, 600));
	REQUIRE(a.due(50000, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 51000, 600));
	REQUIRE(a.due(51000 + 599999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 51000 + 600000, 600));

	a.set(false, 700000);
	REQUIRE(a.due(700000, 600) == Announcer::ByebyeRound);
	a.renew(700001);
	REQUIRE(a.due(700001, 600) == Announcer::Nothing);
}

TEST_CASE("an address that comes later gets the two rounds of a start", "[driver][satipssdp]")
{
	Announcer a;
	// Nothing while off.
	a.ifaceAdded(500);
	REQUIRE(a.due(500, 600) == Announcer::Nothing);

	a.set(true, 1000);
	REQUIRE(alive(a, 1000, 600));
	REQUIRE(alive(a, 2000, 600));

	a.ifaceAdded(100000);
	REQUIRE(alive(a, 100000, 600));
	REQUIRE(a.due(100000, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 101000, 600));
	REQUIRE(a.due(101000 + 599999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 101000 + 600000, 600));
}

TEST_CASE("a search is answered once the announcement has had a round", "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 1000);
	REQUIRE_FALSE(a.mayAnswer(1000, 1));
	REQUIRE(alive(a, 1000, 600));
	REQUIRE(a.mayAnswer(1000, 1));

	// An address that came changes nothing about what the network has heard.
	a.ifaceAdded(1500);
	REQUIRE(a.mayAnswer(1500, 1));
	REQUIRE(alive(a, 1500, 600));

	// The one that follows a changed description has not been heard yet.
	a.renew(5000);
	REQUIRE_FALSE(a.mayAnswer(5000, 1));
	REQUIRE(a.due(5000, 600) == Announcer::ByebyeRound);
	REQUIRE_FALSE(a.mayAnswer(5000, 1));
	REQUIRE(alive(a, 5000, 600));
	REQUIRE(a.mayAnswer(5000, 1));
}

TEST_CASE("an alive round that does not go out leaves the announcement unheard", "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 1000);
	REQUIRE(a.due(1000, 600) == Announcer::AliveRound);
	// Nobody has heard it: a search gets no answer, and there is nothing to take back.
	REQUIRE_FALSE(a.mayAnswer(1000, 1));
	a.set(false, 1500);
	REQUIRE(a.due(1500, 600) == Announcer::Nothing);

	// The second round of a start is the first that goes out.
	a.set(true, 2000);
	REQUIRE(a.due(2000, 600) == Announcer::AliveRound);
	REQUIRE(a.due(3000, 600) == Announcer::AliveRound);
	REQUIRE_FALSE(a.mayAnswer(3000, 1));
	a.wentOut();
	REQUIRE(a.mayAnswer(3000, 1));

	// Heard once, it stays heard through a round that does not go out.
	REQUIRE(a.due(603000, 600) == Announcer::AliveRound);
	REQUIRE(a.mayAnswer(603000, 1));
	a.set(false, 700000);
	REQUIRE(a.due(700000, 600) == Announcer::ByebyeRound);

	// A changed description that is never out is not taken back: one goodbye, for the one before it.
	a.set(true, 800000);
	REQUIRE(alive(a, 800000, 600));
	a.renew(801000);
	REQUIRE(a.due(801000, 600) == Announcer::ByebyeRound);
	REQUIRE(a.due(801000, 600) == Announcer::AliveRound);
	a.set(false, 801500);
	REQUIRE(a.due(801500, 600) == Announcer::Nothing);

	// Nothing has gone out while off.
	a.wentOut();
	a.set(true, 900000);
	REQUIRE_FALSE(a.mayAnswer(900000, 1));
}

TEST_CASE("an announcement nobody has heard yet has its next round a second later", "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 1000);
	// Neither round of the start goes out.
	REQUIRE(a.due(1000, 600) == Announcer::AliveRound);
	REQUIRE(a.due(2000, 600) == Announcer::AliveRound);
	// The pause is not the caller's then: a round a second, until one goes out.
	REQUIRE(a.due(2999, 600) == Announcer::Nothing);
	REQUIRE(a.due(3000, 600) == Announcer::AliveRound);
	REQUIRE_FALSE(a.mayAnswer(3000, 1));
	REQUIRE(a.due(3999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 4000, 600));
	REQUIRE(a.mayAnswer(4000, 1));
	// The round after the first that went out was named a second later as well; then the pauses are the caller's.
	REQUIRE(a.due(4999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 5000, 600));
	REQUIRE(a.due(604999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 605000, 600));

	// A round that does not go out later on changes no pause: the announcement is heard.
	REQUIRE(a.due(1205000, 600) == Announcer::AliveRound);
	REQUIRE(a.due(1206000, 600) == Announcer::Nothing);
	REQUIRE(a.due(1804999, 600) == Announcer::Nothing);
	REQUIRE(alive(a, 1805000, 600));
}

TEST_CASE("an announcement that ends before its first round has nothing to take back", "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 1000);
	a.set(false, 1000);
	REQUIRE(a.due(1000, 600) == Announcer::Nothing);
	REQUIRE(a.due(900000, 600) == Announcer::Nothing);

	// Changed before its first round: it begins as the new one, without a goodbye.
	a.set(true, 2000000);
	a.renew(2000000);
	REQUIRE(alive(a, 2000000, 600));
	REQUIRE(alive(a, 2001000, 600));

	// Changed twice between two rounds: one goodbye for the one that was heard.
	a.renew(2005000);
	REQUIRE(a.due(2005000, 600) == Announcer::ByebyeRound);
	a.renew(2005001);
	REQUIRE(alive(a, 2005001, 600));
	REQUIRE(a.due(2005001, 600) == Announcer::Nothing);

	// Switched off between the goodbye of the old and the first round of the new: nothing more to say.
	a.renew(2010000);
	REQUIRE(a.due(2010000, 600) == Announcer::ByebyeRound);
	a.set(false, 2010001);
	REQUIRE(a.due(2010001, 600) == Announcer::Nothing);
	REQUIRE(a.due(2900000, 600) == Announcer::Nothing);
}

TEST_CASE("the answers to searches are limited to twenty in any second", "[driver][satipssdp]")
{
	Announcer a;
	// None while off.
	REQUIRE_FALSE(a.mayAnswer(1000, 1));

	a.set(true, 1000);
	REQUIRE(alive(a, 1000, 600));
	for (int i = 0; i < 6; ++i)
		REQUIRE(a.mayAnswer(1000 + i, 3));
	REQUIRE(a.mayAnswer(1100, 1));
	REQUIRE(a.mayAnswer(1200, 1));
	REQUIRE_FALSE(a.mayAnswer(1300, 1));
	REQUIRE_FALSE(a.mayAnswer(1999, 3));

	// The three of the first search are a second old, those of the second are not.
	REQUIRE(a.mayAnswer(2000, 3));
	REQUIRE_FALSE(a.mayAnswer(2000, 3));
	REQUIRE_FALSE(a.mayAnswer(2000, 1));
	REQUIRE(a.mayAnswer(2001, 3));

	// A search that asks for more than a second has is never answered.
	REQUIRE_FALSE(a.mayAnswer(900000, kAnswersPerSecond + 1));
	REQUIRE(a.mayAnswer(900000, kAnswersPerSecond));
	REQUIRE_FALSE(a.mayAnswer(900999, 1));
	REQUIRE(a.mayAnswer(901000, 1));

	a.set(false, 902000);
	REQUIRE_FALSE(a.mayAnswer(905000, 1));
}

TEST_CASE("a search whose answers do not all fit gets none, a smaller one after it still does",
	  "[driver][satipssdp]")
{
	Announcer a;
	a.set(true, 0);
	REQUIRE(alive(a, 0, 600));
	for (int i = 0; i < 6; ++i)
		REQUIRE(a.mayAnswer(10, 3));
	// Two are left.
	REQUIRE_FALSE(a.mayAnswer(20, 3));
	REQUIRE(a.mayAnswer(20, 1));
	REQUIRE(a.mayAnswer(20, 1));
	REQUIRE_FALSE(a.mayAnswer(20, 1));
	REQUIRE_FALSE(a.mayAnswer(1009, 1));
	REQUIRE(a.mayAnswer(1010, 3));
}

TEST_CASE("the date of an answer is written the same in every locale", "[driver][satipssdp]")
{
	REQUIRE(httpDate(0) == "Thu, 01 Jan 1970 00:00:00 GMT");
	REQUIRE(httpDate(1797710400) == "Sat, 19 Dec 2026 20:00:00 GMT");
	REQUIRE(httpDate(951782399) == "Mon, 28 Feb 2000 23:59:59 GMT");
	REQUIRE(httpDate(951782400) == "Tue, 29 Feb 2000 00:00:00 GMT");
}

TEST_CASE("a search for SAT>IP servers is one the server of a box answers", "[driver][satipssdp][satipfind]")
{
	const std::string search = searchRequest(2);
	CHECK(search == "M-SEARCH * HTTP/1.1\r\n"
			"HOST: 239.255.255.250:1900\r\n"
			"MAN: \"ssdp:discover\"\r\n"
			"MX: 2\r\n"
			"ST: urn:ses-com:device:SatIPServer:1\r\n"
			"\r\n");
	SsdpIn in;
	REQUIRE(read(search, in));
	CHECK(in.kind == SsdpSearch);
	CHECK(in.discover);
	CHECK(answers(in.st) == list(SsdpType));
}

TEST_CASE("the answer of a SAT>IP server says where its description is", "[driver][satipssdp][satipfind]")
{
	const std::string own = searchAnswer(identity(), SsdpType, kLocation, httpDate(0));
	SsdpAnswer a;
	REQUIRE(readAnswer(own.data(), own.size(), a));
	CHECK(a.location == kLocation);
	CHECK(a.usn == std::string("uuid:") + kUuid + "::urn:ses-com:device:SatIPServer:1");

	const std::string other = "HTTP/1.1 200 OK\r\nst:urn:ses-com:device:SatIPServer:1\r\nLocation:  http://10.0.0.9/d \r\n\r\n";
	REQUIRE(readAnswer(other.data(), other.size(), a));
	CHECK(a.location == "http://10.0.0.9/d");
	CHECK(a.usn == "");
}

TEST_CASE("any other datagram is no answer of a SAT>IP server", "[driver][satipssdp][satipfind]")
{
	const std::string st = "ST: urn:ses-com:device:SatIPServer:1\r\n";
	const std::string at = "LOCATION: http://10.0.0.9/d\r\n";
	std::vector<std::string> bad;
	bad.push_back("");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + at + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\nLOCATION:\r\n" + st + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + at);
	bad.push_back("HTTP/1.1 404 Not Found\r\n" + st + at + "\r\n");
	bad.push_back("HTTP/1.1 2000 OK\r\n" + st + at + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + at + at + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + st + at + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\nST: upnp:rootdevice\r\n" + at + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + "LOCATION: http://10.0.0.9/\x01\r\n\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + at + "no header\r\n\r\n");
	bad.push_back("NOTIFY * HTTP/1.1\r\n" + st + at + "\r\n");
	bad.push_back("HTTP/1.1 200 OK\r\n" + st + at + "X: " + std::string(kMaxSsdp, 'x') + "\r\n\r\n");
	for (size_t i = 0; i < bad.size(); ++i) {
		INFO("datagram " << i);
		SsdpAnswer a;
		CHECK_FALSE(readAnswer(bad[i].data(), bad[i].size(), a));
	}
	SsdpAnswer a;
	CHECK_FALSE(readAnswer(NULL, 10, a));
}
