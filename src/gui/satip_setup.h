/*
 * satip_setup.h - the settings of the SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, settings)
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

#ifndef __SATIP_SETUP__
#define __SATIP_SETUP__

#include <gui/widget/menue.h>

#include <string>

class CIntInput;
class CMenuOptionChooser;

/* The page under the tuner setup: the server on and off, whether it makes
   itself known in the home network, its port, how many tuners it lends at
   a time, whether a zap takes one back, who may borrow, the devices that
   asked, the tuners this box borrows itself, and the satellites as a client
   names them. */
class CSatipSetup : public CMenuTarget, CChangeObserver
{
	public:
		int exec(CMenuTarget *parent, const std::string &actionKey);
		virtual bool changeNotify(const neutrino_locale_t OptionName, void *data);

		CSatipSetup() : last_port(0), port_input(NULL), announce_row(NULL), priority_row(NULL), access_row(NULL), devices_row(NULL) {}

	private:
		// True: the page is to be painted anew.
		bool restart();

		// The port the server had before the change at hand.
		int last_port;
		// The port's input while the page is open.
		CIntInput *port_input;
		// The row of the announcement while the page is open.
		CMenuOptionChooser *announce_row;
		// Likewise the row of the picture's priority, NULL too where the box has no use for it.
		CMenuOptionChooser *priority_row;
		// And the rows of who may borrow and of the devices.
		CMenuOptionChooser *access_row;
		CMenuForwarder *devices_row;
};

#endif
