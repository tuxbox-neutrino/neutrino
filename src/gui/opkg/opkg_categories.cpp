/*
 * opkg_categories.cpp - the categories of the package list and the search in it
 *
 * Copyright (C) 2026 Tuxbox-Project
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

#include "opkg_categories.h"

#include <gui/widget/icons.h>

#include <algorithm>
#include <map>
#include <utility>

namespace opkgcategories
{

const char kOther[] = "other";

namespace
{

const Known kKnown[] =
{
	{ "devel",	LOCALE_OPKG_CATEGORY_DEVEL,	LOCALE_MENU_HINT_OPKG_CATEGORY_DEVEL,	NEUTRINO_ICON_HINT_SCRIPTS },
	{ "doc",	LOCALE_OPKG_CATEGORY_DOC,	LOCALE_MENU_HINT_OPKG_CATEGORY_DOC,	NEUTRINO_ICON_HINT_INFO },
	{ "fonts",	LOCALE_OPKG_CATEGORY_FONTS,	LOCALE_MENU_HINT_OPKG_CATEGORY_FONTS,	NEUTRINO_ICON_HINT_LANGUAGE },
	{ "games",	LOCALE_OPKG_CATEGORY_GAMES,	LOCALE_MENU_HINT_OPKG_CATEGORY_GAMES,	NEUTRINO_ICON_HINT_GAMES },
	{ "kernel",	LOCALE_OPKG_CATEGORY_KERNEL,	LOCALE_MENU_HINT_OPKG_CATEGORY_KERNEL,	NEUTRINO_ICON_HINT_DBOXINFO },
	{ "libs",	LOCALE_OPKG_CATEGORY_LIBS,	LOCALE_MENU_HINT_OPKG_CATEGORY_LIBS,	NEUTRINO_ICON_HINT_EXTENDED },
	{ "multimedia",	LOCALE_OPKG_CATEGORY_MULTIMEDIA, LOCALE_MENU_HINT_OPKG_CATEGORY_MULTIMEDIA, NEUTRINO_ICON_HINT_MEDIA },
	{ "network",	LOCALE_OPKG_CATEGORY_NETWORK,	LOCALE_MENU_HINT_OPKG_CATEGORY_NETWORK,	NEUTRINO_ICON_HINT_NETWORK },
	{ "optional",	LOCALE_OPKG_CATEGORY_OPTIONAL,	LOCALE_MENU_HINT_OPKG_CATEGORY_OPTIONAL, NEUTRINO_ICON_HINT_WEBTV },
	{ kOther,	LOCALE_OPKG_CATEGORY_OTHER,	LOCALE_MENU_HINT_OPKG_CATEGORY_OTHER,	NEUTRINO_ICON_HINT_DEFAULT },
	{ "plugins",	LOCALE_OPKG_CATEGORY_PLUGINS,	LOCALE_MENU_HINT_OPKG_CATEGORY_PLUGINS,	NEUTRINO_ICON_HINT_PLUGIN },
	{ "system",	LOCALE_OPKG_CATEGORY_SYSTEM,	LOCALE_MENU_HINT_OPKG_CATEGORY_SYSTEM,	NEUTRINO_ICON_HINT_SETTINGS },
	{ "themes",	LOCALE_OPKG_CATEGORY_THEMES,	LOCALE_MENU_HINT_OPKG_CATEGORY_THEMES,	NEUTRINO_ICON_HINT_OSD },
	{ "utils",	LOCALE_OPKG_CATEGORY_UTILS,	LOCALE_MENU_HINT_OPKG_CATEGORY_UTILS,	NEUTRINO_ICON_HINT_SERVICE },
	{ "x11",	LOCALE_OPKG_CATEGORY_X11,	LOCALE_MENU_HINT_OPKG_CATEGORY_X11,	NEUTRINO_ICON_HINT_VIDEO }
};

struct Word
{
	const char *word;
	const char *category;
};

/* The words of a section that say what a package is. */
const Word kKinds[] =
{
	{ "devel",		"devel" },
	{ "development",	"devel" },
	{ "doc",		"doc" },
	{ "fonts",		"fonts" },
	{ "games",		"games" },
	{ "kernel",		"kernel" },
	{ "libraries",		"libs" },
	{ "libs",		"libs" },
	{ "misc",		kOther },
	{ "multimedia",		"multimedia" },
	{ "net",		"network" },
	{ "network",		"network" },
	{ "networking",		"network" },
	{ "neutrino-plugin",	"plugins" },
	{ "optional",		"optional" },
	{ "themes",		"themes" },
	{ "tools",		"utils" },
	{ "utils",		"utils" },
	{ "x11",		"x11" }
};

/* The words that only say where a package belongs in the system. A word
   after them may say more; if none does, the category here counts. */
const Word kPlaces[] =
{
	{ "applications",	NULL },
	{ "base",		"system" },
	{ "console",		"utils" },
	{ "system",		"system" }
};

template <size_t N>
const Word *find(const Word (&words)[N], const std::string &word)
{
	for (size_t i = 0; i < N; i++)
		if (word == words[i].word)
			return &words[i];
	return NULL;
}

const char kBlanks[] = " \t\r\n";
const char kStatus[] = "status:";
const char kSection[] = "section:";

const struct
{
	View::Kind kind;
	const char *name;
} kStates[] =
{
	{ View::UPGRADABLE,	"upgradable" },
	{ View::INSTALLED,	"installed" },
	{ View::AVAILABLE,	"available" }
};

std::string lower(std::string text)
{
	for (size_t i = 0; i < text.size(); i++)
		if (text[i] >= 'A' && text[i] <= 'Z')
			text[i] += 'a' - 'A';
	return text;
}

std::string trimmed(const std::string &text)
{
	const size_t begin = text.find_first_not_of(kBlanks);
	if (begin == std::string::npos)
		return std::string();
	return text.substr(begin, text.find_last_not_of(kBlanks) + 1 - begin);
}

/* The parts of a text between any of the separators, without empty ones. */
std::vector<std::string> split(const std::string &text, const std::string &separators)
{
	std::vector<std::string> parts;
	size_t begin = text.find_first_not_of(separators);
	while (begin != std::string::npos)
	{
		const size_t end = text.find_first_of(separators, begin);
		parts.push_back(text.substr(begin, end == std::string::npos ? end : end - begin));
		begin = text.find_first_not_of(separators, end);
	}
	return parts;
}

bool begins(const std::string &text, const std::string &with)
{
	return text.compare(0, with.size(), with) == 0;
}

bool shows(const View &view, const Package &package)
{
	switch (view.kind)
	{
		case View::UPGRADABLE:
			return package.upgradable;
		case View::INSTALLED:
			return package.installed;
		case View::AVAILABLE:
			return !package.installed;
		case View::CATEGORY:
			return categoryOf(package.section) == view.category;
		default:
			return true;
	}
}

/* Where a word was found, the best place first. */
enum Place
{
	NAME,
	NAME_BEGINS,
	PART_BEGINS,
	NAME_HAS,
	DESCRIPTION_HAS,
	NOWHERE
};

/* All three in lower case. */
Place placeOf(const std::string &word, const std::string &name, const std::string &description)
{
	size_t at = name.find(word);
	if (at == 0)
		return name.size() == word.size() ? NAME : NAME_BEGINS;
	if (at == std::string::npos)
		return description.find(word) == std::string::npos ? NOWHERE : DESCRIPTION_HAS;

	for (; at != std::string::npos; at = name.find(word, at + 1))
	{
		const char before = name[at - 1];
		if (!((before >= 'a' && before <= 'z') || (before >= '0' && before <= '9')))
			return PART_BEGINS;
	}
	return NAME_HAS;
}

} // namespace

std::string categoryOf(const std::string &section)
{
	const std::string text = lower(section);
	const std::vector<std::string> words = split(text, std::string("/") + kBlanks);

	const char *place = NULL;
	for (size_t i = 0; i < words.size(); i++)
	{
		const Word *word = find(kKinds, words[i]);
		if (word)
			return word->category;
		word = find(kPlaces, words[i]);
		if (word && !place)
			place = word->category;
		// a section that begins with an unknown word is one nothing is known about
		if (!word && i == 0)
			break;
	}
	if (place)
		return place;

	const std::vector<std::string> parts = split(text, "/");
	const std::string own = parts.empty() ? std::string() : trimmed(parts[0]);
	return own.empty() ? kOther : own;
}

const Known *known(const std::string &category)
{
	for (size_t i = 0; i < sizeof(kKnown) / sizeof(kKnown[0]); i++)
		if (category == kKnown[i].id)
			return &kKnown[i];
	return NULL;
}

std::vector<Category> categories(const Packages &packages)
{
	/* A name with a hyphen is often a part of another package, as
	   "samba-client" is; the examples take the others first. */
	static const size_t kExamples = 4;
	std::map<std::string, Category> found;
	std::map<std::string, std::vector<std::string> > parts;

	for (Packages::const_iterator p = packages.begin(); p != packages.end(); ++p)
	{
		const std::string id = categoryOf(p->section);
		Category &category = found[id];
		category.id = id;
		category.packages++;
		if (p->installed)
			category.installed++;

		std::vector<std::string> &names = p->name.find('-') == std::string::npos ? category.examples : parts[id];
		if (names.size() < kExamples)
			names.push_back(p->name);
	}

	std::vector<Category> list;
	if (found.size() < 2)
		return list;
	for (std::map<std::string, Category>::iterator c = found.begin(); c != found.end(); ++c)
	{
		std::vector<std::string> &examples = c->second.examples;
		const std::vector<std::string> &more = parts[c->first];
		for (size_t i = 0; i < more.size() && examples.size() < kExamples; i++)
			examples.push_back(more[i]);
		list.push_back(c->second);
	}
	return list;
}

std::string toSetting(const View &view)
{
	if (view.kind == View::CATEGORY)
		return kSection + view.category;
	for (size_t i = 0; i < sizeof(kStates) / sizeof(kStates[0]); i++)
		if (view.kind == kStates[i].kind)
			return std::string(kStatus) + kStates[i].name;
	return std::string();
}

View fromSetting(const std::string &text)
{
	if (begins(text, kSection))
	{
		const std::string category = text.substr(sizeof(kSection) - 1);
		if (!category.empty())
			return View(View::CATEGORY, category);
	}
	else if (begins(text, kStatus))
	{
		const std::string state = text.substr(sizeof(kStatus) - 1);
		for (size_t i = 0; i < sizeof(kStates) / sizeof(kStates[0]); i++)
			if (state == kStates[i].name)
				return View(kStates[i].kind);
	}
	return View();
}

View usable(const View &view, const std::vector<Category> &categories)
{
	if (view.kind != View::CATEGORY)
		return view;
	for (size_t i = 0; i < categories.size(); i++)
		if (categories[i].id == view.category)
			return view;
	return View();
}

Packages select(const Packages &packages, const View &view)
{
	Packages shown;
	for (Packages::const_iterator p = packages.begin(); p != packages.end(); ++p)
		if (shows(view, *p))
			shown.push_back(*p);
	return shown;
}

Packages search(const Packages &packages, const std::string &text)
{
	const std::vector<std::string> words = split(lower(text), kBlanks);
	if (words.empty())
		return packages;

	// each hit by the sum of the places of the words, then by its position
	std::vector<std::pair<unsigned int, size_t> > hits;
	for (size_t i = 0; i < packages.size(); i++)
	{
		const std::string name = lower(packages[i].name);
		const std::string description = lower(packages[i].description);
		unsigned int places = 0;
		bool fits = true;
		for (size_t w = 0; w < words.size() && fits; w++)
		{
			const Place place = placeOf(words[w], name, description);
			fits = place != NOWHERE;
			places += place;
		}
		if (fits)
			hits.push_back(std::make_pair(places, i));
	}
	std::sort(hits.begin(), hits.end());

	Packages found;
	found.reserve(hits.size());
	for (size_t i = 0; i < hits.size(); i++)
		found.push_back(packages[hits[i].second]);
	return found;
}

} // namespace opkgcategories
