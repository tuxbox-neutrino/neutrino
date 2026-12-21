/*
 * satipdesc.h - how a SAT>IP server describes itself as a UPnP device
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
 *
 * Builds the XML description a client fetches after it has found the
 * server, the number that tells one description from another, and the HTTP
 * answer the description and the icons go out in. Plain code over values:
 * no I/O, no global state.
 */

#ifndef __SATIPDESC_H__
#define __SATIPDESC_H__

#include <stddef.h>

#include <string>

namespace satip
{

/* What the description says about the box. */
struct Device
{
	std::string friendly_name;
	std::string model;      // the name of the model, also its description
	std::string version;    // the number of the model
	std::string url;        // where the maker and the model are found
	std::string serial;
	std::string uuid;       // without the "uuid:" in front
	unsigned    tuners;     // the tuners a client may count on

	Device() : tuners(0) {}
};

/* What the description holds beside the fields of the device: 1 without
   the channel list, 2 with it. */
const unsigned kDescriptionLayout = 2;

/* The number of a description, 0 to 16777215: the same for the same
   fields and layout. Two descriptions can share a number. */
unsigned configIdOf(const Device &d, unsigned layout = kDescriptionLayout);

/* The number for now beside count numbers that are taken: configIdOf(now),
   or the first number after it that is not among them. After the last
   number comes 0. */
unsigned freeConfigId(const Device &now, const unsigned *taken, size_t count);

bool sameDevice(const Device &a, const Device &b);

/* The tuners a client may count on: as many as the server lends at a time,
   and no more than the frontends it draws on. */
unsigned advertisedTuners(unsigned limit, unsigned frontends);

/* What a box says about itself. */
struct BoxNames
{
	std::string host;
	std::string vendor;
	std::string model;
	std::string version;    // of the program
	std::string url;
};

/* The description of the box with that uuid, which lends tuners tuners.
   The texts are as long as a client expects them at most: a name shorter
   than 64 bytes, a model and its number shorter than 32. */
Device deviceOf(const BoxNames &b, const std::string &uuid, unsigned tuners);

/* The description, with config_id as its number. */
std::string description(const Device &d, unsigned config_id);

/* The bytes of the character that begins at s[at], 0 where there is none
   or s ends before at: UTF-8 in its shortest form, no half of a surrogate
   pair, nothing past U+10FFFF, and neither U+FFFE nor U+FFFF. */
size_t utf8Char(const std::string &s, size_t at);

/* s as the text of an XML element or attribute. Left out: the control
   characters up to U+001F and from U+007F to U+009F, U+FFFE, U+FFFF and
   bytes that are no UTF-8 character. */
std::string xmlText(const std::string &s);

/* An HTTP answer that ends its connection: 200 with the body, 400 or 403
   without one, or 404 without one for every other status. rtsp_port 0: the
   answer does not name the RTSP port. */
std::string httpAnswer(int status, const std::string &content_type, const std::string &body, int rtsp_port);

/* An icon as the server holds it. */
struct Icon
{
	std::string path;
	std::string type;
	std::string data;
};

const int kIcons = 4;
/* The paths the description names, and the file each icon is read from. */
extern const char *const kIconPaths[kIcons];
extern const char *const kIconFiles[kIcons];

/* The type of the icon at path, NULL where path is none of the four. */
const char *iconType(const std::string &path);

/* The path the description is fetched from. */
extern const char kDescriptionPath[];

/* The path the channel list is fetched from. */
extern const char kChannelListPath[];

}

#endif
