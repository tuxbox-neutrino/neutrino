/*
 * test_flashrules.cpp - tests for what the flash manager decides from text
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * The mount tables are those of a box whose slots are directories of one
 * shared partition, as on a box with a slot in linuxrootfs4, and of one
 * whose running system has a partition of its own. The prefixes for the
 * imageversion texts are those a machine profile carries by default.
 */

#include "support/catch.hpp"

#include <string>
#include <vector>

#include <gui/flash/flash_rules.h>

using flash_rules::boxModeAfter;
using flash_rules::boxName;
using flash_rules::compareImages;
using flash_rules::exampleArchiveName;
using flash_rules::imageTitle;
using flash_rules::imageVersionOrigin;
using flash_rules::isImageArchiveName;
using flash_rules::isSystemEntry;
using flash_rules::liveMounts;
using flash_rules::LiveMount;
using flash_rules::mountPointOfDevice;
using flash_rules::namesOtherVersion;
using flash_rules::parseSlotReport;
using flash_rules::parseWriteStep;
using flash_rules::pathInRunningRoot;
using flash_rules::slotOfStartLine;
using flash_rules::slotPlace;
using flash_rules::secondsToTell;
using flash_rules::SlotImage;
using flash_rules::SlotPlace;
using flash_rules::startupNamesForSlot;
using flash_rules::storageMountPoints;
using flash_rules::unpackedSize;
using flash_rules::writeStage;
using flash_rules::WriteStep;
using flash_rules::OFFER_CURRENT;
using flash_rules::OFFER_INVALID;
using flash_rules::OFFER_LOCAL_UNKNOWN;
using flash_rules::OFFER_NEWER;

namespace
{

/* The running slot is linuxrootfs4 of the shared partition 179:7; a stick
 * and a disk under /media, /tmp in memory. */
const std::string kSharedPartition =
	"21 1 179:7 /linuxrootfs4 / rw,relatime shared:1 - ext4 /dev/root rw\n"
	"22 21 0:5 / /dev rw,relatime shared:2 - devtmpfs devtmpfs rw\n"
	"23 21 0:20 / /proc rw,relatime shared:3 - proc proc rw\n"
	"24 21 0:21 / /var/volatile rw,relatime shared:4 - tmpfs tmpfs rw\n"
	"25 21 179:1 / /boot rw,relatime shared:5 - vfat /dev/mmcblk0p1 rw\n"
	"26 21 8:1 / /media/usb rw,relatime shared:6 - vfat /dev/sda1 rw\n"
	"27 21 8:17 / /media/hdd rw,relatime shared:7 - ext4 /dev/sdb1 rw\n";

/* The same box with the whole shared partition mounted a second time. */
const std::string kSharedTwice = kSharedPartition
	+ "28 21 179:7 / /media/mmc rw,relatime shared:8 - ext4 /dev/mmcblk0p7 rw\n";

/* A running system on a partition of its own. */
const std::string kOwnPartition =
	"21 1 179:3 / / rw,relatime shared:1 - ext4 /dev/root rw\n"
	"22 21 0:21 / /tmp rw,relatime shared:2 - tmpfs tmpfs rw\n"
	"23 21 8:1 / /media/usb rw,relatime shared:3 - vfat /dev/sda1 rw\n"
	"24 21 179:3 / /media/self rw,relatime shared:4 - ext4 /dev/mmcblk0p3 rw\n";

/* FLASH_ARCHIVE_NAME_PREFIXES of two boxes whose images carry the same
 * distribution name. */
const std::string kPrefixesHd51 = "tuxbox-image=hd51;tuxbox=hd51;Tuxbox-OS=hd51";
const std::string kPrefixesH7 = "tuxbox-image=h7;tuxbox=h7;Tuxbox-OS=h7";
/* Those of a box whose machine and build are named apart. */
const std::string kPrefixesApart = "tuxbox-image=h7;tuxbox=zgemmah7;Tuxbox-OS=zgemmah7";

} // namespace

TEST_CASE("an archive on the running root is in the running root", "[flashrules]")
{
	CHECK(pathInRunningRoot(kSharedPartition, "/home/root/image.zip"));
	CHECK(pathInRunningRoot(kSharedPartition, "/image.zip"));
	CHECK(pathInRunningRoot(kOwnPartition, "/home/root/image.zip"));
	/* A directory under /media that holds no mount is part of the root. */
	CHECK(pathInRunningRoot(kSharedPartition, "/media/net/image.zip"));
}

TEST_CASE("an archive on another mount is not", "[flashrules]")
{
	CHECK_FALSE(pathInRunningRoot(kSharedPartition, "/media/usb/image.zip"));
	CHECK_FALSE(pathInRunningRoot(kSharedPartition, "/media/hdd/images/image.zip"));
	CHECK_FALSE(pathInRunningRoot(kSharedPartition, "/var/volatile/tmp/image.zip"));
	CHECK_FALSE(pathInRunningRoot(kOwnPartition, "/tmp/image.zip"));
	/* A name that only starts like a mount point is not below it. */
	CHECK(pathInRunningRoot(kSharedPartition, "/media/usbstick/image.zip"));
}

TEST_CASE("a second mount of the shared partition is in the root only within its slot", "[flashrules]")
{
	/* Another slot's directory, or the top of the partition: the flash of
	 * linuxrootfs4 leaves them alone. */
	CHECK_FALSE(pathInRunningRoot(kSharedTwice, "/media/mmc/linuxrootfs1/image.zip"));
	CHECK_FALSE(pathInRunningRoot(kSharedTwice, "/media/mmc/image.zip"));
	/* The running slot's own directory, reached through the second mount. */
	CHECK(pathInRunningRoot(kSharedTwice, "/media/mmc/linuxrootfs4/home/root/image.zip"));
	CHECK(pathInRunningRoot(kSharedTwice, "/media/mmc/linuxrootfs4"));
	CHECK_FALSE(pathInRunningRoot(kSharedTwice, "/media/mmc/linuxrootfs40/image.zip"));
}

TEST_CASE("a second mount of a partition the root has whole is in the root", "[flashrules]")
{
	CHECK(pathInRunningRoot(kOwnPartition, "/media/self/home/root/image.zip"));
}

TEST_CASE("a later mount on the same point hides the earlier one", "[flashrules]")
{
	const std::string stick = kSharedPartition
		+ "29 26 8:33 / /media/usb rw,relatime shared:9 - vfat /dev/sdc1 rw\n";
	CHECK_FALSE(pathInRunningRoot(stick, "/media/usb/root/image.zip"));
	const std::string overmounted = stick
		+ "30 29 179:7 /linuxrootfs4/home /media/usb rw,relatime shared:10 - ext4 /dev/root rw\n";
	CHECK(pathInRunningRoot(overmounted, "/media/usb/root/image.zip"));
}

TEST_CASE("a later mount on a point above hides the mounts below it", "[flashrules]")
{
	/* A directory of the running slot over /media: the disk at /media/hdd
	 * is out of sight, and a name under it is in the root. */
	const std::string above = kSharedPartition
		+ "32 21 179:7 /linuxrootfs4/srv /media rw,relatime shared:12 - ext4 /dev/root rw\n";
	CHECK(pathInRunningRoot(above, "/media/hdd/image.zip"));
	/* A stick mounted on it afterwards is a mount of its own again. */
	const std::string remounted = above
		+ "33 32 8:1 / /media/usb rw,relatime shared:13 - vfat /dev/sda1 rw\n";
	CHECK_FALSE(pathInRunningRoot(remounted, "/media/usb/image.zip"));
	CHECK(pathInRunningRoot(remounted, "/media/hdd/image.zip"));
}

TEST_CASE("a mount on / hides what was mounted before it", "[flashrules]")
{
	/* The table of an initramfs start: rootfs is its own parent, and the
	 * running slot lies over it and over a stick mounted before. */
	const std::string stacked =
		"1 1 0:1 / / rw - rootfs rootfs rw\n"
		"20 1 8:1 / /media/usb rw - vfat /dev/sda1 rw\n"
		"21 1 179:7 /linuxrootfs4 / rw,relatime shared:1 - ext4 /dev/root rw\n"
		"22 21 8:17 / /media/hdd rw,relatime shared:2 - ext4 /dev/sdb1 rw\n";
	CHECK(pathInRunningRoot(stacked, "/media/usb/image.zip"));
	CHECK(pathInRunningRoot(stacked, "/home/root/image.zip"));
	CHECK_FALSE(pathInRunningRoot(stacked, "/media/hdd/image.zip"));
}

TEST_CASE("mount points and roots are read with their escapes", "[flashrules]")
{
	const std::string spaced = kSharedPartition
		+ "31 21 8:49 / /media/my\\040stick rw,relatime shared:11 - vfat /dev/sdd1 rw\n"
		+ "32 21 8:65 / /media/back\\134slash rw,relatime shared:12 - vfat /dev/sde1 rw\n";
	CHECK_FALSE(pathInRunningRoot(spaced, "/media/my stick/image.zip"));
	CHECK_FALSE(pathInRunningRoot(spaced, "/media/back\\slash/image.zip"));
	/* A slot directory with a space in its name, reached through a second
	 * mount of its partition. */
	const std::string slot =
		"21 1 179:7 /slot\\0404 / rw,relatime shared:1 - ext4 /dev/root rw\n"
		"22 21 179:7 / /media/mmc rw,relatime shared:2 - ext4 /dev/mmcblk0p7 rw\n";
	CHECK(pathInRunningRoot(slot, "/media/mmc/slot 4/image.zip"));
	CHECK_FALSE(pathInRunningRoot(slot, "/media/mmc/slot 1/image.zip"));
}

TEST_CASE("without a table or a path nothing is in the root", "[flashrules]")
{
	CHECK_FALSE(pathInRunningRoot("", "/home/root/image.zip"));
	CHECK_FALSE(pathInRunningRoot(kSharedPartition, ""));
	CHECK_FALSE(pathInRunningRoot(kSharedPartition, "image.zip"));
	CHECK_FALSE(pathInRunningRoot("garbage line\n", "/home/root/image.zip"));
}

TEST_CASE("our image for this box is told from one for another box", "[flashrules]")
{
	const std::string hd51 = "tuxbox-3.4.1-hd51-20270101";
	CHECK(imageVersionOrigin(hd51, kPrefixesHd51) == flash_rules::ARCHIVE_THIS_BOX);
	CHECK(imageVersionOrigin(hd51, kPrefixesH7) == flash_rules::ARCHIVE_OTHER_BOX);
	CHECK(imageVersionOrigin("tuxbox-image-h7-20270101", kPrefixesH7) == flash_rules::ARCHIVE_THIS_BOX);
	CHECK(imageVersionOrigin("tuxbox-image-h7-20270101", kPrefixesHd51) == flash_rules::ARCHIVE_OTHER_BOX);
	/* The box is found in any case. */
	CHECK(imageVersionOrigin("Tuxbox-OS HD51 2027-01-01", kPrefixesHd51) == flash_rules::ARCHIVE_THIS_BOX);
}

TEST_CASE("a box whose machine and build are named apart knows its images by either", "[flashrules]")
{
	CHECK(imageVersionOrigin("tuxbox-image-h7-20270101", kPrefixesApart) == flash_rules::ARCHIVE_THIS_BOX);
	CHECK(imageVersionOrigin("tuxbox-3.4.1-zgemmah7-20270101", kPrefixesApart) == flash_rules::ARCHIVE_THIS_BOX);
	CHECK(imageVersionOrigin("Tuxbox-OS zgemmah7 2027-01-01", kPrefixesApart) == flash_rules::ARCHIVE_THIS_BOX);
	/* h7 is no word in zgemmah7, which the next entry knows. */
	CHECK(imageVersionOrigin("tuxbox-image-zgemmah7-20270101", kPrefixesApart) == flash_rules::ARCHIVE_THIS_BOX);
	CHECK(imageVersionOrigin("tuxbox-3.4.1-hd51-20270101", kPrefixesApart) == flash_rules::ARCHIVE_OTHER_BOX);
}

TEST_CASE("the box is looked for after the prefix", "[flashrules]")
{
	/* A prefix that holds the name of the box says nothing about it. */
	CHECK(imageVersionOrigin("tuxbox-image-hd51-20270101", "tuxbox-image=image") == flash_rules::ARCHIVE_OTHER_BOX);
	CHECK(imageVersionOrigin("tuxbox-image-hd51-image", "tuxbox-image=image") == flash_rules::ARCHIVE_THIS_BOX);
}

TEST_CASE("a box name is a word of its own in the imageversion", "[flashrules]")
{
	/* hd5 is no word in hd51, nor h7 in h7s. */
	CHECK(imageVersionOrigin("tuxbox-3.4.1-hd51-20270101", "tuxbox=hd5") == flash_rules::ARCHIVE_OTHER_BOX);
	CHECK(imageVersionOrigin("tuxbox-3.4.1-h7s-20270101", kPrefixesH7) == flash_rules::ARCHIVE_OTHER_BOX);
}

TEST_CASE("an image of another project, or none, is of unknown origin", "[flashrules]")
{
	CHECK(imageVersionOrigin("", kPrefixesHd51) == flash_rules::ARCHIVE_UNKNOWN);
	CHECK(imageVersionOrigin("openatv-7.5-hd51-20270101", kPrefixesHd51) == flash_rules::ARCHIVE_UNKNOWN);
	/* A prefix counts only as a word: tuxboxer is not tuxbox. */
	CHECK(imageVersionOrigin("tuxboxer-1.0-h7", kPrefixesHd51) == flash_rules::ARCHIVE_UNKNOWN);
	/* Without prefixes nothing is known to be ours. */
	CHECK(imageVersionOrigin("tuxbox-3.4.1-hd51-20270101", "") == flash_rules::ARCHIVE_UNKNOWN);
}

TEST_CASE("prefix entries are read leniently", "[flashrules]")
{
	CHECK(imageVersionOrigin("tuxbox-3.4.1-hd51", " ; broken ;=hd51; tuxbox = hd51 ;") == flash_rules::ARCHIVE_THIS_BOX);
	CHECK(imageVersionOrigin("tuxbox-3.4.1-hd51", "tuxbox=") == flash_rules::ARCHIVE_UNKNOWN);
	/* The text may be the prefix and nothing else. */
	CHECK(imageVersionOrigin("tuxbox", "tuxbox=h7") == flash_rules::ARCHIVE_OTHER_BOX);
}

TEST_CASE("a box in mode 1 tries the start file of mode 1 first", "[flashrules]")
{
	const std::vector<std::string> names = startupNamesForSlot(4, "", false);
	REQUIRE(names.size() == 4);
	CHECK(names[0] == "STARTUP_LINUX_4_BOXMODE_1");
	CHECK(names[1] == "STARTUP_LINUX_4_BOXMODE_12");
	CHECK(names[2] == "STARTUP_LINUX_4");
	CHECK(names[3] == "STARTUP_4");
}

TEST_CASE("a box in mode 12 keeps mode 12 and falls back to mode 1", "[flashrules]")
{
	const std::vector<std::string> names = startupNamesForSlot(1, "", true);
	REQUIRE(names.size() == 4);
	CHECK(names[0] == "STARTUP_LINUX_1_BOXMODE_12");
	CHECK(names[1] == "STARTUP_LINUX_1_BOXMODE_1");
	CHECK(names[2] == "STARTUP_LINUX_1");
	CHECK(names[3] == "STARTUP_1");
}

TEST_CASE("the start file name of the hardware is tried before the plain one", "[flashrules]")
{
	const std::vector<std::string> names = startupNamesForSlot(12, "STARTUP_MMC", true);
	REQUIRE(names.size() == 5);
	CHECK(names[0] == "STARTUP_LINUX_12_BOXMODE_12");
	CHECK(names[1] == "STARTUP_LINUX_12_BOXMODE_1");
	CHECK(names[2] == "STARTUP_LINUX_12");
	CHECK(names[3] == "STARTUP_MMC_12");
	CHECK(names[4] == "STARTUP_12");
}

TEST_CASE("a start file name of the hardware that is one of the others is tried once", "[flashrules]")
{
	/* The names the hardware gives: STARTUP_LINUX and STARTUP. */
	const std::vector<std::string> names = startupNamesForSlot(3, "STARTUP_LINUX", false);
	REQUIRE(names.size() == 4);
	CHECK(names[0] == "STARTUP_LINUX_3_BOXMODE_1");
	CHECK(names[1] == "STARTUP_LINUX_3_BOXMODE_12");
	CHECK(names[2] == "STARTUP_LINUX_3");
	CHECK(names[3] == "STARTUP_3");
	CHECK(startupNamesForSlot(3, "STARTUP", false) == names);
}

TEST_CASE("an image is newer by its version, then by its build date", "[flashrules]")
{
	const std::string v = "4.0.35.562", b = "20261229174943";
	CHECK(compareImages(v, b, "4.0.35.563", "20261230000000") == OFFER_NEWER);
	CHECK(compareImages("4.0.35.9", b, "4.0.35.10", "20261230000000") == OFFER_NEWER);
	CHECK(compareImages(v, b, v, "20261230000000") == OFFER_NEWER);
	CHECK(compareImages(v, b, v, b) == OFFER_CURRENT);
	/* a missing field counts as 0 */
	CHECK(compareImages("4.0", b, "4.0.1", b) == OFFER_NEWER);
	CHECK(compareImages("4.0.0", b, "4.0", b) == OFFER_CURRENT);
	/* a lower version with a later build is not newer */
	CHECK(compareImages("4.0.36.1", b, v, "20270101000000") == OFFER_CURRENT);
}

TEST_CASE("an image offer needs a version and a date that can be read", "[flashrules]")
{
	const std::string v = "4.0.35.562", b = "20261229174943";
	const char *const versions[] = { "", "latest", "4..", ".4", "4.0.", "4.0 35" };
	for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); ++i)
	{
		INFO(versions[i]);
		CHECK(compareImages(v, b, versions[i], b) == OFFER_INVALID);
		CHECK(compareImages(versions[i], b, v, b) == OFFER_LOCAL_UNKNOWN);
	}
	const char *const builds[] = { "", "2026-12-29", "20261329174943", "20261200174943", "20261229250000" };
	for (size_t i = 0; i < sizeof(builds) / sizeof(builds[0]); ++i)
	{
		INFO(builds[i]);
		CHECK(compareImages(v, b, v, builds[i]) == OFFER_INVALID);
		CHECK(compareImages(v, builds[i], v, b) == OFFER_LOCAL_UNKNOWN);
	}
	CHECK(compareImages("", "", "", "") == OFFER_INVALID);
	/* a leap day, and one in a year without */
	CHECK(compareImages(v, b, v, "20280229000000") == OFFER_NEWER);
	CHECK(compareImages(v, b, v, "20270229000000") == OFFER_INVALID);
}

TEST_CASE("an archive with another version than the one on offer is told", "[flashrules]")
{
	/* As the archives of our images say it, by box. */
	CHECK_FALSE(namesOtherVersion("tuxbox-4.0.35.515-zgemmah7-20261202\n", "4.0.35.515"));
	CHECK_FALSE(namesOtherVersion("tuxbox-image-hd60-4.0.35.489-20260802145420\n", "4.0.35.489"));
	CHECK(namesOtherVersion("tuxbox-4.0.35.515-zgemmah7-20261202\n", "4.0.35.562"));
	CHECK(namesOtherVersion("tuxbox-4.0.35.56-zgemmah7-20261202\n", "4.0.35.562"));
	CHECK(namesOtherVersion("tuxbox-4.0.35.5621-zgemmah7-20261202\n", "4.0.35.562"));
	/* The version of the distribution alone says nothing about the image. */
	CHECK_FALSE(namesOtherVersion("Tuxbox-OS-4.0.35-mutant51-20260802\n", "4.0.35.489"));
	CHECK(namesOtherVersion("Tuxbox-OS-4.0.34-mutant51-20260802\n", "4.0.35.489"));
	/* Nothing to compare: no text, and one without a version. */
	CHECK_FALSE(namesOtherVersion("", "4.0.35.562"));
	CHECK_FALSE(namesOtherVersion("tuxbox-zgemmah7-20261202\n", "4.0.35.562"));
	/* Only the first line names the image. */
	CHECK_FALSE(namesOtherVersion("tuxbox-4.0.35.562-zgemmah7-20261229\nneeds 1.2.3\n", "4.0.35.562"));
}

TEST_CASE("a box is told with both of its names when they differ", "[flashrules]")
{
	const std::string both = "%s, compatible with %s";
	CHECK(boxName("hd60", "ax60", both) == "hd60, compatible with ax60");
	CHECK(boxName("h7", "zgemmah7", both) == "h7, compatible with zgemmah7");
	CHECK(boxName("osmio4k", "osmio4k", both) == "osmio4k");
	CHECK(boxName("hd60", "", both) == "hd60");
	CHECK(boxName("", "ax60", both) == "ax60");
	CHECK(boxName("", "", both).empty());
}

TEST_CASE("an image is named by its distribution and version", "[flashrules]")
{
	CHECK(imageTitle("distro=tuxbox\nversion=20261229174943\nimageversion=4.0.35.562\n") == "tuxbox 4.0.35.562");
	CHECK(imageTitle("creator=openATV\nimageversion=7.5\n") == "openATV 7.5");
	CHECK(imageTitle("distro=tuxbox\n") == "tuxbox");
	CHECK(imageTitle("foo=bar\n").empty());
}

TEST_CASE("the name of an image fits a menu line", "[flashrules]")
{
	/* some images write their values in quotes */
	CHECK(imageTitle("distro=openatv\nimageversion='7.5'\n") == "openatv 7.5");
	CHECK(imageTitle("distro=\"openatv\"\nimageversion=7.5\n") == "openatv 7.5");
	CHECK(imageTitle("distro='\nimageversion=7.5\n") == "' 7.5");
	CHECK(imageTitle("distro=''\ncreator=openATV\n") == "openATV");
	CHECK(imageTitle("distro=open\tatv\x1b[0m\n") == "open atv [0m");
	CHECK(imageTitle("distro=open\x7f" "atv\n") == "open atv");

	const std::string exact(48, 'a');
	CHECK(imageTitle("distro=" + exact + "\n") == exact);
	CHECK(imageTitle("distro=" + std::string(200, 'a') + "\n") == std::string(45, 'a') + "...");
	/* a character of two bytes where the name is cut */
	CHECK(imageTitle("distro=" + std::string(44, 'a') + "\xc3\xa4" + std::string(20, 'b') + "\n")
		== std::string(44, 'a') + "...");
	CHECK(imageTitle("distro=" + std::string(43, 'a') + "\xc3\xa4" + std::string(20, 'b') + "\n")
		== std::string(43, 'a') + "\xc3\xa4...");
}

TEST_CASE("images are looked for on disks and sticks, not on network shares", "[flashrules]")
{
	const std::string shares = kSharedPartition
		+ "30 21 0:40 / /media/nfs rw,relatime shared:9 - autofs systemd-1 rw\n"
		+ "31 30 0:41 / /media/nfs/hdd1 rw,relatime shared:10 - nfs4 192.0.2.6:/mnt rw\n";
	CHECK(storageMountPoints(shares) == std::vector<std::string>({ "/media/usb", "/media/hdd" }));
	/* btrfs has a device number of its own that names no disk */
	const std::string btrfs = kOwnPartition
		+ "31 21 0:44 / /media/pool rw,relatime shared:9 - btrfs /dev/sdb1 rw\n";
	CHECK(storageMountPoints(btrfs) == std::vector<std::string>({ "/media/usb", "/media/self", "/media/pool" }));
}

TEST_CASE("a disk that is reached through a network share is left out", "[flashrules]")
{
	/* a share mounted over the stick, and a disk mounted below a share */
	const std::string over = kSharedPartition
		+ "30 26 0:41 / /media/usb rw,relatime shared:9 - cifs //192.0.2.6/images rw\n"
		+ "31 21 0:42 / /media/net rw,relatime shared:10 - nfs 192.0.2.6:/mnt rw\n"
		+ "32 31 8:33 / /media/net/disk rw,relatime shared:11 - ext4 /dev/sdc1 rw\n";
	CHECK(storageMountPoints(over) == std::vector<std::string>({ "/media/hdd" }));
	CHECK(storageMountPoints("").empty());
}

TEST_CASE("a partition that is mounted already is found by its device", "[flashrules]")
{
	const std::string boot = kSharedPartition
		+ "30 21 179:4 / /media/bootoptions-mmcblk0p4 rw,relatime shared:9 - vfat /dev/mmcblk0p4 rw\n";
	CHECK(mountPointOfDevice(boot, 179, 4) == "/media/bootoptions-mmcblk0p4");
	CHECK(mountPointOfDevice(boot, 179, 40).empty());
	CHECK(mountPointOfDevice(kSharedPartition, 179, 4).empty());

	/* hidden by a later mount, and only a part of the file system */
	CHECK(mountPointOfDevice(boot
		+ "31 21 0:42 / /media/bootoptions-mmcblk0p4 rw shared:10 - tmpfs tmpfs rw\n", 179, 4).empty());
	CHECK(mountPointOfDevice(kOwnPartition
		+ "31 21 179:4 /sub /media/sub rw shared:10 - ext4 /dev/mmcblk0p4 rw\n", 179, 4).empty());
}

TEST_CASE("the image list takes archives and leaves system entries out", "[flashrules]")
{
	CHECK(isImageArchiveName("w422-h7.zip"));
	CHECK(isImageArchiveName("image.tar.xz"));
	/* the handoff knows the endings in lower case only */
	CHECK_FALSE(isImageArchiveName("IMAGE.ZIP"));
	CHECK_FALSE(isImageArchiveName(".hidden.zip"));
	CHECK_FALSE(isImageArchiveName("movie.ts"));
	CHECK(isSystemEntry(".logo"));
	CHECK(isSystemEntry("systemd-private-0a1b-ntpd.service-x"));
	CHECK_FALSE(isSystemEntry(".."));
	CHECK_FALSE(isSystemEntry("images"));
	CHECK(exampleArchiveName("tuxbox-image-h7-4.0.35.562-20261229174943_multi.zip", "4.0.35.562")
		== "tuxbox-image-h7-..._multi.zip");
	CHECK(exampleArchiveName("", "4.0.35.562") == "..._multi.zip");
}

TEST_CASE("a start line names the slot it starts", "[flashrules]")
{
	CHECK(slotOfStartLine("boot emmcflash0.linuxkernel4 'root=/dev/mmcblk0p8 rootsubdir=linuxrootfs4 kernel=/dev/mmcblk0p6 rw'\n", "linuxrootfs") == 4);
	CHECK(slotOfStartLine("rootsubdir=linuxrootfs40 rootwait\n", "linuxrootfs") == 40);
	/* first and last between the quotes */
	CHECK(slotOfStartLine("boot x 'rootsubdir=linuxrootfs2 rw'\n", "linuxrootfs") == 2);
	CHECK(slotOfStartLine("setenv STARTUP \"boot x 'rw rootsubdir=linuxrootfs3'\"\n", "linuxrootfs") == 3);
	CHECK(slotOfStartLine("rootsubdir=linuxrootfs2\r\n", "linuxrootfs") == 2);
	/* two lines, as the hd60 has them */
	CHECK(slotOfStartLine("bootcmd=bootm 0x1000000\nbootargs=root=/dev/mmcblk0p23 rootsubdir=linuxrootfs1 rootfstype=ext4\n", "linuxrootfs") == 1);
	/* a partition for each slot: no slot can be told */
	CHECK(slotOfStartLine("setenv STARTUP \"boot emmcflash0.kernel2 'root=/dev/mmcblk1p5 rootwait'\"\n", "linuxrootfs") == 0);
	const char *const none[] = { "", " \n", "rootsubdir=", "rootsubdir=linuxrootfs", "rootsubdir=linuxrootfs2x",
		"rootsubdir=other2", "xrootsubdir=linuxrootfs2",
		/* backend and ofgwrite compare the text, so 02 is not their slot 2 */
		"rootsubdir=linuxrootfs02", "rootsubdir=linuxrootfs0", "rootsubdir=linuxrootfs99999999999", "rootsubdir=linuxrootfs2 rootsubdir=linuxrootfs3" };
	for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); ++i)
	{
		INFO(none[i]);
		CHECK(slotOfStartLine(none[i], "linuxrootfs") == 0);
	}
	/* the command line of the device tree ends in a zero byte, and one
	 * without a prefix names no slot */
	CHECK(slotOfStartLine(std::string("rootsubdir=linuxrootfs2\0rw", 26), "linuxrootfs") == 2);
	CHECK(slotOfStartLine("rootsubdir=4 rw\n", "") == 0);
	/* the same slot twice is one slot, a second name for it is not */
	CHECK(slotOfStartLine("rootsubdir=linuxrootfs2 rootsubdir=linuxrootfs2", "linuxrootfs") == 2);
	CHECK(slotOfStartLine("rootsubdir=linuxrootfs2 rootsubdir=other2", "linuxrootfs") == 0);
}

TEST_CASE("a start file tells where its slot lies", "[flashrules]")
{
	const std::string h7 = "boot emmcflash0.linuxkernel2 'root=/dev/mmcblk0p8 rootsubdir=linuxrootfs2 kernel=/dev/mmcblk0p4 rw'\n";
	SlotPlace place = slotPlace(h7, "linuxrootfs", 2);
	CHECK(place.device == "/dev/mmcblk0p8");
	CHECK(place.directory == "linuxrootfs2");

	const std::string hd60 = "bootcmd=bootm 0x1000000\nbootargs=root=/dev/mmcblk0p23 rootsubdir=linuxrootfs1 rootfstype=ext4\n";
	place = slotPlace(hd60, "linuxrootfs", 1);
	CHECK(place.device == "/dev/mmcblk0p23");
	CHECK(place.directory == "linuxrootfs1");

	/* a word that only holds the text names no partition */
	place = slotPlace("foo=root=/dev/sda1 root=/dev/mmcblk0p8 rootsubdir=linuxrootfs2\n", "linuxrootfs", 2);
	CHECK(place.device == "/dev/mmcblk0p8");
	/* the same partition twice is one */
	place = slotPlace("root=/dev/mmcblk0p8 root=/dev/mmcblk0p8 rootsubdir=linuxrootfs2\n", "linuxrootfs", 2);
	CHECK(place.device == "/dev/mmcblk0p8");
}

TEST_CASE("a slot whose place is not clear has none", "[flashrules]")
{
	const char *const none[] = { "",
		"bootcmd=x\nbootargs=root=/dev/mmcblk0p23 rootsubdir=linuxrootfs1 rootfstype=ext4\n",
		"root=/dev/mmcblk0p8 rw\n",
		"rootsubdir=linuxrootfs2 rw\n",
		"root=PARTUUID=0a1b2c3d-02 rootsubdir=linuxrootfs2\n",
		"root= rootsubdir=linuxrootfs2\n",
		"root=/dev/ rootsubdir=linuxrootfs2\n",
		"root=/dev/../x rootsubdir=linuxrootfs2\n",
		"root=/dev/mmcblk0p8 root=/dev/mmcblk0p3 rootsubdir=linuxrootfs2\n",
		"root=/dev/mmcblk0p8 root=PARTUUID=0a1b2c3d-02 rootsubdir=linuxrootfs2\n",
		"root=PARTUUID=0a1b2c3d-02 root=/dev/mmcblk0p8 rootsubdir=linuxrootfs2\n",
		"xroot=/dev/sda1 rootsubdir=linuxrootfs2\n",
		"foo=root=/dev/sda1 rootsubdir=linuxrootfs2\n" };
	for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); ++i)
	{
		INFO(none[i]);
		const SlotPlace place = slotPlace(none[i], "linuxrootfs", 2);
		CHECK(place.device.empty());
		CHECK(place.directory.empty());
	}
	/* a file without a slot is not the one of slot 0 */
	CHECK(slotPlace("root=/dev/mmcblk0p8 rw\n", "linuxrootfs", 0).device.empty());
}

TEST_CASE("the mounts of a partition are those a path reaches", "[flashrules]")
{
	std::vector<LiveMount> mounts = liveMounts(kSharedPartition, 179, 7);
	REQUIRE(mounts.size() == 1);
	CHECK(mounts[0].point == "/");
	CHECK(mounts[0].type == "ext4");
	CHECK(mounts[0].writable);

	const std::string more = kSharedPartition
		+ "30 21 179:7 / /mnt/userdata rw,relatime shared:9 - ext4 /dev/mmcblk0p7 rw\n"
		+ "31 21 179:3 / /mnt/linuxrootfs rw,relatime shared:10 - ext4 /dev/mmcblk0p3 rw\n";
	mounts = liveMounts(more, 179, 7);
	REQUIRE(mounts.size() == 2);
	CHECK(mounts[0].point == "/");
	CHECK(mounts[1].point == "/mnt/userdata");
	mounts = liveMounts(more, 179, 3);
	REQUIRE(mounts.size() == 1);
	CHECK(mounts[0].point == "/mnt/linuxrootfs");
	CHECK(liveMounts(more, 179, 30).empty());
	CHECK(liveMounts("", 179, 7).empty());

	/* hidden by a later mount on the directory above */
	mounts = liveMounts(more + "32 21 0:42 / /mnt rw shared:11 - tmpfs tmpfs rw\n", 179, 7);
	REQUIRE(mounts.size() == 1);
	CHECK(mounts[0].point == "/");
	/* and by another file system over the root */
	CHECK(liveMounts(kSharedPartition + "32 21 0:42 / / rw shared:11 - overlay overlay rw\n", 179, 7).empty());
}

TEST_CASE("whether a partition is written to is told by its file system", "[flashrules]")
{
	/* only this mount of it is for reading */
	std::vector<LiveMount> mounts = liveMounts("21 1 179:7 / / ro,relatime shared:1 - ext4 /dev/root rw,errors=continue\n", 179, 7);
	REQUIRE(mounts.size() == 1);
	CHECK(mounts[0].writable);
	mounts = liveMounts("21 1 179:7 / / ro - ext4 /dev/root ro,noload\n", 179, 7);
	REQUIRE(mounts.size() == 1);
	CHECK_FALSE(mounts[0].writable);
	/* a table that does not say */
	CHECK(liveMounts("21 1 179:7 / / rw - ext4 /dev/root\n", 179, 7).empty());
	CHECK(liveMounts("21 1 179:7 / / rw - ext4 /dev/root noload\n", 179, 7).empty());
}

TEST_CASE("the report on the slots names what each one holds", "[flashrules]")
{
	const std::vector<SlotImage> slots = parseSlotReport("1 image openatv 7.5\n3 empty\n", 4);
	REQUIRE(slots.size() == 4);
	CHECK(slots[0].state == SlotImage::IMAGE);
	CHECK(slots[0].title == "openatv 7.5");
	CHECK(slots[1].state == SlotImage::UNKNOWN);
	CHECK(slots[2].state == SlotImage::EMPTY);
	CHECK(slots[2].title.empty());
	CHECK(slots[3].state == SlotImage::UNKNOWN);
	CHECK(parseSlotReport("", 0).empty());
}

TEST_CASE("a line of the report that is not clear leaves its slot unknown", "[flashrules]")
{
	/* slot 1 is told in each of them, slot 2 in none */
	const char *const unclear[] = { "1 empty\n", "1 empty\n2 image openatv 7.5", "1 empty\n2 empty",
		"0 empty\n1 empty\n", "1 empty\n5 empty\n", "x empty\n1 empty\n", "1 empty\n02 empty\n",
		"1 empty\n2 image\n", "1 empty\n2 image \n", "1 empty\n2 vacant\n", "1 empty\n2 empty now\n",
		"1 empty\n2\n", "1 empty\n\n", "1 empty\n2 unknown\n",
		"1 empty\n2 empty\n2 empty\n", "2 image a\n2 image b\n2 image c\n1 empty\n",
		"2 unknown\n1 empty\n2 empty\n" };
	for (size_t i = 0; i < sizeof(unclear) / sizeof(unclear[0]); ++i)
	{
		INFO(unclear[i]);
		const std::vector<SlotImage> slots = parseSlotReport(unclear[i], 4);
		REQUIRE(slots.size() == 4);
		CHECK(slots[0].state == SlotImage::EMPTY);
		CHECK(slots[1].state == SlotImage::UNKNOWN);
		CHECK(slots[1].title.empty());
		CHECK(slots[2].state == SlotImage::UNKNOWN);
		CHECK(slots[3].state == SlotImage::UNKNOWN);
	}
}

TEST_CASE("a restart keeps box mode 12 only with a start file that names it", "[flashrules]")
{
	const std::string one = "boot emmcflash0.kernel1 'root=/dev/mmcblk0p3 rw rootwait hd51_4.boxmode=1'\n";
	const std::string twelve = "boot emmcflash0.kernel1 'brcm_cma=520M@248M root=/dev/mmcblk0p3 rw rootwait hd51_4.boxmode=12'\n";
	const std::string none = "boot emmcflash0.kernel1 'root=/dev/mmcblk0p3 rw rootwait'\n";

	CHECK(boxModeAfter(twelve, twelve) == flash_rules::BOXMODE_KEPT);
	CHECK(boxModeAfter(twelve, one) == flash_rules::BOXMODE_LOST);
	CHECK(boxModeAfter(twelve, none) == flash_rules::BOXMODE_LOST);

	/* a box in mode 1, or one without modes, has nothing to lose */
	CHECK(boxModeAfter(one, one) == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter(one, twelve) == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter(none, one) == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter("", twelve) == flash_rules::BOXMODE_NOTHING);

	/* a start file that could not be read says nothing */
	CHECK(boxModeAfter(twelve, "") == flash_rules::BOXMODE_NOTHING);

	/* only the word of the mode counts, whatever the box puts before it */
	CHECK(boxModeAfter("root=/dev/mmcblk0p3 boxmode=12", "'root=/dev/mmcblk0p3 h7_4.boxmode=12'") == flash_rules::BOXMODE_KEPT);
	CHECK(boxModeAfter("root=/dev/mmcblk0p3 _boxmode=12", twelve) == flash_rules::BOXMODE_KEPT);
	CHECK(boxModeAfter(twelve, "bootcmd=x\nbootargs=hd51_4.boxmode=12 root=/dev/mmcblk0p3\n") == flash_rules::BOXMODE_KEPT);
	CHECK(boxModeAfter(twelve, "bootcmd=x\nbootargs=boxmode=1 root=/dev/mmcblk0p3\n") == flash_rules::BOXMODE_LOST);
	CHECK(boxModeAfter(twelve, "bootcmd=x\nbootargs=boxmode=12 boxmode=1\n") == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter(twelve, one + "note=boxmode=12\n") == flash_rules::BOXMODE_LOST);
	CHECK(boxModeAfter(twelve, "boot emmcflash0.kernel1 'root=/dev/mmcblk0p3 noboxmode=12'") == flash_rules::BOXMODE_LOST);
	CHECK(boxModeAfter("root=/dev/mmcblk0p3 hd51_4.boxmode=1 note=boxmode=12", twelve) == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter("hd51_4.boxmode=120", twelve) == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter(twelve, "hd51_4.boxmode=120") == flash_rules::BOXMODE_LOST);

	/* nothing is said where two words do not agree, or the mode is no number */
	CHECK(boxModeAfter(twelve, "hd51_4.boxmode=1 hd51_4.boxmode=12") == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter("boxmode=12 boxmode=1", twelve) == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter(twelve, "hd51_4.boxmode=") == flash_rules::BOXMODE_NOTHING);
	CHECK(boxModeAfter(twelve, "hd51_4.boxmode=12 hd51_4.boxmode=12") == flash_rules::BOXMODE_KEPT);
}

TEST_CASE("a step of ofgwrite is read with the whole name of its stage", "[flashrules]")
{
	WriteStep step;
	REQUIRE(parseWriteStep("PROGRESS step=3/6 percent=40 stage=Extracting rootfs", step));
	CHECK(step.step == 3);
	CHECK(step.total == 6);
	CHECK(step.percent == 40);
	CHECK(step.stage == "Extracting rootfs");

	/* the name ofgwrite writes when it has none */
	REQUIRE(parseWriteStep("PROGRESS step=1/0 percent=0 stage=-", step));
	CHECK(step.total == 0);
	CHECK(step.stage.empty());
	REQUIRE(parseWriteStep("PROGRESS step=2/6 percent=100", step));
	CHECK(step.percent == 100);
	CHECK(step.stage.empty());

	/* a bar does not go beyond its ends */
	REQUIRE(parseWriteStep("PROGRESS step=2/6 percent=140 stage=a", step));
	CHECK(step.percent == 100);
	REQUIRE(parseWriteStep("PROGRESS step=2/6 percent=-3 stage=a", step));
	CHECK(step.percent == 0);
	REQUIRE(parseWriteStep("PROGRESS step=7/6 percent=50 stage=a", step));
	CHECK(step.step == 6);
}

TEST_CASE("a line that is no step of ofgwrite is none", "[flashrules]")
{
	const char *const others[] = { "", "PROGRESS", "PROGRESS done", "Syncing filesystem", "PROGRESS step=x/6 percent=1 stage=a",
		"PROGRESS step=1/6", " PROGRESS step=1/6 percent=1 stage=a", "PROGRESS step=0/6 percent=1 stage=a" };
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
	{
		INFO(others[i]);
		WriteStep step;
		CHECK_FALSE(parseWriteStep(others[i], step));
		CHECK(step.step == 0);
	}
}

TEST_CASE("the stages of ofgwrite are told apart by what they do", "[flashrules]")
{
	const char *const prepare[] = { "Killing processes", "init 2", "Wait until GUI is stopped", "Wait until neutrino is stopped",
		"Mount rootfs", "Moving old rootfs", "Deleting rootfs", "Erasing rootfs", "Erasing kernel" };
	for (size_t i = 0; i < sizeof(prepare) / sizeof(prepare[0]); ++i)
	{
		INFO(prepare[i]);
		CHECK(writeStage(prepare[i]) == flash_rules::STAGE_PREPARE);
	}
	const char *const system[] = { "Extracting rootfs", "Copying rootfs", "Writing rootfs", "Flashing UBI image",
		"Formatting remaining eraseblocks" };
	for (size_t i = 0; i < sizeof(system) / sizeof(system[0]); ++i)
	{
		INFO(system[i]);
		CHECK(writeStage(system[i]) == flash_rules::STAGE_SYSTEM);
	}
	const char *const kernel[] = { "Writing kernel", "Writing ext4 kernel", "Create Kernel.img",
		"Writing and verifying Dream kernel A" };
	for (size_t i = 0; i < sizeof(kernel) / sizeof(kernel[0]); ++i)
	{
		INFO(kernel[i]);
		CHECK(writeStage(kernel[i]) == flash_rules::STAGE_KERNEL);
	}
	CHECK(writeStage("Syncing filesystem") == flash_rules::STAGE_SYNC);
	CHECK(writeStage("Restoring old rootfs") == flash_rules::STAGE_RESTORE);

	CHECK(writeStage("") == flash_rules::STAGE_OTHER);
	CHECK(writeStage("Extracting") == flash_rules::STAGE_OTHER);
	CHECK(writeStage("Wait") == flash_rules::STAGE_OTHER);
	CHECK(writeStage("Something new") == flash_rules::STAGE_OTHER);
}

TEST_CASE("what a zip archive needs once unpacked is added up from its listing", "[flashrules]")
{
	const std::string head = "Archive:  /media/usb/a b.zip\n"
		"  Length      Date    Time    Name\n"
		"---------  ---------- -----   ----\n";
	CHECK(unpackedSize(head
		+ "       36  2027-01-01 06:04   zgemma/h7/imageversion\n"
		  "  4816976  2027-01-01 06:04   zgemma/h7/kernel.bin\n"
		  "        0  2027-01-01 06:04   zgemma/h7/\n"
		  " 99357825  2027-01-01 06:03   zgemma/h7/rootfs.tar.bz2\n"
		  "---------                     -------\n"
		  "104174837                     4 files\n") == 104174837LL);

	/* beyond 32 bit, a name with spaces, and the disk image left out */
	CHECK(unpackedSize(head
		+ "5000000000  01-01-2027 06:04   my box/rootfs file.ubi\n"
		  "7000000000  01-01-2027 06:04   my box/disk.img\n"
		  "7000000000  01-01-2027 06:04   my box/x_disk.img.gz\n") == 5000000000LL);

	CHECK(unpackedSize("") == 0);
	CHECK(unpackedSize(head) == 0);
	CHECK(unpackedSize("unzip: cannot find or open a.zip\n") == 0);
	/* a listing that was cut off in a line */
	CHECK(unpackedSize(head + "  100  2027-01-01 06:04   a\n  2") == 100);
	CHECK(unpackedSize(head + "  -5  2027-01-01 06:04   a\n") == 0);
	/* sizes no image has */
	CHECK(unpackedSize(head + "9000000000000000000  2027-01-01 06:04   a\n  100  2027-01-01 06:04   b\n") == 0);
	CHECK(unpackedSize(head + "99999999999999999999  2027-01-01 06:04   a\n") == 0);
}

TEST_CASE("seconds are told while the bar of a flash stands still", "[flashrules]")
{
	/* not known, at its start, at its end */
	for (int percent : { -1, 0, 100 })
	{
		CAPTURE(percent);
		CHECK(secondsToTell(percent, 0) == 0);
		CHECK(secondsToTell(percent, 1) == 0);
		CHECK(secondsToTell(percent, 2) == 2);
		CHECK(secondsToTell(percent, 61) == 61);
	}
	/* on its way it may take a moment for the next step */
	for (int percent : { 1, 50, 99 })
	{
		CAPTURE(percent);
		CHECK(secondsToTell(percent, 0) == 0);
		CHECK(secondsToTell(percent, 4) == 0);
		CHECK(secondsToTell(percent, 5) == 5);
		CHECK(secondsToTell(percent, 300) == 300);
	}
}
