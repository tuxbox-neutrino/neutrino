/*
 * picturestart.h - whether a file begins as a picture does
 *
 * Copyright (C) 2026 Thilo Graf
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
 * A channel's logo is whatever file the box names for it, and a channel
 * list can name any file there. What goes out as a logo is therefore asked
 * by its first bytes and not by its name: a file that does not begin as one
 * of the kinds of picture a logo comes in is no logo.
 */

#ifndef __coreapi_picturestart_h__
#define __coreapi_picturestart_h__

#include <stddef.h>

namespace coreapi
{
namespace picturestart
{

/* How many bytes of a file are looked at. A drawing's first element has to
   begin within them. */
const size_t kWindow = 4096;

/* True when the bytes begin as a PNG, a JPEG, a GIF or a WebP picture does, or
   as an SVG drawing: after an optional byte order mark, any run of white
   space, processing instructions, comments and at most one document type
   declaration, the element svg. Each of them has to end within len. */
bool isPictureStart(const char *data, size_t len);

/* The same asked of the first kWindow bytes of the file open at fd. They are
   read from the file's first byte whatever the descriptor's position is, and
   the position stays where it was. Nothing is read from what is no regular
   file: a device, a pipe or a directory holds no picture. False as well when
   the file cannot be read. */
bool beginsAsPicture(int fd);

} // namespace picturestart
} // namespace coreapi

#endif
