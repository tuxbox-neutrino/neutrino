/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2011 CoolStream International Ltd
	Copyright (C) 2026 Tuxbox-Project (rework)
	License: GPLv2

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation;

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/


#ifndef __cam_menu__
#define __cam_menu__


#include <string>

#include "gui/widget/menue.h"
#include <ca_hal.h>


class CCAMMenuHandler : public CMenuTarget, public CChangeObserver
{
	public:
		/* What tells a row of the menu from the others when the menu is
		   built anew. The rows each slot brings - the one that enters it,
		   the one that resets it, its switches for messages and for the
		   PIN - are known by a key that names the slot, as the same rows
		   come again for the next slot and two modules can carry the same
		   name. Every other row is known by its name. */
		struct RowId
		{
			bool by_key;
			std::string text;

			RowId() : by_key(false) {}
			RowId(bool k, const std::string &t) : by_key(k), text(t) {}
			bool operator==(const RowId &o) const { return by_key == o.by_key && text == o.text; }
		};
	private:
		cCA *ca;
		/* the row the bar stood on when the menu was last left */
		RowId last_row_;
		int doMainMenu();
		int showMainMenu(int &selected, RowId &selected_row, bool again, bool &left);
	public:
		void init(void);
		int exec(CMenuTarget* parent,  const std::string &actionkey);
		int handleMsg (const neutrino_msg_t msg, neutrino_msg_data_t data);
		bool changeNotify(const neutrino_locale_t OptionName, void * /*data*/);
};
#endif

