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
#include <cstdlib>
#include <fstream>
#include <sstream>

#include <glob.h>
#include <limits.h>
#include <net/if.h>
#include <sys/stat.h>
#include <unistd.h>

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
	"kernel", "kernel-devicetree",
	// loads the drivers for picture and tuners on some boxes; no driver depends on it, and it takes
	// their names off the list the init system reads
	"tuxbox-dvb-force-load",
	// the program itself
	"neutrino", "neutrino-mp", "virtual/neutrino",
	// fetching a package: opkg, its feeds, the certificates for a feed with https, which the library that
	// asks for them only recommends, and the network over a cable
	"opkg", "tuxbox-feed-config", "distro-feed-configs", "ca-certificates",
	"ifupdown", "init-ifupdown", "busybox-udhcpc"
};

/* The boot package group recommends the drivers of the box, as a kernel need
   not have each of them as a module, and a driver can recommend its firmware. */
const char kBootGroup[] = "packagegroup-core-boot";

/* Depends on what an image lists for installation. It has one file, the list
   of the packages that left the image, and is a package group all the same. */
const char kImageGroup[] = "tuxbox-image-content";

bool isGroup(const Package &package)
{
	return package.no_files || package.name == kImageGroup;
}

bool startsWith(const std::string &name, const std::string &start)
{
	return name.compare(0, start.size(), start) == 0;
}

/* The package of the kernel can have a version or the kind of its file in its
   name: kernel-image-4.10.12 or kernel-image-zimage. kernel-base, which some
   builds name kernel-4.10.12, has no kernel, only lists of the modules. The
   package of each driver depends on it, so that a box without a package of
   its kernel gets it with the first driver and can lose it with the last. */
bool isRoot(const std::string &name)
{
	for (size_t i = 0; i < sizeof(kRoots) / sizeof(kRoots[0]); i++)
		if (name == kRoots[i])
			return true;
	return startsWith(name, "kernel-image");
}

/* What fetching a package without a cable takes, given the modules that drive
   the wireless devices. The package of a driver has the version of the kernel
   in its name and provides the name without it: that of the module, in small
   letters and with '-' for '_'. The names of the firmware packages do not tell
   the driver, so each of them counts. The scripts that bring an interface up
   and down end wpa_supplicant with wpa_cli, which has a package of its own. */
bool isWirelessRoot(const std::string &name, const std::vector<std::string> &wireless)
{
	for (size_t i = 0; i < wireless.size(); i++)
	{
		std::string driver = "kernel-module-" + wireless[i];
		for (size_t c = 0; c < driver.size(); c++)
			driver[c] = driver[c] == '_' ? '-' : tolower((unsigned char)driver[c]);
		if (name == driver)
			return true;
	}
	return !wireless.empty()
		&& (name == "wpa-supplicant" || name == "wpa-supplicant-cli" || startsWith(name, "linux-firmware"));
}

/* The paths that match a pattern. */
std::vector<std::string> matches(const std::string &pattern)
{
	std::vector<std::string> paths;
	glob_t found;
	if (glob(pattern.c_str(), 0, NULL, &found) == 0)
		paths.assign(found.gl_pathv, found.gl_pathv + found.gl_pathc);
	globfree(&found);
	return paths;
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
		else if (field == "Installed-Size")
			package.installed_size = strtoul(value.c_str(), NULL, 10);
	}
	if (open)
		complete = addRecord(package, status, installed) && complete;
	return complete && !installed.empty();
}

void readFileLists(const std::string &info, std::vector<Package> &installed)
{
	for (size_t i = 0; i < installed.size(); i++)
	{
		struct stat list;
		installed[i].no_files = installed[i].installed_size == 0
			&& stat((info + "/" + installed[i].name + ".list").c_str(), &list) == 0
			&& list.st_size == 0;
	}
}

std::vector<std::string> readWireless(const std::string &net)
{
	std::vector<std::string> modules;
	const std::vector<std::string> wireless = matches(net + "/*/wireless");
	for (size_t i = 0; i < wireless.size(); i++)
	{
		const std::string path = wireless[i].substr(0, wireless[i].rfind('/'));
		std::ifstream file((path + "/flags").c_str());
		unsigned int flags = 0;
		if (!(file >> std::hex >> flags) || !(flags & IFF_UP))
			continue;

		/* The driver of a USB stick is bound to a part of the stick, but the
		   network interface can belong to the stick as a whole. */
		std::vector<std::string> bound = matches(path + "/device/*/driver");
		bound.push_back(path + "/device/driver");
		for (size_t b = 0; b < bound.size(); b++)
		{
			char target[PATH_MAX];
			const ssize_t length = readlink((bound[b] + "/module").c_str(), target, sizeof(target));
			const std::string module(target, length > 0 ? length : 0);
			modules.push_back(module.substr(module.rfind('/') + 1));
		}
	}
	return modules;
}

System::System(const std::vector<Package> &packages, const std::vector<std::string> &wireless)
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
			root = root || isRoot(names[n]) || isWirelessRoot(names[n], wireless);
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
	const std::vector<std::string> all = unneededAfter(removed);
	std::vector<std::string> ret;
	for (size_t i = 0; i < all.size(); i++)
		if (needs(all[i]))
			ret.push_back(all[i]);
	return ret;
}

std::vector<std::string> System::unneededAfter(const std::vector<std::string> &removed) const
{
	const std::vector<bool> now = gone(removed, !hasUnneeded());
	std::vector<std::string> ret;
	for (size_t i = 0; i < pkgs.size(); i++)
		if (now[i] && std::find(removed.begin(), removed.end(), pkgs[i].name) == removed.end())
			ret.push_back(pkgs[i].name);
	std::sort(ret.begin(), ret.end());
	return ret;
}

std::vector<std::string> System::neededLost(const std::vector<std::string> &removed) const
{
	std::vector<std::string> ret = takenAlong(removed);
	for (size_t i = 0; i < removed.size(); i++)
		if (needs(removed[i]))
			ret.push_back(removed[i]);
	std::sort(ret.begin(), ret.end());
	return ret;
}

std::vector<std::string> System::takeOutGroups(std::vector<std::string> &needing) const
{
	std::vector<std::string> groups, others;
	std::vector<bool> seen(pkgs.size(), false);
	std::vector<size_t> open;
	for (size_t n = 0; n < needing.size(); n++)
	{
		size_t i = 0;
		while (i < pkgs.size() && (pkgs[i].name != needing[n] || !isGroup(pkgs[i])))
			i++;
		(i < pkgs.size() ? groups : others).push_back(needing[n]);
		if (i < pkgs.size())
			open.push_back(i);
	}

	/* from the groups to what needs them, through further groups */
	std::vector<std::vector<size_t> > users(pkgs.size());
	for (size_t i = 0; i < pkgs.size(); i++)
	{
		if (pkgs[i].half_installed)
			continue;
		const std::vector<size_t> needs = find(pkgs[i].depends, i);
		for (size_t n = 0; n < needs.size(); n++)
			users[needs[n]].push_back(i);
	}
	while (!open.empty())
	{
		const size_t i = open.back();
		open.pop_back();
		if (seen[i])
			continue;
		seen[i] = true;
		if (isGroup(pkgs[i]))
			open.insert(open.end(), users[i].begin(), users[i].end());
		else if (std::find(others.begin(), others.end(), pkgs[i].name) == others.end())
			others.push_back(pkgs[i].name);
	}
	needing.swap(others);
	return groups;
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
