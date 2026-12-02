/*
 * test_mcp_airoutes.cpp - the routes that manage the access of AI clients
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Every case loads an access file of a directory of its own the way the
 * program does and drives the shipped routes under /api/v1/ai through the
 * router, or through the bridge where what lets a request in is the subject.
 * What a route did is read back from the store and out of that file.
 */

#include "support/catch.hpp"

#include <config.h>

#include "support/answers.h"
#include "support/fakes.h"
#include "support/shape.h"

#include "httpd/auth.h"
#include "httpd/authority.h"
#include "httpd/credentials.h"
#include "httpd/endpoint.h"
#include "httpd/http.h"
#include "httpd/login_bridge.h"
#include "httpd/nhttpd_bridge.h"
#include "httpd/router.h"
#include "httpd/schema.h"
#include "httpd/server_control.h"
#include "httpd/webconfig.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/endpoint.h"
#include "httpd/mcp/mcpfakes.h"
#include "httpd/mcp/tokens.h"
#include "httpd/mcp/toolgroups.h"
#include "httpd/mcp/toolguard.h"

#include "coreapi/base/accessfiles.h"
#include "coreapi/base/settingswrites.h"

#include "yhook.h"

#include "jsoncpp/json/json.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace
{

// The members a client of these routes reads, one list per shape.
const char kSettingsMembers[] =
	"enabled public_url trusted_proxies allow_lan mcp_url tunnel_paths port default_password totp";
const char kClientMembers[] = "id name kind scopes groups redirect_host loopback_only created last_used";
const char kCreatedMembers[] = "id name kind scopes groups token created";
const char kGuideMembers[] = "id needs url command ready";
const char kTunnelMembers[] = "id file snippet warnings ready";
const char kGroupMembers[] = "key tools least default approx_tokens";
const char kAllowlistsMembers[] = "revision saved plugins sections";
const char kAllowedPluginMembers[] = "id title hidden installed allowed never";
const char kAllowedSectionMembers[] = "name label allowed never writable";

// An id of the form the store draws, which no client of a case has.
const char kNobody[] = "0123456789abcdef";

void writeText(const std::string &path, const std::string &text)
{
	std::ofstream f(path.c_str(), std::ios::out | std::ios::trunc);
	REQUIRE(f.good());
	f << text;
}

std::string textOf(const std::string &path)
{
	std::ifstream f(path.c_str());
	std::ostringstream out;
	out << f.rdbuf();
	return out.str();
}

std::set<std::string> named(const std::string &list)
{
	std::set<std::string> out;
	std::istringstream in(list);
	std::string w;
	while (in >> w)
		out.insert(w);
	return out;
}

std::set<std::string> membersOf(const ::Json::Value &v)
{
	const ::Json::Value::Members m = v.getMemberNames();
	return std::set<std::string>(m.begin(), m.end());
}

std::set<std::string> fieldsOf(const httpd::Schema &s)
{
	std::set<std::string> out;
	for (size_t i = 0; i < s.count; ++i)
		out.insert(s.fields[i].name);
	return out;
}

const httpd::Schema *nestedOf(const httpd::Schema &s, const char *member)
{
	for (size_t i = 0; i < s.count; ++i)
	{
		if (std::strcmp(s.fields[i].name, member) == 0)
			return s.fields[i].nested;
	}
	return NULL;
}

// The words of a list of text, in order and with one space between two.
std::string words(const ::Json::Value &list)
{
	std::string out;
	for (::Json::ArrayIndex i = 0; i < list.size(); ++i)
		out += (i == 0 ? "" : " ") + list[i].asString();
	return out;
}

size_t countOf(const std::string &hay, const std::string &needle)
{
	size_t n = 0;
	for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + needle.size()))
		++n;
	return n;
}

const httpd::Endpoint *route(httpd::Method m, const char *path)
{
	size_t tables = 0;
	const httpd::RouteTable *const *t = httpd::allRoutes(&tables);
	for (size_t i = 0; i < tables; ++i)
	{
		for (size_t j = 0; j < t[i]->count; ++j)
		{
			if (t[i]->endpoints[j].method == m && std::strcmp(t[i]->endpoints[j].path, path) == 0)
				return &t[i]->endpoints[j];
		}
	}
	return NULL;
}

const httpd::RouteTable *aiRoutes()
{
	size_t tables = 0;
	const httpd::RouteTable *const *t = httpd::allRoutes(&tables);
	for (size_t i = 0; i < tables; ++i)
	{
		if (std::strcmp(t[i]->tag, "ai") == 0)
			return t[i];
	}
	return NULL;
}

struct Answer
{
	int           code;
	std::string   body;
	::Json::Value doc;

	Answer() : code(0) {}

	// The code of a refusal as the problem document names it, empty for an answer that is none.
	std::string refusal() const
	{
		const std::string type = doc.isObject() ? doc["type"].asString() : std::string();
		return type.compare(0, 8, "/errors/") == 0 ? type.substr(8) : std::string();
	}
};

// At the level every route here declares, from an address of the home network.
Answer ask(httpd::Method m, const std::string &path, const std::string &body = std::string(),
           const std::string &host = std::string())
{
	const httpd::Response r = httpd::dispatch(m, path, std::string(), body, "198.51.100.7",
	                                          httpd::AuthLevel::System, std::string(), std::string(), host);
	Answer a;
	a.code = r.code;
	a.body = r.body;
	if (!r.body.empty())
	{
		::Json::Reader reader;
		REQUIRE(reader.parse(r.body, a.doc));
	}
	return a;
}

// The clients the guides are for, in their order.
const char *const kGuideIds[] = { "claude-code", "codex", "agy" };
const size_t kGuides = sizeof(kGuideIds) / sizeof(kGuideIds[0]);

// The command each guide gives for an address of /mcp, in the order of kGuideIds.
std::vector<std::string> commandsFor(const std::string &url)
{
	std::vector<std::string> out;
	// the shell stops at an unset or empty variable, before the client keeps a header without a token
	const std::string header = "\"Authorization: Bearer ${NEUTRINO_MCP_TOKEN:?set NEUTRINO_MCP_TOKEN first}\"";
	out.push_back("claude mcp add --transport http neutrino \"" + url + "\" --header " + header);
	out.push_back("codex mcp add neutrino --url \"" + url + "\" --bearer-token-env-var NEUTRINO_MCP_TOKEN");
	out.push_back("agy mcp add --header " + header + " neutrino \"" + url + "\"");
	return out;
}

/* Every guide of an answer, each for the address url with its own command, and ready as
   given; the variable the commands take the token from, and no placeholder YOUR-TOKEN that a
   person would replace by the token on a command line. */
void checkGuides(const Answer &a, const std::string &url, bool ready)
{
	CHECK(a.doc["token_variable"] == "NEUTRINO_MCP_TOKEN");
	CHECK(a.body.find("YOUR-TOKEN") == std::string::npos);
	REQUIRE(a.doc["clients"].size() == kGuides);
	const std::vector<std::string> commands = commandsFor(url);
	for (size_t i = 0; i < kGuides; ++i)
	{
		INFO("the guide for " << kGuideIds[i]);
		const ::Json::Value &c = a.doc["clients"][(::Json::ArrayIndex) i];
		CHECK(c["id"] == kGuideIds[i]);
		CHECK(membersOf(c) == named(kGuideMembers));
		CHECK(c["needs"] == "token");
		CHECK(c["url"] == url);
		CHECK(c["command"] == commands[i]);
		CHECK(c["ready"] == ready);
	}
}

// ready as every guide of an answer says it
void checkReady(const Answer &a, bool ready)
{
	REQUIRE(a.doc["clients"].size() == kGuides);
	for (size_t i = 0; i < kGuides; ++i)
	{
		INFO("the guide for " << kGuideIds[i]);
		CHECK(a.doc["clients"][(::Json::ArrayIndex) i]["ready"] == ready);
	}
}

Answer made(const std::string &body)
{
	const Answer a = ask(httpd::Post, "/api/v1/ai/clients", body);
	INFO(a.body);
	REQUIRE(a.code == 201);
	return a;
}

// The groups a token is answered with at /mcp, and ~0 for a token that does not count.
unsigned groupsOf(const std::string &token)
{
	const coreapi::Result<httpd::mcp::Caller> who =
		httpd::mcp::verifyHomeToken(token, httpd::Origin::Lan, std::string());
	return who.ok() ? who.value().groups : ~0u;
}

/* The access file of a directory of the case's own, loaded as the program loads it, under
   the routes the server ships. What the access module holds is forgotten on the way in and
   on the way out, and so is every seam a case set. */
struct AiBox
{
	std::string dir;
	std::string path;

	explicit AiBox(const std::string &text = "username=owner\n")
	{
		httpd::setRoutesForTest(NULL);
		httpd::mcp::forgetAccessForTest();
		char where[] = "/tmp/test_mcp_airoutes_XXXXXX";
		REQUIRE(::mkdtemp(where) != NULL);
		dir = where;
		path = dir + "/nhttpd-access.conf";
		writeText(path, text);
		REQUIRE(httpd::load(path));
	}

	~AiBox()
	{
		coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
		httpd::setNameSourcesForTest("", "");
		httpd::setBoundPortFromBridge(0);
		httpd::setConfigForTest(httpd::defaultWebConfig());
		httpd::mcp::forgetAccessForTest();
		httpd::forgetApiTokens();
		httpd::setRoutesForTest(NULL);
		::unlink(httpd::workingFile(path).c_str());
		::unlink(path.c_str());
		::rmdir(dir.c_str());
	}

private:
	AiBox(const AiBox &);
	AiBox &operator=(const AiBox &);
};

// Thaws what it froze however a case ends; frozen for false is nothing.
struct Frozen
{
	explicit Frozen(bool frozen = true) : frozen_(frozen)
	{
		if (frozen_)
			coreapi::SettingsWrite::freeze();
	}
	~Frozen()
	{
		if (frozen_)
			coreapi::SettingsWrite::thaw();
	}

	const bool frozen_;
};

// The digest the file keeps for the client of this id: the last field of its entry.
std::string digestInFile(const std::string &path, const std::string &id)
{
	const std::string text = textOf(path);
	const size_t at = text.find(id + ";");
	REQUIRE(at != std::string::npos);
	const size_t end = text.find_first_of(",\n", at);
	const std::string entry = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
	return entry.substr(entry.rfind(';') + 1);
}

/* A request as nhttpd hands it to the bridge, from an address outside every network that
   reads without a credential, so what it presents is all that lets it in. */
struct Hooked
{
	CyhookHandler hh;

	Hooked(THttp_Method method, const std::string &target, const std::string &body = std::string())
	{
		CStringList params, url, headers, config;
		url["target"] = target;
		url["url"] = target;
		url["clientaddr"] = "203.0.113.9";
		headers["Host"] = "192.0.2.20";
		hh.session_init(params, url, headers, config, method, false);
		hh.RawBody = body;
	}
};

struct Bridged
{
	CApiBridge bridge;

	Bridged()
	{
		CyhookHandler::clearApiPrefixes();
		CApiBridge::registerPrefixes();
	}
	~Bridged()
	{
		CyhookHandler::clearApiPrefixes();
		httpd::setPasswordOwed(NULL);
	}

	int send(Hooked &h)
	{
		REQUIRE(bridge.Hook_SendResponse(&h.hh) == HANDLED_READY);
		return (int) h.hh.httpStatus;
	}
};

} // namespace

TEST_CASE("the routes under /api/v1/ai answer the shapes their clients read, member for member", "[mcp][airoutes]")
{
	AiBox box;
	const httpd::RouteTable *ai = aiRoutes();
	REQUIRE(ai != NULL);
	CHECK(ai->count == 11u);
	CHECK(ai->tool_count == 0u);
	for (size_t i = 0; i < ai->count; ++i)
	{
		INFO(httpd::methodName(ai->endpoints[i].method) << " " << ai->endpoints[i].path);
		CHECK(ai->endpoints[i].auth == httpd::AuthLevel::System);
		CHECK(std::strncmp(ai->endpoints[i].path, "/api/v1/ai/", 11) == 0);
	}

	struct Shape
	{
		httpd::Method method;
		const char   *path;
		const char   *schema;
		const char   *members;
		unsigned      answers;
	};
	const Shape shapes[] = {
		{ httpd::Get,   "/api/v1/ai/settings",     "ai-settings",        kSettingsMembers, httpd::Answers200 },
		{ httpd::Put,   "/api/v1/ai/settings",     "ai-settings-change", "ai restarting", httpd::Answers200 },
		{ httpd::Get,   "/api/v1/ai/guides",       "ai-guides",          "mcp_url lan_mcp_url paths tunnels token_variable clients",
		  httpd::Answers200 },
		{ httpd::Get,   "/api/v1/ai/clients",      "ai-client-list",     "clients", httpd::Answers200 },
		{ httpd::Post,  "/api/v1/ai/clients",      "ai-client-created",  kCreatedMembers, httpd::Answers201 },
		{ httpd::Patch, "/api/v1/ai/clients/{id}", "ai-client",          kClientMembers, httpd::Answers200 },
		{ httpd::Get,   "/api/v1/ai/groups",       "ai-group-list",      "groups", httpd::Answers200 },
		{ httpd::Get,   "/api/v1/ai/allowlists",   "ai-allowlists",      kAllowlistsMembers, httpd::Answers200 },
		{ httpd::Put,   "/api/v1/ai/allowlists",   "ai-allowlists",      kAllowlistsMembers, httpd::Answers200 },
		{ httpd::Delete, "/api/v1/ai/allowlists/{kind}/{name}", "ai-allowlists", kAllowlistsMembers,
		  httpd::Answers200 },
	};
	for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); ++i)
	{
		INFO(httpd::methodName(shapes[i].method) << " " << shapes[i].path);
		const httpd::Endpoint *ep = route(shapes[i].method, shapes[i].path);
		REQUIRE(ep != NULL);
		REQUIRE(ep->schema != NULL);
		CHECK(std::string(ep->schema->name) == shapes[i].schema);
		CHECK(fieldsOf(*ep->schema) == named(shapes[i].members));
		CHECK(ep->answers == shapes[i].answers);
	}
	const httpd::Endpoint *revoke = route(httpd::Delete, "/api/v1/ai/clients/{id}");
	REQUIRE(revoke != NULL);
	CHECK(revoke->schema == NULL);
	CHECK(revoke->answers == (unsigned) httpd::Answers204);

	// the shapes inside them, the tunnel guide among them, which no answer here fills
	struct Inner
	{
		const char *path;
		httpd::Method method;
		const char *member;
		const char *schema;
		const char *members;
	};
	const Inner inner[] = {
		{ "/api/v1/ai/settings", httpd::Put, "ai",      "ai-settings",     kSettingsMembers },
		{ "/api/v1/ai/guides",   httpd::Get, "clients", "ai-client-guide", kGuideMembers },
		{ "/api/v1/ai/guides",   httpd::Get, "tunnels", "ai-tunnel-guide", kTunnelMembers },
		{ "/api/v1/ai/clients",  httpd::Get, "clients", "ai-client",       kClientMembers },
		{ "/api/v1/ai/groups",   httpd::Get, "groups",  "ai-group",        kGroupMembers },
		{ "/api/v1/ai/allowlists", httpd::Get, "plugins",  "ai-allowed-plugin",  kAllowedPluginMembers },
		{ "/api/v1/ai/allowlists", httpd::Get, "sections", "ai-allowed-section", kAllowedSectionMembers },
	};
	for (size_t i = 0; i < sizeof(inner) / sizeof(inner[0]); ++i)
	{
		INFO(inner[i].path << " " << inner[i].member);
		const httpd::Endpoint *ep = route(inner[i].method, inner[i].path);
		REQUIRE(ep != NULL);
		const httpd::Schema *s = nestedOf(*ep->schema, inner[i].member);
		REQUIRE(s != NULL);
		CHECK(std::string(s->name) == inner[i].schema);
		CHECK(fieldsOf(*s) == named(inner[i].members));
	}
	// and the settings a section lists as writable once it is open
	const httpd::Schema *section = nestedOf(*route(httpd::Get, "/api/v1/ai/allowlists")->schema, "sections");
	REQUIRE(section != NULL);
	const httpd::Schema *row = nestedOf(*section, "writable");
	REQUIRE(row != NULL);
	CHECK(std::string(row->name) == "ai-writable-setting");
	CHECK(fieldsOf(*row) == named("key label"));
}

TEST_CASE("the settings answer the two switches and say there is no way in from outside the home network", "[mcp][airoutes]")
{
	AiBox box;
	httpd::setBoundPortFromBridge(31999);

	const Answer a = ask(httpd::Get, "/api/v1/ai/settings");
	REQUIRE(a.code == 200);
	checkShape(a.doc, *route(httpd::Get, "/api/v1/ai/settings")->schema, "GET /api/v1/ai/settings");
	CHECK(membersOf(a.doc) == named(kSettingsMembers));
	// off on a box nobody switched it on at, the home network let in once it is
	CHECK(a.doc["enabled"] == false);
	CHECK(a.doc["allow_lan"] == true);
	CHECK(a.doc["port"].asUInt() == 31999u);
	CHECK(a.doc["default_password"] == false);
	CHECK(a.doc["public_url"] == "");
	CHECK(a.doc["trusted_proxies"] == "");
	CHECK(a.doc["mcp_url"] == "");
	REQUIRE(a.doc["tunnel_paths"].isArray());
	CHECK(a.doc["tunnel_paths"].size() == 0u);
	CHECK(a.doc["totp"] == false);
}

TEST_CASE("the settings say so while the box still opens to the first password it set for itself", "[mcp][airoutes]")
{
	const std::string first = httpd::drawFirstPassword();
	REQUIRE_FALSE(first.empty());
	AiBox box("username=owner\npassword_hash=" + httpd::hashSecret(first, 2000) + "\nfirst_password=" + first + "\n");
	REQUIRE(login_bridge::passwordOwed());

	const Answer a = ask(httpd::Get, "/api/v1/ai/settings");
	REQUIRE(a.code == 200);
	CHECK(a.doc["default_password"] == true);
	CHECK(a.body.find(first) == std::string::npos);
}

TEST_CASE("a change of the switches is in the file and in effect at once, and restarts nothing", "[mcp][airoutes]")
{
	AiBox box;

	Answer a = ask(httpd::Put, "/api/v1/ai/settings", "{\"enabled\":true}");
	REQUIRE(a.code == 200);
	checkShape(a.doc, *route(httpd::Put, "/api/v1/ai/settings")->schema, "PUT /api/v1/ai/settings");
	CHECK(a.doc["restarting"] == false);
	CHECK(a.doc["ai"]["enabled"] == true);
	CHECK(a.doc["ai"]["allow_lan"] == true);
	CHECK(httpd::mcp::accessOn());
	CHECK(textOf(box.path).find("mcp_enabled=true\n") != std::string::npos);

	// a page that sends back every member it read is answered as for the switches alone
	a = ask(httpd::Put, "/api/v1/ai/settings",
	        "{\"enabled\":true,\"allow_lan\":false,\"public_url\":\"\",\"trusted_proxies\":\"\"}");
	REQUIRE(a.code == 200);
	CHECK(a.doc["ai"]["enabled"] == true);
	CHECK(a.doc["ai"]["allow_lan"] == false);
	CHECK(a.doc["restarting"] == false);
	CHECK_FALSE(httpd::mcp::accessOn());
	CHECK(textOf(box.path).find("mcp_allow_lan=false\n") != std::string::npos);
	CHECK(ask(httpd::Get, "/api/v1/ai/settings").doc["allow_lan"] == false);

	// the two addresses alone, empty, change nothing and write nothing
	const std::string before = textOf(box.path);
	a = ask(httpd::Put, "/api/v1/ai/settings", "{\"public_url\":\"\",\"trusted_proxies\":\"\"}");
	REQUIRE(a.code == 200);
	CHECK(a.doc["ai"]["allow_lan"] == false);
	CHECK(textOf(box.path) == before);

	// and the body the document offers is taken
	REQUIRE(sendBodyExample("PUT", "/api/v1/ai/settings", std::map<std::string, std::string>()) == 200);
	CHECK(httpd::mcp::accessOn());
}

TEST_CASE("a public address and proxies are refused: AI clients reach this box from the home network only", "[mcp][airoutes]")
{
	AiBox box;
	const std::string before = textOf(box.path);

	Answer a = ask(httpd::Put, "/api/v1/ai/settings", "{\"enabled\":true,\"public_url\":\"https://tv.example.org\"}");
	CHECK(a.code == 400);
	CHECK(a.refusal() == "ai-public-url-refused");
	CHECK(a.doc["detail"].asString().find("home network only") != std::string::npos);

	a = ask(httpd::Put, "/api/v1/ai/settings", "{\"allow_lan\":true,\"trusted_proxies\":\"192.0.2.5/32\"}");
	CHECK(a.code == 400);
	CHECK(a.refusal() == "ai-trusted-proxies-refused");
	CHECK(a.doc["detail"].asString().find("home network only") != std::string::npos);

	a = ask(httpd::Put, "/api/v1/ai/settings", "{}");
	CHECK(a.code == 400);
	CHECK(a.refusal() == "missing-parameter");

	// nothing a refused request named was written or put in effect
	CHECK(textOf(box.path) == before);
	CHECK_FALSE(httpd::mcp::accessSwitches().enabled);
}

TEST_CASE("a client's token is in the answer that makes it and in no other", "[mcp][airoutes]")
{
	AiBox box;
	httpd::mcp::setTokenClocksForTest(1764288000);

	const Answer first = made("{\"name\":\"Living room\",\"scopes\":\"read write\"}");
	checkShape(first.doc, *route(httpd::Post, "/api/v1/ai/clients")->schema, "POST /api/v1/ai/clients");
	CHECK(membersOf(first.doc) == named(kCreatedMembers));
	const std::string token = first.doc["token"].asString();
	const std::string id = first.doc["id"].asString();
	REQUIRE(token.size() == 68u);
	REQUIRE(token.compare(0, 4, "mcp_") == 0);
	CHECK(id.size() == 16u);
	CHECK(first.doc["name"] == "Living room");
	CHECK(first.doc["kind"] == "static");
	CHECK(words(first.doc["scopes"]) == "read write");
	CHECK(first.doc["created"].asLargestInt() == 1764288000);
	CHECK(countOf(first.body, token) == 1u);

	// it counts at /mcp, and the list says when it was used
	httpd::mcp::setTokenClocksForTest(1764288100);
	REQUIRE(groupsOf(token) == httpd::mcp::kDefaultGroups);

	const Answer list = ask(httpd::Get, "/api/v1/ai/clients");
	REQUIRE(list.code == 200);
	checkShape(list.doc, *route(httpd::Get, "/api/v1/ai/clients")->schema, "GET /api/v1/ai/clients");
	REQUIRE(list.doc["clients"].size() == 1u);
	const ::Json::Value &c = list.doc["clients"][0];
	CHECK(membersOf(c) == named(kClientMembers));
	CHECK(c["id"] == id);
	CHECK(c["name"] == "Living room");
	CHECK(c["kind"] == "static");
	CHECK(words(c["scopes"]) == "read write");
	CHECK(words(c["groups"]) == "programme status");
	CHECK(c["redirect_host"] == "");
	CHECK(c["loopback_only"] == false);
	CHECK(c["created"].asLargestInt() == 1764288000);
	CHECK(c["last_used"].asLargestInt() == 1764288100);

	const Answer regrouped = ask(httpd::Patch, "/api/v1/ai/clients/" + id, "{\"groups\":\"timers\"}");
	REQUIRE(regrouped.code == 200);
	const Answer second = made("{\"name\":\"Kitchen\",\"scopes\":\"read\"}");

	/* Neither the token, nor its part after mcp_, nor what finds it again: the prefix the
	   store looks it up by and the digest the file keeps. */
	const std::string prefix = token.substr(4, 8);
	const std::string digest = digestInFile(box.path, id);
	REQUIRE(digest.size() == 64u);
	CHECK(textOf(box.path).find(token.substr(4)) == std::string::npos);
	const std::string later[] = {
		list.body, regrouped.body, second.body,
		ask(httpd::Get, "/api/v1/ai/clients").body,
		ask(httpd::Get, "/api/v1/ai/settings").body,
		ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20").body,
		ask(httpd::Get, "/api/v1/ai/groups").body,
		ask(httpd::Delete, "/api/v1/ai/clients/" + id).body,
	};
	for (size_t i = 0; i < sizeof(later) / sizeof(later[0]); ++i)
	{
		INFO("answer " << i);
		CHECK(later[i].find(token.substr(4)) == std::string::npos);
		CHECK(later[i].find(prefix) == std::string::npos);
		CHECK(later[i].find(digest) == std::string::npos);
	}
	CHECK(first.body.find(digest) == std::string::npos);
}

TEST_CASE("groups left out are the two that only read, empty are none, and one this build offers no tool in is refused", "[mcp][airoutes]")
{
	AiBox box;

	Answer a = made("{\"name\":\"defaults\",\"scopes\":\"read\"}");
	CHECK(words(a.doc["groups"]) == "programme status");
	CHECK(groupsOf(a.doc["token"].asString()) == (httpd::mcp::GroupProgramme | httpd::mcp::GroupStatus));

	a = made("{\"name\":\"none\",\"scopes\":\"read\",\"groups\":\"\"}");
	REQUIRE(a.doc["groups"].isArray());
	CHECK(a.doc["groups"].size() == 0u);
	CHECK(groupsOf(a.doc["token"].asString()) == 0u);

	a = made("{\"name\":\"two\",\"scopes\":\"read write\",\"groups\":\"removals timers\"}");
	CHECK(words(a.doc["groups"]) == "timers removals");
	CHECK(groupsOf(a.doc["token"].asString()) == (httpd::mcp::GroupTimers | httpd::mcp::GroupRemovals));

	const size_t before = httpd::mcp::listClients().size();
	a = ask(httpd::Post, "/api/v1/ai/clients", "{\"name\":\"bogus\",\"scopes\":\"read\",\"groups\":\"programme everything\"}");
	CHECK(a.code == 400);
	CHECK(a.refusal() == "unknown-group");

	// every key of the table is taken where this build offers a tool in its group, and only there
	const std::vector<httpd::mcp::ToolDef> tools = httpd::mcp::boxTools().list();
	REQUIRE_FALSE(tools.empty());
	size_t count = 0;
	const httpd::mcp::ToolGroup *table = httpd::mcp::toolGroups(&count);
	size_t taken = 0;
	for (size_t g = 0; g < count; ++g)
	{
		INFO(table[g].key);
		bool offered = false;
		for (size_t t = 0; t < tools.size(); ++t)
			offered = offered || tools[t].group == table[g].bit;
		a = ask(httpd::Post, "/api/v1/ai/clients",
		        std::string("{\"name\":\"one group\",\"scopes\":\"read\",\"groups\":\"") + table[g].key + "\"}");
		if (offered)
		{
			CHECK(a.code == 201);
			CHECK(words(a.doc["groups"]) == table[g].key);
			++taken;
		}
		else
		{
			CHECK(a.code == 400);
			CHECK(a.refusal() == "unknown-group");
		}
	}
	CHECK(httpd::mcp::listClients().size() == before + taken);
}

TEST_CASE("the 33rd client is refused and nothing of it is written", "[mcp][airoutes]")
{
	AiBox box;
	for (size_t i = 0; i < httpd::mcp::kMaxClients; ++i)
	{
		char body[96];
		std::snprintf(body, sizeof(body), "{\"name\":\"client %u\",\"scopes\":\"read\"}", (unsigned) i);
		made(body);
	}
	const std::string before = textOf(box.path);

	const Answer a = ask(httpd::Post, "/api/v1/ai/clients", "{\"name\":\"one too many\",\"scopes\":\"read\"}");
	CHECK(a.code == 409);
	CHECK(a.refusal() == "no-room-for-a-result");
	CHECK(a.body.find("mcp_") == std::string::npos);
	CHECK(textOf(box.path) == before);
	CHECK(httpd::mcp::listClients().size() == httpd::mcp::kMaxClients);
}

TEST_CASE("a revoked token stops counting, and an id no client has is not found", "[mcp][airoutes]")
{
	AiBox box;
	const Answer a = made("{\"name\":\"kitchen\",\"scopes\":\"read\"}");
	const std::string id = a.doc["id"].asString();
	const std::string token = a.doc["token"].asString();

	Answer gone = ask(httpd::Delete, std::string("/api/v1/ai/clients/") + kNobody);
	CHECK(gone.code == 404);
	CHECK(gone.refusal() == "no-such-name");
	CHECK(httpd::mcp::listClients().size() == 1u);

	const Answer done = ask(httpd::Delete, "/api/v1/ai/clients/" + id);
	CHECK(done.code == 204);
	CHECK(done.body.empty());
	CHECK(httpd::mcp::listClients().empty());
	CHECK(groupsOf(token) == ~0u);
	CHECK(textOf(box.path).find(id) == std::string::npos);
	CHECK(ask(httpd::Get, "/api/v1/ai/clients").doc["clients"].size() == 0u);

	gone = ask(httpd::Delete, "/api/v1/ai/clients/" + id);
	CHECK(gone.code == 404);
	CHECK(gone.refusal() == "no-such-name");
}

TEST_CASE("a client's groups change on its next request, empty takes them all, and a body naming none is refused", "[mcp][airoutes]")
{
	AiBox box;
	const Answer a = made("{\"name\":\"Claude Code\",\"scopes\":\"read write\"}");
	const std::string id = a.doc["id"].asString();
	const std::string token = a.doc["token"].asString();
	const std::string path = "/api/v1/ai/clients/" + id;

	Answer r = ask(httpd::Patch, path, "{\"groups\":\"recordings timers\"}");
	REQUIRE(r.code == 200);
	checkShape(r.doc, *route(httpd::Patch, "/api/v1/ai/clients/{id}")->schema, "PATCH /api/v1/ai/clients/{id}");
	CHECK(membersOf(r.doc) == named(kClientMembers));
	CHECK(r.doc["id"] == id);
	CHECK(words(r.doc["groups"]) == "timers recordings");
	CHECK(groupsOf(token) == (httpd::mcp::GroupTimers | httpd::mcp::GroupRecordings));

	r = ask(httpd::Patch, path, "{\"groups\":\"\"}");
	REQUIRE(r.code == 200);
	CHECK(r.doc["groups"].size() == 0u);
	CHECK(groupsOf(token) == 0u);

	r = ask(httpd::Patch, path, "{}");
	CHECK(r.code == 400);
	CHECK(r.refusal() == "missing-parameter");
	r = ask(httpd::Patch, path, "{\"groups\":\"timers nonsense\"}");
	CHECK(r.code == 400);
	CHECK(r.refusal() == "unknown-group");
	CHECK(groupsOf(token) == 0u);
	r = ask(httpd::Patch, std::string("/api/v1/ai/clients/") + kNobody, "{\"groups\":\"timers\"}");
	CHECK(r.code == 404);
	CHECK(r.refusal() == "no-such-name");

	// the body the document offers is taken
	std::map<std::string, std::string> fills;
	fills["id"] = id;
	REQUIRE(sendBodyExample("PATCH", "/api/v1/ai/clients/{id}", fills) == 200);
	CHECK(groupsOf(token) == (httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers | httpd::mcp::GroupStatus));
}

TEST_CASE("a name or scopes the store would not keep are refused before a client is made", "[mcp][airoutes]")
{
	AiBox box;

	Answer a = ask(httpd::Post, "/api/v1/ai/clients", "{\"name\":\"tab\\there\",\"scopes\":\"read\"}");
	CHECK(a.code == 400);
	CHECK(a.refusal() == "bad-string");

	const char *const scopes[] = { "read admin", "offline_access", "   " };
	for (size_t i = 0; i < sizeof(scopes) / sizeof(scopes[0]); ++i)
	{
		INFO("scopes '" << scopes[i] << "'");
		a = ask(httpd::Post, "/api/v1/ai/clients",
		        std::string("{\"name\":\"scoped\",\"scopes\":\"") + scopes[i] + "\"}");
		CHECK(a.code == 400);
		CHECK(a.refusal() == "not-a-listed-value");
	}
	CHECK(httpd::mcp::listClients().empty());

	// and the body the document offers is taken
	REQUIRE(sendBodyExample("POST", "/api/v1/ai/clients", std::map<std::string, std::string>()) == 201);
	REQUIRE(httpd::mcp::listClients().size() == 1u);
	CHECK(httpd::mcp::listClients()[0].scopes == httpd::mcp::ScopeRead);
}

namespace
{

// A write of one of these routes, for the cases that send several alike.
struct Write
{
	httpd::Method method;
	std::string   path;
	const char   *body;
};

} // namespace

TEST_CASE("nothing is written while settings from an archive wait for the restart, nor where the file cannot be", "[mcp][airoutes]")
{
	AiBox box;
	const Answer a = made("{\"name\":\"Claude Code\",\"scopes\":\"read\"}");
	const std::string id = a.doc["id"].asString();
	const std::string token = a.doc["token"].asString();
	const std::string before = textOf(box.path);

	// what adds access waits for the file, so nothing of it is in effect either
	const Write writes[] = {
		{ httpd::Post,   "/api/v1/ai/clients",         "{\"name\":\"another\",\"scopes\":\"read\"}" },
		{ httpd::Patch,  "/api/v1/ai/clients/" + id,   "{\"groups\":\"programme status timers\"}" },
		{ httpd::Put,    "/api/v1/ai/settings",        "{\"enabled\":true}" },
	};
	const size_t n = sizeof(writes) / sizeof(writes[0]);
	{
		Frozen frozen;
		for (size_t i = 0; i < n; ++i)
		{
			INFO(httpd::methodName(writes[i].method) << " " << writes[i].path);
			const Answer r = ask(writes[i].method, writes[i].path, writes[i].body);
			CHECK(r.code == 409);
			CHECK(r.refusal() == "webserver-not-configured");
			CHECK(r.doc["detail"].asString().find("restart would") == std::string::npos);
		}
	}
	CHECK(textOf(box.path) == before);

	// the working file cannot be kept, as with a table of descriptors that is full
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	for (size_t i = 0; i < n; ++i)
	{
		INFO(httpd::methodName(writes[i].method) << " " << writes[i].path);
		const Answer r = ask(writes[i].method, writes[i].path, writes[i].body);
		CHECK(r.code == 500);
		CHECK(r.refusal() == "webserver-not-configured");
	}
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);

	CHECK(textOf(box.path) == before);
	CHECK(httpd::mcp::listClients().size() == 1u);
	CHECK(groupsOf(token) == httpd::mcp::kDefaultGroups);
	CHECK_FALSE(httpd::mcp::accessSwitches().enabled);
}

TEST_CASE("what takes access away is out of effect at once, also where the file is not written, and the refusal says a restart brings it back",
          "[mcp][airoutes]")
{
	AiBox box("username=owner\nmcp_enabled=true\n");
	const Answer a = made("{\"name\":\"Claude Code\",\"scopes\":\"read\"}");
	const Answer b = made("{\"name\":\"Home Assistant\",\"scopes\":\"read\"}");
	const std::string a_token = a.doc["token"].asString();
	const std::string b_token = b.doc["token"].asString();
	const std::string before = textOf(box.path);
	REQUIRE(httpd::mcp::accessSwitches().enabled);

	const Write writes[] = {
		{ httpd::Patch,  "/api/v1/ai/clients/" + a.doc["id"].asString(), "{\"groups\":\"timers\"}" },
		{ httpd::Delete, "/api/v1/ai/clients/" + b.doc["id"].asString(), "" },
		{ httpd::Put,    "/api/v1/ai/settings",                          "{\"enabled\":false}" },
	};
	const char *const says[] = {
		"a restart would give them back", "a restart would let it count again", "a restart would switch it on again"
	};
	const size_t n = sizeof(writes) / sizeof(writes[0]);
	for (int round = 0; round < 2; ++round)
	{
		const char *const why = (round == 0) ? "settings wait for the restart" : "the working file cannot be kept";
		INFO(why);
		{
			Frozen frozen(round == 0);
			if (round == 1)
				coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
			for (size_t i = 0; i < n; ++i)
			{
				INFO(httpd::methodName(writes[i].method) << " " << writes[i].path);
				const Answer r = ask(writes[i].method, writes[i].path, writes[i].body);
				CHECK(r.code == ((round == 0) ? 409 : 500));
				CHECK(r.refusal() == "webserver-not-configured");
				CHECK(r.doc["detail"].asString().find(says[i]) != std::string::npos);
			}
			coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
		}
		// gone from what is in effect, and only from there
		CHECK(groupsOf(a_token) == 0u);
		CHECK(groupsOf(b_token) == ~0u);
		CHECK_FALSE(httpd::mcp::accessSwitches().enabled);
		CHECK(ask(httpd::Get, "/api/v1/ai/clients").doc["clients"].size() == 1u);
		CHECK(textOf(box.path) == before);

		// a restart reads the file, which still names all of it
		REQUIRE(httpd::load(box.path));
		CHECK(groupsOf(a_token) == httpd::mcp::kDefaultGroups);
		CHECK(groupsOf(b_token) == httpd::mcp::kDefaultGroups);
		CHECK(httpd::mcp::accessSwitches().enabled);
	}
}

TEST_CASE("each change of the access is said with what it changed, by whom and from where, and no line carries a token",
          "[mcp][airoutes]")
{
	AiBox box;
	mcpfake::StderrLines said;
	REQUIRE(said.ok());

	const Answer a = made("{\"name\":\"Kitchen display\",\"scopes\":\"read write\"}");
	const std::string id = a.doc["id"].asString();
	const std::string token = a.doc["token"].asString();
	const std::string digest = digestInFile(box.path, id);
	const std::string client = "httpd: AI client " + id + " \"Kitchen display\" with the scopes read write";
	CHECK(said.count(client.c_str(), " made, offered programme status", "by a token of the API from 198.51.100.7") == 1u);

	REQUIRE(ask(httpd::Patch, "/api/v1/ai/clients/" + id, "{\"groups\":\"timers\"}").code == 200);
	CHECK(said.count(client.c_str(), " offered timers in place of programme status", "from 198.51.100.7") == 1u);
	// groups as they were change nothing, and nothing is said
	REQUIRE(ask(httpd::Patch, "/api/v1/ai/clients/" + id, "{\"groups\":\"timers\"}").code == 200);
	CHECK(said.count(client.c_str(), " in place of ") == 1u);

	REQUIRE(ask(httpd::Put, "/api/v1/ai/settings", "{\"enabled\":true}").code == 200);
	CHECK(said.count("httpd: the access of AI clients switched to enabled true, allow_lan true",
	                 "by a token of the API from 198.51.100.7") == 1u);
	REQUIRE(ask(httpd::Put, "/api/v1/ai/settings", "{\"enabled\":true}").code == 200);
	CHECK(said.count("the access of AI clients switched") == 1u);

	REQUIRE(ask(httpd::Delete, "/api/v1/ai/clients/" + id).code == 204);
	CHECK(said.count(client.c_str(), " revoked by a token of the API from 198.51.100.7") == 1u);
	CHECK(said.count(" revoked", "until a restart") == 0u);

	// a revocation the file refuses is in effect all the same, and said as such
	const Answer b = made("{\"name\":\"Home Assistant\",\"scopes\":\"read\"}");
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	CHECK(ask(httpd::Delete, "/api/v1/ai/clients/" + b.doc["id"].asString()).code == 500);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK(said.count(("httpd: AI client " + b.doc["id"].asString()).c_str(), " revoked",
	                 "in effect until a restart: the access file could not be written") == 1u);
	// and one that found no client says nothing
	CHECK(ask(httpd::Delete, std::string("/api/v1/ai/clients/") + kNobody).code == 404);
	CHECK(said.count(kNobody) == 0u);

	// never a token, nor what finds one again
	const std::string all = said.text();
	CHECK(all.find(token) == std::string::npos);
	CHECK(all.find(b.doc["token"].asString()) == std::string::npos);
	CHECK(all.find(digest) == std::string::npos);
}

TEST_CASE("the group list names the groups this build offers tools in, with what each costs a model", "[mcp][airoutes]")
{
	AiBox box;
	const Answer a = ask(httpd::Get, "/api/v1/ai/groups");
	REQUIRE(a.code == 200);
	checkShape(a.doc, *route(httpd::Get, "/api/v1/ai/groups")->schema, "GET /api/v1/ai/groups");

	const std::vector<httpd::mcp::ToolDef> tools = httpd::mcp::boxTools().list();
	REQUIRE_FALSE(tools.empty());
	size_t count = 0;
	const httpd::mcp::ToolGroup *table = httpd::mcp::toolGroups(&count);

	const ::Json::Value &groups = a.doc["groups"];
	size_t at = 0;
	size_t listed_tools = 0;
	std::string defaults;
	for (size_t g = 0; g < count; ++g)
	{
		INFO(table[g].key);
		std::string names;
		size_t bytes = 0;
		for (size_t t = 0; t < tools.size(); ++t)
		{
			if (tools[t].group != table[g].bit)
				continue;
			names += (names.empty() ? "" : " ") + tools[t].name;
			bytes += httpd::mcp::toolDefinitionBytes(tools[t]);
		}
		if (names.empty())
			continue;
		REQUIRE(at < groups.size());
		const ::Json::Value &one = groups[(::Json::ArrayIndex) at++];
		CHECK(membersOf(one) == named(kGroupMembers));
		CHECK(one["key"] == table[g].key);
		CHECK(words(one["tools"]) == names);
		listed_tools += one["tools"].size();
		const char *least = table[g].least == httpd::AuthLevel::System ? "system"
		                  : table[g].least == httpd::AuthLevel::Write ? "write" : "read";
		CHECK(one["least"] == least);
		CHECK(one["default"] == ((httpd::mcp::kDefaultGroups & table[g].bit) != 0));
		CHECK(one["approx_tokens"].asUInt() == bytes / 4);
		CHECK(one["approx_tokens"].asUInt() > 0u);
		if (one["default"].asBool())
			defaults += (defaults.empty() ? "" : " ") + one["key"].asString();
		if (one["key"] == "removals")
		{
			CHECK(one["least"] == "write");
			CHECK(one["default"] == false);
		}
	}
	CHECK(at == groups.size());
	CHECK(listed_tools == tools.size());
	CHECK(defaults == "programme status");
}

TEST_CASE("a build with the access for AI clients says so in its system info", "[mcp][airoutes]")
{
	/* Read off ENABLE_MCP where the answer is written, which comes out of config.h: a file
	   that missed it would answer false in this build, and the pages would hide the area. */
	AiBox box;
	FakeSystemSource src;
	InstalledSystemSource installed(&src);

	const Answer a = ask(httpd::Get, "/api/v1/system/info");
	REQUIRE(a.code == 200);
	REQUIRE(a.doc["ai_access"].isBool());
	CHECK(a.doc["ai_access"].asBool() == true);
}

TEST_CASE("a guide is not ready while the box owes a password of the owner's own", "[mcp][airoutes]")
{
	const std::string first = httpd::drawFirstPassword();
	REQUIRE_FALSE(first.empty());
	AiBox box("username=owner\npassword_hash=" + httpd::hashSecret(first, 2000) + "\nfirst_password=" + first + "\n");
	REQUIRE(login_bridge::passwordOwed());
	httpd::setNameSourcesForTest("box", box.dir + "/no-resolv.conf");

	// both switches on and the address named: what keeps /mcp shut is the password alone
	httpd::mcp::SwitchChange on;
	on.set_enabled = true;
	on.enabled = true;
	REQUIRE(httpd::mcp::changeAccessSwitches(on).ok());
	REQUIRE(httpd::mcp::accessOn());

	const Answer a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20:8080");
	REQUIRE(a.code == 200);
	CHECK(a.doc["lan_mcp_url"] == "http://192.0.2.20:8080/mcp");
	checkReady(a, false);
	CHECK(a.body.find(first) == std::string::npos);
}

TEST_CASE("a guide is not ready while the home network list takes nobody", "[mcp][airoutes]")
{
	// a lan_read named empty, as one whose value cannot be read, is the empty list
	AiBox box("username=owner\nlan_read=\n");
	REQUIRE(httpd::config().lan_read.empty());
	httpd::setNameSourcesForTest("box", box.dir + "/no-resolv.conf");

	// both switches on, the address named and no password owed: what keeps /mcp shut is the list alone
	httpd::mcp::SwitchChange on;
	on.set_enabled = true;
	on.enabled = true;
	REQUIRE(httpd::mcp::changeAccessSwitches(on).ok());
	REQUIRE(httpd::mcp::accessOn());
	REQUIRE_FALSE(login_bridge::passwordOwed());
	REQUIRE(httpd::config().lan_read.empty());

	Answer a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20:8080");
	REQUIRE(a.code == 200);
	CHECK(a.doc["lan_mcp_url"] == "http://192.0.2.20:8080/mcp");
	checkReady(a, false);

	// one network in the list, and the same guides are ready
	httpd::WebConfig c = httpd::config();
	httpd::NetPrefix net;
	REQUIRE(httpd::parsePrefix("192.0.2.0/24", &net));
	c.lan_read.push_back(net);
	httpd::setConfigForTest(c);
	a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20:8080");
	REQUIRE(a.code == 200);
	checkReady(a, true);
}

TEST_CASE("the guides give the address of /mcp in the home network and the commands that add the box", "[mcp][airoutes]")
{
	AiBox box;
	httpd::setNameSourcesForTest("box", box.dir + "/no-resolv.conf");

	Answer a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20:8080");
	REQUIRE(a.code == 200);
	checkShape(a.doc, *route(httpd::Get, "/api/v1/ai/guides")->schema, "GET /api/v1/ai/guides");
	CHECK(a.doc["mcp_url"] == "");
	CHECK(a.doc["lan_mcp_url"] == "http://192.0.2.20:8080/mcp");
	CHECK(a.doc["paths"].size() == 0u);
	CHECK(a.doc["tunnels"].size() == 0u);
	/* one guide per client whose owner can give it the box's token, each with its own command,
	   none with a token in it; switched off on a box nobody switched it on at */
	checkGuides(a, "http://192.0.2.20:8080/mcp", false);

	// ready while both switches are on, and not while the home network is not let in
	httpd::mcp::SwitchChange on;
	on.set_enabled = true;
	on.enabled = true;
	REQUIRE(httpd::mcp::changeAccessSwitches(on).ok());
	a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20:8080");
	checkReady(a, true);
	httpd::mcp::SwitchChange lan;
	lan.set_allow_lan = true;
	lan.allow_lan = false;
	REQUIRE(httpd::mcp::changeAccessSwitches(lan).ok());
	a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), "192.0.2.20:8080");
	checkReady(a, false);
	lan.allow_lan = true;
	REQUIRE(httpd::mcp::changeAccessSwitches(lan).ok());

	// every name and address the box goes by, in every command
	struct Named
	{
		const char *host;
		const char *url;
	};
	const Named names[] = {
		{ "192.0.2.20:8080",     "http://192.0.2.20:8080/mcp" },
		{ "[2001:db8::20]:8080", "http://[2001:db8::20]:8080/mcp" },
		{ "box:8080",            "http://box:8080/mcp" },
		{ "box.local",           "http://box.local/mcp" },
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
	{
		INFO("Host '" << names[i].host << "'");
		a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), names[i].host);
		REQUIRE(a.code == 200);
		CHECK(a.doc["lan_mcp_url"] == names[i].url);
		checkGuides(a, names[i].url, true);
	}

	/* No address where the request named none or one the box does not go by: what a caller
	   writes into Host never reaches a command a person pastes, whichever client it is for. */
	struct Unnamed
	{
		const char *host;
		const char *mark;
	};
	const Unnamed unnamed[] = {
		{ "",                            NULL },
		{ "tv.example.org:8080",         "tv.example.org" },
		{ "box\" --header \"X-Other: 1", "X-Other" },
		{ "box$(id)",                    "$(id)" },
		{ "192.0.2.20:8080 --scope user", "--scope" },
	};
	for (size_t i = 0; i < sizeof(unnamed) / sizeof(unnamed[0]); ++i)
	{
		INFO("Host '" << unnamed[i].host << "'");
		a = ask(httpd::Get, "/api/v1/ai/guides", std::string(), unnamed[i].host);
		REQUIRE(a.code == 200);
		CHECK(a.doc["lan_mcp_url"] == "");
		checkGuides(a, "http://BOX-ADDRESS/mcp", false);
		if (unnamed[i].mark != NULL)
			CHECK(a.body.find(unnamed[i].mark) == std::string::npos);
	}
}

TEST_CASE("a session reaches these routes and changes nothing here without its second token", "[mcp][airoutes][bridge]")
{
	AiBox box;
	Bridged b;
	const std::string session = httpd::openSessionForTest("owner");
	REQUIRE_FALSE(session.empty());
	const std::string cookie = std::string(httpd::sessionCookieName()) + "=" + session;

	Hooked read(M_GET, "/api/v1/ai/clients");
	read.hh.HeaderList["Cookie"] = cookie;
	CHECK(b.send(read) == 200);

	const char body[] = "{\"name\":\"by a page\",\"scopes\":\"read\"}";
	Hooked bare(M_POST, "/api/v1/ai/clients", body);
	bare.hh.HeaderList["Cookie"] = cookie;
	CHECK(b.send(bare) == 403);
	CHECK(bare.hh.yresult.find("not-permitted") != std::string::npos);
	CHECK(bare.hh.yresult.find("mcp_") == std::string::npos);
	CHECK(httpd::mcp::listClients().empty());

	Hooked put(M_PUT, "/api/v1/ai/settings", "{\"enabled\":true}");
	put.hh.HeaderList["Cookie"] = cookie;
	CHECK(b.send(put) == 403);
	CHECK_FALSE(httpd::mcp::accessSwitches().enabled);

	Hooked both(M_POST, "/api/v1/ai/clients", body);
	both.hh.HeaderList["Cookie"] = cookie;
	both.hh.HeaderList[httpd::csrfHeaderName()] = httpd::csrfFor(session);
	CHECK(b.send(both) == 201);
	CHECK(httpd::mcp::listClients().size() == 1u);
	REQUIRE(httpd::closeSession(session));
}

TEST_CASE("a bearer token of the system level reaches these routes, one of a lower level and a token of /mcp do not", "[mcp][airoutes][bridge]")
{
	AiBox box;
	Bridged b;
	const std::string system = "00112233445566778899aabbccddeeff";
	const std::string write = "ffeeddccbbaa99887766554433221100";
	REQUIRE(httpd::addApiToken(httpd::tokenLookupPrefix(system), httpd::hashSecret(system, 2000),
	                           httpd::AuthLevel::System));
	REQUIRE(httpd::addApiToken(httpd::tokenLookupPrefix(write), httpd::hashSecret(write, 2000),
	                           httpd::AuthLevel::Write));

	Hooked made_by_system(M_POST, "/api/v1/ai/clients", "{\"name\":\"by a script\",\"scopes\":\"read\"}");
	made_by_system.hh.HeaderList["Authorization"] = "Bearer " + system;
	REQUIRE(b.send(made_by_system) == 201);
	::Json::Value doc;
	::Json::Reader reader;
	REQUIRE(reader.parse(made_by_system.hh.yresult, doc));
	const std::string mcp_token = doc["token"].asString();
	REQUIRE(mcp_token.compare(0, 4, "mcp_") == 0);

	const char *const reads[] = { "/api/v1/ai/settings", "/api/v1/ai/guides", "/api/v1/ai/clients",
	                              "/api/v1/ai/groups" };
	for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); ++i)
	{
		INFO(reads[i]);
		Hooked by_system(M_GET, reads[i]);
		by_system.hh.HeaderList["Authorization"] = "Bearer " + system;
		CHECK(b.send(by_system) == 200);

		Hooked by_write(M_GET, reads[i]);
		by_write.hh.HeaderList["Authorization"] = "Bearer " + write;
		CHECK(b.send(by_write) == 403);

		// a token of /mcp is worth nothing under /api/v1
		Hooked by_mcp(M_GET, reads[i]);
		by_mcp.hh.HeaderList["Authorization"] = "Bearer " + mcp_token;
		CHECK(b.send(by_mcp) == 403);
		CHECK(by_mcp.hh.yresult.find("\"clients\"") == std::string::npos);
	}

	Hooked made_by_write(M_POST, "/api/v1/ai/clients", "{\"name\":\"by a lower token\",\"scopes\":\"system\"}");
	made_by_write.hh.HeaderList["Authorization"] = "Bearer " + write;
	CHECK(b.send(made_by_write) == 403);
	Hooked made_by_mcp(M_POST, "/api/v1/ai/clients", "{\"name\":\"by itself\",\"scopes\":\"system\"}");
	made_by_mcp.hh.HeaderList["Authorization"] = "Bearer " + mcp_token;
	CHECK(b.send(made_by_mcp) == 403);
	CHECK(httpd::mcp::listClients().size() == 1u);
}

TEST_CASE("no route under /api/v1/ai can be offered as a tool", "[mcp][airoutes][mcp-guard]")
{
	AiBox box;
	const httpd::RouteTable *ai = aiRoutes();
	REQUIRE(ai != NULL);
	REQUIRE(ai->count > 0u);
	const httpd::RouteTable composed = { HTTPD_TABLE_N("composed", (const httpd::Endpoint *) NULL, 0) };

	for (size_t i = 0; i < ai->count; ++i)
	{
		const httpd::Endpoint &ep = ai->endpoints[i];
		INFO(httpd::methodName(ep.method) << " " << ep.path);
		CHECK(httpd::mcp::neverExposed(ep.method, ep.path));

		// marked on the table that ships it, so the guard meets the route as it is
		const httpd::ToolFlag mark[] = { HTTPD_TOOL_AS(ep.method, ep.path, "ai_route", "a mark for the case") };
		const httpd::RouteTable marked = { ai->tag, ai->endpoints, ai->count, mark, 1 };
		const httpd::RouteTable *const list[] = { &marked };
		std::string why;
		CHECK_FALSE(httpd::mcp::toolsAreSane(list, 1, composed, &why));
		CHECK(why.find("never offered") != std::string::npos);
	}

	// the three that manage the allowlists among them
	const httpd::Method managing[] = { httpd::Get, httpd::Put, httpd::Delete };
	const char *const managed[] = { "/api/v1/ai/allowlists", "/api/v1/ai/allowlists",
	                                "/api/v1/ai/allowlists/{kind}/{name}" };
	for (size_t i = 0; i < sizeof(managing) / sizeof(managing[0]); ++i)
	{
		INFO(httpd::methodName(managing[i]) << " " << managed[i]);
		CHECK(route(managing[i], managed[i]) != NULL);
		CHECK(httpd::mcp::neverExposed(managing[i], managed[i]));
	}

	// and none of the tools the box offers stands for one of them
	const std::vector<httpd::mcp::ToolDef> tools = httpd::mcp::boxTools().list();
	REQUIRE(httpd::mcp::boxToolsRefusal().empty());
	REQUIRE_FALSE(tools.empty());
	for (size_t i = 0; i < tools.size(); ++i)
	{
		INFO(tools[i].name);
		CHECK(tools[i].description.find("/api/v1/ai") == std::string::npos);
	}
}
