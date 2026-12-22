/*
 * timerclock.h - from when on the timers can go by the box's clock
 *
 * Copyright (C) 2026 Tuxbox-Project (timers without the time of a broadcast)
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

#ifndef __neutrino_timerclock__
#define __neutrino_timerclock__

#include <stdint.h>

namespace timerclock
{

/* How long only the time of a broadcast counts, in seconds. */
const int64_t kBroadcastOnlyS = 60;

/* Whether the box's clock is right. It is once a broadcast has set it
   (broadcast). Where none did for waited_s seconds, as nothing is received,
   it is as well while the kernel says that a time service keeps it. kernel is
   what adjtimex() answers: TIME_ERROR for a clock nobody keeps, -1 where it
   could not be asked. */
bool known(bool broadcast, int64_t waited_s, int kernel);

/* The answer of adjtimex(), which changes nothing here. */
int kernelState();

} // namespace timerclock

#endif
