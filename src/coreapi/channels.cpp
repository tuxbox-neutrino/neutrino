/*
 * channels.cpp - channels, bouquets and zapping, above the zapit client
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

#include <config.h>

#include "channels.h"
#include "coreapi/archive.h"
#include "coreapi/playback.h"
#include "coreapi/plugins.h"
#include "coreapi/base/errors.h"
#include "coreapi/base/deps.h"
#include "coreapi/base/eventbus.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <OpenThreads/Mutex>
#include <OpenThreads/ReentrantMutex>
#include <OpenThreads/ScopedLock>

#include <neutrinoMessages.h>
#include <timerdclient/timerdtypes.h>
#include <zapit/types.h>

#include <xmlinterface.h>

namespace coreapi
{
namespace channels
{

// The status always comes from the source, so one cause cannot become two
// answers on the way out. Only the code and the wording are this layer's.

namespace
{

/* The two settings the box's pre-lock rule reads on a zap (channellist.cpp,
   checkLockStatus and the zap after it; remotecontrol.cpp on the zap's
   completion), as the running box has them.

   Each is read twice, and a pair that differs between the two readings is no
   answer. The parental menu changes one value at a time, but a reload of the
   settings writes both, and the reader does not hold the lock the writers on the
   screen's thread skip; two readings shrink the window in which an answer mixes
   the old prompt with the new default, they do not close it. Nothing protective
   depends on this: it only tells a reader what a switch is going to ask for. */
struct PinRule
{
	bool known;
	long prompt;
	long start_locked;
	/* The age from which a web channel whose name carries one asks before it plays
	   (movieplayer.cpp, PlayBackgroundStart), as the box runs with it: the menu offers
	   12, 16 and 18, the configuration file may hold any number and the box compares
	   with that. Known only where it was read the same twice. */
	bool lock_age_known;
	long lock_age;
};

PinRule pinRule()
{
	PinRule rule = { false, 0, 0, false, 0 };
	const SettingsSource &src = settingsSource();
	long prompt[2] = { -1, -1 };
	long start[2] = { -1, -1 };
	long age[2] = { -1, -1 };
	bool age_read = true;
	for (int i = 0; i < 2; ++i)
	{
		if (src.readAppliedInt("parentallock_prompt", prompt[i]) != Status::Ok ||
		    src.readAppliedInt("parentallock_defaultlocked", start[i]) != Status::Ok)
			return rule;
		if (src.readAppliedInt("parentallock_lockage", age[i]) != Status::Ok)
			age_read = false;
	}
	if (age_read && age[0] == age[1])
	{
		rule.lock_age_known = true;
		rule.lock_age = age[0];
	}
	if (prompt[0] != prompt[1] || start[0] != start[1])
		return rule;
	// The three prompts the menu offers; the fourth of the enum is never set by it.
	if (prompt[0] != 0 && prompt[0] != 2 && prompt[0] != 3)
		return rule;
	if (start[0] != 0 && start[0] != 1)
		return rule;
	rule.known = true;
	rule.prompt = prompt[0];
	rule.start_locked = start[0];
	return rule;
}

} // anonymous namespace

/* A find right after a digit is passed over and the search goes on behind it, so
   "Radio 50+ Film 16+" is 16 and "Radio 50+" none. */
int nameAge(const std::string &name)
{
	static const char *const marks[] = { "18+", "16+", "12+", "6+", "0+" };
	static const int ages[] = { 18, 16, 12, 6, 0 };
	for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); ++i)
		for (size_t at = name.find(marks[i]); at != std::string::npos; at = name.find(marks[i], at + 1))
			if (at == 0 || !std::isdigit((unsigned char) name[at - 1]))
				return ages[i];
	return -1;
}

namespace
{

// The answer and the branch of the rule that gave it, always written together.
void decide(ChannelInfo &c, PinOnSwitch pin, PinReason reason)
{
	c.pin_on_switch = pin;
	c.pin_reason = reason;
}

/* Why a lock that differs from what every bouquet starts as asks. The rule compares
   the lock in effect, so that is read first: a channel without one asks because
   every bouquet starts locked; a locked one for its own lock where it carries one,
   else for that of a bouquet holding it. */
PinReason differingLock(const ChannelInfo &c)
{
	if (!c.locked)
		return PinReason::StartLocked;
	return c.locked_own ? PinReason::OwnLock : PinReason::BouquetLock;
}

/* Never prompts at 0. At 2 a channel asks where its lock differs from what every
   bouquet starts as, so a locked channel asks where bouquets start open and an
   unlocked one where they start locked. At 3 the programme's age rating decides,
   and the pre-lock asks for one without a rating or without guide data, which a
   listing cannot know.

   A web channel is checked once more before it plays, at 2 and at 3 alike: it asks
   where its lock differs from what every bouquet starts as, or where its name carries
   an age at or above the lock age, a name such as "Film 18+". An age in the name while
   the lock age cannot be read is no answer, unless the lock asks anyway.

   Each branch sets the reason with the answer, so the two are known or unknown
   together. */
void applyPinRule(const PinRule &rule, ChannelInfo &c)
{
	if (!rule.known)
	{
		decide(c, PinOnSwitch::Unknown, PinReason::Unknown);
		return;
	}
	if (rule.prompt == 0)
	{
		decide(c, PinOnSwitch::Free, PinReason::PromptOff);
		return;
	}
	const bool differs = c.locked != (rule.start_locked != 0);
	if (c.kind == ServiceKind::WebTv || c.kind == ServiceKind::WebRadio)
	{
		if (differs)
		{
			decide(c, PinOnSwitch::Asks, differingLock(c));
			return;
		}
		const int age = nameAge(c.name);
		if (age >= 0 && !rule.lock_age_known)
		{
			decide(c, PinOnSwitch::Unknown, PinReason::Unknown);
			return;
		}
		if (age >= 0 && age >= rule.lock_age)
		{
			decide(c, PinOnSwitch::Asks, PinReason::NameAge);
			return;
		}
	}
	if (rule.prompt == 3)
		decide(c, PinOnSwitch::ByRating, PinReason::Rating);
	else if (differs)
		decide(c, PinOnSwitch::Asks, differingLock(c));
	else if (rule.start_locked != 0)
		decide(c, PinOnSwitch::Free, PinReason::LockLifted);
	else
		decide(c, PinOnSwitch::Free, PinReason::NotLocked);
}

void applyPinRule(ChannelList &all)
{
	const PinRule rule = pinRule();
	for (size_t i = 0; i < all.size(); ++i)
		applyPinRule(rule, all[i]);
}

} // anonymous namespace

/* THE ORDER THE WHOLE LIST IS ANSWERED IN, and why it is not the one the box
   keeps it in.

   The box holds its channels in a map keyed on the identifier, so reading them
   out gives them in identifier order, which is a sixty-four bit number nobody
   sees. A reader gets the numbers it does show scattered through the list:
   540, 529, 528, 549, 653. It looks like no order at all, and it made both the
   list of every channel and the picker a timer is written with unusable for
   finding anything.

   So they come out by the number the box draws beside them. Every present
   channel has one: the bouquets are numbered in their own order first, and
   what no bouquet holds is swept into one last bouquet, sorted by name, and
   numbered after them (CBouquetManager::makeRemainingChannelsBouquet).

   Sorted here and not where they are read, because the box adapter is not
   linked into the tests and an order is a promise a reader holds this layer to.

   Only this listing. A bouquet's own listing keeps the bouquet's order, which
   is what the box draws and what a person dragging rows about has just set.

   A nought would sort ahead of everything, so it goes last instead: it means
   the box holds no place for the channel, not that it holds the first. */
void byNumberThenName(ChannelList &all)
{
	std::stable_sort(all.begin(), all.end(),
		[](const ChannelInfo &a, const ChannelInfo &b)
		{
			if ((a.number == 0) != (b.number == 0))
				return b.number == 0;
			if (a.number != b.number)
				return a.number < b.number;
			// Two channels of one number is the box having kept numbers from a
			// file that named one twice. The name keeps the order steady across
			// two readings so that a cursor walks the list once.
			if (a.name != b.name)
				return a.name < b.name;
			return a.id < b.id;
		});
}

Result<ChannelList> list(bool tv)
{
	ChannelList out;
	Status s = channelSource().allChannels(tv, out);
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the channel list could not be read");
	byNumberThenName(out);
	applyPinRule(out);
	return ok(std::move(out));
}

Result<ChannelInfo> get(ChannelId id)
{
	ChannelInfo out;
	Status s = channelSource().findChannel(id, out);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoSuchChannel,
			    "no channel with that id");
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the channel list could not be read");
	applyPinRule(pinRule(), out);
	return ok(std::move(out));
}

namespace
{

bool radioMode(int mode)
{
	return mode == NeutrinoModes::mode_radio || mode == NeutrinoModes::mode_webradio;
}

bool televisionMode(int mode)
{
	return mode == NeutrinoModes::mode_tv || mode == NeutrinoModes::mode_webtv;
}

/* Whether a channel number counts in the radio list. Television and radio, also on
   the web, are lists of their own. Leaving the av input ends in television whatever
   came before. Standby and the players go by the mode they hand back to, standby by
   the rule it wakes by; so does a mode that cannot be read, because waking from
   standby the box clears its mode before it picks the list. That mode is the list to
   go by even where a bouquet change rebuilt the lists underneath a player. Only a
   player handing back to another player, as audio from the network browser does, or
   one whose mode to hand back to cannot be read, goes by the list left standing
   underneath it, the one the remote's number keys use; standby never does, since it
   wakes into television then. */
bool numbersCountInRadio()
{
	int mode = 0;
	const bool known = channelSource().currentMode(mode) == Status::Ok;
	if (known && (radioMode(mode) || televisionMode(mode)))
		return radioMode(mode);
	if (known && mode == NeutrinoModes::mode_avinput)
		return false;
	int back = 0;
	if (channelSource().returnMode(back) == Status::Ok && (radioMode(back) || televisionMode(back)))
		return radioMode(back);
	bool radio = false;
	if (known && mode != NeutrinoModes::mode_standby && channelSource().activeList(radio) == Status::Ok)
		return radio;
	return false;
}

} // namespace

Result<ChannelInfo> byNumber(int32_t number)
{
	if (number < 1)
		return fail(Status::NotFound, ErrorCode::NoSuchChannel, "channel numbers start at 1");
	const bool radio = numbersCountInRadio();
	Result<ChannelList> all = list(!radio);
	if (!all.ok())
		return fail(all.error());
	const ChannelList &channels = all.value();
	for (size_t i = 0; i < channels.size(); ++i)
	{
		if (channels[i].number == number)
			return ok(channels[i]);
	}
	char words[64];
	std::snprintf(words, sizeof(words), "no channel has number %d in the %s list", (int) number,
	              radio ? "radio" : "television");
	return fail(Status::NotFound, ErrorCode::NoSuchChannel, words);
}

Result<ChannelInfo> current()
{
	ChannelInfo out;
	Status s = channelSource().currentChannel(out);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoRunningChannel,
			    "nothing is playing");
	if (s != Status::Ok)
		return fail(s, ErrorCode::CurrentChannelUnresolved,
			    "the running channel is not in the channel list");
	applyPinRule(pinRule(), out);
	return ok(std::move(out));
}

namespace
{

// A mode that cannot be read is not standby.
Result<void> somethingCanPlay()
{
	int m = 0;
	if (channelSource().currentMode(m) == Status::Ok &&
	    m == NeutrinoModes::mode_standby)
		return fail(Status::NotFound, ErrorCode::NoRunningChannel,
			    "nothing is playing, the box is in standby");
	return ok();
}

} // anonymous namespace

Result<ChannelInfo> playing()
{
	Result<void> awake = somethingCanPlay();
	if (!awake.ok())
		return fail(awake.error());
	// The channel stack still names the last channel while the player shows a file.
	const playback::Snapshot shown = playback::snapshot();
	if (shown.active && !shown.timeshift)
		return fail(Status::NotFound, ErrorCode::NoRunningChannel,
			    "no channel is playing, the box plays a recording or a file; GET /api/v1/playback says which");
	return current();
}

Result<ChannelStreams> streams(ChannelId id)
{
	ChannelStreams out;
	Status s = channelSource().channelStreams(id, out);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoSuchChannel,
			    "no channel with that id");
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the channel list could not be read");
	return ok(std::move(out));
}

Result<BouquetList> bouquets()
{
	BouquetList out;
	Status s = channelSource().allBouquets(out);
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");
	return ok(std::move(out));
}

Result<ChannelList> bouquetChannels(uint32_t bouquet_id)
{
	ChannelList out;
	Status s = channelSource().bouquetChannels(bouquet_id, out);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoSuchBouquet,
			    "no bouquet with that id");
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");
	applyPinRule(out);
	return ok(std::move(out));
}

Result<int> mode()
{
	int out = 0;
	Status s = channelSource().currentMode(out);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoMode,
			    "the box has not picked a mode yet");
	if (s != Status::Ok)
		return fail(s, ErrorCode::ModeUnavailable,
			    "the box mode could not be read");
	return ok(out);
}

namespace
{

/* Where a path leads when it is a link, and nothing when it leads to itself.
   Cleared on equality rather than answered twice: a caller handed two equal
   paths would read the second as somewhere else the first points at. */
std::string leadsTo(const std::string &path)
{
	char real[PATH_MAX + 1];
	std::memset(real, 0, sizeof(real));
	if (realpath(path.c_str(), real) == NULL)
		return std::string();
	if (path == real)
		return std::string();
	return std::string(real);
}

/* A number and a name in one row, so the two cannot be put out of step: the
   table this is taken from kept them in two arrays walked by one index, a shape
   where reordering one renames every system. The number is a group and not one
   identifier: a system is issued a range of identifiers sharing an upper byte. */
struct CaSystem
{
	uint16_t    group;
	const char *name;
};

const CaSystem kCaSystems[] = {
	{ 0x0600, "Irdeto" },
	{ 0x1700, "Betacrypt" },
	{ 0x0100, "Seca" },
	{ 0x0500, "Viaccess" },
	{ 0x1800, "Nagra" },
	{ 0x0B00, "Conax" },
	{ 0x0D00, "Cryptoworks" },
	{ 0x0900, "Videoguard" },
	{ 0x2600, "Biss" },
	{ 0x4A00, "DreCrypt" },
	{ 0x0E00, "PowerVU" },
	{ 0x1000, "Tandberg" },
	{ 0x5600, "Verimatrix" },
};

// Nothing for an identifier no row names, which leaves the number standing on
// its own. A name taken off the nearest row would be this program saying
// something about a system it does not know.
const char *caSystemName(uint16_t caid)
{
	const uint16_t group = (uint16_t) (caid & 0xFF00);
	for (size_t i = 0; i < sizeof(kCaSystems) / sizeof(kCaSystems[0]); i++)
	{
		if (kCaSystems[i].group == group)
			return kCaSystems[i].name;
	}
	return "";
}

/* The two words the box files a reading of its channel lists under. Written
   once, so that the pair cannot come apart at the one place they are chosen
   between. */
const char kSoftReload[] = "webif_reload";
const char kHardReload[] = "webif_hardreload";

/* Held around every save of its channel files this layer asks the box for, and
   around putting a file in place up to the reading that takes it in: a save of
   the lists the box holds that fell between the two would write them over the
   file just put there, and the reading would read them back. A function's own,
   so this file carries no object whose construction order matters. Never held
   by the box's own threads, so waiting for the box while holding it waits for
   nobody who waits for it. */
OpenThreads::Mutex &filesLock()
{
	static OpenThreads::Mutex lock;
	return lock;
}

/* Held around every bouquet change this layer makes, from the check that resolves the
   name and asks the bouquets through the write and its reading back. Two changes at
   once could each pass a check the other then makes untrue: two lists that each leave
   out a channel the other bouquet still holds take it off the box between them. A
   reading of the channel lists and an uploaded list put in place, as this layer asks for
   them, hold it as well: they change the bouquets under such a check as much as a write
   does. The box's own rebuilds of its lists, a reload of the services or of the bouquet
   files from its loop or a screen and a scan, never take it: they mark the list as being
   rebuilt, and the name lookup every check and every change starts with refuses while
   the mark is set. A rebuild that starts between a check and its write is not covered.
   Taken before the lock of the channel files, which the write takes inside it, and never
   the other way round; never held by the box's own threads. Reentrant, so that a caller
   holding it across its own question (BouquetsHeld) has the change take it again. */
OpenThreads::ReentrantMutex &bouquetsLock()
{
	static OpenThreads::ReentrantMutex lock;
	return lock;
}

/* The outermost BouquetWrite of the calling thread, which the marks of the writes
   nested in it go to. */
thread_local BouquetWrite *outermost_write = NULL;

} // namespace

Result<std::string> logo(ChannelId id)
{
	/* The name the box has for the channel, and nothing where it has none. The
	   search goes by the name and by the identifier both, so a channel the list
	   does not hold narrows it rather than ending it. */
	std::string name;
	ChannelInfo c;
	if (channelSource().findChannel(id, c) == Status::Ok)
		name = c.name;

	std::string path;
	Status s = logoSource().logoFor(id, name, path);
	if (s != Status::Ok)
		return fail(s, ErrorCode::NoSuchLogo,
			    "no picture for that channel");
	return ok(std::move(path));
}

Result<LogoList> logos(bool tv, bool files)
{
	ChannelList all;
	Status s = channelSource().allChannels(tv, all);
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the channel list could not be read");

	LogoList out;
	out.reserve(all.size());
	for (size_t i = 0; i < all.size(); i++)
	{
		LogoInfo one;
		one.id = all[i].id;
		one.short_id = all[i].id & GUIDE_KEY_MASK;
		one.name = all[i].name;
		// Only where the caller asked for it: one walk of the picture
		// directories per channel.
		if (files)
		{
			std::string path;
			if (logoSource().logoFor(one.id, one.name, path) == Status::Ok)
			{
				one.path = path;
				one.resolved = leadsTo(path);
			}
		}
		out.push_back(std::move(one));
	}
	return ok(std::move(out));
}

Result<CaidList> currentCaids()
{
	Result<void> awake = somethingCanPlay();
	if (!awake.ok())
		return fail(awake.error());

	std::vector<uint16_t> raw;
	Status s = channelSource().currentCaids(raw);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoRunningChannel,
			    "nothing is playing");
	if (s != Status::Ok)
		return fail(s, ErrorCode::CurrentChannelUnresolved,
			    "the running channel is not in the channel list");

	CaidList out;
	out.reserve(raw.size());
	for (size_t i = 0; i < raw.size(); i++)
	{
		CaidInfo one;
		one.caid = raw[i];
		one.system = caSystemName(raw[i]);
		out.push_back(one);
	}
	return ok(std::move(out));
}

Result<void> reloadChannels(bool hard)
{
	/* The services are written out for the soft reading and not for the hard
	   one, which is the whole of what the two are: writing them out first is
	   what makes what the box holds win over what is on the disc. */
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	OpenThreads::ScopedLock<OpenThreads::Mutex> files(filesLock());
	BouquetWrite::markSent();
	Status s = channelSource().reloadChannels(!hard, hard ? kHardReload : kSoftReload);
	/* The channel stack was not there to be asked, which is the one way this
	   fails and is the same thing as a channel list that cannot be read. */
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the box did not read its channel lists again");
	// The daemon answers the reading once it is through with it.
	BouquetWrite::markSettled();
	return ok();
}

// The commands below name only which message they mean. How one is carried,
// and how a refusal reads, belongs to the transport rather than to the domain.

/* Here and not in the main loop, which cannot tell a web zap from a zap timer's.
   An unreadable mode refuses, or it could wake a box nobody said may be woken. */
Result<void> standbyAllows(bool wake)
{
	int m = 0;
	Status s = channelSource().currentMode(m);
	// No mode yet is a box starting up.
	if (s == Status::NotFound)
		return ok();
	if (s != Status::Ok)
		return fail(s, ErrorCode::ModeUnavailable,
			    "the box mode could not be read");
	if (m == NeutrinoModes::mode_standby && !wake)
		return fail(Status::Conflict, ErrorCode::BoxInStandby,
			    "the box is in standby");
	return ok();
}


Result<void> zap(ChannelId id, bool wake, bool stop_playback)
{
	ChannelInfo probe;
	Status s = channelSource().findChannel(id, probe);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoSuchChannel,
			    "no channel with that id");
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the channel list could not be read");
	Result<void> screen = plugins::screenFree();
	if (!screen.ok())
		return screen;

	/* The loop looks the channel up in its television and radio lists and
	   does not switch to one they leave out, so the zap would be accepted
	   and never made. zapit marks the channels, and the loop builds its
	   lists from the marks: a channel scan, fast scan included, and the
	   SDT monitor (scanSDT) change a mark at once, the lists change only
	   when the loop builds them again, and in between the two can
	   disagree. */
	if (probe.unlisted)
		return fail(Status::Conflict, ErrorCode::ChannelNotListed,
			    "the channel is in none of the channel lists the box zaps through");

	// Before standby: waking the box would not free the tuner.
	bool possible = false;
	s = channelSource().canZap(id, possible);
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the channel list could not be read");
	if (!possible)
		return fail(Status::Conflict, ErrorCode::RecordingHoldsTuner,
			    "a recording holds the tuner this channel needs");

	// The loop ends a file playback for a zap on its own, so leave is all this adds.
	Result<void> free = archive::playbackAllows(stop_playback);
	if (!free.ok())
		return free;

	// The loop zaps through channel lists the box builds only once it has a mode.
	int box_mode = 0;
	if (channelSource().currentMode(box_mode) == Status::NotFound)
		return fail(Status::Conflict, ErrorCode::ModeUnavailable, "the box has not finished starting");

	Result<void> allowed = standbyAllows(wake);
	if (!allowed.ok())
		return allowed;

	// Zeroed and not merely filled in, because the loop reads a whole event
	// out of this message and only one of its fields is this command's.
	CTimerd::EventInfo event = CTimerd::EventInfo();
	event.channel_id = (t_channel_id) id;

	return postPayload(NeutrinoMessages::ZAPTO, &event, sizeof(event));
}

bool shows(ChannelId id)
{
	int mode = 0;
	if (channelSource().currentMode(mode) != Status::Ok)
		return false;
	if (mode != NeutrinoModes::mode_tv && mode != NeutrinoModes::mode_radio &&
	    mode != NeutrinoModes::mode_webtv && mode != NeutrinoModes::mode_webradio)
		return false;
	ChannelInfo on;
	if (channelSource().currentChannel(on) != Status::Ok)
		return false;
	return on.id == id;
}

Result<void> setMode(Mode m, bool wake)
{
	Result<void> screen = plugins::screenFree();
	if (!screen.ok())
		return screen;

	/* The movie player's loop takes the message and would switch the mode under the
	   player, which stays on the screen over the new mode's channel. */
	Result<void> idle = archive::playerIdle();
	if (!idle.ok())
		return idle;

	// The loop zaps for a mode change as well, through the same lists as zap().
	int box_mode = 0;
	if (channelSource().currentMode(box_mode) == Status::NotFound)
		return fail(Status::Conflict, ErrorCode::ModeUnavailable, "the box has not finished starting");

	Result<void> allowed = standbyAllows(wake);
	if (!allowed.ok())
		return allowed;

	// The mode alone. The flag that can ride beside it would leave the running
	// channel where it is, which is not what asking for a mode means.
	// wakeup always, so a box that went into standby since the check wakes whole.
	neutrino_msg_data_t value = (m == Mode::Radio) ? NeutrinoModes::mode_radio
						       : NeutrinoModes::mode_tv;

	return postCommand(NeutrinoMessages::CHANGEMODE, value | NeutrinoModes::wakeup);
}

namespace
{

/* The position the source addresses that name by, for a call that changes the
   bouquet. One place, so that no two of the calls below can disagree about
   which bouquet a name means, and so that the answers for a name nothing
   carries and for a bouquet the box builds itself are written once. Such a
   bouquet is refused before anything is sent: the box writes it to none of its
   files and makes it again, so a change to it would not last. */
Result<uint32_t> position(const std::string &name)
{
	uint32_t id = 0;
	Status s = channelSource().bouquetByName(name, id);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoSuchBouquet,
			    "no bouquet of that name");
	if (s == Status::Conflict)
		return fail(s, ErrorCode::NameShared,
			    "more than one bouquet carries that name; rename one of them on the box first");
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");

	/* Asked of the position the name resolved to and not of the name: a
	   bouquet answers to its name inside the box as well as to the one it
	   shows, and the list carries only the second. */
	BouquetList all;
	s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");
	if (id >= 1 && id <= all.size() && !all[id - 1].editable)
		return fail(Status::Conflict, ErrorCode::BouquetNotEditable,
			    "the box builds this bouquet itself, so a change to it would not last");
	return ok(id);
}

/* What every write below ends with, and what makes looking for the change
   afterwards worth anything.

   A change is in memory until the list is written out. The box takes the
   commands in the order they were sent, so the save finds the change made, and
   after answering it numbers the lists again and tells the screen; the second
   call is there for a source whose save does not, and sends nothing on the box.
   Neither answer covers the numbering, which is why the third call is the one
   that waits before anything is read back. */
Result<void> writeOut()
{
	/* Held to the end, the wait included: the box answers the save before it is
	   through with it, and writes the services after that answer where a
	   channel left its last bouquet. Only the wait at the end says it is done. */
	OpenThreads::ScopedLock<OpenThreads::Mutex> files(filesLock());
	Status s = channelSource().saveBouquets();
	if (s != Status::Ok)
	{
		/* Said all the same, and answered with a code of its own. The box
		   carries a change out before it is asked to save it, and numbers its
		   lists again and tells the screen after a save that failed as well,
		   so the list it runs has the change and a page over the network
		   holds that list. Not the code for a change that did not happen: a
		   caller told that makes it again, and a second add finds the name
		   taken, a second rename finds the old name gone, and a second move
		   moves the bouquet on by another place. Whether the list really
		   carries the change is read back by the caller, as after a save that
		   went through. A box that cannot be waited on afterwards is answered
		   as one that cannot be waited on after a good save: the change is not
		   known to have been carried out, and nothing is said. */
		const Result<void> said = announceBouquetsChanged();
		if (!said.ok())
			return said;
		return fail(s, ErrorCode::BouquetNotSaved,
			    "saving the bouquet files failed: the list the box runs carries "
			    "the change, the files may not");
	}
	s = channelSource().reloadBouquets();
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetNotChanged,
			    "the change is saved, but the box did not number its lists again");

	/* Said here and not at any of the seven, for the reason the writing out is
	   here. The wait that makes it true is the announcing call's own. */
	return announceBouquetsChanged();
}

// What a write of the bouquet itself answers when the box turns it down: the
// code for a change not made, as is a change the list read back does not carry.
// A save that failed has a code of its own; both are stated where they are
// declared.
Result<void> changed(Status s)
{
	// Whatever the answer, the daemon may hold commands of this change.
	BouquetWrite::markSent();
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetNotChanged,
			    "the box did not change the bouquet");
	return writeOut();
}

/* Every call below ends by reading its own change back, because everything up to
   here answers for the sending and not for the doing: the box takes each command
   off a socket and acts on it afterwards, so the one failure none of the answers
   above can see is the command that arrived and did nothing.

   What the reading back cannot see is the file the list was written to. It reads
   the list the box is holding, and a box that could not keep the file looks from
   here exactly like one that did.

   Each call gets the read that fits it rather than one read for all seven,
   because the same list satisfies a rename and fails a move. */

// The list read back is not the one that was asked for. The code is the one a
// refusal already answers with: what a caller is told is that the bouquet is not
// what it asked for.
Result<void> notChanged()
{
	return fail(Status::Internal, ErrorCode::BouquetNotChanged,
		    "the box took the change and the bouquet list does not carry it");
}

// Whether the change is to be looked for in the list: after a write that went
// through, and after one whose save alone failed, the box carrying the change
// either way.
bool lookFor(const Result<void> &done)
{
	return done.ok() || done.error().code == ErrorCode::BouquetNotSaved;
}

// What a call answers once the change was looked for: what the writing out
// answered when the list carries the change, and what the reading found when
// it does not, a save that failed on a change the box never made being a change
// not made.
Result<void> settled(const Result<void> &done, const Result<void> &there)
{
	return there.ok() ? done : there;
}

// And the list could not be read at all, which says nothing about what the box
// did with the change and must not be answered as though it had.
Result<void> unreadable(Status s)
{
	return fail(s, ErrorCode::BouquetListUnavailable,
		    "the bouquet list could not be read");
}

// Whether the list carries that name now. The same lookup position() makes and
// not a call of it, because a name nothing carries is an answer here and a
// refusal there.
Result<void> probeName(const std::string &name, bool wanted)
{
	uint32_t id = 0;
	const Status s = channelSource().bouquetByName(name, id);
	if (s == Status::Ok)
		return wanted ? ok() : notChanged();
	if (s == Status::NotFound)
		return wanted ? notChanged() : ok();
	return unreadable(s);
}

// Where the list carries it now, which is the whole of what a move is: the
// name is in the list either way and only the place it sits at moved.
Result<void> probePosition(const std::string &name, uint32_t id)
{
	uint32_t now = 0;
	const Status s = channelSource().bouquetByName(name, now);
	if (s == Status::NotFound)
		return notChanged();
	if (s != Status::Ok)
		return unreadable(s);
	return (now == id) ? ok() : notChanged();
}

// Which of the two states a bouquet carries. One read for both of them,
// because they are a bit each on one record and differ only in which bit.
enum class Flag { Hidden, Locked };

Result<void> probeFlag(const std::string &name, Flag which, bool on)
{
	uint32_t id = 0;
	Status s = channelSource().bouquetByName(name, id);
	if (s == Status::NotFound)
		return notChanged();
	if (s != Status::Ok)
		return unreadable(s);

	BouquetList all;
	s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return unreadable(s);

	// Taken at the position the lookup answered with rather than found by
	// walking the list for the name: a bouquet keeps its identity and the
	// caption it prints in two fields, and only that lookup knows both.
	if (id == 0 || (size_t) id > all.size())
		return notChanged();

	const BouquetInfo &one = all[id - 1];
	const bool now = (which == Flag::Hidden) ? one.hidden : one.locked;
	return (now == on) ? ok() : notChanged();
}

// Mirrors the channel stack's own split, where everything that is not radio
// counts as television.
bool isTelevision(ServiceKind k)
{
	return k != ServiceKind::Radio && k != ServiceKind::WebRadio;
}

/* Each channel once, at the first place the list names it. A bouquet file can
   name a channel twice and the box then holds both, while the listing answers
   each channel once, so this is the half as a caller reads it. */
ChannelIdList onceEach(const ChannelIdList &list)
{
	ChannelIdList out;
	out.reserve(list.size());
	std::set<ChannelId> seen;
	for (size_t i = 0; i < list.size(); i++)
		if (seen.insert(list[i]).second)
			out.push_back(list[i]);
	return out;
}

/* The half the list was written to, whole. Compared as a sequence and not as a
   set, because the box counts the numbers it draws beside a channel off that
   order, so a read that only asked which channels are in the half would pass a
   write that put them in and lost the order.

   Compared as the listing answers it, each channel once. A half that held a
   channel twice keeps the second one: the list names the channel, so it is not
   taken out, and taking it out would take out both and could take the channel
   off the box. The moves put it behind the list, and a reading back held to
   every entry found the half longer than the list and answered that nothing
   had changed, for every list sent to such a bouquet. */
Result<void> probeChannels(const std::string &name, const ChannelIdList &ids, Mode kind)
{
	uint32_t id = 0;
	Status s = channelSource().bouquetByName(name, id);
	if (s == Status::NotFound)
		return notChanged();
	if (s != Status::Ok)
		return unreadable(s);

	ChannelList now;
	s = channelSource().bouquetChannels(id, now);
	if (s == Status::NotFound)
		return notChanged();
	if (s != Status::Ok)
		return unreadable(s);

	ChannelIdList half;
	half.reserve(now.size());
	for (size_t i = 0; i < now.size(); i++)
		if (isTelevision(now[i].kind) == (kind == Mode::Tv))
			half.push_back(now[i].id);
	return (onceEach(half) == ids) ? ok() : notChanged();
}

// Whether the list carries a channel of that id.
bool listed(const ChannelList &l, ChannelId id)
{
	for (size_t i = 0; i < l.size(); i++)
		if (l[i].id == id)
			return true;
	return false;
}

/* Takes out of leaving every channel a bouquet other than the one at that position keeps
   on the box. Any bouquet keeps a channel the box has from a scan or a web list, the
   provider lists and a hidden bouquet too, as they do there. One the box knows only from
   the bouquet files is kept by a user bouquet alone: a reading of the lists takes the
   provider lists first, which leave out a channel the box does not have, and makes such
   a channel again from the user bouquets only. */
Status dropKeptElsewhere(uint32_t at, ChannelList &leaving)
{
	BouquetList all;
	Status s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return s;
	for (size_t b = 0; b < all.size() && !leaving.empty(); b++)
	{
		if (all[b].id == at)
			continue;
		ChannelList members;
		s = channelSource().bouquetChannels(all[b].id, members);
		if (s == Status::NotFound)
			continue;
		if (s != Status::Ok)
			return s;
		const bool user = all[b].user_bouquet;
		for (size_t m = 0; m < members.size(); m++)
		{
			const ChannelId id = members[m].id;
			leaving.erase(std::remove_if(leaving.begin(), leaving.end(),
			                             [id, user](const ChannelInfo &c)
			                             { return c.id == id && (user || !c.bouquet_only); }),
			              leaving.end());
		}
	}
	return Status::Ok;
}

/* What the list costs the box: the channels the half holds now that the list
   leaves out and that no other bouquet keeps. The channel stack forgets a channel
   that leaves the last bouquet holding it, and a reading of the lists one it knows
   only from the bouquet files once no user bouquet names it, so these would be gone
   from the box. */
Status leftAlone(uint32_t at, const ChannelIdList &ids, Mode kind, ChannelIdList &out)
{
	// A bouquet the source no longer knows holds nothing, here and below.
	ChannelList held;
	Status s = channelSource().bouquetChannels(at, held);
	if (s != Status::Ok && s != Status::NotFound)
		return s;

	// Once each, however often the bouquet file names it.
	ChannelList leaving;
	for (size_t i = 0; i < held.size(); i++)
		if (isTelevision(held[i].kind) == (kind == Mode::Tv) &&
		    std::find(ids.begin(), ids.end(), held[i].id) == ids.end() &&
		    !listed(leaving, held[i].id))
			leaving.push_back(held[i]);
	if (leaving.empty())
		return Status::Ok;

	s = dropKeptElsewhere(at, leaving);
	if (s != Status::Ok)
		return s;
	ChannelIdList alone;
	for (size_t i = 0; i < leaving.size(); i++)
		alone.push_back(leaving[i].id);
	out = alone;
	return Status::Ok;
}

/* What deleting the bouquet takes off the box: the channels the box knows only from
   bouquet files that no other user bouquet names. A channel it has from a scan or a web
   list stays, filed among its other channels. */
Status lostWithBouquet(uint32_t at, ChannelIdList &out)
{
	out.clear();
	ChannelList held;
	Status s = channelSource().bouquetChannels(at, held);
	if (s == Status::NotFound)
		return Status::Ok;
	if (s != Status::Ok)
		return s;

	ChannelList only;
	for (size_t i = 0; i < held.size(); i++)
		if (held[i].bouquet_only && !listed(only, held[i].id))
			only.push_back(held[i]);
	if (only.empty())
		return Status::Ok;

	s = dropKeptElsewhere(at, only);
	if (s != Status::Ok)
		return s;
	for (size_t i = 0; i < only.size(); i++)
		out.push_back(only[i].id);
	return Status::Ok;
}

// The first few of them, in the form the routes write an id in.
std::string idsText(const ChannelIdList &ids)
{
	std::string d;
	const size_t shown = (ids.size() < 8) ? ids.size() : 8;
	for (size_t i = 0; i < shown; i++)
	{
		char hex[24];
		std::snprintf(hex, sizeof(hex), "%llx", (unsigned long long) ids[i]);
		d += (i == 0) ? "" : ", ";
		d += hex;
	}
	if (ids.size() > shown)
		d += " and more";
	return d;
}

// Says which ones.
std::string removalDetail(const ChannelIdList &alone)
{
	std::string d = "no other bouquet holds " + idsText(alone);
	d += (alone.size() == 1)
		? ", so the box would forget it; send the list again with remove_from_box to take it off the box"
		: ", so the box would forget them; send the list again with remove_from_box to take them off the box";
	return d;
}

/* Which of the channels leaving the bouquet at would lose the parental lock they carry of
   their own: those no other bouquet of the user's file holds. That file takes every
   bouquet the user owns, one a web list took over included, is written with every change
   and sets such a lock again for every channel it names when the lists are read; the
   provider file, the bouquet of the remaining channels and the web lists keep nothing that
   way (CBouquetManager::writeBouquetFile, parseBouquetsXml). Nothing leaves a bouquet that
   cannot be changed at all: the change itself refuses it. */
Status ownLocksLost(uint32_t at, const ChannelList &leaving, ChannelIdList &out)
{
	out.clear();
	ChannelList locked;
	for (size_t i = 0; i < leaving.size(); i++)
		if (leaving[i].locked_own && !listed(locked, leaving[i].id))
			locked.push_back(leaving[i]);
	if (locked.empty())
		return Status::Ok;

	BouquetList all;
	Status s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return s;
	for (size_t b = 0; b < all.size(); b++)
		if (all[b].id == at && !all[b].editable)
			return Status::Ok;
	for (size_t b = 0; b < all.size() && !locked.empty(); b++)
	{
		if (all[b].id == at || !all[b].user_bouquet || all[b].origin == BouquetOrigin::Other)
			continue;
		ChannelList members;
		s = channelSource().bouquetChannels(all[b].id, members);
		if (s == Status::NotFound)
			continue;
		if (s != Status::Ok)
			return s;
		for (size_t m = 0; m < members.size(); m++)
		{
			const ChannelId id = members[m].id;
			locked.erase(std::remove_if(locked.begin(), locked.end(),
			                            [id](const ChannelInfo &c) { return c.id == id; }),
			             locked.end());
		}
	}
	for (size_t i = 0; i < locked.size(); i++)
		out.push_back(locked[i].id);
	return Status::Ok;
}

// The refusal naming them.
Result<void> lockWouldBeLost(const ChannelIdList &lost)
{
	const bool one = lost.size() == 1;
	return fail(Status::Conflict, ErrorCode::ChannelLockWouldBeLost,
		    std::string(one ? "a channel" : "channels") + " with a parental lock of " +
		    (one ? "its" : "their") + " own would run without it after the next restart, as no " +
		    "other user bouquet holds " + (one ? "it: " : "them: ") + idsText(lost));
}

// What one half of the bouquet at holds that the list leaves out.
Status leftOut(uint32_t at, const ChannelIdList &ids, Mode kind, ChannelList &out)
{
	out.clear();
	ChannelList held;
	const Status s = channelSource().bouquetChannels(at, held);
	if (s == Status::NotFound)
		return Status::Ok;
	if (s != Status::Ok)
		return s;
	for (size_t i = 0; i < held.size(); i++)
		if (isTelevision(held[i].kind) == (kind == Mode::Tv) &&
		    std::find(ids.begin(), ids.end(), held[i].id) == ids.end())
			out.push_back(held[i]);
	return Status::Ok;
}

} // namespace

Result<void> addBouquet(const std::string &name)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	uint32_t taken = 0;
	Status s = channelSource().bouquetByName(name, taken);
	if (s == Status::Ok || s == Status::Conflict)
		return fail(Status::Conflict, ErrorCode::NameTaken,
			    "a bouquet of that name is already there");
	if (s != Status::NotFound)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");

	const Result<void> made = changed(channelSource().addBouquet(name));
	if (!lookFor(made))
		return made;
	return settled(made, probeName(name, true));
}

Result<void> renameBouquet(const std::string &from, const std::string &to)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(from);
	if (!at.ok())
		return fail(at.error());

	// Asked before the rename and not after, so a name something else carries
	// leaves both bouquets as they were. Renaming to the name it already has is
	// refused by this as well, which is the honest answer: the name is taken.
	uint32_t taken = 0;
	Status s = channelSource().bouquetByName(to, taken);
	if (s == Status::Ok || s == Status::Conflict)
		return fail(Status::Conflict, ErrorCode::NameTaken,
			    "a bouquet of that name is already there");
	if (s != Status::NotFound)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");

	const Result<void> done = changed(channelSource().renameBouquet(at.value(), to));
	if (!lookFor(done))
		return done;

	/* Both ends of it, because each answers a failure the other passes: a rename
	   that landed on the bouquet beside the one it was meant for leaves the new
	   name in the list with the old one still beside it, and one whose name
	   arrived cut short leaves the old name gone and the new one nowhere. */
	const Result<void> there = probeName(to, true);
	if (!there.ok())
		return there;
	return settled(done, probeName(from, false));
}

Result<void> moveBouquet(const std::string &name, Direction d)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());

	// How long the list is, because the last bouquet has nowhere below it and
	// the source is told a position rather than a direction.
	BouquetList all;
	Status s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable,
			    "the bouquet list could not be read");

	const uint32_t id = at.value();
	const bool up = (d == Direction::Up);
	if (up ? (id <= 1) : (id >= (uint32_t) all.size()))
		return fail(Status::InvalidArgument, ErrorCode::AlreadyAtTheEnd,
			    "the bouquet is already at that end of the list");

	const uint32_t to = up ? id - 1 : id + 1;
	const Result<void> done = changed(channelSource().moveBouquet(id, to));
	if (!lookFor(done))
		return done;
	return settled(done, probePosition(name, to));
}

namespace
{

// Where a bouquet stands among the user's own in a list already read; place 0 for any other.
OwnPlace ownPlaceIn(const BouquetList &all, uint32_t id)
{
	OwnPlace at;
	at.id = id;
	at.place = 0;
	at.of = 0;
	for (size_t i = 0; i < all.size(); ++i)
	{
		if (!all[i].user_bouquet)
			continue;
		++at.of;
		if (i + 1 == id)
			at.place = at.of;
	}
	return at;
}

// The id in the whole list of the user's own bouquet at that place, 0 where none stands there.
uint32_t ownIdAt(const BouquetList &all, uint32_t place)
{
	uint32_t seen = 0;
	for (size_t i = 0; i < all.size(); ++i)
	{
		if (all[i].user_bouquet && ++seen == place)
			return (uint32_t) (i + 1);
	}
	return 0;
}

Result<void> placeNotKept()
{
	return fail(Status::InvalidArgument, ErrorCode::PlaceNotKept,
		    "the box sorts the bouquets it is sent itself and keeps a place only among "
		    "the user's own bouquets");
}

// Where the list carries the bouquet among the user's own now, which is what such a move is.
Result<OwnPlace> ownPlaceNow(const std::string &name)
{
	uint32_t id = 0;
	Status s = channelSource().bouquetByName(name, id);
	if (s == Status::NotFound)
		return fail(notChanged().error());
	if (s != Status::Ok)
		return fail(unreadable(s).error());
	BouquetList all;
	s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return fail(unreadable(s).error());
	return ok(ownPlaceIn(all, id));
}

/* Both moves, from reading the places to looking for the result under one hold of the
   lock, so no other change of this layer comes between the place read and the move.
   The source is told the id of the user's own bouquet that holds the place asked for:
   taken out and put back in there, the bouquet lands before it on the way up and after
   it on the way down, which is that place among the user's own either way. */
Result<OwnPlace> moveOwn(const std::string &name, bool by_one, Direction d, uint32_t place)
{
	BouquetWrite write;
	if (!write.admitted())
		return fail(editedAtBox().error());
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());
	BouquetList all;
	Status s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return fail(unreadable(s).error());
	const uint32_t id = at.value();
	if (id < 1 || id > all.size())
		return fail(unreadable(Status::Internal).error());
	if (!all[id - 1].user_bouquet)
		return fail(placeNotKept().error());

	const OwnPlace now = ownPlaceIn(all, id);
	uint32_t want = place;
	if (by_one)
	{
		const bool up = (d == Direction::Up);
		if (up ? (now.place <= 1) : (now.place >= now.of))
			return fail(Status::InvalidArgument, ErrorCode::AlreadyAtTheEnd,
				    "the bouquet is already at that end of the user's own bouquets");
		want = up ? now.place - 1 : now.place + 1;
	}
	else if (want < 1 || want > now.of)
	{
		char range[96];
		std::snprintf(range, sizeof(range), "the user's own bouquets hold places 1 to %u",
			      (unsigned) now.of);
		return fail(Status::InvalidArgument, ErrorCode::OutOfRange, range);
	}
	if (want == now.place)
		return ok(now);

	const Result<void> done = changed(channelSource().moveBouquet(id, ownIdAt(all, want)));
	if (!lookFor(done))
		return fail(done.error());
	const Result<OwnPlace> there = ownPlaceNow(name);
	if (!there.ok())
		return there;
	if (there.value().place != want)
		return fail(notChanged().error());
	// A save that failed on a move the list carries is answered as a save that failed.
	if (!done.ok())
		return fail(done.error());
	return there;
}

} // namespace

Result<OwnPlace> moveOwnBouquet(const std::string &name, uint32_t place)
{
	return moveOwn(name, false, Direction::Up, place);
}

Result<OwnPlace> moveOwnBouquetBy(const std::string &name, Direction d)
{
	return moveOwn(name, true, d, 0);
}

Result<OwnPlace> ownBouquetPlace(const std::string &name)
{
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());
	BouquetList all;
	const Status s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable, "the bouquet list could not be read");
	const uint32_t id = at.value();
	if (id < 1 || id > all.size())
		return fail(Status::Internal, ErrorCode::BouquetListUnavailable, "the bouquet list could not be read");
	if (!all[id - 1].user_bouquet)
		return fail(placeNotKept().error());
	return ok(ownPlaceIn(all, id));
}

BouquetWrite::BouquetWrite()
	: outermost_(outermost_write == NULL),
	  unsettled_(false)
{
	if (outermost_)
		outermost_write = this;
}

BouquetWrite::~BouquetWrite()
{
	if (!outermost_)
		return;
	outermost_write = NULL;
	/* The gate is given back after this body, by the member's destructor, so
	   the box stays out until the daemon has confirmed. */
	if (gate_.admitted() && unsettled_)
		(void) channelSource().settleCommands();
}

bool BouquetWrite::admitted() const
{
	return gate_.admitted();
}

void BouquetWrite::markSent()
{
	if (outermost_write != NULL)
		outermost_write->unsettled_ = true;
}

void BouquetWrite::markSettled()
{
	if (outermost_write != NULL)
		outermost_write->unsettled_ = false;
}

Result<void> editedAtBox()
{
	return fail(Status::Busy, ErrorCode::BouquetsEditedAtBox,
		    "the box is editing or reloading its bouquets right now; nothing was changed");
}

BouquetsHeld::BouquetsHeld(bool take)
	: taken_(false),
	  write_(NULL)
{
	if (!take)
		return;
	write_ = new BouquetWrite();
	if (!write_->admitted())
		return;
	bouquetsLock().lock();
	taken_ = true;
}

BouquetsHeld::~BouquetsHeld()
{
	if (taken_)
		bouquetsLock().unlock();
	// After the lock: a write that sent something waits for the daemon here.
	delete write_;
}

bool BouquetsHeld::admitted() const
{
	return write_ == NULL || write_->admitted();
}

Result<void> bouquetUnlocked(const std::string &name)
{
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	uint32_t at = 0;
	Status s = channelSource().bouquetByName(name, at);
	if (s == Status::NotFound || s == Status::Conflict)
		return ok();
	if (s != Status::Ok)
		return unreadable(s);
	BouquetList all;
	s = channelSource().allBouquets(all);
	if (s != Status::Ok)
		return unreadable(s);
	// A position the list no longer has is no answer that the bouquet is unlocked.
	if (at < 1 || at > all.size())
		return unreadable(Status::Internal);
	if (all[at - 1].locked)
		return fail(Status::Conflict, ErrorCode::BouquetLocked, "the bouquet is behind the parental lock");
	return ok();
}

Result<void> bouquetsStartUnlocked()
{
	/* Through the source and not the settings layer: that one answers a value the store
	   does not hold with the declared default, which here is the answer that lets a change
	   through. */
	const char *const key = "parentallock_defaultlocked";
	const SettingsSource &src = settingsSource();
	long waiting = 0;
	long running = 0;
	if (src.readInt(key, waiting) != Status::Ok || src.readAppliedInt(key, running) != Status::Ok
	    || waiting < 0 || waiting > 1 || running < 0 || running > 1)
		return fail(Status::Internal, ErrorCode::SettingUnreadable,
			    "the parental lock settings could not be read");
	if (waiting != 0 || running != 0)
		return fail(Status::Denied, ErrorCode::ParentalDefaultLocked,
			    "this box locks every bouquet by default, or is about to, and there a bouquet's "
			    "lock flag takes the pre-lock off its channels; locks, the channels of bouquets and "
			    "deleting bouquets stay with the user, at the box or in the Web-UI's bouquet "
			    "editor");
	return ok();
}

bool pinPromptNever()
{
	const char *const key = "parentallock_prompt";
	const SettingsSource &src = settingsSource();
	long waiting = -1;
	long running = -1;
	return src.readInt(key, waiting) == Status::Ok && src.readAppliedInt(key, running) == Status::Ok
	       && waiting == 0 && running == 0;
}

Result<BouquetSnapshot> bouquetSnapshot(const std::string &name)
{
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	BouquetSnapshot out;
	const Status s = channelSource().bouquetSnapshot(name, out);
	if (s == Status::NotFound)
		return fail(s, ErrorCode::NoSuchBouquet, "no bouquet of that name");
	if (s == Status::Conflict)
		return fail(s, ErrorCode::NameShared, "more than one bouquet carries that name");
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetListUnavailable, "the bouquet list could not be read");
	return ok(out);
}

Result<void> deleteKeepsChannels(const std::string &name)
{
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	/* A name nothing or more than one bouquet carries is the delete's to refuse, and a
	   list that cannot be read is no answer that the delete keeps them. */
	uint32_t at = 0;
	Status s = channelSource().bouquetByName(name, at);
	if (s == Status::NotFound || s == Status::Conflict)
		return ok();
	if (s != Status::Ok)
		return unreadable(s);

	ChannelIdList lost;
	s = lostWithBouquet(at, lost);
	if (s != Status::Ok)
		return unreadable(s);
	if (lost.empty())
		return ok();
	return fail(Status::Conflict, ErrorCode::ChannelWouldBeRemoved,
		    "deleting the bouquet would take off the box " +
		    std::string(lost.size() == 1 ? "a channel" : "channels") +
		    " no other user bouquet holds: " + idsText(lost));
}

Result<void> deleteKeepsOwnLocks(const std::string &name)
{
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	uint32_t at = 0;
	Status s = channelSource().bouquetByName(name, at);
	if (s == Status::NotFound || s == Status::Conflict)
		return ok();
	if (s != Status::Ok)
		return unreadable(s);

	ChannelList held;
	s = channelSource().bouquetChannels(at, held);
	if (s == Status::NotFound)
		return ok();
	if (s != Status::Ok)
		return unreadable(s);
	ChannelIdList lost;
	s = ownLocksLost(at, held, lost);
	if (s != Status::Ok)
		return unreadable(s);
	return lost.empty() ? ok() : lockWouldBeLost(lost);
}

Result<void> listKeepsOwnLocks(const std::string &name, const ChannelIdList &ids, Mode kind)
{
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	uint32_t at = 0;
	Status s = channelSource().bouquetByName(name, at);
	if (s == Status::NotFound || s == Status::Conflict)
		return ok();
	if (s != Status::Ok)
		return unreadable(s);

	ChannelList leaving;
	s = leftOut(at, ids, kind, leaving);
	if (s != Status::Ok)
		return unreadable(s);
	ChannelIdList lost;
	s = ownLocksLost(at, leaving, lost);
	if (s != Status::Ok)
		return unreadable(s);
	return lost.empty() ? ok() : lockWouldBeLost(lost);
}

Result<void> deleteBouquet(const std::string &name)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());

	const Result<void> done = changed(channelSource().deleteBouquet(at.value()));
	if (!lookFor(done))
		return done;
	return settled(done, probeName(name, false));
}

Result<void> setBouquetHidden(const std::string &name, bool hidden)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());

	const Result<void> done = changed(channelSource().setBouquetHidden(at.value(), hidden));
	if (!lookFor(done))
		return done;
	return settled(done, probeFlag(name, Flag::Hidden, hidden));
}

Result<void> setBouquetLock(const std::string &name, bool locked)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());

	const Result<void> done = changed(channelSource().setBouquetLock(at.value(), locked));
	if (!lookFor(done))
		return done;
	return settled(done, probeFlag(name, Flag::Locked, locked));
}

Result<void> setBouquetChannels(const std::string &name, const ChannelIdList &asked, Mode kind,
                                bool remove_from_box)
{
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();
	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	Result<uint32_t> at = position(name);
	if (!at.ok())
		return fail(at.error());

	/* A channel named twice once, where it is named first, as the route already
	   reads a body. The box would put it in twice, the half being read before
	   anything is sent. */
	const ChannelIdList ids = onceEach(asked);

	/* Every one of them before any of them, because what follows replaces what
	   the bouquet held: a list checked as it was applied would leave the bouquet
	   holding the part of it that was good while the caller is told it failed. */
	for (size_t i = 0; i < ids.size(); i++)
	{
		ChannelInfo probe;
		Status s = channelSource().findChannel(ids[i], probe);
		if (s == Status::NotFound)
			return fail(s, ErrorCode::NoSuchChannel,
				    "no channel with that id");
		if (s != Status::Ok)
			return fail(s, ErrorCode::ChannelListUnavailable,
				    "the channel list could not be read");
		/* The box files a channel by its own kind and not by the half it is
		   named for, so one of the other kind would go into the other half
		   and the half named here would come out without it. */
		if (isTelevision(probe.kind) != (kind == Mode::Tv))
			return fail(Status::InvalidArgument, ErrorCode::WrongKindOfChannel,
				    kind == Mode::Tv ? "a radio channel cannot go into the television list"
						     : "a television channel cannot go into the radio list");
	}

	/* Asked before anything changes as well, so that a refusal leaves the
	   bouquet as it was. Without this a page that only meant to tidy a bouquet
	   could take a channel off the box for good, which nothing but a scan brings
	   back. */
	if (!remove_from_box)
	{
		ChannelIdList alone;
		Status s = leftAlone(at.value(), ids, kind, alone);
		if (s != Status::Ok)
			return unreadable(s);
		if (!alone.empty())
			return fail(Status::Conflict, ErrorCode::ChannelWouldBeRemoved,
				    removalDetail(alone));
	}

	const Result<void> done =
		changed(channelSource().setBouquetChannels(at.value(), ids, kind == Mode::Tv));
	if (!lookFor(done))
		return done;
	return settled(done, probeChannels(name, ids, kind));
}

Result<void> announceBouquetsChanged()
{
	/* The wait first. Of what it is given the box answers only the save, as
	   soon as the files are out, and it numbers the lists again after that
	   answer, so the call that sent the last command comes back while the box
	   still has work of it in front of it. A reader woken any earlier would
	   find the change with the numbering and the bouquet of everything no
	   other bouquet holds from before it, and go away with that. */
	Status s = channelSource().awaitCommands();
	if (s != Status::Ok)
		return fail(s, ErrorCode::BouquetNotChanged,
			    "the change did not reach the box");
	BouquetWrite::markSettled();

	publishBouquetsChanged();
	return ok();
}

void publishBouquetsChanged()
{
	/* It names no bouquet. What a change does is not confined to the bouquet it
	   was made about, because a move renumbers its neighbour and a delete moves
	   everything below it. */
	Event e;
	e.type = EventType::BouquetsChanged;
	EventBus::instance().publish(e);
}


namespace internal
{

const char *upload_dir = "/tmp";
const char *zapit_dir = ZAPITDIR;

bool filesLockTaken()
{
	if (filesLock().trylock() != 0)
		return true;
	filesLock().unlock();
	return false;
}

bool bouquetsLockTaken()
{
	if (bouquetsLock().trylock() != 0)
		return true;
	bouquetsLock().unlock();
	return false;
}

} // namespace internal

namespace
{

// The four files by name, each with whether it is one of the two that list services.
struct ChannelFileName
{
	ChannelFile which;
	const char *name;
	bool services;
};

const ChannelFileName kChannelFiles[] = {
	{ ServicesFile,     "services.xml",   true },
	{ MyServicesFile,   "myservices.xml", true },
	{ BouquetsFile,     "bouquets.xml",   false },
	{ UserBouquetsFile, "ubouquets.xml",  false },
};

bool letterOrDigit(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// A name in the upload directory and nothing more: no way out of it, no hidden name.
bool plainUpload(const std::string &file)
{
	if (file.size() < 5 || file.size() > 128 || !letterOrDigit(file[0]))
		return false;
	for (size_t i = 0; i < file.size(); ++i)
	{
		const char c = file[i];
		if (!letterOrDigit(c) && c != '.' && c != '_' && c != '-')
			return false;
	}
	return file.compare(file.size() - 4, 4, ".xml") == 0;
}

enum class Copy { Done, TooLarge, Broken };

// All of in written to out, as long as that is no more than most bytes.
Copy copyAtMost(int in, int out, size_t most)
{
	std::vector<char> buf(65536);
	size_t total = 0;
	for (;;)
	{
		const ssize_t n = read(in, &buf[0], buf.size());
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return Copy::Broken;
		if (n == 0)
			return Copy::Done;
		total += (size_t) n;
		if (total > most)
			return Copy::TooLarge;
		ssize_t done = 0;
		while (done < n)
		{
			const ssize_t w = write(out, &buf[done], n - done);
			if (w < 0 && errno == EINTR)
				continue;
			if (w <= 0)
				return Copy::Broken;
			done += w;
		}
	}
}

/* The upload, copied to to, a name of this program's own. Opened without
   following a link and without waiting, so neither a link nor a pipe put in the
   upload's place after it was looked at is read, and refused unless it is a
   regular file. */
Copy takeOver(const std::string &from, const std::string &to)
{
	const int in = open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (in < 0)
		return Copy::Broken;
	struct stat st;
	if (fstat(in, &st) != 0 || !S_ISREG(st.st_mode))
	{
		close(in);
		return Copy::Broken;
	}
	const int out = open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0)
	{
		close(in);
		return Copy::Broken;
	}
	Copy c = copyAtMost(in, out, kMaxChannelFileBytes);
	close(in);
	if (close(out) != 0 && c == Copy::Done)
		c = Copy::Broken;
	return c;
}

// The directory the upload was copied into, with the copy.
void removeStaging(const std::string &dir, const std::string &copy)
{
	unlink(copy.c_str());
	rmdir(dir.c_str());
}

/* Whether the box's own reader takes the file and it is a list of the kind its
   name says: the root element zapit, holding only the elements the box reads
   out of such a file. Anything else would read as no channels or no bouquets
   at all, once the box's own file is gone. A child without a name is text
   between the elements, which the box passes over as well. Each sat, cable and
   terrestrial element has to carry its name, as the box's own files do: the
   reader makes a string of a cable's or a terrestrial's unasked, and one
   without would bring the box down on every start. Written for both trees the
   reader can be built on, the tree of its own and pugixml, whose node is a
   value and not a pointer. */
bool channelFileOk(const std::string &path, bool services, std::string &why)
{
	xmlDocPtr doc = parseXmlFile(path.c_str(), false);
	if (doc == NULL)
	{
		why = "the file is no XML the box can read";
		return false;
	}
	bool ok = true;
	const xmlNodePtr root = xmlDocGetRootElement(doc);
	const char *top = root ? xmlGetName(root) : NULL;
	if (top == NULL || std::strcmp(top, "zapit") != 0)
	{
		why = "the file's root element is not zapit";
		ok = false;
	}
	for (xmlNodePtr n = ok ? xmlChildrenNode(root) : xmlNodePtr(); ok && n; n = xmlNextNode(n))
	{
		const char *name = xmlGetName(n);
		if (name == NULL || *name == '\0')
			continue;
		if (services)
		{
			if (std::strcmp(name, "sat") != 0 && std::strcmp(name, "cable") != 0 &&
			    std::strcmp(name, "terrestrial") != 0)
			{
				why = std::string("the file is no list of services: it holds a ") + name +
				      " element where only sat, cable and terrestrial belong";
				ok = false;
			}
			else if (xmlGetAttribute(n, "name") == NULL)
			{
				why = std::string("the file has a ") + name + " element without the name the box looks it up by";
				ok = false;
			}
		}
		else if (std::strcmp(name, "Bouquet") != 0)
		{
			why = std::string("the file is no list of bouquets: it holds a ") + name +
			      " element where only Bouquet belongs";
			ok = false;
		}
	}
	xmlFreeDoc(doc);
	return ok;
}

enum class Placed { InPlace, NotDurable, Untouched };

/* The checked copy put in place of the box's file: written beside it under a
   hidden name, on the disc before the rename, with the mode the box's own
   files have, and renamed over it, so a reader finds the old file or the new
   one. The rename replaces a link in the file's place and does not follow it.
   NotDurable for a file in place whose rename the disc did not confirm, which
   is still to be read in; Untouched where the box's file is as it was. */
Placed putInPlace(const std::string &copy, const std::string &dir, const char *name)
{
	const int d = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (d < 0)
		return Placed::Untouched;
	const int in = open(copy.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (in < 0)
	{
		close(d);
		return Placed::Untouched;
	}
	std::string pattern = dir + "/." + name + ".XXXXXX";
	std::vector<char> buf(pattern.begin(), pattern.end());
	buf.push_back('\0');
	const int out = mkstemp(&buf[0]);
	if (out < 0)
	{
		close(in);
		close(d);
		return Placed::Untouched;
	}
	fcntl(out, F_SETFD, FD_CLOEXEC);
	const std::string beside(&buf[0]);
	bool ok = copyAtMost(in, out, kMaxChannelFileBytes) == Copy::Done;
	close(in);
	ok = ok && fchmod(out, 0644) == 0 && fsync(out) == 0;
	ok = close(out) == 0 && ok;
	ok = ok && rename(beside.c_str(), (dir + "/" + name).c_str()) == 0;
	if (!ok)
	{
		unlink(beside.c_str());
		close(d);
		return Placed::Untouched;
	}
	// the rename on the disc as well
	const bool durable = fsync(d) == 0;
	close(d);
	return durable ? Placed::InPlace : Placed::NotDurable;
}

} // namespace

Result<void> putChannelFile(ChannelFile which, const std::string &upload)
{
	const ChannelFileName *file = NULL;
	for (size_t i = 0; i < sizeof(kChannelFiles) / sizeof(kChannelFiles[0]); i++)
		if (kChannelFiles[i].which == which)
			file = &kChannelFiles[i];
	if (file == NULL)
		return fail(Status::InvalidArgument, ErrorCode::BadName, "there is no such channel file");
	if (!plainUpload(upload))
		return fail(Status::InvalidArgument, ErrorCode::BadName,
			    "the upload is a plain name in the temporary directory, of letters, digits, dots, "
			    "dashes and underscores, ending in .xml");
	const std::string from = std::string(internal::upload_dir) + "/" + upload;
	struct stat st;
	if (lstat(from.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
		return fail(Status::NotFound, ErrorCode::NoSuchName, "there is no uploaded file of that name");

	/* Before the upload is taken over, so that a refusal leaves it where the
	   caller put it. */
	BouquetWrite write;
	if (!write.admitted())
		return editedAtBox();

	std::string pattern = std::string(internal::upload_dir) + "/channelfile.XXXXXX";
	std::vector<char> buf(pattern.begin(), pattern.end());
	buf.push_back('\0');
	if (mkdtemp(&buf[0]) == NULL)
		return fail(Status::Internal, ErrorCode::ChannelFileRefused, "no directory to check the file in");
	const std::string dir(&buf[0]);
	const std::string copy = dir + "/" + file->name;
	const Copy taken = takeOver(from, copy);
	unlink(from.c_str());
	if (taken == Copy::TooLarge)
	{
		removeStaging(dir, copy);
		return fail(Status::InvalidArgument, ErrorCode::ChannelFileRefused, "the file is larger than 16 MiB");
	}
	if (taken != Copy::Done)
	{
		removeStaging(dir, copy);
		return fail(Status::Internal, ErrorCode::ChannelFileRefused, "the upload could not be taken over");
	}

	std::string why;
	if (!channelFileOk(copy, file->services, why))
	{
		removeStaging(dir, copy);
		return fail(Status::InvalidArgument, ErrorCode::ChannelFileRefused, why);
	}

	OpenThreads::ScopedLock<OpenThreads::ReentrantMutex> changing(bouquetsLock());
	OpenThreads::ScopedLock<OpenThreads::Mutex> files(filesLock());
	/* The box through with every command before this one first: it answers a
	   save before it is done writing, and a save whose own wait went unanswered
	   gave the lock back while that writing may still be under way. */
	if (channelSource().awaitCommands() != Status::Ok)
	{
		removeStaging(dir, copy);
		return fail(Status::Internal, ErrorCode::ChannelFileRefused,
			    "the box's channel manager did not answer, so the file was not put in place");
	}
	const Placed placed = putInPlace(copy, internal::zapit_dir, file->name);
	removeStaging(dir, copy);
	if (placed == Placed::Untouched)
		return fail(Status::Internal, ErrorCode::ChannelFileRefused,
			    std::string("the file could not be put in place of the box's ") + file->name +
			    ", which is as it was");
	BouquetWrite::markSent();
	const Status s = channelSource().reloadChannels(false, kHardReload);
	if (s != Status::Ok)
		return fail(s, ErrorCode::ChannelListUnavailable,
			    "the file is in place, and the box did not read its channel lists again");
	BouquetWrite::markSettled();
	if (placed == Placed::NotDurable)
		return fail(Status::Internal, ErrorCode::ChannelFileRefused,
			    "the file is in place and the box has read it, but the disc did not confirm the "
			    "change, which a power cut may undo");
	return ok();
}

} // namespace channels
} // namespace coreapi
