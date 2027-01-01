/*
 * flash_rules.h - what the flash manager decides from text alone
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
 *
 * The rules take what the flash manager reads from the box, such as
 * /proc/self/mountinfo, and read nothing themselves, so that each can be
 * held to its cases without a box.
 */

#ifndef __flash_rules__
#define __flash_rules__

#include <string>
#include <vector>

namespace flash_rules
{

/* Whether path lies in the tree the running system has at /, by the text
 * of /proc/self/mountinfo. path is absolute and resolved, without links.
 * The mount it lies on is found as a lookup of the path finds it, so a
 * mount hidden by a later one on the same point or on a point above is
 * passed over. path lies in the tree when that mount is the one at /, and
 * when it is another mount of the same file system that shows a part of
 * it the root mount shows as well; a second mount of a shared partition
 * is not, as long as path is outside the directory the root mount starts
 * at. */
bool pathInRunningRoot(const std::string &mountinfo, const std::string &path);

/* What the imageversion file of an archive says about the box it was
 * built for. */
enum ArchiveOrigin
{
	ARCHIVE_THIS_BOX,	/* one of our images, for this box */
	ARCHIVE_OTHER_BOX,	/* one of our images, for another box */
	ARCHIVE_UNKNOWN		/* no imageversion, or that of another project */
};

/* Where an image comes from, by the text of its imageversion file and by
 * prefixes, entries of the form prefix=box split by ';', as the machine
 * profile has them in FLASH_ARCHIVE_NAME_PREFIXES. A text that starts with
 * one of the prefixes, followed by its end or by a character that is no
 * letter or digit, is one of our images. It is for this box when the text
 * after that prefix names the box of the entry as a word of its own, in
 * any case. */
ArchiveOrigin imageVersionOrigin(const std::string &imageVersion, const std::string &prefixes);

/* The names of the start files of a slot, in the order they are tried.
 * startupBase is the name the hardware gives its start files, or empty.
 * A box with numbered modes has a start file per slot and mode; one that
 * runs in mode 12 tries that mode first, so that a change of the start
 * slot keeps the mode, and mode 1 after it, for a slot without one. */
std::vector<std::string> startupNamesForSlot(int slot, const std::string &startupBase, bool modeTwelve);

/* The slot a start file or a kernel command line starts: N from
 * rootsubdir=<rootfsPrefix>N, where words end at white space, a zero byte or
 * a quote. 0 without such an entry, with entries that differ, without a
 * prefix, and for a number that does not begin with 1 to 9 or does not fit:
 * the backend compares the text, for which 02 is not slot 2. */
int slotOfStartLine(const std::string &content, const std::string &rootfsPrefix);

/* Where a slot lies: the partition, as a path below /dev, and the
 * directory on it. */
struct SlotPlace
{
	std::string device;
	std::string directory;
};

/* The place of slot by the text of its start file, which has to start that
 * slot. The partition is the value of root=, at the start of a word or of
 * the value of bootargs=. Both fields are empty when the text does not name
 * one partition below /dev, or names more than one. */
SlotPlace slotPlace(const std::string &startText, const std::string &rootfsPrefix, int slot);

/* What a slot holds. */
struct SlotImage
{
	enum State
	{
		UNKNOWN,	/* it could not be told */
		EMPTY,		/* no system */
		IMAGE		/* the system named by title */
	};

	State state;
	std::string title;

	SlotImage() : state(UNKNOWN) {}
};

/* The slots 1 to slots by the report of the program that reads them, slot N
 * at N - 1. Each line is <slot> image <name>, <slot> empty or
 * <slot> unknown. A slot without a clear line is unknown, and so is one with
 * two. */
std::vector<SlotImage> parseSlotReport(const std::string &report, int slots);

/* What an image on offer is to the one that runs. */
enum ImageOffer
{
	OFFER_INVALID,		/* version or date of the offer cannot be read */
	OFFER_CURRENT,		/* the same, or an older one */
	OFFER_NEWER,		/* a higher version, or the same built later */
	OFFER_LOCAL_UNKNOWN	/* version or date of the running one cannot be read */
};

/* Compares two images. A version is a row of numbers with dots between, of
 * which a missing one counts as 0, and a build is YYYYMMDDhhmmss. */
ImageOffer compareImages(const std::string &localVersion, const std::string &localBuild,
	const std::string &remoteVersion, const std::string &remoteBuild);

/* Whether the text of an imageversion file speaks against version, which is
 * the one on offer. Its first line names the version of the image as a word
 * between dashes, underscores or white space; some images name only the first
 * numbers of it. Numbers that both have decide, and a text without a version
 * speaks against none. */
bool namesOtherVersion(const std::string &imageVersion, const std::string &version);

/* The name of an image for a menu, by the text of its /etc/image-version:
 * its distribution, or else its creator, and its version, without the quotes
 * around a value. Control characters become spaces, and a name of more than
 * 48 bytes ends in "...". Empty when the text names none of them. */
std::string imageTitle(const std::string &imageVersionText);

/* Where disks and sticks are mounted below /media, by the text of
 * /proc/self/mountinfo and in its order. Left out is what a lookup of the
 * mount point does not reach, or reaches only through a network share, which
 * may not answer. */
std::vector<std::string> storageMountPoints(const std::string &mountinfo);

/* Where the file system of a partition is mounted as a whole and can be
 * reached, by the text of /proc/self/mountinfo. Empty when it is nowhere. */
std::string mountPointOfDevice(const std::string &mountinfo, unsigned int major, unsigned int minor);

/* One mount of a partition. */
struct LiveMount
{
	std::string point;
	std::string type;	/* the type of the file system */
	bool writable;		/* the file system, not only this mount of it */
};

/* The mounts of a partition that a lookup of their point reaches, by the
 * text of /proc/self/mountinfo and in its order. One that shows only a
 * directory of the partition is among them. Left out is a mount whose line
 * does not say whether its file system is written to. */
std::vector<LiveMount> liveMounts(const std::string &mountinfo, unsigned int major, unsigned int minor);

/* Whether name is one of an archive the ofgwrite handoff unpacks. It knows
 * the endings in lower case only. Hidden files are none. */
bool isImageArchiveName(const std::string &name);

/* Whether name is an entry of the system that says nothing to somebody
 * looking for a file: hidden, or a private directory of systemd. */
bool isSystemEntry(const std::string &name);

/* The name of a box for a message: machine, the name its images are built
 * under, and build, the one its maker gave it. Where they differ, bothNames
 * tells how to write them, with a %s for each in this order. */
std::string boxName(const std::string &machine, const std::string &build, const std::string &bothNames);

/* The name an image for this box has, for a message: the one of the running
 * image with "..." from its version on to the last underscore. */
std::string exampleArchiveName(const std::string &imageFileName, const std::string &imageVersion);

/* What a restart does to box mode 12, which only some start files name. */
enum BoxModeChange
{
	BOXMODE_NOTHING,	/* the box does not run in it, or nothing is known */
	BOXMODE_KEPT,
	BOXMODE_LOST
};

/* What a restart with the start file startContent does to the mode of a box
 * started with cmdline. */
BoxModeChange boxModeAfter(const std::string &cmdline, const std::string &startContent);

/* A line in which ofgwrite tells how far it is. */
struct WriteStep
{
	int step;
	int total;	/* 0 when not told */
	int percent;
	std::string stage;	/* its name, empty when not told */

	WriteStep() : step(0), total(0), percent(0) {}
};

/* Reads a line of the form PROGRESS step=N/M percent=P stage=<name>. The
 * name is the rest of the line. False for any other line. */
bool parseWriteStep(const std::string &line, WriteStep &step);

/* What ofgwrite does in a stage, as far as it matters to somebody who waits
 * for it. */
enum WriteStage
{
	STAGE_PREPARE,
	STAGE_SYNC,	/* what was unpacked goes to the disk */
	STAGE_SYSTEM,
	STAGE_KERNEL,
	STAGE_RESTORE,	/* the system that was there comes back */
	STAGE_OTHER
};

WriteStage writeStage(const std::string &name);

/* The seconds to tell beside a bar that has not moved for so many of them, or
 * 0. percent is where it stands, -1 when that is not known. On its way a bar
 * may take a moment longer for its next step. */
int secondsToTell(int percent, int passed);

/* How many bytes the handoff unpacks from a zip archive, by the listing of
 * unzip -l. It leaves disk images out. 0 when the listing names no file or
 * sizes no image has. */
long long unpackedSize(const std::string &listing);

} // namespace flash_rules

#endif
