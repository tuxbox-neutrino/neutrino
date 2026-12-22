/*
 * satipask.cpp - a short question to a server over TCP
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup)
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
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#include <algorithm>

#include <driver/satip/satipask.h>
#include <driver/satip/satiprtp.h>

namespace satip
{

bool addressOf(const std::string &address, int port, struct sockaddr_in &out)
{
	memset(&out, 0, sizeof(out));
	out.sin_family = AF_INET;
	out.sin_port = htons((uint16_t) port);
	return port > 0 && port < 65536 && inet_pton(AF_INET, address.c_str(), &out.sin_addr) == 1;
}

bool waitFor(int fd, short events, int wake, int64_t end_ms)
{
	for (;;)
	{
		const int64_t left = end_ms - monoMs();
		if (left <= 0)
			return false;
		// poll() passes over a wake of -1
		struct pollfd p[2] = { { fd, events, 0 }, { wake, POLLIN, 0 } };
		const int n = poll(p, 2, (int) left);
		if (n < 0 && errno != EINTR)
			return false;
		if (n > 0)
			return p[1].revents == 0;
	}
}

bool wokenUp(int wake)
{
	struct pollfd p = { wake, POLLIN, 0 };
	return poll(&p, 1, 0) > 0;
}

namespace
{

bool connected(int fd, const struct sockaddr_in &to, int wake, int64_t end_ms)
{
	if (connect(fd, (const struct sockaddr *) &to, sizeof(to)) == 0)
		return true;
	int error = 0;
	socklen_t len = sizeof(error);
	return errno == EINPROGRESS && waitFor(fd, POLLOUT, wake, end_ms) &&
	       getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0;
}

}

bool converse(const struct sockaddr_in &to, const std::string &request, bool (*whole)(const std::string &),
	      size_t max, int wake, int64_t end_ms, std::string &answer)
{
	answer.clear();
	const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	// A new connection has room for a short request.
	const bool sent = connected(fd, to, wake, end_ms) &&
			  send(fd, request.data(), request.size(), MSG_NOSIGNAL) == (ssize_t) request.size();
	char buf[4096];
	while (sent && answer.size() < max && !whole(answer) && waitFor(fd, POLLIN, wake, end_ms))
	{
		const ssize_t n = recv(fd, buf, std::min(sizeof(buf), max - answer.size()), 0);
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (n <= 0)
			break;
		answer.append(buf, n);
	}
	close(fd);
	return sent;
}

}
