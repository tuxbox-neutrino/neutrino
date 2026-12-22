/*
 * satip_use.h - the tuners of other boxes this box uses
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

#ifndef __SATIP_USE__
#define __SATIP_USE__

#include <driver/satip/satipfind.h>
#include <driver/satip/satipuse.h>
#include <gui/widget/menue.h>

#include <string>
#include <vector>

/* The tuners other boxes of the home network lend this one: their list, the
   search for boxes that lend, and the page of one tuner. The list works on
   what the file of satipclient says and writes it when it is left, and a
   change takes effect with a restart of the box: satipclient reads the file
   once, and zapit looks for its tuners once. */
class CSatipUse : public CMenuTarget, CChangeObserver
{
	public:
		CSatipUse();
		/* actionKey: empty for the list, "search" and "manual" for the two
		   ways to a new tuner, "entry" or "found" and a number for one of
		   the list or of the servers found, and "remove" for the tuner
		   whose page is open. */
		int exec(CMenuTarget *parent, const std::string &actionKey);
		virtual bool changeNotify(const neutrino_locale_t OptionName, void *data);

	private:
		int showList();
		int showFound();
		int showTuner(const satip::NetTuner &t, bool is_new);
		int editTuner(bool is_new);
		// What the page of a tuner holds goes into the list. False: it cannot.
		bool take(bool is_new);
		// False: ended by its user or by a message, which res then tells apart.
		bool search(int &res);
		/* The list goes into the file. False: it did not, and is read anew.
		   leave becomes true where the menus are to close after that. */
		bool store(bool &leave);

		satip::VtunerConf conf;
		// The file as it was read or written last.
		std::string stored;
		std::vector<satip::Found> found;
		std::vector<satip::Satellite> satellites;

		// The tuner whose page is open, as its rows hold it.
		satip::NetTuner tuner;
		satip::InputSats inputs;
		// It is a new one: until a satellite was chosen, they are proposed.
		bool propose;
		bool removed;
		CMenuForwarder *name_row;
};

#endif
