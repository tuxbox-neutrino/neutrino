/*
 * picturetuner.h - the frontend a zap or a PiP of the viewer gets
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
 *
 * Where no frontend is free for what the viewer wants to see, a stream may
 * have to give way: a tuner lent to another box, and by the setting any
 * stream. A free frontend always comes first, and a PiP is closed only
 * where ending streams beside it is not enough. A stream is asked for its
 * frontend and waited for, so nothing is tuned under one that still reads.
 */

#ifndef __zapit_picturetuner_h__
#define __zapit_picturetuner_h__

#include <vector>

namespace picturetuner
{

// What the picture may end for its frontend.
enum Ends
{
	Nothing = 0,
	Lends = 1,      // the tuners lent to other boxes
	Streams = 2     // these and every other stream
};

/* What the setting streaming_tv_priority stands for. A value it does not
   have ends nothing. */
Ends endsBy(int setting);

/* What a choice acts on. zapit implements it over the frontend manager and
   the register of the stream holds; a case implements it over a model. */
class Ops
{
public:
	virtual ~Ops() {}

	/* A frontend as things are, NULL where there is none. An open PiP keeps
	   the one it shows from. */
	virtual void *choose() = 0;
	/* Closes the PiP and chooses again, both in one hold of the frontend
	   manager's lock: a recording that starts does not get between them. */
	virtual void *closePipAndChoose() = 0;
	/* The frontends whose streams have to end for choose to find one, an
	   open PiP keeping its own. False: ending streams does not help.
	   Without any in fes, one has come free since choose looked. */
	virtual bool inTheWay(std::vector<void *> &fes) = 0;
	/* Ends the streams on fes. False: one of them still reads. */
	virtual bool endStreams(const std::vector<void *> &fes) = 0;
};

/* The frontend, or NULL. In this order: a free one; one that streams give
   up; a free one once the PiP is closed; one that streams give up then.
   Streams that do not let go in time are not asked a second time. */
void *choose(Ops &ops, bool may_close_pip, bool may_end_streams);

} // namespace picturetuner

#endif
