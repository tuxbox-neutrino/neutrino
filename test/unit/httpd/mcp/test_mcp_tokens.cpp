/*
 * test_mcp_tokens.cpp - the tokens and the switches of the AI access
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Every case writes the access file of a directory of its own, loads it the
 * way the program does on its way up, and makes, changes and revokes clients
 * through the functions the management routes call, and switches the access
 * on and off the same way. What a token is checked against and what a switch
 * says are read back out of that file by the reader the program uses.
 */

#include "support/catch.hpp"

#include <config.h>

#include "httpd/auth.h"
#include "httpd/http.h"
#include "httpd/nhttpd_bridge.h"
#include "httpd/router.h"
#include "httpd/webconfig.h"
#include "httpd/mcp/endpoint.h"
#include "httpd/mcp/mcpfakes.h"
#include "httpd/mcp/tokens.h"
#include "httpd/mcp/toolgroups.h"
#include "httpd/mcp/wiring.h"

#include "coreapi/base/accessfiles.h"
#include "coreapi/base/errors.h"
#include "coreapi/base/settingswrites.h"
#include "coreapi/box/storage_internal.h"

#include "yprotect.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using httpd::mcp::Client;
using httpd::mcp::NewClient;

namespace
{

const char kLines[] = "# kept as it stands\nusername=owner\nlan_read=10.0.0.0/8\n";

// What a token answers that does not count: no group set can be this.
const unsigned kNotCounted = ~0u;

void writeText(const std::string &path, const std::string &text)
{
	std::ofstream f(path.c_str(), std::ios::out | std::ios::trunc);
	REQUIRE(f.good());
	f << text;
	f.close();
}

std::string textOf(const std::string &path)
{
	std::ifstream f(path.c_str());
	std::ostringstream out;
	out << f.rdbuf();
	return out.str();
}

// What the file says under mcp_tokens, and empty where no line names it.
std::string tokensValue(const std::string &text)
{
	const std::string key = "mcp_tokens=";
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
	{
		if (line.compare(0, key.size(), key) == 0)
			return line.substr(key.size());
	}
	return std::string();
}

size_t linesNaming(const std::string &text, const std::string &key)
{
	size_t n = 0;
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
		n += (line.compare(0, key.size() + 1, key + "=") == 0) ? 1 : 0;
	return n;
}

bool anyProblemMentions(const std::string &needle)
{
	const std::vector<std::string> p = httpd::configProblems();
	for (size_t i = 0; i < p.size(); ++i)
	{
		if (p[i].find(needle) != std::string::npos)
			return true;
	}
	return false;
}

std::vector<std::string> fieldsOf(const std::string &entry)
{
	std::vector<std::string> out;
	size_t at = 0;
	for (;;)
	{
		const size_t semi = entry.find(';', at);
		out.push_back(entry.substr(at, semi == std::string::npos ? std::string::npos : semi - at));
		if (semi == std::string::npos)
			return out;
		at = semi + 1;
	}
}

bool lowerHex(const std::string &s)
{
	for (size_t i = 0; i < s.size(); ++i)
	{
		const char c = s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
			return false;
	}
	return !s.empty();
}

/* A directory of the case's own with the access file in it under the name the box gives it,
   loaded as the program loads it. Everything the module holds is forgotten on the way in and
   on the way out, and so is every seam a case set. */
struct AccessBox
{
	std::string dir;
	std::string path;

	explicit AccessBox(const std::string &text = kLines)
	{
		httpd::mcp::forgetAccessForTest();
		char made[] = "/tmp/test_mcp_tokens_XXXXXX";
		REQUIRE(::mkdtemp(made) != NULL);
		dir = made;
		path = dir + "/nhttpd-access.conf";
		writeText(path, text);
		REQUIRE(httpd::load(path));
	}

	~AccessBox()
	{
		httpd::setBeforeReplaceForTest(NULL);
		coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
		httpd::setConfigForTest(httpd::defaultWebConfig());
		httpd::mcp::forgetAccessForTest();
		::unlink(httpd::workingFile(path).c_str());
		::unlink(path.c_str());
		::rmdir(dir.c_str());
	}

private:
	AccessBox(const AccessBox &);
	AccessBox &operator=(const AccessBox &);
};

// The directory the storage layer keeps the access stores in, pointed at a case's own.
struct StoreDir
{
	const char *was;

	explicit StoreDir(const std::string &dir) : was(coreapi::storage::internal::access_store_dir)
	{
		coreapi::storage::internal::access_store_dir = dir.c_str();
	}
	~StoreDir() { coreapi::storage::internal::access_store_dir = was; }

private:
	StoreDir(const StoreDir &);
	StoreDir &operator=(const StoreDir &);
};

// Thaws what a case froze however it ends.
struct Frozen
{
	Frozen() { coreapi::SettingsWrite::freeze(); }
	~Frozen() { coreapi::SettingsWrite::thaw(); }
};

NewClient made(const std::string &name, unsigned scopes = httpd::mcp::ScopeRead,
               unsigned groups = httpd::mcp::kDefaultGroups)
{
	const coreapi::Result<NewClient> r = httpd::mcp::createClient(name, scopes, groups);
	REQUIRE(r.ok());
	return r.value();
}

coreapi::Result<httpd::mcp::Caller> verified(const std::string &token, httpd::Origin origin = httpd::Origin::Lan)
{
	return httpd::mcp::verifyHomeToken(token, origin, std::string());
}

bool counts(const std::string &token)
{
	return verified(token).ok();
}

// The groups the token is answered with, and kNotCounted where it does not count.
unsigned groupsOf(const std::string &token)
{
	const coreapi::Result<httpd::mcp::Caller> who = verified(token);
	return who.ok() ? who.value().groups : kNotCounted;
}

} // namespace

TEST_CASE("a client's token is handed out once and the file keeps what finds it again and no more", "[mcp][tokens]")
{
	AccessBox box;
	httpd::mcp::setTokenClocksForTest(1764288000);
	const std::string name = "Living room, TV; #1 = 100% +plus";
	const NewClient c = made(name, httpd::mcp::ScopeRead | httpd::mcp::ScopeWrite,
	                         httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers);

	REQUIRE(c.token.size() == 68u);
	REQUIRE(c.token.compare(0, 4, "mcp_") == 0);
	REQUIRE(lowerHex(c.token.substr(4)));
	CHECK(c.client.id.size() == 16u);
	CHECK(lowerHex(c.client.id));
	CHECK(c.client.name == name);
	CHECK(c.client.scopes == (httpd::mcp::ScopeRead | httpd::mcp::ScopeWrite));
	CHECK(c.client.groups == (httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers));
	CHECK(c.client.created == 1764288000);
	CHECK(c.client.last_used == 0);

	// the token is nowhere in the file, nor any part of it beyond the lookup prefix
	const std::string text = textOf(box.path);
	CHECK(text.find(c.token) == std::string::npos);
	CHECK(text.find(c.token.substr(4)) == std::string::npos);
	CHECK(text.find(c.token.substr(12)) == std::string::npos);
	CHECK(text.find(c.token.substr(12, 16)) == std::string::npos);
	CHECK(text.find("# kept as it stands\nusername=owner\nlan_read=10.0.0.0/8\n") == 0);
	CHECK(linesNaming(text, "mcp_tokens") == 1u);

	// one entry of seven fields; the name is escaped so that nothing in it splits the line
	const std::string value = tokensValue(text);
	CHECK(value.find(',') == std::string::npos);
	CHECK(value.find('#') == std::string::npos);
	CHECK(value.find(' ') == std::string::npos);
	const std::vector<std::string> f = fieldsOf(value);
	REQUIRE(f.size() == 7u);
	CHECK(f[0] == c.client.id);
	CHECK(f[1] == "Living%20room%2C%20TV%3B%20%231%20%3D%20100%25%20%2Bplus");
	CHECK(f[2] == "read+write");
	CHECK(f[3] == "programme+timers");
	CHECK(f[4] == "1764288000");
	CHECK(f[5] == c.token.substr(4, 8));
	CHECK(f[6].size() == 64u);
	CHECK(lowerHex(f[6]));

	// what the token answers, and once more after the file was read again
	httpd::mcp::setTokenClocksForTest(1764288100);
	{
		const coreapi::Result<httpd::mcp::Caller> who = verified(c.token);
		REQUIRE(who.ok());
		CHECK(who.value().client_id == c.client.id);
		CHECK(who.value().user == name);
		CHECK(who.value().level == httpd::AuthLevel::Write);
		CHECK_FALSE(who.value().external);
		CHECK(who.value().groups == (httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers));
	}
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	const std::vector<Client> listed = httpd::mcp::listClients();
	REQUIRE(listed.size() == 1u);
	CHECK(listed[0].id == c.client.id);
	CHECK(listed[0].name == name);
	CHECK(listed[0].scopes == c.client.scopes);
	CHECK(listed[0].groups == c.client.groups);
	CHECK(listed[0].created == 1764288000);
	// a reload is no start: when it was last used stays, and in memory only
	CHECK(listed[0].last_used == 1764288100);
	CHECK(textOf(box.path).find("1764288100") == std::string::npos);
	CHECK(counts(c.token));

	// a start knows of no use before it
	httpd::mcp::forgetAccessForTest();
	REQUIRE(httpd::load(box.path));
	REQUIRE(httpd::mcp::listClients().size() == 1u);
	CHECK(httpd::mcp::listClients()[0].last_used == 0);
	CHECK(counts(c.token));
}

TEST_CASE("a line naming the tokens in a way the reader cannot use leaves no client at all", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient c = made("kitchen");
	const std::string value = tokensValue(textOf(box.path));
	REQUIRE_FALSE(value.empty());

	const std::string unusable[] = {
		"mcp_tokens=" + value + " # the kitchen\n",
		"MCP_TOKENS=" + value + "\n",
		" mcp_tokens = " + value + "\n",
	};
	for (size_t i = 0; i < sizeof(unusable) / sizeof(unusable[0]); ++i)
	{
		INFO("line " << i);
		writeText(box.path, kLines + unusable[i]);
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::mcp::listClients().empty());
		CHECK_FALSE(counts(c.token));
		CHECK(anyProblemMentions("mcp_tokens"));
		CHECK_FALSE(anyProblemMentions(c.client.id));
	}

	// a line naming none and a file naming no line are no clients, and nothing to say
	writeText(box.path, std::string(kLines) + "mcp_tokens=\n");
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::listClients().empty());
	CHECK(httpd::configProblems().empty());
	writeText(box.path, kLines);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::listClients().empty());
	CHECK(httpd::configProblems().empty());

	// and the line read back as it was written gives the client back
	writeText(box.path, std::string(kLines) + "mcp_tokens=" + value + "\n");
	REQUIRE(httpd::load(box.path));
	CHECK(counts(c.token));
}

TEST_CASE("an entry that does not read back as the box writes one is dropped and named by its number", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient bad = made("Bedroom");
	const NewClient good = made("Study");
	const std::string value = tokensValue(textOf(box.path));
	REQUIRE(value.find(',') != std::string::npos);
	const std::string first = value.substr(0, value.find(','));
	const std::string second = value.substr(value.find(',') + 1);
	const std::vector<std::string> fields = fieldsOf(first);
	REQUIRE(fields.size() == 7u);

	struct Change
	{
		size_t      field;
		std::string text;
	};
	const Change changes[] = {
		{ 0, fields[0].substr(1) },                  // an id one short
		{ 0, "0123456789ABCDEF" },                   // an id in upper case
		{ 1, "Bed%G0room" },                         // an escape that is none
		{ 1, "Bed%2" },                              // an escape cut short
		{ 1, "Bed room" },                           // a byte left unescaped
		{ 1, "Bed%0Aroom" },                         // a control character
		{ 1, "" },                                   // no name
		{ 2, "" },                                   // no scope
		{ 2, "read+admin" },                         // a scope there is not
		{ 2, "read++write" },                        // an empty word
		{ 3, "programme+everything" },               // a group there is not
		{ 4, "12a" },                                // no number of seconds
		{ 4, "" },
		{ 5, fields[5].substr(0, 7) },               // a prefix one short
		{ 6, fields[6].substr(1) },                  // a digest one short
		{ 6, fields[6].substr(0, 63) + "G" },        // a digest that is not hexadecimal
	};
	for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i)
	{
		INFO("change " << i);
		std::vector<std::string> f = fields;
		f[changes[i].field] = changes[i].text;
		std::string entry;
		for (size_t k = 0; k < f.size(); ++k)
			entry += (k == 0 ? std::string() : std::string(";")) + f[k];
		writeText(box.path, std::string(kLines) + "mcp_tokens=" + entry + "," + second + "\n");
		REQUIRE(httpd::load(box.path));
		const std::vector<Client> left = httpd::mcp::listClients();
		REQUIRE(left.size() == 1u);
		CHECK(left[0].id == good.client.id);
		CHECK_FALSE(counts(bad.token));
		CHECK(counts(good.token));
		CHECK(anyProblemMentions("mcp_tokens: entry 1 "));
		// nothing of what the entry holds is repeated
		CHECK_FALSE(anyProblemMentions("Bed"));
		CHECK_FALSE(anyProblemMentions(fields[6].substr(0, 16)));
	}

	// a field more, a field less, an empty entry, and an id an entry before it carries
	const std::string others[] = {
		first + ";x," + second,
		first.substr(0, first.rfind(';')) + "," + second,
		"," + second,
	};
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
	{
		INFO("line " << i);
		writeText(box.path, std::string(kLines) + "mcp_tokens=" + others[i] + "\n");
		REQUIRE(httpd::load(box.path));
		REQUIRE(httpd::mcp::listClients().size() == 1u);
		CHECK(anyProblemMentions("mcp_tokens: entry 1 "));
	}
	writeText(box.path, std::string(kLines) + "mcp_tokens=" + second + "," + second + "\n");
	REQUIRE(httpd::load(box.path));
	REQUIRE(httpd::mcp::listClients().size() == 1u);
	CHECK(anyProblemMentions("mcp_tokens: entry 2 "));
}

TEST_CASE("thirty two clients with the longest names go through the reader, and a thirty third is refused", "[mcp][tokens]")
{
	AccessBox box;
	std::vector<NewClient> all;
	for (unsigned i = 0; i < httpd::mcp::kMaxClients; ++i)
	{
		// 64 bytes of UTF-8, each of them three characters in the file
		std::string name;
		for (int k = 0; k < 31; ++k)
			name += "\xc3\xa4";
		name += '\xc3';
		name += (char) (0x80 + i);
		REQUIRE(name.size() == httpd::mcp::kMaxClientNameBytes);
		REQUIRE(httpd::mcp::clientNameUsable(name));
		all.push_back(made(name, httpd::mcp::kAllScopes, httpd::mcp::kAllGroups));
	}

	const std::string before = textOf(box.path);
	const coreapi::Result<NewClient> more = httpd::mcp::createClient("one more", httpd::mcp::ScopeRead, 0);
	REQUIRE_FALSE(more.ok());
	CHECK(more.error().status == coreapi::Status::Conflict);
	CHECK(more.error().code == coreapi::ErrorCode::NoRoomForAResult);
	CHECK(textOf(box.path) == before);
	CHECK(httpd::mcp::listClients().size() == httpd::mcp::kMaxClients);

	// read back by the reader a start uses: every name and every token as made
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	const std::vector<Client> listed = httpd::mcp::listClients();
	REQUIRE(listed.size() == httpd::mcp::kMaxClients);
	for (size_t i = 0; i < all.size(); ++i)
	{
		INFO("client " << i);
		CHECK(listed[i].id == all[i].client.id);
		CHECK(listed[i].name == all[i].client.name);
		CHECK(listed[i].scopes == httpd::mcp::kAllScopes);
		CHECK(listed[i].groups == httpd::mcp::kAllGroups);
		const coreapi::Result<httpd::mcp::Caller> who = verified(all[i].token);
		REQUIRE(who.ok());
		CHECK(who.value().client_id == all[i].client.id);
		CHECK(who.value().level == httpd::AuthLevel::System);
	}

	// a file naming more than that is read as far as that
	const std::string value = tokensValue(before);
	std::string extra = value.substr(0, value.find(','));
	extra.replace(0, 16, "00000000000000ff");
	writeText(box.path, std::string(kLines) + "mcp_tokens=" + value + "," + extra + "\n");
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::listClients().size() == httpd::mcp::kMaxClients);
	CHECK(anyProblemMentions("more tokens than this reads"));
}

TEST_CASE("a revocation and a change of groups act on the next verification", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code", httpd::mcp::ScopeWrite);
	const NewClient b = made("Home Assistant");

	CHECK(groupsOf(a.token) == httpd::mcp::kDefaultGroups);

	const coreapi::Result<Client> timers = httpd::mcp::setClientGroups(a.client.id, httpd::mcp::GroupTimers);
	REQUIRE(timers.ok());
	CHECK(timers.value().groups == httpd::mcp::GroupTimers);
	CHECK(groupsOf(a.token) == httpd::mcp::GroupTimers);
	const std::string value = tokensValue(textOf(box.path));
	CHECK(fieldsOf(value.substr(0, value.find(',')))[3] == "timers");

	// no group at all is a token that verifies and is offered nothing
	REQUIRE(httpd::mcp::setClientGroups(a.client.id, 0).ok());
	CHECK(groupsOf(a.token) == 0u);

	REQUIRE(httpd::mcp::revokeClient(a.client.id).ok());
	const coreapi::Result<httpd::mcp::Caller> gone = verified(a.token);
	REQUIRE_FALSE(gone.ok());
	CHECK(gone.error().code == coreapi::ErrorCode::NotPermitted);
	CHECK(counts(b.token));
	REQUIRE(httpd::mcp::listClients().size() == 1u);
	CHECK(httpd::mcp::listClients()[0].id == b.client.id);
	CHECK(textOf(box.path).find(a.client.id) == std::string::npos);

	// and after the file was read again
	REQUIRE(httpd::load(box.path));
	CHECK_FALSE(counts(a.token));
	CHECK(counts(b.token));

	// an id no client has, and groups the table does not carry
	const coreapi::Result<void> again = httpd::mcp::revokeClient(a.client.id);
	REQUIRE_FALSE(again.ok());
	CHECK(again.error().status == coreapi::Status::NotFound);
	CHECK(again.error().code == coreapi::ErrorCode::NoSuchName);
	const coreapi::Result<Client> nobody = httpd::mcp::setClientGroups(a.client.id, httpd::mcp::GroupTimers);
	REQUIRE_FALSE(nobody.ok());
	CHECK(nobody.error().code == coreapi::ErrorCode::NoSuchName);
	const std::string before = textOf(box.path);
	const coreapi::Result<Client> unknown = httpd::mcp::setClientGroups(b.client.id, 1u << 20);
	REQUIRE_FALSE(unknown.ok());
	CHECK(unknown.error().code == coreapi::ErrorCode::UnknownGroup);
	CHECK(textOf(box.path) == before);
	CHECK(groupsOf(b.token) == httpd::mcp::kDefaultGroups);
}

TEST_CASE("a client is made only with a name, scopes and groups it can have", "[mcp][tokens]")
{
	AccessBox box;
	const std::string before = textOf(box.path);
	struct Refused
	{
		std::string         name;
		unsigned            scopes;
		unsigned            groups;
		coreapi::ErrorCode  code;
	};
	const Refused refused[] = {
		{ "", httpd::mcp::ScopeRead, 0, coreapi::ErrorCode::BadString },
		{ std::string(65, 'x'), httpd::mcp::ScopeRead, 0, coreapi::ErrorCode::BadString },
		{ "tab\there", httpd::mcp::ScopeRead, 0, coreapi::ErrorCode::BadString },
		{ "\xff\xfe", httpd::mcp::ScopeRead, 0, coreapi::ErrorCode::BadString },
		{ "no scope", 0, 0, coreapi::ErrorCode::NotAListedValue },
		{ "a scope there is not", 8, 0, coreapi::ErrorCode::NotAListedValue },
		{ "a group there is not", httpd::mcp::ScopeRead, 1u << 20, coreapi::ErrorCode::UnknownGroup },
	};
	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
	{
		INFO("case " << i);
		const coreapi::Result<NewClient> r =
			httpd::mcp::createClient(refused[i].name, refused[i].scopes, refused[i].groups);
		REQUIRE_FALSE(r.ok());
		CHECK(r.error().status == coreapi::Status::InvalidArgument);
		CHECK(r.error().code == refused[i].code);
	}
	CHECK(textOf(box.path) == before);
	CHECK(httpd::mcp::listClients().empty());

	CHECK(httpd::mcp::clientNameUsable(std::string(64, 'x')));
	CHECK(httpd::mcp::clientNameUsable("K\xc3\xbc" "che"));

	unsigned bits = 0;
	REQUIRE(httpd::mcp::readScopeWords("read  system", &bits));
	CHECK(bits == (httpd::mcp::ScopeRead | httpd::mcp::ScopeSystem));
	bits = 99;
	CHECK_FALSE(httpd::mcp::readScopeWords("read admin", &bits));
	CHECK(bits == 99u);
	REQUIRE(httpd::mcp::readScopeWords("", &bits));
	CHECK(bits == 0u);
	const std::vector<std::string> words = httpd::mcp::scopeWords(httpd::mcp::kAllScopes);
	REQUIRE(words.size() == 3u);
	CHECK(words[0] == "read");
	CHECK(words[1] == "write");
	CHECK(words[2] == "system");
	CHECK(httpd::mcp::levelOfScopes(httpd::mcp::ScopeRead | httpd::mcp::ScopeWrite) == httpd::AuthLevel::Write);
	CHECK(httpd::mcp::levelOfScopes(httpd::mcp::ScopeSystem) == httpd::AuthLevel::System);
	CHECK(httpd::mcp::levelOfScopes(0) == httpd::AuthLevel::Public);
}

TEST_CASE("nothing is written while settings put back from an archive wait for the restart, and what takes access away is gone all the same",
          "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code");
	const NewClient b = made("Home Assistant");
	const std::string before = textOf(box.path);
	{
		Frozen frozen;
		const coreapi::Result<NewClient> make = httpd::mcp::createClient("another", httpd::mcp::ScopeRead, 0);
		REQUIRE_FALSE(make.ok());
		CHECK(make.error().status == coreapi::Status::Conflict);
		CHECK(make.error().code == coreapi::ErrorCode::WebserverNotConfigured);
		CHECK(httpd::mcp::listClients().size() == 2u);

		// a group added waits for the file
		const coreapi::Result<Client> added =
			httpd::mcp::setClientGroups(b.client.id, httpd::mcp::kDefaultGroups | httpd::mcp::GroupTimers);
		REQUIRE_FALSE(added.ok());
		CHECK(added.error().status == coreapi::Status::Conflict);
		CHECK(added.error().message.find("restart would") == std::string::npos);
		CHECK(groupsOf(b.token) == httpd::mcp::kDefaultGroups);

		// what is taken away goes at once, and the answer says the file still names it
		const coreapi::Result<Client> narrowed = httpd::mcp::setClientGroups(a.client.id, httpd::mcp::GroupTimers);
		REQUIRE_FALSE(narrowed.ok());
		CHECK(narrowed.error().status == coreapi::Status::Conflict);
		CHECK(narrowed.error().code == coreapi::ErrorCode::WebserverNotConfigured);
		CHECK(narrowed.error().message.find("a restart would give them back") != std::string::npos);
		CHECK(groupsOf(a.token) == 0u);

		const coreapi::Result<void> revoke = httpd::mcp::revokeClient(a.client.id);
		REQUIRE_FALSE(revoke.ok());
		CHECK(revoke.error().status == coreapi::Status::Conflict);
		CHECK(revoke.error().code == coreapi::ErrorCode::WebserverNotConfigured);
		CHECK(revoke.error().message.find("a restart would let it count again") != std::string::npos);
		CHECK_FALSE(counts(a.token));
		REQUIRE(httpd::mcp::listClients().size() == 1u);
		CHECK(httpd::mcp::listClients()[0].id == b.client.id);

		// an id no client has is refused as before, and nothing is said of a token
		const coreapi::Result<void> nobody = httpd::mcp::revokeClient("0123456789abcdef");
		REQUIRE_FALSE(nobody.ok());
		CHECK(nobody.error().status == coreapi::Status::Conflict);
		CHECK(nobody.error().message.find("restart would") == std::string::npos);
	}
	CHECK(textOf(box.path) == before);
	CHECK_FALSE(counts(a.token));
	CHECK(counts(b.token));

	// the file still names what was taken away, and the restart reads it back
	REQUIRE(httpd::load(box.path));
	CHECK(groupsOf(a.token) == httpd::mcp::kDefaultGroups);
	CHECK(groupsOf(b.token) == httpd::mcp::kDefaultGroups);
}

TEST_CASE("nothing is written through a link, nor without a file in use", "[mcp][tokens]")
{
	AccessBox box;
	const std::string link = box.dir + "/link.conf";
	REQUIRE(::symlink(box.path.c_str(), link.c_str()) == 0);
	REQUIRE(httpd::load(link));
	const std::string before = textOf(box.path);

	const coreapi::Result<NewClient> r = httpd::mcp::createClient("through a link", httpd::mcp::ScopeRead, 0);
	::unlink(link.c_str());
	REQUIRE_FALSE(r.ok());
	CHECK(r.error().status == coreapi::Status::Internal);
	CHECK(r.error().code == coreapi::ErrorCode::WebserverNotConfigured);
	CHECK(r.error().message.find("link") != std::string::npos);
	CHECK(textOf(box.path) == before);
	CHECK(httpd::mcp::listClients().empty());

	httpd::setConfigForTest(httpd::defaultWebConfig());
	const coreapi::Result<NewClient> nowhere = httpd::mcp::createClient("no file", httpd::mcp::ScopeRead, 0);
	REQUIRE_FALSE(nowhere.ok());
	CHECK(nowhere.error().code == coreapi::ErrorCode::WebserverNotConfigured);
	CHECK(httpd::mcp::listClients().empty());
}

TEST_CASE("a write leaves the access file its owner's alone, held back by its inode and refused by the file routes", "[mcp][tokens]")
{
	AccessBox box;
	const StoreDir store(box.dir);
	// held back by what the writer kept, and not by a name the server was told
	yprotect::setFiles(std::vector<std::string>());
	REQUIRE(::chmod(box.path.c_str(), 0644) == 0);

	const NewClient a = made("Claude Code");
	for (int round = 0; round < 2; ++round)
	{
		INFO("round " << round);
		if (round == 1)
			REQUIRE(httpd::mcp::revokeClient(a.client.id).ok());

		struct stat st;
		REQUIRE(::stat(box.path.c_str(), &st) == 0);
		CHECK((st.st_mode & 07777) == 0600);
		CHECK(coreapi::accessfiles::held(st.st_dev, st.st_ino));

		// a second name of the new file goes out of no answer
		const std::string second = box.dir + "/second.conf";
		REQUIRE(::link(box.path.c_str(), second.c_str()) == 0);
		const int fd = ::open(second.c_str(), O_RDONLY | O_CLOEXEC);
		::unlink(second.c_str());
		REQUIRE(fd >= 0);
		CHECK(yprotect::isProtected(fd));
		CHECK(nhttpd_bridge::heldBack(fd, false));
		::close(fd);

		const httpd::Response r = httpd::dispatch(httpd::Get, "/api/v1/storage/file", "path=" + box.path, "",
		                                          "127.0.0.1", httpd::AuthLevel::System);
		CHECK(r.code == httpd::StatusBadRequest);
		CHECK(r.body.find("access-store") != std::string::npos);
	}
}

namespace
{

// What a case looks at while a write stands between its new content and the file's place.
struct AtTheWrite
{
	std::string       token;
	bool              looked;
	bool              counted;
	unsigned          groups;
	size_t            clients;
	std::atomic<bool> answered;

	AtTheWrite() : looked(false), counted(false), groups(0), clients(0), answered(false) {}

	void reset(const std::string &t)
	{
		token = t;
		looked = false;
		counted = false;
		groups = 0;
		clients = 0;
		answered = false;
	}
};

AtTheWrite *at_the_write = NULL;

void lookAtTheWrite(const std::string &)
{
	AtTheWrite &w = *at_the_write;
	w.looked = true;
	w.clients = httpd::mcp::listClients().size();
	/* Asked from a thread of its own while this one holds AccountLock: a verification that
	   waited for that lock would not answer before the write is done. */
	std::atomic<bool> done(false);
	bool counted = false;
	unsigned groups = 0;
	const std::string token = w.token;
	std::thread other([&done, &counted, &groups, &token]() {
		const coreapi::Result<httpd::mcp::Caller> who = verified(token);
		counted = who.ok();
		groups = who.ok() ? who.value().groups : 0u;
		done = true;
	});
	for (int i = 0; i < 200 && !done; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	w.answered = done.load();
	other.join();
	w.counted = counted;
	w.groups = groups;
}

// Takes the seam back however a case ends.
struct LookingAtTheWrite
{
	explicit LookingAtTheWrite(AtTheWrite &w)
	{
		at_the_write = &w;
		httpd::setBeforeReplaceForTest(lookAtTheWrite);
	}
	~LookingAtTheWrite()
	{
		httpd::setBeforeReplaceForTest(NULL);
		at_the_write = NULL;
	}
};

} // namespace

TEST_CASE("what a write takes away is out of effect before the file says so, what it adds only after", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code");
	const NewClient b = made("Home Assistant", httpd::mcp::ScopeRead, httpd::mcp::GroupProgramme);
	AtTheWrite w;
	const LookingAtTheWrite looking(w);

	// a group added counts once the file holds it
	w.reset(b.token);
	REQUIRE(httpd::mcp::setClientGroups(b.client.id, httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers).ok());
	REQUIRE(w.looked);
	CHECK(w.answered);
	CHECK(w.counted);
	CHECK(w.groups == httpd::mcp::GroupProgramme);
	CHECK(groupsOf(b.token) == (httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers));

	// a group taken away is gone before
	w.reset(b.token);
	REQUIRE(httpd::mcp::setClientGroups(b.client.id, httpd::mcp::GroupTimers).ok());
	REQUIRE(w.looked);
	CHECK(w.answered);
	CHECK(w.groups == httpd::mcp::GroupTimers);

	// a revoked token counts no longer while the file still names it
	w.reset(a.token);
	REQUIRE(httpd::mcp::revokeClient(a.client.id).ok());
	REQUIRE(w.looked);
	CHECK(w.answered);
	CHECK_FALSE(w.counted);
	CHECK(w.clients == 1u);

	// a new client is no client until its entry is in place
	w.reset(b.token);
	const NewClient c = made("Script");
	REQUIRE(w.looked);
	CHECK(w.clients == 1u);
	CHECK(w.answered);
	CHECK(w.counted);
	CHECK(counts(c.token));
	CHECK(httpd::mcp::listClients().size() == 2u);
}

TEST_CASE("a write the file refuses adds nothing, and what it takes away stays out of effect", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code", httpd::mcp::ScopeRead, httpd::mcp::kDefaultGroups);
	const NewClient b = made("Home Assistant", httpd::mcp::ScopeRead, httpd::mcp::GroupProgramme);
	const std::string before = textOf(box.path);

	// the working file cannot be kept, as with a table of descriptors that is full
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const coreapi::Result<Client> narrowed = httpd::mcp::setClientGroups(a.client.id, httpd::mcp::GroupProgramme);
	const coreapi::Result<Client> widened =
		httpd::mcp::setClientGroups(b.client.id, httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers);
	const unsigned narrowed_to = groupsOf(a.token);
	const coreapi::Result<void> revoked = httpd::mcp::revokeClient(a.client.id);
	const coreapi::Result<NewClient> another = httpd::mcp::createClient("another", httpd::mcp::ScopeRead, 0);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);

	REQUIRE_FALSE(narrowed.ok());
	CHECK(narrowed.error().status == coreapi::Status::Internal);
	CHECK(narrowed.error().code == coreapi::ErrorCode::WebserverNotConfigured);
	CHECK(narrowed.error().message.find("a restart would give them back") != std::string::npos);
	CHECK(narrowed_to == httpd::mcp::GroupProgramme);
	REQUIRE_FALSE(widened.ok());
	CHECK(widened.error().status == coreapi::Status::Internal);
	CHECK(widened.error().message.find("restart would") == std::string::npos);
	REQUIRE_FALSE(revoked.ok());
	CHECK(revoked.error().status == coreapi::Status::Internal);
	CHECK(revoked.error().code == coreapi::ErrorCode::WebserverNotConfigured);
	CHECK(revoked.error().message.find("a restart would let it count again") != std::string::npos);
	REQUIRE_FALSE(another.ok());
	CHECK(textOf(box.path) == before);
	CHECK_FALSE(counts(a.token));
	CHECK(groupsOf(b.token) == httpd::mcp::GroupProgramme);
	REQUIRE(httpd::mcp::listClients().size() == 1u);
	CHECK(httpd::mcp::listClients()[0].id == b.client.id);

	// the next write that goes through puts what is in effect into the file
	REQUIRE(httpd::mcp::setClientGroups(b.client.id, httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers).ok());
	CHECK(textOf(box.path).find(a.client.id) == std::string::npos);
	REQUIRE(httpd::load(box.path));
	CHECK_FALSE(counts(a.token));
	CHECK(groupsOf(b.token) == (httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers));
}

TEST_CASE("every way a token is not one gets the same answer, and never the box's fault", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code", httpd::mcp::kAllScopes, httpd::mcp::kAllGroups);
	const NewClient r = made("revoked");
	REQUIRE(httpd::mcp::revokeClient(r.client.id).ok());

	std::string upper = a.token;
	upper[20] = 'A';
	std::string other_digest = a.token;
	other_digest[67] = (other_digest[67] == '0') ? '1' : '0';
	std::string zero = a.token;
	zero[30] = '\0';

	const std::string kinds[] = {
		"",                                          // 0
		"mcp_",                                      // 1
		"mcp_" + std::string(64, '0'),               // 2  the form, and nobody's
		a.token.substr(0, 67),                       // 3  one short
		a.token + "0",                               // 4  one more
		"MCP_" + a.token.substr(4),                  // 5  the prefix in upper case
		a.token.substr(4),                           // 6  no prefix
		"api_" + a.token.substr(4),                  // 7  another prefix
		upper,                                       // 8  a letter in upper case
		other_digest,                                // 9  the lookup prefix of a client, another token
		zero,                                        // 10 a zero byte inside
		" " + a.token,                               // 11
		a.token + " ",                               // 12
		r.token,                                     // 13 revoked
		std::string(4096, 'a'),                      // 14
	};
	const coreapi::Result<httpd::mcp::Caller> first = verified(kinds[0]);
	REQUIRE_FALSE(first.ok());
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i)
	{
		INFO("kind " << i);
		const coreapi::Result<httpd::mcp::Caller> who = verified(kinds[i]);
		REQUIRE_FALSE(who.ok());
		CHECK(who.error().status == coreapi::Status::Denied);
		CHECK(who.error().code == coreapi::ErrorCode::NotPermitted);
		CHECK(who.error().message == first.error().message);
	}
	// the right token from anywhere but the home network
	const coreapi::Result<httpd::mcp::Caller> elsewhere = verified(a.token, httpd::Origin::Refused);
	REQUIRE_FALSE(elsewhere.ok());
	CHECK(elsewhere.error().status == coreapi::Status::Denied);
	CHECK(elsewhere.error().message == first.error().message);
	REQUIRE(counts(a.token));

	// and the endpoint answers each of them alike: 401 invalid_token, one body
	mcpfake::Wired wired;
	const httpd::mcp::Wiring w = { &mcpfake::tools(), &httpd::mcp::verifyHomeToken };
	httpd::mcp::install(w);
	const httpd::mcp::Admission right = httpd::mcp::admit(mcpfake::modernHead("tools/list", "", a.token));
	REQUIRE(right.admitted);
	CHECK(right.caller.client_id == a.client.id);
	const httpd::mcp::Admission one = httpd::mcp::admit(mcpfake::modernHead("tools/list", "", kinds[1]));
	REQUIRE_FALSE(one.admitted);
	CHECK(one.refusal.code == httpd::StatusUnauthorized);
	CHECK(mcpfake::headerOf(one.refusal, "WWW-Authenticate").find("invalid_token") != std::string::npos);
	// those a header carries as they are: not empty, no zero byte, no space at either end
	const size_t sent[] = { 2, 3, 4, 5, 6, 7, 8, 9, 13, 14 };
	for (size_t i = 0; i < sizeof(sent) / sizeof(sent[0]); ++i)
	{
		INFO("kind " << sent[i]);
		const httpd::mcp::Admission no = httpd::mcp::admit(mcpfake::modernHead("tools/list", "", kinds[sent[i]]));
		REQUIRE_FALSE(no.admitted);
		CHECK(no.refusal.code == httpd::StatusUnauthorized);
		CHECK(no.refusal.body == one.refusal.body);
		CHECK(mcpfake::headerOf(no.refusal, "WWW-Authenticate") == mcpfake::headerOf(one.refusal, "WWW-Authenticate"));
	}
}

TEST_CASE("a token of an AI client is worth nothing at /api/v1", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code", httpd::mcp::kAllScopes, httpd::mcp::kAllGroups);
	httpd::Credentials c;
	c.peer = "198.51.100.20";
	c.bearer_token = a.token;
	CHECK(httpd::granted(c) == httpd::AuthLevel::Public);
	c.bearer_token.clear();
	c.query_token = a.token;
	CHECK(httpd::granted(c, true) == httpd::AuthLevel::Public);
}

TEST_CASE("a sender that keeps presenting wrong tokens is held back and answered 429", "[mcp][tokens]")
{
	httpd::mcp::forgetAccessForTest();
	httpd::mcp::setTokenClocksForTest(1000);
	const std::string peer = "192.0.2.10";
	unsigned retry = 99;

	for (unsigned i = 1; i < httpd::mcp::kFreeWrongTokens; ++i)
	{
		httpd::mcp::noteWrongToken(peer);
		CHECK_FALSE(httpd::mcp::senderHeldBack(peer, &retry));
		CHECK(retry == 0u);
	}
	httpd::mcp::noteWrongToken(peer);
	REQUIRE(httpd::mcp::senderHeldBack(peer, &retry));
	CHECK(retry == httpd::mcp::kWrongTokenHold);
	// another sender owes nothing for it
	CHECK_FALSE(httpd::mcp::senderHeldBack("192.0.2.11", &retry));

	httpd::mcp::setTokenClocksForTest(1000 + httpd::mcp::kWrongTokenHold - 1);
	REQUIRE(httpd::mcp::senderHeldBack(peer, &retry));
	CHECK(retry == 1u);
	httpd::mcp::setTokenClocksForTest(1000 + httpd::mcp::kWrongTokenHold);
	CHECK_FALSE(httpd::mcp::senderHeldBack(peer, NULL));
	// one more wrong token after the hold holds the sender back again at once
	httpd::mcp::noteWrongToken(peer);
	REQUIRE(httpd::mcp::senderHeldBack(peer, &retry));
	CHECK(retry == httpd::mcp::kWrongTokenHold);

	// a right token clears the record
	httpd::mcp::noteRightToken(peer);
	CHECK_FALSE(httpd::mcp::senderHeldBack(peer, NULL));
	CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);

	// a sender quiet long enough is forgotten
	httpd::mcp::setTokenClocksForTest(5000);
	for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens; ++i)
		httpd::mcp::noteWrongToken(peer);
	REQUIRE(httpd::mcp::senderHeldBack(peer, NULL));
	httpd::mcp::setTokenClocksForTest(5000 + httpd::mcp::kWrongTokenForget);
	CHECK_FALSE(httpd::mcp::senderHeldBack(peer, NULL));
	CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);
	httpd::mcp::noteWrongToken(peer);
	CHECK_FALSE(httpd::mcp::senderHeldBack(peer, NULL));

	// what a sender held back is answered
	const httpd::Response r = httpd::mcp::heldBackAnswer(37);
	CHECK(r.code == httpd::StatusTooManyRequests);
	CHECK(r.content_type == "application/problem+json");
	CHECK(r.body.find("too-many-attempts") != std::string::npos);
	CHECK(mcpfake::headerOf(r, "Retry-After") == "37");

	httpd::mcp::forgetAccessForTest();
}

TEST_CASE("the lock on wrong tokens remembers a bounded number of senders", "[mcp][tokens]")
{
	httpd::mcp::forgetAccessForTest();
	httpd::mcp::setTokenClocksForTest(1000);
	for (unsigned i = 0; i < 2 * httpd::mcp::kMaxWrongTokenSenders; ++i)
	{
		char peer[32];
		std::snprintf(peer, sizeof(peer), "%s.%u", (i < 256) ? "192.0.2" : "198.51.100", i % 256);
		httpd::mcp::noteWrongToken(peer);
		CHECK(httpd::mcp::wrongTokenSendersForTest() <= httpd::mcp::kMaxWrongTokenSenders);
	}
	CHECK(httpd::mcp::wrongTokenSendersForTest() == httpd::mcp::kMaxWrongTokenSenders);

	// the newest is among them and is held back as any other
	httpd::mcp::setTokenClocksForTest(1001);
	for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens; ++i)
		httpd::mcp::noteWrongToken("192.0.2.200");
	CHECK(httpd::mcp::senderHeldBack("192.0.2.200", NULL));
	CHECK(httpd::mcp::wrongTokenSendersForTest() == httpd::mcp::kMaxWrongTokenSenders);
	httpd::mcp::forgetAccessForTest();
}

TEST_CASE("a sender held back is named once per hold by its address alone, and the box names a bounded number an hour",
          "[mcp][tokens]")
{
	httpd::mcp::forgetAccessForTest();
	httpd::mcp::setTokenClocksForTest(1000);
	mcpfake::StderrLines said;
	REQUIRE(said.ok());

	const std::string peer = "192.0.2.10";
	for (unsigned i = 1; i < httpd::mcp::kFreeWrongTokens; ++i)
		httpd::mcp::noteWrongToken(peer);
	CHECK(said.count("holds back") == 0u);
	httpd::mcp::noteWrongToken(peer);
	CHECK(said.count("httpd: /mcp holds back 192.0.2.10 for 60 s") == 1u);
	// a wrong token that makes the hold longer begins none
	httpd::mcp::setTokenClocksForTest(1030);
	httpd::mcp::noteWrongToken(peer);
	CHECK(said.count("holds back 192.0.2.10 for") == 1u);
	// one after the hold is over begins another
	httpd::mcp::setTokenClocksForTest(1030 + httpd::mcp::kWrongTokenHold);
	httpd::mcp::noteWrongToken(peer);
	CHECK(said.count("holds back 192.0.2.10 for") == 2u);

	// senders that keep changing their address are named up to the ceiling, and then once together
	for (unsigned s = 0; s < 2 * httpd::mcp::kMaxHoldLines; ++s)
	{
		char other[32];
		std::snprintf(other, sizeof(other), "198.51.100.%u", s + 1);
		for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens; ++i)
			httpd::mcp::noteWrongToken(other);
		CHECK(httpd::mcp::senderHeldBack(other, NULL));
	}
	CHECK(said.count("holds back 198.51.100.") == httpd::mcp::kMaxHoldLines - 2);
	CHECK(said.count("holds back more senders than it names in an hour") == 1u);

	// once the hour since the first of them is over, the next is named again
	httpd::mcp::setTokenClocksForTest(1000 + httpd::mcp::kHoldLineWindow);
	for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens; ++i)
		httpd::mcp::noteWrongToken("203.0.113.5");
	CHECK(said.count("holds back 203.0.113.5 for") == 1u);
	CHECK(said.count("holds back more senders") == 1u);

	// what a line says is the address and the hold, and nothing a sender sent
	CHECK(said.count("holds back") == said.count("holds back", "s: too many tokens from there did not count") + 1u);
	httpd::mcp::forgetAccessForTest();
}

TEST_CASE("the access of AI clients is off at first and on only while both switches are", "[mcp][switches]")
{
	AccessBox box;
	const httpd::mcp::AccessSwitches first = httpd::mcp::accessSwitches();
	CHECK_FALSE(first.enabled);
	CHECK(first.allow_lan);
	CHECK_FALSE(httpd::mcp::accessOn());

	// on without a restart, and both switches are written as the change leaves them
	httpd::mcp::SwitchChange on;
	on.set_enabled = true;
	on.enabled = true;
	const coreapi::Result<httpd::mcp::AccessSwitches> now = httpd::mcp::changeAccessSwitches(on);
	REQUIRE(now.ok());
	CHECK(now.value().enabled);
	CHECK(now.value().allow_lan);
	CHECK(httpd::mcp::accessOn());
	std::string text = textOf(box.path);
	CHECK(text == std::string(kLines) + "mcp_enabled=true\nmcp_allow_lan=true\n");

	// the home network turned off, and both read back as they were written
	httpd::mcp::SwitchChange lan;
	lan.set_allow_lan = true;
	lan.allow_lan = false;
	REQUIRE(httpd::mcp::changeAccessSwitches(lan).ok());
	CHECK_FALSE(httpd::mcp::accessOn());
	text = textOf(box.path);
	CHECK(text == std::string(kLines) + "mcp_enabled=true\nmcp_allow_lan=false\n");
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::accessSwitches().enabled);
	CHECK_FALSE(httpd::mcp::accessSwitches().allow_lan);

	// both at once, each in place of the line naming it
	httpd::mcp::SwitchChange both;
	both.set_enabled = true;
	both.enabled = false;
	both.set_allow_lan = true;
	both.allow_lan = true;
	REQUIRE(httpd::mcp::changeAccessSwitches(both).ok());
	CHECK(textOf(box.path) == std::string(kLines) + "mcp_enabled=false\nmcp_allow_lan=true\n");
	CHECK_FALSE(httpd::mcp::accessOn());

	// a change naming neither writes nothing and answers what stands
	const std::string before = textOf(box.path);
	const coreapi::Result<httpd::mcp::AccessSwitches> none = httpd::mcp::changeAccessSwitches(httpd::mcp::SwitchChange());
	REQUIRE(none.ok());
	CHECK_FALSE(none.value().enabled);
	CHECK(none.value().allow_lan);
	CHECK(textOf(box.path) == before);

	// the words the other switches of the file are read by
	writeText(box.path, std::string(kLines) + "mcp_enabled=1\nmcp_allow_lan=0\n");
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::accessSwitches().enabled);
	CHECK_FALSE(httpd::mcp::accessSwitches().allow_lan);
}

TEST_CASE("a switch on a line the reader cannot use is off", "[mcp][switches]")
{
	AccessBox box;
	struct Line
	{
		const char *text;
		const char *key;
	};
	const Line lines[] = {
		{ "mcp_enabled=true # on\n", "mcp_enabled" },
		{ "MCP_ENABLED=true\n", "mcp_enabled" },
		{ "mcp_enabled = true\n", "mcp_enabled" },
		{ "mcp_enabled=yes\n", "mcp_enabled" },
		{ "mcp_enabled=\n", "mcp_enabled" },
		{ "mcp_enabled=true\nmcp_allow_lan=#\n", "mcp_allow_lan" },
		{ "mcp_enabled=true\nmcp_allow_lan=maybe\n", "mcp_allow_lan" },
		{ "mcp_enabled=true\nMcp_Allow_Lan=true\n", "mcp_allow_lan" },
	};
	for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i)
	{
		INFO("line " << i);
		writeText(box.path, std::string(kLines) + lines[i].text);
		REQUIRE(httpd::load(box.path));
		CHECK_FALSE(httpd::mcp::accessOn());
		CHECK(anyProblemMentions(lines[i].key));
		if (std::string(lines[i].key) == "mcp_enabled")
			CHECK_FALSE(httpd::mcp::accessSwitches().enabled);
		else
			CHECK_FALSE(httpd::mcp::accessSwitches().allow_lan);
	}

	// read again as they should be written, the access is on
	writeText(box.path, std::string(kLines) + "mcp_enabled=true\nmcp_allow_lan=true\n");
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::accessOn());

	// a file the reader cannot read at all turns the access off until it can
	REQUIRE_FALSE(httpd::load(box.dir + "/there-is-no-such-file"));
	CHECK_FALSE(httpd::mcp::accessOn());
	CHECK(anyProblemMentions("AI clients"));
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::accessOn());
}

TEST_CASE("a revocation and a change of groups say what they did to what is in effect", "[mcp][tokens]")
{
	AccessBox box;
	const NewClient a = made("Claude Code");
	const NewClient b = made("Home Assistant");

	httpd::mcp::ClientChange done;
	REQUIRE(httpd::mcp::setClientGroups(a.client.id, httpd::mcp::GroupTimers, &done).ok());
	CHECK(done.was);
	CHECK(done.now);
	CHECK(done.before.id == a.client.id);
	CHECK(done.before.groups == httpd::mcp::kDefaultGroups);
	CHECK(done.after.groups == httpd::mcp::GroupTimers);

	// a write that fails: what is taken away is gone all the same, what is added is not there
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	CHECK_FALSE(httpd::mcp::setClientGroups(b.client.id, httpd::mcp::GroupProgramme | httpd::mcp::GroupTimers,
	                                        &done).ok());
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK(done.was);
	CHECK(done.now);
	CHECK(done.before.groups == httpd::mcp::kDefaultGroups);
	CHECK(done.after.groups == httpd::mcp::GroupProgramme);

	// a revocation leaves nothing in effect, and a second one of the same id finds nothing
	REQUIRE(httpd::mcp::revokeClient(a.client.id, &done).ok());
	CHECK(done.was);
	CHECK_FALSE(done.now);
	CHECK(done.before.name == "Claude Code");
	CHECK_FALSE(httpd::mcp::revokeClient(a.client.id, &done).ok());
	CHECK_FALSE(done.was);
	CHECK_FALSE(done.now);
	CHECK_FALSE(httpd::mcp::setClientGroups(a.client.id, httpd::mcp::GroupTimers, &done).ok());
	CHECK_FALSE(done.was);
	CHECK_FALSE(done.now);

	// a revocation the file does not take is out of effect all the same
	{
		Frozen frozen;
		CHECK_FALSE(httpd::mcp::revokeClient(b.client.id, &done).ok());
	}
	CHECK(done.was);
	CHECK_FALSE(done.now);
}

TEST_CASE("a change of the switches says what was in effect before it and after it", "[mcp][switches]")
{
	AccessBox box(std::string(kLines) + "mcp_enabled=true\n");
	httpd::mcp::SwitchesChange done;
	httpd::mcp::SwitchChange lan;
	lan.set_allow_lan = true;
	lan.allow_lan = false;
	REQUIRE(httpd::mcp::changeAccessSwitches(lan, &done).ok());
	CHECK(done.before.enabled);
	CHECK(done.before.allow_lan);
	CHECK(done.after.enabled);
	CHECK_FALSE(done.after.allow_lan);

	// turned off and not written: off all the same; turned on and not written: still off
	httpd::mcp::SwitchChange off;
	off.set_enabled = true;
	off.enabled = false;
	httpd::mcp::SwitchChange on = lan;
	on.allow_lan = true;
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	CHECK_FALSE(httpd::mcp::changeAccessSwitches(off, &done).ok());
	CHECK(done.before.enabled);
	CHECK_FALSE(done.after.enabled);
	CHECK_FALSE(httpd::mcp::changeAccessSwitches(on, &done).ok());
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK_FALSE(done.before.allow_lan);
	CHECK_FALSE(done.after.allow_lan);
}

TEST_CASE("the switches are not written while settings wait for the restart, nor through a link, nor half, and one turned off is off all the same",
          "[mcp][switches]")
{
	AccessBox box(std::string(kLines) + "mcp_enabled=true\n");
	REQUIRE(httpd::mcp::accessOn());
	const std::string before = textOf(box.path);
	httpd::mcp::SwitchChange off;
	off.set_enabled = true;
	off.enabled = false;
	httpd::mcp::SwitchChange on = off;
	on.enabled = true;
	{
		Frozen frozen;
		const coreapi::Result<httpd::mcp::AccessSwitches> r = httpd::mcp::changeAccessSwitches(off);
		REQUIRE_FALSE(r.ok());
		CHECK(r.error().status == coreapi::Status::Conflict);
		CHECK(r.error().code == coreapi::ErrorCode::WebserverNotConfigured);
		CHECK(r.error().message.find("a restart would switch it on again") != std::string::npos);
		CHECK_FALSE(httpd::mcp::accessOn());

		// one turned on waits for the file
		const coreapi::Result<httpd::mcp::AccessSwitches> back = httpd::mcp::changeAccessSwitches(on);
		REQUIRE_FALSE(back.ok());
		CHECK(back.error().status == coreapi::Status::Conflict);
		CHECK(back.error().message.find("restart would") == std::string::npos);
		CHECK_FALSE(httpd::mcp::accessOn());
	}
	CHECK(textOf(box.path) == before);
	// the file still has it on, which the restart reads
	REQUIRE(httpd::load(box.path));
	REQUIRE(httpd::mcp::accessOn());

	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const coreapi::Result<httpd::mcp::AccessSwitches> refused = httpd::mcp::changeAccessSwitches(off);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	REQUIRE_FALSE(refused.ok());
	CHECK(refused.error().status == coreapi::Status::Internal);
	CHECK(refused.error().message.find("a restart would switch it on again") != std::string::npos);
	CHECK(textOf(box.path) == before);
	CHECK_FALSE(httpd::mcp::accessOn());

	const std::string link = box.dir + "/link.conf";
	REQUIRE(::symlink(box.path.c_str(), link.c_str()) == 0);
	REQUIRE(httpd::load(link));
	REQUIRE(httpd::mcp::accessOn());
	const coreapi::Result<httpd::mcp::AccessSwitches> linked = httpd::mcp::changeAccessSwitches(off);
	::unlink(link.c_str());
	REQUIRE_FALSE(linked.ok());
	CHECK(linked.error().message.find("link") != std::string::npos);
	CHECK(textOf(box.path) == before);
	CHECK_FALSE(httpd::mcp::accessOn());
}

TEST_CASE("a switch kept off after its write failed goes into the file with the next change of the other one",
          "[mcp][switches]")
{
	AccessBox box(std::string(kLines) + "mcp_enabled=true\n");
	REQUIRE(httpd::mcp::accessOn());
	httpd::mcp::SwitchChange off;
	off.set_enabled = true;
	off.enabled = false;
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const coreapi::Result<httpd::mcp::AccessSwitches> refused = httpd::mcp::changeAccessSwitches(off);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	REQUIRE_FALSE(refused.ok());
	CHECK_FALSE(httpd::mcp::accessOn());
	CHECK(textOf(box.path).find("mcp_enabled=true\n") != std::string::npos);

	// a change that names only the other switch writes both, as they stand
	httpd::mcp::SwitchChange lan;
	lan.set_allow_lan = true;
	lan.allow_lan = true;
	const coreapi::Result<httpd::mcp::AccessSwitches> written = httpd::mcp::changeAccessSwitches(lan);
	REQUIRE(written.ok());
	CHECK_FALSE(written.value().enabled);
	CHECK(written.value().allow_lan);
	const std::string text = textOf(box.path);
	CHECK(text.find("mcp_enabled=false\n") != std::string::npos);
	CHECK(text.find("mcp_enabled=true\n") == std::string::npos);
	CHECK(text.find("mcp_allow_lan=true\n") != std::string::npos);
	CHECK(text.find("# kept as it stands\nusername=owner\nlan_read=10.0.0.0/8\n") == 0);

	// what a restart reads is what was in effect
	REQUIRE(httpd::load(box.path));
	CHECK_FALSE(httpd::mcp::accessOn());
}

namespace
{

// What another thread was answered while a change of the switches stood at its write.
int access_at_the_write = -1;

void lookAtTheSwitches(const std::string &)
{
	std::atomic<bool> done(false);
	std::atomic<int> on(-1);
	std::thread other([&done, &on]() {
		on = httpd::mcp::accessOn() ? 1 : 0;
		done = true;
	});
	for (int i = 0; i < 200 && !done; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	const bool answered = done.load();
	other.join();
	access_at_the_write = answered ? on.load() : -2;
}

} // namespace

TEST_CASE("a switch turned off is off before the file says so, one turned on only after", "[mcp][switches]")
{
	AccessBox box;
	httpd::setBeforeReplaceForTest(lookAtTheSwitches);
	httpd::mcp::SwitchChange change;
	change.set_enabled = true;

	change.enabled = true;
	access_at_the_write = -1;
	REQUIRE(httpd::mcp::changeAccessSwitches(change).ok());
	CHECK(access_at_the_write == 0);
	CHECK(httpd::mcp::accessOn());

	change.enabled = false;
	access_at_the_write = -1;
	REQUIRE(httpd::mcp::changeAccessSwitches(change).ok());
	CHECK(access_at_the_write == 0);
	CHECK_FALSE(httpd::mcp::accessOn());
	httpd::setBeforeReplaceForTest(NULL);
}

TEST_CASE("the writers of the tokens and of the switches leave each other's lines as they stand", "[mcp][switches]")
{
	AccessBox box;
	httpd::mcp::SwitchChange on;
	on.set_enabled = true;
	on.enabled = true;
	on.set_allow_lan = true;
	on.allow_lan = true;
	REQUIRE(httpd::mcp::changeAccessSwitches(on).ok());
	const NewClient a = made("Claude Code");
	const NewClient b = made("Home Assistant");
	std::string text = textOf(box.path);
	CHECK(text.find("mcp_enabled=true\nmcp_allow_lan=true\nmcp_tokens=") != std::string::npos);
	const std::string tokens = tokensValue(text);

	httpd::mcp::SwitchChange lan;
	lan.set_allow_lan = true;
	lan.allow_lan = false;
	REQUIRE(httpd::mcp::changeAccessSwitches(lan).ok());
	CHECK(tokensValue(textOf(box.path)) == tokens);
	REQUIRE(httpd::mcp::revokeClient(a.client.id).ok());
	text = textOf(box.path);
	CHECK(text.find("mcp_enabled=true\nmcp_allow_lan=false\nmcp_tokens=") != std::string::npos);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(counts(b.token));
	CHECK_FALSE(httpd::mcp::accessOn());
}
