/*
 * opkg_failure.cpp - whether an opkg command failed, and why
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
 */

#include "opkg_failure.h"

#include <algorithm>
#include <sstream>

namespace opkgfailure
{

namespace
{

/* What an output holds when a file system is full. */
const char *const kNoSpace[] =
{
	// a file of a package did not fit; 28 is ENOSPC
	"(errno=28)",
	// a file opkg keeps its records in
	"No space left on device",
	// a download while it comes in
	"Failed writing received data to disk",
	/* a download so small that it is written only when its file is closed;
	   an empty file in the feed, or one that a broken download left in
	   opkg's cache, looks the same */
	" is 0 bytes, expecting ",
	// what opkg checks before it unpacks a package whose installed size the feed names
	"kb available on filesystem "
};

/* What it holds when a download could not be saved: no file can be created
   any more, or the file system is read-only. */
const char *const kNotSaved[] =
{
	"Failed to open cache file ",
	"Failed to open destination file "
};

const char kDownload[] = "Failed to download ";

// what opkg puts in front of an error
const char kMark[] = " * ";

// for a file that was not unpacked as it should be: no error for opkg, so it comes without the mark
const char kFileWarning[] = "Warning when extracting archive entry ";

template <size_t N>
bool holdsOneOf(const std::string &text, const char *const (&list)[N])
{
	for (size_t i = 0; i < N; i++)
		if (text.find(list[i]) != std::string::npos)
			return true;
	return false;
}

/* The terminal window breaks the first line at its width, so a text may go on
   in the next line. */
Reason namedIn(std::string text)
{
	text.erase(std::remove(text.begin(), text.end(), '\n'), text.end());

	if (holdsOneOf(text, kNoSpace))
		return NO_SPACE;
	if (holdsOneOf(text, kNotSaved))
		return NOT_SAVED;
	return text.find(kDownload) != std::string::npos ? DOWNLOAD : OTHER;
}

/* What opkg wrote about errors, without its progress and without what the
   scripts of the packages wrote. The last text of a script can stand in front
   of it, as not every script ends it with a line break. */
std::string ownErrors(const std::string &output)
{
	std::string own;
	std::istringstream in(output);
	std::string line;

	while (std::getline(in, line))
	{
		size_t begin = line.find(kMark);
		if (begin == std::string::npos)
			begin = line.find(kFileWarning);
		if (begin != std::string::npos)
			own += line.substr(begin);
	}
	return own;
}

// What stands between two texts in a line, nothing if one of them is not there.
std::string between(const std::string &line, const std::string &left, const std::string &right)
{
	size_t begin = line.find(left);
	if (begin == std::string::npos)
		return "";
	begin += left.size();
	const size_t end = line.find(right, begin);
	return end == std::string::npos ? "" : line.substr(begin, end - begin);
}

bool startsWith(const std::string &line, const std::string &text)
{
	return line.compare(0, text.size(), text) == 0;
}

/* "a, b" for "\ta * check_conflicts_for: \tb * ": opkg writes the names of a
   list into one line, each behind a tab, with its mark in between. */
std::string namesOf(const std::string &line)
{
	const std::string mark = kMark;
	std::string names;

	for (size_t begin = 0; begin < line.size();)
	{
		const size_t end = std::min(line.find(mark, begin), line.size());
		const size_t tab = line.find('\t', begin);
		if (tab < end)
			names += (names.empty() ? "" : ", ") + line.substr(tab + 1, end - tab - 1);
		begin = end + mark.size();
	}
	return names;
}

// "1.0" for "2:1.0-r3", as opkg names a version where it leaves out the rest
std::string withoutEpochAndRevision(const std::string &version)
{
	// a colon ends an epoch only if there are nothing but digits in front of it
	const size_t colon = version.find_first_not_of("0123456789");
	const size_t begin = colon != std::string::npos && version[colon] == ':' ? colon + 1 : 0;
	return version.substr(begin, version.rfind('-') - begin);
}

} // namespace

Reason reason(const std::string &output)
{
	const Reason own = namedIn(ownErrors(output));
	return own != OTHER ? own : namedIn(output);
}

bool failed(int status, const std::string &output)
{
	return status != 0 || namedIn(ownErrors(output)) == NO_SPACE;
}

std::string errors(const std::string &output)
{
	const std::string mark = kMark;
	std::string found;
	std::istringstream in(output);
	std::string line;

	while (std::getline(in, line))
	{
		if (line.compare(0, mark.size(), mark) != 0)
			continue;
		line.erase(0, mark.size());

		// the name of a function is one word
		const size_t colon = line.find(": ");
		if (colon != std::string::npos && line.find(' ') > colon)
			line.erase(0, colon + 2);
		if (line[0] == '\t')
			line = namesOf(line);

		/* opkg ends the error about a list it can not unpack without a
		   line break, and goes on with the next feed */
		const size_t next = line.find(".Downloading ");
		if (next != std::string::npos)
			line.erase(next + 1);

		if (!found.empty())
			found += '\n';
		found += line;
	}
	return found.empty() ? output : found;
}

bool dropped(const std::string &output)
{
	return ('\n' + output).find("\nRefusing to load file '") != std::string::npos;
}

Refusal refusal(int status, const std::string &output, const std::string &package, const std::string &version)
{
	Refusal ret;
	if (package.empty())
		return ret;
	ret.package = package;
	ret.offered = version;

	/* opkg names the version it chose before it looks at the space and, if
	   another version is installed, at conflicts and dependencies as well */
	const RefusalReason chosen = status == 0 ? ACCEPTED : REFUSED;
	const std::string short_version = withoutEpochAndRevision(version);
	std::istringstream in(output);
	std::string line;

	while (std::getline(in, line))
	{
		// Each version opkg passes over is named first. A feed can have the one of the file as well.
		if (startsWith(line, "Not selecting " + package + ' ' + short_version + ' '))
		{
			/* This is the file: when opkg reads the list of a feed, it drops
			   what is for an architecture without a priority. A negative one,
			   which would keep it until here, is not in use. What follows is
			   about other versions, even if one of them has the same number. */
			if (line.find(" due to incompatible architecture.") != std::string::npos)
			{
				ret.why = FOREIGN;
				return ret;
			}
			if (line.find(" as installing it would break existing dependencies.") != std::string::npos)
				ret.why = NEEDED;
		}
		// Then comes what becomes of the package. If another version is installed, both are named in full.
		else if (startsWith(line, "Upgrading " + package + " from ") || startsWith(line, "Downgrading " + package + " from "))
		{
			if (line.find(" to " + version + " on ") != std::string::npos)
				ret.why = chosen;
			return ret;
		}
		else if (startsWith(line, "Not downgrading package " + package + " on "))
		{
			if (between(line + '\n', " to ", ".\n") == version)
			{
				ret.why = OLDER;
				ret.installed = between(line, " from ", " to ");
			}
			return ret;
		}
		/* If none is installed, only this comes. When a version like that
		   of the file was passed over, this can still be the file. */
		else if (startsWith(line, "Installing " + package + " ("))
		{
			if (line.find(" (" + short_version + ") on ") != std::string::npos)
				ret.why = chosen;
			return ret;
		}
	}
	return ret;
}

} // namespace opkgfailure
