/*
 * opkg_system.cpp - the packages the box can not do without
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

#include "opkg_system.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace opkgsystem
{

namespace
{

/* What the packages the box needs start from, by name or by what a package
   provides. Most of an image's names come through what these depend on; those
   of the init system and of the base files are here for an image without the
   boot package group. */
const char * const kRoots[] =
{
	// starting, next to the boot package group
	"base-files", "base-passwd", "busybox", "netbase",
	"systemd", "sysvinit", "initscripts", "modutils-initscripts", "udev", "eudev", "run-postinsts",
	"kernel", "kernel-base", "kernel-devicetree",
	// the program itself
	"neutrino", "neutrino-mp", "virtual/neutrino",
	// fetching a package: opkg, its feeds and the network
	"opkg", "tuxbox-feed-config", "distro-feed-configs", "ifupdown", "init-ifupdown", "busybox-udhcpc"
};

/* The boot package group recommends the drivers of the box, as a kernel need
   not have each of them as a module, and a driver can recommend its firmware. */
const char kBootGroup[] = "packagegroup-core-boot";

bool startsWith(const std::string &name, const std::string &start)
{
	return name.compare(0, start.size(), start) == 0;
}

/* The kernel of a version has it in its name: kernel-image-4.10.12 or
   kernel-4.10.12. A kernel module is no kernel. */
bool isKernel(const std::string &name)
{
	return startsWith(name, "kernel-image")
		|| (startsWith(name, "kernel-") && name.size() > 7 && isdigit((unsigned char)name[7]));
}

bool isRoot(const std::string &name)
{
	for (size_t i = 0; i < sizeof(kRoots) / sizeof(kRoots[0]); i++)
		if (name == kRoots[i])
			return true;
	return isKernel(name);
}

/* All names of a list, those of alternatives included, without versions. */
std::vector<std::string> allNames(const std::string &list)
{
	std::vector<std::string> names;
	std::string name;
	bool in_version = false;

	for (size_t i = 0; i <= list.size(); i++)
	{
		const char c = i < list.size() ? list[i] : ',';
		if (c == ',' || c == '|')
		{
			if (!name.empty())
				names.push_back(name);
			name.clear();
			in_version = false;
		}
		else if (c == '(')
			in_version = true;
		else if (c == ')')
			in_version = false;
		else if (!in_version && !isspace((unsigned char)c))
			name += c;
	}
	return names;
}

/* The words of a value with single blanks between them. */
std::string words(const std::string &value)
{
	std::istringstream in(value);
	std::string ret, word;
	while (in >> word)
		ret += (ret.empty() ? "" : " ") + word;
	return ret;
}

/* Adds the package of a record, given its status line, unless only its record is left. Returns
   false if the record does not name the package and its state. */
bool addRecord(Package package, const std::string &status, std::vector<Package> &installed)
{
	const std::string state = status.substr(status.rfind(' ') + 1);
	if (package.name.empty() || state.empty())
		return false;
	package.half_installed = state != "installed" && state != "unpacked";
	if (state != "not-installed" && state != "config-files")
		installed.push_back(package);
	return true;
}

} // namespace

bool readStatus(const std::string &text, std::vector<Package> &installed)
{
	installed.clear();

	bool complete = true, open = false;
	Package package;
	std::string status, line;
	std::istringstream in(text);
	while (std::getline(in, line))
	{
		/* a line that goes on with the value above starts with a blank, so
		   that its first word is none of the fields */
		const size_t colon = line.find(':');
		if (colon == std::string::npos)
			continue;
		const std::string field = line.substr(0, colon);
		const std::string value = words(line.substr(colon + 1));
		if (field == "Package")
		{
			if (open)
				complete = addRecord(package, status, installed) && complete;
			package = Package();
			package.name = value;
			status.clear();
			open = true;
		}
		else if (field == "Status")
			status = value;
		else if (field == "Depends" || field == "Pre-Depends")
			package.depends += (package.depends.empty() ? "" : ", ") + value;
		else if (field == "Recommends")
			package.recommends = value;
		else if (field == "Provides")
			package.provides = value;
		else if (field == "Auto-Installed")
			package.auto_installed = value == "yes";
		else if (field == "Essential")
			package.essential = value == "yes";
	}
	if (open)
		complete = addRecord(package, status, installed) && complete;
	return complete && !installed.empty();
}

System::System(const std::vector<Package> &packages)
	: pkgs(packages), named(packages.size()), needed(packages.size(), false)
{
	std::vector<size_t> open;
	for (size_t i = 0; i < pkgs.size(); i++)
	{
		std::vector<std::string> names = allNames(pkgs[i].provides);
		names.push_back(pkgs[i].name);
		bool root = pkgs[i].essential;
		for (size_t n = 0; n < names.size(); n++)
		{
			by_name.insert(std::make_pair(names[n], i));
			root = root || isRoot(names[n]);
		}
		if (root)
			open.push_back(i);
	}

	for (size_t i = 0; i < pkgs.size(); i++)
		named[i] = find(pkgs[i].depends + "," + pkgs[i].recommends, i);

	std::vector<bool> drivers(pkgs.size(), false);
	std::vector<size_t> recommended = find(kBootGroup, pkgs.size());
	while (!recommended.empty())
	{
		const size_t i = recommended.back();
		recommended.pop_back();
		if (drivers[i])
			continue;
		drivers[i] = true;
		open.push_back(i);
		const std::vector<size_t> next = find(pkgs[i].recommends, i);
		recommended.insert(recommended.end(), next.begin(), next.end());
	}

	while (!open.empty())
	{
		const size_t i = open.back();
		open.pop_back();
		if (needed[i])
			continue;
		needed[i] = true;
		const std::vector<size_t> next = find(pkgs[i].depends, i);
		open.insert(open.end(), next.begin(), next.end());
	}
}

/* The packages on the box a dependency list names, without the package the
   list is from. One named twice is there twice. */
std::vector<size_t> System::find(const std::string &list, size_t self) const
{
	typedef std::multimap<std::string, size_t>::const_iterator Iterator;
	std::vector<size_t> found;
	const std::vector<std::string> names = allNames(list);
	for (size_t n = 0; n < names.size(); n++)
	{
		const std::pair<Iterator, Iterator> range = by_name.equal_range(names[n]);
		for (Iterator it = range.first; it != range.second; ++it)
			if (it->second != self)
				found.push_back(it->second);
	}
	return found;
}

/* Which packages are gone once these are removed and then, step by step, each
   package that was installed for others only and that no package left names.
   What nothing names even now goes as well if unneeded is set, as with
   opkg-autoremove, else it stays, as with opkg itself. opkg goes one step
   only; to follow all of them can name a package too many, never one too few. */
std::vector<bool> System::gone(const std::vector<std::string> &removed, bool unneeded) const
{
	std::vector<size_t> users(pkgs.size(), 0);
	for (size_t i = 0; i < pkgs.size(); i++)
		for (size_t n = 0; n < named[i].size() && !pkgs[i].half_installed; n++)
			users[named[i][n]]++;

	std::vector<size_t> open;
	for (size_t i = 0; i < pkgs.size(); i++)
		if ((unneeded && pkgs[i].auto_installed && !pkgs[i].essential && users[i] == 0)
			|| std::find(removed.begin(), removed.end(), pkgs[i].name) != removed.end())
			open.push_back(i);

	std::vector<bool> ret(pkgs.size(), false);
	while (!open.empty())
	{
		const size_t i = open.back();
		open.pop_back();
		if (ret[i])
			continue;
		ret[i] = true;
		for (size_t n = 0; n < named[i].size(); n++)
		{
			const size_t other = named[i][n];
			if (!pkgs[i].half_installed)
				users[other]--;
			if (users[other] == 0 && pkgs[other].auto_installed && !pkgs[other].essential)
				open.push_back(other);
		}
	}
	return ret;
}

bool System::needs(const std::string &name) const
{
	for (size_t i = 0; i < pkgs.size(); i++)
		if (needed[i] && pkgs[i].name == name)
			return true;
	return false;
}

std::vector<std::string> System::takenAlong(const std::vector<std::string> &removed) const
{
	const std::vector<bool> now = gone(removed, !hasUnneeded());
	std::vector<std::string> ret;
	for (size_t i = 0; i < pkgs.size(); i++)
		if (needed[i] && now[i]
			&& std::find(removed.begin(), removed.end(), pkgs[i].name) == removed.end())
			ret.push_back(pkgs[i].name);
	return ret;
}

bool System::hasUnneeded() const
{
	const std::vector<bool> now = gone(std::vector<std::string>(), true);
	for (size_t i = 0; i < pkgs.size(); i++)
		if (needed[i] && now[i])
			return true;
	return false;
}

} // namespace opkgsystem
