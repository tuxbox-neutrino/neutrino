/*
 * netdevice.cpp - the device of a tuner that another box lends
 *
 * Copyright (C) 2026 Tuxbox-Project (network tuner)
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

#include "netdevice.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <sys/ioctl.h>

#include <linux/dvb/frontend.h>

#include <OpenThreads/ScopedLock>

#include <driver/signalhold.h>

namespace fenetwork
{

bool NetDevice::taken(int fd)
{
	struct dvb_frontend_info info;
	return ioctl(fd, FE_GET_INFO, &info) < 0 && errno == ENODEV;
}

NetDevice::Turn::Turn(NetDevice *device) :
	hold(device ? new SignalHold : NULL),
	turns(device ? &device->turns : NULL)
{
	if (turns)
		turns->lock();
}

NetDevice::Turn::~Turn()
{
	const int answer = errno;
	if (turns)
		turns->unlock();
	hold.reset();
	errno = answer;
}

void NetDevice::opened(int device)
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(mutex);
	fd = device;
	is_gone = fd < 0;
}

void NetDevice::close()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(mutex);
	if (fd >= 0)
		::close(fd);
	fd = -1;
}

bool NetDevice::closeIfGone()
{
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(mutex);
	if (fd < 0 || is_gone)
		return false;
	{
		Turn turn(this);
		if (!question(fd))
			return false;
	}
	const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
	if (null < 0)
		return false;
	is_gone = dup3(null, fd, O_CLOEXEC) == fd;
	::close(null);
	return is_gone;
}

} // namespace fenetwork
