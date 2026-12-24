/*
 * m3u.h - the entries of an m3u playlist
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#ifndef __m3u_h__
#define __m3u_h__

#include <istream>
#include <string>

namespace m3u
{

struct Entry
{
	std::string title;	// from its #EXTINF line, empty without one
	int duration;		// seconds from that line, 0 when not known
	std::string target;	// the file or address, as the list has it

	Entry() : duration(0) {}
};

/* Reads on to the next entry; false when there is none left. Lines end in LF or
   CR LF. One of blanks alone counts as empty, as does one of more than a
   megabyte. A title belongs to the entry that follows it and to no other. */
bool next(std::istream &in, Entry &entry);

/* A name for an entry without a title: the last part of its path or address,
   an address without its query, with a space for each '_'. Not empty unless
   target is. */
std::string nameOf(const std::string &target);

} // namespace m3u

#endif
