/*
 * stopsignal.h - takes the program down after SIGTERM or SIGINT
 *
 * Copyright (C) 2026 Tuxbox-Project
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
 * The handler of the two signals only notes them: a teardown takes locks,
 * waits for threads and frees memory, and the code the signal interrupts may
 * hold any of that. The thread that runs the message loops takes the program
 * down, at the next of its checkpoints. A watching thread does it in its
 * place, with a shorter teardown, where that thread does not come to one in
 * time.
 */

#ifndef __system_stopsignal_h__
#define __system_stopsignal_h__

#include <semaphore.h>

namespace stopsignal
{

typedef void (*Teardown)();

/* How long the watching thread waits after a signal, in milliseconds. */
struct Limits
{
	int checkpoint_ms;	// for a checkpoint, then the shorter teardown runs
	int ready_ms;		// for ready() during the start, then the process ends
	int total_ms;		// for the end of a teardown, then the process ends

	Limits() : checkpoint_ms(2000), ready_ms(4000), total_ms(18000) {}
};

/* Called first in main(), on the thread that runs the message loops. end is
   the teardown on that thread and ends the process itself. late is the one
   beside a thread that may be anywhere meanwhile, so it saves and stops, and
   leaves alone what that thread may be painting with. */
void install(Teardown end, Teardown late, const Limits &limits = Limits());

/* What end() and late() use exists from here on. A signal noted before is
   served here. */
void ready();

/* Runs end() if a signal was noted, or late() while there is a Guest. Does not
   return if the watching thread has begun the teardown, and waits while another
   thread runs one that said begin(), for total_ms at most. Does nothing on any
   other thread, before ready() and in a teardown on this one. */
void checkpoint();

/* For as long as another thread than the one of the message loops uses what a
   teardown frees, as that of a client script does. While a teardown runs on
   another thread this one is neither let in nor out: constructor and destructor
   return only if the program goes on after it, as it does after a Critical. The
   thread of the message loops is let in and out at any time. */
class Guest
{
	public:
		/* Play: from before a script asks for the player until it is done with
		   it. That one a teardown asks to end, and waits for. */
		enum Kind { Script, Play };

		explicit Guest(Kind kind = Script);
		~Guest();
	private:
		Guest(const Guest &);
		Guest &operator=(const Guest &);

		const bool play;
		const bool counted;
};

/* How many plays there are beside the thread of the message loops, without those
   of this thread. */
int playsBeside();

/* Whether there is one on this thread, which can be that of the message loops. */
bool playsHere();

/* Whether the teardown on this thread runs beside one that may be anywhere in
   the GUI: that of a Guest, or that of the message loops where this is another.
   What such a thread uses is left to the end of the process then. Settled as
   the teardown begins, so the answer stays the same up to its end. */
bool beside();

/* Whether this is the thread of the message loops. */
bool onLoopThread();

/* A teardown without a signal begins: a signal from now on starts no second
   one, but the process is ended total_ms after it. Does not return if a
   teardown after a signal has begun on another thread, and waits for the end
   of one without. */
void begin();

/* The last part of a teardown that said begin(): a write that must not be cut
   short. While a Critical exists, neither SIGTERM or SIGINT nor a time limit
   ends the process. A signal that came before ends it in the constructor,
   ahead of the write, one that came meanwhile in the destructor. The teardown
   is over then: if the program goes on, there is nothing left to take down,
   and a signal ends the process at once. Where the write ends in a restart of
   the box, the Critical is never destroyed. */
class Critical
{
	public:
		Critical();
		~Critical();
	private:
		Critical(const Critical &);
		Critical &operator=(const Critical &);
};

/* Whether a signal was noted. From any thread. */
bool pending();

/* Whether the program is on its way out: a signal was noted, or a teardown
   without one has begun and is not over. From any thread; one that a teardown
   waits for asks this to stop its work in time. */
bool ending();

/* Gives the signals their default action back and says whether one was noted
   before. For the moment before the process image is replaced: a signal that
   comes later ends the process by itself. */
bool release();

/* Readable once a signal is noted, for the select() of a message loop; -1
   where checkpoint() does nothing. */
int wakeFd();

/* sem_wait() with checkpoints. */
void waitFor(sem_t *sem);

}

#endif
