/*
 * test_basicserver.cpp - a command server that cannot take a connection
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 *
 * Without a free descriptor a connection stays in the queue of the server's
 * socket, and accept() fails at once each time it is called.
 */

#include "support/catch.hpp"
#include "support/nofreefile.h"

#include "connection/basicmessage.h"
#include "connection/basicserver.h"

#include <atomic>
#include <cstring>
#include <string>

#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{

const CBasicMessage::t_version kVersion = 7;
const CBasicMessage::t_cmd kLast = 0;

std::atomic<int> handled(0);

// Sends the number of the command back; the last command ends the server.
bool echo(CBasicMessage::Header &rmsg, int connfd)
{
	++handled;
	return send(connfd, &rmsg.cmd, 1, MSG_NOSIGNAL) == 1 && rmsg.cmd != kLast;
}

std::string socketName()
{
	return std::string("/tmp/test_basicserver.") + std::to_string(getpid());
}

/* A client with its descriptor taken beforehand, so that it can ask while
   the process gets no new one. */
class Client
{
	public:
		Client() : fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0))
		{
			REQUIRE(fd >= 0);
		}

		~Client()
		{
			close(fd);
		}

		void ask(CBasicMessage::t_cmd cmd)
		{
			struct sockaddr_un to;
			memset(&to, 0, sizeof(to));
			to.sun_family = AF_UNIX;
			strncpy(to.sun_path, socketName().c_str(), sizeof(to.sun_path) - 1);
			REQUIRE(connect(fd, (struct sockaddr *) &to, sizeof(to)) == 0);
			CBasicMessage::Header head;
			head.version = kVersion;
			head.cmd = cmd;
			REQUIRE(send(fd, &head, sizeof(head), MSG_NOSIGNAL) == (ssize_t) sizeof(head));
		}

		// The command the server sent back, -1: none within ms.
		int answer(int ms)
		{
			struct pollfd p = { fd, POLLIN, 0 };
			unsigned char c = 0;
			if (poll(&p, 1, ms) != 1 || recv(fd, &c, 1, 0) != 1)
				return -1;
			return c;
		}

	private:
		int fd;

		Client(const Client &);
		Client &operator=(const Client &);
};

void *serve(void *server)
{
	((CBasicServer *) server)->run(echo, kVersion);
	return NULL;
}

} // namespace

TEST_CASE("a command server that gets no descriptor waits for one", "[connection]")
{
	Client first, reserved, waiting, last;
	CBasicServer server;
	REQUIRE(server.prepare(socketName().c_str()));
	pthread_t thread;
	REQUIRE(pthread_create(&thread, NULL, serve, &server) == 0);
	first.ask(1);
	REQUIRE(first.answer(5000) == 1);

	/* A thread that waits in accept() has its descriptor already: it takes
	   one connection more. */
	NoFreeFile files;
	files.lower();
	reserved.ask(2);
	waiting.ask(3);
	const long cpu = cpuMs(thread);
	usleep(500 * 1000);
	const long used = cpuMs(thread) - cpu;
	const int meanwhile = waiting.answer(0);
	files.restore();

	CHECK(used < 100);
	CHECK(meanwhile == -1);
	CHECK(waiting.answer(5000) == 3);
	last.ask(kLast);
	CHECK(last.answer(5000) == kLast);
	REQUIRE(pthread_join(thread, NULL) == 0);
}

TEST_CASE("a command server that looks for a command between other work goes on without a descriptor", "[connection]")
{
	Client waiting;
	CBasicServer server;
	REQUIRE(server.prepare(socketName().c_str()));
	waiting.ask(3);
	handled = 0;

	NoFreeFile files;
	files.lower();
	const long begin = nowMs();
	bool on = true;
	for (int i = 0; i < 20; i++)
		on = server.run(echo, kVersion, true) && on;
	const long took = nowMs() - begin;
	files.restore();

	// Its caller has other work to do: no call waits for a descriptor.
	CHECK(took < 1000);
	CHECK(on);
	CHECK(handled == 0);
	CHECK(server.run(echo, kVersion, true));
	CHECK(waiting.answer(0) == 3);
	server.stop();
}
