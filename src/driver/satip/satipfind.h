/*
 * satipfind.h - the SAT>IP servers in the home network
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
 * Looks for the servers a box can borrow tuners from: a search goes to every
 * device of the home network, and each one that answers as a SAT>IP server is
 * asked for its description. What they send is read with limits to its size
 * and number, and a description only from the address the answer came from.
 */

#ifndef __SATIPFIND_H__
#define __SATIPFIND_H__

#include <atomic>
#include <string>
#include <vector>

#include <netinet/in.h>
#include <pthread.h>

#include <driver/satip/satipssdp.h>

namespace satip
{

struct Found
{
	std::string name;     // as the server gives it, shorter than 64 bytes, "" for none
	std::string address;
	std::string uuid;     // without the "uuid:" in front, "" for none
	int         port;     // of its RTSP server
	int         tuners;   // its satellite tuners

	Found() : port(0), tuners(0) {}
};

const size_t kMaxFound = 16;

/* The port and the path of a description's address, http://<from>[:port]/...
   False for any other address than from, for a host name, and for a port or
   a path that is none. */
bool readLocation(const std::string &url, const struct in_addr &from, int &port, std::string &path);

/* What the HTTP answer with a description says of its server: name, uuid,
   satellite tuners and the port its RTSP server is at, 554 where it does not
   say. A server that does not name its tuners has one satellite tuner at
   least. False: no description, or that of a server without one. */
bool readDescription(const std::string &http_answer, Found &out);

/* How long a search takes, and what of it only a test sets. */
struct FindConfig
{
	int  collect_ms;  // for the answers to the search
	int  fetch_ms;    // for each description
	int  whole_ms;    // for all of it
	/* Searches by the loopback interface alone and lists this box as well. */
	bool loopback;
	int  search_port;

	FindConfig() : collect_ms(3000), fetch_ms(1000), whole_ms(8000), loopback(false), search_port(kSsdpPort) {}
};

/* The servers found, at most kMaxFound, without this box itself, in the
   order they answered. Something coming in on wake ends the search. False:
   it was ended, or there is no home network to search. */
bool find(std::vector<Found> &out, int wake, const FindConfig &config = FindConfig());

/* A search on a thread of its own, for a caller that shows meanwhile that it
   runs. For one thread, and for one search. */
class Search
{
	public:
		Search() : started(false), over(false), complete(false) { wake_fd[0] = wake_fd[1] = -1; }
		// Ends it where it still runs.
		~Search();
		// False: it does not run.
		bool start(const FindConfig &config = FindConfig());
		bool done() const { return over; }
		/* Ends the search where it still runs, and waits for its thread. True
		   with the servers in out where it had come to its end. */
		bool finish(std::vector<Found> &out);

	private:
		Search(const Search &);
		Search &operator=(const Search &);
		static void *entry(void *self);

		FindConfig         config;
		std::vector<Found> found;
		bool               started;   // and its thread not yet waited for
		std::atomic<bool>  over;
		bool               complete;  // the thread's until it ended
		int                wake_fd[2];
		pthread_t          thread;
};

}

#endif
