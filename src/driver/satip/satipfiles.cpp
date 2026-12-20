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
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "satipfiles.h"

namespace satip
{

namespace
{

/* path opened for reading, -1 with errno where that fails. A pipe under the
   name is not waited for, and a terminal there does not become the one of
   the program. regular: nothing but a regular file is handed out. A system
   that takes O_PATH tells what is under the name from the name alone, so
   that nothing else is opened at all: a pipe hears of no reader and a
   device of nothing. Any other system opens what is there without waiting
   and closes again what is no regular file. */
int openForRead(const std::string &path, bool regular)
{
	const int flags = O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC;
	if (!regular)
		return open(path.c_str(), flags);
#ifdef O_PATH
	// The other flags are for a kernel that does not know O_PATH and opens for reading.
	const int name = open(path.c_str(), O_PATH | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
	if (name < 0)
		return -1;
	struct stat st;
	int fd = -1;
	int error = EINVAL;
	if (fstat(name, &st) != 0)
		error = errno;
	else if (S_ISREG(st.st_mode))
	{
		// The file the name stood for, whatever stands under the name by now.
		char link[40];
		snprintf(link, sizeof(link), "/proc/self/fd/%d", name);
		fd = open(link, flags);
		// Without that folder the file is as good as one that cannot be read.
		error = fd < 0 && errno == ENOENT ? EACCES : errno;
	}
	close(name);
	errno = error;
	return fd;
#else
	struct stat st;
	if (stat(path.c_str(), &st) != 0)
		return -1;
	if (!S_ISREG(st.st_mode))
	{
		errno = EINVAL;
		return -1;
	}
	const int fd = open(path.c_str(), flags);
	if (fd >= 0 && (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)))
	{
		close(fd);
		errno = EINVAL;
		return -1;
	}
	return fd;
#endif
}

/* The file at path where it has at most limit bytes. regular: nothing is
   read from what is no regular file. missing, where asked for: there is
   nothing under the name, not a link to nothing either. */
bool readFile(const std::string &path, size_t limit, std::string &out, bool regular = false, bool *missing = NULL)
{
	out.clear();
	if (missing)
		*missing = false;
	const int fd = openForRead(path, regular);
	if (fd < 0)
	{
		struct stat st;
		if (missing)
			*missing = errno == ENOENT && lstat(path.c_str(), &st) != 0 && errno == ENOENT;
		return false;
	}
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

/* Writes text as a new file, path with ".new" behind it and for its owner
   only, and puts that in the place of path once it is on the disk. True:
   path holds the text for good. False: path is as it was, or it holds the
   text under a name that could not be put on the disk. */
bool storeText(const std::string &path, const std::string &text)
{
	const std::string fresh = path + ".new";
	// What a store that was cut short left there, whatever it is.
	unlink(fresh.c_str());
	const int fd = open(fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
		return false;
	bool ok = writeAll(fd, text) && fsync(fd) == 0;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(fresh.c_str(), path.c_str()) != 0)
	{
		unlink(fresh.c_str());
		return false;
	}
	return syncFolderOf(path);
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
	return storeText(path, writeState(s));
}

bool loadAccess(const std::string &path, AccessList &out, unsigned &skipped)
{
	std::string text;
	bool missing = false;
	if (readFile(path, kMaxAccessFile, text, true, &missing))
		return out.read(text, skipped);
	// read() empties out for text that is no list.
	out.read(std::string(), skipped);
	return missing;
}

bool storeAccess(const std::string &path, const AccessList &list)
{
	return storeText(path, list.write());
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
