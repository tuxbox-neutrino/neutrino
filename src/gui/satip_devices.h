/*
 * satip_devices.h - the devices the SAT>IP server may lend to
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, devices)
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

#ifndef __SATIP_DEVICES__
#define __SATIP_DEVICES__

#include <gui/widget/menue.h>

#include <string>

/* The devices that asked the SAT>IP server for a tuner: their list, the
   page of one of them, and the question about a new one. */
class CSatipDevices : public CMenuTarget, CChangeObserver
{
	public:
		CSatipDevices();
		/* actionKey: empty for the list, "remove" for the entry of the
		   page that is open, else the key of the device to open. */
		int exec(CMenuTarget *parent, const std::string &actionKey);
		virtual bool changeNotify(const neutrino_locale_t OptionName, void *data);

		/* For the head of the main loop, where no screen is open. Takes
		   the notes of the server, and asks about a device that was turned
		   away where a question is due and the screen is free for one. */
		static void askIfDue();
		/* For the head of the main loop as well: tells once, as soon as the
		   screen is free, that the server did not start with the box. */
		static void tellIfDown();
		/* A standby begins: an answer to a question that is on the screen
		   meanwhile does not count. */
		static void standbyBegan();

	private:
		int showList();
		int showDevice(const std::string &which);

		// The list no longer shows the entries as they are.
		bool changed;
		/* The device of the open page, with its name and its decision as
		   the rows of the page hold them. */
		std::string key;
		std::string name;
		int lend;
		// The row of the name while the page is open.
		CMenuForwarder *name_row;
};

#endif
