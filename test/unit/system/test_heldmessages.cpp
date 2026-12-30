/*
 * test_heldmessages.cpp - tests for the messages held while the bouquet
 * editors are open
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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

#include "support/catch.hpp"

#include <system/heldmessages.h>

#include <neutrinoMessages.h>
#include <driver/rcinput.h>

#include <vector>

namespace
{

// The messages that end what the box shows, or run something in its place.
const neutrino_msg_t kHeld[] = {
	NeutrinoMessages::STANDBY_ON,
	NeutrinoMessages::STANDBY_TOGGLE,
	NeutrinoMessages::SHUTDOWN,
	NeutrinoMessages::REBOOT,
	NeutrinoMessages::RESTART,
	NeutrinoMessages::POWER_MENU,
	NeutrinoMessages::LOCK_RC,
	NeutrinoMessages::EVT_PLAY_RECORDING,
	NeutrinoMessages::EVT_START_PLUGIN
};

const neutrino_msg_data_t kToStandby = NeutrinoModes::mode_standby;

} // namespace

TEST_CASE("nothing is held before start", "[heldmessages]")
{
	CHeldMessages h;

	REQUIRE_FALSE(h.active());
	REQUIRE_FALSE(h.hold(NeutrinoMessages::STANDBY_ON, 0));
	REQUIRE_FALSE(h.hold(NeutrinoMessages::CHANGEMODE, kToStandby));
	REQUIRE_FALSE(h.waiting());
	REQUIRE(h.stop().empty());
}

TEST_CASE("each message that ends what the box shows is held", "[heldmessages]")
{
	for (size_t i = 0; i < sizeof(kHeld) / sizeof(kHeld[0]); i++)
	{
		CHeldMessages h;
		h.start();
		INFO("message " << std::hex << kHeld[i]);
		REQUIRE(h.hold(kHeld[i], 0));
		REQUIRE(h.waiting());
	}

	CHeldMessages h;
	h.start();
	REQUIRE(h.hold(NeutrinoMessages::CHANGEMODE, kToStandby));
	REQUIRE(h.waiting());
}

TEST_CASE("a change into standby is held with any flags", "[heldmessages]")
{
	CHeldMessages h;
	h.start();
	REQUIRE(h.hold(NeutrinoMessages::CHANGEMODE, NeutrinoModes::mode_standby | NeutrinoModes::norezap));
}

TEST_CASE("waking, unlocking, zapping, timers and keys pass", "[heldmessages]")
{
	const neutrino_msg_t passing[] = {
		NeutrinoMessages::STANDBY_OFF,
		NeutrinoMessages::UNLOCK_RC,
		NeutrinoMessages::ZAPTO,
		NeutrinoMessages::LEAVE_ALL,
		NeutrinoMessages::EVT_TIMER,
		CRCInput::RC_ok,
		CRCInput::RC_standby,
		CRCInput::RC_home
	};

	CHeldMessages h;
	h.start();
	for (size_t i = 0; i < sizeof(passing) / sizeof(passing[0]); i++)
	{
		INFO("message " << std::hex << passing[i]);
		REQUIRE_FALSE(h.hold(passing[i], 0));
	}
	REQUIRE_FALSE(h.waiting());
	REQUIRE(h.active());
}

TEST_CASE("a change of mode that is no standby passes", "[heldmessages]")
{
	const neutrino_msg_data_t modes[] = {
		NeutrinoModes::mode_tv,
		NeutrinoModes::mode_radio,
		NeutrinoModes::mode_tv | NeutrinoModes::norezap,
		NeutrinoModes::mode_radio | NeutrinoModes::wakeup,
		NeutrinoModes::mode_tv | NeutrinoModes::wakeup
	};

	CHeldMessages h;
	h.start();
	for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
	{
		INFO("data " << std::hex << modes[i]);
		REQUIRE_FALSE(h.hold(NeutrinoMessages::CHANGEMODE, modes[i]));
	}
	REQUIRE_FALSE(h.waiting());
}

TEST_CASE("toHold answers as hold decides without keeping a message", "[heldmessages]")
{
	const neutrino_msg_t asked[] = {
		NeutrinoMessages::STANDBY_ON,
		NeutrinoMessages::STANDBY_TOGGLE,
		NeutrinoMessages::SHUTDOWN,
		NeutrinoMessages::REBOOT,
		NeutrinoMessages::RESTART,
		NeutrinoMessages::POWER_MENU,
		NeutrinoMessages::LOCK_RC,
		NeutrinoMessages::EVT_PLAY_RECORDING,
		NeutrinoMessages::EVT_START_PLUGIN,
		NeutrinoMessages::CHANGEMODE,
		NeutrinoMessages::STANDBY_OFF,
		NeutrinoMessages::ZAPTO,
		NeutrinoMessages::SLEEPTIMER,
		NeutrinoMessages::EVT_TIMER,
		CRCInput::RC_ok,
		CRCInput::RC_timeout
	};
	const neutrino_msg_data_t datas[] = {
		0,
		kToStandby,
		NeutrinoModes::mode_tv
	};

	for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++)
		for (size_t j = 0; j < sizeof(datas) / sizeof(datas[0]); j++)
		{
			INFO("message " << std::hex << asked[i] << " data " << datas[j]);
			CHeldMessages h;
			h.start();
			const bool to_hold = CHeldMessages::toHold(asked[i], datas[j]);
			REQUIRE_FALSE(h.waiting());
			REQUIRE(to_hold == h.hold(asked[i], datas[j]));
		}
}

TEST_CASE("drop takes back every one of a message and leaves the others", "[heldmessages]")
{
	CHeldMessages h;
	h.start();
	REQUIRE(h.hold(NeutrinoMessages::LOCK_RC, 0));
	REQUIRE(h.hold(NeutrinoMessages::SHUTDOWN, 0));
	REQUIRE(h.hold(NeutrinoMessages::LOCK_RC, 0));
	REQUIRE(h.hold(NeutrinoMessages::REBOOT, 0));
	h.drop(NeutrinoMessages::LOCK_RC);
	h.drop(NeutrinoMessages::RESTART);
	REQUIRE(h.active());
	REQUIRE(h.hold(NeutrinoMessages::LOCK_RC, 0));

	const std::vector<CHeldMessages::Held> back = h.stop();
	REQUIRE(back.size() == 3);
	REQUIRE(back[0].msg == NeutrinoMessages::SHUTDOWN);
	REQUIRE(back[1].msg == NeutrinoMessages::REBOOT);
	REQUIRE(back[2].msg == NeutrinoMessages::LOCK_RC);
}

TEST_CASE("stop hands back what was held, in order and unchanged", "[heldmessages]")
{
	static char cec[] = "cec";
	unsigned char *plugin = new unsigned char[8];

	CHeldMessages h;
	h.start();
	REQUIRE(h.hold(NeutrinoMessages::STANDBY_ON, (neutrino_msg_data_t) cec));
	REQUIRE(h.hold(NeutrinoMessages::EVT_START_PLUGIN, (neutrino_msg_data_t) plugin));
	REQUIRE(h.hold(NeutrinoMessages::STANDBY_ON, 0));
	REQUIRE_FALSE(h.hold(NeutrinoMessages::STANDBY_OFF, 0));

	const std::vector<CHeldMessages::Held> back = h.stop();
	REQUIRE(back.size() == 3);
	REQUIRE(back[0].msg == NeutrinoMessages::STANDBY_ON);
	REQUIRE(back[0].data == (neutrino_msg_data_t) cec);
	REQUIRE(back[1].msg == NeutrinoMessages::EVT_START_PLUGIN);
	REQUIRE(back[1].data == (neutrino_msg_data_t) plugin);
	REQUIRE(back[2].msg == NeutrinoMessages::STANDBY_ON);
	REQUIRE(back[2].data == 0);

	delete[] plugin;
}

TEST_CASE("waiting and active say where holding stands", "[heldmessages]")
{
	CHeldMessages h;
	REQUIRE_FALSE(h.active());
	REQUIRE_FALSE(h.waiting());

	h.start();
	REQUIRE(h.active());
	REQUIRE_FALSE(h.waiting());

	REQUIRE(h.hold(NeutrinoMessages::SHUTDOWN, 0));
	REQUIRE(h.active());
	REQUIRE(h.waiting());

	REQUIRE(h.stop().size() == 1);
	REQUIRE_FALSE(h.active());
	REQUIRE_FALSE(h.waiting());

	// once stopped, nothing is held until the next start
	REQUIRE_FALSE(h.hold(NeutrinoMessages::SHUTDOWN, 0));
	REQUIRE(h.stop().empty());
}
