/*
 * satipsource.h - the box's SAT>IP server and what it may lend
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, box)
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
 * Everything here is called on the GUI thread, which is the one that may
 * read the tuner setup and the channel list. The server's own threads get
 * what they need of both as a catalog, a value.
 */

#ifndef __satipsource_h__
#define __satipsource_h__

#include <string>
#include <vector>

#include <driver/satip/satipmatch.h>

namespace satip
{

/* The satellites set up on the satellite frontends with their DiSEqC port,
   and every satellite transponder of the channel list with the channels on
   it that are present, in the order they stand in for it. Returns how many
   frontends the satellites come from. */
unsigned buildCatalog(satipmatch::Catalog &out);

/* The satellite each src of a request names, by name, src 1 first: as the
   running server takes them, which follows a change of the frontends'
   setup with its next catalog, or as it would take them if started now. */
void sourceNames(std::vector<std::string> &out);

/* Starts the server by the settings, announced in the home network where
   they say so. False when it is switched off, the stream server it lends
   through does not run, its port is none, or it does not start on its
   port; reason then says which, and is empty for switched off. */
bool startServer(std::string &reason);
/* Returns once the server's threads have ended. After the stream server's
   stop that is after the one request for a tuner that may be under way.
   While the stream server runs, it is also after the lends have gone back,
   each in its turn behind a client's setup that is under way there. */
void stopServer();
bool serverRunning();
/* The port the server listens on, 0 when it does not run. */
int serverPort();

/* The running server begins or ends announcing itself in the home network,
   without a restart and with its sessions left as they are. Nothing where
   it does not run or already does so. */
void setAnnounce(bool on);

/* The channel list or the tuner setup changed. Left as it is while a scan
   runs: its end changes the channel list and comes here again. A server
   that can lend fewer or more tuners than before says so in its
   description. */
void catalogChanged();

}

#endif
