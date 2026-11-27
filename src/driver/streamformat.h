/*
 * streamformat.h - which inputs the stream server passes on as a transport stream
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

#ifndef __STREAMFORMAT_H__
#define __STREAMFORMAT_H__

#include <string.h>

/* A web channel is copied into a transport stream without being decoded, so
 * its input must be one whose streams the TS muxer takes as they are. That is
 * the video containers, and the plain audio streams web radio stations send:
 * MP3 and AAC in ADTS frames. name is libavformat's name of the input format,
 * which can list several ("mov,mp4,m4a,3gp,3g2,mj2"); hls is that library's
 * name for HLS, "applehttp" in old versions. */
static inline bool streamInputSupported(const char *name, const char *hls)
{
	static const char *const kinds[] = { "mpegts", "matroska", "avi", "mp4", "mp3", "aac" };

	if (!name)
		return false;
	if (hls && strstr(name, hls))
		return true;
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
		if (strstr(name, kinds[i]))
			return true;
	return false;
}

#endif
