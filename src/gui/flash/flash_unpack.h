/*
 * flash_unpack.h - follows what the ofgwrite handoff unpacks
 *
 * Copyright (C) 2027 Tuxbox-Project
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

#ifndef __flash_unpack__
#define __flash_unpack__

#include <set>
#include <string>

/* Tells how far the ofgwrite handoff is with unpacking an archive, which says
 * nothing about it itself. It unpacks into a new directory of its own beside
 * the archive, or in /tmp where it cannot write there. */
class CFlashUnpack
{
public:
	/* To be made before the handoff starts: a directory that is there by then
	 * is left from another one. total is the size of all that is unpacked,
	 * 0 where it is not known. */
	CFlashUnpack(const std::string &archivePath, long long total, const std::string &otherPlace = "/tmp");

	/* How much is there, 0 to 100 and never less than before, or -1 without
	 * a total. */
	int percent();

private:
	std::set<std::string> find() const;

	const long long total;
	std::set<std::string> places;
	std::set<std::string> old;
	std::string directory;
	int reached;
};

#endif
