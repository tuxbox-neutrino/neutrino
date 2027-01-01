/*
 * flash_unpack.cpp - follows what the ofgwrite handoff unpacks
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

#include "flash_unpack.h"

#include <dirent.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>

namespace
{

const char kHandoffDirectory[] = "ofgwrite-handoff-";

std::string directoryOf(const std::string &path)
{
	const size_t slash = path.find_last_of('/');
	if (slash == std::string::npos)
		return ".";
	return slash == 0 ? "/" : path.substr(0, slash);
}

/* The size of all files below path, depth directories deep at most. */
long long bytesBelow(const std::string &path, int depth)
{
	long long sum = 0;
	DIR *dir = opendir(path.c_str());
	if (!dir)
		return 0;
	while (const struct dirent *entry = readdir(dir))
	{
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		const std::string name = path + "/" + entry->d_name;
		struct stat st;
		if (lstat(name.c_str(), &st) != 0)
			continue;
		if (S_ISREG(st.st_mode))
			sum += st.st_size;
		else if (S_ISDIR(st.st_mode) && depth > 1)
			sum += bytesBelow(name, depth - 1);
	}
	closedir(dir);
	return sum;
}

}

CFlashUnpack::CFlashUnpack(const std::string &archivePath, long long total_, const std::string &otherPlace)
	: total(total_), reached(0)
{
	places.insert(directoryOf(archivePath));
	places.insert(otherPlace);
	old = find();
}

/* The directories of handoffs there are. */
std::set<std::string> CFlashUnpack::find() const
{
	std::set<std::string> found;
	for (std::set<std::string>::const_iterator place = places.begin(); place != places.end(); ++place)
	{
		DIR *dir = opendir(place->c_str());
		if (!dir)
			continue;
		while (const struct dirent *entry = readdir(dir))
		{
			const std::string path = *place + "/" + entry->d_name;
			struct stat st;
			if (strncmp(entry->d_name, kHandoffDirectory, sizeof(kHandoffDirectory) - 1) == 0
				&& lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
				found.insert(path);
		}
		closedir(dir);
	}
	return found;
}

int CFlashUnpack::percent()
{
	if (total <= 0)
		return -1;
	if (reached == 100)
		return reached;

	if (directory.empty())
	{
		const std::set<std::string> now = find();
		for (std::set<std::string>::const_iterator path = now.begin(); path != now.end() && directory.empty(); ++path)
			if (old.count(*path) == 0)
				directory = *path;
	}
	/* The image lies in directories of its own there, like zgemma/h7. */
	if (!directory.empty())
		reached = std::max(reached, (int)(std::min(bytesBelow(directory, 5), total) * 100 / total));
	return reached;
}
