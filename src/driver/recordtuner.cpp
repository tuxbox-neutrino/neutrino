/*
 * recordtuner.cpp - the frontend a recording takes
 *
 * Copyright (C) 2026 Thilo Graf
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

#include "recordtuner.h"

namespace recordtuner
{

bool liveServes(bool present, bool tuned, uint64_t tsid_onid, uint64_t channel_tp)
{
	return present && tuned && tsid_onid == channel_tp;
}

bool fullZap(bool live_is_frontend, bool live_web, bool live_serves)
{
	return live_is_frontend && !live_web && !live_serves;
}

namespace
{

/* Has zapit end the streams in the way and stops them; stage is 0 when no
   answer came. Whether any were stopped. */
bool endStreams(Ops &ops, bool own_only, int &stage)
{
	uint32_t mask = 0;
	if (!ops.yield(own_only, stage, mask))
	{
		stage = 0;
		return false;
	}
	if (mask == 0)
		return false;
	ops.stopStreamsOn(mask);
	return true;
}

/* A frontend beside the live one last read, which is locked meanwhile and
   stays so when one is found. */
bool beside(Ops &ops, Choice &c, fenetwork::Among among)
{
	ops.lockFrontend(c.live);
	c.live_locked = ops.allocate(among);
	if (!c.live_locked)
		ops.unlockFrontend(c.live);
	return c.live_locked;
}

} // namespace

Choice choose(Ops &ops, bool standby, bool wake, bool own_only)
{
	Choice c;
	c.way = NoFrontend;
	c.live = 0;
	c.live_locked = false;
	c.streams_ended = false;
	int stage = 0;
	const fenetwork::Among among = own_only ? fenetwork::OwnTuners : fenetwork::AllTuners;

	if (standby)
	{
		c.streams_ended = endStreams(ops, own_only, stage);
		if (wake)
			ops.wake();
	}

	ops.lockFrontends();
	c.live = ops.liveFrontend();
	if (ops.liveRecords(c.live, among))
	{
		c.way = LiveFrontend;
		ops.unlockFrontends();
		return c;
	}

	/* No picture to keep in standby: the tuners of the box first, the live
	   one too, and one of another box where none of them is to be had. */
	bool got = standby && !own_only &&
		   (beside(ops, c, fenetwork::OwnUnlessReceived) || ops.allocate(fenetwork::OwnUnlessReceived));
	/* First with the live frontend locked, so the picture stays. */
	if (!got)
		got = beside(ops, c, among);
	if (!got)
	{
		if (!standby)
		{
			ops.unlockFrontends();
			c.streams_ended = endStreams(ops, own_only, stage);
			ops.lockFrontends();
			if (stage == 1 || stage == 2)
			{
				c.live = ops.liveFrontend();
				got = beside(ops, c, among);
			}
		}
		/* Then with it free: the recording may take the live frontend,
		   and the picture follows the recording. */
		if (!got)
		{
			c.live = ops.liveFrontend();
			got = ops.allocate(among);
		}
	}
	ops.unlockFrontends();

	if (got)
		c.way = Allocated;
	return c;
}

} // namespace recordtuner
