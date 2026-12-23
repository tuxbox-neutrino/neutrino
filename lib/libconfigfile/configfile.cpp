/*
 * $Id: configfile.cpp,v 1.19 2003/11/23 19:16:03 obi Exp $
 *
 * configuration object for the d-box 2 linux project
 *
 * Copyright (C) 2001, 2002 Andreas Oberritter <obi@tuxbox.org>,
 *                          thegoodguy  <thegoodguy@tuxbox.org>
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
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 *
 */

#include "configfile.h"
#include "coreapi/base/settingswrites.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <cstdlib>
#include <cerrno>
#include <cstring>

#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

CConfigFile::CConfigFile(const char p_delimiter, const bool p_saveDefaults)
{
	modifiedFlag = false;
	unknownKeyQueryedFlag = false;
	delimiter = p_delimiter;
	saveDefaults = p_saveDefaults;
}

void CConfigFile::clear()
{
	configData.clear();
}

//
// public file operation methods
//
bool CConfigFile::loadConfig(const char *const filename, char _delimiter)
{
	std::ifstream configFile(filename);

	if (configFile.good())
	{
		std::string s;
		clear();
		modifiedFlag = false;

		for (;;)
		{
			getline(configFile, s);
			if (configFile.fail())
				break;

			std::string key, val;
			if (parseLine(s, key, val, _delimiter))
				configData[key] = val;
		}
		configFile.close();
		return true;
	}
	else
	{
		std::cerr << "[ConfigFile] Unable to open file " << filename << " for reading." << std::endl;
		return false;
	}
}

bool CConfigFile::loadConfig(const std::string &filename, char _delimiter)
{
	return loadConfig(filename.c_str(), _delimiter);
}

namespace
{

// How a file system that keeps no mode per file answers an attempt to set one.
bool modeNotKept(int err)
{
	if (err == EPERM || err == EACCES || err == EOPNOTSUPP)
		return true;
#if defined(ENOTSUP) && ENOTSUP != EOPNOTSUPP
	if (err == ENOTSUP)
		return true;
#endif
	return false;
}

} // anonymous namespace

std::string CConfigFile::fileLine(const std::string &key, const std::string &val, char _delimiter)
{
	std::string text = val;
	if (key.find('#') == std::string::npos)
	{
		for (std::string::size_type i = text.find('#'); i != std::string::npos; i = text.find('#', i + 2))
			text.insert(i, 1, '\\');
	}
	return key + _delimiter + text + '\n';
}

bool CConfigFile::parseLine(const std::string &line, std::string &key, std::string &val, char _delimiter)
{
	const std::string::size_type d = line.find(_delimiter);
	if (d == std::string::npos)
		return false;

	key = line.substr(0, d);
	val = line.substr(d + 1);
	if (key.find('#') != std::string::npos)
		return true;

	for (std::string::size_type i = val.find('#'); i != std::string::npos; i = val.find('#', i))
	{
		if (i == 0 || val[i - 1] != '\\')
		{
			val.erase(i);
			break;
		}
		// the backslash goes, and i is the character behind the number sign
		val.erase(i - 1, 1);
	}
	return true;
}

bool CConfigFile::saveConfig(const char *const filename, char _delimiter)
{
	/* Settings put back from an archive wait for the restart that reads them:
	   whatever saves through here, the settings, the scan settings, the old
	   configuration pages, a plugin, would write what the program holds over
	   them. */
	coreapi::SettingsWrite may;
	if (!may.allowed())
	{
		std::cerr << "[configfile] settings are being put back, " << filename << " left alone" << std::endl;
		return false;
	}
	std::ostringstream content;
	for (ConfigDataMap::const_iterator it = configData.begin(); it != configData.end(); ++it)
		content << fileLine(it->first, it->second, _delimiter);
	const std::string data = content.str();

	/* Written to a file of this save's own beside the target and renamed over
	   it, so a save running at the same time can neither rename this one's half
	   written file nor have its own renamed away. The name is not made from the
	   target's, which may already be as long as a name can be. */
	const std::string target(filename);
	const std::string::size_type slash = target.rfind('/');
	std::string tmpname;
	if (slash == std::string::npos)
		tmpname = ".cfgXXXXXX";
	else
		tmpname = target.substr(0, slash + 1) + ".cfgXXXXXX";

	int fd = mkstemp(&tmpname[0]);
	if (fd < 0)
	{
		const int why = errno;
		std::cerr << "[ConfigFile] Unable to open a file beside " << filename << " for writing: " << strerror(why) << std::endl;
		return false;
	}
	std::cout << "[ConfigFile] saving " << filename << std::endl;

	/* Every step is checked, a full disk showing up at the write, the sync or
	   the close: a save that did not land keeps the change marked, so the next
	   save writes it again. */
	const char *failed = NULL;
	int err = 0;
	size_t done = 0;
	while (failed == NULL && done < data.size())
	{
		const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
		{
			failed = "write";
			err = n < 0 ? errno : EIO;
		}
		else
			done += (size_t) n;
	}
	/* mkstemp makes the file its owner's alone; the settings are readable by all.
	   A file system that keeps no mode per file, FAT on a stick or a share
	   without modes, refuses to set one and keeps the data all the same. */
	if (failed == NULL && ::fchmod(fd, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH) != 0 && !modeNotKept(errno))
	{
		failed = "chmod";
		err = errno;
	}
	if (failed == NULL && ::fdatasync(fd) != 0)
	{
		failed = "sync";
		err = errno;
	}
	if (::close(fd) != 0 && failed == NULL)
	{
		failed = "close";
		err = errno;
	}
	if (failed == NULL && ::rename(tmpname.c_str(), filename) != 0)
	{
		failed = "rename";
		err = errno;
	}
	if (failed != NULL)
	{
		::unlink(tmpname.c_str());
		std::cerr << "[ConfigFile] saving " << filename << " failed at " << failed << ": " << strerror(err) << std::endl;
		return false;
	}

	modifiedFlag = false;
	return true;
}

bool CConfigFile::saveConfig(const std::string &filename, char _delimiter)
{
	return saveConfig(filename.c_str(), _delimiter);
}



//
// private "store" methods
//
void CConfigFile::storeBool(const std::string &key, const bool val)
{
	if (val == true)
		configData[key] = std::string("true");
	else
		configData[key] = std::string("false");
}

void CConfigFile::storeInt32(const std::string &key, const int32_t val)
{
	std::stringstream s;
	s << val;
	s >> configData[key];
}

void CConfigFile::storeInt64(const std::string &key, const int64_t val)
{
	std::stringstream s;
	s << val;
	s >> configData[key];
}

void CConfigFile::storeString(const std::string &key, const std::string &val)
{
	configData[key] = val;
}



//
// public "get" methods
//
bool CConfigFile::getBool(const char *const key, const bool defaultVal)
{
	return getBool(std::string(key), defaultVal);
}

bool CConfigFile::getBool(const std::string &key, const bool defaultVal)
{
	if (configData.find(key) == configData.end())
	{
		if (saveDefaults)
		{
			unknownKeyQueryedFlag = true;
			storeBool(key, defaultVal);
		}
		else
		{
			return defaultVal;
		}
	}

	return !((configData[key] == "false") || (configData[key] == "0"));
}

int32_t CConfigFile::getInt32(const char *const key, const int32_t defaultVal)
{
	return getInt32(std::string(key), defaultVal);
}

int32_t CConfigFile::getInt32(const std::string &key, const int32_t defaultVal)
{
	if (configData.find(key) == configData.end())
	{
		if (saveDefaults)
		{
			unknownKeyQueryedFlag = true;
			storeInt32(key, defaultVal);
		}
		else
		{
			return defaultVal;
		}
	}

	if (configData[key] == "false")
		return 0;
	if (configData[key] == "true")
		return 1;
	return atoi(configData[key].c_str());
}

int64_t CConfigFile::getInt64(const char *const key, const int64_t defaultVal)
{
	return getInt64(std::string(key), defaultVal);
}

int64_t CConfigFile::getInt64(const std::string &key, const int64_t defaultVal)
{
	if (configData.find(key) == configData.end())
	{
		if (saveDefaults)
		{
			unknownKeyQueryedFlag = true;
			storeInt64(key, defaultVal);
		}
		else
		{
			return defaultVal;
		}
	}

	if (configData[key] == "false")
		return 0;
	if (configData[key] == "true")
		return 1;
	return atoll(configData[key].c_str());
}

std::string CConfigFile::getString(const char *const key, const std::string &defaultVal)
{
	return getString(std::string(key), defaultVal);
}

std::string CConfigFile::getString(const std::string &key, const std::string &defaultVal)
{
	if (configData.find(key) == configData.end())
	{
		if (saveDefaults)
		{
			unknownKeyQueryedFlag = true;
			storeString(key, defaultVal);
		}
		else
		{
			return defaultVal;
		}
	}

	return configData[key];
}

std::vector <int32_t> CConfigFile::getInt32Vector(const std::string &key)
{
	std::string val = configData[key];
	std::vector <int32_t> vec;
	uint16_t length = 0;
	uint16_t pos = 0;
	uint16_t i;

	for (i = 0; i < val.length(); i++)
	{
		if (val[i] == delimiter)
		{
			vec.push_back(atoi(val.substr(pos, length).c_str()));
			pos = i + 1;
			length = 0;
		}
		else
		{
			length++;
		}
	}

	if (length == 0)
		unknownKeyQueryedFlag = true;
	else
		vec.push_back(atoi(val.substr(pos, length).c_str()));

	return vec;
}

std::vector <std::string> CConfigFile::getStringVector(const std::string &key)
{
	std::string val = configData[key];
	std::vector <std::string> vec;
	uint16_t length = 0;
	uint16_t pos = 0;
	uint16_t i;

	for (i = 0; i < val.length(); i++)
	{
		if (val[i] == delimiter)
		{
			vec.push_back(val.substr(pos, length));
			pos = i + 1;
			length = 0;
		}
		else
		{
			length++;
		}
	}

	if (length == 0)
		unknownKeyQueryedFlag = true;
	else
		vec.push_back(val.substr(pos, length));

	return vec;
}



//
// public "set" methods
//
void CConfigFile::setBool(const char *const key, const bool val)
{
	setBool(std::string(key), val);
}

void CConfigFile::setBool(const std::string &key, const bool val)
{
	bool tmpUnknownKeyQueryedFlag = unknownKeyQueryedFlag;
	unknownKeyQueryedFlag = false;
	bool oldVal = getBool(key);

	if ((oldVal != val) || (unknownKeyQueryedFlag))
	{
		modifiedFlag = true;
		storeBool(key, val);
	}

	unknownKeyQueryedFlag = tmpUnknownKeyQueryedFlag;
}

void CConfigFile::setInt32(const char *const key, int32_t val)
{
	setInt32(std::string(key), val);
}

void CConfigFile::setInt32(const std::string &key, int32_t val)
{
	bool tmpUnknownKeyQueryedFlag = unknownKeyQueryedFlag;
	unknownKeyQueryedFlag = false;
	int32_t oldVal = getInt32(key);

	if ((oldVal != val) || (unknownKeyQueryedFlag))
	{
		modifiedFlag = true;
		storeInt32(key, val);
	}

	unknownKeyQueryedFlag = tmpUnknownKeyQueryedFlag;
}

void CConfigFile::setInt64(const char *const key, const int64_t val)
{
	setInt64(std::string(key), val);
}

void CConfigFile::setInt64(const std::string &key, const int64_t val)
{
	bool tmpUnknownKeyQueryedFlag = unknownKeyQueryedFlag;
	unknownKeyQueryedFlag = false;
	int64_t oldVal = getInt64(key);

	if ((oldVal != val) || (unknownKeyQueryedFlag))
	{
		modifiedFlag = true;
		storeInt64(key, val);
	}

	unknownKeyQueryedFlag = tmpUnknownKeyQueryedFlag;
}

void CConfigFile::setString(const char *const key, const std::string &val)
{
	setString(std::string(key), val);
}

void CConfigFile::setString(const std::string &key, const std::string &val)
{
	bool tmpUnknownKeyQueryedFlag = unknownKeyQueryedFlag;
	unknownKeyQueryedFlag = false;
	std::string oldVal = getString(key);

	if ((oldVal != val) || (unknownKeyQueryedFlag))
	{
		modifiedFlag = true;
		storeString(key, val);
	}

	unknownKeyQueryedFlag = tmpUnknownKeyQueryedFlag;
}

void CConfigFile::setInt32Vector(const std::string &key, const std::vector<int32_t> &vec)
{
	bool tmpUnknownKeyQueryedFlag = unknownKeyQueryedFlag;
	unknownKeyQueryedFlag = false;
	std::string oldVal = getString(key);
	std::stringstream s;

	for (std::vector<int32_t>::const_iterator it = vec.begin(); ;)
	{
		if (it == vec.end())
			break;
		s << (*it);
		++it;
		if (it == vec.end())
			break;
		s << delimiter;
	}
	if (oldVal != s.str() || unknownKeyQueryedFlag)
	{
		modifiedFlag = true;
		configData[key] = s.str();
	}
	unknownKeyQueryedFlag = tmpUnknownKeyQueryedFlag;
}

void CConfigFile::setStringVector(const std::string &key, const std::vector<std::string> &vec)
{
	bool tmpUnknownKeyQueryedFlag = unknownKeyQueryedFlag;
	unknownKeyQueryedFlag = false;
	std::string oldVal = getString(key);
	std::string newVal = "";

	for (std::vector<std::string>::const_iterator it = vec.begin(); ;)
	{
		if (it == vec.end())
			break;
		newVal += *it;
		++it;
		if (it == vec.end())
			break;
		newVal += delimiter;
	}
	if (oldVal != newVal || unknownKeyQueryedFlag)
	{
		modifiedFlag = true;
		configData[key] = newVal;
	}
	unknownKeyQueryedFlag = tmpUnknownKeyQueryedFlag;
}

bool CConfigFile::deleteKey(const std::string &key)
{
	bool ret = configData.erase(key) != 0;
	if (ret)
		modifiedFlag = true;
	return ret;
}
