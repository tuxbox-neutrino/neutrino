/*
 * m3u.cpp - the entries of an m3u playlist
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

#include <stdlib.h>

#include <algorithm>

#include "m3u.h"

namespace
{

const std::string kInfo = "#EXTINF:";

/* No title and no address is this long. A file with such a line is no
   playlist, and the line may be as large as the file. */
const std::string::size_type kLongest = 1024 * 1024;

/* The next line without its line feed, an empty one in place of one that is
   longer than kLongest; false when there is none left. */
bool readLine(std::istream &in, std::string &line)
{
	char part[4096];
	bool found = false, more = true, fits = true;

	line.clear();
	while (more)
	{
		in.getline(part, sizeof(part));
		std::streamsize length = in.gcount();
		found = found || length > 0;

		// a full part without the line feed: the line goes on behind it
		more = length > 0 && in.fail() && !in.bad();
		if (more)
			in.clear();
		else if (in.good())
			length--;	// the line feed counts, but is not in the part

		fits = fits && line.size() + length <= kLongest;
		if (fits)
			line.append(part, length);
	}
	if (!fits)
		line.clear();
	return found;
}

/* line is "#EXTINF:<seconds> <attributes>,<title>". The title starts behind
   the first comma outside quotes: an attribute may hold one of its own, as in
   tvg-name="a, b". */
void readInfo(const std::string &line, m3u::Entry &entry)
{
	entry.duration = std::max(0, atoi(line.c_str() + kInfo.size()));
	entry.title.clear();

	bool quoted = false;
	for (size_t i = kInfo.size(); i < line.size(); i++)
	{
		if (line[i] == '"')
			quoted = !quoted;
		else if (line[i] == ',' && !quoted)
		{
			entry.title = line.substr(i + 1);
			entry.title.erase(0, entry.title.find_first_not_of(" \t"));
			return;
		}
	}
}

} // namespace

namespace m3u
{

bool next(std::istream &in, Entry &entry)
{
	entry = Entry();

	std::string line;
	while (readLine(in, line))
	{
		if (line.compare(0, 3, "\xef\xbb\xbf") == 0)
			line.erase(0, 3);
		if (!line.empty() && line[line.size() - 1] == '\r')
			line.erase(line.size() - 1);

		if (line.compare(0, kInfo.size(), kInfo) == 0)
			readInfo(line, entry);
		else if (line.find_first_not_of(" \t") != std::string::npos && line[0] != '#')
		{
			entry.target = line;
			return true;
		}
	}
	return false;
}

std::string nameOf(const std::string &target)
{
	std::string name = target;
	const std::string::size_type scheme = name.find("://");
	if (scheme != std::string::npos)
	{
		name.erase(0, scheme + 3);
		name.erase(std::min(name.find('?'), name.size()));
	}
	name.erase(name.find_last_not_of('/') + 1);
	name.erase(0, name.rfind('/') + 1);
	std::replace(name.begin(), name.end(), '_', ' ');
	return name.empty() ? target : name;
}

} // namespace m3u
