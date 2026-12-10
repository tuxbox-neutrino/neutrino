/*
 * settingstable_cam.cpp - descrambling settings, one row per field
 *
 * Copyright (C) 2026 NI-Team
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

#include "settingstable.h"
#include "predicates.h"
#include "settingsfield.h"
#include "coreapi/base/deps.h"

#include <cstdio>
#include <string>
#include <vector>

namespace coreapi
{

namespace
{

/* The conditional access section, off src/gui/cam/cam_menu.cpp. That screen is the
   module menu the service menu opens rather than a settings screen, and it
   binds zapit's own configuration beside these six, which is why only these six
   are here. */

/* What the box does with a module, src/gui/cam/cam_menu.cpp:169. */
constexpr EnumValue kCiMode[] =
{
	option(0).label("ci.mode_0"),
	option(1).label("ci.mode_1"),
	option(2).label("ci.mode_2")
};

#if BOXMODEL_VUPLUS_ALL
constexpr EnumValue kCiDelay[] =
{
	option(16).text("16"),
	option(32).text("32"),
	option(64).text("64"),
	option(128).text("128"),
	option(256).text("256")
};
#endif

/* The tuners the module can be bound to: none, and each frontend the box has under the
   number the channel stack knows it by, shown as its place in the list and its name. False
   where the box cannot say. */
bool ciTuners(std::vector<SettingChoice> &out)
{
	FrontendList list;
	if (!tunerSourceInstalled() || tunerSource().frontends(list) != Status::Ok)
		return false;

	std::vector<SettingChoice> offered;
	SettingChoice none;
	none.value = -1;
	none.label_key = "options.off";
	offered.push_back(none);
	for (size_t i = 0; i < list.size(); ++i)
	{
		SettingChoice one;
		one.value = list[i].number;
		char head[16];
		snprintf(head, sizeof(head), "%d: ", list[i].number + 1);
		one.label = std::string(head) + list[i].name;
		offered.push_back(one);
	}
	out.swap(offered);
	return true;
}

constexpr Descriptor kCam[] =
{
	// src/neutrino.cpp:582 src/gui/cam/cam_menu.cpp:162
	boolRow("ci_standby_reset")
		.section("cam")
		.label("ci.reset_standby")
		.hint("menu.hint_ci_reset_standby")
		.defaultValue(0)
		.field(COREAPI_NUMBER_FIELD_ON(ci_standby_reset, hasCiSlot, NULL)),
	// src/neutrino.cpp:583 src/gui/cam/cam_menu.cpp:165
	boolRow("ci_check_live")
		.section("cam")
		.label("ci.check_live_slot")
		.hint("menu.hint_ci_check_live_slot")
		.defaultValue(0)
		.field(COREAPI_NUMBER_FIELD(ci_check_live)),
	// src/neutrino.cpp:585 src/gui/cam/cam_menu.cpp:168
	boolRow("ci_rec_zapto")
		.section("cam")
		.label("ci.rec_zapto")
		.hint("menu.hint_ci_rec_zapto")
		.defaultValue(0)
		.field(COREAPI_NUMBER_FIELD(ci_rec_zapto)),
	// src/neutrino.cpp:586 src/gui/cam/cam_menu.cpp:169
	enumRow("ci_mode")
		.section("cam")
		.label("ci.mode")
		.hint("menu.hint_ci_mode")
		.defaultValue(0)
		.values(kCiMode)
		.field(COREAPI_NUMBER_FIELD(ci_mode)),
	/* Which tuner the module reads, as the number the box gives it, and minus
	   one for none. A number and not a choice: the screen builds its list from
	   the tuners the running box has, src/gui/cam/cam_menu.cpp:175, so no table in
	   the source states the values. The ceiling is the largest tuner count any
	   box is built for, src/zapit/femanager.h:35, which is wider than what most
	   boxes offer; the narrower ceilings belong to other builds and refusing a
	   value the box would take is the worse direction. */
	// src/neutrino.cpp:584 src/gui/cam/cam_menu.cpp:192
	intRow("ci_tuner")
		.section("cam")
		.label("ci.tuner")
		.hint("menu.hint_ci_tuner")
		.range(-1, 23)
		.defaultValue(-1)
		.choicesFrom(&ciTuners)
		.field(COREAPI_NUMBER_FIELD(ci_tuner)),
#if BOXMODEL_VUPLUS_ALL
	/* Behind the arm the settings struct puts the field behind,
	   src/system/settings.h:525. The five values the screen offers,
	   src/gui/cam/cam_menu.cpp:90. */
	// src/neutrino.cpp:588 src/gui/cam/cam_menu.cpp:160
	enumRow("ci_delay")
		.section("cam")
		.label("ci.delay")
		.hint("menu.hint_ci_delay")
		.defaultValue(128)
		.values(kCiDelay)
		.field(COREAPI_NUMBER_FIELD_ON(ci_delay, hasCiSlot, NULL)),
#endif
};

} // anonymous namespace

const Descriptor *settingsTableCam(size_t &count)
{
	count = sizeof(kCam) / sizeof(kCam[0]);
	return kCam;
}

} // namespace coreapi
