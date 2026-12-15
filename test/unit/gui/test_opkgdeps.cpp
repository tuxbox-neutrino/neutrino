/*
 * test_opkgdeps.cpp - tests for reading the dependencies opkg could not
 * satisfy out of what an install wrote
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
 * The outputs have the form opkg 0.5.0 gives them in a pipe, standard
 * error at once and standard output at its end: a report line for the
 * package, then one line with each dependency behind " * " and a tab. opkg
 * 0.3 collected its errors and wrote them at the end, under "Collected
 * errors:", with the same two lines. The terminal window of the package
 * manager shows a tab as a space and breaks the first line of the output at
 * its width when no line feed came before.
 */

#include "support/catch.hpp"

#include <string>
#include <vector>

#include <gui/opkg/opkg_deps.h>

namespace
{

typedef std::vector<std::string> Names;

const std::string kNeedy =
	" * calculate_dependencies_for: Cannot satisfy the following dependencies for needy:\n"
	" * \tmissing-lib (>= 1.2) * \tother-missing * \n"
	" * opkg_solver_install: Cannot install package needy.\n";

} // namespace

TEST_CASE("the report names the package and each dependency it lacks", "[gui][opkgdeps]")
{
	const opkgdeps::Unsatisfied u = opkgdeps::unsatisfied(kNeedy);
	CHECK(u.packages == Names{"needy"});
	CHECK(u.missing == Names{"missing-lib (>= 1.2)", "other-missing"});
}

TEST_CASE("alternatives stay one dependency", "[gui][opkgdeps]")
{
	const std::string out =
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for localneedy:\n"
		" * \tmissing-lib (>= 1.2) | alt-lib * \tother-missing * \n"
		" * opkg_solver_install: Cannot install package localneedy.\n"
		"Reinstalling localneedy (2.0) on root.\n";
	const opkgdeps::Unsatisfied u = opkgdeps::unsatisfied(out);
	CHECK(u.packages == Names{"localneedy"});
	CHECK(u.missing == Names{"missing-lib (>= 1.2) | alt-lib", "other-missing"});
}

TEST_CASE("the collected errors of opkg 0.3 are read the same way", "[gui][opkgdeps]")
{
	const std::string out =
		"Collected errors:\n"
		" * satisfy_dependencies_for: Cannot satisfy the following dependencies for needy:\n"
		" * \tmissing-lib (>= 1.2) * \tother-missing * \n"
		" * opkg_install: Cannot install package needy.\n";
	const opkgdeps::Unsatisfied u = opkgdeps::unsatisfied(out);
	CHECK(u.packages == Names{"needy"});
	CHECK(u.missing == Names{"missing-lib (>= 1.2)", "other-missing"});
}

TEST_CASE("an output without the report has nothing unsatisfied", "[gui][opkgdeps]")
{
	CHECK(opkgdeps::unsatisfied("").missing.empty());
	CHECK(opkgdeps::unsatisfied("Package fine (1.0) installed in root is up to date.\n").missing.empty());

	const opkgdeps::Unsatisfied u = opkgdeps::unsatisfied(
		" * verify_pkg_installable: Only have 100kb available on filesystem /, pkg big needs 900\n"
		" * opkg_solver_install: Cannot install package big.\n"
		"Installing big (1.0) on root.\n");
	CHECK(u.packages.empty());
	CHECK(u.missing.empty());
}

TEST_CASE("a report line without the dependencies after it counts for nothing", "[gui][opkgdeps]")
{
	const std::string head = " * calculate_dependencies_for: Cannot satisfy the following dependencies for needy:\n";

	opkgdeps::Unsatisfied u = opkgdeps::unsatisfied(head);
	CHECK(u.packages.empty());
	CHECK(u.missing.empty());

	// a second report right behind the first is not taken for its dependencies
	u = opkgdeps::unsatisfied(head + kNeedy);
	CHECK(u.packages == Names{"needy"});
	CHECK(u.missing == Names{"missing-lib (>= 1.2)", "other-missing"});

	// nor is another message of opkg, or a line without a '*'
	u = opkgdeps::unsatisfied(head + " * opkg_solver_install: Cannot install package needy.\n");
	CHECK(u.packages.empty());
	CHECK(u.missing.empty());
	u = opkgdeps::unsatisfied(head + "Reinstalling needy (1.0) on root.\n");
	CHECK(u.packages.empty());
	CHECK(u.missing.empty());
}

TEST_CASE("several reports give each package and each dependency once", "[gui][opkgdeps]")
{
	const std::string out = kNeedy +
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for other:\n"
		" * \tother-missing * \tthird-missing * \n" + kNeedy;
	const opkgdeps::Unsatisfied u = opkgdeps::unsatisfied(out);
	CHECK(u.packages == Names{"needy", "other"});
	CHECK(u.missing == Names{"missing-lib (>= 1.2)", "other-missing", "third-missing"});
}

TEST_CASE("the report is found in the text of the terminal window", "[gui][opkgdeps]")
{
	CHECK(opkgdeps::reported(kNeedy));

	// the first line broken at the width of the window, in the package name
	CHECK(opkgdeps::reported(
		" * calculate_dependencies_for: Cannot satisfy the following dependencies for neutrino-plugin-\n"
		"long-name:\n"
		" *  missing-lib (>= 1.2) *  other-missing * \n"));

	CHECK_FALSE(opkgdeps::reported(""));
	CHECK_FALSE(opkgdeps::reported(
		"Downloading http://feed.example/needy_1.0_all.ipk.\n"
		" * opkg_download_backend: Failed to download http://feed.example/needy_1.0_all.ipk: Timeout was reached.\n"));
}
