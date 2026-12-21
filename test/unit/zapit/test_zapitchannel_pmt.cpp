/*
 * test_zapitchannel_pmt.cpp - tests for the pids flag of a zapit channel
 *
 * Copyright (C) 2026 Tuxbox-Project (zapit, pids flag)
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

#include "support/catch.hpp"

#include <zapit/channel.h>

#include <string>

namespace
{

/* A channel as the service list loads one with its pids. */
CZapitChannel *loadedChannel()
{
	CZapitChannel *c = new CZapitChannel(std::string("probe"), 0x2b66, 1, 192, 11493);
	c->setVideoPid(0x101);
	c->setAudioPid(0x102);
	c->setPcrPid(0x101);
	c->setPmtPid(0x100);
	c->setPidsFlag();
	return c;
}

} // anonymous namespace

TEST_CASE("a new PMT pid takes the pids flag away", "[zapitchannel]")
{
	CZapitChannel *c = loadedChannel();
	REQUIRE(c->getPidsFlag());

	c->setPmtPid(0x200);

	CHECK(c->getPmtPid() == 0x200);
	CHECK_FALSE(c->getPidsFlag());
	delete c;
}

TEST_CASE("the same PMT pid keeps the pids flag", "[zapitchannel]")
{
	CZapitChannel *c = loadedChannel();

	c->setPmtPid(0x100);

	CHECK(c->getPmtPid() == 0x100);
	CHECK(c->getPidsFlag());
	delete c;
}
