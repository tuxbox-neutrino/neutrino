/*
 * flashslots.cpp - tells the flash manager what the slots hold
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
 * flashslots <slot> <device> <directory> [<slot> <device> <directory> ...]
 *
 * Writes a line for each slot: <slot> image <name>, <slot> empty or
 * <slot> unknown. It is a program of its own so that the flash manager can
 * end it when a disk does not answer. All it mounts goes with it.
 */

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>

#include <string>
#include <vector>

#include "flash_slots.h"

using flash_rules::SlotImage;

namespace
{

/* The slots that lie on one partition. */
struct Partition
{
	std::string device;
	std::vector<std::string> slots;
	std::vector<std::string> directories;
};

bool isNumber(const std::string &text)
{
	return !text.empty() && text[0] != '0' && text.find_first_not_of("0123456789") == std::string::npos;
}

/* Takes this program out of the mounts of the system. */
bool leaveMounts()
{
	if (unshare(CLONE_NEWNS) == 0 && mount("none", "/", NULL, MS_REC | MS_SLAVE, NULL) == 0)
		return true;
	fprintf(stderr, "flashslots: no mounts of its own: %s\n", strerror(errno));
	return false;
}

} // namespace

int main(int argc, char *argv[])
{
	std::vector<Partition> partitions;
	if (argc < 4 || (argc - 1) % 3 != 0)
		return 2;
	for (int i = 1; i < argc; i += 3)
	{
		if (!isNumber(argv[i]))
			return 2;
		size_t at = 0;
		while (at < partitions.size() && partitions[at].device != argv[i + 1])
			++at;
		if (at == partitions.size())
		{
			partitions.push_back(Partition());
			partitions[at].device = argv[i + 1];
		}
		partitions[at].slots.push_back(argv[i]);
		partitions[at].directories.push_back(argv[i + 2]);
	}

	/* Not to be left behind when neutrino ends. */
	prctl(PR_SET_PDEATHSIG, SIGKILL);

	const bool apart = leaveMounts();
	for (size_t i = 0; i < partitions.size(); ++i)
	{
		const Partition &p = partitions[i];
		std::vector<SlotImage> images(p.slots.size());
		if (apart)
			flash_slots::readPartition(p.device, p.directories, images);
		for (size_t k = 0; k < images.size(); ++k)
		{
			if (images[k].state == SlotImage::IMAGE)
				printf("%s image %s\n", p.slots[k].c_str(), images[k].title.c_str());
			else
				printf("%s %s\n", p.slots[k].c_str(), images[k].state == SlotImage::EMPTY ? "empty" : "unknown");
		}
		/* What is told by now counts, even if the next partition hangs. */
		fflush(stdout);
	}
	return 0;
}
