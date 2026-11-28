/*
 * homenet.h - the home network rule of /mcp
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * An AI client reaches /mcp from the home network and from nowhere else:
 * straight from an address the box lets read without a password (lan_read in
 * the access file), and never through anything that forwards requests to the
 * box. The rule is asked twice for every request, once before its body is read
 * and once more where the request is answered, and it reads what it is handed
 * and nothing else, so a case asks it without a socket.
 *
 * The address grants nothing here. /mcp asks a token of every request
 * whatever its address; the rule only narrows where a token is taken from.
 * Whether the Host header names this box is the request boundary's question
 * (authority.h), asked of /mcp as of every request, and not this one's.
 *
 * Built only with --enable-mcp.
 */

#ifndef __httpd_mcp_homenet_h__
#define __httpd_mcp_homenet_h__

#include "httpd/endpoint.h"

#include <map>
#include <string>

namespace httpd
{

struct WebConfig;

namespace mcp
{

/* Where a request comes from by the rule, asked in this order:
   - Outside: peer, the address of the connection's far end and never one a
     header names, is in none of the networks of c.lan_read. An empty list,
     and one the access file named but could not be read, takes nobody.
   - Forwarded: the request carries a header a proxy, a cache or a content
     network writes about where a request came from or how it travelled:
     Forwarded, X-Real-IP, Via, CF-Connecting-IP, True-Client-IP, or any
     whose name begins with X-Forwarded- (X-Forwarded-For, -Host, -Proto,
     -Server, -Port and whatever else), in any spelling and with any value,
     an empty one included.
   - Proxy: peer is one of c.trusted_proxies, or a proxy is configured
     (proxiesConfigured) and peer is the loopback: behind a proxy on the box
     every request arrives from the loopback, which lan_read holds by default.
   - Home otherwise. */
enum class HomeNetwork
{
	Home,
	Outside,
	Forwarded,
	Proxy
};

HomeNetwork homeNetworkOf(const std::string &peer, const std::map<std::string, std::string> &headers,
                          const WebConfig &c);

/* What every request the rule turns away is answered with, whichever way it
   failed: 403 not-permitted, one sentence for all of them. */
Response homeNetworkRefusal();

} // namespace mcp
} // namespace httpd

#endif
