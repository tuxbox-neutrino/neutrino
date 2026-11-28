/*
 * tokens.cpp - the tokens and the switches of the AI access from the home network
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#include "httpd/mcp/tokens.h"

#include "httpd/credentials.h"
#include "httpd/http.h"
#include "httpd/json.h"
#include "httpd/status.h"
#include "httpd/webconfig.h"
#include "httpd/mcp/toolgroups.h"

#include "coreapi/base/errors.h"
#include "coreapi/base/settingswrites.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <time.h>

namespace httpd
{
namespace mcp
{

namespace
{

const char kTokenPrefix[] = "mcp_";
const size_t kTokenPrefixChars = sizeof(kTokenPrefix) - 1;
const size_t kTokenHexChars = 64;
const size_t kIdChars = 16;
const size_t kLookupChars = 8;
const size_t kDigestBytes = 32;
const size_t kEntryFields = 7;

// Drawn again where an id is taken already, which with 64 bits is a matter of form.
const int kIdTries = 8;

/* Twelve digits hold every second until long after the boxes are gone and stay inside what a
   long long holds; whether the number fits the time_t of the box is asked after. */
const size_t kMaxSecondDigits = 12;

// More wrong tokens than this from one sender change nothing the lock reads, and never wrap.
const unsigned kWrongTokenCeiling = 64;

// The one answer to every token that does not count.
const char kNotValid[] = "the token is not valid here";

const char kRestoring[] = "settings put back from an archive wait for the restart that reads them, "
                          "and nothing is written until then";

/* What a refused write adds where it took access away all the same: in effect at once, while
   the file still names what was taken away and a restart would read it back. */
const char kRevokedAnyway[] = "; the token counts no longer all the same, but the access file still names "
                              "it, and a restart would let it count again";
const char kNarrowedAnyway[] = "; the groups taken away are gone all the same, but the access file still "
                               "names them, and a restart would give them back";
const char kSwitchedOffAnyway[] = "; what was switched off is off all the same, but the access file still "
                                  "has it on, and a restart would switch it on again";

struct ScopeWord
{
	const char *word;
	unsigned    bit;
	AuthLevel   level;
};

// In the order a list names them.
const ScopeWord kScopes[] = {
	{ "read",   ScopeRead,   AuthLevel::Read },
	{ "write",  ScopeWrite,  AuthLevel::Write },
	{ "system", ScopeSystem, AuthLevel::System },
};

const size_t kScopeCount = sizeof(kScopes) / sizeof(kScopes[0]);

struct Entry
{
	std::string   id;
	std::string   name;
	unsigned      scopes;
	unsigned      groups;
	time_t        created;
	std::string   prefix;
	unsigned char digest[kDigestBytes];
	time_t        last_used;

	Entry() : scopes(0), groups(0), created(0), last_used(0)
	{
		std::memset(digest, 0, sizeof(digest));
	}
};

typedef std::vector<Entry> Entries;

struct WrongTokens
{
	unsigned count;
	time_t   last;

	WrongTokens() : count(0), last(0) {}
};

typedef std::map<std::string, WrongTokens> Senders;

// How many senders were named since when, for the ceiling on them (kMaxHoldLines, tokens.h).
struct HoldLines
{
	time_t   since;
	unsigned said;

	HoldLines() : since(0), said(0) {}
};

/* Held around the clients, the senders and the test clock, briefly, and nothing holding it
   takes AccountLock: a writer takes AccountLock first and this one inside it, a verification
   this one alone. */
OpenThreads::Mutex &stateLock()
{
	static OpenThreads::Mutex m;
	return m;
}

Entries &entries()
{
	static Entries e;
	return e;
}

Senders &senders()
{
	static Senders s;
	return s;
}

HoldLines &holdLines()
{
	static HoldLines h;
	return h;
}

AccessSwitches &switches()
{
	static AccessSwitches s;
	return s;
}

time_t &testClock()
{
	static time_t t = 0;
	return t;
}

// Caller holds stateLock().
time_t wallNowLocked()
{
	const time_t t = testClock();
	return (t != 0) ? t : ::time(NULL);
}

// Caller holds stateLock().
time_t monotonicNowLocked()
{
	const time_t t = testClock();
	if (t != 0)
		return t;
	struct timespec now;
	if (::clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return ::time(NULL);
	return now.tv_sec;
}

std::string decimal(unsigned long long v)
{
	char buf[32];
	std::snprintf(buf, sizeof(buf), "%llu", v);
	return std::string(buf);
}

bool isLowerHex(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

bool allLowerHex(const std::string &s, size_t from)
{
	for (size_t i = from; i < s.size(); ++i)
	{
		if (!isLowerHex(s[i]))
			return false;
	}
	return true;
}

std::string hexOf(const unsigned char *in, size_t n)
{
	static const char kHex[] = "0123456789abcdef";
	std::string out;
	out.reserve(n * 2);
	for (size_t i = 0; i < n; ++i)
	{
		out += kHex[(in[i] >> 4) & 0x0F];
		out += kHex[in[i] & 0x0F];
	}
	return out;
}

int hexValue(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

// Exactly 2 * n characters of lower case hexadecimal, the way hexOf writes them.
bool bytesOfHex(const std::string &hex, unsigned char *out, size_t n)
{
	if (hex.size() != n * 2 || !allLowerHex(hex, 0))
		return false;
	for (size_t i = 0; i < n; ++i)
		out[i] = (unsigned char) ((hexValue(hex[2 * i]) << 4) | hexValue(hex[2 * i + 1]));
	return true;
}

/* SHA-256 of the whole token through the library's digest interface. The buffer is the
   largest any digest the library has can be, whatever this one writes. */
bool digestOf(const std::string &token, unsigned char out[kDigestBytes])
{
	unsigned char md[EVP_MAX_MD_SIZE];
	unsigned int written = 0;
	const bool done = EVP_Digest(token.data(), token.size(), md, &written, EVP_sha256(), NULL) == 1 &&
	                  written == kDigestBytes;
	if (done)
		std::memcpy(out, md, kDigestBytes);
	OPENSSL_cleanse(md, sizeof(md));
	return done;
}

// The form a token of this module has: the prefix and 64 lower case hexadecimal characters.
bool wellFormed(const std::string &bearer)
{
	return bearer.size() == kTokenPrefixChars + kTokenHexChars &&
	       bearer.compare(0, kTokenPrefixChars, kTokenPrefix) == 0 && allLowerHex(bearer, kTokenPrefixChars);
}

// RFC 3986 unreserved: the bytes a name keeps as they are in the file.
bool unreserved(unsigned char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
	       c == '.' || c == '_' || c == '~';
}

std::string encodedName(const std::string &name)
{
	static const char kUpperHex[] = "0123456789ABCDEF";
	std::string out;
	out.reserve(name.size() * 3);
	for (size_t i = 0; i < name.size(); ++i)
	{
		const unsigned char c = (unsigned char) name[i];
		if (unreserved(c))
		{
			out += (char) c;
			continue;
		}
		out += '%';
		out += kUpperHex[(c >> 4) & 0x0F];
		out += kUpperHex[c & 0x0F];
	}
	return out;
}

/* The name a field of an entry carries: every byte outside the unreserved set written as a
   percent sign and two hexadecimal digits, and the result a name a client may have. Anything
   else is refused rather than guessed at, a raw byte outside that set included. */
bool decodedName(const std::string &text, std::string &out)
{
	out.clear();
	for (size_t i = 0; i < text.size(); ++i)
	{
		const unsigned char c = (unsigned char) text[i];
		if (c == '%')
		{
			if (i + 2 >= text.size())
				return false;
			const int high = hexValue(text[i + 1]);
			const int low = hexValue(text[i + 2]);
			if (high < 0 || low < 0)
				return false;
			out += (char) ((high << 4) | low);
			i += 2;
			continue;
		}
		if (!unreserved(c))
			return false;
		out += (char) c;
	}
	return clientNameUsable(out);
}

/* A list as the file carries one. An empty text is a list of nothing and not a list holding
   one empty entry, so a key written with nothing after it names no client. */
std::vector<std::string> split(const std::string &text, char sep)
{
	std::vector<std::string> out;
	if (text.empty())
		return out;
	size_t at = 0;
	for (;;)
	{
		const size_t next = text.find(sep, at);
		if (next == std::string::npos)
		{
			out.push_back(text.substr(at));
			return out;
		}
		out.push_back(text.substr(at, next - at));
		at = next + 1;
	}
}

std::string joined(const std::vector<std::string> &words, char sep)
{
	std::string out;
	for (size_t i = 0; i < words.size(); ++i)
	{
		if (i != 0)
			out += sep;
		out += words[i];
	}
	return out;
}

unsigned scopeBit(const std::string &word)
{
	for (size_t i = 0; i < kScopeCount; ++i)
	{
		if (word == kScopes[i].word)
			return kScopes[i].bit;
	}
	return 0;
}

// The scopes of an entry: one or more words joined by +, each of them a scope.
bool readScopeField(const std::string &text, unsigned &out)
{
	const std::vector<std::string> words = split(text, '+');
	unsigned bits = 0;
	for (size_t i = 0; i < words.size(); ++i)
	{
		const unsigned b = scopeBit(words[i]);
		if (b == 0)
			return false;
		bits |= b;
	}
	if (bits == 0)
		return false;
	out = bits;
	return true;
}

// The groups of an entry: none, or words joined by +, each of them the key of a group.
bool readGroupField(const std::string &text, unsigned &out)
{
	const std::vector<std::string> words = split(text, '+');
	unsigned bits = 0;
	for (size_t i = 0; i < words.size(); ++i)
	{
		const ToolGroup *g = groupByKey(words[i]);
		if (g == NULL)
			return false;
		bits |= g->bit;
	}
	out = bits;
	return true;
}

// Digits only, and a number the time of this box can hold.
bool readSeconds(const std::string &text, time_t &out)
{
	if (text.empty() || text.size() > kMaxSecondDigits)
		return false;
	unsigned long long v = 0;
	for (size_t i = 0; i < text.size(); ++i)
	{
		if (text[i] < '0' || text[i] > '9')
			return false;
		v = v * 10u + (unsigned long long) (text[i] - '0');
	}
	const time_t t = (time_t) v;
	if (t < 0 || (unsigned long long) t != v)
		return false;
	out = t;
	return true;
}

std::string entryText(const Entry &e)
{
	std::string out = e.id;
	out += ';';
	out += encodedName(e.name);
	out += ';';
	out += joined(scopeWords(e.scopes), '+');
	out += ';';
	out += joined(groupKeys(e.groups), '+');
	out += ';';
	out += decimal((unsigned long long) e.created);
	out += ';';
	out += e.prefix;
	out += ';';
	out += hexOf(e.digest, kDigestBytes);
	return out;
}

std::string lineText(const Entries &all)
{
	std::string out;
	for (size_t i = 0; i < all.size(); ++i)
	{
		if (i != 0)
			out += ',';
		out += entryText(all[i]);
	}
	return out;
}

/* Why an entry is dropped, and NULL for one that reads back as entryText writes it. What
   the entry holds is not repeated: half of a line here is what finds a token again. */
const char *readEntry(const std::string &text, Entry &e)
{
	const std::vector<std::string> f = split(text, ';');
	if (f.size() != kEntryFields)
		return "is not seven fields with a semicolon between each two";
	if (f[0].size() != kIdChars || !allLowerHex(f[0], 0))
		return "does not begin with an id of 16 lower case hexadecimal characters";
	if (!decodedName(f[1], e.name))
		return "carries a name that does not read back as the box writes one";
	if (!readScopeField(f[2], e.scopes))
		return "names no scope, or one that is not read, write or system";
	if (!readGroupField(f[3], e.groups))
		return "names a group this box does not have";
	if (!readSeconds(f[4], e.created))
		return "does not say in seconds when it was made";
	if (f[5].size() != kLookupChars || !allLowerHex(f[5], 0))
		return "does not carry a lookup prefix of 8 lower case hexadecimal characters";
	if (!bytesOfHex(f[6], e.digest, kDigestBytes))
		return "does not carry a digest of 64 lower case hexadecimal characters";
	e.id = f[0];
	e.prefix = f[5];
	return NULL;
}

size_t indexOf(const Entries &all, const std::string &id)
{
	for (size_t i = 0; i < all.size(); ++i)
	{
		if (all[i].id == id)
			return i;
	}
	return all.size();
}

Client clientOf(const Entry &e)
{
	Client c;
	c.id = e.id;
	c.name = e.name;
	c.scopes = e.scopes;
	c.groups = e.groups;
	c.created = e.created;
	c.last_used = e.last_used;
	return c;
}

// The clients in effect, for a writer holding AccountLock: no other writer changes them meanwhile.
Entries snapshot()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	return entries();
}

/* What to answer for a write of the access file that did not happen: settings waiting for the
   restart, or the reason the write said last (configProblems). */
coreapi::Error notWritten()
{
	if (coreapi::SettingsWrite::frozen())
		return coreapi::Error(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured, kRestoring);
	const std::vector<std::string> said = configProblems();
	return coreapi::Error(coreapi::Status::Internal, coreapi::ErrorCode::WebserverNotConfigured,
	                      said.empty() ? std::string("the access file could not be written") : said.back());
}

// The entries as the mcp_tokens line of the file in use. The caller holds AccountLock.
bool writeEntries(const Entries &all, coreapi::Error &why)
{
	std::vector<AccessLine> lines(1);
	lines[0].key = kMcpTokensKey;
	lines[0].value = lineText(all);
	if (writeAccessLines(configPath(), lines))
		return true;
	why = notWritten();
	return false;
}

/* The client of this id out of effect at once and for good, whatever the file does after: the
   next write that goes through leaves it out of the file as well. False for an id no client has. */
bool takeOut(const std::string &id)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const size_t at = indexOf(entries(), id);
	if (at == entries().size())
		return false;
	entries().erase(entries().begin() + (Entries::difference_type) at);
	return true;
}

// Whether a client of this id is in effect, and how it stands.
bool inEffect(const std::string &id, Client *out)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const size_t at = indexOf(entries(), id);
	if (at == entries().size())
		return false;
	*out = clientOf(entries()[at]);
	return true;
}

/* Says, as the function holding it is left, what is in effect for one id now; declared after
   the AccountLock of the change, so that it reads before that lock is given back. */
struct ClientAfter
{
	ClientChange      *done;
	const std::string &id;

	ClientAfter(ClientChange *d, const std::string &i) : done(d), id(i) {}
	~ClientAfter()
	{
		if (done != NULL)
			done->now = inEffect(id, &done->after);
	}

private:
	ClientAfter(const ClientAfter &);
	ClientAfter &operator=(const ClientAfter &);
};

// The client of this id as the snapshot holds it, as it was before the change.
void before(ClientChange *done, const Entries &all, size_t at)
{
	if (done == NULL)
		return;
	*done = ClientChange();
	if (at == all.size())
		return;
	done->was = true;
	done->before = clientOf(all[at]);
}

void setGroupsInEffect(const std::string &id, unsigned groups)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const size_t at = indexOf(entries(), id);
	if (at != entries().size())
		entries()[at].groups = groups;
}

/* Wipes a token however the function holding it is left. The answer that hands a token over
   is a copy made before this runs, so what is wiped is the function's own. */
struct Wiped
{
	std::string &token;

	explicit Wiped(std::string &t) : token(t) {}
	~Wiped()
	{
		if (!token.empty())
			OPENSSL_cleanse(&token[0], token.size());
	}

private:
	Wiped(const Wiped &);
	Wiped &operator=(const Wiped &);
};

coreapi::Result<Caller> notValid()
{
	return coreapi::fail<Caller>(coreapi::Status::Denied, coreapi::ErrorCode::NotPermitted, kNotValid);
}

// Caller holds stateLock().
bool quietLocked(const WrongTokens &w, time_t now)
{
	return now - w.last >= (time_t) kWrongTokenForget;
}

// Caller holds stateLock().
bool heldLocked(const WrongTokens &w, time_t now)
{
	return w.count >= kFreeWrongTokens && now < w.last + (time_t) kWrongTokenHold;
}

/* The line that says a sender is held back from now on: its address and nothing it sent, or
   the line that says the rest go unnamed, or empty once that is said too. Caller holds
   stateLock(). */
std::string holdLineLocked(const std::string &peer, time_t now)
{
	HoldLines &h = holdLines();
	if (h.said == 0 || now - h.since >= (time_t) kHoldLineWindow)
	{
		h.since = now;
		h.said = 0;
	}
	if (h.said > kMaxHoldLines)
		return std::string();
	++h.said;
	if (h.said > kMaxHoldLines)
		return "httpd: /mcp holds back more senders than it names in an hour, and names no more of them "
		       "until the hour is over";
	return "httpd: /mcp holds back " + peer + " for " + decimal(kWrongTokenHold) +
	       " s: too many tokens from there did not count";
}

/* Room for one more sender: the quiet ones go, and then while the table is still full the one
   quiet longest. Caller holds stateLock(). */
void makeRoomLocked(time_t now)
{
	Senders &s = senders();
	for (Senders::iterator it = s.begin(); it != s.end();)
	{
		if (quietLocked(it->second, now))
			s.erase(it++);
		else
			++it;
	}
	while (!s.empty() && s.size() >= kMaxWrongTokenSenders)
	{
		Senders::iterator quietest = s.begin();
		for (Senders::iterator it = s.begin(); it != s.end(); ++it)
		{
			if (it->second.last < quietest->second.last)
				quietest = it;
		}
		s.erase(quietest);
	}
}

/* A switch read as the file's other switches are: true or 1, false or 0. A line naming the key
   that load cannot read and one saying another word are off, the least a switch can mean; a key
   the file does not name keeps out as it is. */
void readSwitch(const FileLine &line, const char *key, bool &out, std::vector<std::string> &said)
{
	if (!line.named)
		return;
	if (line.readable && (line.value == "true" || line.value == "1"))
	{
		out = true;
		return;
	}
	out = false;
	if (line.readable && (line.value == "false" || line.value == "0"))
		return;
	said.push_back(std::string(key) + ": " +
	               (line.readable ? "the value is neither true nor false" : "the line carries a word this cannot read") +
	               ", and the switch is off, which is the least it can mean");
}

} // namespace

bool readScopeWords(const std::string &space_separated, unsigned *bits)
{
	unsigned out = 0;
	size_t at = 0;
	while (at < space_separated.size())
	{
		if (space_separated[at] == ' ')
		{
			++at;
			continue;
		}
		size_t end = space_separated.find(' ', at);
		if (end == std::string::npos)
			end = space_separated.size();
		const unsigned b = scopeBit(space_separated.substr(at, end - at));
		if (b == 0)
			return false;
		out |= b;
		at = end;
	}
	*bits = out;
	return true;
}

std::vector<std::string> scopeWords(unsigned bits)
{
	std::vector<std::string> out;
	for (size_t i = 0; i < kScopeCount; ++i)
	{
		if ((bits & kScopes[i].bit) != 0)
			out.push_back(kScopes[i].word);
	}
	return out;
}

AuthLevel levelOfScopes(unsigned bits)
{
	AuthLevel level = AuthLevel::Public;
	for (size_t i = 0; i < kScopeCount; ++i)
	{
		if ((bits & kScopes[i].bit) != 0 && (int) kScopes[i].level > (int) level)
			level = kScopes[i].level;
	}
	return level;
}

bool clientNameUsable(const std::string &name)
{
	if (name.empty() || name.size() > kMaxClientNameBytes)
		return false;
	for (size_t i = 0; i < name.size(); ++i)
	{
		const unsigned char c = (unsigned char) name[i];
		if (c < 0x20 || c == 0x7f)
			return false;
	}
	return isUtf8(name.data(), name.size());
}

coreapi::Result<NewClient> createClient(const std::string &name, unsigned scopes, unsigned groups)
{
	if (!clientNameUsable(name))
		return coreapi::fail<NewClient>(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadString,
		                                "a client's name is 1 to 64 bytes of UTF-8 without a control character");
	if (scopes == 0 || (scopes & ~kAllScopes) != 0)
		return coreapi::fail<NewClient>(coreapi::Status::InvalidArgument, coreapi::ErrorCode::NotAListedValue,
		                                "a client is given one or more of the scopes read, write and system");
	if ((groups & ~kAllGroups) != 0)
		return coreapi::fail<NewClient>(coreapi::Status::InvalidArgument, coreapi::ErrorCode::UnknownGroup,
		                                "a group asked for is not one this box has");

	Entry e;
	e.name = name;
	e.scopes = scopes;
	e.groups = groups;

	// Drawn before any lock is taken: reading the random source is a system call or two.
	NewClient made;
	const Wiped wiped(made.token);
	{
		std::string hex = randomToken(kTokenHexChars / 2);
		if (hex.size() == kTokenHexChars)
		{
			made.token = kTokenPrefix + hex;
			e.prefix = tokenLookupPrefix(hex);
		}
		if (!hex.empty())
			OPENSSL_cleanse(&hex[0], hex.size());
	}
	if (made.token.empty() || e.prefix.size() != kLookupChars || !digestOf(made.token, e.digest))
		return coreapi::fail<NewClient>(coreapi::Status::Internal, coreapi::ErrorCode::BoxUnreadable,
		                                "no token could be drawn and written down");

	coreapi::SettingsWrite may;
	if (!may.allowed())
		return coreapi::fail<NewClient>(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured,
		                                kRestoring);

	AccountLock account;
	Entries all = snapshot();
	if (all.size() >= kMaxClients)
		return coreapi::fail<NewClient>(coreapi::Status::Conflict, coreapi::ErrorCode::NoRoomForAResult,
		                                "the box keeps " + decimal(kMaxClients) + " clients at most; "
		                                "revoke one before making another");
	for (int i = 0; i < kIdTries && e.id.empty(); ++i)
	{
		const std::string id = randomToken(kIdChars / 2);
		if (id.size() == kIdChars && indexOf(all, id) == all.size())
			e.id = id;
	}
	if (e.id.empty())
		return coreapi::fail<NewClient>(coreapi::Status::Internal, coreapi::ErrorCode::BoxUnreadable,
		                                "no id could be drawn");
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
		const time_t now = wallNowLocked();
		e.created = (now > 0) ? now : 0;
	}

	all.push_back(e);
	coreapi::Error why;
	if (!writeEntries(all, why))
		return coreapi::fail<NewClient>(why.status, why.code, why.message);

	// On the disc now, so it counts.
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
		entries().push_back(e);
	}
	made.client = clientOf(e);
	return coreapi::ok(made);
}

std::vector<Client> listClients()
{
	std::vector<Client> out;
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const Entries &all = entries();
	for (size_t i = 0; i < all.size(); ++i)
		out.push_back(clientOf(all[i]));
	return out;
}

coreapi::Result<void> revokeClient(const std::string &id, ClientChange *done)
{
	coreapi::SettingsWrite may;
	AccountLock account;
	Entries all = snapshot();
	const size_t at = indexOf(all, id);
	before(done, all, at);
	const ClientAfter after(done, id);

	/* Out of effect before the file loses it, and for good: what takes access away does not wait
	   for the file. */
	if (!may.allowed())
	{
		const bool taken = (at != all.size()) && takeOut(id);
		return coreapi::fail(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured,
		                     taken ? std::string(kRestoring) + kRevokedAnyway : std::string(kRestoring));
	}
	if (at == all.size())
		return coreapi::fail(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchName, "no client has that id");

	takeOut(id);
	all.erase(all.begin() + (Entries::difference_type) at);
	coreapi::Error why;
	if (!writeEntries(all, why))
		return coreapi::fail(why.status, why.code, why.message + kRevokedAnyway);
	return coreapi::ok();
}

coreapi::Result<Client> setClientGroups(const std::string &id, unsigned groups, ClientChange *done)
{
	if (done != NULL)
		*done = ClientChange();
	if ((groups & ~kAllGroups) != 0)
		return coreapi::fail<Client>(coreapi::Status::InvalidArgument, coreapi::ErrorCode::UnknownGroup,
		                             "a group asked for is not one this box has");

	coreapi::SettingsWrite may;
	AccountLock account;
	Entries all = snapshot();
	const size_t at = indexOf(all, id);
	before(done, all, at);
	const ClientAfter after(done, id);

	/* What is taken away goes before the file says so, and for good: it does not wait for the
	   file. What is added counts only once the file says so. */
	const bool narrows = (at != all.size()) && (all[at].groups & ~groups) != 0;
	if (narrows)
		setGroupsInEffect(id, all[at].groups & groups);
	if (!may.allowed())
		return coreapi::fail<Client>(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured,
		                             narrows ? std::string(kRestoring) + kNarrowedAnyway : std::string(kRestoring));
	if (at == all.size())
		return coreapi::fail<Client>(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchName,
		                             "no client has that id");

	all[at].groups = groups;
	coreapi::Error why;
	if (!writeEntries(all, why))
		return coreapi::fail<Client>(why.status, why.code, narrows ? why.message + kNarrowedAnyway : why.message);

	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const size_t in_effect = indexOf(entries(), id);
	if (in_effect == entries().size())
		return coreapi::fail<Client>(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchName,
		                             "no client has that id");
	entries()[in_effect].groups = groups;
	return coreapi::ok(clientOf(entries()[in_effect]));
}

coreapi::Result<Caller> verifyHomeToken(const std::string &bearer, Origin origin, const std::string &resource)
{
	(void) resource;
	if (origin != Origin::Lan || !wellFormed(bearer))
		return notValid();

	unsigned char presented[kDigestBytes];
	if (!digestOf(bearer, presented))
		return coreapi::fail<Caller>(coreapi::Status::Internal, coreapi::ErrorCode::BoxUnreadable,
		                             "the token could not be checked");
	// What tokenLookupPrefix made of the hexadecimal part when the token was drawn.
	const std::string prefix = bearer.substr(kTokenPrefixChars, kLookupChars);

	Caller c;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
		Entries &all = entries();
		/* Every client is compared, the match or not, and the digests through the library's
		   comparison, which does not stop at the first byte that differs. The prefix is
		   looked at only where the digest is the client's. */
		size_t found = all.size();
		for (size_t i = 0; i < all.size(); ++i)
		{
			const bool digest = CRYPTO_memcmp(all[i].digest, presented, kDigestBytes) == 0;
			if (digest && all[i].prefix == prefix && found == all.size())
				found = i;
		}
		if (found == all.size())
			return notValid();
		Entry &e = all[found];
		e.last_used = wallNowLocked();
		c.client_id = e.id;
		c.user = e.name;
		c.level = levelOfScopes(e.scopes);
		c.external = false;
		c.groups = e.groups;
	}
	return coreapi::ok(c);
}

bool senderHeldBack(const std::string &peer, unsigned *retry_after)
{
	if (retry_after != NULL)
		*retry_after = 0;

	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const time_t now = monotonicNowLocked();
	Senders &s = senders();
	const Senders::iterator it = s.find(peer);
	if (it == s.end())
		return false;
	if (quietLocked(it->second, now))
	{
		s.erase(it);
		return false;
	}
	if (it->second.count < kFreeWrongTokens)
		return false;
	const time_t until = it->second.last + (time_t) kWrongTokenHold;
	if (now >= until)
		return false;
	if (retry_after != NULL)
	{
		const time_t left = until - now;
		*retry_after = (left > (time_t) kWrongTokenHold) ? kWrongTokenHold : (unsigned) left;
	}
	return true;
}

void noteWrongToken(const std::string &peer)
{
	std::string line;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
		const time_t now = monotonicNowLocked();
		Senders &s = senders();
		Senders::iterator it = s.find(peer);
		// a sender quiet long enough to be forgotten starts over
		if (it != s.end() && quietLocked(it->second, now))
		{
			s.erase(it);
			it = s.end();
		}
		if (it == s.end())
		{
			makeRoomLocked(now);
			it = s.insert(std::make_pair(peer, WrongTokens())).first;
		}
		const bool was_held = heldLocked(it->second, now);
		if (it->second.count < kWrongTokenCeiling)
			++it->second.count;
		it->second.last = now;
		// said once a hold begins, and not again for each token that makes it longer
		if (!was_held && heldLocked(it->second, now))
			line = holdLineLocked(peer, now);
	}
	if (!line.empty())
		std::fprintf(stderr, "%s\n", line.c_str());
}

void noteRightToken(const std::string &peer)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	senders().erase(peer);
}

/* One document whatever held the sender back, which says nothing about whether the box is
   being guessed at; the one for a login held back is the same code (ep_auth.cpp). */
Response heldBackAnswer(unsigned retry_after)
{
	Response r = problemResponse(StatusTooManyRequests, coreapi::ErrorCode::TooManyAttempts,
	                             "too many tokens that do not count came from this address; "
	                             "come back in a moment");
	char seconds[24];
	std::snprintf(seconds, sizeof(seconds), "%u", retry_after);
	r.headers.push_back(std::make_pair(std::string("Retry-After"), std::string(seconds)));
	addApiHeaders(r);
	return r;
}

std::vector<std::string> takeTokensLine(const FileLine &line)
{
	std::vector<std::string> said;
	const std::string key(kMcpTokensKey);
	Entries fresh;

	if (line.named && !line.readable)
		said.push_back(key + ": the line carries tokens this cannot read, and the box is left with none "
		               "of them, which is the least the key can mean");
	else if (line.named)
	{
		const std::vector<std::string> parts = split(line.value, ',');
		size_t taken = parts.size();
		if (taken > kMaxClients)
		{
			taken = kMaxClients;
			said.push_back(key + ": the line names more tokens than this reads, and everything past the "
			               "first " + decimal(kMaxClients) + " of them is dropped");
		}
		for (size_t i = 0; i < taken; ++i)
		{
			Entry e;
			const char *why = readEntry(parts[i], e);
			if (why == NULL && indexOf(fresh, e.id) != fresh.size())
				why = "carries the id of an entry before it";
			if (why != NULL)
			{
				said.push_back(key + ": entry " + decimal(i + 1) + " " + why + ", and it is dropped");
				continue;
			}
			fresh.push_back(e);
		}
	}

	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	const Entries &before = entries();
	for (size_t i = 0; i < fresh.size(); ++i)
	{
		const size_t was = indexOf(before, fresh[i].id);
		if (was != before.size() && std::memcmp(before[was].digest, fresh[i].digest, kDigestBytes) == 0)
			fresh[i].last_used = before[was].last_used;
	}
	entries().swap(fresh);
	return said;
}

AccessSwitches accessSwitches()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	return switches();
}

bool accessOn()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	return switches().enabled && switches().allow_lan;
}

/* Says, as the function holding it is left, which switches are in effect now; declared after
   the AccountLock of the change, so that it reads before that lock is given back. */
struct SwitchesAfter
{
	SwitchesChange *done;

	explicit SwitchesAfter(SwitchesChange *d) : done(d) {}
	~SwitchesAfter()
	{
		if (done != NULL)
			done->after = accessSwitches();
	}

private:
	SwitchesAfter(const SwitchesAfter &);
	SwitchesAfter &operator=(const SwitchesAfter &);
};

coreapi::Result<AccessSwitches> changeAccessSwitches(const SwitchChange &change, SwitchesChange *done)
{
	coreapi::SettingsWrite may;
	AccountLock account;
	const AccessSwitches was = accessSwitches();
	if (done != NULL)
		done->before = was;
	const SwitchesAfter after(done);
	AccessSwitches want = was;
	if (change.set_enabled)
		want.enabled = change.enabled;
	if (change.set_allow_lan)
		want.allow_lan = change.allow_lan;
	/* Both switches go into the file with every change that names one, as the change leaves
	   them: a switch turned off whose write failed is off in effect, and a later change of the
	   other switch alone would otherwise leave the file naming it on for the next load. */
	std::vector<AccessLine> lines;
	if (change.set_enabled || change.set_allow_lan)
	{
		const AccessLine enabled = { kMcpEnabledKey, want.enabled ? "true" : "false" };
		const AccessLine allow_lan = { kMcpAllowLanKey, want.allow_lan ? "true" : "false" };
		lines.push_back(enabled);
		lines.push_back(allow_lan);
	}
	/* A switch turned off is off before the file says so, and for good: it does not wait for
	   the file. One turned on is on only once the file says so. */
	const bool narrows = (was.enabled && !want.enabled) || (was.allow_lan && !want.allow_lan);
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
		switches().enabled = was.enabled && want.enabled;
		switches().allow_lan = was.allow_lan && want.allow_lan;
	}
	if (!may.allowed())
		return coreapi::fail<AccessSwitches>(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured,
		                                     narrows ? std::string(kRestoring) + kSwitchedOffAnyway
		                                             : std::string(kRestoring));
	if (lines.empty())
		return coreapi::ok(was);

	if (!writeAccessLines(configPath(), lines))
	{
		coreapi::Error why = notWritten();
		if (narrows)
			why.message += kSwitchedOffAnyway;
		return coreapi::fail(why);
	}
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	switches() = want;
	return coreapi::ok(want);
}

std::vector<std::string> takeSwitchLines(const FileLine &enabled, const FileLine &allow_lan)
{
	std::vector<std::string> said;
	AccessSwitches s;
	readSwitch(enabled, kMcpEnabledKey, s.enabled, said);
	readSwitch(allow_lan, kMcpAllowLanKey, s.allow_lan, said);
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	switches() = s;
	return said;
}

std::string accessFileUnreadable()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	switches().enabled = false;
	switches().allow_lan = false;
	return "the access of AI clients is off until the access file can be read, which is the least a file "
	       "nobody can read can mean";
}

void setTokenClocksForTest(time_t now)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	testClock() = now;
}

void forgetAccessForTest()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	entries().clear();
	senders().clear();
	holdLines() = HoldLines();
	switches() = AccessSwitches();
	testClock() = 0;
}

size_t wrongTokenSendersForTest()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	return senders().size();
}

} // namespace mcp
} // namespace httpd
