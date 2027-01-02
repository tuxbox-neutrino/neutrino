/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

	Copyright (C) 2011-2014 Stefan Seyfried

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

#ifdef ENABLE_PYTHON
/* Python.h before every standard header: it sets the feature macros those
   are read under (see pyinstance_helpers.h). */
#include <gui/python/pyinstance_helpers.h>
#endif

#include <sstream>
#include <fstream>
#include <iostream>
#include <algorithm>

#include <dirent.h>
#include <dlfcn.h>
#include <sys/types.h>
#include <sys/stat.h>

#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <signal.h>
#include <errno.h>
#include <sys/wait.h>

#include <global.h>
#include <neutrino.h>

#include <system/helpers.h>

#include <zapit/client/zapittools.h>
#include "widget/shellwindow.h"

#include <poll.h>
#include <vector>

#include <video_hal.h>
extern cVideo *videoDecoder;

#include "plugins.h"

#include <daemonc/remotecontrol.h>
#include <gui/lua/luainstance.h>
#ifdef ENABLE_PYTHON
#include <gui/python/pyinstance.h>
#endif

extern CPlugins *g_Plugins;
extern CRemoteControl *g_RemoteControl;

CPlugins::CPlugins()
{
	frameBuffer = NULL;
	number_of_plugins = 0;
	running = 0;
}

bool CPlugins::plugin_exists(const std::string &filename)
{
	return (find_plugin(filename) >= 0);
}

int CPlugins::find_plugin(const std::string &filename)
{
	for (int i = 0; i < (int) plugin_list.size(); i++)
	{
		if ((filename.compare(plugin_list[i].filename) == 0) || (filename.compare(plugin_list[i].filename + ".cfg") == 0))
			return i;
	}
	return -1;
}

bool CPlugins::copyPlugin(const std::string &filename, plugin &copy)
{
	PluginGuard guard(this);
	const int number = find_plugin(filename);
	if (number < 0)
		return false;
	copy = plugin_list[number];
	return true;
}

bool CPlugins::isIntegrated(const std::string &filename, const int place)
{
	PluginGuard guard(this);
	const int number = find_plugin(filename);
	return number >= 0 && plugin_list[number].integration == place;
}

void CPlugins::scanDir(const char *dir)
{
	struct dirent **namelist;
	std::string fname;

	int number_of_files = scandir(dir, &namelist, 0, alphasort);

	if (number_of_files < 0)
		return;

	for (int i = 0; i < number_of_files; i++)
	{
		std::string filename(namelist[i]->d_name);
		free(namelist[i]);

		const std::string name = pluginCfgName(filename);
		if (!name.empty())
		{
			plugin new_plugin;
			new_plugin.filename = name;
			fname = dir;
			fname += '/';
			new_plugin.cfgfile = fname.append(new_plugin.filename);
			new_plugin.cfgfile.append(".cfg");
			new_plugin.plugindir = dir;
			bool plugin_ok = parseCfg(&new_plugin);
			if (plugin_ok)
			{
				new_plugin.pluginfile = fname;
				if (new_plugin.type == CPlugins::P_TYPE_SCRIPT)
					new_plugin.pluginfile.append(".sh");
				else if (new_plugin.type == CPlugins::P_TYPE_LUA)
					new_plugin.pluginfile.append(".lua");
				else if (new_plugin.type == CPlugins::P_TYPE_PYTHON)
					new_plugin.pluginfile.append(".py");
				else // CPlugins::P_TYPE_GAME or CPlugins::P_TYPE_TOOL
					new_plugin.pluginfile.append(".so");
				// We do not check if new_plugin.pluginfile exists since .cfg in
				// PLUGINDIR_VAR can overwrite settings in read only dir
				// PLUGINDIR. This needs PLUGINDIR_VAR to be scanned at
				// first -> .cfg in PLUGINDIR will be skipped since plugin
				// already exists in the list.
				// This behavior is used to make sure plugins can be disabled
				// by creating a .cfg in PLUGINDIR_VAR (PLUGINDIR often is read only).
				if (!plugin_exists(new_plugin.filename))
				{
					plugin_list.push_back(new_plugin);
					number_of_plugins++;
				}
			}
		}
	}
	free(namelist);
}

void CPlugins::loadPlugins()
{
	frameBuffer = CFrameBuffer::getInstance();

	/* Held from the clear to the sort, because in between the list is not one
	   a reader could be told anything true out of: empty, then growing with
	   every directory, then in an order that is not the one it ends in. A
	   reader on another thread waits that long, which is the directories being
	   read. A rebuild waits for whoever holds the lock when it starts: a copy
	   the REST layer takes on a web thread (coreapi::boxPlugins in
	   neutrino.cpp), or another rebuild - the loop's, or nhttpd's
	   /control/reloadplugins on a web thread - and with several requests
	   queued, for more than one of them. */
	PluginGuard guard(this);

	number_of_plugins = 0;
	plugin_list.clear();
	sindex = 100;
	scanDir(GAMESDIR);
	/* Copied under the lock: nhttpd's /control/reloadplugins has this rebuilt
	   on one of the web server's threads; the REST layer's reload reaches it
	   on the loop. */
	scanDir(settingsText(g_settings.plugin_hdd_dir).c_str());
	scanDir(PLUGINDIR_MNT);
	scanDir(PLUGINDIR_VAR);
	scanDir(PLUGINDIR);

	sort(plugin_list.begin(), plugin_list.end());
}

CPlugins::~CPlugins()
{
	plugin_list.clear();
}

bool CPlugins::overrideType(plugin *plugin_data, const std::string &setting, p_type type)
{
	if (!setting.empty())
	{
		char s[setting.length() + 1];
		cstrncpy(s, setting, setting.length() + 1);
		char *t, *p = s;
		while ((t = strsep(&p, ",")))
			if (!strcmp(t, plugin_data->filename.c_str()))
			{
				plugin_data->type = type;
				return true;
			}
	}
	return false;
}

bool CPlugins::parseCfg(plugin *plugin_data)
{
	std::ifstream inFile;
	std::string line[20];
	int linecount = 0;
	bool reject = false;

	inFile.open(plugin_data->cfgfile.c_str());
	/* a description that does not open, such as a link to a file that
	   is gone, describes no plugin */
	if (!inFile.is_open())
		return false;

	while (linecount < 20 && getline(inFile, line[linecount++]))
	{};
	line[0] = withoutByteOrderMark(line[0]);

	plugin_data->index = sindex++;
	plugin_data->key = CRCInput::RC_nokey;
	plugin_data->name = "";
	plugin_data->description = "";
	plugin_data->shellwindow = false;
	plugin_data->hide = false;
	plugin_data->menu_return = menu_return::RETURN_REPAINT;
	plugin_data->type = CPlugins::P_TYPE_DISABLED;
	plugin_data->integration = PLUGIN_INTEGRATION_DISABLED;
	plugin_data->hinticon = NEUTRINO_ICON_HINT_PLUGIN;

	for (int i = 0; i < linecount; i++)
	{
		std::istringstream iss(line[i]);
		std::string cmd;
		std::string parm;

		getline(iss, cmd, '=');
		getline(iss, parm, '=');

		if (cmd == "index")
		{
			plugin_data->index = atoi(parm);
		}
		else if (cmd == "key")
		{
			plugin_data->key = getPluginKey(parm);
		}
		else if (cmd == "name." + settingsText(g_settings.language))
		{
			plugin_data->name = parm;
		}
		else if (cmd == "name")
		{
			if (plugin_data->name.empty())
				plugin_data->name = parm;
		}
		else if (cmd == "desc." + settingsText(g_settings.language))
		{
			plugin_data->description = parm;
		}
		else if (cmd == "desc")
		{
			if (plugin_data->description.empty())
				plugin_data->description = parm;
		}
		else if (cmd == "depend")
		{
			plugin_data->depend = parm;
		}
		else if (cmd == "hinticon")
		{
			plugin_data->hinticon = parm;
		}
		else if (cmd == "type")
		{
			plugin_data->type = getPluginType(atoi(parm));
		}
		else if (cmd == "integration")
		{
			plugin_data->integration = getPluginIntegration(atoi(parm));
		}
		else if (cmd == "shellwindow")
		{
			plugin_data->shellwindow = atoi(parm);
		}
		else if (cmd == "hide")
		{
			plugin_data->hide = atoi(parm);
		}
		else if (cmd == "menu_return")
		{
			if (parm == "none")
				plugin_data->menu_return = menu_return::RETURN_NONE;
			else if (parm == "exit")
				plugin_data->menu_return = menu_return::RETURN_EXIT;
			else if (parm == "exit_all")
				plugin_data->menu_return = menu_return::RETURN_EXIT_ALL;
			else // (parm == "repaint")
				plugin_data->menu_return = menu_return::RETURN_REPAINT;
		}
		else if (cmd == "needenigma")
		{
			reject = atoi(parm);
		}
	}

	inFile.close();

	if (plugin_data->name.empty())
		plugin_data->name = plugin_data->filename;

	std::string fileType[] = { ".png", ".svg" };
	std::string h_path[] = { plugin_data->hinticon, plugin_data->filename + "_hint" };

	for (size_t i = 0; i < (sizeof(fileType) / sizeof(fileType[0])); i++)
	{
		for (size_t j = 0; j < (sizeof(h_path) / sizeof(h_path[0])); j++)
		{
			std::string _hintIcon = plugin_data->plugindir + "/" + h_path[j] + fileType[i];
			if (access(_hintIcon.c_str(), F_OK) == 0)
				plugin_data->hinticon = _hintIcon;
		}
	}

	overrideType(plugin_data, settingsText(g_settings.plugins_disabled), P_TYPE_DISABLED) ||
	overrideType(plugin_data, settingsText(g_settings.plugins_game), P_TYPE_GAME) ||
	overrideType(plugin_data, settingsText(g_settings.plugins_tool), P_TYPE_TOOL) ||
	overrideType(plugin_data, settingsText(g_settings.plugins_script), P_TYPE_SCRIPT) ||
	overrideType(plugin_data, settingsText(g_settings.plugins_lua), P_TYPE_LUA) ||
	overrideType(plugin_data, settingsText(g_settings.plugins_python), P_TYPE_PYTHON);
#ifndef ENABLE_PYTHON
	/* This build cannot run a Python plugin, whether its .cfg or the settings
	 * make it one. Kept in the list, even as disabled, it would still be
	 * offered in the menus it integrates into and in the user menu, and
	 * started there as a binary that is not there. */
	if (plugin_data->type == P_TYPE_PYTHON)
		return false;
#endif

	return !reject;
}

int CPlugins::startPlugin_by_name(const std::string &name)
{
	std::string filename;
	{
		PluginGuard guard(this);
		for (size_t i = 0; i < plugin_list.size() && filename.empty(); i++)
		{
			if (name == plugin_list[i].name)
				filename = plugin_list[i].filename;
		}
	}
	if (filename.empty())
		return menu_return::RETURN_REPAINT;
	return startPlugin(filename.c_str());
}

int CPlugins::startPlugin(const char *const filename)
{
	running++;
	int ret = runPlugin(std::string(filename));
	running--;
	return ret;
}

int CPlugins::popenScriptPlugin(const plugin &p)
{
	const char *script = p.pluginfile.c_str();
	pid_t pid = 0;
	FILE *f = my_popen(pid, script, "r");
	if (f != NULL)
	{
		char *output = NULL;
		size_t len = 0;
		while ((getline(&output, &len, f)) != -1)
			scriptOutput += output;
		pclose(f);
		int s;
		while (waitpid(pid, &s, WNOHANG) > 0);
		kill(pid, SIGTERM);
		if (output)
			free(output);
	}
	else
		printf("[CPlugins] can't execute %s\n", script);

	return p.menu_return;
}

int CPlugins::startScriptPlugin(const plugin &p)
{
	const char *script = p.pluginfile.c_str();
	printf("[CPlugins] executing script %s\n", script);
	if (!file_exists(script))
	{
		printf("[CPlugins] could not find %s,\nperhaps wrong plugin type in %s\n",
			script, p.cfgfile.c_str());
		return menu_return::RETURN_REPAINT;
	}

	// workaround for manually messed up permissions
	if (access(script, X_OK))
		chmod(script, 0755);
	if (p.shellwindow)
	{
		int res = 0;
		CShellWindow(script, CShellWindow::VERBOSE | CShellWindow::ACKNOWLEDGE, &res);
		scriptOutput = "";
	}
	else
		return popenScriptPlugin(p);

	return p.menu_return;
}

int CPlugins::startLuaPlugin(const plugin &p)
{
	const char *script = p.pluginfile.c_str();
	printf("[CPlugins] executing lua script %s\n", script);
	if (!file_exists(script))
	{
		printf("[CPlugins] could not find %s,\nperhaps wrong plugin type in %s\n",
			script, p.cfgfile.c_str());
		return menu_return::RETURN_REPAINT;
	}
#ifdef ENABLE_LUA
	CLuaInstance *lua = new CLuaInstance();
	// FIXME: runScript() should return the exit-code from script
	lua->runScript(script);
	delete lua;
#endif
#if 0
	frameBuffer->ClearFB();
#endif
	std::string keep_bg_flag = "/tmp/.keep_background";
	if (!file_exists(keep_bg_flag))
	{
		videoDecoder->Pig(-1, -1, -1, -1);
		frameBuffer->paintBackground();
	}
	else
		remove(keep_bg_flag.c_str());

	return p.menu_return;
}

int CPlugins::startPythonPlugin(const plugin &p)
{
	const char *script = p.pluginfile.c_str();
	printf("[CPlugins] executing python script %s\n", script);
	if (!file_exists(script))
	{
		printf("[CPlugins] could not find %s,\nperhaps wrong plugin type in %s\n",
			script, p.cfgfile.c_str());
		return menu_return::RETURN_REPAINT;
	}
#ifdef ENABLE_PYTHON
	CPythonInstance *python = new CPythonInstance();
	// FIXME: runScript() should return the exit-code from script
	python->runScript(script);
	delete python;
#endif
	std::string keep_bg_flag = "/tmp/.keep_background";
	if (!file_exists(keep_bg_flag))
	{
		videoDecoder->Pig(-1, -1, -1, -1);
		frameBuffer->paintBackground();
	}
	else
		remove(keep_bg_flag.c_str());

	return p.menu_return;
}

bool CPlugins::startPluginIfIdle(const char *const filename)
{
	/* Checked and taken in one step: besides the main loop, a Lua
	 * thread waiting for input can pass a request on to here. */
	int idle = 0;
	if (!running.compare_exchange_strong(idle, 1))
		return false;
	runPlugin(std::string(filename));
	running--;
	return true;
}

int CPlugins::runPlugin(const std::string &filename)
{
	// always delete old output, also when there is nothing to start
	delScriptOutput();

	plugin p;
	if (!copyPlugin(filename, p))
	{
		printf("[CPlugins] could not find %s\n", filename.c_str());
		return menu_return::RETURN_REPAINT;
	}
	return runPlugin(p);
}

int CPlugins::runPlugin(const plugin &p)
{
	/* export neutrino settings to the environment */
	char tmp[32];
#if 0
	sprintf(tmp, "%d", g_settings.screen_StartX_int);
#else
	sprintf(tmp, "%d", g_settings.screen_StartX);
#endif
	setenv("SCREEN_OFF_X", tmp, 1);
#if 0
	sprintf(tmp, "%d", g_settings.screen_StartY_int);
#else
	sprintf(tmp, "%d", g_settings.screen_StartY);
#endif
	setenv("SCREEN_OFF_Y", tmp, 1);
#if 0
	sprintf(tmp, "%d", g_settings.screen_EndX_int);
#else
	sprintf(tmp, "%d", g_settings.screen_EndX);
#endif
	setenv("SCREEN_END_X", tmp, 1);
#if 0
	sprintf(tmp, "%d", g_settings.screen_EndY_int);
#else
	sprintf(tmp, "%d", g_settings.screen_EndY);
#endif
	setenv("SCREEN_END_Y", tmp, 1);

	bool ispip = strstr(p.pluginfile.c_str(), "pip") != 0;
	//printf("exec: %s pip: %d\n", p.pluginfile.c_str(), ispip);
	if (ispip && !g_RemoteControl->is_video_started)
		return menu_return::RETURN_REPAINT;

	if (p.type == CPlugins::P_TYPE_SCRIPT)
	{
		return startScriptPlugin(p);
	}
	if (p.type == CPlugins::P_TYPE_LUA)
	{
		return startLuaPlugin(p);
	}
	if (p.type == CPlugins::P_TYPE_PYTHON)
	{
		return startPythonPlugin(p);
	}
	if (!file_exists(p.pluginfile.c_str()))
	{
		printf("[CPlugins] could not find %s,\nperhaps wrong plugin type in %s\n",
			p.pluginfile.c_str(), p.cfgfile.c_str());
		return menu_return::RETURN_REPAINT;
	}

	g_RCInput->clearRCMsg();
	g_RCInput->stopInput();
	/* stop automatic updates etc. */
	frameBuffer->Lock();
	//frameBuffer->setMode(720, 576, 8 * sizeof(fb_pixel_t));
	printf("Starting %s\n", p.pluginfile.c_str());

	// workaround for manually messed up permissions
	if (access(p.pluginfile, X_OK))
		chmod(p.pluginfile.c_str(), 0755);

	my_system(2, p.pluginfile.c_str(), NULL);
	//frameBuffer->setMode(720, 576, 8 * sizeof(fb_pixel_t));
	frameBuffer->Unlock();
#if 0
	frameBuffer->ClearFB();
#endif
	videoDecoder->Pig(-1, -1, -1, -1);
	frameBuffer->paintBackground();
	g_RCInput->restartInput();
	g_RCInput->clearRCMsg();

	return p.menu_return;
}

bool CPlugins::hasPlugin(CPlugins::p_type_t type)
{
	for (std::vector<plugin>::iterator it = plugin_list.begin(); it != plugin_list.end(); ++it)
	{
		if ((it->type & type) && !it->hide)
			return true;
	}
	return false;
}

const std::string &CPlugins::getScriptOutput() const
{
	return scriptOutput;
}

void CPlugins::delScriptOutput()
{
	scriptOutput.clear();
}

CPlugins::p_type_t CPlugins::getPluginType(int type)
{
	switch (type)
	{
		case PLUGIN_TYPE_DISABLED:
			return P_TYPE_DISABLED;
			break;
		case PLUGIN_TYPE_GAME:
			return P_TYPE_GAME;
			break;
		case PLUGIN_TYPE_TOOL:
			return P_TYPE_TOOL;
			break;
		case PLUGIN_TYPE_SCRIPT:
			return P_TYPE_SCRIPT;
			break;
		case PLUGIN_TYPE_LUA:
			return P_TYPE_LUA;
		case PLUGIN_TYPE_PYTHON:
			return P_TYPE_PYTHON;
		default:
			return P_TYPE_DISABLED;
	}
}

/*
 * An integration value this build does not know would make the plugin
 * invisible: integratePlugins() only matches exact values and the plugin
 * list only shows PLUGIN_INTEGRATION_DISABLED. Fall back to the list so a
 * plugin built for a newer menu slot stays reachable.
 */
int CPlugins::getPluginIntegration(int integration)
{
	switch (integration)
	{
		case PLUGIN_INTEGRATION_MAIN:
		case PLUGIN_INTEGRATION_MULTIMEDIA:
		case PLUGIN_INTEGRATION_SETTING:
		case PLUGIN_INTEGRATION_SERVICE:
		case PLUGIN_INTEGRATION_INFORMATION:
		case PLUGIN_INTEGRATION_SOFTWARE_MANAGE:
		case PLUGIN_INTEGRATION_POWER:
		case PLUGIN_INTEGRATION_NETWORK:
			return integration;
		default:
			return PLUGIN_INTEGRATION_DISABLED;
	}
}

neutrino_msg_t CPlugins::getPluginKey(std::string key)
{
	if (key == "red")
		return CRCInput::RC_red;
	else if (key == "green")
		return CRCInput::RC_green;
	else if (key == "yellow")
		return CRCInput::RC_yellow;
	else if (key == "blue")
		return CRCInput::RC_blue;
	else /* (key == "auto") */
		return CRCInput::RC_nokey;
}
