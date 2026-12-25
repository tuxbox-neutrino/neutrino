/*
 * opkg_system.h - the packages the box can not do without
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
 *
 * The expert mode of the package manager offers to remove any package but
 * those a box needs to start, to show Neutrino and to fetch a package again
 * over a cable, or without one while wireless is on. A few names stand for
 * them, and everything these depend on counts too.
 * The names are those of the images built with OpenEmbedded; one that a box
 * does not have makes no difference.
 *
 * Refusing to remove these packages is not enough. Removing a package also
 * removes the packages opkg installed for it alone, and an image can hold
 * Neutrino itself only through a package group: such a group has to stay
 * as well.
 */

#ifndef __opkg_system_h__
#define __opkg_system_h__

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace opkgsystem
{

/* What the record of a package on the box says. The lists are as opkg gives
   them: names, each with an optional version condition in parentheses,
   separated by commas, alternatives by '|'. */
struct Package
{
	std::string name;
	std::string depends;
	std::string recommends;
	std::string provides;
	bool auto_installed; // only because another package needed it
	bool essential;
	bool half_installed; // opkg asks nothing of what it needs
	unsigned long installed_size; // the space its files take up, 0 if the record does not say
	bool no_files; // it is a package group, there only to name others; readFileLists() tells

	Package() : auto_installed(false), essential(false), half_installed(false), installed_size(0), no_files(false) { }
};

/* Reads the packages on the box from the text of opkg's status file. The
   commands of opkg do not tell which package was installed for others only.
   Returns false if there is none or a record is not complete. */
bool readStatus(const std::string &text, std::vector<Package> &installed);

/* Finds the packages without files among those read by readStatus(). info is
   the directory where opkg keeps a list of the files of each package. A list
   can also be empty because the box lost it when its power went, so a package
   that takes up space has files whatever its list says. The record of one that
   has only links does not tell: with its list emptied it passes for a package
   group. One that has only scripts always does. */
void readFileLists(const std::string &info, std::vector<Package> &installed);

/* The kernel modules that drive the devices of the wireless interfaces that
   are on: at least one name for each interface, an empty one where the kernel
   names no module. For a USB stick that of USB itself can be among them, and
   that of anything else the stick can do, such as Bluetooth. An interface is
   on even while it finds no network. */
std::vector<std::string> readWireless(const std::string &net = "/sys/class/net");

class System
{
	public:
		/* Takes the packages on the box, each once, and what readWireless()
		   found; without that, wireless counts as off. */
		explicit System(const std::vector<Package> &packages,
			const std::vector<std::string> &wireless = std::vector<std::string>());

		/* Whether the box needs the package. */
		bool needs(const std::string &name) const;

		/* The packages the box needs that would go when these are removed,
		   because nothing that stays names them. All packages nothing needs
		   count as removed afterwards, unless hasUnneeded() says that this
		   must not be done. The removed packages themselves are not among
		   the ones returned. */
		std::vector<std::string> takenAlong(const std::vector<std::string> &removed) const;

		/* All packages that would go then, by the same rules, needed by the
		   box or not, sorted by name. That can be a package too many, never
		   one too few: opkg itself goes one step only, and not every image
		   has opkg-autoremove, which goes on from there. */
		std::vector<std::string> unneededAfter(const std::vector<std::string> &removed) const;

		/* All packages the box needs that would go then, the removed ones
		   among them, sorted by name. */
		std::vector<std::string> neededLost(const std::vector<std::string> &removed) const;

		/* Takes the package groups out of the names of the packages that need
		   some package, and returns them. A group works without what it names,
		   but a package that needs the group, directly or through others, may
		   not: each such package joins the names. */
		std::vector<std::string> takeOutGroups(std::vector<std::string> &needing) const;

		/* Whether the box needs a package that counts as installed for others
		   only and that nothing names any more. Removing all packages nothing
		   needs would remove it. */
		bool hasUnneeded() const;

	private:
		std::vector<Package> pkgs;
		std::multimap<std::string, size_t> by_name; // by name and by what they provide
		std::vector<std::vector<size_t> > named; // the packages each one depends on or recommends
		std::vector<bool> needed;

		std::vector<size_t> find(const std::string &list, size_t self) const;
		std::vector<bool> gone(const std::vector<std::string> &removed, bool unneeded) const;
};

} // namespace opkgsystem

#endif
