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

using opkgfailure::DOWNLOAD;
using opkgfailure::NOT_SAVED;
using opkgfailure::NO_SPACE;
using opkgfailure::OTHER;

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
