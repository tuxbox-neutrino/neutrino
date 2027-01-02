/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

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

#ifndef __plugins__
#define __plugins__

#include <system/localize.h>

#include <plugin.h>

#include <stdint.h>

#include <atomic>
#include <string>
#include <vector>

#include <OpenThreads/Mutex>

class CFrameBuffer;
class CPlugins
{
	public:
		typedef enum p_type
		{
			P_TYPE_DISABLED	= 0x1,
			P_TYPE_GAME	= 0x2,
			P_TYPE_TOOL	= 0x4,
			P_TYPE_SCRIPT	= 0x8,
			P_TYPE_LUA	= 0x10,
			P_TYPE_PYTHON	= 0x20,
			P_TYPE_NO_GAME	= P_TYPE_TOOL | P_TYPE_SCRIPT | P_TYPE_LUA | P_TYPE_PYTHON
		}
		p_type_t;

	private:
		CFrameBuffer *frameBuffer;

		struct plugin
		{
			int index;
			std::string filename;
			neutrino_msg_t key;
			std::string cfgfile;
			std::string pluginfile;
			std::string plugindir;
			std::string hinticon;
			int version;
			std::string name; // UTF-8 encoded
			std::string description; // UTF-8 encoded
			std::string depend;
			CPlugins::p_type_t type;
			uint32_t places; // the menus it stands in, bits of pluginPlace()
			bool shellwindow;
			bool hide;
			int menu_return;
			bool operator< (const plugin &a) const
			{
				return this->index < a.index ;
			}
		};

		int number_of_plugins;
		int sindex;
		std::vector<plugin> plugin_list;
		/* loadPlugins throws the list away and builds it again while other
		 * threads walk it by index, and every accessor below hands out a
		 * pointer into a string it holds. */
		OpenThreads::Mutex plugin_list_mutex;
		std::string plugin_dir;
		std::string scriptOutput;
		std::atomic<int> running;	// plugins started and not returned yet

		int runPlugin(const std::string &filename);
		int runPlugin(const plugin &p);
		int startScriptPlugin(const plugin &p);
		int popenScriptPlugin(const plugin &p);
		int startLuaPlugin(const plugin &p);
		int startPythonPlugin(const plugin &p);
		bool parseCfg(plugin *plugin_data);
		void scanDir(const char *dir);
		bool plugin_exists(const std::string &filename);
		int find_plugin(const std::string &filename);
		/* A plugin runs on a copy: the list may be built anew before it
		 * returns. */
		bool copyPlugin(const std::string &filename, plugin &copy);
		CPlugins::p_type_t getPluginType(int type);
		neutrino_msg_t getPluginKey(std::string key = "auto");

	public:
		CPlugins();
		~CPlugins();

		void loadPlugins();

		/* Held for the whole of a walk of the list by anybody not on the
		 * thread that rebuilds it. The accessors below hand out pointers into
		 * strings the list owns, so it has to cover the reading of what they
		 * return as well as the call. loadPlugins takes it for itself and must
		 * not be called under it. */
		void LockPlugins() { plugin_list_mutex.lock(); }
		void UnlockPlugins() { plugin_list_mutex.unlock(); }

		class PluginGuard
		{
			public:
				PluginGuard(CPlugins *p) : owner(p) { owner->LockPlugins(); }
				~PluginGuard() { owner->UnlockPlugins(); }
			private:
				PluginGuard(const PluginGuard &);
				PluginGuard & operator=(const PluginGuard &);
				CPlugins *owner;
		};

		void setPluginDir(const std::string &dir) { plugin_dir = dir; }

		inline       int            getNumberOfPlugins(void)             const { return (int)plugin_list.size()               ; }
		inline const char           *getName          (const int number) const { return plugin_list[number].name.c_str()      ; }
		inline const char           *getPluginFile    (const int number) const { return plugin_list[number].pluginfile.c_str(); }
		inline const char           *getCfgFile       (const int number) const { return plugin_list[number].cfgfile.c_str()   ; }
		inline const char           *getPluginDir     (const int number) const { return plugin_list[number].plugindir.c_str() ; }
		inline const char           *getHintIcon      (const int number) const { return plugin_list[number].hinticon.c_str()  ; }
		inline const char           *getFileName      (const int number) const { return plugin_list[number].filename.c_str()  ; }
		inline const std::string    &getDescription   (const int number) const { return plugin_list[number].description       ; }
		inline       int            getType           (const int number) const { return plugin_list[number].type              ; }
		inline       bool           isHidden          (const int number) const { return plugin_list[number].hide              ; }
		inline       int            getMenuReturn     (const int number) const { return plugin_list[number].menu_return       ; }
		inline       int            getIndex          (const int number) const { return plugin_list[number].index             ; }
		inline       neutrino_msg_t getKey            (const int number) const { return plugin_list[number].key               ; }

		void setType(const int number, int t) { plugin_list[number].type = (CPlugins::p_type_t) t; }
		bool overrideType(plugin *plugin_data, const std::string &setting, p_type type);

		/* Starts the plugin unless one started here has not returned
		 * yet, of any type, and answers whether it was free to. For a
		 * request from outside, which must not run inside a plugin. */
		bool startPluginIfIdle(const char *const filename);
		// Whether a plugin started here has not returned yet, of any type
		bool isRunning() const { return getRunning() > 0; }
		// How many of them: one plugin can be open over another
		int getRunning() const { return running.load(); }
		int startPlugin(const char *const filename);		// start plugins by filename
		int startPlugin_by_name(const std::string &name);	// start plugins by "name=" in .cfg
		// Whether the plugin stands in this place, one of PLUGIN_INTEGRATION_*
		bool isIntegrated(const int number, const int place) const;
		// Whether it is there and does so. Takes the lock for itself.
		bool isIntegrated(const std::string &filename, const int place);
		bool hasPlugin(CPlugins::p_type_t type);

		const std::string &getScriptOutput() const;
		void delScriptOutput();
};

#endif
