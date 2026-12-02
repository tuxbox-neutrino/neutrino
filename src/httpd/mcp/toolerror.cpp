/*
 * toolerror.cpp - a refused tool call as text a model can act on
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (fixes)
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

#include "httpd/mcp/toolerror.h"

#include "httpd/json.h"

#include "coreapi/base/errors.h"

#include <cstdio>
#include <string>

namespace httpd
{
namespace mcp
{

namespace
{

void appendEscaped(std::string &out, unsigned code)
{
	char buf[8];
	std::snprintf(buf, sizeof(buf), "\\u%04X", code);
	out += buf;
}

/* The words of a refusal on the one line they are given: every byte that ends a line or
   is a control of its own, a line or paragraph separator of Unicode among them, is
   written as its escape, and a backslash is written twice. Words can quote what a caller
   sent, and a line of its own in them would read as a line of the box's, the hint below
   them included; with every backslash of theirs doubled, an escape a caller wrote out as
   text cannot pass for one written here. */
std::string oneLine(const std::string &words)
{
	std::string out;
	out.reserve(words.size());
	for (size_t i = 0; i < words.size(); ++i)
	{
		const unsigned char c = (unsigned char) words[i];
		const unsigned char next = (i + 1 < words.size()) ? (unsigned char) words[i + 1] : 0;
		const unsigned char third = (i + 2 < words.size()) ? (unsigned char) words[i + 2] : 0;
		if (c < 0x20 || c == 0x7f)
			appendEscaped(out, c);
		else if (c == '\\')
			out += "\\\\";
		else if (c == 0xc2 && next >= 0x80 && next <= 0x9f)
		{
			appendEscaped(out, next);
			++i;
		}
		else if (c == 0xe2 && next == 0x80 && (third == 0xa8 || third == 0xa9))
		{
			appendEscaped(out, third == 0xa8 ? 0x2028 : 0x2029);
			i += 2;
		}
		else
			out += (char) c;
	}
	return out;
}

} // namespace

std::string errorText(const coreapi::Error &e, const std::string &hint)
{
	std::string out = "Error ";
	out += coreapi::codeString(e.code);
	if (!e.message.empty())
	{
		out += ": ";
		out += oneLine(e.message);
	}
	if (!hint.empty())
	{
		out += "\nHint: ";
		out += hint;
	}
	return out;
}

// The most of a name the caller made up that words show.
const size_t kMaxShownName = 64;

bool showableName(const std::string &name)
{
	if (!isUtf8(name.data(), name.size()))
		return false;
	for (size_t i = 0; i < name.size(); ++i)
	{
		const unsigned char c = (unsigned char) name[i];
		const unsigned char next = (i + 1 < name.size()) ? (unsigned char) name[i + 1] : 0;
		const unsigned char third = (i + 2 < name.size()) ? (unsigned char) name[i + 2] : 0;
		if (c < 0x20 || c == 0x7f || c == '"' || c == '\\')
			return false;
		if (c == 0xc2 && next >= 0x80 && next <= 0x9f)
			return false;
		if (c == 0xe2 && next == 0x80 && (third == 0xa8 || third == 0xa9))
			return false;
	}
	return true;
}

std::string shownName(const std::string &name)
{
	size_t n = name.size();
	const bool cut = n > kMaxShownName;
	if (cut)
	{
		n = kMaxShownName;
		while (n > 0 && ((unsigned char) name[n] & 0xc0) == 0x80)
			--n;
	}
	std::string out = "\"";
	out.append(name, 0, n);
	out += '"';
	if (cut)
		out += "\xe2\x80\xa6";
	return out;
}

std::string lengthInBytes(size_t bytes)
{
	return (bytes == 1) ? std::string("1 byte long") : std::to_string(bytes) + " bytes long";
}

} // namespace mcp
} // namespace httpd
