/*
 * heldmessages.h - messages held back while the bouquet editors are open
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

#ifndef __heldmessages_h__
#define __heldmessages_h__

#include <driver/neutrino_msg_t.h>
#include <neutrinoMessages.h>

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

#include <vector>

/* Holds back the messages that end what the box shows, or run something in
 * its place, while the windows open on screen keep changes that are not
 * saved yet: standby, shutdown, a reboot or restart, the power menu, a lock
 * of the remote control, a recording played or a plugin started from
 * outside, and a change of mode into standby. Waking, unlocking, zapping,
 * timers and keys pass.
 *
 * What is held comes back from stop() in the order it came, each message as
 * often as it came, with its data unchanged. Whoever takes it back owns those
 * data, a payload included. */
class CHeldMessages
{
	public:
		struct Held
		{
			neutrino_msg_t msg;
			neutrino_msg_data_t data;
		};

		CHeldMessages() : holding(false) {}

		void start()
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			holding = true;
		}

		/* Keeps the message and answers true when holding and the message
		   is one to hold; answers false and keeps nothing otherwise. */
		bool hold(const neutrino_msg_t msg, const neutrino_msg_data_t data)
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			if (!holding || !toHold(msg, data))
				return false;
			Held h;
			h.msg = msg;
			h.data = data;
			msgs.push_back(h);
			return true;
		}

		/* Takes back all that is held of a message without a payload. */
		void drop(const neutrino_msg_t msg)
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			for (size_t i = msgs.size(); i-- > 0;)
				if (msgs[i].msg == msg)
					msgs.erase(msgs.begin() + i);
		}

		/* a message is held */
		bool waiting() const
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			return !msgs.empty();
		}

		/* messages are being held */
		bool active() const
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			return holding;
		}

		/* Ends holding and hands back what was held. */
		std::vector<Held> stop()
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			holding = false;
			std::vector<Held> back;
			back.swap(msgs);
			return back;
		}

		/* whether the message is one of those held while holding is on */
		static bool toHold(const neutrino_msg_t msg, const neutrino_msg_data_t data)
		{
			switch (msg)
			{
				case NeutrinoMessages::STANDBY_ON:
				case NeutrinoMessages::STANDBY_TOGGLE:
				case NeutrinoMessages::SHUTDOWN:
				case NeutrinoMessages::REBOOT:
				case NeutrinoMessages::RESTART:
				case NeutrinoMessages::POWER_MENU:
				case NeutrinoMessages::LOCK_RC:
				case NeutrinoMessages::EVT_PLAY_RECORDING:
				case NeutrinoMessages::EVT_START_PLUGIN:
					return true;
				case NeutrinoMessages::CHANGEMODE:
					return (data & NeutrinoModes::mode_mask) == NeutrinoModes::mode_standby;
				default:
					return false;
			}
		}

	private:
		mutable OpenThreads::Mutex mutex;
		bool holding;
		std::vector<Held> msgs;
};

#endif
