/*
 * allowlist.h - the plugins and settings sections the owner opens to AI clients
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Two lines of the access file name what an AI client may start and change: the
 * plugins by their id and the settings sections by their name. Empty is nothing.
 * Five sections can never be listed, and in a listed section a row can be written
 * only where the table in allowlist.cpp classifies it as harmless; a row it does not
 * name stays closed.
 *
 * A call is checked against one snapshot of both lists, taken when it is admitted,
 * so what changes the lists meanwhile changes nothing for that call and counts from
 * the next one. A change of the lists is merged, written and put in effect under
 * AccountLock, which every writer of the access file holds: two changes at once
 * follow one another, and neither works from what the other is replacing. What a
 * change takes away is out of effect before the file says so, and stays out where
 * the file cannot be written; what it adds counts only once the file says so.
 *
 * Built only with --enable-mcp.
 */

#ifndef __httpd_mcp_allowlist_h__
#define __httpd_mcp_allowlist_h__

#include "coreapi/base/result.h"
#include "coreapi/base/schema.h"
#include "coreapi/base/types.h"

#include <cstddef>
#include <string>
#include <vector>

namespace httpd
{
namespace mcp
{

/* Both lists as they stood at one moment, the revision they stood at, and whether the
   access file held them. A copy that nothing changes afterwards. The empty one opens
   nothing, at a revision the store never hands out. */
class AllowlistSnapshot
{
public:
	AllowlistSnapshot();
	AllowlistSnapshot(const std::vector<std::string> &plugins, const std::vector<std::string> &sections,
	                  const std::string &revision, bool saved = true);

	const std::vector<std::string> &plugins() const { return plugins_; }
	const std::vector<std::string> &sections() const { return sections_; }

	/* A generation and not a digest of the lists: every change in effect moves it on, and a
	   value drawn at each start of the program stands in front, so lists that come back to
	   what they once were never come back to that revision. */
	const std::string &revision() const { return revision_; }

	/* Whether these lists are the ones the access file holds: false from a change that
	   took something away and could not be written, from a write that could not read the
	   file or found its lines of the lists changed by hand, and after a load that left out
	   what a line held, until a write goes through or a load reads the lists whole and
	   leaves nothing out; a restart of the box or of its web server gives back what the
	   file still names. */
	bool saved() const { return saved_; }

	// Whether the list names exactly this id or this section.
	bool listsPlugin(const std::string &id) const;
	bool listsSection(const std::string &section) const;

private:
	std::vector<std::string> plugins_;
	std::vector<std::string> sections_;
	std::string              revision_;
	bool                     saved_;
};

// Both lists in effect now, as one snapshot.
AllowlistSnapshot allowlistSnapshot();

/* Why a section can never be opened to AI clients, worded to follow its name and
   "which"; NULL for one that can. network, parental, update, misc and weather never can,
   nor any section holding a credential. Says nothing about whether the section exists. */
const char *sectionNeverAllowable(const std::string &section);

// Whether the settings declare a section of this name.
bool sectionDeclared(const std::string &section);

enum class SectionAdmission
{
	Admitted,
	NotDeclared,
	NeverAllowable,
	NotListed
};

/* Whether a write into section may go ahead under s, as far as the section decides, in
   the order the members are declared in: the settings have it, it is one that can be
   opened, and s lists it. why, when given, is set to a sentence for anything but
   Admitted. */
SectionAdmission sectionAdmission(const AllowlistSnapshot &s, const std::string &section, std::string *why = NULL);

// What may become of one declared row: writable, or denied for the reason given.
struct RowClass
{
	bool        writable;
	// Worded to follow the key and "which"; NULL for a writable row.
	const char *why;
};

/* The class of a row. Writable only where the table names it writable and none of the
   rules that hold whatever the table says denies it: a row of a section never open, a
   credential, a path, a key code of the remote control, free text, which is every text
   but digits held to a rule, and a name chosen out of a list the box reads. A key the
   table does not name is denied. */
RowClass classifyRow(const coreapi::Descriptor &d);

/* One entry of that table: a key, and why it is denied, NULL for a writable one. Every
   row of the sections that can be opened is in it, also those only some boxes and builds
   declare. */
struct RowRule
{
	const char *key;
	const char *denied;
};

const RowRule *rowRules(size_t &count);

enum class KeyAdmission
{
	Admitted,
	// sectionAdmission() does not admit the section.
	SectionNotAdmitted,
	// A key no client may ever write whatever it is called.
	DeniedByName,
	// The section declares no row of that key, whether another section does or none.
	NotInSection,
	// A row of the section whose class is not writable.
	RowDenied
};

/* Whether an AI client holding s may write key as part of a write into section, in the
   order the members are declared in: the section is admitted (sectionAdmission), the key
   is not one no client may ever write whatever it is called, a row of that key is declared
   in that very section, and its class is writable. why, when given, is set to a sentence
   for anything but Admitted, which names the key only where it is a row the settings
   declare: a key nothing declares is text the caller chose, and is described instead. */
KeyAdmission keyAdmission(const AllowlistSnapshot &s, const std::string &section, const std::string &key,
                          std::string *why = NULL);

// Whether keyAdmission() admits the key.
bool keyAdmitted(const AllowlistSnapshot &s, const std::string &section, const std::string &key,
                 std::string *why = NULL);

/* Why id cannot stand for a plugin in the list, worded to follow "which"; NULL for one
   that can. One rule for what is saved, what is read back and what is started: letters,
   digits, the dot, the hyphen and the underscore, not starting with a dot, no two dots in
   a row, at most kMaxPluginIdBytes, and no name ending in .cfg, which the box would start
   as the plugin whose files carry the name in front of it. Nothing in it can step out of
   a directory, end a line, split the list or cut the line short. */
const char *pluginIdFault(const std::string &id);

// The most the route that starts a plugin takes as its name.
const size_t kMaxPluginIdBytes = 64;
const size_t kMaxListedPlugins = 256;

enum class PluginAdmission
{
	Admitted,
	BadId,
	NotListed,
	NotInstalled
};

/* Whether an AI client holding s may start the plugin of this id, in the order the
   members are declared in: the id keeps to pluginIdFault, s lists it, and installed has a
   plugin named exactly that, which is the name list_plugins answers. A plugin the box
   keeps out of its menus is no exception: a list names a plugin only where somebody chose
   that id, and there is no entry standing for more than one. What holds is the id, so a
   plugin whose files are replaced under the same name keeps its place. */
PluginAdmission pluginAdmission(const AllowlistSnapshot &s, const std::string &id,
                                const coreapi::PluginList &installed);

enum class AllowlistKind
{
	Plugins,
	Sections
};

enum class ChangeOutcome
{
	// In effect and in the access file.
	Done,
	// removeFromAllowlist: the list does not name it, and nothing changed.
	NotListed,
	// replaceAllowlists: the revision given is not the one in effect, and nothing changed.
	RevisionChanged,
	// replaceAllowlists: an entry cannot stand in its list (error), and nothing changed.
	Refused,
	/* The access file was not written (error). What the change takes away is out of
	   effect all the same, and what it adds is not in effect. */
	NotWritten,
	/* As NotWritten, because the lines of the lists in the access file are not what the
	   store last read or wrote there: changed by hand, or never read whole. Nothing is
	   written over them until a load reads them in. */
	FileChanged
};

struct AllowlistChange
{
	ChangeOutcome     outcome;
	coreapi::Error    error;
	// What is in effect as the call returns, whatever it came to.
	AllowlistSnapshot now;
	/* removeFromAllowlist, Done or NotWritten: the list no longer named the name, and the
	   lists were written as they stand, because a change before could not be. */
	bool              rewritten;

	AllowlistChange() : outcome(ChangeOutcome::Done), rewritten(false) {}
};

/* Puts plugins and sections in effect in place of both lists, and both into the access
   file, provided revision is the one in effect when the lock is taken. An entry named
   twice counts once in the lists. Refused with nothing changed, before any lock is taken
   and whatever the revision, for more than kMaxListedPlugins plugin entries as sent, a
   plugin id pluginIdFault turns away (bad-string), a section the settings do not declare
   (no-such-name) and one that can never be opened (bad-string): whoever calls this checks
   those first where it answers them apart. Nothing here asks which plugins are installed.

   Not written while settings put back from an archive wait for the restart (409
   webserver-not-configured), nor where the file cannot be written (500), nor where its
   lines of the lists are not what the store last read or wrote there (FileChanged): an edit
   by hand is not written over, and counts once a load reads it in. The message then says
   where something was taken away all the same, and that a restart of the box or of its web
   server would give it back where the file still names it. */
AllowlistChange replaceAllowlists(const std::vector<std::string> &plugins, const std::vector<std::string> &sections,
                                  const std::string &revision);

/* Takes name out of one list, at once and whatever the file does after, and writes both
   lists as they then stand. Needs no revision, so a revocation always goes through. Where
   the file is not written, for the reasons replaceAllowlists gives, name is out of effect
   all the same, the message says so, and the lists are not saved (AllowlistSnapshot) until
   a write goes through. Meanwhile a name the list no longer names is taken out again: the
   lists are written as they stand (rewritten), so the revocation can be tried until the
   file holds it. Otherwise a name the list does not name is NotListed. A replacement
   writes the lists whatever it changes, so one that keeps them as they stand does the
   same. */
AllowlistChange removeFromAllowlist(AllowlistKind kind, const std::string &name);

/* What one read of the access file found under the key of one list, for httpd::load:
   how many lines name the key, as load takes a name, a line holding the key alone among
   them, whether all of them can be read, the value of the last one, and every one of them
   as the file holds it, each with its line end where it has one. A line without an equals
   sign or without a line end, as the last line of a file cut short ends, cannot be read:
   what it holds may be less than was written. */
struct ListLine
{
	unsigned    named;
	bool        readable;
	std::string value;
	std::string raw;

	ListLine() : named(0), readable(true) {}
};

// What a change answers where the lines of the lists were changed by hand (FileChanged).
const char kListsChangedByHand[] = "the lines of the allowlists in the access file are not what the box last read or "
                                   "wrote there, as an edit by hand leaves them, so nothing was written over them; a "
                                   "restart of the box or of its web server brings them in";

enum class ListsWrite
{
	Written,
	// The file holds other lines under the keys than expected, and nothing was written.
	FileChanged,
	// As NotWritten, before the file could be read whole to compare: it is gone, a link, no
	// regular file, or cannot be read to its end.
	Unread,
	// Not written, the reason in httpd::configProblems().
	NotWritten
};

/* Writes plugins and sections as the values of the two lines of the lists, as
   httpd::writeAccessLines writes lines, provided the file at path still holds under both
   keys what plugins_was and sections_was say, as one read finds them, in the very read the
   write is made from. Kept beside the other writers of the access file (webconfig.cpp). The
   caller holds AccountLock. */
ListsWrite writeListLines(const std::string &path, const std::string &plugins, const std::string &sections,
                          const ListLine &plugins_was, const ListLine &sections_was);

/* Puts the lists of one read of the access file in effect, for httpd::load, which holds
   AccountLock. A file not read whole, a key named on more than one line, and a line that
   cannot be read leave both lists empty, the least either can mean. Otherwise each list
   is its line's entries, separated by commas, and a key no line names is the empty list.
   An entry that cannot stand in its list is dropped, and so is one named before and
   every plugin past the first kMaxListedPlugins. The lists are saved only where the file
   holds them as they are then in effect: not where it was not read whole, where a line
   left both empty or where an entry was dropped, and a write of the lists as they stand
   puts that right. The store keeps the lines as read, to know a later change by hand.
   Answers what it found to say, one line each, naming an entry by its number. */
std::vector<std::string> takeAllowlistLines(bool whole, const ListLine &plugins, const ListLine &sections);

/* Both lists empty and not saved, for httpd::load where it cannot read the access file at
   all, until a load can; nothing is written over the file meanwhile. Answers the line to
   say. */
std::string allowlistsUnreadable();

// Both lists empty, as a box nobody opened anything on has them.
void forgetAllowlistsForTest();

} // namespace mcp
} // namespace httpd

#endif
