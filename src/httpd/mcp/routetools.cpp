/*
 * routetools.cpp - tools answered by their own routes, in process
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions)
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

#include "httpd/mcp/routetools.h"

#include "httpd/auth.h"
#include "httpd/endpoints.h"
#include "httpd/http.h"
#include "httpd/json.h"
#include "httpd/router.h"
#include "httpd/mcp/allowlist.h"
#include "httpd/mcp/jsonrpc.h"
#include "httpd/mcp/limits.h"
#include "httpd/mcp/picture.h"
#include "httpd/mcp/problem.h"
#include "httpd/mcp/settingsindex.h"
#include "httpd/mcp/toolgen.h"
#include "httpd/mcp/toolgroups.h"
#include "httpd/mcp/toolerror.h"
#include "httpd/mcp/toolguard.h"
#include "httpd/mcp/toolhint.h"

#include "coreapi/base/deps.h"
#include "coreapi/base/errors.h"
#include "coreapi/channels.h"
#include "coreapi/plugins.h"
#include "coreapi/settings/settings.h"

#include <atomic>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

namespace httpd
{
namespace mcp
{

namespace
{

/* Set by the bridge at every start of the server, while a tool that outlived the last stop
   may still read it: an atomic, read once for each picture. */
std::atomic<FileHeldBack> file_held_back(NULL);

coreapi::Error badArg(coreapi::ErrorCode code, const std::string &name, const char *says)
{
	return coreapi::Error(coreapi::Status::InvalidArgument, code, name + " " + says);
}

/* Whether the route declares an argument of that name, offered to a tool or not. A name it
   does not declare is text the caller made up, shown only where it can be shown as it is
   (shownName) and otherwise not at all. */
bool routeDeclares(const Endpoint &ep, const std::string &name)
{
	for (size_t i = 0; i < ep.param_count; ++i)
	{
		if (ep.params[i].name != NULL && name == ep.params[i].name)
			return true;
	}
	return false;
}

// A refusal of an argument no route declares, its name shown where it can be.
coreapi::Error notAnArgument(const std::string &name)
{
	if (showableName(name))
		return badArg(coreapi::ErrorCode::NoSuchParameter, shownName(name), "is not an argument of this tool");
	return coreapi::Error(coreapi::Status::InvalidArgument, coreapi::ErrorCode::NoSuchParameter,
	                      "an argument whose name cannot be shown, " + lengthInBytes(name.size()) +
	                      ", is not one this tool takes");
}

// One no tool takes is answered as one the route does not have.
const Param *paramNamed(const Endpoint &ep, const std::string &name)
{
	for (size_t i = 0; i < ep.param_count; ++i)
	{
		const Param &p = ep.params[i];
		if (p.name != NULL && !namesWholeBody(p.in) && name == p.name)
			return neverExposedArgument(ep.method, ep.path, p.name) ? NULL : &p;
	}
	return NULL;
}

// The router reads text, so the JSON kind is held here.
bool kindFits(const Param &p, JsonValueKind k, coreapi::ErrorCode &code, const char *&says)
{
	switch (p.type)
	{
		case ParamType::Int:
		case ParamType::UInt:
		case ParamType::Time:
		case ParamType::Size:
			code = coreapi::ErrorCode::BadInt;
			says = "has to be a JSON number";
			return k == JsonValueKind::Number;
		case ParamType::Bool:
			code = coreapi::ErrorCode::BadBool;
			says = "has to be true or false";
			return k == JsonValueKind::Bool;
		case ParamType::String:
		case ParamType::Enum:
		case ParamType::ChannelId:
			code = coreapi::ErrorCode::BadString;
			says = "has to be a JSON string";
			return k == JsonValueKind::String;
	}
	code = coreapi::ErrorCode::BadTable;
	says = "has a kind this server does not know";
	return false;
}

void appendEncoded(std::string &out, const std::string &s)
{
	static const char kHex[] = "0123456789ABCDEF";
	for (size_t i = 0; i < s.size(); ++i)
	{
		const unsigned char c = (unsigned char) s[i];
		const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
		if (plain)
		{
			out += (char) c;
			continue;
		}
		out += '%';
		out += kHex[c >> 4];
		out += kHex[c & 15];
	}
}

bool buildRequest(const Endpoint &ep, const std::vector<JsonMember> &args, std::string &path,
                  std::string &query, std::string &body, coreapi::Error &refused)
{
	std::vector<const Param *> rows;
	bool any_body = false;
	for (size_t i = 0; i < args.size(); ++i)
	{
		const Param *p = paramNamed(ep, args[i].name);
		if (p == NULL)
		{
			refused = routeDeclares(ep, args[i].name)
			                  ? badArg(coreapi::ErrorCode::NoSuchParameter, args[i].name,
			                           "is not an argument of this tool")
			                  : notAnArgument(args[i].name);
			return false;
		}
		for (size_t k = 0; k < i; ++k)
		{
			if (args[k].name == args[i].name)
			{
				refused = badArg(coreapi::ErrorCode::DuplicateParameter, args[i].name, "is given twice");
				return false;
			}
		}
		coreapi::ErrorCode code = coreapi::ErrorCode::BadString;
		const char *says = "";
		if (!kindFits(*p, args[i].kind, code, says))
		{
			refused = badArg(code, args[i].name, says);
			return false;
		}
		any_body = any_body || p->in == In::Body;
		rows.push_back(p);
	}

	path.clear();
	for (const char *cur = ep.path; *cur != '\0';)
	{
		if (*cur != '{')
		{
			path += *cur++;
			continue;
		}
		const char *brace = std::strchr(cur, '}');
		if (brace == NULL)
		{
			refused = coreapi::Error(coreapi::Status::Internal, coreapi::ErrorCode::BadTable,
			                         "this route's path does not close a brace");
			return false;
		}
		const std::string name(cur + 1, brace);
		const std::string *value = NULL;
		for (size_t i = 0; i < args.size() && value == NULL; ++i)
		{
			if (args[i].name == name)
				value = &args[i].text;
		}
		if (value == NULL || value->empty())
		{
			refused = badArg(coreapi::ErrorCode::MissingParameter, name, "is required");
			return false;
		}
		appendEncoded(path, *value);
		cur = brace + 1;
	}

	query.clear();
	body.clear();
	Json j(body);
	if (any_body)
		j.beginObject();
	for (size_t i = 0; i < args.size(); ++i)
	{
		if (rows[i]->in == In::Query)
		{
			if (!query.empty())
				query += '&';
			appendEncoded(query, args[i].name);
			query += '=';
			appendEncoded(query, args[i].text);
			continue;
		}
		if (rows[i]->in != In::Body)
			continue;
		j.key(args[i].name);
		switch (args[i].kind)
		{
			case JsonValueKind::String:
				j.value(args[i].text);
				break;
			case JsonValueKind::Number:
				j.raw(args[i].text.c_str());
				break;
			case JsonValueKind::Bool:
				j.value(args[i].text == "true");
				break;
		}
	}
	if (any_body)
		j.endObject();
	return true;
}

const Param *wholeBodyOf(const Endpoint &ep)
{
	for (size_t i = 0; i < ep.param_count; ++i)
	{
		if (ep.params[i].in == In::BodyList || ep.params[i].in == In::BodyMap)
			return &ep.params[i];
	}
	return NULL;
}

/* The first name among the arguments that holds a NUL, every byte of it; empty where none
   does. The reader of flat objects refuses such a name, which is no argument of any tool. */
std::string nameHoldingNul(const JsonText &args)
{
	JsonValue v;
	if (!parseJson(args, limits().max_json_depth, v) || !v.isObject())
		return std::string();
	const std::vector<std::string> names = v.getMemberNames();
	for (size_t i = 0; i < names.size(); ++i)
	{
		if (names[i].find('\0') != std::string::npos)
			return names[i];
	}
	return std::string();
}

// The whole-body argument comes out as the body; the rest goes back as flat text.
bool takeWholeBody(const Param &p, const JsonText &args, JsonText &rest, std::string &body,
                   coreapi::Error &refused)
{
	JsonValue v;
	if (!parseJson(args, limits().max_json_depth, v) || !v.isObject())
	{
		refused = badArg(coreapi::ErrorCode::BadString, "arguments", "are not one JSON object");
		return false;
	}
	body.clear();
	if (!v.isMember(p.name) || v[p.name].isNull())
	{
		refused = badArg(coreapi::ErrorCode::MissingParameter, p.name, "is required");
		return false;
	}
	const JsonValue &whole = v[p.name];
	const bool list = p.in == In::BodyList;
	bool fits = list ? whole.isArray() : whole.isObject();
	for (JsonValue::const_iterator it = whole.begin(); fits && it != whole.end(); ++it)
		fits = list ? (*it).isString() : ((*it).isString() || (*it).isNumeric() || (*it).isBool());
	if (!fits)
	{
		refused = badArg(coreapi::ErrorCode::BadString, p.name,
		                 list ? "has to be a JSON array of strings" :
		                        "has to be a JSON object of strings, numbers or booleans");
		return false;
	}
	if (!toJson(whole, body))
	{
		refused = badArg(coreapi::ErrorCode::BadString, p.name, "could not be read");
		return false;
	}
	v.removeMember(p.name);
	return toJson(v, rest);
}

coreapi::Result<JsonText> pictureFrom(Response &r)
{
	if (r.code < 200 || r.code > 299)
	{
		if (r.fd >= 0)
			::close(r.fd);
		r.fd = -1;
		return coreapi::fail(errorFromProblem(r));
	}
	// A composed tool already built its own answer; nothing here reads or re-encodes it.
	if (r.fd < 0 && r.content_type == "application/json")
		return coreapi::ok(r.body);
	if (r.content_type != "image/png" && r.content_type != "image/jpeg" && r.content_type != "image/gif" &&
	    r.content_type != "image/webp")
	{
		if (r.fd >= 0)
			::close(r.fd);
		r.fd = -1;
		return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchLogo,
		                     "the picture could not be read");
	}
	/* Asked as the server asks of every file it answers with, so that a picture whose name
	   leads to a file that holds who may reach the box, or into /proc, /sys or /dev, goes
	   out of no tool either. Answered as a picture that cannot be read, which says nothing
	   about why. */
	const FileHeldBack held_back = file_held_back.load();
	if (r.fd >= 0 && (held_back == NULL || held_back(r.fd, r.fd_own_unnamed)))
	{
		::close(r.fd);
		r.fd = -1;
		return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchLogo,
		                     "the picture could not be read");
	}
	const size_t most = kMaxImageText / 4 * 3;
	std::string bytes;
	bool read_failed = false;
	if (r.fd >= 0)
	{
		char buf[16384];
		ssize_t n = 0;
		while (bytes.size() <= most && (n = ::read(r.fd, buf, sizeof(buf))) > 0)
			bytes.append(buf, (size_t) n);
		read_failed = n < 0;
		::close(r.fd);
		r.fd = -1;
	}
	else
		bytes = r.body;
	if (read_failed || bytes.empty())
		return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchLogo,
		                     "the picture could not be read");
	if (bytes.size() > most)
		return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::OutputTooLarge,
		                     "the picture is larger than an answer may carry");
	std::string out;
	Json j(out, 64 + bytes.size() / 3 * 4);
	j.beginObject();
	j.key("mime_type");
	j.value(r.content_type);
	j.key("data");
	j.value(encodeBase64(bytes));
	j.endObject();
	return coreapi::ok(out);
}

// The text an argument was sent with, empty where the call left it out.
std::string argText(const std::vector<JsonMember> &args, const char *name)
{
	for (size_t i = 0; i < args.size(); ++i)
	{
		if (args[i].name == name)
			return args[i].text;
	}
	return std::string();
}

/* What one call carries from its rule to its answer: the whole body the route is sent,
   and the serial of the bouquet a lock is about to be set on. */
struct RuleCall
{
	std::string body;
	uint32_t    serial;
	bool        have_serial;

	RuleCall() : serial(0), have_serial(false) {}
};

/* Only locking: lifting a parental lock stays with the user. Where every bouquet starts
   locked, a lock flag lifts the PIN instead, so there no tool sets one either. The
   bouquet's serial is taken here, before the lock, so that the answer can tell the
   bouquet it counts from one made in its place meanwhile. */
coreapi::Result<void> locksOnly(const std::vector<JsonMember> &args, RuleCall &call)
{
	const coreapi::Result<void> flags_lock = coreapi::channels::bouquetsStartUnlocked();
	if (!flags_lock.ok())
		return flags_lock;
	if (argText(args, "on") == "false")
		return coreapi::fail(coreapi::Status::Denied, coreapi::ErrorCode::UnlockNotOffered,
		                     "no tool lifts a parental lock; this tool only locks a bouquet");
	const coreapi::Result<coreapi::BouquetSnapshot> before =
		coreapi::channels::bouquetSnapshot(argText(args, "bouquet"));
	if (before.ok())
	{
		call.serial = before.value().serial;
		call.have_serial = true;
	}
	return coreapi::ok();
}

/* Where every bouquet starts locked, a PIN entered for a channel frees all channels of its
   bouquet and a flagged bouquet frees its channels outright, so changing what a bouquet
   holds or deleting one is no tool's there either. */
coreapi::Result<void> unlocked(const std::vector<JsonMember> &args, RuleCall &)
{
	const coreapi::Result<void> flags_lock = coreapi::channels::bouquetsStartUnlocked();
	if (!flags_lock.ok())
		return flags_lock;
	return coreapi::channels::bouquetUnlocked(argText(args, "bouquet"));
}

/* A delete keeps the channels the box knows from this bouquet alone, and the parental lock
   a channel carries of its own, which only another user bouquet keeps past a restart. */
coreapi::Result<void> unlockedAndKept(const std::vector<JsonMember> &args, RuleCall &call)
{
	const coreapi::Result<void> open = unlocked(args, call);
	if (!open.ok())
		return open;
	const std::string name = argText(args, "bouquet");
	const coreapi::Result<void> kept = coreapi::channels::deleteKeepsChannels(name);
	if (!kept.ok())
		return kept;
	return coreapi::channels::deleteKeepsOwnLocks(name);
}

/* A list keeps the parental lock a channel carries of its own, as a delete does. Decided only
   on a mode and a list the route reads as such, the mode spelled as the route's set has it:
   anything else the route refuses with its own code before it writes, and that refusal is the
   one to give. */
coreapi::Result<void> unlockedAndLocksKept(const std::vector<JsonMember> &args, RuleCall &call)
{
	const coreapi::Result<void> open = unlocked(args, call);
	if (!open.ok())
		return open;
	const std::string mode = argText(args, "mode");
	if (mode != "tv" && mode != "radio")
		return coreapi::ok();
	coreapi::ChannelIdList ids;
	if (readBouquetChannels(call.body, ids) != ChannelBodyRead::Ok)
		return coreapi::ok();
	return coreapi::channels::listKeepsOwnLocks(argText(args, "bouquet"), ids,
	                                            (mode == "radio") ? coreapi::channels::Mode::Radio
	                                                              : coreapi::channels::Mode::Tv);
}

/* What a tool may not do to a bouquet that a person may. A parental lock is the user's:
   a tool locks, but neither lifts a lock nor changes the channels of a locked bouquet or
   deletes it, nor takes a channel's own lock out of the last user bouquet that keeps it
   past a restart. And a person deletes a bouquet whose channels the box knows from it
   alone in a page that asks first; a model may not have asked anybody. Asked under the
   lock every bouquet change takes, held until the route has written. */
struct BouquetRule
{
	Method      method;
	const char *path;
	coreapi::Result<void> (*check)(const std::vector<JsonMember> &args, RuleCall &call);
	// Applied to the route's answer once it succeeded; NULL hands that on as it is.
	coreapi::Result<JsonText> (*after)(const std::vector<JsonMember> &args, const JsonText &answer,
	                                   RuleCall &call);
};

/* What a lock reaches and whether it changes anything yet.

   covers is the number of channels of the locked bouquet, each of which now counts as
   locked wherever it is picked from. It is said only where the bouquet read after the
   lock is the one read before it, by its serial, and carries the flag: a bouquet made
   again in its place, renamed or unlocked meanwhile, a name two bouquets share and a list
   being rebuilt leave it out, and the lock is done all the same.

   With the PIN prompt set to never the box asks for no PIN at all, so a lock it took
   changes nothing yet and the answer says that as well. Any other prompt, and one that
   cannot be read, adds nothing: the flag is set either way. */
coreapi::Result<JsonText> lockNotice(const std::vector<JsonMember> &args, const JsonText &answer,
                                     RuleCall &call)
{
	bool covered = false;
	uint32_t covers = 0;
	if (call.have_serial)
	{
		const coreapi::Result<coreapi::BouquetSnapshot> now =
			coreapi::channels::bouquetSnapshot(argText(args, "bouquet"));
		if (now.ok() && now.value().serial == call.serial && now.value().locked)
		{
			covered = true;
			covers = now.value().count;
		}
	}
	const bool never = coreapi::channels::pinPromptNever();
	if (!covered && !never)
		return coreapi::ok(answer);
	std::string out;
	Json j(out, 256);
	j.beginObject();
	j.key("status");
	j.value("done");
	if (covered)
	{
		j.key("covers");
		j.value((unsigned long) covers);
	}
	if (never)
	{
		j.key("asks_pin");
		j.value(false);
		j.key("why");
		j.value("The box's parental PIN prompt is set to never, so it asks for no PIN at all; the lock "
		        "takes effect once the user turns the prompt on in the box's parental settings.");
	}
	j.endObject();
	return coreapi::ok(out);
}

const BouquetRule kBouquetRules[] = {
	{ Put,    "/api/v1/bouquets/{bouquet}/locked",   &locksOnly,            &lockNotice },
	{ Put,    "/api/v1/bouquets/{bouquet}/channels", &unlockedAndLocksKept, NULL },
	{ Delete, "/api/v1/bouquets/{bouquet}",          &unlockedAndKept,      NULL },
};

const BouquetRule *bouquetRuleFor(const Endpoint &ep)
{
	for (size_t i = 0; i < sizeof(kBouquetRules) / sizeof(kBouquetRules[0]); ++i)
	{
		if (kBouquetRules[i].method == ep.method && std::strcmp(kBouquetRules[i].path, ep.path) == 0)
			return &kBouquetRules[i];
	}
	return NULL;
}

typedef std::vector<std::pair<std::string, std::string> > Bound;

// The value the route binds for name, empty where it binds none.
std::string boundValue(const Bound &bound, const char *name)
{
	for (size_t i = 0; i < bound.size(); ++i)
	{
		if (bound[i].first == name)
			return bound[i].second;
	}
	return std::string();
}

/* Whether s lists name, which first has to be an id a plugin can have; refused says why not.
   The name is quoted only once it holds nothing but the characters an id may. */
bool pluginListed(const AllowlistSnapshot &s, const std::string &name, coreapi::Error &refused)
{
	const char *fault = pluginIdFault(name);
	if (fault != NULL)
	{
		refused = coreapi::Error(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadName,
		                         std::string("that is no plugin id: it ") + fault);
		return false;
	}
	if (!s.listsPlugin(name))
	{
		refused = coreapi::Error(coreapi::Status::Denied, coreapi::ErrorCode::PluginNotAllowed,
		                         "the owner has not opened the plugin " + name + " to AI clients");
		return false;
	}
	return true;
}

/* The owner's allowlists as one call was admitted by, in the forms the routes ask them in:
   every key a write of settings would change, once the route knows them all, and the plugin
   a start names, as the route is handed it. */
class AllowlistLimit : public coreapi::settings::WriteLimit, public coreapi::plugins::StartLimit
{
public:
	explicit AllowlistLimit(const AllowlistSnapshot &s) : snapshot_(s) {}

	bool admits(const std::string &section, const std::string &key, std::string &why) const
	{
		return keyAdmission(snapshot_, section, key, &why) == KeyAdmission::Admitted;
	}

	bool admits(const std::string &name, std::string &why) const
	{
		coreapi::Error refused;
		if (pluginListed(snapshot_, name, refused))
			return true;
		why = refused.message;
		return false;
	}

private:
	const AllowlistSnapshot &snapshot_;
};

/* A section only where the settings declare it and the owner opened it to AI clients, and
   then every key the body sends only where its row is open to them. The section is the one
   the route binds out of the path it is sent and the keys are those of the body it is sent;
   a body that cannot be read is refused. A key the section does not carry is answered as the
   route answers it, and neither that answer nor any other quotes a key nothing declares. */
coreapi::Result<void> settingsOpen(const AllowlistSnapshot &s, const Bound &path, const std::string &body)
{
	const std::string section = boundValue(path, "section");
	std::string why;
	switch (sectionAdmission(s, section, &why))
	{
		case SectionAdmission::Admitted:
			break;
		// As the route answers a section nobody declared.
		case SectionAdmission::NotDeclared:
			return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchName, why);
		case SectionAdmission::NeverAllowable:
			return coreapi::fail(coreapi::Status::InvalidArgument, coreapi::ErrorCode::SettingsSectionDenied, why);
		case SectionAdmission::NotListed:
			return coreapi::fail(coreapi::Status::Denied, coreapi::ErrorCode::SettingsSectionNotAllowed, why);
	}
	std::vector<JsonMember> members;
	if (!readFlatObject(body, members))
		return coreapi::fail(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadString,
		                     "settings could not be read as one flat object, so nothing is written");
	for (size_t i = 0; i < members.size(); ++i)
	{
		switch (keyAdmission(s, section, members[i].name, &why))
		{
			case KeyAdmission::Admitted:
				break;
			case KeyAdmission::NotInSection:
				return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::UnknownSetting, why);
			case KeyAdmission::SectionNotAdmitted:
			case KeyAdmission::DeniedByName:
			case KeyAdmission::RowDenied:
				return coreapi::fail(coreapi::Status::InvalidArgument, coreapi::ErrorCode::SettingsSectionDenied,
				                     why);
		}
	}
	return coreapi::ok();
}

/* A plugin only where its id is one a plugin can have, the owner opened it to AI clients and
   the box has it installed under exactly that name, judged on the name the route binds. A list
   of plugins that cannot be read refuses. */
coreapi::Result<void> pluginOpen(const AllowlistSnapshot &s, const Bound &path, const std::string &)
{
	const std::string name = boundValue(path, "name");
	coreapi::Error refused;
	if (!pluginListed(s, name, refused))
		return coreapi::fail(refused);
	const coreapi::Result<coreapi::PluginList> installed = coreapi::plugins::list();
	if (!installed.ok())
		return coreapi::fail(installed.error());
	// As the routes that change a plugin answer a name the box has none of.
	if (pluginAdmission(s, name, installed.value()) != PluginAdmission::Admitted)
		return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchName,
		                     "this box has no plugin called " + name);
	return coreapi::ok();
}

/* What a tool may start or change only where the owner opened it to AI clients (toolguard.h,
   gated). Asked once the request is built, on what it carries: the values the route binds out
   of the path it is sent, and the body it is sent. Every call is judged on one snapshot of the
   lists, which it carries into the route as well, so a change of the lists meanwhile counts
   from the next call on. */
struct GateRule
{
	Method      method;
	const char *path;
	coreapi::Result<void> (*open)(const AllowlistSnapshot &s, const Bound &path, const std::string &body);
};

const GateRule kGateRules[] = {
	{ Patch, "/api/v1/settings/{section}",   &settingsOpen },
	{ Post,  "/api/v1/plugins/{name}/start", &pluginOpen },
};

const GateRule *gateRuleFor(const Endpoint &ep)
{
	for (size_t i = 0; i < sizeof(kGateRules) / sizeof(kGateRules[0]); ++i)
	{
		if (kGateRules[i].method == ep.method && std::strcmp(kGateRules[i].path, ep.path) == 0)
			return &kGateRules[i];
	}
	return NULL;
}

/* A refusal never tells a tool to send an argument no tool takes: the clause naming one
   is cut from its words, and what it says before stands. */
coreapi::Error withoutWithheldAdvice(const Endpoint &ep, const coreapi::Error &e)
{
	coreapi::Error out = e;
	size_t count = 0;
	const NeverArgument *never = neverExposedArguments(&count);
	for (size_t i = 0; i < count; ++i)
	{
		if (never[i].method != ep.method || std::strcmp(never[i].path, ep.path) != 0)
			continue;
		const size_t named = out.message.find(never[i].name);
		if (named == std::string::npos)
			continue;
		const size_t clause = out.message.rfind("; ", named);
		out.message.erase(clause == std::string::npos ? 0 : clause);
	}
	return out;
}

/* A result per key (StatusMultiStatus) as text a model can act on: which settings were
   written, so that it does not send them again, and each refused one with its code, its
   detail and the settings it depended on. A refused one is named refused also where the box
   wrote another value in its place to keep two settings together, so what the box holds is
   what read_settings reads. An answer of another shape is handed on as it came. */
std::string partlyWritten(const std::string &body)
{
	const std::string raw = "not every value was written: " + body;
	JsonValue v;
	if (!parseJson(body, limits().max_json_depth, v) || !v.isObject() || !v["results"].isObject())
		return raw;
	const JsonValue &results = v["results"];
	std::string written;
	std::string refused;
	const std::vector<std::string> keys = results.getMemberNames();
	for (size_t i = 0; i < keys.size(); ++i)
	{
		const JsonValue &one = results[keys[i]];
		if (!one.isObject())
			return raw;
		if (!one.isMember("code"))
		{
			written += (written.empty() ? "" : ", ") + keys[i];
			continue;
		}
		refused += (refused.empty() ? "" : ", ") + keys[i] + " (" + one["code"].asString();
		if (one["detail"].isString() && !one["detail"].asString().empty())
			refused += ": " + one["detail"].asString();
		const JsonValue &deps = one["depends_on"];
		for (JsonValue::ArrayIndex d = 0; deps.isArray() && d < deps.size(); ++d)
			refused += (d == 0 ? "; depends on " : ", ") + deps[d].asString();
		refused += ")";
	}
	return "not every value was written. written: " + (written.empty() ? std::string("none") : written) +
	       ". refused: " + (refused.empty() ? std::string("none") : refused) +
	       ". A refused value was not written, also where the box wrote another one in its place to keep two "
	       "settings together; read_settings shows what the box holds now.";
}

coreapi::Result<JsonText> resultFrom(Response &r, const Endpoint &ep, bool image)
{
	if (image)
		return pictureFrom(r);
	if (r.fd >= 0)
	{
		::close(r.fd);
		r.fd = -1;
		return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::BadTable,
		                     "this route answers with a file, which no tool can carry");
	}
	if (!r.stream_argv.empty() || !r.relay_url.empty() || !r.reload_after.empty())
		return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::BadTable,
		                     "this route answers with something that is not a document");
	if (r.code < 200 || r.code > 299)
		return coreapi::fail(errorFromProblem(r));
	// A results object cannot be a tool's declared structured answer.
	if (r.code == StatusMultiStatus)
		return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::SettingNotWritten,
		                     partlyWritten(r.body));
	if (r.body.empty())
		return coreapi::ok(std::string(r.code == StatusAccepted ? "{\"status\":\"accepted\"}"
		                                                        : "{\"status\":\"done\"}"));
	if (ep.schema == NULL)
		return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::BadTable,
		                     "this route answered a document it does not describe");
	return coreapi::ok(r.body);
}

} // namespace

RouteTools::RouteTools(const RouteTable *const *tables, size_t table_count,
                       const RouteTable &composed)
{
	if (!toolsAreSane(tables, table_count, composed, &refusal_))
	{
		if (refusal_.empty())
			refusal_ = "the tools broke a rule";
		return;
	}
	for (size_t t = 0; t < table_count; ++t)
		add(*tables[t]);
	add(composed);
}

const std::string &RouteTools::refusal() const
{
	return refusal_;
}

void RouteTools::add(const RouteTable &t)
{
	for (size_t i = 0; i < t.tool_count; ++i)
	{
		Entry e;
		e.route = flaggedRoute(t, t.tools[i]);
		e.table = &t;
		e.flag = &t.tools[i];
		e.def = toolFor(*e.route, t.tools[i]);
		e.def.group = groupOfTool(e.def.name);
		if (isSettingsSchemaRoute(*e.route))
			e.def.output = withSettingsIndex(e.def.output);
		entries_.push_back(e);
	}
}

const RouteTools::Entry *RouteTools::find(const std::string &name) const
{
	for (size_t i = 0; i < entries_.size(); ++i)
	{
		if (entries_[i].def.name == name)
			return &entries_[i];
	}
	return NULL;
}

std::vector<ToolDef> RouteTools::list()
{
	std::vector<ToolDef> out;
	for (size_t i = 0; i < entries_.size(); ++i)
		out.push_back(entries_[i].def);
	return out;
}

bool RouteTools::offers(const Caller &c, const char *name) const
{
	const Entry *e = find(name);
	return e != NULL && (e->def.group & c.groups) != 0 && (int) c.level >= (int) e->def.level;
}

std::string RouteTools::hint(const std::string &name, coreapi::ErrorCode code) const
{
	const Entry *e = find(name);
	if (e == NULL)
		return std::string();
	const char *text = retryHint(code, *e->route);
	return text != NULL ? std::string(text) : std::string();
}

coreapi::Result<JsonText> RouteTools::call(const Caller &c, const std::string &name,
                                           const JsonText &args)
{
	const Entry *e = find(name);
	if (e == NULL)
		return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchTool,
		                     "no tool is called " + name);
	if ((int) c.level < (int) e->def.level)
		return coreapi::fail(coreapi::Status::Denied, coreapi::ErrorCode::NotPermitted,
		                     std::string("this tool needs the ") + authLevelName(e->def.level) + " scope");

	if (isSettingsSchemaRoute(*e->route) && asksSettingsIndex(args))
		return settingsIndex(offers(c, "read_settings"), offers(c, "write_settings"));

	JsonText flat = args;
	std::string whole_body;
	const Param *whole = wholeBodyOf(*e->route);
	if (whole != NULL)
	{
		coreapi::Error refused_whole;
		if (!takeWholeBody(*whole, args, flat, whole_body, refused_whole))
			return coreapi::fail(refused_whole);
	}

	// Clients send null for an argument they leave out.
	std::vector<JsonMember> members;
	if (!readFlatObject(flat, members, true))
	{
		// The reader takes no name holding a NUL, and no route declares one.
		const std::string held = nameHoldingNul(flat);
		if (!held.empty())
			return coreapi::fail(notAnArgument(held));
		return coreapi::fail(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadString,
		                     "the arguments are not one flat object of strings, numbers and booleans");
	}

	std::string path;
	std::string query;
	std::string body;
	coreapi::Error refused;
	if (!buildRequest(*e->route, members, path, query, body, refused))
		return coreapi::fail(refused);
	if (whole != NULL)
		body = whole_body;

	if (e->flag != NULL && e->flag->defaults != NULL)
	{
		const std::string all = e->flag->defaults;
		size_t at = 0;
		while (at < all.size())
		{
			size_t end = all.find('&', at);
			if (end == std::string::npos)
				end = all.size();
			const std::string pair = all.substr(at, end - at);
			const std::string flag_name = pair.substr(0, pair.find('='));
			bool given = false;
			for (size_t i = 0; i < members.size() && !given; ++i)
				given = members[i].name == flag_name;
			if (!given)
				query += (query.empty() ? "" : "&") + pair;
			at = end + 1;
		}
	}

	/* A route offered only through the owner's allowlists is never run without its rule, so a
	   gated route nothing here checks is refused rather than opened. The rule judges the
	   request as it is sent, on one snapshot of the lists; the same snapshot goes into the
	   route, which holds every key it would write to it once more. */
	const GateRule *gate = gateRuleFor(*e->route);
	if (gate == NULL && gated(e->route->method, e->route->path))
		return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::BadTable,
		                     "this tool is offered only through the owner's allowlists, and nothing checks them");
	const AllowlistSnapshot admitted = (gate != NULL) ? allowlistSnapshot() : AllowlistSnapshot();
	if (gate != NULL)
	{
		Bound bound;
		if (!boundPathValues(*e->route, path, bound))
			return coreapi::fail(coreapi::Status::Internal, coreapi::ErrorCode::BadTable,
			                     "the path built for this tool is not one its route takes");
		const coreapi::Result<void> open = gate->open(admitted, bound, body);
		if (!open.ok())
			return coreapi::fail(open.error());
	}
	const AllowlistLimit limit(admitted);
	// Every request this runs is a tool call; one a gate admitted carries what it was admitted by.
	ToolCall marked;
	if (gate != NULL)
	{
		marked.settings_limit = &limit;
		marked.plugin_limit = &limit;
	}

	const BouquetRule *rule = bouquetRuleFor(*e->route);
	coreapi::channels::BouquetsHeld held(rule != NULL);
	// Before the rule, so a refusal of the rule's own does not win over this one.
	if (!held.admitted())
		return coreapi::fail(coreapi::channels::editedAtBox().error());
	RuleCall call;
	if (rule != NULL)
	{
		call.body = body;
		const coreapi::Result<void> may = rule->check(members, call);
		if (!may.ok())
			return coreapi::fail(may.error());
	}

	// Only this route can match, so no value steers the call to a sibling.
	const RouteTable one = { HTTPD_TABLE_N(e->table->tag, e->route, 1) };
	/* What this call writes is written for this client, so a value the box cannot
	   carry out later reaches this client's next answer. */
	const coreapi::WriterScope writer("mcp:" + c.client_id);
	Response r = dispatchIn(one, e->route->method, path, query, body, std::string(), c.level,
	                        std::string(), std::string(), std::string(), std::string(),
	                        std::string(), NULL, c.user, &marked);
	const coreapi::Result<JsonText> got = resultFrom(r, *e->route, e->flag != NULL && e->flag->image);
	if (got.ok())
		return (rule != NULL && rule->after != NULL) ? rule->after(members, got.value(), call) : got;
	return coreapi::fail(withoutWithheldAdvice(*e->route, got.error()));
}

std::vector<std::pair<Method, std::string> > gateRuleRoutes()
{
	std::vector<std::pair<Method, std::string> > out;
	for (size_t i = 0; i < sizeof(kGateRules) / sizeof(kGateRules[0]); ++i)
		out.push_back(std::make_pair(kGateRules[i].method, std::string(kGateRules[i].path)));
	return out;
}

void setFileHeldBack(FileHeldBack f)
{
	file_held_back.store(f);
}

} // namespace mcp
} // namespace httpd
