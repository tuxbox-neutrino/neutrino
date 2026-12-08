/*
 * cam_text.h - the text of a CI module as lines of UTF-8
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
 * A module sends the texts of its menus in the DVB character coding: a
 * selector in front names the table or says that a character takes two
 * bytes, and a control code breaks the line. The selector stands once, in
 * front of the whole text, so every line is converted with it. A text is
 * at most as long as a field of a module message.
 */

#ifndef __cam_text_h__
#define __cam_text_h__

#include <cstddef>
#include <string>
#include <vector>

namespace camtext
{

/* How many bytes of a text field carry text: up to the last byte that is
   not zero. The fields are filled with zero behind the text, and a text of
   two byte characters has zero bytes inside, where strlen() would stop. */
size_t fieldLength(const char *field, size_t size);

/* The lines of a text. cut_at_end: the text reaches the end of its field,
   where its last character may be cut in half. Lines keep their order;
   empty ones in front and behind are dropped, those in between stay. */
std::vector<std::string> lines(const char *data, size_t len, bool cut_at_end = false);

/* The lines of a text field of a module message. */
std::vector<std::string> fieldLines(const char *field, size_t size);

/* The lines as one string, sep between them. */
std::string joined(const std::vector<std::string> &lines, const char *sep);

} // namespace camtext

#endif
