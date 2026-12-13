/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2010, 2012 Stefan Seyfried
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include "cam_menu.h"
#include "cam_dialog.h"
#include "cam_port.h"

#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <dlfcn.h>
#include <sys/mount.h>

#include <algorithm>
#include <string>
#include <vector>

#include <global.h>
#include <neutrino.h>
#include "gui/widget/icons.h"
#include "gui/widget/menue_options.h"
#include "gui/widget/stringinput.h"

#include "gui/widget/progresswindow.h"

#include <system/setting_helpers.h>
#include <system/settings.h>
#include <system/debug.h>

#include <eitd/edvbstring.h>
#include <zapit/capmt.h>
#include <zapit/zapit.h>
#include <driver/abstime.h>

int CISlot = 0;

// CA init
extern Zapit_config zapitCfg;

/* slots of a kind the menu has rows for */
static const int kMenuSlots = 2;


const CMenuOptionChooser::keyval OPTIONS_CA_INIT_OPTIONS[] =
{
	{ 0, LOCALE_CA_INIT_0 },
	{ 1, LOCALE_CA_INIT_1 },
	{ 2, LOCALE_CA_INIT_2 }
};
#define OPTIONS_CA_INIT_OPTION_COUNT (sizeof(OPTIONS_CA_INIT_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

const CMenuOptionChooser::keyval OPTIONS_CI_MODE_OPTIONS[] =
{
	{ 0, LOCALE_CI_MODE_0 },
	{ 1, LOCALE_CI_MODE_1 },
	{ 2, LOCALE_CI_MODE_2 }
};
#define OPTIONS_CI_MODE_OPTION_COUNT (sizeof(OPTIONS_CI_MODE_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

static const CMenuOptionChooser::keyval CI_CLOCK_OPTIONS[] = {
	{  6, LOCALE_CI_CLOCK_NORMAL },
	{  7, LOCALE_CI_CLOCK_HIGH }
#if BOXMODEL_VUPLUS_ALL
	,{ 12, LOCALE_CI_CLOCK_EXTRA_HIGH }
#endif
};
#define CI_CLOCK_OPTION_COUNT (sizeof(CI_CLOCK_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

#if BOXMODEL_VUPLUS_ALL
#define CI_DELAY_OPTION_COUNT 5
static const CMenuOptionChooser::keyval_ext CI_DELAY_OPTIONS[CI_DELAY_OPTION_COUNT] = {
	{  16, NONEXISTANT_LOCALE, "16"  },
	{  32, NONEXISTANT_LOCALE, "32"  },
	{  64, NONEXISTANT_LOCALE, "64"  },
	{ 128, NONEXISTANT_LOCALE, "128" },
	{ 256, NONEXISTANT_LOCALE, "256" }
};
#endif

void CCAMMenuHandler::init(void)
{
	ca = cCA::GetInstance();
	/* from here on the dialog hears of every reset of a module */
	CCamDialog::getInstance();
}

/* The slot an action names with the digit behind its word; -1: none. */
static int slotOfAction(const std::string &actionkey, size_t at)
{
	if (actionkey.length() <= at)
		return -1;
	const int slot = actionkey[at] - '0';
	return (slot >= 0 && slot < cammmi::kSlots) ? slot : -1;
}

int CCAMMenuHandler::exec(CMenuTarget* parent, const std::string &actionkey)
{
	if (parent)
		parent->hide();

	/* the longer word first: it begins with the shorter one */
	if (actionkey.compare(0, 11, "ca_ci_reset") == 0 || actionkey.compare(0, 11, "ca_sc_reset") == 0) {
		const int slot = slotOfAction(actionkey, 11);
		if (slot >= 0)
			CCamPort::getInstance()->reset(cammmi::SlotId(actionkey[3] == 's' ? cammmi::Smartcard : cammmi::CI, slot));
		/* the row comes back to its menu: a second one above it would
		   leave the first with a list nobody keeps up to date */
		return menu_return::RETURN_REPAINT;
	} else if (actionkey.compare(0, 5, "ca_ci") == 0 || actionkey.compare(0, 5, "ca_sc") == 0) {
		const int slot = slotOfAction(actionkey, 5);
		if (slot < 0)
			return menu_return::RETURN_REPAINT;
		/* stays until the dialog with the module has ended */
		const bool all = CCamDialog::getInstance()->open(cammmi::SlotId(actionkey[3] == 's' ? cammmi::Smartcard : cammmi::CI, slot));
		return all ? menu_return::RETURN_EXIT_ALL : menu_return::RETURN_REPAINT;
	}

	if(!parent)
		return 0;

	return doMainMenu();
}

/* Gives a row the hint that explains it. */
static CMenuItem *withHint(CMenuItem *row, const neutrino_locale_t hint)
{
	row->setHint(NEUTRINO_ICON_HINT_DEFAULT, hint);
	return row;
}

/* Adds a row of one slot and notes, for the place of the row in the menu,
   the key that tells it from the like rows of the other slots: the action
   of a row that enters or resets the slot, the name of the setting of a
   switch. */
static void addSlotRow(CMenuWidget *menu, std::vector<std::string> &slot_keys, CMenuItem *row, const char *key)
{
	menu->addItem(row);
	slot_keys.resize(menu->getItemsCount());
	slot_keys.back() = key;
}

/* What tells the row at a place from the others. */
static CCAMMenuHandler::RowId rowAt(CMenuWidget *menu, const std::vector<std::string> &slot_keys, int i)
{
	if (i < (int) slot_keys.size() && !slot_keys[i].empty())
		return CCAMMenuHandler::RowId(true, slot_keys[i]);
	return CCAMMenuHandler::RowId(false, menu->getItem(i)->getName());
}

/* Puts the bar on the row it stood on before the menu was built anew, of
   several alike the one nearest to the old place. Without such a row the
   bar stays near the old place. */
static void restoreSelection(CMenuWidget *menu, const std::vector<std::string> &slot_keys, int selected, const CCAMMenuHandler::RowId &row)
{
	const int count = menu->getItemsCount();
	if (selected < 0 || count < 1)
		return;

	int best = -1;
	for (int i = 0; i < count; i++) {
		if (!menu->getItem(i)->isSelectable() || !(rowAt(menu, slot_keys, i) == row))
			continue;
		if (best < 0 || abs(i - selected) < abs(best - selected))
			best = i;
	}
	menu->setSelected(best >= 0 ? best : std::min(selected, count - 1));
}

int CCAMMenuHandler::doMainMenu()
{
	int ret;
	/* The bar starts where the menu was last left: at the place the menus
	   keep for its widget id, on the row it stood on where modules came
	   or went since. */
	int selected = CMenuGlobal::getInstance()->v_selected[MN_WIDGET_ID_CI_SETTINGS];
	RowId selected_row = last_row_;
	bool again = false;
	bool left = false;

	/* Reached once more through a menu the application opened above a
	   dialog of this one: a single list of the slots is kept up to date. */
	if (CCamDialog::getInstance()->menuOpen())
		return menu_return::RETURN_REPAINT;

	/* CA init: read once and taken over once, however often the menu is built */
	CZapit::getInstance()->GetConfig(zapitCfg);

	/* A module that comes, goes or gets its name closes the menu, and it
	   is built anew at once: no row is changed while it is in use. The
	   menus below stay as they are. */
	do {
		ret = showMainMenu(selected, selected_row, again, left);
		again = true;
		/* Built anew is a menu that the change closed. One the user left
		   with a key or that ran out of time stays closed, also where the
		   change arrived while it still faded out: all menus close then,
		   as they do for the menu key. The row "back" is not told apart
		   from a change that closed the menu; a change during the fade
		   after it brings the menu once more. */
	} while (CCamDialog::getInstance()->takeRebuild() && ret == menu_return::RETURN_EXIT_ALL && !left);
	last_row_ = selected_row;

	CZapit::getInstance()->SetConfig(&zapitCfg);

	return ret;
}

/* Builds the menu of the slots, shows it and takes it down again. selected
   and selected_row say where the bar is put, and afterwards where it
   stood when the menu was left. again: the menu replaces the one that
   just closed. left: the user left it with a key ("back", the menu key,
   "left" where that leaves a menu), or its time ran out. */
int CCAMMenuHandler::showMainMenu(int &selected, RowId &selected_row, bool again, bool &left)
{
	CCamPort *port = CCamPort::getInstance();
	CCamDialog *dialog = CCamDialog::getInstance();
	int cnt = 0;
	/* the keys of the rows of the slots, by their place in the menu */
	std::vector<std::string> slot_keys;

	/* From here on a module that comes, goes or gets its name asks for
	   the menu to be built anew. The rows take the names from the same
	   look at the slots that such a change is measured against. */
	dialog->setMenuOpen(true);

	/* 55 %: with the default font sizes and screen setup, the longest hints of
	   this menu fit the two-line hint box of a 1920x1080 OSD */
	CMenuWidget* cammenu = new CMenuWidget(LOCALE_CI_SETTINGS, NEUTRINO_ICON_SETTINGS, 55, MN_WIDGET_ID_CI_SETTINGS);
	cammenu->addIntroItems();
	if (again)
		cammenu->enableFade(false);

	// CA init CI|CARD|BOTH
	cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CA_INIT, (int *)&zapitCfg.cam_ci, OPTIONS_CA_INIT_OPTIONS, OPTIONS_CA_INIT_OPTION_COUNT, true, NULL), LOCALE_MENU_HINT_CA_INIT));
	cammenu->addItem(GenericMenuSeparator);

	const int CiSlots = std::min(port->slots(cammmi::CI), kMenuSlots);
	if(CiSlots) {
#if BOXMODEL_VUPLUS_ALL
		cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_DELAY, &g_settings.ci_delay, CI_DELAY_OPTIONS, CI_DELAY_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_DELAY));
#endif
		cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_RESET_STANDBY, &g_settings.ci_standby_reset, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true), LOCALE_MENU_HINT_CI_RESET_STANDBY));
	}
#if !HAVE_CST_HARDWARE
	cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_CHECK_LIVE_SLOT, &g_settings.ci_check_live, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_CHECK_LIVE_SLOT));
#endif
#if 1
	cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_REC_ZAPTO, &g_settings.ci_rec_zapto, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_REC_ZAPTO));
	cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_MODE, &g_settings.ci_mode, OPTIONS_CI_MODE_OPTIONS, OPTIONS_CI_MODE_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_MODE));
#endif
#ifdef BOXMODEL_CST_HD2
	int fecount = CFEManager::getInstance()->getFrontendCount();
	char fename[fecount+1][255];

	CMenuOptionChooser::keyval_ext feselect[fecount+1];
	feselect[0].key = -1;
	feselect[0].value = NONEXISTANT_LOCALE;
	feselect[0].valname = g_Locale->getText(LOCALE_OPTIONS_OFF);
	int select_count = 1;

	for (int i = 0; i < fecount; i++) {
		CFrontend * fe = CFEManager::getInstance()->getFE(i);
		int num = fe->getNumber();
		snprintf(fename[select_count], sizeof(fename[select_count]), "%d: %s", num+1, fe->getName());
		feselect[select_count].key = num;
		feselect[select_count].value = NONEXISTANT_LOCALE;
		feselect[select_count].valname = fename[select_count];
		select_count++;
	}
	cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_TUNER, &g_settings.ci_tuner, feselect, select_count, true, this), LOCALE_MENU_HINT_CI_TUNER));
#endif

	cammenu->addItem( GenericMenuSeparatorLine );

	for (int i = 0; i < CiSlots; i++) {
		const cammmi::SlotId slot(cammmi::CI, i);
		if (dialog->present(slot)) {
			/* a module has no name before it is set up */
			std::string name = dialog->menuName(slot);
			if (name.empty())
				name = g_Locale->getText(LOCALE_CI_MODULE);
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "ca_ci%d", i);
			addSlotRow(cammenu, slot_keys, withHint(new CMenuForwarder(name, true, NULL, this, tmp, CRCInput::RC_1 + cnt++), LOCALE_MENU_HINT_CI_MODULE), tmp);
			snprintf(tmp, sizeof(tmp), "ca_ci_reset%d", i);
			addSlotRow(cammenu, slot_keys, withHint(new CMenuForwarder(LOCALE_CI_RESET, true, NULL, this, tmp), LOCALE_MENU_HINT_CI_RESET), tmp);
if (i == 0) { // only for slot 0 valid - fix later
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
			cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_CLOCK, &g_settings.ci_clock[i], CI_CLOCK_OPTIONS, CI_CLOCK_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_CLOCK));
#else
			CMenuOptionNumberChooser *clock_row = new CMenuOptionNumberChooser(LOCALE_CI_CLOCK, &g_settings.ci_clock[i], true, 6, 12, this);
			clock_row->setNumberFormat("%d MHz");
			cammenu->addItem(withHint(clock_row, LOCALE_MENU_HINT_CI_CLOCK));
#endif
#if BOXMODEL_VUPLUS_ALL
			cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_RPR, &g_settings.ci_rpr[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_RPR));
#endif
#if !HAVE_CST_HARDWARE
			cammenu->addItem(withHint(new CMenuOptionChooser(LOCALE_CI_OP, &g_settings.ci_op[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_OP));
#endif
}
			snprintf(tmp, sizeof(tmp), "ci_ignore_messages_%d", i);
			addSlotRow(cammenu, slot_keys, withHint(new CMenuOptionChooser(LOCALE_CI_IGNORE_MSG, &g_settings.ci_ignore_messages[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true), LOCALE_MENU_HINT_CI_IGNORE_MSG), tmp);
			snprintf(tmp, sizeof(tmp), "ci_save_pincode_%d", i);
			addSlotRow(cammenu, slot_keys, withHint(new CMenuOptionChooser(LOCALE_CI_SAVE_PINCODE, &g_settings.ci_save_pincode[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this), LOCALE_MENU_HINT_CI_SAVE_PINCODE), tmp);
		} else {
			/* a row that cannot be entered */
			char str1[255];
			snprintf(str1, sizeof(str1), "%s %d", g_Locale->getText(LOCALE_CI_EMPTY), i+1);
			cammenu->addItem(new CMenuForwarder(str1, false));
		}
		if (i < (CiSlots - 1))
			cammenu->addItem( GenericMenuSeparatorLine );
	}

	const int ScNum = std::min(port->slots(cammmi::Smartcard), kMenuSlots);

	if(ScNum && CiSlots)
		cammenu->addItem( GenericMenuSeparatorLine );

	for (int i = 0; i < ScNum; i++) {
		const cammmi::SlotId slot(cammmi::Smartcard, i);
		if (dialog->present(slot)) {
			std::string name = dialog->menuName(slot);
			if (name.empty())
				name = g_Locale->getText(LOCALE_SC_MODULE);
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "ca_sc%d", i);

			addSlotRow(cammenu, slot_keys, withHint(new CMenuForwarder(name, true, NULL, this, tmp, CRCInput::RC_1 + cnt++), LOCALE_MENU_HINT_SC_MODULE), tmp);
#if 0 // FIXME not implemented yet
			snprintf(tmp, sizeof(tmp), "ca_sc_reset%d", i);
			cammenu->addItem(new CMenuForwarder(LOCALE_SC_RESET, true, NULL, this, tmp));
#endif
		} else {
			char str1[255];
			snprintf(str1, sizeof(str1), "%s %d", g_Locale->getText(LOCALE_SC_EMPTY), i+1);
			cammenu->addItem(new CMenuForwarder(str1, false));
		}
		if (i < (ScNum - 1))
			cammenu->addItem( GenericMenuSeparatorLine );
	}

	restoreSelection(cammenu, slot_keys, selected, selected_row);

	const int ret = cammenu->exec(NULL, "");
	dialog->setMenuOpen(false);
	left = !cammenu->gotAction();

	selected = cammenu->getSelected();
	selected_row = (selected >= 0 && selected < cammenu->getItemsCount()) ? rowAt(cammenu, slot_keys, selected) : RowId();

	delete cammenu;

	return ret;
}

int CCAMMenuHandler::handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data)
{
	return CCamDialog::getInstance()->handleMsg(msg, data);
}

bool CCAMMenuHandler::changeNotify(const neutrino_locale_t OptionName, void * Data)
{
#if BOXMODEL_VUPLUS_ALL
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_DELAY)) {
		printf("CCAMMenuHandler::changeNotify: ci_delay %d\n", g_settings.ci_delay);
		ca->SetCIDelay(g_settings.ci_delay);
		return true;
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_RPR)) {
		for (unsigned int i = 0; i < ca->GetNumberCISlots(); i++) {
			printf("CCAMMenuHandler::changeNotify: ci_rpr[%d] %d\n", i, g_settings.ci_rpr[i]);
			ca->SetCIRelevantPidsRouting(g_settings.ci_rpr[i], i);
		}
		return true;
	}
	else
#endif
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_CLOCK)) {
		for (unsigned int i = 0; i < ca->GetNumberCISlots(); i++) {
			printf("CCAMMenuHandler::changeNotify: ci_clock[%d] %d\n", i, g_settings.ci_clock[i]);
#if HAVE_CST_HARDWARE
			ca->SetTSClock(g_settings.ci_clock[i] * 1000000);
#else
			ca->SetTSClock(g_settings.ci_clock[i] * 1000000, i);
#endif
		}
		return true;
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_SAVE_PINCODE)) {
		/* Each slot has its own switch. Either way the PIN kept for that
		   slot does not answer again: switched off, every enquiry asks;
		   switched on, the next PIN typed in is kept. A switch that is
		   not found clears every slot's PIN. */
		int nr = -1;
		for (int i = 0; i < cammmi::kSlots; i++)
			if (Data == &g_settings.ci_save_pincode[i])
				nr = i;
		if (nr >= 0)
			printf("CCAMMenuHandler::changeNotify: saving pincode of slot %d %s, saved one cleared\n", nr, g_settings.ci_save_pincode[nr] ? "on" : "off");
		else
			printf("CCAMMenuHandler::changeNotify: unknown pincode switch, all saved ones cleared\n");
		for (int i = 0; i < cammmi::kSlots; i++)
			if (nr < 0 || i == nr)
				clearSettingsText(g_settings.ci_pincode[i]);
	}
#if !HAVE_CST_HARDWARE
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_CHECK_LIVE_SLOT)) {
		ca->setCheckLiveSlot(g_settings.ci_check_live);
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_OP)) {
		/* A module asks what the box offers when it starts, so the
		   switch reaches it with its next reset, not at once. */
		for (unsigned int i = 0; i < ca->GetNumberCISlots() && i < (unsigned int) cammmi::kSlots; i++) {
			printf("CCAMMenuHandler::changeNotify: ci_op[%d] %d\n", i, g_settings.ci_op[i]);
			ca->SetCIOperator(g_settings.ci_op[i], i);
		}
	}
#endif
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_MODE)) {
		printf("CCAMMenuHandler::changeNotify: ci_mode %d\n", g_settings.ci_mode);
		CCamManager::getInstance()->SetCIMode(g_settings.ci_mode);
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_TUNER)) {
		printf("CCAMMenuHandler::changeNotify: bind CI to tuner %d\n", g_settings.ci_tuner);
		CCamManager::getInstance()->SetCITuner(g_settings.ci_tuner);
	}
	return false;
}
