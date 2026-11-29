/*
 * airoutes.cpp - the routes that manage the access of AI clients
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Every write goes through the store in tokens.h, which takes AccountLock
 * itself and keeps the access file and what is in effect together, but for
 * what takes access away: that is in effect before the file says so, and stays
 * in effect where the file cannot be written. Nothing here holds a lock while
 * it calls one.
 */

#include "httpd/mcp/airoutes.h"

#include "httpd/authority.h"
#include "httpd/endpoint.h"
#include "httpd/endpoints.h"
#include "httpd/http.h"
#include "httpd/json.h"
#include "httpd/login_bridge.h"
#include "httpd/schema.h"
#include "httpd/server.h"
#include "httpd/status.h"
#include "httpd/webconfig.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/endpoint.h"
#include "httpd/mcp/tokens.h"
#include "httpd/mcp/toolgroups.h"

#include "coreapi/base/errors.h"
#include "coreapi/base/result.h"

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace httpd
{
namespace mcp
{

namespace
{

const char kNothingToChange[] = "the body names none of enabled, allow_lan, public_url and trusted_proxies";
const char kPublicUrlRefused[] = "AI clients reach this box from the home network only, so it takes no public "
                                 "address: public_url may only be empty";
const char kProxiesRefused[] = "AI clients reach this box from the home network only, through no proxy: "
                               "trusted_proxies may only be empty";
const char kNameRefused[] = "a client's name is 1 to 64 bytes of UTF-8 without a control character";
const char kScopesRefused[] = "scopes names one or more of read, write and system, and nothing else";
const char kGroupRefused[] = "groups names a group this box offers no tool in";
const char kNoGroupsNamed[] = "the body names no groups";
const char kNoRoom[] = "the box keeps 32 clients at most; revoke one before making another";
const char kNoSuchClient[] = "no client has that id";
const char kRestoreWaits[] = "settings put back from an archive wait for the restart that reads them, and "
                             "nothing is written until then";
const char kNotWritten[] = "the access file could not be written";

// What a guide gives where the request named no address of the box, and the environment
// variable its commands take the token from.
const char kBoxPlaceholder[] = "http://BOX-ADDRESS";
const char kTokenVariable[] = "NEUTRINO_MCP_TOKEN";

/* THE LOG. Each change of the access says on the standard error what it changed, who made it
   and from which address: the client by its id, its name and its scopes, never by its token or
   anything that finds the token again. Who is a session of the box's account, or a token of the
   API, which a line has nothing to name by; never the session or the token itself. */
std::string wordsJoined(const std::vector<std::string> &words)
{
	std::string out;
	for (size_t i = 0; i < words.size(); ++i)
		out += (i == 0 ? "" : " ") + words[i];
	return out.empty() ? std::string("none") : out;
}

std::string clientSaid(const Client &c)
{
	return c.id + " \"" + c.name + "\" with the scopes " + wordsJoined(scopeWords(c.scopes));
}

void sayChange(const Request &r, const std::string &what, bool written)
{
	const char *const who = r.admittingSession().empty() ? "a token of the API" : "a session";
	std::fprintf(stderr, "httpd: %s by %s from %s%s\n", what.c_str(), who, r.peer().c_str(),
	             written ? "" : ", in effect until a restart: the access file could not be written");
}


void writeWords(Json &j, const std::vector<std::string> &words)
{
	j.beginArray();
	for (size_t i = 0; i < words.size(); ++i)
		j.value(words[i]);
	j.endArray();
}

/* The groups this build offers a tool in. The group list names these and no other, and a
   client is given no other: given a group without a tool, it would be given whatever tools
   that group comes to hold without anybody choosing them. */
unsigned offeredGroups()
{
	const std::vector<ToolDef> tools = boxTools().list();
	unsigned bits = 0;
	for (size_t i = 0; i < tools.size(); ++i)
		bits |= tools[i].group;
	return bits;
}

// The groups keys separated by spaces name; false for one that is no group offered here.
bool readOfferedGroups(const std::string &keys, unsigned *bits)
{
	unsigned named = 0;
	if (!readGroupKeys(keys, &named) || (named & ~offeredGroups()) != 0)
		return false;
	*bits = named;
	return true;
}

/* /mcp under the name and port this request reached the box by, and empty where it named
   none or one the box does not go by. Only a name the request boundary takes is written
   into an address, so what a caller put into Host never reaches a command line a person
   pastes. */
std::string lanMcpUrl(const std::string &host)
{
	if (host.empty() || !hostAccepted(host))
		return std::string();
	return "http://" + host + "/mcp";
}

/* THE COMMANDS that add the box to a client, for a shell on Linux or macOS. None holds a
   token: Claude Code and agy are given the header with ${NEUTRINO_MCP_TOKEN:?...}, which the
   shell fills in where the command runs and the client then keeps; where the variable is not
   set or empty, the shell stops with that message before the client runs, which would
   otherwise keep a header without a token. Codex is given the name of the variable and reads
   the token from it each time it runs. The address stands in double quotes, so the brackets
   of an IPv6 address reach the client as they are, where a shell would take them for a
   pattern (zsh refuses a pattern that matches no file). */
std::string bearerHeader()
{
	return std::string("\"Authorization: Bearer ${") + kTokenVariable + ":?set " + kTokenVariable + " first}\"";
}

std::string claudeCodeCommand(const std::string &url)
{
	return "claude mcp add --transport http neutrino \"" + url + "\" --header " + bearerHeader();
}

std::string codexCommand(const std::string &url)
{
	return "codex mcp add neutrino --url \"" + url + "\" --bearer-token-env-var " + kTokenVariable;
}

// agy takes its flags before the name only
std::string agyCommand(const std::string &url)
{
	return "agy mcp add --header " + bearerHeader() + " neutrino \"" + url + "\"";
}

// A group's least is never Public: no tool is offered to a caller without a credential.
const char *leastWord(AuthLevel level)
{
	if (level == AuthLevel::System)
		return "system";
	return level == AuthLevel::Write ? "write" : "read";
}

/* THE SETTINGS. The two switches are the store's; every other member describes a way in
   from outside the home network and holds the one value that says there is none. */
void writeSettings(Json &j, const AccessSwitches &s)
{
	const int port = boundPort();

	j.beginObject();
	j.key("enabled");
	j.value(s.enabled);
	j.key("public_url");
	j.value("");
	j.key("trusted_proxies");
	j.value("");
	j.key("allow_lan");
	j.value(s.allow_lan);
	j.key("mcp_url");
	j.value("");
	j.key("tunnel_paths");
	j.beginArray();
	j.endArray();
	j.key("port");
	j.value((unsigned long) (port > 0 ? port : 0));
	j.key("default_password");
	j.value(login_bridge::passwordOwed());
	j.key("totp");
	j.value(false);
	j.endObject();
}

const FieldDesc kSettingsFields[] = {
	HTTPD_MEMBER("enabled", FieldType::Bool,
		"whether /mcp answers AI clients at all; false on a box nobody switched it on at"),
	HTTPD_MEMBER("public_url", FieldType::String,
		"always empty: AI clients reach this box from the home network only, and it has no public address"),
	HTTPD_MEMBER("trusted_proxies", FieldType::String,
		"always empty: no proxy stands between an AI client and this box"),
	HTTPD_MEMBER("allow_lan", FieldType::Bool,
		"whether AI clients in the home network are answered; /mcp answers while this and enabled are both true"),
	HTTPD_MEMBER("mcp_url", FieldType::String,
		"always empty, as there is no public address; GET /api/v1/ai/guides gives the address in the home network"),
	HTTPD_LIST_OF_VALUES("tunnel_paths", ElementType::String,
		"always empty: nothing reaches this box through a tunnel"),
	HTTPD_MEMBER("port", FieldType::UInt, "the port this server is answering on now, 0 while nothing is bound"),
	HTTPD_MEMBER("default_password", FieldType::Bool,
		"whether the box still opens to a password it shipped with or to the first password it set for itself"),
	HTTPD_MEMBER("totp", FieldType::Bool,
		"always false: there is no second factor, as nobody signs in from outside the home network"),
};
const Schema kSettingsSchema = { "ai-settings", HTTPD_FIELDS(kSettingsFields) };

const FieldDesc kSettingsChangeFields[] = {
	HTTPD_OBJECT("ai", &kSettingsSchema, "the settings as they are in effect after the change"),
	HTTPD_MEMBER("restarting", FieldType::Bool,
		"always false: a change is in effect from the next request on and restarts nothing"),
};
const Schema kSettingsChangeSchema = { "ai-settings-change", HTTPD_FIELDS(kSettingsChangeFields) };

Response settingsRead(const Request &)
{
	Response out = okJson();
	Json j(out.body, 256);
	writeSettings(j, accessSwitches());
	return out;
}

/* Each of the two addresses is taken empty, the value it always has here, so that a page
   sending back every member it read is answered as for the switches alone. */
Response settingsWrite(const Request &r)
{
	if (!r.has("enabled") && !r.has("allow_lan") && !r.has("public_url") && !r.has("trusted_proxies"))
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::MissingParameter, kNothingToChange);
	if (!r.asString("public_url").empty())
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::AiPublicUrlRefused, kPublicUrlRefused);
	if (!r.asString("trusted_proxies").empty())
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::AiTrustedProxiesRefused, kProxiesRefused);

	SwitchChange change;
	change.set_enabled = r.has("enabled");
	change.enabled = r.asBool("enabled");
	change.set_allow_lan = r.has("allow_lan");
	change.allow_lan = r.asBool("allow_lan");
	SwitchesChange done;
	const coreapi::Result<AccessSwitches> now = changeAccessSwitches(change, &done);
	if (done.after.enabled != done.before.enabled || done.after.allow_lan != done.before.allow_lan)
		sayChange(r, std::string("the access of AI clients switched to enabled ") +
		          (done.after.enabled ? "true" : "false") + ", allow_lan " +
		          (done.after.allow_lan ? "true" : "false"), now.ok());
	if (!now.ok())
		return problemFor(now.error());

	Response out = okJson();
	Json j(out.body, 320);
	j.beginObject();
	j.key("ai");
	writeSettings(j, now.value());
	j.key("restarting");
	j.value(false);
	j.endObject();
	return out;
}

const Param kSettingsParams[] = {
	HTTPD_BODY("enabled", ParamType::Bool, "whether /mcp answers AI clients at all"),
	HTTPD_BODY("allow_lan", ParamType::Bool, "whether AI clients in the home network are answered"),
	HTTPD_BODY_TEXT_CLEARABLE("public_url", "taken only empty: this box has no public address for AI clients", 300),
	HTTPD_BODY_TEXT_CLEARABLE("trusted_proxies",
		"taken only empty: no proxy stands between AI clients and this box", 1024),
};

const RouteRefusal kSettingsRefusals[] = {
	HTTPD_REFUSES(InvalidArgument, MissingParameter, kNothingToChange),
	HTTPD_REFUSES(InvalidArgument, AiPublicUrlRefused, kPublicUrlRefused),
	HTTPD_REFUSES(InvalidArgument, AiTrustedProxiesRefused, kProxiesRefused),
	HTTPD_REFUSES(Conflict, WebserverNotConfigured, kRestoreWaits),
	HTTPD_REFUSES(Internal, WebserverNotConfigured, kNotWritten),
};

/* THE GUIDES: what a person sets a client of the home network up with. The tunnel shape
   is described, so that a page reading it finds it, and the list of tunnels is always
   empty. */
const FieldDesc kTunnelGuideFields[] = {
	HTTPD_MEMBER("id", FieldType::String, "the kind of tunnel"),
	HTTPD_MEMBER("file", FieldType::String, "where its configuration goes"),
	HTTPD_MEMBER("snippet", FieldType::String, "its configuration"),
	HTTPD_LIST_OF_VALUES("warnings", ElementType::String, "what to look out for, each by a name"),
	HTTPD_MEMBER("ready", FieldType::Bool, "whether the configuration is complete"),
};
const Schema kTunnelGuideSchema = { "ai-tunnel-guide", HTTPD_FIELDS(kTunnelGuideFields) };

const FieldDesc kClientGuideFields[] = {
	HTTPD_MEMBER("id", FieldType::String,
		"the client the guide is for: claude-code (Claude Code), codex (Codex CLI) or agy (Antigravity CLI)"),
	HTTPD_MEMBER("needs", FieldType::String, "always token: the client presents a token made with POST /api/v1/ai/clients"),
	HTTPD_MEMBER("url", FieldType::String,
		"the address the client is given: lan_mcp_url, or the same with BOX-ADDRESS standing for the box where the request named none"),
	HTTPD_MEMBER("command", FieldType::String,
		"the command that adds the box to the client, for a shell on Linux or macOS: it holds no token, but takes it from the variable token_variable names; empty for a client that has none"),
	HTTPD_MEMBER("ready", FieldType::Bool,
		"whether /mcp answers this client now: the access is switched on, the home network list takes an address at all, the request named the box's address, and no password is owed"),
};
const Schema kClientGuideSchema = { "ai-client-guide", HTTPD_FIELDS(kClientGuideFields) };

const FieldDesc kGuidesFields[] = {
	HTTPD_MEMBER("mcp_url", FieldType::String, "always empty: there is no public address of /mcp"),
	HTTPD_MEMBER("lan_mcp_url", FieldType::String,
		"the address of /mcp under the name and port this request reached the box by, empty where the request named none"),
	HTTPD_LIST_OF_VALUES("paths", ElementType::String, "always empty: nothing reaches this box through a tunnel"),
	HTTPD_LIST_OF("tunnels", &kTunnelGuideSchema, "always empty, for the same reason"),
	HTTPD_MEMBER("token_variable", FieldType::String,
		"the environment variable the commands take the token from: NEUTRINO_MCP_TOKEN"),
	HTTPD_LIST_OF("clients", &kClientGuideSchema, "one guide per client the box writes a guide for: claude-code, codex and agy"),
};
const Schema kGuidesSchema = { "ai-guides", HTTPD_FIELDS(kGuidesFields) };

struct ClientGuide
{
	const char *id;
	std::string (*command)(const std::string &url);	// NULL for a client without a command
};

/* A client is guided only where its owner can give it the header Authorization: Bearer
   with a token of this box; a client that signs in only through OAuth cannot use one. */
const ClientGuide kClientGuides[] = {
	{ "claude-code", &claudeCodeCommand },
	{ "codex",       &codexCommand },
	{ "agy",         &agyCommand },
};

Response guidesRead(const Request &r)
{
	const std::string lan = lanMcpUrl(r.host());
	const std::string url = lan.empty() ? std::string(kBoxPlaceholder) + "/mcp" : lan;
	const AccessSwitches s = accessSwitches();
	/* What /mcp asks before it answers a client whose token counts, as far as it holds for
	   every client: the switches, a home network list that takes an address at all (an empty
	   lan_read takes nobody, the loopback included), and no password owed. Each of them turns
	   every client away (the admission in nhttpd_bridge.cpp). */
	const bool ready = s.enabled && s.allow_lan && !httpd::config().lan_read.empty() && !lan.empty() &&
	                   !login_bridge::passwordOwed();

	Response out = okJson();
	Json j(out.body, 1536);
	j.beginObject();
	j.key("mcp_url");
	j.value("");
	j.key("lan_mcp_url");
	j.value(lan);
	j.key("paths");
	j.beginArray();
	j.endArray();
	j.key("tunnels");
	j.beginArray();
	j.endArray();
	j.key("token_variable");
	j.value(kTokenVariable);
	j.key("clients");
	j.beginArray();
	for (size_t i = 0; i < sizeof(kClientGuides) / sizeof(kClientGuides[0]); ++i)
	{
		j.beginObject();
		j.key("id");
		j.value(kClientGuides[i].id);
		j.key("needs");
		j.value("token");
		j.key("url");
		j.value(url);
		j.key("command");
		j.value(kClientGuides[i].command != NULL ? kClientGuides[i].command(url) : std::string());
		j.key("ready");
		j.value(ready);
		j.endObject();
	}
	j.endArray();
	j.endObject();
	return out;
}

/* THE CLIENTS. A token is in the answer that makes it and in no other: a list names a
   client by its id, and nothing that finds its token again, prefix or digest, leaves the
   store. kind, redirect_host and loopback_only say that every client holds a token made
   here and none signs in through a public address. */
void writeClient(Json &j, const Client &c)
{
	j.beginObject();
	j.key("id");
	j.value(c.id);
	j.key("name");
	j.value(c.name);
	j.key("kind");
	j.value("static");
	j.key("scopes");
	writeWords(j, scopeWords(c.scopes));
	j.key("groups");
	writeWords(j, groupKeys(c.groups));
	j.key("redirect_host");
	j.value("");
	j.key("loopback_only");
	j.value(false);
	j.key("created");
	j.value((long long) c.created);
	j.key("last_used");
	j.value((long long) c.last_used);
	j.endObject();
}

const FieldDesc kClientFields[] = {
	HTTPD_MEMBER("id", FieldType::String,
		"what the list and the routes that change or revoke a client name it by: 16 hexadecimal characters drawn apart from its token"),
	HTTPD_MEMBER("name", FieldType::String, "what the owner called the client"),
	HTTPD_MEMBER("kind", FieldType::String, "always static: a token made with POST /api/v1/ai/clients"),
	HTTPD_LIST_OF_VALUES("scopes", ElementType::String, "what the client may do, out of read, write and system"),
	HTTPD_LIST_OF_VALUES("groups", ElementType::String, "the tool groups the client is offered, by key"),
	HTTPD_MEMBER("redirect_host", FieldType::String, "always empty: no client signs in through a public address"),
	HTTPD_MEMBER("loopback_only", FieldType::Bool, "always false, for the same reason"),
	HTTPD_MEMBER("created", FieldType::Time, "when the client was made"),
	HTTPD_MEMBER("last_used", FieldType::Time,
		"when its token was last accepted at /mcp, 0 when not since the box started: kept in memory only"),
};
const Schema kClientSchema = { "ai-client", HTTPD_FIELDS(kClientFields) };

const FieldDesc kClientListFields[] = {
	HTTPD_LIST_OF("clients", &kClientSchema, "every client holding a token, in the order they were made"),
};
const Schema kClientListSchema = { "ai-client-list", HTTPD_FIELDS(kClientListFields) };

const FieldDesc kCreatedFields[] = {
	HTTPD_MEMBER("id", FieldType::String, "what the list and the routes that change or revoke a client name it by"),
	HTTPD_MEMBER("name", FieldType::String, "what the owner called the client"),
	HTTPD_MEMBER("kind", FieldType::String, "always static"),
	HTTPD_LIST_OF_VALUES("scopes", ElementType::String, "what the client may do"),
	HTTPD_LIST_OF_VALUES("groups", ElementType::String, "the tool groups the client is offered, by key"),
	HTTPD_MEMBER("token", FieldType::String,
		"what the client presents at /mcp, mcp_ and 64 hexadecimal characters: in this answer and in no other"),
	HTTPD_MEMBER("created", FieldType::Time, "when the client was made"),
};
const Schema kCreatedSchema = { "ai-client-created", HTTPD_FIELDS(kCreatedFields) };

Response clientsRead(const Request &)
{
	const std::vector<Client> all = listClients();
	Response out = okJson();
	Json j(out.body, 64 + all.size() * 320);
	j.beginObject();
	j.key("clients");
	j.beginArray();
	for (size_t i = 0; i < all.size(); ++i)
		writeClient(j, all[i]);
	j.endArray();
	j.endObject();
	return out;
}

/* The words are read here and the bits checked by the store, which refuses the name and an
   empty set of scopes on its own. Groups left out are the defaults and an empty text none,
   which the row tells apart. */
Response clientCreate(const Request &r)
{
	unsigned scopes = 0;
	if (!readScopeWords(r.asString("scopes"), &scopes))
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::NotAListedValue, kScopesRefused);
	unsigned groups = kDefaultGroups;
	if (r.has("groups") && !readOfferedGroups(r.asString("groups"), &groups))
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::UnknownGroup, kGroupRefused);

	const coreapi::Result<NewClient> made = createClient(r.asString("name"), scopes, groups);
	if (!made.ok())
		return problemFor(made.error());
	const Client &c = made.value().client;
	sayChange(r, "AI client " + clientSaid(c) + " made, offered " + wordsJoined(groupKeys(c.groups)), true);

	Response out = createdJson();
	Json j(out.body, 384);
	j.beginObject();
	j.key("id");
	j.value(c.id);
	j.key("name");
	j.value(c.name);
	j.key("kind");
	j.value("static");
	j.key("scopes");
	writeWords(j, scopeWords(c.scopes));
	j.key("groups");
	writeWords(j, groupKeys(c.groups));
	j.key("token");
	j.value(made.value().token);
	j.key("created");
	j.value((long long) c.created);
	j.endObject();
	return out;
}

Response clientRevoke(const Request &r)
{
	ClientChange done;
	const coreapi::Result<void> revoked = revokeClient(r.asString("id"), &done);
	if (done.was && !done.now)
		sayChange(r, "AI client " + clientSaid(done.before) + " revoked", revoked.ok());
	if (!revoked.ok())
		return problemFor(revoked.error());
	return noContent();
}

Response clientRegroup(const Request &r)
{
	if (!r.has("groups"))
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::MissingParameter, kNoGroupsNamed);
	unsigned groups = 0;
	if (!readOfferedGroups(r.asString("groups"), &groups))
		return problemResponse(StatusBadRequest, coreapi::ErrorCode::UnknownGroup, kGroupRefused);

	ClientChange done;
	const coreapi::Result<Client> now = setClientGroups(r.asString("id"), groups, &done);
	if (done.was && done.now && done.after.groups != done.before.groups)
		sayChange(r, "AI client " + clientSaid(done.after) + " offered " + wordsJoined(groupKeys(done.after.groups)) +
		          " in place of " + wordsJoined(groupKeys(done.before.groups)), now.ok());
	if (!now.ok())
		return problemFor(now.error());
	Response out = okJson();
	Json j(out.body, 384);
	writeClient(j, now.value());
	return out;
}

const Param kCreateParams[] = {
	HTTPD_BODY_REQUIRED_TEXT("name", "what the client is for, as the list shows it: 1 to 64 bytes of UTF-8 without a control character", 64),
	HTTPD_BODY_REQUIRED_TEXT("scopes", "what the client may do: read, write and system, one or more, separated by spaces", 32),
	HTTPD_BODY_TEXT_CLEARABLE("groups",
		"the tool groups the client is offered, by key and separated by spaces; programme and status when left out, none when empty", 128),
};

const Param kClientIdParams[] = {
	HTTPD_SEGMENT_TEXT("id", "the client, as GET /api/v1/ai/clients names it", 64),
};

const Param kRegroupParams[] = {
	HTTPD_SEGMENT_TEXT("id", "the client, as GET /api/v1/ai/clients names it", 64),
	HTTPD_BODY_TEXT_CLEARABLE("groups", "the tool groups the client is offered, by key and separated by spaces; none when empty", 128),
};

const RouteRefusal kCreateRefusals[] = {
	HTTPD_REFUSES(InvalidArgument, BadString, kNameRefused),
	HTTPD_REFUSES(InvalidArgument, NotAListedValue, kScopesRefused),
	HTTPD_REFUSES(InvalidArgument, UnknownGroup, kGroupRefused),
	HTTPD_REFUSES(Conflict, NoRoomForAResult, kNoRoom),
	HTTPD_REFUSES(Conflict, WebserverNotConfigured, kRestoreWaits),
	HTTPD_REFUSES(Internal, WebserverNotConfigured, kNotWritten),
};

const RouteRefusal kRevokeRefusals[] = {
	HTTPD_REFUSES(NotFound, NoSuchName, kNoSuchClient),
	HTTPD_REFUSES(Conflict, WebserverNotConfigured, kRestoreWaits),
	HTTPD_REFUSES(Internal, WebserverNotConfigured, kNotWritten),
};

const RouteRefusal kRegroupRefusals[] = {
	HTTPD_REFUSES(InvalidArgument, MissingParameter, kNoGroupsNamed),
	HTTPD_REFUSES(InvalidArgument, UnknownGroup, kGroupRefused),
	HTTPD_REFUSES(NotFound, NoSuchName, kNoSuchClient),
	HTTPD_REFUSES(Conflict, WebserverNotConfigured, kRestoreWaits),
	HTTPD_REFUSES(Internal, WebserverNotConfigured, kNotWritten),
};

/* THE GROUPS, those this build offers a tool in, in the order of the table. What a model
   pays for a group is a quarter of the bytes tools/list writes for its tools, the share of
   a context a byte of such text takes as a rule of thumb. */
const FieldDesc kGroupFields[] = {
	HTTPD_MEMBER("key", FieldType::String, "what groups names the group by when a client is made or changed"),
	HTTPD_LIST_OF_VALUES("tools", ElementType::String, "its tools, by the names /mcp lists them under"),
	HTTPD_MEMBER_OF_SET("least", "read,write,system", "the scope the least demanding of its tools needs",
		"read: a client given read reaches some of its tools\nwrite: a client needs write for any of them\n"
		"system: only a client given system reaches them"),
	HTTPD_MEMBER("default", FieldType::Bool, "whether a client made without naming groups is given it"),
	HTTPD_MEMBER("approx_tokens", FieldType::UInt,
		"about how much of a model's context the definitions of its tools take: their size in bytes divided by four"),
};
const Schema kGroupSchema = { "ai-group", HTTPD_FIELDS(kGroupFields) };

const FieldDesc kGroupListFields[] = {
	HTTPD_LIST_OF("groups", &kGroupSchema, "the groups this build offers tools in, in a fixed order"),
};
const Schema kGroupListSchema = { "ai-group-list", HTTPD_FIELDS(kGroupListFields) };

Response groupsRead(const Request &)
{
	const std::vector<ToolDef> tools = boxTools().list();
	size_t count = 0;
	const ToolGroup *groups = toolGroups(&count);

	Response out = okJson();
	Json j(out.body, 1536);
	j.beginObject();
	j.key("groups");
	j.beginArray();
	for (size_t g = 0; g < count; ++g)
	{
		std::vector<std::string> names;
		size_t bytes = 0;
		for (size_t t = 0; t < tools.size(); ++t)
		{
			if (tools[t].group != groups[g].bit)
				continue;
			names.push_back(tools[t].name);
			bytes += toolDefinitionBytes(tools[t]);
		}
		if (names.empty())
			continue;
		j.beginObject();
		j.key("key");
		j.value(groups[g].key);
		j.key("tools");
		writeWords(j, names);
		j.key("least");
		j.value(leastWord(groups[g].least));
		j.key("default");
		j.value((kDefaultGroups & groups[g].bit) != 0);
		j.key("approx_tokens");
		j.value((unsigned long) (bytes / 4));
		j.endObject();
	}
	j.endArray();
	j.endObject();
	return out;
}

// All at the system level: they hand out and take back access that reaches up to it.
const Endpoint kAiEndpoints[] = {
	{ Method::Get, "/api/v1/ai/settings", AuthLevel::System,
	  "whether AI clients in the home network are answered at /mcp, and on which port",
	  "Reads the two switches of the access AI clients have to this box at `/mcp`: `enabled`, off "
	  "until the owner switches it on, and `allow_lan`, whether clients in the home network are "
	  "answered. `/mcp` answers while both are `true`. AI clients reach this box from the home "
	  "network only, so the members that would describe a way in from outside it hold the one value "
	  "that says there is none: `public_url`, `trusted_proxies` and `mcp_url` are empty, "
	  "`tunnel_paths` is an empty list and `totp` is `false`. `port` is the port this server is "
	  "answering on, and `default_password` says whether the box still opens to a password it "
	  "shipped with or to the first password it set for itself. The switches are lines of "
	  "`nhttpd-access.conf`.\n\n"
	  "**Related:** `PUT /api/v1/ai/settings`, `GET /api/v1/ai/guides`, `GET /api/v1/ai/clients`.",
	  NULL, 0, &kSettingsSchema, &settingsRead, false,
	  Answers200, HTTPD_NO_REFUSALS },
	{ Method::Put, "/api/v1/ai/settings", AuthLevel::System,
	  "switches the access of AI clients on or off, in effect from the next request on and without a restart",
	  "Changes the switches of the access AI clients have to this box, naming only those to change; "
	  "one left out keeps its value. The change is in effect from the next request on without a "
	  "restart, so `restarting` is always `false`. A switch turned on is on once the file says so; one "
	  "turned off is off at once, and stays off even where the file cannot be written. "
	  "`public_url` and `trusted_proxies` are taken only empty, the value "
	  "they always have here: AI clients reach this box from the home network only, never through a "
	  "public address or a proxy. The answer carries the settings in effect under `ai`.\n\n"
	  "**Side effects:** rewrites the lines `mcp_enabled` and `mcp_allow_lan` of `nhttpd-access.conf`.\n\n"
	  "**Refusals:**\n"
	  "- `400 missing-parameter`: the body names none of the four members.\n"
	  "- `400 ai-public-url-refused`: `public_url` is not empty.\n"
	  "- `400 ai-trusted-proxies-refused`: `trusted_proxies` is not empty.\n"
	  "- `409 webserver-not-configured`: settings put back from an archive wait for the restart "
	  "that reads them; nothing was written. A switch turned off is off all the same, but the file "
	  "still has it on, and a restart would switch it on again.\n"
	  "- `500 webserver-not-configured`: the file could not be written. A switch turned off is off "
	  "all the same, as above; nothing else changed.\n\n"
	  "**Related:** `GET /api/v1/ai/settings`.",
	  HTTPD_PARAMS(kSettingsParams), &kSettingsChangeSchema, &settingsWrite, false,
	  Answers200, HTTPD_REFUSALS_AND_BODY(kSettingsRefusals, "{\"enabled\":true,\"allow_lan\":true}") },
	{ Method::Get, "/api/v1/ai/guides", AuthLevel::System,
	  "what a client in the home network is set up with: the address of /mcp and, for Claude Code, Codex CLI and agy, the command that adds the box",
	  "Answers what a person sets an AI client up with. `lan_mcp_url` is the address of `/mcp` under "
	  "the name and port this request reached the box by, and empty where the request named none. "
	  "`clients` holds one guide per client the box writes a guide for, which are `claude-code` "
	  "(Claude Code), `codex` (Codex CLI) and `agy` (Antigravity CLI): the address the client is "
	  "given and the command that adds the box, for a shell on Linux or macOS; where the request "
	  "named no address, `BOX-ADDRESS` stands for the box. No command holds a token, which is one "
	  "made with `POST /api/v1/ai/clients`: the commands take it from the environment variable "
	  "`token_variable` names, `NEUTRINO_MCP_TOKEN`. Claude Code and agy are given the header "
	  "`Authorization: Bearer ${NEUTRINO_MCP_TOKEN:?set NEUTRINO_MCP_TOKEN first}`, which the "
	  "shell fills in, and keep it, token included, in their own configuration; where the "
	  "variable is not set, the shell stops with that message before the client runs. Codex is "
	  "given the name of the variable and reads the token from it each time it runs. `ready` "
	  "says whether `/mcp` answers the client now: the "
	  "access is switched on, the home network list (`lan_read` in `nhttpd-access.conf`) takes an "
	  "address at all, the request named the box's address, and no password is owed: `/mcp` turns "
	  "every client away while that list is empty, and while the box still opens to a password it "
	  "shipped with or set for itself (`default_password` in `GET /api/v1/ai/settings`). Whether "
	  "the list takes the client's own address is not known here. AI clients reach this box "
	  "from the home network only, so `mcp_url` is always empty, and `paths` and `tunnels` are "
	  "always empty lists.\n\n"
	  "**Related:** `GET /api/v1/ai/settings`, `POST /api/v1/ai/clients`.",
	  NULL, 0, &kGuidesSchema, &guidesRead, false,
	  Answers200, HTTPD_NO_REFUSALS },
	{ Method::Get, "/api/v1/ai/clients", AuthLevel::System,
	  "lists the AI clients holding a token of this box, without their tokens",
	  "Lists every AI client holding a token of this box, in the order they were made. Nothing "
	  "secret is listed: neither a token nor anything a token could be found again by. `kind` is "
	  "always `static`, a token made with `POST /api/v1/ai/clients`; `redirect_host` is always empty "
	  "and `loopback_only` always `false`, as no client signs in through a public address. "
	  "`last_used` is when the client's token was last accepted at `/mcp`, kept in memory only, so it "
	  "is `0` until the token's first use since the box started.\n\n"
	  "**Related:** `POST /api/v1/ai/clients`, `PATCH /api/v1/ai/clients/{id}`, "
	  "`DELETE /api/v1/ai/clients/{id}`.",
	  NULL, 0, &kClientListSchema, &clientsRead, false,
	  Answers200, HTTPD_NO_REFUSALS },
	{ Method::Post, "/api/v1/ai/clients", AuthLevel::System,
	  "makes a token for an AI client in the home network and hands it over once",
	  "Makes a token for an AI client in the home network, which presents it at `/mcp` as "
	  "`Authorization: Bearer <token>`. The answer is `201` with the token, shown this once: the box "
	  "keeps only a digest of it, and no other answer names it. The token reaches nothing but "
	  "`/mcp`, and only from the home network. `scopes` is what the client may do, `read`, `write` "
	  "and `system`, separated by spaces. `groups` names the tool groups it is offered by the keys "
	  "`GET /api/v1/ai/groups` lists, separated by spaces: left out, the client is given `programme` "
	  "and `status`, whose tools only read; sent empty, it is given none. The box keeps 32 clients at "
	  "most.\n\n"
	  "**Side effects:** writes the client into `nhttpd-access.conf`.\n\n"
	  "**Refusals:**\n"
	  "- `400 bad-string`: `name` is not 1 to 64 bytes of UTF-8 without a control character.\n"
	  "- `400 not-a-listed-value`: `scopes` names none of `read`, `write` and `system`, or a word "
	  "besides them.\n"
	  "- `400 unknown-group`: `groups` names a group this box offers no tool in.\n"
	  "- `409 no-room-for-a-result`: the box keeps 32 clients already; revoke one first.\n"
	  "- `409 webserver-not-configured`: settings put back from an archive wait for the restart "
	  "that reads them; nothing was written.\n"
	  "- `500 webserver-not-configured`: the file could not be written; no client was made.\n\n"
	  "**Related:** `GET /api/v1/ai/clients`, `DELETE /api/v1/ai/clients/{id}`, `GET /api/v1/ai/groups`.",
	  HTTPD_PARAMS(kCreateParams), &kCreatedSchema, &clientCreate, false,
	  Answers201, HTTPD_REFUSALS_AND_BODY(kCreateRefusals, "{\"name\":\"Claude Code\",\"scopes\":\"read\"}") },
	{ Method::Delete, "/api/v1/ai/clients/{id}", AuthLevel::System,
	  "revokes the token of an AI client",
	  "Takes the client's token out of effect and its entry out of `nhttpd-access.conf`: from the "
	  "next request on `/mcp` turns the token down. The client needs a new token to reach the box "
	  "again. The token stops counting before the file is written, and stays out of effect even "
	  "where the file cannot be.\n\n"
	  "**Side effects:** rewrites the clients' line of `nhttpd-access.conf`.\n\n"
	  "**Refusals:**\n"
	  "- `404 no-such-name`: no client has that `id`.\n"
	  "- `409 webserver-not-configured`: settings put back from an archive wait for the restart "
	  "that reads them, and nothing was written. The token counts no longer all the same, but the "
	  "file still names it, and a restart would let it count again.\n"
	  "- `500 webserver-not-configured`: the file could not be written. The token counts no longer "
	  "all the same, as above.\n\n"
	  "**Related:** `GET /api/v1/ai/clients`.",
	  HTTPD_PARAMS(kClientIdParams), NULL, &clientRevoke, false,
	  Answers204, HTTPD_REFUSALS(kRevokeRefusals) },
	{ Method::Patch, "/api/v1/ai/clients/{id}", AuthLevel::System,
	  "sets the tool groups an AI client is offered",
	  "Sets the tool groups one client is offered, by the keys `GET /api/v1/ai/groups` lists, "
	  "separated by spaces; empty offers none. The client is offered the new groups from its next "
	  "request on, with the token it has. A group added is offered once the file says so; one taken "
	  "away is gone at once, and stays gone even where the file cannot be written. Answers the client "
	  "as `GET /api/v1/ai/clients` lists it.\n\n"
	  "**Side effects:** rewrites the clients' line of `nhttpd-access.conf`.\n\n"
	  "**Refusals:**\n"
	  "- `400 missing-parameter`: the body names no `groups`.\n"
	  "- `400 unknown-group`: `groups` names a group this box offers no tool in.\n"
	  "- `404 no-such-name`: no client has that `id`.\n"
	  "- `409 webserver-not-configured`: settings put back from an archive wait for the restart "
	  "that reads them; nothing was written, and no group was added. A group taken away is gone all "
	  "the same, but the file still names it, and a restart would give it back.\n"
	  "- `500 webserver-not-configured`: the file could not be written, and no group was added. A "
	  "group taken away is gone all the same, as above.\n\n"
	  "**Related:** `GET /api/v1/ai/clients`, `GET /api/v1/ai/groups`.",
	  HTTPD_PARAMS(kRegroupParams), &kClientSchema, &clientRegroup, false,
	  Answers200, HTTPD_REFUSALS_AND_BODY(kRegroupRefusals, "{\"groups\":\"programme status timers\"}") },
	{ Method::Get, "/api/v1/ai/groups", AuthLevel::System,
	  "the tool groups a client can be offered, their tools and about how much of a model's context each takes",
	  "Lists the tool groups this build offers tools in, in a fixed order: the tools of each, the "
	  "least scope one of them needs, whether a client made without naming groups is given it, and an "
	  "estimate of the context the definitions of its tools take, their size in bytes divided by "
	  "four. A tool is in one group only; `removals` holds the tools that remove something, so a "
	  "client is given them only where its groups name it.\n\n"
	  "**Related:** `POST /api/v1/ai/clients`, `PATCH /api/v1/ai/clients/{id}`.",
	  NULL, 0, &kGroupListSchema, &groupsRead, false,
	  Answers200, HTTPD_NO_REFUSALS },
};

} // namespace

extern const RouteTable aiTable = {
	HTTPD_TABLE("ai", kAiEndpoints)
};

} // namespace mcp
} // namespace httpd
