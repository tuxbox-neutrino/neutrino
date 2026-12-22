/*
 * satipconf.cpp - the tuners a box borrows, in the file of satipclient
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup)
 *
 * License: GPL-2.0-or-later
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
 */

#include "satipconf.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <sstream>

#include "satipdesc.h"
#include "satipnet.h"

namespace satip
{

namespace
{

const char kClientType[] = "satip_client";
// Tenths of a degree; cable and terrestrial positions lie beyond.
const int kMaxPosition = 1800;

/* The fields of s as the client reads them: an empty last one is none. */
std::vector<std::string> split(const std::string &s, char delim)
{
	std::vector<std::string> out;
	std::stringstream in(s);
	std::string field;
	while (std::getline(in, field, delim))
		out.push_back(field);
	return out;
}

/* key:value; a value ends at the next colon. False for a field that says
   nothing. */
bool attribute(const std::string &field, std::string &key, std::string &value)
{
	const std::vector<std::string> f = split(field, ':');
	if (f.size() < 2)
		return false;
	key = f[0];
	value = f[1];
	return true;
}

/* Whether the client takes something from the line for an entry, whose line it
   is then. A remark with a = in it reads as a line of entry 0 that says
   nothing. */
bool entryLine(const std::string &line, int &index, std::vector<std::string> &fields)
{
	const std::vector<std::string> f = split(line, '=');
	if (f.size() != 2)
		return false;
	index = atoi(f[0].c_str());
	fields = split(f[1], ',');
	std::string key, value;
	for (size_t i = 0; i < fields.size(); ++i)
		if (attribute(fields[i], key, value))
			return true;
	return false;
}

/* A whole decimal number between min and max. */
bool number(const std::string &s, int min, int max, int &out)
{
	const size_t digits = !s.empty() && s[0] == '-' ? 1 : 0;
	if (s.size() == digits || s.size() > digits + 5)
		return false;
	for (size_t i = digits; i < s.size(); ++i)
		if (s[i] < '0' || s[i] > '9')
			return false;
	const int n = atoi(s.c_str());
	if (n < min || n > max)
		return false;
	out = n;
	return true;
}

void readSats(const std::string &value, int16_t sats[kInputs])
{
	const std::vector<std::string> f = split(value, '/');
	std::set<int> seen;
	for (int i = 0; i < kInputs; ++i)
	{
		int position = 0;
		const bool good = (size_t) i < f.size() && number(f[i], -kMaxPosition, kMaxPosition, position) &&
				  seen.insert(position).second;
		sats[i] = good ? (int16_t) position : kNoSat;
	}
}

std::string writeSats(const int16_t sats[kInputs])
{
	int last = kInputs - 1;
	while (last > 0 && sats[last] == kNoSat)
		--last;
	std::ostringstream out;
	for (int i = 0; i <= last; ++i)
	{
		if (i)
			out << '/';
		if (sats[i] == kNoSat)
			out << '-';
		else
			out << sats[i];
	}
	return out.str();
}

/* An entry while its lines are read. */
struct Reading
{
	NetTuner    tuner;
	std::string type;
	bool        delivers;  // it says what it receives

	Reading() : delivers(false) {}

	void take(const std::string &key, const std::string &value)
	{
		if (key == "vtuner_type")
			type = value;
		else if (key == "ipaddr")
			tuner.address = value;
		else if (key == "tuner_type")
		{
			// The client takes a type it does not know for the first of its table.
			delivers = true;
			tuner.dvbs = value != "DVB-C" && value != "DVB-T";
		}
		else if (key == "port")
		{
			// An empty one, "port::", is none to the client.
			tuner.port = kDefaultPort;
			if (!value.empty() && !number(value, 1, 65535, tuner.port))
				tuner.port = 0;
		}
		else if (key == "name")
			tuner.name = confName(value);
		else if (key == "sats")
			readSats(value, tuner.sats);
	}
};

/* The keys of an entry this program sets, with what it writes for them. */
typedef std::vector<std::pair<std::string, std::string> > Values;

Values values(const NetTuner &t)
{
	std::ostringstream port;
	port << t.port;
	Values v;
	v.push_back(std::make_pair(std::string("ipaddr"), t.address));
	v.push_back(std::make_pair(std::string("port"), port.str()));
	v.push_back(std::make_pair(std::string("name"), t.name));
	v.push_back(std::make_pair(std::string("sats"), writeSats(t.sats)));
	return v;
}

std::string entry(int index, const std::vector<std::string> &fields)
{
	std::ostringstream out;
	out << index << '=';
	for (size_t i = 0; i < fields.size(); ++i)
		out << (i ? "," : "") << fields[i];
	return out.str();
}

}

bool validTuner(const NetTuner &t)
{
	struct in_addr addr;
	if (inet_pton(AF_INET, t.address.c_str(), &addr) != 1 || !lanPeer(addr))
		return false;
	if (t.port < 1 || t.port > 65535 || confName(t.name) != t.name)
		return false;
	std::set<int> seen;
	for (int i = 0; i < kInputs; ++i)
	{
		if (t.sats[i] == kNoSat)
			continue;
		if (t.sats[i] < -kMaxPosition || t.sats[i] > kMaxPosition || !seen.insert(t.sats[i]).second)
			return false;
	}
	return !seen.empty();
}

std::string confName(const std::string &raw)
{
	std::string out;
	size_t count = 0;
	for (size_t i = 0; i < raw.size() && count < kMaxConfName;)
	{
		const size_t n = utf8Char(raw, i);
		if (n == 0)
		{
			++i;
			continue;
		}
		const unsigned char c = (unsigned char) raw[i];
		const bool control = n == 1 ? (c < 0x20 || c == 0x7f)
					    : (n == 2 && c == 0xc2 && (unsigned char) raw[i + 1] < 0xa0);
		if (!control && !strchr(",:=", c) && !(c == ' ' && out.empty()))
		{
			out.append(raw, i, n);
			++count;
		}
		i += n;
	}
	const size_t end = out.find_last_not_of(' ');
	return end == std::string::npos ? std::string() : out.substr(0, end + 1);
}

void VtunerConf::parse(const std::string &text)
{
	lines = split(text, '\n');
}

std::vector<NetTuner> VtunerConf::usable() const
{
	std::map<int, Reading> all;
	for (size_t i = 0; i < lines.size(); ++i)
	{
		int index = 0;
		std::string key, value;
		std::vector<std::string> fields;
		if (!entryLine(lines[i], index, fields))
			continue;
		Reading &r = all[index];
		for (size_t k = 0; k < fields.size(); ++k)
			if (attribute(fields[k], key, value))
				r.take(key, value);
	}
	std::vector<NetTuner> out;
	for (std::map<int, Reading>::const_iterator it = all.begin(); it != all.end(); ++it)
	{
		const Reading &r = it->second;
		if (r.type != kClientType || !r.delivers || r.tuner.address.empty())
			continue;
		out.push_back(r.tuner);
		out.back().index = it->first;
	}
	return out;
}

bool VtunerConf::add(const NetTuner &t, size_t max)
{
	if (!validTuner(t) || usable().size() >= max)
		return false;
	std::set<int> taken;
	for (size_t i = 0; i < lines.size(); ++i)
	{
		int index = 0;
		std::vector<std::string> fields;
		if (entryLine(lines[i], index, fields))
			taken.insert(index);
	}
	int index = 0;
	while (taken.count(index))
		++index;

	std::vector<std::string> fields;
	fields.push_back(std::string("vtuner_type:") + kClientType);
	fields.push_back("tuner_type:DVB-S");
	const Values v = values(t);
	for (size_t i = 0; i < v.size(); ++i)
		if (!v[i].second.empty())
			fields.push_back(v[i].first + ":" + v[i].second);
	lines.push_back(entry(index, fields));
	return true;
}

bool VtunerConf::change(int index, const NetTuner &t)
{
	if (!validTuner(t))
		return false;
	const std::vector<NetTuner> known = usable();
	bool found = false;
	for (size_t i = 0; i < known.size(); ++i)
		found = found || known[i].index == index;
	if (!found)
		return false;

	/* The client takes the fields of an entry from the left, line by line,
	   so they mean the same in one line. A key set here keeps the place it
	   had first. */
	const Values v = values(t);
	std::set<std::string> done;
	std::vector<std::string> fields, kept;
	size_t place = 0;
	bool first = true;
	for (size_t i = 0; i < lines.size(); ++i)
	{
		int n = 0;
		std::string key;
		std::vector<std::string> f;
		if (!entryLine(lines[i], n, f) || n != index)
		{
			kept.push_back(lines[i]);
			continue;
		}
		if (first)
			place = kept.size();
		first = false;
		for (size_t k = 0; k < f.size(); ++k)
		{
			// A key without a value goes with the others, though the client passes it over.
			key = f[k].substr(0, f[k].find(':'));
			size_t set = 0;
			while (set < v.size() && v[set].first != key)
				++set;
			if (set == v.size())
				fields.push_back(f[k]);
			else if (done.insert(key).second && !v[set].second.empty())
				fields.push_back(key + ":" + v[set].second);
		}
	}
	for (size_t i = 0; i < v.size(); ++i)
		if (!done.count(v[i].first) && !v[i].second.empty())
			fields.push_back(v[i].first + ":" + v[i].second);
	kept.insert(kept.begin() + place, entry(index, fields));
	lines = kept;
	return true;
}

bool VtunerConf::remove(int index)
{
	std::vector<std::string> kept;
	for (size_t i = 0; i < lines.size(); ++i)
	{
		int n = 0;
		std::vector<std::string> fields;
		if (!entryLine(lines[i], n, fields) || n != index)
			kept.push_back(lines[i]);
	}
	const bool had = kept.size() != lines.size();
	lines = kept;
	return had;
}

std::string VtunerConf::text() const
{
	std::string out;
	for (size_t i = 0; i < lines.size(); ++i)
		out += lines[i] + "\n";
	return out;
}

}
