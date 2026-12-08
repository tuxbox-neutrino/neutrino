/*
 * cam_port.h - the way to the CI modules and smartcard slots
 *
 * Copyright (C) 2026 Thilo Graf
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
 * The menu and the module dialog reach a module through this and through
 * nothing else: how many slots there are, what sits in them, and the five
 * things a host can say to a module. It uses the calls every CA
 * implementation has.
 */

#ifndef __cam_port_h__
#define __cam_port_h__

#include <string>

#include "cam_mmi.h"

class CCamPort
{
	public:
		/* Hears of a reset from this side: a module does not report it. */
		class ResetListener
		{
			public:
				virtual ~ResetListener() {}
				virtual void onModuleReset(cammmi::SlotId slot) = 0;
		};

		static CCamPort *getInstance();
		virtual ~CCamPort() {}

		/* Never more than the settings hold a slot for. */
		virtual int slots(cammmi::SlotKind kind);
		virtual bool present(cammmi::SlotId slot);
		/* As UTF-8 on one line; empty where the module has none. */
		virtual std::string name(cammmi::SlotId slot);

		/* Resets the module and tells the listener. */
		void reset(cammmi::SlotId slot);
		void setResetListener(ResetListener *listener) { listener_ = listener; }

		virtual void enter(cammmi::SlotId slot);
		/* entry 0: none, leave the screen */
		virtual void answer(cammmi::SlotId slot, int entry);
		virtual void input(cammmi::SlotId slot, const std::string &text);
		virtual void inputCancel(cammmi::SlotId slot);
		virtual void close(cammmi::SlotId slot);

		/* What the window of the dialog did: "show", "replace", "hide",
		   "pin-open", "pin-close". Only a module that keeps a record of
		   a run uses it. */
		virtual void windowEvent(const char *what, const std::string &title = std::string(), int lines = 0);

	protected:
		CCamPort() : listener_(NULL) {}
		virtual void resetModule(cammmi::SlotId slot);

	private:
		ResetListener *listener_;
};

#endif
