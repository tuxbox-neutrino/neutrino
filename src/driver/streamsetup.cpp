/*
 * streamsetup.cpp - the steps from an accepted client to a running stream
 *
 * Copyright (C) 2026 Thilo Graf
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

#include "streamsetup.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <OpenThreads/ScopedLock>

namespace streamsetup
{

namespace
{

const size_t kLineMax = 511;
const size_t kHeadMax = 8192;
const unsigned kWriteMs = 2000;
const unsigned kDrainMs = 500;

int64_t nowMs()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Waits for fd to be readable until the moment given; false when it passed.
bool readableBy(int fd, int64_t until)
{
	for (;;)
	{
		const int64_t left = until - nowMs();
		if (left <= 0)
			return false;
		struct pollfd p;
		p.fd = fd;
		p.events = POLLIN;
		p.revents = 0;
		const int r = poll(&p, 1, (int) left);
		if (r > 0)
			return true;
		if (r < 0 && errno != EINTR)
			return false;
	}
}

void sendTimeout(int fd, unsigned ms)
{
	struct timeval tv;
	tv.tv_sec = ms / 1000;
	tv.tv_usec = (ms % 1000) * 1000;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

bool sendAll(int fd, const std::string &bytes)
{
	size_t done = 0;
	while (done < bytes.size())
	{
		const ssize_t n = send(fd, bytes.data() + done, bytes.size() - done, MSG_NOSIGNAL);
		if (n > 0)
			done += (size_t) n;
		else if (n < 0 && errno == EINTR)
			continue;
		else
			return false;
	}
	return true;
}

bool isHex(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

} // namespace

bool readRequest(int fd, unsigned budget_ms, std::string &line)
{
	line.clear();
	const int64_t until = nowMs() + budget_ms;

	while (line.size() < kLineMax)
	{
		char c;
		const ssize_t n = recv(fd, &c, 1, MSG_DONTWAIT);
		if (n == 1)
		{
			line += c;
			if (c == '\n')
				break;
			continue;
		}
		if (n == 0)
			return !line.empty();      // the peer closed: what came is the line
		if (errno == EINTR)
			continue;
		if (errno != EAGAIN && errno != EWOULDBLOCK)
			return false;
		if (!readableBy(fd, until))
			return false;              // the time ran out before the line end
	}

	/* What else is there already, read and let go, without waiting. */
	char rest[1024];
	size_t taken = 0;
	while (taken < kHeadMax)
	{
		const size_t want = kHeadMax - taken < sizeof(rest) ? kHeadMax - taken : sizeof(rest);
		const ssize_t n = recv(fd, rest, want, MSG_DONTWAIT);
		if (n <= 0)
			break;
		taken += (size_t) n;
	}
	return true;
}

Request parseRequestLine(const std::string &line)
{
	Request r;
	if (line.compare(0, 5, "GET /") != 0)
		return r;

	// The path, up to the protocol behind it or the line end.
	const size_t end = line.find_first_of(" \r\n", 4);
	const std::string path = line.substr(4, end == std::string::npos ? std::string::npos : end - 4);

	const size_t id = path.find("id=");
	if (id != std::string::npos)
	{
		size_t i = id + 3;
		size_t digits = 0;
		uint64_t v = 0;
		while (i < path.size() && isHex(path[i]) && digits < 17)
		{
			const char c = path[i];
			v = v * 16 + (uint64_t) (c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
			++i;
			++digits;
		}
		if (digits == 0 || digits > 16 || (i < path.size() && path[i] != '&'))
		{
			r.form = BadTarget;
			return r;
		}
		r.form = ById;
		r.id = v;
		return r;
	}

	unsigned service, i1, i2, i3, i4, satpos;
	if (sscanf(path.c_str() + 1, "%X:0:%X:%X:%X:%X:%X:0:0:0:", &service, &i1, &i2, &i3, &i4, &satpos) == 6)
	{
		r.form = E2;
		r.id = (((uint64_t) i3) << 32) | (((uint64_t) i4) << 16) | (uint64_t) i2;
		r.satpos = satpos >> 16;
		return r;
	}

	if (path == "/" || path.compare(0, 2, "/?") == 0)
	{
		r.form = NoTarget;
		return r;
	}
	r.form = BadTarget;
	return r;
}

std::string statusBytes(int status, const char *reason)
{
	if (status == 200)
		return "HTTP/1.1 200 OK\r\nServer: streamts (ts)\r\n\r\n";

	const std::string body = std::string(reason ? reason : "") + "\n";
	char length[32];
	snprintf(length, sizeof(length), "%u", (unsigned) body.size());
	std::string head = status == 404 ? "HTTP/1.1 404 Not Found\r\n"
					 : "HTTP/1.1 503 Service Unavailable\r\n";
	head += "Server: streamts (ts)\r\n";
	head += "Content-Type: text/plain\r\n";
	head += std::string("Content-Length: ") + length + "\r\n";
	if (status != 404)
		head += "Retry-After: 30\r\n";
	head += "Connection: close\r\n\r\n";
	return head + body;
}

bool writeOk(int fd)
{
	sendTimeout(fd, kWriteMs);
	return sendAll(fd, statusBytes(200, 0));
}

void refuse(int fd, int status, const char *reason)
{
	sendTimeout(fd, kWriteMs);
	if (!sendAll(fd, statusBytes(status, reason)))
		return;
	shutdown(fd, SHUT_WR);
	/* A close with unread bytes in the socket resets the connection, and a
	   reset can reach the client before the refusal does. */
	const int64_t until = nowMs() + kDrainMs;
	char rest[1024];
	while (readableBy(fd, until))
	{
		const ssize_t n = recv(fd, rest, sizeof(rest), MSG_DONTWAIT);
		if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
			break;
	}
}

void setSendBuffer(int fd, int bytes)
{
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
}

StartGate::StartGate(OpenThreads::Mutex &mx, std::atomic<bool> &r)
	: m(mx), running(r), pending(0), epoch(0)
{
}

bool StartGate::enter(uint64_t &since)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> l(m);
	if (!running.load())
		return false;
	pending++;
	since = epoch;
	return true;
}

void StartGate::leaveLocked()
{
	pending--;
	/* A setup let in from now on is let in after every take-back so far:
	   none of them can affect it. */
	if (pending == 0)
	{
		fe_cancelled.clear();
		channel_cancelled.clear();
	}
}

StartGate::Publish StartGate::mayPublishLocked(uint64_t since, int fe, uint64_t channel) const
{
	if (!running.load())
		return Stopping;
	std::map<int, uint64_t>::const_iterator f = fe_cancelled.find(fe);
	if (fe >= 0 && f != fe_cancelled.end() && f->second > since)
		return Cancelled;
	std::map<uint64_t, uint64_t>::const_iterator c = channel_cancelled.find(channel);
	if (c != channel_cancelled.end() && c->second > since)
		return Cancelled;
	return Ok;
}

void StartGate::cancelFrontendLocked(int fe)
{
	fe_cancelled[fe] = ++epoch;
}

void StartGate::cancelChannelLocked(uint64_t channel)
{
	channel_cancelled[channel] = ++epoch;
}

bool StartGate::frontendCancelledSinceLocked(uint64_t since) const
{
	for (std::map<int, uint64_t>::const_iterator f = fe_cancelled.begin(); f != fe_cancelled.end(); ++f)
		if (f->second > since)
			return true;
	return false;
}

int StartGate::pendingLocked() const
{
	return pending;
}

namespace
{

/* One setup's place in the count: left exactly once, in the publishing hold
   of the mutex or, on any other way out, here. */
class Pending
{
public:
	explicit Pending(StartGate &g) : gate(g), counted(true) {}
	~Pending()
	{
		if (!counted)
			return;
		OpenThreads::ScopedLock<OpenThreads::Mutex> l(gate.mutex());
		gate.leaveLocked();
	}
	void leaveLocked()
	{
		counted = false;
		gate.leaveLocked();
	}

private:
	Pending(const Pending &);
	Pending &operator=(const Pending &);
	StartGate &gate;
	bool counted;
};

/* The hold zapit answered, until a stream takes it: dropped on every way out
   that does not hand it over. */
class HoldRef
{
public:
	HoldRef(Ops &o, uint32_t i) : ops(o), held(i) {}
	~HoldRef()
	{
		if (held)
			ops.drop(held);
	}
	uint32_t id() const { return held; }
	// Dropped now, before a refusal is written, so zapit can give the
	// frontend back sooner.
	void dropNow()
	{
		if (held)
			ops.drop(held);
		held = 0;
	}
	uint32_t release()
	{
		const uint32_t i = held;
		held = 0;
		return i;
	}

private:
	HoldRef(const HoldRef &);
	HoldRef &operator=(const HoldRef &);
	Ops &ops;
	uint32_t held;
};

Outcome outcome(Result r, bool published)
{
	Outcome o;
	o.result = r;
	o.published = published;
	return o;
}

/* Under the mutex: builds the stream, which takes fd and the hold together,
   and publishes it if it starts. Consumed either way: a stream that did not
   start is discarded and has closed fd. */
Outcome publish(Ops &ops, Pending &pending, int fd, const Target &t, void *fe, uint32_t hold_id)
{
	void *stream = ops.buildLocked(fd, t, fe, hold_id);
	if (ops.startLocked(stream))
	{
		ops.publishLocked(stream);
		pending.leaveLocked();
		return outcome(Consumed, true);
	}
	ops.discardLocked(stream);
	return outcome(Consumed, false);
}


Outcome refusal(Ops &ops, int fd, int status, const char *reason)
{
	ops.refuse(fd, status, reason);
	return outcome(Refused, false);
}

const char kNoTuner[] = "no tuner is free for this channel";

/* The rest of a broadcast channel's setup, once zapit answered its hold. */
Outcome withHold(Ops &ops, StartGate &gate, Pending &pending, int fd, uint64_t since,
		 const Target &t, const Ops::Hold &held)
{
	HoldRef hold(ops, held.id);
	if (!hold.id())
		return refusal(ops, fd, 503, kNoTuner);
	void *fe = ops.adopt(hold.id());
	if (!fe || !ops.preparePids(t))
	{
		hold.dropNow();
		return refusal(ops, fd, 503, kNoTuner);
	}

	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> l(gate.mutex());
		switch (gate.mayPublishLocked(since, held.fenumber, t.channel))
		{
		case StartGate::Ok:
			if (!ops.writeOk(fd))
				return outcome(Refused, false);
			return publish(ops, pending, fd, t, fe, hold.release());
		case StartGate::Stopping:
			return outcome(Refused, false);
		case StartGate::Cancelled:
			break;
		}
	}
	/* Its frontend went to a recording, or its channel was stopped, while
	   it was set up: answered as if no frontend had been free, with the
	   mutex given back. */
	hold.dropNow();
	return refusal(ops, fd, 503, kNoTuner);
}

} // namespace

Outcome run(int fd, StartGate &gate, Ops &ops)
{
	uint64_t since;
	if (!gate.enter(since))
		return outcome(Refused, false);
	Pending pending(gate);

	Target t;
	switch (ops.readTarget(fd, t))
	{
	case Ops::ReadOk:
		break;
	case Ops::ReadUnknown:
		return refusal(ops, fd, 404, "no such channel");
	case Ops::ReadNoLive:
		return refusal(ops, fd, 404, "no live channel");
	case Ops::ReadGarbage:
	default:
		return outcome(Refused, false);
	}

	bool closed = false;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> l(gate.mutex());
		if (ops.runningLocked(t.channel))
		{
			if (ops.joinableLocked(t.channel))
			{
				/* A small write on a fresh socket, bounded, so the mutex
				   is not held for long. */
				if (!ops.writeOk(fd))
					return outcome(Refused, false);
				ops.joinLocked(t.channel, fd);
				return outcome(Consumed, false);
			}
			closed = true;
		}
	}
	/* Refused with the mutex given back, like every refusal. */
	if (closed)
		return refusal(ops, fd, 503, kNoTuner);

	if (t.kind == Web)
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> l(gate.mutex());
		if (gate.mayPublishLocked(since, -1, t.channel) != StartGate::Ok || !ops.writeOk(fd))
			return outcome(Refused, false);
		return publish(ops, pending, fd, t, 0, 0);
	}
	if (t.kind != Broadcast)
		return refusal(ops, fd, 404, "no such channel");

	if (ops.recording(t.channel))
		return refusal(ops, fd, 503, kNoTuner);

	const Ops::Hold held = ops.hold(fd, t.channel, since);
	Outcome o = withHold(ops, gate, pending, fd, since, t, held);
	o.asked_hold = true;
	return o;
}

bool idleAfter(const Outcome &o, bool streams_empty, int pending)
{
	return !o.published && streams_empty && pending == 0;
}

bool pinNeeded(bool prompt_never, bool channel_locked, bool default_locked)
{
	return !prompt_never && channel_locked != default_locked;
}

bool ratingNeedsPin(int rating, int lockage, bool unlocked)
{
	return rating > 0 && rating >= lockage && !unlocked;
}

bool asksForPin(const LockFacts &f)
{
	if (f.status < f.lockage || (f.channels_only && f.status < 0x100))
		return false;
	if (f.programme_unlocked && !(f.channel_locked && f.held_back))
		return false;
	return !(f.channel_locked && f.in_zaptime) || (f.status < 0x100 && !f.programme_unlocked);
}

int lockStatus(bool held_back, int rating, bool channel_locked, bool next_programme, bool channels_only)
{
	const bool stays = channels_only || (rating == 0 && (channel_locked || !next_programme));
	return held_back && stays ? 0x100 : rating;
}

bool switchEligible(const SwitchFacts &s)
{
	const bool kind_shown = (s.tv_mode && !s.radio_channel) || (s.radio_mode && s.radio_channel);
	return kind_shown && !s.zap_pending && !s.recording && !s.pin_needed && !s.shown_pin_needed &&
	       !s.picture_held;
}

bool peerGone(int fd)
{
	struct pollfd p;
	p.fd = fd;
	// The half close and not POLLIN: more of the request is no hang-up.
	p.events = POLLRDHUP;
	p.revents = 0;
	const int ready = poll(&p, 1, 0);
	if (ready < 0)
		return errno != EINTR;
	return ready > 0 && (p.revents & (POLLRDHUP | POLLHUP | POLLERR | POLLNVAL)) != 0;
}

namespace
{

Ops::Hold heldOf(const HoldOps::Answer &a)
{
	Ops::Hold h;
	h.id = a.verdict == 0 ? a.hold_id : 0;
	h.fenumber = a.verdict == 0 ? a.fenumber : -1;
	return h;
}

// Busy, and a switch of the picture would free a frontend.
bool switchWouldFree(const HoldOps::Answer &a)
{
	return a.verdict == 1 && a.switch_frees;
}

} // namespace

Ops::Hold holdWithSwitch(HoldOps &ops, unsigned budget_ms, int holds_after, unsigned retry_ms)
{
	const Ops::Hold none = heldOf(HoldOps::Answer());
	HoldOps::Answer a;
	if (ops.ask(ops.nowMs() + budget_ms, ops.eligible(), a) && a.verdict == 0)
		return heldOf(a);
	if (!switchWouldFree(a) || !ops.settingOn() || ops.clientGone())
		return none;

	ops.lockSwitch();
	Ops::Hold got = none;
	// A stream switched for while this one waited may sit on the picture's frontend.
	if (ops.ask(ops.nowMs() + budget_ms, true, a) && a.verdict == 0)
		got = heldOf(a);
	else if (switchWouldFree(a) && !ops.clientGone() && ops.requestSwitch() != NotSwitched)
	{
		const int64_t until = ops.nowMs() + budget_ms;
		for (int i = 0; i < holds_after && !ops.clientGone(); ++i)
		{
			if (ops.ask(until, false, a) && a.verdict == 0)
			{
				got = heldOf(a);
				break;
			}
			if (a.verdict != 1 || ops.nowMs() >= until)
				break;
			ops.pause(retry_ms);
		}
	}
	ops.unlockSwitch();
	return got;
}

namespace
{

timespec monotonicIn(unsigned ms)
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	t.tv_sec += ms / 1000;
	t.tv_nsec += (long) (ms % 1000) * 1000000L;
	if (t.tv_nsec >= 1000000000L)
	{
		t.tv_sec++;
		t.tv_nsec -= 1000000000L;
	}
	return t;
}

} // namespace

SwitchWait::SwitchWait() : seq_(0), channel_(0), state_(Idle), outcome_(NotSwitched)
{
	pthread_mutex_init(&m, 0);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&changed, &attr);
	pthread_condattr_destroy(&attr);
}

SwitchWait::~SwitchWait()
{
	pthread_cond_destroy(&changed);
	pthread_mutex_destroy(&m);
}

uint32_t SwitchWait::begin(uint64_t channel)
{
	pthread_mutex_lock(&m);
	if (++seq_ == 0)
		++seq_;
	channel_ = channel;
	state_ = Pending;
	outcome_ = NotSwitched;
	const uint32_t seq = seq_;
	pthread_mutex_unlock(&m);
	return seq;
}

bool SwitchWait::claim(uint32_t seq)
{
	pthread_mutex_lock(&m);
	const bool mine = seq == seq_ && state_ == Pending;
	if (mine)
	{
		state_ = Claimed;
		pthread_cond_broadcast(&changed);
	}
	pthread_mutex_unlock(&m);
	return mine;
}

void SwitchWait::done(uint32_t seq, int outcome)
{
	pthread_mutex_lock(&m);
	if (seq == seq_ && state_ == Claimed)
	{
		state_ = Done;
		outcome_ = outcome;
		pthread_cond_broadcast(&changed);
	}
	pthread_mutex_unlock(&m);
}

int SwitchWait::wait(uint32_t seq, unsigned claim_ms, unsigned done_ms)
{
	pthread_mutex_lock(&m);
	const timespec claim_by = monotonicIn(claim_ms);
	while (seq == seq_ && state_ == Pending)
		if (pthread_cond_timedwait(&changed, &m, &claim_by) == ETIMEDOUT)
			break;
	if (seq == seq_ && state_ == Pending)
		state_ = Cancelled;
	const timespec done_by = monotonicIn(done_ms);
	while (seq == seq_ && state_ == Claimed)
		if (pthread_cond_timedwait(&changed, &m, &done_by) == ETIMEDOUT)
			break;
	const int outcome = (seq == seq_ && state_ == Done) ? outcome_ : (int) NotSwitched;
	// Whatever is left of the request is over: a late done finds nothing.
	if (seq == seq_)
		state_ = Idle;
	pthread_mutex_unlock(&m);
	return outcome;
}

void SwitchWait::cancelFor(uint64_t channel)
{
	pthread_mutex_lock(&m);
	if (state_ == Pending && channel_ == channel)
	{
		state_ = Cancelled;
		pthread_cond_broadcast(&changed);
	}
	pthread_mutex_unlock(&m);
}

void SwitchWait::cancelPending()
{
	pthread_mutex_lock(&m);
	if (state_ == Pending)
	{
		state_ = Cancelled;
		pthread_cond_broadcast(&changed);
	}
	pthread_mutex_unlock(&m);
}

void SwitchWait::cancelAll()
{
	pthread_mutex_lock(&m);
	if (state_ == Pending || state_ == Claimed)
		state_ = Cancelled;
	pthread_cond_broadcast(&changed);
	pthread_mutex_unlock(&m);
}

bool beginSwitchLocked(const StartGate &gate, SwitchWait &w, uint64_t since, uint64_t channel, uint32_t &seq)
{
	if (gate.mayPublishLocked(since, -1, channel) != StartGate::Ok || gate.frontendCancelledSinceLocked(since))
		return false;
	seq = w.begin(channel);
	return true;
}

bool serveSwitch(SwitchWait &wait, uint32_t seq, uint64_t channel, SwitchPicture &picture)
{
	if (!wait.claim(seq))
		return false;
	wait.done(seq, picture.switchPicture(channel));
	return true;
}

} // namespace streamsetup
