/*
 * test_plugincfgname.cpp - tests for the plugin a .cfg file names
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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
 * A file in a plugin folder whose name ends in .cfg describes the plugin
 * named by the rest of its name. A copy kept beside it, x.cfg.bak or
 * x.cfg~, describes no plugin, and neither does a name that is only the
 * ending or lacks it.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

TEST_CASE("a name ending in .cfg names the plugin before the ending", "[helpers][plugincfgname]")
{
	CHECK(pluginCfgName("x.cfg") == "x");
	CHECK(pluginCfgName("tuxwetter.cfg") == "tuxwetter");
	CHECK(pluginCfgName("plugin.v2.cfg") == "plugin.v2");
	// only the last .cfg is the ending
	CHECK(pluginCfgName("x.cfg.cfg") == "x.cfg");
}

TEST_CASE("a copy kept beside a .cfg file names no plugin", "[helpers][plugincfgname]")
{
	CHECK(pluginCfgName("x.cfg.away") == "");
	CHECK(pluginCfgName("x.cfg.bak") == "");
	CHECK(pluginCfgName("x.cfg.orig") == "");
	CHECK(pluginCfgName("x.cfg~") == "");
	CHECK(pluginCfgName("x.cfgx") == "");
}

TEST_CASE("a name that is only the ending, or lacks it, names no plugin", "[helpers][plugincfgname]")
{
	CHECK(pluginCfgName(".cfg") == "");
	CHECK(pluginCfgName("") == "");
	CHECK(pluginCfgName("x") == "");
	CHECK(pluginCfgName("x.lua") == "");
	CHECK(pluginCfgName("xcfg") == "");
	CHECK(pluginCfgName("x.CFG") == "");
}
