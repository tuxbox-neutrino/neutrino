/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	OPKG-Manager Class for Neutrino-GUI

	Implementation:
	Copyright (C) 2012-2023 T. Graf 'dbt'

	Adaptions:
	Copyright (C) 2013 martii
	gitorious.org/neutrino-mp/martiis-neutrino-mp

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

#ifndef __OPKG_MANAGER__
#define __OPKG_MANAGER__

#include "gui/opkg/opkg_categories.h"
#include "gui/opkg/opkg_companions.h"
#include "gui/opkg/opkg_failure.h"
#include "gui/widget/hintbox.h"
#include "gui/widget/menue.h"

#include <ctime>
#include <map>
#include <string>
#include <vector>

#define OPKG_MAX_FEEDS 10
#define HAS_PKG_UPDATE_FLAGFILE  "/tmp/.has_pkg_updates"

class COPKGManagerExtra
{
	public:
		// set update status to passed menu item
		void setUpdateStateIcon2Item(CMenuItem* item);
};

class COPKGManager : public CMenuTarget, public COPKGManagerExtra
{
	private:
		struct pkg {
			std::string 	name,
					version,
					feed_version,
					desc,
					section,
					priority,
					depends,
					recommends,
					status,
					architecture,
					maintainer,
					md5sum,
					size,
					filename,
					source,
					homepage,
					license,
					installed_size,
					installed_time,
					hint;
			bool installed;
			bool upgradable; // opkg lists it with the updates, even if only for a version it passes over
			bool has_update; // opkg lists a version of a feed as the update of the installed one
			CMenuForwarder *forwarder;
				pkg() { }
				pkg(std::string &_name)
					: name(_name),
					version(""),
					feed_version(""),
					desc(""),
					section(""),
					priority(""),
					depends(""),
					recommends(""),
					status(""),
					architecture(""),
					maintainer(""),
					md5sum(""),
					size(""),
					filename(""),
					source(""),
					homepage(""),
					license(""),
					installed_size(""),
					installed_time(""),
					hint(""),
					installed(false),
					upgradable(false),
					has_update(false),
					forwarder(NULL) { }
		};
		std::map<std::string,pkg> pkg_map;

		// The packages of pkg_map the user gets to see, by name; read anew when pkg_map was
		opkgcategories::Packages packages;
		bool packages_read;

		// What the list shows of them. The settings keep it.
		opkgcategories::View view;

		// What is searched for, empty if nothing is. The list then shows the hits, the best
		// ones first, or what search_view shows of them, and leaves view as it is.
		std::string search;
		opkgcategories::View search_view;

		// The row of the first package in the menu, and where the cursor was when the search began
		int first_row;
		std::string row_before_search;
		int position_before_search;

		int width;
		int is_wizard;
		std::string terminal_str;
		void init(int wizard_mode);

		//filter
		std::vector<std::string> v_bad_pattern, v_good_pattern;

		CMenuWidget *menu;
		bool menu_used;
		bool install_ran; // an install or a system update ran since the menu was opened
		bool expert_mode;
		std::string *local_dir;

		CLoaderHint *loadBox;

		//!Runs a command and leaves what it wrote in terminal_str. Returns its exit status. Once the program ends,
		//!no command is started any more, and the answer is -1.
		int execCmd(const char* cmdstr, int verbose_mode = 0);
		int execCmd(std::string cmdstr, int verbose_mode = 0) {
			return execCmd(cmdstr.c_str(), verbose_mode);
		};
		//!Reads what opkg tells of the packages. Returns whether both of its commands ended with status 0 and no
		//!other opkg held its lock before or after them; if not, packages or updates may be missing.
		bool pullPkgData();
		//!Reads the packages again after they or the lists may have changed, and shows them
		void reloadPackages(const std::string &pkg_name, int selected);

		//!The flag file and the line in the info bar, always both, for the updates counted last
		void setUpdateNotice();
		void handleUpdateFlagFile();
		void initUpdateMessage();
		bool removeInfoBarTxt();

		/*!
		* Gets an info from from a package via keywords as std::string
		* 1st parameter is name of package as string eg. "gdb", without file extension or version data
		* 2nd parameter needs a keyword like:
		* Version, Depends, Status, Section, Architecture, Maintainer, MD5Sum, Size, Filename, Source, Description
		* These kewords are to find in the control package inside of the opkg package file and the package list.
		*/
		std::string getPkgInfo(const std::string &pkg_name, const std::string &pkg_key = "");

		int initMenu();
		void updateMenu();

		//!Fills 'packages' if pkg_map was read since
		void readPackages();
		//!The packages the list is about: all of them, or the hits of a search
		opkgcategories::Packages getListedPackages() const { return opkgcategories::search(packages, search); }
		//!What was chosen to be shown of them
		const opkgcategories::View &getChosenView() const { return search.empty() ? view : search_view; }
		std::string getViewName(const opkgcategories::View &v) const;
		static std::string getCategoryName(const std::string &category);
		static std::string getCategoryHint(const opkgcategories::Category &category);

		//!Lets the user choose what the list shows, in a menu of its own. Returns a menu_return value.
		int chooseView();
		//!Asks what to search for and shows the hits, with the row the cursor is on now to come back to. Returns a menu_return value.
		int startSearch(const std::string &row, int position);
		//!Shows the list again as it was before the search
		void endSearch();
		//!Checks what the user wants to search for before the input closes
		bool hasHits(const std::string &text, std::string &reason);

		/*!
		* Puts the cursor on the row with this name. If the menu does not have it any more, the cursor
		* goes to the row that took its place, or else to the last one before it.
		*/
		void setCursor(const std::string &name, int position);

		typedef enum
		{
			OPKG_BAD_LIST 	= 0,
			OPKG_GOOD_LIST 	= 1
		}opkg_pattern_list_t;

		void initPackagePatternLists();
		static std::vector<std::string> getPackagePatternList(opkg_pattern_list_t type);

		//!Returns a vector with possible filter entries from OPKG_BAD_PATTERN_LIST_FILE or OPKG_GOOD_PATTERN_LIST_FILE
		static std::vector<std::string> getBadPackagePatternList();
		static std::vector<std::string> getGoodPackagePatternList();

		bool isFilteredPackage(std::string &package_name, opkg_pattern_list_t type);
		/*!
		* Returns true if found a ''bad'' package, Parameter: package name as std::string by rev
		* To detect bad packages, it must be exist a matching pattern list file.
		* Path is defined in OPKG_X_PATTERN_LIST_FILE.
		* This provides the option to filter some unwanted entries in the package list menue.
		* This makes sense eg. to hinder that the user could change important system packages.
		* NOTE: a sample file you should find here as : "/var/tuxbox/config/bad_package_pattern.list.sample"
		* If required, remove the ".sample" extension and change the entries for your requirements
		* howto: a simple way to filter a package is to add the pure name, if you want
		* to hide a package (even which name) then add this name to a line. Eg. if you want to hide
		* package wget then add this and this package is not displayed at the gui.
		* Also a few place holders should work, see the isBadPackage() function, but this
		* can be inaccurately because it could filter innocent packages.
		*/
		bool isBadPackage(std::string &package_name);
		/*!
		The same like isBadPackage() but as whitlist
		*/
		bool isGoodPackage(std::string &package_name);
		bool isPermittedPackage(std::string &package_name);

		//!Shows what failed, with 'info' on the lines below it
		void showError(const neutrino_locale_t what, const std::string &info);
		//!Why the last command failed, as text for the user, or else 'cmd' if its output names no known reason
		std::string getFailureInfo(const std::string &cmd = std::string()) const;
		/*!
		* Names the unsatisfied dependencies in a message, from the output of a dry run that opkg ended for
		* them. Returns whether the output names any.
		*/
		bool showUnsatisfiedDeps(const std::string &output);
		/*!
		* After an install that ended with an error: tells the user if the package, given by its name or by
		* the path of its file, was installed all the same. 'start' is when the install began. Returns
		* whether the package was installed.
		*/
		bool showInstalledAnyway(const std::string &package, time_t start);
		/*!
		* Installs a package from the feeds by its name, or from a package file by its path, and tells the
		* user if something went wrong. Called from the open menu only, which makes 'loadBox'. The packages in
		* 'along' are installed by the same command and count as requested like the package itself.
		*/
		void installPackage(const std::string &pkg_name, std::string options = std::string(),
			const opkgcompanions::Companions &along = opkgcompanions::Companions());
		/*!
		* Asks opkg in a dry run what it would make of a package file, given by its path, and sets the options
		* its install needs. The output stays in 'terminal_str'.
		*/
		opkgfailure::Refusal tryFile(const std::string &file, std::string &options);
		/*!
		* Installs a package file. opkg may turn it down without an error and leave the installed version or
		* take one of a feed, so a dry run comes first. The user is asked whether an older version is to be
		* installed all the same, and told about any other reason. Returns whether the install ran.
		*/
		bool installFile(const std::string &file);
		/*!
		* What removing a package takes along, after the dependents opkg names for it and for each plugin
		* taken along, the packages nothing needs any more then, and those of all these that the box needs.
		* In expert mode a package group that names the package does not keep it, but what needs the group
		* does.
		*/
		opkgcompanions::Removal getRemoval(const std::string &pkg_name);
		/*!
		* Asks whether to remove a package, naming the plugins that go with it, the packages that only
		* recommend them, the package groups that can bring them back and the packages nothing needs any
		* more then. Returns whether the user agreed.
		*/
		bool askRemoval(const std::string &pkg_name, const opkgcompanions::Removal &removal);
		//!Reads the package lists of the feeds anew. Whether an error is shown is up to 'show_error'.
		void doUpdate(bool show_error);
		void handleShellOutput(std::string* cur_line, int* res, bool* ok);

		int num_updates;
	public:
		COPKGManager(int wizard_mode = SNeutrinoSettings::WIZARD_OFF);
		~COPKGManager();

		void setWizardMode(int mode) {is_wizard = mode;}
		int exec(CMenuTarget* parent, const std::string &actionKey);
		static bool hasOpkgSupport();
		/*!
		* Lets opkg fetch the package lists and reads them. Returns false without opkg, while another opkg
		* holds its lock, and if pullPkgData() does; a list that could not be fetched makes no difference.
		*/
		bool checkUpdates();
		int getNumUpdates();
		void setUpdateCheckResult();

		/*!
		* Sorts the packages that keep opkg from removing a package:
		* 'recommending' lists those whose record names it under Recommends and not under Depends,
		* 'required' all others. Both stay empty unless opkg refuses the removal because of dependents.
		* 'known' is false when opkg could not be asked.
		*/
		opkgcompanions::Dependents getRemovalDependents(const std::string &pkg_name);
};

#endif
