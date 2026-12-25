/*
 * test_opkgcompanions.cpp - tests for the packages installed and removed
 * along with one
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
 * The package lists stand in a map, the dependents opkg names in another;
 * the cases name the packages after their part: a host that recommends its
 * plugin, the plugin that depends on the host.
 */

#include "support/catch.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <gui/opkg/opkg_companions.h>

namespace
{

typedef std::vector<std::string> Names;
typedef std::map<std::string, opkgcompanions::Package> Lists;

opkgcompanions::Package package(const std::string &section, const std::string &depends,
	const std::string &recommends, bool installed)
{
	opkgcompanions::Package p;
	p.section = section;
	p.depends = depends;
	p.recommends = recommends;
	p.installed = installed;
	return p;
}

opkgcompanions::Lookup lookupIn(const Lists &lists)
{
	return [&lists](const std::string &name, opkgcompanions::Package &p)
	{
		Lists::const_iterator it = lists.find(name);
		if (it == lists.end())
			return false;
		p = it->second;
		return true;
	};
}

const std::string kPlugin = opkgcompanions::kPluginSection;

/* A host with its theme and its plugin, none of them installed. */
Lists hostLists()
{
	Lists lists;
	lists["host"] = package("optional", "perl, host-group", "host-theme, host-plugin", false);
	lists["host-theme"] = package("base", "perl", "", false);
	lists["host-group"] = package("base", "host-theme", "", false);
	lists["host-plugin"] = package(kPlugin, "host, plugin-shared-files", "", false);
	lists["plugin-shared-files"] = package(kPlugin, "", "", false);
	return lists;
}

/* An install of the package broke off; feed is the version a feed has, empty
   if none has the package. */
void breakOff(opkgcompanions::Package &p, const std::string &version, const std::string &feed)
{
	p.half_installed = true;
	p.version = version;
	p.feed_version = feed;
}

typedef std::map<std::string, opkgcompanions::Dependents> DependentsMap;

struct Asked
{
	const DependentsMap &dependents;
	Names asked;

	explicit Asked(const DependentsMap &d) : dependents(d) { }

	opkgcompanions::Dependents operator()(const std::string &name)
	{
		asked.push_back(name);
		DependentsMap::const_iterator it = dependents.find(name);
		return it == dependents.end() ? opkgcompanions::Dependents() : it->second;
	}
};

opkgcompanions::Dependents dependents(const Names &required, const Names &recommending)
{
	opkgcompanions::Dependents d;
	d.required = required;
	d.recommending = recommending;
	return d;
}

opkgcompanions::Removal removalOf(const std::string &name, Asked &asked, const Names &plugins)
{
	return opkgcompanions::removal(name,
		[&asked](const std::string &n) { return asked(n); },
		[&plugins](const std::string &n) { return std::find(plugins.begin(), plugins.end(), n) != plugins.end(); });
}

} // namespace

TEST_CASE("a dependency list gives its plain names without versions", "[gui][opkgcompanions]")
{
	CHECK(opkgcompanions::plainNames("") == Names{});
	CHECK(opkgcompanions::plainNames("a") == Names{"a"});
	CHECK(opkgcompanions::plainNames("a (>= 1.2), b,c (= 3)") == Names{"a", "b", "c"});
	CHECK(opkgcompanions::plainNames(" a ,a, b ") == Names{"a", "b"});
}

TEST_CASE("a group of alternatives names no package", "[gui][opkgcompanions]")
{
	CHECK(opkgcompanions::plainNames("a | b") == Names{});
	CHECK(opkgcompanions::plainNames("x, a (>= 1) | b, y") == Names{"x", "y"});
}

TEST_CASE("a host brings the plugin it recommends and nothing else it recommends", "[gui][opkgcompanions]")
{
	const Lists lists = hostLists();
	const opkgcompanions::Companions along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK(along.before.empty());
	CHECK(along.after == Names{"host-plugin"});
}

TEST_CASE("a plugin brings the host that recommends it, ahead of itself", "[gui][opkgcompanions]")
{
	const Lists lists = hostLists();
	const opkgcompanions::Companions along = opkgcompanions::installAlong("host-plugin", lookupIn(lists));
	CHECK(along.before == Names{"host"});
	CHECK(along.after.empty());
}

TEST_CASE("what is installed already does not come along", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["host-plugin"].installed = true;
	CHECK(opkgcompanions::installAlong("host", lookupIn(lists)).after.empty());

	lists = hostLists();
	lists["host"].installed = true;
	CHECK(opkgcompanions::installAlong("host-plugin", lookupIn(lists)).before.empty());
}

TEST_CASE("a package the lists do not have brings nothing", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists.erase("host-plugin");
	CHECK(opkgcompanions::installAlong("host", lookupIn(lists)).after.empty());

	const opkgcompanions::Companions along = opkgcompanions::installAlong("unknown", lookupIn(lists));
	CHECK(along.before.empty());
	CHECK(along.after.empty());
}

TEST_CASE("a plugin does not bring a package it needs that does not recommend it", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["host"].recommends = "host-theme";
	CHECK(opkgcompanions::installAlong("host-plugin", lookupIn(lists)).before.empty());
}

TEST_CASE("a group does not bring the plugins it only recommends", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["plugin-group"] = package("base", "", "host-plugin, lone-plugin", false);
	lists["lone-plugin"] = package(kPlugin, "plugin-shared-files", "", false);
	const opkgcompanions::Companions along = opkgcompanions::installAlong("plugin-group", lookupIn(lists));
	CHECK(along.before.empty());
	CHECK(along.after.empty());
}

TEST_CASE("a plugin also brings the plugins it recommends that depend on it", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["host-plugin"].recommends = "addon-plugin, lone-plugin, host";
	lists["addon-plugin"] = package(kPlugin, "host-plugin (>= 1)", "", false);
	lists["lone-plugin"] = package(kPlugin, "", "", false);
	const opkgcompanions::Companions along = opkgcompanions::installAlong("host-plugin", lookupIn(lists));
	CHECK(along.before == Names{"host"});
	CHECK(along.after == Names{"addon-plugin"});
}

TEST_CASE("a package that is no plugin does not bring what recommends it", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["host-theme"].depends = "host";
	const opkgcompanions::Companions along = opkgcompanions::installAlong("host-theme", lookupIn(lists));
	CHECK(along.before.empty());
	CHECK(along.after.empty());
}

TEST_CASE("a plugin among alternatives or the package itself is not named", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["host"].recommends = "host-plugin | other-plugin, host";
	lists["host"].depends = "host";
	lists["host"].section = kPlugin;
	lists["other-plugin"] = package(kPlugin, "host", "", false);
	const opkgcompanions::Companions along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK(along.before.empty());
	CHECK(along.after.empty());
}

TEST_CASE("opkg is told to install again only what is half installed", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	CHECK_FALSE(opkgcompanions::installAlong("host", lookupIn(lists)).again);
	CHECK_FALSE(opkgcompanions::installAlong("unknown", lookupIn(lists)).again);

	// a package of the lists that is not in the command
	breakOff(lists["host-theme"], "1.0", "1.0");
	CHECK_FALSE(opkgcompanions::installAlong("host", lookupIn(lists)).again);

	breakOff(lists["host"], "1.0", "1.0");
	const opkgcompanions::Companions along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK(along.again);
	CHECK(along.after == Names{"host-plugin"});
}

TEST_CASE("a half installed package is tried again whatever the feeds have", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	breakOff(lists["host"], "1.0", "1.1");
	CHECK(opkgcompanions::installAlong("host", lookupIn(lists)).again);

	// opkg then tells that it can not be fetched
	breakOff(lists["host"], "1.0", "");
	CHECK(opkgcompanions::installAlong("host", lookupIn(lists)).again);
}

TEST_CASE("a half installed companion a feed has is installed again", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	breakOff(lists["host-plugin"], "1.0", "1.0");
	opkgcompanions::Companions along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK(along.again);
	CHECK(along.after == Names{"host-plugin"});

	lists = hostLists();
	breakOff(lists["host"], "1.0", "1.0");
	along = opkgcompanions::installAlong("host-plugin", lookupIn(lists));
	CHECK(along.again);
	CHECK(along.before == Names{"host"});
}

TEST_CASE("a half installed companion comes in the version of the feed if that is another one", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	breakOff(lists["host-plugin"], "1.0", "1.1");
	opkgcompanions::Companions along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK_FALSE(along.again);
	CHECK(along.after == Names{"host-plugin=1.1"});

	lists = hostLists();
	breakOff(lists["host"], "1.1", "1.0");
	along = opkgcompanions::installAlong("host-plugin", lookupIn(lists));
	CHECK_FALSE(along.again);
	CHECK(along.before == Names{"host=1.0"});
}

TEST_CASE("a half installed companion no feed has stays out and holds nothing up", "[gui][opkgcompanions]")
{
	Lists lists = hostLists();
	lists["host"].recommends = "gone-plugin, old-plugin, host-plugin, new-plugin, lost-plugin";
	lists["gone-plugin"] = package(kPlugin, "host", "", false);
	lists["old-plugin"] = package(kPlugin, "host", "", false);
	lists["new-plugin"] = package(kPlugin, "host", "", false);
	lists["lost-plugin"] = package(kPlugin, "host", "", false);
	breakOff(lists["gone-plugin"], "1.0", "");
	breakOff(lists["lost-plugin"], "1.0", "");
	opkgcompanions::Companions along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK_FALSE(along.again);
	CHECK(along.after == Names{"old-plugin", "host-plugin", "new-plugin"});

	// next to one that is installed again
	breakOff(lists["old-plugin"], "1.1", "1.0");
	breakOff(lists["host-plugin"], "1.0", "1.0");
	along = opkgcompanions::installAlong("host", lookupIn(lists));
	CHECK(along.again);
	CHECK(along.after == Names{"old-plugin=1.0", "host-plugin", "new-plugin"});

	lists = hostLists();
	breakOff(lists["host"], "1.0", "");
	along = opkgcompanions::installAlong("host-plugin", lookupIn(lists));
	CHECK_FALSE(along.again);
	CHECK(along.before.empty());
}

TEST_CASE("a package nothing needs goes alone", "[gui][opkgcompanions]")
{
	const DependentsMap none;
	Asked asked(none);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{});
	CHECK(r.plugins.empty());
	CHECK(r.blocking.empty());
	CHECK(r.recommending.empty());
	CHECK(asked.asked == Names{"host"});
}

TEST_CASE("the plugin that needs a host goes with it", "[gui][opkgcompanions]")
{
	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin"}, Names{});
	// the host recommends its plugin, so opkg names it for the plugin
	d["host-plugin"] = dependents(Names{}, Names{"host"});
	Asked asked(d);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{"host-plugin"});
	CHECK(r.plugins == Names{"host-plugin"});
	CHECK(r.blocking.empty());
	CHECK(r.recommending.empty());
	CHECK(asked.asked == Names{"host", "host-plugin"});
}

TEST_CASE("a plugin that needs a plugin taken along goes too", "[gui][opkgcompanions]")
{
	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin"}, Names{});
	d["host-plugin"] = dependents(Names{"addon-plugin"}, Names{"host"});
	d["addon-plugin"] = dependents(Names{"host-plugin"}, Names{});
	Asked asked(d);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{"host-plugin", "addon-plugin"});
	CHECK(r.plugins == Names{"host-plugin", "addon-plugin"});
	CHECK(r.blocking.empty());
	CHECK(asked.asked == Names{"host", "host-plugin", "addon-plugin"});
}

TEST_CASE("a package that needs the host or one of its plugins and is no plugin blocks", "[gui][opkgcompanions]")
{
	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin", "tool"}, Names{});
	d["host-plugin"] = dependents(Names{"other-tool", "tool"}, Names{});
	Asked asked(d);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{"host-plugin"});
	CHECK(r.plugins == Names{"host-plugin"});
	CHECK(r.blocking == Names{"tool", "other-tool"});
}

TEST_CASE("the packages that only recommend what goes are named, those that go are not", "[gui][opkgcompanions]")
{
	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin"}, Names{"collection"});
	d["host-plugin"] = dependents(Names{}, Names{"host", "plugin-collection", "collection"});
	Asked asked(d);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{"host-plugin"});
	CHECK(r.plugins == Names{"host-plugin"});
	CHECK(r.blocking.empty());
	CHECK(r.recommending == Names{"collection", "plugin-collection"});
}

TEST_CASE("a removal is refused for what needs the package and for what the box needs", "[gui][opkgcompanions]")
{
	const DependentsMap none;
	Asked asked(none);
	const opkgcompanions::Removal alone = removalOf("host", asked, Names{});
	CHECK_FALSE(alone.refused());
	opkgcompanions::Removal r = alone;
	r.blocking = Names{"tool"};
	CHECK(r.refused());
	r = alone;
	r.needed = Names{"library"};
	CHECK(r.refused());
	/* what goes with the package, only recommends it or is a package group
	   that names it does not keep it */
	r = alone;
	r.plugins = Names{"host-plugin"};
	r.recommending = Names{"collection"};
	r.groups = Names{"collection"};
	CHECK_FALSE(r.refused());
}

TEST_CASE("a question that would name other packages is told apart", "[gui][opkgcompanions]")
{
	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin"}, Names{"collection"});
	d["host"].groups = Names{"plugin-collection"};
	Asked asked(d);
	const opkgcompanions::Removal first = removalOf("host", asked, Names{"host-plugin"});
	CHECK(first.sameQuestion(first));
	opkgcompanions::Removal now = first;
	now.plugins.push_back("addon-plugin");
	CHECK_FALSE(now.sameQuestion(first));
	now = first;
	now.recommending.clear();
	CHECK_FALSE(now.sameQuestion(first));
	now = first;
	now.groups.clear();
	CHECK_FALSE(now.sameQuestion(first));
	now = first;
	now.along.push_back("library");
	CHECK_FALSE(now.sameQuestion(first));
	CHECK_FALSE(first.sameQuestion(now));
}

TEST_CASE("the package groups that name what goes are told, those that go are not", "[gui][opkgcompanions]")
{
	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin"}, Names{});
	d["host"].groups = Names{"collection"};
	d["host-plugin"] = dependents(Names{}, Names{"host"});
	d["host-plugin"].groups = Names{"collection", "plugin-collection"};
	Asked asked(d);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{"host-plugin"});
	CHECK(r.plugins == Names{"host-plugin"});
	CHECK(r.blocking.empty());
	CHECK(r.groups == Names{"collection", "plugin-collection"});

	/* a group that is removed itself, with a plugin that needs it */
	DependentsMap g;
	g["collection"] = dependents(Names{"host-plugin"}, Names{});
	g["host-plugin"].groups = Names{"collection", "plugin-collection"};
	Asked asked_group(g);
	CHECK(removalOf("collection", asked_group, Names{"host-plugin"}).groups == Names{"plugin-collection"});
}

TEST_CASE("opkg refuses a removal while anything names what goes", "[gui][opkgcompanions]")
{
	const DependentsMap none;
	Asked asked(none);
	const opkgcompanions::Removal alone = removalOf("host", asked, Names{});
	CHECK_FALSE(alone.forced());
	opkgcompanions::Removal r = alone;
	r.plugins = Names{"host-plugin"};
	CHECK(r.forced());
	r = alone;
	r.recommending = Names{"collection"};
	CHECK(r.forced());
	r = alone;
	r.groups = Names{"collection"};
	CHECK(r.forced());
	/* what goes along after them does not name them */
	r = alone;
	r.along = Names{"library"};
	CHECK_FALSE(r.forced());
}

TEST_CASE("a plugin taken along whose dependents are not known blocks", "[gui][opkgcompanions]")
{
	opkgcompanions::Dependents unknown;
	unknown.known = false;

	DependentsMap d;
	d["host"] = dependents(Names{"host-plugin"}, Names{});
	d["host-plugin"] = unknown;
	Asked asked(d);
	const opkgcompanions::Removal r = removalOf("host", asked, Names{"host-plugin"});
	CHECK(r.plugins == Names{"host-plugin"});
	CHECK(r.blocking == Names{"host-plugin"});

	// for the package itself opkg checks again when it removes it alone
	DependentsMap h;
	h["host"] = unknown;
	Asked asked_host(h);
	const opkgcompanions::Removal rh = removalOf("host", asked_host, Names{"host-plugin"});
	CHECK(rh.plugins.empty());
	CHECK(rh.blocking.empty());
}
