/*
 * xmltvtime.h - the times in an XMLTV guide
 *
 * Copyright (C) 2026 TangoCash
 * Copyright (C) 2026 Tuxbox-Project (short times, forms of the zone)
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

#ifndef __eitd_xmltvtime_h__
#define __eitd_xmltvtime_h__

#include <time.h>

/* An XMLTV time, "YYYYMMDDhhmmss +hhmm", as seconds since the epoch: the wall
   clock of the zone it names. The digits may end early, what is missing counts
   as its first value. The zone may be written "+hhmm", "+hh:mm" or "+hh"; UTC
   without one, or with one that is not a signed number. Negative for what is
   no time, does not fit into a time_t or lies before 1970. */
time_t xmltvTime(const char *s);

#endif /* __eitd_xmltvtime_h__ */
