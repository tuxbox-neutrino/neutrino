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
#include <system/debug.h>
#include <system/helpers.h>
#include <system/locals.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <vector>

namespace
{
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

bool isCurrentOrParentDir(const char *name)
{
	return !strcmp(name, ".") || !strcmp(name, "..");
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
}

CFlashManager::CFlashManager()
{
	width = 40;
	activeSlot = -1;
	selectedSlot = -1;
	bootMountedByManager = false;
	flashDispatcher = find_executable("flash");
	ofgwriteCaller = find_executable("ofgwrite_caller");
}

bool CFlashManager::isAvailable()
{
	return !find_executable("flash").empty() && !find_executable("ofgwrite_caller").empty();
}

bool CFlashManager::checkPrerequisites()
{
	flashDispatcher = find_executable("flash");
	ofgwriteCaller = find_executable("ofgwrite_caller");

	if (flashDispatcher.empty() || ofgwriteCaller.empty())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_NO_BACKEND));
		return false;
	}

	if (CRecordManager::getInstance()->RecordingStatus() && !CRecordManager::getInstance()->TimeshiftOnly())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING));
		return false;
	}

	if (!g_info.hw_caps || !g_info.hw_caps->startup_file[0] || !ensureBootMount() || countSlots() <= 0)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	return true;
}

bool CFlashManager::ensureBootMount()
{
	if (!g_info.hw_caps || !g_info.hw_caps->startup_file[0])
		return false;

	std::string startupFile = "/boot/";
	startupFile += g_info.hw_caps->startup_file;
	startupFile += "_1";
	if (file_exists(startupFile.c_str()))
		return true;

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
		if (file_exists(startupFile.c_str()))
			return true;

		cleanupBootMount();
	}

	return false;
}

/* Count contiguous multiboot slots (STARTUP_1 .. STARTUP_n).
 * Gaps are not supported: if STARTUP_2 is missing, STARTUP_3+ are ignored. */
int CFlashManager::countSlots()
{
	if (!g_info.hw_caps || !g_info.hw_caps->startup_file[0])
		return 0;

	int slots = 0;
	/* STARTUP entries are expected to be contiguous from slot 1 upward. */
	for (int i = 1; i < 32; ++i)
	{
		std::string startupFile = "/boot/";
		startupFile += g_info.hw_caps->startup_file;
		startupFile += "_";
		startupFile += to_string(i);
		if (!file_exists(startupFile.c_str()))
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

bool CFlashManager::hasKernelPayload(const std::string &dir) const
{
	if (file_exists((dir + "/kernel.bin").c_str()) || file_exists((dir + "/uImage").c_str()))
		return true;

	DIR *handle = opendir(dir.c_str());
	if (!handle)
		return false;

	bool found = false;
	struct dirent *entry;
	while ((entry = readdir(handle)) != NULL)
	{
		if (isCurrentOrParentDir(entry->d_name))
			continue;

		std::string name = toLowerCopy(entry->d_name);
		if (name.find("kernel") != std::string::npos && hasSuffix(name, ".bin"))
		{
			found = true;
			break;
		}
	}

	closedir(handle);
	return found;
}

bool CFlashManager::hasRootfsPayload(const std::string &dir) const
{
	static const char *rootfsFiles[] = {
		"rootfs.bin",
		"root_cfe_auto.bin",
		"root_cfe_auto.jffs2",
		"oe_rootfs.bin",
		"e2jffs2.img",
		"rootfs.tar.bz2",
		"rootfs.ubi",
		"rootfs.tar.xz",
		"rootfs-one.tar.bz2",
		"rootfs-two.tar.bz2"
	};

	for (size_t i = 0; i < sizeof(rootfsFiles) / sizeof(rootfsFiles[0]); ++i)
	{
		if (file_exists((dir + "/" + rootfsFiles[i]).c_str()))
			return true;
	}

	DIR *handle = opendir(dir.c_str());
	if (!handle)
		return false;

	bool found = false;
	struct dirent *entry;
	while ((entry = readdir(handle)) != NULL)
	{
		if (isCurrentOrParentDir(entry->d_name))
			continue;

		std::string name = toLowerCopy(entry->d_name);
		if (hasSuffix(name, ".nfi") || hasSuffix(name, ".tar.xz"))
		{
			found = true;
			break;
		}
	}

	closedir(handle);
	return found;
}

std::string CFlashManager::findImageDir(const std::string &baseDir, int depth) const
{
	if (hasKernelPayload(baseDir) && hasRootfsPayload(baseDir))
		return baseDir;

	if (depth <= 0)
		return "";

	DIR *handle = opendir(baseDir.c_str());
	if (!handle)
		return "";

	std::string found;
	struct dirent *entry;
	while ((entry = readdir(handle)) != NULL)
	{
		if (isCurrentOrParentDir(entry->d_name))
			continue;

		std::string child = baseDir + "/" + entry->d_name;
		if (!isDirectory(child))
			continue;

		found = findImageDir(child, depth - 1);
		if (!found.empty())
			break;
	}

	closedir(handle);
	return found;
}

void CFlashManager::cleanupExtractedWorkDir(bool keepForDebug)
{
	if (extractedWorkDir.empty())
		return;

	if (keepForDebug)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] keeping extracted payload for debug: %s\n", extractedWorkDir.c_str());
		extractedWorkDir.clear();
		return;
	}

	if (file_exists(extractedWorkDir.c_str()))
		CFileHelpers::removeDir(extractedWorkDir.c_str());
	extractedWorkDir.clear();
}

void CFlashManager::cleanupBootMount()
{
	if (!bootMountedByManager)
		return;

	const std::string umountCmd = find_executable("umount");
	if (!umountCmd.empty())
		my_system(2, umountCmd.c_str(), "/boot");

	bootMountedByManager = false;
}

std::string CFlashManager::extractImage(const std::string &archivePath)
{
	static const char tempPattern[] = "/tmp/flash-manager-XXXXXX";
	std::vector<char> tempTemplate(tempPattern, tempPattern + sizeof(tempPattern));
	char *tempDir = mkdtemp(tempTemplate.data());
	if (!tempDir)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_GENERIC));
		return "";
	}

	extractedWorkDir = tempDir;
	CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_EXTRACTING);
	hintBox.paint();

	int rc = -1;
	if (hasSuffix(archivePath, ".zip"))
	{
		const std::string unzipCmd = find_executable("unzip");
		if (unzipCmd.empty())
		{
			hintBox.hide();
			cleanupExtractedWorkDir(false);
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_NO_BACKEND));
			return "";
		}
		rc = my_system(7, unzipCmd.c_str(), "-oq", archivePath.c_str(), "-x", "*disk.img*", "-d", extractedWorkDir.c_str());
	}
	else
	{
		const std::string tarCmd = find_executable("tar");
		if (tarCmd.empty())
		{
			hintBox.hide();
			cleanupExtractedWorkDir(false);
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_NO_BACKEND));
			return "";
		}

		if (hasSuffix(archivePath, ".tgz") || hasSuffix(archivePath, ".tar.gz"))
			rc = my_system(6, tarCmd.c_str(), "-xzf", archivePath.c_str(), "--exclude=*disk.img*", "-C", extractedWorkDir.c_str());
		else if (hasSuffix(archivePath, ".tar.bz2"))
			rc = my_system(6, tarCmd.c_str(), "-xjf", archivePath.c_str(), "--exclude=*disk.img*", "-C", extractedWorkDir.c_str());
		else if (hasSuffix(archivePath, ".tar.xz"))
			rc = my_system(6, tarCmd.c_str(), "-xJf", archivePath.c_str(), "--exclude=*disk.img*", "-C", extractedWorkDir.c_str());
	}

	hintBox.hide();

	if (rc != 0)
	{
		cleanupExtractedWorkDir(false);
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return "";
	}

	const std::string imageDir = findImageDir(extractedWorkDir, 3);
	if (imageDir.empty())
	{
		cleanupExtractedWorkDir(false);
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return "";
	}

	return imageDir;
}

int CFlashManager::flashInactiveSlot(int slot, const std::string &imageDir)
{
	const std::string slotArg = to_string(slot);
	CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_STARTING);
	hintBox.paint();
	const int rc = my_system(3, flashDispatcher.c_str(), slotArg.c_str(), imageDir.c_str());
	hintBox.hide();
	return rc;
}

int CFlashManager::flashActiveSlot(int slot, const std::string &archivePath)
{
	/* ofgwrite_caller expects <update-dir> <update-package> [options].
	 * For an absolute archive path the first argument is just the writable
	 * parent directory used for extraction workspace selection. */
	std::string updateDir = archivePath;
	updateDir = getPathName(updateDir);
	if (updateDir.empty())
		updateDir = "/tmp";

	const std::string slotArg = "-m" + to_string(slot);
	const std::string envCmd = find_executable("env");

	CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_HANDOFF_ACTIVE);
	hintBox.paint();
	int rc = -1;
	if (!envCmd.empty())
	{
		rc = my_system(6, envCmd.c_str(), "FLASH_ALLOW_ACTIVE_SLOT=1", ofgwriteCaller.c_str(), updateDir.c_str(), archivePath.c_str(), slotArg.c_str());
	}
	else
	{
		setenv("FLASH_ALLOW_ACTIVE_SLOT", "1", 1);
		rc = my_system(4, ofgwriteCaller.c_str(), updateDir.c_str(), archivePath.c_str(), slotArg.c_str());
		unsetenv("FLASH_ALLOW_ACTIVE_SLOT");
	}
	hintBox.hide();
	return rc;
}

bool CFlashManager::switchStartupAndReboot()
{
	if (selectedSlot <= 0 || !g_info.hw_caps || !g_info.hw_caps->startup_file[0])
		return false;

	std::string startupNew = "/boot/";
	startupNew += g_info.hw_caps->startup_file;
	startupNew += "_";
	startupNew += to_string(selectedSlot);

	if (!file_exists(startupNew.c_str()))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	CFileHelpers fileHelpers;
	if (!fileHelpers.copyFile(startupNew.c_str(), "/boot/STARTUP"))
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

int CFlashManager::exec(CMenuTarget *parent, const std::string &/*actionKey*/)
{
	if (parent)
		parent->hide();

	selectedSlot = -1;
	activeSlot = -1;
	cleanupExtractedWorkDir(false);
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

	if (selectedSlot == activeSlot)
	{
		/* Active-slot flash: hand the raw archive to ofgwrite_caller,
		 * which extracts and reboots into ofgwrite itself. No local
		 * extraction needed — ofgwrite_caller handles the full handoff. */
		const int rc = flashActiveSlot(selectedSlot, archivePath);
		cleanupBootMount();
		if (rc == 0)
			return menu_return::RETURN_EXIT_ALL;

		showResult(rc);
		return menu_return::RETURN_REPAINT;
	}

	/* Inactive-slot flash: extract locally, then dispatch via /usr/bin/flash. */
	const std::string imageDir = extractImage(archivePath);
	if (imageDir.empty())
	{
		cleanupBootMount();
		return menu_return::RETURN_REPAINT;
	}

	const int rc = flashInactiveSlot(selectedSlot, imageDir);
	cleanupExtractedWorkDir(rc != 0);
	showResult(rc);
	cleanupBootMount();
	return menu_return::RETURN_REPAINT;
}
