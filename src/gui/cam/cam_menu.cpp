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

int CCAMMenuHandler::doMainMenu()
{
	int ret, cnt;
	char name1[255]={0};
	char str1[255]={0};

	CMenuWidget* cammenu = new CMenuWidget(LOCALE_CI_SETTINGS, NEUTRINO_ICON_SETTINGS, 40);
	cammenu->addIntroItems();

	// CA init CI|CARD|BOTH
	CZapit::getInstance()->GetConfig(zapitCfg);
	CMenuOptionChooser *ca_init = new CMenuOptionChooser(LOCALE_CA_INIT, (int *)&zapitCfg.cam_ci, OPTIONS_CA_INIT_OPTIONS, OPTIONS_CA_INIT_OPTION_COUNT, true, NULL);
	ca_init->setHint(NEUTRINO_ICON_HINT_DEFAULT, LOCALE_MENU_HINT_CA_INIT);
	cammenu->addItem(ca_init);
	cammenu->addItem(GenericMenuSeparator);

	int CiSlots = ca ? ca->GetNumberCISlots() : 0;
	if(CiSlots) {
#if BOXMODEL_VUPLUS_ALL
		cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_DELAY, &g_settings.ci_delay, CI_DELAY_OPTIONS, CI_DELAY_OPTION_COUNT, true, this));
#endif
		cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_RESET_STANDBY, &g_settings.ci_standby_reset, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true));
	}
#if !HAVE_CST_HARDWARE
	cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_CHECK_LIVE_SLOT, &g_settings.ci_check_live, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this));
#endif
#if 1
	cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_REC_ZAPTO, &g_settings.ci_rec_zapto, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this));
	CMenuOptionChooser *ci_mode = new CMenuOptionChooser(LOCALE_CI_MODE, &g_settings.ci_mode, OPTIONS_CI_MODE_OPTIONS, OPTIONS_CI_MODE_OPTION_COUNT, true, this);
	ci_mode->setHint(NEUTRINO_ICON_HINT_DEFAULT, LOCALE_MENU_HINT_CI_MODE);
	cammenu->addItem(ci_mode);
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
	CMenuOptionChooser * mc = new CMenuOptionChooser(LOCALE_CI_TUNER, &g_settings.ci_tuner, feselect, select_count, true, this);
	cammenu->addItem(mc);
#endif

	cammenu->addItem( GenericMenuSeparatorLine );

	CMenuWidget * tempMenu;
	int i = 0;

	cnt = 0;
	printf("CCAMMenuHandler::doMainMenu CI slots: %d\n", CiSlots);
	while (i < CiSlots && i < 2) {
		if (ca->ModulePresent(CA_SLOT_TYPE_CI, i)) {
			ca->ModuleName(CA_SLOT_TYPE_CI, i, name1);
			printf("CCAMMenuHandler::doMainMenu cam%d name %s\n", i, name1);
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "ca_ci%d", i);
			cammenu->addItem(new CMenuForwarder(name1, true, NULL, this, tmp, CRCInput::RC_1 + cnt++));
			snprintf(tmp, sizeof(tmp), "ca_ci_reset%d", i);
			cammenu->addItem(new CMenuForwarder(LOCALE_CI_RESET, true, NULL, this, tmp));
			memset(name1,0,sizeof(name1));
if (i == 0) { // only for slot 0 valid - fix later
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
			cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_CLOCK, &g_settings.ci_clock[i], CI_CLOCK_OPTIONS, CI_CLOCK_OPTION_COUNT, true, this));
#else
			cammenu->addItem(new CMenuOptionNumberChooser(LOCALE_CI_CLOCK, &g_settings.ci_clock[i], true, 6, 12, this));
#endif
#if BOXMODEL_VUPLUS_ALL
			cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_RPR, &g_settings.ci_rpr[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this));
#endif
#if !HAVE_CST_HARDWARE
			cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_OP, &g_settings.ci_op[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this));
#endif
			cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_IGNORE_MSG, &g_settings.ci_ignore_messages[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true));
			cammenu->addItem(new CMenuOptionChooser(LOCALE_CI_SAVE_PINCODE, &g_settings.ci_save_pincode[i], OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this));
}
		} else {
			snprintf(str1, sizeof(str1), "%s %d", g_Locale->getText(LOCALE_CI_EMPTY), i+1);
			tempMenu = new CMenuWidget(str1, NEUTRINO_ICON_SETTINGS);
			cammenu->addItem(new CMenuDForwarder(str1, false, NULL, tempMenu));
			memset(str1,0,sizeof(str1));
		}
		if (i < (CiSlots - 1))
			cammenu->addItem( GenericMenuSeparatorLine );
		i++;
	}

	i = 0;
	int ScNum = ca ? ca->GetNumberSmartCardSlots() : 0;
	printf("CCAMMenuHandler::doMainMenu sc slots: %d\n", ScNum);

	if(ScNum && CiSlots)
		cammenu->addItem( GenericMenuSeparatorLine );

	while (i < ScNum && i < 2) {
		if (ca->ModulePresent(CA_SLOT_TYPE_SMARTCARD, i)) {
			ca->ModuleName(CA_SLOT_TYPE_SMARTCARD, i, name1);
			printf("CCAMMenuHandler::doMainMenu cam%d name %s\n", i, name1);
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "ca_sc%d", i);

			cammenu->addItem(new CMenuForwarder(name1, true, NULL, this, tmp, CRCInput::RC_1 + cnt++));
#if 0 // FIXME not implemented yet
			snprintf(tmp, sizeof(tmp), "ca_sc_reset%d", i);
			cammenu->addItem(new CMenuForwarder(LOCALE_SC_RESET, true, NULL, this, tmp));
#endif
			memset(name1,0,sizeof(name1));
		} else {
			snprintf(str1, sizeof(str1), "%s %d", g_Locale->getText(LOCALE_SC_EMPTY), i);
			tempMenu = new CMenuWidget(str1, NEUTRINO_ICON_SETTINGS);
			cammenu->addItem(new CMenuDForwarder(str1, false, NULL, tempMenu));
			memset(str1,0,sizeof(str1));
		}
		if (i < (ScNum - 1))
			cammenu->addItem( GenericMenuSeparatorLine );
		i++;
	}
	CCamDialog::getInstance()->setMenuOpen(true);
	ret = cammenu->exec(NULL, "");
	delete cammenu;
	CCamDialog::getInstance()->setMenuOpen(false);
	/* a module came or went: the menus have closed for it */
	CCamDialog::getInstance()->takeRebuild();

	// CA init
	CZapit::getInstance()->SetConfig(&zapitCfg);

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
		int enabled = *(int *) Data;
		if (!enabled) {
			for (unsigned int i = 0; i < ca->GetNumberCISlots(); i++) {
				printf("CCAMMenuHandler::changeNotify: clear saved pincode[%d]\n", i);
				clearSettingsText(g_settings.ci_pincode[i]);
			}
		}
	}
#if !HAVE_CST_HARDWARE
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_CI_CHECK_LIVE_SLOT)) {
		ca->setCheckLiveSlot(g_settings.ci_check_live);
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
