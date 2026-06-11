/*
 * flash_manager.h - flash images into the slots of a multiboot receiver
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

#ifndef __flash_manager__
#define __flash_manager__

#include <gui/widget/menue.h>

#include <json/json.h>

#include <map>
#include <string>

class CFlashManager : public CMenuTarget
{
private:
	int width;
	int activeSlot;
	int selectedSlot;
	bool bootMountedByManager;
	std::string ofgwriteHandoff;
	std::string bootDir;

	std::map<std::string, std::string> imageVersionKeys;
	std::map<std::string, std::string> machineProfileKeys;

	bool checkPrerequisites();
	bool loadMachineProfile();
	bool machineProfileSupportsOfgwrite() const;
	int profileSlotCount() const;
	bool ensureBootMount();
	bool startupFileForSlot(int slot, std::string &startupPath) const;
	int countSlots();
	bool selectImageFile(std::string &selectedFile);
	int selectSlot(int currentActiveSlot, int slotCount);
	bool confirmFlash(int currentSelectedSlot, int currentActiveSlot);
	int confirmSettingsRestore(bool canRestore);
	bool isSupportedArchive(const std::string &archivePath) const;
	std::string readArchiveImageVersion(const std::string &archivePath) const;
	bool imageVersionMatchesProfile(const std::string &imageVersion) const;
	bool archiveAllowsSettingsRestore(const std::string &archivePath, std::string &reason) const;
	bool manifestAllowsSettingsRestore(const Json::Value &manifest, const std::string &archiveSha256, std::string &reason) const;
	void cleanupBootMount();
	bool hasSuffix(const std::string &value, const std::string &suffix) const;
	int flashSlot(int slot, const std::string &archivePath, bool allowActiveSlot, bool restoreSettings, bool injectBackupToTarget);
	int flashActiveSlot(int slot, const std::string &archivePath, bool restoreSettings, bool injectBackupToTarget);
	bool switchStartupAndReboot();
	void showResult(int exitCode);

	/* Online flow */
	bool readImageVersionKeys();
	std::string resolveServiceKey() const;
	int fetchManifest(const std::string &serviceKey, Json::Value &manifest, long &httpCode);
	bool manifestMatchesLocal(const Json::Value &manifest, std::string &mismatchReason) const;
	bool pickPrimaryArchive(const Json::Value &manifest, std::string &name, std::string &sha256Hex, bool &missingSha) const;
	int downloadAndVerify(const std::string &url, const std::string &serviceKey,
	                      const std::string &destPath, const std::string &expectedSha256, long &httpCode);
	bool confirmOnlineUpdate(const Json::Value &manifest, const std::string &archiveName);
	int execOnline();

public:
	CFlashManager();
	static bool isOfgwriteFlashAvailable();
	static bool isLegacyFlashAvailable();
	static bool isFlashAllowedNow();
	int exec(CMenuTarget *parent, const std::string &actionKey);
};

#endif
