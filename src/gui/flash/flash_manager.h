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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <gui/widget/menue.h>

#if HAVE_CST_HARDWARE
#include <driver/record.h>

/*
 * A coolstream writes an update image to its mtd and has neither the
 * ofgwrite handoff nor a flash machine profile, so flash_manager.cpp is
 * not built for it. The update menus and the update check still ask
 * whether the mtd update applies and whether a recording blocks it.
 */
class CFlashManager
{
public:
	static bool isLegacyFlashAvailable() { return true; }
	static bool isFlashAllowedNow()
	{
		return !CRecordManager::getInstance()->RecordingStatus()
			|| CRecordManager::getInstance()->TimeshiftOnly();
	}
};
#else
#include <json/json.h>

#include <gui/flash/flash_file.h>
#include <gui/flash/flash_rules.h>

#include <time.h>
#include <map>
#include <string>
#include <vector>

class CFlashManager : public CMenuTarget
{
private:
	/* How a menu or a question on the way to the flash was left. */
	enum Step
	{
		STEP_ON,	/* chosen, or answered with Yes */
		STEP_BACK,	/* back to what was on the screen before */
		STEP_EXIT_ALL	/* close all menus, down to the picture */
	};

	/* The image file to be flashed. */
	struct ImageChoice
	{
		CFlashFile file;
		std::string title;
		flash_rules::ArchiveOrigin origin;
		ImageChoice() : origin(flash_rules::ARCHIVE_UNKNOWN) {}
	};

	struct FoundImage
	{
		std::string path;
		std::string place;	/* the directory it lies in */
		time_t mtime;
	};

	int width;
	int activeSlot;
	int selectedSlot;
	bool bootMountedByManager;
	/* Whether the search for images got an answer from the update
	 * directory. One on a share that is gone would hang the browser. */
	bool updateDirRead;
	bool updateSourceFromPackage;
	std::string ofgwriteHandoff;
	std::string bootDir;
	/* What the other slots held when the flash manager was opened, slot N
	 * at N - 1. */
	std::vector<flash_rules::SlotImage> slotImages;

	std::map<std::string, std::string> imageVersionKeys;
	std::map<std::string, std::string> machineProfileKeys;

	bool checkPrerequisites();
	bool loadMachineProfile();
	bool machineProfileSupportsOfgwrite() const;
	int profileSlotCount() const;
	bool ensureBootMount();
	std::string rootfsPrefix() const;
	bool startupFileForSlot(int slot, std::string &startupPath) const;
	/* Whether the box can be started in slot after it was written: its
	 * start file names it, and STARTUP can be replaced. */
	bool startSlotReady(int slot) const;
	int countSlots();
	/* Whether the kernel was told the slot neutrino takes for the running
	 * one. The backend knows it by nothing else, and without it would take
	 * the running slot for a free one. */
	bool runningSlotKnown() const;
	bool findRunningSlot();
	void readSlotImages();
	flash_rules::SlotImage slotImage(int slot) const;
	static std::string slotTitle(const flash_rules::SlotImage &image);
	/* Sets selectedSlot, or -1 when none was chosen. Without choice the
	 * image is given, and fixedImage names it. */
	Step overview(ImageChoice *choice, const std::string &fixedImage);
	std::vector<FoundImage> findImageFiles();
	/* Puts the chosen image into choice, or leaves it as it is. */
	Step chooseImage(ImageChoice &choice);
	Step browseForImage(std::string &path);
	bool takeImage(const std::string &path, ImageChoice &choice) const;
	std::string imageHint() const;
	/* The questions before the flash. Back means No or Cancel. */
	Step askSettings(bool &restoreSettings) const;
	Step confirmWrite(const std::string &image, bool restoreSettings) const;
	/* Whether selectedSlot can be written now, asked after the last Yes.
	 * With Back refusal says why not. */
	Step readyToWrite(neutrino_locale_t &refusal) const;
	bool isSupportedArchive(const std::string &archivePath) const;
	/* The kind of an archive is told by its name, its content is read from
	 * readPath, which may be another name for the same file. */
	std::string readArchiveImageVersion(const std::string &name, const std::string &readPath) const;
	/* FLASH_ARCHIVE_NAME_PREFIXES of the machine profile, or for a profile
	 * without it the entries its default gives for the machine names. */
	std::string archiveNamePrefixes() const;
	flash_rules::ArchiveOrigin archiveOrigin(const std::string &name, const std::string &readPath, std::string &imageVersion) const;
	void refuseOtherBoxImage(const std::string &imageVersion) const;
	bool manifestAllowsSettingsRestore(const Json::Value &manifest, const std::string &archiveSha256, std::string &reason) const;
	void cleanupBootMount();
	struct BootMountEnd
	{
		CFlashManager &manager;
		explicit BootMountEnd(CFlashManager &m) : manager(m) {}
		~BootMountEnd() { manager.cleanupBootMount(); }
	};
	bool hasSuffix(const std::string &value, const std::string &suffix) const;
	int flashSlot(int slot, const std::string &archivePath, bool allowActiveSlot, bool restoreSettings, bool injectBackupToTarget);
	int flashActiveSlot(int slot, const std::string &archivePath, bool restoreSettings, bool injectBackupToTarget);
	void refuse(neutrino_locale_t reason) const;
	bool switchStartupAndReboot();
	void showResult(int exitCode);

	/* Online flow */

	/* A newer image on the server. */
	struct OnlineImage
	{
		std::string title;
		std::string version;
		std::string archiveName;
		std::string sha256;
		long long bytes;
		bool settings;	/* the manifest allows to take them over */
		OnlineImage() : bytes(0), settings(false) {}
	};

	bool readImageVersionKeys();
	/* Without signed manifests an archive is only as trustworthy as the
	 * connection: https, or plain http to a server in the home network. */
	bool updateAddressAllowed() const;
	std::string resolveServiceKey() const;
	int fetchManifest(const std::string &serviceKey, Json::Value &manifest, long &httpCode);
	bool manifestMatchesLocal(const Json::Value &manifest, std::string &mismatchReason) const;
	bool pickPrimaryArchive(const Json::Value &manifest, std::string &name, std::string &sha256Hex,
	                        long long &sizeBytes, bool &missingSha) const;
	bool checkOnlineSpace(long long archiveBytes, bool runningSlot);
	int downloadAndVerify(const std::string &url, const std::string &serviceKey,
	                      const std::string &destPath, const std::string &expectedSha256,
	                      CFlashFile &file, long &httpCode);
	/* Says itself when there is nothing newer, and why it cannot tell. */
	bool findOnlineImage(OnlineImage &image);
	int execOnline();

public:
	CFlashManager();
	static bool isOfgwriteFlashAvailable();
	static bool isLegacyFlashAvailable();
	static bool isFlashAllowedNow();
	int exec(CMenuTarget *parent, const std::string &actionKey);
};
#endif

#endif
