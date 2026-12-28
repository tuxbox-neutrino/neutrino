/*
	Movie Database - Tools

	(C) 2009-2016 NG-Team
	(C) 2016 NI-Team

	License: GPL

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.

*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <fstream>
#include <iostream>

#include <unistd.h>

#include <global.h>
#include <system/helpers.h>
#include <system/recordname.h>
#include <eitd/sectionsd.h>

#include "mdb-tools.h"

CMDBTools *CMDBTools::getInstance()
{
	static CMDBTools *mdbtools = NULL;
	if (!mdbtools)
		mdbtools = new CMDBTools();
	return mdbtools;
}

CMDBTools::CMDBTools()
{
}

CMDBTools::~CMDBTools()
{
}

std::string CMDBTools::getFilename(const std::string &channel_name, uint64_t id)
{
	if (check_dir(g_settings.network_nfs_recordingdir.c_str()))
		return ("");

	// %C == channel, %T == title, %I == info1, %d == date, %t == time_t
	std::string FilenameTemplate = recordname::defaultTemplate(g_settings.recording_filename_template);

	FilenameTemplate = str_replace("%d", "", FilenameTemplate);
	FilenameTemplate = str_replace("%t", "", FilenameTemplate);
	FilenameTemplate = str_replace("__", "_", FilenameTemplate);

	std::string title;
	std::string info;
	CShortEPGData epgdata;
	if (CEitManager::getInstance()->getEPGidShort(id, &epgdata))
	{
		title = epgdata.title;
		info = epgdata.info1;
	}

	return g_settings.network_nfs_recordingdir + "/"
		+ recordname::expand(FilenameTemplate, channel_name, title, info, "", "", g_settings.filesystem_is_utf8)
		+ ".jpg";
}
