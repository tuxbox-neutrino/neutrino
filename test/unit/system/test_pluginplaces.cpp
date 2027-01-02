/*
 * test_pluginplaces.cpp - tests for the menus a plugin stands in
 *
 * Copyright (C) 2027 Tuxbox-Project (tests)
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
 *
 * "integration=" in a .cfg file names the menus a plugin stands in, by the
 * numbers PLUGIN_INTEGRATION_*, with a comma between two of them. A plugin has
 * to stay within reach: where no number names a menu, it stands in the plugin
 * list.
 */

#include "support/catch.hpp"

#include <stdint.h>
#include <string>

#include <plugin.h>
#include <system/helpers.h>

static const uint32_t list = pluginPlace(PLUGIN_INTEGRATION_DISABLED);
static const uint32_t setting = pluginPlace(PLUGIN_INTEGRATION_SETTING);
static const uint32_t software = pluginPlace(PLUGIN_INTEGRATION_SOFTWARE_MANAGE);

TEST_CASE("a single number is the one menu it names", "[helpers][pluginplaces]")
{
	for (int n = PLUGIN_INTEGRATION_DISABLED; n <= PLUGIN_INTEGRATION_NETWORK; n++)
		CHECK(pluginPlaces(std::to_string(n)) == (1u << n));
}

TEST_CASE("the menus for scan, drives, OSD and display have numbers", "[helpers][pluginplaces]")
{
	CHECK(pluginPlaces("10") == pluginPlace(PLUGIN_INTEGRATION_SCAN));
	CHECK(pluginPlaces("11") == pluginPlace(PLUGIN_INTEGRATION_DRIVES));
	CHECK(pluginPlaces("12") == pluginPlace(PLUGIN_INTEGRATION_OSD));
	CHECK(pluginPlaces("13") == pluginPlace(PLUGIN_INTEGRATION_DISPLAY));
	CHECK(pluginPlaces("4,10") == (pluginPlace(PLUGIN_INTEGRATION_SERVICE) | pluginPlace(PLUGIN_INTEGRATION_SCAN)));
}

TEST_CASE("several numbers are several menus", "[helpers][pluginplaces]")
{
	CHECK(pluginPlaces("3,6") == (setting | software));
	CHECK(pluginPlaces("6,3") == (setting | software));
	CHECK(pluginPlaces(" 3 , 6 ") == (setting | software));
	CHECK(pluginPlaces("0,3") == (list | setting));
	CHECK(pluginPlaces("3,3") == setting);
	CHECK(pluginPlaces("3,6\r") == (setting | software));
}

TEST_CASE("what names no menu does not count", "[helpers][pluginplaces]")
{
	CHECK(pluginPlaces("3,99") == setting);
	CHECK(pluginPlaces("99,3") == setting);
	CHECK(pluginPlaces("3,abc,") == setting);
	CHECK(pluginPlaces("3,-1") == setting);
	CHECK(pluginPlaces("3,99999999999") == setting);
}

TEST_CASE("a plugin without any menu stands in the plugin list", "[helpers][pluginplaces]")
{
	CHECK(pluginPlaces("") == list);
	CHECK(pluginPlaces("abc") == list);
	CHECK(pluginPlaces(",") == list);
	CHECK(pluginPlaces("99") == list);
	CHECK(pluginPlaces("-1") == list);
	CHECK(pluginPlaces("\r") == list);
	// 2^32 + 3, which an int of 32 bits would take for 3
	CHECK(pluginPlaces("4294967299") == list);
}

TEST_CASE("text behind a number leaves the number", "[helpers][pluginplaces]")
{
	CHECK(pluginPlaces("3 # settings") == setting);
	CHECK(pluginPlaces("3 settings, 6 update") == (setting | software));
}

TEST_CASE("a number outside the word is no place", "[helpers][pluginplaces]")
{
	CHECK(pluginPlace(-1) == 0);
	CHECK(pluginPlace(32) == 0);
	CHECK(pluginPlace(31) == 0x80000000u);
}
