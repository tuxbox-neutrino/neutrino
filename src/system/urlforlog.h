/*
 * urlforlog.h - an address as a log line shows it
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
 */

#ifndef __urlforlog__
#define __urlforlog__

#include <string>
#include <string.h>
#include <strings.h>

/* Scheme, host and port of an address: where a download goes. What stands
   behind them is left out, as a path can hold a login or a key just as a query
   does, and so are a user and password in front of the host. An address
   without a scheme, as a proxy is often given, is read as one that starts with
   the host.
   "..." stands for an address that cannot be read this way for certain. Among
   those are one with a scheme not in the list below, as that may be a user or a
   key with a password behind it, one with another number of slashes behind the
   scheme, which curl takes as well, and one with an @ behind the host: that may
   belong to a password that holds a / ? or # as it is, and what looks like the
   host is the user then. */
static inline std::string urlForLog(const std::string &url)
{
	static const char kDigits[] = "0123456789";
	static const char kHost[] = "0123456789.-_"
		"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
	static const char *const kSchemes[] = {
		"http", "https", "ftp", "ftps", "socks4", "socks4a", "socks5", "socks5h"
	};

	if (url.empty())
		return url;

	std::string front;
	const size_t scheme = url.find("://");
	for (size_t i = 0; i < sizeof(kSchemes) / sizeof(kSchemes[0]); ++i)
		if (scheme == strlen(kSchemes[i]) && strncasecmp(url.c_str(), kSchemes[i], scheme) == 0)
			front = url.substr(0, scheme + 3);
	const std::string unread = front + "...";

	const size_t end = url.find_first_of("/?#", front.size());
	if (end != std::string::npos && url.find('@', end) != std::string::npos)
		return unread;

	std::string server = url.substr(front.size(), end == std::string::npos ? end : end - front.size());
	// the last @: a password can hold one as well
	const size_t at = server.rfind('@');
	if (at != std::string::npos)
		server.erase(0, at + 1);

	size_t port;
	if (server[0] == '[')
	{
		port = server.find_first_not_of("0123456789abcdefABCDEF:.%", 1);
		if (port == std::string::npos || port == 1 || server[port] != ']')
			return unread;
		++port;
	}
	else
	{
		port = server.find_first_not_of(kHost);
		if (port == std::string::npos)
			port = server.size();
		if (port == 0)
			return unread;
	}
	if (port < server.size()
		&& (server[port] != ':' || port + 1 == server.size() || server.size() - port > 6
			|| server.find_first_not_of(kDigits, port + 1) != std::string::npos))
		return unread;

	return front + server;
}

#endif
