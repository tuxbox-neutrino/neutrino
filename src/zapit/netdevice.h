/*
 * netdevice.h - the device of a tuner that another box lends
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
 *
 * The frontend of a network tuner is there for as long as satipclient runs.
 * When that ends, the kernel waits until nobody has the frontend's device
 * open any more, and the driver may hold a lock meanwhile that its demuxes
 * need as well: a filter that is stopped then comes back only once the
 * device is closed. zapit keeps its frontends open and stops its filters on
 * one thread, so another one has to close the device.
 */

#ifndef __zapit_netdevice_h__
#define __zapit_netdevice_h__

#include <atomic>
#include <memory>
#include <type_traits>

#include <OpenThreads/Mutex>

class SignalHold;

namespace fenetwork
{

class NetDevice
{
	public:
		// Whether the driver has taken away the frontend a file belongs to.
		typedef bool (*Question)(int fd);
		static bool taken(int fd);

		explicit NetDevice(Question q = taken) : question(q), fd(-1), is_gone(false) {}

		// The frontend has opened its device, or could not (-1).
		void opened(int device);
		// Closes the device for the frontend.
		void close();
		/* Closes the device if its frontend was taken away, and says so once.
		   Its number then stands for /dev/null until close(): it is not free
		   for another file while the frontend still uses it. For any thread. */
		bool closeIfGone();
		/* Whether the frontend was taken away, or was not there when it was to
		   be opened. False for one that is only closed, as in standby. */
		bool gone() const { return is_gone; }

		/* The right to ask the driver something about the device, for one
		   thread at a time. The driver answers one and has the others wait.
		   When it takes the frontend away it hands on to the first in line
		   and forgets the rest: they would wait for good and keep the device
		   open. Holds the signals back that end the program, as the thread
		   that ends it asks as well. Does nothing without a device, for a
		   tuner of the box itself. */
		class Turn
		{
			public:
				explicit Turn(NetDevice *device);
				~Turn();

			private:
				Turn(const Turn &);
				Turn &operator=(const Turn &);

				std::unique_ptr<SignalHold> hold;
				OpenThreads::Mutex         *turns;
		};

	private:
		NetDevice(const NetDevice &);
		NetDevice &operator=(const NetDevice &);

		const Question     question;
		OpenThreads::Mutex mutex;  // of fd, taken before turns
		OpenThreads::Mutex turns;
		int                fd;
		std::atomic<bool>  is_gone;
};

/* The call that ties the demux of a source to its frontend anew, RenewSource(),
   of the demux class of a HAL. The library sets the source of a demux once, and
   a driver may tie the demux to the frontend that is there at that time: it
   brings nothing any more once satipclient has made another one. libcoolstream's
   class has no such call, nor has an older libstb-hal: then kThere is false and
   call() does nothing. */
template <typename Demux>
class RenewSource
{
		template <typename D>
		static auto probe(D *) -> decltype(D::RenewSource(0), std::true_type());
		static std::false_type probe(...);

		template <typename D>
		static void call(int source, std::true_type) { D::RenewSource(source); }
		template <typename D>
		static void call(int, std::false_type) {}

	public:
		static const bool kThere = decltype(probe((Demux *) 0))::value;
		static void call(int source) { call<Demux>(source, std::integral_constant<bool, kThere>()); }
};

} // namespace fenetwork

#endif
