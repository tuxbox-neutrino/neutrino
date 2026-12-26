/*
 *
 * (C) 2001 by fnbrd (fnbrd@gmx.de),
 *     2003 by thegoodguy <thegoodguy@berlios.de>
 *
 * Copyright (C) 2011-2012 CoolStream International Ltd
 *
 * License: GPLv2
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation;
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
 */

#ifndef __eitd_xmlutil_h__
#define __eitd_xmlutil_h__

#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include <string>

#include <xmltree/xmlinterface.h>
#include <zapit/client/zapittools.h>
#include <zapit/types.h>

void *insertEventsfromFile(void * data);

/* EPG readers at work. Whoever starts insertEventsfromFile in a thread
   counts it in with readerStarting() and, when the thread does not start,
   out again with readerNotStarted(); the reader counts itself out on every
   way it ends. insertEventsfromXMLTV counts itself only while it reads its
   file, one of the box or the one fetched, and puts its events in, not
   while it fetches its source.
   readersIdle() answers whether none is at work and, after
   holdUntilFirstRead(), whether a reader of either kind has ended since. */
void readerStarting();
void readerNotStarted();
void holdUntilFirstRead();
bool readersIdle();

/* A source for insertEventsfromXMLTV, which takes it over: it frees url, a
   copy made with strdup, and deletes the source. listed: a channel list
   named it, so it is fetched under the rules of downloadListedUrl and never
   read as a path of the box. */
struct XMLTVSource
{
	char *url;
	bool  listed;
};
void *insertEventsfromXMLTV(void * data);
bool readEventsFromFile(std::string &epgname, int &ev_count);
bool readEventsFromXMLTV(std::string &epgname, int &ev_count, bool delete_after = false);
bool readEventsFromDir(std::string &epgdir, int &ev_count);
void writeEventsToFile(const char *epgdir);
t_channel_id getepgid(const std::string &epg_name, bool &whole);
void relinkXMLTVChannels();

bool readEPGFilter(void);
void readDVBTimeFilter(void);
bool checkEPGFilter(t_original_network_id onid, t_transport_stream_id tsid, t_service_id sid);
bool checkBlacklist(t_channel_id channel_id);
bool checkNoDVBTimelist(t_channel_id channel_id);
void addEPGFilter(t_original_network_id onid, t_transport_stream_id tsid, t_service_id sid);
void clearEPGFilter();

#endif /* __sectionsd__debug_h__ */

