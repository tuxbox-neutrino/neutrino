/*
 * editgate.h - the bouquets changed by one side at a time
 *
 * Copyright (C) 2026 Tuxbox-Project (bouquet edit gate)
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
 * The screens of the box change the bouquets in place and save or throw the
 * change away later; the interfaces over the network change them through the
 * channel daemon, which saves the whole list each time. Either side at work
 * while the other holds changes it has not finished would write those out,
 * throw them away, or take bouquets from under a screen that points into
 * them. The gate lets one side in at a time. Neither side waits in it:
 * whoever finds it held is told so and decides what to do.
 */

#ifndef __coreapi_editgate_h__
#define __coreapi_editgate_h__

#include <stdint.h>

#include <functional>

namespace coreapi
{
namespace editgate
{

/* Held by the box while one of its screens changes bouquets in place, from
   before it reads what it means to change until the change is saved or
   thrown away, and while it runs a reload it put off. Each object holds at
   most one token of its own, so giving one back never ends the hold of
   another screen. Not copied: a copy would give the same token back twice. */
class BoxEdit
{
	public:
		BoxEdit();
		~BoxEdit();
		/* Once, without waiting. True when this object holds the gate
		   afterwards, also when it held it already; false while an
		   interface writer is let in. */
		bool take();
		/* Nothing when this object holds nothing. */
		void giveBack();
		bool held() const;
		/* The token this object holds goes to to, which gives back its own
		   first, without the gate being free in between: for a hold that has
		   to outlive the screen that took it. */
		void handOver(BoxEdit &to);
	private:
		BoxEdit(const BoxEdit &);
		BoxEdit &operator=(const BoxEdit &);
		uint64_t token_;
};

/* Asked for by an interface around one change of the bouquets or one reading
   of the channel lists. Let in unless the box holds the gate; when it is not,
   admitted() is false and the caller changes nothing. Any number of writers
   may be in at once, nested or on several threads. */
class InterfaceWrite
{
	public:
		InterfaceWrite();
		~InterfaceWrite();
		bool admitted() const;
	private:
		InterfaceWrite(const InterfaceWrite &);
		InterfaceWrite &operator=(const InterfaceWrite &);
		bool admitted_;
};

/* Whether a screen of the box, or a reload the box runs, holds the gate. */
bool boxEditOpen();

/* A box hold kept until the channel daemon has confirmed what was sent under
   it. While one is kept no new box edit is let in, take() failing, so that
   nothing starts on lists the daemon may still be changing; a hold taken
   before stays held. */
void beginSettling();
void endSettling();
bool settlingOpen();

/* Said once the program is closing, before anything is taken down: from then
   on no interface write and no new box edit is let in, and a wait for the
   channel daemon stops. Only a lock-free flag is set, so a signal handler may
   say it. */
void closing();
bool isClosing();

/* One question to the channel daemon that it answers only once it is through
   with every command sent before it: answered; gone, nobody listening at its
   socket any more, so nothing sent to it is still to be done; or no answer,
   which covers a daemon too busy to answer in time and every failure that
   says nothing about the daemon. */
enum class Attempt { Answered, Gone, NoAnswer };

/* Asks until the daemon answers or is gone, pausing between tries, and true
   then; false once the program is closing. */
bool settleWith(const std::function<Attempt()> &attempt, const std::function<void()> &pause);

namespace internal
{
// Undoes closing(), for the unit tests only: the flag lives as long as the process.
void reopenForTests();
}

} // namespace editgate
} // namespace coreapi

#endif
