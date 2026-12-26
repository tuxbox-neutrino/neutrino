/*
 * xmltvtime.cpp - the times in an XMLTV guide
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

#include "xmltvtime.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// up to two digits, 0 without one
static int twoDigits(const char *&s)
{
	int n = 0;
	for (int i = 0; i < 2 && isdigit((unsigned char) *s); i++)
		n = n * 10 + (*s++ - '0');
	return n;
}

// the offset of a zone from UTC, in seconds
static int zoneOffset(const char *s)
{
	while (isspace((unsigned char) *s))
		s++;
	if ((*s != '+' && *s != '-') || !isdigit((unsigned char) s[1]))
		return 0;

	const int sign = *s++ == '-' ? -1 : 1;
	const int hours = twoDigits(s);
	if (*s == ':')
		s++;
	return sign * (hours * 60 + twoDigits(s)) * 60;
}

time_t xmltvTime(const char *s)
{
	struct tm t;
	int offset = 0;

	memset(&t, 0, sizeof(t));
	t.tm_mon = 1;
	t.tm_mday = 1;
	/* The digits are cut off first, or the zone would be read as seconds when
	   they end early. */
	char digits[15];
	int zone = 0;
	if (s && sscanf(s, " %14[0-9]%n", digits, &zone) == 1)
	{
		sscanf(digits, "%4d%2d%2d%2d%2d%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec);
		offset = zoneOffset(s + zone);
	}
	t.tm_year -= 1900;
	t.tm_mon -= 1;
	/* mktime() is no help here, it reads the fields as local time and puts the
	   local offset into tm_gmtoff. */
	const time_t utc = timegm(&t);
	/* timegm() answers -1 for what does not fit into a time_t: the offset must
	   not make a time of that. */
	return utc < 0 ? -1 : utc - offset;
}
