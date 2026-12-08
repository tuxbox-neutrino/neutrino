/*
 * test_channelevent.cpp - an event of the guide made empty
 *
 * Copyright (C) 2026 NI-Team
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

#include <cstring>
#include <new>

#include <sectionsdclient/sectionsdclient.h>

/* The guide makes an empty event for a gap without programme and sets only
   its start and length. Built over memory that held something else, it must
   still carry no id, no channel and no time of that. */
TEST_CASE("an event made empty carries no value of what was there before", "[sectionsdclient]")
{
	alignas(CChannelEvent) unsigned char raw[sizeof(CChannelEvent)];
	memset(raw, 0xa5, sizeof(raw));
	CChannelEvent *e = new (raw) CChannelEvent;
	CHECK(e->eventID == 0);
	CHECK(e->channelID == 0);
	CHECK(e->startTime == 0);
	CHECK(e->duration == 0u);
	CHECK(e->get_channel_id() == 0);
	CHECK(e->description.empty());
	CHECK(e->text.empty());
	e->~CChannelEvent();
}
