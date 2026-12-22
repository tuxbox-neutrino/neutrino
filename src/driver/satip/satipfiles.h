/*
 * satipfiles.h - the files of a SAT>IP server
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
 *
 * What a server keeps between its runs, in one small file, the list of the
 * devices it has seen, in another, and the icons it hands out. The server's own threads touch neither: whoever starts the
 * server reads and writes here and hands it the values.
 */

#ifndef __SATIPFILES_H__
#define __SATIPFILES_H__

#include <string>
#include <vector>

#include <driver/satip/satipaccess.h>
#include <driver/satip/satipdesc.h>
#include <driver/satip/satipnet.h>

namespace satip
{

/* A longer file is no state. */
const size_t kMaxStateFile = 4096;

/* The state in the file at path. False where there is none to read; out is
   then empty with boot 0. */
bool loadState(const std::string &path, State &out);

/* Writes the state as a new file, path with ".new" behind it and for its
   owner only, and puts that in the place of path once it is on the disk.
   True: path holds the state for good. False: path is as it was, or it
   holds the state under a name that could not be put on the disk. */
bool storeState(const std::string &path, const State &s);

/* The state a run of the server starts with: what the file at path holds,
   its uuid settled by hw and rnd as identify() does. out: empty, or what an
   earlier run of this program left there, and written tells whether the
   file took that for good. Where the file holds no state or did not take
   that of out, out stays the state and identify() settles its uuid: its
   count goes on, and its uuid and addresses stay while the box has one of
   those addresses. Where the file took it and still leads to the uuid of
   out, the count of out goes on. announce: an announcement begins with the
   run and is counted. The file is written where the state is no longer
   what it holds, and where written is false. False: it could not be
   written for good; out counts all the same. */
bool startState(const std::string &path, const std::vector<Hw> &hw, const unsigned char rnd[16], bool announce,
		bool written, State &out);

/* A further announcement of the run begins: counts it and writes the file.
   False: not written for good; the count holds in s. */
bool nextAnnouncement(const std::string &path, State &s);

/* The list of devices in the file at path. True with an empty list where
   nothing is under the name. False with an empty list where what is there
   is no regular file, a link to nothing, cannot be read, is longer than
   kMaxAccessFile or holds no list. Nothing is read from what is no regular
   file; a system that takes O_PATH does not open it either. skipped: as
   AccessList::read() counts. */
bool loadAccess(const std::string &path, AccessList &out, unsigned &skipped);

/* Writes the list the way storeState() writes the state, with what that
   returns. */
bool storeAccess(const std::string &path, const AccessList &list);

/* A longer file is no configuration file. */
const size_t kMaxConfFile = 64 * 1024;

/* The text of a configuration file. True with no text where nothing is
   under the name. False with no text where loadAccess() would not read
   either: what is there is not to be written over then. */
bool loadConf(const std::string &path, std::string &text);

/* Writes text as a new file, path with ".new" behind it and for its owner
   only, and puts that in the place of path once it is on the disk. True:
   path holds the text for good. False: path is as it was, or it holds the
   text under a name that could not be put on the disk. */
bool storeText(const std::string &path, const std::string &text);

/* A larger file is no icon of the server. */
const size_t kMaxIcon = 64 * 1024;

/* The icons found in the folder dir, each under its path and with its type,
   in the order of the paths. A file that is missing, empty or too large
   leaves its icon out. */
void loadIcons(const std::string &dir, std::vector<Icon> &out);

}

#endif
