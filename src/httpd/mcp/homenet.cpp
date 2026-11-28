/*
 * homenet.cpp - the home network rule of /mcp
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#include "httpd/mcp/homenet.h"

#include "httpd/http.h"
#include "httpd/netmatch.h"
#include "httpd/status.h"
#include "httpd/webconfig.h"

#include "coreapi/base/errors.h"

#include <cstddef>

#include <strings.h>

namespace httpd
{
namespace mcp
{

namespace
{

// What a proxy writes about where a request came from, compared without regard to case.
const char *const kForwarding[] = {
	"X-Forwarded-For", "Forwarded", "X-Real-IP", "X-Forwarded-Host", "X-Forwarded-Proto"
};

bool forwarded(const std::map<std::string, std::string> &headers)
{
	for (std::map<std::string, std::string>::const_iterator it = headers.begin(); it != headers.end(); ++it)
	{
		for (size_t i = 0; i < sizeof(kForwarding) / sizeof(kForwarding[0]); ++i)
		{
			if (strcasecmp(it->first.c_str(), kForwarding[i]) == 0)
				return true;
		}
	}
	return false;
}

} // namespace

HomeNetwork homeNetworkOf(const std::string &peer, const std::map<std::string, std::string> &headers,
                          const WebConfig &c)
{
	if (!addressInAnyPrefix(peer, c.lan_read))
		return HomeNetwork::Outside;
	if (forwarded(headers))
		return HomeNetwork::Forwarded;
	if (addressInAnyPrefix(peer, c.trusted_proxies))
		return HomeNetwork::Proxy;
	if (proxiesConfigured(c) && isLoopbackPeer(peer))
		return HomeNetwork::Proxy;
	return HomeNetwork::Home;
}

Response homeNetworkRefusal()
{
	Response r = problemResponse(StatusForbidden, coreapi::ErrorCode::NotPermitted,
	                             "AI clients reach this box from the home network only, and never through a proxy");
	addApiHeaders(r);
	return r;
}

} // namespace mcp
} // namespace httpd
