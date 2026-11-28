/*
 * airoutes.h - the routes that manage the access of AI clients
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * The owner manages the access of AI clients at /mcp under /api/v1/ai: the
 * two switches, the tokens of the clients and the tool groups each one is
 * offered, the groups themselves, and what a client is set up with. Every
 * route is at the system level, as a token handed out here reaches up to it.
 *
 * The clients reach /mcp from the home network only. Members of these answers
 * that would describe a public address, a proxy in front of the box or a
 * tunnel are kept, so that a page written for them reads these answers, and
 * they always answer empty, false or no entry; a write naming such an address
 * is refused.
 *
 * Built only with --enable-mcp. None of these routes can be offered as a tool:
 * the guard never offers anything under /api/v1/ai (toolguard.cpp).
 */

#ifndef __httpd_mcp_airoutes_h__
#define __httpd_mcp_airoutes_h__

#include "httpd/endpoint.h"

namespace httpd
{
namespace mcp
{

extern const RouteTable aiTable;

} // namespace mcp
} // namespace httpd

#endif
