/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	Update check for Neutrino-GUI

	Copyright (C) 2020 T. Graf 'dbt'

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include "update_check_packages.h"
#include "opkg/opkg_manager.h"
#include "widget/msgbox.h"
#include <system/debug.h>
#include <system/helpers.h>

/* The time between two checks in milliseconds. The setting holds hours, 672 of
   them for a month, which is more milliseconds than an int can hold. "Only on
   start" has no interval: an hour does, as the check has nothing to do then. */
static int64_t checkInterval()
{
	const int64_t hours = g_settings.softupdate_autocheck_packages;
	return 1000 * 60 * 60 * (hours <= 0 ? 1 : hours);
}

CUpdateCheckPackages::CUpdateCheckPackages(): CComponentsTimer(checkInterval())
{
	tm_thread_name	= "n:update_check";
	check_done = false;

	// init slot for package check
	OnTimer.connect(sigc::mem_fun(*this, &CUpdateCheckPackages::check4PackageUpdates));
}

CUpdateCheckPackages *CUpdateCheckPackages::getInstance()
{
	static CUpdateCheckPackages *uc = NULL;
	if (!uc)
		uc = new CUpdateCheckPackages();

	return uc;
}

void CUpdateCheckPackages::startThread()
{
	// the setting may have changed; a new interval starts the thread by itself
	setTimerInterval(checkInterval());
	initThread();
}

void CUpdateCheckPackages::check4PackageUpdates()
{
	if (!g_settings.softupdate_autocheck_packages) // disabled
		return;

	if (g_settings.softupdate_autocheck_packages == -1 && check_done) // only on start
		return;

	COPKGManager man;
	if (!man.hasOpkgSupport())
	{
		check_done = true;
		return;
	}

	man.setUpdateCheckResult(false);

	check_done = true;
}
