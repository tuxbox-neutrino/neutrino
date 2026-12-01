/*
 * test_zapitclient_await.cpp - asking zapit whether it is through with what it was sent
 *
 * Copyright (C) 2026 Tuxbox-Project (zapit client await)
 *
 * License: GPL-2.0-or-later
 *
 * CZapitClient::awaitCommands over a real socket, against a peer that stands
 * in for zapit: one that answers, one too busy to answer within the thread's
 * deadline, and none at all. A wait that holds the bouquets until zapit has
 * confirmed may end where nobody listens any more, and must go on where zapit
 * is only busy, so that is what the second answer says.
 */

#include "support/catch.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <connection/basicclient.h>
#include <connection/basicmessage.h>
#include <zapit/client/zapitclient.h>
#include <zapit/client/msgtypes.h>

namespace
{

const char *awaitSocketName()
{
	static std::string name;
	if (name.empty())
	{
		char buf[64];
		std::snprintf(buf, sizeof(buf), "/tmp/coreapi-zapit-await.%d.sock", (int) getpid());
		name = buf;
	}
	return name.c_str();
}

class ZapitClientHere : public CZapitClient
{
private:
	const char *getSocketName() const { return awaitSocketName(); }
};

/* One exchange: reads the header the client sends, waits as long as it is
   told to, and answers with a mode. */
class Peer
{
public:
	explicit Peer(unsigned delay_ms)
		: delay(delay_ms), listen_fd(-1)
	{
		unlink(awaitSocketName());
		listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
		REQUIRE(listen_fd != -1);
		sockaddr_un addr;
		memset(&addr, 0, sizeof(addr));
		addr.sun_family = AF_UNIX;
		strncpy(addr.sun_path, awaitSocketName(), sizeof(addr.sun_path) - 1);
		REQUIRE(bind(listen_fd, (sockaddr *) &addr, sizeof(addr)) == 0);
		REQUIRE(listen(listen_fd, 1) == 0);
		/* A client that never connects leaves the accept below waiting; bounded,
		   so that the case fails rather than hanging the runner on the join. */
		struct timeval tv;
		tv.tv_sec = 10;
		tv.tv_usec = 0;
		REQUIRE(setsockopt(listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0);
		REQUIRE(pthread_create(&thread, 0, &serve, this) == 0);
	}

	~Peer()
	{
		pthread_join(thread, 0);
		close(listen_fd);
		unlink(awaitSocketName());
	}

private:
	static void *serve(void *arg)
	{
		static_cast<Peer *>(arg)->loop();
		return 0;
	}

	void loop()
	{
		const int fd = accept(listen_fd, 0, 0);
		if (fd < 0)
			return;
		CBasicMessage::Header header;
		(void) recv(fd, &header, sizeof(header), MSG_WAITALL);
		if (delay)
			usleep(delay * 1000);
		CZapitMessages::responseGetMode reply;
		memset(&reply, 0, sizeof(reply));
		(void) send(fd, &reply, sizeof(reply), MSG_NOSIGNAL);
		close(fd);
	}

	unsigned delay;
	int listen_fd;
	pthread_t thread;
};

} // namespace

TEST_CASE("an answered question says zapit is through", "[zapit][client]")
{
	Peer peer(0);
	ZapitClientHere client;
	bool gone = true;
	CHECK(client.awaitCommands(gone));
	CHECK_FALSE(gone);
}

TEST_CASE("a zapit too busy to answer in time is not gone", "[zapit][client]")
{
	Peer peer(1500);
	ZapitClientHere client;
	bool gone = true;
	bool answered;
	{
		CBasicClient::Deadline bound(300);
		answered = client.awaitCommands(gone);
	}
	CHECK_FALSE(answered);
	CHECK_FALSE(gone);
}

TEST_CASE("no zapit at its socket is gone", "[zapit][client]")
{
	unlink(awaitSocketName());
	ZapitClientHere client;
	bool gone = false;
	CHECK_FALSE(client.awaitCommands(gone));
	CHECK(gone);
}
