/*
 * picturetuner.cpp - the frontend a zap or a PiP of the viewer gets
 *
 * Copyright (C) 2026 Tuxbox-Project (picture tuner)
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

#include "picturetuner.h"

#include <cstddef>

namespace picturetuner
{

namespace
{

/* Has the streams end that keep the frontend from being found, and chooses
   again. may: cleared where a stream did not let go. */
void *endAndChoose(Ops &ops, bool &may)
{
	std::vector<void *> fes;
	if (!ops.inTheWay(fes))
		return NULL;
	if (!fes.empty() && !ops.endStreams(fes)) {
		may = false;
		return NULL;
	}
	return ops.choose();
}

} // namespace

Ends endsBy(int setting)
{
	return setting == Lends || setting == Streams ? (Ends) setting : Nothing;
}

void *choose(Ops &ops, bool may_close_pip, bool may_end_streams)
{
	void *fe = ops.choose();
	if (fe == NULL && may_end_streams)
		fe = endAndChoose(ops, may_end_streams);
	if (fe == NULL && may_close_pip) {
		fe = ops.closePipAndChoose();
		if (fe == NULL && may_end_streams)
			fe = endAndChoose(ops, may_end_streams);
	}
	return fe;
}

} // namespace picturetuner
