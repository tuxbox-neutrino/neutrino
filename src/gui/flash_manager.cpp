/*
 * flash_manager.cpp - flash images into the slots of a multiboot receiver
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include "flash_manager.h"
#include "filebrowser.h"

#include <driver/record.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/icons.h>
#include <gui/widget/msgbox.h>
#include <gui/widget/progresswindow.h>
#include <system/debug.h>
#include <system/helpers.h>
#include <system/helpers-json.h>
#include <system/httptool.h>
#include <system/locals.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <fstream>
#include <vector>

namespace
{
/* Single-quote shell-escape: wrap value in '...' and replace embedded
 * quotes with '\''. Safe for arbitrary content in /bin/sh. */
std::string shellQuote(const std::string &value)
{
	std::string out;
	out.reserve(value.size() + 2);
	out += '\'';
	for (size_t i = 0; i < value.size(); ++i)
	{
		if (value[i] == '\'')
			out += "'\\''";
		else
			out += value[i];
	}
	out += '\'';
	return out;
}

std::string toLowerCopy(const std::string &value)
{
	std::string lower = value;
	for (size_t i = 0; i < lower.length(); ++i)
		lower[i] = (char)tolower((unsigned char)lower[i]);
	return lower;
}

bool isDirectory(const std::string &path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool isExecutableFile(const std::string &path)
{
	return !path.empty() && access(path.c_str(), X_OK) == 0;
}

std::string joinPath(const std::string &base, const std::string &name)
{
	if (base.empty())
		return name;
	if (base[base.length() - 1] == '/')
		return base + name;
	return base + "/" + name;
}

std::string findOfgwriteHandoff()
{
	static const char *internalPath = "/usr/libexec/tuxbox/ofgwrite-handoff";
	if (isExecutableFile(internalPath))
		return internalPath;

	const std::string fallback = find_executable("ofgwrite_handoff");
	if (!fallback.empty())
		return fallback;

	return find_executable("ofgwrite-handoff");
}

std::string readTextFile(const char *path)
{
	FILE *fp = fopen(path, "r");
	if (!fp)
		return "";

	std::string content;
	char buffer[512];
	size_t bytesRead = 0;
	while ((bytesRead = fread(buffer, 1, sizeof(buffer), fp)) > 0)
		content.append(buffer, bytesRead);

	fclose(fp);
	return content;
}

std::string extractBlkDevParts(const std::string &bootargs)
{
	const std::string key = "blkdevparts=";
	const size_t start = bootargs.find(key);
	if (start == std::string::npos)
		return "";

	size_t end = start + key.length();
	while (end < bootargs.length())
	{
		const char ch = bootargs[end];
		if (ch == '\0' || isspace((unsigned char)ch))
			break;
		++end;
	}

	return bootargs.substr(start + key.length(), end - start - key.length());
}

std::string partitionDeviceForLabel(const std::string &blkdevparts, const char *label)
{
	size_t devicePos = 0;
	while (devicePos <= blkdevparts.length())
	{
		const size_t deviceEnd = blkdevparts.find(';', devicePos);
		const std::string deviceSpec = blkdevparts.substr(devicePos, deviceEnd == std::string::npos ? std::string::npos : deviceEnd - devicePos);
		const size_t colon = deviceSpec.find(':');
		if (colon != std::string::npos)
		{
			const std::string deviceName = deviceSpec.substr(0, colon);
			std::string devicePrefix = "/dev/" + deviceName;
			if (!deviceName.compare(0, 6, "mmcblk") || !deviceName.compare(0, 4, "nvme") || !deviceName.compare(0, 4, "loop"))
				devicePrefix += "p";

			const std::string partitions = deviceSpec.substr(colon + 1);
			size_t partitionPos = 0;
			int partitionIndex = 0;
			while (partitionPos <= partitions.length())
			{
				const size_t partitionEnd = partitions.find(',', partitionPos);
				const std::string partitionSpec = partitions.substr(partitionPos, partitionEnd == std::string::npos ? std::string::npos : partitionEnd - partitionPos);
				++partitionIndex;

				const size_t nameStart = partitionSpec.find('(');
				const size_t nameEnd = partitionSpec.find(')', nameStart == std::string::npos ? 0 : nameStart + 1);
				if (nameStart != std::string::npos && nameEnd != std::string::npos)
				{
					const std::string partitionName = partitionSpec.substr(nameStart + 1, nameEnd - nameStart - 1);
					if (partitionName == label)
						return devicePrefix + to_string(partitionIndex);
				}

				if (partitionEnd == std::string::npos)
					break;
				partitionPos = partitionEnd + 1;
			}
		}

		if (deviceEnd == std::string::npos)
			break;
		devicePos = deviceEnd + 1;
	}

	return "";
}

std::string findPartitionDeviceByLabel(const char *label)
{
	static const char *bootargFiles[] = {
		"/sys/firmware/devicetree/base/chosen/bootargs",
		"/proc/cmdline"
	};

	for (size_t i = 0; i < sizeof(bootargFiles) / sizeof(bootargFiles[0]); ++i)
	{
		const std::string bootargs = readTextFile(bootargFiles[i]);
		if (bootargs.empty())
			continue;

		const std::string blkdevparts = extractBlkDevParts(bootargs);
		if (blkdevparts.empty())
			continue;

		const std::string device = partitionDeviceForLabel(blkdevparts, label);
		if (!device.empty())
			return device;
	}

	return "";
}

neutrino_locale_t resultLocale(int exitCode)
{
	switch (exitCode)
	{
		case 0:
			return LOCALE_FLASHMANAGER_SUCCESS;
		case 2:
			return LOCALE_FLASHMANAGER_ERROR_INPUT;
		case 3:
			return LOCALE_FLASHMANAGER_ERROR_PREFLIGHT;
		case 4:
			return LOCALE_FLASHMANAGER_ERROR_WRITE;
		case 5:
			return LOCALE_FLASHMANAGER_ERROR_VERIFY;
		case 6:
			return LOCALE_FLASHMANAGER_ERROR_ACTIVE_SLOT;
		case 127:
			return LOCALE_FLASHMANAGER_ERROR_NO_BACKEND;
		default:
			return LOCALE_FLASHMANAGER_ERROR_GENERIC;
	}
}

std::string trimWhitespace(const std::string &s)
{
	size_t first = 0;
	while (first < s.length() && isspace((unsigned char)s[first]))
		++first;
	size_t last = s.length();
	while (last > first && isspace((unsigned char)s[last - 1]))
		--last;
	return s.substr(first, last - first);
}

bool parseKeyValueFile(const std::string &path, std::map<std::string, std::string> &keys)
{
	FILE *fp = fopen(path.c_str(), "r");
	if (!fp)
		return false;

	char line[1024];
	while (fgets(line, sizeof(line), fp))
	{
		std::string l = line;
		size_t hash = l.find('#');
		if (hash != std::string::npos)
			l = l.substr(0, hash);
		size_t eq = l.find('=');
		if (eq == std::string::npos)
			continue;
		std::string k = trimWhitespace(l.substr(0, eq));
		std::string v = trimWhitespace(l.substr(eq + 1));
		if (v.length() >= 2 && v[0] == '"' && v[v.length() - 1] == '"')
			v = v.substr(1, v.length() - 2);
		if (!k.empty())
			keys[k] = v;
	}
	fclose(fp);
	return true;
}

std::string mapValue(const std::map<std::string, std::string> &values, const char *key)
{
	std::map<std::string, std::string>::const_iterator it = values.find(key);
	return it == values.end() ? std::string() : it->second;
}

bool hasCommandLineValue(const std::string &content, const char *key, const std::string &value)
{
	const std::string prefix = key;
	size_t pos = 0;
	while (pos < content.length())
	{
		while (pos < content.length() && (content[pos] == '\0' || isspace((unsigned char)content[pos])))
			++pos;

		const size_t tokenStart = pos;
		while (pos < content.length() && content[pos] != '\0' && !isspace((unsigned char)content[pos]))
			++pos;

		const size_t tokenLen = pos - tokenStart;
		if (tokenLen == prefix.length() + value.length()
			&& content.compare(tokenStart, prefix.length(), prefix) == 0
			&& content.compare(tokenStart + prefix.length(), value.length(), value) == 0)
			return true;
	}

	return false;
}

std::string joinUrl(const std::string &base, const std::string &path)
{
	if (base.empty())
		return path;
	if (path.empty())
		return base;
	bool baseSlash = base[base.length() - 1] == '/';
	bool pathSlash = path[0] == '/';
	if (baseSlash && pathSlash)
		return base + path.substr(1);
	if (!baseSlash && !pathSlash)
		return base + "/" + path;
	return base + path;
}

bool isPlaceholderServiceKey(const std::string &key)
{
	if (key.empty())
		return true;

	bool allX = key.length() >= 8;
	for (size_t i = 0; i < key.length(); ++i)
	{
		if (key[i] != 'X' && key[i] != 'x')
		{
			allX = false;
			break;
		}
	}
	return allX;
}

std::string hostFromUrl(const std::string &url)
{
	size_t pos = url.find("://");
	pos = (pos == std::string::npos) ? 0 : pos + 3;
	size_t end = url.find_first_of("/?#", pos);
	std::string hostport = url.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
	if (hostport.empty())
		return "";

	if (hostport[0] == '[')
	{
		size_t close = hostport.find(']');
		return close == std::string::npos ? hostport : hostport.substr(1, close - 1);
	}

	size_t colon = hostport.find(':');
	return colon == std::string::npos ? hostport : hostport.substr(0, colon);
}

bool isPrivateIpv4Host(const std::string &host)
{
	int parts[4] = {0, 0, 0, 0};
	size_t pos = 0;
	for (int i = 0; i < 4; ++i)
	{
		if (pos >= host.length())
			return false;
		char *endptr = NULL;
		long value = strtol(host.c_str() + pos, &endptr, 10);
		if (endptr == host.c_str() + pos || value < 0 || value > 255)
			return false;
		parts[i] = (int)value;
		pos = (size_t)(endptr - host.c_str());
		if (i < 3)
		{
			if (pos >= host.length() || host[pos] != '.')
				return false;
			++pos;
		}
	}
	if (pos != host.length())
		return false;

	return parts[0] == 10
		|| parts[0] == 127
		|| (parts[0] == 192 && parts[1] == 168)
		|| (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31)
		|| (parts[0] == 169 && parts[1] == 254);
}

bool isLocalFeedUrl(const std::string &url)
{
	const std::string host = toLowerCopy(hostFromUrl(url));
	if (host.empty())
		return false;
	if (host == "localhost" || host == "::1")
		return true;
	if (host.length() > 6 && host.compare(host.length() - 6, 6, ".local") == 0)
		return true;
	if (host.find('.') == std::string::npos && host.find(':') == std::string::npos)
		return true;
	return isPrivateIpv4Host(host);
}

std::string toLowerHex(const std::string &s)
{
	std::string r;
	r.reserve(s.length());
	for (size_t i = 0; i < s.length(); ++i)
		r.push_back((char)tolower((unsigned char)s[i]));
	return r;
}

std::string computeSha256(const std::string &filePath)
{
	const std::string sha256Cmd = find_executable("sha256sum");
	if (sha256Cmd.empty())
		return "";

	std::string quoted = filePath;
	for (size_t i = 0; i < quoted.length(); ++i)
	{
		if (quoted[i] == '\'' || quoted[i] == '"' || quoted[i] == '`' || quoted[i] == '\\' || quoted[i] == '$')
			return "";
	}

	std::string command = sha256Cmd + " '" + filePath + "'";
	FILE *pipe = popen(command.c_str(), "r");
	if (!pipe)
		return "";

	char buf[160] = {0};
	const char *ok = fgets(buf, sizeof(buf), pipe);
	pclose(pipe);
	if (!ok)
		return "";

	std::string line = buf;
	size_t sp = line.find_first_of(" \t");
	if (sp == std::string::npos || sp < 64)
		return "";
	return toLowerHex(line.substr(0, 64));
}
}

CFlashManager::CFlashManager()
{
	width = 40;
	activeSlot = -1;
	selectedSlot = -1;
	bootMountedByManager = false;
	ofgwriteHandoff = findOfgwriteHandoff();
	bootDir.clear();
}

bool CFlashManager::isOfgwriteFlashAvailable()
{
	std::map<std::string, std::string> profile;
	if (!parseKeyValueFile("/etc/tuxbox/flash-machine-profile.conf", profile))
		return false;
	return !findOfgwriteHandoff().empty()
		&& profile["FLASH_MACHINE_CAP_OFGWRITE"] == "1";
}

bool CFlashManager::isLegacyFlashAvailable()
{
	return !isOfgwriteFlashAvailable();
}

bool CFlashManager::isFlashAllowedNow()
{
	return !CRecordManager::getInstance()->RecordingStatus()
		|| CRecordManager::getInstance()->TimeshiftOnly();
}

bool CFlashManager::checkPrerequisites()
{
	ofgwriteHandoff = findOfgwriteHandoff();

	if (ofgwriteHandoff.empty())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_NO_BACKEND));
		return false;
	}

	if (!loadMachineProfile() || !machineProfileSupportsOfgwrite())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_PREFLIGHT));
		return false;
	}

	if (CRecordManager::getInstance()->RecordingStatus() && !CRecordManager::getInstance()->TimeshiftOnly())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING));
		return false;
	}

	if (!ensureBootMount() || countSlots() <= 0)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	return true;
}

bool CFlashManager::loadMachineProfile()
{
	machineProfileKeys.clear();
	if (!parseKeyValueFile("/etc/tuxbox/flash-machine-profile.conf", machineProfileKeys))
		return false;

	static const char *requiredKeys[] = {
		"FLASH_MACHINE",
		"FLASH_IMAGE_DIR",
		"FLASH_MTD_KERNEL",
		"FLASH_MTD_ROOTFS",
		"FLASH_KERNEL_FILE",
		"FLASH_ROOTFS_FILE",
		"FLASH_IMAGE_FSTYPES",
		"FLASH_MACHINE_CAP_OFGWRITE"
	};

	for (size_t i = 0; i < sizeof(requiredKeys) / sizeof(requiredKeys[0]); ++i)
	{
		if (machineProfileKeys[requiredKeys[i]].empty())
		{
			dprintf(DEBUG_NORMAL, "[flash_manager] machine profile missing %s\n", requiredKeys[i]);
			return false;
		}
	}
	return true;
}

bool CFlashManager::machineProfileSupportsOfgwrite() const
{
	std::map<std::string, std::string>::const_iterator it = machineProfileKeys.find("FLASH_MACHINE_CAP_OFGWRITE");
	return it != machineProfileKeys.end() && it->second == "1";
}

int CFlashManager::profileSlotCount() const
{
	std::map<std::string, std::string>::const_iterator it = machineProfileKeys.find("FLASH_SLOT_COUNT");
	if (it == machineProfileKeys.end() || it->second.empty())
		return 0;

	char *endptr = NULL;
	errno = 0;
	long value = strtol(it->second.c_str(), &endptr, 10);
	if (errno != 0 || endptr == it->second.c_str() || value < 1 || value > 31)
		return 0;
	return (int)value;
}

bool CFlashManager::ensureBootMount()
{
	std::vector<std::string> dirs;
	const std::string profileBootDir = mapValue(machineProfileKeys, "FLASH_BOOT_DIR_PATH");
	if (!profileBootDir.empty())
		dirs.push_back(profileBootDir);
	dirs.push_back("/media/boot-mmcblk0p1");
	dirs.push_back("/boot");
	dirs.push_back("/media/boot");

	for (size_t i = 0; i < dirs.size(); ++i)
	{
		if (!isDirectory(dirs[i]))
			continue;
		bootDir = dirs[i];
		std::string startupPath;
		if (startupFileForSlot(1, startupPath))
			return true;
	}

	if (mkdir("/boot", 0755) != 0 && errno != EEXIST)
		return false;

	const std::string mountCmd = find_executable("mount");
	if (mountCmd.empty())
		return false;

	static const char *partitionLabels[] = {
		"bootoptions",
		"boot"
	};

	for (size_t i = 0; i < sizeof(partitionLabels) / sizeof(partitionLabels[0]); ++i)
	{
		const std::string device = findPartitionDeviceByLabel(partitionLabels[i]);
		if (device.empty())
			continue;

		if (my_system(3, mountCmd.c_str(), device.c_str(), "/boot") != 0)
			continue;

		bootMountedByManager = true;
		bootDir = "/boot";
		std::string startupPath;
		if (startupFileForSlot(1, startupPath))
			return true;

		cleanupBootMount();
	}

	return false;
}

bool CFlashManager::startupFileForSlot(int slot, std::string &startupPath) const
{
	if (slot <= 0 || bootDir.empty())
		return false;

	const std::string slotArg = to_string(slot);
	std::vector<std::string> names;

	names.push_back("STARTUP_LINUX_" + slotArg + "_BOXMODE_1");
	names.push_back("STARTUP_LINUX_" + slotArg + "_BOXMODE_12");
	names.push_back("STARTUP_LINUX_" + slotArg);
	if (g_info.hw_caps && g_info.hw_caps->startup_file[0])
	{
		const std::string startupBase = g_info.hw_caps->startup_file;
		names.push_back(startupBase + "_" + slotArg);
	}
	names.push_back("STARTUP_" + slotArg);

	for (size_t i = 0; i < names.size(); ++i)
	{
		const std::string candidate = joinPath(bootDir, names[i]);
		if (file_exists(candidate.c_str()))
		{
			startupPath = candidate;
			return true;
		}
	}

	const std::string genericStartup = joinPath(bootDir, "STARTUP");
	if (!file_exists(genericStartup.c_str()))
		return false;

	const std::string rootfsPrefix = mapValue(machineProfileKeys, "FLASH_ROOTFS_SUBDIR_PREFIX").empty()
		? std::string("linuxrootfs")
		: mapValue(machineProfileKeys, "FLASH_ROOTFS_SUBDIR_PREFIX");
	const std::string expected = rootfsPrefix + slotArg;
	const std::string content = readTextFile(genericStartup.c_str());
	if (!hasCommandLineValue(content, "rootsubdir=", expected))
		return false;

	startupPath = genericStartup;
	return true;
}

/* Count contiguous multiboot slots via known STARTUP layout variants.
 * Gaps are not supported: if slot 2 is missing, slot 3+ are ignored. */
int CFlashManager::countSlots()
{
	const int profileSlots = profileSlotCount();
	if (profileSlots > 0)
		return profileSlots;

	if (bootDir.empty())
		return 0;

	int slots = 0;
	for (int i = 1; i < 32; ++i)
	{
		std::string startupPath;
		if (!startupFileForSlot(i, startupPath))
			break;
		slots = i;
	}
	return slots;
}

bool CFlashManager::hasSuffix(const std::string &value, const std::string &suffix) const
{
	const std::string lowerValue = toLowerCopy(value);
	const std::string lowerSuffix = toLowerCopy(suffix);

	if (lowerValue.length() < lowerSuffix.length())
		return false;
	return lowerValue.compare(lowerValue.length() - lowerSuffix.length(), lowerSuffix.length(), lowerSuffix) == 0;
}

bool CFlashManager::isSupportedArchive(const std::string &archivePath) const
{
	return hasSuffix(archivePath, ".zip")
		|| hasSuffix(archivePath, ".tgz")
		|| hasSuffix(archivePath, ".tar.gz")
		|| hasSuffix(archivePath, ".tar.bz2")
		|| hasSuffix(archivePath, ".tar.xz");
}

bool CFlashManager::selectImageFile(std::string &selectedFile)
{
	CFileBrowser browser;
	CFileFilter filter;

	filter.addFilter(".zip");
	filter.addFilter(".tgz");
	filter.addFilter(".tar.gz");
	filter.addFilter(".tar.bz2");
	filter.addFilter(".tar.xz");
	browser.Filter = &filter;

	std::string startDir = g_settings.update_dir;
	if (startDir.empty() || !isDirectory(startDir))
		startDir = "/media";

	if (!browser.exec(startDir.c_str()))
		return false;

	CFile *fileSelected = browser.getSelectedFile();
	if (!fileSelected)
		return false;

	selectedFile = fileSelected->Name;
	if (!file_exists(selectedFile.c_str()))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE));
		return false;
	}

	if (!isSupportedArchive(selectedFile))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	return true;
}

int CFlashManager::selectSlot(int currentActiveSlot, int slotCount)
{
	if (slotCount <= 0)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return -1;
	}

	int selection = -1;
	CMenuSelectorTarget selector(&selection);
	CMenuWidget menu(LOCALE_FLASHMANAGER_SELECT_SLOT, NEUTRINO_ICON_UPDATE);
	menu.addItem(GenericMenuSeparator);

	for (int i = 1; i <= slotCount; ++i)
	{
		std::string title = g_Locale->getText(LOCALE_FLASHMANAGER_SLOT);
		title += " ";
		title += to_string(i);

		std::string actionKey = to_string(i);
		CMenuForwarder *item = new CMenuForwarder(title.c_str(), true, NULL, &selector, actionKey.c_str(), CRCInput::convertDigitToKey(i));
		item->iconName_Info_right = (i == currentActiveSlot) ? NEUTRINO_ICON_MARKER_DIALOG_OK : NULL;
		menu.addItem(item, i == currentActiveSlot);
	}

	menu.enableSaveScreen(true);
	menu.exec(NULL, "");
	return selection;
}

bool CFlashManager::confirmFlash(int currentSelectedSlot, int currentActiveSlot)
{
	const neutrino_locale_t text = (currentSelectedSlot == currentActiveSlot)
		? LOCALE_FLASHMANAGER_CONFIRM_ACTIVE
		: LOCALE_FLASHMANAGER_CONFIRM_INACTIVE;
	const CMsgBox::msg_result_t defaultResult = (currentSelectedSlot == currentActiveSlot)
		? CMsgBox::mbrNo
		: CMsgBox::mbrYes;

	return ShowMsg(LOCALE_FLASHMANAGER_HEAD, text, defaultResult, CMsgBox::mbYes | CMsgBox::mbNo, NEUTRINO_ICON_UPDATE) == CMsgBox::mbrYes;
}

int CFlashManager::confirmSettingsRestore()
{
	const int result = ShowMsg(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHUPDATE_APPLY_SETTINGS,
		CMsgBox::mbrYes, CMsgBox::mbYes | CMsgBox::mbNo | CMsgBox::mbCancel,
		NEUTRINO_ICON_UPDATE);
	if (result == CMsgBox::mbrYes)
		return 1;
	if (result == CMsgBox::mbrNo)
		return 0;
	return -1;
}

void CFlashManager::cleanupBootMount()
{
	if (!bootMountedByManager)
		return;

	const std::string umountCmd = find_executable("umount");
	if (!umountCmd.empty())
		my_system(2, umountCmd.c_str(), "/boot");

	bootMountedByManager = false;
	bootDir.clear();
}

int CFlashManager::flashSlot(int slot, const std::string &archivePath, bool allowActiveSlot, bool restoreSettings)
{
	const std::string slotArg = to_string(slot);

	/* Neutrino calls only the internal ofgwrite handoff; /usr/bin/flash is
	 * meant for scripts and plugins and is not called here. */
	std::string cmd;
	if (allowActiveSlot)
		cmd += "FLASH_ALLOW_ACTIVE_SLOT=1 ";
	cmd += "FLASH_RESTORE_SETTINGS=";
	cmd += restoreSettings ? "1 " : "0 ";
	cmd += shellQuote(ofgwriteHandoff);
	cmd += " --slot ";
	cmd += shellQuote(slotArg);
	cmd += " --archive ";
	cmd += shellQuote(archivePath);
	cmd += " --machine-progress";
	if (allowActiveSlot)
		cmd += " --allow-active-slot";
	cmd += " 2>&1";

	CProgressWindow progress;
	progress.showHeader(false);
	progress.setTitle(LOCALE_FLASHMANAGER_HEAD);
	progress.paint();
	progress.showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHMANAGER_STARTING));

	FILE *pipe = popen(cmd.c_str(), "r");
	if (!pipe)
	{
		progress.hide();
		dprintf(DEBUG_NORMAL, "[flash_manager] popen failed for ofgwrite handoff\n");
		CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_STARTING);
		hintBox.paint();
		std::string fallbackCmd = shellQuote(ofgwriteHandoff)
			+ " --slot " + shellQuote(slotArg)
			+ " --archive " + shellQuote(archivePath);
		if (allowActiveSlot)
			fallbackCmd += " --allow-active-slot";
		if (!restoreSettings)
			fallbackCmd = "FLASH_RESTORE_SETTINGS=0 " + fallbackCmd;
		const int rc = my_system(3, "/bin/sh", "-c", fallbackCmd.c_str());
		hintBox.hide();
		return rc;
	}

	int lastTotal = 0;
	int lastPercent = -1;
	std::string currentStage;

	char line[512];
	while (fgets(line, sizeof(line), pipe) != NULL)
	{
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = '\0';
		dprintf(DEBUG_INFO, "[flash_manager] ofgwrite: %s\n", line);

		if (strncmp(line, "PROGRESS ", 9) != 0)
			continue;

		if (strcmp(line, "PROGRESS done") == 0)
		{
			progress.showGlobalStatus(100);
			progress.showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_DONE));
			continue;
		}

		/* Parse: PROGRESS step=N/M percent=P stage=<name> */
		int step = 0, total = 0, percent = 0;
		char stage[128] = {0};
		if (sscanf(line, "PROGRESS step=%d/%d percent=%d stage=%127s",
			   &step, &total, &percent, stage) >= 3)
		{
			if (total > 0)
				lastTotal = total;
			if (lastTotal > 0 && step >= 1)
			{
				const int globalPercent = ((step - 1) * 100 + percent) / lastTotal;
				progress.showGlobalStatus(globalPercent);
			}
			progress.showLocalStatus(percent);

			const std::string newStage = stage;
			if (newStage != currentStage)
			{
				currentStage = newStage;
				std::string label;
				if (lastTotal > 0)
				{
					char buf[64];
					snprintf(buf, sizeof(buf), "[%d/%d] ", step, lastTotal);
					label = buf;
				}
				label += currentStage;
				progress.showStatusMessageUTF(label);
			}
			lastPercent = percent;
		}
	}

	const int waitStatus = pclose(pipe);
	int rc = -1;
	if (WIFEXITED(waitStatus))
		rc = WEXITSTATUS(waitStatus);

	progress.hide();
	(void)lastPercent;
	return rc;
}

int CFlashManager::flashActiveSlot(int slot, const std::string &archivePath, bool restoreSettings)
{
	CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_HANDOFF_ACTIVE);
	hintBox.paint();
	const std::string slotArg = to_string(slot);
	std::string cmd = "FLASH_ALLOW_ACTIVE_SLOT=1 ";
	cmd += "FLASH_RESTORE_SETTINGS=";
	cmd += restoreSettings ? "1 " : "0 ";
	cmd += shellQuote(ofgwriteHandoff);
	cmd += " --slot ";
	cmd += shellQuote(slotArg);
	cmd += " --archive ";
	cmd += shellQuote(archivePath);
	cmd += " --allow-active-slot";
	const int rc = my_system(3, "/bin/sh", "-c", cmd.c_str());
	hintBox.hide();
	return rc;
}

bool CFlashManager::switchStartupAndReboot()
{
	if (selectedSlot <= 0)
		return false;

	std::string startupNew;
	if (!startupFileForSlot(selectedSlot, startupNew))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	const std::string startupTarget = joinPath(bootDir, "STARTUP");
	CFileHelpers fileHelpers;
	if (startupNew != startupTarget && !fileHelpers.copyFile(startupNew.c_str(), startupTarget.c_str()))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_WRITE));
		return false;
	}

	CNeutrinoApp::getInstance()->exec(NULL, "reboot");
	return true;
}

void CFlashManager::showResult(int exitCode)
{
	if (exitCode == 0)
	{
		std::string text = g_Locale->getText(LOCALE_FLASHMANAGER_SUCCESS);
		text += "\n\n";
		text += g_Locale->getText(LOCALE_FLASHMANAGER_REBOOT_NOW);

		if (ShowMsg(LOCALE_FLASHMANAGER_HEAD, text, CMsgBox::mbrYes, CMsgBox::mbYes | CMsgBox::mbNo, NEUTRINO_ICON_UPDATE) == CMsgBox::mbrYes)
			switchStartupAndReboot();
		return;
	}

	DisplayErrorMessage(g_Locale->getText(resultLocale(exitCode)));
}

bool CFlashManager::readImageVersionKeys()
{
	imageVersionKeys.clear();
	if (!parseKeyValueFile("/etc/image-version", imageVersionKeys))
		return false;
	return !imageVersionKeys["image_update_url"].empty();
}

std::string CFlashManager::resolveServiceKey() const
{
	std::map<std::string, std::string>::const_iterator it = imageVersionKeys.find("image_service_key");
	if (it != imageVersionKeys.end() && !isPlaceholderServiceKey(it->second))
		return it->second;
#ifdef ONLINE_SERVICE_KEY
	if (ONLINE_SERVICE_KEY[0] != '\0' && !isPlaceholderServiceKey(ONLINE_SERVICE_KEY))
		return std::string(ONLINE_SERVICE_KEY);
#endif
	if (isLocalFeedUrl(imageVersionKeys.count("image_update_url") ? imageVersionKeys.at("image_update_url") : std::string()))
		return "LOCAL_SERVICE_KEY";
	return "";
}

bool CFlashManager::fetchManifest(const std::string &serviceKey, Json::Value &manifest)
{
	const std::string updateUrl = imageVersionKeys["image_update_url"];
	const std::string manifestFile = imageVersionKeys.count("image_manifest_file")
		? imageVersionKeys["image_manifest_file"] : std::string("manifest.json");
	if (updateUrl.empty() || manifestFile.empty())
		return false;

	const std::string manifestUrl = joinUrl(updateUrl, manifestFile);

	CHTTPTool http;
	if (!serviceKey.empty())
		http.setExtraHeader("X-Tuxbox-Service-Key: " + serviceKey);

	std::string jsonText = http.downloadString(manifestUrl, -1, 5000, 30);
	if (jsonText.empty())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest fetch failed for %s (http %ld)\n",
			manifestUrl.c_str(), http.getLastHttpCode());
		return false;
	}

	std::string errMsg;
	if (!parseJsonFromString(jsonText, &manifest, &errMsg))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest parse error: %s\n", errMsg.c_str());
		return false;
	}
	return true;
}

bool CFlashManager::manifestMatchesLocal(const Json::Value &manifest, std::string &mismatchReason) const
{
	const std::string localMachine = imageVersionKeys.count("machine")
		? imageVersionKeys.at("machine") : std::string();
	const std::string localImagedir = imageVersionKeys.count("imagedir")
		? imageVersionKeys.at("imagedir") : std::string();
	const std::string localDistro = imageVersionKeys.count("distro")
		? imageVersionKeys.at("distro") : std::string();

	if (!localMachine.empty() && manifest.isMember("machine")
		&& manifest["machine"].asString() != localMachine)
	{
		mismatchReason = "machine " + manifest["machine"].asString() + " != " + localMachine;
		return false;
	}
	if (!localImagedir.empty() && manifest.isMember("imagedir")
		&& manifest["imagedir"].asString() != localImagedir)
	{
		mismatchReason = "imagedir " + manifest["imagedir"].asString() + " != " + localImagedir;
		return false;
	}
	if (!localDistro.empty() && manifest.isMember("distro")
		&& manifest["distro"].asString() != localDistro)
	{
		mismatchReason = "distro " + manifest["distro"].asString() + " != " + localDistro;
		return false;
	}
	return true;
}

bool CFlashManager::pickPrimaryArchive(const Json::Value &manifest, std::string &name, std::string &sha256Hex) const
{
	if (!manifest.isMember("files") || !manifest["files"].isArray() || manifest["files"].empty())
		return false;

	const Json::Value &files = manifest["files"];
	const std::string preferredName = imageVersionKeys.count("image_file_name")
		? imageVersionKeys.at("image_file_name") : std::string();

	int primaryIndex = 0;
	if (!preferredName.empty())
	{
		for (Json::ArrayIndex i = 0; i < files.size(); ++i)
		{
			if (files[i].isMember("name") && files[i]["name"].asString() == preferredName)
			{
				primaryIndex = (int)i;
				break;
			}
		}
	}

	const Json::Value &entry = files[primaryIndex];
	if (!entry.isMember("name") || !entry.isMember("sha256"))
		return false;

	name = entry["name"].asString();
	sha256Hex = toLowerHex(entry["sha256"].asString());
	return !name.empty() && sha256Hex.length() == 64;
}

bool CFlashManager::downloadAndVerify(const std::string &url, const std::string &serviceKey,
                                      const std::string &destPath, const std::string &expectedSha256)
{
	CProgressWindow progress;
	progress.showHeader(false);
	progress.setTitle(LOCALE_FLASHMANAGER_ONLINE_HEAD);
	progress.paint();
	progress.showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_DOWNLOADING));
	progress.showGlobalStatus(0);
	progress.showLocalStatus(0);

	CHTTPTool http;
	http.setStatusViewer(&progress);
	if (!serviceKey.empty())
		http.setExtraHeader("X-Tuxbox-Service-Key: " + serviceKey);

	/* Download occupies 0-90% of the global bar. */
	const bool dlOk = http.downloadFile(url, destPath.c_str(), 90, 10000, 1800);
	if (!dlOk)
	{
		progress.hide();
		dprintf(DEBUG_NORMAL, "[flash_manager] archive download failed for %s (http %ld)\n",
			url.c_str(), http.getLastHttpCode());
		unlink(destPath.c_str());
		return false;
	}

	/* Verify step: shared with download in the same progress window. */
	progress.showGlobalStatus(90);
	progress.showLocalStatus(0);
	progress.showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_VERIFYING));

	const std::string actual = computeSha256(destPath);
	progress.showLocalStatus(100);
	progress.showGlobalStatus(100);
	progress.hide();

	if (actual.empty())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] sha256 computation failed for %s\n", destPath.c_str());
		return false;
	}
	if (actual != toLowerHex(expectedSha256))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] sha256 mismatch: got %s, expected %s\n",
			actual.c_str(), expectedSha256.c_str());
		return false;
	}
	return true;
}

bool CFlashManager::confirmOnlineUpdate(const Json::Value &manifest, const std::string &archiveName)
{
	std::string text = g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_CONFIRM);
	text += "\n\n";

	const std::string localVersion = imageVersionKeys.count("image_version")
		? imageVersionKeys.at("image_version") : std::string();
	const std::string localBuild = imageVersionKeys.count("build_date")
		? imageVersionKeys.at("build_date") : std::string();

	if (!localVersion.empty() || !localBuild.empty())
	{
		text += "Installed: ";
		text += localVersion.empty() ? "?" : localVersion;
		if (!localBuild.empty()) {
			text += " (";
			text += localBuild;
			text += ")";
		}
		text += "\n";
	}

	const std::string remoteVersion = manifest.isMember("image_version")
		? manifest["image_version"].asString() : std::string();
	const std::string remoteBuild = manifest.isMember("build_date")
		? manifest["build_date"].asString() : std::string();

	text += "Available: ";
	text += remoteVersion.empty() ? "?" : remoteVersion;
	if (!remoteBuild.empty()) {
		text += " (";
		text += remoteBuild;
		text += ")";
	}
	text += "\n";

	text += "Archive: ";
	text += archiveName;

	return ShowMsg(LOCALE_FLASHMANAGER_ONLINE_HEAD, text, CMsgBox::mbrNo,
		CMsgBox::mbYes | CMsgBox::mbNo, NEUTRINO_ICON_UPDATE) == CMsgBox::mbrYes;
}

int CFlashManager::execOnline()
{
	selectedSlot = -1;
	activeSlot = -1;
	cleanupBootMount();

	if (!checkPrerequisites())
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	if (!readImageVersionKeys())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_NO_URL));
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	Json::Value manifest;
	{
		CHintBox hintBox(LOCALE_FLASHMANAGER_ONLINE_HEAD, LOCALE_FLASHMANAGER_ONLINE_FETCHING);
		hintBox.paint();
		const std::string serviceKey = resolveServiceKey();
		const bool ok = fetchManifest(serviceKey, manifest);
		hintBox.hide();
		if (!ok)
		{
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHUPDATE_GETINFOFILEERROR));
			cleanupBootMount();
			return menu_return::RETURN_REPAINT;
		}
	}

	std::string mismatchReason;
	if (!manifestMatchesLocal(manifest, mismatchReason))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest mismatch: %s\n", mismatchReason.c_str());
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	std::string archiveName;
	std::string archiveSha256;
	if (!pickPrimaryArchive(manifest, archiveName, archiveSha256))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	activeSlot = getActivePartition();
	if (activeSlot <= 0)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	selectedSlot = selectSlot(activeSlot, countSlots());
	if (selectedSlot <= 0)
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	if (!confirmOnlineUpdate(manifest, archiveName))
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	const int restoreChoice = confirmSettingsRestore();
	if (restoreChoice < 0)
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}
	const bool restoreSettings = restoreChoice == 1;

	std::string archivePath = "/tmp/flash-manager-online-" + to_string((int)time(NULL)) + "-" + archiveName;
	const std::string archiveUrl = joinUrl(imageVersionKeys["image_update_url"], archiveName);
	const std::string serviceKey = resolveServiceKey();

	if (!downloadAndVerify(archiveUrl, serviceKey, archivePath, archiveSha256))
	{
		unlink(archivePath.c_str());
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_VERIFY));
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	if (selectedSlot == activeSlot)
	{
		const int rc = flashActiveSlot(selectedSlot, archivePath, restoreSettings);
		cleanupBootMount();
		if (rc == 0)
			return menu_return::RETURN_EXIT_ALL;

		showResult(rc);
		return menu_return::RETURN_REPAINT;
	}

	const int rc = flashSlot(selectedSlot, archivePath, false, restoreSettings);
	if (rc == 0)
		unlink(archivePath.c_str());
	showResult(rc);
	cleanupBootMount();
	return menu_return::RETURN_REPAINT;
}

int CFlashManager::exec(CMenuTarget *parent, const std::string &actionKey)
{
	if (parent)
		parent->hide();

	if (actionKey == "online")
		return execOnline();

	selectedSlot = -1;
	activeSlot = -1;
	cleanupBootMount();

	if (!checkPrerequisites())
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	std::string archivePath;
	if (!selectImageFile(archivePath))
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	activeSlot = getActivePartition();
	if (activeSlot <= 0)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	selectedSlot = selectSlot(activeSlot, countSlots());
	if (selectedSlot <= 0)
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	if (!confirmFlash(selectedSlot, activeSlot))
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	const int restoreChoice = confirmSettingsRestore();
	if (restoreChoice < 0)
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}
	const bool restoreSettings = restoreChoice == 1;

	if (selectedSlot == activeSlot)
	{
		/* Active slot: hand the raw archive to the ofgwrite handoff. The
		 * backend unpacks it and ofgwrite reboots the box, so nothing is
		 * extracted here. */
		const int rc = flashActiveSlot(selectedSlot, archivePath, restoreSettings);
		cleanupBootMount();
		if (rc == 0)
			return menu_return::RETURN_EXIT_ALL;

		showResult(rc);
		return menu_return::RETURN_REPAINT;
	}

	const int rc = flashSlot(selectedSlot, archivePath, false, restoreSettings);
	showResult(rc);
	cleanupBootMount();
	return menu_return::RETURN_REPAINT;
}
