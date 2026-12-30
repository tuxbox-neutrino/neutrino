/*
 * flash_file.cpp - the image file the flash manager was given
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

#include "flash_file.h"

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <utility>

CFlashFile::CFlashFile()
	: fd(-1), state()
{
}

CFlashFile::~CFlashFile()
{
	close();
}

CFlashFile::CFlashFile(CFlashFile &&other)
	: fd(-1), state()
{
	*this = std::move(other);
}

CFlashFile &CFlashFile::operator=(CFlashFile &&other)
{
	if (this != &other)
	{
		close();
		std::swap(fd, other.fd);
		std::swap(name, other.name);
		std::swap(state, other.state);
	}
	return *this;
}

bool CFlashFile::open(const std::string &path)
{
	close();
	/* Without waiting for a writer when the name is that of a FIFO. */
	fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	if (!readState(fd, NULL, state))
	{
		close();
		return false;
	}
	name = path;
	return true;
}

void CFlashFile::close()
{
	if (fd >= 0)
		::close(fd);
	fd = -1;
	name.clear();
}

std::string CFlashFile::readPath() const
{
	if (fd < 0)
		return "";
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/fd/%d", (int)getpid(), fd);
	return path;
}

bool CFlashFile::unchanged() const
{
	State held, named;
	return fd >= 0
		&& readState(fd, NULL, held) && same(held, state)
		&& readState(-1, name.c_str(), named) && same(named, state);
}

/* The state of an open file, or of the one path leads to. */
bool CFlashFile::readState(int descriptor, const char *path, State &state)
{
	struct stat st;
	if ((path != NULL ? stat(path, &st) : fstat(descriptor, &st)) != 0 || !S_ISREG(st.st_mode))
		return false;
	state.device = st.st_dev;
	state.inode = st.st_ino;
	state.size = st.st_size;
	state.modified[0] = st.st_mtim.tv_sec;
	state.modified[1] = st.st_mtim.tv_nsec;
	state.changed[0] = st.st_ctim.tv_sec;
	state.changed[1] = st.st_ctim.tv_nsec;
	return true;
}

bool CFlashFile::same(const State &a, const State &b)
{
	return a.device == b.device && a.inode == b.inode && a.size == b.size
		&& a.modified[0] == b.modified[0] && a.modified[1] == b.modified[1]
		&& a.changed[0] == b.changed[0] && a.changed[1] == b.changed[1];
}
