/*
 * test_eventserver_outbox.cpp - an event a busy client could not take yet
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <eventserver.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

long long nowMillis()
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (long long) tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

// A client's socket that takes nothing until told to: a GUI loop busy
// elsewhere, as far as its senders can tell.
struct BusyClient
{
	std::string path;
	int fd;

	explicit BusyClient(int n = 0) : fd(-1)
	{
		char name[64];
		snprintf(name, sizeof(name), "/tmp/eventserver-outbox-%d-%d.sock", (int) getpid(), n);
		path = name;
		unlink(path.c_str());
		fd = socket(AF_UNIX, SOCK_STREAM, 0);
		struct sockaddr_un a;
		memset(&a, 0, sizeof(a));
		a.sun_family = AF_UNIX;
		snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
		if (fd < 0 || bind(fd, (struct sockaddr *) &a, sizeof(a)) != 0 || listen(fd, 1) != 0) {
			if (fd >= 0)
				close(fd);
			fd = -1;
		}
	}
	~BusyClient()
	{
		if (fd >= 0)
			close(fd);
		unlink(path.c_str());
	}

	// Every event that arrives until count of them did or the time is up.
	std::vector<std::string> take(size_t count, int timeout_ms)
	{
		std::vector<std::string> got;
		const long long end = nowMillis() + timeout_ms;
		while (got.size() < count && nowMillis() < end) {
			struct pollfd p;
			p.fd = fd;
			p.events = POLLIN;
			p.revents = 0;
			if (poll(&p, 1, 50) <= 0)
				continue;
			int c = accept(fd, NULL, NULL);
			if (c < 0)
				continue;
			CEventServer::eventHead head;
			if (read(c, &head, sizeof(head)) == (ssize_t) sizeof(head)) {
				std::string body(head.dataSize, '\0');
				size_t have = 0;
				while (have < body.size()) {
					ssize_t n = read(c, &body[have], body.size() - have);
					if (n <= 0)
						break;
					have += (size_t) n;
				}
				if (have == body.size())
					got.push_back(body);
			}
			close(c);
		}
		return got;
	}
};

// Connections that fill a listening socket's backlog and stay unaccepted, so
// the next connect finds the client busy.
std::vector<int> fillBacklog(const std::string &path)
{
	std::vector<int> held;
	for (int i = 0; i < 16; i++) {
		int c = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
		struct sockaddr_un a;
		memset(&a, 0, sizeof(a));
		a.sun_family = AF_UNIX;
		snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
		if (connect(c, (struct sockaddr *) &a, sizeof(a)) != 0) {
			close(c);
			break;
		}
		held.push_back(c);
	}
	return held;
}

CEventServer *probe_server = NULL;
BusyClient *probe_client = NULL;
std::vector<int> probe_held;
bool probe_fired = false;

// The first send has come back busy and not yet gone into the outbox: the
// client takes connections again, and a second sender has a newer event.
void secondSenderInTheGap(const char *)
{
	if (probe_fired)
		return;
	probe_fired = true;
	for (size_t i = 0; i < probe_held.size(); i++) {
		int c = accept(probe_client->fd, NULL, NULL);
		if (c >= 0)
			close(c);
		close(probe_held[i]);
	}
	probe_held.clear();
	probe_server->sendEvent(45, CEventServer::INITID_TIMERD, "second", 6);
}

} // namespace

TEST_CASE("an event sent while an older one is still out to its client does not overtake it", "[eventserver]")
{
	/* Two threads send to one client. The first finds it busy; in the gap
	   before that event goes into the outbox the client takes connections
	   again and a second, newer event comes in. It used to find no outbox
	   entry, go straight out and arrive first. It now queues behind the send
	   that is still out, which puts its busy event in front. */
	BusyClient client(45);
	REQUIRE(client.fd >= 0);
	probe_held = fillBacklog(client.path);
	REQUIRE_FALSE(probe_held.empty());

	CEventServer server;
	server.registerEvent2(45, 1, client.path);
	probe_server = &server;
	probe_client = &client;
	probe_fired = false;
	CEventServer::deliverProbeForTest = secondSenderInTheGap;
	server.sendEvent(45, CEventServer::INITID_TIMERD, "first", 5);
	CEventServer::deliverProbeForTest = NULL;
	REQUIRE(probe_fired);

	const std::vector<std::string> got = client.take(2, 10000);
	REQUIRE(got.size() == 2);
	CHECK(got[0] == "first");
	CHECK(got[1] == "second");
}

TEST_CASE("an event a busy client cannot take yet arrives later and in order", "[eventserver]")
{
	/* The client's backlog fills while it is busy. A sender must not wait
	   for it (the daemon would stop), and the events it could not hand over
	   must not be lost either: a timer's record start is one of them. They
	   wait in the sender's outbox and go out in the order they were sent
	   once the client takes connections again. */
	BusyClient client;
	REQUIRE(client.fd >= 0);

	CEventServer server;
	server.registerEvent2(42, 1, client.path);

	const int count = 8;
	const long long t0 = nowMillis();
	for (int i = 0; i < count; i++) {
		char body[16];
		snprintf(body, sizeof(body), "event-%d", i);
		server.sendEvent(42, CEventServer::INITID_TIMERD, body, (unsigned) strlen(body));
	}
	const long long spent = nowMillis() - t0;

	const std::vector<std::string> got = client.take((size_t) count, 10000);
	REQUIRE(got.size() == (size_t) count);
	for (int i = 0; i < count; i++) {
		char want[16];
		snprintf(want, sizeof(want), "event-%d", i);
		CHECK(got[(size_t) i] == want);
	}
	// the sender paid for the first refusal and not for every event behind it
	CHECK(spent < 2 * EVENT_SEND_TIMEOUT_MS + 500);
}

TEST_CASE("an event for a client that went away is not kept", "[eventserver]")
{
	CEventServer server;
	server.registerEvent2(43, 1, "/tmp/eventserver-outbox-nobody.sock");
	unlink("/tmp/eventserver-outbox-nobody.sock");
	const long long t0 = nowMillis();
	server.sendEvent(43, CEventServer::INITID_TIMERD, "x", 1);
	CHECK(nowMillis() - t0 < EVENT_SEND_TIMEOUT_MS);
	CHECK(server.pendingEvents() == 0);
}

TEST_CASE("a server that goes away stops its outbox between two clients", "[eventserver]")
{
	/* With enough busy clients one turn of the outbox takes longer than the
	   destructor waits: each of them costs a send timeout. A thread that
	   only looked at the stop between turns was still sending when the
	   destructor gave up, and went on into a freed server. It looks before
	   every client now, so the destructor sees it gone after one send. */
	const int clients = 12;
	std::vector<BusyClient *> busy;
	CEventServer *server = new CEventServer;
	for (int i = 0; i < clients; i++) {
		busy.push_back(new BusyClient(i + 1));
		REQUIRE(busy.back()->fd >= 0);
		server->registerEvent2(44, (unsigned) (i + 1), busy.back()->path);
	}
	// two fill each client's backlog, the third finds every one of them busy
	for (int i = 0; i < 3; i++)
		server->sendEvent(44, CEventServer::INITID_TIMERD, "x", 1);
	REQUIRE(server->pendingEvents() > 0);

	const long long t0 = nowMillis();
	delete server;
	const long long took = nowMillis() - t0;
	CHECK(took < 3 * EVENT_SEND_TIMEOUT_MS);

	for (size_t i = 0; i < busy.size(); i++)
		delete busy[i];
}

namespace {

// Gives the backlog back: the held connections go, and take() then accepts
// them along with whatever else comes, reading nothing from them.
void letGo(std::vector<int> &held)
{
	for (size_t i = 0; i < held.size(); i++)
		close(held[i]);
	held.clear();
}

/* The outbox thread has an event in hand and is about to ask whether its
   registration still holds: the client unregisters, or moves, in exactly
   that gap. A try already under way when that happens may still deliver,
   so the gap has to be the one before the question. */
CEventServer *gap_server = NULL;
unsigned gap_event = 0;
std::string gap_move_to;   // empty: unregister
std::atomic<bool> gap_taken(false);
std::atomic<size_t> gap_waiting_before(0);
std::atomic<size_t> gap_waiting_after(0);

void changeInTheGap(const char *)
{
	if (gap_taken)
		return;
	gap_waiting_before = gap_server->pendingEvents();
	if (gap_move_to.empty())
		gap_server->unRegisterEvent2(gap_event, 1);
	else
		gap_server->registerEvent2(gap_event, 1, gap_move_to);
	gap_waiting_after = gap_server->pendingEvents();
	gap_taken = true;
}

// Puts the hook in and takes it out again however the test ends. Declared
// before the server, so it goes after it: the server's destructor has
// stopped the outbox thread by then, and nothing can call the hook again.
struct GapHook
{
	GapHook() { CEventServer::outboxProbeForTest = changeInTheGap; }
	~GapHook()
	{
		CEventServer::outboxProbeForTest = NULL;
		gap_server = NULL;
	}
};

bool waitForGap(int timeout_ms)
{
	const long long end = nowMillis() + timeout_ms;
	while (!gap_taken && nowMillis() < end)
		usleep(5 * 1000);
	return gap_taken;
}

} // namespace

TEST_CASE("an event waiting for a client that unregistered is not delivered", "[eventserver]")
{
	/* The outbox kept the socket an event was for and nothing of who had
	   asked for it, so a client that had said it wanted no more of these
	   still got the ones waiting for it as soon as it took connections
	   again, and they held their place in the outbox until then. */
	BusyClient client(46);
	REQUIRE(client.fd >= 0);
	std::vector<int> held = fillBacklog(client.path);
	REQUIRE_FALSE(held.empty());

	GapHook hook;
	CEventServer server;
	server.registerEvent2(46, 1, client.path);
	gap_server = &server;
	gap_event = 46;
	gap_move_to.clear();
	gap_taken = false;
	server.sendEvent(46, CEventServer::INITID_TIMERD, "stale", 5);
	REQUIRE(waitForGap(10000));
	CHECK(gap_waiting_before == 1);
	CHECK(gap_waiting_after == 0);

	letGo(held);
	const std::vector<std::string> got = client.take(1, 1000);
	CHECK(got.empty());
	CHECK(server.pendingEvents() == 0);
}

TEST_CASE("an event waiting for a client that moved is not delivered to the socket it left", "[eventserver]")
{
	/* The same client registered again under another socket. What waited
	   for the old one went there all the same, to whatever listens there
	   now. */
	BusyClient old_socket(47);
	BusyClient new_socket(48);
	REQUIRE(old_socket.fd >= 0);
	REQUIRE(new_socket.fd >= 0);
	std::vector<int> held = fillBacklog(old_socket.path);
	REQUIRE_FALSE(held.empty());

	GapHook hook;
	CEventServer server;
	server.registerEvent2(47, 1, old_socket.path);
	gap_server = &server;
	gap_event = 47;
	gap_move_to = new_socket.path;
	gap_taken = false;
	server.sendEvent(47, CEventServer::INITID_TIMERD, "stale", 5);
	REQUIRE(waitForGap(10000));
	CHECK(gap_waiting_before == 1);
	CHECK(gap_waiting_after == 0);

	letGo(held);
	const std::vector<std::string> left = old_socket.take(1, 1000);
	CHECK(left.empty());

	server.sendEvent(47, CEventServer::INITID_TIMERD, "fresh", 5);
	const std::vector<std::string> got = new_socket.take(1, 10000);
	REQUIRE(got.size() == 1);
	CHECK(got[0] == "fresh");
}

TEST_CASE("registering again at the same socket keeps what waits for it", "[eventserver]")
{
	BusyClient client(49);
	REQUIRE(client.fd >= 0);
	std::vector<int> held = fillBacklog(client.path);
	REQUIRE_FALSE(held.empty());

	CEventServer server;
	server.registerEvent2(49, 1, client.path);
	server.sendEvent(49, CEventServer::INITID_TIMERD, "kept", 4);
	REQUIRE(server.pendingEvents() == 1);

	server.registerEvent2(49, 1, client.path);
	letGo(held);

	const std::vector<std::string> got = client.take(1, 10000);
	REQUIRE(got.size() == 1);
	CHECK(got[0] == "kept");
}

namespace {

// The per client send, which answers every time and keeps nothing back.
struct DirectServer : public CEventServer
{
	bool sendTo(const char *udsName)
	{
		eventClient c = eventClient();
		snprintf(c.udsName, sizeof(c.udsName), "%s", udsName);
		return sendEvent2Client(52, CEventServer::INITID_TIMERD, &c, "x", 1);
	}
};

struct DropRun
{
	DirectServer *server;
	int refused;
};

void *dropMany(void *arg)
{
	DropRun *run = (DropRun *) arg;
	for (int i = 0; i < 200; i++)
		if (!run->server->sendTo("/tmp/eventserver-outbox-gone.sock"))
			run->refused++;
	return NULL;
}

} // namespace

TEST_CASE("two threads that drop events at once share the drop count safely", "[eventserver][race]")
{
	/* Every sending thread writes the table that counts drops per client,
	   here two of them the same client's count at once. A plain run cannot
	   tell a guarded table from an unguarded one; this is the case a
	   ThreadSanitizer run of the suite looks at. */
	unlink("/tmp/eventserver-outbox-gone.sock");
	DirectServer server;

	DropRun a = { &server, 0 };
	DropRun b = { &server, 0 };
	pthread_t ta, tb;
	REQUIRE(pthread_create(&ta, NULL, dropMany, &a) == 0);
	REQUIRE(pthread_create(&tb, NULL, dropMany, &b) == 0);
	pthread_join(ta, NULL);
	pthread_join(tb, NULL);

	// a send to a client that is not there is never answered as sent
	CHECK(a.refused == 200);
	CHECK(b.refused == 200);
}

namespace {

// The server's end of a connection on which the client sent the first `sent`
// bytes of a request and then closed its own.
int requestOf(const void *msg, size_t sent)
{
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
		return -1;
	const ssize_t n = write(sv[0], msg, sent);
	close(sv[0]);
	if (n != (ssize_t) sent)
	{
		close(sv[1]);
		return -1;
	}
	return sv[1];
}

CEventServer::commandRegisterEvent registration(unsigned int eventID, unsigned int clientID, const std::string &path)
{
	CEventServer::commandRegisterEvent msg;
	memset(&msg, 0, sizeof(msg));
	msg.eventID = eventID;
	msg.clientID = clientID;
	snprintf(msg.udsName, sizeof(msg.udsName), "%s", path.c_str());
	return msg;
}

} // namespace

TEST_CASE("a register request that arrives whole registers its client", "[eventserver]")
{
	BusyClient client(52);
	REQUIRE(client.fd >= 0);
	CEventServer server;
	const CEventServer::commandRegisterEvent msg = registration(52, 1, client.path);
	const int fd = requestOf(&msg, sizeof(msg));
	REQUIRE(fd >= 0);
	server.registerEvent(fd);
	close(fd);

	server.sendEvent(52, CEventServer::INITID_TIMERD, "whole", 5);
	const std::vector<std::string> got = client.take(1, 10000);
	REQUIRE(got.size() == 1);
	CHECK(got[0] == "whole");
}

TEST_CASE("a register request that ends early registers nothing", "[eventserver]")
{
	/* A request that breaks off after the socket name registers nothing,
	   though the name it carries is whole. */
	BusyClient client(53);
	REQUIRE(client.fd >= 0);
	CEventServer server;
	const CEventServer::commandRegisterEvent msg = registration(53, 1, client.path);
	REQUIRE(client.path.size() + 1 < sizeof(msg.udsName) - 4);
	const int fd = requestOf(&msg, sizeof(msg) - 4);
	REQUIRE(fd >= 0);
	server.registerEvent(fd);
	close(fd);

	server.sendEvent(53, CEventServer::INITID_TIMERD, "none", 4);
	CHECK(client.take(1, 300).empty());
}

TEST_CASE("an unregister request that arrives whole removes the registration", "[eventserver]")
{
	BusyClient client(54);
	REQUIRE(client.fd >= 0);
	CEventServer server;
	server.registerEvent2(54, 1, client.path);
	CEventServer::commandUnRegisterEvent msg;
	msg.eventID = 54;
	msg.clientID = 1;
	const int fd = requestOf(&msg, sizeof(msg));
	REQUIRE(fd >= 0);
	server.unRegisterEvent(fd);
	close(fd);

	server.sendEvent(54, CEventServer::INITID_TIMERD, "gone", 4);
	CHECK(client.take(1, 300).empty());
}

TEST_CASE("an unregister request that ends early leaves the registration", "[eventserver]")
{
	BusyClient client(55);
	REQUIRE(client.fd >= 0);
	CEventServer server;
	server.registerEvent2(55, 1, client.path);
	CEventServer::commandUnRegisterEvent msg;
	msg.eventID = 55;
	msg.clientID = 1;
	const int fd = requestOf(&msg, sizeof(msg.eventID));
	REQUIRE(fd >= 0);
	server.unRegisterEvent(fd);
	close(fd);

	server.sendEvent(55, CEventServer::INITID_TIMERD, "kept", 4);
	const std::vector<std::string> got = client.take(1, 10000);
	REQUIRE(got.size() == 1);
	CHECK(got[0] == "kept");
}
