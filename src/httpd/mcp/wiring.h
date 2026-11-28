/*
 * wiring.h - what the MCP endpoint is connected to
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (drain for good, without a lock)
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

#ifndef __httpd_mcp_wiring_h__
#define __httpd_mcp_wiring_h__

#include "httpd/mcp/contract.h"

namespace httpd
{
namespace mcp
{

struct Wiring
{
	ToolSource  *tools;
	VerifyToken  verify;
};

/* Before httpd::start; the tool source outlives the server. False, and nothing wired, once
   drain() has run: the program is ending then, and a start of the web server on the way
   (CApiBridge::startStreams) must not open /mcp again. */
bool install(const Wiring &w);
void uninstall();

// False until every member is set, and for good once drain() has run; out is left alone then.
bool installed(Wiring *out);

/* For the end of the program, on every way it ends: /mcp is unwired and every new call is
   refused from here on, for good, an install() after this included; then the calls still
   running are waited for, bound_ms at most. False when one is still running then, which is
   left to run on.

   Asks for no lock, so the handler of a signal may call it on the thread the signal
   interrupted, whatever lock of this module that thread holds. The caller reads the bound:
   limits() takes a lock, defaultLimits() none. */
bool drain(unsigned bound_ms);

// Takes the lock the wiring is read under, or lets it go, as the thread a signal interrupts may hold it.
void holdWiringLockForTest(bool hold);

} // namespace mcp
} // namespace httpd

#endif
