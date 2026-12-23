/*
 * listenport.cpp - the port of a server, changed while its thread waits
 *
 * Copyright (C) 2026 Tuxbox-Project (port change of a waiting server)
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

#include "listenport.h"

#include "acceptcloexec.h"

#include <OpenThreads/ScopedLock>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

typedef OpenThreads::ScopedLock<OpenThreads::Mutex> Lock;

// Logs the step that failed and lets go of the socket, where there is one.
static bool failed(int port, const char *step, int fd)
{
	fprintf(stderr, "network port %d open: %s: %s\n", port, step, strerror(errno));
	if (fd >= 0)
		close(fd);
	return false;
}

CListenPort::CListenPort() : listen_fd(-1)
{
	wake_fd[0] = wake_fd[1] = -1;
}

CListenPort::~CListenPort()
{
	closeSocket();
	if (wake_fd[0] >= 0) {
		::close(wake_fd[0]);
		::close(wake_fd[1]);
	}
}

bool CListenPort::open(int port)
{
	Lock lock(mutex);
	closeSocket();
	if (wake_fd[0] < 0 && pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) < 0)
		return failed(port, "pipe", -1);
	const bool opened = openSocket(port);
	wake();
	return opened;
}

void CListenPort::close()
{
	Lock lock(mutex);
	closeSocket();
	wake();
}

bool CListenPort::listening()
{
	Lock lock(mutex);
	return listen_fd >= 0;
}

void CListenPort::watch(struct pollfd *p)
{
	Lock lock(mutex);
	char drain[16];
	while (read(wake_fd[0], drain, sizeof(drain)) > 0)
		;
	p[0].fd = wake_fd[0];
	p[1].fd = listen_fd; // poll() passes over -1
	for (int i = 0; i < slots; i++) {
		p[i].events = POLLIN;
		p[i].revents = 0;
	}
}

int CListenPort::accept(const struct pollfd *p)
{
	if (p[1].revents) {
		// The port may have changed since: the socket of now is the one asked.
		Lock lock(mutex);
		if (listen_fd >= 0)
			return acceptCloexec(listen_fd, NULL, NULL);
	}
	errno = EAGAIN;
	return -1;
}

/* Closed on exec, as the clients it takes are: a program a script starts
   would keep the port bound past a restart of this one. Not blocking: a
   client poll() reported may have gone away before it is taken. */
bool CListenPort::openSocket(int port)
{
	/* bind() has the system pick a port for 0, and htons() makes another
	   number of the others */
	if (port < 1 || port > 65535) {
		errno = EINVAL;
		return failed(port, "port number", -1);
	}

	const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0)
		return failed(port, "socket", fd);

	const int on = 1;
	if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0)
		return failed(port, "setsockopt", fd);

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(fd, (const struct sockaddr *) &addr, sizeof(addr)) < 0)
		return failed(port, "bind", fd);

	if (listen(fd, 5) < 0)
		return failed(port, "listen", fd);

	printf("CListenPort::open: on %d, fd %d\n", port, fd);
	listen_fd = fd;
	return true;
}

/* A poll() under way holds the socket until it returns. shutdown() ends the
   listening at once: clients are turned away, and openSocket() can bind the
   port again meanwhile, which SO_REUSEADDR allows where nobody listens. */
void CListenPort::closeSocket()
{
	if (listen_fd < 0)
		return;
	shutdown(listen_fd, SHUT_RDWR);
	::close(listen_fd);
	listen_fd = -1;
}

void CListenPort::wake()
{
	const char c = 0;
	if (wake_fd[1] >= 0 && write(wake_fd[1], &c, 1) < 0) {
		// A full pipe wakes the thread as well.
	}
}
