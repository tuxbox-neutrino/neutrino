/*
 * opkg_companions.h - the packages installed and removed along with one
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
 * A package can bring a plugin that works with it: it recommends the
 * plugin, and the plugin depends on it. The images tell opkg not to
 * install recommended packages, so the package manager names such a
 * plugin itself when it installs the package. Every package of that
 * command counts as installed on request, and none goes when another of
 * them is removed. opkg installs the names of a command one after the
 * other, each with what it depends on: a package installed that way counts
 * as a dependency, also when the command names it later. The package a
 * plugin depends on therefore comes before the plugin. Removing the
 * package takes the plugins that need it along, after asking; a package
 * that needs it and is no plugin keeps it.
 */

#ifndef __opkg_companions_h__
#define __opkg_companions_h__

#include <functional>
#include <string>
#include <vector>

namespace opkgcompanions
{

/* The section of the packages that are plugins. */
extern const char kPluginSection[];

/* What the package lists say about a package. The dependency fields are
   lists as opkg gives them: names, each with an optional version
   condition in parentheses, separated by commas, alternatives by '|'. */
struct Package
{
	std::string section;
	std::string depends;
	std::string recommends;
	std::string version;
	std::string feed_version; // the version a feed has, the same one if possible; empty if none has the package
	bool installed;
	bool half_installed; // an install of it broke off

	Package() : installed(false), half_installed(false) { }
};

/* Finds a package by its name; false if the lists do not have it. */
typedef std::function<bool(const std::string &name, Package &package)> Lookup;

/* The package names of a dependency list without version conditions.
   A group of alternatives names no single package and is left out. */
std::vector<std::string> plainNames(const std::string &list);

/* What to install together with a package. */
struct Companions
{
	std::vector<std::string> before; // if it is a plugin: the packages it depends on that recommend it
	std::vector<std::string> after; // the plugins it recommends that depend on it
	bool again; // whether the command needs --force-reinstall

	Companions() : again(false) { }
};

/* The companions of a package that is not installed yet, each in the order
   the lists name them. Only packages the lists have and that are not
   installed count, each once, never the package itself. A command names
   before, then the package, then after.

   An install that breaks off leaves a package half installed. As long as no
   feed has a newer version, opkg then calls it up to date and installs it
   again only with --force-reinstall. With that option, opkg looks for the
   newest version it knows of each package the command names, the half
   installed one included, and installs nothing at all if one of them is in
   no feed. For the package itself that is the error to show, but a companion
   must not hold it up: if no feed has the version it is half installed in,
   it is named with the one a feed has, as name=version, and left out if no
   feed has the package. */
Companions installAlong(const std::string &name, const Lookup &lookup);

/* The installed packages that would keep a package from being removed:
   those that need it, and those that only recommend it. The package groups
   that name it are in groups if they are not to keep it, else among those
   that need it. known is false when opkg could not be asked, as when another
   opkg run held its lock. */
struct Dependents
{
	std::vector<std::string> required;
	std::vector<std::string> recommending;
	std::vector<std::string> groups;
	bool known;

	Dependents() : known(true) { }
};

struct Removal
{
	std::vector<std::string> plugins; // the plugins removed along, in the order found
	std::vector<std::string> blocking; // packages that need one of the removed ones and are no plugins,
	                                   // and plugins taken along whose dependents are not known
	std::vector<std::string> recommending; // packages that recommend one of the removed ones and stay
	std::vector<std::string> groups; // package groups that name one of the removed ones and stay
	std::vector<std::string> needed; // packages the box needs that would go; for the caller to fill in
	std::vector<std::string> along; // packages that go as well, as nothing needs them then; for the caller to fill in

	/* Whether the removal must not be done. */
	bool refused() const { return !blocking.empty() || !needed.empty(); }

	/* Whether opkg refuses without --force-depends. It takes a
	   recommendation for a need, a package group for any other package, and
	   looks at each package of a command as if the others stayed. */
	bool forced() const { return !plugins.empty() || !recommending.empty() || !groups.empty(); }

	/* Whether a question about it names the same packages. */
	bool sameQuestion(const Removal &other) const
	{
		return plugins == other.plugins && recommending == other.recommending && groups == other.groups
			&& along == other.along;
	}
};

/* What removing a package takes along. A plugin that needs it goes with
   it, and so does a plugin that needs such a plugin. dependents is asked
   once for the package and once for each plugin taken along. A plugin
   whose dependents are not known blocks: the plugins go with an option
   that keeps opkg from checking them itself. A command names the plugins
   last found first, then the package. */
Removal removal(const std::string &name,
	const std::function<Dependents(const std::string &name)> &dependents,
	const std::function<bool(const std::string &name)> &isPlugin);

} // namespace opkgcompanions

#endif
