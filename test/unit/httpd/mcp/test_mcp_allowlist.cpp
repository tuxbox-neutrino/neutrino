/*
 * test_mcp_allowlist.cpp - the plugins and settings sections the owner opens to AI clients
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Every case that reads or writes the lists writes the access file of a directory of
 * its own and loads it the way the program does on its way up, then changes the lists
 * through the functions the management routes call. What is in effect is read back as
 * a snapshot, and what the file says by loading it again.
 */

#include "support/catch.hpp"

#include <config.h>

#include "httpd/webconfig.h"
#include "httpd/mcp/allowlist.h"
#include "httpd/mcp/tokens.h"

#include "coreapi/base/accessfiles.h"
#include "coreapi/base/schema.h"
#include "coreapi/base/settingswrites.h"
#include "coreapi/settings/settings.h"
#include "coreapi/settings/settingstable.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <dirent.h>
#include <unistd.h>

using httpd::mcp::AllowlistChange;
using httpd::mcp::AllowlistKind;
using httpd::mcp::AllowlistSnapshot;
using httpd::mcp::ChangeOutcome;
using httpd::mcp::PluginAdmission;
using httpd::mcp::SectionAdmission;

namespace
{

const char kLines[] = "# kept as it stands\nusername=owner\nlan_read=10.0.0.0/8\n";

// What a refusal says of what a change took away and the access file may still name.
const char kGivesBack[] = "a restart of the box or of its web server would give it back where the access file still "
                          "names it";

typedef std::vector<std::string> Names;

Names names(const char *a = NULL, const char *b = NULL, const char *c = NULL, const char *d = NULL)
{
	Names out;
	const char *all[] = { a, b, c, d };
	for (size_t i = 0; i < 4 && all[i] != NULL; ++i)
		out.push_back(all[i]);
	return out;
}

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

/* A directory of the case's own with the access file in it under the name the box gives it,
   loaded as the program loads it. Every seam a case set is put back on the way out, and the
   lists are emptied on both ends. */
struct AccessBox
{
	std::string dir;
	std::string path;

	explicit AccessBox(const std::string &text = kLines)
	{
		httpd::mcp::forgetAccessForTest();
		httpd::mcp::forgetAllowlistsForTest();
		char made[] = "/tmp/test_mcp_allowlist_XXXXXX";
		REQUIRE(::mkdtemp(made) != NULL);
		dir = made;
		path = dir + "/nhttpd-access.conf";
		writeText(path, text);
		REQUIRE(httpd::load(path));
	}

	~AccessBox()
	{
		httpd::setBeforeReplaceForTest(NULL);
		httpd::setRewriteReadForTest(NULL);
		httpd::setAccountLockProbeForTest(NULL);
		coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
		httpd::setConfigForTest(httpd::defaultWebConfig());
		httpd::mcp::forgetAccessForTest();
		httpd::mcp::forgetAllowlistsForTest();
		::unlink(httpd::workingFile(path).c_str());
		::unlink(path.c_str());
		::rmdir(dir.c_str());
	}

	void reload(const std::string &text)
	{
		writeText(path, text);
		REQUIRE(httpd::load(path));
	}

private:
	AccessBox(const AccessBox &);
	AccessBox &operator=(const AccessBox &);
};

// Thaws what a case froze however it ends.
struct Frozen
{
	Frozen() { coreapi::SettingsWrite::freeze(); }
	~Frozen() { coreapi::SettingsWrite::thaw(); }
};

coreapi::PluginInfo plugin(const std::string &name, bool hidden = false)
{
	coreapi::PluginInfo p;
	p.name = name;
	p.title = name + " the plugin";
	p.kind = coreapi::PluginKind::Lua;
	p.hidden = hidden;
	return p;
}

AllowlistChange replaced(const Names &plugins, const Names &sections)
{
	return httpd::mcp::replaceAllowlists(plugins, sections, httpd::mcp::allowlistSnapshot().revision());
}

const httpd::mcp::RowRule *ruleOf(const std::string &key)
{
	size_t count = 0;
	const httpd::mcp::RowRule *rules = httpd::mcp::rowRules(count);
	for (size_t i = 0; i < count; ++i)
	{
		if (key == rules[i].key)
			return &rules[i];
	}
	return NULL;
}

const coreapi::Descriptor *declared(const std::string &key)
{
	const coreapi::Descriptor *t = coreapi::settingsTable();
	const size_t n = coreapi::settingsTableCount();
	for (size_t i = 0; i < n; ++i)
	{
		if (t[i].key != NULL && key == t[i].key)
			return &t[i];
	}
	return NULL;
}

/* Every row the declaration writes out, whatever this build compiles of it: the key of
   each xxxRow("key") in the table files, with the section its .section() names. */
std::map<std::string, std::string> rowsInTheSource()
{
	std::map<std::string, std::string> rows;
	DIR *d = ::opendir(COREAPI_SETTINGS_DIR);
	REQUIRE(d != NULL);
	std::vector<std::string> files;
	for (struct dirent *e = ::readdir(d); e != NULL; e = ::readdir(d))
	{
		const std::string name = e->d_name;
		if (name == "settingstable.cpp" || (name.compare(0, 14, "settingstable_") == 0 && name.size() > 18 &&
		                                    name.compare(name.size() - 4, 4, ".cpp") == 0))
			files.push_back(name);
	}
	::closedir(d);
	REQUIRE(files.size() >= 11u);

	const char *const builders[] = { "boolRow(\"", "enumRow(\"", "intRow(\"", "keyRow(\"", "textRow(\"" };
	for (size_t f = 0; f < files.size(); ++f)
	{
		std::ifstream in((std::string(COREAPI_SETTINGS_DIR) + "/" + files[f]).c_str());
		REQUIRE(in.good());
		std::string line;
		std::string key;
		while (std::getline(in, line))
		{
			const size_t comment = line.find("//");
			if (comment != std::string::npos)
				line.erase(comment);
			for (size_t b = 0; b < sizeof(builders) / sizeof(builders[0]); ++b)
			{
				const size_t at = line.find(builders[b]);
				if (at == std::string::npos)
					continue;
				const size_t from = at + std::strlen(builders[b]);
				key = line.substr(from, line.find('"', from) - from);
				REQUIRE(rows.find(key) == rows.end());
				rows[key] = std::string();
			}
			const size_t section = line.find(".section(\"");
			if (section != std::string::npos && !key.empty())
			{
				const size_t from = section + 10;
				rows[key] = line.substr(from, line.find('"', from) - from);
			}
		}
	}
	return rows;
}

} // namespace

TEST_CASE("empty lists open nothing, and a file without their lines leaves them empty", "[mcp][allowlist]")
{
	const AllowlistSnapshot none;
	CHECK(none.plugins().empty());
	CHECK(none.sections().empty());
	CHECK_FALSE(none.listsSection("osd"));

	AccessBox box;
	const AllowlistSnapshot s = httpd::mcp::allowlistSnapshot();
	CHECK(s.plugins().empty());
	CHECK(s.sections().empty());
	CHECK_FALSE(s.revision().empty());
	CHECK(httpd::configProblems().empty());

	const coreapi::PluginList installed(1, plugin("Alpha"));
	CHECK(httpd::mcp::sectionAdmission(s, "osd") == SectionAdmission::NotListed);
	CHECK_FALSE(httpd::mcp::keyAdmitted(s, "osd", "menu_pos"));
	CHECK(httpd::mcp::pluginAdmission(s, "Alpha", installed) == PluginAdmission::NotListed);
	CHECK(httpd::mcp::pluginAdmission(none, "Alpha", installed) == PluginAdmission::NotListed);

	// an empty line is an empty list
	box.reload(std::string(kLines) + "mcp_allowed_plugins=\nmcp_allowed_sections=\n");
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
}

TEST_CASE("a file not read whole, a key named twice and a line that cannot be read leave both lists empty",
          "[mcp][allowlist]")
{
	const std::string good = "mcp_allowed_plugins=Alpha,Beta\nmcp_allowed_sections=osd,video\n";
	AccessBox box(std::string(kLines) + good);
	REQUIRE(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha", "Beta"));
	REQUIRE(httpd::mcp::allowlistSnapshot().sections() == names("osd", "video"));

	struct Bad
	{
		const char *text;
		const char *key;
	};
	const Bad bad[] = {
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_plugins=Beta\nmcp_allowed_sections=osd\n", "mcp_allowed_plugins" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\nmcp_allowed_sections=osd\n", "mcp_allowed_sections" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\nMcp_Allowed_Plugins=Beta\n", "mcp_allowed_plugins" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd # the menus\n", "mcp_allowed_sections" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd,#video\n", "mcp_allowed_sections" },
		{ "mcp_allowed_plugins=Alpha\nMCP_ALLOWED_SECTIONS=osd\n", "mcp_allowed_sections" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections = osd\n", "mcp_allowed_sections" },
		{ "mcp_allowed_plugins=Alpha\r\nmcp_allowed_sections=osd\n", "mcp_allowed_plugins" },
		{ "mcp_allowed_plugins= Alpha\nmcp_allowed_sections=osd\n", "mcp_allowed_plugins" },
		// the last line without its end, cut where what is left is a list that would stand
		{ "mcp_allowed_sections=osd\nmcp_allowed_plugins=Alpha", "mcp_allowed_plugins" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd", "mcp_allowed_sections" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections", "mcp_allowed_sections" },
		// a line holding a key alone, on its own and after a line that would stand
		{ "mcp_allowed_plugins\nmcp_allowed_sections=osd\n", "mcp_allowed_plugins" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\nmcp_allowed_plugins\n", "mcp_allowed_plugins" },
		{ "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n  MCP_Allowed_Sections \n", "mcp_allowed_sections" },
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
	{
		INFO("file " << i);
		box.reload(std::string(kLines) + bad[i].text);
		CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
		CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
		CHECK(anyProblemMentions(bad[i].key));
	}

	// read as they should be written, both are back
	box.reload(std::string(kLines) + good);
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd", "video"));
}

TEST_CASE("the box ends every line it writes, and a write takes a line cut short or holding a key alone out",
          "[mcp][allowlist]")
{
	// a line holding a key alone, and the last line without its end
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins\nmcp_allowed_sections=osd,vid");
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());

	REQUIRE(replaced(names("Alpha"), names("osd", "video")).outcome == ChangeOutcome::Done);
	std::string text = textOf(box.path);
	REQUIRE_FALSE(text.empty());
	CHECK(text[text.size() - 1] == '\n');
	CHECK(text.find(kLines) == 0);
	CHECK(text.find("\nmcp_allowed_plugins\n") == std::string::npos);
	CHECK(text.find("vid\n") == std::string::npos);
	CHECK(linesNaming(text, "mcp_allowed_plugins") == 1u);
	CHECK(linesNaming(text, "mcp_allowed_sections") == 1u);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd", "video"));

	// another key on the last line without its end gets one, so the lists after it stand
	box.reload("# kept as it stands\nusername=owner\nlan_read=10.0.0.0/8");
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	REQUIRE(replaced(names("Alpha"), names("osd")).outcome == ChangeOutcome::Done);
	text = textOf(box.path);
	CHECK(text.find("lan_read=10.0.0.0/8\nmcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n") !=
	      std::string::npos);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd"));
}

namespace
{

ssize_t readFails(int, void *, size_t)
{
	errno = EIO;
	return -1;
}

// Hands over the first byte of the file, then says the file has ended.
bool short_read_ended = false;

ssize_t readStopsShort(int fd, void *buf, size_t count)
{
	if (short_read_ended)
		return 0;
	short_read_ended = true;
	return ::read(fd, buf, count < 1 ? count : 1);
}

} // namespace

TEST_CASE("a read of the lists that fails or stops short leaves both empty, and so does a file that cannot be read",
          "[mcp][allowlist]")
{
	const std::string good = std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n";
	AccessBox box(good);
	REQUIRE(httpd::mcp::allowlistSnapshot().sections() == names("osd"));

	httpd::setRewriteReadForTest(readFails);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
	CHECK(anyProblemMentions("mcp_allowed_sections"));

	short_read_ended = false;
	httpd::setRewriteReadForTest(readStopsShort);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
	httpd::setRewriteReadForTest(NULL);

	REQUIRE(httpd::load(box.path));
	REQUIRE(httpd::mcp::allowlistSnapshot().sections() == names("osd"));

	// a file the reader cannot read at all empties both until it can
	REQUIRE_FALSE(httpd::load(box.dir + "/there-is-no-such-file"));
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
	CHECK(anyProblemMentions("no settings section is open to AI clients until the access file can be read"));
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
}

TEST_CASE("an entry that cannot stand in its list is dropped and named by its number", "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) +
	              "mcp_allowed_plugins=Alpha,../etc,Beta.cfg,,Alpha,Gamma\n"
	              "mcp_allowed_sections=osd,network,nonsense,video,osd\n");
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha", "Gamma"));
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd", "video"));
	CHECK(anyProblemMentions("mcp_allowed_plugins: entry 2"));
	CHECK(anyProblemMentions("mcp_allowed_plugins: entry 3"));
	CHECK(anyProblemMentions("mcp_allowed_plugins: entry 4"));
	CHECK(anyProblemMentions("mcp_allowed_plugins: entry 5"));
	CHECK(anyProblemMentions("mcp_allowed_sections: entry 2"));
	CHECK(anyProblemMentions("mcp_allowed_sections: entry 3"));
	CHECK(anyProblemMentions("mcp_allowed_sections: entry 5"));
	CHECK_FALSE(anyProblemMentions("../etc"));
	CHECK_FALSE(anyProblemMentions("nonsense"));
}

TEST_CASE("network, parental, update, misc and weather can never be opened", "[mcp][allowlist]")
{
	AccessBox box;
	const char *const never[] = { "network", "parental", "update", "misc", "weather" };
	const char *const open[] = { "general", "audio", "cam", "channel", "display", "hdd", "keybindings", "osd",
	                             "player", "recording", "video" };
	for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); ++i)
	{
		INFO(never[i]);
		CHECK(httpd::mcp::sectionDeclared(never[i]));
		const char *why = httpd::mcp::sectionNeverAllowable(never[i]);
		REQUIRE(why != NULL);
		CHECK(std::strlen(why) > 0);

		// not in a list a snapshot was handed, not in a replacement, not out of the file
		const AllowlistSnapshot listed(Names(), names(never[i]), "x");
		std::string said;
		CHECK(httpd::mcp::sectionAdmission(listed, never[i], &said) == SectionAdmission::NeverAllowable);
		CHECK_FALSE(said.empty());
		const Names was = httpd::mcp::allowlistSnapshot().sections();
		const AllowlistChange r = replaced(Names(), names("osd", never[i]));
		CHECK(r.outcome == ChangeOutcome::Refused);
		CHECK(httpd::mcp::allowlistSnapshot().sections() == was);
		box.reload(std::string(kLines) + "mcp_allowed_sections=osd," + never[i] + "\n");
		CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd"));
		CHECK(anyProblemMentions(never[i]));
	}
	for (size_t i = 0; i < sizeof(open) / sizeof(open[0]); ++i)
	{
		INFO(open[i]);
		CHECK(httpd::mcp::sectionDeclared(open[i]));
		CHECK(httpd::mcp::sectionNeverAllowable(open[i]) == NULL);
	}
	CHECK(coreapi::settings::sectionHoldsSecret("misc"));
	CHECK_FALSE(coreapi::settings::sectionHoldsSecret("osd"));

	// a section the settings do not declare is never admitted either
	const AllowlistSnapshot made_up(Names(), names("nonsense"), "x");
	CHECK_FALSE(httpd::mcp::sectionDeclared("nonsense"));
	CHECK(httpd::mcp::sectionAdmission(made_up, "nonsense") == SectionAdmission::NotDeclared);
	CHECK(replaced(Names(), names("nonsense")).outcome == ChangeOutcome::Refused);
}

TEST_CASE("a key is admitted only in a listed section that declares it, and only where its row is writable",
          "[mcp][allowlist]")
{
	Names open = names("osd", "player", "video", "misc");
	open.push_back("network");
	const AllowlistSnapshot s(Names(), open, "x");
	std::string why;
	CHECK(httpd::mcp::sectionAdmission(s, "osd") == SectionAdmission::Admitted);
	CHECK(httpd::mcp::keyAdmitted(s, "osd", "menu_pos", &why));
	CHECK(httpd::mcp::keyAdmitted(s, "player", "spectrum"));

	const char *const refused[][2] = {
		{ "osd", "font_file" },         // a file
		{ "osd", "screenshot_dir" },    // a folder
		{ "osd", "theme_name" },        // a file chosen from a list
		{ "osd", "osd_resolution" },    // classified as denied
		{ "osd", "channellist_show_channellogo" },
		{ "video", "video_43mode" },
		{ "osd", "video_43mode" },      // declared in another section
		{ "osd", "no_such_setting" },   // declared nowhere
		{ "osd", "flag_camd_x" },       // never, whatever it is called
		{ "osd", "ci_save_pincode_1" }, // never, whatever it is called
		{ "audio", "start_volume" },    // a section not listed
		{ "misc", "epg_dir" },          // a section never open
		{ "network", "network_ntpserver" },
	};
	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
	{
		INFO(refused[i][0] << "/" << refused[i][1]);
		why.clear();
		CHECK_FALSE(httpd::mcp::keyAdmitted(s, refused[i][0], refused[i][1], &why));
		CHECK_FALSE(why.empty());
	}
	// the rule on the name answers before the declaration is asked
	why.clear();
	CHECK_FALSE(httpd::mcp::keyAdmitted(s, "osd", "flag_camd_x", &why));
	CHECK(why.find("at boot") != std::string::npos);
	why.clear();
	CHECK_FALSE(httpd::mcp::keyAdmitted(s, "osd", "ci_save_pincode_1", &why));
	CHECK(why.find("PIN") != std::string::npos);
}

TEST_CASE("a plugin starts only where it is installed and its id is listed, a hidden one too", "[mcp][allowlist]")
{
	coreapi::PluginList installed;
	installed.push_back(plugin("Alpha"));
	installed.push_back(plugin("Hidden", true));

	const AllowlistSnapshot alpha(names("Alpha"), Names(), "x");
	CHECK(httpd::mcp::pluginAdmission(alpha, "Alpha", installed) == PluginAdmission::Admitted);
	CHECK(httpd::mcp::pluginAdmission(alpha, "Hidden", installed) == PluginAdmission::NotListed);
	CHECK(httpd::mcp::pluginAdmission(alpha, "Unknown", installed) == PluginAdmission::NotListed);
	CHECK(httpd::mcp::pluginAdmission(alpha, "alpha", installed) == PluginAdmission::NotListed);
	// the name the box would also start Alpha by is no name the list takes
	CHECK(httpd::mcp::pluginAdmission(alpha, "Alpha.cfg", installed) == PluginAdmission::BadId);

	const AllowlistSnapshot chosen(names("Alpha", "Hidden", "Gone"), Names(), "x");
	CHECK(httpd::mcp::pluginAdmission(chosen, "Hidden", installed) == PluginAdmission::Admitted);
	CHECK(httpd::mcp::pluginAdmission(chosen, "Gone", installed) == PluginAdmission::NotInstalled);

	// what holds is the id: the plugin under it replaced, it is still the one listed
	coreapi::PluginList replaced_files(1, plugin("Alpha"));
	replaced_files[0].title = "something else entirely";
	replaced_files[0].kind = coreapi::PluginKind::Script;
	CHECK(httpd::mcp::pluginAdmission(alpha, "Alpha", replaced_files) == PluginAdmission::Admitted);
}

TEST_CASE("an id with a path part, a control byte or a .cfg ending is refused when saved and when started",
          "[mcp][allowlist]")
{
	AccessBox box;
	const std::string longest(httpd::mcp::kMaxPluginIdBytes, 'A');
	const char *const fine[] = { "Alpha", "lua_epg-filter.v2", "a.b.c", "0" };
	for (size_t i = 0; i < sizeof(fine) / sizeof(fine[0]); ++i)
	{
		INFO(fine[i]);
		CHECK(httpd::mcp::pluginIdFault(fine[i]) == NULL);
	}
	CHECK(httpd::mcp::pluginIdFault(longest) == NULL);
	// the most the route that starts a plugin takes, and not a byte more
	CHECK(httpd::mcp::pluginIdFault(std::string(64, 'A')) == NULL);
	CHECK(httpd::mcp::pluginIdFault(std::string(65, 'A')) != NULL);

	const std::string bad[] = {
		"", "a/b", "/abs", "..", "../x", "x/..", "a..b", ".", ".hidden", "x\n", "x\t", std::string("x\x01", 2),
		std::string("x\0y", 3), "Alpha.cfg", "Alpha.CFG", "a,b", "a#b", "a=b", "a b", " a", "a ", "a;b",
		"a\\b", "\xc3\xa4", longest + "A",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
	{
		INFO("id " << i);
		CHECK(httpd::mcp::pluginIdFault(bad[i]) != NULL);

		const AllowlistChange r = replaced(Names(1, bad[i]), Names());
		CHECK(r.outcome == ChangeOutcome::Refused);
		CHECK(r.error.code == coreapi::ErrorCode::BadString);
		CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());

		// a snapshot handed the id all the same, and a plugin by that name, start nothing
		const AllowlistSnapshot listed(Names(1, bad[i]), Names(), "x");
		const coreapi::PluginList installed(1, plugin(bad[i]));
		CHECK(httpd::mcp::pluginAdmission(listed, bad[i], installed) == PluginAdmission::BadId);
	}
	CHECK(textOf(box.path) == kLines);

	// more ids than a list holds are refused whole
	Names many;
	for (size_t i = 0; i <= httpd::mcp::kMaxListedPlugins; ++i)
		many.push_back("p" + std::to_string(i));
	CHECK(replaced(many, Names()).outcome == ChangeOutcome::Refused);
	many.pop_back();
	CHECK(replaced(many, Names()).outcome == ChangeOutcome::Done);
}

namespace
{

// Whether an AccountLock was taken since the probe was set.
std::atomic<bool> lock_taken(false);

void lockTaken()
{
	lock_taken = true;
}

} // namespace

TEST_CASE("a list that cannot stand is refused before any lock is taken, whatever the revision", "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n");
	Names many;
	for (size_t i = 0; i <= httpd::mcp::kMaxListedPlugins; ++i)
		many.push_back("p" + std::to_string(i));
	// counted as sent: one name more than a list holds is one too many, named twice or not
	Names repeated(httpd::mcp::kMaxListedPlugins, "Alpha");
	repeated.push_back("Alpha");

	struct Lists
	{
		Names plugins;
		Names sections;
	};
	const Lists refused[] = {
		{ many, Names() },
		{ repeated, Names() },
		{ names("Alpha", "../x"), Names() },
		{ names("Alpha"), names("osd", "nonsense") },
		{ names("Alpha"), names("osd", "osd", "misc") },
	};
	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
	{
		INFO("list " << i);
		lock_taken = false;
		httpd::setAccountLockProbeForTest(lockTaken);
		const AllowlistChange r = httpd::mcp::replaceAllowlists(refused[i].plugins, refused[i].sections, "stale");
		httpd::setAccountLockProbeForTest(NULL);
		CHECK(r.outcome == ChangeOutcome::Refused);
		CHECK_FALSE(lock_taken);
		CHECK(r.now.plugins() == names("Alpha"));
		CHECK(r.now.sections() == names("osd"));
	}

	// a list that can stand takes the lock, and only under it is the revision compared
	lock_taken = false;
	httpd::setAccountLockProbeForTest(lockTaken);
	const AllowlistChange stale = httpd::mcp::replaceAllowlists(names("Alpha", "Alpha"), names("osd", "osd"), "stale");
	httpd::setAccountLockProbeForTest(NULL);
	CHECK(stale.outcome == ChangeOutcome::RevisionChanged);
	CHECK(lock_taken);
}

TEST_CASE("both lists are written into the access file and read back as they were", "[mcp][allowlist]")
{
	AccessBox box;
	const AllowlistChange r = replaced(names("Beta", "Alpha", "Beta"), names("video", "osd"));
	REQUIRE(r.outcome == ChangeOutcome::Done);
	CHECK(r.now.plugins() == names("Beta", "Alpha"));
	CHECK(r.now.sections() == names("video", "osd"));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta", "Alpha"));

	const std::string text = textOf(box.path);
	CHECK(text.find(kLines) == 0);
	CHECK(text.find("mcp_allowed_plugins=Beta,Alpha\n") != std::string::npos);
	CHECK(text.find("mcp_allowed_sections=video,osd\n") != std::string::npos);
	CHECK(linesNaming(text, "mcp_allowed_plugins") == 1u);
	CHECK(linesNaming(text, "mcp_allowed_sections") == 1u);

	const std::string before = httpd::mcp::allowlistSnapshot().revision();
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta", "Alpha"));
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("video", "osd"));
	CHECK(httpd::mcp::allowlistSnapshot().revision() != before);

	// a removal writes both lines as they then stand
	REQUIRE(httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Beta").outcome == ChangeOutcome::Done);
	REQUIRE(httpd::mcp::removeFromAllowlist(AllowlistKind::Sections, "video").outcome == ChangeOutcome::Done);
	CHECK(httpd::mcp::removeFromAllowlist(AllowlistKind::Sections, "video").outcome == ChangeOutcome::NotListed);
	CHECK(textOf(box.path).find("mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n") != std::string::npos);

	// and empty lists are lines of their own, written and read back as nothing
	REQUIRE(replaced(Names(), Names()).outcome == ChangeOutcome::Done);
	CHECK(textOf(box.path).find("mcp_allowed_plugins=\nmcp_allowed_sections=\n") != std::string::npos);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
}

TEST_CASE("a revision moves on with every change and never comes back with the lists", "[mcp][allowlist]")
{
	AccessBox box;
	const std::string empty_at = httpd::mcp::allowlistSnapshot().revision();
	REQUIRE(replaced(names("Alpha"), Names()).outcome == ChangeOutcome::Done);
	const std::string granted_at = httpd::mcp::allowlistSnapshot().revision();
	CHECK(granted_at != empty_at);
	REQUIRE(httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha").outcome == ChangeOutcome::Done);
	const AllowlistSnapshot again = httpd::mcp::allowlistSnapshot();
	CHECK(again.plugins().empty());
	CHECK(again.revision() != empty_at);
	CHECK(again.revision() != granted_at);

	// a form read before either change grants nothing, though the lists are as it read them
	const AllowlistChange stale = httpd::mcp::replaceAllowlists(names("Alpha"), Names(), empty_at);
	CHECK(stale.outcome == ChangeOutcome::RevisionChanged);
	CHECK(stale.now.plugins().empty());
	CHECK(stale.now.revision() == again.revision());
	CHECK(httpd::mcp::replaceAllowlists(names("Alpha"), Names(), granted_at).outcome ==
	      ChangeOutcome::RevisionChanged);
	CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
	CHECK(textOf(box.path).find("mcp_allowed_plugins=\n") != std::string::npos);

	// the revision in effect goes through
	CHECK(httpd::mcp::replaceAllowlists(names("Beta"), Names(), again.revision()).outcome == ChangeOutcome::Done);

	// a snapshot already taken stays as it was
	CHECK(again.plugins().empty());
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
}

namespace
{

// What a second change, started while the first stood at its write, came to and saw.
std::thread *second = NULL;
std::atomic<bool> second_done(false);
std::atomic<bool> second_at_the_lock(false);
std::atomic<bool> second_waited(false);
AllowlistChange second_change;
std::string first_revision;

// Called by the next AccountLock to be taken, the second change's, just before it takes it.
void secondAtTheLock()
{
	second_at_the_lock = true;
}

/* Starts the second change while the first holds AccountLock at its write, and goes on only
   once the second has come to that lock, where it has to wait until the first is written and
   in effect. A change that read or wrote the lists without taking the lock never comes to it,
   and then second_waited stays false however busy the machine is. */
void startSecond(void (*body)())
{
	second_done = false;
	second_at_the_lock = false;
	httpd::setAccountLockProbeForTest(secondAtTheLock);
	second = new std::thread([body]() {
		body();
		second_done = true;
	});
	for (int i = 0; i < 1000 && !second_at_the_lock; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	httpd::setAccountLockProbeForTest(NULL);
	second_waited = second_at_the_lock && !second_done;
}

void joinSecond()
{
	REQUIRE(second != NULL);
	second->join();
	delete second;
	second = NULL;
}

void putBetaBack()
{
	second_change = httpd::mcp::replaceAllowlists(names("Alpha", "Beta"), names("osd"), first_revision);
}

void takeAlphaAway()
{
	second_change = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
}

void duringFirstPutBetaBack(const std::string &)
{
	httpd::setBeforeReplaceForTest(NULL);
	startSecond(putBetaBack);
}

void duringFirstTakeAlphaAway(const std::string &)
{
	httpd::setBeforeReplaceForTest(NULL);
	startSecond(takeAlphaAway);
}

} // namespace

TEST_CASE("two changes at once lose no revocation", "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha,Beta\nmcp_allowed_sections=osd\n");

	SECTION("a replacement from the same revision cannot bring back what another one took away")
	{
		/* Both read the lists at one revision. The first takes Beta away, the second, from
		   a form that still shows Beta, would put it back and starts while the first is
		   being written. */
		first_revision = httpd::mcp::allowlistSnapshot().revision();
		httpd::setBeforeReplaceForTest(duringFirstPutBetaBack);
		const AllowlistChange first =
			httpd::mcp::replaceAllowlists(names("Alpha"), names("osd"), first_revision);
		joinSecond();
		CHECK(second_waited);
		REQUIRE(first.outcome == ChangeOutcome::Done);
		CHECK(second_change.outcome == ChangeOutcome::RevisionChanged);
		CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
	}

	SECTION("a removal during a replacement acts on what the replacement wrote")
	{
		first_revision = httpd::mcp::allowlistSnapshot().revision();
		httpd::setBeforeReplaceForTest(duringFirstTakeAlphaAway);
		const AllowlistChange first =
			httpd::mcp::replaceAllowlists(names("Alpha", "Beta", "Gamma"), names("osd", "video"), first_revision);
		joinSecond();
		CHECK(second_waited);
		REQUIRE(first.outcome == ChangeOutcome::Done);
		CHECK(second_change.outcome == ChangeOutcome::Done);
		CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta", "Gamma"));
		CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd", "video"));
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta", "Gamma"));
	}
}

namespace
{

AllowlistSnapshot at_the_write;

void lookAtTheLists(const std::string &)
{
	std::thread other([]() { at_the_write = httpd::mcp::allowlistSnapshot(); });
	other.join();
}

} // namespace

TEST_CASE("what a change takes away is out of effect before the file says so, what it adds only after",
          "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n");
	httpd::setBeforeReplaceForTest(lookAtTheLists);
	REQUIRE(replaced(names("Beta"), names("osd", "video")).outcome == ChangeOutcome::Done);
	CHECK(at_the_write.plugins().empty());
	CHECK(at_the_write.sections() == names("osd"));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd", "video"));
}

TEST_CASE("a removal counts at once where the file is not written, and an addition only once it is",
          "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha,Beta\nmcp_allowed_sections=osd\n");
	const std::string before = textOf(box.path);

	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const AllowlistChange removed = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK(removed.outcome == ChangeOutcome::NotWritten);
	CHECK(removed.error.status == coreapi::Status::Internal);
	CHECK(removed.error.message.find(kGivesBack) != std::string::npos);
	CHECK(removed.now.plugins() == names("Beta"));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	CHECK(textOf(box.path) == before);

	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const AllowlistChange added = replaced(names("Beta", "Gamma"), names("osd", "video"));
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK(added.outcome == ChangeOutcome::NotWritten);
	CHECK(added.error.message.find("restart") == std::string::npos);
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd"));

	{
		Frozen frozen;
		const AllowlistChange held = httpd::mcp::removeFromAllowlist(AllowlistKind::Sections, "osd");
		CHECK(held.outcome == ChangeOutcome::NotWritten);
		CHECK(held.error.status == coreapi::Status::Conflict);
		CHECK(held.error.code == coreapi::ErrorCode::WebserverNotConfigured);
		CHECK(held.error.message.find(kGivesBack) != std::string::npos);
		CHECK(httpd::mcp::allowlistSnapshot().sections().empty());

		const AllowlistChange waits = replaced(names("Beta", "Gamma"), Names());
		CHECK(waits.outcome == ChangeOutcome::NotWritten);
		CHECK(waits.error.status == coreapi::Status::Conflict);
		CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	}
	CHECK(textOf(box.path) == before);

	// the next write that goes through puts what is in effect into the file
	REQUIRE(replaced(names("Beta"), Names()).outcome == ChangeOutcome::Done);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
}

TEST_CASE("a revocation the file did not take can be tried again until it does, and the lists say whether they are saved",
          "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha,Beta\nmcp_allowed_sections=osd\n");
	const std::string before = textOf(box.path);
	CHECK(httpd::mcp::allowlistSnapshot().saved());

	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const AllowlistChange first = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
	CHECK(first.outcome == ChangeOutcome::NotWritten);
	CHECK_FALSE(first.rewritten);
	CHECK_FALSE(first.now.saved());
	CHECK(first.now.plugins() == names("Beta"));

	// tried again while the file still cannot be written: not written again, and still out of effect
	const AllowlistChange again = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK(again.outcome == ChangeOutcome::NotWritten);
	CHECK(again.rewritten);
	CHECK(again.error.message.find(kGivesBack) != std::string::npos);
	CHECK_FALSE(again.now.saved());
	CHECK(again.now.plugins() == names("Beta"));
	CHECK(again.now.revision() == first.now.revision());
	CHECK(textOf(box.path) == before);

	// once the file can be written, the same request writes the lists as they stand
	const AllowlistChange written = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
	CHECK(written.outcome == ChangeOutcome::Done);
	CHECK(written.rewritten);
	CHECK(written.now.saved());
	CHECK(written.now.plugins() == names("Beta"));
	CHECK(textOf(box.path).find("mcp_allowed_plugins=Beta\nmcp_allowed_sections=osd\n") != std::string::npos);
	CHECK(httpd::mcp::allowlistSnapshot().saved());
	// and with the file holding the lists, a name they do not hold is not listed
	CHECK(httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha").outcome == ChangeOutcome::NotListed);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	CHECK(httpd::mcp::allowlistSnapshot().saved());

	// a replacement that keeps the lists as they stand writes them as well
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	CHECK(httpd::mcp::removeFromAllowlist(AllowlistKind::Sections, "osd").outcome == ChangeOutcome::NotWritten);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());
	const AllowlistChange kept = replaced(names("Beta"), Names());
	CHECK(kept.outcome == ChangeOutcome::Done);
	CHECK(kept.now.saved());
	CHECK(textOf(box.path).find("mcp_allowed_plugins=Beta\nmcp_allowed_sections=\n") != std::string::npos);

	// while settings wait for the restart, and after it
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	CHECK(httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Beta").outcome == ChangeOutcome::NotWritten);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	{
		Frozen frozen;
		const AllowlistChange held = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Beta");
		CHECK(held.outcome == ChangeOutcome::NotWritten);
		CHECK(held.rewritten);
		CHECK(held.error.status == coreapi::Status::Conflict);
		CHECK_FALSE(held.now.saved());
	}
	const AllowlistChange thawed = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Beta");
	CHECK(thawed.outcome == ChangeOutcome::Done);
	CHECK(thawed.now.saved());
	CHECK(textOf(box.path).find("mcp_allowed_plugins=\nmcp_allowed_sections=\n") != std::string::npos);

	// a reload of the file before it takes a revocation gives back what the file names, saved as it reads
	REQUIRE(replaced(names("Alpha"), names("osd")).outcome == ChangeOutcome::Done);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	CHECK(httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha").outcome == ChangeOutcome::NotWritten);
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
	CHECK(httpd::mcp::allowlistSnapshot().saved());
}

TEST_CASE("a write of something else keeps a line of the lists cut short as it is, so it never grants",
          "[mcp][allowlist]")
{
	const std::string tail = "mcp_allowed_plugins=Alpha";
	const std::string cut = std::string(kLines) + "mcp_allowed_sections=osd\n" + tail;

	SECTION("the writer of the switches and the tokens")
	{
		AccessBox box(cut);
		CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
		CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
		httpd::mcp::SwitchChange on;
		on.set_enabled = true;
		on.enabled = true;
		REQUIRE(httpd::mcp::changeAccessSwitches(on).ok());
		const std::string text = textOf(box.path);
		CHECK(text.find("mcp_enabled=true\n") != std::string::npos);
		REQUIRE(text.size() > tail.size());
		CHECK(text.compare(text.size() - tail.size(), tail.size(), tail) == 0);
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
		CHECK(httpd::mcp::allowlistSnapshot().sections().empty());

		// the lines of the lists are as the store read them, so a write of the lists makes them whole
		REQUIRE(replaced(names("Alpha"), names("osd")).outcome == ChangeOutcome::Done);
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
		CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd"));
	}

	SECTION("a save of the web settings")
	{
		AccessBox box(cut);
		httpd::WebSettings settings = httpd::currentWebSettings();
		settings.channel_logos = !settings.channel_logos;
		REQUIRE(httpd::saveWebSettings(box.path, settings));
		const std::string text = textOf(box.path);
		REQUIRE(text.size() > tail.size());
		CHECK(text.compare(text.size() - tail.size(), tail.size(), tail) == 0);
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::mcp::allowlistSnapshot().plugins().empty());
		CHECK(httpd::mcp::allowlistSnapshot().sections().empty());
	}
}

TEST_CASE("a change by hand of the lines of the lists is not written over until a load reads it in",
          "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha,Beta\nmcp_allowed_sections=osd\n");
	// by hand, Beta taken out
	writeText(box.path, std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n");
	const std::string edited = textOf(box.path);

	// a revocation counts at once all the same, and is not written over the edit
	const AllowlistChange first = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
	CHECK(first.outcome == ChangeOutcome::FileChanged);
	CHECK(first.error.message.find("edit by hand") != std::string::npos);
	CHECK(first.error.message.find("after that restart only where the file still names it") != std::string::npos);
	CHECK(first.error.message.find("give it back") == std::string::npos);
	CHECK(first.now.plugins() == names("Beta"));
	CHECK_FALSE(first.now.saved());
	CHECK(textOf(box.path) == edited);
	// tried again, and replaced as the lists stand: refused the same, the edit kept
	const AllowlistChange again = httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha");
	CHECK(again.outcome == ChangeOutcome::FileChanged);
	CHECK(again.rewritten);
	const AllowlistChange same = replaced(names("Beta"), names("osd"));
	CHECK(same.outcome == ChangeOutcome::FileChanged);
	CHECK(same.error.message.find("edit by hand") != std::string::npos);
	CHECK(same.error.message.find("taken away") == std::string::npos);
	CHECK(textOf(box.path) == edited);
	CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());
	// a replacement taking out Beta, which the edit took out of the file: no word of giving it back
	const AllowlistChange narrower = replaced(names(), names("osd"));
	CHECK(narrower.outcome == ChangeOutcome::FileChanged);
	CHECK(narrower.now.plugins().empty());
	CHECK(narrower.error.message.find("after that restart only where the file still names it") != std::string::npos);
	CHECK(narrower.error.message.find("give it back") == std::string::npos);
	CHECK(textOf(box.path) == edited);

	// a load reads the edit in, and writes go through again
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));
	CHECK(httpd::mcp::allowlistSnapshot().saved());
	REQUIRE(httpd::mcp::removeFromAllowlist(AllowlistKind::Plugins, "Alpha").outcome == ChangeOutcome::Done);
	CHECK(textOf(box.path).find("mcp_allowed_plugins=\nmcp_allowed_sections=osd\n") != std::string::npos);

	// an edit by hand that a change taking nothing away finds: not saved from then on, at the same revision
	writeText(box.path, std::string(kLines) + "mcp_allowed_plugins=Beta\nmcp_allowed_sections=osd\n");
	const std::string edited_again = textOf(box.path);
	REQUIRE(httpd::mcp::allowlistSnapshot().saved());
	const std::string at = httpd::mcp::allowlistSnapshot().revision();
	const AllowlistChange keeps = replaced(names(), names("osd"));
	CHECK(keeps.outcome == ChangeOutcome::FileChanged);
	CHECK(keeps.error.message.find("taken away") == std::string::npos);
	CHECK_FALSE(keeps.now.saved());
	CHECK(keeps.now.revision() == at);
	CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());
	CHECK(textOf(box.path) == edited_again);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Beta"));
	CHECK(httpd::mcp::allowlistSnapshot().saved());

	// a file a load could not read whole is not written over either, until one can
	httpd::setRewriteReadForTest(readFails);
	REQUIRE(httpd::load(box.path));
	httpd::setRewriteReadForTest(NULL);
	CHECK(replaced(names("Alpha"), names("osd")).outcome == ChangeOutcome::FileChanged);
	REQUIRE(httpd::load(box.path));
	CHECK(replaced(names("Alpha"), names("osd")).outcome == ChangeOutcome::Done);
}

TEST_CASE("the lists read as saved only where the file holds them, and a write of them as they stand mends it",
          "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n");
	CHECK(httpd::mcp::allowlistSnapshot().saved());
	box.reload(kLines);
	CHECK(httpd::mcp::allowlistSnapshot().saved());

	const char *const unsaved[] = {
		"mcp_allowed_plugins=Alpha\nmcp_allowed_plugins=Alpha\n",
		"mcp_allowed_plugins=Alpha # all\n",
		"mcp_allowed_plugins\n",
		"mcp_allowed_plugins=Alpha",
		"mcp_allowed_plugins=Alpha,../x\n",
		"mcp_allowed_sections=osd,network\n",
	};
	for (size_t i = 0; i < sizeof(unsaved) / sizeof(unsaved[0]); ++i)
	{
		INFO("file " << i);
		box.reload(std::string(kLines) + unsaved[i]);
		CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());
		// written as they stand, the lines are whole again
		REQUIRE(httpd::mcp::replaceAllowlists(httpd::mcp::allowlistSnapshot().plugins(),
		                                      httpd::mcp::allowlistSnapshot().sections(),
		                                      httpd::mcp::allowlistSnapshot().revision()).outcome ==
		        ChangeOutcome::Done);
		CHECK(httpd::mcp::allowlistSnapshot().saved());
		REQUIRE(httpd::load(box.path));
		CHECK(httpd::configProblems().empty());
		CHECK(httpd::mcp::allowlistSnapshot().saved());
	}

	// a file the reader cannot read whole, or at all
	httpd::setRewriteReadForTest(readFails);
	REQUIRE(httpd::load(box.path));
	httpd::setRewriteReadForTest(NULL);
	CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());
	REQUIRE_FALSE(httpd::load(box.dir + "/there-is-no-such-file"));
	CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());
}

TEST_CASE("a write that would leave the access file larger than the box reads is refused, and nothing is written",
          "[mcp][allowlist]")
{
	// the most of the access file a load reads, the bound of every configuration of this server
	const size_t most = 1 << 20;
	std::string text = std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n";
	const std::string filler = "#" + std::string(1022, 'x') + "\n";
	while (text.size() + filler.size() <= most - 16)
		text += filler;
	text += std::string(most - 16 - text.size(), '#') + "\n";
	REQUIRE(text.size() <= most);
	AccessBox box(text);
	REQUIRE(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));

	// the lists grow by more than the file has room for
	const AllowlistChange grown = replaced(names("Alpha", "Beta", "Gamma"), names("osd", "video"));
	CHECK(grown.outcome == ChangeOutcome::NotWritten);
	CHECK(grown.error.status == coreapi::Status::Internal);
	CHECK(grown.error.message.find("larger than a configuration is") != std::string::npos);
	CHECK(textOf(box.path) == text);
	CHECK(httpd::mcp::allowlistSnapshot().plugins() == names("Alpha"));

	// one that shrinks them goes through, and the file is still read whole
	REQUIRE(replaced(Names(), names("osd")).outcome == ChangeOutcome::Done);
	REQUIRE(httpd::load(box.path));
	CHECK(httpd::configProblems().empty());
	CHECK(httpd::mcp::allowlistSnapshot().sections() == names("osd"));
}

TEST_CASE("a write that could not read the access file leaves the lists not saved, at the revision they stand at",
          "[mcp][allowlist]")
{
	AccessBox box(std::string(kLines) + "mcp_allowed_plugins=Alpha\nmcp_allowed_sections=osd\n");
	const std::string text = textOf(box.path);
	const std::string at = httpd::mcp::allowlistSnapshot().revision();

	// read and compared, then not put in place: the file still holds the lists in effect
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailDup);
	const AllowlistChange failed = replaced(names("Alpha"), names("osd"));
	coreapi::accessfiles::setFailForTest(coreapi::accessfiles::FailNone);
	CHECK(failed.outcome == ChangeOutcome::NotWritten);
	CHECK(failed.now.saved());

	// the file taken away: nothing written, and the lists are not saved from then on
	REQUIRE(::unlink(box.path.c_str()) == 0);
	const AllowlistChange gone = replaced(names("Alpha"), names("osd"));
	CHECK(gone.outcome == ChangeOutcome::NotWritten);
	CHECK(gone.error.status == coreapi::Status::Internal);
	CHECK_FALSE(gone.now.saved());
	CHECK(gone.now.revision() == at);
	CHECK_FALSE(httpd::mcp::allowlistSnapshot().saved());

	// the same file back as it was: the next write goes through, and the lists are saved
	writeText(box.path, text);
	const AllowlistChange back = replaced(names("Alpha"), names("osd"));
	CHECK(back.outcome == ChangeOutcome::Done);
	CHECK(back.now.saved());
	CHECK(textOf(box.path) == text);
}

TEST_CASE("every row of an allowable section is writable or denied for a reason", "[mcp][allowlist]")
{
	// the table and the declaration, whatever this build compiles of the latter
	const std::map<std::string, std::string> source = rowsInTheSource();
	REQUIRE(source.size() >= 400u);
	size_t open_rows = 0;
	for (std::map<std::string, std::string>::const_iterator it = source.begin(); it != source.end(); ++it)
	{
		INFO("declared " << it->first << " in " << it->second);
		REQUIRE_FALSE(it->second.empty());
		if (httpd::mcp::sectionNeverAllowable(it->second) != NULL)
			continue;
		++open_rows;
		CHECK(ruleOf(it->first) != NULL);
	}
	size_t count = 0;
	const httpd::mcp::RowRule *rules = httpd::mcp::rowRules(count);
	CHECK(count == open_rows);
	for (size_t i = 0; i < count; ++i)
	{
		INFO("classified " << rules[i].key);
		const std::map<std::string, std::string>::const_iterator at = source.find(rules[i].key);
		REQUIRE(at != source.end());
		CHECK(httpd::mcp::sectionNeverAllowable(at->second) == NULL);
		CHECK((rules[i].denied == NULL || std::strlen(rules[i].denied) > 0));
	}

	// each row this build links, as the rules and the table class it
	const coreapi::Descriptor *t = coreapi::settingsTable();
	const size_t n = coreapi::settingsTableCount();
	size_t writable = 0;
	for (size_t i = 0; i < n; ++i)
	{
		const coreapi::Descriptor &d = t[i];
		INFO("row " << d.key);
		REQUIRE(d.section != NULL);
		const std::map<std::string, std::string>::const_iterator at = source.find(d.key);
		REQUIRE(at != source.end());
		CHECK(at->second == d.section);
		const httpd::mcp::RowClass c = httpd::mcp::classifyRow(d);
		CHECK((c.writable ? c.why == NULL : (c.why != NULL && std::strlen(c.why) > 0)));
		if (httpd::mcp::sectionNeverAllowable(d.section) != NULL)
		{
			CHECK_FALSE(c.writable);
			continue;
		}
		const httpd::mcp::RowRule *rule = ruleOf(d.key);
		REQUIRE(rule != NULL);
		CHECK(c.writable == (rule->denied == NULL));
		if (!c.writable)
			continue;
		++writable;
		// a credential, a path, a key code or a name out of a list is never writable
		CHECK_FALSE(coreapi::settings::holdsCredential(d));
		CHECK_FALSE(coreapi::settings::holdsPath(d));
		CHECK(d.type != coreapi::ValueType::Key);
		if (d.type == coreapi::ValueType::String)
		{
			REQUIRE(d.text != NULL);
			CHECK(d.text->kind == coreapi::TextKind::NumberAsText);
		}
	}
	CHECK(writable > 0u);

	// named denied however the table and the build stand
	const char *const denied[] = {
		"theme_name", "glcd_theme_name", "glcd_selected_config", "recordingmenu.filename_template",
		"livestreamScriptPath", "video_Mode", "remote_control_hardware", "recording_type", "timeshift_auto",
		"timeshift_delete", "mbkey.cut", "mbkey.truncate", "osd_resolution",
		"audio_volume_percent_ac3", "audio_volume_percent_pcm", "srs_ref_volume", "led_blink", "led_deep_mode",
		// a logo fetched from an address a channel list names
		"channellist_show_channellogo", "infobar_show_channellogo", "channellist_show_eventlogo",
		// what the decoder makes of the picture and the sound, and the volume
		"video_Format", "video_43mode", "video_dbdr", "zappingmode", "brightness", "contrast", "saturation",
		"video_psi_brightness", "video_psi_contrast", "video_psi_saturation", "video_psi_tint", "start_volume",
		"current_volume_step", "srs_enable", "srs_algo", "srs_nmgr_enable",
		// what a key press does
		"video_psi_step", "eventlist_epgplus", "audioplayer_select_title_by_name",
		// what says why the remote, the picture or the sound seems not to work
		"lcd_notify_rclock", "scrambled_message", "show_mute_icon",
		// the small picture, one edge or size at a time
		"pip_x", "pip_y", "pip_width", "pip_height", "pip_radio_x", "pip_radio_y", "pip_radio_width",
		"pip_radio_height",
	};
	for (size_t i = 0; i < sizeof(denied) / sizeof(denied[0]); ++i)
	{
		INFO("denied " << denied[i]);
		const httpd::mcp::RowRule *rule = ruleOf(denied[i]);
		REQUIRE(rule != NULL);
		CHECK(rule->denied != NULL);
		const coreapi::Descriptor *d = declared(denied[i]);
		if (d != NULL)
			CHECK_FALSE(httpd::mcp::classifyRow(*d).writable);
	}

	// the path rule knows folders and files by their text rule and by what the declaration shows
	const char *const paths[] = {
		"font_file", "font_file_monospace", "logo_hdd_dir", "timeshiftdir", "screenshot_dir",
		"network_nfs_recordingdir", "livestreamScriptPath", "recordingmenu.filename_template",
		"plugins_lua", "epg_dir",
	};
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
	{
		INFO("path " << paths[i]);
		const coreapi::Descriptor *d = declared(paths[i]);
		REQUIRE(d != NULL);
		CHECK(coreapi::settings::holdsPath(*d));
	}
	const coreapi::Descriptor *plain = declared("menu_pos");
	REQUIRE(plain != NULL);
	CHECK_FALSE(coreapi::settings::holdsPath(*plain));
	CHECK(coreapi::settings::holdsCredential(*declared("parentallock_pincode")));
}

namespace
{

struct FixtureTable
{
	FixtureTable(const coreapi::Descriptor *t, size_t n) { coreapi::setSettingsTable(t, n); }
	~FixtureTable() { coreapi::setSettingsTable(NULL, 0); }
};

} // namespace

TEST_CASE("a row the table calls writable is denied all the same where a rule says so", "[mcp][allowlist]")
{
	const coreapi::Descriptor *shipped = declared("menu_pos");
	REQUIRE(shipped != NULL);
	REQUIRE(httpd::mcp::classifyRow(*shipped).writable);

	// a key the table never names stays closed, whatever kind of row it is
	const coreapi::Descriptor made_up_switch =
		coreapi::boolRow("made_up_switch").section("osd").defaultValue(0).field(COREAPI_NO_FIELD);
	const coreapi::Descriptor made_up_text =
		coreapi::textRow("made_up_text").section("osd").defaultValue("").field(COREAPI_NO_FIELD);
	const httpd::mcp::RowClass unclassified = httpd::mcp::classifyRow(made_up_switch);
	CHECK_FALSE(unclassified.writable);
	REQUIRE(unclassified.why != NULL);
	CHECK_FALSE(httpd::mcp::classifyRow(made_up_text).writable);

	/* Each of these carries the key of a row the table calls writable and something no
	   writable row may be, and is denied for that and not for being unknown. */
	const coreapi::Descriptor rows[] = {
		coreapi::textRow("menu_pos").section("osd").defaultValue("").text(coreapi::kRuleDirectory)
			.field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("").text(coreapi::kRuleFontFile)
			.field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("/media/sda1").text(coreapi::kRuleKey8)
			.field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("").text(coreapi::kRuleNameFromList)
			.field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("").text(coreapi::kRuleHost)
			.field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("").text(coreapi::kRuleKey16)
			.field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("").field(COREAPI_NO_FIELD),
		coreapi::textRow("menu_pos").section("osd").defaultValue("").text(coreapi::kRulePin).secret()
			.field(COREAPI_NO_FIELD),
		coreapi::keyRow("menu_pos").section("osd").defaultValue(0).field(COREAPI_NO_FIELD),
		coreapi::boolRow("menu_pos").section("misc").defaultValue(0).field(COREAPI_NO_FIELD),
	};
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
	{
		INFO("row " << i);
		const httpd::mcp::RowClass c = httpd::mcp::classifyRow(rows[i]);
		CHECK_FALSE(c.writable);
		REQUIRE(c.why != NULL);
		CHECK(std::string(c.why) != unclassified.why);
	}

	// a section the declaration gives a credential is never open, whatever it is called
	{
		const coreapi::Descriptor secret[] = {
			coreapi::textRow("made_up_pin").section("osd").defaultValue("").text(coreapi::kRulePin).secret()
				.field(COREAPI_NO_FIELD),
		};
		FixtureTable fixture(secret, 1);
		CHECK(coreapi::settings::sectionHoldsSecret("osd"));
		CHECK(httpd::mcp::sectionNeverAllowable("osd") != NULL);
		CHECK_FALSE(httpd::mcp::classifyRow(*shipped).writable);
	}
	CHECK(httpd::mcp::sectionNeverAllowable("osd") == NULL);
}
