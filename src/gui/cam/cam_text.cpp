/*
 * cam_text.cpp - the text of a CI module as lines of UTF-8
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

#include "cam_text.h"

#include <eitd/edvbstring.h>

namespace camtext
{

namespace
{

/* The control code that breaks a line, as a byte of a one byte table and
   as a character, plain and in the private area some senders use. */
const unsigned char kBreakByte = 0x8A;
const unsigned long kBreakChar = 0x008A;
const unsigned long kBreakCharPrivate = 0xE08A;

std::string convert(const std::string &coded)
{
	return convertDVBUTF8(coded.data(), (int) coded.size(), 0);
}

bool isControl(unsigned long c)
{
	return c < 0x20 || c == 0x7F || (c >= 0x80 && c <= 0x9F) || (c >= 0xE080 && c <= 0xE09F);
}

/* Takes the characters of text, which is UTF-8, into the last line of out
   and opens a new line at each break. Control codes and bytes that form no
   character are left out, a sequence cut off at the end as well. */
void takeCharacters(const std::string &text, std::vector<std::string> &out)
{
	size_t i = 0;
	while (i < text.size())
	{
		const unsigned char lead = (unsigned char) text[i];
		unsigned long c;
		size_t n;

		if (lead < 0x80)
		{
			c = lead;
			n = 1;
		}
		else if ((lead & 0xE0) == 0xC0)
		{
			c = lead & 0x1F;
			n = 2;
		}
		else if ((lead & 0xF0) == 0xE0)
		{
			c = lead & 0x0F;
			n = 3;
		}
		else if ((lead & 0xF8) == 0xF0)
		{
			c = lead & 0x07;
			n = 4;
		}
		else
		{
			i++;
			continue;
		}

		bool whole = true;
		size_t k = 1;
		for (; k < n && i + k < text.size(); k++)
		{
			const unsigned char next = (unsigned char) text[i + k];
			if ((next & 0xC0) != 0x80)
			{
				whole = false;
				break;
			}
			c = (c << 6) | (next & 0x3F);
		}
		if (!whole)
		{
			i++;
			continue;
		}
		/* the text ends inside the character */
		if (k < n)
			break;

		/* a longer form than the character needs, and half of a pair,
		   are no characters */
		const bool valid = !((n == 2 && c < 0x80) || (n == 3 && c < 0x800)
				|| (n == 4 && (c < 0x10000 || c > 0x10FFFF))
				|| (c >= 0xD800 && c <= 0xDFFF));

		if (valid)
		{
			if (c == '\n' || c == kBreakChar || c == kBreakCharPrivate)
				out.push_back(std::string());
			else if (c == '\t')
				out.back() += ' ';
			else if (!isControl(c))
				out.back().append(text, i, n);
		}

		i += n;
	}
}

} // namespace

size_t fieldLength(const char *field, size_t size)
{
	if (!field)
		return 0;
	while (size && field[size - 1] == 0)
		size--;
	return size;
}

std::vector<std::string> lines(const char *data, size_t len, bool cut_at_end)
{
	std::vector<std::string> out;

	if (!data || !len || data[0] == 0)
		return out;

	enum { OneByte, TwoByte, Utf8 } coding = OneByte;
	const unsigned char first = (unsigned char) data[0];
	std::string selector;
	size_t start = 0;

	if (first == 0x10)
	{
		/* the table number takes two more bytes */
		if (len < 3)
			return out;
		selector.assign(data, 3);
		start = 3;
	}
	else if (first == 0x11)
	{
		coding = TwoByte;
		start = 1;
	}
	else if (first == 0x15)
	{
		coding = Utf8;
		start = 1;
	}
	else if (first >= 0x01 && first <= 0x0B)
	{
		selector.assign(data, 1);
		start = 1;
	}
	/* Every other byte below 0x20 names no table here. It is left out
	   as a control code, and the conversion never sees it in front. */

	std::string body(data + start, len - start);

	if (coding == TwoByte)
	{
		/* A zero byte that ends the text looks like the fill of the
		   field behind it and is put back. At the end of the field
		   the single byte may be half of a character cut off there. */
		if (body.size() % 2)
		{
			if (cut_at_end)
				body.erase(body.size() - 1);
			else
				body += '\0';
		}
	}
	else
	{
		const size_t end = body.find('\0');
		if (end != std::string::npos)
			body.erase(end);
	}

	if (coding == Utf8)
	{
		out.push_back(std::string());
		takeCharacters(body, out);
	}
	else if (coding == TwoByte)
	{
		out.push_back(std::string());
		takeCharacters(convert(std::string(1, (char) 0x11) + body), out);
	}
	else
	{
		/* The line is split here and not by the conversion: it turns
		   the break into a blank for one of the tables. */
		size_t from = 0;
		while (true)
		{
			const size_t to = body.find((char) kBreakByte, from);
			const std::string part = body.substr(from, to == std::string::npos ? to : to - from);
			out.push_back(std::string());
			/* Only the first byte of the text names a table. Without
			   one, the conversion would take a control code in front
			   of a later line for it. */
			size_t lead = 0;
			if (selector.empty())
				while (lead < part.size() && (unsigned char) part[lead] < 0x20)
					lead++;
			takeCharacters(part.substr(0, lead), out);
			takeCharacters(convert(selector + part.substr(lead)), out);
			if (to == std::string::npos)
				break;
			from = to + 1;
		}
	}

	for (size_t i = 0; i < out.size(); i++)
	{
		const size_t last = out[i].find_last_not_of(' ');
		out[i].erase(last == std::string::npos ? 0 : last + 1);
	}
	while (!out.empty() && out.back().empty())
		out.pop_back();
	size_t filled = 0;
	while (filled < out.size() && out[filled].empty())
		filled++;
	out.erase(out.begin(), out.begin() + filled);

	return out;
}

std::vector<std::string> fieldLines(const char *field, size_t size)
{
	const size_t len = fieldLength(field, size);
	return lines(field, len, len + 1 >= size);
}

std::string joined(const std::vector<std::string> &lines, const char *sep)
{
	std::string out;
	for (size_t i = 0; i < lines.size(); i++)
	{
		if (i)
			out += sep;
		out += lines[i];
	}
	return out;
}

} // namespace camtext
