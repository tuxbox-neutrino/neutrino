/*
	$Id: port of software_update.cpp,v 1.8 2011/04/03 21:56:13 tuxbox-cvs Exp $

	Neutrino-GUI  -   DBoxII-Project

	Software update implementation - Neutrino-GUI

	Copyright (C) 2001 Steffen Hehn 'McClean'
	and some other guys
	Homepage: http://dbox.cyberphoria.org/

	Rework Copyright (C) 2011 T. Graf 'dbt'
	Homepage: http://www.dbox2-tuning.net/

	License: GPL

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public
	License along with this program; if not, write to the
	Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
	Boston, MA  02110-1301, USA.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>
#include <neutrino.h>
#include <neutrino_menue.h>

#include "gui/flash/flash_manager.h"
#include "update_menue.h"
#include "update_settings.h"
#if ENABLE_PKG_MANAGEMENT
#include "gui/opkg/opkg_manager.h"
#endif
#include <gui/widget/icons.h>
#include <driver/screen_max.h>
#include <driver/record.h>
#include <system/debug.h>
#include <system/flashtool.h>
#include <system/helpers.h>

CSoftwareUpdate::CSoftwareUpdate()
{
	width = 40;
	fe = new CFlashExpert();
}

CSoftwareUpdate::~CSoftwareUpdate()
{
	delete fe;
}

int CSoftwareUpdate::exec(CMenuTarget *parent, const std::string &/*actionKey*/)
{
	dprintf(DEBUG_DEBUG, "init software-update\n");
	int res = menu_return::RETURN_REPAINT;

	if (parent)
		parent->hide();

	res = showSoftwareUpdate();
	return res;
}

// shows the menue and options for software update
int CSoftwareUpdate::showSoftwareUpdate()
{
	CMenuForwarder *mf, *update_item;
	CMenuWidget softUpdate(LOCALE_MAINMENU_SERVICE, NEUTRINO_ICON_UPDATE, width, MN_WIDGET_ID_SOFTWAREUPDATE);

	softUpdate.addIntroItems(LOCALE_SERVICEMENU_UPDATE);

	const bool allow_update = CFlashManager::isFlashAllowedNow();
	const bool legacy_flash = CFlashManager::isLegacyFlashAvailable();

	CFlashUpdate flash;
	flash.enableNotify(false);
#if !HAVE_CST_HARDWARE
	const bool ofgwrite_flash = CFlashManager::isOfgwriteFlashAvailable();
	CFlashManager flash_manager;
#endif

	if (legacy_flash)
	{
		// The legacy flash entries serve boxes without the ofgwrite backend.
		update_item = new CMenuForwarder(LOCALE_FLASHUPDATE_CHECKUPDATE_INTERNET, allow_update && file_exists(g_settings.softupdate_url_file.c_str()), NULL, &flash, "inet", CRCInput::RC_red);
		update_item->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_CHECK);
		softUpdate.addItem(update_item);

		update_item = new CMenuForwarder(LOCALE_FLASHUPDATE_CHECKUPDATE_LOCAL, allow_update, NULL, &flash, "local", CRCInput::RC_green);
		update_item->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_CHECK_LOCAL);
		softUpdate.addItem(update_item);
	}

#if ENABLE_PKG_MANAGEMENT
	if (COPKGManager::hasOpkgSupport())
	{
		// firmware update via opkg
		COPKGManager *man = new COPKGManager();
		mf = new CMenuDForwarder(LOCALE_OPKG_TITLE, true, NULL, man, NULL, CRCInput::RC_yellow);
		mf->OnPaintItem.connect(sigc::bind(sigc::mem_fun(man, &COPKGManager::setUpdateStateIcon2Item), mf));
		mf->setHint(NEUTRINO_ICON_HINT_SW_UPDATE, LOCALE_MENU_HINT_OPKG);
		softUpdate.addItem(mf);
	}
#endif

#if !HAVE_CST_HARDWARE
	if (ofgwrite_flash)
	{
		// The menu does not advance its shortcut counter by itself.
		unsigned int shortcut = (unsigned int)softUpdate.getNextShortcut();
		mf = new CMenuForwarder(LOCALE_FLASHMANAGER_HEAD, allow_update, NULL, &flash_manager, NULL, CRCInput::convertDigitToKey(shortcut++));
		mf->setHint("", LOCALE_MENU_HINT_FLASHMANAGER);
		softUpdate.addItem(mf);

		mf = new CMenuForwarder(LOCALE_FLASHMANAGER_ONLINE_HEAD, allow_update, NULL, &flash_manager, "online", CRCInput::convertDigitToKey(shortcut++));
		mf->setHint("", LOCALE_MENU_HINT_FLASHMANAGER_ONLINE);
		softUpdate.addItem(mf);
		softUpdate.setNextShortcut((int)shortcut);
	}
#endif

#if HAVE_CST_HARDWARE
	softUpdate.addItem(GenericMenuSeparatorLine);

	// expert-functions
	CMenuWidget mtdexpert(LOCALE_FLASHUPDATE_EXPERTFUNCTIONS, NEUTRINO_ICON_UPDATE, width, MN_WIDGET_ID_MTDEXPERT);
	showSoftwareUpdateExpert(&mtdexpert);
	mf = new CMenuForwarder(LOCALE_FLASHUPDATE_EXPERTFUNCTIONS, true, NULL, &mtdexpert, NULL, CRCInput::RC_blue);
	mf->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_EXPERT);
	softUpdate.addItem(mf);
#endif

	unsigned int nextShortcut = (unsigned int)softUpdate.getNextShortcut();

#ifdef BOXMODEL_CST_HD2
	softUpdate.addItem(GenericMenuSeparatorLine);

	CMenuForwarder *create_image = new CMenuDForwarder(LOCALE_FLASHUPDATE_CREATEIMAGE_MENU, true, NULL, new CFlashExpertSetup(), NULL, CRCInput::convertDigitToKey(nextShortcut));
	create_image->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_CREATEIMAGE_MENU);
	softUpdate.addItem(create_image);
#endif

	// plugins with software manage integration
	nextShortcut = (unsigned int)softUpdate.getNextShortcut();
	softUpdate.integratePlugins(PLUGIN_INTEGRATION_SOFTWARE_MANAGE, nextShortcut);

	// settings, always the last item
	softUpdate.addItem(GenericMenuSeparatorLine);
	CUpdateSettings update_settings;
	CMenuForwarder *settings = new CMenuForwarder(LOCALE_FLASHUPDATE_SETTINGS, true, NULL, &update_settings, NULL, CRCInput::RC_0);
	settings->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_SETTINGS);
	softUpdate.addItem(settings);

	int res = softUpdate.exec(NULL, "");
	return res;
}

// shows experts-functions to read/write to the mtd
void CSoftwareUpdate::showSoftwareUpdateExpert(CMenuWidget *w_mtd_expert)
{
	CMenuForwarder *mf;
	w_mtd_expert->addIntroItems();

	mf = new CMenuForwarder(LOCALE_FLASHUPDATE_READFLASHMTD, true, NULL, fe, "readflashmtd", CRCInput::RC_red);
	mf->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_EXPERT_READ);
	w_mtd_expert->addItem(mf);
	mf = new CMenuForwarder(LOCALE_FLASHUPDATE_WRITEFLASHMTD, true, NULL, fe, "writeflashmtd", CRCInput::RC_green);
	mf->setHint("", LOCALE_MENU_HINT_SOFTUPDATE_EXPERT_WRITE);
	w_mtd_expert->addItem(mf);
}
