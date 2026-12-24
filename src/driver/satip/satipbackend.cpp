/*
 * satipbackend.cpp - the SAT>IP server's tuners: lends of the stream server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, backend)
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <stdio.h>
#include <unistd.h>

#include <driver/satip/satipbackend.h>
#include <driver/streamts.h>

namespace satip
{

namespace
{

CStreamManager::Lend lendOf(const Backend::Lend &l)
{
	CStreamManager::Lend lend;
	lend.channel = l.channel;
	lend.serial = l.serial;
	return lend;
}

}

ZapitBackend::ZapitBackend(ReadFrontend _read) : read(_read)
{
}

void ZapitBackend::setCatalog(const satipmatch::Catalog &c)
{
	// Copied before the lock, which an ask waits for.
	satipmatch::Catalog next(c);
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
		std::swap(catalog.sats, next.sats);
		std::swap(catalog.entries, next.entries);
		std::swap(catalog.list, next.list);
	}
	printf("[satip] catalog: %d satellites, %d transponders, %d channels in the list\n",
		(int) c.sats.size(), (int) c.entries.size(), (int) c.list.size());
}

void ZapitBackend::channels(std::vector<satipmatch::ListEntry> &out)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	out = catalog.list;
}

int ZapitBackend::ask(const satipmatch::Ask &ask, const Sender &to, Lend &out)
{
	CStreamManager::LendAsk la;
	la.rtp_fd = to.rtp_fd;
	la.rtcp_fd = to.rtcp_fd;
	la.ssrc = to.ssrc;
	la.count = to.count;
	la.read = read;
	int found;
	bool no_sat;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
		no_sat = satipmatch::position(catalog.sats, ask.src) == satipmatch::kNoPosition;
		found = satipmatch::pick(catalog, ask);
		if (found >= 0) {
			const satipmatch::Entry &e = catalog.entries[found];
			for (size_t i = 0; i < e.services.size(); ++i)
				la.candidates.push_back(e.services[i].channel);
			la.tuned.src = ask.src;
			la.tuned.fe = 0;
			la.tuned.s2 = e.known.s2;
			la.tuned.freq_khz = e.known.freq_khz;
			la.tuned.sr_ksym = e.known.sr_ksym;
			la.tuned.pol = e.known.pol;
		}
	}
	if (found < 0 || la.candidates.empty()) {
		printf("[satip] src %d, %u kHz, pol %d, %u kSym/s: %s\n", ask.src, ask.freq_khz, ask.pol, ask.sr_ksym,
		       no_sat ? "src names no satellite set up on a tuner" :
		       found == satipmatch::kAmbiguous ? "more than one transponder of the channel list matches" :
		       found < 0 ? "no such transponder in the channel list" : "the transponder has no channel");
		close(to.rtp_fd);
		close(to.rtcp_fd);
		return AskNotFound;
	}

	CStreamManager::Lend lend;
	const int verdict = CStreamManager::getInstance()->AddLend(la, kLendBudgetMs, lend);
	if (verdict == AskGranted) {
		out.channel = lend.channel;
		out.serial = lend.serial;
		out.tuned = la.tuned;
		out.tuned.fe = lend.fenumber + 1;
	}
	return verdict;
}

/* The stream server's lends keep the contract of Backend: the lend's thread
   reads play under the lock this sets it under and sends only within that
   hold, so a call with play false returns once it sends nothing more. Every
   way the stream server takes a published lend stops its thread with a join
   before the lend is deleted, and the destructor takes it out of the lends
   update() and state() find: a lend they no longer find has ended. */
bool ZapitBackend::update(const Lend &l, const std::set<uint16_t> &pids, bool play)
{
	return CStreamManager::getInstance()->UpdateLend(lendOf(l), pids, play);
}

Backend::State ZapitBackend::state(const Lend &l)
{
	switch (CStreamManager::getInstance()->LendStatus(lendOf(l))) {
	case CStreamManager::LendRuns:
		return Runs;
	case CStreamManager::LendFailed:
		return Failed;
	case CStreamManager::LendDisplaced:
		return Displaced;
	case CStreamManager::LendRecalled:
		return Recalled;
	case CStreamManager::LendGone:
	default:
		return Gone;
	}
}

void ZapitBackend::end(const Lend &l)
{
	CStreamManager::getInstance()->RemoveLend(lendOf(l));
}

}
