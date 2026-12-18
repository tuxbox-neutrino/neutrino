/*
 * toolhint.cpp - what the model can do about a refusal
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions, fixes)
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

#include "httpd/mcp/toolhint.h"

#include <cstring>

namespace httpd
{
namespace mcp
{

namespace
{

struct Hint
{
	coreapi::ErrorCode code;
	const char        *text;
};

const Hint kHints[] = {
	{ coreapi::ErrorCode::RecordingHoldsTuner,
	  "A recording holds the tuner: pick a channel it does not need." },
	{ coreapi::ErrorCode::ChannelNotListed,
	  "The box takes no switch to this channel: a scan no longer finds it, or only a bouquet file names it. Pick another one." },
	{ coreapi::ErrorCode::TimerInThePast, "Pick a programme or a time that has not passed." },
	{ coreapi::ErrorCode::TimerExists, "list_timers shows the timer that is already there." },
	{ coreapi::ErrorCode::AmbiguousChannel, "Retry with one of the names or ids the refusal lists." },
	{ coreapi::ErrorCode::NoSuchBouquet, "list_bouquets names the bouquets there are." },
	{ coreapi::ErrorCode::NoSuchEvent,
	  "Look the programme up again with find_programme or channel_schedule; the guide changes." },
	{ coreapi::ErrorCode::NoSuchTimer, "list_timers shows the timers there are." },
	{ coreapi::ErrorCode::NoRunningChannel,
	  "No channel plays live: the box is in standby or plays a recording or a file, "
	  "now_playing says which. A caller with write access can start a channel with "
	  "switch_channel and wake true." },
	{ coreapi::ErrorCode::QueryTooShort, "Search with at least two characters." },
	{ coreapi::ErrorCode::MessageOnScreen,
	  "A message is still on the screen; it goes after the time the box's settings give it, or once "
	  "somebody dismisses it. Do not send again at once." },
	{ coreapi::ErrorCode::RecordingRunning, "A running recording keeps its start; only its end can move." },
	{ coreapi::ErrorCode::MediumReadOnly,
	  "Tell the user the box may not remove files where this recording lies, such as a read-only share. "
	  "Do not retry." },
	{ coreapi::ErrorCode::BouquetLocked,
	  "Tell the user the bouquet is behind the parental lock: they lift it at the box or in the Web-UI's "
	  "bouquet editor. No tool changes the channels of a locked bouquet or deletes it." },
	{ coreapi::ErrorCode::UnlockNotOffered,
	  "Lifting a parental lock stays with the user, at the box or in the Web-UI's bouquet editor. Do not "
	  "retry." },
	{ coreapi::ErrorCode::ParentalDefaultLocked,
	  "Tell the user this box locks every bouquet by default, or is about to, where a lock flag takes the "
	  "pre-lock off a bouquet's channels instead: they change locks and the channels of bouquets, and "
	  "delete bouquets, at the box or in the Web-UI's bouquet editor. Do not retry." },
	{ coreapi::ErrorCode::ChannelLockWouldBeLost,
	  "Tell the user this change would drop the parental lock of these channels at the box's next "
	  "restart, as no other bouquet of the user's own holds them. The user can put the channels into "
	  "another of their own bouquets first, or make the change at the box knowing that. Do not retry." },
	{ coreapi::ErrorCode::BouquetsEditedAtBox,
	  "Tell the user the box is editing or reloading its bouquets right now, so nothing was changed. If "
	  "someone edits them at the box, they finish there first: leave the bouquet editor, or close the "
	  "channel list they changed. A reload ends by itself. Then ask again. Do not retry on your own." },
	{ coreapi::ErrorCode::ChannelWouldBeRemoved,
	  "This tool never takes a channel off the box: keep the channels the refusal names in the list, or put "
	  "them in another user bouquet first." },
	{ coreapi::ErrorCode::EmptyWindow, "Make to later than from." },
	{ coreapi::ErrorCode::NotPermitted,
	  "This needs a scope the token was not given. Tell the user: the owner makes a token with that scope "
	  "in the web interface." },
	{ coreapi::ErrorCode::PluginNotAllowed,
	  "Tell the user the owner has not opened this plugin to AI clients; the owner opens plugins on the AI "
	  "access page of the Web-UI. Do not try another way." },
	{ coreapi::ErrorCode::SettingsSectionNotAllowed,
	  "Tell the user the owner has not opened this settings section to AI clients; the owner opens sections on "
	  "the AI access page of the Web-UI. Do not try another way." },
	{ coreapi::ErrorCode::SettingsSectionDenied,
	  "No AI client may change this, whatever the owner opens: tell the user it can be changed at the box or "
	  "in the Web-UI's settings. Do not try another way." },
	{ coreapi::ErrorCode::AllowlistsChanged,
	  "The owner's allowlists changed since they were read. Only the owner changes them, on the AI access page "
	  "of the Web-UI. Do not try another way." },
	{ coreapi::ErrorCode::SettingLocked,
	  "The box's parental lock fixes this setting, or the box cannot say whether it does; settings_schema marks "
	  "such a setting locked. Tell the user it cannot be changed from here. Do not try another way." },
	{ coreapi::ErrorCode::SettingNotOnThisBox,
	  "This box does not have what the setting controls, or cannot say whether it has; settings_schema marks such "
	  "a setting not available. Tell the user it does not apply to this box. Do not try another way." },
	{ coreapi::ErrorCode::SettingConditionNotMet,
	  "Read the refusal's detail first: it names the settings that do not allow this one right now. Tell the user "
	  "and change those first, in the same call where they belong to the same section and are open to AI clients, "
	  "else the user changes them at the box; then write this one again. If the setting is one half of a pair "
	  "(settings_schema marks it pair), send both halves together, or a start channel by its id alone. If two "
	  "values contradict each other, correct them: the same call again is refused again." },
	{ coreapi::ErrorCode::SettingNotWritten,
	  "Settings the error names as written were handed to the box: do not send them again. Send only the refused "
	  "ones again, each changed as its own refusal says; read_settings shows what the box holds now. One refused "
	  "as setting-not-written itself could not be stored by the box; try it once more later." },
	{ coreapi::ErrorCode::PluginRunning,
	  "A plugin the box started has not ended yet, and the box starts no second one; list_plugins says when it is "
	  "free again. Tell the user, and do not start it again at once." },
};

bool takes(const Endpoint &ep, const char *name)
{
	for (size_t i = 0; i < ep.param_count && ep.params != NULL; ++i)
		if (ep.params[i].name != NULL && std::strcmp(ep.params[i].name, name) == 0)
			return true;
	return false;
}

bool declares(const Endpoint &ep, coreapi::ErrorCode code)
{
	for (size_t i = 0; i < ep.refusal_count && ep.refusals != NULL; ++i)
		if (ep.refusals[i].code == code)
			return true;
	return false;
}

const char kArchivePrefix[] = "/api/v1/recordings/archive";

bool isArchiveRoute(const Endpoint &ep)
{
	return ep.path != NULL && std::strncmp(ep.path, kArchivePrefix, sizeof(kArchivePrefix) - 1) == 0;
}

bool isTimeshiftRoute(const Endpoint &ep)
{
	return ep.path != NULL && std::strcmp(ep.path, "/api/v1/recordings/timeshift") == 0;
}

bool isChannelListRoute(const Endpoint &ep)
{
	return ep.method == Get && ep.path != NULL && std::strcmp(ep.path, "/api/v1/channels") == 0;
}

bool isGuideGridRoute(const Endpoint &ep)
{
	return ep.method == Get && ep.path != NULL && std::strcmp(ep.path, "/api/v1/epg/grid") == 0;
}

const char kToolPrefix[] = "/mcp/tools/";

// The composed tools read a channel by its name or its number; every other route takes ids.
bool readsChannelNames(const Endpoint &ep)
{
	return ep.path != NULL && std::strncmp(ep.path, kToolPrefix, sizeof(kToolPrefix) - 1) == 0 &&
	       takes(ep, "channel");
}

// The routes that switch the box to a channel or a mode, which a plugin on the screen holds up.
bool isSwitchingRoute(const Endpoint &ep)
{
	if (ep.path == NULL)
		return false;
	if (ep.method == Put)
		return std::strcmp(ep.path, "/mcp/tools/switch_channel") == 0;
	return ep.method == Post && (std::strcmp(ep.path, "/api/v1/zap") == 0 || std::strcmp(ep.path, "/api/v1/mode") == 0);
}

bool isPluginStartRoute(const Endpoint &ep)
{
	return ep.method == Post && ep.path != NULL && std::strcmp(ep.path, "/api/v1/plugins/{name}/start") == 0;
}

} // namespace

const char *retryHint(coreapi::ErrorCode code, const Endpoint &ep)
{
	if (code == coreapi::ErrorCode::BoxInStandby)
		return takes(ep, "wake")
			? "If the user wants the box woken, retry with wake true; ask first unless the request already "
			  "says so."
			: "If the user wants the box woken, switch_channel with wake true does it; ask first unless the "
			  "request already says so.";
	if (code == coreapi::ErrorCode::PlaybackRunning)
		return takes(ep, "stop_playback")
			? "If the user wants the playback ended, retry with stop_playback true; ask first unless the "
			  "request already says so."
			: "If the user wants the playback ended, switch_channel with stop_playback true ends it and tunes "
			  "the channel it names; ask first unless the request already says so.";
	/* A switch of channel or mode waits for the plugin, starting a plugin keeps the words for a
	   second start from the table above, and every other command a running plugin holds up is
	   refused for the same reason. A plugin a timer started may run with nothing on the screen. */
	if (code == coreapi::ErrorCode::PluginRunning && isSwitchingRoute(ep))
		return "A plugin the box started is still running, and the box switches neither channel nor mode until it "
		       "ends. If it is on the screen, the user can close it at the box; list_plugins says when it has "
		       "ended. Then ask again.";
	if (code == coreapi::ErrorCode::PluginRunning && !isPluginStartRoute(ep))
		return "A plugin the box started is still running, and the box does not do this while it runs. If it is "
		       "on the screen, the user can close it at the box; list_plugins says when it has ended. Then ask "
		       "again.";
	/* The channel list refuses no-such-channel only for its cursor: the list no longer holds
	   the channel it names, or its page came with other filters. A walk starts over then. */
	if (code == coreapi::ErrorCode::NoSuchChannel && isChannelListRoute(ep))
		return "Start again without cursor, and send the same mode, bouquet, locked and pin_on_switch with "
		       "every page.";
	// The guide grid refuses it only for a cursor naming a channel the request did not ask about.
	if (code == coreapi::ErrorCode::NoSuchChannel && isGuideGridRoute(ep))
		return "Start again without cursor, and send the same bouquet or channels, from and to with every page.";
	if (code == coreapi::ErrorCode::NoSuchChannel)
		return readsChannelNames(ep)
			? "Look the channel up with list_channels, or use its name as the box lists it or its number alone."
			: "list_channels gives each channel's hexadecimal id.";
	// A shift needs a channel on the screen, which neither standby nor a playback is.
	if (code == coreapi::ErrorCode::NoRunningChannel && isTimeshiftRoute(ep))
		return "If the user wants a channel shown instead, switch_channel tunes one; ask first unless the "
		       "request already says so.";
	// The archive and a running recording are looked up through different tools.
	if (code == coreapi::ErrorCode::NoSuchRecording)
		return isArchiveRoute(ep) ? "list_archive shows the finished recordings and their ids."
		                         : "list_recordings shows what is recording.";
	// A delete is refused for the channels no other user bouquet names, which a tool never takes off.
	if (code == coreapi::ErrorCode::ChannelWouldBeRemoved && ep.method == Delete)
		return "Put the channels the refusal names in another user bouquet first, or ask the user to delete "
		       "the bouquet in the Web-UI's bouquet editor, which asks before it deletes.";
	// Deleting waits for a recording still being written to end; moving a timer keeps its start.
	if (code == coreapi::ErrorCode::RecordingRunning && isArchiveRoute(ep))
		return "Wait until it has ended; if the user wants it ended now, stop_recording does it, asking first "
		       "unless the request already says so.";
	// The archive's play route is refused while the box plays back its time shift.
	if (code == coreapi::ErrorCode::RecordingPlaying)
		return isArchiveRoute(ep) && takes(ep, "stop_playback")
			? "The box plays back its time shift; if the user wants it ended, timeshift_stop does it, asking "
			  "first unless the request already says so. Neither stop_playback nor wake helps."
			: NULL;
	// A route's own not-permitted is about what was asked, and its words say what to do.
	if (code == coreapi::ErrorCode::NotPermitted && declares(ep, code))
		return NULL;
	for (size_t i = 0; i < sizeof(kHints) / sizeof(kHints[0]); ++i)
		if (kHints[i].code == code)
			return kHints[i].text;
	return NULL;
}

} // namespace mcp
} // namespace httpd
