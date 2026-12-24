/*
 * streamrecall.cpp - zapit's wait for the streams on a frontend to end
 *
 * Copyright (C) 2026 Tuxbox-Project (stream recall)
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

#include "streamrecall.h"

namespace streamrecall
{

namespace
{

// Between two looks: well below what a stream takes to let go.
const unsigned kLookMs = 5;

} // namespace

bool run(Ops &ops, const std::vector<void *> &fes, unsigned budget_ms)
{
	const int64_t until = ops.nowMs() + budget_ms;
	for (;;)
	{
		size_t left = 0;
		for (size_t i = 0; i < fes.size(); ++i)
			left += ops.recall(fes[i]);
		if (left == 0)
			return true;
		if (!ops.serving() || ops.nowMs() >= until)
			return false;
		ops.pause(kLookMs);
	}
}

} // namespace streamrecall
