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

#include <driver/satip/satipaccess.h>
#include <driver/satip/satiplist.h>
#include <driver/satip/satipmatch.h>

namespace satip
{

/* The satellites set up on the satellite frontends with their DiSEqC port,
   and every satellite transponder of the channel list with the channels on
   it that are present, in the order they stand in for it. With list, the
   values of each of those channels as well, read in the same hold of the
   channel lock. Returns how many frontends the satellites come from. Not
   to be called with the channel lock held. */
unsigned buildCatalog(satipmatch::Catalog &out, std::vector<ListSource> *list);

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

/* The devices the server has seen and who of them may borrow. The list is
   read from its file with the first start of the server and kept from then
   on; none of the calls below shows anything on the screen. */

/* Takes the notes of the server into the list, and writes the list where
   that is due, with or without notes. */
void accessTake();
/* The setting of who may borrow becomes the one the server goes by. The
   server, the questions and every change of the list go by the setting as
   it was applied last: here, or at the start of the server. */
void accessApply();
/* The devices, the one heard of last first. */
void accessEntries(std::vector<AccessEntry> &out);
/* A new device finds no room in the list. */
bool accessFull();
/* A device with a decision may be set back to none. */
bool accessRoomToWait();
/* The decision about a device, in force at once and written down after
   the server has heard of it. True: the entry changed. */
bool accessDecide(const std::string &key, Decision d);
bool accessRename(const std::string &key, const std::string &name);
bool accessRemove(const std::string &key);
/* Does what accessTake() does, then tells the device to ask the user about
   now. False where there is none, the server does not run or every device
   may borrow. Whether the screen is free for a question is for the caller
   to tell. */
bool accessQuestion(AccessEntry &out);
/* A question about the device is being prepared: a write of that is tried
   before anything of it shows. A run that ends from here on, until
   accessShowing() has written, leaves a file that tells of a preparation
   at most, by which the next run may ask. False: the device was turned away
   too long ago by now, nothing of the question is to show, and the device
   may be asked about later. */
bool accessAsking(const std::string &key);
/* The question about the device is on the screen, after accessAsking().
   key_came: a key came in meanwhile, which would count as an answer nobody
   gave. True: the question counts as put for this run, and a write of that
   was tried before this returns; where it failed it is tried again later,
   and a run that ends before leaves the file as accessAsking() tells.
   False: the question is to be taken off the screen again, as a key came
   or the device was turned away too long ago by now; the device may be
   asked about later. */
bool accessShowing(const std::string &key, bool key_came);

/* The channel list or the tuner setup changed. Left as it is while a scan
   runs: its end changes the channel list and comes here again. A server
   that can lend fewer or more tuners than before says so in its
   description. */
void catalogChanged();

}

#endif
