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
	std::string flashDispatcher;
	std::string ofgwriteCaller;
	std::string extractedWorkDir;

	std::map<std::string, std::string> imageVersionKeys;

	bool checkPrerequisites();
	bool ensureBootMount();
	int countSlots();
	bool selectImageFile(std::string &selectedFile);
	int selectSlot(int currentActiveSlot, int slotCount);
	bool confirmFlash(int currentSelectedSlot, int currentActiveSlot);
	bool isSupportedArchive(const std::string &archivePath) const;
	std::string extractImage(const std::string &archivePath);
	std::string findImageDir(const std::string &baseDir, int depth = 3) const;
	void cleanupBootMount();
	bool hasKernelPayload(const std::string &dir) const;
	bool hasRootfsPayload(const std::string &dir) const;
	bool hasSuffix(const std::string &value, const std::string &suffix) const;
	void cleanupExtractedWorkDir(bool keepForDebug);
	int flashInactiveSlot(int slot, const std::string &imageDir);
	int flashActiveSlot(int slot, const std::string &archivePath);
	bool switchStartupAndReboot();
	void showResult(int exitCode);

	/* Online flow */
	bool readImageVersionKeys();
	std::string resolveServiceKey() const;
	bool fetchManifest(const std::string &serviceKey, Json::Value &manifest);
	bool manifestMatchesLocal(const Json::Value &manifest, std::string &mismatchReason) const;
	bool pickPrimaryArchive(const Json::Value &manifest, std::string &name, std::string &sha256Hex) const;
	bool downloadAndVerify(const std::string &url, const std::string &serviceKey,
	                      const std::string &destPath, const std::string &expectedSha256);
	bool confirmOnlineUpdate(const Json::Value &manifest, const std::string &archiveName);
	int execOnline();

public:
	CFlashManager();
	static bool isAvailable();
	int exec(CMenuTarget *parent, const std::string &actionKey);
};

#endif
