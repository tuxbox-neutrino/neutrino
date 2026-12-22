/*
 * acceptretry.h - when a server tries again after a failed accept()
 *
 * Copyright (C) 2026 Tuxbox-Project (pause after a failed accept)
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

#ifndef __connection_acceptretry_h__
#define __connection_acceptretry_h__

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>

/* A connection that accept() could not take stays in the queue, and the
   socket stays readable: for as long as the cause lasts, such as no free
   descriptor, the next try fails at once. A server that repeats it without a
   pause keeps a processor busy and fills its log. One object goes with each
   listening socket; it says when to pause and logs a cause once. */
class CAcceptRetry
{
	public:
		// How long the server then leaves the socket alone.
		enum { pause_ms = 100 };

		CAcceptRetry() : logged(0) {}

		/* After an accept() that failed with err: whether to pause before
		   the next try. Not where that one may well succeed: a signal
		   came in between, a client went away, or none was waiting. */
		bool failed(int err, const char *server)
		{
			if (err == EINTR || err == ECONNABORTED || err == EAGAIN)
				return false;
			if (logged.exchange(err) != err)
				fprintf(stderr, "[%s] accept: %s\n", server, strerror(err));
			return true;
		}

		// After one that took a connection.
		void taken()
		{
			logged = 0;
		}

	private:
		// The cause logged last, 0: none since a connection was taken.
		std::atomic<int> logged;
};

#endif
