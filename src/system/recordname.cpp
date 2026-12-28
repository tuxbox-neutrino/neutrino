/*
 * recordname.cpp - the file name of a recording
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <zapit/client/zapittools.h>

#include "recordname.h"

namespace
{

/* s with each byte below 0x20 as '_', converted to Latin-1 without utf8.
   UTF8_to_Latin1 reads the continuation of a lead byte from the bytes after
   it and stops at a null byte, so it gets the text between those bytes one
   piece at a time. A byte below 0x20 it makes - a null byte from C4 80
   among them - becomes '_' as well. */
std::string encoded(const std::string &s, bool utf8)
{
	std::string out;
	std::string piece;
	for (size_t i = 0; i <= s.size(); i++)
	{
		if (i < s.size() && (unsigned char) s[i] >= 0x20)
		{
			piece += s[i];
			continue;
		}
		out += utf8 ? piece : ZapitTools::UTF8_to_Latin1(piece);
		piece.clear();
		if (i < s.size())
			out += '_';
	}
	for (size_t i = 0; i < out.size(); i++)
	{
		if ((unsigned char) out[i] < 0x20)
			out[i] = '_';
	}
	return out;
}

/* The text of a template, which may name a folder of its own: encoded,
   then each '/' in the result becomes '_' as well. */
std::string literal(const std::string &s, bool utf8)
{
	std::string out = encoded(s, utf8);
	for (size_t i = 0; i < out.size(); i++)
	{
		if (out[i] == '/')
			out[i] = '_';
	}
	return out;
}

} // namespace

namespace recordname
{

std::string clean(const std::string &value, bool utf8)
{
	std::string out = encoded(value, utf8);
	// encoded() leaves no null byte, so replace_char sees all of it
	if (!out.empty())
		ZapitTools::replace_char(&out[0]);
	return out;
}

std::string field(const std::string &value, bool utf8)
{
	const size_t max = 255;
	std::string out = clean(value, utf8);
	if (out.size() <= max)
		return out;
	size_t n = max;
	// in valid UTF-8 a continuation byte at the cut belongs to a character
	// that starts at most three bytes before it
	if (utf8)
	{
		for (int k = 0; k < 3 && n > 0 && ((unsigned char) out[n] & 0xc0) == 0x80; k++)
			n--;
	}
	return out.substr(0, n);
}

std::string defaultTemplate(const std::string &tmpl)
{
	return tmpl.empty() ? std::string("%C_%T_%d_%t") : tmpl;
}

std::string expand(const std::string &tmpl, const std::string &channel,
		   const std::string &title, const std::string &info,
		   const std::string &date, const std::string &time, bool utf8)
{
	std::string out;
	std::string text;	// template text since the last placeholder
	for (size_t i = 0; i < tmpl.size(); i++)
	{
		std::string value;
		bool placeholder = tmpl[i] == '%' && i + 1 < tmpl.size();
		if (placeholder)
		{
			switch (tmpl[i + 1])
			{
				case 'C':
					value = channel.empty() ? std::string("no_channel") : field(channel, utf8);
					break;
				case 'T':
					value = title.empty() ? std::string("no_title") : field(title, utf8);
					break;
				case 'I':
					value = info.empty() ? std::string("no_info") : field(info, utf8);
					break;
				case 'd':
					value = date;
					break;
				case 't':
					value = time;
					break;
				default:
					placeholder = false;
			}
		}
		if (!placeholder)
		{
			text += tmpl[i];
			continue;
		}
		out += literal(text, utf8) + value;
		text.clear();
		i++;
	}
	return out + literal(text, utf8);
}

std::string channelFolder(const std::string &channel, bool utf8)
{
	const std::string folder = clean(channel, utf8);
	// nothing but dots: the recording folder itself, its parent or a hidden folder
	if (folder.find_first_not_of('.') == std::string::npos)
		return std::string();
	return folder;
}

bool makeFolder(const std::string &path)
{
	struct stat st;
	if (stat(path.c_str(), &st) == 0)
		return S_ISDIR(st.st_mode);
	if (errno != ENOENT)
		return false;
	if (mkdir(path.c_str(), 0755) == 0)
		return true;
	// made by somebody else since the stat
	return errno == EEXIST && stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string join(const std::string &dir, const std::string &part)
{
	if (!dir.empty() && dir[dir.size() - 1] == '/')
		return dir + part;
	return dir + "/" + part;
}

std::string recordingPath(const Parts &p, size_t room)
{
	std::string folder = p.dir;
	if (p.want_folder && p.folder_made)
	{
		const std::string own = channelFolder(p.channel, p.utf8);
		if (!own.empty())
			folder = join(p.dir, own);
	}
	std::string path = join(folder, p.stem);
	if (path.size() + 1 > room)
		return std::string();
	if (p.temp)
		path += std::string("_temp").substr(0, room - 1 - path.size());
	return path;
}

bool isTimeshiftFile(const std::string &name)
{
	static const char *const endings[] = { "_temp.ts", "_temp.xml" };
	for (const char *ending : endings)
	{
		const size_t len = strlen(ending);
		if (name.size() >= len && name.compare(name.size() - len, len, ending) == 0)
			return true;
	}
	return false;
}

} // namespace recordname
