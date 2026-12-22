/*
 * opkg_categories.h - the categories of the package list and the search in it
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
 * The package lists give each package a section. It is a free text: "net",
 * "network" and "console/network" mean the same, and many a section holds
 * a single package. The package manager therefore offers categories.
 * Sections that mean the same are one category with a name and a
 * description. A section nothing is known about is a category, too, and
 * goes by the name of its first part, "webos" for "webos/services". Which
 * categories there are follows from the packages alone.
 */

#ifndef __opkg_categories_h__
#define __opkg_categories_h__

#include <system/locals.h>

#include <string>
#include <vector>

namespace opkgcategories
{

struct Package
{
	std::string name;
	std::string section; // as the package lists give it, empty if they do not
	std::string description;
	bool installed;
	bool upgradable; // installed, and the feeds have a newer version

	Package() : installed(false), upgradable(false) { }
};

typedef std::vector<Package> Packages;

/* The category of the packages without a section, or with one that says
   as much. */
extern const char kOther[];

/* The category a section belongs to. */
std::string categoryOf(const std::string &section);

/* What the menu tells about a category that has a name. */
struct Known
{
	const char *id;
	neutrino_locale_t name;
	neutrino_locale_t hint;
	const char *icon;
};

/* NULL for a section nothing is known about. */
const Known *known(const std::string &category);

struct Category
{
	std::string id;
	size_t packages;
	size_t installed; // how many of them are
	std::vector<std::string> examples; // the names of a few

	Category() : packages(0), installed(0) { }
};

/* The categories of the packages, ordered by id. Empty if the sections do
   not tell the packages apart, because all fall into one category. */
std::vector<Category> categories(const Packages &packages);

/* What the list shows: every package, those in a state or those of a
   category. */
struct View
{
	enum Kind
	{
		ALL,
		UPGRADABLE,
		INSTALLED, // those with an update among them
		AVAILABLE, // not installed
		CATEGORY
	};

	Kind kind;
	std::string category; // for CATEGORY

	View(Kind k = ALL, const std::string &c = std::string()) : kind(k), category(c) { }
	bool operator==(const View &other) const { return kind == other.kind && category == other.category; }
	bool operator!=(const View &other) const { return !(*this == other); }
};

/* A view as text for the settings, empty for all packages. A text that
   names no view reads as all packages. */
std::string toSetting(const View &view);
View fromSetting(const std::string &text);

/* The view, or all packages if it asks for a category there is none of. */
View usable(const View &view, const std::vector<Category> &categories);

/* The packages a view shows, in the order given. */
Packages select(const Packages &packages, const View &view);

/* The packages that have every word of a text in the name or the
   description, the best hits first: a word that is the name counts most,
   then one the name begins with, one a part of the name begins with, one
   anywhere in the name, and last one in the description. Equal hits keep
   the order given, and so do all packages if there is no word to search
   for. Upper and lower case are the same for the letters of ASCII. */
Packages search(const Packages &packages, const std::string &text);

} // namespace opkgcategories

#endif
