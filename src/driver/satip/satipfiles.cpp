/*
 * satipfiles.cpp - the files of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, files)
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

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/types.h>
#include <unistd.h>

#include "satipfiles.h"

namespace satip
{

namespace
{

/* The file at path where it has at most limit bytes. A pipe under the name
   is not waited for. */
bool readFile(const std::string &path, size_t limit, std::string &out)
{
	out.clear();
	const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool ok = true;
	char buf[4096];
	// One byte past the limit tells a longer file from one of that size.
	while (ok && out.size() <= limit)
	{
		const size_t want = limit + 1 - out.size();
		const ssize_t n = read(fd, buf, want < sizeof(buf) ? want : sizeof(buf));
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			ok = false;
		if (n <= 0)
			break;
		out.append(buf, (size_t) n);
	}
	close(fd);
	if (!ok || out.size() > limit)
	{
		out.clear();
		return false;
	}
	return true;
}

bool writeAll(int fd, const std::string &text)
{
	size_t done = 0;
	while (done < text.size())
	{
		const ssize_t n = write(fd, text.data() + done, text.size() - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		done += (size_t) n;
	}
	return true;
}

/* A new name is on the disk once its folder is. */
bool syncFolderOf(const std::string &path)
{
	const size_t slash = path.rfind('/');
	const std::string dir = slash == std::string::npos ? "." : slash == 0 ? "/" : path.substr(0, slash);
	const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return false;
	const bool synced = fsync(fd) == 0;
	return close(fd) == 0 && synced;
}

}

bool loadState(const std::string &path, State &out)
{
	std::string text;
	// readState() empties out for text that is no state, as for none.
	readFile(path, kMaxStateFile, text);
	return readState(text, out);
}

bool storeState(const std::string &path, const State &s)
{
	const std::string fresh = path + ".new";
	// What a store that was cut short left there, whatever it is.
	unlink(fresh.c_str());
	const int fd = open(fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
		return false;
	bool ok = writeAll(fd, writeState(s)) && fsync(fd) == 0;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(fresh.c_str(), path.c_str()) != 0)
	{
		unlink(fresh.c_str());
		return false;
	}
	return syncFolderOf(path);
}

bool startState(const std::string &path, const std::vector<Hw> &hw, const unsigned char rnd[16], bool announce,
		bool written, State &out)
{
	State file;
	const bool none = !loadState(path, file);
	const std::string on_disk = writeState(file);
	// What the file leads to on this box.
	identify(file, hw, rnd);
	if (out.uuid.empty())
		out = file;
	else if (none || !written)
		// The file holds nothing the program has to follow: out stays the state.
		identify(out, hw, rnd);
	else if (out.uuid != file.uuid)
		out = file;
	else
	{
		// The uuid the count of the program is of: the count goes on.
		file.boot = out.boot;
		out = file;
	}
	if (announce)
		out.boot = nextBootId(out.boot);
	return (written && writeState(out) == on_disk) || storeState(path, out);
}

bool nextAnnouncement(const std::string &path, State &s)
{
	s.boot = nextBootId(s.boot);
	return storeState(path, s);
}

void loadIcons(const std::string &dir, std::vector<Icon> &out)
{
	out.clear();
	for (int i = 0; i < kIcons; ++i)
	{
		Icon icon;
		if (!readFile(dir + "/" + kIconFiles[i], kMaxIcon, icon.data) || icon.data.empty())
			continue;
		icon.path = kIconPaths[i];
		icon.type = iconType(icon.path);
		out.push_back(icon);
	}
}

}
