/*
 * satip_use.cpp - the tuners of other boxes this box uses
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>
#include <neutrino.h>
#include <neutrino_menue.h>
#include <neutrinoMessages.h>

#include <gui/satip/satip_use.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/icons.h>
#include <gui/widget/keyboard_input.h>
#include <gui/widget/msgbox.h>
#include <gui/widget/stringinput_ext.h>

#include <driver/rcinput.h>
#include <driver/satip/satipfiles.h>
#include <system/helpers.h>

#include <stdio.h>
#include <stdlib.h>

namespace
{

// How often the search is asked whether it is over.
const int kLookMs = 100;

neutrino_locale_t standingText(satip::Standing s)
{
	switch (s)
	{
	case satip::StandsAfterRestart: return LOCALE_SATIP_USE_RESTART;
	case satip::StandsUnused:       return LOCALE_SATIP_USE_UNUSED;
	case satip::StandsUnassigned:   return LOCALE_SATIP_USE_UNASSIGNED;
	case satip::StandsReachable:    return LOCALE_SATIP_USE_REACHABLE;
	case satip::StandsUnreachable:  return LOCALE_SATIP_USE_UNREACHABLE;
	case satip::StandsNotAsked:     break;
	}
	return NONEXISTANT_LOCALE;
}

// A box with its address, which stands alone where the box has no name.
std::string shown(const std::string &name, const std::string &address)
{
	return name.empty() ? address : name + " (" + address + ")";
}

bool inStandby()
{
	return CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby;
}

/* Whether the menus below are to close with one that ended with res. So they
   are where a standby began over it and it ran out: another one would wait
   behind the dark screen and take the first key after the wake. */
bool leaves(int res)
{
	return res == menu_return::RETURN_EXIT_ALL || inStandby();
}

/* Shows a box and returns its answer. In standby none is shown, and one that
   stands is taken away: behind the dark screen it would take a key that is
   to wake the box for its answer. That answer is no yes. leave becomes true
   where the menus are to close as well, for a standby or for what ended the
   box. */
int ask(neutrino_locale_t title, neutrino_locale_t text, int buttons, CMsgBox::msg_result_t preselected, bool &leave)
{
	int answer = CMsgBox::mbrBack;
	if (!inStandby())
	{
		CMsgBox box(g_Locale->getText(text), g_Locale->getText(title), NULL, NULL, MSGBOX_MIN_WIDTH, MSGBOX_MIN_HEIGHT,
			    buttons, preselected);
		box.closeOnStandby();
		box.paint();
		leave = box.exec() == menu_return::RETURN_EXIT_ALL || leave;
		answer = box.getResult();
		box.hide();
	}
	leave = leave || inStandby();
	return answer;
}

// What a message does to the search it comes in.
enum Reaction { GoesOn, EndsSearch, LeavesMenus };

/* A key belongs to the hint, as it does to a message box: for some the
   application would open the channel list or a menu above it. Those that
   switch the box off do so when the menus are closed. */
Reaction onKey(neutrino_msg_t msg, neutrino_msg_data_t data)
{
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	if (app->backKey(msg))
		return EndsSearch;
	if (msg == CRCInput::RC_setup)
		return LeavesMenus;
	if (msg == CRCInput::RC_plus || msg == CRCInput::RC_minus || msg == CRCInput::RC_spkr)
		app->handleMsg(msg, data);
	// With data it is the release of the key.
	else if (data == 0 && (msg == CRCInput::RC_standby || msg == CRCInput::RC_power_off || msg == CRCInput::RC_standby_on ||
			       msg == CRCInput::RC_standby_off || msg == (neutrino_msg_t) g_settings.key_power_off))
	{
		g_RCInput->postMsg(msg, data);
		return LeavesMenus;
	}
	return GoesOn;
}

// An event belongs to the application, as it does in a menu.
Reaction onEvent(neutrino_msg_t msg, neutrino_msg_data_t data)
{
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	if ((msg == NeutrinoMessages::EVT_SERVICESCHANGED || msg == NeutrinoMessages::EVT_BOUQUETSCHANGED) && app->list_views_open > 0)
	{
		// a view of the lists is open below, which this would delete under it
		g_RCInput->postMsg(msg, data);
		return LeavesMenus;
	}
	return app->handleMsg(msg, data) & messages_return::cancel_all ? LeavesMenus : GoesOn;
}

}

CSatipUse::CSatipUse() : propose(false), removed(false), name_row(NULL)
{
}

int CSatipUse::exec(CMenuTarget *parent, const std::string &actionKey)
{
	if (actionKey == "remove")
	{
		bool leave = false;
		removed = ask(LOCALE_SATIP_DEVICE_REMOVE, LOCALE_SATIP_USE_REMOVE_ASK, CMsgBox::mbYes | CMsgBox::mbNo, CMsgBox::mbrNo, leave) == CMsgBox::mbrYes;
		if (leave)
			return menu_return::RETURN_EXIT_ALL;
		// The page of a tuner that is gone closes.
		return removed ? menu_return::RETURN_EXIT : menu_return::RETURN_REPAINT;
	}
	if (parent)
		parent->hide();
	if (actionKey.empty())
		return showList();
	if (actionKey == "search")
		return showFound();

	satip::NetTuner t;
	if (actionKey == "manual")
	{
		satip::proposeSats(t, conf.usable());
		return showTuner(t, true);
	}
	const size_t number = (size_t) atoi(actionKey.c_str() + 5);
	if (actionKey.compare(0, 5, "found") == 0)
	{
		if (number >= found.size())
			return menu_return::RETURN_REPAINT;
		t.address = found[number].address;
		t.port = found[number].port;
		t.name = satip::confName(found[number].name);
		satip::proposeSats(t, conf.usable());
		return showTuner(t, true);
	}
	const std::vector<satip::NetTuner> tuners = conf.usable();
	return number < tuners.size() ? showTuner(tuners[number], false) : (int) menu_return::RETURN_REPAINT;
}

/* The list is built anew after a page that changed it: the page closes it
   for that. */
int CSatipUse::showList()
{
	if (!satip::loadConf(satip::kConfFile, stored))
	{
		bool leave = false;
		ask(LOCALE_MESSAGEBOX_ERROR, LOCALE_SATIP_USE_NOT_READ, CMsgBox::mbBack, CMsgBox::mbrBack, leave);
		return leave ? menu_return::RETURN_EXIT_ALL : menu_return::RETURN_REPAINT;
	}
	conf.parse(stored);
	stored = conf.text();
	satip::satellites(satellites);

	for (;;)
	{
		const std::string before = conf.text();
		const std::vector<satip::NetTuner> tuners = conf.usable();
		const bool room = tuners.size() < satip::roomForTuners();

		CMenuWidget menu(LOCALE_SATIP_USE, NEUTRINO_ICON_SETTINGS, 50, MN_WIDGET_ID_SATIP_USE);
		menu.addIntroItems();
		if (tuners.empty())
			menu.addItem(new CMenuForwarder(LOCALE_SATIP_USE_NONE, false));
		for (size_t i = 0; i < tuners.size(); ++i)
		{
			const satip::NetTuner &t = tuners[i];
			const neutrino_locale_t standing = t.dvbs ? standingText(satip::standingOf(t)) : LOCALE_SATIP_USE_NOT_SAT;
			CMenuForwarder *mf = new CMenuForwarder(shown(t.name, t.address), true,
				standing == NONEXISTANT_LOCALE ? "" : g_Locale->getText(standing), this, ("entry" + to_string((int) i)).c_str());
			mf->setHint("", LOCALE_MENU_HINT_SATIP_USE_ENTRY);
			menu.addItem(mf);
		}
		menu.addItem(GenericMenuSeparatorLine);
		if (!room)
			menu.addItem(new CMenuForwarder(LOCALE_SATIP_USE_FULL, false));
		CMenuForwarder *mf = new CMenuForwarder(LOCALE_SATIP_USE_SEARCH, room, NULL, this, "search", CRCInput::RC_green);
		mf->setHint("", LOCALE_MENU_HINT_SATIP_USE_SEARCH);
		menu.addItem(mf);
		mf = new CMenuForwarder(LOCALE_SATIP_USE_MANUAL, room, NULL, this, "manual", CRCInput::RC_yellow);
		mf->setHint("", LOCALE_MENU_HINT_SATIP_USE_MANUAL);
		menu.addItem(mf);

		const int res = menu.exec(NULL, "");
		bool leave = leaves(res);
		// The list of a file that was not written comes back, to be seen as it is.
		if ((leave || conf.text() == before) && (store(leave) || leave))
			return leave ? (int) menu_return::RETURN_EXIT_ALL : res;
	}
}

bool CSatipUse::store(bool &leave)
{
	const std::string text = conf.text();
	if (text == stored)
		return true;
	if (satip::storeText(satip::kConfFile, text))
	{
		stored = text;
		if (ask(LOCALE_MESSAGEBOX_INFO, LOCALE_MESSAGEBOX_NEED_REBOOT, CMsgBox::mbYes | CMsgBox::mbNo, CMsgBox::mbrYes, leave) == CMsgBox::mbrYes)
			CNeutrinoApp::getInstance()->exec(NULL, "reboot");
		return true;
	}
	ask(LOCALE_MESSAGEBOX_ERROR, LOCALE_SATIP_USE_NOT_STORED, CMsgBox::mbBack, CMsgBox::mbrBack, leave);
	satip::loadConf(satip::kConfFile, stored);
	conf.parse(stored);
	stored = conf.text();
	return false;
}

// The loop of a hint that stays until the search is over.
bool CSatipUse::search(int &res)
{
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	CHintBox hint(LOCALE_SATIP_USE_SEARCH, LOCALE_SATIP_USE_SEARCHING);
	hint.paint();

	satip::Search s;
	const bool started = s.start();
	Reaction r = GoesOn;
	while (started && r == GoesOn && !s.done())
	{
		// a message held for the bouquet editors below closes the menus
		if (app->systemMsgWaiting())
		{
			r = LeavesMenus;
			break;
		}
		neutrino_msg_t msg;
		neutrino_msg_data_t data;
		g_RCInput->getMsg_ms(&msg, &data, kLookMs);
		if (msg == CRCInput::RC_timeout || msg == CRCInput::RC_nokey)
			continue;
		const bool awake = !inStandby();
		r = msg <= CRCInput::RC_MaxRC ? onKey(msg, data) : onEvent(msg, data);
		// A standby is handled like any message, and has cleared the screen.
		if (awake && inStandby())
			r = LeavesMenus;
	}
	hint.hide();
	// Where nothing could be searched, nothing was found.
	s.finish(found);
	res = r == LeavesMenus ? menu_return::RETURN_EXIT_ALL : menu_return::RETURN_REPAINT;
	return r == GoesOn;
}

int CSatipUse::showFound()
{
	int res;
	if (!search(res))
		return res;
	if (found.empty())
	{
		bool leave = false;
		ask(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_USE_NOT_FOUND, CMsgBox::mbBack, CMsgBox::mbrBack, leave);
		return leave ? menu_return::RETURN_EXIT_ALL : menu_return::RETURN_REPAINT;
	}
	const std::string before = conf.text();
	CMenuWidget menu(LOCALE_SATIP_USE_FOUND, NEUTRINO_ICON_SETTINGS, 50);
	menu.addIntroItems();
	for (size_t i = 0; i < found.size(); ++i)
	{
		char tuners[64];
		snprintf(tuners, sizeof(tuners), g_Locale->getText(LOCALE_SATIP_USE_TUNERS), found[i].tuners);
		menu.addItem(new CMenuForwarder(shown(found[i].name, found[i].address), true, tuners, this, ("found" + to_string((int) i)).c_str()), i == 0);
	}
	res = menu.exec(NULL, "");
	if (leaves(res))
		return menu_return::RETURN_EXIT_ALL;
	return conf.text() != before ? menu_return::RETURN_EXIT : menu_return::RETURN_REPAINT;
}

/* What the page holds counts however it is left, as in every menu. It comes
   back where that makes no tuner and is not to be thrown away. RETURN_EXIT
   closes the list for a change. */
int CSatipUse::showTuner(const satip::NetTuner &t, bool is_new)
{
	const std::string before = conf.text();
	tuner = t;
	inputs = satip::InputSats(t);
	propose = is_new;
	for (;;)
	{
		bool leave = leaves(editTuner(is_new));
		if (removed)
			conf.remove(tuner.index);
		else
		{
			for (int i = 0; i < satip::kInputs; ++i)
				tuner.sats[i] = (int16_t) inputs.sats[i];
			// A server that was found is taken over as it is proposed.
			const bool changed = (is_new && !tuner.address.empty()) || !satip::sameTuner(tuner, t);
			if (changed && !take(is_new) && !leave &&
			    ask(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_USE_INCOMPLETE, CMsgBox::mbYes | CMsgBox::mbNo, CMsgBox::mbrNo, leave) != CMsgBox::mbrYes &&
			    !leave)
				continue;
		}
		if (leave)
			return menu_return::RETURN_EXIT_ALL;
		return conf.text() != before ? menu_return::RETURN_EXIT : menu_return::RETURN_REPAINT;
	}
}

bool CSatipUse::take(bool is_new)
{
	return is_new ? conf.add(tuner, satip::roomForTuners()) : conf.change(tuner.index, tuner);
}

int CSatipUse::editTuner(bool is_new)
{
	removed = false;
	CMenuWidget menu(is_new ? std::string(g_Locale->getText(LOCALE_SATIP_USE_NEW)) : shown(tuner.name, tuner.address), NEUTRINO_ICON_SETTINGS, 50);
	menu.addIntroItems();

	CKeyboardInput name_input(LOCALE_SATIP_DEVICE_NAME, &tuner.name, satip::kMaxConfName, this);
	name_row = new CMenuForwarder(LOCALE_SATIP_DEVICE_NAME, tuner.dvbs, NULL, &name_input);
	name_row->setOption(tuner.name);
	name_row->setHint("", LOCALE_MENU_HINT_SATIP_USE_NAME);
	menu.addItem(name_row);

	CIPInput address_input(LOCALE_SATIP_DEVICE_ADDRESS, &tuner.address, NONEXISTANT_LOCALE, NONEXISTANT_LOCALE, this);
	CMenuForwarder *mf = new CMenuForwarder(LOCALE_SATIP_DEVICE_ADDRESS, tuner.dvbs, NULL, &address_input);
	mf->setHint("", LOCALE_MENU_HINT_SATIP_USE_ADDRESS);
	menu.addItem(mf, is_new && tuner.address.empty());

	CIntInput port_input(LOCALE_SATIP_SERVER_PORT, &tuner.port, 5, NONEXISTANT_LOCALE, NONEXISTANT_LOCALE, this);
	port_input.setRange(1, 65535);
	mf = new CMenuForwarder(LOCALE_SATIP_SERVER_PORT, tuner.dvbs, NULL, &port_input);
	mf->setHint("", LOCALE_MENU_HINT_SATIP_USE_PORT);
	menu.addItem(mf);

	/* The satellites to choose from, with those the tuner names already and
	   those of the other entries, which an address may propose: the box need
	   not know all of them. */
	std::vector<satip::Satellite> choice = satellites;
	std::vector<satip::NetTuner> named = conf.usable();
	named.push_back(tuner);
	for (size_t i = 0; i < named.size() * satip::kInputs; ++i)
	{
		satip::Satellite s;
		s.position = named[i / satip::kInputs].sats[i % satip::kInputs];
		bool known = s.position == satip::kNoSat;
		for (size_t k = 0; k < choice.size() && !known; ++k)
			known = choice[k].position == s.position;
		if (!known)
			choice.push_back(s);
	}
	for (size_t i = 0; i < choice.size(); ++i)
		if (choice[i].name.empty())
			choice[i].name = satip::positionText(choice[i].position);
	std::vector<CMenuOptionChooser::keyval_ext> options(choice.size() + 1);
	options[0].key = satip::kNoSat;
	options[0].value = LOCALE_SATIP_USE_NO_SAT;
	options[0].valname = NULL;
	for (size_t i = 0; i < choice.size(); ++i)
	{
		options[i + 1].key = choice[i].position;
		options[i + 1].value = NONEXISTANT_LOCALE;
		options[i + 1].valname = choice[i].name.c_str();
	}
	menu.addItem(GenericMenuSeparatorLine);
	for (int i = 0; tuner.dvbs && i < satip::kInputs; ++i)
	{
		// With the src by which the lending box lists its satellites.
		const std::string input = std::string(g_Locale->getText(LOCALE_SATIP_USE_INPUT)) + " " + (char) ('A' + i) +
					  " (src=" + to_string(i + 1) + ")";
		CMenuOptionChooser *mc = new CMenuOptionChooser(input, &inputs.sats[i], options, true, this, CRCInput::RC_nokey, NULL, true);
		mc->setHint("", LOCALE_MENU_HINT_SATIP_USE_INPUT);
		menu.addItem(mc);
	}
	if (!is_new)
	{
		if (tuner.dvbs)
			menu.addItem(GenericMenuSeparatorLine);
		menu.addItem(new CMenuForwarder(LOCALE_SATIP_DEVICE_REMOVE, true, NULL, this, "remove", CRCInput::RC_red));
	}

	const int res = menu.exec(NULL, "");
	// the menu has deleted it
	name_row = NULL;
	return res;
}

bool CSatipUse::changeNotify(const neutrino_locale_t OptionName, void *data)
{
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_DEVICE_NAME))
	{
		// The file has no room for every character.
		tuner.name = satip::confName(tuner.name);
		if (name_row)
			name_row->setOption(tuner.name);
		return true;
	}
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_DEVICE_ADDRESS) || ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_SERVER_PORT))
	{
		// Another server may have an entry already, whose satellites it has.
		if (propose && !inputs.touched)
		{
			satip::proposeSats(tuner, conf.usable());
			inputs = satip::InputSats(tuner);
			return true;
		}
		return false;
	}
	// Only the inputs are left, whose rows hold their satellites in inputs.
	return inputs.chosen(static_cast<const int *>(data) - inputs.sats);
}
