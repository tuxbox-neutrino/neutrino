/*
 * test_zapitchannel_type.cpp - tests for the service type a zapit channel keeps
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

static const unsigned char kAdvancedCodecRadio = 0x0A;
static const unsigned char kHdTelevision = 0x19;

TEST_CASE("a channel of the advanced codec radio type is radio", "[zapitchannel]")
{
	CZapitChannel by_id(std::string("probe"), 0x1111, kAdvancedCodecRadio, 192, 11052);
	REQUIRE(by_id.getServiceType() == ST_DIGITAL_RADIO_SOUND_SERVICE);
	REQUIRE(by_id.getServiceType(true) == ST_DIGITAL_RADIO_SOUND_SERVICE);

	CZapitChannel by_parts(std::string("probe"), 0x28a4, 1, 1, kAdvancedCodecRadio, 192, 11052);
	REQUIRE(by_parts.getServiceType() == ST_DIGITAL_RADIO_SOUND_SERVICE);

	CZapitChannel changed(std::string("probe"), 0x1111, 1, 192, 11052);
	REQUIRE(changed.getServiceType() == ST_DIGITAL_TELEVISION_SERVICE);
	changed.setServiceType(kAdvancedCodecRadio);
	REQUIRE(changed.getServiceType() == ST_DIGITAL_RADIO_SOUND_SERVICE);
}

TEST_CASE("a channel keeps any other service type as it came", "[zapitchannel]")
{
	CZapitChannel c(std::string("probe"), 0x1111, kHdTelevision, 192, 11052);
	REQUIRE(c.getServiceType(true) == kHdTelevision);
	REQUIRE(c.getServiceType() == ST_DIGITAL_TELEVISION_SERVICE);

	c.setServiceType(ST_DIGITAL_RADIO_SOUND_SERVICE);
	REQUIRE(c.getServiceType(true) == ST_DIGITAL_RADIO_SOUND_SERVICE);
}
