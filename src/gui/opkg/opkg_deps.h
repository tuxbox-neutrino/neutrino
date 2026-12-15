/*
 * opkg_deps.h - the dependencies opkg could not satisfy for an install
 *
 * Copyright (C) 2026 Tuxbox-Project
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
 * Unless told to with --force-depends, opkg does not install a package
 * whose dependencies it cannot satisfy. It reports them with a line
 * "Cannot satisfy the following dependencies for <package>:" and puts the
 * dependencies on the line after it, each behind a '*' and a tab: a package
 * name, with a version condition in parentheses, or alternatives joined by
 * '|'. The exit status says only that the command failed.
 */

#ifndef __opkg_deps_h__
#define __opkg_deps_h__

#include <string>
#include <vector>

namespace opkgdeps
{

struct Unsatisfied
{
	std::vector<std::string> packages; // the packages a report is about, each once
	std::vector<std::string> missing; // their dependencies, each once, in the order opkg names them
};

/* What the reports in the output of opkg name. A report line counts only
   with at least one dependency on the line after it. */
Unsatisfied unsatisfied(const std::string &output);

/* Whether the output holds a report line, judged by its words in front of
   the package name. */
bool reported(const std::string &output);

} // namespace opkgdeps

#endif
