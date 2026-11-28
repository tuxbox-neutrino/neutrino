/*
 * tokens.h - the tokens and the switches of the AI access from the home network
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * A client of /mcp presents a token of its own: mcp_ and 64 lower case
 * hexadecimal characters, 256 bits out of the system's random source. The box
 * shows it once, when the client is made, and keeps no copy of it. What finds
 * it again stands in the access file (HTTPD_ACCESS_FILE) under mcp_tokens, one
 * entry per client with a comma between two:
 *
 *     id;name;scopes;groups;created;prefix;digest
 *
 *   id       16 hexadecimal characters drawn apart from the token, by which a
 *            list names the client and a revocation finds it
 *   name     what the owner called the client, percent-encoded, so that no
 *            comma, semicolon, number sign or control byte stands in the line:
 *            the reader cuts a line at the number sign
 *   scopes   read, write and system, those the client was given, joined by +
 *   groups   the keys of the tool groups it is offered (toolgroups.h), joined
 *            by +, and nothing for none
 *   created  when it was made, in seconds since 1970
 *   prefix   the first 8 hexadecimal characters after mcp_ (tokenLookupPrefix)
 *   digest   SHA-256 of the whole token, as 64 hexadecimal characters
 *
 * A digest and no key derivation: the token is 256 random bits, which no
 * derivation makes harder to guess, and a derivation would be paid for by
 * every request /mcp answers.
 *
 * These tokens are worth nothing outside /mcp. They never enter the table the
 * bearer tokens of /api/v1 are answered out of (auth.h).
 *
 * Every function here may throw what an allocation throws, like the rest of
 * this layer; the frame nhttpd calls into catches.
 */

#ifndef __httpd_mcp_tokens_h__
#define __httpd_mcp_tokens_h__

#include "httpd/endpoint.h"
#include "httpd/mcp/contract.h"

#include "coreapi/base/result.h"

#include <cstddef>
#include <string>
#include <vector>

#include <time.h>

namespace httpd
{
namespace mcp
{

// How many clients there may be: the file is read that far and no further, and the next one is refused.
const size_t kMaxClients = 32;

// The longest name a client may be given, in bytes, as the router counts the length of a value.
const size_t kMaxClientNameBytes = 64;

// The scopes, as bits. A client has one or more of them.
const unsigned ScopeRead   = 1u;
const unsigned ScopeWrite  = 2u;
const unsigned ScopeSystem = 4u;
const unsigned kAllScopes  = 7u;

/* The scopes a list of words with spaces between them names, read, write and system, as
   bits. False, *bits untouched, for any other word; an empty list names none. */
bool readScopeWords(const std::string &space_separated, unsigned *bits);

// The words of these bits, in the order read, write, system.
std::vector<std::string> scopeWords(unsigned bits);

/* The level a client given these scopes reaches: the highest of them, a level reaching every
   level below it (endpoint.h). Public for none. */
AuthLevel levelOfScopes(unsigned bits);

// Whether a name may be a client's: 1 to kMaxClientNameBytes bytes of UTF-8, no control character.
bool clientNameUsable(const std::string &name);

// A client as a list shows it: never its token, its prefix or its digest.
struct Client
{
	std::string id;
	std::string name;
	unsigned    scopes;
	unsigned    groups;     // bits of toolgroups.h
	time_t      created;
	/* When its token was last accepted, and 0 when not since the program started: kept in
	   memory and nowhere else, so that a request writes nothing to the flash. */
	time_t      last_used;

	Client() : scopes(0), groups(0), created(0), last_used(0) {}
};

/* What a revocation or a change of groups did to what is in effect, read under the lock the
   change holds, for the line the route says it in: whether a client of the id was in effect
   before and is now, and how it stood then and stands now. Two owners changing the same
   client at once each get what their own change did. */
struct ClientChange
{
	bool   was;
	bool   now;
	Client before;
	Client after;

	ClientChange() : was(false), now(false) {}
};

struct NewClient
{
	Client      client;
	// The token, here and nowhere else: what the box keeps cannot be turned back into it.
	std::string token;
};

/* Makes a client with this name, these scopes and these groups: draws its token and its id,
   writes its entry into the access file in use (configPath), and only then lets the token
   count.

   Refused with nothing written:
     a name clientNameUsable turns down           InvalidArgument  bad-string
     no scope, or a bit that is none of them       InvalidArgument  not-a-listed-value
     a group bit the table does not carry          InvalidArgument  unknown-group
     kMaxClients there already                     Conflict         no-room-for-a-result
     settings put back from an archive waiting     Conflict         webserver-not-configured
       for the restart (coreapi::SettingsWrite)
     a file that could not be written: none in     Internal         webserver-not-configured
       use, a link, not a regular file, a write
       that failed; the message says which
     no random bytes, or no digest                 Internal         box-unreadable

   Takes AccountLock, as every writer of the access file does, so a thread holding it or
   this module's own lock must not call this or any of the writers below. */
coreapi::Result<NewClient> createClient(const std::string &name, unsigned scopes, unsigned groups);

// Every client in effect, in the order they were made.
std::vector<Client> listClients();

/* WHAT TAKES ACCESS AWAY does not wait for the file: a revocation, groups taken from a client
   and a switch turned off are out of effect before the file is written, and stay out of
   effect where it cannot be, or while settings put back from an archive wait for the
   restart. Such a change is refused all the same, with the status and code createClient
   gives for the same reason, and the message adds that the change is in effect while the
   file still names what was taken away, which a restart would bring back. The next write
   that goes through puts what is in effect into the file. What adds access counts only
   once the file says so. */

/* Takes the client of this id out of effect and its entry out of the file; its token stops
   counting before the file loses it (above). NotFound no-such-name for an id no client has;
   refused as createClient is otherwise. done, where given, says what the call did. */
coreapi::Result<void> revokeClient(const std::string &id, ClientChange *done = NULL);

/* Gives the client of this id these groups and answers it as it then stands. What is taken
   away goes before the file says so (above), what is added only once it does: where the file
   could not be written, the client has what it had less what was taken away. InvalidArgument
   unknown-group for a bit the table does not carry, NotFound no-such-name for an id no
   client has, and refused as createClient is otherwise. done, where given, says what the call
   did. */
coreapi::Result<Client> setClientGroups(const std::string &id, unsigned groups, ClientChange *done = NULL);

/* The verifier /mcp is wired with (VerifyToken, contract.h): the client whose token bearer
   is, presented from the home network.

   Only Origin::Lan, only a token of the form above, found among the clients in effect by its
   prefix and confirmed by its digest, which is compared in constant time against every
   client. The digest is taken before the lookup, so how long the answer takes does not say
   whether a client of that prefix exists. An acceptance notes the moment as the client's
   last_used.

   The caller answered is the client: client_id its id, user its name, level from its
   scopes, external false, groups its groups.

   Every way of not being such a token, a revoked one among them, has one answer, Denied
   not-permitted with one message, which admit() turns into 401 invalid_token. Internal only
   where the digest could not be taken. resource is not read: a token of the home network is
   bound to no address, and the endpoint hands it over empty.

   Called by several threads at once, while a client is being made or revoked as well: it
   holds this module's lock for the lookup alone and never AccountLock. */
coreapi::Result<Caller> verifyHomeToken(const std::string &bearer, Origin origin, const std::string &resource);

/* THE LOCK ON WRONG TOKENS, kept per sender: the address off the socket (Credentials::peer),
   never one a header names. Apart from the budget of the login (auth.h), so that a client
   presenting a revoked token holds nobody back from signing in to the pages.

   kFreeWrongTokens wrong tokens from one sender are answered as wrong tokens. From then on
   the sender is held back for kWrongTokenHold seconds after its latest one: /mcp lets in
   nothing it sends but a request whose token counts, and answers everything else with 429.
   A wrong token while it is held back holds it back again from then, and each wrong token
   after a hold holds it back again at once. A sender that sent none for kWrongTokenForget
   seconds is forgotten, and a right token clears its record, held back or not, so that two
   clients behind one address, a router's, a container host's or the box's own, do not shut
   each other out.

   The admission of /mcp asks senderHeldBack before it hands the request to admit(), answers
   a sender held back that admit() did not let in with heldBackAnswer, and tells this what
   admit() made of the token: noteWrongToken where it did not verify, noteRightToken where
   it did.

   kMaxWrongTokenSenders at most are remembered: a new one makes room by forgetting the quiet
   ones and then the one quiet longest, so no number of senders grows the table. Timed on a
   monotonic clock: the box sets its wall clock after it has started, and that jump must
   neither let a sender go nor hold one longer.

   A hold that begins is said on the standard error, with the sender's address and nothing it
   sent, once per hold and for no more than kMaxHoldLines senders in kHoldLineWindow seconds on
   the whole box, the window counted from the first of them; one line more then says the rest
   go unnamed, so a sender that keeps changing its address cannot fill the log. No refusal of a
   token is said on its own. */
const unsigned kFreeWrongTokens      = 10;
const unsigned kWrongTokenHold       = 60;
const unsigned kWrongTokenForget     = 600;
const size_t   kMaxWrongTokenSenders = 256;
const unsigned kMaxHoldLines         = 16;
const unsigned kHoldLineWindow       = 3600;

// Whether peer is held back now; retry_after, where not NULL, gets the seconds left, 0 when not.
bool senderHeldBack(const std::string &peer, unsigned *retry_after);

void noteWrongToken(const std::string &peer);
void noteRightToken(const std::string &peer);

// The answer to a sender held back: 429 too-many-attempts, with the seconds left as Retry-After.
Response heldBackAnswer(unsigned retry_after);

/* THE SWITCHES of the access, two lines of the access file beside the tokens, kept in memory
   and read there whenever a request is admitted: mcp_enabled, off on a box nobody switched
   it on at, and mcp_allow_lan, on unless the owner turned it off. /mcp answers only while
   both are on.

   A line naming either that load cannot read, or one saying anything but true, 1, false or
   0, is that switch off, the least it can mean; a file load cannot read at all turns both
   off until one can be read. */
struct AccessSwitches
{
	bool enabled;
	bool allow_lan;

	AccessSwitches() : enabled(false), allow_lan(true) {}
};

// The switches in effect: what the last load read, or what a change wrote since.
AccessSwitches accessSwitches();

// Whether /mcp answers at all: both switches on.
bool accessOn();

// Which switches a change writes, and to what; one it does not name keeps its line as it stands.
struct SwitchChange
{
	bool set_enabled;
	bool enabled;
	bool set_allow_lan;
	bool allow_lan;

	SwitchChange() : set_enabled(false), enabled(false), set_allow_lan(false), allow_lan(false) {}
};

// The switches in effect before a change and after it, read under the lock the change holds.
struct SwitchesChange
{
	AccessSwitches before;
	AccessSwitches after;
};

/* Puts the switches a change names in effect without a restart and writes both switches, as
   the change leaves them, into the access file in use, answering the switches as they then
   stand. A switch turned off is off before the file says so, and stays off where the file
   could not be written (what takes access away, above); one turned on is on only once the
   file says so. Both lines go with every change, so the next write that goes through puts a
   switch kept off that way into the file as well. A change naming neither writes nothing.
   Refused as createClient is, for the same reasons and under the same lock. done, where
   given, holds the switches in effect before and after the call, success or not. */
coreapi::Result<AccessSwitches> changeAccessSwitches(const SwitchChange &change, SwitchesChange *done = NULL);

/* What the access file holds under a key this module reads, as httpd::load hands it over:
   the key not named; named on a line load cannot read (the rule in webconfig.h for a value
   that cannot be used); or named with a value. */
struct FileLine
{
	bool        named;
	bool        readable;
	std::string value;

	FileLine() : named(false), readable(false) {}
};

/* Puts the clients of an mcp_tokens line in effect in place of those before, for httpd::load,
   which holds AccountLock. Not named, and named but unreadable, are no clients at all, the
   least the key can mean. An entry that does not read back as this module writes one is
   dropped, and so is every entry past the first kMaxClients and one whose id an earlier one
   carries. A client that stays keeps its last_used.

   Answers what was dropped, one line each, naming an entry by its number and never by what it
   holds. The next write puts the clients in effect into the file, so what was dropped is gone
   from it then. */
std::vector<std::string> takeTokensLine(const FileLine &line);

/* Puts the switches of the mcp_enabled and mcp_allow_lan lines in effect, for httpd::load: a
   key not named is its default, and one named on a line load cannot read or with another
   word than true, 1, false and 0 is off. Answers what it found to say, one line each. */
std::vector<std::string> takeSwitchLines(const FileLine &enabled, const FileLine &allow_lan);

/* Both switches off, for httpd::load where it cannot read the access file at all, until a
   load can. Answers the line to say. */
std::string accessFileUnreadable();

/* The wall clock created and last_used are read off and the monotonic clock the lock is timed
   on, both standing at now; nought gives the real ones back. */
void setTokenClocksForTest(time_t now);

/* Forgets every client and every sender, puts the switches back to what a box nobody switched
   on has, and gives the real clocks back. */
void forgetAccessForTest();

// How many senders the lock remembers.
size_t wrongTokenSendersForTest();

} // namespace mcp
} // namespace httpd

#endif
