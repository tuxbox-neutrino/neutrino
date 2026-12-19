/*
 * satipquery.h - the parameters of a SAT>IP request
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, request parameters)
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
 * Reads the stream id and the query of a request's URI and keeps the set of
 * PIDs a session asks for. Plain code over values: no I/O, no global state.
 */

#ifndef __SATIPQUERY_H__
#define __SATIPQUERY_H__

#include <stddef.h>
#include <stdint.h>

#include <set>
#include <string>
#include <vector>

#include "satipmatch.h"

namespace satip
{

struct Query
{
	int                   stream;     // -1: none named
	bool                  other_path; // the path names neither the server nor a stream, whatever the query is
	bool                  has_tune;
	satipmatch::Ask       ask;        // when has_tune
	bool                  pids_set;   // pids= was given, "none" included
	std::vector<uint16_t> pids;
	std::vector<uint16_t> addpids;
	std::vector<uint16_t> delpids;

	/* pids, addpids or delpids was given */
	bool namesPids() const { return pids_set || !addpids.empty() || !delpids.empty(); }
};

/* QueryBad: answered 400. QueryRefused: well-formed, but nothing this
   server serves (another delivery system, pids=all, a combo PLS code):
   answered 403. */
enum QueryResult { QueryOk, QueryBad, QueryRefused };

const int kMaxPid = 8191;

QueryResult parseQuery(const std::string &uri, Query &out);

/* The set after the request: from the set named with pids=, or from the
   empty set when reset, else from pids; then without delpids, then with
   addpids. False when it would hold more than max; pids stays as it was. */
bool applyPids(std::set<uint16_t> &pids, const Query &q, bool reset, size_t max);

}

#endif
