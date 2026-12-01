/*
 * test_mcp_routetools.cpp - tools answered by their routes, in process
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions)
 *
 * License: GPL-2.0-or-later, see COPYING.
 */

#include "support/catch.hpp"
#include "coreapi/base/editgate.h"
#include "support/fakes.h"

#include "httpd/endpoint.h"
#include "httpd/endpoints.h"
#include "httpd/http.h"
#include "httpd/router.h"
#include "httpd/schema.h"
#include "httpd/status.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/routetools.h"
#include "httpd/mcp/toolschema.h"

#include "toolcaller.h"

#include "coreapi/base/errors.h"
#include "coreapi/channels.h"

#include "jsoncpp/json/json.h"

#include <cstdlib>
#include <string>
#include <thread>

#include <fcntl.h>
#include <unistd.h>

using namespace httpd;

namespace
{

struct Seen
{
	int         reads;
	int         writes;
	int         siblings;
	std::string name;
	std::string q;
	std::string text;
	long        n;
	bool        flag;
	uint64_t    ch;
	int         fd;
};

Seen seen;

void forget()
{
	seen = Seen();
	seen.fd = -1;
}

const FieldDesc kEchoFields[] = {
	HTTPD_MEMBER("echo", FieldType::String, "what came back"),
};
const Schema kEcho = { "echo", HTTPD_FIELDS(kEchoFields) };

Response readProbe(const Request &r)
{
	seen.reads++;
	seen.name = r.asString("name");
	seen.q = r.has("q") ? r.asString("q") : std::string();
	Response out = okJson();
	out.body = "{\"echo\":\"read\"}";
	return out;
}

Response sibling(const Request &)
{
	seen.siblings++;
	Response out = okJson();
	out.body = "{\"echo\":\"sibling\"}";
	return out;
}

Response writeProbe(const Request &r)
{
	seen.writes++;
	seen.name = r.asString("name");
	seen.text = r.asString("text");
	seen.n = r.asInt("n");
	seen.flag = r.asBool("flag");
	seen.ch = r.asChannelId("ch");
	return noContent();
}

Response acceptProbe(const Request &)
{
	return accepted();
}

Response refuseProbe(const Request &)
{
	return problemResponse(StatusConflict, coreapi::ErrorCode::RecordingRunning,
	                       "a recording that is running keeps the start it began at");
}

Response fileProbe(const Request &)
{
	char path[] = "/tmp/mcp-probe-XXXXXX";
	const int fd = ::mkstemp(path);
	if (fd >= 0)
	{
		(void) ::write(fd, "x", 1);
		::unlink(path);
	}
	seen.fd = fd;
	Response out;
	out.code = StatusOk;
	(void) answerFromDescriptor(out, fd);
	return out;
}

const Param kReadParams[] = {
	HTTPD_SEGMENT_TEXT("name", "a name", 64),
	HTTPD_QUERY_TEXT("q", "a query", 64),
};

const Param kWriteParams[] = {
	HTTPD_SEGMENT_TEXT("name", "a name", 64),
	HTTPD_BODY_TEXT("text", "some text", 64),
	HTTPD_BODY_IN("n", ParamType::Int, "a count", 0, 10),
	HTTPD_BODY("flag", ParamType::Bool, "a switch"),
	HTTPD_BODY("ch", ParamType::ChannelId, "a channel"),
};

const Endpoint kProbes[] = {
	{ Method::Get, "/api/v1/probe/{name}", AuthLevel::Read, "reads", NULL, HTTPD_PARAMS(kReadParams), &kEcho, &readProbe, false, Answers200, HTTPD_NO_REFUSALS },
	{ Method::Get, "/api/v1/probe/sibling", AuthLevel::Read, "the sibling", NULL, NULL, 0, &kEcho, &sibling, false, Answers200, HTTPD_NO_REFUSALS },
	{ Method::Put, "/api/v1/probe/{name}", AuthLevel::Write, "writes", NULL, HTTPD_PARAMS(kWriteParams), NULL, &writeProbe, false, Answers204, HTTPD_NO_REFUSALS },
	{ Method::Post, "/api/v1/probe-accept", AuthLevel::Write, "accepts", NULL, NULL, 0, NULL, &acceptProbe, false, Answers202, HTTPD_NO_REFUSALS },
	{ Method::Post, "/api/v1/probe-refuse", AuthLevel::Write, "refuses", NULL, NULL, 0, NULL, &refuseProbe, false, Answers204, HTTPD_NO_REFUSALS },
	{ Method::Get, "/api/v1/probe-file", AuthLevel::Read, "a file", NULL, NULL, 0, &kEcho, &fileProbe, false, Answers200, HTTPD_NO_REFUSALS },
};

const ToolFlag kProbeTools[] = {
	HTTPD_TOOL_AS(Method::Get, "/api/v1/probe/{name}", "read_probe", NULL),
	HTTPD_TOOL_AS(Method::Put, "/api/v1/probe/{name}", "write_probe", NULL),
	HTTPD_TOOL_AS(Method::Post, "/api/v1/probe-accept", "accept_probe", NULL),
	HTTPD_TOOL_AS(Method::Post, "/api/v1/probe-refuse", "refuse_probe", NULL),
	HTTPD_TOOL_AS(Method::Get, "/api/v1/probe-file", "file_probe", NULL),
};

const RouteTable kProbeTable = { HTTPD_TABLE_WITH_TOOLS("probe", kProbes, kProbeTools) };
const RouteTable *const kTables[] = { &kProbeTable };
const RouteTable kNoComposed = { HTTPD_TABLE_N("composed", (const Endpoint *) NULL, 0) };

const ToolFlag kBadTools[] = { HTTPD_TOOL_AS(Method::Get, "/api/v1/probe/absent", "absent", NULL) };
const RouteTable kBadTable = { HTTPD_TABLE_WITH_TOOLS("probe", kProbes, kBadTools) };
const RouteTable *const kBadTables[] = { &kBadTable };

// At the route and under the name of the argument no tool takes.
Response fillProbe(const Request &r)
{
	seen.writes++;
	seen.name = r.asString("bouquet");
	seen.flag = r.has("remove_from_box") && r.asBool("remove_from_box");
	return noContent();
}

const Param kFillParams[] = {
	HTTPD_SEGMENT_TEXT("bouquet", "the bouquet", 64),
	HTTPD_QUERY("remove_from_box", ParamType::Bool, "takes channels off the box"),
};

const Endpoint kFillProbes[] = {
	{ Method::Put, "/api/v1/bouquets/{bouquet}/channels", AuthLevel::Write, "fills", NULL, HTTPD_PARAMS(kFillParams), NULL, &fillProbe, false, Answers204, HTTPD_NO_REFUSALS },
};
const ToolFlag kFillTools[] = {
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/channels", "fill_probe", NULL),
};
const RouteTable kFillTable = { HTTPD_TABLE_WITH_TOOLS("probe", kFillProbes, kFillTools) };
const RouteTable *const kFillTables[] = { &kFillTable };

} // namespace

TEST_CASE("every tool is listed whatever the caller with its route's level", "[mcp-routetools]")
{
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	REQUIRE(tools.refusal().empty());
	const std::vector<mcp::ToolDef> all = tools.list();
	REQUIRE(all.size() == 5);
	REQUIRE(all[0].name == "read_probe");
	REQUIRE(all[0].level == AuthLevel::Read);
	REQUIRE(all[1].name == "write_probe");
	REQUIRE(all[1].level == AuthLevel::Write);
	REQUIRE(all[4].name == "file_probe");
	REQUIRE(all[4].level == AuthLevel::Read);
	REQUIRE(tools.hint("read_probe", coreapi::ErrorCode::BadString).empty());
}

TEST_CASE("arguments reach the handler byte for byte wherever the route carries them", "[mcp-routetools]")
{
	forget();
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	const std::string odd = "a/b&c=d %25 \xc3\xbc #+";
	const std::string args = "{\"name\":\"" + odd +
		"\",\"text\":\"say \\\"hi\\\"\",\"n\":7,\"flag\":true,\"ch\":\"0x2b66\"}";
	const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "write_probe", args);
	INFO((got.ok() ? got.value() : got.error().message));
	REQUIRE(got.ok());
	REQUIRE(got.value() == "{\"status\":\"done\"}");
	REQUIRE(seen.writes == 1);
	REQUIRE(seen.name == odd);
	REQUIRE(seen.text == "say \"hi\"");
	REQUIRE(seen.n == 7);
	REQUIRE(seen.flag);
	REQUIRE(seen.ch == 0x2b66);

	forget();
	const coreapi::Result<std::string> read =
		tools.call(callerAt(AuthLevel::Read), "read_probe", "{\"name\":\"x\",\"q\":\"" + odd + "\"}");
	REQUIRE(read.ok());
	REQUIRE(read.value() == "{\"echo\":\"read\"}");
	REQUIRE(seen.q == odd);
}

TEST_CASE("a path argument spelling a sibling route is a value and not that route", "[mcp-routetools]")
{
	forget();
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Read), "read_probe", "{\"name\":\"sibling\"}");
	REQUIRE(got.ok());
	REQUIRE(seen.reads == 1);
	REQUIRE(seen.name == "sibling");
	REQUIRE(seen.siblings == 0);
}

TEST_CASE("an argument of the wrong JSON kind never reaches the handler", "[mcp-routetools]")
{
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	struct Row { const char *args; coreapi::ErrorCode code; };
	static const Row rows[] = {
		// A number here would be read as the hex of its decimal digits.
		{ "{\"name\":\"x\",\"ch\":123}",     coreapi::ErrorCode::BadString },
		{ "{\"name\":\"x\",\"n\":\"7\"}",    coreapi::ErrorCode::BadInt },
		{ "{\"name\":\"x\",\"flag\":\"true\"}", coreapi::ErrorCode::BadBool },
		{ "{\"name\":\"x\",\"colour\":\"blue\"}", coreapi::ErrorCode::NoSuchParameter },
		{ "{\"name\":\"x\",\"n\":1,\"n\":2}",  coreapi::ErrorCode::DuplicateParameter },
		{ "{\"text\":\"no name\"}",            coreapi::ErrorCode::MissingParameter },
		{ "{\"name\":\"x\",\"n\":11}",          coreapi::ErrorCode::OutOfRange },
		{ "{\"name\":{\"deep\":1}}",           coreapi::ErrorCode::BadString },
	};
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
	{
		forget();
		INFO(rows[i].args);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "write_probe", rows[i].args);
		REQUIRE_FALSE(got.ok());
		INFO(coreapi::codeString(got.error().code) << ": " << got.error().message);
		REQUIRE(got.error().code == rows[i].code);
		REQUIRE(got.error().status == coreapi::Status::InvalidArgument);
		REQUIRE(seen.writes == 0);
	}
}

TEST_CASE("an argument sent as null is one left out", "[mcp-routetools]")
{
	mcp::RouteTools tools(kTables, 1, kNoComposed);

	forget();
	const coreapi::Result<std::string> optional =
		tools.call(callerAt(AuthLevel::Read), "read_probe", "{\"name\":\"x\",\"q\":null}");
	INFO((optional.ok() ? optional.value() : optional.error().message));
	REQUIRE(optional.ok());
	REQUIRE(seen.reads == 1);
	REQUIRE(seen.name == "x");
	REQUIRE(seen.q.empty());

	forget();
	const coreapi::Result<std::string> required =
		tools.call(callerAt(AuthLevel::Read), "read_probe", "{\"name\":null,\"q\":\"y\"}");
	REQUIRE_FALSE(required.ok());
	INFO(coreapi::codeString(required.error().code) << ": " << required.error().message);
	REQUIRE(required.error().code == coreapi::ErrorCode::MissingParameter);
	REQUIRE(seen.reads == 0);
}

TEST_CASE("a caller below the tool's level is refused before anything runs", "[mcp-routetools]")
{
	forget();
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	const coreapi::Result<std::string> got =
		tools.call(callerAt(AuthLevel::Read), "write_probe", "{\"name\":\"x\"}");
	REQUIRE_FALSE(got.ok());
	REQUIRE(got.error().status == coreapi::Status::Denied);
	REQUIRE(got.error().code == coreapi::ErrorCode::NotPermitted);
	REQUIRE(got.error().message.find("write") != std::string::npos);
	REQUIRE(seen.writes == 0);
}

TEST_CASE("a tool nobody offers is answered as absent", "[mcp-routetools]")
{
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::System), "reboot", "{}");
	REQUIRE_FALSE(got.ok());
	REQUIRE(got.error().status == coreapi::Status::NotFound);
	REQUIRE(got.error().code == coreapi::ErrorCode::NoSuchTool);
	REQUIRE(std::string(coreapi::codeString(coreapi::ErrorCode::NoSuchTool)) == "no-such-tool");
}

TEST_CASE("what the handler answers comes back as the tool's result", "[mcp-routetools]")
{
	mcp::RouteTools tools(kTables, 1, kNoComposed);

	const coreapi::Result<std::string> took = tools.call(callerAt(AuthLevel::Write), "accept_probe", "{}");
	REQUIRE(took.ok());
	REQUIRE(took.value() == "{\"status\":\"accepted\"}");

	const coreapi::Result<std::string> refused = tools.call(callerAt(AuthLevel::Write), "refuse_probe", "{}");
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().status == coreapi::Status::Conflict);
	REQUIRE(refused.error().code == coreapi::ErrorCode::RecordingRunning);
	REQUIRE(refused.error().message == "a recording that is running keeps the start it began at");
}

TEST_CASE("every status word a tool writes is one the done schema promises", "[mcp-routetools]")
{
	std::string schema;
	mcp::appendDoneSchema(schema);
	::Json::Value doc;
	::Json::Reader reader;
	REQUIRE(reader.parse(schema, doc));
	const ::Json::Value &words = doc["properties"]["status"]["enum"];
	REQUIRE(words.isArray());

	mcp::RouteTools tools(kTables, 1, kNoComposed);
	struct Row { const char *tool; const char *args; };
	static const Row rows[] = {
		{ "accept_probe", "{}" },
		{ "write_probe", "{\"name\":\"x\",\"text\":\"t\",\"n\":1,\"flag\":false,\"ch\":\"0x1\"}" },
	};
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
	{
		INFO(rows[i].tool);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), rows[i].tool, rows[i].args);
		REQUIRE(got.ok());
		::Json::Value answer;
		REQUIRE(reader.parse(got.value(), answer));
		const std::string word = answer["status"].asString();
		INFO(word);
		bool promised = false;
		for (::Json::ArrayIndex k = 0; k < words.size(); ++k)
			promised = promised || words[k].asString() == word;
		REQUIRE(promised);
	}
}

TEST_CASE("a route that answers with a file is no tool answer and the file is closed", "[mcp-routetools]")
{
	forget();
	mcp::RouteTools tools(kTables, 1, kNoComposed);
	const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Read), "file_probe", "{}");
	REQUIRE_FALSE(got.ok());
	REQUIRE(got.error().code == coreapi::ErrorCode::BadTable);
	REQUIRE(seen.fd >= 0);
	REQUIRE(::fcntl(seen.fd, F_GETFD) == -1);
}

TEST_CASE("flags that break a rule offer nothing at all", "[mcp-routetools]")
{
	mcp::RouteTools tools(kBadTables, 1, kNoComposed);
	REQUIRE_FALSE(tools.refusal().empty());
	REQUIRE(tools.list().empty());
	REQUIRE(tools.call(callerAt(AuthLevel::System), "read_probe", "{\"name\":\"x\"}").error().code
		== coreapi::ErrorCode::NoSuchTool);
}


TEST_CASE("an argument no tool takes is left out of the tool's input and refused when sent", "[mcp-routetools]")
{
	// The rule for a bouquet's channels asks the bouquets; none carries the name, so the probe answers.
	InstalledDependencies deps;
	ParentalSettings parental;
	forget();
	mcp::RouteTools tools(kFillTables, 1, kNoComposed);
	REQUIRE(tools.refusal().empty());
	const std::vector<mcp::ToolDef> all = tools.list();
	REQUIRE(all.size() == 1);
	::Json::Value in;
	::Json::Reader reader;
	REQUIRE(reader.parse(all[0].input, in));
	REQUIRE(in["properties"].isMember("bouquet"));
	REQUIRE_FALSE(in["properties"].isMember("remove_from_box"));
	REQUIRE(all[0].input.find("remove_from_box") == std::string::npos);
	REQUIRE(all[0].description.find("remove_from_box") == std::string::npos);

	// Refused whatever it says and whatever the caller may, before the route is reached.
	const char *const sent[] = {
		"{\"bouquet\":\"Sport\",\"remove_from_box\":true}",
		"{\"bouquet\":\"Sport\",\"remove_from_box\":false}",
	};
	for (size_t i = 0; i < sizeof(sent) / sizeof(sent[0]); ++i)
	{
		INFO(sent[i]);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::System), "fill_probe", sent[i]);
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::NoSuchParameter);
		REQUIRE(got.error().message.find("remove_from_box") != std::string::npos);
	}
	REQUIRE(seen.writes == 0);

	const coreapi::Result<std::string> plain =
		tools.call(callerAt(AuthLevel::Write), "fill_probe", "{\"bouquet\":\"Sport\"}");
	INFO((plain.ok() ? plain.value() : plain.error().message));
	REQUIRE(plain.ok());
	REQUIRE(seen.writes == 1);
	REQUIRE(seen.name == "Sport");
	REQUIRE_FALSE(seen.flag);
}

namespace
{

// The shipped bouquet routes, marked for the cases as the box's tools mark them.
const ToolFlag kBouquetMarks[] = {
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/channels", "fill_it", "Fills a bouquet."),
	HTTPD_TOOL_AS(Method::Delete, "/api/v1/bouquets/{bouquet}", "delete_it", "Deletes a bouquet."),
};

const uint64_t kTuned = 0x00010001aaaa0001ULL;
const uint64_t kTunedAlone = 0x00010001aaaa0002ULL;
const uint64_t kWebAlone = 0x00010001aaaa0003ULL;

coreapi::ChannelInfo tvChannel(uint64_t id, bool bouquet_only)
{
	coreapi::ChannelInfo c;
	c.id = id;
	c.epg_id = id;
	c.name = "x";
	c.kind = coreapi::ServiceKind::Tv;
	c.bouquet_only = bouquet_only;
	return c;
}

/* Erstes holds a tuned channel Zweites holds as well, a tuned channel nothing else holds,
   which deleting Erstes leaves among the box's other channels, and a web channel the box
   knows only from Erstes, which goes with it. */
void bouquetsWithOne(FakeChannelSource &f)
{
	f.channels.push_back(tvChannel(kTuned, false));
	f.channels.push_back(tvChannel(kTunedAlone, false));
	f.channels.push_back(tvChannel(kWebAlone, true));
	coreapi::BouquetInfo first;
	first.id = 1;
	first.name = "Erstes";
	first.user_bouquet = true;
	f.bouquets.push_back(first);
	coreapi::BouquetInfo second;
	second.id = 2;
	second.name = "Zweites";
	second.user_bouquet = true;
	f.bouquets.push_back(second);
	f.bouquet_members[1].push_back(f.channels[0]);
	f.bouquet_members[1].push_back(f.channels[1]);
	f.bouquet_members[1].push_back(f.channels[2]);
	f.bouquet_members[2].push_back(f.channels[0]);
}

std::string hexOf(uint64_t id)
{
	char hex[24];
	std::snprintf(hex, sizeof(hex), "%llx", (unsigned long long) id);
	return hex;
}

// Asked from a thread of its own, the call running on the case's.
bool bouquetsLockHeld()
{
	bool taken = false;
	std::thread asker([&taken]() { taken = coreapi::channels::internal::bouquetsLockTaken(); });
	asker.join();
	return taken;
}

unsigned bouquetReads = 0;
unsigned bouquetReadsHeld = 0;
bool bouquetsHeldAtWait = false;

void noteBouquetRead()
{
	++bouquetReads;
	bouquetReadsHeld += bouquetsLockHeld() ? 1 : 0;
}

void noteBouquetWait()
{
	bouquetsHeldAtWait = bouquetsLockHeld();
}

} // namespace

TEST_CASE("a tool's delete of a bouquet that alone names a channel known only from it is refused", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	bouquetsWithOne(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kBouquetMarks,
	                            sizeof(kBouquetMarks) / sizeof(kBouquetMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	REQUIRE(tools.refusal().empty());

	const coreapi::Result<std::string> refused =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().code == coreapi::ErrorCode::ChannelWouldBeRemoved);
	INFO(refused.error().message);
	// The web channel goes with the bouquet; the tuned one stays, among the box's other channels.
	REQUIRE(refused.error().message.find(hexOf(kWebAlone)) != std::string::npos);
	REQUIRE(refused.error().message.find(hexOf(kTunedAlone)) == std::string::npos);
	REQUIRE(deps.channels.bouquets.size() == 2);
	REQUIRE(deps.channels.saves == 0u);
	const std::string hint = tools.hint("delete_it", coreapi::ErrorCode::ChannelWouldBeRemoved);
	REQUIRE(hint.find("another user bouquet") != std::string::npos);
	REQUIRE(hint.find("bouquet editor") != std::string::npos);

	// Once Zweites names the web channel too, nothing goes with Erstes.
	deps.channels.bouquet_members[2].push_back(deps.channels.channels[2]);
	const coreapi::Result<std::string> kept =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	INFO((kept.ok() ? kept.value() : kept.error().message));
	REQUIRE(kept.ok());
	REQUIRE(deps.channels.bouquets.size() == 1);
	REQUIRE(deps.channels.bouquets[0].name == "Zweites");
}

TEST_CASE("a provider bouquet holding a channel known only from bouquet files does not let a tool delete", "[mcp-routetools]")
{
	/* A reading of the lists makes such a channel again from the user bouquets alone, after
	   the provider lists, which leave out a channel the box does not have. Anbieter, sent by
	   the provider, names the web channel as well, and keeps nothing: the delete of Erstes is
	   refused all the same, and goes through once Zweites, a user bouquet, names it. */
	InstalledDependencies deps;
	ParentalSettings parental;
	bouquetsWithOne(deps.channels);
	coreapi::BouquetInfo provider;
	provider.id = 3;
	provider.name = "Anbieter";
	provider.user_bouquet = false;
	deps.channels.bouquets.push_back(provider);
	deps.channels.bouquet_members[3].push_back(deps.channels.channels[2]);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kBouquetMarks,
	                            sizeof(kBouquetMarks) / sizeof(kBouquetMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> refused =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().code == coreapi::ErrorCode::ChannelWouldBeRemoved);
	INFO(refused.error().message);
	REQUIRE(refused.error().message.find(hexOf(kWebAlone)) != std::string::npos);
	REQUIRE(refused.error().message.find("no other user bouquet") != std::string::npos);
	REQUIRE(deps.channels.bouquets.size() == 3);
	REQUIRE(deps.channels.saves == 0u);

	deps.channels.bouquet_members[2].push_back(deps.channels.channels[2]);
	const coreapi::Result<std::string> kept =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	INFO((kept.ok() ? kept.value() : kept.error().message));
	REQUIRE(kept.ok());
	REQUIRE(deps.channels.bouquets.size() == 2);
	REQUIRE(deps.channels.bouquets[0].name == "Zweites");
}

TEST_CASE("a person's delete that takes a channel off the box goes through as before", "[mcp-routetools]")
{
	InstalledDependencies deps;
	bouquetsWithOne(deps.channels);
	const Response r = dispatchIn(channelsTable, Method::Delete, "/api/v1/bouquets/Erstes", "", "",
	                              "127.0.0.1", AuthLevel::Write);
	REQUIRE(r.code == 204);
	REQUIRE(deps.channels.bouquets.size() == 1);
}

TEST_CASE("a tool is not told to send what no tool takes, a person still is", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	bouquetsWithOne(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kBouquetMarks,
	                            sizeof(kBouquetMarks) / sizeof(kBouquetMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> tool =
		tools.call(callerAt(AuthLevel::Write), "fill_it", "{\"bouquet\":\"Erstes\",\"mode\":\"tv\",\"channels\":[]}");
	REQUIRE_FALSE(tool.ok());
	REQUIRE(tool.error().code == coreapi::ErrorCode::ChannelWouldBeRemoved);
	INFO(tool.error().message);
	REQUIRE(tool.error().message.find("no other bouquet holds") != std::string::npos);
	REQUIRE(tool.error().message.find("remove_from_box") == std::string::npos);

	const Response person = dispatchIn(channelsTable, Method::Put, "/api/v1/bouquets/Erstes/channels", "mode=tv",
	                                   "[]", "127.0.0.1", AuthLevel::Write);
	REQUIRE(person.code == 409);
	REQUIRE(person.body.find("remove_from_box") != std::string::npos);
	REQUIRE(deps.channels.bouquet_members[1].size() == 3);
}

TEST_CASE("a tool's delete is refused when the bouquets cannot be read", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	bouquetsWithOne(deps.channels);
	deps.channels.bouquets_status = coreapi::Status::Internal;
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kBouquetMarks,
	                            sizeof(kBouquetMarks) / sizeof(kBouquetMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> got =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Zweites\"}");
	REQUIRE_FALSE(got.ok());
	REQUIRE(got.error().code == coreapi::ErrorCode::BouquetListUnavailable);
	REQUIRE(deps.channels.bouquets.size() == 2);
}

TEST_CASE("a tool's delete is refused while the box rebuilds its lists", "[mcp-routetools]")
{
	/* A reload of the services lets every bouquet go of its channels before it reads
	   them in again, and the check would find nothing to lose then. The name lookup
	   refuses while the box rebuilds, and the check with it. */
	InstalledDependencies deps;
	ParentalSettings parental;
	bouquetsWithOne(deps.channels);
	deps.channels.bouquet_members[1].clear();
	deps.channels.bouquet_members[2].clear();
	deps.channels.rebuilding = true;
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kBouquetMarks,
	                            sizeof(kBouquetMarks) / sizeof(kBouquetMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> got =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	REQUIRE_FALSE(got.ok());
	REQUIRE(got.error().code == coreapi::ErrorCode::BouquetListUnavailable);
	REQUIRE(deps.channels.bouquets.size() == 2);
	REQUIRE(deps.channels.saves == 0u);
}

TEST_CASE("a tool's delete holds the bouquet lock from its check to the route's write", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	bouquetsWithOne(deps.channels);
	deps.channels.bouquet_members[2].push_back(deps.channels.channels[2]);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kBouquetMarks,
	                            sizeof(kBouquetMarks) / sizeof(kBouquetMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	REQUIRE_FALSE(bouquetsLockHeld());

	bouquetReads = 0;
	bouquetReadsHeld = 0;
	bouquetsHeldAtWait = false;
	deps.channels.on_members = &noteBouquetRead;
	deps.channels.on_await = &noteBouquetWait;
	const coreapi::Result<std::string> got =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	deps.channels.on_members = NULL;
	deps.channels.on_await = NULL;
	INFO((got.ok() ? got.value() : got.error().message));
	REQUIRE(got.ok());
	// The check reads the members of both bouquets; the route's write waits after its save.
	REQUIRE(bouquetReads >= 2);
	REQUIRE(bouquetReadsHeld == bouquetReads);
	REQUIRE(bouquetsHeldAtWait);
	REQUIRE_FALSE(bouquetsLockHeld());
}

namespace
{

// The shipped routes a parental lock concerns, marked for the cases.
const ToolFlag kLockMarks[] = {
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/locked", "lock_it", "Locks a bouquet."),
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/channels", "fill_it", "Fills a bouquet."),
	HTTPD_TOOL_AS(Method::Delete, "/api/v1/bouquets/{bouquet}", "delete_it", "Deletes a bouquet."),
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/name", "rename_it", "Renames a bouquet."),
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/hidden", "hide_it", "Hides a bouquet."),
	HTTPD_TOOL_AS(Method::Put, "/api/v1/bouquets/{bouquet}/position", "move_it", "Moves a bouquet."),
};

// Erstes behind the parental lock, holding a channel Zweites holds as well.
void lockedFirst(FakeChannelSource &f)
{
	f.channels.push_back(tvChannel(kTuned, false));
	coreapi::BouquetInfo first;
	first.id = 1;
	first.name = "Erstes";
	first.user_bouquet = true;
	first.locked = true;
	f.bouquets.push_back(first);
	coreapi::BouquetInfo second;
	second.id = 2;
	second.name = "Zweites";
	second.user_bouquet = true;
	f.bouquets.push_back(second);
	f.bouquet_members[1].push_back(f.channels[0]);
	f.bouquet_members[2].push_back(f.channels[0]);
}

/* Frei without a lock flag, holding two channels; Kinder with the flag, holding the
   second of them. The first has no flag concerning it, the second has one through
   Kinder. */
void freeAndKids(FakeChannelSource &f)
{
	f.channels.push_back(tvChannel(kTuned, false));
	f.channels.push_back(tvChannel(kTunedAlone, false));
	coreapi::BouquetInfo frei;
	frei.id = 1;
	frei.name = "Frei";
	frei.user_bouquet = true;
	f.bouquets.push_back(frei);
	coreapi::BouquetInfo kinder;
	kinder.id = 2;
	kinder.name = "Kinder";
	kinder.user_bouquet = true;
	kinder.locked = true;
	f.bouquets.push_back(kinder);
	f.bouquet_members[1].push_back(f.channels[0]);
	f.bouquet_members[1].push_back(f.channels[1]);
	f.bouquet_members[2].push_back(f.channels[1]);
}

// Each change the parental settings decide, called on both bouquets; none may reach the source.
void requireEveryChangeRefused(mcp::RouteTools &tools, const FakeChannelSource &f, coreapi::ErrorCode code)
{
	const char *const calls[][2] = {
		{ "lock_it", "{\"bouquet\":\"Frei\",\"on\":true}" },
		{ "lock_it", "{\"bouquet\":\"Kinder\",\"on\":false}" },
		{ "fill_it", "{\"bouquet\":\"Frei\",\"mode\":\"tv\",\"channels\":[]}" },
		{ "fill_it", "{\"bouquet\":\"Kinder\",\"mode\":\"tv\",\"channels\":[]}" },
		{ "delete_it", "{\"bouquet\":\"Frei\"}" },
		{ "delete_it", "{\"bouquet\":\"Kinder\"}" },
	};
	for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
	{
		INFO(calls[i][0] << " " << calls[i][1]);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::System), calls[i][0], calls[i][1]);
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == code);
	}
	REQUIRE(f.bouquet_writes == 0u);
	REQUIRE(f.saves == 0u);
	REQUIRE(f.bouquets.size() == 2);
	REQUIRE_FALSE(f.bouquets[0].locked);
	REQUIRE(f.bouquets[1].locked);
	REQUIRE(f.bouquet_members.find(1)->second.size() == 2);
	REQUIRE(f.bouquet_members.find(2)->second.size() == 1);
}

} // namespace

TEST_CASE("where bouquets start locked, no tool touches a lock or a bouquet's channels", "[mcp-routetools]")
{
	struct Mode { const char *what; long waiting; long running; };
	static const Mode modes[] = {
		{ "as the box runs", 1, 1 },
		{ "as a write waiting for the program's loop leaves it", 1, 0 },
		{ "as the box runs while a write back to unlocked waits", 0, 1 },
	};
	for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); ++m)
	{
		INFO(modes[m].what);
		InstalledDependencies deps;
		ParentalSettings parental;
		freeAndKids(deps.channels);
		parental.settings.ints["parentallock_defaultlocked"] = modes[m].waiting;
		parental.settings.applied_ints["parentallock_defaultlocked"] = modes[m].running;
		const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
		                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
		const RouteTable *const tables[] = { &marked };
		mcp::RouteTools tools(tables, 1, kNoComposed);

		requireEveryChangeRefused(tools, deps.channels, coreapi::ErrorCode::ParentalDefaultLocked);
		REQUIRE(tools.hint("lock_it", coreapi::ErrorCode::ParentalDefaultLocked).find("at the box") !=
		        std::string::npos);

		// What changes neither a lock nor a bouquet's channels stays a tool's.
		REQUIRE(tools.call(callerAt(AuthLevel::Write), "rename_it", "{\"bouquet\":\"Frei\",\"name\":\"Alle\"}").ok());
		REQUIRE(tools.call(callerAt(AuthLevel::Write), "hide_it", "{\"bouquet\":\"Kinder\",\"on\":true}").ok());
	}
}

TEST_CASE("parental settings that cannot be read keep tools off locks and a bouquet's channels", "[mcp-routetools]")
{
	enum Fault { Missing, OutOfSet, Unreadable, AppliedUnreadable, AppliedOutOfSet };
	struct Case { const char *what; Fault fault; };
	static const Case cases[] = {
		{ "missing", Missing },
		{ "neither 0 nor 1", OutOfSet },
		{ "unreadable", Unreadable },
		{ "unreadable as the box runs alone", AppliedUnreadable },
		{ "neither 0 nor 1 as the box runs", AppliedOutOfSet },
	};
	for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
	{
		INFO(cases[c].what);
		InstalledDependencies deps;
		ParentalSettings parental;
		freeAndKids(deps.channels);
		switch (cases[c].fault)
		{
			case Missing: parental.settings.ints.erase("parentallock_defaultlocked"); break;
			case OutOfSet: parental.settings.ints["parentallock_defaultlocked"] = 7; break;
			case Unreadable: parental.settings.fail_keys.insert("parentallock_defaultlocked"); break;
			case AppliedUnreadable: parental.settings.fail_applied_keys.insert("parentallock_defaultlocked"); break;
			case AppliedOutOfSet: parental.settings.applied_ints["parentallock_defaultlocked"] = -1; break;
		}
		const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
		                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
		const RouteTable *const tables[] = { &marked };
		mcp::RouteTools tools(tables, 1, kNoComposed);
		requireEveryChangeRefused(tools, deps.channels, coreapi::ErrorCode::SettingUnreadable);
	}
}

TEST_CASE("a lock the box never asks for says so, and nothing else does", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	freeAndKids(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	const std::string lock_frei = "{\"bouquet\":\"Frei\",\"on\":true}";

	parental.settings.ints["parentallock_prompt"] = 0;
	const coreapi::Result<std::string> never = tools.call(callerAt(AuthLevel::Write), "lock_it", lock_frei);
	INFO((never.ok() ? never.value() : never.error().message));
	REQUIRE(never.ok());
	::Json::Value said;
	::Json::Reader reader;
	REQUIRE(reader.parse(never.value(), said));
	REQUIRE(said["status"].asString() == "done");
	REQUIRE(said["asks_pin"].isBool());
	REQUIRE_FALSE(said["asks_pin"].asBool());
	REQUIRE(said["why"].asString().find("never") != std::string::npos);
	// and the two channels Frei holds, which the lock reaches
	REQUIRE(said["covers"].asUInt() == 2u);
	REQUIRE(said.size() == 4u);
	REQUIRE(deps.channels.bouquets[0].locked);

	// A prompt that asks, one about to change, or one that cannot be read: done and the count.
	struct Case { long waiting; long running; bool unreadable; };
	static const Case cases[] = { { 2, 2, false }, { 3, 3, false }, { 0, 2, false }, { 2, 0, false }, { 0, 0, true } };
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
	{
		INFO(i);
		deps.channels.bouquets[0].locked = false;
		parental.settings.ints["parentallock_prompt"] = cases[i].waiting;
		parental.settings.applied_ints["parentallock_prompt"] = cases[i].running;
		parental.settings.fail_keys.clear();
		if (cases[i].unreadable)
			parental.settings.fail_keys.insert("parentallock_prompt");
		const coreapi::Result<std::string> asked = tools.call(callerAt(AuthLevel::Write), "lock_it", lock_frei);
		REQUIRE(asked.ok());
		REQUIRE(asked.value() == "{\"status\":\"done\",\"covers\":2}");
		REQUIRE(deps.channels.bouquets[0].locked);
	}

	// A lock the route refused is the refusal, with no word about the prompt.
	parental.settings.fail_keys.clear();
	parental.settings.ints["parentallock_prompt"] = 0;
	parental.settings.applied_ints.clear();
	const coreapi::Result<std::string> nobody =
		tools.call(callerAt(AuthLevel::Write), "lock_it", "{\"bouquet\":\"Niemand\",\"on\":true}");
	REQUIRE_FALSE(nobody.ok());
	REQUIRE(nobody.error().code == coreapi::ErrorCode::NoSuchBouquet);
}

TEST_CASE("a tool locks a bouquet but never lifts a lock", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	lockedFirst(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	REQUIRE(tools.refusal().empty());

	const coreapi::Result<std::string> lift =
		tools.call(callerAt(AuthLevel::System), "lock_it", "{\"bouquet\":\"Erstes\",\"on\":false}");
	REQUIRE_FALSE(lift.ok());
	REQUIRE(lift.error().code == coreapi::ErrorCode::UnlockNotOffered);
	REQUIRE(tools.hint("lock_it", coreapi::ErrorCode::UnlockNotOffered).find("stays with the user") !=
	        std::string::npos);
	REQUIRE(deps.channels.bouquets[0].locked);
	// Also on a bouquet without a lock: the tool only locks.
	REQUIRE_FALSE(tools.call(callerAt(AuthLevel::Write), "lock_it", "{\"bouquet\":\"Zweites\",\"on\":false}").ok());
	REQUIRE(deps.channels.saves == 0u);

	const coreapi::Result<std::string> lock =
		tools.call(callerAt(AuthLevel::Write), "lock_it", "{\"bouquet\":\"Zweites\",\"on\":true}");
	INFO((lock.ok() ? lock.value() : lock.error().message));
	REQUIRE(lock.ok());
	REQUIRE(deps.channels.bouquets[1].locked);
}

TEST_CASE("a tool neither fills nor deletes a locked bouquet, and renames, hides and moves it", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	lockedFirst(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> fill =
		tools.call(callerAt(AuthLevel::Write), "fill_it", "{\"bouquet\":\"Erstes\",\"mode\":\"tv\",\"channels\":[]}");
	REQUIRE_FALSE(fill.ok());
	REQUIRE(fill.error().code == coreapi::ErrorCode::BouquetLocked);
	const coreapi::Result<std::string> gone =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	REQUIRE_FALSE(gone.ok());
	REQUIRE(gone.error().code == coreapi::ErrorCode::BouquetLocked);
	REQUIRE(tools.hint("delete_it", coreapi::ErrorCode::BouquetLocked).find("parental lock") != std::string::npos);
	REQUIRE(deps.channels.bouquets.size() == 2);
	REQUIRE(deps.channels.bouquet_members[1].size() == 1);
	REQUIRE(deps.channels.saves == 0u);

	REQUIRE(tools.call(callerAt(AuthLevel::Write), "hide_it", "{\"bouquet\":\"Erstes\",\"on\":true}").ok());
	REQUIRE(tools.call(callerAt(AuthLevel::Write), "move_it", "{\"bouquet\":\"Erstes\",\"direction\":\"down\"}").ok());
	REQUIRE(tools.call(callerAt(AuthLevel::Write), "rename_it", "{\"bouquet\":\"Erstes\",\"name\":\"Kinder\"}").ok());
	REQUIRE(deps.channels.bouquets[1].name == "Kinder");
	REQUIRE(deps.channels.bouquets[1].hidden);
	REQUIRE(deps.channels.bouquets[1].locked);
}

TEST_CASE("a person lifts a lock, fills and deletes a locked bouquet as before", "[mcp-routetools]")
{
	InstalledDependencies deps;
	lockedFirst(deps.channels);
	REQUIRE(dispatchIn(channelsTable, Method::Put, "/api/v1/bouquets/Erstes/channels", "mode=tv", "[]",
	                   "127.0.0.1", AuthLevel::Write).code == 204);
	REQUIRE(deps.channels.bouquet_members[1].empty());
	REQUIRE(dispatchIn(channelsTable, Method::Put, "/api/v1/bouquets/Erstes/locked", "", "{\"on\":false}",
	                   "127.0.0.1", AuthLevel::Write).code == 204);
	REQUIRE_FALSE(deps.channels.bouquets[0].locked);
	deps.channels.bouquets[0].locked = true;
	REQUIRE(dispatchIn(channelsTable, Method::Delete, "/api/v1/bouquets/Erstes", "", "", "127.0.0.1",
	                   AuthLevel::Write).code == 204);
	REQUIRE(deps.channels.bouquets.size() == 1);
}

TEST_CASE("a tool's write to a bouquet is refused when the lock state cannot be read", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	lockedFirst(deps.channels);
	deps.channels.bouquets[0].locked = false;
	deps.channels.bouquets_status = coreapi::Status::Internal;
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> fill =
		tools.call(callerAt(AuthLevel::Write), "fill_it", "{\"bouquet\":\"Erstes\",\"mode\":\"tv\",\"channels\":[]}");
	REQUIRE_FALSE(fill.ok());
	REQUIRE(fill.error().code == coreapi::ErrorCode::BouquetListUnavailable);
	REQUIRE(deps.channels.bouquet_members[1].size() == 1);
	REQUIRE(deps.channels.saves == 0u);
}

TEST_CASE("a tool's write to a bouquet is refused while the box rebuilds its lists", "[mcp-routetools]")
{
	/* A half built list can show a locked bouquet where another one stands once the
	   rebuild is through, or none locked at all. The name lookup refuses while the box
	   rebuilds, and the check of the lock with it. */
	InstalledDependencies deps;
	ParentalSettings parental;
	lockedFirst(deps.channels);
	deps.channels.bouquets[0].locked = false;
	deps.channels.rebuilding = true;
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	const coreapi::Result<std::string> fill =
		tools.call(callerAt(AuthLevel::Write), "fill_it", "{\"bouquet\":\"Erstes\",\"mode\":\"tv\",\"channels\":[]}");
	REQUIRE_FALSE(fill.ok());
	REQUIRE(fill.error().code == coreapi::ErrorCode::BouquetListUnavailable);
	REQUIRE(deps.channels.bouquet_members[1].size() == 1);
	REQUIRE(deps.channels.saves == 0u);
}

namespace
{

// The source the lock answer reads back, and what happens to it right before that reading.
FakeChannelSource *answerSource = NULL;
int changeBeforeAnswer = 0;

void changeAfterLock()
{
	// The reading before the lock finds Frei without its flag and is left alone.
	if (answerSource == NULL || !answerSource->bouquets[0].locked)
		return;
	switch (changeBeforeAnswer)
	{
	case 1: // made again under its name
		answerSource->bouquet_serials[1] = 99;
		break;
	case 2: // renamed at the box
		answerSource->bouquets[0].name = "Anders";
		break;
	case 3: // its name given to a second bouquet
		answerSource->bouquets[1].name = "Frei";
		break;
	case 4: // unlocked at the box
		answerSource->bouquets[0].locked = false;
		break;
	case 5: // the lists being rebuilt
		answerSource->rebuilding = true;
		break;
	}
}

} // namespace

TEST_CASE("a lock answer says how many channels it covers, for the bouquet it locked only", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	freeAndKids(deps.channels);
	// Frei: the two television channels of the fixture, a third one and a radio channel.
	deps.channels.channels.push_back(tvChannel(0x00010001aaaa0003ULL, false));
	coreapi::ChannelInfo radio = tvChannel(0x00010001aaaa0004ULL, false);
	radio.kind = coreapi::ServiceKind::Radio;
	deps.channels.channels.push_back(radio);
	deps.channels.bouquet_members[1].push_back(deps.channels.channels[2]);
	deps.channels.bouquet_members[1].push_back(deps.channels.channels[3]);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	const std::string lock_frei = "{\"bouquet\":\"Frei\",\"on\":true}";

	// Read back as the bouquet locked: its channels, television and radio together.
	coreapi::Result<std::string> said = tools.call(callerAt(AuthLevel::Write), "lock_it", lock_frei);
	INFO((said.ok() ? said.value() : said.error().message));
	REQUIRE(said.ok());
	REQUIRE(said.value() == "{\"status\":\"done\",\"covers\":4}");
	REQUIRE(deps.channels.bouquets[0].locked);

	// Whatever became of the bouquet between the lock and the answer: no count, the lock done.
	static const char *const between[] = {
		"made again under its name", "renamed at the box", "its name given to a second bouquet",
		"unlocked at the box", "the lists being rebuilt",
	};
	answerSource = &deps.channels;
	deps.channels.on_snapshot = &changeAfterLock;
	for (int c = 1; c <= 5; ++c)
	{
		INFO(between[c - 1]);
		deps.channels.bouquets[0].name = "Frei";
		deps.channels.bouquets[0].locked = false;
		deps.channels.bouquets[1].name = "Kinder";
		deps.channels.bouquet_serials.clear();
		deps.channels.rebuilding = false;
		changeBeforeAnswer = c;
		said = tools.call(callerAt(AuthLevel::Write), "lock_it", lock_frei);
		INFO((said.ok() ? said.value() : said.error().message));
		REQUIRE(said.ok());
		REQUIRE(said.value() == "{\"status\":\"done\"}");
	}
	deps.channels.on_snapshot = NULL;
	answerSource = NULL;
	changeBeforeAnswer = 0;
	deps.channels.rebuilding = false;
	deps.channels.bouquets[0].name = "Frei";
	deps.channels.bouquets[1].name = "Kinder";
	deps.channels.bouquet_serials.clear();

	// With the prompt set to never, the count and the notice together.
	deps.channels.bouquets[0].locked = false;
	parental.settings.ints["parentallock_prompt"] = 0;
	said = tools.call(callerAt(AuthLevel::Write), "lock_it", lock_frei);
	REQUIRE(said.ok());
	::Json::Value parsed;
	::Json::Reader reader;
	REQUIRE(reader.parse(said.value(), parsed));
	REQUIRE(parsed["status"].asString() == "done");
	REQUIRE(parsed["covers"].asUInt() == 4u);
	REQUIRE_FALSE(parsed["asks_pin"].asBool());
	REQUIRE(parsed.isMember("why"));
	REQUIRE(deps.channels.bouquets[0].locked);
}

namespace
{

const uint64_t kOwnTuned = 0x00010001aaaa0011ULL;
const uint64_t kOwnWeb = 0x7e57000000000011ULL;
const uint64_t kNoLock = 0x00010001aaaa0012ULL;
const uint64_t kKidsOnly = 0x00010001aaaa0013ULL;

/* Test, a user bouquet, holds L, a tuned channel with a parental lock of its own, W, a web
   channel from a web TV source with one, N without any lock, and K, locked through the
   bouquet Kinder only. Anbieter, a provider bouquet, holds L as well; Web, a web TV list,
   holds W; Kinder, a user bouquet behind the lock, holds K; Andere, a second user bouquet,
   holds N. */
void ownLocks(FakeChannelSource &f)
{
	coreapi::ChannelInfo l = tvChannel(kOwnTuned, false);
	l.locked = true;
	l.locked_own = true;
	coreapi::ChannelInfo w = tvChannel(kOwnWeb, false);
	w.kind = coreapi::ServiceKind::WebTv;
	w.locked = true;
	w.locked_own = true;
	coreapi::ChannelInfo n = tvChannel(kNoLock, false);
	coreapi::ChannelInfo k = tvChannel(kKidsOnly, false);
	k.locked = true;
	f.channels.push_back(l);
	f.channels.push_back(w);
	f.channels.push_back(n);
	f.channels.push_back(k);

	struct Made { const char *name; coreapi::BouquetOrigin origin; bool locked; };
	static const Made made[] = {
		{ "Test", coreapi::BouquetOrigin::User, false },
		{ "Anbieter", coreapi::BouquetOrigin::Provider, false },
		{ "Web", coreapi::BouquetOrigin::Webtv, false },
		{ "Kinder", coreapi::BouquetOrigin::User, true },
		{ "Andere", coreapi::BouquetOrigin::User, false },
	};
	for (size_t i = 0; i < sizeof(made) / sizeof(made[0]); ++i)
	{
		coreapi::BouquetInfo b;
		b.id = (uint32_t) i + 1;
		b.name = made[i].name;
		b.origin = made[i].origin;
		b.user_bouquet = made[i].origin == coreapi::BouquetOrigin::User;
		b.editable = made[i].origin != coreapi::BouquetOrigin::Webtv;
		b.locked = made[i].locked;
		f.bouquets.push_back(b);
	}
	f.bouquet_members[1].push_back(l);
	f.bouquet_members[1].push_back(w);
	f.bouquet_members[1].push_back(n);
	f.bouquet_members[1].push_back(k);
	f.bouquet_members[2].push_back(l);
	f.bouquet_members[3].push_back(w);
	f.bouquet_members[4].push_back(k);
	f.bouquet_members[5].push_back(n);
}

// Nothing reached the source: no write, no save, the bouquets and Test's channels as they were.
void requireOwnLocksUntouched(const FakeChannelSource &f)
{
	REQUIRE(f.bouquet_writes == 0u);
	REQUIRE(f.saves == 0u);
	REQUIRE(f.bouquets.size() == 5);
	REQUIRE(f.bouquet_members.find(1)->second.size() == 4);
}

bool names(const coreapi::Error &e, uint64_t id)
{
	return e.message.find(hexOf(id)) != std::string::npos;
}

} // namespace

TEST_CASE("a tool's delete keeps the parental lock a channel carries of its own", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	ownLocks(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	const std::string del = "{\"bouquet\":\"Test\"}";

	SECTION("a tuned channel a provider bouquet holds besides, a web channel a web list holds besides")
	{
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::ChannelLockWouldBeLost);
		REQUIRE(names(got.error(), kOwnTuned));
		REQUIRE(names(got.error(), kOwnWeb));
		// A channel without a lock and one behind a bouquet's lock only are no obstacle.
		REQUIRE_FALSE(names(got.error(), kNoLock));
		REQUIRE_FALSE(names(got.error(), kKidsOnly));
		requireOwnLocksUntouched(deps.channels);
		REQUIRE(tools.hint("delete_it", coreapi::ErrorCode::ChannelLockWouldBeLost).find("next restart") !=
		        std::string::npos);
	}
	SECTION("a tuned channel Test alone holds")
	{
		deps.channels.bouquet_members[2].clear();
		deps.channels.bouquet_members[5].push_back(deps.channels.channels[1]);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::ChannelLockWouldBeLost);
		REQUIRE(names(got.error(), kOwnTuned));
		REQUIRE_FALSE(names(got.error(), kOwnWeb));
		requireOwnLocksUntouched(deps.channels);
	}
	SECTION("both held by a second user bouquet")
	{
		deps.channels.bouquet_members[5].push_back(deps.channels.channels[0]);
		deps.channels.bouquet_members[5].push_back(deps.channels.channels[1]);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		REQUIRE(deps.channels.bouquets.size() == 4);
		REQUIRE(deps.channels.bouquets[3].name == "Andere");
	}
	SECTION("both held by bouquets of the user's file: one made and filled first, one a web list took over")
	{
		REQUIRE(coreapi::channels::addBouquet("Neu").ok());
		coreapi::ChannelIdList l;
		l.push_back(kOwnTuned);
		REQUIRE(coreapi::channels::setBouquetChannels("Neu", l, coreapi::channels::Mode::Tv, false).ok());
		deps.channels.bouquets[2].user_bouquet = true;
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		REQUIRE(deps.channels.bouquets.size() == 5);
	}
	SECTION("a provider bouquet renamed is the user's then, as on the box")
	{
		REQUIRE(tools.call(callerAt(AuthLevel::Write), "rename_it", "{\"bouquet\":\"Anbieter\",\"name\":\"Meins\"}").ok());
		deps.channels.bouquet_members[5].push_back(deps.channels.channels[1]);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		REQUIRE(deps.channels.bouquets.size() == 4);
	}
	SECTION("a bouquet that cannot be changed is the route's to refuse")
	{
		// W only in the web list now: nothing may leave that bouquet anyway.
		deps.channels.bouquet_members[1].erase(deps.channels.bouquet_members[1].begin() + 1);
		const coreapi::Result<std::string> got =
			tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Web\"}");
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::BouquetNotEditable);
		const coreapi::Result<std::string> emptied = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Web\",\"mode\":\"tv\",\"channels\":[]}");
		REQUIRE_FALSE(emptied.ok());
		REQUIRE(emptied.error().code == coreapi::ErrorCode::BouquetNotEditable);
		REQUIRE(deps.channels.bouquet_writes == 0u);
		REQUIRE(deps.channels.saves == 0u);
		REQUIRE(deps.channels.bouquets.size() == 5);
	}
	SECTION("only channels without a lock of their own")
	{
		deps.channels.bouquet_members[1].erase(deps.channels.bouquet_members[1].begin(),
		                                       deps.channels.bouquet_members[1].begin() + 2);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		REQUIRE(deps.channels.bouquets.size() == 4);
	}
	SECTION("a user bouquet that cannot be read")
	{
		deps.channels.member_status[5] = coreapi::Status::Busy;
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::BouquetListUnavailable);
		requireOwnLocksUntouched(deps.channels);
	}
	SECTION("Test behind the parental lock")
	{
		deps.channels.bouquets[0].locked = true;
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "delete_it", del);
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::BouquetLocked);
		requireOwnLocksUntouched(deps.channels);
	}
}

TEST_CASE("a tool's list keeps the parental lock a channel carries of its own", "[mcp-routetools]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	ownLocks(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	const std::string w = hexOf(kOwnWeb);
	const std::string n = hexOf(kNoLock);
	const std::string k = hexOf(kKidsOnly);

	SECTION("a list leaving out the tuned channel a provider bouquet holds besides")
	{
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[\"" + w + "\",\"" + n + "\",\"" + k + "\"]}");
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::ChannelLockWouldBeLost);
		REQUIRE(names(got.error(), kOwnTuned));
		REQUIRE_FALSE(names(got.error(), kOwnWeb));
		requireOwnLocksUntouched(deps.channels);
	}
	SECTION("the empty list")
	{
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[]}");
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::ChannelLockWouldBeLost);
		REQUIRE(names(got.error(), kOwnTuned));
		REQUIRE(names(got.error(), kOwnWeb));
		requireOwnLocksUntouched(deps.channels);
	}
	SECTION("a list keeping both, the digits of one in capitals")
	{
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[\"10001AAAA0011\",\"" + w + "\"]}");
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		const coreapi::ChannelList &now = deps.channels.bouquet_members[1];
		REQUIRE(now.size() == 2);
		REQUIRE(now[0].id == kOwnTuned);
		REQUIRE(now[1].id == kOwnWeb);
	}
	SECTION("a channel named twice is kept once, as the route keeps it")
	{
		const std::string l = hexOf(kOwnTuned);
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[\"" + l + "\",\"" + l + "\",\"" + w + "\"]}");
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		REQUIRE(deps.channels.bouquet_members[1].size() == 2);
	}
	SECTION("more channels than the route takes is the route's to refuse")
	{
		std::string list = "[";
		for (int i = 1; i <= 4097; ++i)
			list += (i == 1 ? "\"" : ",\"") + hexOf((uint64_t) i) + "\"";
		list += "]";
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":" + list + "}");
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::TooManyChannels);
		requireOwnLocksUntouched(deps.channels);
	}
	SECTION("the radio half leaves the television channels where they are")
	{
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"radio\",\"channels\":[]}");
		INFO((got.ok() ? got.value() : got.error().message));
		REQUIRE(got.ok());
		REQUIRE(deps.channels.bouquet_members[1].size() == 4);
	}
	SECTION("a user bouquet that cannot be read")
	{
		deps.channels.member_status[5] = coreapi::Status::Busy;
		const coreapi::Result<std::string> got = tools.call(callerAt(AuthLevel::Write), "fill_it",
			"{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[]}");
		REQUIRE_FALSE(got.ok());
		REQUIRE(got.error().code == coreapi::ErrorCode::BouquetListUnavailable);
		requireOwnLocksUntouched(deps.channels);
	}
	SECTION("a call the route cannot read is refused with the route's code, Test locked or not")
	{
		/* Each list here would leave both channels out if it were read, so the rule's code
		   would show where the rule guessed at a mode or a list instead of leaving the call
		   to the route. */
		struct Call { const char *args; coreapi::ErrorCode code; };
		static const Call calls[] = {
			{ "{\"bouquet\":\"Test\",\"channels\":[]}", coreapi::ErrorCode::MissingParameter },
			{ "{\"bouquet\":\"Test\",\"mode\":\"TV\",\"channels\":[]}", coreapi::ErrorCode::BadEnum },
			{ "{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[\"xyz\"]}", coreapi::ErrorCode::BadInt },
			{ "{\"bouquet\":\"Test\",\"mode\":\"tv\",\"channels\":[\"\"]}", coreapi::ErrorCode::BadInt },
		};
		for (int locked = 0; locked < 2; ++locked)
		{
			deps.channels.bouquets[0].locked = locked != 0;
			for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
			{
				INFO(calls[i].args << (locked ? " locked" : ""));
				const coreapi::Result<std::string> got =
					tools.call(callerAt(AuthLevel::Write), "fill_it", calls[i].args);
				REQUIRE_FALSE(got.ok());
				// The lock of the bouquet stays the first thing a tool is told.
				REQUIRE(got.error().code == (locked ? coreapi::ErrorCode::BouquetLocked : calls[i].code));
				requireOwnLocksUntouched(deps.channels);
			}
		}
	}
}

TEST_CASE("a tool's bouquet change is refused while the box edits its bouquets, before the rule",
          "[mcp-routetools][editgate]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	lockedFirst(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);
	coreapi::editgate::BoxEdit edit;
	REQUIRE(edit.take());

	// The rule would refuse Erstes as locked; the box's edit is said first.
	const coreapi::Result<std::string> removed =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	REQUIRE_FALSE(removed.ok());
	REQUIRE(removed.error().code == coreapi::ErrorCode::BouquetsEditedAtBox);
	REQUIRE(tools.hint("delete_it", coreapi::ErrorCode::BouquetsEditedAtBox).find("editing or reloading") !=
	        std::string::npos);
	const coreapi::Result<std::string> hidden =
		tools.call(callerAt(AuthLevel::Write), "hide_it", "{\"bouquet\":\"Zweites\",\"on\":true}");
	REQUIRE_FALSE(hidden.ok());
	REQUIRE(hidden.error().code == coreapi::ErrorCode::BouquetsEditedAtBox);
	REQUIRE(deps.channels.bouquet_writes == 0u);
	REQUIRE(deps.channels.saves == 0u);
	REQUIRE(deps.channels.settles == 0u);

	// With the box out of it the rule speaks again, and a refusal of the rule's own
	// sent nothing, so nothing is waited for.
	edit.giveBack();
	const coreapi::Result<std::string> again =
		tools.call(callerAt(AuthLevel::Write), "delete_it", "{\"bouquet\":\"Erstes\"}");
	REQUIRE_FALSE(again.ok());
	REQUIRE(again.error().code == coreapi::ErrorCode::BouquetLocked);
	REQUIRE(deps.channels.settles == 0u);
}

TEST_CASE("a tool's bouquet change waits for the daemon once, after the rule's lock", "[mcp-routetools][editgate]")
{
	InstalledDependencies deps;
	ParentalSettings parental;
	lockedFirst(deps.channels);
	const RouteTable marked = { channelsTable.tag, channelsTable.endpoints, channelsTable.count, kLockMarks,
	                            sizeof(kLockMarks) / sizeof(kLockMarks[0]) };
	const RouteTable *const tables[] = { &marked };
	mcp::RouteTools tools(tables, 1, kNoComposed);

	// Its own wait seen through: nothing more to wait for.
	REQUIRE(tools.call(callerAt(AuthLevel::Write), "hide_it", "{\"bouquet\":\"Zweites\",\"on\":true}").ok());
	REQUIRE(deps.channels.settles == 0u);

	// Its own wait not answered: one wait for the whole call, the rule's and the route's
	// writes nested in it.
	deps.channels.await_status = coreapi::Status::Internal;
	(void) tools.call(callerAt(AuthLevel::Write), "hide_it", "{\"bouquet\":\"Zweites\",\"on\":false}");
	REQUIRE(deps.channels.settles == 1u);
}
