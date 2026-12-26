/*
 * test_zapitchannel_epg.cpp - tests for the EPG ID of a zapit channel
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include <zapit/channel.h>

#include <string>

static const t_channel_id kHolder = 0x2222;
static const t_channel_id kNextHolder = 0x3333;
static const t_channel_id kMapped = 0x4444;

TEST_CASE("a channel goes back to its own EPG ID when it no longer shares a guide", "[zapitchannel]")
{
	CZapitChannel c(std::string("probe"), 0x1111, 1, 192, 11493);
	const t_channel_id own = c.getEpgID();

	c.unshareEPG();
	REQUIRE(c.getEpgID() == own);

	c.shareEPG(kHolder);
	REQUIRE(c.getEpgID() == kHolder);
	// from one holder to the next, the way back stays the same
	c.shareEPG(kNextHolder);
	REQUIRE(c.getEpgID() == kNextHolder);

	c.unshareEPG();
	REQUIRE(c.getEpgID() == own);
}

TEST_CASE("sharing a guide keeps the EPG ID a channel was mapped to", "[zapitchannel]")
{
	CZapitChannel c(std::string("probe"), 0x1111, 1, 192, 11493);

	c.setEPGid(kMapped);
	c.shareEPG(kHolder);
	c.unshareEPG();
	REQUIRE(c.getEpgID() == kMapped);
}

TEST_CASE("an EPG ID set while a guide is shared stays", "[zapitchannel]")
{
	CZapitChannel c(std::string("probe"), 0x1111, 1, 192, 11493);

	c.shareEPG(kHolder);
	c.setEPGid(kMapped);
	c.unshareEPG();
	REQUIRE(c.getEpgID() == kMapped);

	// also when it is the holder itself
	c.shareEPG(kHolder);
	c.setEPGid(kHolder);
	c.unshareEPG();
	REQUIRE(c.getEpgID() == kHolder);
}

TEST_CASE("a copied channel shares the guide of the original", "[zapitchannel]")
{
	CZapitChannel c(std::string("probe"), 0x1111, 1, 192, 11493);
	const t_channel_id own = c.getEpgID();
	c.shareEPG(kHolder);

	CZapitChannel copy = c;
	c.unshareEPG();
	REQUIRE(copy.getEpgID() == kHolder);
	copy.unshareEPG();
	REQUIRE(copy.getEpgID() == own);
}
