/*
 * test_satipdesc.cpp - how a SAT>IP server describes itself as a UPnP device
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, device description, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases read the description as a client does, compare the numbers of
 * descriptions that differ in one field, and take the HTTP answers apart.
 */

#include "support/catch.hpp"

#include <driver/satip/satipdesc.h>

#include <stdlib.h>

#include <string>

using namespace satip;

namespace
{

// Whether no character of s is cut short.
bool wholeUtf8(const std::string &s)
{
	for (size_t i = 0; i < s.size(); )
	{
		const unsigned char c = s[i];
		const size_t len = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
		if (len == 0 || i + len > s.size())
			return false;
		for (size_t k = 1; k < len; ++k)
			if (((unsigned char) s[i + k] & 0xc0) != 0x80)
				return false;
		i += len;
	}
	return true;
}

BoxNames names()
{
	BoxNames b;
	b.host = "wohnzimmer";
	b.vendor = "AX";
	b.model = "H7";
	b.version = "2026.12.1";
	b.url = "https://example.org/neutrino";
	return b;
}

const char kUuid[] = "50c958a8-e839-4b96-b7ae-8f9d989e136c";

Device box()
{
	Device d;
	d.friendly_name = "Neutrino wohnzimmer";
	d.model = "AX H7";
	d.version = "2026.12";
	d.url = "https://example.org/neutrino";
	d.serial = "8f9d989e136c";
	d.uuid = "50c958a8-e839-4b96-b7ae-8f9d989e136c";
	d.tuners = 2;
	return d;
}

// The text of the first element of that name.
std::string element(const std::string &xml, const std::string &name)
{
	const std::string open = "<" + name + ">";
	const size_t from = xml.find(open);
	const size_t to = xml.find("</" + name + ">", from);
	if (from == std::string::npos || to == std::string::npos)
		return "?";
	return xml.substr(from + open.size(), to - from - open.size());
}

size_t count(const std::string &text, const std::string &part)
{
	size_t n = 0;
	for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
		++n;
	return n;
}

std::string header(const std::string &answer, const std::string &name)
{
	const size_t at = answer.find("\r\n" + name + ": ");
	if (at == std::string::npos)
		return "";
	const size_t from = at + name.size() + 4;
	return answer.substr(from, answer.find("\r\n", from) - from);
}

std::string body(const std::string &answer)
{
	const size_t at = answer.find("\r\n\r\n");
	return at == std::string::npos ? "?" : answer.substr(at + 4);
}

} // namespace

TEST_CASE("the description names the device, its icons and its tuners", "[driver][satipdesc]")
{
	const std::string xml = description(box(), 4711);

	REQUIRE(xml.compare(0, 21, "<?xml version=\"1.0\"?>") == 0);
	REQUIRE(xml.find("<root xmlns=\"urn:schemas-upnp-org:device-1-0\" configId=\"4711\">") != std::string::npos);
	REQUIRE(element(xml, "major") == "1");
	REQUIRE(element(xml, "minor") == "1");
	REQUIRE(element(xml, "deviceType") == "urn:ses-com:device:SatIPServer:1");
	REQUIRE(element(xml, "friendlyName") == "Neutrino wohnzimmer");
	REQUIRE(element(xml, "manufacturer") == "Tuxbox-Project");
	REQUIRE(element(xml, "manufacturerURL") == "https://example.org/neutrino");
	REQUIRE(element(xml, "modelDescription") == "AX H7");
	REQUIRE(element(xml, "modelName") == "AX H7");
	REQUIRE(element(xml, "modelNumber") == "2026.12");
	REQUIRE(element(xml, "modelURL") == "https://example.org/neutrino");
	REQUIRE(element(xml, "serialNumber") == "8f9d989e136c");
	REQUIRE(element(xml, "UDN") == "uuid:50c958a8-e839-4b96-b7ae-8f9d989e136c");

	// Four icons, each with a path of its own that begins at the root of the description's server.
	REQUIRE(count(xml, "<icon>") == 4);
	for (int i = 0; i < kIcons; ++i)
	{
		REQUIRE(kIconPaths[i][0] == '/');
		REQUIRE(count(xml, std::string("<url>") + kIconPaths[i] + "</url>") == 1);
	}
	REQUIRE(count(xml, "<mimetype>image/png</mimetype>") == 2);
	REQUIRE(count(xml, "<mimetype>image/jpeg</mimetype>") == 2);
	REQUIRE(count(xml, "<width>48</width><height>48</height>") == 2);
	REQUIRE(count(xml, "<width>120</width><height>120</height>") == 2);

	// The tuners come after the icons.
	const std::string cap = "<satip:X_SATIPCAP xmlns:satip=\"urn:ses-com:satip\">DVBS2-2</satip:X_SATIPCAP>";
	const size_t at = xml.find(cap);
	REQUIRE(at != std::string::npos);
	REQUIRE(at > xml.find("</iconList>"));
	REQUIRE(count(xml, "X_SATIPCAP") == 2);

	REQUIRE(xml.find("presentationURL") == std::string::npos);
	REQUIRE(count(xml, "</root>") == 1);
}

TEST_CASE("the description points to the channel list after the capabilities", "[driver][satipdesc]")
{
	REQUIRE(std::string(kChannelListPath) == "/channellist.m3u");
	const std::string m3u = "<satip:X_SATIPM3U xmlns:satip=\"urn:ses-com:satip\">/channellist.m3u</satip:X_SATIPM3U>";
	for (unsigned tuners = 1; tuners <= 4; tuners += 3)
	{
		Device d = box();
		d.tuners = tuners;
		const std::string xml = description(d, 4711);
		// Once, opening and closing tag, with a namespace of its own.
		REQUIRE(count(xml, "X_SATIPM3U") == 2);
		const size_t at = xml.find(m3u);
		REQUIRE(at != std::string::npos);
		REQUIRE(at > xml.find("</satip:X_SATIPCAP>"));
		// It ends the device.
		std::string rest = xml.substr(at + m3u.size());
		rest.erase(0, rest.find_first_not_of(" \r\n\t"));
		REQUIRE(rest.compare(0, 9, "</device>") == 0);
	}
}

TEST_CASE("the description names the number of tuners it is given", "[driver][satipdesc]")
{
	Device d = box();
	d.tuners = 1;
	REQUIRE(description(d, 0).find(">DVBS2-1</satip:X_SATIPCAP>") != std::string::npos);
	REQUIRE(description(d, 0).find("configId=\"0\"") != std::string::npos);
	d.tuners = 4;
	REQUIRE(description(d, 16777215).find(">DVBS2-4</satip:X_SATIPCAP>") != std::string::npos);
	REQUIRE(description(d, 16777215).find("configId=\"16777215\"") != std::string::npos);
}

TEST_CASE("text that would break the description is masked", "[driver][satipdesc]")
{
	REQUIRE(xmlText("a&b") == "a&amp;b");
	REQUIRE(xmlText("<box>") == "&lt;box&gt;");
	REQUIRE(xmlText("say \"hi\" and 'ho'") == "say &quot;hi&quot; and &apos;ho&apos;");
	REQUIRE(xmlText(std::string("a\0b\x01\x1f\x7f" "c\td\ne", 11)) == "abcde");
	// The control characters above ASCII as well, U+0080 to U+009F.
	REQUIRE(xmlText("a\xc2\x80" "b\xc2\x85" "c\xc2\x9f" "d\xc2\xa0" "e") == "abcd\xc2\xa0" "e");
	REQUIRE(xmlText("K\xc3\xbc" "che") == "K\xc3\xbc" "che");
	REQUIRE(xmlText("") == "");

	Device d = box();
	d.friendly_name = "Neutrino </friendlyName><x>&";
	d.model = "A\"B";
	const std::string xml = description(d, 1);
	REQUIRE(element(xml, "friendlyName") == "Neutrino &lt;/friendlyName&gt;&lt;x&gt;&amp;");
	REQUIRE(element(xml, "modelName") == "A&quot;B");
	REQUIRE(count(xml, "<x>") == 0);
}

TEST_CASE("no character begins at the end of a text or past it", "[driver][satipdesc]")
{
	REQUIRE(utf8Char("a", 0) == 1);
	REQUIRE(utf8Char("", 0) == 0);
	REQUIRE(utf8Char("a", 1) == 0);
	REQUIRE(utf8Char("a", 5) == 0);
	REQUIRE(utf8Char("K\xc3\xbc", 1) == 2);
	REQUIRE(utf8Char("K\xc3\xbc", 3) == 0);
}

TEST_CASE("bytes that are no character stay out of the description", "[driver][satipdesc]")
{
	// One to four bytes of UTF-8 pass as they are.
	REQUIRE(xmlText("\xe2\x82\xac") == "\xe2\x82\xac");
	REQUIRE(xmlText("\xf0\x9f\x93\xba") == "\xf0\x9f\x93\xba");
	REQUIRE(xmlText("\xed\x9f\xbf\xee\x80\x80") == "\xed\x9f\xbf\xee\x80\x80");
	REQUIRE(xmlText("\xf4\x8f\xbf\xbf") == "\xf4\x8f\xbf\xbf");

	// A byte of another charset, a sequence that ends early, a byte that only continues one.
	REQUIRE(xmlText("K\xfc" "che") == "Kche");
	REQUIRE(xmlText("a\xc3") == "a");
	REQUIRE(xmlText("a\xc3" "b") == "ab");
	REQUIRE(xmlText("a\xe2\x82" "b") == "ab");
	REQUIRE(xmlText("\x80" "a\xbf") == "a");
	// Longer than the character needs, half of a pair, past the last character.
	REQUIRE(xmlText("\xc0\xaf") == "");
	REQUIRE(xmlText("\xc1\xbf") == "");
	REQUIRE(xmlText("\xe0\x80\xaf") == "");
	REQUIRE(xmlText("\xf0\x80\x80\xaf") == "");
	REQUIRE(xmlText("\xed\xa0\x80") == "");
	REQUIRE(xmlText("\xf4\x90\x80\x80") == "");
	REQUIRE(xmlText("\xf8\x88\x80\x80\x80") == "");
	// Two that XML does not take.
	REQUIRE(xmlText("a\xef\xbf\xbe" "b\xef\xbf\xbf" "c") == "abc");
	// What follows a bad byte is read anew.
	REQUIRE(xmlText("\xc3<\xc3\xbc") == "&lt;\xc3\xbc");

	Device d = box();
	d.friendly_name = "Neutrino k\xfc" "che";
	REQUIRE(element(description(d, 1), "friendlyName") == "Neutrino kche");
}

TEST_CASE("the number of a description follows its fields", "[driver][satipdesc]")
{
	const Device d = box();
	REQUIRE(configIdOf(d) == configIdOf(box()));
	REQUIRE(configIdOf(d) < 16777216);

	Device other = d;
	other.tuners = 1;
	REQUIRE(configIdOf(other) != configIdOf(d));
	REQUIRE(configIdOf(other) < 16777216);
	other = d;
	other.friendly_name = "Neutrino kueche";
	REQUIRE(configIdOf(other) != configIdOf(d));
	other = d;
	other.version = "2026.13";
	REQUIRE(configIdOf(other) != configIdOf(d));

	// Where one field ends and the next begins counts.
	Device a = d, b = d;
	a.friendly_name = "ab";
	a.model = "c";
	b.friendly_name = "a";
	b.model = "bc";
	REQUIRE(configIdOf(a) != configIdOf(b));
}

TEST_CASE("the config id follows the layout of the description", "[driver][satipdesc]")
{
	// The description of the first layout had no channel list; its box had this number.
	REQUIRE(configIdOf(box(), 1) == 4704663);
	REQUIRE(kDescriptionLayout == 2);
	REQUIRE(configIdOf(box()) == configIdOf(box(), 2));
	REQUIRE(configIdOf(box()) != 4704663);
	REQUIRE(configIdOf(box()) < 16777216);
	REQUIRE(configIdOf(box(), 3) != configIdOf(box(), 2));
}

TEST_CASE("a changed description takes a number that is not taken", "[driver][satipdesc]")
{
	const Device d = box();
	Device other = d;
	other.tuners = 1;
	const unsigned own = configIdOf(other);

	REQUIRE(freeConfigId(other, NULL, 0) == own);
	const unsigned elsewhere[] = { configIdOf(d) };
	REQUIRE(own != elsewhere[0]);
	REQUIRE(freeConfigId(other, elsewhere, 1) == own);
	// Its checksum is taken: the number after it.
	const unsigned taken[] = { own };
	REQUIRE(freeConfigId(other, taken, 1) == (own + 1) % 16777216);
	// That one as well, in whatever order they are named: the next again.
	const unsigned both[] = { (own + 1) % 16777216, own };
	REQUIRE(freeConfigId(other, both, 2) == (own + 2) % 16777216);
	const unsigned twice[] = { own, own };
	REQUIRE(freeConfigId(other, twice, 2) == (own + 1) % 16777216);

	// After the last number comes the first. This name gives the box the last number as its checksum.
	Device last = d;
	last.friendly_name = "box 2966427";
	REQUIRE(configIdOf(last) == 16777215);
	const unsigned end[] = { 16777215 };
	REQUIRE(freeConfigId(last, end, 1) == 0);
	const unsigned around[] = { 0, 16777215 };
	REQUIRE(freeConfigId(last, around, 2) == 1);
}

TEST_CASE("two descriptions are the same when every field is", "[driver][satipdesc]")
{
	const Device d = box();
	REQUIRE(sameDevice(d, box()));

	Device o = d;
	o.friendly_name += "x";
	REQUIRE_FALSE(sameDevice(d, o));
	o = d;
	o.model += "x";
	REQUIRE_FALSE(sameDevice(d, o));
	o = d;
	o.version += "x";
	REQUIRE_FALSE(sameDevice(d, o));
	o = d;
	o.url += "x";
	REQUIRE_FALSE(sameDevice(d, o));
	o = d;
	o.serial += "x";
	REQUIRE_FALSE(sameDevice(d, o));
	o = d;
	o.uuid += "x";
	REQUIRE_FALSE(sameDevice(d, o));
	o = d;
	o.tuners = 3;
	REQUIRE_FALSE(sameDevice(d, o));
}

TEST_CASE("the HTTP answer carries its length and ends the connection", "[driver][satipdesc]")
{
	const std::string xml = description(box(), 1);
	const std::string ok = httpAnswer(200, "text/xml", xml, 554);
	REQUIRE(ok.compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
	REQUIRE(header(ok, "Content-Type") == "text/xml");
	REQUIRE((size_t) atoi(header(ok, "Content-Length").c_str()) == xml.size());
	REQUIRE(header(ok, "X-SATIP-RTSP-Port") == "554");
	REQUIRE(header(ok, "Connection") == "close");
	REQUIRE(body(ok) == xml);

	// An icon: bytes of any value, and no word about the RTSP port.
	const std::string bytes("\x89PNG\r\n\x1a\n\0\0\r\n\r\n\xff", 15);
	const std::string icon = httpAnswer(200, "image/png", bytes, 0);
	REQUIRE(header(icon, "Content-Type") == "image/png");
	REQUIRE(header(icon, "Content-Length") == "15");
	REQUIRE(icon.find("X-SATIP-RTSP-Port") == std::string::npos);
	REQUIRE(header(icon, "Connection") == "close");
	REQUIRE(icon.size() >= 15);
	REQUIRE(icon.compare(icon.size() - 15, 15, bytes) == 0);
	REQUIRE(icon.compare(icon.size() - 19, 4, "\r\n\r\n") == 0);
}

TEST_CASE("the HTTP answer for what is not there has no body", "[driver][satipdesc]")
{
	const std::string none = httpAnswer(404, "text/xml", "ignored", 554);
	REQUIRE(none.compare(0, 24, "HTTP/1.1 404 Not Found\r\n") == 0);
	REQUIRE(header(none, "Content-Length") == "0");
	REQUIRE(header(none, "Connection") == "close");
	REQUIRE(none.find("Content-Type") == std::string::npos);
	REQUIRE(none.find("X-SATIP-RTSP-Port") == std::string::npos);
	REQUIRE(body(none).empty());
	REQUIRE(none.find("ignored") == std::string::npos);
}

TEST_CASE("the HTTP answer for what is no request says so and has no body", "[driver][satipdesc]")
{
	const std::string bad = httpAnswer(400, "text/xml", "ignored", 554);
	REQUIRE(bad == "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	// Any other status is the one for what is not there.
	REQUIRE(httpAnswer(500, "", "", 0) == httpAnswer(404, "", "", 0));
}

TEST_CASE("a 403 has a status line, no body and Content-Length 0", "[driver][satipdesc]")
{
	REQUIRE(httpAnswer(403, "audio/x-mpegurl", "ignored", 554) ==
		"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
}

TEST_CASE("an icon is known by one of the four paths only", "[driver][satipdesc]")
{
	REQUIRE(std::string(kDescriptionPath) == "/desc.xml");
	int png = 0, jpeg = 0;
	for (int i = 0; i < kIcons; ++i)
	{
		const char *type = iconType(kIconPaths[i]);
		REQUIRE(type != NULL);
		png += std::string(type) == "image/png";
		jpeg += std::string(type) == "image/jpeg";
		// The file of an icon is a plain name.
		REQUIRE(std::string(kIconFiles[i]).find('/') == std::string::npos);
		REQUIRE_FALSE(std::string(kIconFiles[i]).empty());
		for (int j = 0; j < i; ++j)
		{
			REQUIRE(std::string(kIconPaths[i]) != kIconPaths[j]);
			REQUIRE(std::string(kIconFiles[i]) != kIconFiles[j]);
		}
	}
	REQUIRE(png == 2);
	REQUIRE(jpeg == 2);

	REQUIRE(iconType("/desc.xml") == NULL);
	REQUIRE(iconType("/icons/../x") == NULL);
	REQUIRE(iconType(std::string(kIconPaths[0]) + "?x=1") == NULL);
	REQUIRE(iconType(std::string(kIconPaths[0]) + "/") == NULL);
	REQUIRE(iconType(std::string(kIconPaths[0]).substr(1)) == NULL);
	REQUIRE(iconType("/icons/") == NULL);
	REQUIRE(iconType("") == NULL);
}

TEST_CASE("a client may count on no more tuners than the box lends at a time", "[driver][satipdesc]")
{
	REQUIRE(advertisedTuners(2, 1) == 1);
	REQUIRE(advertisedTuners(1, 2) == 1);
	REQUIRE(advertisedTuners(2, 2) == 2);
	REQUIRE(advertisedTuners(4, 3) == 3);
	REQUIRE(advertisedTuners(4, 0) == 0);
	REQUIRE(advertisedTuners(0, 3) == 0);
}

TEST_CASE("the description is made of what the box says about itself", "[driver][satipdesc]")
{
	const Device d = deviceOf(names(), kUuid, 2);
	REQUIRE(d.friendly_name == "Neutrino wohnzimmer");
	REQUIRE(d.model == "AX H7");
	REQUIRE(d.version == "2026.12.1");
	REQUIRE(d.url == "https://example.org/neutrino");
	REQUIRE(d.serial == "8f9d989e136c");
	REQUIRE(d.uuid == kUuid);
	REQUIRE(d.tuners == 2);
	REQUIRE(deviceOf(names(), kUuid, 0).tuners == 0);

	// A box that says less about itself still has a name and a model.
	BoxNames b = names();
	b.host.clear();
	REQUIRE(deviceOf(b, kUuid, 1).friendly_name == "Neutrino");
	b = names();
	b.vendor.clear();
	REQUIRE(deviceOf(b, kUuid, 1).model == "H7");
	b = names();
	b.model.clear();
	REQUIRE(deviceOf(b, kUuid, 1).model == "AX");
	b.vendor.clear();
	REQUIRE(deviceOf(b, kUuid, 1).model == "Neutrino");

	REQUIRE(deviceOf(names(), "abc", 1).serial == "abc");
	REQUIRE(deviceOf(names(), "", 1).serial.empty());
}

TEST_CASE("names longer than a client expects are cut at a whole character", "[driver][satipdesc]")
{
	// A name is shorter than 64 bytes, a model and its number shorter than 32.
	BoxNames b = names();
	b.host = std::string(54, 'h');
	REQUIRE(deviceOf(b, kUuid, 1).friendly_name == "Neutrino " + std::string(54, 'h'));
	b.host = std::string(55, 'h');
	REQUIRE(deviceOf(b, kUuid, 1).friendly_name == "Neutrino " + std::string(54, 'h'));

	// Characters of two bytes: a cut between two of them keeps all 63 bytes,
	// one that would fall into a character leaves that character out.
	b.host.clear();
	for (int i = 0; i < 40; ++i)
		b.host += "\xc3\xa4";
	const std::string between = deviceOf(b, kUuid, 1).friendly_name;
	REQUIRE(between.size() == 63);
	REQUIRE(wholeUtf8(between));
	b.host = "x" + b.host;
	const std::string within = deviceOf(b, kUuid, 1).friendly_name;
	REQUIRE(within.size() == 62);
	REQUIRE(wholeUtf8(within));
	// Of three bytes, with the cut behind the first and behind the second.
	b.host = std::string(53, 'h') + "\xe2\x82\xac\xe2\x82\xac";
	REQUIRE(deviceOf(b, kUuid, 1).friendly_name == "Neutrino " + std::string(53, 'h'));
	b.host = std::string(52, 'h') + "\xe2\x82\xac\xe2\x82\xac";
	REQUIRE(deviceOf(b, kUuid, 1).friendly_name == "Neutrino " + std::string(52, 'h'));
	b.host = std::string(51, 'h') + "\xe2\x82\xac\xe2\x82\xac";
	REQUIRE(deviceOf(b, kUuid, 1).friendly_name == "Neutrino " + std::string(51, 'h') + "\xe2\x82\xac");

	b = names();
	b.vendor = std::string(20, 'v');
	b.model = std::string(20, 'm');
	REQUIRE(deviceOf(b, kUuid, 1).model == std::string(20, 'v') + " " + std::string(10, 'm'));
	b.version = std::string(40, '9');
	REQUIRE(deviceOf(b, kUuid, 1).version == std::string(31, '9'));
}
