/*
 * test_opkgcategories.cpp - tests for the categories of the package list and
 * the search in it
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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
 * The sections are those the feeds and the recipes of the images use. The
 * package lists are small and stand in the case that needs them.
 */

#include "support/catch.hpp"

#include <set>
#include <string>
#include <vector>

#include <gui/opkg/opkg_categories.h>

using namespace opkgcategories;

namespace
{

typedef std::vector<std::string> Names;

enum State { AVAILABLE, INSTALLED, UPGRADABLE };

Package package(const std::string &name, const std::string &section, State state = AVAILABLE,
	const std::string &description = std::string())
{
	Package p;
	p.name = name;
	p.section = section;
	p.description = description;
	p.installed = state != AVAILABLE;
	p.upgradable = state == UPGRADABLE;
	return p;
}

Names names(const Packages &packages)
{
	Names list;
	for (size_t i = 0; i < packages.size(); i++)
		list.push_back(packages[i].name);
	return list;
}

Names ids(const std::vector<Category> &categories)
{
	Names list;
	for (size_t i = 0; i < categories.size(); i++)
		list.push_back(categories[i].id);
	return list;
}

Packages someOfEach()
{
	Packages p;
	p.push_back(package("curl", "console/network", INSTALLED));
	p.push_back(package("mc", "console/utils"));
	p.push_back(package("openvpn", "net", UPGRADABLE));
	p.push_back(package("samba", "network"));
	p.push_back(package("tuxcom", "neutrino-plugin", INSTALLED));
	return p;
}

} // namespace

TEST_CASE("sections that mean the same are one category", "[opkgcategories]")
{
	CHECK(categoryOf("net") == "network");
	CHECK(categoryOf("network") == "network");
	CHECK(categoryOf("networking") == "network");
	CHECK(categoryOf("net/misc") == "network");
	CHECK(categoryOf("console/network") == "network");

	CHECK(categoryOf("utils") == "utils");
	CHECK(categoryOf("console/utils") == "utils");
	CHECK(categoryOf("console/tools") == "utils");
	CHECK(categoryOf("base/utils") == "utils");
	CHECK(categoryOf("base utils") == "utils");

	CHECK(categoryOf("base") == "system");
	CHECK(categoryOf("base/shell") == "system");
	CHECK(categoryOf("Applications/System") == "system");
	CHECK(categoryOf("System Environment/Base") == "system");

	CHECK(categoryOf("neutrino-plugin") == "plugins");
	CHECK(categoryOf("fonts") == "fonts");
	CHECK(categoryOf("base/fonts") == "fonts");
	CHECK(categoryOf("multimedia") == "multimedia");
	CHECK(categoryOf("console/multimedia") == "multimedia");
	CHECK(categoryOf("themes") == "themes");
	CHECK(categoryOf("optional") == "optional");
	CHECK(categoryOf("games") == "games");
	CHECK(categoryOf("doc") == "doc");
}

TEST_CASE("the first part of a section that says what a package is decides", "[opkgcategories]")
{
	// a library for the network is a library
	CHECK(categoryOf("libs") == "libs");
	CHECK(categoryOf("libs/network") == "libs");
	CHECK(categoryOf("libs/multimedia") == "libs");
	CHECK(categoryOf("System Environment/Libraries") == "libs");
	CHECK(categoryOf("devel/python") == "devel");
	CHECK(categoryOf("development/libraries") == "devel");
	CHECK(categoryOf("kernel/modules") == "kernel");
	CHECK(categoryOf("x11") == "x11");
	CHECK(categoryOf("x11/libs") == "x11");
	CHECK(categoryOf("x11/gnome/libs") == "x11");

	// where a program runs says nothing yet; it counts when nothing follows that says more
	CHECK(categoryOf("console") == "utils");
	CHECK(categoryOf("console/tests") == "utils");
	CHECK(categoryOf("system/servers") == "system");
}

TEST_CASE("a section nothing is known about is a category by its first part", "[opkgcategories]")
{
	CHECK(categoryOf("security") == "security");
	CHECK(categoryOf("go") == "go");
	CHECK(categoryOf("webos/services") == "webos");
	CHECK(categoryOf("webos/utils") == "webos");
	CHECK(categoryOf("User Interface/X") == "user interface");
	CHECK(categoryOf("applications") == "applications");
	CHECK(categoryOf("applications/text") == "applications");
	CHECK(known("security") == NULL);
	CHECK(known("") == NULL);
}

TEST_CASE("case and blanks around a section do not matter", "[opkgcategories]")
{
	CHECK(categoryOf("  Network ") == "network");
	CHECK(categoryOf("Console / Utils") == "utils");
	CHECK(categoryOf("Security\t") == "security");
	CHECK(categoryOf("/net/") == "network");
}

TEST_CASE("a package without a section goes with the others", "[opkgcategories]")
{
	CHECK(categoryOf("") == kOther);
	CHECK(categoryOf("   ") == kOther);
	CHECK(categoryOf("/") == kOther);
	CHECK(categoryOf("misc") == kOther);
}

TEST_CASE("every known category has a name, a description and an icon", "[opkgcategories]")
{
	const char *sections[] = { "neutrino-plugin", "base", "net", "utils", "libs", "devel", "multimedia",
		"optional", "kernel", "themes", "fonts", "x11", "games", "doc", "misc" };
	std::set<int> texts;
	const size_t count = sizeof(sections) / sizeof(sections[0]);
	for (size_t i = 0; i < count; i++)
	{
		const std::string id = categoryOf(sections[i]);
		INFO(sections[i] << " -> " << id);
		const Known *k = known(id);
		REQUIRE(k != NULL);
		CHECK(id == k->id);
		CHECK(k->name != NONEXISTANT_LOCALE);
		CHECK(k->hint != NONEXISTANT_LOCALE);
		CHECK(k->icon != NULL);
		texts.insert(k->name);
		texts.insert(k->hint);
	}
	// and none shares a text with another
	CHECK(texts.size() == 2 * count);
}

TEST_CASE("the categories come from the packages there are", "[opkgcategories]")
{
	const std::vector<Category> list = categories(someOfEach());
	REQUIRE(ids(list) == (Names{ "network", "plugins", "utils" }));

	CHECK(list[0].packages == 3);
	CHECK(list[0].installed == 2);
	CHECK(list[0].examples == (Names{ "curl", "openvpn", "samba" }));
	CHECK(list[1].packages == 1);
	CHECK(list[1].installed == 1);
	CHECK(list[2].packages == 1);
	CHECK(list[2].installed == 0);
}

TEST_CASE("an unknown section is listed under its own name", "[opkgcategories]")
{
	Packages p = someOfEach();
	p.push_back(package("nmap", "security"));
	CHECK(ids(categories(p)) == (Names{ "network", "plugins", "security", "utils" }));
}

TEST_CASE("packages that differ in nothing have no categories", "[opkgcategories]")
{
	CHECK(categories(Packages()).empty());

	// no feed read: the installed packages carry no section
	Packages none;
	none.push_back(package("a", "", INSTALLED));
	none.push_back(package("b", "", INSTALLED));
	CHECK(categories(none).empty());

	// one section for all tells nothing either
	Packages one;
	one.push_back(package("a", "base", INSTALLED));
	one.push_back(package("b", "base"));
	CHECK(categories(one).empty());

	// two sections that mean the same are still one
	one.push_back(package("c", "base/shell"));
	CHECK(categories(one).empty());

	// a package without a section beside others counts as a category
	one.push_back(package("d", ""));
	CHECK(ids(categories(one)) == (Names{ "other", "system" }));
}

TEST_CASE("the examples name whole packages before parts of them", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("avahi-daemon", "network"));
	p.push_back(package("avahi-utils", "network"));
	p.push_back(package("curl", "network"));
	p.push_back(package("dropbear-extra", "network"));
	p.push_back(package("nmap", "network"));
	p.push_back(package("openvpn", "network"));
	p.push_back(package("wget", "network"));
	p.push_back(package("mc", "utils"));
	const std::vector<Category> list = categories(p);
	REQUIRE(list.size() == 2);
	CHECK(list[0].examples == (Names{ "curl", "nmap", "openvpn", "wget" }));

	// parts fill up what is left, in the order of the list
	Packages q;
	q.push_back(package("avahi-daemon", "network"));
	q.push_back(package("avahi-utils", "network"));
	q.push_back(package("curl", "network"));
	q.push_back(package("mc", "utils"));
	CHECK(categories(q)[0].examples == (Names{ "curl", "avahi-daemon", "avahi-utils" }));
}

TEST_CASE("a view shows its packages", "[opkgcategories]")
{
	const Packages p = someOfEach();
	CHECK(names(select(p, View())) == (Names{ "curl", "mc", "openvpn", "samba", "tuxcom" }));
	CHECK(names(select(p, View(View::UPGRADABLE))) == (Names{ "openvpn" }));
	// a package with an update is an installed one
	CHECK(names(select(p, View(View::INSTALLED))) == (Names{ "curl", "openvpn", "tuxcom" }));
	CHECK(names(select(p, View(View::AVAILABLE))) == (Names{ "mc", "samba" }));
	CHECK(names(select(p, View(View::CATEGORY, "network"))) == (Names{ "curl", "openvpn", "samba" }));
	CHECK(names(select(p, View(View::CATEGORY, "games"))).empty());
	CHECK(names(select(Packages(), View())).empty());
}

TEST_CASE("a view survives in the settings", "[opkgcategories]")
{
	const View views[] = { View(), View(View::UPGRADABLE), View(View::INSTALLED), View(View::AVAILABLE),
		View(View::CATEGORY, "network"), View(View::CATEGORY, "user interface"),
		// a section may be called like a state
		View(View::CATEGORY, "installed"), View(View::CATEGORY, "status:installed") };
	std::set<std::string> texts;
	for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++)
	{
		const std::string text = toSetting(views[i]);
		INFO("'" << text << "'");
		CHECK(fromSetting(text) == views[i]);
		CHECK(texts.insert(text).second);
	}
	CHECK(toSetting(View()) == "");
	CHECK(toSetting(View(View::INSTALLED)) == "status:installed");
	CHECK(toSetting(View(View::CATEGORY, "network")) == "section:network");
}

TEST_CASE("a setting that names no view shows all packages", "[opkgcategories]")
{
	CHECK(fromSetting("") == View());
	CHECK(fromSetting("status:") == View());
	CHECK(fromSetting("status:broken") == View());
	CHECK(fromSetting("section:") == View());
	CHECK(fromSetting("network") == View());
}

TEST_CASE("a view whose category is gone gives way to all packages", "[opkgcategories]")
{
	const Packages p = someOfEach();
	const std::vector<Category> list = categories(p);
	CHECK(usable(View(View::CATEGORY, "network"), list) == View(View::CATEGORY, "network"));
	CHECK(usable(View(View::CATEGORY, "games"), list) == View());
	// without any categories, too
	CHECK(usable(View(View::CATEGORY, "network"), std::vector<Category>()) == View());
	// a state can be asked for at any time, also when no package is in it
	CHECK(usable(View(View::UPGRADABLE), std::vector<Category>()) == View(View::UPGRADABLE));
	CHECK(usable(View(), list) == View());
}

TEST_CASE("the search finds a package by name and by description", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("mc", "console/utils", INSTALLED, "Midnight Commander is a file manager"));
	p.push_back(package("samba", "network", AVAILABLE, "Shares files with Windows"));
	p.push_back(package("tuxcom", "neutrino-plugin", AVAILABLE, "Commander for the remote control"));

	CHECK(names(search(p, "samba")) == (Names{ "samba" }));
	CHECK(names(search(p, "file")) == (Names{ "mc", "samba" }));
	// installed or not
	CHECK(names(search(p, "commander")) == (Names{ "mc", "tuxcom" }));
	CHECK(names(search(p, "xyz")).empty());
}

TEST_CASE("the search does not tell upper from lower case", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("libSDL", "libs", AVAILABLE, "Simple DirectMedia Layer"));
	CHECK(names(search(p, "LIBsdl")) == (Names{ "libSDL" }));
	CHECK(names(search(p, "directmedia")) == (Names{ "libSDL" }));
}

TEST_CASE("every word of a search has to fit", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("plugin-lua-weather", "neutrino-plugin", AVAILABLE, "Shows the forecast"));
	p.push_back(package("plugin-tuxwetter", "neutrino-plugin", AVAILABLE, "Shows the weather forecast"));
	CHECK(names(search(p, "weather forecast")) == (Names{ "plugin-lua-weather", "plugin-tuxwetter" }));
	CHECK(names(search(p, "forecast  lua ")) == (Names{ "plugin-lua-weather" }));
	CHECK(names(search(p, "lua xyz")).empty());
}

TEST_CASE("a search for nothing leaves the view as it is", "[opkgcategories]")
{
	const Packages p = someOfEach();
	CHECK(names(select(search(p, ""), View(View::AVAILABLE))) == (Names{ "mc", "samba" }));
	CHECK(names(select(search(p, "  \t "), View(View::AVAILABLE))) == (Names{ "mc", "samba" }));
}

TEST_CASE("the best hits of a search come first", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("busybox", "base", INSTALLED, "Tiny versions of tools as vi"));
	p.push_back(package("libvi", "libs"));
	p.push_back(package("neutrino-vi", "neutrino-plugin"));
	p.push_back(package("video", "multimedia"));
	p.push_back(package("vi", "console/utils"));
	// the name itself, one that begins with it, one with a part that does, one that has it, the description
	CHECK(names(search(p, "vi")) == (Names{ "vi", "video", "neutrino-vi", "libvi", "busybox" }));
}

TEST_CASE("a word counts by the best place it has in a name", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("libvi", "libs"));
	p.push_back(package("xvi-vi", "console/utils"));
	CHECK(names(search(p, "vi")) == (Names{ "xvi-vi", "libvi" }));
}

TEST_CASE("hits that fit equally well keep their order", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("samba-client", "network"));
	p.push_back(package("samba-common", "network", INSTALLED));
	p.push_back(package("samba-server", "network"));
	CHECK(names(search(p, "samba")) == (Names{ "samba-client", "samba-common", "samba-server" }));
}

TEST_CASE("a hit in the name counts more than one in the description for each word", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("a-weather", "neutrino-plugin", AVAILABLE, "written in lua"));
	p.push_back(package("b-lua-weather", "neutrino-plugin", AVAILABLE, ""));
	CHECK(names(search(p, "lua weather")) == (Names{ "b-lua-weather", "a-weather" }));
}

TEST_CASE("a view narrows a search", "[opkgcategories]")
{
	Packages p;
	p.push_back(package("samba-client", "network", INSTALLED));
	p.push_back(package("samba-plugin", "neutrino-plugin"));
	p.push_back(package("samba-server", "network"));
	CHECK(names(select(search(p, "samba"), View(View::INSTALLED))) == (Names{ "samba-client" }));
	CHECK(names(select(search(p, "samba"), View(View::AVAILABLE))) == (Names{ "samba-plugin", "samba-server" }));
	CHECK(names(select(search(p, "samba"), View(View::CATEGORY, "network"))) == (Names{ "samba-client", "samba-server" }));
}
