/*
 * opkg_deps.cpp - the dependencies opkg could not satisfy for an install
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

#include "opkg_deps.h"

#include <algorithm>
#include <sstream>

namespace opkgdeps
{

namespace
{

const char kReport[] = "Cannot satisfy the following dependencies for ";

std::string trimmed(const std::string &s)
{
	static const char space[] = " \t\r";
	const size_t first = s.find_first_not_of(space);
	if (first == std::string::npos)
		return "";
	return s.substr(first, s.find_last_not_of(space) - first + 1);
}

void addOnce(std::vector<std::string> &list, const std::string &name)
{
	if (std::find(list.begin(), list.end(), name) == list.end())
		list.push_back(name);
}

} // namespace

Unsatisfied unsatisfied(const std::string &output)
{
	Unsatisfied result;
	std::istringstream in(output);
	std::string line;
	std::string package; // named by the report line just read

	while (std::getline(in, line))
	{
		const size_t pos = line.find(kReport);
		if (pos != std::string::npos)
		{
			package = trimmed(line.substr(pos + sizeof(kReport) - 1));
			if (!package.empty() && package[package.size() - 1] == ':')
				package = trimmed(package.substr(0, package.size() - 1));
			continue;
		}
		if (package.empty())
			continue;

		// the line after a report: each dependency behind a '*' and a tab,
		// nothing in front of the first '*'
		std::vector<std::string> deps;
		bool list = true;
		std::istringstream items(line);
		std::string item;
		for (bool first = true; list && std::getline(items, item, '*'); first = false)
		{
			const std::string dep = trimmed(item);
			if (first)
				list = dep.empty();
			else if (!dep.empty())
			{
				list = item[item.find_first_not_of(' ')] == '\t';
				deps.push_back(dep);
			}
		}
		if (list && !deps.empty())
		{
			addOnce(result.packages, package);
			for (size_t i = 0; i < deps.size(); i++)
				addOnce(result.missing, deps[i]);
		}
		package.clear();
	}
	return result;
}

bool reported(const std::string &output)
{
	return output.find(kReport) != std::string::npos;
}

} // namespace opkgdeps
