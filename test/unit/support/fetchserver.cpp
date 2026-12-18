/*
 * fetchserver.cpp - a small HTTP server on this machine for the fetch tests
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#include "support/fetchserver.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace
{

// How long a reply waits for a gate before it goes on anyway. Long enough for
// any fetch of a case, short enough that a gate nobody opens ends the case.
const unsigned kGateMs = 20000;

const char *reasonFor(int status)
{
	switch (status)
	{
		case 200: return "OK";
		case 404: return "Not Found";
		case 500: return "Internal Server Error";
		default:  return "Status";
	}
}

bool sendAll(int fd, const char *data, size_t n)
{
	while (n > 0)
	{
		const ssize_t put = ::send(fd, data, n, MSG_NOSIGNAL);
		if (put < 0 && errno == EINTR)
			continue;
		if (put <= 0)
			return false;
		data += put;
		n -= (size_t) put;
	}
	return true;
}

} // namespace

FetchReply::FetchReply()
	: status(200), first((size_t) -1), cut(false), unsized(false)
{
}

FetchReply::FetchReply(const std::string &b, int s)
	: status(s), body(b), first((size_t) -1), cut(false), unsized(false)
{
}

FetchServer::FetchServer()
	: fd_(-1), port_(0), running_(false), stopping_(false), connections_(0)
{
	pthread_mutex_init(&lock_, NULL);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&changed_, &attr);
	pthread_condattr_destroy(&attr);
}

FetchServer::~FetchServer()
{
	stop();
	pthread_cond_destroy(&changed_);
	pthread_mutex_destroy(&lock_);
}

bool FetchServer::start(const std::string &address)
{
	struct sockaddr_storage where;
	std::memset(&where, 0, sizeof(where));
	socklen_t len = 0;
	int family = AF_INET;

	struct sockaddr_in *v4 = (struct sockaddr_in *) &where;
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *) &where;
	if (inet_pton(AF_INET, address.c_str(), &v4->sin_addr) == 1)
	{
		v4->sin_family = AF_INET;
		len = sizeof(*v4);
	}
	else if (inet_pton(AF_INET6, address.c_str(), &v6->sin6_addr) == 1)
	{
		family = AF_INET6;
		v6->sin6_family = AF_INET6;
		len = sizeof(*v6);
	}
	else
	{
		return false;
	}

	fd_ = ::socket(family, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd_ < 0)
		return false;
	int on = 1;
	::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	// one family per server, so that "::" does not take IPv4 as well
	if (family == AF_INET6)
		::setsockopt(fd_, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on));

	if (::bind(fd_, (struct sockaddr *) &where, len) != 0 || ::listen(fd_, 16) != 0)
	{
		::close(fd_);
		fd_ = -1;
		return false;
	}
	socklen_t got = sizeof(where);
	if (::getsockname(fd_, (struct sockaddr *) &where, &got) != 0)
	{
		::close(fd_);
		fd_ = -1;
		return false;
	}
	port_ = ntohs(family == AF_INET ? v4->sin_port : v6->sin6_port);

	stopping_ = false;
	running_ = true;
	if (pthread_create(&acceptor_, NULL, &acceptLoop, this) != 0)
	{
		running_ = false;
		::close(fd_);
		fd_ = -1;
		return false;
	}
	return true;
}

void FetchServer::stop()
{
	pthread_mutex_lock(&lock_);
	stopping_ = true;
	pthread_cond_broadcast(&changed_);
	const bool was_running = running_;
	running_ = false;
	pthread_mutex_unlock(&lock_);

	if (fd_ >= 0)
		::shutdown(fd_, SHUT_RDWR);
	if (was_running)
		pthread_join(acceptor_, NULL);
	if (fd_ >= 0)
	{
		::close(fd_);
		fd_ = -1;
	}

	// The acceptor has ended, so no connection is added after this.
	pthread_mutex_lock(&lock_);
	for (std::set<int>::const_iterator i = open_fds_.begin(); i != open_fds_.end(); ++i)
		::shutdown(*i, SHUT_RDWR);
	std::vector<pthread_t> workers;
	workers.swap(workers_);
	pthread_mutex_unlock(&lock_);
	for (size_t i = 0; i < workers.size(); ++i)
		pthread_join(workers[i], NULL);
}

std::string FetchServer::url(const std::string &host, const std::string &path) const
{
	char port[16];
	std::snprintf(port, sizeof(port), "%d", port_);
	const std::string h = host.find(':') == std::string::npos ? host : "[" + host + "]";
	return "http://" + h + ":" + port + path;
}

void FetchServer::reply(const std::string &path, const FetchReply &r)
{
	pthread_mutex_lock(&lock_);
	replies_[path] = r;
	pthread_mutex_unlock(&lock_);
}

unsigned FetchServer::connections()
{
	pthread_mutex_lock(&lock_);
	const unsigned n = connections_;
	pthread_mutex_unlock(&lock_);
	return n;
}

void FetchServer::open(const std::string &gate)
{
	pthread_mutex_lock(&lock_);
	gates_.insert(gate);
	pthread_cond_broadcast(&changed_);
	pthread_mutex_unlock(&lock_);
}

bool FetchServer::waitFor(const std::string &gate, unsigned ms)
{
	pthread_mutex_lock(&lock_);
	const bool open = waitLocked(gate, ms);
	pthread_mutex_unlock(&lock_);
	return open;
}

bool FetchServer::waitLocked(const std::string &gate, unsigned ms)
{
	struct timespec until;
	clock_gettime(CLOCK_MONOTONIC, &until);
	until.tv_sec += ms / 1000;
	until.tv_nsec += (long) (ms % 1000) * 1000000L;
	if (until.tv_nsec >= 1000000000L)
	{
		until.tv_sec += 1;
		until.tv_nsec -= 1000000000L;
	}
	while (!stopping_ && gates_.count(gate) == 0)
	{
		if (pthread_cond_timedwait(&changed_, &lock_, &until) == ETIMEDOUT)
			break;
	}
	return gates_.count(gate) != 0;
}

bool FetchServer::lookup(const std::string &path, FetchReply &out)
{
	pthread_mutex_lock(&lock_);
	std::map<std::string, FetchReply>::const_iterator i = replies_.find(path);
	if (i == replies_.end())
		i = replies_.find("*");
	const bool found = i != replies_.end();
	if (found)
		out = i->second;
	pthread_mutex_unlock(&lock_);
	return found;
}

void *FetchServer::acceptLoop(void *cls)
{
	FetchServer *s = (FetchServer *) cls;
	for (;;)
	{
		const int c = ::accept4(s->fd_, NULL, NULL, SOCK_CLOEXEC);
		pthread_mutex_lock(&s->lock_);
		const bool stopping = s->stopping_;
		pthread_mutex_unlock(&s->lock_);
		if (c < 0)
		{
			if (!stopping && (errno == EINTR || errno == ECONNABORTED))
				continue;
			return NULL;
		}
		if (stopping)
		{
			::close(c);
			return NULL;
		}

		Connection *k = new Connection;
		k->server = s;
		k->fd = c;
		pthread_mutex_lock(&s->lock_);
		++s->connections_;
		s->open_fds_.insert(c);
		pthread_t t;
		if (pthread_create(&t, NULL, &serveOne, k) == 0)
		{
			s->workers_.push_back(t);
			pthread_mutex_unlock(&s->lock_);
		}
		else
		{
			s->open_fds_.erase(c);
			pthread_mutex_unlock(&s->lock_);
			::close(c);
			delete k;
		}
	}
}

void *FetchServer::serveOne(void *cls)
{
	Connection *k = (Connection *) cls;
	k->server->serve(k->fd);
	pthread_mutex_lock(&k->server->lock_);
	k->server->open_fds_.erase(k->fd);
	// closed under the lock, so that stop() never shuts a number down that
	// another socket has taken over in the meantime
	::close(k->fd);
	pthread_mutex_unlock(&k->server->lock_);
	delete k;
	return NULL;
}

void FetchServer::serve(int c)
{
	// a client that sends nothing, or reads nothing, does not hold the case
	struct timeval limit;
	limit.tv_sec = kGateMs / 1000;
	limit.tv_usec = 0;
	::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
	::setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));

	std::string head;
	char buf[2048];
	while (head.find("\r\n\r\n") == std::string::npos && head.size() < 65536)
	{
		const ssize_t got = ::recv(c, buf, sizeof(buf), 0);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return;
		head.append(buf, (size_t) got);
	}

	// "GET <path> HTTP/1.1"; through a proxy the path is the whole address
	std::string path;
	const size_t a = head.find(' ');
	if (a != std::string::npos)
	{
		const size_t b = head.find(' ', a + 1);
		if (b != std::string::npos)
			path = head.substr(a + 1, b - a - 1);
	}

	FetchReply r;
	if (!lookup(path, r))
		r = FetchReply("not here", 404);

	if (!r.after.empty())
		waitFor(r.after, kGateMs);

	char length[64] = "";
	if (!r.unsized)
		std::snprintf(length, sizeof(length), "Content-Length: %lu\r\n", (unsigned long) r.body.size());
	char top[256];
	std::snprintf(top, sizeof(top),
		      "HTTP/1.1 %d %s\r\n"
		      "Content-Type: application/octet-stream\r\n"
		      "%s"
		      "Connection: close\r\n\r\n",
		      r.status, reasonFor(r.status), length);
	const size_t first = r.first < r.body.size() ? r.first : r.body.size();
	bool ok = sendAll(c, top, std::strlen(top)) && sendAll(c, r.body.data(), first);
	if (!r.sent.empty())
		open(r.sent);
	if (ok && !r.cut)
	{
		if (!r.until.empty())
			waitFor(r.until, kGateMs);
		ok = sendAll(c, r.body.data() + first, r.body.size() - first);
	}

	// Everything sent is read before the socket goes: a close with unread
	// bytes in its queue resets the connection, and the client may lose the
	// end of the reply with it.
	::shutdown(c, SHUT_WR);
	for (;;)
	{
		const ssize_t got = ::recv(c, buf, sizeof(buf), 0);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
	}
}
