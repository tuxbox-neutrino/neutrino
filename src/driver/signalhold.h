/*
 * signalhold.h - keeps the program's shutdown signals off a thread for a while
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server)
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

#ifndef __signalhold_h__
#define __signalhold_h__

#include <pthread.h>
#include <signal.h>

/* The program's handler for SIGTERM and SIGINT takes the program down on the
   thread it interrupts, and waits there for other threads to end. A thread
   holds the two signals back with this while it has a lock those threads
   need, or while it is half-way through what the handler undoes. A signal
   that comes meanwhile goes to another thread, or is handled when the hold
   ends. */
class SignalHold
{
	public:
		SignalHold()
		{
			sigset_t block;
			sigemptyset(&block);
			sigaddset(&block, SIGTERM);
			sigaddset(&block, SIGINT);
			pthread_sigmask(SIG_BLOCK, &block, &old);
		}
		~SignalHold() { pthread_sigmask(SIG_SETMASK, &old, NULL); }

	private:
		SignalHold(const SignalHold &);
		SignalHold &operator=(const SignalHold &);
		sigset_t old;
};

#endif
