/*
 * The dialog with the CI modules: entry, message loop and PIN window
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
 * Every message of a module comes in here, from whichever message loop
 * read it. It is checked, taken over and released, and the state of the
 * dialog (cam_mmi) is brought up to date at once. What that state has to
 * show is shown by one loop, with one window for the screens of a module
 * and one hint box for notices and texts. Of that loop there is never
 * more than one on the call stack: a message that arrives while another
 * window reads above it changes the state, and the screen follows when the
 * loop is back in turn. So two windows of a module never stand at once.
 */

#ifndef __cam_dialog_h__
#define __cam_dialog_h__

#include <map>
#include <string>
#include <vector>

#include <driver/rcinput.h>

#include "cam_mmi.h"
#include "cam_port.h"
#include "cam_window.h"

class CCamHint;
class CCamPinWindow;

class CCamDialog : public CCamPort::ResetListener
{
	public:
		static CCamDialog *getInstance();

		/* What a message loop hands on. A module message is taken, and the
		   loop of this dialog starts where there is something to show and
		   none runs yet. Without data the message is the call of this
		   dialog to itself to look whether something is left to show. */
		int handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data);

		/* From the menu: enters the menu of a module and stays until its
		   dialog has ended. true: the menu that called is to close, with
		   the menus below it or to be built anew, as takeRebuild() says. */
		bool open(cammmi::SlotId slot);

		/* Whether a module sits in the slot. */
		bool present(cammmi::SlotId slot);

		/* The menu that lists the slots is on screen. While it is, a module
		   that comes, goes or gets its name makes handleMsg() ask for all
		   menus to close, until takeRebuild() was asked: it says that the
		   list is to be built anew. Nothing new is shown in between, but a
		   dialog the user opened from the menu goes on to its end first. */
		void setMenuOpen(bool open);
		bool menuOpen() const { return menu_open_; }
		/* The name of the module in a slot as setMenuOpen() found it, for
		   the row of the list: what the list shows is what a later name
		   is compared with. Empty: no module, or none with a name yet. */
		std::string menuName(cammmi::SlotId slot) const;
		bool takeRebuild();

		/* Releases the message of a module that reached no queue. */
		static void discard(neutrino_msg_data_t data);

		void onModuleReset(cammmi::SlotId slot);

	private:
		friend class CCamPinWindow;

		class Settings : public cammmi::Settings
		{
			public:
				bool ignoreMessages(int nr) const;
				bool savePin(int nr) const;
				std::string pin(int nr) const;
				void setPin(int nr, const std::string &pin);
		};

		/* why the loop leaves at once */
		enum Abort
		{
			AbortHeld,      // a message is held back until the windows are gone
			AbortSystem,    // the application wants the screen
			AbortForKey     // a key was put back to act below
		};

		/* what the window has on screen */
		enum Shown
		{
			ShownNothing,
			ShownScreen,    // a screen of a module
			ShownWait       // that the module is to answer, and nothing else
		};

		/* what the hint box has on screen; it stands above the window */
		enum Hinted
		{
			HintedNothing,
			HintedNote,     // a notice about a slot
			HintedText      // a screen the module put up by itself, without a choice
		};

		CCamDialog();

		void take(neutrino_msg_data_t data);
		void dispatch();
		void syncStandby();
		void run();
		void abortLoop(Abort why);
		void putBack(neutrino_msg_t msg, neutrino_msg_data_t data);
		void serviceTime(cammmi::msec_t t);
		void showView(const cammmi::View &v, cammmi::msec_t t);
		void showScreen(const cammmi::View &v, bool over);
		void put(const CCamWindow::Content &content, Shown what, bool over);
		void showHint(Hinted what, const std::string &title, const std::string &text);
		void hideHint();
		void startDisplayTime(const cammmi::View &v, cammmi::msec_t t);
		void hideWindow();
		bool ask(const cammmi::View &v);
		bool onKey(neutrino_msg_t msg, neutrino_msg_data_t data, const cammmi::View &v, cammmi::msec_t t);
		bool forward(neutrino_msg_t msg, neutrino_msg_data_t data);
		cammmi::msec_t nextDue(const cammmi::View &v, cammmi::msec_t t) const;
		std::string moduleName(cammmi::SlotId slot);
		std::string noticeText(const cammmi::View &v);
		std::string screenText(const cammmi::Screen &s);
		void wakeLater();
		bool rebuildDue() const;
		std::string listedName(cammmi::SlotId slot);
		bool namesChanged();

		Settings settings_;
		cammmi::CCamMmi logic_;
		CCamPort *port_;
		CCamWindow *window_;
		bool in_loop_;
		bool menu_open_;
		bool rebuild_;
		std::string menu_names_[2 * cammmi::kSlots];

		/* the view the loop looked at last */
		bool seen_;
		unsigned seen_generation_;
		cammmi::View::Kind seen_kind_;
		cammmi::SlotId seen_slot_;

		/* what the window shows */
		Shown shown_;
		bool redraw_;                  // something painted over it
		cammmi::SlotId shown_slot_;    // ShownScreen: whose screen_ it is
		bool shown_by_user_;
		cammmi::Screen screen_;
		/* what the hint box shows, as it was handed in */
		CCamHint *hint_;
		Hinted hinted_;
		std::string hint_title_;
		std::string hint_text_;
		bool touched_;                 // the user pressed a key in this dialog
		cammmi::msec_t wait_since_;
		cammmi::msec_t display_end_;   // 0: the window stays
		cammmi::msec_t display_whole_; // of the time bar, 0: none
		/* The entry chosen last on a screen, to stand on it when the screen
		   returns, and the text that stood above the entries then. */
		struct Chosen
		{
			int entry;
			std::vector<std::string> text;

			Chosen() : entry(1) {}
		};
		std::map<std::string, Chosen> chosen_;
};

#endif
