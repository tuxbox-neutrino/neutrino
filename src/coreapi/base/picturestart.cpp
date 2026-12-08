/*
 * picturestart.cpp - whether a file begins as a picture does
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
 */

#include "picturestart.h"

#include <cerrno>
#include <cstring>

#include <sys/stat.h>
#include <unistd.h>

namespace coreapi
{
namespace picturestart
{

namespace
{

bool startsWith(const char *data, size_t len, size_t at, const char *what, size_t n)
{
	return at <= len && n <= len - at && std::memcmp(data + at, what, n) == 0;
}

bool isSpace(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The first byte after the next occurrence of what at or behind at; 0 when
   there is none. */
size_t behind(const char *data, size_t len, size_t at, const char *what, size_t n)
{
	for (; at <= len && n <= len - at; at++)
	{
		if (std::memcmp(data + at, what, n) == 0)
			return at + n;
	}
	return 0;
}

/* The first byte after the '>' that closes the document type declaration
   read from at on; 0 when nothing closes it. A '>' in a quoted text or in
   the bracketed part does not close it. The bracketed part ends at a ']'
   that stands in no quoted text, comment or processing instruction. There
   is one such part at most: a further '[' or ']' that stands in none of
   those leaves the declaration unclosed. */
size_t behindDoctype(const char *data, size_t len, size_t at)
{
	enum { BEFORE, WITHIN, AFTER } part = BEFORE;
	while (at < len)
	{
		const char c = data[at];
		if (c == '"' || c == '\'')
		{
			const void *end = std::memchr(data + at + 1, c, len - at - 1);
			if (end == NULL)
				return 0;
			at = (size_t) ((const char *) end - data) + 1;
		}
		else if (part == WITHIN && startsWith(data, len, at, "<!--", 4))
		{
			at = behind(data, len, at + 4, "-->", 3);
			if (at == 0)
				return 0;
		}
		else if (part == WITHIN && startsWith(data, len, at, "<?", 2))
		{
			at = behind(data, len, at + 2, "?>", 2);
			if (at == 0)
				return 0;
		}
		else if (c == '>' && part != WITHIN)
			return at + 1;
		else if (c == '[')
		{
			if (part != BEFORE)
				return 0;
			part = WITHIN;
			at++;
		}
		else if (c == ']')
		{
			if (part != WITHIN)
				return 0;
			part = AFTER;
			at++;
		}
		else
			at++;
	}
	return 0;
}

bool isDrawingStart(const char *data, size_t len)
{
	size_t at = startsWith(data, len, 0, "\xEF\xBB\xBF", 3) ? 3 : 0;
	bool doctype_seen = false;
	for (;;)
	{
		while (at < len && isSpace(data[at]))
			at++;
		if (startsWith(data, len, at, "<?", 2))
			at = behind(data, len, at + 2, "?>", 2);
		else if (startsWith(data, len, at, "<!--", 4))
			at = behind(data, len, at + 4, "-->", 3);
		else if (!doctype_seen && startsWith(data, len, at, "<!DOCTYPE", 9) && at + 9 < len && isSpace(data[at + 9]))
		{
			doctype_seen = true;
			at = behindDoctype(data, len, at + 9);
		}
		else
			break;
		if (at == 0)
			return false;	// not closed within the bytes at hand
	}
	if (!startsWith(data, len, at, "<svg", 4) || at + 4 >= len)
		return false;
	const char next = data[at + 4];
	return isSpace(next) || next == '>' || next == '/';
}

} // namespace

bool isPictureStart(const char *data, size_t len)
{
	if (data == NULL)
		return false;
	if (startsWith(data, len, 0, "\x89PNG\r\n\x1A\n", 8))
		return true;
	if (startsWith(data, len, 0, "\xFF\xD8\xFF", 3))
		return true;
	if (startsWith(data, len, 0, "GIF87a", 6) || startsWith(data, len, 0, "GIF89a", 6))
		return true;
	if (startsWith(data, len, 0, "RIFF", 4) && startsWith(data, len, 8, "WEBP", 4))
		return true;
	return isDrawingStart(data, len);
}

bool beginsAsPicture(int fd)
{
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
		return false;

	char buf[kWindow];
	size_t have = 0;
	while (have < sizeof(buf))
	{
		const ssize_t n = pread(fd, buf + have, sizeof(buf) - have, (off_t) have);
		if (n == 0)
			break;
		if (n < 0)
		{
			if (errno == EINTR)
				continue;
			return false;
		}
		have += (size_t) n;
	}
	return isPictureStart(buf, have);
}

} // namespace picturestart
} // namespace coreapi
