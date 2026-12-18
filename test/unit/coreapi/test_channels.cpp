/*
 * test_channels.cpp - tests for channels and zapping
 *
 * Copyright (C) 2026 NI-Team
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
#include "support/fakes.h"
#include "coreapi/archive.h"
#include "coreapi/channels.h"
#include "coreapi/base/editgate.h"

#include <neutrinoMessages.h>
#include <timerdclient/timerdtypes.h>

#include <cstring>
#include <string>

using namespace coreapi;

namespace
{
// Ids as the box hands them out. The satellite position and the transport id
// live above bit 31, so a 32 bit lookup would name a different channel.
const ChannelId ERSTE  = 0xb9b0040200016dcbULL;
const ChannelId ZDF    = 0xbdf8040300017a01ULL;
const ChannelId DLF    = 0xb9b004020001780fULL;
const ChannelId BYTEFM = 0xbdf804030001788aULL;
// Shares its low half with ERSTE and differs only above bit 31.
const ChannelId ABSENT = 0x1e24040200016dcbULL;

// Every name is long enough to be held on the heap, or a channel's name would
// live inside the channel and its address would move with any copy.
const char *ERSTE_NAME = "Das Erste HD Regionalfenster";

ChannelInfo mk(ChannelId id, const char *name, ServiceKind kind)
{
	ChannelInfo c;
	c.id = id;
	c.name = name;
	c.kind = kind;
	if (kind == ServiceKind::WebTv || kind == ServiceKind::WebRadio)
		c.url = "http://example.invalid/stream";
	return c;
}

// Reads a zap payload back and frees it the way the message loop frees it.
CTimerd::EventInfo takePayload(neutrino_msg_data_t data)
{
	unsigned char *payload = (unsigned char *) data;
	CTimerd::EventInfo info;
	std::memcpy(&info, payload, sizeof(info));
	delete[] payload;
	return info;
}
}

TEST_CASE("the payload address checks need a string that is not copy on write", "[channels]")
{
	// A copy on write string keeps its buffer through a copy, which would
	// leave the two channel payload checks below unable to see a copy.
	std::string a(200, 'x');
	std::string b(a);
	REQUIRE(a.data() != b.data());
}

/* The age a web channel's name carries, as the box reads it before it plays one. An
   age counts at the start of the name or after a character that is not a digit, and a
   find right after a digit does not end the search for a later one. */
TEST_CASE("the age in a web channel's name counts only where no digit stands before it", "[channels]")
{
	CHECK(channels::nameAge("Film 18+") == 18);
	CHECK(channels::nameAge("18+ Film") == 18);
	CHECK(channels::nameAge("1 18+") == 18);
	CHECK(channels::nameAge("Kids 6+") == 6);
	CHECK(channels::nameAge("Radio 50+") == -1);
	CHECK(channels::nameAge("Top 100+") == -1);
	CHECK(channels::nameAge("Kanal 118+") == -1);
	CHECK(channels::nameAge("Sender 116+") == -1);
	CHECK(channels::nameAge("Radio 50+ Film 16+") == 16);
	CHECK(channels::nameAge("118+ and 18+") == 18);
	// the marks are tried from the highest age down, wherever each stands
	CHECK(channels::nameAge("6+ and 18+") == 18);
	CHECK(channels::nameAge("118+ and 16+") == 16);
	CHECK(channels::nameAge("0+") == 0);
	CHECK(channels::nameAge("") == -1);
}

TEST_CASE("list splits on radio rather than on a single service kind", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.channels.push_back(mk(ZDF, "Tagesschau24 Livestream", ServiceKind::WebTv));
	fake.channels.push_back(mk(DLF, "Deutschlandfunk Kultur", ServiceKind::Radio));
	fake.channels.push_back(mk(BYTEFM, "ByteFM Hamburg Livestream", ServiceKind::WebRadio));
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> tv = channels::list(true);
	REQUIRE(tv.ok());
	REQUIRE(tv.value().size() == 2);
	// Neither carries a number, so the name settles it: see the ordering cases.
	REQUIRE(tv.value()[0].name == ERSTE_NAME);
	REQUIRE(tv.value()[1].name == "Tagesschau24 Livestream");
	// The list the source filled, not a copy of it.
	REQUIRE((const void *) &tv.value()[0] == fake.last_buffer);

	Result<ChannelList> radio = channels::list(false);
	REQUIRE(radio.ok());
	REQUIRE(radio.value().size() == 2);
	REQUIRE(radio.value()[0].name == "ByteFM Hamburg Livestream");
	REQUIRE(radio.value()[1].name == "Deutschlandfunk Kultur");
	REQUIRE((const void *) &radio.value()[0] == fake.last_buffer);
}

/* The order the whole listing answers in. The box keeps its channels in a map
   on the identifier, so what a reader got was identifier order and the numbers
   it draws came out scattered: 540, 529, 528, 549. */
TEST_CASE("the whole listing answers in the order the box numbers its channels", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo a = mk(ERSTE, "Zweites", ServiceKind::Tv);
	a.number = 12;
	ChannelInfo b = mk(ZDF, "Erstes", ServiceKind::Tv);
	b.number = 3;
	ChannelInfo c = mk(DLF, "Drittes", ServiceKind::Tv);
	c.number = 540;
	fake.channels.push_back(a);
	fake.channels.push_back(b);
	fake.channels.push_back(c);
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> tv = channels::list(true);
	REQUIRE(tv.ok());
	REQUIRE(tv.value().size() == 3);
	REQUIRE(tv.value()[0].number == 3);
	REQUIRE(tv.value()[1].number == 12);
	REQUIRE(tv.value()[2].number == 540);
}

/* Nought means the box holds no place for the channel, so it sorts behind every
   channel that has one rather than ahead of all of them. */
TEST_CASE("a channel the box gives no number goes last and not first", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo none = mk(ERSTE, "Ohne Nummer", ServiceKind::Tv);
	ChannelInfo one = mk(ZDF, "Mit Nummer", ServiceKind::Tv);
	one.number = 7;
	fake.channels.push_back(none);
	fake.channels.push_back(one);
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> tv = channels::list(true);
	REQUIRE(tv.ok());
	REQUIRE(tv.value().size() == 2);
	REQUIRE(tv.value()[0].name == "Mit Nummer");
	REQUIRE(tv.value()[1].name == "Ohne Nummer");
}

/* Two channels of one number is a file that named one twice. The order still
   has to be the same on two readings, or a cursor walks a row twice or never. */
TEST_CASE("two channels of one number keep a steady order", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo later = mk(ERSTE, "Zweiter", ServiceKind::Tv);
	later.number = 5;
	ChannelInfo first = mk(ZDF, "Erster", ServiceKind::Tv);
	first.number = 5;
	fake.channels.push_back(later);
	fake.channels.push_back(first);
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> tv = channels::list(true);
	REQUIRE(tv.ok());
	REQUIRE(tv.value().size() == 2);
	REQUIRE(tv.value()[0].name == "Erster");
	REQUIRE(tv.value()[1].name == "Zweiter");
}

/* A bouquet's own order is what the box draws and what somebody dragging rows
   about has just set, so it is not sorted at all. */
TEST_CASE("a bouquet keeps the order the box holds it in", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo high = mk(ERSTE, "Hohe Nummer", ServiceKind::Tv);
	high.number = 900;
	ChannelInfo low = mk(ZDF, "Kleine Nummer", ServiceKind::Tv);
	low.number = 2;
	fake.bouquet_members[1].push_back(high);
	fake.bouquet_members[1].push_back(low);
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> members = channels::bouquetChannels(1);
	REQUIRE(members.ok());
	REQUIRE(members.value().size() == 2);
	REQUIRE(members.value()[0].number == 900);
	REQUIRE(members.value()[1].number == 2);
}

TEST_CASE("an unreadable channel list names itself", "[channels]")
{
	FakeChannelSource fake;
	fake.channels_status = Status::Busy;
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> r = channels::list(true);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Busy);
	REQUIRE(r.error().code == ErrorCode::ChannelListUnavailable);
	REQUIRE(r.error().message == std::string("the channel list could not be read"));
}

TEST_CASE("get matches the whole id rather than its low half", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	InstalledChannelSource installed_source(&fake);

	Result<ChannelInfo> good = channels::get(ERSTE);
	REQUIRE(good.ok());
	REQUIRE(good.value().name == ERSTE_NAME);
	REQUIRE(good.value().id == ERSTE);
	REQUIRE((const void *) good.value().name.data() == fake.last_buffer);

	// Only the high half differs, so a truncated lookup would answer this
	// with the channel above.
	Result<ChannelInfo> bad = channels::get(ABSENT);
	REQUIRE_FALSE(bad.ok());
	REQUIRE(bad.error().status == Status::NotFound);
	REQUIRE(bad.error().code == ErrorCode::NoSuchChannel);
	REQUIRE(bad.error().message == std::string("no channel with that id"));
}

TEST_CASE("get separates a missing channel from an unreadable map", "[channels]")
{
	FakeChannelSource fake;
	fake.channels_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	Result<ChannelInfo> r = channels::get(ERSTE);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Internal);
	REQUIRE(r.error().code == ErrorCode::ChannelListUnavailable);
	REQUIRE(r.error().message == std::string("the channel list could not be read"));
}

TEST_CASE("current reports NotFound when nothing is running", "[channels]")
{
	FakeChannelSource fake;
	InstalledChannelSource installed_source(&fake);

	Result<ChannelInfo> r = channels::current();
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::NotFound);
	REQUIRE(r.error().code == ErrorCode::NoRunningChannel);
	REQUIRE(r.error().message == std::string("nothing is playing"));

	fake.current = mk(ERSTE, ERSTE_NAME, ServiceKind::Tv);
	fake.current_status = Status::Ok;

	Result<ChannelInfo> running = channels::current();
	REQUIRE(running.ok());
	REQUIRE(running.value().name == ERSTE_NAME);
	REQUIRE((const void *) running.value().name.data() == fake.last_buffer);
}

TEST_CASE("a box in standby plays nothing whatever channel the stack names", "[channels]")
{
	FakeChannelSource fake;
	fake.current = mk(ERSTE, ERSTE_NAME, ServiceKind::Tv);
	fake.current_status = Status::Ok;
	fake.mode = NeutrinoModes::mode_standby;
	InstalledChannelSource installed_source(&fake);

	Result<ChannelInfo> asleep = channels::playing();
	REQUIRE_FALSE(asleep.ok());
	REQUIRE(asleep.error().status == Status::NotFound);
	REQUIRE(asleep.error().code == ErrorCode::NoRunningChannel);
	// The legacy surface still names the channel.
	REQUIRE(channels::current().ok());

	const int awake[] = { NeutrinoModes::mode_tv, NeutrinoModes::mode_radio,
			      NeutrinoModes::mode_webtv, NeutrinoModes::mode_webradio };
	for (size_t i = 0; i < sizeof(awake) / sizeof(awake[0]); i++)
	{
		fake.mode = awake[i];
		Result<ChannelInfo> on = channels::playing();
		REQUIRE(on.ok());
		REQUIRE(on.value().id == ERSTE);
	}

	// No mode yet is a box coming up.
	fake.mode_status = Status::NotFound;
	REQUIRE(channels::playing().ok());

	fake.mode_status = Status::Ok;
	fake.current_status = Status::Internal;
	Result<ChannelInfo> lost = channels::playing();
	REQUIRE_FALSE(lost.ok());
	REQUIRE(lost.error().code == ErrorCode::CurrentChannelUnresolved);
}

TEST_CASE("a running channel the map does not hold is not an idle box", "[channels]")
{
	FakeChannelSource fake;
	fake.current_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	Result<ChannelInfo> r = channels::current();
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Internal);
	REQUIRE(r.error().code == ErrorCode::CurrentChannelUnresolved);
	REQUIRE(r.error().message == std::string("the running channel is not in the channel list"));
}

TEST_CASE("bouquets are returned as values", "[channels]")
{
	FakeChannelSource fake;
	BouquetInfo b;
	b.id = 1;
	b.name = "Favoriten";
	b.tv_count = 3;
	fake.bouquets.push_back(b);
	InstalledChannelSource installed_source(&fake);

	Result<BouquetList> good = channels::bouquets();
	REQUIRE(good.ok());
	REQUIRE(good.value().size() == 1);
	REQUIRE(good.value()[0].name == "Favoriten");
	REQUIRE(good.value()[0].tv_count == 3);
	REQUIRE((const void *) &good.value()[0] == fake.last_buffer);
}

TEST_CASE("bouquetChannels resolves the id it was given", "[channels]")
{
	FakeChannelSource fake;
	fake.bouquet_members[1].push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.bouquet_members[2].push_back(mk(ZDF, "ZDF HD Hauptprogramm", ServiceKind::Tv));
	fake.bouquet_members[2].push_back(mk(DLF, "Deutschlandfunk Kultur", ServiceKind::Radio));
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> good = channels::bouquetChannels(2);
	REQUIRE(good.ok());
	REQUIRE(good.value().size() == 2);
	REQUIRE(good.value()[0].name == "ZDF HD Hauptprogramm");
	REQUIRE(good.value()[1].name == "Deutschlandfunk Kultur");
	REQUIRE((const void *) &good.value()[0] == fake.last_buffer);

	Result<ChannelList> first = channels::bouquetChannels(1);
	REQUIRE(first.ok());
	REQUIRE(first.value().size() == 1);
	REQUIRE(first.value()[0].name == ERSTE_NAME);

	Result<ChannelList> bad = channels::bouquetChannels(7);
	REQUIRE_FALSE(bad.ok());
	REQUIRE(bad.error().status == Status::NotFound);
	REQUIRE(bad.error().code == ErrorCode::NoSuchBouquet);
	REQUIRE(bad.error().message == std::string("no bouquet with that id"));
}

TEST_CASE("a missing bouquet manager fails both bouquet reads the same way", "[channels]")
{
	FakeChannelSource fake;
	fake.bouquet_members[1].push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	// The one cause behind both reads on a box that started without a
	// bouquet manager.
	fake.bouquets_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	Result<BouquetList> all = channels::bouquets();
	REQUIRE_FALSE(all.ok());
	REQUIRE(all.error().status == Status::Internal);
	REQUIRE(all.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(all.error().message == std::string("the bouquet list could not be read"));

	// A bouquet that exists must not come back as absent just because the
	// manager is gone.
	Result<ChannelList> members = channels::bouquetChannels(1);
	REQUIRE_FALSE(members.ok());
	REQUIRE(members.error().status == Status::Internal);
	REQUIRE(members.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(members.error().message == std::string("the bouquet list could not be read"));
}

TEST_CASE("every read hands the source's status on unchanged", "[channels]")
{
	// Two of them, or a hard coded status would match the only one a read
	// ever produced and pass.
	const Status reported[] = { Status::Busy, Status::Internal };

	for (size_t i = 0; i < sizeof(reported) / sizeof(reported[0]); i++)
	{
		FakeChannelSource fake;
		fake.channels_status = reported[i];
		fake.bouquets_status = reported[i];
		fake.current_status  = reported[i];
		fake.mode_status     = reported[i];
		InstalledChannelSource installed_source(&fake);

		Result<ChannelList> tv = channels::list(true);
		REQUIRE_FALSE(tv.ok());
		REQUIRE(tv.error().status == reported[i]);

		Result<ChannelInfo> one = channels::get(ERSTE);
		REQUIRE_FALSE(one.ok());
		REQUIRE(one.error().status == reported[i]);

		Result<ChannelInfo> now = channels::current();
		REQUIRE_FALSE(now.ok());
		REQUIRE(now.error().status == reported[i]);

		Result<BouquetList> all = channels::bouquets();
		REQUIRE_FALSE(all.ok());
		REQUIRE(all.error().status == reported[i]);

		Result<ChannelList> members = channels::bouquetChannels(1);
		REQUIRE_FALSE(members.ok());
		REQUIRE(members.error().status == reported[i]);

		Result<int> box = channels::mode();
		REQUIRE_FALSE(box.ok());
		REQUIRE(box.error().status == reported[i]);
	}
}

TEST_CASE("zap posts the loop's zap command carrying the whole id", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	const long before = test_array_deletes;
	Result<void> r = channels::zap(ERSTE, false, false);
	const long released = test_array_deletes - before;

	REQUIRE(r.ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::ZAPTO);
	REQUIRE(sink.posted[0].second != 0);

	// Handed over rather than released: the loop frees what it was given.
	REQUIRE(released == 0);

	CTimerd::EventInfo info = takePayload(sink.posted[0].second);
	// Only the half above bit 31 tells this id from ABSENT, so a narrowed
	// payload would zap somewhere else.
	REQUIRE(info.channel_id == ERSTE);
	// The loop reads one field out of the block, the rest travels with it.
	REQUIRE(info.epg_id == 0);
	REQUIRE(info.epg_starttime == 0);
	REQUIRE(info.apids == 0);
	REQUIRE_FALSE(info.recordingSafety);
}

TEST_CASE("a zap to an id nobody has is not posted", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	// Differs from the channel above only over bit 31.
	Result<void> r = channels::zap(ABSENT, false, false);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::NotFound);
	REQUIRE(r.error().code == ErrorCode::NoSuchChannel);
	REQUIRE(r.error().message == std::string("no channel with that id"));
	// A posted command answers nothing, so this one would be lost unseen.
	REQUIRE(sink.posted.empty());
}

TEST_CASE("a zap to a channel the box does not mark as present is not posted", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo gone = mk(ERSTE, ERSTE_NAME, ServiceKind::Tv);
	gone.unlisted = true;
	fake.channels.push_back(gone);
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> r = channels::zap(ERSTE, true, true);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Conflict);
	REQUIRE(r.error().code == ErrorCode::ChannelNotListed);
	REQUIRE(r.error().message == std::string("the channel is in none of the channel lists the box zaps through"));
	// The loop finds it in no list and does nothing with it.
	REQUIRE(sink.posted.empty());

	// Said before a tuner held by a recording and before standby.
	fake.zap_possible = false;
	fake.mode = NeutrinoModes::mode_standby;
	Result<void> held = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(held.ok());
	REQUIRE(held.error().code == ErrorCode::ChannelNotListed);
	REQUIRE(sink.posted.empty());
	fake.zap_possible = true;
	fake.mode = NeutrinoModes::mode_tv;

	// The same channel in the lists is posted.
	fake.channels[0].unlisted = false;
	REQUIRE(channels::zap(ERSTE, false, false).ok());
	REQUIRE(sink.posted.size() == 1);
	CTimerd::EventInfo info = takePayload(sink.posted[0].second);
	REQUIRE(info.channel_id == ERSTE);
}

TEST_CASE("a plugin on the screen is said before every other conflict of a zap or a mode change", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo gone = mk(ERSTE, ERSTE_NAME, ServiceKind::Tv);
	gone.unlisted = true;
	fake.channels.push_back(gone);
	fake.mode = NeutrinoModes::mode_standby;
	fake.zap_possible = false;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	FakePluginSource plugins;
	plugins.running = true;
	InstalledPluginSource installed_plugins(&plugins);

	// A channel no list holds, a tuner held, a file playing and standby all at
	// once: the plugin is what is said.
	archive::notePlaying("/media/hdd/movie/one.ts");
	Result<void> z = channels::zap(ERSTE, false, false);
	Result<void> m = channels::setMode(channels::Mode::Radio, false);
	fake.mode_status = Status::NotFound;
	Result<void> starting = channels::setMode(channels::Mode::Radio, false);
	archive::notePlaying(std::string());

	REQUIRE_FALSE(z.ok());
	REQUIRE(z.error().code == ErrorCode::PluginRunning);
	REQUIRE_FALSE(m.ok());
	REQUIRE(m.error().code == ErrorCode::PluginRunning);
	REQUIRE_FALSE(starting.ok());
	REQUIRE(starting.error().code == ErrorCode::PluginRunning);
	REQUIRE(sink.posted.empty());
}

TEST_CASE("a zap while a plugin holds the screen is refused and not posted", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	FakePluginSource plugins;
	plugins.running = true;
	InstalledPluginSource installed_plugins(&plugins);

	// Neither flag lets a zap past a plugin: the loop would take it only once the plugin ends.
	Result<void> refused = channels::zap(ERSTE, true, true);
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().status == Status::Conflict);
	REQUIRE(refused.error().code == ErrorCode::PluginRunning);
	REQUIRE(refused.error().message == std::string("a plugin the box started has not returned yet"));
	REQUIRE(sink.posted.empty());

	plugins.running = false;
	REQUIRE(channels::zap(ERSTE, false, false).ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::ZAPTO);
	REQUIRE(takePayload(sink.posted[0].second).channel_id == ERSTE);
}

TEST_CASE("a mode change while a plugin holds the screen is refused and not posted", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	FakePluginSource plugins;
	plugins.running = true;
	InstalledPluginSource installed_plugins(&plugins);

	Result<void> refused = channels::setMode(channels::Mode::Radio, true);
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().status == Status::Conflict);
	REQUIRE(refused.error().code == ErrorCode::PluginRunning);
	REQUIRE(refused.error().message == std::string("a plugin the box started has not returned yet"));
	REQUIRE(sink.posted.empty());

	plugins.running = false;
	REQUIRE(channels::setMode(channels::Mode::Radio, false).ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::CHANGEMODE);
}

TEST_CASE("a zap to an id nobody has says so while a plugin holds the screen", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	FakePluginSource plugins;
	plugins.running = true;
	InstalledPluginSource installed_plugins(&plugins);

	Result<void> refused = channels::zap(ABSENT, false, false);
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().code == ErrorCode::NoSuchChannel);
	REQUIRE(sink.posted.empty());
}

TEST_CASE("shows names the channel an awake box is on", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.channels.push_back(mk(ZDF, "ZDF", ServiceKind::Tv));
	fake.current = fake.channels[0];
	fake.current_status = Status::Ok;
	InstalledChannelSource installed_source(&fake);

	const int awake[] = { NeutrinoModes::mode_tv, NeutrinoModes::mode_radio, NeutrinoModes::mode_webtv,
			      NeutrinoModes::mode_webradio };
	for (int m : awake)
	{
		CAPTURE(m);
		fake.mode = m;
		CHECK(channels::shows(ERSTE));
		CHECK_FALSE(channels::shows(ZDF));
	}
	// Standby and a file playing keep the last channel without showing it.
	const int away[] = { NeutrinoModes::mode_standby, NeutrinoModes::mode_ts };
	for (int m : away)
	{
		CAPTURE(m);
		fake.mode = m;
		CHECK_FALSE(channels::shows(ERSTE));
	}
	// What cannot be read shows nothing.
	fake.mode = NeutrinoModes::mode_tv;
	fake.mode_status = Status::NotFound;
	CHECK_FALSE(channels::shows(ERSTE));
	fake.mode_status = Status::Ok;
	fake.current_status = Status::NotFound;
	CHECK_FALSE(channels::shows(ERSTE));
}

TEST_CASE("an unreadable channel list stops a zap before it is posted", "[channels]")
{
	FakeChannelSource fake;
	fake.channels_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> r = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Internal);
	REQUIRE(r.error().code == ErrorCode::ChannelListUnavailable);
	REQUIRE(r.error().message == std::string("the channel list could not be read"));
	REQUIRE(sink.posted.empty());
}

TEST_CASE("setMode posts the mode the loop switches on", "[channels]")
{
	FakeChannelSource fake;
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	REQUIRE(channels::setMode(channels::Mode::Radio, false).ok());
	REQUIRE(channels::setMode(channels::Mode::Tv, false).ok());

	REQUIRE(sink.posted.size() == 2);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::CHANGEMODE);
	REQUIRE((sink.posted[0].second & NeutrinoModes::mode_mask) == (neutrino_msg_data_t) NeutrinoModes::mode_radio);
	REQUIRE(sink.posted[1].first == NeutrinoMessages::CHANGEMODE);
	REQUIRE((sink.posted[1].second & NeutrinoModes::mode_mask) == (neutrino_msg_data_t) NeutrinoModes::mode_tv);
	// The mode alone: the flag that rides beside it would keep the old channel.
	REQUIRE((sink.posted[0].second & (neutrino_msg_data_t) NeutrinoModes::norezap) == 0);
	// Also while awake, in case the box enters standby before the loop reads it.
	REQUIRE((sink.posted[0].second & (neutrino_msg_data_t) NeutrinoModes::wakeup) != 0);
	REQUIRE((sink.posted[1].second & (neutrino_msg_data_t) NeutrinoModes::wakeup) != 0);
}

TEST_CASE("a refused command surfaces as the queue's own answer", "[channels]")
{
	// Two of them, or a hard coded status would match the only one a refusal
	// ever produced and pass.
	const Status refused[] = { Status::Busy, Status::Internal };

	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
	{
		FakeChannelSource fake;
		fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
		InstalledChannelSource installed_source(&fake);

		FakeCommandSink sink;
		sink.answer = refused[i];
		InstalledSink installed_sink(&sink);

		Result<void> z = channels::zap(ERSTE, false, false);
		REQUIRE_FALSE(z.ok());
		REQUIRE(z.error().status == refused[i]);
		REQUIRE(z.error().code == ErrorCode::CommandNotPosted);
		REQUIRE(z.error().message == std::string("the box did not take the command"));

		Result<void> m = channels::setMode(channels::Mode::Radio, false);
		REQUIRE_FALSE(m.ok());
		REQUIRE(m.error().status == refused[i]);
		REQUIRE(m.error().code == ErrorCode::CommandNotPosted);
		REQUIRE(m.error().message == std::string("the box did not take the command"));
	}
}

TEST_CASE("mode answers with the box mode rather than the two a command takes", "[channels]")
{
	FakeChannelSource fake;
	// Neither television nor radio, and a caller has to be able to see it.
	fake.mode = NeutrinoModes::mode_standby;
	InstalledChannelSource installed_source(&fake);

	Result<int> r = channels::mode();
	REQUIRE(r.ok());
	REQUIRE(r.value() == NeutrinoModes::mode_standby);

	// The control API compares this word whole against the mode constants, so
	// a masked answer would rename a mode that carried anything above the mask
	// instead of leaving it unrecognised.
	fake.mode = NeutrinoModes::mode_tv | NeutrinoModes::norezap;
	Result<int> flagged = channels::mode();
	REQUIRE(flagged.ok());
	REQUIRE(flagged.value() == (NeutrinoModes::mode_tv | NeutrinoModes::norezap));

	fake.mode_status = Status::NotFound;
	Result<int> none = channels::mode();
	REQUIRE_FALSE(none.ok());
	REQUIRE(none.error().status == Status::NotFound);
	REQUIRE(none.error().code == ErrorCode::NoMode);
	REQUIRE(none.error().message == std::string("the box has not picked a mode yet"));

	fake.mode_status = Status::Internal;
	Result<int> broken = channels::mode();
	REQUIRE_FALSE(broken.ok());
	REQUIRE(broken.error().status == Status::Internal);
	REQUIRE(broken.error().code == ErrorCode::ModeUnavailable);
	REQUIRE(broken.error().message == std::string("the box mode could not be read"));
}

TEST_CASE("a refused zap leaves no payload behind", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	sink.answer = Status::Busy;
	InstalledSink installed_sink(&sink);

	/* The queue frees a refused payload only for the messages whose number
	   says they carry one, and this one's does not, so the release has to
	   happen on the way out of the command. */
	const long before = test_array_deletes;
	Result<void> r = channels::zap(ERSTE, false, false);
	const long released = test_array_deletes - before;

	REQUIRE_FALSE(r.ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].second != 0);
	REQUIRE(released == 1);
}

TEST_CASE("a zap in standby is refused unless it may switch the box on", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_standby;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> refused = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().status == Status::Conflict);
	REQUIRE(refused.error().code == ErrorCode::BoxInStandby);
	REQUIRE(refused.error().message == std::string("the box is in standby"));
	// The loop wakes the box for any zap it finds in standby.
	REQUIRE(sink.posted.empty());

	REQUIRE(channels::zap(ERSTE, true, false).ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::ZAPTO);
	REQUIRE(takePayload(sink.posted[0].second).channel_id == ERSTE);
}

TEST_CASE("an awake box takes a zap whether or not it may be switched on", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	// Television and radio; a box still starting is refused, see below.
	const int modes[] = { NeutrinoModes::mode_tv, NeutrinoModes::mode_radio };
	for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
	{
		fake.mode = modes[i];
		REQUIRE(channels::zap(ERSTE, false, false).ok());
	}

	REQUIRE(sink.posted.size() == 2);
	for (size_t i = 0; i < sink.posted.size(); i++)
		REQUIRE(takePayload(sink.posted[i].second).channel_id == ERSTE);
}

TEST_CASE("a box whose mode cannot be read is not woken by a zap or a mode change", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> z = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(z.ok());
	REQUIRE(z.error().status == Status::Internal);
	REQUIRE(z.error().code == ErrorCode::ModeUnavailable);
	REQUIRE(z.error().message == std::string("the box mode could not be read"));

	Result<void> m = channels::setMode(channels::Mode::Radio, false);
	REQUIRE_FALSE(m.ok());
	REQUIRE(m.error().code == ErrorCode::ModeUnavailable);

	REQUIRE(sink.posted.empty());
}

TEST_CASE("a box still starting refuses a zap and a mode change and posts nothing", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode_status = Status::NotFound;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	// The loop would zap through channel lists the box has not built until it settles on a mode.
	const bool leave[] = { false, true };
	for (size_t i = 0; i < 2; ++i)
	{
		Result<void> z = channels::zap(ERSTE, leave[i], leave[i]);
		REQUIRE_FALSE(z.ok());
		REQUIRE(z.error().status == Status::Conflict);
		REQUIRE(z.error().code == ErrorCode::ModeUnavailable);
		REQUIRE(z.error().message == std::string("the box has not finished starting"));

		Result<void> m = channels::setMode(channels::Mode::Radio, leave[i]);
		REQUIRE_FALSE(m.ok());
		REQUIRE(m.error().status == Status::Conflict);
		REQUIRE(m.error().code == ErrorCode::ModeUnavailable);
		REQUIRE(m.error().message == std::string("the box has not finished starting"));
	}
	REQUIRE(sink.posted.empty());

	// Settled on a mode, both go out.
	fake.mode_status = Status::Ok;
	fake.mode = NeutrinoModes::mode_tv;
	REQUIRE(channels::zap(ERSTE, false, false).ok());
	REQUIRE(channels::setMode(channels::Mode::Radio, false).ok());
	REQUIRE(sink.posted.size() == 2);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::ZAPTO);
	REQUIRE(takePayload(sink.posted[0].second).channel_id == ERSTE);
	REQUIRE(sink.posted[1].first == NeutrinoMessages::CHANGEMODE);
}

TEST_CASE("a zap a recording holds the tuner for is refused before it is posted", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_tv;
	fake.zap_possible = false;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> r = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Conflict);
	REQUIRE(r.error().code == ErrorCode::RecordingHoldsTuner);
	REQUIRE(r.error().message == std::string("a recording holds the tuner this channel needs"));
	// The loop would drop it without a word.
	REQUIRE(sink.posted.empty());
	REQUIRE(fake.zap_asked.size() == 1);
	REQUIRE(fake.zap_asked[0] == ERSTE);

	// Ahead of standby: waking would not free the tuner.
	fake.mode = NeutrinoModes::mode_standby;
	Result<void> asleep = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(asleep.ok());
	REQUIRE(asleep.error().code == ErrorCode::RecordingHoldsTuner);
	Result<void> waking = channels::zap(ERSTE, true, false);
	REQUIRE_FALSE(waking.ok());
	REQUIRE(waking.error().code == ErrorCode::RecordingHoldsTuner);
	REQUIRE(sink.posted.empty());

	fake.mode = NeutrinoModes::mode_tv;
	fake.zap_possible = true;
	REQUIRE(channels::zap(ERSTE, false, false).ok());
	REQUIRE(sink.posted.size() == 1);
	takePayload(sink.posted[0].second);
}

namespace
{

// The movie player's note, taken away again whatever the case ends with.
struct Noted
{
	Noted(const std::string &path, bool timeshift) { archive::notePlaying(path, timeshift); }
	~Noted() { archive::notePlaying(std::string()); }
};

} // namespace

TEST_CASE("a zap while the movie player plays a file is refused unless it may end the playback", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_ts;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);
	Noted file("/media/hdd/movie/one.ts", false);

	Result<void> r = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Conflict);
	REQUIRE(r.error().code == ErrorCode::PlaybackRunning);
	REQUIRE(r.error().message == std::string("something is playing in the movie player"));
	REQUIRE(channels::zap(ERSTE, true, false).error().code == ErrorCode::PlaybackRunning);
	REQUIRE(sink.posted.empty());

	// The loop ends the playback for a zap by itself; leave is all it takes.
	REQUIRE(channels::zap(ERSTE, false, true).ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::ZAPTO);
	REQUIRE(takePayload(sink.posted[0].second).channel_id == ERSTE);
}

TEST_CASE("a held tuner comes before a running playback and a running playback before standby", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_standby;
	fake.zap_possible = false;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);
	Noted file("/media/hdd/movie/one.ts", false);

	REQUIRE(channels::zap(ERSTE, true, true).error().code == ErrorCode::RecordingHoldsTuner);
	fake.zap_possible = true;
	REQUIRE(channels::zap(ERSTE, false, false).error().code == ErrorCode::PlaybackRunning);
	REQUIRE(channels::zap(ERSTE, false, true).error().code == ErrorCode::BoxInStandby);
	REQUIRE(sink.posted.empty());
	REQUIRE(channels::zap(ERSTE, true, true).ok());
	REQUIRE(sink.posted.size() == 1);
	takePayload(sink.posted[0].second);
}

TEST_CASE("a web channel or the timeshift playing lets a zap through", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	// A web channel plays in the background player, which leaves no note.
	fake.mode = NeutrinoModes::mode_webtv;
	REQUIRE(channels::zap(ERSTE, false, false).ok());

	// The timeshift plays in the movie player as a file does, and is noted as a shift.
	fake.mode = NeutrinoModes::mode_ts;
	{
		Noted shift("/media/hdd/movie/.timeshift/live_temp.ts", true);
		REQUIRE(channels::zap(ERSTE, false, false).ok());
	}

	REQUIRE(sink.posted.size() == 2);
	for (size_t i = 0; i < sink.posted.size(); i++)
		REQUIRE(takePayload(sink.posted[i].second).channel_id == ERSTE);
}

TEST_CASE("a zap whose tuner rule cannot be read is not posted", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, ERSTE_NAME, ServiceKind::Tv));
	fake.mode = NeutrinoModes::mode_tv;
	fake.zap_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> r = channels::zap(ERSTE, false, false);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Internal);
	REQUIRE(r.error().code == ErrorCode::ChannelListUnavailable);
	REQUIRE(sink.posted.empty());
}

TEST_CASE("a mode change in standby is refused unless it may switch the box on", "[channels]")
{
	FakeChannelSource fake;
	fake.mode = NeutrinoModes::mode_standby;
	InstalledChannelSource installed_source(&fake);

	FakeCommandSink sink;
	InstalledSink installed_sink(&sink);

	Result<void> refused = channels::setMode(channels::Mode::Radio, false);
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().status == Status::Conflict);
	REQUIRE(refused.error().code == ErrorCode::BoxInStandby);
	REQUIRE(refused.error().message == std::string("the box is in standby"));
	REQUIRE(sink.posted.empty());

	REQUIRE(channels::setMode(channels::Mode::Radio, true).ok());
	REQUIRE(sink.posted.size() == 1);
	REQUIRE(sink.posted[0].first == NeutrinoMessages::CHANGEMODE);
	REQUIRE(sink.posted[0].second == (neutrino_msg_data_t) (NeutrinoModes::mode_radio | NeutrinoModes::wakeup));
}

namespace
{
// The two settings the box's pre-lock rule reads, as the running box has them.
void parental(FakeSettingsSource &s, long prompt, long start_locked)
{
	s.ints["parentallock_prompt"] = prompt;
	s.ints["parentallock_defaultlocked"] = start_locked;
}

ChannelInfo lockedAs(ChannelId id, const char *name, bool own, bool any)
{
	ChannelInfo c = mk(id, name, ServiceKind::Tv);
	c.locked_own = own;
	c.locked = any;
	return c;
}

PinOnSwitch onlyPin(bool locked)
{
	Result<ChannelList> tv = channels::list(true);
	REQUIRE(tv.ok());
	REQUIRE(tv.value().size() == 1);
	CHECK(tv.value()[0].locked == locked);
	return tv.value()[0].pin_on_switch;
}
}

TEST_CASE("pin_on_switch follows the box's prompt and default", "[channels]")
{
	struct Row
	{
		long prompt;
		long start_locked;
		bool locked;
		PinOnSwitch want;
	};
	const Row rows[] = {
		{ 0, 0, true, PinOnSwitch::Free },      { 0, 0, false, PinOnSwitch::Free },
		{ 0, 1, true, PinOnSwitch::Free },      { 0, 1, false, PinOnSwitch::Free },
		{ 2, 0, true, PinOnSwitch::Asks },      { 2, 0, false, PinOnSwitch::Free },
		{ 2, 1, true, PinOnSwitch::Free },      { 2, 1, false, PinOnSwitch::Asks },
		{ 3, 0, true, PinOnSwitch::ByRating },  { 3, 0, false, PinOnSwitch::ByRating },
		{ 3, 1, true, PinOnSwitch::ByRating },  { 3, 1, false, PinOnSwitch::ByRating },
		// A prompt the menu does not offer, and values out of their range.
		{ 1, 0, true, PinOnSwitch::Unknown },   { 9, 0, true, PinOnSwitch::Unknown },
		{ 2, 7, true, PinOnSwitch::Unknown },   { -1, 0, false, PinOnSwitch::Unknown },
	};
	for (const Row &r : rows)
	{
		FakeChannelSource fake;
		fake.channels.push_back(lockedAs(ERSTE, ERSTE_NAME, false, r.locked));
		InstalledChannelSource installed_source(&fake);
		FakeSettingsSource settings;
		parental(settings, r.prompt, r.start_locked);
		InstalledSettingsSource installed_settings(&settings);
		CAPTURE(r.prompt, r.start_locked, r.locked);
		CHECK(onlyPin(r.locked) == r.want);
	}
}

TEST_CASE("one channel, the running one and a bouquet's carry pin_on_switch as well", "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(lockedAs(ERSTE, ERSTE_NAME, true, true));
	fake.channels.push_back(lockedAs(ZDF, "ZDF HD Hauptprogramm", false, false));
	fake.current = fake.channels[0];
	fake.current_status = Status::Ok;
	fake.bouquet_members[1].push_back(fake.channels[0]);
	fake.bouquet_members[1].push_back(fake.channels[1]);
	InstalledChannelSource installed_source(&fake);
	FakeSettingsSource settings;
	parental(settings, 2, 0);
	InstalledSettingsSource installed_settings(&settings);

	Result<ChannelInfo> one = channels::get(ERSTE);
	REQUIRE(one.ok());
	CHECK(one.value().pin_on_switch == PinOnSwitch::Asks);
	CHECK(one.value().locked_own);

	Result<ChannelInfo> running = channels::current();
	REQUIRE(running.ok());
	CHECK(running.value().pin_on_switch == PinOnSwitch::Asks);

	Result<ChannelList> members = channels::bouquetChannels(1);
	REQUIRE(members.ok());
	REQUIRE(members.value().size() == 2);
	CHECK(members.value()[0].pin_on_switch == PinOnSwitch::Asks);
	CHECK(members.value()[1].pin_on_switch == PinOnSwitch::Free);
}

TEST_CASE("pin_on_switch is left out where the settings cannot be read", "[channels]")
{
	const char *const keys[] = { "parentallock_prompt", "parentallock_defaultlocked" };
	for (const char *key : keys)
	{
		CAPTURE(key);
		FakeChannelSource fake;
		fake.channels.push_back(lockedAs(ERSTE, ERSTE_NAME, false, true));
		InstalledChannelSource installed_source(&fake);

		FakeSettingsSource failing;
		parental(failing, 2, 0);
		failing.fail_applied_keys.insert(key);
		{
			InstalledSettingsSource installed_settings(&failing);
			CHECK(onlyPin(true) == PinOnSwitch::Unknown);
		}

		FakeSettingsSource missing;
		parental(missing, 2, 0);
		missing.ints.erase(key);
		{
			InstalledSettingsSource installed_settings(&missing);
			CHECK(onlyPin(true) == PinOnSwitch::Unknown);
		}
	}

	// No settings source at all, which is a box whose settings were never read.
	FakeChannelSource fake;
	fake.channels.push_back(lockedAs(ERSTE, ERSTE_NAME, false, true));
	InstalledChannelSource installed_source(&fake);
	CHECK(onlyPin(true) == PinOnSwitch::Unknown);
}

TEST_CASE("pin_on_switch is left out while the settings change under the reading", "[channels]")
{
	const char *const keys[] = { "parentallock_prompt", "parentallock_defaultlocked" };
	for (const char *key : keys)
	{
		CAPTURE(key);
		FakeChannelSource fake;
		fake.channels.push_back(lockedAs(ERSTE, ERSTE_NAME, false, true));
		InstalledChannelSource installed_source(&fake);
		FakeSettingsSource settings;
		parental(settings, 2, 0);
		// The first reading sees the value as it was, the second the one written meanwhile.
		settings.applied_sequence[key].push_back(std::string(key) == "parentallock_prompt" ? 2 : 0);
		settings.applied_sequence[key].push_back(std::string(key) == "parentallock_prompt" ? 0 : 1);
		InstalledSettingsSource installed_settings(&settings);
		CHECK(onlyPin(true) == PinOnSwitch::Unknown);
	}
}

TEST_CASE("a bouquet's origin follows the box's flags in a fixed order", "[channels]")
{
	struct Row
	{
		bool user, other, webtv, webradio;
		BouquetOrigin want;
	};
	const Row rows[] = {
		{ false, false, false, false, BouquetOrigin::Provider },
		{ true,  false, false, false, BouquetOrigin::User },
		{ false, true,  false, false, BouquetOrigin::Other },
		{ false, false, true,  false, BouquetOrigin::Webtv },
		{ false, false, false, true,  BouquetOrigin::Webradio },
		// A web list that took over a bouquet a provider's name had made.
		{ false, false, true,  true,  BouquetOrigin::Webtv },
		{ true,  false, true,  false, BouquetOrigin::Webtv },
		{ true,  true,  false, false, BouquetOrigin::Other },
		{ false, true,  false, true,  BouquetOrigin::Webradio },
	};
	for (const Row &r : rows)
	{
		CAPTURE(r.user, r.other, r.webtv, r.webradio);
		CHECK(bouquetOrigin(r.user, r.other, r.webtv, r.webradio) == r.want);
	}
}

TEST_CASE("a bouquet is read whole by its name", "[channels]")
{
	FakeChannelSource fake;
	BouquetInfo frei;
	frei.id = 1;
	frei.name = "Frei";
	frei.locked = true;
	fake.bouquets.push_back(frei);
	BouquetInfo twice;
	twice.id = 2;
	twice.name = "Doppelt";
	fake.bouquets.push_back(twice);
	twice.id = 3;
	fake.bouquets.push_back(twice);
	ChannelInfo one;
	one.id = 0x00010001aaaa0001ULL;
	fake.bouquet_members[1].push_back(one);
	one.id = 0x00010001aaaa0002ULL;
	fake.bouquet_members[1].push_back(one);
	one.id = 0x00010001aaaa0003ULL;
	one.kind = ServiceKind::Radio;
	fake.bouquet_members[1].push_back(one);
	fake.bouquet_serials[1] = 41;
	InstalledChannelSource installed_source(&fake);

	Result<BouquetSnapshot> got = channels::bouquetSnapshot("Frei");
	REQUIRE(got.ok());
	CHECK(got.value().serial == 41u);
	CHECK(got.value().locked);
	CHECK(got.value().count == 3u);

	Result<BouquetSnapshot> none = channels::bouquetSnapshot("Niemand");
	REQUIRE_FALSE(none.ok());
	CHECK(none.error().code == ErrorCode::NoSuchBouquet);

	Result<BouquetSnapshot> shared = channels::bouquetSnapshot("Doppelt");
	REQUIRE_FALSE(shared.ok());
	CHECK(shared.error().code == ErrorCode::NameShared);

	// While the box rebuilds its lists the bouquets are empty and keep their numbers.
	fake.rebuilding = true;
	Result<BouquetSnapshot> busy = channels::bouquetSnapshot("Frei");
	REQUIRE_FALSE(busy.ok());
	CHECK(busy.error().code == ErrorCode::BouquetListUnavailable);
}

TEST_CASE("pin_on_switch counts the age a web channel's name carries, as the box does before it plays one",
          "[channels]")
{
	struct Row
	{
		ServiceKind kind;
		const char *name;
		long prompt;
		long lock_age;  // -1: the setting cannot be read
		bool locked;
		PinOnSwitch want;
	};
	const Row rows[] = {
		// a web channel named with an age at or above the lock age asks, without any lock
		{ ServiceKind::WebTv, "Film 18+", 2, 16, false, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film 16+", 2, 16, false, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film 12+", 2, 16, false, PinOnSwitch::Free },
		{ ServiceKind::WebRadio, "18+ Radio", 2, 18, false, PinOnSwitch::Asks },
		// at 3 as well, where a tuned channel follows the rating; so does a locked web channel
		{ ServiceKind::WebTv, "Film 18+", 3, 12, false, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film", 3, 12, true, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film", 3, 12, false, PinOnSwitch::ByRating },
		// the prompt off asks for nothing
		{ ServiceKind::WebTv, "Film 18+", 0, 12, true, PinOnSwitch::Free },
		// an age right after a digit is none: 100+ names no age, 1 18+ does
		{ ServiceKind::WebTv, "Top 100+", 2, 12, false, PinOnSwitch::Free },
		{ ServiceKind::WebTv, "Kanal 1 18+", 2, 12, false, PinOnSwitch::Asks },
		// a tuned channel's name is not read
		{ ServiceKind::Tv, "Film 18+", 2, 12, false, PinOnSwitch::Free },
		// a lock age that cannot be read: no answer for an age in the name, unless the lock asks anyway
		{ ServiceKind::WebTv, "Film 18+", 2, -1, false, PinOnSwitch::Unknown },
		{ ServiceKind::WebTv, "Film 6+", 2, -1, false, PinOnSwitch::Unknown },
		{ ServiceKind::WebTv, "Film 18+", 2, -1, true, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film", 2, -1, true, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film", 2, -1, false, PinOnSwitch::Free },
		// a lock age the configuration holds beyond the menu's is the one the box compares with
		{ ServiceKind::WebTv, "Film 18+", 2, 15, false, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film 6+", 2, 6, false, PinOnSwitch::Asks },
		{ ServiceKind::WebTv, "Film 0+", 2, 6, false, PinOnSwitch::Free },
	};
	for (const Row &r : rows)
	{
		FakeChannelSource fake;
		ChannelInfo c = mk(ERSTE, r.name, r.kind);
		c.locked = r.locked;
		fake.channels.push_back(c);
		InstalledChannelSource installed_source(&fake);
		FakeSettingsSource settings;
		parental(settings, r.prompt, 0);
		if (r.lock_age >= 0)
			settings.ints["parentallock_lockage"] = r.lock_age;
		InstalledSettingsSource installed_settings(&settings);
		CAPTURE(r.name, r.prompt, r.lock_age, r.locked);
		const bool tv = r.kind == ServiceKind::Tv || r.kind == ServiceKind::WebTv;
		Result<ChannelList> all = channels::list(tv);
		REQUIRE(all.ok());
		REQUIRE(all.value().size() == 1);
		CHECK(all.value()[0].pin_on_switch == r.want);
	}
}

TEST_CASE("pin_on_switch of a web channel with an age in its name needs the lock age read the same twice",
          "[channels]")
{
	FakeChannelSource fake;
	fake.channels.push_back(mk(ERSTE, "Film 18+", ServiceKind::WebTv));
	ChannelInfo locked = mk(ZDF, "Kanal 18+", ServiceKind::WebTv);
	locked.locked = true;
	fake.channels.push_back(locked);
	InstalledChannelSource installed_source(&fake);
	FakeSettingsSource settings;
	parental(settings, 2, 0);
	settings.ints["parentallock_lockage"] = 16;
	InstalledSettingsSource installed_settings(&settings);

	// The lock age changes between the two readings: no answer for the unlocked one.
	settings.applied_sequence["parentallock_lockage"].push_back(12);
	settings.applied_sequence["parentallock_lockage"].push_back(18);
	Result<ChannelList> torn = channels::list(true);
	REQUIRE(torn.ok());
	REQUIRE(torn.value().size() == 2);
	for (const ChannelInfo &c : torn.value())
		CHECK(c.pin_on_switch == (c.locked ? PinOnSwitch::Asks : PinOnSwitch::Unknown));

	// A reading that fails: the same.
	settings.applied_sequence.clear();
	settings.fail_applied_keys.insert("parentallock_lockage");
	Result<ChannelList> failed = channels::list(true);
	REQUIRE(failed.ok());
	for (const ChannelInfo &c : failed.value())
		CHECK(c.pin_on_switch == (c.locked ? PinOnSwitch::Asks : PinOnSwitch::Unknown));

	// Read alike twice: both ask.
	settings.fail_applied_keys.clear();
	Result<ChannelList> read = channels::list(true);
	REQUIRE(read.ok());
	for (const ChannelInfo &c : read.value())
		CHECK(c.pin_on_switch == PinOnSwitch::Asks);
}

namespace
{
// Which lock a channel of the reason table carries.
enum class LockedBy
{
	Own,
	Bouquet,
	Nothing
};

ChannelInfo lockedBy(ChannelId id, const char *name, ServiceKind kind, LockedBy by)
{
	ChannelInfo c = mk(id, name, kind);
	c.locked_own = by == LockedBy::Own;
	c.locked = by != LockedBy::Nothing;
	return c;
}

struct PinPair
{
	PinOnSwitch pin;
	PinReason   reason;
};

/* The answer a reason goes with. Checked on every channel of the table besides what
   its row expects, so a reason naming a branch of the rule that cannot give the
   answer beside it fails even where a row itself was written wrong. */
PinOnSwitch answerOf(PinReason r)
{
	switch (r)
	{
		case PinReason::OwnLock:
		case PinReason::BouquetLock:
		case PinReason::StartLocked:
		case PinReason::NameAge:
			return PinOnSwitch::Asks;
		case PinReason::PromptOff:
		case PinReason::NotLocked:
		case PinReason::LockLifted:
			return PinOnSwitch::Free;
		case PinReason::Rating:
			return PinOnSwitch::ByRating;
		case PinReason::Unknown:
			break;
	}
	return PinOnSwitch::Unknown;
}
}

TEST_CASE("the reason matches the rule that decided", "[channels]")
{
	const PinPair off     = { PinOnSwitch::Free, PinReason::PromptOff };
	const PinPair open    = { PinOnSwitch::Free, PinReason::NotLocked };
	const PinPair lifted  = { PinOnSwitch::Free, PinReason::LockLifted };
	const PinPair own     = { PinOnSwitch::Asks, PinReason::OwnLock };
	const PinPair bouquet = { PinOnSwitch::Asks, PinReason::BouquetLock };
	const PinPair start   = { PinOnSwitch::Asks, PinReason::StartLocked };
	const PinPair aged    = { PinOnSwitch::Asks, PinReason::NameAge };
	const PinPair rated   = { PinOnSwitch::ByRating, PinReason::Rating };
	const PinPair unknown = { PinOnSwitch::Unknown, PinReason::Unknown };

	struct Row
	{
		long     prompt;
		long     start_locked;
		LockedBy lock;
		// A television channel, with an age in its name or without: the name of one is not read.
		PinPair  tv;
		// A web channel whose name carries no age.
		PinPair  web;
		// A web channel named "Film 18+" with the lock age at 16, and the same while the lock
		// age cannot be read.
		PinPair  aged_web;
		PinPair  aged_web_unread;
	};
	const Row rows[] = {
		// The prompt off asks for nothing, whatever locks the channel.
		{ 0, 0, LockedBy::Own,     off,     off,     off,     off },
		{ 0, 0, LockedBy::Bouquet, off,     off,     off,     off },
		{ 0, 0, LockedBy::Nothing, off,     off,     off,     off },
		{ 0, 1, LockedBy::Own,     off,     off,     off,     off },
		{ 0, 1, LockedBy::Bouquet, off,     off,     off,     off },
		{ 0, 1, LockedBy::Nothing, off,     off,     off,     off },
		// Bouquets start open: a lock asks, and the channel's own is named before a bouquet's.
		{ 2, 0, LockedBy::Own,     own,     own,     own,     own },
		{ 2, 0, LockedBy::Bouquet, bouquet, bouquet, bouquet, bouquet },
		{ 2, 0, LockedBy::Nothing, open,    open,    aged,    unknown },
		// Bouquets start locked: a lock of either kind lifts that, and without one the channel asks.
		{ 2, 1, LockedBy::Own,     lifted,  lifted,  aged,    unknown },
		{ 2, 1, LockedBy::Bouquet, lifted,  lifted,  aged,    unknown },
		{ 2, 1, LockedBy::Nothing, start,   start,   start,   start },
		// At 3 a tuned channel follows the rating; a web channel is checked as before it plays.
		{ 3, 0, LockedBy::Own,     rated,   own,     own,     own },
		{ 3, 0, LockedBy::Bouquet, rated,   bouquet, bouquet, bouquet },
		{ 3, 0, LockedBy::Nothing, rated,   rated,   aged,    unknown },
		{ 3, 1, LockedBy::Own,     rated,   rated,   aged,    unknown },
		{ 3, 1, LockedBy::Bouquet, rated,   rated,   aged,    unknown },
		{ 3, 1, LockedBy::Nothing, rated,   start,   start,   start },
		// A prompt the menu does not offer is no rule: neither an answer nor a reason.
		{ 1, 0, LockedBy::Own,     unknown, unknown, unknown, unknown },
	};
	for (const Row &r : rows)
	{
		for (int unread = 0; unread < 2; ++unread)
		{
			FakeChannelSource fake;
			fake.channels.push_back(lockedBy(ERSTE, ERSTE_NAME, ServiceKind::Tv, r.lock));
			fake.channels.push_back(lockedBy(ZDF, "Spielfilm 18+", ServiceKind::Tv, r.lock));
			fake.channels.push_back(lockedBy(DLF, "Webkanal", ServiceKind::WebTv, r.lock));
			fake.channels.push_back(lockedBy(BYTEFM, "Film 18+", ServiceKind::WebTv, r.lock));
			InstalledChannelSource installed_source(&fake);
			FakeSettingsSource settings;
			parental(settings, r.prompt, r.start_locked);
			if (unread == 0)
				settings.ints["parentallock_lockage"] = 16;
			InstalledSettingsSource installed_settings(&settings);

			Result<ChannelList> all = channels::list(true);
			REQUIRE(all.ok());
			REQUIRE(all.value().size() == 4);
			for (const ChannelInfo &c : all.value())
			{
				PinPair want = r.tv;
				if (c.id == DLF)
					want = r.web;
				else if (c.id == BYTEFM)
					want = (unread != 0) ? r.aged_web_unread : r.aged_web;
				CAPTURE(r.prompt, r.start_locked, (int) r.lock, unread, c.name);
				CHECK(c.pin_on_switch == want.pin);
				CHECK(c.pin_reason == want.reason);
				CHECK(answerOf(c.pin_reason) == c.pin_on_switch);
			}
		}
	}
}

namespace
{

/* What the gate let the box do while a writer waited for the daemon: set by the hook the
   fake runs on every try of the wait. */
editgate::BoxEdit *box_probe = NULL;
bool box_got_in = false;

void boxTriesToEdit()
{
	if (box_probe->take())
	{
		box_got_in = true;
		box_probe->giveBack();
	}
}

void ownBouquet(FakeChannelSource &fake)
{
	BouquetInfo own;
	own.id = 1;
	own.name = "Eigen";
	own.user_bouquet = true;
	fake.bouquets.push_back(own);
	BouquetInfo other;
	other.id = 2;
	other.name = "Zweites";
	other.user_bouquet = true;
	fake.bouquets.push_back(other);
}

} // namespace

TEST_CASE("every bouquet change is refused while the box edits its bouquets, and reaches nothing",
          "[channels][editgate]")
{
	FakeChannelSource fake;
	ownBouquet(fake);
	InstalledChannelSource installed_source(&fake);
	editgate::BoxEdit edit;
	REQUIRE(edit.take());

	const Result<void> answers[] = {
		channels::addBouquet("Neu"),
		channels::renameBouquet("Eigen", "Anders"),
		channels::moveBouquet("Eigen", channels::Direction::Down),
		channels::deleteBouquet("Eigen"),
		channels::setBouquetHidden("Eigen", true),
		channels::setBouquetLock("Eigen", true),
		channels::setBouquetChannels("Eigen", ChannelIdList(), channels::Mode::Tv, false),
		channels::reloadChannels(false),
		channels::reloadChannels(true),
	};
	for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++)
	{
		INFO(i);
		REQUIRE_FALSE(answers[i].ok());
		CHECK(answers[i].error().code == ErrorCode::BouquetsEditedAtBox);
		CHECK(answers[i].error().status == Status::Busy);
	}
	const Result<channels::OwnPlace> placed = channels::moveOwnBouquet("Eigen", 2);
	REQUIRE_FALSE(placed.ok());
	CHECK(placed.error().code == ErrorCode::BouquetsEditedAtBox);
	const Result<channels::OwnPlace> stepped = channels::moveOwnBouquetBy("Eigen", channels::Direction::Down);
	REQUIRE_FALSE(stepped.ok());
	CHECK(stepped.error().code == ErrorCode::BouquetsEditedAtBox);

	CHECK(fake.bouquet_writes == 0u);
	CHECK(fake.saves == 0u);
	CHECK(fake.reloads == 0u);
	CHECK(fake.reinits == 0u);
	CHECK(fake.awaits == 0u);
	CHECK(fake.settles == 0u);
	CHECK(fake.bouquets[0].name == "Eigen");

	// With the box out of it the same change goes through.
	edit.giveBack();
	CHECK(channels::renameBouquet("Eigen", "Anders").ok());
	CHECK(fake.bouquets[0].name == "Anders");
}

TEST_CASE("a change whose own wait saw the daemon through does not wait again", "[channels][editgate]")
{
	FakeChannelSource fake;
	ownBouquet(fake);
	InstalledChannelSource installed_source(&fake);

	REQUIRE(channels::setBouquetHidden("Eigen", true).ok());
	CHECK(fake.awaits == 1u);
	CHECK(fake.settles == 0u);

	// A change refused before anything is sent has nothing to wait for.
	REQUIRE_FALSE(channels::deleteBouquet("Niemand").ok());
	REQUIRE_FALSE(channels::renameBouquet("Eigen", "Zweites").ok());
	CHECK(fake.settles == 0u);
}

TEST_CASE("a change holds the box out until the daemon has confirmed it", "[channels][editgate]")
{
	FakeChannelSource fake;
	ownBouquet(fake);
	InstalledChannelSource installed_source(&fake);
	editgate::BoxEdit edit;
	box_probe = &edit;
	box_got_in = false;
	fake.on_settle = &boxTriesToEdit;

	SECTION("its own wait did not come back")
	{
		fake.await_status = Status::Internal;
		CHECK_FALSE(channels::setBouquetHidden("Eigen", true).ok());
		CHECK(fake.settles == 1u);
		CHECK(fake.settle_tries == 1u);
	}
	SECTION("the daemon did not take the command")
	{
		fake.write_status = Status::Internal;
		CHECK_FALSE(channels::setBouquetLock("Eigen", true).ok());
		CHECK(fake.settles == 1u);
	}
	SECTION("the daemon answers only after two tries")
	{
		fake.await_status = Status::Internal;
		fake.settle_failures = 2;
		CHECK_FALSE(channels::deleteBouquet("Eigen").ok());
		CHECK(fake.settles == 1u);
		CHECK(fake.settle_tries == 3u);
	}
	SECTION("a reading of the lists the daemon did not answer")
	{
		fake.reload_channels_status = Status::Internal;
		CHECK_FALSE(channels::reloadChannels(false).ok());
		CHECK(fake.settles == 1u);
	}
	CHECK_FALSE(box_got_in);
	CHECK(edit.take());
	edit.giveBack();
	fake.on_settle = NULL;
	box_probe = NULL;
}

namespace
{
const ChannelId SWR3         = 0xb9b0040200017811ULL;
const ChannelId STREAM_TV    = 0x5eb7a7c100000001ULL;
const ChannelId STREAM_RADIO = 0x5eb7a7c100000002ULL;
const ChannelId NO_PLACE     = 0xbdf8040300017a99ULL;

/* Both lists have a 1, a 2 and a 3, so a channel found in the wrong list is
   told apart by its name. A channel the box holds no place for carries
   nought. */
void fillNumbered(FakeChannelSource &fake)
{
	const struct
	{
		ChannelId id;
		const char *name;
		ServiceKind kind;
		int32_t number;
	} rows[] = {
		{ ERSTE, "Das Erste", ServiceKind::Tv, 1 },
		{ ZDF, "ZDF", ServiceKind::Tv, 2 },
		{ STREAM_TV, "Stream TV", ServiceKind::WebTv, 3 },
		{ NO_PLACE, "Ohne Platz", ServiceKind::Tv, 0 },
		{ DLF, "Deutschlandfunk", ServiceKind::Radio, 1 },
		{ SWR3, "SWR3", ServiceKind::Radio, 2 },
		{ STREAM_RADIO, "Stream Radio", ServiceKind::WebRadio, 3 },
	};
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
	{
		ChannelInfo c = mk(rows[i].id, rows[i].name, rows[i].kind);
		c.number = rows[i].number;
		fake.channels.push_back(c);
	}
}

// The name of the channel a number names, or the words it is refused with.
std::string numbered(int32_t number)
{
	Result<ChannelInfo> got = channels::byNumber(number);
	return got.ok() ? got.value().name : "refused: " + got.error().message;
}
}

TEST_CASE("a channel number counts in the list of the mode the box is in", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	InstalledChannelSource installed_source(&fake);

	const int tv_modes[] = { NeutrinoModes::mode_tv, NeutrinoModes::mode_webtv };
	for (size_t i = 0; i < sizeof(tv_modes) / sizeof(tv_modes[0]); i++)
	{
		fake.mode = tv_modes[i];
		CHECK(numbered(1) == "Das Erste");
		CHECK(numbered(3) == "Stream TV");
	}
	const int radio_modes[] = { NeutrinoModes::mode_radio, NeutrinoModes::mode_webradio };
	for (size_t i = 0; i < sizeof(radio_modes) / sizeof(radio_modes[0]); i++)
	{
		fake.mode = radio_modes[i];
		CHECK(numbered(1) == "Deutschlandfunk");
		CHECK(numbered(3) == "Stream Radio");
	}
}

TEST_CASE("in standby a channel number counts in the list the box wakes into", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	InstalledChannelSource installed_source(&fake);

	fake.mode = NeutrinoModes::mode_standby;
	fake.return_mode = NeutrinoModes::mode_radio;
	CHECK(numbered(1) == "Deutschlandfunk");
	fake.return_mode = NeutrinoModes::mode_webradio;
	CHECK(numbered(1) == "Deutschlandfunk");
	fake.return_mode = NeutrinoModes::mode_tv;
	CHECK(numbered(1) == "Das Erste");

	// Standby entered from a player wakes into television, whatever list
	// stood underneath the player.
	fake.return_mode = NeutrinoModes::mode_ts;
	fake.active_list_status = Status::Ok;
	fake.active_list_radio = true;
	CHECK(numbered(1) == "Das Erste");

	fake.return_mode = NeutrinoModes::mode_radio;
	fake.return_mode_status = Status::NotFound;
	CHECK(numbered(1) == "Das Erste");
}

TEST_CASE("in a player a channel number counts in the list the remote's number keys use", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	InstalledChannelSource installed_source(&fake);
	fake.active_list_status = Status::Ok;

	fake.mode = NeutrinoModes::mode_ts;
	fake.active_list_radio = true;
	CHECK(numbered(1) == "Deutschlandfunk");
	fake.active_list_radio = false;
	CHECK(numbered(1) == "Das Erste");

	// Audio played from the network browser hands back to the browser, which
	// goes back to the radio it was opened from: the list underneath decides.
	fake.mode = NeutrinoModes::mode_audio;
	fake.return_mode = NeutrinoModes::mode_upnp;
	fake.active_list_radio = true;
	CHECK(numbered(1) == "Deutschlandfunk");
	fake.mode = NeutrinoModes::mode_upnp;
	fake.return_mode = NeutrinoModes::mode_radio;
	CHECK(numbered(1) == "Deutschlandfunk");

	// A player with no list underneath goes to the mode it hands back to.
	fake.mode = NeutrinoModes::mode_pic;
	fake.active_list_status = Status::NotFound;
	fake.return_mode = NeutrinoModes::mode_radio;
	CHECK(numbered(1) == "Deutschlandfunk");
	fake.return_mode = NeutrinoModes::mode_tv;
	CHECK(numbered(1) == "Das Erste");
}

TEST_CASE("a player goes by the mode it hands back to before the list underneath it", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	InstalledChannelSource installed_source(&fake);
	fake.active_list_status = Status::Ok;

	// A bouquet change while music plays rebuilds the lists and leaves the one for
	// television underneath, yet the player still hands back to radio.
	fake.mode = NeutrinoModes::mode_audio;
	fake.return_mode = NeutrinoModes::mode_radio;
	fake.active_list_radio = false;
	CHECK(numbered(1) == "Deutschlandfunk");

	fake.mode = NeutrinoModes::mode_ts;
	fake.return_mode = NeutrinoModes::mode_tv;
	fake.active_list_radio = true;
	CHECK(numbered(1) == "Das Erste");
}

TEST_CASE("the av input counts a channel number in the television list", "[channels]")
{
	// Leaving it ends in television whatever came before.
	FakeChannelSource fake;
	fillNumbered(fake);
	InstalledChannelSource installed_source(&fake);
	fake.mode = NeutrinoModes::mode_avinput;
	fake.return_mode = NeutrinoModes::mode_radio;
	fake.active_list_status = Status::Ok;
	fake.active_list_radio = true;
	CHECK(numbered(1) == "Das Erste");
}

TEST_CASE("a mode that cannot be read leaves the list to the mode the box goes back to", "[channels]")
{
	// Waking from standby, the box clears its mode before it turns to the list
	// it wakes into, and the mode it goes back to is set by then.
	const Status reported[] = { Status::NotFound, Status::Busy, Status::Internal };
	for (size_t i = 0; i < sizeof(reported) / sizeof(reported[0]); i++)
	{
		FakeChannelSource fake;
		fillNumbered(fake);
		// Not to be read: the status says the mode could not be.
		fake.mode = NeutrinoModes::mode_radio;
		fake.mode_status = reported[i];
		fake.return_mode = NeutrinoModes::mode_radio;
		InstalledChannelSource installed_source(&fake);

		CHECK(numbered(1) == "Deutschlandfunk");
		fake.return_mode_status = Status::NotFound;
		CHECK(numbered(1) == "Das Erste");
	}
}

TEST_CASE("a number no channel has says which list it looked in", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	InstalledChannelSource installed_source(&fake);

	fake.mode = NeutrinoModes::mode_tv;
	Result<ChannelInfo> tv = channels::byNumber(7);
	REQUIRE_FALSE(tv.ok());
	CHECK(tv.error().status == Status::NotFound);
	CHECK(tv.error().code == ErrorCode::NoSuchChannel);
	CHECK(tv.error().message == std::string("no channel has number 7 in the television list"));

	fake.mode = NeutrinoModes::mode_radio;
	Result<ChannelInfo> radio = channels::byNumber(7);
	REQUIRE_FALSE(radio.ok());
	CHECK(radio.error().status == Status::NotFound);
	CHECK(radio.error().code == ErrorCode::NoSuchChannel);
	CHECK(radio.error().message == std::string("no channel has number 7 in the radio list"));
}

TEST_CASE("a channel number below one is refused although channels without a place carry nought", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	const int32_t below[] = { 0, -1 };
	for (size_t i = 0; i < sizeof(below) / sizeof(below[0]); i++)
	{
		Result<ChannelInfo> got = channels::byNumber(below[i]);
		REQUIRE_FALSE(got.ok());
		CHECK(got.error().status == Status::NotFound);
		CHECK(got.error().code == ErrorCode::NoSuchChannel);
		CHECK(got.error().message == std::string("channel numbers start at 1"));
	}
}

TEST_CASE("two channels of one number go to the first in the list's order", "[channels]")
{
	FakeChannelSource fake;
	ChannelInfo b = mk(ERSTE, "B kept twice", ServiceKind::Tv);
	b.number = 5;
	ChannelInfo a = mk(ZDF, "A kept twice", ServiceKind::Tv);
	a.number = 5;
	fake.channels.push_back(b);
	fake.channels.push_back(a);
	fake.mode = NeutrinoModes::mode_tv;
	InstalledChannelSource installed_source(&fake);

	CHECK(numbered(5) == "A kept twice");
}

TEST_CASE("a channel number passes on a list that cannot be read", "[channels]")
{
	FakeChannelSource fake;
	fillNumbered(fake);
	fake.mode = NeutrinoModes::mode_tv;
	fake.channels_status = Status::Internal;
	InstalledChannelSource installed_source(&fake);

	Result<ChannelList> list = channels::list(true);
	Result<ChannelInfo> got = channels::byNumber(1);
	REQUIRE_FALSE(list.ok());
	REQUIRE_FALSE(got.ok());
	CHECK(got.error().status == list.error().status);
	CHECK(got.error().code == list.error().code);
}
