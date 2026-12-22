/*
 * satipwatch.h - whether the servers a box borrows tuners from answer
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
 *
 * satipclient registers a network tuner whether its server is there or not,
 * and a tune on one whose server is off only runs into its timeout. A thread
 * asks every such server now and then, and zapit leaves the tuners of one
 * that does not answer out of its search.
 *
 * An answer says that the server is there, not that it has a tuner free or
 * lets this box have one: SAT>IP tells that only when the tuner is asked for.
 */

#ifndef __SATIPWATCH_H__
#define __SATIPWATCH_H__

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include <zapit/fenetwork.h>

namespace satip
{

/* Whether an RTSP server at the IPv4 address answers OPTIONS with 200. The
   status line decides; the rest of the answer is only read, for whole_ms
   from the start and 4 KiB at most. False for a host name: finding its
   address could take any time. */
bool probe(const std::string &address, int port, int whole_ms);

/* When which server is asked: one that answered every 30 seconds, one that
   did not every 2 in the first minute of its silence and every 10 after that,
   and one that is asked for before any that is due. The two boxes may start
   together, or this one before its network is up. */
class ProbePlan
{
	public:
		explicit ProbePlan(size_t servers) : due_ms(servers, 0), silent_ms(servers, -1) {}
		// Asks for a server; once until it has its turn.
		void want(size_t server);
		// The server to ask now, -1 for none.
		int next(int64_t now_ms);
		void asked(size_t server, bool answered, int64_t now_ms);

	private:
		std::deque<size_t>   wanted;
		std::vector<int64_t> due_ms;
		std::vector<int64_t> silent_ms;  // when its silence was noticed, -1 if it answered last
};

/* A server of a network tuner. The state belongs to the frontend as well,
   which reads reachable and sets probe_wanted; the thread touches nothing
   else of it, and may outlive it. */
struct Watched
{
	std::string address;
	int         port;
	std::shared_ptr<fenetwork::NetState> state;
};

/* Starts the thread that asks the servers. Those the file names by a host
   name are left out, and their tuners count as reachable. tuners: all network
   tuners there are, also those that belong to no server. The thread closes
   the device of one whose client has ended (netdevice.h). False when there is
   nothing to do, or the thread runs already or does not start. */
bool startWatch(const std::vector<Watched> &servers, const std::vector<std::shared_ptr<fenetwork::NetState> > &tuners);
/* Ends the thread and waits for it, also amid a question. Nothing where it
   does not run. Both are for the program's thread, or for the one that takes
   the program down in its place. */
void stopWatch();

}

#endif
