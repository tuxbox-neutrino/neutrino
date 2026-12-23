/*
 * test_opkgfailure.cpp - tests for telling whether an opkg command failed,
 * and why, from what it wrote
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
 * The outputs are those of opkg 0.5.0 with its curl backend, in the order the
 * terminal window of the package manager gets them. The window breaks the
 * first line at its width.
 */

#include "support/catch.hpp"

#include <string>

#include <gui/opkg/opkg_failure.h>

using opkgfailure::ACCEPTED;
using opkgfailure::DOWNLOAD;
using opkgfailure::FOREIGN;
using opkgfailure::NEEDED;
using opkgfailure::NOT_SAVED;
using opkgfailure::NO_SPACE;
using opkgfailure::OLDER;
using opkgfailure::OTHER;
using opkgfailure::REFUSED;
using opkgfailure::Refusal;

TEST_CASE("a file that does not fit is a failure although opkg ends with 0", "[gui][opkgfailure]")
{
	const std::string out =
		"Installing big (1.0) on root.\n"
		"Downloading http://feed/big_1.0_all.ipk.\n"
		"Warning when extracting archive entry '/usr/share/big/file': Write failed (errno=28)\n"
		"Configuring big.\n";
	CHECK(opkgfailure::failed(0, out));
	CHECK(opkgfailure::reason(out) == NO_SPACE);
}

TEST_CASE("records opkg could not save are a failure although it ends with 0", "[gui][opkgfailure]")
{
	const std::string out =
		"Installing big (1.0) on root.\n"
		"Configuring big.\n"
		" * opkg_conf_write_status_files: Couldn't close /var/lib/opkg/status: No space left on device.\n";
	CHECK(opkgfailure::failed(0, out));
	CHECK(opkgfailure::reason(out) == NO_SPACE);
}

TEST_CASE("the text of a script may stand in front of what opkg writes", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::failed(0,
		"Configuring big.\n"
		"logos: done * opkg_conf_write_status_files: Couldn't close /var/lib/opkg/status: No space left on device.\n"));
	CHECK(opkgfailure::failed(0,
		"Installing big (1.0) on root.\n"
		"logos: doneWarning when extracting archive entry '/usr/share/big/file': Write failed (errno=28)\n"));

	// it does not become a text of opkg by that
	CHECK(opkgfailure::reason(
		"cp: write error: No space left on device * opkg_validate_cached_file: Failed to download http://feed/lost_1.0_all.ipk headers: HTTP response code said error.\n") == DOWNLOAD);
}

TEST_CASE("a script that copes with a full file system is no failure", "[gui][opkgfailure]")
{
	const std::string out =
		"Installing logos (1.0) on root.\n"
		"Downloading http://feed/logos_1.0_all.ipk.\n"
		"Configuring logos.\n"
		"cp: write error: No space left on device\n"
		"logos: the stick is full, keeping the old ones\n";
	CHECK_FALSE(opkgfailure::failed(0, out));

	// one that gives up names the reason all the same
	const std::string gave_up = out +
		" * pkg_run_script: package \"logos\" postinst script returned status 1.\n"
		" * opkg_configure: logos.postinst returned 1.\n";
	CHECK(opkgfailure::failed(255, gave_up));
	CHECK(opkgfailure::reason(gave_up) == NO_SPACE);

	// but what opkg writes itself goes before it
	const std::string lost = out +
		"Installing lost (1.0) on root.\n"
		"Downloading http://feed/lost_1.0_all.ipk.\n"
		" * opkg_validate_cached_file: Failed to download http://feed/lost_1.0_all.ipk headers: HTTP response code said error.\n";
	CHECK(opkgfailure::failed(255, lost));
	CHECK(opkgfailure::reason(lost) == DOWNLOAD);

	// the number of the error says no more than its text, not even in front of a warning of opkg
	CHECK_FALSE(opkgfailure::failed(0,
		"Configuring logos.\n"
		"logos: the cache stays as it is (errno=28)\n"));
	CHECK_FALSE(opkgfailure::failed(0,
		"logos: the cache stays as it is (errno=28)Warning when extracting archive entry '/usr/bin/fine': Can't set user=0/group=0 for /usr/bin/fine (errno=1)\n"));
}

TEST_CASE("a download that does not fit is no trouble with the network", "[gui][opkgfailure]")
{
	SECTION("the write fails while the package comes in")
	{
		const std::string out =
			"Installing big (1.0) on root.\n"
			"Downloading http://feed/big_1.0_all.ipk.\n"
			" * opkg_download_backend: Failed to download http://feed/big_1.0_all.ipk: Failed writing received data to disk/application.\n"
			" * opkg_install_pkg: Failed to download big. Perhaps you need to run 'opkg update'?\n"
			" * opkg_solver_install: Cannot install package big.\n";
		CHECK(opkgfailure::failed(255, out));
		CHECK(opkgfailure::reason(out) == NO_SPACE);
	}

	SECTION("a small package is lost when its file is closed")
	{
		const std::string out =
			"Installing small (1.0) on root.\n"
			"Downloading http://feed/small_1.0_all.ipk.\n"
			" * pkg_verify: File size mismatch: /var/cache/opkg/small_1.0_all.ipk is 0 bytes, expecting 578 bytes\n"
			"Removing corrupt package file /var/cache/opkg/small_1.0_all.ipk.\n"
			" * opkg_install_pkg: Failed to download small. Perhaps you need to run 'opkg update'?\n"
			" * opkg_solver_install: Cannot install package small.\n";
		CHECK(opkgfailure::reason(out) == NO_SPACE);
	}
}

TEST_CASE("a download that could not be saved", "[gui][opkgfailure]")
{
	SECTION("a package")
	{
		const std::string out =
			"Installing fine (1.0) on root.\n"
			"Downloading http://feed/fine_1.0_all.ipk.\n"
			" * opkg_validate_cached_file: Failed to open cache file /var/cache/opkg/fine_1.0_all.ipk\n"
			" * opkg_install_pkg: Failed to download fine. Perhaps you need to run 'opkg update'?\n"
			" * opkg_solver_install: Cannot install package fine.\n";
		CHECK(opkgfailure::failed(255, out));
		CHECK(opkgfailure::reason(out) == NOT_SAVED);
	}

	SECTION("a package list")
	{
		const std::string out =
			"Downloading http://feed/Packages.gz.\n"
			" * opkg_validate_cached_file: Failed to open cache file /var/cache/opkg/Packages.gz\n";
		CHECK(opkgfailure::failed(1, out));
		CHECK(opkgfailure::reason(out) == NOT_SAVED);
	}

	SECTION("without the cache")
	{
		CHECK(opkgfailure::reason(
			" * opkg_download_backend: Failed to open destination file /tmp/fine_1.0_all.ipk\n") == NOT_SAVED);
	}

	SECTION("another line names a full file system")
	{
		CHECK(opkgfailure::reason(
			" * opkg_validate_cached_file: Failed to open cache file /var/cache/opkg/fine_1.0_all.ipk\n"
			" * opkg_conf_write_status_files: Couldn't close /var/lib/opkg/status: No space left on device.\n") == NO_SPACE);
	}
}

TEST_CASE("the space asked for before a package is unpacked", "[gui][opkgfailure]")
{
	const std::string out =
		"Installing big (1.0) on root.\n"
		" * verify_pkg_installable: Only have 1876kb available on filesystem /, pkg big needs 2930\n"
		" * opkg_solver_install: Cannot install package big.\n";
	CHECK(opkgfailure::reason(out) == NO_SPACE);
}

TEST_CASE("a package or a list that could not be fetched", "[gui][opkgfailure]")
{
	SECTION("the feed does not have the file any more")
	{
		const std::string out =
			"Installing lost (1.0) on root.\n"
			"Downloading http://feed/lost_1.0_all.ipk.\n"
			" * opkg_validate_cached_file: Failed to download http://feed/lost_1.0_all.ipk headers: HTTP response code said error.\n"
			" * opkg_install_pkg: Failed to download lost. Perhaps you need to run 'opkg update'?\n"
			" * opkg_solver_install: Cannot install package lost.\n";
		CHECK(opkgfailure::failed(255, out));
		CHECK(opkgfailure::reason(out) == DOWNLOAD);
	}

	SECTION("the file in the feed is a newer one")
	{
		const std::string out =
			"Installing newer (1.0) on root.\n"
			"Downloading http://feed/newer_1.0_all.ipk.\n"
			" * pkg_verify: File size mismatch: /var/cache/opkg/newer_1.0_all.ipk is 560 bytes, expecting 564 bytes\n"
			"Removing corrupt package file /var/cache/opkg/newer_1.0_all.ipk.\n"
			" * opkg_install_pkg: Failed to download newer. Perhaps you need to run 'opkg update'?\n";
		CHECK(opkgfailure::reason(out) == DOWNLOAD);
	}

	SECTION("the server does not answer an update of the lists")
	{
		const std::string out =
			"Downloading http://feed/Packages.gz.\n"
			" * opkg_validate_cached_file: Failed to download http://feed/Packages.gz headers: Could not connect to server.\n";
		CHECK(opkgfailure::failed(1, out));
		CHECK(opkgfailure::reason(out) == DOWNLOAD);
	}
}

TEST_CASE("a text the window breaks at the end of its first line is found", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::reason(
		" * opkg_validate_cached_file: Failed to downl\n"
		"oad http://feed/Packages.gz headers: Could not connect to server.\n") == DOWNLOAD);
	CHECK(opkgfailure::reason(
		"Warning when extracting archive entry '/usr/share/big/file': Write failed (err\n"
		"no=28)\n") == NO_SPACE);
}

TEST_CASE("other errors have no reason of their own", "[gui][opkgfailure]")
{
	const std::string script =
		"Installing plugin (1.0) on root.\n"
		"Configuring plugin.\n"
		" * pkg_run_script: package \"plugin\" postinst script returned status 1.\n"
		" * opkg_configure: plugin.postinst returned 1.\n";
	CHECK(opkgfailure::failed(255, script));
	CHECK(opkgfailure::reason(script) == OTHER);

	const std::string clash =
		" * check_data_file_clashes: Package clash wants to install file /usr/share/fine/file\n"
		"\tBut that file is already provided by package  * fine\n";
	CHECK(opkgfailure::reason(clash) == OTHER);

	CHECK(opkgfailure::failed(255, ""));
	CHECK(opkgfailure::reason("") == OTHER);
}

TEST_CASE("a command that did its work is no failure", "[gui][opkgfailure]")
{
	CHECK_FALSE(opkgfailure::failed(0, ""));
	CHECK_FALSE(opkgfailure::failed(0,
		"Installing fine (1.0) on root.\n"
		"Downloading http://feed/fine_1.0_all.ipk.\n"
		"Configuring fine.\n"));
	// what a script writes about a download of its own does not count against the exit status
	CHECK_FALSE(opkgfailure::failed(0,
		"Configuring fine.\n"
		"Failed to download the logo, keeping the old one\n"));
	// another error of the system in a line that goes on with a warning
	CHECK_FALSE(opkgfailure::failed(0,
		"Warning when extracting archive entry '/usr/bin/fine': Can't set user=0/group=0 for /usr/bin/fine (errno=1)\n"));
}

TEST_CASE("the errors in an output, without what opkg puts in front of them", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::errors(
		"Downloading http://one/Packages.gz.\n"
		" * opkg_validate_cached_file: Failed to download http://one/Packages.gz headers: Could not connect to server.\n"
		"Downloading http://two/Packages.gz.\n"
		"Updated source 'two'.\n"
		"Downloading http://three/Packages.gz.\n"
		" * opkg_validate_cached_file: Failed to download http://three/Packages.gz headers: HTTP response code said error.\n") ==
		"Failed to download http://one/Packages.gz headers: Could not connect to server.\n"
		"Failed to download http://three/Packages.gz headers: HTTP response code said error.");

	// the mark counts only at the beginning of a line
	CHECK(opkgfailure::errors(
		" * check_data_file_clashes: Package clash wants to install file /usr/share/fine/file\n"
		"\tBut that file is already provided by package  * fine\n") ==
		"Package clash wants to install file /usr/share/fine/file");
}

TEST_CASE("an error opkg writes without a line break ends where the next feed begins", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::errors(
		"Downloading http://one/Packages.gz.\n"
		" * open_compressed_file: Failed to open compressed file '/var/cache/opkg/1_Packages.gz': truncated gzip input (errno=-1)\n"
		" * pkg_src_download: Couldn't decompress feed for source one.Downloading http://two/Packages.gz.\n"
		" * open_compressed_file: Failed to open compressed file '/var/cache/opkg/2_Packages.gz': truncated gzip input (errno=-1)\n"
		" * pkg_src_download: Couldn't decompress feed for source two.") ==
		"Failed to open compressed file '/var/cache/opkg/1_Packages.gz': truncated gzip input (errno=-1)\n"
		"Couldn't decompress feed for source one.\n"
		"Failed to open compressed file '/var/cache/opkg/2_Packages.gz': truncated gzip input (errno=-1)\n"
		"Couldn't decompress feed for source two.");
}

TEST_CASE("the names of a list that opkg writes into one line", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::errors(
		" * check_conflicts_for: The following packages conflict with peace:\n"
		" * check_conflicts_for: \tersatz * check_conflicts_for: \teither * check_conflicts_for: \tfine * \n"
		" * opkg_solver_install: Cannot install package peace.\n") ==
		"The following packages conflict with peace:\n"
		"ersatz, either, fine\n"
		"Cannot install package peace.");
	CHECK(opkgfailure::errors(
		" * check_conflicts_for: The following packages conflict with fine:\n"
		" * check_conflicts_for: \tersatz * \n") ==
		"The following packages conflict with fine:\n"
		"ersatz");

	// here without the name of the function
	CHECK(opkgfailure::errors(
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for fine:\n"
		" * \tnowhere (>= 3.0) * \tghost * \n") ==
		"Cannot satisfy the following dependencies for fine:\n"
		"nowhere (>= 3.0), ghost");
}

TEST_CASE("an error without the name of a function stays whole", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::errors(" * could not read the list: it is broken\n") == "could not read the list: it is broken");
	CHECK(opkgfailure::errors(" * broken\n") == "broken");
}

TEST_CASE("an output that marks no error is handed back as it is", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::errors("sh: opkg: not found\n") == "sh: opkg: not found\n");
	CHECK(opkgfailure::errors("") == "");
}

TEST_CASE("a package file with an older version than the installed one is turned down", "[gui][opkgfailure]")
{
	Refusal refusal = opkgfailure::refusal(0, "Not downgrading package fine on root from 1.0 to 0.9.\n", "fine", "0.9");
	CHECK(refusal.why == OLDER);
	CHECK(refusal.package == "fine");
	CHECK(refusal.installed == "1.0");
	CHECK(refusal.offered == "0.9");

	// a version can hold any of these characters
	refusal = opkgfailure::refusal(0,
		" * pkg_get_installed_files: Failed to open /var/lib/opkg/info/other.list: No such file or directory.\n"
		"Not downgrading package neutrino-plugin-a+b on root from 1:3.81+git12+0123abc-r1.2 to 1:3.80~rc1+git9+fedcba9-r0.\n",
		"neutrino-plugin-a+b", "1:3.80~rc1+git9+fedcba9-r0");
	CHECK(refusal.why == OLDER);
	CHECK(refusal.package == "neutrino-plugin-a+b");
	CHECK(refusal.installed == "1:3.81+git12+0123abc-r1.2");
	CHECK(refusal.offered == "1:3.80~rc1+git9+fedcba9-r0");
}

TEST_CASE("a package file with the installed version is dropped at first", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::dropped(
		"Refusing to load file '/media/usb/fine_1.0_all.ipk' as it matches the installed version of fine (1.0).\n"
		"Unknown package '/media/usb/fine_1.0_all.ipk'.\n"
		" * opkg_solver_install: Cannot install package /media/usb/fine_1.0_all.ipk.\n"));
	// something else came first, and the installed package is another one that provides lib
	CHECK(opkgfailure::dropped(
		"Package old version 1.0 has no valid architecture, ignoring.\n"
		"Refusing to load file '/media/usb/lib_1.0_all.ipk' as it matches the installed version of provider (1.0).\n"
		"Unknown package '/media/usb/lib_1.0_all.ipk'.\n"
		" * opkg_solver_install: Cannot install package /media/usb/lib_1.0_all.ipk.\n"));

	CHECK_FALSE(opkgfailure::dropped("Installing fine (1.0) on root.\n"));
	CHECK_FALSE(opkgfailure::dropped("Not downgrading package fine on root from 1.0 to 0.9.\n"));
	CHECK_FALSE(opkgfailure::dropped(
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Package lib (1.0) installed in root is up to date.\n"));
	CHECK_FALSE(opkgfailure::dropped(""));
	// a name of a file that holds the text
	CHECK_FALSE(opkgfailure::dropped("Unknown package '/media/usb/Refusing to load file 'x'.ipk'.\n"));

	// with --force-reinstall, opkg names the version twice
	CHECK(opkgfailure::refusal(0,
		"Reinstalling fine (1.0) on root.\n"
		"Installing fine (1.0) on root.\n", "fine", "1.0").why == ACCEPTED);
}

TEST_CASE("a package file is turned down when it would break a dependency", "[gui][opkgfailure]")
{
	// the package is installed: opkg ends with 0
	Refusal refusal = opkgfailure::refusal(0,
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Package lib (1.0) installed in root is up to date.\n", "lib", "0.9");
	CHECK(refusal.why == NEEDED);
	CHECK(refusal.package == "lib");

	// it is not, and the version of a feed would break the dependency too
	CHECK(opkgfailure::refusal(255,
		"Not selecting rev 1.0 as installing it would break existing dependencies.\n"
		"Not selecting rev 0.9 as installing it would break existing dependencies.\n"
		"Unknown package 'rev'.\n"
		" * opkg_solver_install: Cannot install package rev.\n", "rev", "0.9-r1").why == NEEDED);

	// opkg names the version without its epoch and its revision here; other packages that provide lib come as well
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Not selecting alib 3.0 as installing it would break existing dependencies.\n"
		"Not selecting lib-ng 2.0 as installing it would break existing dependencies.\n"
		"Package lib (1.0) installed in root is up to date.\n", "lib", "2:0.9-r7").why == NEEDED);
}

TEST_CASE("a package file for another architecture is turned down", "[gui][opkgfailure]")
{
	// the package is installed: opkg ends with 0
	Refusal refusal = opkgfailure::refusal(0,
		"Not selecting foreign 1.0 due to incompatible architecture.\n"
		"Package foreign (0.9) installed in root is up to date.\n", "foreign", "1.0");
	CHECK(refusal.why == FOREIGN);
	CHECK(refusal.package == "foreign");

	// it is not
	CHECK(opkgfailure::refusal(255,
		"Not selecting foreign 1.0 due to incompatible architecture.\n"
		"Unknown package 'foreign'.\n"
		" * opkg_solver_install: Cannot install package foreign.\n", "foreign", "1.0").why == FOREIGN);

	// a feed has the same version, and it does not fit either; its line can come first or last
	CHECK(opkgfailure::refusal(0,
		"Not selecting foreign 1.0 due to incompatible architecture.\n"
		"Not selecting foreign 1.0 as installing it would break existing dependencies.\n"
		"Package foreign (0.9) installed in root is up to date.\n", "foreign", "1.0-r1").why == FOREIGN);
	CHECK(opkgfailure::refusal(0,
		"Not selecting foreign 1.0 as installing it would break existing dependencies.\n"
		"Not selecting foreign 1.0 due to incompatible architecture.\n"
		"Package foreign (0.9) installed in root is up to date.\n", "foreign", "1.0-r1").why == FOREIGN);
}

TEST_CASE("a version of a feed in place of the package file is no success", "[gui][opkgfailure]")
{
	// the package is installed, and a feed has a newer version
	CHECK(opkgfailure::refusal(0,
		"Not selecting fine 2.0 due to incompatible architecture.\n"
		"Upgrading fine from 1.0 to 1.1 on root.\n"
		"Installing fine (1.1) on root.\n", "fine", "2.0").why == FOREIGN);
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Upgrading lib from 1.0 to 1.1-r1 on root.\n"
		"Installing lib (1.1) on root.\n", "lib", "0.9-r7").why == NEEDED);

	// it is not installed
	CHECK(opkgfailure::refusal(0,
		"Not selecting fine 2.0 due to incompatible architecture.\n"
		"Installing fine (1.1) on root.\n", "fine", "2.0").why == FOREIGN);
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Installing lib (1.1) on root.\n", "lib", "0.9-r7").why == NEEDED);

	// the version of the feed differs in the revision only
	CHECK(opkgfailure::refusal(0,
		"Not selecting rev 1.0 due to incompatible architecture.\n"
		"Installing rev (1.0) on root.\n", "rev", "1.0-r1").why == FOREIGN);
	CHECK(opkgfailure::refusal(0,
		"Not selecting rev 1.0 due to incompatible architecture.\n"
		"Upgrading rev from 1.0-r0 to 1.0-r2 on root.\n"
		"Installing rev (1.0) on root.\n", "rev", "1.0-r1").why == FOREIGN);

	CHECK(opkgfailure::refusal(0,
		"Not selecting rev 1.0 as installing it would break existing dependencies.\n"
		"Upgrading rev from 1.0-r2 to 1.0-r3 on root.\n"
		"Installing rev (1.0) on root.\n", "rev", "1.0-r1").why == NEEDED);
	CHECK(opkgfailure::refusal(0,
		"Not selecting rev 1.0 as installing it would break existing dependencies.\n"
		"Downgrading rev from 1.0-r3 to 1.0-r2 on root.\n"
		"Installing rev (1.0) on root.\n", "rev", "1.0-r1").why == NEEDED);

	// or not at all: the feed has it for this architecture
	CHECK(opkgfailure::refusal(0,
		"Not selecting fine 2.0 due to incompatible architecture.\n"
		"Installing fine (2.0) on root.\n", "fine", "2.0").why == FOREIGN);
	CHECK(opkgfailure::refusal(0,
		"Not selecting fine 2.0 due to incompatible architecture.\n"
		"Upgrading fine from 1.0 to 2.0 on root.\n"
		"Installing fine (2.0) on root.\n", "fine", "2.0").why == FOREIGN);
	CHECK(opkgfailure::refusal(0,
		"Not selecting fine 2.0 due to incompatible architecture.\n"
		"Not downgrading package fine on root from 3.0 to 2.0.\n", "fine", "2.0").why == FOREIGN);

	// or it is an older one that opkg leaves
	CHECK(opkgfailure::refusal(0,
		"Not selecting fine 2.0 due to incompatible architecture.\n"
		"Not downgrading package fine on root from 1.0 to 0.9.\n", "fine", "2.0").why == FOREIGN);

	// even if opkg does not say why
	CHECK(opkgfailure::refusal(0,
		"Upgrading fine from 1.0 to 1.1-r2 on root.\n"
		"Installing fine (1.1) on root.\n", "fine", "1.1-r1").why == REFUSED);
	CHECK(opkgfailure::refusal(0, "Installing fine (1.1) on root.\n", "fine", "2.0").why == REFUSED);
}

TEST_CASE("a package file opkg takes is not turned down", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::refusal(0, "Installing fine (1.0) on root.\n", "fine", "1.0").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0,
		"Upgrading fine from 0.9 to 1.0 on root.\n"
		"Installing fine (1.0) on root.\n", "fine", "1.0").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0,
		"Upgrading rev from 1.0-r2 to 1:0.5-r1 on root.\n"
		"Installing rev (0.5) on root.\n", "rev", "1:0.5-r1").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0,
		"Downgrading fine from 1.0 to 0.9 on root.\n"
		"Installing fine (0.9) on root.\n", "fine", "0.9").why == ACCEPTED);

	// a feed has a version that does not fit, the file has the installed one
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		"Reinstalling lib (1.0-r1) on root.\n"
		"Installing lib (1.0) on root.\n", "lib", "1.0-r1").why == ACCEPTED);
	// that of the feed differs in the revision only
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 1.0 as installing it would break existing dependencies.\n"
		"Upgrading lib from 1.0-r2 to 1.0-r3 on root.\n"
		"Installing lib (1.0) on root.\n", "lib", "1.0-r3").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 1.0 as installing it would break existing dependencies.\n"
		"Reinstalling lib (1.0-r2) on root.\n"
		"Installing lib (1.0) on root.\n", "lib", "1.0-r2").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 1.0 as installing it would break existing dependencies.\n"
		"Downgrading lib from 1.0-r3 to 1.0-r2 on root.\n"
		"Installing lib (1.0) on root.\n", "lib", "1.0-r2").why == ACCEPTED);
	// and the package is not installed, so nothing names the revision of the file
	CHECK(opkgfailure::refusal(0,
		"Not selecting rev 1.0 as installing it would break existing dependencies.\n"
		"Installing rev (1.0) on root.\n", "rev", "1.0-r3").why == ACCEPTED);

	// what it needs comes first, even in an older version, and may be passed over in others
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 1.0 as installing it would break existing dependencies.\n"
		"Installing lib (0.9) on root.\n"
		"Installing app (1.0) on root.\n", "app", "1.0").why == ACCEPTED);
}

TEST_CASE("the version of a package file without its epoch and its revision", "[gui][opkgfailure]")
{
	CHECK(opkgfailure::refusal(0, "Installing rev (0.5) on root.\n", "rev", "1:0.5-r1").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0, "Installing neutrino-a (3.80-rc1+git9+fedcba9) on root.\n",
		"neutrino-a", "3.80-rc1+git9+fedcba9-r0").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0, "Installing rev (0.5) on root.\n", "rev", "12:0.5").why == ACCEPTED);

	// a colon behind anything else than digits belongs to the version
	CHECK(opkgfailure::refusal(0, "Installing colon (1.2:git) on root.\n", "colon", "1.2:git-r0").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0, "Installing colon (git) on root.\n", "colon", "1.2:git-r0").why == REFUSED);
	CHECK(opkgfailure::refusal(0, "Installing colon (2:git) on root.\n", "colon", "1:2:git-r0").why == ACCEPTED);
}

TEST_CASE("a dry run that fails accepts no package file", "[gui][opkgfailure]")
{
	// opkg names the version it chose before it finds out
	CHECK(opkgfailure::refusal(255,
		"Upgrading fine from 1.0 to 1.4 on root.\n"
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for fine:\n"
		" * \tnowhere (>= 3.0) * \tghost * \n"
		" * opkg_solver_install: Cannot install package fine.\n", "fine", "1.4").why == REFUSED);
	CHECK(opkgfailure::refusal(255,
		"Upgrading fine from 1.0 to 1.5 on root.\n"
		" * check_conflicts_for: The following packages conflict with fine:\n"
		" * check_conflicts_for: \tersatz * \n"
		" * opkg_solver_install: Cannot install package fine.\n", "fine", "1.5").why == REFUSED);
	CHECK(opkgfailure::refusal(255,
		"Installing tips (1.3) on root.\n"
		" * verify_pkg_installable: Only have 32744kb available on filesystem /, pkg tips needs 976563\n"
		" * opkg_solver_install: Cannot install package tips.\n", "tips", "1.3").why == REFUSED);
	CHECK(opkgfailure::refusal(255,
		"Reinstalling size (1.0-r2) on root.\n"
		"Installing size (1.0) on root.\n"
		" * verify_pkg_installable: Only have 6756kb available on filesystem /, pkg size needs 976563\n"
		" * opkg_solver_install: Cannot install package size.\n", "size", "1.0-r2").why == REFUSED);

	// it was cut off
	CHECK(opkgfailure::refusal(-1, "Installing fine (1.0) on root.\n", "fine", "1.0").why == REFUSED);

	// that a feed has a version that does not fit is not the reason then
	CHECK(opkgfailure::refusal(255,
		"Not selecting lib 1.0 as installing it would break existing dependencies.\n"
		"Upgrading lib from 1.0-r2 to 1.0-r3 on root.\n"
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for lib:\n"
		" * \tnowhere * \n"
		" * opkg_solver_install: Cannot install package lib.\n", "lib", "1.0-r3").why == REFUSED);
}

TEST_CASE("opkg has to say that it installs the package file", "[gui][opkgfailure]")
{
	// the package is on hold, opkg ends with 0
	Refusal refusal = opkgfailure::refusal(0,
		"Ignoring preferred package fine 1.2 due to held package fine 1.0.\n"
		"Package fine (1.0) installed in root is up to date.\n", "fine", "1.2");
	CHECK(refusal.why == REFUSED);
	CHECK(refusal.package == "fine");
	CHECK(refusal.offered == "1.2");

	// another opkg is running
	CHECK(opkgfailure::refusal(255,
		" * opkg_lock: Could not lock /run/opkg.lock: Resource temporarily unavailable.\n"
		" * opkg_cmd_exec: Command failed to capture privilege lock: Resource temporarily unavailable.\n", "fine", "1.0").why == REFUSED);
	// or it did not run at all
	CHECK(opkgfailure::refusal(-1, "", "fine", "1.0").why == REFUSED);
	CHECK(opkgfailure::refusal(0, "", "fine", "1.0").why == REFUSED);

	// what the package needs can not be had: that is an error of its own
	CHECK(opkgfailure::refusal(255,
		"Not selecting lib 0.9 as installing it would break existing dependencies.\n"
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for app:\n"
		" * \tlib (= 0.9) * \n"
		" * opkg_solver_install: Cannot install package app.\n", "app", "1.0").why == REFUSED);

	// a file that is no package has neither a name nor a version
	refusal = opkgfailure::refusal(255,
		" * open_outer: Failed to open package '/media/usb/broken.ipk': Unrecognized archive format (errno=84)\n"
		" * open_outer: Failed to open package '/media/usb/broken.ipk': Unrecognized archive format (errno=84)\n"
		" * pkg_extract_control_file_to_stream: Failed to extract control.tar.* from package '/media/usb/broken.ipk'.\n"
		" * pkg_init_from_file: Failed to extract control file from /media/usb/broken.ipk.\n", "", "");
	CHECK(refusal.why == REFUSED);
	CHECK(opkgfailure::refusal(0, "Installing  () on root.\n", "", "").why == REFUSED);
}

TEST_CASE("what opkg says of another package is not about the file", "[gui][opkgfailure]")
{
	// names that begin or end alike
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib-extra 0.9 as installing it would break existing dependencies.\n"
		"Package lib (1.0) installed in root is up to date.\n", "lib", "0.9").why == REFUSED);
	CHECK(opkgfailure::refusal(0,
		"Installing lib-extra (0.9) on root.\n"
		"Installing extra-lib (0.9) on root.\n"
		"Upgrading lib-extra from 0.8 to 0.9 on root.\n"
		"Reinstalling lib-extra (0.9) on root.\n"
		"Not downgrading package lib-extra on root from 1.0 to 0.9.\n", "lib", "0.9").why == REFUSED);

	// versions that do
	CHECK(opkgfailure::refusal(0,
		"Not selecting lib 0.9.1 due to incompatible architecture.\n"
		"Installing lib (0.9) on root.\n", "lib", "0.9").why == ACCEPTED);
	CHECK(opkgfailure::refusal(0, "Installing lib (0.9.1) on root.\n", "lib", "0.9").why == REFUSED);
	CHECK(opkgfailure::refusal(0, "Upgrading lib from 0.8 to 0.9.1 on root.\n", "lib", "0.9").why == REFUSED);
	CHECK(opkgfailure::refusal(0, "Not downgrading package lib on root from 1.0 to 0.9.1.\n", "lib", "0.9").why == REFUSED);
}

TEST_CASE("an answer holds for the same versions only", "[gui][opkgfailure]")
{
	const Refusal asked = opkgfailure::refusal(0, "Not downgrading package fine on root from 1.0 to 0.9.\n", "fine", "0.9");
	CHECK(asked == opkgfailure::refusal(0, "Not downgrading package fine on root from 1.0 to 0.9.\n", "fine", "0.9"));

	CHECK_FALSE(asked == opkgfailure::refusal(0, "Not downgrading package fine on root from 1.1 to 0.9.\n", "fine", "0.9"));
	CHECK_FALSE(asked == opkgfailure::refusal(0, "Not downgrading package fine on root from 1.0 to 0.8.\n", "fine", "0.8"));
	CHECK_FALSE(asked == opkgfailure::refusal(0, "Not downgrading package good on root from 1.0 to 0.9.\n", "good", "0.9"));
	CHECK_FALSE(asked == opkgfailure::refusal(0, "Installing fine (0.9) on root.\n", "fine", "0.9"));
	CHECK_FALSE(opkgfailure::refusal(255, "Not selecting fine 0.9 due to incompatible architecture.\n", "fine", "0.9")
		== opkgfailure::refusal(0, "Installing fine (0.9) on root.\n", "fine", "0.9"));
}
