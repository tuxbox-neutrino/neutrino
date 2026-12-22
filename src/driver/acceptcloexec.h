/*
 * acceptcloexec.h - take a connection that started programs do not inherit
 *
 * Copyright (C) 2026 Tuxbox-Project (accept with close-on-exec)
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

#ifndef __driver_acceptcloexec_h__
#define __driver_acceptcloexec_h__

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

/* accept(), with the connection closed on exec and, where nonblock says so,
   not blocking. accept4() sets both in one step. Kernels of the 2.6 series do
   not have that call on every architecture (on ARM not up to 2.6.35) and
   answer ENOSYS: the connection stays in the queue then, and is taken with
   accept() and set up after it. A program another thread starts between the
   two steps inherits it. Returns the descriptor, or -1 with errno set. */
inline int acceptCloexec(int listen_fd, struct sockaddr *addr, socklen_t *len, bool nonblock = false)
{
	int fd = accept4(listen_fd, addr, len, SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0));
	if (fd >= 0 || errno != ENOSYS)
		return fd;

	fd = accept(listen_fd, addr, len);
	if (fd < 0)
		return fd;
	if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || (nonblock && fcntl(fd, F_SETFL, O_NONBLOCK) < 0)) {
		const int err = errno;
		close(fd);
		errno = err;
		return -1;
	}
	return fd;
}

#endif
