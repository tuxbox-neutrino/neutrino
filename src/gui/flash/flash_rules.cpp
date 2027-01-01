/*
 * flash_rules.cpp - what the flash manager decides from text alone
 *
 * Copyright (C) 2026 Tuxbox-Project
 *
 * License: GPL-2.0-or-later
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
 */

#include "flash_rules.h"


#include <algorithm>
#include <ctype.h>
#include <sstream>
#include <stdio.h>
#include <vector>

namespace flash_rules
{

namespace
{

struct Mount
{
	std::string id;
	std::string parent;	/* the id of the mount it is mounted on */
	std::string device;	/* major:minor */
	std::string root;	/* the directory of the file system it shows */
	std::string point;	/* where it is mounted */
	std::string type;	/* the type of the file system */
	std::string mode;	/* rw or ro, that of the file system itself */
};

/* mountinfo writes space, tab, newline and backslash as \ and three octal
 * digits. */
std::string unescape(const std::string &field)
{
	std::string out;
	for (size_t i = 0; i < field.length(); ++i)
	{
		if (field[i] == '\\' && i + 3 < field.length()
			&& field[i + 1] >= '0' && field[i + 1] <= '3'
			&& field[i + 2] >= '0' && field[i + 2] <= '7'
			&& field[i + 3] >= '0' && field[i + 3] <= '7')
		{
			out += (char)((field[i + 1] - '0') * 64 + (field[i + 2] - '0') * 8 + (field[i + 3] - '0'));
			i += 3;
		}
		else
			out += field[i];
	}
	return out;
}

std::vector<Mount> parseMountinfo(const std::string &text)
{
	std::vector<Mount> mounts;
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
	{
		std::istringstream fields(line);
		std::string id, parent, device, root, point;
		if (!(fields >> id >> parent >> device >> root >> point))
			continue;
		Mount m;
		m.id = id;
		m.parent = parent;
		m.device = device;
		m.root = unescape(root);
		m.point = unescape(point);
		/* Options and any number of further fields end at a dash. */
		std::string word;
		while (fields >> word && word != "-")
			;
		std::string source, options;
		fields >> m.type >> source >> options;
		m.mode = options.substr(0, options.find(','));
		mounts.push_back(m);
	}
	return mounts;
}

/* Whether path is dir or lies below it. */
bool isWithin(const std::string &path, const std::string &dir)
{
	if (dir == "/")
		return !path.empty() && path[0] == '/';
	return path == dir
		|| (path.length() > dir.length()
			&& path.compare(0, dir.length(), dir) == 0
			&& path[dir.length()] == '/');
}

/* The mount at the top of the table: the one at / whose parent is not in
 * it, or is the mount itself. */
int tableRoot(const std::vector<Mount> &mounts)
{
	for (size_t i = 0; i < mounts.size(); ++i)
	{
		if (mounts[i].point != "/")
			continue;
		bool parentListed = false;
		for (size_t j = 0; j < mounts.size() && !parentListed; ++j)
			parentListed = j != i && mounts[j].id == mounts[i].parent;
		if (!parentListed)
			return (int)i;
	}
	return -1;
}

/* The mount path lies on, followed from the top of the table down as a
 * lookup of the path goes: at each mount, on to the mount on it that holds
 * path. Of two, the one on the shorter point hides the other, and of two
 * on one point the later. */
int mountOf(const std::vector<Mount> &mounts, int top, const std::string &path)
{
	int at = top;
	for (size_t step = 0; step < mounts.size(); ++step)
	{
		int next = -1;
		for (size_t i = 0; i < mounts.size(); ++i)
		{
			if ((int)i == at || mounts[i].parent != mounts[at].id || !isWithin(path, mounts[i].point))
				continue;
			if (next < 0 || mounts[i].point.length() <= mounts[next].point.length())
				next = (int)i;
		}
		if (next < 0)
			break;
		at = next;
	}
	return at;
}

/* The numbers of a device as mountinfo writes them. */
std::string deviceName(unsigned int major, unsigned int minor)
{
	std::ostringstream device;
	device << major << ':' << minor;
	return device.str();
}

std::string trimmed(const std::string &s)
{
	size_t first = 0;
	while (first < s.length() && isspace((unsigned char)s[first]))
		++first;
	size_t last = s.length();
	while (last > first && isspace((unsigned char)s[last - 1]))
		--last;
	return s.substr(first, last - first);
}

std::string lowered(const std::string &value)
{
	std::string lower = value;
	for (size_t i = 0; i < lower.length(); ++i)
		lower[i] = (char)tolower((unsigned char)lower[i]);
	return lower;
}

bool isNameBoundary(char ch)
{
	return !isalnum((unsigned char)ch);
}

/* Whether token stands in name as a word of its own, in any case. */
bool containsNameToken(const std::string &name, const std::string &token)
{
	if (token.empty())
		return false;

	const std::string lowerName = lowered(name);
	const std::string lowerToken = lowered(token);
	size_t pos = 0;
	while ((pos = lowerName.find(lowerToken, pos)) != std::string::npos)
	{
		const bool leftOk = pos == 0 || isNameBoundary(lowerName[pos - 1]);
		const size_t right = pos + lowerToken.length();
		const bool rightOk = right >= lowerName.length() || isNameBoundary(lowerName[right]);
		if (leftOk && rightOk)
			return true;
		++pos;
	}
	return false;
}

/* Whether a file system of this type asks another host, or a program that
 * may do so. fuseblk is a disk of this box. */
bool isRemoteType(const std::string &type)
{
	static const char *const types[] = { "autofs", "cifs", "smb3", "smbfs", "ncpfs", "9p", "ceph", "afs", "fuse" };
	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i)
		if (type == types[i])
			return true;
	return type.compare(0, 3, "nfs") == 0 || type.compare(0, 5, "fuse.") == 0;
}

/* Whether mount i shows a disk or a part of one. btrfs gives its mounts
 * device numbers that name none. */
bool isDisk(const Mount &m)
{
	return !isRemoteType(m.type) && (m.device.compare(0, 2, "0:") != 0 || m.type == "btrfs");
}

/* Whether a mount above this one belongs to a network share. */
bool isBelowShare(const std::vector<Mount> &mounts, int at)
{
	for (size_t step = 0; step < mounts.size(); ++step)
	{
		int above = -1;
		for (size_t i = 0; i < mounts.size() && above < 0; ++i)
			if ((int)i != at && mounts[i].id == mounts[at].parent)
				above = (int)i;
		if (above < 0)
			return false;
		if (isRemoteType(mounts[above].type))
			return true;
		at = above;
	}
	return false;
}

bool allDigits(const std::string &s)
{
	for (size_t i = 0; i < s.length(); ++i)
		if (s[i] < '0' || s[i] > '9')
			return false;
	return !s.empty();
}

/* The number of a text of digits only, up to nine of them. */
int numberOf(const std::string &digits)
{
	int number = 0;
	for (size_t i = 0; i < digits.length(); ++i)
		number = number * 10 + (digits[i] - '0');
	return number;
}

bool parseVersion(const std::string &version, std::vector<int> &numbers)
{
	numbers.clear();
	size_t start = 0;
	while (true)
	{
		const size_t dot = version.find('.', start);
		const std::string field = version.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
		if (!allDigits(field) || field.length() > 9)
			return false;
		numbers.push_back(numberOf(field));
		if (dot == std::string::npos)
			return true;
		start = dot + 1;
	}
}

/* Whether build is a point in time written as YYYYMMDDhhmmss. Two of them
 * compare as their texts do. */
bool isBuildDate(const std::string &build)
{
	if (build.length() != 14 || !allDigits(build))
		return false;
	const int year = numberOf(build.substr(0, 4));
	const int month = numberOf(build.substr(4, 2));
	const int day = numberOf(build.substr(6, 2));
	static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (month < 1 || month > 12)
		return false;
	const bool leapYear = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	const int last = days[month - 1] + (month == 2 && leapYear ? 1 : 0);
	return day >= 1 && day <= last
		&& numberOf(build.substr(8, 2)) < 24
		&& numberOf(build.substr(10, 2)) < 60
		&& numberOf(build.substr(12, 2)) < 60;
}

/* The value of key in a text of lines key=value. */
std::string valueOf(const std::string &text, const std::string &key)
{
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
	{
		const size_t eq = line.find('=');
		if (eq != std::string::npos && trimmed(line.substr(0, eq)) == key)
			return trimmed(line.substr(eq + 1));
	}
	return "";
}

/* The value without the pair of quotes around it. */
std::string unquoted(const std::string &value)
{
	const size_t length = value.length();
	if (length < 2 || value[0] != value[length - 1] || (value[0] != '\'' && value[0] != '"'))
		return value;
	return trimmed(value.substr(1, length - 2));
}

/* The words of a start file or a kernel command line. They end at white
 * space, a zero byte or a quote. */
std::vector<std::string> startWords(const std::string &content)
{
	static const std::string separators(" \t\r\n\0'\"", 7);
	std::vector<std::string> words;
	size_t start = content.find_first_not_of(separators);
	while (start != std::string::npos)
	{
		const size_t end = content.find_first_of(separators, start);
		words.push_back(content.substr(start, end == std::string::npos ? std::string::npos : end - start));
		start = end == std::string::npos ? end : content.find_first_not_of(separators, end);
	}
	return words;
}

/* The number of a slot, or 0 when the text is not one as the backend writes
 * it. */
int slotNumber(const std::string &text)
{
	if (!allDigits(text) || text[0] == '0' || text.length() > 9)
		return 0;
	return numberOf(text);
}

/* The box mode a start file or a kernel command line names, 0 without one and
 * -1 when it is no number or two words do not agree. Some boxes put a name
 * before the word, like hd51_4.boxmode=12. Some start files hold the command
 * line as the value of bootargs. */
int boxModeIn(const std::string &content)
{
	static const std::string key = "boxmode", bootargs = "bootargs=";
	const std::vector<std::string> words = startWords(content);
	int mode = 0;
	for (size_t i = 0; i < words.size(); ++i)
	{
		const std::string word = words[i].compare(0, bootargs.length(), bootargs) == 0 ? words[i].substr(bootargs.length()) : words[i];
		const size_t equals = word.find('=');
		if (equals == std::string::npos || equals < key.length())
			continue;
		const size_t at = equals - key.length();
		if (word.compare(at, key.length(), key) != 0 || (at > 0 && word[at - 1] != '.' && word[at - 1] != '_'))
			continue;
		const int named = slotNumber(word.substr(equals + 1));
		if (named == 0 || (mode != 0 && named != mode))
			return -1;
		mode = named;
	}
	return mode;
}

bool endsWith(const std::string &value, const std::string &end)
{
	return value.length() > end.length()
		&& value.compare(value.length() - end.length(), end.length(), end) == 0;
}

} // namespace

bool pathInRunningRoot(const std::string &mountinfo, const std::string &path)
{
	if (path.empty() || path[0] != '/')
		return false;

	const std::vector<Mount> mounts = parseMountinfo(mountinfo);
	const int top = tableRoot(mounts);
	if (top < 0)
		return false;
	const int rootMount = mountOf(mounts, top, "/");
	const int pathMount = mountOf(mounts, top, path);
	if (pathMount == rootMount)
		return true;

	const Mount &r = mounts[rootMount];
	const Mount &p = mounts[pathMount];
	if (p.device != r.device)
		return false;

	/* Where path is within the file system, against where the root mount
	 * starts in it. */
	std::string inner = path.substr(p.point == "/" ? 0 : p.point.length());
	std::string fsPath = p.root == "/" ? inner : p.root + inner;
	if (fsPath.empty())
		fsPath = "/";
	return isWithin(fsPath, r.root);
}

ArchiveOrigin imageVersionOrigin(const std::string &imageVersion, const std::string &prefixes)
{
	if (imageVersion.empty())
		return ARCHIVE_UNKNOWN;

	bool ownImage = false;
	std::istringstream entries(prefixes);
	std::string field;
	while (std::getline(entries, field, ';'))
	{
		const std::string entry = trimmed(field);
		const size_t eq = entry.find('=');
		if (eq == std::string::npos)
			continue;

		const std::string prefix = trimmed(entry.substr(0, eq));
		const std::string box = trimmed(entry.substr(eq + 1));
		if (prefix.empty() || box.empty())
			continue;

		if (imageVersion.compare(0, prefix.length(), prefix) != 0
			|| (imageVersion.length() > prefix.length()
				&& !isNameBoundary(imageVersion[prefix.length()])))
			continue;

		/* After the prefix: a prefix that holds the name says nothing. */
		if (containsNameToken(imageVersion.substr(prefix.length()), box))
			return ARCHIVE_THIS_BOX;
		ownImage = true;
	}

	return ownImage ? ARCHIVE_OTHER_BOX : ARCHIVE_UNKNOWN;
}

std::vector<std::string> startupNamesForSlot(int slot, const std::string &startupBase, bool modeTwelve)
{
	std::ostringstream number;
	number << slot;
	const std::string n = number.str();

	const std::string modeOne = "STARTUP_LINUX_" + n + "_BOXMODE_1";
	const std::string modeTwelveName = "STARTUP_LINUX_" + n + "_BOXMODE_12";
	std::vector<std::string> wanted;
	wanted.push_back(modeTwelve ? modeTwelveName : modeOne);
	wanted.push_back(modeTwelve ? modeOne : modeTwelveName);
	wanted.push_back("STARTUP_LINUX_" + n);
	if (!startupBase.empty())
		wanted.push_back(startupBase + "_" + n);
	wanted.push_back("STARTUP_" + n);

	/* The name of the hardware is mostly one of the others. */
	std::vector<std::string> names;
	for (size_t i = 0; i < wanted.size(); ++i)
		if (std::find(names.begin(), names.end(), wanted[i]) == names.end())
			names.push_back(wanted[i]);
	return names;
}

int slotOfStartLine(const std::string &content, const std::string &rootfsPrefix)
{
	if (rootfsPrefix.empty())
		return 0;

	static const std::string key = "rootsubdir=";
	const std::vector<std::string> words = startWords(content);
	std::string directory;
	for (size_t i = 0; i < words.size(); ++i)
	{
		if (words[i].compare(0, key.length(), key) != 0)
			continue;
		const std::string named = words[i].substr(key.length());
		if (named.empty() || (!directory.empty() && named != directory))
			return 0;
		directory = named;
	}

	if (directory.compare(0, rootfsPrefix.length(), rootfsPrefix) != 0)
		return 0;
	return slotNumber(directory.substr(rootfsPrefix.length()));
}

SlotPlace slotPlace(const std::string &startText, const std::string &rootfsPrefix, int slot)
{
	if (slot < 1 || slotOfStartLine(startText, rootfsPrefix) != slot)
		return SlotPlace();

	/* Some start files hold the command line as the value of bootargs. */
	static const std::string keys[] = { "root=", "bootargs=root=" };
	static const std::string devices = "/dev/";
	const std::vector<std::string> words = startWords(startText);
	std::string device;
	for (size_t i = 0; i < words.size(); ++i)
	{
		for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k)
		{
			if (words[i].compare(0, keys[k].length(), keys[k]) != 0)
				continue;
			const std::string named = words[i].substr(keys[k].length());
			if (named.length() <= devices.length() || named.compare(0, devices.length(), devices) != 0
				|| named.find("..") != std::string::npos
				|| (!device.empty() && named != device))
				return SlotPlace();
			device = named;
		}
	}
	if (device.empty())
		return SlotPlace();

	std::ostringstream directory;
	directory << rootfsPrefix << slot;
	SlotPlace place;
	place.device = device;
	place.directory = directory.str();
	return place;
}

std::vector<SlotImage> parseSlotReport(const std::string &report, int slots)
{
	std::vector<SlotImage> images(slots > 0 ? slots : 0);
	std::vector<bool> told(images.size(), false);
	size_t start = 0, end;
	/* A last line without its end may have been cut off. */
	while ((end = report.find('\n', start)) != std::string::npos)
	{
		const std::string line = report.substr(start, end - start);
		start = end + 1;
		const size_t space = line.find(' ');
		const int slot = slotNumber(line.substr(0, space));
		if (slot < 1 || (size_t)slot > images.size())
			continue;

		SlotImage &image = images[slot - 1];
		const bool again = told[slot - 1];
		told[slot - 1] = true;
		image = SlotImage();
		if (again || space == std::string::npos)
			continue;

		static const std::string named = "image ";
		const std::string what = line.substr(space + 1);
		if (what == "empty")
			image.state = SlotImage::EMPTY;
		else if (what.compare(0, named.length(), named) == 0)
		{
			image.title = trimmed(what.substr(named.length()));
			if (!image.title.empty())
				image.state = SlotImage::IMAGE;
		}
	}
	return images;
}

ImageOffer compareImages(const std::string &localVersion, const std::string &localBuild,
	const std::string &remoteVersion, const std::string &remoteBuild)
{
	std::vector<int> remote, local;
	if (!parseVersion(remoteVersion, remote) || !isBuildDate(remoteBuild))
		return OFFER_INVALID;
	if (!parseVersion(localVersion, local) || !isBuildDate(localBuild))
		return OFFER_LOCAL_UNKNOWN;

	const size_t fields = std::max(remote.size(), local.size());
	remote.resize(fields, 0);
	local.resize(fields, 0);
	if (remote != local)
		return remote > local ? OFFER_NEWER : OFFER_CURRENT;
	return remoteBuild > localBuild ? OFFER_NEWER : OFFER_CURRENT;
}

bool namesOtherVersion(const std::string &imageVersion, const std::string &version)
{
	std::vector<int> offered, named;
	if (!parseVersion(version, offered))
		return false;

	static const std::string separators("-_ \t\r");
	const std::string line = imageVersion.substr(0, imageVersion.find('\n'));
	bool other = false;
	size_t start = line.find_first_not_of(separators);
	while (start != std::string::npos)
	{
		const size_t end = line.find_first_of(separators, start);
		const std::string word = line.substr(start, end == std::string::npos ? std::string::npos : end - start);
		/* A date is a row of digits as well, but has no dot. */
		if (word.find('.') != std::string::npos && parseVersion(word, named))
		{
			const size_t fields = std::min(offered.size(), named.size());
			if (std::equal(named.begin(), named.begin() + fields, offered.begin()))
				return false;
			other = true;
		}
		start = end == std::string::npos ? end : line.find_first_not_of(separators, end);
	}
	return other;
}

std::string imageTitle(const std::string &imageVersionText)
{
	std::string title = unquoted(valueOf(imageVersionText, "distro"));
	if (title.empty())
		title = unquoted(valueOf(imageVersionText, "creator"));
	const std::string version = unquoted(valueOf(imageVersionText, "imageversion"));
	if (!title.empty() && !version.empty())
		title += " ";
	title += version;

	for (size_t i = 0; i < title.length(); ++i)
		if ((unsigned char)title[i] < 0x20 || title[i] == 0x7f)
			title[i] = ' ';
	title = trimmed(title);

	static const size_t longest = 48;
	static const std::string cut = "...";
	if (title.length() > longest)
	{
		size_t end = longest - cut.length();
		/* not within a character of several bytes */
		while (end > 0 && ((unsigned char)title[end] & 0xc0) == 0x80)
			--end;
		title = title.substr(0, end) + cut;
	}
	return title;
}

std::vector<std::string> storageMountPoints(const std::string &mountinfo)
{
	std::vector<std::string> points;
	const std::vector<Mount> mounts = parseMountinfo(mountinfo);
	const int top = tableRoot(mounts);
	if (top < 0)
		return points;

	for (size_t i = 0; i < mounts.size(); ++i)
	{
		if (mounts[i].point != "/media" && isWithin(mounts[i].point, "/media")
			&& isDisk(mounts[i])
			&& mountOf(mounts, top, mounts[i].point) == (int)i
			&& !isBelowShare(mounts, (int)i))
			points.push_back(mounts[i].point);
	}
	return points;
}

std::string mountPointOfDevice(const std::string &mountinfo, unsigned int major, unsigned int minor)
{
	const std::vector<Mount> mounts = parseMountinfo(mountinfo);
	const int top = tableRoot(mounts);
	if (top < 0)
		return "";

	const std::string device = deviceName(major, minor);
	for (size_t i = 0; i < mounts.size(); ++i)
	{
		if (mounts[i].device == device && mounts[i].root == "/"
			&& mountOf(mounts, top, mounts[i].point) == (int)i)
			return mounts[i].point;
	}
	return "";
}

std::vector<LiveMount> liveMounts(const std::string &mountinfo, unsigned int major, unsigned int minor)
{
	std::vector<LiveMount> live;
	const std::vector<Mount> mounts = parseMountinfo(mountinfo);
	const int top = tableRoot(mounts);
	if (top < 0)
		return live;

	const std::string device = deviceName(major, minor);
	for (size_t i = 0; i < mounts.size(); ++i)
	{
		const bool writable = mounts[i].mode == "rw";
		if (mounts[i].device != device || (!writable && mounts[i].mode != "ro")
			|| mountOf(mounts, top, mounts[i].point) != (int)i)
			continue;
		LiveMount mount;
		mount.point = mounts[i].point;
		mount.type = mounts[i].type;
		mount.writable = writable;
		live.push_back(mount);
	}
	return live;
}

bool isImageArchiveName(const std::string &name)
{
	if (name.empty() || name[0] == '.')
		return false;
	static const char *const endings[] = { ".zip", ".tgz", ".tar.gz", ".tar.bz2", ".tar.xz" };
	for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); ++i)
		if (endsWith(name, endings[i]))
			return true;
	return false;
}

bool isSystemEntry(const std::string &name)
{
	static const std::string privateDir = "systemd-private-";
	return (!name.empty() && name[0] == '.' && name != "..")
		|| name.compare(0, privateDir.length(), privateDir) == 0;
}

std::string boxName(const std::string &machine, const std::string &build, const std::string &bothNames)
{
	if (machine.empty())
		return build;
	if (build.empty() || build == machine)
		return machine;
	char text[256];
	snprintf(text, sizeof(text), bothNames.c_str(), machine.c_str(), build.c_str());
	return text;
}

std::string exampleArchiveName(const std::string &imageFileName, const std::string &imageVersion)
{
	if (imageFileName.empty())
		return "..._multi.zip";
	const size_t version = imageVersion.empty() ? std::string::npos : imageFileName.find(imageVersion);
	const size_t rest = imageFileName.rfind('_');
	if (version == std::string::npos || rest == std::string::npos || rest < version + imageVersion.length())
		return imageFileName;
	return imageFileName.substr(0, version) + "..." + imageFileName.substr(rest);
}

BoxModeChange boxModeAfter(const std::string &cmdline, const std::string &startContent)
{
	if (startContent.empty() || boxModeIn(cmdline) != 12)
		return BOXMODE_NOTHING;
	const int next = boxModeIn(startContent);
	if (next < 0)
		return BOXMODE_NOTHING;
	return next == 12 ? BOXMODE_KEPT : BOXMODE_LOST;
}

bool parseWriteStep(const std::string &line, WriteStep &step)
{
	int number = 0, total = 0, percent = 0;
	if (sscanf(line.c_str(), "PROGRESS step=%d/%d percent=%d", &number, &total, &percent) != 3 || number < 1)
		return false;

	step.total = std::max(total, 0);
	step.step = step.total > 0 ? std::min(number, step.total) : number;
	step.percent = std::max(0, std::min(percent, 100));

	const std::string key = " stage=";
	const size_t at = line.find(key);
	step.stage = at == std::string::npos ? std::string() : line.substr(at + key.length());
	if (step.stage == "-")
		step.stage.clear();
	return true;
}

WriteStage writeStage(const std::string &name)
{
	static const struct
	{
		const char *name;
		WriteStage stage;
	} known[] =
	{
		{ "Killing processes", STAGE_PREPARE },
		{ "init 2", STAGE_PREPARE },
		{ "Mount rootfs", STAGE_PREPARE },
		{ "Moving old rootfs", STAGE_PREPARE },
		{ "Deleting rootfs", STAGE_PREPARE },
		{ "Erasing rootfs", STAGE_PREPARE },
		{ "Erasing kernel", STAGE_PREPARE },
		{ "Syncing filesystem", STAGE_SYNC },
		{ "Extracting rootfs", STAGE_SYSTEM },
		{ "Copying rootfs", STAGE_SYSTEM },
		{ "Writing rootfs", STAGE_SYSTEM },
		{ "Flashing UBI image", STAGE_SYSTEM },
		{ "Formatting remaining eraseblocks", STAGE_SYSTEM },
		{ "Writing kernel", STAGE_KERNEL },
		{ "Writing ext4 kernel", STAGE_KERNEL },
		{ "Create Kernel.img", STAGE_KERNEL },
		{ "Writing and verifying Dream kernel A", STAGE_KERNEL },
		{ "Restoring old rootfs", STAGE_RESTORE }
	};
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
		if (name == known[i].name)
			return known[i].stage;

	/* It names the program it waits for. */
	const std::string wait = "Wait until ";
	return name.compare(0, wait.length(), wait) == 0 ? STAGE_PREPARE : STAGE_OTHER;
}

int secondsToTell(int percent, int passed)
{
	const bool on = percent > 0 && percent < 100;
	return passed < (on ? 5 : 2) ? 0 : passed;
}

long long unpackedSize(const std::string &listing)
{
	const long long kMost = 1LL << 40;	/* no image is that large */
	long long sum = 0;
	std::istringstream lines(listing);
	std::string line;
	while (std::getline(lines, line))
	{
		/* length, date, time and name; the lines around them and the last
		 * one with the sum have no date and time */
		std::istringstream fields(line);
		long long length;
		std::string date, time, name;
		if (!(fields >> length >> date >> time) || date.find('-') == std::string::npos || time.find(':') == std::string::npos)
			continue;
		std::getline(fields, name);
		if (length <= 0 || name.find("disk.img") != std::string::npos)
			continue;
		if (length > kMost || sum + length > kMost)
			return 0;
		sum += length;
	}
	return sum;
}

} // namespace flash_rules
