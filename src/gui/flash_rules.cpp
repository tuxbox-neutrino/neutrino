/*
 * flash_rules.cpp - what the flash manager decides from text alone
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include "flash_rules.h"

#include <algorithm>
#include <ctype.h>
#include <sstream>
#include <vector>

namespace flash_rules
{

namespace
{

struct Mount
{
	std::string id;
	std::string parent;	/* the id of the mount it is mounted on */
	std::string device;	/* major:minor */
	std::string root;	/* the directory of the file system it shows */
	std::string point;	/* where it is mounted */
};

/* mountinfo writes space, tab, newline and backslash as \ and three octal
 * digits. */
std::string unescape(const std::string &field)
{
	std::string out;
	for (size_t i = 0; i < field.length(); ++i)
	{
		if (field[i] == '\\' && i + 3 < field.length()
			&& field[i + 1] >= '0' && field[i + 1] <= '3'
			&& field[i + 2] >= '0' && field[i + 2] <= '7'
			&& field[i + 3] >= '0' && field[i + 3] <= '7')
		{
			out += (char)((field[i + 1] - '0') * 64 + (field[i + 2] - '0') * 8 + (field[i + 3] - '0'));
			i += 3;
		}
		else
			out += field[i];
	}
	return out;
}

std::vector<Mount> parseMountinfo(const std::string &text)
{
	std::vector<Mount> mounts;
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
	{
		std::istringstream fields(line);
		std::string id, parent, device, root, point;
		if (!(fields >> id >> parent >> device >> root >> point))
			continue;
		Mount m;
		m.id = id;
		m.parent = parent;
		m.device = device;
		m.root = unescape(root);
		m.point = unescape(point);
		mounts.push_back(m);
	}
	return mounts;
}

/* Whether path is dir or lies below it. */
bool isWithin(const std::string &path, const std::string &dir)
{
	if (dir == "/")
		return !path.empty() && path[0] == '/';
	return path == dir
		|| (path.length() > dir.length()
			&& path.compare(0, dir.length(), dir) == 0
			&& path[dir.length()] == '/');
}

/* The mount at the top of the table: the one at / whose parent is not in
 * it, or is the mount itself. */
int tableRoot(const std::vector<Mount> &mounts)
{
	for (size_t i = 0; i < mounts.size(); ++i)
	{
		if (mounts[i].point != "/")
			continue;
		bool parentListed = false;
		for (size_t j = 0; j < mounts.size() && !parentListed; ++j)
			parentListed = j != i && mounts[j].id == mounts[i].parent;
		if (!parentListed)
			return (int)i;
	}
	return -1;
}

/* The mount path lies on, followed from the top of the table down as a
 * lookup of the path goes: at each mount, on to the mount on it that holds
 * path. Of two, the one on the shorter point hides the other, and of two
 * on one point the later. */
int mountOf(const std::vector<Mount> &mounts, int top, const std::string &path)
{
	int at = top;
	for (size_t step = 0; step < mounts.size(); ++step)
	{
		int next = -1;
		for (size_t i = 0; i < mounts.size(); ++i)
		{
			if ((int)i == at || mounts[i].parent != mounts[at].id || !isWithin(path, mounts[i].point))
				continue;
			if (next < 0 || mounts[i].point.length() <= mounts[next].point.length())
				next = (int)i;
		}
		if (next < 0)
			break;
		at = next;
	}
	return at;
}

std::string trimmed(const std::string &s)
{
	size_t first = 0;
	while (first < s.length() && isspace((unsigned char)s[first]))
		++first;
	size_t last = s.length();
	while (last > first && isspace((unsigned char)s[last - 1]))
		--last;
	return s.substr(first, last - first);
}

std::string lowered(const std::string &value)
{
	std::string lower = value;
	for (size_t i = 0; i < lower.length(); ++i)
		lower[i] = (char)tolower((unsigned char)lower[i]);
	return lower;
}

bool isNameBoundary(char ch)
{
	return !isalnum((unsigned char)ch);
}

/* Whether token stands in name as a word of its own, in any case. */
bool containsNameToken(const std::string &name, const std::string &token)
{
	if (token.empty())
		return false;

	const std::string lowerName = lowered(name);
	const std::string lowerToken = lowered(token);
	size_t pos = 0;
	while ((pos = lowerName.find(lowerToken, pos)) != std::string::npos)
	{
		const bool leftOk = pos == 0 || isNameBoundary(lowerName[pos - 1]);
		const size_t right = pos + lowerToken.length();
		const bool rightOk = right >= lowerName.length() || isNameBoundary(lowerName[right]);
		if (leftOk && rightOk)
			return true;
		++pos;
	}
	return false;
}

} // namespace

bool pathInRunningRoot(const std::string &mountinfo, const std::string &path)
{
	if (path.empty() || path[0] != '/')
		return false;

	const std::vector<Mount> mounts = parseMountinfo(mountinfo);
	const int top = tableRoot(mounts);
	if (top < 0)
		return false;
	const int rootMount = mountOf(mounts, top, "/");
	const int pathMount = mountOf(mounts, top, path);
	if (pathMount == rootMount)
		return true;

	const Mount &r = mounts[rootMount];
	const Mount &p = mounts[pathMount];
	if (p.device != r.device)
		return false;

	/* Where path is within the file system, against where the root mount
	 * starts in it. */
	std::string inner = path.substr(p.point == "/" ? 0 : p.point.length());
	std::string fsPath = p.root == "/" ? inner : p.root + inner;
	if (fsPath.empty())
		fsPath = "/";
	return isWithin(fsPath, r.root);
}

ArchiveOrigin imageVersionOrigin(const std::string &imageVersion, const std::string &prefixes)
{
	if (imageVersion.empty())
		return ARCHIVE_UNKNOWN;

	bool ownImage = false;
	std::istringstream entries(prefixes);
	std::string field;
	while (std::getline(entries, field, ';'))
	{
		const std::string entry = trimmed(field);
		const size_t eq = entry.find('=');
		if (eq == std::string::npos)
			continue;

		const std::string prefix = trimmed(entry.substr(0, eq));
		const std::string box = trimmed(entry.substr(eq + 1));
		if (prefix.empty() || box.empty())
			continue;

		if (imageVersion.compare(0, prefix.length(), prefix) != 0
			|| (imageVersion.length() > prefix.length()
				&& !isNameBoundary(imageVersion[prefix.length()])))
			continue;

		/* After the prefix: a prefix that holds the name says nothing. */
		if (containsNameToken(imageVersion.substr(prefix.length()), box))
			return ARCHIVE_THIS_BOX;
		ownImage = true;
	}

	return ownImage ? ARCHIVE_OTHER_BOX : ARCHIVE_UNKNOWN;
}

std::vector<std::string> startupNamesForSlot(int slot, const std::string &startupBase, bool modeTwelve)
{
	std::ostringstream number;
	number << slot;
	const std::string n = number.str();

	const std::string modeOne = "STARTUP_LINUX_" + n + "_BOXMODE_1";
	const std::string modeTwelveName = "STARTUP_LINUX_" + n + "_BOXMODE_12";
	std::vector<std::string> wanted;
	wanted.push_back(modeTwelve ? modeTwelveName : modeOne);
	wanted.push_back(modeTwelve ? modeOne : modeTwelveName);
	wanted.push_back("STARTUP_LINUX_" + n);
	if (!startupBase.empty())
		wanted.push_back(startupBase + "_" + n);
	wanted.push_back("STARTUP_" + n);

	/* The name of the hardware is mostly one of the others. */
	std::vector<std::string> names;
	for (size_t i = 0; i < wanted.size(); ++i)
		if (std::find(names.begin(), names.end(), wanted[i]) == names.end())
			names.push_back(wanted[i]);
	return names;
}

} // namespace flash_rules
