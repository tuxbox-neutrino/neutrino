/*
 * editgate.cpp - the bouquets changed by one side at a time
 *
 * Copyright (C) 2026 Tuxbox-Project (bouquet edit gate)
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

#include "editgate.h"

#include <atomic>
#include <set>

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

namespace coreapi
{
namespace editgate
{

namespace
{

/* The tokens the box holds and the writers let in, under one lock that is
   held for the few lines of each question and never while anyone waits. */
struct Gate
{
	OpenThreads::Mutex lock;
	std::set<uint64_t> box;
	uint64_t last_token;
	unsigned writers;
	unsigned settling;
	Gate() : last_token(0), writers(0), settling(0) {}
};

/* Apart from the lock, so that a signal handler can set it, which it may only
   do with a flag that needs no lock of its own. */
static_assert(ATOMIC_INT_LOCK_FREE == 2, "closing() is said from a signal handler");
std::atomic<int> g_closing(0);

/* A function's own, so no object of this file depends on the order in which
   the objects of other files are built. Never taken down: a thread waiting
   for the channel daemon may give its hold back while the program exits. */
Gate &gate()
{
	static Gate *g = new Gate();
	return *g;
}

} // namespace

BoxEdit::BoxEdit()
	: token_(0)
{
}

BoxEdit::~BoxEdit()
{
	giveBack();
}

bool BoxEdit::take()
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	if (token_ != 0)
		return true;
	if (isClosing() || g.writers > 0 || g.settling > 0)
		return false;
	// 0 stands for no token, so the first one handed out is 1.
	token_ = ++g.last_token;
	g.box.insert(token_);
	return true;
}

void BoxEdit::giveBack()
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	if (token_ == 0)
		return;
	g.box.erase(token_);
	token_ = 0;
}

bool BoxEdit::held() const
{
	return token_ != 0;
}

void BoxEdit::handOver(BoxEdit &to)
{
	if (&to == this)
		return;
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	if (to.token_ != 0)
		g.box.erase(to.token_);
	to.token_ = token_;
	token_ = 0;
}

InterfaceWrite::InterfaceWrite()
	: admitted_(false)
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	if (isClosing() || !g.box.empty())
		return;
	g.writers++;
	admitted_ = true;
}

InterfaceWrite::~InterfaceWrite()
{
	if (!admitted_)
		return;
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	g.writers--;
}

bool InterfaceWrite::admitted() const
{
	return admitted_;
}

bool boxEditOpen()
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	return !g.box.empty();
}

void beginSettling()
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	g.settling++;
}

void endSettling()
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	if (g.settling > 0)
		g.settling--;
}

bool settlingOpen()
{
	Gate &g = gate();
	OpenThreads::ScopedLock<OpenThreads::Mutex> hold(g.lock);
	return g.settling > 0;
}

void closing()
{
	g_closing.store(1);
}

bool isClosing()
{
	return g_closing.load() != 0;
}

bool settleWith(const std::function<Attempt()> &attempt, const std::function<void()> &pause)
{
	for (;;)
	{
		// Before the question as well: one asked while closing could wait a minute.
		if (isClosing())
			return false;
		if (attempt() != Attempt::NoAnswer)
			return true;
		pause();
	}
}

namespace internal
{
void reopenForTests()
{
	g_closing.store(0);
}
}

} // namespace editgate
} // namespace coreapi
