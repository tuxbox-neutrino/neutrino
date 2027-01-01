/*
 * satip_setup.cpp - the settings of the SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, settings)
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

#include <gui/satip/satip_devices.h>
#include <gui/satip/satip_setup.h>
#include <gui/satip/satip_use.h>
#include <gui/widget/icons.h>
#include <gui/widget/menue_options.h>
#include <gui/widget/msgbox.h>
#include <gui/widget/stringinput_ext.h>

#include <driver/satip/satipsource.h>
#include <driver/satip/satipuse.h>
#include <system/helpers.h>
#include <zapit/zapit.h>

#include <vector>

static const CMenuOptionChooser::keyval SATIP_ACCESS_OPTIONS[] =
{
	{ 0, LOCALE_SATIP_SERVER_ACCESS_ALL    },
	{ 1, LOCALE_SATIP_SERVER_ACCESS_LISTED }
};
#define SATIP_ACCESS_OPTION_COUNT (sizeof(SATIP_ACCESS_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

int CSatipSetup::exec(CMenuTarget *parent, const std::string & /*actionKey*/)
{
	if (parent)
		parent->hide();

	/* The server is brought in line with the switch, so that the switch
	   says what runs. They differ where the start at the program's start
	   did not work, and where the switch was set outside this page, which
	   starts and stops nothing. */
	if (g_settings.satip_server && !satip::serverRunning())
	{
		std::string reason;
		if (!satip::startServer(reason))
		{
			g_settings.satip_server = 0;
			ShowMsg(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_SERVER_FAILED, CMsgBox::mbrBack, CMsgBox::mbBack);
		}
	}
	else if (!g_settings.satip_server && satip::serverRunning())
		satip::stopServer();
	// Likewise the announcement, where its switch was set outside this page.
	satip::setAnnounce(g_settings.satip_server_announce != 0);
	// And who may borrow: the server goes by what this page shows.
	satip::accessApply();
	/* The port the server has, which need not be the one in the settings:
	   a change made elsewhere waits for the next start. */
	last_port = satip::serverRunning() ? satip::serverPort() : g_settings.satip_server_port;

	CMenuWidget menu(LOCALE_SATIP_SERVER_HEAD, NEUTRINO_ICON_SETTINGS, 50, MN_WIDGET_ID_SATIP_SETUP);
	menu.addIntroItems();

	CMenuOptionChooser *mc = new CMenuOptionChooser(LOCALE_SATIP_SERVER, &g_settings.satip_server, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true, this);
	mc->setHint("", LOCALE_MENU_HINT_SATIP_SERVER);
	menu.addItem(mc);

	// There is nothing to announce while no tuner is lent.
	announce_row = new CMenuOptionChooser(LOCALE_SATIP_SERVER_ANNOUNCE, &g_settings.satip_server_announce, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, g_settings.satip_server != 0, this);
	announce_row->setHint("", LOCALE_MENU_HINT_SATIP_SERVER_ANNOUNCE);
	menu.addItem(announce_row);

	CIntInput *port = new CIntInput(LOCALE_SATIP_SERVER_PORT, &g_settings.satip_server_port, 5, NONEXISTANT_LOCALE, NONEXISTANT_LOCALE, this);
	port->setRange(1, 65535);
	port_input = port;
	/* No option text of its own, so the row shows the input's value and
	   follows a change. */
	CMenuForwarder *mf = new CMenuDForwarder(LOCALE_SATIP_SERVER_PORT, true, NULL, port);
	mf->setHint("", LOCALE_MENU_HINT_SATIP_SERVER_PORT);
	menu.addItem(mf);

	CMenuOptionNumberChooser *nc = new CMenuOptionNumberChooser(LOCALE_SATIP_SERVER_SESSIONS, &g_settings.satip_server_sessions, true, 1, 4, this);
	nc->setHint("", LOCALE_MENU_HINT_SATIP_SERVER_SESSIONS);
	menu.addItem(nc);

	// What a zap does that finds the tuner it needs lent.
	if (CZapit::StreamsKeepTuner())
	{
		priority_row = new CMenuOptionChooser(LOCALE_STREAMING_TV_PRIORITY, &g_settings.streaming_tv_priority, STREAMING_TV_PRIORITY_OPTIONS, STREAMING_TV_PRIORITY_OPTION_COUNT, g_settings.satip_server != 0);
		priority_row->setHint("", LOCALE_MENU_HINT_STREAMING_TV_PRIORITY);
		menu.addItem(priority_row);
	}

	// Nobody borrows while no tuner is lent.
	access_row = new CMenuOptionChooser(LOCALE_SATIP_SERVER_ACCESS, &g_settings.satip_server_access, SATIP_ACCESS_OPTIONS, SATIP_ACCESS_OPTION_COUNT, g_settings.satip_server != 0, this);
	access_row->setHint("", LOCALE_MENU_HINT_SATIP_SERVER_ACCESS);
	menu.addItem(access_row);

	CSatipDevices devices;
	devices_row = new CMenuForwarder(LOCALE_SATIP_DEVICES, g_settings.satip_server != 0, NULL, &devices);
	devices_row->setHint("", LOCALE_MENU_HINT_SATIP_DEVICES);
	menu.addItem(devices_row);

	// what a client has to name as src to reach a satellite, as the running server takes it
	std::vector<std::string> sources;
	satip::sourceNames(sources);
	if (!sources.empty())
		menu.addItem(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_SATIP_SERVER_SOURCES));
	for (size_t i = 0; i < sources.size(); ++i)
		menu.addItem(new CMenuForwarder("src=" + to_string((int) i + 1), false, sources[i]));

	// The other way round: the tuners this box borrows.
	CSatipUse use;
	if (satip::canUseTuners())
	{
		menu.addItem(GenericMenuSeparatorLine);
		mf = new CMenuForwarder(LOCALE_SATIP_USE, true, NULL, &use);
		mf->setHint("", LOCALE_MENU_HINT_SATIP_USE);
		menu.addItem(mf);
	}

	const int res = menu.exec(NULL, "");
	// the menu has deleted them
	port_input = NULL;
	announce_row = NULL;
	priority_row = NULL;
	access_row = NULL;
	devices_row = NULL;
	return res;
}

/* A change takes effect at once. The announcement begins or ends while the
   server runs on, and so does a change of who may borrow. Port and number
   are read where the server starts, so the server starts anew for them and
   for its own switch. */
bool CSatipSetup::changeNotify(const neutrino_locale_t OptionName, void * /*data*/)
{
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_SERVER_ANNOUNCE))
	{
		satip::setAnnounce(g_settings.satip_server_announce != 0);
		return false;
	}
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_SERVER_ACCESS))
	{
		satip::accessApply();
		return false;
	}
	if (!ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_SERVER_PORT) &&
	    !ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_SERVER) &&
	    !ARE_LOCALES_EQUAL(OptionName, LOCALE_SATIP_SERVER_SESSIONS))
		return false;

	const bool repaint = restart();
	if (announce_row)
		announce_row->setActive(g_settings.satip_server != 0);
	if (priority_row)
		priority_row->setActive(g_settings.satip_server != 0);
	if (access_row)
		access_row->setActive(g_settings.satip_server != 0);
	if (devices_row)
		devices_row->setActive(g_settings.satip_server != 0);
	return repaint;
}

/* A change the server does not start with is taken back, so the settings
   say what runs: a port other than the one the server had goes back to
   that one, and the switch goes off where even that does not start. */
bool CSatipSetup::restart()
{
	satip::stopServer();
	std::string reason;
	if (!g_settings.satip_server || satip::startServer(reason))
	{
		last_port = g_settings.satip_server_port;
		return false;
	}
	if (g_settings.satip_server_port != last_port)
	{
		g_settings.satip_server_port = last_port;
		// the row shows what the input holds
		if (port_input)
			port_input->updateValue();
		if (satip::startServer(reason))
		{
			ShowMsg(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_SERVER_PORT_FAILED, CMsgBox::mbrBack, CMsgBox::mbBack);
			return true;
		}
	}
	g_settings.satip_server = 0;
	ShowMsg(LOCALE_MESSAGEBOX_INFO, LOCALE_SATIP_SERVER_FAILED, CMsgBox::mbrBack, CMsgBox::mbBack);
	return true;
}
