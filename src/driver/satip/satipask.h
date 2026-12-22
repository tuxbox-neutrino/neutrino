/*
 * satipask.h - a short question to a server over TCP
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup)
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

#ifndef __SATIPASK_H__
#define __SATIPASK_H__

#include <stddef.h>
#include <stdint.h>

#include <string>

#include <netinet/in.h>

namespace satip
{

/* An IPv4 address in digits with a port; false for anything else, a host
   name above all: finding its address could take any time. */
bool addressOf(const std::string &address, int port, struct sockaddr_in &out);

/* Waits for events on fd until end_ms by monoMs(). False when the time is up
   or something came in on wake, which is -1 where nothing is to end it. */
bool waitFor(int fd, short events, int wake, int64_t end_ms);

/* Whether something came in on wake; never for -1. */
bool wokenUp(int wake);

/* Sends request on a connection of its own and reads the answer until whole
   says that it is complete, the server ends it, max bytes are in or waitFor()
   gives up. What came by then is in answer. False: there was no connection,
   or no room for the request, which is to be short. */
bool converse(const struct sockaddr_in &to, const std::string &request, bool (*whole)(const std::string &),
	      size_t max, int wake, int64_t end_ms, std::string &answer);

}

#endif
