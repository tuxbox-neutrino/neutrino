/*
 * toolerror.h - a refused tool call as text a model can act on
 *
 * Copyright (C) 2026 NI-Team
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
 */

#ifndef __httpd_mcp_toolerror_h__
#define __httpd_mcp_toolerror_h__

#include "coreapi/base/result.h"

#include <cstddef>
#include <string>

namespace httpd
{
namespace mcp
{

// The code a client can branch on first, then the words, then the hint.
std::string errorText(const coreapi::Error &e, const std::string &hint);

/* Whether a name the caller made up can be shown as it is, between quotes: UTF-8 holding
   nothing the words of a refusal write as an escape, no control byte (C0, DEL or C1) and no
   line or paragraph separator, and nothing that ends the quotes or reads as an escape, no
   quotation mark and no backslash. */
bool showableName(const std::string &name);

/* A name the caller made up that can be shown (showableName), as words show it: between
   quotes as it is, at most 64 bytes of it, cut where a character ends and followed by an
   ellipsis where it was cut. */
std::string shownName(const std::string &name);

// How long a name that cannot be shown is, as words say it: "1 byte long", "12 bytes long".
std::string lengthInBytes(size_t bytes);

} // namespace mcp
} // namespace httpd

#endif
