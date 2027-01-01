/*
 * satip_devices.cpp - the devices the SAT>IP server may lend to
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>
#include <neutrino.h>
#include <neutrino_menue.h>
#include <neutrinoMessages.h>

#include <gui/satip/satip_devices.h>
#include <gui/screensaver.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/icons.h>
#include <gui/widget/keyboard_input.h>
#include <gui/widget/msgbox.h>

#include <driver/rcinput.h>
#include <driver/satip/satipsource.h>
#include <system/helpers.h>
#include <zapit/femanager.h>

#include <stdio.h>
#include <time.h>

#include <vector>

namespace
{

/* The seconds the time of a question starts with. The message box starts
   it anew with each step between its buttons, and adds the time a message
   takes that it hands to the application and draws itself anew after. A
   timer tick and a note of the SAT>IP server are handed on without that. */
const int kAskTimeoutS = 30;

// A standby began since the question at hand went on the screen.
bool standby_began = false;

const CMenuOptionChooser::keyval kLendOptions[] =
{
	{ satip::Allowed,   LOCALE_SATIP_DEVICE_ALLOWED },
	{ satip::Blocked,   LOCALE_SATIP_DEVICE_BLOCKED },
	{ satip::Undecided, LOCALE_SATIP_DEVICE_WAITS   }
};
const size_t kLendOptionCount = sizeof(kLendOptions) / sizeof(kLendOptions[0]);

neutrino_locale_t decisionText(satip::Decision d)
{
	return d == satip::Allowed ? LOCALE_SATIP_DEVICE_ALLOWED :
	       d == satip::Blocked ? LOCALE_SATIP_DEVICE_BLOCKED : LOCALE_SATIP_DEVICE_WAITS;
}

// A device that calls itself nothing has the name of its kind.
std::string nameOf(const satip::AccessEntry &e)
{
	return e.name.empty() ? std::string(g_Locale->getText(LOCALE_SATIP_DEVICE)) : e.name;
}

// The name with the address the device came from last.
std::string shown(const satip::AccessEntry &e)
{
	return e.addr.empty() ? nameOf(e) : nameOf(e) + " (" + e.addr + ")";
}

bool entryOf(const std::string &key, satip::AccessEntry &out)
{
	std::vector<satip::AccessEntry> all;
	satip::accessEntries(all);
	for (size_t i = 0; i < all.size(); ++i)
	{
		if (all[i].key == key)
		{
			out = all[i];
			return true;
		}
	}
	return false;
}

/* What the box knows a device by, from its key: "hw:" and the twelve
   digits of a hardware address, or "ip:" and an address. */
std::string knownBy(const std::string &key)
{
	const std::string value = key.size() > 3 ? key.substr(3) : std::string();
	if (key.compare(0, 3, "hw:") != 0)
		return std::string(g_Locale->getText(LOCALE_SATIP_DEVICE_IP)) + " " + value;
	std::string hw;
	for (size_t i = 0; i < value.size(); ++i)
	{
		if (i && i % 2 == 0)
			hw += ':';
		hw += value[i];
	}
	return std::string(g_Locale->getText(LOCALE_SATIP_DEVICE_HW)) + " " + hw;
}

std::string lastSeen(int64_t seen_s)
{
	struct tm when;
	if (!satip::seenTime(seen_s, when))
		return g_Locale->getText(LOCALE_SATIP_DEVICE_SEEN_UNKNOWN);
	return strftime(g_Locale->getText(LOCALE_EXTRA_DBOXINFO_TIMEFORMAT), &when);
}

/* The modes a question may come up in: a programme runs, the box is not in
   standby and plays nothing back. */
bool liveMode(int mode)
{
	return mode == NeutrinoModes::mode_tv || mode == NeutrinoModes::mode_radio ||
	       mode == NeutrinoModes::mode_webtv || mode == NeutrinoModes::mode_webradio;
}

/* A question may come up: a live programme runs, no screen saver, and
   nothing waits to be read that the main loop is to have first. */
bool screenFree(CNeutrinoApp *app)
{
	return liveMode(app->getMode()) && !CScreenSaver::getInstance()->isActive() && !g_RCInput->inputPending();
}

}

CSatipDevices::CSatipDevices() : changed(false), lend(satip::Undecided), name_row(NULL)
{
}

int CSatipDevices::exec(CMenuTarget *parent, const std::string &actionKey)
{
	if (actionKey == "remove")
	{
		CMsgBox box(g_Locale->getText(LOCALE_SATIP_DEVICE_REMOVE_ASK), g_Locale->getText(LOCALE_SATIP_DEVICE_REMOVE), NULL, NULL,
			    MSGBOX_MIN_WIDTH, MSGBOX_MIN_HEIGHT, CMsgBox::mbYes | CMsgBox::mbNo, CMsgBox::mbrNo);
		box.closeOnStandby();
		box.paint();
		const int res = box.exec();
		const int answer = box.getResult();
		box.hide();
		// The menus close for a standby that began under the question.
		if (res == menu_return::RETURN_EXIT_ALL || CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
			return menu_return::RETURN_EXIT_ALL;
		if (answer != CMsgBox::mbrYes)
			return menu_return::RETURN_REPAINT;
		satip::accessRemove(key);
		key.clear();
		changed = true;
		// The page of an entry that is gone closes.
		return menu_return::RETURN_EXIT;
	}
	if (parent)
		parent->hide();
	return actionKey.empty() ? showList() : showDevice(actionKey);
}

/* The list is built anew after a page that changed an entry: the page
   closes the list for that, and the list comes back with the entries as
   they are. */
int CSatipDevices::showList()
{
	int res = menu_return::RETURN_REPAINT;
	do
	{
		changed = false;
		// Who asked since the notes were taken last is in the list as well.
		satip::accessTake();
		std::vector<satip::AccessEntry> entries;
		satip::accessEntries(entries);

		CMenuWidget menu(LOCALE_SATIP_DEVICES, NEUTRINO_ICON_SETTINGS, 50, MN_WIDGET_ID_SATIP_DEVICES);
		menu.addIntroItems();
		if (satip::accessFull())
			menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICES_FULL, false));
		if (entries.empty())
			menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICES_NONE, false));
		/* The list is sorted by who was heard of last, so a row moves
		   while its page is open: the selection goes with the entry
		   that page was about, not with its place. */
		for (size_t i = 0; i < entries.size(); ++i)
			menu.addItem(new CMenuForwarder(shown(entries[i]), true, g_Locale->getText(decisionText(entries[i].decision)), this, entries[i].key.c_str()),
				     entries[i].key == key);
		res = menu.exec(NULL, "");
	}
	while (changed && res != menu_return::RETURN_EXIT_ALL);
	return res;
}

int CSatipDevices::showDevice(const std::string &which)
{
	satip::AccessEntry e;
	if (!entryOf(which, e))
	{
		// A newer device took the place of this one while the list was open.
		changed = true;
		return menu_return::RETURN_EXIT;
	}
	key = which;
	name = e.name;
	lend = e.decision;
	const std::string known = knownBy(e.key);
	const std::string seen = lastSeen(e.seen_s);

	CMenuWidget menu(shown(e), NEUTRINO_ICON_SETTINGS, 50);
	menu.addIntroItems();

	CKeyboardInput name_input(LOCALE_SATIP_DEVICE_NAME, &name, satip::kMaxName, this);
	name_row = new CMenuForwarder(LOCALE_SATIP_DEVICE_NAME, true, NULL, &name_input);
	name_row->setOption(name);
	menu.addItem(name_row);

	menu.addItem(new CMenuOptionChooser(LOCALE_SATIP_DEVICE_LEND, &lend, kLendOptions, kLendOptionCount, true, this));

	menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICE_ADDRESS, false, e.addr));
	menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICE_KNOWN_BY, false, known));
	menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICE_SEEN, false, seen));

	menu.addItem(GenericMenuSeparatorLine);
	menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICE_REMOVE, true, NULL, this, "remove"));

	const int res = menu.exec(NULL, "");
	// the menu has deleted it
	name_row = NULL;
	if (res == menu_return::RETURN_EXIT_ALL)
		return res;
	return changed ? menu_return::RETURN_EXIT : menu_return::RETURN_REPAINT;
}

/* A change takes effect at once: the list is written, and the server goes
   by the new decision in its next pass. */
bool CSatipDevices::changeNotify(const neutrino_locale_t OptionName, void * /*data*/)
{
	satip::AccessEntry e;
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_DEVICE_NAME))
	{
		if (satip::accessRename(key, name))
			changed = true;
		// The list keeps the name without what it does not take of it.
		if (entryOf(key, e))
			name = e.name;
		if (name_row)
			name_row->setOption(name);
		return true;
	}
	if (!ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_DEVICE_LEND))
		return false;

	if (satip::accessDecide(key, (satip::Decision) lend))
	{
		changed = true;
		return false;
	}
	if (!entryOf(key, e))
	{
		// The entry is gone; the list shows that once the page closes.
		changed = true;
		return false;
	}
	if (e.decision == lend)
		return false;
	// The list did not take the choice, so the row goes back to what holds.
	const bool no_room = lend == satip::Undecided && !satip::accessRoomToWait();
	lend = e.decision;
	if (no_room)
		ShowMsg(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_DEVICE_WAIT_REFUSED, CMsgBox::mbrBack, CMsgBox::mbBack);
	return true;
}

/* Nobody sees the start of the server fail: the page of the server tells of
   it, but only once it is opened. A build with dynamic demux and a box with
   no satellite tuner of its own have nothing to lend and no such page, so the
   switch says nothing there. */
void CSatipDevices::tellIfDown()
{
#ifndef DYNAMIC_DEMUX
	static bool looked = false;
	if (looked)
		return;
	const bool down = g_settings.satip_server && !satip::serverRunning() &&
			  CFEManager::getInstance()->haveOwnSat();
	if (down && !screenFree(CNeutrinoApp::getInstance()))
		return;
	looked = true;
	if (down)
		ShowHint(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_SERVER_DOWN, 0, DEFAULT_TIMEOUT);
#endif
}

/* The answer counts as the user's only where the box stayed with the
   programme the question came up over. A standby that begins while the
   question is open ends it without an answer, see
   CMsgBox::closeOnStandby(); one that began and was left again within a
   single message leaves the box open, and standbyBegan() tells of it. A
   key pressed before the question was on the screen is no answer to it
   either. While input waits to be read, the question is left for a
   later turn of the main loop, which that input brings; a key that
   comes in while the question is written down and drawn takes it off
   the screen again, and the main loop gets that key. Which keys that
   look sees is told at CRCInput::keysSince(). */
void CSatipDevices::askIfDue()
{
	satip::AccessEntry e;
	// Takes the notes of the server in any case.
	if (!satip::accessQuestion(e))
		return;
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	// Read ahead of the look at the input: no key slips in between the two.
	const unsigned int keys = g_RCInput->keyMark();
	if (!screenFree(app))
		return;

	// Written down as being prepared before anything of the question shows.
	if (!satip::accessAsking(e.key))
		return;
	standby_began = false;
	char text[512];
	snprintf(text, sizeof(text), g_Locale->getText(LOCALE_SATIP_ASK_TEXT), nameOf(e).c_str(), e.addr.c_str());
	CMsgBox box(text, g_Locale->getText(LOCALE_SATIP_ASK_HEAD), NULL, NULL, MSGBOX_MIN_WIDTH, MSGBOX_MIN_HEIGHT,
		    CMsgBox::mbYes | CMsgBox::mbNo | CMsgBox::mbCancel, CMsgBox::mbrCancel);
	box.setTimeOut(kAskTimeoutS);
	// Nobody sees the question on the cleared screen of a standby.
	box.closeOnStandby();
	box.paint();
	/* Drawn. A key that came in up to this look was pressed before the
	   question was in view for certain and takes it off again; a later one
	   is an answer. */
	if (!satip::accessShowing(e.key, g_RCInput->keysSince(keys)))
	{
		box.hide();
		return;
	}
	box.exec();
	const int answer = box.getResult();
	box.hide();
	// Anything but a chosen yes or no leaves the device without a decision.
	if (answer != CMsgBox::mbrYes && answer != CMsgBox::mbrNo)
		return;
	if (standby_began || !liveMode(app->getMode()))
	{
		printf("[satip] the answer about %s does not count: a standby began or the mode changed meanwhile\n", e.addr.c_str());
		return;
	}
	satip::accessDecide(e.key, answer == CMsgBox::mbrYes ? satip::Allowed : satip::Blocked);
}

void CSatipDevices::standbyBegan()
{
	standby_began = true;
}
