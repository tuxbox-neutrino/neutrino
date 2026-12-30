/*
 * flash_file.h - the image file the flash manager was given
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

#ifndef __flash_file__
#define __flash_file__

#include <string>

/* Holds a chosen file open while the questions before the flash are asked,
 * and tells whether its name still leads to it and nothing has written to it
 * since. As long as it is open the kernel gives its number to no other file,
 * on FAT neither, and a stick plugged in anew has another device number. */
class CFlashFile
{
public:
	CFlashFile();
	~CFlashFile();
	CFlashFile(CFlashFile &&other);
	CFlashFile &operator=(CFlashFile &&other);

	/* Takes a regular file and lets go of the one held before. */
	bool open(const std::string &path);
	void close();

	const std::string &path() const { return name; }

	/* A name by which programs neutrino starts read the held file, wherever
	 * its own name leads by then. Empty when none is held. */
	std::string readPath() const;

	bool unchanged() const;

private:
	CFlashFile(const CFlashFile &);
	CFlashFile &operator=(const CFlashFile &);

	/* In types that do not depend on how a file that includes this one is
	 * compiled, as those of struct stat do. */
	struct State
	{
		unsigned long long device;
		unsigned long long inode;
		long long size;
		long long modified[2];	/* seconds and nanoseconds */
		long long changed[2];
	};
	static bool readState(int descriptor, const char *path, State &state);
	static bool same(const State &a, const State &b);

	int fd;
	std::string name;
	State state;
};

#endif
