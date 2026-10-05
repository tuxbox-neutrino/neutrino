/*
 * test_mcp_boxtools.cpp - the tools this box offers
 *
 * Copyright (C) 2026 NI-Team
 *
 * License: GPL-2.0-or-later, see COPYING.
 */

#include "support/catch.hpp"
#include "support/fakes.h"

#include "httpd/endpoint.h"
#include "httpd/router.h"
#include "httpd/mcp/composed.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/toolguard.h"
#include "httpd/mcp/toolgroups.h"

#include "coreapi/archive.h"
#include "coreapi/base/errors.h"

#include "jsoncpp/json/json.h"

#include "toolcaller.h"
#include <neutrinoMessages.h>

#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

using namespace httpd;

namespace
{

mcp::Caller at(AuthLevel l)
{
	mcp::Caller c;
	c.level = l;
	c.external = false;
	return c;
}

std::set<std::string> names(const std::vector<mcp::ToolDef> &tools, AuthLevel level)
{
	std::set<std::string> out;
	for (size_t i = 0; i < tools.size(); ++i)
		if (tools[i].level == level)
			out.insert(tools[i].name);
	return out;
}

mcp::ToolSource &shipped()
{
	setRoutesForTest(NULL);
	return mcp::boxTools();
}

/* Channels and a guide over them, built for the grid tool alone: each channel
   carries the same number of events, each event titled forty characters long,
   so a case can ask what one page of the grid weighs without caring what any
   of it says. */
struct GridFixture
{
	FakeChannelSource channel_src;
	FakeEpgSource epg_src;
	InstalledChannelSource installed_channels;
	InstalledEpgSource installed_epg;
	std::vector<uint64_t> ids;

	GridFixture(size_t channels, size_t events_per_channel)
		: installed_channels(&channel_src), installed_epg(&epg_src)
	{
		const uint64_t first = 0x2b66000000010000ULL;
		const std::string title(40, 'x');
		for (size_t c = 0; c < channels; ++c)
		{
			const uint64_t id = first + c;
			ids.push_back(id);

			coreapi::ChannelInfo ch;
			ch.id = id;
			ch.epg_id = id;
			ch.name = "tv";
			ch.kind = coreapi::ServiceKind::Tv;
			channel_src.channels.push_back(ch);

			for (size_t e = 0; e < events_per_channel; ++e)
			{
				coreapi::EventInfo ev;
				ev.event_id = (id << 16) | e;
				ev.channel_id = id;
				ev.title = title;
				ev.start = (time_t)(2000000000 + e * 900);
				ev.duration = 900;
				epg_src.events.push_back(ev);
			}
		}
	}

	std::string channelList() const
	{
		std::string out;
		char buf[24];
		for (size_t i = 0; i < ids.size(); ++i)
		{
			if (i)
				out += ",";
			std::snprintf(buf, sizeof(buf), "%llx", (unsigned long long) ids[i]);
			out += buf;
		}
		return out;
	}
};

// A record directory with bare recordings, removed whole afterwards.
struct RecordDir
{
	std::string dir;
	std::vector<std::string> made;

	RecordDir()
	{
		char tmpl[] = "/tmp/mcp_archive_XXXXXX";
		if (mkdtemp(tmpl) != NULL)
			dir = tmpl;
	}
	~RecordDir()
	{
		for (size_t i = 0; i < made.size(); ++i)
			unlink(made[i].c_str());
		rmdir(dir.c_str());
	}
	void recording(const std::string &stem, const std::string &title, const std::string &more = std::string())
	{
		const std::string base = dir + "/" + stem;
		FILE *f = std::fopen((base + ".ts").c_str(), "wb");
		if (f != NULL)
			std::fclose(f);
		made.push_back(base + ".ts");
		f = std::fopen((base + ".xml").c_str(), "wb");
		if (f != NULL)
		{
			std::fprintf(f, "<epgtitle>%s</epgtitle>\n%s", title.c_str(), more.c_str());
			std::fclose(f);
		}
		made.push_back(base + ".xml");
	}
};

} // namespace

TEST_CASE("the shipped flags pass every rule", "[mcp-boxtools]")
{
	setRoutesForTest(NULL);
	size_t count = 0;
	const RouteTable *const *tables = allRoutes(&count);
	std::string why;
	const bool passed = mcp::toolsAreSane(tables, count, mcp::composedTable(), &why);
	INFO(why);
	REQUIRE(passed);
	(void) shipped();
	REQUIRE(mcp::boxToolsRefusal().empty());
}

TEST_CASE("the box offers the proposed set at the proposed levels", "[mcp-boxtools]")
{
	static const char *const kRead[] = {
		"current_channel", "list_channels", "list_bouquets", "channel_schedule", "programme_details",
		"list_timers", "list_recordings", "box_info", "standby_state", "get_volume",
		"signal_quality", "storage_space", "whats_on", "find_programme", "screenshot",
		"epg_grid", "channel_logo", "list_tuners", "list_plugins", "settings_schema", "read_settings",
		"list_archive", "recording_details", "now_playing",
	};
	static const char *const kWrite[] = {
		"record_programme", "switch_channel", "set_timer", "remove_timer", "change_timer",
	};
	const std::vector<mcp::ToolDef> all = shipped().list();
	const std::set<std::string> read = names(all, AuthLevel::Read);
	const std::set<std::string> write = names(all, AuthLevel::Write);
	const std::set<std::string> system = names(all, AuthLevel::System);

	REQUIRE(read.size() == sizeof(kRead) / sizeof(kRead[0]));
	for (size_t i = 0; i < sizeof(kRead) / sizeof(kRead[0]); ++i)
		REQUIRE(read.count(kRead[i]) == 1);
	REQUIRE(write.size() == sizeof(kWrite) / sizeof(kWrite[0]));
	for (size_t i = 0; i < sizeof(kWrite) / sizeof(kWrite[0]); ++i)
		REQUIRE(write.count(kWrite[i]) == 1);
	REQUIRE(system.empty());
	REQUIRE(names(all, AuthLevel::Public).empty());
}

TEST_CASE("every offered tool says what it does and how it is called", "[mcp-boxtools]")
{
	const std::vector<mcp::ToolDef> all = shipped().list();
	::Json::Reader reader;
	for (size_t i = 0; i < all.size(); ++i)
	{
		INFO(all[i].name);
		REQUIRE_FALSE(all[i].description.empty());
		REQUIRE_FALSE(all[i].title.empty());
		::Json::Value in, out;
		REQUIRE(reader.parse(all[i].input, in));
		REQUIRE(in["type"].asString() == "object");
		if (!all[i].image)
		{
			REQUIRE(reader.parse(all[i].output, out));
			REQUIRE(out["type"].asString() == "object");
		}
		REQUIRE(all[i].level != AuthLevel::Public);
		if (all[i].read_only)
			REQUIRE_FALSE(all[i].destructive);
	}
	REQUIRE(all.size() == kOfferedTools);
}

TEST_CASE("a flagged route answers through the box's tools", "[mcp-boxtools]")
{
	InstalledDependencies deps;
	coreapi::TimerInfo t;
	t.id = 7;
	t.type = (int) coreapi::TimerType::Record;
	t.title = "Tatort";
	deps.timers.timers.push_back(t);
	deps.recordings.add(7, 0x00010001aaaa0001ULL, "/media/hdd/movie/tatort.ts");

	mcp::ToolSource &tools = shipped();
	const coreapi::Result<std::string> listed = tools.call(at(AuthLevel::Read), "list_timers", "{}");
	REQUIRE(listed.ok());
	REQUIRE(listed.value().find("\"Tatort\"") != std::string::npos);

	const coreapi::Result<std::string> closed = tools.call(at(AuthLevel::Write), "delete_timer", "{\"id\":7}");
	REQUIRE_FALSE(closed.ok());
	REQUIRE(closed.error().code == coreapi::ErrorCode::NoSuchTool);
}

TEST_CASE("list_archive takes a sort and an order", "[mcp-boxtools]")
{
	const std::vector<mcp::ToolDef> all = mcp::boxTools().list();
	std::string input, description;
	for (size_t i = 0; i < all.size(); ++i)
		if (all[i].name == "list_archive")
		{
			input = all[i].input;
			description = all[i].description;
		}
	REQUIRE(description.find("media library") != std::string::npos);
	REQUIRE(description.find("partial true") != std::string::npos);
	REQUIRE(description.find("by other means") != std::string::npos);
	REQUIRE(input.find("\"source\"") != std::string::npos);
	REQUIRE(input.find("\"sort\"") != std::string::npos);
	REQUIRE(input.find("\"duration\"") != std::string::npos);
	REQUIRE(input.find("\"order\"") != std::string::npos);
	REQUIRE(input.find("\"desc\"") != std::string::npos);

	RecordDir disk;
	REQUIRE(!disk.dir.empty());
	disk.recording("r0", "beta");
	disk.recording("r1", "Alpha");
	disk.recording("r2", "gamma");
	FakeSystemSource system;
	InstalledSystemSource in_system(&system);
	FakeSettingsSource settings;
	settings.strings["network_nfs_recordingdir"] = disk.dir;
	InstalledSettingsSource in_settings(&settings);
	const coreapi::Result<std::string> got =
		shipped().call(at(AuthLevel::Read), "list_archive", "{\"sort\":\"title\",\"order\":\"desc\"}");
	INFO((got.ok() ? got.value() : got.error().message));
	REQUIRE(got.ok());
	const size_t gamma = got.value().find("\"gamma\"");
	const size_t beta = got.value().find("\"beta\"");
	const size_t alpha = got.value().find("\"Alpha\"");
	REQUIRE(gamma != std::string::npos);
	REQUIRE(gamma < beta);
	REQUIRE(beta < alpha);
}

TEST_CASE("recording_details reads one finished recording by its id", "[mcp-boxtools]")
{
	const std::vector<mcp::ToolDef> all = mcp::boxTools().list();
	const mcp::ToolDef *details = NULL;
	for (size_t i = 0; i < all.size(); ++i)
		if (all[i].name == "recording_details")
			details = &all[i];
	REQUIRE(details != NULL);
	REQUIRE(details->level == AuthLevel::Read);
	REQUIRE(details->read_only);
	REQUIRE(details->input.find("\"id\"") != std::string::npos);
	REQUIRE(details->output.find("\"long_description\"") != std::string::npos);

	RecordDir disk;
	REQUIRE(!disk.dir.empty());
	disk.recording("r0", "Tatort", "<info1>Krimi aus Wiesbaden</info1>\n");
	FakeSystemSource system;
	InstalledSystemSource in_system(&system);
	FakeSettingsSource settings;
	settings.strings["network_nfs_recordingdir"] = disk.dir;
	InstalledSettingsSource in_settings(&settings);
	const coreapi::Result<std::string> listed = shipped().call(at(AuthLevel::Read), "list_archive", "{}");
	REQUIRE(listed.ok());
	::Json::Value page;
	::Json::Reader reader;
	REQUIRE(reader.parse(listed.value(), page));
	const std::string id = page["items"][0]["id"].asString();
	REQUIRE(id.size() == 16);

	const coreapi::Result<std::string> got =
		shipped().call(at(AuthLevel::Read), "recording_details", "{\"id\":\"" + id + "\"}");
	INFO((got.ok() ? got.value() : got.error().message));
	REQUIRE(got.ok());
	REQUIRE(got.value().find("\"Krimi aus Wiesbaden\"") != std::string::npos);
	REQUIRE(got.value().find("\"cover\":false") != std::string::npos);

	const coreapi::Result<std::string> absent =
		shipped().call(at(AuthLevel::Read), "recording_details", "{\"id\":\"0000000000000000\"}");
	REQUIRE_FALSE(absent.ok());
	REQUIRE(absent.error().code == coreapi::ErrorCode::NoSuchRecording);
}

TEST_CASE("nothing in the never exposed set is offered", "[mcp-boxtools]")
{
	setRoutesForTest(NULL);
	size_t tables = 0;
	const RouteTable *const *t = allRoutes(&tables);
	for (size_t i = 0; i < tables; ++i)
		for (size_t k = 0; k < t[i]->tool_count; ++k)
		{
			INFO(t[i]->tools[k].path);
			REQUIRE_FALSE(mcp::neverExposed(t[i]->tools[k].method, t[i]->tools[k].path));
		}
}

TEST_CASE("the box offers the grid, logo, timeshift, mode, bouquet, tuner, plugin, settings, timer and screenshot tools at their levels", "[boxtools]")
{
	const std::vector<mcp::ToolDef> all = mcp::boxTools().list();
	REQUIRE(mcp::boxToolsRefusal().empty());
	REQUIRE(all.size() == kOfferedTools);
	struct Want { const char *name; AuthLevel level; bool read_only; bool image; };
	const Want want[] = {
		{ "epg_grid", AuthLevel::Read, true, false },
		{ "channel_logo", AuthLevel::Read, true, true },
		{ "list_tuners", AuthLevel::Read, true, false },
		{ "list_plugins", AuthLevel::Read, true, false },
		{ "settings_schema", AuthLevel::Read, true, false },
		{ "read_settings", AuthLevel::Read, true, false },
		{ "change_timer", AuthLevel::Write, false, false },
		{ "screenshot", AuthLevel::Read, true, true },
	};
	for (size_t w = 0; w < sizeof(want) / sizeof(want[0]); ++w)
	{
		const mcp::ToolDef *d = NULL;
		for (size_t i = 0; i < all.size(); ++i)
			d = all[i].name == want[w].name ? &all[i] : d;
		INFO(want[w].name);
		REQUIRE(d != NULL);
		REQUIRE(d->level == want[w].level);
		REQUIRE(d->read_only == want[w].read_only);
		REQUIRE(d->image == want[w].image);
	}
}

TEST_CASE("the first epg_grid page fits in eight kilobytes", "[boxtools]")
{
	GridFixture g(20, 12);
	coreapi::Result<mcp::JsonText> r = mcp::boxTools().call(callerAt(AuthLevel::Read), "epg_grid",
		"{\"channels\":\"" + g.channelList() + "\",\"from\":2000000000,\"to\":2000010800}");
	REQUIRE(r.ok());
	REQUIRE(r.value().size() <= 8192);
}

TEST_CASE("epg_grid through the box keeps an explicit limit", "[boxtools]")
{
	setRoutesForTest(NULL);
	GridFixture g(20, 12);
	coreapi::Result<mcp::JsonText> r = mcp::boxTools().call(callerAt(AuthLevel::Read), "epg_grid",
		"{\"channels\":\"" + g.channelList() + "\",\"from\":2000000000,\"to\":2000010800,\"limit\":1}");
	REQUIRE(r.ok());
	::Json::Reader reader;
	::Json::Value body;
	REQUIRE(reader.parse(r.value(), body));
	REQUIRE(body["items"].size() == 1);
}

TEST_CASE("now_playing reads what the television shows and only reads", "[mcp-boxtools]")
{
	InstalledDependencies deps;
	deps.channels.mode = NeutrinoModes::mode_tv;
	deps.channels.current.id = 0x2b66;
	deps.channels.current.name = "Das Erste HD";
	deps.channels.current_status = coreapi::Status::Ok;
	const std::vector<mcp::ToolDef> all = shipped().list();
	const mcp::ToolDef *tool = NULL;
	for (size_t i = 0; i < all.size(); ++i)
		if (all[i].name == "now_playing")
			tool = &all[i];
	REQUIRE(tool != NULL);
	REQUIRE(tool->read_only);
	REQUIRE(tool->level == AuthLevel::Read);
	REQUIRE(tool->group == mcp::GroupProgramme);
	const coreapi::Result<std::string> got = shipped().call(at(AuthLevel::Read), "now_playing", "{}");
	REQUIRE(got.ok());
	REQUIRE(got.value().find("\"source\":\"channel\"") != std::string::npos);
	REQUIRE(got.value().find("Das Erste HD") != std::string::npos);
}
