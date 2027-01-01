/*
 * flash_slots.cpp - reads what the slots of a box hold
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

#include "flash_slots.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <sstream>
#include <utility>

using flash_rules::LiveMount;
using flash_rules::SlotImage;

namespace flash_slots
{

namespace
{

/* Where the partition is mounted. The directory is on every box, and only
 * this program sees something else there. */
const char kPoint[] = "/tmp";

const unsigned long kMountFlags = MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME;

/* The files that name an image have a few lines. */
const size_t kLongestFile = 64 * 1024;
const size_t kLongestSystemFile = 1024 * 1024;

void complain(const std::string &what, const char *step, int error)
{
	fprintf(stderr, "flashslots: %s: %s%s%s\n", what.c_str(), step,
		error != 0 ? ": " : "", error != 0 ? strerror(error) : "");
}

class CDescriptor
{
public:
	explicit CDescriptor(int descriptor = -1) : fd(descriptor) {}
	~CDescriptor()
	{
		if (fd >= 0)
			close(fd);
	}
	int get() const { return fd; }
	void swap(CDescriptor &other) { std::swap(fd, other.fd); }

private:
	CDescriptor(const CDescriptor &);
	CDescriptor &operator=(const CDescriptor &);

	int fd;
};

/* A path to what the descriptor has open, whatever its old path leads to by
 * now. */
std::string pathOf(int descriptor)
{
	std::ostringstream path;
	path << "/proc/self/fd/" << descriptor;
	return path.str();
}

/* Opens the entry name of the directory dir, but not what a link leads to,
 * and does not wait for the writer of a FIFO. */
int openIn(int dir, const char *name, int flags)
{
	flags |= O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
	int fd = openat(dir, name, flags | O_NOATIME);
	/* Only root and the owner may leave the time of access alone. */
	if (fd < 0 && errno == EPERM)
		fd = openat(dir, name, flags);
	return fd;
}

/* Reads up to limit bytes. */
bool readText(int fd, size_t limit, std::string &text)
{
	char buffer[4096];
	text.clear();
	while (text.length() < limit)
	{
		const ssize_t got = read(fd, buffer, std::min(sizeof(buffer), limit - text.length()));
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return got == 0;
		text.append(buffer, got);
	}
	return true;
}

bool readSystemFile(const std::string &path, std::string &text)
{
	CDescriptor file(open(path.c_str(), O_RDONLY | O_CLOEXEC));
	if (file.get() < 0 || !readText(file.get(), kLongestSystemFile, text))
		return false;
	if (text.length() < kLongestSystemFile)
		return true;
	errno = EFBIG;
	return false;
}

/* The name of the image by the file path in the open directory slot, or
 * empty. */
std::string titleIn(int slot, const std::string &path)
{
	CDescriptor dir;
	int at = slot;
	size_t start = 0, slash;
	while ((slash = path.find('/', start)) != std::string::npos)
	{
		CDescriptor next(openIn(at, path.substr(start, slash - start).c_str(), O_DIRECTORY));
		if (next.get() < 0)
			return "";
		dir.swap(next);
		at = dir.get();
		start = slash + 1;
	}

	CDescriptor file(openIn(at, path.substr(start).c_str(), 0));
	struct stat st;
	std::string text;
	if (file.get() < 0 || fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode)
		|| !readText(file.get(), kLongestFile, text))
		return "";
	/* The last line may go on after the end of what was read. */
	if (text.length() == kLongestFile)
		text.erase(text.rfind('\n') + 1);
	return flash_rules::imageTitle(text);
}

/* Whether the open directory dir certainly has no directory called name, or
 * no entry at all without a name. Where ext4 cannot read a block of a
 * directory it may say only that there is no such entry, and leave the block
 * out of the list. Behind a damaged entry it leaves out the rest of the
 * block, and does not say so either. So the list decides, of a directory of
 * one block, with the two entries that every one has, and with as many
 * directories as its link count tells: each one in it adds a link to the two
 * of its own. A file adds none: one that lies alone behind a damaged entry
 * goes unnoticed. */
bool certainlyLacks(int dir, const char *name)
{
	struct stat st;
	const int fd = openIn(dir, ".", O_DIRECTORY);
	DIR *list = fd >= 0 && fstat(fd, &st) == 0 && st.st_size <= (off_t)st.st_blksize ? fdopendir(fd) : NULL;
	if (list == NULL)
	{
		if (fd >= 0)
			close(fd);
		return false;
	}

	bool self = false, parent = false, found = false;
	nlink_t links = 2;
	const struct dirent *entry;
	errno = 0;
	while (!found && (entry = readdir(list)) != NULL)
	{
		if (strcmp(entry->d_name, ".") == 0)
			self = true;
		else if (strcmp(entry->d_name, "..") == 0)
			parent = true;
		else
		{
			found = name == NULL || strcmp(entry->d_name, name) == 0;
			if (entry->d_type == DT_DIR)
				++links;
		}
		errno = 0;
	}
	const bool whole = errno == 0 && self && parent && st.st_nlink == links;
	closedir(list);
	return whole && !found;
}

unsigned int little16(const unsigned char *at)
{
	return at[0] | at[1] << 8;
}

unsigned int little32(const unsigned char *at)
{
	return little16(at) | little16(at + 2) << 16;
}

/* Whether the partition holds an ext file system of which nothing is left in
 * the journal or on the list of files to be cleaned up. */
bool isClean(int partition)
{
	unsigned char super[1024];
	return pread(partition, super, sizeof(super), 1024) == (ssize_t)sizeof(super)
		&& little16(super + 0x38) == 0xef53		/* s_magic */
		&& little16(super + 0x3a) == 1			/* s_state: clean, no errors */
		&& (little32(super + 0x60) & 0x4) == 0		/* s_feature_incompat: recover */
		&& (little32(super + 0x64) & 0x10000) == 0	/* s_feature_ro_compat: orphan present */
		&& little32(super + 0xe8) == 0;			/* s_last_orphan */
}

/* A loop device on a partition. It gets a descriptor opened for reading, so
 * the kernel refuses to write to it. */
class CLoopDevice
{
public:
	CLoopDevice() : bound(false), clears(false) {}
	~CLoopDevice()
	{
		if (bound && !clears)
			ioctl(fd.get(), LOOP_CLR_FD, 0);
	}

	/* The step that failed, with errno 0 when it is none of the system, or
	 * NULL. */
	const char *attach(int partition);
	int get() const { return fd.get(); }

private:
	CDescriptor fd;
	bool bound;
	bool clears;	/* by itself, with the last one that has it open */
};

const char *CLoopDevice::attach(int partition)
{
	CDescriptor control(open("/dev/loop-control", O_RDWR | O_CLOEXEC));
	if (control.get() < 0)
		return "loop-control";
	/* Another program may take the free one first. */
	for (int attempt = 0; attempt < 3 && !bound; ++attempt)
	{
		const int number = ioctl(control.get(), LOOP_CTL_GET_FREE);
		if (number < 0)
			return "free loop device";
		std::ostringstream path;
		path << "/dev/loop" << number;
		CDescriptor device(open(path.str().c_str(), O_RDONLY | O_CLOEXEC));
		if (device.get() < 0)
			return "open loop device";
		if (ioctl(device.get(), LOOP_SET_FD, partition) == 0)
		{
			fd.swap(device);
			bound = true;
		}
		else if (errno != EBUSY)
			return "loop device";
	}
	if (!bound)
		return "loop device";

	struct loop_info64 info;
	memset(&info, 0, sizeof(info));
	info.lo_flags = LO_FLAGS_AUTOCLEAR;
	if (ioctl(fd.get(), LOOP_SET_STATUS64, &info) != 0)
		return "loop device settings";
	clears = true;

	int readOnly = 0;
	if (ioctl(fd.get(), BLKROGET, &readOnly) != 0)
		return "loop device mode";
	errno = 0;
	return readOnly ? NULL : "loop device can be written to";
}

/* What is mounted on kPoint, for as long as the object lives. */
class CView
{
public:
	CView() : mounted(false) {}
	~CView()
	{
		if (mounted && umount2(kPoint, 0) != 0 && umount2(kPoint, MNT_DETACH) != 0)
			complain(kPoint, "unmount", errno);
	}

	bool mount(const std::string &source, unsigned long flags, const char *options)
	{
		mounted = ::mount(source.c_str(), kPoint, "ext4", kMountFlags | flags, options) == 0;
		return mounted;
	}

	/* Refuses writing through this mount, whatever its file system does. */
	bool lock()
	{
		return ::mount(NULL, kPoint, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | kMountFlags, NULL) == 0;
	}

private:
	CView(const CView &);
	CView &operator=(const CView &);

	bool mounted;
};

/* Reads the slots from what is mounted on kPoint, the file system on
 * expected. */
void readView(const std::string &device, dev_t expected, const std::vector<std::string> &directories,
	std::vector<SlotImage> &images)
{
	CDescriptor base(open(kPoint, O_RDONLY | O_DIRECTORY | O_CLOEXEC));
	struct stat st;
	if (base.get() < 0 || fstat(base.get(), &st) != 0)
		return complain(device, "open the mounted partition", errno);
	if (st.st_dev != expected)
		return complain(device, "something else is mounted", 0);
	for (size_t i = 0; i < directories.size(); ++i)
		images[i] = readDirectory(base.get(), directories[i]);
}

/* Whether a defect that is met while reading has no effect on the running
 * file system, and whether its journal was played back when it was mounted.
 * options are the ones the kernel says it goes by, one on a line. */
bool isSafeToShare(const std::string &options)
{
	bool goesOn = false;
	std::istringstream lines(options);
	std::string line;
	while (std::getline(lines, line))
	{
		if (line == "errors=continue")
			goesOn = true;
		/* It stays when such a mount is made writable later. */
		else if (line == "norecovery" || line == "noload")
			return false;
	}
	return goesOn;
}

/* The name the kernel gives a block device, as in /proc/fs/ext4. */
std::string kernelName(dev_t number)
{
	std::ostringstream link;
	link << "/sys/dev/block/" << major(number) << ':' << minor(number);
	char target[1024];
	const ssize_t length = readlink(link.str().c_str(), target, sizeof(target));
	if (length <= 0 || length == (ssize_t)sizeof(target))
		return "";
	const std::string path(target, length);
	return path.substr(path.rfind('/') + 1);
}

void readLive(const std::string &device, const std::string &node, dev_t number, const std::vector<LiveMount> &mounts,
	const std::vector<std::string> &directories, std::vector<SlotImage> &images)
{
	/* All of them show the same file system. One that is not written to may
	 * lack what is in the journal, and a defect met in it is written down by
	 * the kernel all the same. */
	if (mounts[0].type != "ext4" || !mounts[0].writable)
		return complain(device, "mounted read-only, or not as ext4", 0);

	/* With this one open the file system stays, even when somebody unmounts
	 * it now. So the mount below gets the same one, and the kernel does not
	 * read the partition anew and play back its journal. */
	CDescriptor pin;
	struct stat st;
	for (size_t i = 0; i < mounts.size() && pin.get() < 0; ++i)
	{
		CDescriptor point(open(mounts[i].point.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
		if (point.get() >= 0 && fstat(point.get(), &st) == 0 && st.st_dev == number)
			pin.swap(point);
	}
	if (pin.get() < 0)
		return complain(device, "its mount point is gone", 0);

	std::string options;
	if (!readSystemFile("/proc/fs/ext4/" + kernelName(number) + "/options", options))
		return complain(device, "options of the file system", errno);
	if (!isSafeToShare(options))
		return complain(device, "mounted without errors=continue, or without its journal", 0);

	CView view;
	if (!view.mount(node, 0, NULL))
		return complain(device, "mount", errno);
	if (!view.lock())
		return complain(device, "mount read-only", errno);
	readView(device, number, directories, images);
}

void readIdle(const std::string &device, const std::string &node, int partition,
	const std::vector<std::string> &directories, std::vector<SlotImage> &images)
{
	/* As long as this one is open nobody can mount the partition. The loop
	 * device does not get it, since that may outlast this program when it is
	 * killed. */
	CDescriptor claim(open(node.c_str(), O_RDONLY | O_EXCL | O_CLOEXEC));
	if (claim.get() < 0)
		return complain(device, "claim", errno);
	if (!isClean(claim.get()))
		return complain(device, "no ext file system, or not unmounted cleanly", 0);

	CLoopDevice loop;
	const char *failed = loop.attach(partition);
	if (failed != NULL)
		return complain(device, failed, errno);
	struct stat st;
	if (fstat(loop.get(), &st) != 0)
		return complain(device, "loop device", errno);

	CView view;
	if (!view.mount(pathOf(loop.get()), MS_RDONLY, "noload,errors=continue"))
		return complain(device, "mount", errno);
	readView(device, st.st_rdev, directories, images);
}

} // namespace

SlotImage readDirectory(int base, const std::string &directory)
{
	SlotImage image;
	if (directory.empty() || directory == "." || directory == ".." || directory.find('/') != std::string::npos)
		return image;

	CDescriptor slot(openIn(base, directory.c_str(), O_DIRECTORY));
	if (slot.get() < 0)
	{
		const int error = errno;
		if (error == ENOENT && certainlyLacks(base, directory.c_str()))
			image.state = SlotImage::EMPTY;
		else
			complain(directory, "open", error);
		return image;
	}

	/* The first two are ours, the third is that of the OE Alliance, and the
	 * last is found in older images. */
	static const char *const files[] = { "etc/image-version", "var/etc/image-version", "usr/lib/enigma.info", ".version" };
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]) && image.title.empty(); ++i)
		image.title = titleIn(slot.get(), files[i]);

	if (!image.title.empty())
		image.state = SlotImage::IMAGE;
	else if (certainlyLacks(slot.get(), NULL))
		image.state = SlotImage::EMPTY;
	else
		complain(directory, "no file names its image", 0);
	return image;
}

void readPartition(const std::string &device, const std::vector<std::string> &directories,
	std::vector<SlotImage> &images)
{
	images.assign(directories.size(), SlotImage());

	/* The path is followed once. From here on the partition goes by this
	 * descriptor, wherever the path leads by then. */
	CDescriptor partition(open(device.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
	struct stat st;
	if (partition.get() < 0 || fstat(partition.get(), &st) != 0)
		return complain(device, "open", errno);
	if (!S_ISBLK(st.st_mode))
		return complain(device, "no block device", 0);
	const std::string node = pathOf(partition.get());

	std::string table;
	if (!readSystemFile("/proc/self/mountinfo", table))
		return complain(device, "mountinfo", errno);
	const std::vector<LiveMount> mounts = flash_rules::liveMounts(table, major(st.st_rdev), minor(st.st_rdev));
	if (mounts.empty())
		readIdle(device, node, partition.get(), directories, images);
	else
		readLive(device, node, st.st_rdev, mounts, directories, images);
}

} // namespace flash_slots
