/*
 * satipbackend.h - the SAT>IP server's tuners: lends of the stream server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, backend)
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
 * A request names a transponder by its parameters. The catalog says which
 * transponder of the channel list that is and which of its channels may
 * stand in for it; the stream server then holds a frontend for one of them
 * and runs the lend as a stream of it.
 *
 * The catalog is a value the GUI thread builds and hands over. The server's
 * threads read the copy kept here and never the channel list itself.
 */

#ifndef __satipbackend_h__
#define __satipbackend_h__

#include <OpenThreads/Mutex>

#include <driver/satip/satipmatch.h>
#include <driver/satip/satipserver.h>
#include <driver/satip/satipsignal.h>

namespace satip
{

class ZapitBackend : public Backend
{
	public:
		/* How long zapit has to tune for a lend. A client waits four
		   seconds for the answer to a request of its own; none waits for
		   this, but its next request finds the lend thread free again. */
		static const unsigned kLendBudgetMs = 3500;

		/* read reads the frontend a lend holds, on a thread of that lend. */
		explicit ZapitBackend(ReadFrontend read);

		// From the GUI thread, whenever the channel list or the tuner setup changed.
		void setCatalog(const satipmatch::Catalog &c);

		int ask(const satipmatch::Ask &ask, const Sender &to, Lend &out);
		bool update(const Lend &l, const std::set<uint16_t> &pids, bool play);
		State state(const Lend &l);
		void end(const Lend &l);
		void channels(std::vector<satipmatch::ListEntry> &out);

	private:
		const ReadFrontend read;
		OpenThreads::Mutex mutex;
		satipmatch::Catalog catalog;
};

}

#endif
