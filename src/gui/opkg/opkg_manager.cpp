 /*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	OPKG-Manager Class for Neutrino-GUI

	Implementation:
	Copyright (C) 2012-2023 T. Graf 'dbt'

	Adaptions:
	Copyright (C) 2013 martii
	gitorious.org/neutrino-mp/martiis-neutrino-mp
	Copyright (C) 2015-2017 Stefan Seyfried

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

#include "opkg_manager.h"
#include "opkg_deps.h"
#include "opkg_system.h"
#include "gui/widget/termwindow.h"
/* hack, so we don't have to change all code below */
#define CShellWindow CTermWindow

#include <global.h>
#include <neutrino.h>
#include <neutrino_menue.h>

#include "gui/filebrowser.h"

#include "gui/widget/icons.h"
#include "gui/widget/keyboard_input.h"
#include "gui/widget/msgbox.h"

#include <system/debug.h>
#include <system/helpers.h>
#include <system/stopsignal.h>

#include <driver/screen_max.h>

#include <algorithm>
#include <set>
#include <alloca.h>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <strings.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>

#if 1
#define OPKG "opkg"
#else
#define OPKG "opkg-cl"
#endif

#if 0
#define OPKG_CONFIG_OPTIONS " -V2 --tmp-dir=/tmp --cache=" OPKG_TMP_DIR
#else
#define OPKG_CONFIG_OPTIONS ""
#endif

/* removes the packages installed as dependencies that nothing needs any
   more, round by round; an image may bring it along with opkg */
#define OPKG_AUTOREMOVE "/usr/bin/opkg-autoremove"

/* opkg's records of the packages on the box; opkg-autoremove reads them from
   the same place, or from where the variable OPKG_STATUS_FILE says */
#define OPKG_STATUS_FILE "/var/lib/opkg/status"

#define OPKG_BAD_PATTERN_LIST_FILE CONFIGDIR "/bad_package_pattern.list"
#define OPKG_GOOD_PATTERN_LIST_FILE CONFIGDIR "/good_package_pattern.list"

/* script to call instead of "opkg upgrade"
 * opkg fails to gracefully self-upgrade, and additionally has some ordering issues
 */
#define SYSTEM_UPDATE "system-update"

#define INFOBAR_TXT_FILE "/tmp/infobar.txt"

/* where opkg takes its lock: poky's opkg recipe sets the default to /run/opkg.lock,
   and no opkg.conf of the image names another lock_file */
#define OPKG_LOCK_FILE "/run/opkg.lock"

using namespace std;

enum
{
	CMD_LIST,
	CMD_LIST_INSTALLED,
	CMD_LIST_UPGRADEABLE,
	CMD_UPDATE,
	CMD_UPGRADE,
	CMD_REMOVE,
	CMD_INFO,
	CMD_INSTALL,
	CMD_STATUS,
	CMD_CONFIGURE,
	CMD_DOWNLOAD,
	CMD_CLEAN,
	CMD_MAX
};

static string pm_cmd[CMD_MAX] =
{
	OPKG " list ",
	OPKG " list-installed ",
	OPKG " list-upgradable ",
	OPKG " -A update ",
	OPKG OPKG_CONFIG_OPTIONS " upgrade ",
	OPKG OPKG_CONFIG_OPTIONS " remove --autoremove ",
	OPKG " info ",
	OPKG OPKG_CONFIG_OPTIONS " install ",
	OPKG " status ",
	OPKG " configure ",
	OPKG " download ",
	OPKG " clean "
};

static unique_ptr<opkgsystem::System> readSystem();

/* The input for what to search for. Its red key starts the search instead of
   saving, and there is nothing to lose that leaving would have to ask about. */
class CPackageSearchInput : public CKeyboardInput
{
	public:
		CPackageSearchInput(std::string *text)
			: CKeyboardInput(LOCALE_OPKG_SEARCH, text, 40, NULL, NEUTRINO_ICON_EDIT_FIND, LOCALE_OPKG_SEARCH_HINT)
		{
			setPlaceholder(g_Locale->getText(LOCALE_OPKG_SEARCH_PLACEHOLDER));
			setSaveButtonText(LOCALE_OPKG_BUTTON_SEARCH);
			setAllowEmpty();
			setConfirmDiscard(false);
		}
};

/* What the list can show by the state of the packages. */
static const struct
{
	opkgcategories::View::Kind kind;
	neutrino_locale_t name;
	neutrino_locale_t hint;
	const char *icon;
} package_states[] =
{
	{ opkgcategories::View::ALL,		LOCALE_OPKG_CATEGORY_ALL,		LOCALE_MENU_HINT_OPKG_CATEGORY_ALL,		NEUTRINO_ICON_HINT_IMAGEINFO },
	{ opkgcategories::View::UPGRADABLE,	LOCALE_OPKG_SEPARATOR_UPGRADES_AVAILABLE, LOCALE_MENU_HINT_OPKG_CATEGORY_UPGRADES,	NEUTRINO_ICON_HINT_RELOAD_CHANNELS },
	{ opkgcategories::View::INSTALLED,	LOCALE_OPKG_CATEGORY_INSTALLED,		LOCALE_MENU_HINT_OPKG_CATEGORY_INSTALLED,	NEUTRINO_ICON_HINT_HDD },
	{ opkgcategories::View::AVAILABLE,	LOCALE_OPKG_CATEGORY_AVAILABLE,		LOCALE_MENU_HINT_OPKG_CATEGORY_AVAILABLE,	NEUTRINO_ICON_HINT_SW_UPDATE }
};
static const size_t package_states_count = sizeof(package_states)/sizeof(package_states[0]);

/* A name with the number of packages behind it. */
static std::string withCount(const std::string &name, size_t count)
{
	return name + " (" + to_string(count) + ")";
}

/* The names of a list with commas between them. */
static std::string joinNames(const std::vector<std::string> &list)
{
	std::string names;
	for (size_t i = 0; i < list.size(); i++)
		names += (i ? ", " : "") + list[i];
	return names;
}

/* Puts values into a text of the language file, each into the next place
   marked with %s. */
static std::string fillIn(const neutrino_locale_t text, const std::vector<std::string> &values)
{
	std::string ret = g_Locale->getText(text);
	size_t pos = 0;
	for (size_t i = 0; i < values.size() && (pos = ret.find("%s", pos)) != std::string::npos; i++)
	{
		ret.replace(pos, 2, values[i]);
		pos += values[i].size();
	}
	return ret;
}

COPKGManager::COPKGManager(int wizard_mode)
{
	init(wizard_mode);
}

void COPKGManager::init(int wizard_mode)
{
	// the destructor reads both, also where there is no opkg
	loadBox = NULL;
	menu_used = false;

	if (!hasOpkgSupport())
		return;

	is_wizard = wizard_mode;
	width = 100;
	menu = NULL;
	pkg_map.clear();
	packages_read = false;
	first_row = 0;
	position_before_search = 0;
	expert_mode = false;
	local_dir = &g_settings.update_dir_opkg;
	initPackagePatternLists();

	num_updates = 0;
}

COPKGManager::~COPKGManager()
{
	if (menu_used)
	{
		// TODO: Show message only if the waiting time is too long
		loadBox->setMsgText(LOCALE_OPKG_MESSAGEBOX_PLEASE_WAIT);
		loadBox->paint();
		if (menu)
			delete menu;
	}
	pkg_map.clear();
	if (menu_used)
		execCmd(pm_cmd[CMD_CLEAN], CShellWindow::QUIET);
	if (loadBox)
	{
		loadBox->hide();
		delete loadBox;
	}
}

int COPKGManager::exec(CMenuTarget* parent, const string &actionKey)
{
	int res = menu_return::RETURN_REPAINT;

	if (actionKey.empty())
	{
		if (parent)
			parent->hide();
		int ret = initMenu();
		menu_used = true;
		return ret;
	}

	/* No item under the cursor (an empty menu, or nothing selected yet)
	   leaves the name empty; the colour keys work without one, and an
	   empty name matches no package below. */
	int selected = menu->getSelected();
	CMenuItem *item = selected >= 0 ? menu->getItem(selected) : NULL;
	std::string pkg_name = (item && item->getName()) ? item->getName() : "";

	// Toggle expert mode
	if (actionKey == "rc_yellow")
	{
		expert_mode = !expert_mode;

		// Show message while reloading menu
		loadBox->setMsgText(LOCALE_OPKG_UPDATE_READING_LISTS);
		loadBox->paint();

		updateMenu();
		setCursor(pkg_name, selected);

		// Close message
		loadBox->hide();
		return res;
	}

	// Choose what the list shows, or search in it
	if (actionKey == "select_category" || actionKey == "search_package")
	{
		if (packages.empty())
			return res;

		if (parent)
			parent->hide();

		return actionKey == "select_category" ? chooseView() : startSearch(pkg_name, selected);
	}

	// Install local/3rd party package
	if (actionKey == "rc_green")
	{
		if (parent)
			parent->hide();

		CFileFilter fileFilter;
		string filters[] = {"opk", "ipk"};
		for(size_t i=0; i<sizeof(filters)/sizeof(filters[0]) ;i++)
			fileFilter.addFilter(filters[i]);

		CFileBrowser fileBrowser;
		fileBrowser.Filter = &fileFilter;

		if (fileBrowser.exec((*local_dir).c_str()))
		{
			string package = fileBrowser.getSelectedFile()->Name;

			/* Published through the accessor, as settings.h asks of every
			   write of a text setting. */
			setSettingsText(*local_dir, fileBrowser.getCurrentDir());

			if (installFile(package))
				reloadPackages(pkg_name, selected);
		}
		return res;
	}

	// Upgrade system
	if(actionKey == "rc_red")
	{
		if (parent)
			parent->hide();

		int r = execCmd(pm_cmd[CMD_UPGRADE], CShellWindow::VERBOSE | CShellWindow::ACKNOWLEDGE_EVENT);
		install_ran = true;
		if (opkgfailure::failed(r, terminal_str))
			showError(LOCALE_OPKG_FAILURE_UPGRADE, getFailureInfo(pm_cmd[CMD_UPGRADE]));

		reloadPackages(pkg_name, selected);
		return res;
	}

	// Get package name for further processing
	std::string pkg_info = getPkgInfo(pkg_name);

	// Package install
	if (actionKey == pkg_name) // actionKey = package name
	{
		// Initialize message to choose required action.
		CMsgBox msgBox(pkg_info.c_str(), pkg_name.c_str());
		msgBox.setDefaultResult(CMsgBox::mbrBack);

		// We use properties of buttons and
		// create custom alias text for buttons. This saves us unnecessary message text.
		if (!pkg_map[pkg_name].installed)
		{
			// allow install
			msgBox.setShowedButtons(CMsgBox::mbYes | CMsgBox::mbBack);
			msgBox.setButtonText(CMsgBox::mbYes, LOCALE_OPKG_BUTTON_INSTALL);
		}
		else
		{
			std::string section = pkg_map[pkg_name].section;
			/* Plugins and optional packages can be removed; in expert mode,
			   as long as opkg's records can be read, every package that
			   takes away nothing the box needs. */
			bool removable = section == "neutrino-plugin" || section == "optional";
			if (expert_mode)
			{
				const unique_ptr<opkgsystem::System> system = readSystem();
				if (system)
					removable = system->neededLost(vector<string>(1, pkg_name)).empty();
			}
			/* Only a package opkg can fetch again can be installed again:
			   one that is in no feed any more, or the image itself, has
			   no package file. A feed that has an update need not have the
			   installed version any more. */
			const bool update = pkg_map[pkg_name].has_update;
			const bool reinstallable = !pkg_map[pkg_name].filename.empty();

			int buttons = CMsgBox::mbBack;
			if (update || reinstallable)
				buttons |= CMsgBox::mbYes;
			if (removable)
				buttons |= CMsgBox::mbNo;
			msgBox.setShowedButtons(buttons);
			if (removable)
				msgBox.setButtonText(CMsgBox::mbNo, LOCALE_OPKG_BUTTON_UNINSTALL);
			if (update)
				msgBox.setButtonText(CMsgBox::mbYes, LOCALE_OPKG_BUTTON_UPDATE);
			else if (reinstallable)
				msgBox.setButtonText(CMsgBox::mbYes, LOCALE_OPKG_BUTTON_REINSTALL);
		}

		// Show and execute message handler.
		msgBox.paint();
		res = msgBox.exec();
		msgBox.hide();

		// Deposit message result.
		int msg_result = msgBox.getResult();

		// Evaluate return value of the message.
		if (msg_result == CMsgBox::mbrBack)
			// User has chosen cancel, so we must exit here.
			return res;

		// User has chosen 'yes' (alias: install)
		if (msg_result == CMsgBox::mbrYes && !pkg_map[pkg_name].installed)
		{
			map<string, struct pkg>::iterator it = pkg_map.find(actionKey);
			if (it != pkg_map.end())
			{
				if (parent)
					parent->hide();

				/* The plugins that go with the package come along, and a
				   plugin brings the package it goes with: opkg leaves out
				   what a package only recommends. Named in the command,
				   each counts as requested and stays when another is
				   removed. */
				opkgcompanions::Lookup lookup = [this](const std::string &name, opkgcompanions::Package &package)
				{
					map<string, struct pkg>::const_iterator p = pkg_map.find(name);
					if (p == pkg_map.end())
						return false;
					package.section = p->second.section;
					package.depends = p->second.depends;
					package.recommends = p->second.recommends;
					package.version = p->second.version;
					package.feed_version = p->second.feed_version;
					package.installed = p->second.installed;
					package.half_installed = p->second.status.find("half-installed") != std::string::npos;
					return true;
				};
				const opkgcompanions::Companions along = opkgcompanions::installAlong(actionKey, lookup);
				installPackage(actionKey, along.again ? "--force-reinstall" : "", along);
			}
		}
		else if (msg_result == CMsgBox::mbrYes || msg_result == CMsgBox::mbrNo)
		{
			// User has chosen 'no' (alias: uninstall)
			if (msg_result == CMsgBox::mbrNo)
			{
				// reading the dependents takes several opkg runs
				loadBox->setMsgText(LOCALE_OPKG_MESSAGEBOX_PLEASE_WAIT);
				loadBox->paint();
				opkgcompanions::Removal removal = getRemoval(pkg_name);
				loadBox->hide();

				bool confirmed = false;
				while (!removal.refused() && askRemoval(pkg_name, removal))
				{
					/* opkg itself refuses when a package that needs this one
					   came in meanwhile, but not what the box needs by now. */
					if (!removal.forced())
					{
						const unique_ptr<opkgsystem::System> system = readSystem();
						if (system)
							removal.needed = system->neededLost(vector<string>(1, pkg_name));
						confirmed = !removal.refused();
						break;
					}

					// a package that needs one of them may have been installed while the question was open
					loadBox->paint();
					opkgcompanions::Removal now = getRemoval(pkg_name);
					loadBox->hide();
					confirmed = now.sameQuestion(removal);
					removal = now;
					if (confirmed || removal.refused())
						break;
					// the question would name other packages now: ask again with them
				}

				if (removal.refused())
				{
					// name the packages that need this one, as opkg would refuse, else those the box would lack
					const bool required = !removal.blocking.empty();
					ShowMsg(LOCALE_OPKG_TITLE,
						fillIn(required ? LOCALE_OPKG_MESSAGEBOX_REMOVE_REQUIRED : LOCALE_OPKG_MESSAGEBOX_REMOVE_NEEDED,
							{ pkg_name, joinNames(required ? removal.blocking : removal.needed) }),
						CMsgBox::mbrBack, CMsgBox::mbBack, NEUTRINO_ICON_INFO);
				}
				else if (confirmed)
				{
					if (parent)
						parent->hide();

					std::string opts = removal.forced() ? "--force-depends " : "";
					for (size_t i = removal.plugins.size(); i > 0; i--)
						opts += shellWord(removal.plugins[i - 1]) + " ";
					/* --autoremove takes along what the package alone needed,
					   but only one step deep; the image's opkg-autoremove
					   goes on until nothing unneeded is left. It runs whatever
					   opkg's exit status: opkg ends with 255 after a complete
					   removal when the package names one that is not installed,
					   as a recommendation or an alternative. It stays out when
					   it would take a package the box needs, whatever is
					   removed here. Nothing is taken along when opkg's records
					   do not tell what that would be, or when it is no longer
					   what the question named or a package the box needs is
					   among it. */
					vector<string> removed = removal.plugins;
					removed.push_back(pkg_name);
					const unique_ptr<opkgsystem::System> system = readSystem();
					const bool along = system && system->takenAlong(removed).empty()
						&& system->unneededAfter(removed) == removal.along;
					std::string cmd = (along ? pm_cmd[CMD_REMOVE] : OPKG OPKG_CONFIG_OPTIONS " remove ") + opts + shellWord(pkg_name);
					if (along && access(OPKG_AUTOREMOVE, X_OK) == 0 && !system->hasUnneeded())
						cmd += "; " OPKG_AUTOREMOVE;
					execCmd(cmd, CShellWindow::VERBOSE | CShellWindow::ACKNOWLEDGE_EVENT | CShellWindow::ACKNOWLEDGE);
				}
			}

			if (msg_result == CMsgBox::mbrYes && pkg_map[pkg_name].has_update)
			{
				if (parent)
					parent->hide();

				installPackage(actionKey);
			}
			// If user wants to reinstall, set force parameter
			else if (msg_result == CMsgBox::mbrYes)
			{
				// Init warn message
				char l[200];
				snprintf(l, sizeof(l), g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_REINSTALL), actionKey.c_str());
				l[sizeof(l) - 1] = 0;
				if (ShowMsg(LOCALE_OPKG_TITLE, l, CMsgBox::mbrCancel, CMsgBox::mbYes | CMsgBox::mbCancel) == CMsgBox::mbrCancel)
					return res;

				// Re-install package
				installPackage(actionKey, "--force-reinstall");
			}

		}

		reloadPackages(pkg_name, selected);
		return res;
	}

	if (actionKey == "rc_blue")
	{
		// Show message while update
		loadBox->setMsgText(LOCALE_OPKG_UPDATE_CHECK);
		loadBox->paint();

		doUpdate(true);

		reloadPackages(pkg_name, selected);
		return res;
	}

	return res;
}

static const struct button_label COPKGManagerFooterButtons[] =
{
	{ NEUTRINO_ICON_BUTTON_RED,	LOCALE_OPKG_UPGRADE },
	{ NEUTRINO_ICON_BUTTON_GREEN,	LOCALE_OPKG_INSTALL_LOCAL_PACKAGE },
	{ NEUTRINO_ICON_BUTTON_YELLOW,	LOCALE_OPKG_BUTTON_EXPERT_ON },
	{ NEUTRINO_ICON_BUTTON_BLUE,	LOCALE_OPKG_BUTTON_UPDATE_CHECK }
};
size_t  COPKGManagerFooterButtonCount = sizeof(COPKGManagerFooterButtons)/sizeof(COPKGManagerFooterButtons[0]);

static const struct button_label COPKGManagerFooterButtonsExpert[] =
{
	{ NEUTRINO_ICON_BUTTON_RED,	LOCALE_OPKG_UPGRADE },
	{ NEUTRINO_ICON_BUTTON_GREEN,	LOCALE_OPKG_INSTALL_LOCAL_PACKAGE },
	{ NEUTRINO_ICON_BUTTON_YELLOW,	LOCALE_OPKG_BUTTON_EXPERT_OFF },
	{ NEUTRINO_ICON_BUTTON_BLUE,	LOCALE_OPKG_BUTTON_UPDATE_CHECK }
};
size_t  COPKGManagerFooterButtonCountExpert = sizeof(COPKGManagerFooterButtonsExpert)/sizeof(COPKGManagerFooterButtonsExpert[0]);

void COPKGManager::initPackagePatternLists()
{
	v_bad_pattern.clear();
	v_bad_pattern = getBadPackagePatternList();
	v_good_pattern.clear();
	v_good_pattern = getGoodPackagePatternList();
}

vector<string> COPKGManager::getBadPackagePatternList()
{
	return COPKGManager::getPackagePatternList(OPKG_BAD_LIST);
}

vector<string> COPKGManager::getGoodPackagePatternList()
{
	return COPKGManager::getPackagePatternList(OPKG_GOOD_LIST);
}

vector<string> COPKGManager::getPackagePatternList(opkg_pattern_list_t type)
{
	vector<string> v_ret;
	std::string list_file = OPKG_BAD_PATTERN_LIST_FILE;

	if (type == OPKG_GOOD_LIST)
		list_file = OPKG_GOOD_PATTERN_LIST_FILE;

	ifstream in (list_file, ios::in);
	if (!in)
	{
		dprintf(DEBUG_NORMAL,  "[COPKGManager] [%s - %d] can't open %s, %s\n", __func__, __LINE__, list_file.c_str(), strerror(errno));
		return v_ret;
	}
	string line;

	while(getline(in, line))
		v_ret.push_back(line);

	in.close();

	return v_ret;
}

bool COPKGManager::isFilteredPackage(std::string &package_name, opkg_pattern_list_t type)
{
	std::vector<std::string> v_patterns;

	if (type == OPKG_BAD_LIST)
		v_patterns = v_bad_pattern;
	else if (type == OPKG_GOOD_LIST)
		v_patterns = v_good_pattern;

	if(v_patterns.empty())
		return false;

	size_t i;
	string st = "";
	for (i = 0; i < v_patterns.size(); i++)
	{
		string p = v_patterns[i];
		if (p.empty())
			continue;

		size_t patlen = p.length() - 1;
		bool res = false;

		/* poor man's regex :-) only supported are "^" and "$" */
		if (p.substr(patlen, 1) == "$")
		{ /* match at end */
			size_t pos = package_name.rfind(p.substr(0, patlen)); /* package_name.len-patlen can be -1 == npos */
			if (pos != string::npos && pos == (package_name.length() - patlen))
				res = true;
		}
		else if (p.substr(0, 1) == "^")
		{ /* match at beginning */
			if (package_name.compare(0, patlen, p, 1, patlen) == 0)
				res = true;
		}
		else
		{ /* match everywhere */
			if (package_name.find(p) != string::npos)
				res = true;
		}
		if (res)
			st += p + " ";
	}

	if (!st.empty()){
		dprintf(DEBUG_DEBUG, "[%s] filtered '%s' pattern(s) '%s'\n", __func__, package_name.c_str(), st.c_str());
		return true;
	}

	return false;
}

bool COPKGManager::isBadPackage(std::string &package_name)
{
	return isFilteredPackage(package_name, OPKG_BAD_LIST);
}

bool COPKGManager::isGoodPackage(std::string &package_name)
{
	return isFilteredPackage(package_name, OPKG_GOOD_LIST);
}

bool COPKGManager::isPermittedPackage(std::string &package_name)
{
	bool ret = (!isBadPackage(package_name));

	if (isBadPackage(package_name) && !isGoodPackage(package_name))
		ret = false;

// 	if (isGoodPackage(package_name))
// 		ret = true;

	if (isBadPackage(package_name) && isGoodPackage(package_name))
		ret = true;


	return ret;
}

bool COPKGManager::removeInfoBarTxt()
{
	if (file_exists(INFOBAR_TXT_FILE))
	{
		//ensure remove infobar.txt with relevant content.
		std::string txt = readFile(INFOBAR_TXT_FILE);
		std::string update_text = g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_UPDATES_AVAILABLE);
		std::size_t found = txt.find(update_text);
		if (found != std::string::npos)
		{
			unlink(INFOBAR_TXT_FILE);
			return true;
		}
	}
	return false;
}

void COPKGManager::initUpdateMessage()
{
	std::string update_count = to_string(num_updates) + " ";
	std::string update_text = g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_UPDATES_AVAILABLE);
	std::string update_msg = update_count + update_text;

	dprintf(DEBUG_NORMAL,"\033[32m[COPKGManager] [%s - %d] %s...\033[0m\n", __func__, __LINE__, update_msg.c_str());

	fstream f;
	f.open(INFOBAR_TXT_FILE, ios::out);
	f << update_msg << endl;
	f.close();
}


void COPKGManager::setUpdateCheckResult()
{
	/* Without a check, or with half an answer from opkg, it is not known
	   whether there are updates: the notice stays as it is. */
	if (checkUpdates())
		setUpdateNotice();
}

void COPKGManager::setUpdateNotice()
{
	/* One lock for all objects: the update check has its own, in a thread of
	   its own, and the file and the line are to come from the same count. No
	   window under it: that could run the end of the program, which waits for
	   the update check. */
	static std::mutex notice_mutex;
	std::lock_guard<std::mutex> g(notice_mutex);

	handleUpdateFlagFile();

	if (num_updates)
		initUpdateMessage();
	else
		removeInfoBarTxt();
}


void COPKGManager::handleUpdateFlagFile()
{
	if (file_exists(HAS_PKG_UPDATE_FLAGFILE))
		unlink(HAS_PKG_UPDATE_FLAGFILE);

	if (num_updates)
	{
		fstream f;
		f.open(HAS_PKG_UPDATE_FLAGFILE, ios::out);
		f << num_updates << endl;
		f.close();
	}
}

int COPKGManager::getNumUpdates()
{
	return num_updates;
}

/* Whether a running opkg holds its lock. opkg takes it with lockf() and
   removes the file when it is done; one that was killed or crashed leaves
   the file behind, but its lock ended with the process. The file alone
   used to count as taken, and kept the update check from running again
   until a reboot emptied /run. A file that cannot be asked still counts
   as taken. */
static bool opkgLockHeld()
{
	int fd = open(OPKG_LOCK_FILE, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return errno != ENOENT;

	struct flock fl = {};
	fl.l_type = F_WRLCK;
	fl.l_whence = SEEK_SET;
	bool held = true;
	if (fcntl(fd, F_GETLK, &fl) == 0)
		held = (fl.l_type != F_UNLCK);
	close(fd);
	return held;
}

bool COPKGManager::checkUpdates()
{
	if (!hasOpkgSupport() || opkgLockHeld())
		return false;

	// Updating available package lists from configured feeds
	doUpdate(false); // without message

	// Grab package list data into pkg_map
	return pullPkgData();
}

void COPKGManager::reloadPackages(const std::string &pkg_name, int selected)
{
	loadBox->setMsgText(LOCALE_OPKG_UPDATE_READING_LISTS);
	loadBox->paint();

	if (pullPkgData())
		setUpdateNotice();
	updateMenu();
	setCursor(pkg_name, selected);

	loadBox->hide();

	/* Not every caller has taken the menu off the screen. It is painted
	   over itself then, and a shorter list would leave parts of the longer
	   one around it. */
	menu->hide();
}

void COPKGManager::doUpdate(bool show_error)
{
	const int r = execCmd(pm_cmd[CMD_UPDATE], CShellWindow::QUIET);

	if (opkgfailure::failed(r, terminal_str))
	{
		if (show_error)
		{
			if (loadBox) // only the menu makes it
				loadBox->hide();
			/* no window has shown the output, and only its errors name
			   the feeds that failed */
			const opkgfailure::Reason why = opkgfailure::reason(terminal_str);
			const bool storage = why == opkgfailure::NO_SPACE || why == opkgfailure::NOT_SAVED;
			showError(LOCALE_OPKG_FAILURE_UPDATE, storage ? getFailureInfo() : opkgfailure::errors(terminal_str));
		}
		return;
	}

	initPackagePatternLists();
}

void COPKGManager::readPackages()
{
	if (packages_read)
		return;

	packages.clear();
	for (map<string, struct pkg>::iterator it = pkg_map.begin(); it != pkg_map.end(); ++it)
	{
		// the pattern lists say what to hide, but not a package with an update
		if (!isPermittedPackage(it->second.name) && !it->second.upgradable)
			continue;

		opkgcategories::Package package;
		package.name = it->second.name;
		package.section = it->second.section;
		package.description = it->second.desc;
		package.installed = it->second.installed;
		package.upgradable = it->second.upgradable;
		packages.push_back(package);
	}
	packages_read = true;
}

std::string COPKGManager::getCategoryName(const std::string &category)
{
	const opkgcategories::Known *known = opkgcategories::known(category);
	if (known)
		return g_Locale->getText(known->name);

	// a section of the package lists goes by the name of its first part
	std::string name = category;
	if (!name.empty() && name[0] >= 'a' && name[0] <= 'z')
		name[0] -= 'a' - 'A';
	return name;
}

std::string COPKGManager::getViewName(const opkgcategories::View &v) const
{
	if (v.kind == opkgcategories::View::ALL && !search.empty())
		return g_Locale->getText(LOCALE_OPKG_SEARCH_ALL_HITS);

	for (size_t i = 0; i < package_states_count; i++)
		if (v.kind == package_states[i].kind)
			return g_Locale->getText(package_states[i].name);
	return getCategoryName(v.category);
}

std::string COPKGManager::getCategoryHint(const opkgcategories::Category &category)
{
	const opkgcategories::Known *known = opkgcategories::known(category.id);
	std::string hint = g_Locale->getText(known ? known->hint : LOCALE_MENU_HINT_OPKG_CATEGORY_UNKNOWN);

	hint += string(". ") + g_Locale->getText(LOCALE_OPKG_CATEGORY_INSTALLED) + ": ";
	hint += to_string(category.installed) + "/" + to_string(category.packages) + ".";

	for (size_t i = 0; i < category.examples.size(); i++)
	{
		hint += i ? ", " : string(" ") + g_Locale->getText(LOCALE_OPKG_CATEGORY_EXAMPLES) + ": ";
		hint += category.examples[i];
	}
	return hint;
}

int COPKGManager::chooseView()
{
	const opkgcategories::Packages listed = getListedPackages();
	std::vector<opkgcategories::Category> categories = opkgcategories::categories(listed);
	const opkgcategories::View current = opkgcategories::usable(getChosenView(), categories);

	// by name, as the user reads them, and what is left over last
	std::sort(categories.begin(), categories.end(),
		[](const opkgcategories::Category &a, const opkgcategories::Category &b)
		{
			const bool a_other = a.id == opkgcategories::kOther;
			const bool b_other = b.id == opkgcategories::kOther;
			if (a_other != b_other)
				return b_other;
			return strcasecmp(getCategoryName(a.id).c_str(), getCategoryName(b.id).c_str()) < 0;
		});

	int selected = -1;
	CMenuSelectorTarget selector(&selected);
	std::vector<opkgcategories::View> views;

	CMenuWidget chooser(LOCALE_SERVICEMENU_UPDATE, NEUTRINO_ICON_UPDATE, width);
	chooser.addIntroItems(LOCALE_OPKG_CATEGORY_CHOOSE);

	auto add = [&](const opkgcategories::View &v, size_t count, const char *icon, const std::string &hint)
	{
		const bool is_current = (v == current);
		CMenuForwarder *mf = new CMenuForwarder(withCount(getViewName(v), count), count > 0 || is_current, NULL, &selector, to_string(views.size()).c_str());
		mf->setItemButton(NEUTRINO_ICON_BUTTON_OKAY, true);
		mf->setHint(icon, hint);
		mf->setInfoIconRight(is_current ? NEUTRINO_ICON_MARKER_DIALOG_OK : NULL);
		chooser.addItem(mf, is_current);
		views.push_back(v);
	};

	for (size_t i = 0; i < package_states_count; i++)
	{
		const opkgcategories::View v(package_states[i].kind);
		const bool all_hits = v.kind == opkgcategories::View::ALL && !search.empty();
		add(v, opkgcategories::select(listed, v).size(), package_states[i].icon,
			g_Locale->getText(all_hits ? LOCALE_MENU_HINT_OPKG_CATEGORY_ALL_HITS : package_states[i].hint));
	}

	if (!categories.empty())
		chooser.addItem(GenericMenuSeparatorLine);

	for (size_t i = 0; i < categories.size(); i++)
	{
		const opkgcategories::Known *known = opkgcategories::known(categories[i].id);
		add(opkgcategories::View(opkgcategories::View::CATEGORY, categories[i].id), categories[i].packages,
			known ? known->icon : NEUTRINO_ICON_HINT_DEFAULT, getCategoryHint(categories[i]));
	}

	int res = chooser.exec(NULL, "");
	chooser.hide();

	if (selected < 0)
		return res;

	if (search.empty())
	{
		view = views[selected];
		setSettingsText(g_settings.opkg_category, opkgcategories::toSetting(view));
	}
	else
		search_view = views[selected];

	updateMenu();
	setCursor(std::string(), first_row);
	return res;
}

bool COPKGManager::hasHits(const std::string &text, std::string &reason)
{
	if (!opkgcategories::search(packages, text).empty())
		return true;

	reason = g_Locale->getText(LOCALE_OPKG_SEARCH_NOTHING_FOUND);
	return false;
}

int COPKGManager::startSearch(const std::string &row, int position)
{
	std::string text = search;
	CPackageSearchInput input(&text);
	input.setValidator(sigc::mem_fun(*this, &COPKGManager::hasHits));
	int res = input.exec(NULL, "");
	input.hide();

	if (!input.wasSaved())
		return res;

	const bool searching = !search.empty();
	text = trim(text);
	if (text.empty())
	{
		// nothing to search for: that ends a search, too
		if (searching)
			endSearch();
		return res;
	}

	if (!searching)
	{
		row_before_search = row;
		position_before_search = position;
	}
	search = text;
	search_view = opkgcategories::View();

	updateMenu();
	setCursor(std::string(), first_row);
	return res;
}

void COPKGManager::endSearch()
{
	search.clear();
	search_view = opkgcategories::View();

	updateMenu();
	setCursor(row_before_search, position_before_search);
}

void COPKGManager::setCursor(const std::string &name, int position)
{
	const std::vector<CMenuItem*> &items = menu->getItems();
	const int count = items.size();

	for (int i = 0; i < count; i++)
	{
		if (items[i]->isSelectable() && name == items[i]->getName())
		{
			menu->setSelected(i);
			return;
		}
	}

	position = std::max(0, std::min(position, count - 1));
	int row = position;
	while (row < count && !items[row]->isSelectable())
		row++;
	if (row == count)
	{
		row = position;
		while (row >= 0 && !items[row]->isSelectable())
			row--;
	}
	menu->setSelected(row);
}

void COPKGManager::updateMenu()
{
	// Reset widget, we need a clean list
	if (!menu->getItems().empty())
		menu->resetWidget(true);

	// The packages to show. A category that is not offered at the moment, because no package is in it
	// or because all of them are, stays chosen, but shows them all.
	readPackages();
	const opkgcategories::Packages listed = getListedPackages();
	const opkgcategories::View shown_view = opkgcategories::usable(getChosenView(), opkgcategories::categories(listed));
	const opkgcategories::Packages shown = opkgcategories::select(listed, shown_view);

	// Set subhead title with what the list shows and short update information
	std::string subhead_txt = !expert_mode ? g_Locale->getText(LOCALE_OPKG_TITLE) : g_Locale->getText(LOCALE_OPKG_TITLE_EXPERT_MODE);
	if (!search.empty())
	{
		subhead_txt += " - ";
		subhead_txt += g_Locale->getText(LOCALE_OPKG_SEARCH);
		subhead_txt += ": " + search;
	}
	if (shown_view != opkgcategories::View())
		subhead_txt += " - " + getViewName(shown_view);
	if (num_updates)
	{
		subhead_txt += " - ";
		subhead_txt += to_string(num_updates) + " ";
		subhead_txt += g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_UPDATES_AVAILABLE);
	}
	menu->setSubheadText(subhead_txt);

	// Set wizard mode
	menu->setWizardMode(is_wizard);

	// We need some vectors which contains intro items and forwarders with different package modes
	std::vector<CMenuItem*> v_intro_items, v_hits, v_upgradable, v_plugins_installed, v_plugins_not_installed, v_not_installed, v_installed;

	// Create forwarders for intro items. addIntroItems() is unsuited here for this plan
	// to assemble this widget, because we must work with each element individually.
	// This makes it easier to assemble the items after any menu content update.
	v_intro_items.push_back(GenericMenuSeparator);
	// the row leads on in the start wizard, but out of the hits of a search it leads back to the list
	v_intro_items.push_back(is_wizard && search.empty() ? GenericMenuNext : GenericMenuBack);

	// Rows to choose what the list shows and to search in it, if there is a list
	if (!packages.empty())
	{
		std::string option = withCount(getViewName(shown_view), shown.size());
		CMenuForwarder *mf = new CMenuForwarder(LOCALE_OPKG_CATEGORY, true, option.c_str(), this, "select_category", CRCInput::RC_1);
		mf->setHint(NEUTRINO_ICON_HINT_MANAGE_SETTINGS, search.empty() ? LOCALE_MENU_HINT_OPKG_CATEGORY : LOCALE_MENU_HINT_OPKG_CATEGORY_HITS);
		v_intro_items.push_back(mf);

		option = search.empty() ? "" : withCount(search, listed.size());
		mf = new CMenuForwarder(LOCALE_OPKG_SEARCH, true, option.c_str(), this, "search_package", CRCInput::RC_2);
		mf->setHint(NEUTRINO_ICON_HINT_SERVICE_SCAN, LOCALE_MENU_HINT_OPKG_SEARCH);
		v_intro_items.push_back(mf);

		// outside a search the packages come in groups with separators of their own
		if (shown.empty() || !search.empty())
			v_intro_items.push_back(GenericMenuSeparatorLine);
		if (shown.empty())
			v_intro_items.push_back(new CMenuForwarder(LOCALE_OPKG_CATEGORY_EMPTY, false));
	}
	first_row = v_intro_items.size();

	// Add marker for descriptive separators,
	// only one separator is required for each package section.
	bool not_installed_marked = false;
	bool install_marked = false;
	bool upgrades_marked = false;
	bool install_marked_plugin = false;
	bool not_install_marked_plugin = false;

	// Creating forwarders with package contents
	for (size_t i = 0; i < shown.size(); i++)
	{
		map<string, struct pkg>::iterator it = pkg_map.find(shown[i].name);
		if (it == pkg_map.end())
			continue;

		// Create raw forwarders
		it->second.forwarder = new CMenuForwarder(it->second.name, true, it->second.version.c_str() , this, it->second.name.c_str());

		// Modify forwarder content, we fill vectors with packages in dependence of install mode and plugin status
		if (!search.empty())
		{
			// The hits of a search stay in one list, the best ones first; the icon tells the state
			it->second.forwarder->iconName_Info_right = it->second.upgradable ? NEUTRINO_ICON_MARKER_UPDATE_AVAILABLE
				: it->second.installed ? NEUTRINO_ICON_MARKER_DIALOG_OK : NEUTRINO_ICON_MARKER_DOWNLOAD_LATER;
			v_hits.push_back(it->second.forwarder);
		}
		else if (it->second.upgradable)
		{
			// Here we fill vector v_upgradable with upgradable and permitted packages
			if (!upgrades_marked)
			{
				// Add descriptive separator
				v_upgradable.push_back(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_OPKG_SEPARATOR_UPGRADES_AVAILABLE));
				upgrades_marked = true;
			}
			// Add upgradeable packages
			it->second.forwarder->iconName_Info_right = NEUTRINO_ICON_MARKER_UPDATE_AVAILABLE;
			v_upgradable.push_back(it->second.forwarder);
		}
		else if (it->second.installed)
		{
			// Here we fill vectors  with installed and permitted packages
			if (it->second.section == "neutrino-plugin")
			{
				// Add descriptive section separator for installed plugins
				if (!install_marked_plugin)
				{
					v_plugins_installed.push_back(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_OPKG_SEPARATOR_PACKAGES_INSTALLED_PLUGINS));
					install_marked_plugin = true;
				}
				// Add installed plugin package
				v_plugins_installed.push_back(it->second.forwarder);
			}
			else
			{
				// Add descriptive section separator for other installed packages
				if (!install_marked)
				{
					v_installed.push_back(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_OPKG_SEPARATOR_PACKAGES_INSTALLED));
					install_marked = true;
				}
				// Add installed package
				v_installed.push_back(it->second.forwarder);
			}
			it->second.forwarder->iconName_Info_right = NEUTRINO_ICON_MARKER_DIALOG_OK;
		}
		else
		{
			if (it->second.section == "neutrino-plugin")
			{
				// Add descriptive section separator for available plugins
				if (!not_install_marked_plugin)
				{
					v_plugins_not_installed.push_back(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_OPKG_SEPARATOR_PACKAGES_AVAILABLE_PLUGINS));
					not_install_marked_plugin = true;
				}
				// Add available plugin package
				v_plugins_not_installed.push_back(it->second.forwarder);
			}
			else
			{
				// Add descriptive section separator for other available packages
				if (!not_installed_marked)
				{
					v_not_installed.push_back(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_OPKG_SEPARATOR_PACKAGES_AVAILABLE));
					not_installed_marked = true;
				}
				// Add available packages
				v_not_installed.push_back(it->second.forwarder);
			}
			it->second.forwarder->iconName_Info_right = NEUTRINO_ICON_MARKER_DOWNLOAD_LATER;
		}

		// Add hints with descriptions for packages
		it->second.forwarder->setHint("", it->second.desc);

		// Add package hint to forwarder description line.
		if (!it->second.hint.empty())
		{
			it->second.forwarder->setDescription(it->second.hint);
			it->second.forwarder->iconName_Info_right = NEUTRINO_ICON_MARKER_USER_BUSY;
		}
	}

	/* Assembled once, after the loop: with no package to show (opkg could
	   not read its feeds and the image itself is hidden) the loop never
	   gets here, and the menu must still have its intro items, or the
	   colour keys find no item to read a name from. */
	std::vector<CMenuItem*> v_all_items;
	v_all_items.reserve(v_intro_items.size() + v_hits.size() + v_upgradable.size()
		+ v_plugins_installed.size() + v_plugins_not_installed.size()
		+ v_installed.size() + v_not_installed.size());

	// At 1st we add intro items...
	v_all_items.insert(v_all_items.end(), v_intro_items.begin(), v_intro_items.end());

	// ... the hits of a search, or else
	v_all_items.insert(v_all_items.end(), v_hits.begin(), v_hits.end());

	// ... section upgradeable packages
	v_all_items.insert(v_all_items.end(), v_upgradable.begin(), v_upgradable.end());

	// ... section installed and available plugins
	v_all_items.insert(v_all_items.end(), v_plugins_installed.begin(), v_plugins_installed.end());
	v_all_items.insert(v_all_items.end(), v_plugins_not_installed.begin(), v_plugins_not_installed.end());

	// ... all other installed and available packages
	v_all_items.insert(v_all_items.end(), v_installed.begin(), v_installed.end());
	v_all_items.insert(v_all_items.end(), v_not_installed.begin(), v_not_installed.end());

	// Finally we move all forwarders to current menu widget
	menu->getItems() = std::move(v_all_items);

	// add footer with some buttons
	menu->addKey(CRCInput::RC_blue, this, "rc_blue");
	menu->addKey(CRCInput::RC_yellow, this, "rc_yellow");
	menu->addKey(CRCInput::RC_green, this, "rc_green");
	menu->addKey(CRCInput::RC_red, this, "rc_red");

	// the keys of the two rows, from everywhere in the list and without taking the cursor there
	menu->addKey(CRCInput::RC_1, this, "select_category");
	menu->addKey(CRCInput::RC_2, this, "search_package");

	if (expert_mode)
		menu->setFooter(COPKGManagerFooterButtonsExpert, COPKGManagerFooterButtonCountExpert);
	else
		menu->setFooter(COPKGManagerFooterButtons, COPKGManagerFooterButtonCount);
}

int COPKGManager::initMenu()
{
	install_ran = false;

	view = opkgcategories::fromSetting(g_settings.opkg_category);
	search.clear();
	search_view = opkgcategories::View();

	/* Not made in init(): the update check shows nothing, and it runs in a
	   thread of its own, where no window may be made or deleted. */
	if (!loadBox)
	{
		loadBox = new CLoaderHint(LOCALE_OPKG_UPDATE_CHECK);
		loadBox->setDelay(0); // it is hidden before it is deleted
	}
	loadBox->paint();
	setUpdateCheckResult();
	/* There is no check while another opkg holds its lock, the one of the
	   update check for example. The lists can be read all the same. */
	if (pkg_map.empty())
		pullPkgData();

	if (menu == NULL)
	{
		menu = new CMenuWidget(g_Locale->getText(LOCALE_SERVICEMENU_UPDATE), NEUTRINO_ICON_UPDATE, width, MN_WIDGET_ID_SOFTWAREUPDATE);
		updateMenu();
		menu->setSelected(1); //back-item in wizard mode next-item
	}
	else
		updateMenu(); // the package list was read again above

	loadBox->hide();

	int res = menu->exec(NULL, "");

	// Leaving the hits of a search leads back to the list
	while (!search.empty() && res != menu_return::RETURN_EXIT_ALL)
	{
		endSearch();
		res = menu->exec(NULL, "");
	}

	menu->hide();

	//handling after an installation
	string exit_action = "";
	if (install_ran)
	{
		/*
			Ask only if restart/reboot is required and user should decide what to do or not.
			NOTE: marker file should be generated by opkg package itself (eg. with preinstall scripts),
			so it's controlled by the package maintainer! It counts after an error too: opkg ends with
			one as well if just another package failed. So a package that is not installed can cause a
			question, a restart or a reboot, too.
		*/
		//restart neutrino: user decision
		if(!access( "/tmp/.restart_neutrino", F_OK)){
			int msg = ShowMsg(LOCALE_OPKG_TITLE, g_Locale->getText(LOCALE_OPKG_SUCCESS_INSTALL), CMsgBox::mbrNo,
			CMsgBox::mbYes | CMsgBox::mbNo,
			NEUTRINO_ICON_QUESTION,
			width);
			if (msg == CMsgBox::mbrYes)
				exit_action = "restart";
		}
		//restart neutrino: forced
		if (!access( "/tmp/.force_restart_neutrino", F_OK))
			exit_action = "restart";
		//reboot stb: forced
		if (!access( "/tmp/.reboot", F_OK)){
			//ShowHint("", "Reboot ...", 300, 3); //TODO
			g_RCInput->postMsg( NeutrinoMessages::REBOOT, 0);
			res = menu_return::RETURN_EXIT_ALL;
		}
	}
	/* remove the package-generated files... */
	unlink("/tmp/.restart_neutrino");
	unlink("/tmp/.force_restart_neutrino");
	unlink("/tmp/.reboot");

	delete menu;
	menu = NULL;

	if (!exit_action.empty())
		CNeutrinoApp::getInstance()->exec(NULL, exit_action);

	return res;
}

bool COPKGManager::hasOpkgSupport()
{
	if (find_executable(OPKG).empty()) {
		dprintf(DEBUG_NORMAL, "[COPKGManager] [%s - %d]" OPKG " executable not found\n", __func__, __LINE__);
		return false;
	}

	if (find_executable(SYSTEM_UPDATE).empty())
		dprintf(DEBUG_NORMAL, "[COPKGManager] [%s - %d] NOTE: " SYSTEM_UPDATE " script not found\n", __func__, __LINE__);
	else
		pm_cmd[CMD_UPGRADE] = SYSTEM_UPDATE;

#if 0
	/* If directory /var/lib/opkg resp. /opt/opkg
	   does not exist, it is created by opkg itself */
	string deps[] = {"/var/lib/opkg", /*"/bin/opkg-check-config", "/bin/update-alternatives", "/share/opkg/intercept"*/};
	for(size_t i=0; i<sizeof(deps)/sizeof(deps[0]) ;i++){
		if(access(deps[i].c_str(), R_OK) !=0) {
			dprintf(DEBUG_NORMAL,  "[COPKGManager] [%s - %d] %s not found\n", __func__, __LINE__, deps[i].c_str());
			return false;
		}
	}
#endif
	return true;
}

bool COPKGManager::pullPkgData()
{
	dprintf(DEBUG_NORMAL, "[COPKGManager] [%s - %d] current package entries = [%zu]\n", __func__, __LINE__, pkg_map.size());

	/* Start from what opkg tells now: a package removed meanwhile, e.g.
	   with opkg on the console, must not stay in the list, and the
	   pattern lists may have changed too. The menu items hold copies of
	   names and versions, so nothing points into the old map. */
	pkg_map.clear();
	packages_read = false;
	initPackagePatternLists();

	// for better readability, we "mask" std::string::npos here
	static const size_t npos = -1;

	// Another opkg that holds its lock may be writing what is read here
	bool complete = !opkgLockHeld();

	// STEP 1: Create a pkg map with all permitted package names
	if (execCmd(pm_cmd[CMD_INFO], CShellWindow::QUIET) != 0)
		complete = false;
	// once the program ends, the output may break off anywhere
	if (stopsignal::ending())
		return false;
	std::istringstream ss1(terminal_str);
	std::vector<std::string> v_lines;
	std::string l;

	// Temporarily read lines of terminal_str into vector
	while (std::getline(ss1, l))
		v_lines.push_back(l);

	// Iterate lines and generate package map with required details
	std::string name;
	bool skip = false;
	for (const auto &line : v_lines)
	{
		if (line.empty())
			continue;

		/* a field starts the line: "Size: " is also in "Installed-Size: " */
		auto field = [&line](const char *key) { return line.compare(0, strlen(key), key) == 0; };

		// If the line begins with "Package: ", save the package name
		if (field("Package: "))
		{
			name = line.substr(9);
			map<string, struct pkg>::const_iterator known = pkg_map.find(name);
			/* opkg lists each version of a package that it knows. The
			   one on the box comes last, or in the place of a feed's
			   if that is the same version. It is the one to show, so
			   those of other feeds behind it are left out. */
			skip = known != pkg_map.end() && known->second.status.find(" not-installed") == npos;
			if (skip)
				continue;
			/* If no feed has the installed version, its record has
			   neither Section nor Description, so it starts with those
			   of the one before. */
			const std::string section = known != pkg_map.end() ? known->second.section : std::string();
			const std::string desc = known != pkg_map.end() ? known->second.desc : std::string();
			const std::string feed_version = known != pkg_map.end() ? known->second.feed_version : std::string();
			// Add a new package to the map
			pkg_map[name] = pkg(name);
			pkg_map[name].installed = false;
			pkg_map[name].upgradable = false;
			pkg_map[name].section = section;
			pkg_map[name].desc = desc;
			pkg_map[name].feed_version = feed_version;
		}
		else if (skip)
			continue;
		// Add details to pkg_map
		else if (field("Version: "))
			pkg_map[name].version = line.substr(9);
		else if (field("Description: "))
			pkg_map[name].desc = line.substr(13);
		else if (field("Section: "))
			pkg_map[name].section = line.substr(9);
		else if (field("Priority: "))
			pkg_map[name].priority = line.substr(10);
		else if (field("Depends: "))
			pkg_map[name].depends = line.substr(9);
		else if (field("Recommends: "))
			pkg_map[name].recommends = line.substr(12);
		else if (field("Status: "))
			pkg_map[name].status = line.substr(8);
		else if (field("Architecture: "))
			pkg_map[name].architecture = line.substr(14);
		else if (field("Maintainer: "))
			pkg_map[name].maintainer = line.substr(12);
		else if (field("MD5Sum: "))
			pkg_map[name].md5sum = line.substr(8);
		else if (field("Size: "))
			pkg_map[name].size = line.substr(6);
		else if (field("Filename: "))
		{
			// it comes only with a version that a feed has
			pkg_map[name].filename = line.substr(10);
			pkg_map[name].feed_version = pkg_map[name].version;
		}
		else if (field("Source: "))
			pkg_map[name].source = line.substr(8);
		else if (field("Homepage: "))
			pkg_map[name].homepage = line.substr(10);
		else if (field("License: "))
			pkg_map[name].license = line.substr(9);
		else if (field("Installed-Size: "))
			pkg_map[name].installed_size = line.substr(16);
		/* only an installed package has an Installed-Time; a feed has
		   the Installed-Size of each package, installed or not */
		else if (field("Installed-Time: "))
		{
			pkg_map[name].installed = true;
			pkg_map[name].installed_time = line.substr(16);
			/* Save version info for neutrino into file, for usage in other
			   classes. The Version stands further up in the same record. */
			if (name == "neutrino-mp" || name == "neutrino" || name == PACKAGE || name == PACKAGE_NAME || name == PACKAGE_TARNAME)
			{
				std::ofstream outfile("/tmp/.neutrino.version");
				outfile << pkg_map[name].version;
				outfile.close();
			}
		}

	}
	v_lines.clear();

	// STEP 2: Mark all upgradable packages, opkg names one in each line
	if (execCmd(pm_cmd[CMD_LIST_UPGRADEABLE], CShellWindow::QUIET) != 0 || opkgLockHeld())
		complete = false;
	std::istringstream ss2(terminal_str);

	// reset num_updates
	num_updates = 0;

	// Parse package name and possible hint and set upgrade flag with possibly deviating version information.
	while (std::getline(ss2, l))
	{
		if (l.empty())
			continue;

		string s(l);

		// Extract package name, we must ensure to get a clean package name from possible text around it.
		s = str_replace("Not selecting", "", s);
		s = str_replace("as installing it would break existing dependencies.", "", s);
		s = trim(s, " ");

		// Cache package name with included version text
		string s1 = s;

		// Parse pure package name
		size_t pos1 = s.find(" ");
		if (pos1 != npos)
			s = s.substr(0, pos1);

		map<string, struct pkg>::iterator it = pkg_map.find(s);
		if (it == pkg_map.end())
			continue;

		// Set upgrade tag
		it->second.upgradable = true;

		/* "<name> - <installed version> - <version in a feed>" is an update.
		   Any other line names a version that opkg passes over. */
		size_t dash = l.find(" - ");
		if (dash != npos && l.find(" - ", dash + 3) != npos)
			it->second.has_update = true;

		// Set version
		// First we must normalize version string ...
		s1 = trim(s1, " ");
		s1 = str_replace(" - ", " to ", s1, s1.find(" - ")+3);
		s1 = str_replace(" - ", " ", s1);

		// ... then set version string to map
		size_t pos2 = s1.find(' ');
		if (pos2 != npos)
			it->second.version = s1.substr(pos2 + 1);

		// Catch possible hint(s).
		size_t pos0 = l.find("installing it would break existing dependencies");
		if (pos0 != npos)
			it->second.hint = l;

		// Count up num_updates
		num_updates++;
	}

	return complete;
}

string COPKGManager::getPkgInfo(const string &pkg_name, const std::string &pkg_key)
{
	auto it = pkg_map.find(pkg_name);

	if (it == pkg_map.end())
		return "";

	const pkg &p = it->second;
	string ret;

	if (!p.version.empty())
		if (pkg_key.empty() || pkg_key == "Version")
			ret += "Version: " + p.version + '\n';

	if (!p.desc.empty())
		if (pkg_key.empty() || pkg_key == "Description")
			ret += "Description: " + p.desc + '\n';

	if (!p.section.empty())
		if (pkg_key.empty() || pkg_key == "Section")
			ret += "Section: " + p.section + '\n';

	if (!p.priority.empty())
		if (pkg_key.empty() || pkg_key == "Priority")
			ret += "Priority: " + p.priority + '\n';

	if (!p.recommends.empty())
		if (pkg_key.empty() || pkg_key == "Recommends")
			ret += "Recommends: " + p.recommends + '\n';

	if (!p.status.empty())
		if (pkg_key.empty() || pkg_key == "Status")
			ret += "Status: " + p.status + '\n';

	if (!p.architecture.empty())
		if (pkg_key.empty() || pkg_key == "Architecture")
			ret += "Architecture: " + p.architecture + '\n';

	if (!p.maintainer.empty())
		if (pkg_key.empty() || pkg_key == "Maintainer")
			ret += "Maintainer: " + p.maintainer + '\n';

	if (!p.md5sum.empty())
		if (pkg_key.empty() || pkg_key == "MD5Sum")
			ret += "Checksum (md5): " + p.md5sum + '\n';

	if (!p.size.empty())
		if (pkg_key.empty() || pkg_key == "Size")
			ret += "Size: " + p.size + '\n';

	if (!p.installed_size.empty())
		if (pkg_key.empty() || pkg_key == "Installed-Size")
			ret += "Installed-Size: " + p.installed_size + '\n';

	if (!p.filename.empty())
		if (pkg_key.empty() || pkg_key == "Filename")
			ret += "Packagefile: " + p.filename + '\n';

	if (!p.source.empty())
		if (pkg_key.empty() || pkg_key == "Source")
			ret += "Sourcefile: " + p.source + '\n';

	if (!p.homepage.empty())
		if (pkg_key.empty() || pkg_key == "Hompage")
			ret += "Hompage: " + p.homepage + '\n';

	if (!p.license.empty())
		if (pkg_key.empty() || pkg_key == "License")
			ret += "License: " + p.license + '\n';

	if (!p.hint.empty())
		if (pkg_key.empty() || pkg_key == "Hint")
			ret += "\nNote: \n" + p.hint + '\n';

	return ret;
}

// Returns the value of a field in a package record as 'opkg status' prints it, with its continuation lines.
static string getControlField(const string &record, const string &field)
{
	const string key = field + ":";
	string value;
	bool found = false;
	istringstream ss(record);
	string line;

	while (getline(ss, line))
	{
		if (!found)
		{
			if (line.compare(0, key.size(), key) == 0)
			{
				value = line.substr(key.size());
				found = true;
			}
		}
		else if (!line.empty() && (line[0] == ' ' || line[0] == '\t'))
			value += line;
		else
			break;
	}
	return value;
}

// Adds the package names of a dependency list like "a (>= 1), b | c" to names.
static void addPkgNames(const string &list, vector<string> &names)
{
	string name;
	bool in_version = false;

	for (size_t i = 0; i <= list.size(); i++)
	{
		const char c = i < list.size() ? list[i] : ',';
		if (c == ',' || c == '|')
		{
			if (!name.empty())
				names.push_back(name);
			name.clear();
			in_version = false;
		}
		else if (c == '(')
			in_version = true;
		else if (c == ')')
			in_version = false;
		else if (!in_version && !isspace((unsigned char)c))
			name += c;
	}
}

// Tells whether a list holds a name.
static bool hasName(const vector<string> &list, const string &name)
{
	return find(list.begin(), list.end(), name) != list.end();
}

// Adds a name to a list that does not hold it yet.
static void addName(vector<string> &list, const string &name)
{
	if (!hasName(list, name))
		list.push_back(name);
}

// Returns a field of a package record without the blanks around its value.
static string getRecordValue(const string &record, const string &field)
{
	string value = getControlField(record, field);
	return trim(value);
}

// Returns the state of the package in a record, the last word of its status line.
static string getRecordState(const string &record)
{
	const string status = getRecordValue(record, "Status");
	return status.substr(status.rfind(' ') + 1);
}

// Splits the output of 'opkg status' into the records of the packages.
static void splitRecords(const string &output, vector<string> &records)
{
	istringstream ss(output);
	string line;

	while (getline(ss, line))
	{
		if (line.compare(0, 8, "Package:") == 0)
			records.push_back(string());
		if (!records.empty())
			records.back() += line + '\n';
	}
}

// Runs a command and hands back all it wrote to its standard output. Returns its exit status, or -1 if it
// did not run to its end or its output could not be read. Once the program ends, no command is started any
// more, and the answer is -1.
static int readCommand(const string &cmd, string &output)
{
	output.clear();
	if (stopsignal::ending())
		return -1;

	pid_t pid = 0;
	FILE *p = my_popen(pid, cmd.c_str(), "r");
	if (!p)
		return -1;

	char *buf = NULL;
	size_t n = 0;
	while (::getline(&buf, &n, p) >= 0)
		output += buf;
	free(buf);
	const bool read_error = ferror(p);
	fclose(p);

	int status = 0;
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || read_error)
		return -1;
	return WEXITSTATUS(status);
}

// Reads opkg's records and whether wireless is on, which tell the packages the box needs. Returns a null
// pointer if the records are not complete.
static unique_ptr<opkgsystem::System> readSystem()
{
	const char *status_file = getenv("OPKG_STATUS_FILE");
	const string path = status_file && *status_file ? status_file : OPKG_STATUS_FILE;
	ifstream file(path.c_str());
	ostringstream text;
	text << file.rdbuf();
	vector<opkgsystem::Package> installed;
	unique_ptr<opkgsystem::System> system;
	if (file.good() && opkgsystem::readStatus(text.str(), installed))
	{
		opkgsystem::readFileLists(path.substr(0, path.rfind('/') + 1) + "info", installed);
		system.reset(new opkgsystem::System(installed, opkgsystem::readWireless()));
	}
	return system;
}

// Collects the packages opkg lists as dependents when it refuses to remove a package. Tells whether the
// refusal is complete: it is about this package, and the sentence that closes the list has arrived.
static bool getDependentsFromOutput(const string &output, const string &pkg_name, vector<string> &dependents)
{
	const string marker = "print_dependents_warning:";
	const string head = "Package " + pkg_name + " is depended upon by packages:";
	const string tail = "These might cease to work if package " + pkg_name + " is removed.";
	bool listing = false;
	bool complete = false;
	istringstream ss(output);
	string line;

	while (getline(ss, line))
	{
		size_t pos = line.find(marker);
		if (pos != string::npos)
			line.erase(0, pos + marker.size());
		line = trim(line);

		if (line == head)
			listing = true;
		else if (listing && !line.empty())
		{
			// one name per line, then the closing sentence
			if (line.find(' ') != string::npos)
			{
				complete = complete || line == tail;
				listing = false;
			}
			else
				addName(dependents, line);
		}
	}
	return complete;
}

opkgcompanions::Dependents COPKGManager::getRemovalDependents(const string &pkg_name)
{
	opkgcompanions::Dependents ret;

	// The answers of opkg are read through a pipe: the lines arrive as opkg wrote them, and what the
	// last command in the window left as output and error state of this object stays as it is.
	string output;

	// A dry run makes opkg name the installed packages it takes for dependents. Only a complete refusal
	// counts, ended with the status opkg gives a failed command: after anything else opkg removes the
	// package as it is or says itself why it does not.
	vector<string> dependents;
	const int refused = readCommand(pm_cmd[CMD_REMOVE] + "--noaction " + shellWord(pkg_name) + " 2>&1", output);
	// opkg could not be asked: it did not end as opkg ends, could not take its lock, or its answer could
	// not be read
	if ((refused != 0 && refused != 255) || output.find("failed to capture privilege lock") != string::npos)
	{
		ret.known = false;
		return ret;
	}
	if (!getDependentsFromOutput(output, pkg_name, dependents) || refused != 255)
		return ret;

	// The records of all packages tell which of them need the package and which only recommend it. They
	// include the packages opkg counts as dependents without naming them: unpacked, but not yet configured.
	vector<string> records;
	bool complete = readCommand(pm_cmd[CMD_STATUS], output) == 0;
	splitRecords(output, records);

	// a dependent may name the package by something it provides
	vector<string> names;
	names.push_back(pkg_name);

	// The records can be relied on if each has a name and its status line, which follows the dependency
	// fields, and the package itself has one record that says it is installed.
	set<string> seen, ambiguous;
	int own_records = 0;
	for (size_t i = 0; i < records.size(); i++)
	{
		const string name = getRecordValue(records[i], "Package");
		const string state = getRecordState(records[i]);
		complete = complete && !name.empty() && !state.empty();
		if (!seen.insert(name).second)
			ambiguous.insert(name);
		if (name == pkg_name)
		{
			own_records++;
			complete = complete && state == "installed";
			addPkgNames(getControlField(records[i], "Provides"), names);
		}
	}
	complete = complete && own_records == 1;

	vector<string> needing, recommenders;
	for (size_t i = 0; complete && i < records.size(); i++)
	{
		// opkg counts a package as a dependent while it is installed or unpacked
		const string name = getRecordValue(records[i], "Package");
		const string state = getRecordState(records[i]);
		if (name == pkg_name || (state != "installed" && state != "unpacked"))
			continue;

		vector<string> needed, recommended;
		addPkgNames(getControlField(records[i], "Depends"), needed);
		addPkgNames(getControlField(records[i], "Recommends"), recommended);
		for (size_t n = 0; n < names.size(); n++)
		{
			if (hasName(needed, names[n]))
				addName(needing, name);
			if (hasName(recommended, names[n]))
				addName(recommenders, name);
		}
	}

	// first the dependents in the order opkg names them, then those it only counts
	for (size_t i = 0; i < needing.size(); i++)
		addName(dependents, needing[i]);
	for (size_t i = 0; i < recommenders.size(); i++)
		addName(dependents, recommenders[i]);

	for (size_t i = 0; i < dependents.size(); i++)
	{
		// A dependent only recommends the package if its one record says so and does not say it needs the
		// package. A dependent with several records counts as needing it, and so does one opkg names without
		// such a record, as with a pre-dependency, which the records do not show. For the same reason a
		// package that names this one under both Pre-Depends and Recommends passes as recommending it.
		const bool recommends = hasName(recommenders, dependents[i]) && !hasName(needing, dependents[i])
			&& ambiguous.find(dependents[i]) == ambiguous.end();
		(recommends ? ret.recommending : ret.required).push_back(dependents[i]);
	}
	return ret;
}

opkgcompanions::Removal COPKGManager::getRemoval(const string &pkg_name)
{
	const unique_ptr<opkgsystem::System> system = readSystem();
	opkgcompanions::Removal removal = opkgcompanions::removal(pkg_name,
		[this, &system](const string &name)
		{
			opkgcompanions::Dependents dependents = getRemovalDependents(name);
			// an image names nearly all its packages in package groups, so in expert mode these keep none
			if (expert_mode && system)
				dependents.groups = system->takeOutGroups(dependents.required);
			return dependents;
		},
		[this](const string &name)
		{
			map<string, struct pkg>::const_iterator p = pkg_map.find(name);
			return p != pkg_map.end() && p->second.section == opkgcompanions::kPluginSection;
		});

	if (removal.blocking.empty() && system)
	{
		vector<string> removed = removal.plugins;
		removed.push_back(pkg_name);
		removal.needed = system->neededLost(removed);
		removal.along = system->unneededAfter(removed);
	}
	return removal;
}

bool COPKGManager::askRemoval(const string &pkg_name, const opkgcompanions::Removal &removal)
{
	const string plugins = joinNames(removal.plugins);
	const string recommending = joinNames(removal.recommending);

	// the question names the plugins that go along and the packages that only recommend what goes
	string text;
	if (plugins.empty())
		text = fillIn(recommending.empty() ? LOCALE_OPKG_MESSAGEBOX_REMOVE : LOCALE_OPKG_MESSAGEBOX_REMOVE_RECOMMENDED,
			{ pkg_name, recommending });
	else
		text = fillIn(recommending.empty() ? LOCALE_OPKG_MESSAGEBOX_REMOVE_PLUGINS : LOCALE_OPKG_MESSAGEBOX_REMOVE_PLUGINS_RECOMMENDED,
			{ pkg_name, plugins, recommending });

	// an update of a package group that stays installs what the group names
	vector<string> groups;
	for (size_t i = 0; i < removal.groups.size(); i++)
		if (!hasName(removal.along, removal.groups[i]))
			groups.push_back(removal.groups[i]);
	if (!groups.empty())
		text += "\n\n" + fillIn(LOCALE_OPKG_MESSAGEBOX_REMOVE_GROUPS, { joinNames(groups) });

	// a package group can leave dozens of packages behind, so their names come last
	if (!removal.along.empty())
		text += "\n\n" + fillIn(LOCALE_OPKG_MESSAGEBOX_REMOVE_ALONG, { to_string(removal.along.size()), joinNames(removal.along) });

	return ShowMsg(LOCALE_OPKG_TITLE, text, CMsgBox::mbrCancel, CMsgBox::mbYes | CMsgBox::mbCancel) != CMsgBox::mbrCancel;
}

// The window calls this when a command with ACKNOWLEDGE_EVENT alone ends with an error. Its caller says what
// failed, once the window is closed.
static void leaveErrorToCaller(int *)
{
}

int COPKGManager::execCmd(const char *cmdstr, int verbose_mode)
{
	terminal_str.clear();

	/* A call takes seconds, and the teardown waits for the thread of the
	   update check: it does not go on with the next call then. */
	if (stopsignal::ending())
	{
		fprintf(stderr, "execCmd(%s): not started, the program ends\n", cmdstr);
		return -1;
	}

	fprintf(stderr, "execCmd(%s)\n", cmdstr);
	string cmd = string(cmdstr);
	int res = 0;

	//create CShellWindow object
	CShellWindow shell(cmd, verbose_mode, &res, false);

	//init slot for shell output handler with 3 args, no return value, and connect with loop handler inside of CShellWindow object
	sigc::slot3<void, string*, int*, bool*> sl_shell;
	sl_shell = sigc::mem_fun(*this, &COPKGManager::handleShellOutput);
	shell.OnShellOutputLoop.connect(sl_shell);

	// without a slot the window reports an error in English, over the output that tells why
	shell.OnResultError.connect(sigc::ptr_fun(&leaveErrorToCaller));

	shell.exec();

	return res;
}

void COPKGManager::handleShellOutput(string* cur_line, int* /*res*/, bool* /*ok*/)
{
	//terminal_str contains all output lines and is available in the object scope of this
	terminal_str += *cur_line + '\n';

	dprintf(DEBUG_INFO, "[COPKGManager:%d] %s\n", __LINE__, cur_line->c_str());
}

void COPKGManager::showError(const neutrino_locale_t what, const string &info)
{
	const string msg = string(g_Locale->getText(what)) + '\n' + info;
	DisplayErrorMessage(msg.c_str());
}

string COPKGManager::getFailureInfo(const string &cmd) const
{
	switch (opkgfailure::reason(terminal_str))
	{
		case opkgfailure::NO_SPACE:
			return g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_SIZE_ERROR);
		case opkgfailure::NOT_SAVED:
			return g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_SAVE_ERROR);
		case opkgfailure::DOWNLOAD:
			return g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_DOWNLOAD_ERROR);
		case opkgfailure::OTHER:
			break;
	}
	return cmd;
}

bool COPKGManager::showUnsatisfiedDeps(const string &output)
{
	const opkgdeps::Unsatisfied deps = opkgdeps::unsatisfied(output);
	if (deps.missing.empty())
		return false;

	string names, missing;
	for (size_t i = 0; i < deps.packages.size(); i++)
		names += (i ? ", " : "") + deps.packages[i];
	for (size_t i = 0; i < deps.missing.size(); i++)
		missing += (i ? ", " : "") + deps.missing[i];

	const string info = g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_INSTALL_MISSING);
	vector<char> text(info.size() + names.size() + missing.size() + 1);
	snprintf(text.data(), text.size(), info.c_str(), names.c_str(), missing.c_str());
	DisplayErrorMessage(text.data());
	return true;
}

bool COPKGManager::showInstalledAnyway(const string &package, time_t start)
{
	loadBox->setMsgText(LOCALE_OPKG_MESSAGEBOX_PLEASE_WAIT);
	loadBox->paint();
	string name = package;
	string record;
	// the path of a file does not tell which package is in it
	if (package.find('/') != string::npos)
	{
		readCommand(pm_cmd[CMD_INFO] + shellWord(package), record);
		name = getRecordValue(record, "Package");
	}
	if (!name.empty())
		readCommand(pm_cmd[CMD_STATUS] + shellWord(name), record);
	loadBox->hide();

	/* opkg notes the time when the files of a package are in place. That of
	   an earlier install lies before the start of this one or, if the clock
	   was set back since, is still the one read with the package lists. */
	const string installed = getRecordValue(record, "Installed-Time");
	map<string, struct pkg>::const_iterator known = pkg_map.find(name);
	if (name.empty() || getRecordState(record) != "installed" || atoll(installed.c_str()) < start
		|| (known != pkg_map.end() && known->second.installed_time == installed))
		return false;

	const string info = g_Locale->getText(LOCALE_OPKG_MESSAGEBOX_INSTALL_INCOMPLETE);
	vector<char> text(info.size() + name.size() + 1);
	snprintf(text.data(), text.size(), info.c_str(), name.c_str());
	string msg = text.data();
	const string why = getFailureInfo();
	if (!why.empty())
		msg += '\n' + why;
	ShowMsg(LOCALE_OPKG_TITLE, msg, CMsgBox::mbrBack, CMsgBox::mbBack, NEUTRINO_ICON_INFO);
	return true;
}

void COPKGManager::installPackage(const string &pkg_name, string options, const opkgcompanions::Companions &along)
{
	const string opts = options.empty() ? options : options + " ";
	// for the shell: the path of a package file can hold any character
	string names;
	for (size_t i = 0; i < along.before.size(); i++)
		names += shellWord(along.before[i]) + " ";
	names += shellWord(pkg_name);
	for (size_t i = 0; i < along.after.size(); i++)
		names += " " + shellWord(along.after[i]);

	const string cmd = pm_cmd[CMD_INSTALL] + opts + names;
	const time_t start = time(NULL);
	int r = execCmd(cmd, CShellWindow::VERBOSE | CShellWindow::ACKNOWLEDGE_EVENT | CShellWindow::ACKNOWLEDGE);
	install_ran = true;
	if (!opkgfailure::failed(r, terminal_str))
		return;

	/* The text of the window shows whether opkg reported unsatisfied
	   dependencies, but not the list itself reliably: the terminal shows a
	   tab as a space and breaks the first line at the width of the window,
	   which can fall in the package name the report line ends with. A dry
	   run with the same options gives the report as opkg writes it. It runs
	   only after such a report: with --force-reinstall, opkg fetches a
	   package from the feed even in a dry run. */
	if (opkgdeps::reported(terminal_str))
	{
		loadBox->setMsgText(LOCALE_OPKG_MESSAGEBOX_PLEASE_WAIT);
		loadBox->paint();
		string output;
		const int status = readCommand(pm_cmd[CMD_INSTALL] + "--noaction " + opts + names + " 2>&1", output);
		loadBox->hide();
		if (status != 0 && showUnsatisfiedDeps(output))
			return;
	}

	/* opkg also ends with an error when only another package failed: one
	   that came along or is needed, or one an earlier install left without
	   its scripts being done. Without space, it calls a package installed
	   even if its files are incomplete. */
	if (opkgfailure::reason(terminal_str) != opkgfailure::NO_SPACE && showInstalledAnyway(pkg_name, start))
		return;

	showError(LOCALE_OPKG_FAILURE_INSTALL, getFailureInfo(cmd));
}

opkgfailure::Refusal COPKGManager::tryFile(const string &file, string &options)
{
	loadBox->setMsgText(LOCALE_OPKG_MESSAGEBOX_PLEASE_WAIT);
	loadBox->paint();
	string record;
	readCommand(pm_cmd[CMD_INFO] + shellWord(file), record);

	const string dry_run = pm_cmd[CMD_INSTALL] + "--noaction ";
	options.clear();
	int status = readCommand(dry_run + shellWord(file) + " 2>&1", terminal_str);
	/* This version is installed. Installing it again from the file is what the
	   user asks for then, and there is no other way for a package that is in
	   no feed. Other files go without the option: with it, opkg 0.5.0 does not
	   take the version in the file for the one a dependency asks for, and may
	   install the same version from a feed instead. */
	if (opkgfailure::dropped(terminal_str))
	{
		options = "--force-reinstall";
		status = readCommand(dry_run + options + ' ' + shellWord(file) + " 2>&1", terminal_str);
	}
	loadBox->hide();

	return opkgfailure::refusal(status, terminal_str, getRecordValue(record, "Package"), getRecordValue(record, "Version"));
}

bool COPKGManager::installFile(const string &file)
{
	auto text = [](const neutrino_locale_t what, const opkgfailure::Refusal &refusal)
	{
		const string info = g_Locale->getText(what);
		vector<char> ret(info.size() + refusal.package.size() + refusal.installed.size() + refusal.offered.size() + 1);
		snprintf(ret.data(), ret.size(), info.c_str(), refusal.package.c_str(), refusal.installed.c_str(), refusal.offered.c_str());
		return string(ret.data());
	};

	string options;
	opkgfailure::Refusal refusal = tryFile(file, options);

	while (refusal.why == opkgfailure::OLDER)
	{
		if (ShowMsg(LOCALE_OPKG_TITLE, text(LOCALE_OPKG_MESSAGEBOX_INSTALL_OLDER, refusal), CMsgBox::mbrNo, CMsgBox::mbYes | CMsgBox::mbNo) != CMsgBox::mbrYes)
			return false;

		// the answer is about these two versions, and there may be others by now
		const opkgfailure::Refusal now = tryFile(file, options);
		if (now == refusal)
		{
			options = "--force-downgrade";
			break;
		}
		refusal = now;
	}

	switch (refusal.why)
	{
		case opkgfailure::ACCEPTED:
		case opkgfailure::OLDER:
			installPackage(file, options);
			return true;
		case opkgfailure::NEEDED:
			showError(LOCALE_OPKG_FAILURE_INSTALL, text(LOCALE_OPKG_MESSAGEBOX_INSTALL_NEEDED, refusal));
			break;
		case opkgfailure::FOREIGN:
			showError(LOCALE_OPKG_FAILURE_INSTALL, text(LOCALE_OPKG_MESSAGEBOX_INSTALL_FOREIGN, refusal));
			break;
		case opkgfailure::REFUSED:
			/* What stops the dry run would stop the install too, except for a
			   lack of space: the install first removes what the new version
			   does not need any more. It is not tried all the same, as the
			   installed version is left without that if the room does not do. */
			if (!showUnsatisfiedDeps(terminal_str))
				showError(LOCALE_OPKG_FAILURE_INSTALL, getFailureInfo(opkgfailure::errors(terminal_str)));
			break;
	}
	return false;
}

void COPKGManagerExtra::setUpdateStateIcon2Item(CMenuItem *item)
{
	if (!item)
		return;

	if (file_exists(HAS_PKG_UPDATE_FLAGFILE))
		item->setInfoIconRight(NEUTRINO_ICON_MARKER_UPDATE_AVAILABLE);
	else
		item->setInfoIconRight(NEUTRINO_ICON_MARKER_DIALOG_OK);
}

