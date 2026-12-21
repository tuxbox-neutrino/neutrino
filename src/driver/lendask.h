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

#include <cstddef>
#include <vector>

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
/* The time the pick of a stand-in gives zapit's probes in all, and the
   most of it that ask() is told of (see whole_ms). A probe that answers
   late takes more of the hold's time; that much more is a wait. */
const int64_t kPickMaxMs = 50;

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
   is the time the caller had for all of its setup, less the time a pick of
   the channel took within its own time (Pick.spent_ms): that much the
   probes shorten the hold's time on purpose, and it is no wait on the way
   to zapit.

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
	/* A channel zapit no longer knows left its channel list after the
	   caller's list was made: busy, so the caller asks again with its list
	   renewed. */
	if (verdict == streamholdcmd::NotFound)
		return a;
	if (verdict == streamholdcmd::Failed && !whole)
		return a;
	a.verdict = verdict;
	a.zapit_busy = verdict == streamholdcmd::Busy;
	return a;
}

/* zapit's probe as the pick of a stand-in meets it. */
class Probe
{
	public:
		virtual ~Probe() {}
		virtual int64_t nowMs() = 0;
		/* What a hold of channel, asked as the lend asks it, would get
		   now, without holding; false says that no whole answer came
		   within left_ms. */
		virtual bool probe(uint64_t channel, unsigned left_ms, int &verdict) = 0;
};

struct Pick
{
	// The first of the channels zapit would give a frontend; -1: none.
	int index;
	/* The channel to hold where none was given: the first that zapit did
	   not answer as unknown, asked or not; -1: zapit knows none of them. */
	int fallback;
	/* The time the probes took within the pick's time, kPickMaxMs at
	   most; what one took past it is a wait on the way to zapit. */
	int64_t spent_ms;
};

/* Which of channels, all of one transponder, to hold for a lend. zapit
   refuses some channels where it would give another of the transponder a
   frontend: one a PiP shows, or the channel of the picture while the
   picture's demux is taken. The probe tunes nothing, and asked as the
   lend's hold is asked it answers for that hold, so the channels are
   asked in their order and the first zapit would give a frontend is the
   pick. A channel zapit no longer knows, gone from its channel list since
   the caller made the list, is passed over.

   The probes end at the first one without an answer in its time, as zapit
   is then at another command, and at the end of kPickMaxMs. They take none
   of the time the hold needs after them: kHoldMinMs, after an answer to
   ask()'s first question within kWaitSlackMs. Each probe is given what is
   left of the pick's time, and an answer after it is none. */
inline Pick pick(Probe &z, const std::vector<uint64_t> &channels, int64_t until_ms)
{
	Pick p;
	p.index = -1;
	p.fallback = -1;
	const int64_t start = z.nowMs();
	int64_t pick_until = start + kPickMaxMs;
	if (pick_until > until_ms - kHoldMinMs - kWaitSlackMs)
		pick_until = until_ms - kHoldMinMs - kWaitSlackMs;
	if (pick_until < start)
		pick_until = start;
	std::size_t i = 0;
	for (; i < channels.size(); ++i)
	{
		const int64_t left = pick_until - z.nowMs();
		if (left <= 0)
			break;
		int verdict = streamholdcmd::Failed;
		if (!z.probe(channels[i], (unsigned) left, verdict) || z.nowMs() > pick_until)
			break;
		if (verdict == streamholdcmd::NotFound)
			continue;
		if (p.fallback < 0)
			p.fallback = (int) i;
		if (verdict == streamholdcmd::Granted)
		{
			p.index = (int) i;
			break;
		}
	}
	// A channel not answered may be known to zapit.
	if (p.fallback < 0 && i < channels.size())
		p.fallback = (int) i;
	const int64_t end = z.nowMs();
	p.spent_ms = (end < pick_until ? end : pick_until) - start;
	return p;
}

} // namespace lendask

#endif
