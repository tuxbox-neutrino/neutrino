/*
 * recordname.h - the file name of a recording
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
 *
 * A recording is named from a template with the channel, the title and the
 * info of its programme, the date and the time, and goes into the recording
 * folder or into a folder per channel below it. Template, channel, title and
 * info are meant as UTF-8 but may hold any byte; without UTF-8 on the file
 * system they are converted to Latin-1. None of them brings a '/' or a byte
 * below 0x20 into the name. Nothing here reads the settings: the caller says
 * whether the file system takes UTF-8, and the date and the time go in as
 * the caller gives them.
 */

#ifndef __recordname_h__
#define __recordname_h__

#include <stddef.h>

#include <string>

namespace recordname
{

/* value for a file name: each byte below 0x20 becomes '_'. Without utf8
   the text between those bytes is converted to Latin-1 piece by piece, so
   that no '_' is read as the continuation of a lead byte before it; a lead
   byte that lacks its continuation bytes at the end of a piece is dropped
   with the rest of the piece. A byte below 0x20 the conversion makes
   becomes '_' as well, then ZapitTools::replace_char replaces '/', spaces
   and the other characters it knows. */
std::string clean(const std::string &value, bool utf8);

/* clean(value, utf8), cut to at most 255 bytes. With utf8 a character at the
   end that lacks continuation bytes is dropped, whether this cut it or the
   value came like that. */
std::string field(const std::string &value, bool utf8);

/* The template a recording is named by: tmpl, or "%C_%T_%d_%t" when it is
   empty. */
std::string defaultTemplate(const std::string &tmpl);

/* tmpl with %C, %T and %I replaced by field() of channel, title and info
   ("no_channel", "no_title", "no_info" for an empty value) and %d, %t by
   date and time as given. The text of the template around them is
   converted like a value, without replace_char; then each '/' in it
   becomes '_'. An empty template gives an empty name. The name is at most
   242 bytes long, so that a number, "_temp" and the ending still fit a file
   name of 255: a longer one loses the end of the info first, then of the
   title, the channel and the whole. */
std::string expand(const std::string &tmpl, const std::string &channel,
		   const std::string &title, const std::string &info,
		   const std::string &date, const std::string &time, bool utf8);

/* The name of the folder a channel's recordings go into: clean(channel,
   utf8), not cut. Empty when that is empty or nothing but dots. */
std::string channelFolder(const std::string &channel, bool utf8);

/* Whether path is a folder, made with mode 0755 if it was missing. False for
   a file or anything else that is not a folder, and when it cannot be made;
   a missing parent is not made. */
bool makeFolder(const std::string &path);

/* dir and part with one '/' between them; the '/' is added only when dir
   does not end in one. */
std::string join(const std::string &dir, const std::string &part);

/* What a recording's path is made of. */
struct Parts
{
	std::string dir;	// the recording folder
	std::string channel;	// the channel's name, not converted
	std::string stem;	// the name from expand()
	bool utf8;		// the file system takes UTF-8
	bool want_folder;	// recordings go into a folder per channel; never for timeshift
	bool folder_made;	// that folder is there
	bool temp;		// a timeshift file: "_temp" follows the name

	Parts() : utf8(false), want_folder(false), folder_made(false), temp(false) {}
};

/* The path of a recording: the stem in the channel's folder when one is
   wanted, made and not empty, else in dir. Empty when that path does not fit
   room bytes with its null byte. A timeshift file gets "_temp" behind it, as
   much of it as still fits. */
std::string recordingPath(const Parts &p, size_t room);

/* Whether a file is one of a timeshift: "_temp" stands right before its
   ending, .ts or .xml. */
bool isTimeshiftFile(const std::string &name);

} // namespace recordname

#endif
