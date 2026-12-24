/*
 * streamrecall.h - zapit's wait for the streams on a frontend to end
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
 *
 * Where zapit needs a frontend that only streams have, it asks for it back
 * (streamhold::recall) and waits until each of them has let go of it. The
 * streams do that on threads of their own, within a read of their demux,
 * and need nothing of zapit for it. So the wait runs on zapit's thread and
 * holds no lock: a stream that ends may have to stop its descrambling,
 * which takes the locks that takes.
 */

#ifndef __zapit_streamrecall_h__
#define __zapit_streamrecall_h__

#include <cstddef>
#include <stdint.h>
#include <vector>

namespace streamrecall
{

/* How long a stream has to let go. It looks ten times a second; the rest is
   for a driver that takes its time to stop a filter or to answer. */
const unsigned kBudgetMs = 2000;

/* What the wait acts on. zapit implements it over the register of the holds;
   a case implements it over a model. */
class Ops
{
public:
	virtual ~Ops() {}

	virtual int64_t nowMs() = 0;            // a clock that only goes forward
	virtual bool serving() = 0;             // zapit has not begun to stop
	/* Asks for the frontend back and answers how many streams still have
	   it. Asked again for as long as there are any. */
	virtual size_t recall(void *fe) = 0;
	virtual void pause(unsigned ms) = 0;
};

/* Asks for every frontend of fes and waits until no stream has any of them.
   False: one still did after budget_ms, or zapit stops. */
bool run(Ops &ops, const std::vector<void *> &fes, unsigned budget_ms);

} // namespace streamrecall

#endif
