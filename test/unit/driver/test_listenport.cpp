/*
 * test_listenport.cpp - the port of a server, changed while its thread waits
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"
#include "support/nofreefile.h"

#include <driver/listenport.h>

#include <atomic>
#include <cerrno>
#include <cstring>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace
{

struct sockaddr_in loopback(int port)
{
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short) port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	return a;
}

/* Another program at a port, at one that is free where none is given. Bound
   alone it keeps the port from being handed out and leaves it to whoever
   names it with SO_REUSEADDR; listening it has the port. */
struct Program
{
	int fd;
	int port;

	explicit Program(bool listens, int wanted = 0)
	{
		const int on = 1;
		struct sockaddr_in a = loopback(wanted);
		socklen_t len = sizeof(a);
		fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		INFO("port " << wanted);
		REQUIRE(setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
		REQUIRE(bind(fd, (const struct sockaddr *) &a, sizeof(a)) == 0);
		if (listens)
			REQUIRE(listen(fd, 1) == 0);
		REQUIRE(getsockname(fd, (struct sockaddr *) &a, &len) == 0);
		port = ntohs(a.sin_port);
	}

	~Program()
	{
		close(fd);
	}
};

// A connection to the port, -1 where nobody listens.
int connectTo(int port)
{
	const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	REQUIRE(fd >= 0);
	const struct sockaddr_in a = loopback(port);
	if (connect(fd, (const struct sockaddr *) &a, sizeof(a)) == 0)
		return fd;
	close(fd);
	return -1;
}

/* What a client gets from the port: the byte the server sends, 0 where
   nobody listens, -1 where nobody takes the connection for five seconds. */
int askAt(int port)
{
	const int fd = connectTo(port);
	if (fd < 0)
		return 0;
	char c = 0;
	struct pollfd p = { fd, POLLIN, 0 };
	const int got = poll(&p, 1, 5000) == 1 && recv(fd, &c, 1, 0) == 1 ? c : -1;
	close(fd);
	return got;
}

/* A server's thread: it waits without a limit, sends each client a byte and
   lets it go. */
struct Server
{
	CListenPort port;
	std::atomic<bool> running;
	pthread_t thread;

	explicit Server(int at) : running(true)
	{
		REQUIRE(port.open(at));
		REQUIRE(pthread_create(&thread, NULL, &Server::entry, this) == 0);
		CHECK(askAt(at) == 'x');
		// back in its wait
		usleep(100 * 1000);
	}

	~Server()
	{
		running = false;
		port.close();
		struct timespec until;
		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_sec += 5;
		if (pthread_timedjoin_np(thread, NULL, &until) != 0) {
			pthread_cancel(thread);
			pthread_join(thread, NULL);
			CHECK(!"the thread did not notice that the port was closed");
		}
	}

	static void *entry(void *self)
	{
		((Server *) self)->loop();
		return NULL;
	}

	void loop()
	{
		while (running) {
			struct pollfd p[CListenPort::slots];
			port.watch(p);
			// the call may have read what was to end the wait
			if (!running)
				break;
			if (poll(p, CListenPort::slots, -1) <= 0)
				continue;
			const int fd = port.accept(p);
			if (fd < 0)
				continue;
			send(fd, "x", 1, MSG_NOSIGNAL);
			close(fd);
		}
	}
};

} // namespace

TEST_CASE("a server whose thread waits serves a changed port", "[driver][listenport]")
{
	Program first(false), second(false);
	Server server(first.port);
	REQUIRE(server.port.open(second.port));
	CHECK(askAt(second.port) == 'x');
	CHECK(askAt(first.port) == 0);
}

TEST_CASE("a port that is taken leaves the server's thread at rest, and the next one is served", "[driver][listenport]")
{
	Program first(false), second(false), other(true);
	Server server(first.port);
	REQUIRE_FALSE(server.port.open(other.port));
	CHECK_FALSE(server.port.listening());
	const long cpu = cpuMs(server.thread);
	usleep(400 * 1000);
	CHECK(cpuMs(server.thread) - cpu < 80);

	REQUIRE(server.port.open(second.port));
	CHECK(server.port.listening());
	CHECK(askAt(second.port) == 'x');
}

TEST_CASE("a port that could not be opened leaves the descriptors of others alone", "[driver][listenport]")
{
	Program wanted(false), other(true);
	CListenPort port;
	REQUIRE_FALSE(port.open(other.port));
	// one of these gets the number the failed try gave back
	int others[4];
	for (int i = 0; i < 4; i++)
		REQUIRE((others[i] = open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0);
	REQUIRE(port.open(wanted.port));
	int left = 0;
	for (int i = 0; i < 4; i++) {
		struct stat st;
		if (fstat(others[i], &st) == 0 && S_ISCHR(st.st_mode)) {
			left++;
			close(others[i]);
		}
	}
	CHECK(left == 4);
}

TEST_CASE("a number no port can have opens none", "[driver][listenport]")
{
	const int none[] = { -1, 0, 65536, 99999 };
	CListenPort port;
	for (int i = 0; i < 4; i++) {
		INFO("number " << none[i]);
		CHECK_FALSE(port.open(none[i]));
		CHECK_FALSE(port.listening());
	}
}

TEST_CASE("a port that was left takes no client and can be opened again at once", "[driver][listenport]")
{
	Program first(false), second(false);
	CListenPort port;
	REQUIRE(port.open(first.port));
	struct pollfd p[CListenPort::slots];
	port.watch(p);
	// a poll() that still runs holds the old socket like this
	const int held = dup(p[1].fd);
	REQUIRE(held >= 0);
	REQUIRE(port.open(second.port));
	CHECK(connectTo(first.port) == -1);
	CHECK(port.open(first.port));
	close(held);
}

TEST_CASE("a client that was taken blocks and stays out of started programs", "[driver][listenport]")
{
	Program wanted(false);
	CListenPort port;
	REQUIRE(port.open(wanted.port));
	struct pollfd p[CListenPort::slots];
	port.watch(p);
	const int client = connectTo(wanted.port);
	REQUIRE(client >= 0);
	REQUIRE(poll(p, CListenPort::slots, 5000) == 1);
	const int fd = port.accept(p);
	REQUIRE(fd >= 0);
	CHECK((fcntl(fd, F_GETFL) & O_NONBLOCK) == 0);
	CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
	close(fd);
	close(client);
}

TEST_CASE("a client that went away again does not hold the server up", "[driver][listenport]")
{
	Program wanted(false);
	CListenPort port;
	REQUIRE(port.open(wanted.port));
	struct pollfd p[CListenPort::slots];
	port.watch(p);
	// an accept() that blocks would sit here until the next client comes
	REQUIRE((fcntl(p[1].fd, F_GETFL) & O_NONBLOCK) != 0);
	p[1].revents = POLLIN;
	errno = 0;
	CHECK(port.accept(p) == -1);
	CHECK(errno == EAGAIN);
}

TEST_CASE("a client that cannot be taken is told with its cause", "[driver][listenport]")
{
	Program wanted(false);
	CListenPort port;
	REQUIRE(port.open(wanted.port));
	struct pollfd p[CListenPort::slots];
	port.watch(p);
	const int client = connectTo(wanted.port);
	REQUIRE(client >= 0);
	REQUIRE(poll(p, CListenPort::slots, 5000) == 1);
	NoFreeFile files;
	files.lower();
	errno = 0;
	const int fd = port.accept(p), why = errno;
	files.restore();
	CHECK(fd == -1);
	CHECK(why == EMFILE);
	close(client);
}
