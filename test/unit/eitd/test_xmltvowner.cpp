/*
 * test_xmltvowner.cpp - tests for the channels that share an XMLTV ID
 *
 * Copyright (C) 2027 Tuxbox-Project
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include "support/catch.hpp"

#include <eitd/xmltvowner.h>

#include <set>

static const t_channel_id kMask = 0xFFFFFFFFFFFFULL;
static const t_channel_id kFirst = 0xFFFFFFFF00001111ULL;
static const t_channel_id kSecond = 0xFFFFFFFF00002222ULL;
static const t_channel_id kThird = 0xFFFFFFFF00003333ULL;
static const t_channel_id kOther = 0x00c0044100016dcaULL;

static CZapitChannel webchannel(t_channel_id id, t_channel_id epgid)
{
	return CZapitChannel("probe", id, "http://example.org/live", NULL, epgid);
}

static std::set<t_channel_id> carriers()
{
	std::set<t_channel_id> c;
	c.insert(kFirst & kMask);
	c.insert(kSecond & kMask);
	c.insert(kThird & kMask);
	return c;
}

TEST_CASE("channels with one XMLTV ID point to the one that holds its events", "[xmltvowner]")
{
	CZapitChannel first = webchannel(kFirst, kFirst);
	CZapitChannel second = webchannel(kSecond, kSecond);

	linkToXMLTVOwner(&first, kFirst & kMask, carriers());
	linkToXMLTVOwner(&second, kFirst & kMask, carriers());
	REQUIRE(first.getEpgID() == kFirst);
	REQUIRE(second.getEpgID() == (kFirst & kMask));

	// another owner: the new one goes back to itself, the old one points to it
	linkToXMLTVOwner(&first, kSecond & kMask, carriers());
	linkToXMLTVOwner(&second, kSecond & kMask, carriers());
	REQUIRE(first.getEpgID() == (kSecond & kMask));
	REQUIRE(second.getEpgID() == kSecond);
}

TEST_CASE("a channel mapped to another one keeps that, whatever its XMLTV ID", "[xmltvowner]")
{
	CZapitChannel mapped = webchannel(kSecond, kOther);

	// not the owner, the owner, and the only one with the ID
	linkToXMLTVOwner(&mapped, kFirst & kMask, carriers());
	REQUIRE(mapped.getEpgID() == kOther);
	linkToXMLTVOwner(&mapped, kSecond & kMask, carriers());
	REQUIRE(mapped.getEpgID() == kOther);
	std::set<t_channel_id> alone;
	alone.insert(kSecond & kMask);
	linkToXMLTVOwner(&mapped, kSecond & kMask, alone);
	REQUIRE(mapped.getEpgID() == kOther);
}

TEST_CASE("a mapping set while a guide is shared goes before the XMLTV ID", "[xmltvowner]")
{
	CZapitChannel c = webchannel(kSecond, kSecond);

	linkToXMLTVOwner(&c, kFirst & kMask, carriers());
	REQUIRE(c.getEpgID() == (kFirst & kMask));
	c.setEPGid(kOther);
	linkToXMLTVOwner(&c, kFirst & kMask, carriers());
	REQUIRE(c.getEpgID() == kOther);
}

TEST_CASE("a channel mapped to one with the same XMLTV ID goes to the owner too", "[xmltvowner]")
{
	CZapitChannel mapped = webchannel(kThird, kSecond);

	// under kSecond there are no events, they are under kFirst
	linkToXMLTVOwner(&mapped, kFirst & kMask, carriers());
	REQUIRE(mapped.getEpgID() == (kFirst & kMask));
	linkToXMLTVOwner(&mapped, kSecond & kMask, carriers());
	REQUIRE(mapped.getEpgID() == kSecond);
}

TEST_CASE("a channel mapped to itself without the satellite position is not mapped", "[xmltvowner]")
{
	CZapitChannel c = webchannel(kSecond, kSecond & kMask);

	linkToXMLTVOwner(&c, kFirst & kMask, carriers());
	REQUIRE(c.getEpgID() == (kFirst & kMask));
}

TEST_CASE("an owner that is in no bouquet any more is still pointed to", "[xmltvowner]")
{
	CZapitChannel c = webchannel(kSecond, kSecond);
	std::set<t_channel_id> rest;
	rest.insert(kSecond & kMask);

	linkToXMLTVOwner(&c, kFirst & kMask, rest);
	REQUIRE(c.getEpgID() == (kFirst & kMask));
}
