/*
 * displaypicture.h - the picture a front display writes to a file
 *
 * Copyright (C) 2026 NI-Team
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

#ifndef __coreapi_displaypicture__
#define __coreapi_displaypicture__

#include "coreapi/base/result.h"

#include <string>

namespace coreapi
{

/* Whether the program that writes the file is running and the file is readable.
   Its age says nothing: LCD4Linux writes only when the picture changes, so a
   display that stands still has an old file and is still live. */
bool displayPictureLive(const char *path, bool running);

/* Whether the bytes are one whole PNG: the signature, then chunks whose lengths
   add up and whose checksums hold, ending in IEND and nothing after it, and
   image data that unpacks to the end of its stream, whose own checksum holds.
   A file still being written, or read while it was rewritten in place, fails
   this, also where its chunks each came whole from two pictures. */
bool wholePng(const std::string &bytes);

/* A whole copy of the file at the path given, checked to be a whole PNG, written
   aside and renamed. NotSupported where there is no such file or none that opens
   (a socket), Internal where the copy could not be made. A file not whole after a
   second read leaves the last whole copy at the path given, and that is Ok; with
   none it is Internal, and only a plain file there counts as one. Anything else
   at from that opens, a pipe say, is Internal at once. Neither is waited on, read
   a second time or answered with the last copy. */
Status copyDisplayPicture(const char *from, const std::string &to);

} // namespace coreapi

#endif
