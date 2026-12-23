/*
 * listenport.h - the port of a server, changed while its thread waits
 *
 * Copyright (C) 2026 Tuxbox-Project (port change of a waiting server)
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

#ifndef __driver_listenport_h__
#define __driver_listenport_h__

#include <OpenThreads/Mutex>

#include <poll.h>

/* The listening socket of a server. One thread waits for its clients in
   poll(), and any other may change the port meanwhile.

   A poll() under way does not see that its socket is closed or that another
   one was opened: the thread waits on a pipe next to the socket, and each
   change writes to it. */
class CListenPort
{
	public:
		// The entries at the start of the thread's poll() that are for the port.
		enum { slots = 2 };

		CListenPort();
		~CListenPort();

		/* Leaves the port it listened on and listens on this one. Where
		   that fails, as on a port another program has or for a number
		   no port can have, it listens on none until the next call. */
		bool open(int port);
		void close();
		bool listening();

		// Before each poll(): fills the entries.
		void watch(struct pollfd *p);
		/* After it: the next client, on a descriptor that blocks and that
		   started programs do not inherit; -1 with errno set where none was
		   taken, and that is EAGAIN where none is waiting. */
		int accept(const struct pollfd *p);

	private:
		OpenThreads::Mutex mutex;
		int listen_fd; // -1: on no port
		int wake_fd[2];

		bool openSocket(int port);
		void closeSocket();
		void wake();

		CListenPort(const CListenPort &);
		CListenPort &operator=(const CListenPort &);
};

#endif
