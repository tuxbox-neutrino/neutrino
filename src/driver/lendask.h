/*
 * lendask.h - a lend's ask of zapit for a frontend, and what it comes to
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server)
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

#ifndef __lendask_h__
#define __lendask_h__

#include <stdint.h>

#include <zapit/streamholdcmd.h>

namespace lendask
{

/* What an ask answers when zapit sent no answer in time; the other values
   are zapit's (streamholdcmd::Verdict). */
const int kNoAnswer = 4;
/* An ask that reaches zapit with less than this gone of its time has not
   waited on the way. */
const int64_t kWaitSlackMs = 100;
/* With less than this left zapit is not asked to tune: its answer would
   come after the time. */
const int64_t kHoldMinMs = 500;

/* zapit as an ask meets it. Each call is given the time that is left and
   ends with it; false says that no whole answer came. */
class Zapit
{
	public:
		virtual ~Zapit() {}
		virtual int64_t nowMs() = 0;
		/* A question that costs zapit no time, so its answer says that
		   zapit has come to this caller. */
		virtual bool reach(unsigned left_ms) = 0;
		/* The hold. zapit has left_ms to tune. */
		virtual bool hold(unsigned left_ms, int &verdict, uint32_t &hold_id, int &fenumber) = 0;
};

struct Answer
{
	int      verdict;
	uint32_t hold_id;     // 0 unless granted
	int      fenumber;    // -1 unless granted
	bool     zapit_busy;  // zapit itself answered that it has no frontend
};

/* Asks zapit for a frontend, to be had by until_ms on z's clock. whole_ms
   is the time the caller had for all of its setup.

   zapit serves one command after the other, so a command can spend its
   time behind a zap or behind the tune of another. The question that costs
   nothing goes first. With no answer to it zapit never came to this ask,
   and with a late one the hold has only the rest of the time: both end
   busy, and the caller asks again. A command that reaches zapit between
   the two is not seen.

   A hold stands for a transponder that does not lock only where zapit had
   come to this ask and had the whole time to tune, kWaitSlackMs aside:
   with its answer that the frontend did not tune, or with no answer by
   the end of that time. So a transponder that takes longer to lock than
   the caller's time counts as one that does not lock. With less than the
   whole time both end busy, and so does an exchange that broke off before
   its time was up: it says nothing of the transponder. */
inline Answer ask(Zapit &z, int64_t until_ms, int64_t whole_ms)
{
	Answer a;
	a.verdict = streamholdcmd::Busy;
	a.hold_id = 0;
	a.fenumber = -1;
	a.zapit_busy = false;

	int64_t left = until_ms - z.nowMs();
	if (left <= 0 || !z.reach((unsigned) left))
		return a;
	left = until_ms - z.nowMs();
	if (left < kHoldMinMs)
		return a;
	const bool whole = left + kWaitSlackMs >= whole_ms;

	int verdict = streamholdcmd::Failed;
	uint32_t id = 0;
	int fenumber = -1;
	if (!z.hold((unsigned) left, verdict, id, fenumber)) {
		if (whole && until_ms - z.nowMs() <= kWaitSlackMs)
			a.verdict = kNoAnswer;
		return a;
	}
	if (verdict == streamholdcmd::Granted && id) {
		a.verdict = streamholdcmd::Granted;
		a.hold_id = id;
		a.fenumber = fenumber;
		return a;
	}
	// A grant without a hold is none.
	if (verdict == streamholdcmd::Granted)
		verdict = streamholdcmd::Failed;
	if (verdict == streamholdcmd::Failed && !whole)
		return a;
	a.verdict = verdict;
	a.zapit_busy = verdict == streamholdcmd::Busy;
	return a;
}

} // namespace lendask

#endif
