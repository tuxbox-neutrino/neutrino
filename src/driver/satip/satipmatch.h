/*
 * satipmatch.h - a SAT>IP tune request against the transponders the box knows
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, transponder match)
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
 *
 * A client names a transponder by its parameters, the box tunes by channel.
 * The catalog lists the satellite transponders of the channel list with the
 * channels on each; a request is served when exactly one of them is the
 * transponder it names. Plain code over values: no I/O, no global state.
 */

#ifndef __SATIPMATCH_H__
#define __SATIPMATCH_H__

#include <stdint.h>

#include <string>
#include <vector>

namespace satipmatch
{

/* What a request names. s2: msys=dvbs2. pol as zapit counts it (0 h, 1 v,
   2 l, 3 r). isi -1: no stream id. gold: the PLS code as a Gold code, 0 when
   none was named. */
struct Ask
{
	int      src;
	bool     s2;
	uint32_t freq_khz;
	uint8_t  pol;
	uint32_t sr_ksym;
	int      isi;
	uint32_t gold;
};

/* A transponder of the channel list. s2: DVB-S2 or DVB-S2X, a multistream
   entry included; the two are one class here, as a request names both
   msys=dvbs2. isi -1: no stream id. gold -1: its code is no Gold code. */
struct Known
{
	int16_t  position;
	bool     s2;
	uint32_t freq_khz;
	uint8_t  pol;
	uint32_t sr_ksym;
	int      isi;
	int      gold;
};

/* A satellite set up on a tuner, with its DiSEqC port. */
struct Sat
{
	int16_t position;
	int     diseqc;
};

struct Service
{
	uint64_t channel;
	bool     tv;
	uint16_t sid;
};

/* services: in the order they are tried, see order(). */
struct Entry
{
	Known                known;
	std::vector<Service> services;
};

/* A line of the channel list the server offers. name: Latin-1. query: the
   request that tunes the channel on this server, without the address and
   without the question mark. */
struct ListEntry
{
	std::string name;
	std::string query;
};

/* list: the channel list built with these satellites and entries; each of
   its lines reads back against them. */
struct Catalog
{
	std::vector<Sat>       sats;
	std::vector<Entry>     entries;
	std::vector<ListEntry> list;
};

const int kNone = -1;
const int kAmbiguous = -2;
const int16_t kNoPosition = 0x7fff;
const uint32_t kNoGold = 0xffffffff;

/* How far a request may lie from an entry. */
const uint32_t kFreqWindowKhz = 3000;
const uint32_t kRatePercent = 1;

/* src counts the satellites from 1, by DiSEqC port, then by position; a
   satellite set up on several tuners counts once, with its lowest port.
   kNoPosition when src names none. */
int16_t position(const std::vector<Sat> &sats, int src);

/* Whether k is the transponder ask names, on the satellite at position. */
bool matches(const Known &k, int16_t position, const Ask &ask);

/* The index of the one entry that matches, kNone or kAmbiguous; the nearest
   of several is not guessed. */
int find(const std::vector<Known> &known, int16_t position, const Ask &ask);
int pick(const Catalog &c, const Ask &ask);

/* The same request, field by field. */
bool same(const Ask &a, const Ask &b);

/* The Gold code of a root code, as the kernel's gold_to_root reversed;
   kNoGold for a root no Gold code leads to. */
uint32_t rootToGold(uint32_t root);

/* Channels that are no TV channel first, then by service id: the channel
   that stands for a transponder should be one nobody watches or records. */
void order(std::vector<Service> &services);

}

#endif
