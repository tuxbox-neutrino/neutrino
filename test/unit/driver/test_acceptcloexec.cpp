/*
 * test_acceptcloexec.cpp - taking a connection that started programs do not inherit
 *
 * Copyright (C) 2026 Tuxbox-Project (accept with close-on-exec, tests)
 *
 * License: GPL-2.0-or-later
 *
 * accept4() is replaced for the whole test program, so that a case can have
 * it fail as on a kernel that does not have it.
 */

#include "support/catch.hpp"
#include "support/accept4.h"

#include <driver/acceptcloexec.h>

#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <string.h>

#include <atomic>

namespace
{

std::atomic<int> fail_with(0);
std::atomic<unsigned long> failed(0);

/* A socket that listens on the loopback, and a client in its queue. */
struct Queue
{
	int listen_fd;
	int client;
	struct sockaddr_in client_addr;

	Queue() : listen_fd(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)),
		  client(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0))
	{
		struct sockaddr_in a;
		memset(&a, 0, sizeof(a));
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		socklen_t len = sizeof(a);
		REQUIRE(bind(listen_fd, (struct sockaddr *) &a, sizeof(a)) == 0);
		REQUIRE(listen(listen_fd, 4) == 0);
		REQUIRE(getsockname(listen_fd, (struct sockaddr *) &a, &len) == 0);
		REQUIRE(connect(client, (struct sockaddr *) &a, sizeof(a)) == 0);
		len = sizeof(client_addr);
		REQUIRE(getsockname(client, (struct sockaddr *) &client_addr, &len) == 0);
	}

	~Queue()
	{
		close(client);
		close(listen_fd);
	}
};

// Takes the client of a new queue and looks at what came.
void takeOne(bool nonblock)
{
	Queue q;
	struct sockaddr_in peer;
	socklen_t len = sizeof(peer);
	const int fd = acceptCloexec(q.listen_fd, (struct sockaddr *) &peer, &len, nonblock);
	REQUIRE(fd >= 0);
	CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
	CHECK(((fcntl(fd, F_GETFL) & O_NONBLOCK) != 0) == nonblock);
	CHECK(len == sizeof(peer));
	CHECK(peer.sin_port == q.client_addr.sin_port);
	char c = 0;
	CHECK(send(q.client, "x", 1, MSG_NOSIGNAL) == 1);
	struct timeval limit = { 2, 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
	if (!nonblock)
		CHECK((recv(fd, &c, 1, 0) == 1 && c == 'x'));
	close(fd);
}

} // namespace

extern "C" int accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags)
{
	typedef int (*Accept4)(int, struct sockaddr *, socklen_t *, int);
	static const Accept4 real = (Accept4) dlsym(RTLD_NEXT, "accept4");
	const int err = fail_with;
	if (err == 0)
		return real(fd, addr, len, flags);
	++failed;
	errno = err;
	return -1;
}

Accept4Fails::Accept4Fails(int err)
{
	failed = 0;
	fail_with = err;
}

Accept4Fails::~Accept4Fails()
{
	fail_with = 0;
}

unsigned long Accept4Fails::calls() const
{
	return failed;
}

TEST_CASE("a connection is taken closed on exec, and not blocking where asked for", "[driver][acceptcloexec]")
{
	takeOne(false);
	takeOne(true);
}

TEST_CASE("a connection is taken the same way where the kernel has no accept4()", "[driver][acceptcloexec]")
{
	Accept4Fails missing(ENOSYS);
	takeOne(false);
	takeOne(true);
	CHECK(missing.calls() == 2);
}

TEST_CASE("a connection that cannot be taken stays in the queue, and the cause is told", "[driver][acceptcloexec]")
{
	Queue q;
	{
		Accept4Fails full(EMFILE);
		errno = 0;
		CHECK(acceptCloexec(q.listen_fd, NULL, NULL) == -1);
		CHECK(errno == EMFILE);
		CHECK(full.calls() == 1);
	}
	const int fd = acceptCloexec(q.listen_fd, NULL, NULL);
	CHECK(fd >= 0);
	close(fd);
}
