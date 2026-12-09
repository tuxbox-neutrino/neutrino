/*
 * cam_mmi.h - the dialog with a CI module, without the screen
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
 * A module talks through menus, lists and enquiries. A dialog belongs to
 * the user, who opened the module's menu, or to the module, which showed
 * something by itself. This holds the state of the dialog of every slot
 * and says which slot has the one window they share.
 *
 * What a module sent and what the user did comes in; the orders for the
 * modules and the picture to show come out. Nothing here touches a module
 * or the screen, and the time is handed in, so every rule can be driven
 * without either.
 *
 * In a dialog of the module nothing goes to the module unless the user
 * pressed a key, except the answer to an enquiry: the saved PIN, or an
 * empty answer where nobody types. In a dialog the user opened, every
 * enquiry is asked in the window.
 */

#ifndef __cam_mmi_h__
#define __cam_mmi_h__

#include <stdint.h>
#include <string>
#include <vector>

namespace cammmi
{

/* a point in time, in milliseconds, from any steady clock */
typedef uint64_t msec_t;

/* slots a kind, as many as the settings hold */
const int kSlots = 4;

enum SlotKind
{
	CI,
	Smartcard
};

struct SlotId
{
	SlotKind kind;
	int nr;

	SlotId(SlotKind k = CI, int n = 0) : kind(k), nr(n) {}
	bool operator==(const SlotId &other) const { return kind == other.kind && nr == other.nr; }
};

/* How long the module has to answer an order of the user. */
const msec_t kAnswerTime = 10000;
/* How long it may still answer where silence is an answer too. */
const msec_t kQuietTime = 3000;
/* How long a screen the module closed stays, in case the next one follows. */
const msec_t kLingerTime = 300;
/* How long a menu may still come when the module closed while it was entered. */
const msec_t kCloseOnEnterTime = 1000;
/* How long the screen a dialog ended before belongs to that dialog. */
const msec_t kLateTime = 10000;
/* The saved PIN answers this many enquiries within this time by itself. */
const int kPinRepeats = 2;
const msec_t kPinRepeatTime = 10000;
/* The answer length a module names when it does not know it. */
const int kLengthUnknown = 255;

struct Screen
{
	enum Kind
	{
		Menu,
		List
	};

	Kind kind;
	std::string title;
	std::vector<std::string> text;    // lines above the entries
	std::vector<std::string> bottom;  // lines below them
	std::vector<std::string> items;

	Screen() : kind(List) {}
	/* A menu without entries has nothing to choose from: a list. */
	bool hasChoice() const { return kind == Menu && !items.empty(); }
};

struct Enquiry
{
	std::string text;
	bool blind;   // the input is not shown
	int length;   // of the answer, or kLengthUnknown

	Enquiry() : blind(false), length(0) {}
};

struct Order
{
	enum Kind
	{
		Enter,        // open the module's menu
		Answer,       // entry of a menu, 0: none, leave the screen
		Input,        // the answer to an enquiry
		InputCancel,  // no answer to it
		Close         // end the dialog
	};

	Kind kind;
	SlotId slot;
	int entry;
	std::string text;

	Order(Kind k, SlotId s, int e = 0, const std::string &t = std::string()) : kind(k), slot(s), entry(e), text(t) {}
};

enum Notice
{
	Inserted,
	Ready,
	Failed,
	Removed,
	NoAnswer
};

/* How a dialog that had the window ended. */
enum End
{
	NotEnded,
	Ended,
	EndedAllMenus   // the menus under it close as well
};

/* What the window shows. */
struct View
{
	enum Kind
	{
		Nothing,
		Wait,   // the module is to answer; a screen may stand behind
		Show,   // a screen of the module
		Ask,    // an enquiry
		Note    // a notice about a slot
	};

	Kind kind;
	SlotId slot;
	bool by_user;       // the user opened the dialog
	bool has_screen;    // Wait: screen holds the one shown last
	bool closing;       // the module closed; the screen stays a moment
	Screen screen;
	Enquiry enquiry;
	unsigned enquiry_id;
	Notice notice;
	std::string name;   // Note: of the module, where it is known

	View() : kind(Nothing), by_user(false), has_screen(false), closing(false), enquiry_id(0), notice(Inserted) {}
};

/* The settings of a slot, by its number. */
class Settings
{
	public:
		virtual ~Settings() {}
		virtual bool ignoreMessages(int nr) const = 0;
		virtual bool savePin(int nr) const = 0;
		virtual std::string pin(int nr) const = 0;
		virtual void setPin(int nr, const std::string &pin) = 0;
};

class CCamMmi
{
	public:
		explicit CCamMmi(Settings &settings);

		/* What a module sent. */
		void onScreen(SlotId slot, const Screen &screen, msec_t now);
		void onEnquiry(SlotId slot, const Enquiry &enquiry, msec_t now);
		void onClose(SlotId slot, msec_t now);
		/* Inserted, Ready, Failed or Removed. All but Ready end the dialog of the slot. */
		void onNotice(SlotId slot, Notice what, const std::string &name, msec_t now);
		/* The module was reset from this side; it does not say so itself. */
		void onReset(SlotId slot, msec_t now);

		/* What the user did. All but open() act on the slot that has the window. */
		/* From the menu. Refused while a dialog has the window. */
		bool open(SlotId slot, msec_t now);
		/* An entry of a menu, counted from 1. */
		void choose(int entry, msec_t now);
		/* Back on a screen, OK on one without a choice. */
		void back(msec_t now);
		/* The menu key, and back while the module is to answer. */
		void quit(bool all_menus, msec_t now);
		/* Any other key. true: the window is gone and the key goes on to act. */
		bool otherKey(msec_t now);
		/* The time the window shows a screen or a notice without a key is over. */
		void displayTimeout(msec_t now);
		/* Something else takes the screen: the window has to go at once. */
		void abort(msec_t now);
		/* The PIN window is done. confirmed: the user confirmed the input. */
		void answer(unsigned enquiry_id, const std::string &text, bool confirmed, msec_t now);
		/* Whether the enquiry the PIN window shows is still the one to answer. */
		bool enquiryValid(unsigned enquiry_id) const;
		/* Nothing is shown in standby, and nobody types. */
		void setStandby(bool on, msec_t now);

		/* The next point in time something is due, 0: none. */
		msec_t deadline() const;
		void onTime(msec_t now);

		/* The orders for the modules since the last call, in their order. */
		std::vector<Order> takeOrders();
		/* How the dialogs that had the window ended since the last call. */
		End takeEnd();
		/* The same, and it stays to be taken. */
		End ended() const { return end_; }
		View view() const;
		/* Counts up whenever the view changes. */
		unsigned generation() const { return generation_; }
		/* Whether a module sits in the slot. reported: what the slot itself
		   says, which holds until the first plug event was seen. */
		bool present(SlotId slot, bool reported) const;

	private:
		enum State
		{
			Idle,
			Entering,      // the user opened the menu, no screen yet
			Showing,
			Waiting,       // an order of the user is out, the module has to answer
			WaitingQuiet,  // it may answer or stay silent
			Asking,
			Closing,       // the module closed, the screen lingers
			Hidden         // a dialog of the module that is not shown
		};

		enum Plugged
		{
			Unknown,
			Present,
			Empty
		};

		struct Model
		{
			State state;
			bool by_user;
			bool has_screen;
			Screen screen;
			Enquiry enquiry;
			unsigned enquiry_id;
			msec_t deadline;
			bool close_seen;     // Entering: the module closed meanwhile
			msec_t late_until;   // the next screen until then is a late one
			msec_t pin_since;    // start of the time the PIN repeats are counted in
			int pin_count;
			Plugged plugged;
			uint64_t arrival;    // order among those that wait for the window

			Model();
		};

		static int indexOf(SlotId slot);
		static SlotId slotOf(int index);
		static bool wantsWindow(const Model &m);

		void order(Order::Kind kind, int index, int entry = 0, const std::string &text = std::string());
		void claim(int index);
		void release(int index, End how);
		void finish(int index, End how);
		void hide(int index);
		void abortModel(int index, msec_t now);
		void answered(int index, bool sent, msec_t now);
		void note(Notice what, int index, const std::string &name);
		bool takeLate(Model &m, msec_t now);
		bool keepsPin(SlotId slot) const;
		bool pinMayAnswer(Model &m, msec_t now);

		Settings &settings_;
		Model models_[2 * kSlots];
		int owner_;              // who has the window, -1: nobody
		uint64_t arrivals_;
		unsigned enquiries_;
		bool standby_;
		bool note_shown_;
		Notice note_;
		int note_index_;
		std::string note_name_;
		End end_;
		unsigned generation_;
		std::vector<Order> orders_;
};

} // namespace cammmi

#endif
