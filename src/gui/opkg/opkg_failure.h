/*
 * opkg_failure.h - whether an opkg command failed, and why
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
 * The exit status of opkg does not say why a command failed, and it is 0
 * even if a file of a package did not fit on the file system: opkg goes on
 * and takes the package for installed. It is 0 as well if opkg turns down a
 * package and leaves the installed version. Only the lines it writes tell.
 * They are in English whatever the language of the system.
 */

#ifndef __opkg_failure_h__
#define __opkg_failure_h__

#include <string>

namespace opkgfailure
{

enum Reason
{
	OTHER,		// none of those below
	NO_SPACE,	// a file system is full
	NOT_SAVED,	// a download could not be saved, opkg does not say why
	DOWNLOAD	// a package or a package list could not be fetched
};

/* What the output of a command that failed names as the reason. What opkg
   writes itself goes before what the scripts of the packages write. */
Reason reason(const std::string &output);

/* Whether a command failed, by its exit status and its output. With a status
   of 0, a full file system counts only if opkg itself writes of it: a script
   may have coped with one. */
bool failed(int status, const std::string &output);

/* The errors in the output, one per line, without what opkg puts in front of
   each: " * " and the function that reports it. The names of a list come with
   commas between them. If no line is marked like that, the output as it is. */
std::string errors(const std::string &output);

// Why opkg does not install a package file that it is told to install.
enum RefusalReason
{
	ACCEPTED,	// it does install the file
	OLDER,		// the installed version is newer
	NEEDED,		// it takes a dependency of an installed package for broken then
	FOREIGN,	// the file is for another architecture
	REFUSED		// none of those, or opkg does not get that far
};

struct Refusal
{
	RefusalReason why;
	std::string package;
	std::string offered;	// the version in the file
	std::string installed;	// with OLDER, the installed version

	Refusal() : why(REFUSED) {}

	bool operator==(const Refusal &other) const
	{
		return why == other.why && package == other.package && offered == other.offered && installed == other.installed;
	}
};

/* Whether opkg dropped a package file because the version in it is installed.
   It takes such a file only with --force-reinstall. */
bool dropped(const std::string &output);

/* What opkg makes of a file with this version of the package, from a dry run
   that did not drop it. When opkg turns a file down, it goes on with the
   versions in the feeds and may install one of those. So a file is accepted
   only if the output says that this very version is to be installed and the
   dry run did not fail after that. For a package that is not installed, opkg
   leaves out epoch and revision there. So if a feed has a version that differs
   from the file only in those, and an installed package goes with one of the
   two only, the file counts as accepted although opkg may take the one of the
   feed. */
Refusal refusal(int status, const std::string &output, const std::string &package, const std::string &version);

} // namespace opkgfailure

#endif
