/*
 * test_mcp_composed_write.cpp - recording a programme, switching a channel, timers
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later, see COPYING.
 */

#include "support/catch.hpp"
#include "coreapi/base/editgate.h"
#include "support/fakes.h"

#include "httpd/endpoint.h"
#include "httpd/mcp/composed.h"
#include "httpd/mcp/routetools.h"

#include "coreapi/archive.h"
#include "coreapi/base/errors.h"

#include <neutrinoMessages.h>
#include <timerdclient/timerdtypes.h>

#include "jsoncpp/json/json.h"

#include "toolcaller.h"

#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace httpd;

namespace
{

const coreapi::ChannelId ERSTE    = 0x00010001aaaa0001ULL;
const coreapi::ChannelId ERSTE_HD = 0x00010001aaaa0002ULL;
const coreapi::ChannelId ZDF      = 0x00010001bbbb0001ULL;
const coreapi::ChannelId DLF      = 0x00010001dddd0001ULL;
const time_t T0 = 1790000000;

coreapi::ChannelInfo channel(coreapi::ChannelId id, const char *name, int32_t number,
                             coreapi::ServiceKind kind = coreapi::ServiceKind::Tv)
{
	coreapi::ChannelInfo c;
	c.id = id;
	c.epg_id = id;
	c.number = number;
	c.name = name;
	c.kind = kind;
	return c;
}

coreapi::EventDetail detail(uint64_t id, const char *title, time_t start, unsigned duration)
{
	coreapi::EventDetail d;
	d.event_id = id;
	d.channel_id = ERSTE;
	d.title = title;
	d.start = start;
	d.duration = duration;
	return d;
}

// The box at one moment, its timer daemon and the tools reading the same clock.
struct Box
{
	InstalledDependencies deps;
	ToolClock clock;

	explicit Box(time_t now) : clock(now)
	{
		deps.channels.channels.push_back(channel(ERSTE, "Das Erste", 1));
		deps.channels.channels.push_back(channel(ERSTE_HD, "Das Erste HD", 0));
		deps.epg.details.push_back(detail(0x102, "Tatort", T0, 5400));
		deps.timers.clock = now;
	}
};

::Json::Value ok(const char *tool, const std::string &args, const char *path)
{
	return composedAnswer(AuthLevel::Write, tool, args, path);
}

coreapi::Error refused(const char *tool, const std::string &args, AuthLevel l = AuthLevel::Write)
{
	return composedRefusal(l, tool, args);
}

coreapi::TimerInfo timer(uint32_t id, coreapi::TimerType type, const char *title)
{
	coreapi::TimerInfo t;
	t.id = id;
	t.type = (int) type;
	t.channel_id = ERSTE;
	t.start = T0;
	t.stop = T0 + 3600;
	t.title = title;
	return t;
}

CTimerd::EventInfo takePayload(neutrino_msg_data_t data)
{
	unsigned char *payload = (unsigned char *) data;
	CTimerd::EventInfo info;
	std::memcpy(&info, payload, sizeof(info));
	delete[] payload;
	return info;
}

const char kTatort[] = "{\"id\":\"102\",\"start\":1790000000}";

} // namespace

TEST_CASE("a programme still to come is recorded from its start to its end", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	const ::Json::Value v = ok("record_programme", kTatort, "/mcp/tools/record_programme");
	REQUIRE(v["already_scheduled"].asBool() == false);
	REQUIRE(v["started_now"].asBool() == false);
	REQUIRE(v["channel"].asString() == "Das Erste");
	REQUIRE(deps.timers.timers.size() == 1);
	const coreapi::TimerInfo &t = deps.timers.timers[0];
	REQUIRE(t.type == (int) coreapi::TimerType::Record);
	REQUIRE(t.channel_id == ERSTE);
	REQUIRE(t.start == T0);
	REQUIRE(t.stop == T0 + 5400);
	REQUIRE(t.epg_id == 0x102);
	REQUIRE(t.epg_start == T0);
	REQUIRE(t.recording_safety);
	REQUIRE(t.title == "Tatort");
	REQUIRE(v["timer_id"].asUInt() == t.id);
}

TEST_CASE("margins can be left off", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	(void) ok("record_programme", "{\"id\":\"102\",\"start\":1790000000,\"margins\":false}", "/mcp/tools/record_programme");
	REQUIRE_FALSE(box.deps.timers.timers[0].recording_safety);
}

TEST_CASE("a programme that is running is recorded from now", "[mcp-composed-write]")
{
	Box box(T0 + 600);
	InstalledDependencies &deps = box.deps;
	const ::Json::Value v = ok("record_programme", kTatort, "/mcp/tools/record_programme");
	REQUIRE(v["started_now"].asBool() == true);
	REQUIRE(v["start"].asInt64() == T0 + 600);
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].start == T0 + 600);
	REQUIRE(deps.timers.timers[0].stop == T0 + 5400);
	REQUIRE(deps.timers.timers[0].epg_start == T0);
}

TEST_CASE("a programme that has ended is refused and nothing is made", "[mcp-composed-write]")
{
	Box box(T0 + 5400);
	const coreapi::Error e = refused("record_programme", kTatort);
	REQUIRE(e.code == coreapi::ErrorCode::TimerInThePast);
	REQUIRE(e.status == coreapi::Status::InvalidArgument);
	REQUIRE(box.deps.timers.timers.empty());
}

TEST_CASE("asking twice records once and says so", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	const ::Json::Value first = ok("record_programme", kTatort, "/mcp/tools/record_programme");
	const ::Json::Value second = ok("record_programme", kTatort, "/mcp/tools/record_programme");
	REQUIRE(box.deps.timers.timers.size() == 1);
	REQUIRE(second["already_scheduled"].asBool() == true);
	REQUIRE(second["timer_id"].asUInt() == first["timer_id"].asUInt());
}

TEST_CASE("record_programme refuses what it cannot do", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	REQUIRE(refused("record_programme", "{\"id\":\"999\",\"start\":1790000000}").code
		== coreapi::ErrorCode::NoSuchEvent);
	REQUIRE(refused("record_programme", kTatort, AuthLevel::Read).code == coreapi::ErrorCode::NotPermitted);
	REQUIRE(refused("record_programme", "{\"id\":258,\"start\":1790000000}").code == coreapi::ErrorCode::BadString);
	REQUIRE(box.deps.timers.timers.empty());
}

namespace
{

// U1 P1 U2 U3 P2: the user's own bouquets with two the box was sent between and after them.
void ownAndSent(FakeChannelSource &f)
{
	const char *const names[] = { "U1", "P1", "U2", "U3", "P2" };
	for (uint32_t i = 0; i < 5; i++)
	{
		coreapi::BouquetInfo b;
		b.id = i + 1;
		b.name = names[i];
		b.user_bouquet = (names[i][0] == 'U');
		f.bouquets.push_back(b);
	}
}

std::string ownOrder(const FakeChannelSource &f)
{
	std::string out;
	for (size_t i = 0; i < f.bouquets.size(); i++)
		if (f.bouquets[i].user_bouquet)
			out += (out.empty() ? "" : " ") + f.bouquets[i].name;
	return out;
}

}

TEST_CASE("move_bouquet moves one of the user's own to a place and says where it stands", "[mcp-composed-write]")
{
	Box box(T0);
	FakeChannelSource &f = box.deps.channels;
	ownAndSent(f);

	const ::Json::Value v = ok("move_bouquet", "{\"bouquet\":\"U3\",\"to\":1}", "/mcp/tools/move_bouquet");
	REQUIRE(v["status"].asString() == "done");
	REQUIRE(v["place"].asUInt() == 1u);
	REQUIRE(v["id"].asUInt() == 1u);
	REQUIRE(v["of"].asUInt() == 3u);
	REQUIRE(ownOrder(f) == "U3 U1 U2");

	const ::Json::Value up = ok("move_bouquet", "{\"bouquet\":\"U2\",\"direction\":\"up\"}", "/mcp/tools/move_bouquet");
	REQUIRE(up["place"].asUInt() == 2u);
	REQUIRE(ownOrder(f) == "U3 U2 U1");
	REQUIRE(refused("move_bouquet", "{\"bouquet\":\"U1\",\"direction\":\"down\"}").code ==
	        coreapi::ErrorCode::AlreadyAtTheEnd);
}

TEST_CASE("move_bouquet refuses what keeps no place, and arguments it cannot follow, moving nothing", "[mcp-composed-write]")
{
	Box box(T0);
	FakeChannelSource &f = box.deps.channels;
	ownAndSent(f);

	// A bouquet the box was sent: its list may be read, nothing is moved or saved.
	REQUIRE(refused("move_bouquet", "{\"bouquet\":\"P1\",\"direction\":\"up\"}").code ==
	        coreapi::ErrorCode::PlaceNotKept);
	REQUIRE(refused("move_bouquet", "{\"bouquet\":\"P2\",\"to\":1}").code == coreapi::ErrorCode::PlaceNotKept);
	REQUIRE(refused("move_bouquet", "{\"bouquet\":\"U1\",\"to\":4}").code == coreapi::ErrorCode::OutOfRange);

	struct Bad { const char *args; coreapi::ErrorCode code; };
	static const Bad bad[] = {
		{ "{\"bouquet\":\"U1\",\"direction\":\"up\",\"to\":1}", coreapi::ErrorCode::ConflictingParameters },
		{ "{\"bouquet\":\"U1\"}", coreapi::ErrorCode::MissingParameter },
		{ "{\"bouquet\":\"U1\",\"to\":\"\"}", coreapi::ErrorCode::BadInt },
		{ "{\"bouquet\":\"U1\",\"to\":1.5}", coreapi::ErrorCode::BadInt },
		{ "{\"bouquet\":\"U1\",\"to\":0}", coreapi::ErrorCode::OutOfRange },
		{ "{\"bouquet\":\"U1\",\"direction\":\"left\"}", coreapi::ErrorCode::BadEnum },
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
	{
		INFO(bad[i].args);
		REQUIRE(refused("move_bouquet", bad[i].args).code == bad[i].code);
	}
	REQUIRE(f.bouquet_writes == 0u);
	REQUIRE(f.saves == 0u);
	REQUIRE(ownOrder(f) == "U1 U2 U3");
}

TEST_CASE("a write tool that cannot tell two channels apart asks and changes nothing", "[mcp-composed-write]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	deps.channels.channels.push_back(channel(0x7100, "n-tv", 5));
	coreapi::ChannelInfo radio = channel(0x7101, "N TV", 5);
	radio.kind = coreapi::ServiceKind::Radio;
	deps.channels.channels.push_back(radio);
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Zapto, "Nachrichten"));

	REQUIRE(refused("switch_channel", "{\"channel\":\"ntv\"}").code == coreapi::ErrorCode::AmbiguousChannel);
	REQUIRE(deps.commands.posted.empty());
	REQUIRE(refused("set_timer", "{\"kind\":\"zap\",\"channel\":\"ntv\",\"start\":" + std::to_string(T0) + "}").code ==
	        coreapi::ErrorCode::AmbiguousChannel);
	REQUIRE(refused("change_timer", "{\"id\":4,\"channel\":\"ntv\"}").code == coreapi::ErrorCode::AmbiguousChannel);
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE);
}

TEST_CASE("switch_channel switches by name", "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	const ::Json::Value v = ok("switch_channel", "{\"channel\":\"das erste\"}", "/mcp/tools/switch_channel");
	REQUIRE(v["channel"].asString() == "Das Erste");
	REQUIRE(v["number"].asInt() == 1);
	REQUIRE(deps.commands.posted.size() == 1);
	REQUIRE(deps.commands.posted[0].first == NeutrinoMessages::ZAPTO);
	REQUIRE(takePayload(deps.commands.posted[0].second).channel_id == ERSTE);
}

TEST_CASE("switch_channel wakes the box only when asked", "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_standby;
	REQUIRE(refused("switch_channel", "{\"channel\":\"das erste\"}").code == coreapi::ErrorCode::BoxInStandby);
	REQUIRE(deps.commands.posted.empty());
	(void) ok("switch_channel", "{\"channel\":\"das erste\",\"wake\":true}", "/mcp/tools/switch_channel");
	REQUIRE(deps.commands.posted.size() == 1);
	(void) takePayload(deps.commands.posted[0].second);
}

TEST_CASE("switch_channel ends a file playing only when asked", "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_ts;
	coreapi::archive::notePlaying("/media/hdd/movie/one.ts");
	const coreapi::ErrorCode busy = refused("switch_channel", "{\"channel\":\"das erste\"}").code;
	const size_t before = deps.commands.posted.size();
	(void) ok("switch_channel", "{\"channel\":\"das erste\",\"stop_playback\":true}", "/mcp/tools/switch_channel");
	coreapi::archive::notePlaying(std::string());

	REQUIRE(busy == coreapi::ErrorCode::PlaybackRunning);
	REQUIRE(before == 0);
	REQUIRE(deps.commands.posted.size() == 1);
	REQUIRE(takePayload(deps.commands.posted[0].second).channel_id == ERSTE);
}

TEST_CASE("switch_channel refuses while a plugin holds the screen", "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	deps.plugins.running = true;
	REQUIRE(refused("switch_channel", "{\"channel\":\"das erste\",\"wake\":true}").code
	        == coreapi::ErrorCode::PluginRunning);
	REQUIRE(deps.commands.posted.empty());
}

TEST_CASE("switch_channel says whether the box was on the channel already and switches all the same",
          "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	deps.channels.current = deps.channels.channels[0];
	deps.channels.current_status = coreapi::Status::Ok;

	const ::Json::Value same = ok("switch_channel", "{\"channel\":\"das erste\"}", "/mcp/tools/switch_channel");
	REQUIRE(same["already"].asBool());
	// Posted all the same: the loop tunes the channel shown anew where a stream took its tuner.
	REQUIRE(deps.commands.posted.size() == 1);
	REQUIRE(takePayload(deps.commands.posted[0].second).channel_id == ERSTE);

	const ::Json::Value other = ok("switch_channel", "{\"channel\":\"das erste hd\"}", "/mcp/tools/switch_channel");
	REQUIRE(other.isMember("already"));
	REQUIRE_FALSE(other["already"].asBool());
	REQUIRE(deps.commands.posted.size() == 2);
	REQUIRE(takePayload(deps.commands.posted[1].second).channel_id == ERSTE_HD);
}

TEST_CASE("switch_channel tells whether the channel asks for the PIN", "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	deps.channels.channels[0].locked = true;
	deps.channels.channels[0].locked_own = true;

	// Without the box's parental settings the rule is not known, and neither member is written.
	const ::Json::Value unknown = ok("switch_channel", "{\"channel\":\"das erste\"}", "/mcp/tools/switch_channel");
	REQUIRE_FALSE(unknown.isMember("pin_on_switch"));
	REQUIRE_FALSE(unknown.isMember("pin_reason"));

	FakeSettingsSource settings;
	settings.ints["parentallock_prompt"] = 2;
	settings.ints["parentallock_defaultlocked"] = 0;
	InstalledSettingsSource installed_settings(&settings);
	const ::Json::Value asks = ok("switch_channel", "{\"channel\":\"das erste\"}", "/mcp/tools/switch_channel");
	REQUIRE(asks["pin_on_switch"].asString() == "asks");
	REQUIRE(asks["pin_reason"].asString() == "own_lock");
	const ::Json::Value open = ok("switch_channel", "{\"channel\":\"das erste hd\"}", "/mcp/tools/switch_channel");
	REQUIRE(open["pin_on_switch"].asString() == "free");
	REQUIRE(open["pin_reason"].asString() == "not_locked");
	// Named by its id the channel is read another way, and answers the same.
	const ::Json::Value by_id = ok("switch_channel", "{\"channel\":\"00010001aaaa0001\"}", "/mcp/tools/switch_channel");
	REQUIRE(by_id["pin_on_switch"].asString() == "asks");
	REQUIRE(by_id["pin_reason"].asString() == "own_lock");

	REQUIRE(deps.commands.posted.size() == 4);
	for (size_t i = 0; i < deps.commands.posted.size(); ++i)
		(void) takePayload(deps.commands.posted[i].second);
}

TEST_CASE("set_timer makes a recording a zap and a reminder of the right kind", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	const ::Json::Value rec = ok("set_timer",
		"{\"kind\":\"record\",\"channel\":\"das erste\",\"start\":1790000000,\"end\":1790003600}",
		"/mcp/tools/set_timer");
	REQUIRE(rec["kind"].asString() == "record");
	REQUIRE(rec["end"].asInt64() == T0 + 3600);
	const ::Json::Value zap = ok("set_timer",
		"{\"kind\":\"zap\",\"channel\":\"Das Erste\",\"start\":1790000000}", "/mcp/tools/set_timer");
	REQUIRE(zap["kind"].asString() == "zap");
	REQUIRE_FALSE(zap.isMember("end"));
	const ::Json::Value remind = ok("set_timer",
		"{\"kind\":\"reminder\",\"channel\":\"0x00010001aaaa0001\",\"start\":1790000000,\"message\":\"Tatort beginnt\"}",
		"/mcp/tools/set_timer");
	REQUIRE(remind["channel"].asString() == "Das Erste");

	REQUIRE(deps.timers.timers.size() == 3);
	const coreapi::TimerInfo &r = deps.timers.timers[0];
	REQUIRE(r.type == (int) coreapi::TimerType::Record);
	REQUIRE(r.channel_id == ERSTE);
	REQUIRE(r.start == T0);
	REQUIRE(r.stop == T0 + 3600);
	REQUIRE(r.recording_safety);
	REQUIRE(rec["timer_id"].asUInt() == r.id);
	const coreapi::TimerInfo &z = deps.timers.timers[1];
	REQUIRE(z.type == (int) coreapi::TimerType::Zapto);
	REQUIRE(z.channel_id == ERSTE);
	REQUIRE(z.start == T0);
	REQUIRE(z.stop == 0);
	const coreapi::TimerInfo &m = deps.timers.timers[2];
	REQUIRE(m.type == (int) coreapi::TimerType::Remind);
	REQUIRE(m.channel_id == ERSTE);
	REQUIRE(m.title == "Tatort beginnt");
	REQUIRE_FALSE(m.recording_safety);
}

TEST_CASE("set_timer leaves the margins off a recording when asked", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	(void) ok("set_timer",
		"{\"kind\":\"record\",\"channel\":\"das erste\",\"start\":1790000000,\"end\":1790003600,\"margins\":false}",
		"/mcp/tools/set_timer");
	REQUIRE(box.deps.timers.timers.size() == 1);
	REQUIRE_FALSE(box.deps.timers.timers[0].recording_safety);
}

TEST_CASE("set_timer refuses a start in the past and makes nothing", "[mcp-composed-write]")
{
	Box box(T0);
	const coreapi::Error e =
		refused("set_timer", "{\"kind\":\"zap\",\"channel\":\"das erste\",\"start\":1789996400}");
	REQUIRE(e.code == coreapi::ErrorCode::TimerInThePast);
	REQUIRE(e.status == coreapi::Status::InvalidArgument);
	REQUIRE(box.deps.timers.timers.empty());
}

TEST_CASE("set_timer needs an end for a recording and a message for a reminder", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	REQUIRE(refused("set_timer", "{\"kind\":\"record\",\"channel\":\"das erste\",\"start\":1790000000}").code
		== coreapi::ErrorCode::MissingParameter);
	REQUIRE(refused("set_timer", "{\"kind\":\"reminder\",\"channel\":\"das erste\",\"start\":1790000000}").code
		== coreapi::ErrorCode::MissingParameter);
	REQUIRE(refused("set_timer",
		"{\"kind\":\"reminder\",\"channel\":\"das erste\",\"start\":1790000000,\"message\":\"\"}").code
		== coreapi::ErrorCode::MissingParameter);
	REQUIRE(refused("set_timer",
		"{\"kind\":\"zap\",\"channel\":\"das erste\",\"start\":1790000000,\"end\":1790003600}").code
		== coreapi::ErrorCode::NoSuchParameter);
	REQUIRE(refused("set_timer",
		"{\"kind\":\"record\",\"channel\":\"das erste\",\"start\":1790000000,\"end\":1790003600,\"message\":\"x\"}").code
		== coreapi::ErrorCode::NoSuchParameter);
	REQUIRE(refused("set_timer",
		"{\"kind\":\"zap\",\"channel\":\"das erste\",\"start\":1790000000,\"margins\":true}").code
		== coreapi::ErrorCode::NoSuchParameter);
	REQUIRE(refused("set_timer",
		"{\"kind\":\"reminder\",\"channel\":\"das erste\",\"start\":1790000000,\"message\":\"x\",\"margins\":false}").code
		== coreapi::ErrorCode::NoSuchParameter);
	REQUIRE(box.deps.timers.timers.empty());
}

TEST_CASE("set_timer offers no kind but record zap and reminder", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	static const char *const kOther[] = {
		"shutdown", "standby", "exec-plugin", "sleep", "immediate-record", "remind", "Record",
	};
	for (size_t i = 0; i < sizeof(kOther) / sizeof(kOther[0]); ++i)
	{
		const std::string args = std::string("{\"kind\":\"") + kOther[i] +
			"\",\"channel\":\"das erste\",\"start\":1790000000}";
		INFO(args);
		REQUIRE(refused("set_timer", args).code == coreapi::ErrorCode::BadEnum);
	}
	REQUIRE(box.deps.timers.timers.empty());

	mcp::RouteTools tools(NULL, 0, mcp::composedTable());
	const std::vector<mcp::ToolDef> all = tools.list();
	bool found = false;
	for (size_t i = 0; i < all.size(); ++i)
	{
		if (all[i].name != "set_timer")
			continue;
		found = true;
		REQUIRE(all[i].level == AuthLevel::Write);
		::Json::Value in;
		::Json::Reader reader;
		REQUIRE(reader.parse(all[i].input, in));
		const ::Json::Value &kinds = in["properties"]["kind"]["enum"];
		REQUIRE(kinds.size() == 3);
		REQUIRE(kinds[0].asString() == "record");
		REQUIRE(kinds[1].asString() == "zap");
		REQUIRE(kinds[2].asString() == "reminder");
		const std::string words = in["properties"]["kind"]["description"].asString();
		REQUIRE(words.find("\n- `zap`: switches the box to the channel at start\n") != std::string::npos);
	}
	REQUIRE(found);
}

TEST_CASE("a composed body example is a request its tool accepts", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	coreapi::TimerInfo held = timer(4, coreapi::TimerType::Record, "Tatort");
	held.stop = 2100000000;
	deps.timers.timers.push_back(held);

	const RouteTable &t = mcp::composedTable();
	size_t examples = 0;
	for (size_t i = 0; i < t.count; ++i)
	{
		if (t.endpoints[i].body_example == NULL)
			continue;
		const std::string path = t.endpoints[i].path;
		INFO(path);
		std::string args = t.endpoints[i].body_example;
		// A path segment is the example's own id, not one of its body fields.
		if (path.find("{id}") != std::string::npos)
			args.insert(1, "\"id\":4,");
		(void) ok(t.tools[i].name, args, path.c_str());
		++examples;
	}
	REQUIRE(examples == 2);
	REQUIRE(deps.timers.timers.size() == 2);
}

TEST_CASE("set_timer refuses a channel name that fits several", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	const coreapi::Error e =
		refused("set_timer", "{\"kind\":\"zap\",\"channel\":\"erste\",\"start\":1790000000}");
	REQUIRE(e.code == coreapi::ErrorCode::AmbiguousChannel);
	REQUIRE(e.message.find("Das Erste HD") != std::string::npos);
	REQUIRE(box.deps.timers.timers.empty());
}

TEST_CASE("remove_timer removes a recording a zap and a reminder", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	deps.timers.timers.push_back(timer(5, coreapi::TimerType::ImmediateRecord, "Tagesschau"));
	deps.timers.timers.push_back(timer(6, coreapi::TimerType::Zapto, "Sportschau"));
	deps.timers.timers.push_back(timer(7, coreapi::TimerType::Remind, "Tatort beginnt"));

	const ::Json::Value rec = ok("remove_timer", "{\"id\":4}", "/mcp/tools/remove_timer/{id}");
	REQUIRE(rec["timer_id"].asUInt() == 4);
	REQUIRE(rec["kind"].asString() == "record");
	REQUIRE(rec["title"].asString() == "Tatort");
	REQUIRE(rec["start"].asInt64() == T0);
	REQUIRE(ok("remove_timer", "{\"id\":5}", "/mcp/tools/remove_timer/{id}")["kind"].asString() == "record");
	REQUIRE(ok("remove_timer", "{\"id\":6}", "/mcp/tools/remove_timer/{id}")["kind"].asString() == "zap");
	REQUIRE(ok("remove_timer", "{\"id\":7}", "/mcp/tools/remove_timer/{id}")["kind"].asString() == "reminder");
	REQUIRE(deps.timers.timers.empty());
	REQUIRE(deps.timers.removals == 4);
}

TEST_CASE("remove_timer refuses every other kind and leaves it", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(3, coreapi::TimerType::Shutdown, ""));
	deps.timers.timers.push_back(timer(8, coreapi::TimerType::Standby, ""));
	deps.timers.timers.push_back(timer(9, coreapi::TimerType::ExecPlugin, "backup"));
	deps.timers.timers.push_back(timer(10, coreapi::TimerType::Sleeptimer, ""));
	coreapi::TimerInfo foreign = timer(11, coreapi::TimerType::Record, "");
	foreign.type = 42;
	deps.timers.timers.push_back(foreign);

	static const char *const kArgs[] = {
		"{\"id\":3}", "{\"id\":8}", "{\"id\":9}", "{\"id\":10}", "{\"id\":11}",
	};
	for (size_t i = 0; i < sizeof(kArgs) / sizeof(kArgs[0]); ++i)
	{
		INFO(kArgs[i]);
		const coreapi::Error e = refused("remove_timer", kArgs[i]);
		REQUIRE(e.code == coreapi::ErrorCode::NotPermitted);
		REQUIRE(e.status == coreapi::Status::Denied);
	}
	REQUIRE(deps.timers.timers.size() == 5);
	REQUIRE(deps.timers.removals == 0);
}

TEST_CASE("remove_timer names an id the box does not hold", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	const coreapi::Error e = refused("remove_timer", "{\"id\":99}");
	REQUIRE(e.code == coreapi::ErrorCode::NoSuchTimer);
	REQUIRE(e.status == coreapi::Status::NotFound);
	REQUIRE(refused("remove_timer", "{\"id\":4}", AuthLevel::Read).code == coreapi::ErrorCode::NotPermitted);
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.removals == 0);
}

TEST_CASE("change_timer moves a recording and widens it", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	const ::Json::Value v = ok("change_timer",
		"{\"id\":4,\"start\":" + std::to_string(T0 + 600) + ",\"end\":" + std::to_string(T0 + 4200) +
		",\"pad_before\":5,\"pad_after\":10}", "/mcp/tools/change_timer/{id}");
	REQUIRE(v["replaced"].asBool() == false);
	REQUIRE(v["kind"].asString() == "record");
	REQUIRE(v["repeat"].asString() == "once");
	REQUIRE(deps.timers.timers.size() == 1);
	const coreapi::TimerInfo &t = deps.timers.timers[0];
	REQUIRE(t.start == T0 + 600 - 300);
	REQUIRE(t.stop == T0 + 4200 + 600);
	REQUIRE(v["start"].asInt64() == t.start);
	REQUIRE(v["end"].asInt64() == t.stop);
}

TEST_CASE("change_timer sets a repeat by its name", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(6, coreapi::TimerType::Zapto, "Sportschau"));
	REQUIRE(ok("change_timer", "{\"id\":6,\"repeat\":\"weekdays\"}", "/mcp/tools/change_timer/{id}")
		["repeat"].asString() == "weekdays");
	REQUIRE(deps.timers.timers[0].repeat == 256 + 512 + 1024 + 2048 + 4096 + 8192);
	(void) refused("change_timer", "{\"id\":6,\"repeat\":\"hourly\"}");
	REQUIRE(deps.timers.timers[0].repeat == 256 + 512 + 1024 + 2048 + 4096 + 8192);
}

TEST_CASE("change_timer moves a timer to another channel by making it anew", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	coreapi::TimerInfo t = timer(4, coreapi::TimerType::Record, "Tatort");
	t.epg_id = 102;
	t.epg_start = T0;
	deps.timers.timers.push_back(t);
	const ::Json::Value v = ok("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}",
		"/mcp/tools/change_timer/{id}");
	REQUIRE(v["replaced"].asBool());
	REQUIRE(v["timer_id"].asUInt() != 4);
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].id == v["timer_id"].asUInt());
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE_HD);
	REQUIRE(deps.timers.timers[0].epg_id == 0);
	REQUIRE(deps.timers.timers[0].epg_start == 0);
	REQUIRE(deps.timers.timers[0].title.empty());
}

TEST_CASE("change_timer refuses a timer kind it must not touch and leaves it", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(3, coreapi::TimerType::Shutdown, ""));
	const coreapi::Error e = refused("change_timer", "{\"id\":3,\"start\":" + std::to_string(T0 + 600) + "}");
	REQUIRE(e.code == coreapi::ErrorCode::NotPermitted);
	REQUIRE(e.status == coreapi::Status::Denied);
	REQUIRE(deps.timers.timers[0].start == T0);
}

TEST_CASE("change_timer keeps the channel of a recording that is running", "[mcp-composed-write][change]")
{
	Box box(T0 + 100);
	InstalledDependencies &deps = box.deps;
	coreapi::TimerInfo t = timer(4, coreapi::TimerType::Record, "Tatort");
	t.state = (int) CTimerd::TIMERSTATE_ISRUNNING;
	deps.timers.timers.push_back(t);
	const coreapi::Error e = refused("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}");
	REQUIRE(e.code == coreapi::ErrorCode::RecordingRunning);
	REQUIRE(e.status == coreapi::Status::Conflict);
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE);
}

TEST_CASE("change_timer moves the channel of a repeating recording past its latest start",
          "[mcp-composed-write][change]")
{
	// Not running (state is still the default, scheduled) even though start lies behind
	// now: a daily repeat is not held to the once-timer past check either, so this is the
	// channel-move branch's own running check, not create()'s.
	Box box(T0 + 100);
	InstalledDependencies &deps = box.deps;
	coreapi::TimerInfo t = timer(4, coreapi::TimerType::Record, "Tatort");
	t.repeat = (int) CTimerd::TIMERREPEAT_DAILY;
	deps.timers.timers.push_back(t);
	const ::Json::Value v = ok("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}",
		"/mcp/tools/change_timer/{id}");
	REQUIRE(v["replaced"].asBool());
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE_HD);
}

TEST_CASE("change_timer refuses a parameter a zap has no use for", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(6, coreapi::TimerType::Zapto, "Sportschau"));
	REQUIRE(refused("change_timer", "{\"id\":6,\"end\":" + std::to_string(T0 + 900) + "}").code ==
		coreapi::ErrorCode::NoSuchParameter);
	REQUIRE(deps.timers.timers.size() == 1);
}

TEST_CASE("change_timer needs at least one thing named to change", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(6, coreapi::TimerType::Zapto, "Sportschau"));
	REQUIRE(refused("change_timer", "{\"id\":6}").code == coreapi::ErrorCode::MissingParameter);
	REQUIRE(deps.timers.timers.size() == 1);
}

TEST_CASE("change_timer names an id the box does not hold", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(6, coreapi::TimerType::Zapto, "Sportschau"));
	REQUIRE(refused("change_timer", "{\"id\":999999}").code == coreapi::ErrorCode::NoSuchTimer);
	REQUIRE(deps.timers.timers.size() == 1);
}

TEST_CASE("a channel move whose removal fails takes the new timer back", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	const size_t before = deps.timers.timers.size();
	deps.timers.fail_next_remove = true;
	(void) refused("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}");
	REQUIRE(deps.timers.timers.size() == before);
	REQUIRE(deps.timers.timers[0].id == 4);
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE);
}

// The removal of the old timer is read back, and here that read fails.
TEST_CASE("a channel move whose removal was carried out but not confirmed answers the new timer",
          "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	deps.timers.lists_lost_after_remove = 1;
	const ::Json::Value v = ok("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}",
		"/mcp/tools/change_timer/{id}");
	REQUIRE(v["replaced"].asBool());
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].id == v["timer_id"].asUInt());
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE_HD);
	REQUIRE(deps.timers.removals == 1);
}

TEST_CASE("a channel move whose removal was neither carried out nor confirmed takes the new timer back",
          "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	deps.timers.ignore_next_remove = true;
	deps.timers.lists_lost_after_remove = 1;
	(void) refused("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}");
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].id == 4);
	REQUIRE(deps.timers.timers[0].channel_id == ERSTE);
	REQUIRE(deps.timers.removals == 2);
}

TEST_CASE("a channel move whose list cannot be read after the removal keeps both timers and says so",
          "[mcp-composed-write][change]")
{
	for (int carried = 0; carried < 2; ++carried)
	{
		INFO("the removal was " << (carried != 0 ? "" : "not ") << "carried out");
		Box box(T0 - 7200);
		InstalledDependencies &deps = box.deps;
		deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
		deps.timers.lists_lost_after_remove = 2;
		deps.timers.ignore_next_remove = carried == 0;
		const coreapi::Error e = refused("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"}");
		REQUIRE(e.code == coreapi::ErrorCode::TimerListUnavailable);
		REQUIRE(e.status == coreapi::Status::Internal);
		REQUIRE(deps.timers.removals == 1);
		REQUIRE(deps.timers.timers.size() == (carried != 0 ? 1u : 2u));
		const coreapi::TimerInfo &made = deps.timers.timers.back();
		REQUIRE(made.channel_id == ERSTE_HD);
		INFO(e.message);
		REQUIRE(e.message.find("the new timer " + std::to_string(made.id) + ",") != std::string::npos);
		REQUIRE(e.message.find("whether timer 4 is gone could not be read") != std::string::npos);
		REQUIRE(e.message.find("list_timers may show both") != std::string::npos);
	}
}

TEST_CASE("change_timer refuses a channel for a reminder and keeps its message", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.timers.timers.push_back(timer(7, coreapi::TimerType::Remind, "Tatort beginnt"));
	static const char *const kArgs[] = {
		"{\"id\":7,\"channel\":\"Das Erste HD\"}",
		"{\"id\":7,\"channel\":\"Das Erste\"}",
		"{\"id\":7,\"channel\":\"Das Erste HD\",\"start\":1790000600}",
	};
	for (size_t i = 0; i < sizeof(kArgs) / sizeof(kArgs[0]); ++i)
	{
		INFO(kArgs[i]);
		const coreapi::Error e = refused("change_timer", kArgs[i]);
		REQUIRE(e.code == coreapi::ErrorCode::NoSuchParameter);
		REQUIRE(e.status == coreapi::Status::InvalidArgument);
	}
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].id == 7);
	REQUIRE(deps.timers.timers[0].start == T0);
	REQUIRE(deps.timers.timers[0].title == "Tatort beginnt");
	REQUIRE(deps.timers.removals == 0);

	// Its start still moves, and its message with it stays.
	(void) ok("change_timer", "{\"id\":7,\"start\":" + std::to_string(T0 + 600) + "}", "/mcp/tools/change_timer/{id}");
	REQUIRE(deps.timers.timers.size() == 1);
	REQUIRE(deps.timers.timers[0].start == T0 + 600);
	REQUIRE(deps.timers.timers[0].title == "Tatort beginnt");
}

TEST_CASE("change_timer moves a timer's announcement with its start", "[mcp-composed-write][change]")
{
	const time_t day = 24 * 60 * 60;
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	coreapi::TimerInfo t = timer(4, coreapi::TimerType::Record, "Tatort");
	t.announce = T0 - 180;
	const std::string a_day_later =
		"\"start\":" + std::to_string(T0 + day) + ",\"end\":" + std::to_string(T0 + day + 3600);

	SECTION("in place")
	{
		deps.timers.timers.push_back(t);
		(void) ok("change_timer", "{\"id\":4," + a_day_later + "}", "/mcp/tools/change_timer/{id}");
		REQUIRE(deps.timers.timers.size() == 1);
		REQUIRE(deps.timers.timers[0].start == T0 + day);
		REQUIRE(deps.timers.timers[0].announce == T0 - 180 + day);
	}
	SECTION("by the minutes it starts earlier")
	{
		deps.timers.timers.push_back(t);
		(void) ok("change_timer", "{\"id\":4,\"pad_before\":10}", "/mcp/tools/change_timer/{id}");
		REQUIRE(deps.timers.timers[0].start == T0 - 600);
		REQUIRE(deps.timers.timers[0].announce == T0 - 180 - 600);
	}
	SECTION("onto another channel")
	{
		deps.timers.timers.push_back(t);
		const ::Json::Value v = ok("change_timer", "{\"id\":4,\"channel\":\"Das Erste HD\"," + a_day_later + "}",
			"/mcp/tools/change_timer/{id}");
		REQUIRE(v["replaced"].asBool());
		REQUIRE(deps.timers.timers.size() == 1);
		REQUIRE(deps.timers.timers[0].channel_id == ERSTE_HD);
		REQUIRE(deps.timers.timers[0].announce == T0 - 180 + day);
	}
	SECTION("past what a time_t holds, to the default lead")
	{
		t.start = std::numeric_limits<time_t>::min() + 1;
		deps.timers.timers.push_back(t);
		(void) ok("change_timer", "{\"id\":4," + a_day_later + "}", "/mcp/tools/change_timer/{id}");
		REQUIRE(deps.timers.timers[0].start == T0 + day);
		REQUIRE(deps.timers.timers[0].announce == T0 + day - 180);
	}
}

TEST_CASE("move_bouquet is refused while the box edits its bouquets, moving nothing", "[mcp-composed-write][editgate]")
{
	Box box(T0);
	FakeChannelSource &f = box.deps.channels;
	ownAndSent(f);
	coreapi::editgate::BoxEdit edit;
	REQUIRE(edit.take());

	REQUIRE(refused("move_bouquet", "{\"bouquet\":\"U1\",\"to\":2}").code ==
	        coreapi::ErrorCode::BouquetsEditedAtBox);
	REQUIRE(f.bouquet_writes == 0u);
	REQUIRE(f.saves == 0u);
	REQUIRE(ownOrder(f) == "U1 U2 U3");
}

TEST_CASE("switch_channel and set_timer take a channel by its number", "[mcp-composed-write]")
{
	Box box(T0 - 3600);
	InstalledDependencies &deps = box.deps;
	deps.channels.channels.push_back(channel(ZDF, "ZDF", 2));
	deps.channels.channels.push_back(channel(DLF, "Deutschlandfunk", 1, coreapi::ServiceKind::Radio));

	deps.channels.mode = NeutrinoModes::mode_radio;
	const ::Json::Value v = ok("switch_channel", "{\"channel\":\"1\"}", "/mcp/tools/switch_channel");
	CHECK(v["channel"].asString() == "Deutschlandfunk");
	CHECK(v["number"].asInt() == 1);
	REQUIRE(deps.commands.posted.size() == 1);
	CHECK(takePayload(deps.commands.posted[0].second).channel_id == DLF);

	// Woken from standby the box goes back to radio, so the number counts there.
	deps.channels.mode = NeutrinoModes::mode_standby;
	deps.channels.return_mode = NeutrinoModes::mode_radio;
	(void) ok("switch_channel", "{\"channel\":\"1\",\"wake\":true}", "/mcp/tools/switch_channel");
	REQUIRE(deps.commands.posted.size() == 2);
	CHECK(takePayload(deps.commands.posted[1].second).channel_id == DLF);

	deps.channels.mode = NeutrinoModes::mode_tv;
	const ::Json::Value t = ok("set_timer", "{\"kind\":\"zap\",\"channel\":\"2\",\"start\":1790000000}",
		"/mcp/tools/set_timer");
	CHECK(t["channel"].asString() == "ZDF");
	REQUIRE(deps.timers.timers.size() == 1);
	CHECK(deps.timers.timers[0].channel_id == ZDF);
}

TEST_CASE("change_timer moves a timer to a channel named by its number", "[mcp-composed-write][change]")
{
	Box box(T0 - 7200);
	InstalledDependencies &deps = box.deps;
	deps.channels.channels.push_back(channel(ZDF, "ZDF", 2));
	deps.channels.mode = NeutrinoModes::mode_tv;
	deps.timers.timers.push_back(timer(4, coreapi::TimerType::Record, "Tatort"));
	const ::Json::Value v = ok("change_timer", "{\"id\":4,\"channel\":\"2\"}", "/mcp/tools/change_timer/{id}");
	CHECK(v["replaced"].asBool());
	REQUIRE(deps.timers.timers.size() == 1);
	CHECK(deps.timers.timers[0].channel_id == ZDF);
}

TEST_CASE("switch_channel refuses a number the list does not hold and posts nothing", "[mcp-composed-write]")
{
	Box box(T0);
	InstalledDependencies &deps = box.deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	// Das Erste HD carries nought: the box holds no place for it.
	const char *args[] = { "{\"channel\":\"0\"}", "{\"channel\":\"99\"}" };
	for (size_t i = 0; i < sizeof(args) / sizeof(args[0]); ++i)
	{
		INFO(args[i]);
		const coreapi::Error e = refused("switch_channel", args[i]);
		CHECK(e.status == coreapi::Status::NotFound);
		CHECK(e.code == coreapi::ErrorCode::NoSuchChannel);
	}
	CHECK(deps.commands.posted.empty());
}
