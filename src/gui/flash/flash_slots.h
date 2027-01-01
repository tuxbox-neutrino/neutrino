/*
 * flash_slots.h - reads what the slots of a box hold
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
 * For the program flashslots, which has its own view of the mounts and ends
 * when it has read. Neutrino itself does not call any of it.
 */

#ifndef __flash_slots__
#define __flash_slots__

#include <string>
#include <vector>

#include "flash_rules.h"

namespace flash_slots
{

/* What the slot in directory holds, an entry of the open directory base.
 * No link is followed, and only plain files are read. EMPTY when base has no
 * such entry or nothing is in it, UNKNOWN when that cannot be told or no file
 * names the image. */
flash_rules::SlotImage readDirectory(int base, const std::string &directory);

/* What the slots in directories hold, which all lie on the partition device,
 * one result for each and in their order. Nothing in a slot is changed, the
 * times of access neither. The partition is mounted over /tmp meanwhile, so
 * the caller has to have a view of the mounts of its own.
 * A partition that is mounted already is read through the file system that
 * is running, which alone knows what is not on the disk yet. For the first
 * file that anybody opens on it the kernel notes in the superblock where it
 * is mounted, and it counts there the defects it meets. When a program is
 * just writing one of the files read here anew, the kernel may put that on
 * the disk a little earlier.
 * Any other partition is read through a loop device that cannot be written
 * to, and only when it was unmounted cleanly: the kernel would have to write
 * to make up for that. */
void readPartition(const std::string &device, const std::vector<std::string> &directories,
	std::vector<flash_rules::SlotImage> &images);

} // namespace flash_slots

#endif
