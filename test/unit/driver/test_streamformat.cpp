/*
 * test_streamformat.cpp - tests for the inputs the stream server takes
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

#include "support/catch.hpp"

#include <driver/streamformat.h>

/* The names are libavformat's, as av_dump_format prints them. */
TEST_CASE("the stream server takes the video inputs it took before", "[stream]")
{
	CHECK(streamInputSupported("hls", "hls"));
	CHECK(streamInputSupported("applehttp", "applehttp"));
	CHECK(streamInputSupported("mpegts", "hls"));
	CHECK(streamInputSupported("matroska,webm", "hls"));
	CHECK(streamInputSupported("avi", "hls"));
	CHECK(streamInputSupported("mov,mp4,m4a,3gp,3g2,mj2", "hls"));
}

/* Web radio stations send MP3 or ADTS AAC; streaming such a channel over
   port 31339 (xupnpd, other boxes) ended in "not supported format [mp3]". */
TEST_CASE("the stream server takes MP3 and AAC radio streams", "[stream]")
{
	CHECK(streamInputSupported("mp3", "hls"));
	CHECK(streamInputSupported("aac", "hls"));
}

TEST_CASE("the stream server refuses inputs the TS muxer cannot copy", "[stream]")
{
	CHECK_FALSE(streamInputSupported("ogg", "hls"));
	CHECK_FALSE(streamInputSupported("flac", "hls"));
	CHECK_FALSE(streamInputSupported("wav", "hls"));
	CHECK_FALSE(streamInputSupported(NULL, "hls"));
	/* an old library's HLS name is no HLS for a new one */
	CHECK_FALSE(streamInputSupported("applehttp", "hls"));
}
