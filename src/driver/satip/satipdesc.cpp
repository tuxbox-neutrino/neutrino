/*
 * satipdesc.cpp - how a SAT>IP server describes itself as a UPnP device
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, device description)
 *
 * License: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <stdint.h>
#include <stdio.h>

#include "satipdesc.h"

namespace satip
{

const char kDescriptionPath[] = "/desc.xml";
const char kChannelListPath[] = "/channellist.m3u";

/* The small and the large icon, each as PNG and as JPEG. */
const char *const kIconPaths[kIcons] = { "/icons/sm.png", "/icons/lr.png", "/icons/sm.jpg", "/icons/lr.jpg" };
const char *const kIconFiles[kIcons] = { "sm.png", "lr.png", "sm.jpg", "lr.jpg" };

namespace
{

const char *const kIconTypes[kIcons] = { "image/png", "image/png", "image/jpeg", "image/jpeg" };
const int kIconSizes[kIcons] = { 48, 120, 48, 120 };

const unsigned kConfigIds = 1u << 24;

std::string number(unsigned n)
{
	char text[16];
	snprintf(text, sizeof(text), "%u", n);
	return text;
}

/* FNV-1a, with the end of each field counted in. */
void mix(uint32_t &h, const std::string &field)
{
	for (size_t i = 0; i <= field.size(); ++i)
	{
		h ^= i < field.size() ? (unsigned char) field[i] : 0;
		h *= 16777619u;
	}
}

}

size_t utf8Char(const std::string &s, size_t at)
{
	if (at >= s.size())
		return 0;
	const unsigned char c = (unsigned char) s[at];
	if (c < 0x80)
		return 1;
	const size_t n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
	if (c < 0xc2 || c > 0xf4 || at + n > s.size())
		return 0;
	uint32_t code = c & (0xff >> (n + 1));
	for (size_t i = 1; i < n; ++i)
	{
		const unsigned char next = (unsigned char) s[at + i];
		if ((next & 0xc0) != 0x80)
			return 0;
		code = (code << 6) | (next & 0x3f);
	}
	static const uint32_t kFirst[5] = { 0, 0, 0x80, 0x800, 0x10000 };
	if (code < kFirst[n] || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff) || code == 0xfffe ||
	    code == 0xffff)
		return 0;
	return n;
}

namespace
{

std::string element(const char *name, const std::string &text)
{
	return std::string("<") + name + ">" + xmlText(text) + "</" + name + ">\n";
}

/* The start of s in fewer than limit bytes, ending with a whole character. */
std::string clip(const std::string &s, size_t limit)
{
	if (s.size() < limit)
		return s;
	size_t end = limit - 1;
	// Not between the bytes of one character.
	while (end > 0 && ((unsigned char) s[end] & 0xc0) == 0x80)
		--end;
	return s.substr(0, end);
}

}

unsigned configIdOf(const Device &d, unsigned layout)
{
	uint32_t h = 2166136261u;
	mix(h, d.friendly_name);
	mix(h, d.model);
	mix(h, d.version);
	mix(h, d.url);
	mix(h, d.serial);
	mix(h, d.uuid);
	mix(h, number(d.tuners));
	// The first layout mixed in nothing: its numbers stay as they were.
	if (layout > 1)
		mix(h, number(layout));
	return (h >> 24 ^ h) % kConfigIds;
}

unsigned freeConfigId(const Device &now, const unsigned *taken, size_t count)
{
	unsigned id = configIdOf(now);
	// Each pass leaves one of the taken numbers behind.
	for (size_t pass = 0; pass < count; ++pass)
	{
		bool is_taken = false;
		for (size_t i = 0; i < count && !is_taken; ++i)
			is_taken = taken[i] == id;
		if (!is_taken)
			break;
		id = (id + 1) % kConfigIds;
	}
	return id;
}

bool sameDevice(const Device &a, const Device &b)
{
	return a.friendly_name == b.friendly_name && a.model == b.model && a.version == b.version &&
	       a.url == b.url && a.serial == b.serial && a.uuid == b.uuid && a.tuners == b.tuners;
}

std::string xmlText(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size();)
	{
		const unsigned char c = (unsigned char) s[i];
		const size_t n = utf8Char(s, i);
		if (n != 1)
		{
			/* A byte that begins no character is left out, and the next
			   is read anew. U+0080 to U+009F are control characters. */
			if (n != 2 || c != 0xc2 || (unsigned char) s[i + 1] >= 0xa0)
				out.append(s, i, n);
			i += n ? n : 1;
			continue;
		}
		++i;
		if (c < 0x20 || c == 0x7f)
			continue;
		switch (c)
		{
		case '&':  out += "&amp;";  break;
		case '<':  out += "&lt;";   break;
		case '>':  out += "&gt;";   break;
		case '"':  out += "&quot;"; break;
		case '\'': out += "&apos;"; break;
		default:   out += (char) c; break;
		}
	}
	return out;
}

std::string description(const Device &d, unsigned config_id)
{
	std::string x = "<?xml version=\"1.0\"?>\n"
			"<root xmlns=\"urn:schemas-upnp-org:device-1-0\" configId=\"" + number(config_id) + "\">\n"
			"<specVersion><major>1</major><minor>1</minor></specVersion>\n"
			"<device>\n"
			"<deviceType>urn:ses-com:device:SatIPServer:1</deviceType>\n";
	x += element("friendlyName", d.friendly_name);
	x += element("manufacturer", "Tuxbox-Project");
	x += element("manufacturerURL", d.url);
	x += element("modelDescription", d.model);
	x += element("modelName", d.model);
	x += element("modelNumber", d.version);
	x += element("modelURL", d.url);
	x += element("serialNumber", d.serial);
	x += element("UDN", "uuid:" + d.uuid);
	x += "<iconList>\n";
	for (int i = 0; i < kIcons; ++i)
	{
		const std::string size = number((unsigned) kIconSizes[i]);
		x += std::string("<icon><mimetype>") + kIconTypes[i] + "</mimetype><width>" + size + "</width><height>" +
		     size + "</height><depth>24</depth><url>" + kIconPaths[i] + "</url></icon>\n";
	}
	x += "</iconList>\n"
	     "<satip:X_SATIPCAP xmlns:satip=\"urn:ses-com:satip\">DVBS2-" + number(d.tuners) + "</satip:X_SATIPCAP>\n"
	     "<satip:X_SATIPM3U xmlns:satip=\"urn:ses-com:satip\">" + kChannelListPath + "</satip:X_SATIPM3U>\n"
	     "</device>\n"
	     "</root>\n";
	return x;
}

std::string httpAnswer(int status, const std::string &content_type, const std::string &body, int rtsp_port)
{
	if (status != 200)
	{
		const char *line = "HTTP/1.1 404 Not Found";
		if (status == 400)
			line = "HTTP/1.1 400 Bad Request";
		else if (status == 403)
			line = "HTTP/1.1 403 Forbidden";
		return std::string(line) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
	}
	std::string a = "HTTP/1.1 200 OK\r\nContent-Type: " + content_type + "\r\nContent-Length: " +
			number((unsigned) body.size()) + "\r\n";
	if (rtsp_port > 0)
		a += "X-SATIP-RTSP-Port: " + number((unsigned) rtsp_port) + "\r\n";
	a += "Connection: close\r\n\r\n";
	return a + body;
}

const char *iconType(const std::string &path)
{
	for (int i = 0; i < kIcons; ++i)
		if (path == kIconPaths[i])
			return kIconTypes[i];
	return NULL;
}

unsigned advertisedTuners(unsigned limit, unsigned frontends)
{
	return limit < frontends ? limit : frontends;
}

Device deviceOf(const BoxNames &b, const std::string &uuid, unsigned tuners)
{
	Device d;
	d.friendly_name = clip(b.host.empty() ? "Neutrino" : "Neutrino " + b.host, 64);
	std::string model = b.vendor;
	if (!model.empty() && !b.model.empty())
		model += " ";
	model += b.model;
	d.model = clip(model.empty() ? "Neutrino" : model, 32);
	d.version = clip(b.version, 32);
	d.url = b.url;
	d.serial = uuid.size() > 12 ? uuid.substr(uuid.size() - 12) : uuid;
	d.uuid = uuid;
	d.tuners = tuners;
	return d;
}

}
