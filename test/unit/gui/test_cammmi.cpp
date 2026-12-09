/*
 * test_cammmi.cpp - the dialog with a CI module, without the screen
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * cammmi holds who owns the dialog with a module, what goes to the module
 * and what the window shows. These cases drive the shipped object: what a
 * module sent and what the user did goes in with a time, and the orders
 * and the view are compared.
 */

#include "support/catch.hpp"

#include <string>
#include <vector>

#include <gui/cam/cam_mmi.h>

using namespace cammmi;

namespace
{

struct FakeSettings : public Settings
{
	bool ignore[kSlots];
	bool save[kSlots];
	std::string pins[kSlots];

	FakeSettings()
	{
		for (int i = 0; i < kSlots; i++)
			ignore[i] = save[i] = false;
	}
	bool ignoreMessages(int nr) const { return ignore[nr]; }
	bool savePin(int nr) const { return save[nr]; }
	std::string pin(int nr) const { return pins[nr]; }
	void setPin(int nr, const std::string &pin) { pins[nr] = pin; }
};

const SlotId A(CI, 0);
const SlotId B(CI, 1);
const SlotId S(Smartcard, 0);

// a point in time to start from, so that 0 never is a time
const msec_t T = 100000;

Screen menu(const char *title, int entries = 3)
{
	Screen s;
	s.kind = Screen::Menu;
	s.title = title;
	for (int i = 0; i < entries; i++)
		s.items.push_back("entry");
	return s;
}

Screen list(const char *title)
{
	Screen s;
	s.kind = Screen::List;
	s.title = title;
	s.items.push_back("line");
	return s;
}

Enquiry pinEnquiry(int length = 4)
{
	Enquiry e;
	e.text = "PIN";
	e.blind = true;
	e.length = length;
	return e;
}

// The orders since the last call, as "enter c0, answer c0:2, input c0:1234,
// cancel c0, close c0".
std::string orders(CCamMmi &mmi)
{
	static const char *const names[] = {"enter", "answer", "input", "cancel", "close"};
	std::string out;
	const std::vector<Order> list = mmi.takeOrders();
	for (size_t i = 0; i < list.size(); i++)
	{
		const Order &o = list[i];
		if (i)
			out += ", ";
		out += names[o.kind];
		out += o.slot.kind == CI ? " c" : " s";
		out += std::to_string(o.slot.nr);
		if (o.kind == Order::Answer)
			out += ":" + std::to_string(o.entry);
		if (o.kind == Order::Input)
			out += ":" + o.text;
	}
	return out;
}

struct Fixture
{
	FakeSettings settings;
	CCamMmi mmi;

	Fixture() : mmi(settings) {}

	View::Kind kind() const { return mmi.view().kind; }
	std::string title() const { return mmi.view().screen.title; }

	// the user's dialog on slot A, with its first menu on screen
	void openWithMenu()
	{
		REQUIRE(mmi.open(A, T));
		mmi.onScreen(A, menu("main"), T + 200);
		REQUIRE(orders(mmi) == "enter c0");
	}
};

} // namespace

/* the dialog of the user */

TEST_CASE("U1: opening enters the module once and waits for its menu", "[gui][cammmi]")
{
	Fixture f;
	REQUIRE(f.mmi.open(A, T));
	REQUIRE(orders(f.mmi) == "enter c0");

	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Wait);
	REQUIRE(v.slot == A);
	REQUIRE(v.by_user);
	REQUIRE_FALSE(v.has_screen);
	REQUIRE(f.mmi.deadline() == T + kAnswerTime);
}

TEST_CASE("U2: the first screen ends the wait", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.title() == "main");
	REQUIRE(f.mmi.deadline() == 0);
	REQUIRE(f.mmi.takeEnd() == NotEnded);
}

TEST_CASE("U3: a module that stays silent after the entry is closed and named", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.open(A, T);
	orders(f.mmi);

	f.mmi.onTime(T + kAnswerTime - 1);
	REQUIRE(f.kind() == View::Wait);

	f.mmi.onTime(T + kAnswerTime);
	REQUIRE(orders(f.mmi) == "close c0");
	REQUIRE(f.mmi.takeEnd() == Ended);
	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Note);
	REQUIRE(v.notice == NoAnswer);
	REQUIRE(v.slot == A);
}

TEST_CASE("U4: a close while entering leaves the menu a moment to follow", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.open(A, T);
	orders(f.mmi);

	f.mmi.onClose(A, T + 500);
	REQUIRE(f.kind() == View::Wait);
	REQUIRE(f.mmi.deadline() == T + 500 + kCloseOnEnterTime);

	SECTION("the menu follows")
	{
		f.mmi.onScreen(A, menu("main"), T + 900);
		REQUIRE(f.kind() == View::Show);
		REQUIRE(f.mmi.deadline() == 0);
	}
	SECTION("nothing follows: the dialog ends without a word")
	{
		f.mmi.onTime(T + 500 + kCloseOnEnterTime);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == Ended);
		// nothing was owed: the next screen is a dialog of the module
		f.mmi.onScreen(A, list("news"), T + 3000);
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("a close late in the wait does not prolong it")
	{
		Fixture g;
		g.mmi.open(A, T);
		g.mmi.onClose(A, T + kAnswerTime - 100);
		REQUIRE(g.mmi.deadline() == T + kAnswerTime);
	}
}

TEST_CASE("U5: an entry is answered and the next screen waited for", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();

	f.mmi.choose(2, T + 1000);
	REQUIRE(orders(f.mmi) == "answer c0:2");
	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Wait);
	REQUIRE(v.has_screen);
	REQUIRE(v.screen.title == "main");
	REQUIRE(f.mmi.deadline() == T + 1000 + kAnswerTime);

	f.mmi.onScreen(A, menu("sub", 2), T + 1300);
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.title() == "sub");
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("U6: an entry that is not there is not answered", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.choose(0, T + 1000);
	f.mmi.choose(4, T + 1000);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Show);

	// a list has nothing to choose from
	f.mmi.onScreen(A, list("info"), T + 1100);
	f.mmi.choose(1, T + 1200);
	REQUIRE(orders(f.mmi) == "");

	// nor a menu without entries
	f.mmi.onScreen(A, menu("empty", 0), T + 1300);
	f.mmi.choose(1, T + 1400);
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("U7: back answers with no entry and leaves the rest to the module", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.back(T + 1000);
	REQUIRE(orders(f.mmi) == "answer c0:0");
	REQUIRE(f.kind() == View::Wait);
	REQUIRE(f.mmi.deadline() == T + 1000 + kQuietTime);

	SECTION("it shows the level above")
	{
		f.mmi.onScreen(A, menu("top"), T + 1200);
		REQUIRE(f.kind() == View::Show);
		REQUIRE(f.title() == "top");
	}
	SECTION("it closes")
	{
		f.mmi.onClose(A, T + 1200);
		f.mmi.onTime(T + 1200 + kLingerTime);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
	SECTION("it stays silent: the dialog ends without a notice")
	{
		f.mmi.onTime(T + 1000 + kQuietTime);
		REQUIRE(orders(f.mmi) == "close c0");
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
}

TEST_CASE("U8: a module that does not answer an entry is closed and named", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.choose(1, T + 1000);
	orders(f.mmi);

	f.mmi.onTime(T + 1000 + kAnswerTime);
	REQUIRE(orders(f.mmi) == "close c0");
	REQUIRE(f.mmi.view().kind == View::Note);
	REQUIRE(f.mmi.view().notice == NoAnswer);
	REQUIRE(f.mmi.takeEnd() == Ended);
}

TEST_CASE("U9: a screen the module closed stays a moment", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onClose(A, T + 1000);

	View v = f.mmi.view();
	REQUIRE(v.kind == View::Show);
	REQUIRE(v.closing);
	REQUIRE(f.mmi.deadline() == T + 1000 + kLingerTime);

	SECTION("the next screen takes its place")
	{
		f.mmi.onScreen(A, menu("next"), T + 1100);
		v = f.mmi.view();
		REQUIRE(v.kind == View::Show);
		REQUIRE_FALSE(v.closing);
		REQUIRE(v.screen.title == "next");
		REQUIRE(f.mmi.takeEnd() == NotEnded);
	}
	SECTION("nothing follows: the dialog is over")
	{
		f.mmi.onTime(T + 1000 + kLingerTime);
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == Ended);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("a closed screen is not answered")
	{
		f.mmi.choose(1, T + 1100);
		f.mmi.back(T + 1100);
		REQUIRE_FALSE(f.mmi.otherKey(T + 1100));
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.mmi.view().closing);
	}
	SECTION("the menu key ends it without a close of its own")
	{
		f.mmi.quit(true, T + 1100);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
	}
	SECTION("so does something else that takes the screen")
	{
		f.mmi.abort(T + 1100);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
	}
}

TEST_CASE("U10: the menu key ends the dialog and the menus under it", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.quit(true, T + 1000);
	REQUIRE(orders(f.mmi) == "close c0");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
	REQUIRE(f.mmi.takeEnd() == NotEnded);

	// the module owed nothing: what it shows next is a dialog of its own
	f.mmi.onScreen(A, list("news"), T + 2000);
	REQUIRE(f.kind() == View::Show);
	REQUIRE_FALSE(f.mmi.view().by_user);
}

TEST_CASE("U11: back while the module is to answer ends the dialog at once", "[gui][cammmi]")
{
	Fixture f;

	SECTION("before the first screen")
	{
		f.mmi.open(A, T);
		f.mmi.quit(false, T + 300);
		REQUIRE(orders(f.mmi) == "enter c0, close c0");
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
	SECTION("after an entry")
	{
		f.openWithMenu();
		f.mmi.choose(1, T + 1000);
		f.mmi.quit(false, T + 1300);
		REQUIRE(orders(f.mmi) == "answer c0:1, close c0");
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
	REQUIRE(f.kind() == View::Nothing);
}

TEST_CASE("U12: the screen that comes late belongs to the dialog that ended", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.choose(1, T + 1000);
	f.mmi.quit(false, T + 1300);
	orders(f.mmi);

	SECTION("it is not shown, the one after it is")
	{
		f.mmi.onScreen(A, menu("late"), T + 2000);
		REQUIRE(f.kind() == View::Nothing);
		f.mmi.onScreen(A, list("news"), T + 2500);
		REQUIRE(f.kind() == View::Show);
		REQUIRE(f.title() == "news");
	}
	SECTION("a close in between does not use the mark up")
	{
		f.mmi.onClose(A, T + 1500);
		f.mmi.onScreen(A, menu("late"), T + 2000);
		REQUIRE(f.kind() == View::Nothing);
	}
	SECTION("a late enquiry is not shown either and gets no answer")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T + 2000);
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("after the time the next screen is a new dialog")
	{
		f.mmi.onScreen(A, list("news"), T + 1300 + kLateTime);
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("opening again takes the next screen as the answer")
	{
		REQUIRE(f.mmi.open(A, T + 1500));
		f.mmi.onScreen(A, menu("main"), T + 1700);
		REQUIRE(f.kind() == View::Show);
		REQUIRE(f.mmi.view().by_user);
		// the mark is gone for good: it does not hit a later screen
		f.mmi.quit(true, T + 2000);
		f.mmi.onScreen(A, list("news"), T + 3000);
		REQUIRE(f.kind() == View::Show);
	}
}

TEST_CASE("U13: a screen nobody touches for the time of a menu closes everything", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();

	f.mmi.displayTimeout(T + 60000);
	REQUIRE(orders(f.mmi) == "close c0");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
}

TEST_CASE("U14: the display time rests while the module is to answer", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.choose(1, T + 1000);
	orders(f.mmi);

	f.mmi.displayTimeout(T + 2000);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Wait);
}

TEST_CASE("U15: something else taking the screen closes the dialog of the user", "[gui][cammmi]")
{
	Fixture f;

	SECTION("on a screen: nothing is owed")
	{
		f.openWithMenu();
		f.mmi.abort(T + 1000);
		REQUIRE(orders(f.mmi) == "close c0");
		REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
		f.mmi.onScreen(A, list("news"), T + 1500);
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("while entering: the menu that still comes is not shown")
	{
		f.mmi.open(A, T);
		f.mmi.abort(T + 300);
		REQUIRE(orders(f.mmi) == "enter c0, close c0");
		f.mmi.onScreen(A, menu("main"), T + 600);
		REQUIRE(f.kind() == View::Nothing);
	}
	SECTION("while waiting")
	{
		f.openWithMenu();
		f.mmi.back(T + 1000);
		f.mmi.abort(T + 1100);
		REQUIRE(orders(f.mmi) == "answer c0:0, close c0");
		f.mmi.onScreen(A, menu("top"), T + 1300);
		REQUIRE(f.kind() == View::Nothing);
	}
}

TEST_CASE("U16: opening is refused while a dialog has the window", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	REQUIRE_FALSE(f.mmi.open(A, T + 1000));
	REQUIRE_FALSE(f.mmi.open(B, T + 1000));
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.mmi.view().slot == A);

	// a slot that is none
	Fixture g;
	REQUIRE_FALSE(g.mmi.open(SlotId(CI, kSlots), T));
	REQUIRE_FALSE(g.mmi.open(SlotId(CI, -1), T));
	REQUIRE(orders(g.mmi) == "");
}

TEST_CASE("U17: opening over a hidden dialog of the module closes that first", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, list("news"), T);
	f.mmi.displayTimeout(T + 5000);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(orders(f.mmi) == "");

	REQUIRE(f.mmi.open(A, T + 6000));
	REQUIRE(orders(f.mmi) == "close c0, enter c0");
	REQUIRE(f.mmi.view().by_user);

	SECTION("the menu comes")
	{
		f.mmi.onScreen(A, menu("main"), T + 6300);
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("only a close comes: no telling whose it is, the wait is short")
	{
		f.mmi.onClose(A, T + 6100);
		REQUIRE(f.mmi.deadline() == T + 6100 + kCloseOnEnterTime);
		f.mmi.onTime(T + 6100 + kCloseOnEnterTime);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
}

TEST_CASE("U18: a walk through the menus enters the module once", "[gui][cammmi]")
{
	Fixture f;
	std::string all;

	f.mmi.open(A, T);
	f.mmi.onScreen(A, menu("main"), T + 200);
	f.mmi.choose(1, T + 1000);            // into a sub menu
	f.mmi.onScreen(A, menu("sub", 2), T + 1200);
	f.mmi.back(T + 2000);                 // back out of it
	f.mmi.onScreen(A, menu("main"), T + 2200);
	f.mmi.choose(3, T + 3000);            // a list
	f.mmi.onScreen(A, list("info"), T + 3200);
	f.mmi.back(T + 4000);                 // OK on the list
	f.mmi.onClose(A, T + 4100);           // the module closes ...
	f.mmi.onScreen(A, menu("main"), T + 4200);  // ... before the menu
	f.mmi.onScreen(A, menu("text", 0), T + 5000);  // a screen with text only
	f.mmi.back(T + 6000);
	f.mmi.onScreen(A, menu("main"), T + 6200);
	all = orders(f.mmi);

	REQUIRE(all == "enter c0, answer c0:1, answer c0:0, answer c0:3, answer c0:0, answer c0:0");
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.mmi.takeEnd() == NotEnded);
}

TEST_CASE("U19: a dialog a deadline ended takes the screen that comes late with it", "[gui][cammmi]")
{
	Fixture f;
	msec_t end = 0;

	SECTION("silent after the entry")
	{
		REQUIRE(f.mmi.open(A, T));
		end = T + kAnswerTime;
	}
	SECTION("silent after an entry was chosen")
	{
		f.openWithMenu();
		f.mmi.choose(1, T + 1000);
		end = T + 1000 + kAnswerTime;
	}
	SECTION("silent after back")
	{
		f.openWithMenu();
		f.mmi.back(T + 1000);
		end = T + 1000 + kQuietTime;
	}
	f.mmi.onTime(end);
	orders(f.mmi);
	REQUIRE(f.mmi.takeEnd() == Ended);

	// the answer that was owed comes after all: it opens no dialog
	f.mmi.onScreen(A, menu("late"), end + 2000);
	REQUIRE(f.kind() != View::Show);
	REQUIRE(orders(f.mmi) == "");
	// and the mark is used up by it
	f.mmi.onScreen(A, list("news"), end + 2500);
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.title() == "news");
	REQUIRE_FALSE(f.mmi.view().by_user);
}

/* the dialog of the module */

TEST_CASE("M1: a screen the module sends by itself is shown and nothing sent", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, menu("offer"), T);

	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Show);
	REQUIRE_FALSE(v.by_user);
	REQUIRE(v.slot == A);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.mmi.deadline() == 0);
}

TEST_CASE("M2: an answer of the user does not hold the module to a reply", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, menu("offer"), T);

	SECTION("an entry")
	{
		f.mmi.choose(1, T + 1000);
		REQUIRE(orders(f.mmi) == "answer c0:1");
	}
	SECTION("back")
	{
		f.mmi.back(T + 1000);
		REQUIRE(orders(f.mmi) == "answer c0:0");
	}
	REQUIRE(f.kind() == View::Wait);
	REQUIRE(f.mmi.deadline() == T + 1000 + kQuietTime);

	// silence: the window goes, nothing is sent, nothing is said
	f.mmi.onTime(T + 1000 + kQuietTime);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == Ended);

	// the dialog goes on at the module: its next screen is shown
	f.mmi.onScreen(A, list("thanks"), T + 9000);
	REQUIRE(f.kind() == View::Show);
}

TEST_CASE("M3: a screen of the module nobody touches goes by itself", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, list("news"), T);
	f.mmi.displayTimeout(T + 5000);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == Ended);
}

TEST_CASE("M4: another key takes a text of the module away and goes on to act", "[gui][cammmi]")
{
	Fixture f;

	SECTION("a text")
	{
		f.mmi.onScreen(A, list("news"), T);
		REQUIRE(f.mmi.otherKey(T + 1000));
		REQUIRE(f.kind() == View::Nothing);
	}
	SECTION("a menu keeps the window: the key is dropped")
	{
		f.mmi.onScreen(A, menu("offer"), T);
		REQUIRE_FALSE(f.mmi.otherKey(T + 1000));
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("in a dialog of the user it is dropped as well")
	{
		f.openWithMenu();
		f.mmi.onScreen(A, list("info"), T + 500);
		REQUIRE_FALSE(f.mmi.otherKey(T + 1000));
		REQUIRE(f.kind() == View::Show);
	}
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("M5: the module closes its own dialog", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, list("news"), T);

	SECTION("on screen: it lingers and ends")
	{
		f.mmi.onClose(A, T + 1000);
		REQUIRE(f.mmi.view().closing);
		f.mmi.onTime(T + 1000 + kLingerTime);
		REQUIRE(f.kind() == View::Nothing);
	}
	SECTION("on screen and something else takes the screen: it ends at once")
	{
		f.mmi.onClose(A, T + 1000);
		f.mmi.abort(T + 1100);
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.takeEnd() == Ended);
		// over, not hidden
		REQUIRE(f.mmi.open(A, T + 2000));
		REQUIRE(orders(f.mmi) == "enter c0");
	}
	SECTION("hidden: opening the menu afterwards has nothing to close")
	{
		f.mmi.displayTimeout(T + 5000);
		f.mmi.onClose(A, T + 6000);
		REQUIRE(f.mmi.open(A, T + 7000));
		REQUIRE(orders(f.mmi) == "enter c0");
	}
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("M6: something else taking the screen hides the dialog of the module", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, menu("offer"), T);

	SECTION("on a screen")
	{
		f.mmi.abort(T + 1000);
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
	SECTION("while it may answer")
	{
		f.mmi.choose(1, T + 500);
		REQUIRE(orders(f.mmi) == "answer c0:1");
		f.mmi.abort(T + 1000);
	}
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Nothing);

	// it is hidden, not over: the module still holds it
	REQUIRE(f.mmi.open(A, T + 2000));
	REQUIRE(orders(f.mmi) == "close c0, enter c0");
}

TEST_CASE("M7: only the user ends a dialog of the module with a close", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, menu("offer"), T);

	SECTION("the menu key on a screen")
	{
		f.mmi.quit(true, T + 1000);
		REQUIRE(orders(f.mmi) == "close c0");
		// the menus are not its own: they stay
		REQUIRE(f.mmi.takeEnd() == Ended);
		f.mmi.onScreen(A, list("news"), T + 1500);
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("back while it may answer: its answer is not shown")
	{
		f.mmi.choose(1, T + 500);
		f.mmi.quit(false, T + 1000);
		REQUIRE(orders(f.mmi) == "answer c0:1, close c0");
		REQUIRE(f.mmi.takeEnd() == Ended);
		f.mmi.onScreen(A, list("late"), T + 1500);
		REQUIRE(f.kind() == View::Nothing);
	}
}

TEST_CASE("M8: messages of a slot can be ignored", "[gui][cammmi]")
{
	Fixture f;
	f.settings.ignore[0] = true;

	SECTION("its screens are not shown")
	{
		f.mmi.onScreen(A, menu("offer"), T);
		REQUIRE(f.kind() == View::Nothing);
		f.mmi.onScreen(A, list("more"), T + 1000);
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("its enquiries are")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T);
		REQUIRE(f.kind() == View::Ask);
	}
	SECTION("the screen that takes an enquiry back is not shown either")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T);
		const unsigned id = f.mmi.view().enquiry_id;
		f.mmi.onScreen(A, list("blocked"), T + 1000);
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE_FALSE(f.mmi.enquiryValid(id));
		REQUIRE(f.mmi.takeEnd() == Ended);
		REQUIRE(orders(f.mmi) == "");
		// hidden, not over: opening the menu closes it first
		REQUIRE(f.mmi.open(A, T + 2000));
		REQUIRE(orders(f.mmi) == "close c0, enter c0");
	}
	SECTION("the dialog of the user is not touched by it")
	{
		f.openWithMenu();
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("another slot is not touched by it")
	{
		f.mmi.onScreen(B, menu("offer"), T);
		REQUIRE(f.kind() == View::Show);
	}
}

TEST_CASE("M9: without a key nothing but answers to enquiries goes to the module", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";
	msec_t t = T;

	f.mmi.onNotice(A, Inserted, "", t);
	f.mmi.onNotice(A, Ready, "module", t += 3000);
	f.mmi.onScreen(A, menu("offer"), t += 1000);
	f.mmi.displayTimeout(t += 30000);
	f.mmi.onScreen(A, list("news"), t += 1000);
	f.mmi.onClose(A, t += 2000);
	f.mmi.onTime(t += kLingerTime);
	f.mmi.onEnquiry(A, pinEnquiry(), t += 60000);     // the saved PIN
	Enquiry visible = pinEnquiry();
	visible.blind = false;
	f.mmi.onEnquiry(A, visible, t += 60000);          // a window
	const unsigned id = f.mmi.view().enquiry_id;
	f.mmi.answer(id, "", false, t += 30000);          // it ran out
	f.mmi.onScreen(A, list("text"), t += 1000);
	f.mmi.abort(t += 1000);
	f.mmi.onScreen(A, list("text"), t += 1000);
	f.mmi.setStandby(true, t += 1000);
	f.mmi.onScreen(A, menu("offer"), t += 1000);
	f.mmi.onEnquiry(A, visible, t += 1000);           // nobody there to type
	f.mmi.onTime(t += 60000);

	REQUIRE(orders(f.mmi) == "input c0:1234, cancel c0, cancel c0");
}

TEST_CASE("M10: what the module sends next takes the place of its screen", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, menu("offer"), T);

	SECTION("a screen on a screen")
	{
		f.mmi.onScreen(A, list("news"), T + 1000);
		REQUIRE(f.kind() == View::Show);
		REQUIRE(f.title() == "news");
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("an enquiry on a screen")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1000);
		REQUIRE(f.kind() == View::Ask);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("a screen while it may answer")
	{
		f.mmi.choose(1, T + 1000);
		f.mmi.onScreen(A, list("news"), T + 1200);
		REQUIRE(f.kind() == View::Show);
		REQUIRE(f.title() == "news");
		REQUIRE(orders(f.mmi) == "answer c0:1");
	}
	SECTION("an enquiry while it may answer")
	{
		f.mmi.choose(1, T + 1000);
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1200);
		REQUIRE(f.kind() == View::Ask);
		REQUIRE(orders(f.mmi) == "answer c0:1");
	}
	REQUIRE_FALSE(f.mmi.view().by_user);
	REQUIRE(f.mmi.deadline() == 0);
	REQUIRE(f.mmi.takeEnd() == NotEnded);
}

/* enquiries */

TEST_CASE("Q1: the saved PIN answers a blind enquiry of its length without a window", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";

	f.mmi.onEnquiry(A, pinEnquiry(), T);
	REQUIRE(orders(f.mmi) == "input c0:1234");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.deadline() == 0);
	REQUIRE(f.mmi.takeEnd() == NotEnded);
}

namespace
{

void asksInAWindow(Fixture &f, const Enquiry &e)
{
	f.mmi.onEnquiry(A, e, T);
	REQUIRE(orders(f.mmi) == "");
	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Ask);
	REQUIRE(v.enquiry.length == e.length);
	REQUIRE_FALSE(v.by_user);
}

} // namespace

TEST_CASE("Q2: without a PIN that fits the enquiry gets a window", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";
	Enquiry e = pinEnquiry();

	SECTION("the option is off")
	{
		f.settings.save[0] = false;
		asksInAWindow(f, e);
	}
	SECTION("the input is shown")
	{
		e.blind = false;
		asksInAWindow(f, e);
	}
	SECTION("another length is asked for")
	{
		e.length = 6;
		asksInAWindow(f, e);
	}
	SECTION("the length is not known")
	{
		e.length = kLengthUnknown;
		asksInAWindow(f, e);
	}
	SECTION("no PIN is saved")
	{
		f.settings.pins[0] = "";
		e.length = 0;
		asksInAWindow(f, e);
	}
}

TEST_CASE("Q3: a module that keeps asking is not fed the saved PIN forever", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";
	f.settings.save[1] = true;
	f.settings.pins[1] = "9999";

	for (int i = 0; i < kPinRepeats; i++)
		f.mmi.onEnquiry(A, pinEnquiry(), T + i * 1000);
	REQUIRE(orders(f.mmi) == "input c0:1234, input c0:1234");

	SECTION("the next one within the time: the PIN goes and a window asks")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T + kPinRepeatTime - 1);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.settings.pins[0] == "");
		REQUIRE(f.kind() == View::Ask);
	}
	SECTION("the next one after the time counts anew")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T + kPinRepeatTime);
		REQUIRE(orders(f.mmi) == "input c0:1234");
		REQUIRE(f.settings.pins[0] == "1234");
	}
	SECTION("the other slot counts for itself")
	{
		f.mmi.onEnquiry(B, pinEnquiry(), T + 5000);
		REQUIRE(orders(f.mmi) == "input c1:9999");
		REQUIRE(f.settings.pins[1] == "9999");
	}
}

TEST_CASE("Q4: what the user types answers the enquiry of the module, and that is all", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onEnquiry(A, pinEnquiry(), T);
	const unsigned id = f.mmi.view().enquiry_id;
	REQUIRE(f.mmi.enquiryValid(id));

	SECTION("the right length")
	{
		f.mmi.answer(id, "4711", true, T + 5000);
		REQUIRE(orders(f.mmi) == "input c0:4711");
	}
	SECTION("the wrong length")
	{
		f.mmi.answer(id, "47", true, T + 5000);
		REQUIRE(orders(f.mmi) == "cancel c0");
	}
	SECTION("given up or run out")
	{
		f.mmi.answer(id, "4711", false, T + 5000);
		REQUIRE(orders(f.mmi) == "cancel c0");
	}
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.deadline() == 0);
	REQUIRE(f.mmi.takeEnd() == Ended);
	REQUIRE_FALSE(f.mmi.enquiryValid(id));
	// the option is off: nothing was kept
	REQUIRE(f.settings.pins[0] == "");
}

TEST_CASE("Q5: the PIN is kept only with the option on, hidden input and an answer sent", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	Enquiry e = pinEnquiry();

	SECTION("all three")
	{
		f.mmi.onEnquiry(A, e, T);
		f.mmi.answer(f.mmi.view().enquiry_id, "4711", true, T + 5000);
		REQUIRE(f.settings.pins[0] == "4711");
	}
	SECTION("the input was shown")
	{
		e.blind = false;
		f.mmi.onEnquiry(A, e, T);
		f.mmi.answer(f.mmi.view().enquiry_id, "4711", true, T + 5000);
		REQUIRE(f.settings.pins[0] == "");
	}
	SECTION("nothing was sent")
	{
		f.mmi.onEnquiry(A, e, T);
		f.mmi.answer(f.mmi.view().enquiry_id, "47", true, T + 5000);
		REQUIRE(f.settings.pins[0] == "");
	}
}

TEST_CASE("Q6: an enquiry of unknown length takes any input but none", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onEnquiry(A, pinEnquiry(kLengthUnknown), T);
	const unsigned id = f.mmi.view().enquiry_id;

	SECTION("some input")
	{
		f.mmi.answer(id, "123456", true, T + 5000);
		REQUIRE(orders(f.mmi) == "input c0:123456");
	}
	SECTION("none")
	{
		f.mmi.answer(id, "", true, T + 5000);
		REQUIRE(orders(f.mmi) == "cancel c0");
	}
}

TEST_CASE("Q7: in the dialog of the user the module is to show what comes after the answer", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.choose(1, T + 1000);
	orders(f.mmi);

	// the enquiry ends the wait for an answer
	f.mmi.onEnquiry(A, pinEnquiry(), T + 1200);
	REQUIRE(f.kind() == View::Ask);
	REQUIRE(f.mmi.view().by_user);
	REQUIRE(f.mmi.deadline() == 0);
	const unsigned id = f.mmi.view().enquiry_id;

	SECTION("an answer: it has to come")
	{
		f.mmi.answer(id, "4711", true, T + 5000);
		REQUIRE(orders(f.mmi) == "input c0:4711");
		REQUIRE(f.kind() == View::Wait);
		REQUIRE(f.mmi.view().has_screen);
		REQUIRE(f.mmi.deadline() == T + 5000 + kAnswerTime);
	}
	SECTION("no answer: it may stay silent")
	{
		f.mmi.answer(id, "", false, T + 5000);
		REQUIRE(orders(f.mmi) == "cancel c0");
		REQUIRE(f.kind() == View::Wait);
		REQUIRE(f.mmi.deadline() == T + 5000 + kQuietTime);
	}
}

TEST_CASE("Q8: an enquiry as the first thing after the entry", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";
	f.mmi.open(A, T);

	f.mmi.onEnquiry(A, pinEnquiry(), T + 300);
	REQUIRE(orders(f.mmi) == "enter c0");
	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Ask);
	REQUIRE(v.by_user);
	REQUIRE_FALSE(v.has_screen);
	REQUIRE(f.mmi.deadline() == 0);

	f.mmi.answer(v.enquiry_id, "4711", true, T + 5000);
	REQUIRE(orders(f.mmi) == "input c0:4711");
	REQUIRE(f.kind() == View::Wait);
	REQUIRE(f.mmi.deadline() == T + 5000 + kAnswerTime);
}

TEST_CASE("Q9: what the module sends next takes the enquiry back", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.mmi.onEnquiry(A, pinEnquiry(), T);
	const unsigned id = f.mmi.view().enquiry_id;

	SECTION("a screen")
	{
		f.mmi.onScreen(A, list("blocked"), T + 1000);
		REQUIRE(f.kind() == View::Show);
	}
	SECTION("another enquiry")
	{
		f.mmi.onEnquiry(A, pinEnquiry(6), T + 1000);
		REQUIRE(f.kind() == View::Ask);
		REQUIRE(f.mmi.view().enquiry_id != id);
		REQUIRE(f.mmi.view().enquiry.length == 6);
	}
	SECTION("a close: no screen is there to stay")
	{
		f.mmi.onClose(A, T + 1000);
		REQUIRE(f.kind() == View::Nothing);
		REQUIRE(f.mmi.deadline() == 0);
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
	SECTION("the module is pulled")
	{
		f.mmi.onNotice(A, Removed, "", T + 1000);
		REQUIRE(f.kind() == View::Note);
	}
	SECTION("the module is reset")
	{
		f.mmi.onReset(A, T + 1000);
		REQUIRE(f.kind() == View::Nothing);
	}
	REQUIRE_FALSE(f.mmi.enquiryValid(id));

	// what was typed for it is neither sent nor kept
	f.mmi.answer(id, "4711", true, T + 2000);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.settings.pins[0] == "");
}

TEST_CASE("Q10: something else taking the screen cancels the enquiry", "[gui][cammmi]")
{
	Fixture f;

	SECTION("in the dialog of the module: no answer, nothing else")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T);
		f.mmi.abort(T + 1000);
		REQUIRE(orders(f.mmi) == "cancel c0");
		REQUIRE(f.mmi.takeEnd() == Ended);
	}
	SECTION("in the dialog of the user: the dialog ends as well")
	{
		f.openWithMenu();
		f.mmi.onEnquiry(A, pinEnquiry(), T + 500);
		f.mmi.abort(T + 1000);
		REQUIRE(orders(f.mmi) == "cancel c0, close c0");
		REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
		// what the module sends to the cancelled enquiry is not shown
		f.mmi.onScreen(A, menu("main"), T + 1200);
		REQUIRE(f.kind() == View::Nothing);
	}
	REQUIRE(f.kind() == View::Nothing);
}

TEST_CASE("Q11: in standby nobody types", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.setStandby(true, T);

	SECTION("an enquiry gets no answer at once")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1000);
		REQUIRE(orders(f.mmi) == "cancel c0");
	}
	SECTION("the saved PIN still answers")
	{
		f.settings.save[0] = true;
		f.settings.pins[0] = "1234";
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1000);
		REQUIRE(orders(f.mmi) == "input c0:1234");
	}
	SECTION("a screen is kept from the screen and not answered")
	{
		f.mmi.onScreen(A, menu("offer"), T + 1000);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Nothing);
		// after standby the module's next screen shows
		f.mmi.setStandby(false, T + 5000);
		f.mmi.onScreen(A, menu("offer"), T + 6000);
		REQUIRE(f.kind() == View::Show);
		return;
	}
	SECTION("a notice is dropped")
	{
		const unsigned before = f.mmi.generation();
		f.mmi.onNotice(A, Inserted, "", T + 1000);
		REQUIRE(f.mmi.generation() == before);
	}
	SECTION("the menu cannot be opened")
	{
		REQUIRE_FALSE(f.mmi.open(A, T + 1000));
		REQUIRE(orders(f.mmi) == "");
	}
	REQUIRE(f.kind() == View::Nothing);
}

TEST_CASE("Q12: going into standby takes the window away in every state", "[gui][cammmi]")
{
	Fixture f;

	SECTION("a screen of the user's dialog")
	{
		f.openWithMenu();
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "close c0");
	}
	SECTION("the user's dialog while the module is to answer")
	{
		f.openWithMenu();
		f.mmi.choose(1, T + 500);
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "answer c0:1, close c0");
	}
	SECTION("an enquiry in the user's dialog")
	{
		f.openWithMenu();
		f.mmi.onEnquiry(A, pinEnquiry(), T + 500);
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "cancel c0, close c0");
	}
	SECTION("a screen the module closed")
	{
		f.openWithMenu();
		f.mmi.onClose(A, T + 900);
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("a screen of the module")
	{
		f.mmi.onScreen(A, menu("offer"), T);
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("an enquiry of the module")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T);
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "cancel c0");
	}
	SECTION("a notice")
	{
		f.mmi.onNotice(A, Inserted, "", T);
		f.mmi.setStandby(true, T + 1000);
		REQUIRE(orders(f.mmi) == "");
	}
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.deadline() == 0);
}

TEST_CASE("Q13: an enquiry takes the place of a screen the module closed", "[gui][cammmi]")
{
	Fixture f;

	SECTION("in the dialog of the user")
	{
		f.openWithMenu();
		f.mmi.onClose(A, T + 1000);
		REQUIRE(f.mmi.view().closing);
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1100);
		REQUIRE(f.mmi.view().by_user);
	}
	SECTION("in the dialog of the module")
	{
		f.mmi.onScreen(A, list("news"), T);
		f.mmi.onClose(A, T + 1000);
		REQUIRE(f.mmi.view().closing);
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1100);
		REQUIRE_FALSE(f.mmi.view().by_user);
	}
	REQUIRE(f.kind() == View::Ask);
	REQUIRE_FALSE(f.mmi.view().closing);
	REQUIRE(orders(f.mmi) == "");

	// the time the closed screen had left does not end the enquiry
	REQUIRE(f.mmi.deadline() == 0);
	f.mmi.onTime(T + 1000 + kLingerTime);
	REQUIRE(f.kind() == View::Ask);
	REQUIRE(f.mmi.takeEnd() == NotEnded);
}

TEST_CASE("Q14: the saved PIN answers an enquiry behind a closed screen of the module", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";
	f.mmi.onScreen(A, list("news"), T);
	f.mmi.onClose(A, T + 1000);
	f.mmi.onEnquiry(A, pinEnquiry(), T + 1100);

	REQUIRE(orders(f.mmi) == "input c0:1234");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == Ended);
}

TEST_CASE("Q15: a smartcard never takes the saved PIN, and what is typed for it is not kept", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";

	f.mmi.onEnquiry(S, pinEnquiry(), T);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Ask);
	REQUIRE(f.mmi.view().slot == S);

	f.mmi.answer(f.mmi.view().enquiry_id, "4711", true, T + 5000);
	REQUIRE(orders(f.mmi) == "input s0:4711");
	REQUIRE(f.settings.pins[0] == "1234");
}

TEST_CASE("Q16: each slot answers and keeps the PIN by its own switch", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";

	SECTION("the slot with its switch off asks, and what is typed is not kept")
	{
		f.mmi.onEnquiry(B, pinEnquiry(), T);
		REQUIRE(orders(f.mmi) == "");
		REQUIRE(f.kind() == View::Ask);
		REQUIRE(f.mmi.view().slot == B);
		f.mmi.answer(f.mmi.view().enquiry_id, "4711", true, T + 5000);
		REQUIRE(orders(f.mmi) == "input c1:4711");
		REQUIRE(f.settings.pins[1] == "");
	}
	SECTION("the slot with its switch on answers while the other one asks")
	{
		f.mmi.onEnquiry(B, pinEnquiry(), T);
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1000);
		REQUIRE(orders(f.mmi) == "input c0:1234");
		REQUIRE(f.kind() == View::Ask);
		REQUIRE(f.mmi.view().slot == B);
	}
	SECTION("with both switches on, each slot keeps what is typed for it")
	{
		f.settings.save[1] = true;
		f.mmi.onEnquiry(B, pinEnquiry(), T);
		f.mmi.answer(f.mmi.view().enquiry_id, "4711", true, T + 5000);
		REQUIRE(orders(f.mmi) == "input c1:4711");
		REQUIRE(f.settings.pins[1] == "4711");
		REQUIRE(f.settings.pins[0] == "1234");
	}
}

TEST_CASE("Q17: in a dialog of the user the saved PIN does not answer, what is typed is kept", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[0] = true;
	f.settings.pins[0] = "1234";
	f.openWithMenu();
	f.mmi.choose(1, T + 1000);
	orders(f.mmi);

	f.mmi.onEnquiry(A, pinEnquiry(), T + 1200);
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Ask);
	REQUIRE(f.mmi.view().by_user);
	const unsigned id = f.mmi.view().enquiry_id;

	SECTION("another PIN is typed: it goes to the module and is kept")
	{
		f.mmi.answer(id, "4711", true, T + 5000);
		REQUIRE(orders(f.mmi) == "input c0:4711");
		REQUIRE(f.settings.pins[0] == "4711");
	}
	SECTION("nothing is typed: the saved PIN stays")
	{
		f.mmi.answer(id, "", false, T + 5000);
		REQUIRE(orders(f.mmi) == "cancel c0");
		REQUIRE(f.settings.pins[0] == "1234");
	}
	SECTION("once the dialog is over, the saved PIN answers the module again")
	{
		f.mmi.answer(id, "1234", true, T + 5000);
		f.mmi.quit(false, T + 6000);
		orders(f.mmi);
		REQUIRE(f.kind() == View::Nothing);

		f.mmi.onEnquiry(A, pinEnquiry(), T + 6000 + kLateTime);
		REQUIRE(orders(f.mmi) == "input c0:1234");
		REQUIRE(f.kind() == View::Nothing);
	}
}

/* one window, several slots */

TEST_CASE("W1: the window goes to the slot that asked first, the next one waits", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	const unsigned before = f.mmi.generation();

	f.mmi.onScreen(B, menu("offer b"), T + 1000);
	f.mmi.onScreen(S, list("card"), T + 1100);
	REQUIRE(f.mmi.view().slot == A);
	REQUIRE(f.title() == "main");
	// what waits does not disturb what is shown
	REQUIRE(f.mmi.generation() == before);

	f.mmi.quit(false, T + 2000);
	REQUIRE(f.mmi.view().slot == B);
	REQUIRE(f.title() == "offer b");
	REQUIRE_FALSE(f.mmi.view().by_user);

	f.mmi.displayTimeout(T + 9000);
	REQUIRE(f.mmi.view().slot == S);
	REQUIRE(f.title() == "card");

	f.mmi.displayTimeout(T + 15000);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(orders(f.mmi) == "close c0");
}

TEST_CASE("W2: what waits for the window is taken back before it was ever shown", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();

	SECTION("a screen, by a close")
	{
		f.mmi.onScreen(B, menu("offer b"), T + 1000);
		f.mmi.onClose(B, T + 1500);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("a screen, by pulling the module")
	{
		f.mmi.onScreen(B, menu("offer b"), T + 1000);
		f.mmi.onNotice(B, Removed, "", T + 1500);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("an enquiry, by a close")
	{
		f.mmi.onEnquiry(B, pinEnquiry(), T + 1000);
		f.mmi.onClose(B, T + 1500);
		REQUIRE(orders(f.mmi) == "");
	}
	SECTION("an enquiry, by a screen that is closed in turn")
	{
		f.mmi.onEnquiry(B, pinEnquiry(), T + 1000);
		f.mmi.onScreen(B, list("blocked"), T + 1200);
		f.mmi.onClose(B, T + 1500);
		REQUIRE(orders(f.mmi) == "");
	}
	// the dialog of slot A is as it was
	REQUIRE(f.mmi.view().slot == A);
	REQUIRE(f.kind() == View::Show);

	f.mmi.quit(false, T + 2000);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(orders(f.mmi) == "close c0");
}

TEST_CASE("W3: the saved PIN of a second slot answers while the first has the window", "[gui][cammmi]")
{
	Fixture f;
	f.settings.save[1] = true;
	f.settings.pins[1] = "9999";
	f.openWithMenu();
	const unsigned before = f.mmi.generation();

	f.mmi.onEnquiry(B, pinEnquiry(), T + 1000);
	REQUIRE(orders(f.mmi) == "input c1:9999");
	REQUIRE(f.mmi.view().slot == A);
	REQUIRE(f.mmi.generation() == before);
}

TEST_CASE("W4: an enquiry of a second slot gets the window after the first", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onEnquiry(B, pinEnquiry(), T + 1000);
	REQUIRE(f.kind() == View::Show);

	f.mmi.quit(false, T + 2000);
	const View v = f.mmi.view();
	REQUIRE(v.kind == View::Ask);
	REQUIRE(v.slot == B);

	f.mmi.answer(v.enquiry_id, "4711", true, T + 5000);
	REQUIRE(orders(f.mmi) == "close c0, input c1:4711");
	REQUIRE(f.kind() == View::Nothing);
}

TEST_CASE("W5: a close closes the dialog of its own slot only", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onClose(B, T + 1000);
	f.mmi.onReset(B, T + 1000);
	REQUIRE(f.kind() == View::Show);
	REQUIRE_FALSE(f.mmi.view().closing);
	REQUIRE(f.mmi.deadline() == 0);
}

TEST_CASE("W6: going into standby clears what waits before it can take the window", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onEnquiry(B, pinEnquiry(), T + 1000);
	f.mmi.onScreen(S, list("card"), T + 1100);

	f.mmi.setStandby(true, T + 2000);
	REQUIRE(orders(f.mmi) == "cancel c1, close c0");
	REQUIRE(f.kind() == View::Nothing);

	// the screen of the card slot is hidden, not lost to the module
	f.mmi.setStandby(false, T + 9000);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.open(S, T + 9500));
	REQUIRE(orders(f.mmi) == "close s0, enter s0");
}

TEST_CASE("W7: the dialog that took the window over is ended by its own events", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onScreen(B, menu("offer b"), T + 1000);
	f.mmi.quit(true, T + 2000);
	REQUIRE(f.mmi.view().slot == B);
	// how the first ended can be seen without being taken
	REQUIRE(f.mmi.ended() == EndedAllMenus);

	// the end of the first is not forgotten while the second is shown
	f.mmi.onClose(B, T + 3000);
	f.mmi.onTime(T + 3000 + kLingerTime);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == EndedAllMenus);
}

/* notices */

TEST_CASE("N1: a notice shows while no dialog has the window, the next replaces it", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onNotice(A, Inserted, "", T);
	View v = f.mmi.view();
	REQUIRE(v.kind == View::Note);
	REQUIRE(v.notice == Inserted);
	REQUIRE(v.slot == A);
	const unsigned first = f.mmi.generation();

	f.mmi.onNotice(A, Ready, "module", T + 2000);
	v = f.mmi.view();
	REQUIRE(v.notice == Ready);
	REQUIRE(v.name == "module");
	REQUIRE(f.mmi.generation() != first);

	f.mmi.displayTimeout(T + 5000);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("N2: a notice about the slot whose dialog stands ends that dialog first", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();

	SECTION("pulled")
	{
		f.mmi.onNotice(A, Removed, "", T + 1000);
		REQUIRE(f.mmi.view().notice == Removed);
	}
	SECTION("put in again")
	{
		f.mmi.onNotice(A, Inserted, "", T + 1000);
		REQUIRE(f.mmi.view().notice == Inserted);
	}
	SECTION("setup failed")
	{
		f.mmi.onNotice(A, Failed, "", T + 1000);
		REQUIRE(f.mmi.view().notice == Failed);
	}
	REQUIRE(f.kind() == View::Note);
	REQUIRE(f.mmi.takeEnd() == Ended);
	// nothing goes to a module that is gone or starts over
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("N3: a notice about another slot is dropped while a dialog stands", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onNotice(B, Inserted, "", T + 1000);
	f.mmi.onNotice(B, Ready, "other", T + 2000);
	REQUIRE(f.kind() == View::Show);

	f.mmi.quit(false, T + 3000);
	REQUIRE(f.kind() == View::Nothing);
}

TEST_CASE("N4: ready does not end the dialog of its slot", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onScreen(A, list("starting"), T);
	f.mmi.onNotice(A, Ready, "module", T + 1000);
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.title() == "starting");
}

TEST_CASE("N5: with messages ignored a failed setup is not named, the rest is", "[gui][cammmi]")
{
	Fixture f;
	f.settings.ignore[0] = true;

	f.mmi.onNotice(A, Failed, "", T);
	REQUIRE(f.kind() == View::Nothing);
	f.mmi.onNotice(A, Inserted, "", T + 1000);
	REQUIRE(f.mmi.view().notice == Inserted);
	f.mmi.onNotice(A, Ready, "module", T + 2000);
	REQUIRE(f.mmi.view().notice == Ready);
	f.mmi.onNotice(A, Removed, "", T + 3000);
	REQUIRE(f.mmi.view().notice == Removed);
}

TEST_CASE("N6: a dialog takes the place of a notice", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onNotice(A, Ready, "module", T);

	SECTION("a screen of a module")
	{
		f.mmi.onScreen(B, menu("offer b"), T + 1000);
		REQUIRE(f.kind() == View::Show);
		f.mmi.displayTimeout(T + 9000);
	}
	SECTION("an enquiry")
	{
		f.mmi.onEnquiry(A, pinEnquiry(), T + 1000);
		REQUIRE(f.kind() == View::Ask);
		f.mmi.answer(f.mmi.view().enquiry_id, "", false, T + 9000);
	}
	// the notice does not come back
	REQUIRE(f.kind() == View::Nothing);
}

TEST_CASE("N7: something else taking the screen takes a notice away", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.onNotice(A, Ready, "module", T);
	f.mmi.abort(T + 1000);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(orders(f.mmi) == "");
}

TEST_CASE("N8: no answer is named only when nothing else waits for the window", "[gui][cammmi]")
{
	Fixture f;
	f.mmi.open(A, T);
	f.mmi.onScreen(B, menu("offer b"), T + 1000);
	f.mmi.onTime(T + kAnswerTime);
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.mmi.view().slot == B);
}

TEST_CASE("N9: a notice about the slot whose dialog ends gives way to a slot that waits", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	f.mmi.onScreen(B, menu("offer b"), T + 500);
	REQUIRE(f.mmi.view().slot == A);

	f.mmi.onNotice(A, Removed, "", T + 1000);
	REQUIRE(f.kind() == View::Show);
	REQUIRE(f.mmi.view().slot == B);
	REQUIRE(f.mmi.takeEnd() == Ended);
	REQUIRE(orders(f.mmi) == "");

	// the notice does not come back when that dialog ends
	f.mmi.displayTimeout(T + 9000);
	REQUIRE(f.kind() == View::Nothing);
}

/* the slot */

TEST_CASE("P1: whether a module sits in the slot follows the plug events", "[gui][cammmi]")
{
	Fixture f;
	// none seen yet: what the slot says holds
	REQUIRE(f.mmi.present(A, true));
	REQUIRE_FALSE(f.mmi.present(A, false));

	// the slot may still say the old state at the moment of the event
	f.mmi.onNotice(A, Removed, "", T);
	REQUIRE_FALSE(f.mmi.present(A, true));
	f.mmi.onNotice(A, Inserted, "", T + 1000);
	REQUIRE(f.mmi.present(A, false));

	// ready and failed say nothing about it
	f.mmi.onNotice(B, Ready, "module", T);
	REQUIRE_FALSE(f.mmi.present(B, false));
	f.mmi.onNotice(B, Failed, "", T);
	REQUIRE(f.mmi.present(B, true));

	REQUIRE_FALSE(f.mmi.present(SlotId(CI, kSlots), true));
}

TEST_CASE("P2: a reset from this side ends the dialog without a word to the module", "[gui][cammmi]")
{
	Fixture f;

	SECTION("a screen")
	{
		f.openWithMenu();
		f.mmi.onReset(A, T + 1000);
	}
	SECTION("a wait: the module answers nothing any more, so nothing comes late")
	{
		f.openWithMenu();
		f.mmi.choose(1, T + 500);
		orders(f.mmi);
		f.mmi.onReset(A, T + 1000);
	}
	SECTION("a late mark is cleared by it")
	{
		f.openWithMenu();
		f.mmi.choose(1, T + 500);
		f.mmi.quit(false, T + 800);
		orders(f.mmi);
		f.mmi.takeEnd();
		f.mmi.onReset(A, T + 1000);
		f.mmi.onScreen(A, list("fresh"), T + 2000);
		REQUIRE(f.kind() == View::Show);
		return;
	}
	REQUIRE(orders(f.mmi) == "");
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(f.mmi.takeEnd() == Ended);

	f.mmi.onScreen(A, list("fresh"), T + 2000);
	REQUIRE(f.kind() == View::Show);
}

TEST_CASE("P3: events of a slot that is none are dropped", "[gui][cammmi]")
{
	Fixture f;
	const SlotId none(CI, kSlots);
	f.mmi.onScreen(none, menu("x"), T);
	f.mmi.onEnquiry(none, pinEnquiry(), T);
	f.mmi.onClose(none, T);
	f.mmi.onReset(none, T);
	f.mmi.onNotice(none, Inserted, "", T);
	REQUIRE(f.kind() == View::Nothing);
	REQUIRE(orders(f.mmi) == "");
}

/* the change counter */

TEST_CASE("G1: the counter moves with the view and with nothing else", "[gui][cammmi]")
{
	Fixture f;
	f.openWithMenu();
	unsigned g = f.mmi.generation();

	// time passing without anything due
	f.mmi.onTime(T + 5000);
	REQUIRE(f.mmi.generation() == g);

	// a new screen
	f.mmi.onScreen(A, menu("main"), T + 6000);
	REQUIRE(f.mmi.generation() != g);
	g = f.mmi.generation();

	// keys that do nothing
	f.mmi.choose(9, T + 7000);
	REQUIRE_FALSE(f.mmi.otherKey(T + 7000));
	REQUIRE(f.mmi.generation() == g);

	// a wait
	f.mmi.choose(1, T + 8000);
	REQUIRE(f.mmi.generation() != g);
}
