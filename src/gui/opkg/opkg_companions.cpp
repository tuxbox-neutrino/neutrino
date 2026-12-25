/*
 * opkg_companions.cpp - the packages installed and removed along with one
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

#include "opkg_companions.h"

#include <algorithm>
#include <cctype>

namespace opkgcompanions
{

const char kPluginSection[] = "neutrino-plugin";

namespace
{

bool has(const std::vector<std::string> &list, const std::string &name)
{
	return std::find(list.begin(), list.end(), name) != list.end();
}

void add(std::vector<std::string> &list, const std::string &name)
{
	if (!has(list, name))
		list.push_back(name);
}

/* Names the companions so that opkg can fetch each of them. Sets again if
   opkg would leave one of them half installed without --force-reinstall. */
void nameForCommand(std::vector<std::string> &companions, const Lookup &lookup, bool &again)
{
	std::vector<std::string> names;
	for (size_t i = 0; i < companions.size(); i++)
	{
		Package package;
		lookup(companions[i], package);
		if (!package.half_installed)
			names.push_back(companions[i]);
		else if (package.feed_version == package.version)
		{
			names.push_back(companions[i]);
			again = true;
		}
		else if (!package.feed_version.empty())
			names.push_back(companions[i] + "=" + package.feed_version);
	}
	companions.swap(names);
}

} // namespace

std::vector<std::string> plainNames(const std::string &list)
{
	std::vector<std::string> names;
	std::string name;
	bool in_version = false;
	bool alternatives = false;

	for (size_t i = 0; i <= list.size(); i++)
	{
		const char c = i < list.size() ? list[i] : ',';
		if (c == ',')
		{
			if (!name.empty() && !alternatives)
				add(names, name);
			name.clear();
			in_version = false;
			alternatives = false;
		}
		else if (c == '|')
			alternatives = true;
		else if (c == '(')
			in_version = true;
		else if (c == ')')
			in_version = false;
		else if (!in_version && !isspace((unsigned char)c))
			name += c;
	}
	return names;
}

Companions installAlong(const std::string &name, const Lookup &lookup)
{
	Companions along;
	Package package;
	if (!lookup(name, package))
		return along;

	if (package.section == kPluginSection)
	{
		const std::vector<std::string> needed = plainNames(package.depends);
		for (size_t i = 0; i < needed.size(); i++)
		{
			Package other;
			if (needed[i] != name && lookup(needed[i], other)
				&& !other.installed && has(plainNames(other.recommends), name))
				add(along.before, needed[i]);
		}
	}

	/* a plugin a group only recommends, to bring it into the feed, does not
	   depend on the group and stays out */
	const std::vector<std::string> recommended = plainNames(package.recommends);
	for (size_t i = 0; i < recommended.size(); i++)
	{
		Package other;
		if (recommended[i] != name && !has(along.before, recommended[i]) && lookup(recommended[i], other)
			&& !other.installed && other.section == kPluginSection && has(plainNames(other.depends), name))
			add(along.after, recommended[i]);
	}

	along.again = package.half_installed;
	nameForCommand(along.before, lookup, along.again);
	nameForCommand(along.after, lookup, along.again);
	return along;
}

Removal removal(const std::string &name,
	const std::function<Dependents(const std::string &name)> &dependents,
	const std::function<bool(const std::string &name)> &isPlugin)
{
	Removal r;
	std::vector<std::string> removed(1, name);
	std::vector<std::string> recommending, groups;

	/* removed grows while it is walked: each plugin taken along is asked
	   for what needs it in turn */
	for (size_t i = 0; i < removed.size(); i++)
	{
		const Dependents d = dependents(removed[i]);
		if (!d.known && i > 0)
			add(r.blocking, removed[i]);
		for (size_t n = 0; n < d.required.size(); n++)
		{
			const std::string &dependent = d.required[n];
			if (has(removed, dependent))
				continue;
			if (isPlugin(dependent))
			{
				removed.push_back(dependent);
				r.plugins.push_back(dependent);
			}
			else
				add(r.blocking, dependent);
		}
		for (size_t n = 0; n < d.recommending.size(); n++)
			add(recommending, d.recommending[n]);
		for (size_t n = 0; n < d.groups.size(); n++)
			add(groups, d.groups[n]);
	}

	/* a recommender may be one of the removed packages: the package
	   recommends the plugin that needs it; a group is one when it is the
	   package itself */
	for (size_t i = 0; i < recommending.size(); i++)
		if (!has(removed, recommending[i]))
			r.recommending.push_back(recommending[i]);
	for (size_t i = 0; i < groups.size(); i++)
		if (!has(removed, groups[i]))
			r.groups.push_back(groups[i]);
	return r;
}

} // namespace opkgcompanions
