/*
 * test_opkgsystem.cpp - tests for the packages the box can not do without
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
 * The box of the cases is a small image: a boot group, opkg and an editor
 * the image installs by name, and Neutrino, its libraries and its plugins
 * that come through package groups.
 */

#include "support/catch.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include <gui/opkg/opkg_system.h>

using opkgsystem::Package;
using opkgsystem::System;

namespace
{

typedef std::vector<std::string> Names;
typedef std::vector<Package> Packages;

const bool kByName = false;
const bool kAuto = true;

void add(Packages &box, const std::string &name, bool auto_installed, const std::string &depends = "",
	const std::string &recommends = "", const std::string &provides = "")
{
	Package p;
	p.name = name;
	p.depends = depends;
	p.recommends = recommends;
	p.provides = provides;
	p.auto_installed = auto_installed;
	box.push_back(p);
}

Packages image()
{
	Packages box;
	add(box, "packagegroup-core-boot", kByName, " base-files, init (>= 2.0)", " kernel-module-video, extra");
	add(box, "base-files", kAuto);
	add(box, "init-system", kAuto, "libc6 (>= 2.35)", "init-docs", "init");
	add(box, "init-docs", kAuto);
	add(box, "kernel-module-video", kAuto);
	add(box, "opkg", kByName, "libarchive, libc6 (>= 2.35)");
	add(box, "libarchive", kAuto, "libc6 (>= 2.35)");
	add(box, "libc6", kAuto);
	add(box, "image-neutrino", kByName, "neutrino, plugins", "logos");
	add(box, "neutrino", kAuto, "libc6 (>= 2.35), lua | luajit", "grab");
	add(box, "luajit", kAuto, "libc6");
	add(box, "grab", kAuto, "libpng");
	add(box, "libpng", kAuto);
	add(box, "plugins", kAuto, "plugin-a, plugin-b");
	add(box, "plugin-a", kAuto, "neutrino");
	add(box, "plugin-b", kAuto, "neutrino");
	add(box, "logos", kAuto);
	add(box, "image-tools", kByName, "editor, viewer");
	add(box, "editor", kAuto);
	add(box, "viewer", kAuto);
	add(box, "game", kByName, "libpng, libc6");
	return box;
}

/* The small image with a wireless stick: a group holds the programs, the
   driver and the firmware were installed by name. */
Packages wirelessImage()
{
	Packages box = image();
	add(box, "image-wifi", kByName, "wpa-supplicant, iw");
	add(box, "wpa-supplicant", kAuto, "libc6 (>= 2.35), libnl", "wpa-supplicant-cli, wpa-supplicant-passphrase");
	add(box, "wpa-supplicant-cli", kAuto, "libc6 (>= 2.35)");
	add(box, "wpa-supplicant-passphrase", kAuto, "libc6 (>= 2.35)");
	add(box, "iw", kAuto, "libnl");
	add(box, "libnl", kAuto, "libc6 (>= 2.35)");
	add(box, "kernel-module-rt2800usb-4.10.12", kByName, "kernel-module-rt2x00lib-4.10.12", "", "kernel-module-rt2800usb");
	add(box, "kernel-module-rt2x00lib-4.10.12", kAuto, "", "", "kernel-module-rt2x00lib");
	add(box, "kernel-module-8812au-4.10.12", kByName, "", "", "kernel-module-8812au");
	add(box, "linux-firmware", kByName);
	add(box, "linux-firmware-ralink", kByName, "linux-firmware-ralink-license");
	add(box, "linux-firmware-ralink-license", kAuto);
	add(box, "firmware-bluetooth", kByName);
	return box;
}

Package &at(Packages &box, const std::string &name)
{
	const Packages::iterator it = std::find_if(box.begin(), box.end(),
		[&name](const Package &p) { return p.name == name; });
	REQUIRE(it != box.end());
	return *it;
}

/* The small image as its files show it: the package groups have none.
   tuxbox-image-content depends on what the image lists for installation and
   has one file. */
Packages groupedImage()
{
	Packages box = image();
	at(box, "image-neutrino").no_files = true;
	at(box, "image-tools").no_files = true;
	at(box, "plugins").no_files = true;
	add(box, "tuxbox-image-content", kByName, "image-neutrino, image-tools, viewer, game");
	return box;
}

Names sorted(Names names)
{
	std::sort(names.begin(), names.end());
	return names;
}

struct TempDir
{
	std::string path;

	TempDir()
	{
		char tmpl[] = "/tmp/opkgsystem_XXXXXX";
		REQUIRE(mkdtemp(tmpl) != NULL);
		path = tmpl;
	}

	~TempDir() { (void) ::system(("rm -rf " + path).c_str()); }
};

/* A directory with interfaces as /sys/class/net has them. */
struct NetDir : TempDir
{
	/* a device with a driver, for which the kernel need not name a module */
	void addDevice(const std::string &name, const std::string &module)
	{
		const std::string dir = path + "/" + name;
		REQUIRE(mkdir(dir.c_str(), 0700) == 0);
		REQUIRE(mkdir((dir + "/driver").c_str(), 0700) == 0);
		if (!module.empty())
			REQUIRE(symlink(("../../../../module/" + module).c_str(), (dir + "/driver/module").c_str()) == 0);
	}

	void add(const std::string &name, bool wireless, const std::string &flags, const std::string &module = "")
	{
		const std::string dir = path + "/" + name;
		REQUIRE(mkdir(dir.c_str(), 0700) == 0);
		addDevice(name + "/device", module);
		if (wireless)
			REQUIRE(mkdir((dir + "/wireless").c_str(), 0700) == 0);
		std::ofstream file((dir + "/flags").c_str());
		file << flags << "\n";
		REQUIRE(file.good());
	}

	Names read() const { return sorted(opkgsystem::readWireless(path)); }
};

} // namespace

TEST_CASE("what starts the box, Neutrino and opkg are needed, with all they depend on", "[gui][opkgsystem]")
{
	const System system(image());
	for (const char *name : { "packagegroup-core-boot", "base-files", "init-system", "libc6",
		"opkg", "libarchive", "neutrino", "luajit" })
	{
		INFO(name);
		CHECK(system.needs(name));
	}
}

TEST_CASE("the drivers the boot group recommends are needed, other recommendations are not", "[gui][opkgsystem]")
{
	const System system(image());
	CHECK(system.needs("kernel-module-video"));
	CHECK_FALSE(system.needs("init-docs"));
	CHECK_FALSE(system.needs("grab"));

	/* a driver can recommend its firmware, and that the next one */
	Packages box = image();
	at(box, "kernel-module-video").depends = "video-tools";
	at(box, "kernel-module-video").recommends = "firmware";
	add(box, "firmware", kAuto, "", "firmware-tuner, kernel-module-video");
	add(box, "firmware-tuner", kAuto);
	add(box, "video-tools", kAuto, "", "video-docs");
	add(box, "video-docs", kAuto);
	const System drivers(box);
	CHECK(drivers.needs("firmware"));
	CHECK(drivers.needs("firmware-tuner"));
	CHECK(drivers.needs("video-tools"));
	CHECK_FALSE(drivers.needs("video-docs"));
}

TEST_CASE("a package installed on request is not needed for that", "[gui][opkgsystem]")
{
	const System system(image());
	for (const char *name : { "game", "image-tools", "editor", "image-neutrino", "plugin-a", "nowhere", "" })
	{
		INFO(name);
		CHECK_FALSE(system.needs(name));
	}
}

TEST_CASE("the kernel is needed under each of its names, its other packages are not", "[gui][opkgsystem]")
{
	Packages box;
	for (const char *name : { "kernel", "kernel-image", "kernel-image-4.10.12", "kernel-image-uimage",
		"kernel-devicetree", "kernel-base", "kernel-4.10.12", "kernel-module-dummy", "kernel-dev", "kernel-" })
		add(box, name, kByName);
	const System system(box);
	for (const char *name : { "kernel", "kernel-image", "kernel-image-4.10.12", "kernel-image-uimage",
		"kernel-devicetree" })
	{
		INFO(name);
		CHECK(system.needs(name));
	}
	for (const char *name : { "kernel-base", "kernel-4.10.12", "kernel-module-dummy", "kernel-dev", "kernel-" })
	{
		INFO(name);
		CHECK_FALSE(system.needs(name));
	}
}

TEST_CASE("the last driver can go again, with the lists of modules that came with it", "[gui][opkgsystem]")
{
	/* a build names the package of the lists in one of these ways and lets it provide the other name */
	const char * const names[] = { "kernel-base", "kernel-4.10.12" };
	for (size_t i = 0; i < 2; i++)
	{
		const std::string lists = names[i];
		INFO(lists);

		/* the image has its kernel, but no package of it; what a removal without a clean-up left behind
		   does not keep the next clean-up from running */
		Packages box = image();
		add(box, lists, kAuto, "", "kernel-image (>= 4.10.12-3r0)", names[1 - i]);
		CHECK_FALSE(System(box).hasUnneeded());

		add(box, "kernel-module-stick-4.10.12", kByName, "kernel-4.10.12, kernel-module-usbnet-4.10.12", "", "kernel-module-stick");
		add(box, "kernel-module-usbnet-4.10.12", kAuto, "kernel-4.10.12", "", "kernel-module-usbnet");
		const Names driver(1, "kernel-module-stick-4.10.12");
		CHECK_FALSE(System(box).needs(lists));
		CHECK(System(box).takenAlong(driver).empty());

		/* a driver the box needs keeps them */
		CHECK(System(box, Names(1, "stick")).needs(lists));
		at(box, "kernel-module-video").depends = "kernel-4.10.12";
		CHECK(System(box).needs(lists));
		at(box, "kernel-module-video").depends.clear();

		/* where the kernel is a package, it would go along */
		add(box, "kernel-image", kAuto, "kernel-image-zimage-4.10.12", "", "kernel-image-4.10.12");
		add(box, "kernel-image-zimage-4.10.12", kAuto, "", "", "kernel-image-zimage");
		const Names kernel({ "kernel-image", "kernel-image-zimage-4.10.12" });
		CHECK(sorted(System(box).takenAlong(driver)) == kernel);
		CHECK(sorted(System(box).takenAlong(Names(1, lists))) == kernel);
	}
}

TEST_CASE("what loads the drivers and what an https feed is checked with are needed", "[gui][opkgsystem]")
{
	/* only the group of the image's contents names the first, only plugins and recommendations the second */
	Packages box = image();
	add(box, "tuxbox-dvb-force-load", kAuto, "kmod");
	add(box, "kmod", kAuto);
	add(box, "libcurl4", kAuto, "libc6", "ca-certificates");
	add(box, "ca-certificates", kAuto, "openssl-bin");
	add(box, "openssl-bin", kAuto);
	add(box, "image-content", kByName, "image-neutrino, image-tools, tuxbox-dvb-force-load");
	add(box, "logo-script", kByName, "ca-certificates, curl");
	add(box, "curl", kAuto, "libcurl4");
	const System system(box);
	for (const char *name : { "tuxbox-dvb-force-load", "kmod", "ca-certificates", "openssl-bin" })
	{
		INFO(name);
		CHECK(system.needs(name));
	}
	CHECK_FALSE(system.needs("curl"));
	CHECK_FALSE(system.needs("logo-script"));
	/* what would take them along is not to be removed either */
	CHECK(sorted(system.takenAlong(Names(1, "image-content"))) == Names({ "kmod", "tuxbox-dvb-force-load" }));
	CHECK(sorted(system.takenAlong(Names(1, "logo-script"))) == Names({ "ca-certificates", "openssl-bin" }));
}

TEST_CASE("a package is needed by what it provides and by its essential mark", "[gui][opkgsystem]")
{
	Packages box;
	add(box, "neutrino-other", kByName, "", "", " virtual/neutrino, something");
	add(box, "marked", kByName, "helper");
	add(box, "helper", kAuto);
	add(box, "plain", kByName);
	at(box, "marked").essential = true;
	const System system(box);
	CHECK(system.needs("neutrino-other"));
	CHECK(system.needs("marked"));
	CHECK(system.needs("helper"));
	CHECK_FALSE(system.needs("plain"));
}

TEST_CASE("a group that alone holds Neutrino would take it along", "[gui][opkgsystem]")
{
	const System system(image());
	CHECK(sorted(system.takenAlong(Names(1, "image-neutrino"))) == Names({ "luajit", "neutrino" }));
	CHECK(system.takenAlong(Names(1, "image-tools")).empty());
	CHECK(system.takenAlong(Names(1, "game")).empty());
}

TEST_CASE("Neutrino stays when it was installed by name or something else names it", "[gui][opkgsystem]")
{
	Packages by_name = image();
	at(by_name, "neutrino").auto_installed = false;
	CHECK(System(by_name).takenAlong(Names(1, "image-neutrino")).empty());

	Packages recommended = image();
	add(recommended, "skin", kByName, "", "neutrino");
	CHECK(System(recommended).takenAlong(Names(1, "image-neutrino")).empty());
	CHECK(sorted(System(recommended).takenAlong({ "skin", "image-neutrino" })) == Names({ "luajit", "neutrino" }));
}

TEST_CASE("a package taken along several steps away is found", "[gui][opkgsystem]")
{
	Packages box = image();
	add(box, "content", kByName, "image-neutrino, image-tools");
	at(box, "image-neutrino").auto_installed = true;
	at(box, "image-tools").auto_installed = true;
	const System system(box);
	CHECK(sorted(system.takenAlong(Names(1, "content"))) == Names({ "luajit", "neutrino" }));
	/* what removing another package leaves behind has nothing to do with it */
	CHECK(system.takenAlong(Names(1, "game")).empty());
}

TEST_CASE("the removed packages themselves are not named", "[gui][opkgsystem]")
{
	const System system(image());
	CHECK(sorted(system.takenAlong({ "image-neutrino", "neutrino" })) == Names({ "luajit" }));
	CHECK(system.takenAlong(Names()).empty());
	CHECK(system.takenAlong(Names(1, "nowhere")).empty());
}

TEST_CASE("what the box would lack is named, the removed packages among it", "[gui][opkgsystem]")
{
	const System system(image());
	CHECK(system.neededLost(Names(1, "image-neutrino")) == Names({ "luajit", "neutrino" }));
	CHECK(system.neededLost({ "neutrino", "image-neutrino" }) == Names({ "luajit", "neutrino" }));
	CHECK(system.neededLost(Names(1, "opkg")) == Names({ "libarchive", "opkg" }));
	/* a driver takes nothing along */
	CHECK(system.neededLost({ "game", "kernel-module-video" }) == Names(1, "kernel-module-video"));
	CHECK(system.neededLost({ "opkg", "kernel-module-video" }) == Names({ "kernel-module-video", "libarchive", "opkg" }));
	CHECK(system.neededLost({ "game", "viewer" }).empty());
	CHECK(system.neededLost(Names()).empty());
	CHECK(system.neededLost(Names(1, "nowhere")).empty());
}

TEST_CASE("everything that goes along is named, needed by the box or not", "[gui][opkgsystem]")
{
	const System system(image());
	CHECK(system.unneededAfter(Names(1, "image-tools")) == Names({ "editor", "viewer" }));
	/* the library of the screenshot program stays for the game */
	CHECK(system.unneededAfter(Names(1, "image-neutrino"))
		== Names({ "grab", "logos", "luajit", "neutrino", "plugin-a", "plugin-b", "plugins" }));
	CHECK(system.unneededAfter({ "image-neutrino", "game" })
		== Names({ "grab", "libpng", "logos", "luajit", "neutrino", "plugin-a", "plugin-b", "plugins" }));
	/* what others name stays, and the removed ones themselves are not among them */
	CHECK(system.unneededAfter(Names(1, "game")).empty());
	CHECK(system.unneededAfter({ "image-tools", "editor" }) == Names(1, "viewer"));
	CHECK(system.unneededAfter(Names()).empty());
	CHECK(system.unneededAfter(Names(1, "nowhere")).empty());
}

TEST_CASE("what nothing names already goes along when the clean-up can run", "[gui][opkgsystem]")
{
	Packages box = image();
	add(box, "left-over", kAuto, "left-library");
	add(box, "left-library", kAuto);
	add(box, "left-by-name", kByName);
	CHECK(System(box).unneededAfter(Names(1, "game")) == Names({ "left-library", "left-over" }));

	/* it can not run while it would take Neutrino, which its group left behind */
	at(box, "plugins").auto_installed = false;
	at(box, "plugins").depends.clear();
	at(box, "plugin-a").depends.clear();
	at(box, "plugin-b").depends.clear();
	at(box, "image-neutrino").depends = "plugins";
	const System system(box);
	REQUIRE(system.hasUnneeded());
	CHECK(system.unneededAfter(Names(1, "game")).empty());
	CHECK(system.unneededAfter(Names(1, "left-by-name")).empty());
	CHECK(system.unneededAfter(Names(1, "left-over")) == Names(1, "left-library"));
}

TEST_CASE("a needed package that nothing names any more is told apart", "[gui][opkgsystem]")
{
	CHECK_FALSE(System(image()).hasUnneeded());

	/* neutrino was left behind when its group went */
	Packages box = image();
	box.erase(std::remove_if(box.begin(), box.end(),
		[](const Package &p) { return p.name == "image-neutrino" || p.name.compare(0, 6, "plugin") == 0; }), box.end());
	const System system(box);
	CHECK(system.hasUnneeded());
	/* no package is kept for what goes without it as well */
	CHECK(system.takenAlong(Names(1, "game")).empty());

	/* one nobody needs, and the box neither */
	Packages spare = image();
	add(spare, "left-over", kAuto);
	CHECK_FALSE(System(spare).hasUnneeded());

	/* opkg keeps an essential package */
	at(box, "neutrino").essential = true;
	CHECK_FALSE(System(box).hasUnneeded());
}

TEST_CASE("what an unneeded package alone names goes with that package", "[gui][opkgsystem]")
{
	/* the group was installed for a package that is gone, and only what goes with it names Neutrino */
	Packages box = image();
	at(box, "image-neutrino").auto_installed = true;
	const System system(box);
	CHECK(system.hasUnneeded());
	CHECK(sorted(system.takenAlong(Names(1, "image-neutrino"))) == Names({ "luajit", "neutrino" }));
	CHECK(system.takenAlong(Names(1, "game")).empty());

	/* without the clean-up, what only unneeded packages name stays when something else goes */
	Packages shared = box;
	add(shared, "player", kByName, "luajit");
	CHECK(System(shared).takenAlong(Names(1, "player")).empty());

	/* a second one that nothing needs either still names it */
	add(box, "skin", kAuto, "", "neutrino");
	CHECK(System(box).takenAlong(Names(1, "image-neutrino")).empty());

	/* nor is the second one a hold when the clean-up afterwards can run: it goes too, and then Neutrino */
	at(box, "image-neutrino").auto_installed = false;
	CHECK(sorted(System(box).takenAlong(Names(1, "image-neutrino"))) == Names({ "luajit", "neutrino" }));
}

TEST_CASE("a package that is half installed holds nothing", "[gui][opkgsystem]")
{
	Packages box = image();
	add(box, "player", kByName, "luajit");
	CHECK(System(box).takenAlong(Names(1, "player")).empty());
	at(box, "neutrino").half_installed = true;
	const System system(box);
	CHECK(system.needs("luajit"));
	CHECK(system.takenAlong(Names(1, "player")) == Names(1, "luajit"));
	CHECK_FALSE(system.hasUnneeded());

	/* nor does removing it take away what another one holds */
	at(box, "neutrino").half_installed = false;
	at(box, "player").half_installed = true;
	CHECK(System(box).takenAlong(Names(1, "player")).empty());

	/* what it alone names still goes with it */
	box = image();
	at(box, "image-neutrino").half_installed = true;
	at(box, "plugins").depends.clear();
	at(box, "plugin-a").depends.clear();
	at(box, "plugin-b").depends.clear();
	CHECK(sorted(System(box).takenAlong(Names(1, "image-neutrino"))) == Names({ "luajit", "neutrino" }));
	CHECK(System(box).takenAlong(Names(1, "game")).empty());
}

TEST_CASE("a package group needs nothing itself, the packages that need the group do", "[gui][opkgsystem]")
{
	Packages box = groupedImage();
	Names needing = { "image-tools", "tuxbox-image-content" }; // what needs the viewer
	CHECK(System(box).takeOutGroups(needing) == Names({ "image-tools", "tuxbox-image-content" }));
	CHECK(needing.empty());

	/* a package that is no group stays, and so does one that is not on the box */
	needing = { "plugin-a", "plugins", "nowhere", "plugin-b" };
	CHECK(System(box).takeOutGroups(needing) == Names(1, "plugins"));
	CHECK(needing == Names({ "plugin-a", "nowhere", "plugin-b" }));

	/* what needs a group needs what the group names, by what the group provides and several groups away as well */
	at(box, "image-tools").provides = "tools";
	at(box, "image-neutrino").depends += ", tools (>= 1.0)";
	add(box, "desk", kByName, "image-neutrino | other-image");
	add(box, "chair", kByName, "image-tools (>= 1.0), desk");
	add(box, "cushion", kByName, "chair"); // needs no group
	needing = { "tuxbox-image-content", "image-tools" };
	CHECK(System(box).takeOutGroups(needing) == Names({ "tuxbox-image-content", "image-tools" }));
	CHECK(sorted(needing) == Names({ "chair", "desk" }));
	needing = { "chair", "image-tools" };
	CHECK(System(box).takeOutGroups(needing) == Names(1, "image-tools"));
	CHECK(needing == Names({ "chair", "desk" }));
}

TEST_CASE("what only recommends a package group or is half installed does not need it", "[gui][opkgsystem]")
{
	Packages box = groupedImage();
	add(box, "desk", kByName, "", "image-tools");
	add(box, "chair", kByName, "image-tools");
	Names needing = { "image-tools" };
	CHECK(System(box).takeOutGroups(needing) == Names(1, "image-tools"));
	CHECK(needing == Names(1, "chair"));
	at(box, "chair").half_installed = true;
	needing = { "image-tools" };
	CHECK(System(box).takeOutGroups(needing) == Names(1, "image-tools"));
	CHECK(needing.empty());
}

TEST_CASE("package groups that need each other come to an end", "[gui][opkgsystem]")
{
	Packages box = groupedImage();
	at(box, "image-tools").depends += ", tuxbox-image-content, image-tools";
	add(box, "desk", kByName, "tuxbox-image-content");
	Names needing = { "image-tools" };
	CHECK(System(box).takeOutGroups(needing) == Names(1, "image-tools"));
	CHECK(needing == Names(1, "desk"));
	needing.clear();
	CHECK(System(box).takeOutGroups(needing).empty());
	CHECK(needing.empty());
}

TEST_CASE("packages that need each other come to an end", "[gui][opkgsystem]")
{
	Packages box = image();
	add(box, "ring-a", kAuto, "ring-b, ring-a");
	add(box, "ring-b", kAuto, "ring-a");
	at(box, "neutrino").depends += ", ring-a";
	const System system(box);
	CHECK(system.needs("ring-a"));
	CHECK(system.needs("ring-b"));
	/* each still names the other */
	CHECK(sorted(system.takenAlong(Names(1, "image-neutrino"))) == Names({ "luajit", "neutrino" }));
	CHECK_FALSE(System(Packages()).hasUnneeded());
	CHECK_FALSE(System(Packages()).needs("neutrino"));
}

TEST_CASE("a package does not hold itself, and one named twice is held once", "[gui][opkgsystem]")
{
	Packages box = image();
	at(box, "neutrino").provides = "tv-program";
	at(box, "neutrino").recommends += ", tv-program";
	at(box, "image-neutrino").recommends += ", neutrino, tv-program";
	const System system(box);
	CHECK(sorted(system.takenAlong(Names(1, "image-neutrino"))) == Names({ "luajit", "neutrino" }));
}

TEST_CASE("opkg's status file tells what each package needs and why it is there", "[gui][opkgsystem]")
{
	const std::string text =
		"Package: image-neutrino\n"
		"Version: 1.0-r0\n"
		"Depends: neutrino, libc6 (>= 2.35)\n"
		"Recommends: logos\n"
		"Status: install user installed\n"
		"Architecture: all\n"
		"Installed-Time: 1520598896\n"
		"\n"
		"Package: neutrino\n"
		"Version: 1:2026.12.656-r40\n"
		"Provides: virtual/neutrino\n"
		"Status: install ok installed\n"
		"Architecture: hd60\n"
		"Conffiles:\n"
		" /etc/neutrino/config/Package: 0123456789abcdef\n"
		" Package: 0123456789abcdef\n"
		"Installed-Size: 9216\n"
		"Installed-Time: 1520598896\n"
		"Auto-Installed: yes\n"
		"\n"
		"Package: gone\n"
		"Version: 1.0\n"
		"Status: deinstall ok not-installed\n"
		"Architecture: all\n"
		"\n"
		"Package: settings-left\n"
		"Status: deinstall ok config-files\n"
		"\n"
		"Package: libc6\n"
		"Pre-Depends: base-files\n"
		"Depends: helper\n"
		"Status: install ok unpacked\n"
		"Essential: yes\n"
		"Auto-Installed: yes\n";

	Packages box;
	REQUIRE(opkgsystem::readStatus(text, box));
	REQUIRE(box.size() == 3);
	CHECK(box[0].name == "image-neutrino");
	CHECK(box[0].depends == "neutrino, libc6 (>= 2.35)");
	CHECK(box[0].recommends == "logos");
	CHECK_FALSE(box[0].auto_installed);
	CHECK_FALSE(box[0].essential);
	CHECK(box[1].name == "neutrino");
	CHECK(box[1].depends.empty());
	CHECK(box[1].provides == "virtual/neutrino");
	CHECK(box[1].auto_installed);
	CHECK(box[2].name == "libc6");
	CHECK(box[2].depends == "base-files, helper");
	CHECK(box[2].essential);
	CHECK_FALSE(box[1].half_installed);
	CHECK_FALSE(box[2].half_installed);

	CHECK(System(box).takenAlong(Names(1, "image-neutrino")) == Names(1, "neutrino"));

	REQUIRE(opkgsystem::readStatus("Package: a\nStatus: install user half-installed\n", box));
	CHECK(box[0].half_installed);
}

TEST_CASE("a package without files is told by its list of them and by its size", "[gui][opkgsystem]")
{
	Packages box;
	REQUIRE(opkgsystem::readStatus(
		"Package: group\nStatus: install ok installed\n\n"
		"Package: group-with-size\nStatus: install ok installed\nInstalled-Size: 0\n\n"
		"Package: licence\nStatus: install ok installed\n\n"
		"Package: tool\nStatus: install ok installed\nInstalled-Size: 4711\n\n"
		"Package: list-lost\nStatus: install ok installed\nInstalled-Size: 10\n\n"
		"Package: no-list\nStatus: install ok installed\n", box));
	const TempDir dir;
	for (const char *name : { "group", "group-with-size", "list-lost", "group-of-another-box" })
		std::ofstream((dir.path + "/" + name + ".list").c_str());
	std::ofstream((dir.path + "/licence.list").c_str()) << "/usr/share/licenses/licence/\t040755\n";
	std::ofstream((dir.path + "/tool.list").c_str()) << "/usr/bin/tool\t0100755\n";

	opkgsystem::readFileLists(dir.path, box);
	CHECK(at(box, "group").no_files);
	CHECK(at(box, "group-with-size").no_files);
	/* directories and links take up no space, and a list can be empty or gone after a crash */
	for (const char *name : { "licence", "tool", "list-lost", "no-list" })
	{
		INFO(name);
		CHECK_FALSE(at(box, name).no_files);
	}

	Packages nowhere = box;
	at(nowhere, "group").no_files = false;
	opkgsystem::readFileLists(dir.path + "/nowhere", nowhere);
	CHECK_FALSE(at(nowhere, "group").no_files);
}

TEST_CASE("a status file that is not complete is told apart", "[gui][opkgsystem]")
{
	Packages box = image();
	CHECK_FALSE(opkgsystem::readStatus("", box));
	CHECK(box.empty());
	CHECK_FALSE(opkgsystem::readStatus("no record\n", box));
	CHECK_FALSE(opkgsystem::readStatus("Package: gone\nStatus: deinstall ok not-installed\n", box));

	/* cut off in the last record, or without a state in the first one */
	CHECK_FALSE(opkgsystem::readStatus("Package: a\nStatus: install ok installed\n\nPackage: b\nVersion: 1", box));
	CHECK(box.size() == 1);
	CHECK_FALSE(opkgsystem::readStatus("Package: b\n\nPackage: a\nStatus: install ok installed\n", box));
	CHECK_FALSE(opkgsystem::readStatus("Package: b\n\nPackage: a\nStatus: install ok installed\n\n"
		"Package: c\nStatus: install ok installed\n", box));
	CHECK(box.size() == 2);
	CHECK_FALSE(opkgsystem::readStatus("Package:\nStatus: install ok installed\n\nPackage: a\nStatus: install ok installed\n", box));
	CHECK(opkgsystem::readStatus("Package: a\nStatus: install ok installed", box));
}

TEST_CASE("what keeps the box connected is needed while wireless is on", "[gui][opkgsystem]")
{
	const Packages box = wirelessImage();
	const System connected(box, Names(1, "rt2800usb"));
	const System wired(box, Names());
	for (const char *name : { "wpa-supplicant", "wpa-supplicant-cli", "libnl", "kernel-module-rt2800usb-4.10.12",
		"kernel-module-rt2x00lib-4.10.12", "linux-firmware", "linux-firmware-ralink", "linux-firmware-ralink-license" })
	{
		INFO(name);
		CHECK(connected.needs(name));
		CHECK_FALSE(wired.needs(name));
	}
	/* tools that only help with it, another driver and what is not for wireless */
	for (const char *name : { "iw", "wpa-supplicant-passphrase", "kernel-module-8812au-4.10.12",
		"firmware-bluetooth", "image-wifi", "game" })
	{
		INFO(name);
		CHECK_FALSE(connected.needs(name));
	}
	CHECK(connected.needs("neutrino"));
	CHECK(wired.needs("neutrino"));
}

TEST_CASE("a wireless driver is needed under the name its package has", "[gui][opkgsystem]")
{
	Packages box;
	add(box, "kernel-module-ath9k-4.10.12", kByName, "", "", "kernel-module-ath9k");
	add(box, "kernel-module-ath9k-htc-4.10.12", kByName, "", "", "kernel-module-ath9k-htc");
	add(box, "kernel-module-mt7601usta", kByName);

	const System stick(box, Names(1, "ath9k_htc"));
	CHECK(stick.needs("kernel-module-ath9k-htc-4.10.12"));
	CHECK_FALSE(stick.needs("kernel-module-ath9k-4.10.12"));
	CHECK_FALSE(stick.needs("kernel-module-mt7601usta"));

	const System two(box, Names({ "ath9k", "mt7601Usta" }));
	CHECK(two.needs("kernel-module-ath9k-4.10.12"));
	CHECK(two.needs("kernel-module-mt7601usta"));
	CHECK_FALSE(two.needs("kernel-module-ath9k-htc-4.10.12"));
}

TEST_CASE("wireless needs its programs and firmware without a name for its driver as well", "[gui][opkgsystem]")
{
	const System system(wirelessImage(), Names(1, ""));
	CHECK(system.needs("wpa-supplicant"));
	CHECK(system.needs("linux-firmware-ralink"));
	CHECK_FALSE(system.needs("kernel-module-rt2800usb-4.10.12"));
}

TEST_CASE("a group that alone holds the wireless programs would take them along while it is on", "[gui][opkgsystem]")
{
	Packages box = wirelessImage();
	const Names driver(1, "rt2800usb");
	CHECK(sorted(System(box, driver).takenAlong(Names(1, "image-wifi")))
		== Names({ "libnl", "wpa-supplicant", "wpa-supplicant-cli" }));
	CHECK(System(box, Names()).takenAlong(Names(1, "image-wifi")).empty());

	/* a driver that nothing names any more would go with the unneeded packages */
	CHECK_FALSE(System(box, driver).hasUnneeded());
	at(box, "kernel-module-rt2800usb-4.10.12").auto_installed = true;
	CHECK(System(box, driver).hasUnneeded());
	CHECK_FALSE(System(box, Names()).hasUnneeded());
}

TEST_CASE("the drivers of the wireless interfaces that are on are read", "[gui][opkgsystem]")
{
	NetDir net;
	CHECK(opkgsystem::readWireless(net.path + "/none").empty());
	CHECK(net.read().empty());

	net.add("lo", false, "0x9");
	net.add("eth0", false, "0x1003", "bcmgenet");
	CHECK(net.read().empty());

	net.add("wlan0", true, "0x1002", "rt2800usb");
	CHECK(net.read().empty());

	net.add("wlan1", true, "0x1003", "ath9k_htc");
	CHECK(net.read() == Names(1, "ath9k_htc"));

	/* an interface can be on without a network */
	net.add("ra0", true, "0x1", "mt7601Usta");
	CHECK(net.read() == Names({ "ath9k_htc", "mt7601Usta" }));

	/* the kernel need not name a module */
	net.add("wlan2", true, "0x1003");
	CHECK(net.read() == Names({ "", "ath9k_htc", "mt7601Usta" }));

	/* one that is going away has no flags any more */
	net.add("wlan3", true, "", "r8712u");
	CHECK(net.read().size() == 3);
}

TEST_CASE("the driver of a USB stick is read from the part of the stick it is bound to", "[gui][opkgsystem]")
{
	NetDir net;
	net.add("wlan0", true, "0x1003", "usbcore");
	REQUIRE(mkdir((net.path + "/wlan0/device/power").c_str(), 0700) == 0);
	net.addDevice("wlan0/device/1-1:1.0", "brcmfmac");
	CHECK(net.read() == Names({ "brcmfmac", "usbcore" }));

	/* a stick can have a second one, and one that is off has none that counts */
	net.addDevice("wlan0/device/1-1:1.1", "btusb");
	net.add("wlan1", true, "0x1002", "usbcore");
	net.addDevice("wlan1/device/1-2:1.0", "mwifiex_usb");
	CHECK(net.read() == Names({ "brcmfmac", "btusb", "usbcore" }));
}
