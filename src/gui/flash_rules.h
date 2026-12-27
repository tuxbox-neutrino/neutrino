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


} // namespace flash_rules

#endif
