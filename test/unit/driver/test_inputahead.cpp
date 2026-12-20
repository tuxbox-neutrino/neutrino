/*
 * test_inputahead.cpp - what the input loop tells of the input that waits
 *
 * Copyright (C) 2026 Tuxbox-Project (looks ahead at the input, tests)
 *
 * License: GPL-2.0-or-later
 *
 * A caller that is about to show something whose keys have to be meant for
 * it asks the loop beforehand whether anything waits to be read, and once
 * it is drawn whether a key came in meanwhile. The loop's own node is a
 * pipe here, written to as a sender of keys writes to it.
 */

#include "support/catch.hpp"
#include "support/rcfixture.h"

#include <driver/rcinput.h>
#include <eventserver.h>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <linux/input.h>

#include <cstring>
#include <string>

namespace
{

/* The node the loop is shipped with. The loop keeps the pointer it is given
   and no copy of the text, so the text is held for as long as the program
   runs. */
const char *shippedLoopNode()
{
	static const std::string held = injectedKeyNodes().back();
	return held.c_str();
}

/* The loop's own node as a pipe of this case, and the end keys are written
   to. The loop holds its end open for as long as it lives, so this one is
   opened once the loop is there. */
struct LoopPipe
{
	std::string path;
	int fd;

	LoopPipe() : path(std::string("/tmp/inputahead-loop.") + std::to_string(getpid())), fd(-1)
	{
		// Read before the node moves.
		REQUIRE_FALSE(std::string(shippedLoopNode()).empty());
		unlink(path.c_str());
		REQUIRE(mkfifo(path.c_str(), 0600) == 0);
		setInjectedKeyNodeForTest(path.c_str());
	}

	~LoopPipe()
	{
		if (fd >= 0)
			close(fd);
		setInjectedKeyNodeForTest(shippedLoopNode());
		unlink(path.c_str());
	}

	void put(unsigned short type, unsigned short code, int value)
	{
		if (fd < 0)
			fd = open(path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
		REQUIRE(fd >= 0);
		struct input_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.type = type;
		ev.code = code;
		ev.value = value;
		REQUIRE(write(fd, &ev, sizeof(ev)) == (ssize_t) sizeof(ev));
	}

	// What a node hands out between keys, n times.
	void putOthers(unsigned n)
	{
		for (unsigned i = 0; i < n; ++i)
			put(EV_SYN, SYN_REPORT, 0);
	}

	private:
		LoopPipe(const LoopPipe &);
		LoopPipe &operator=(const LoopPipe &);
};

// An event without a body, as a sender leaves it at the event socket.
void sendEvent(unsigned eventID, unsigned initiatorID)
{
	const int s = socket(AF_UNIX, SOCK_STREAM, 0);
	REQUIRE(s >= 0);
	struct sockaddr_un a;
	memset(&a, 0, sizeof(a));
	a.sun_family = AF_UNIX;
	strncpy(a.sun_path, currentEventSocketPath(), sizeof(a.sun_path) - 1);
	REQUIRE(connect(s, (struct sockaddr *) &a, sizeof(a)) == 0);
	CEventServer::eventHead head;
	head.eventID = eventID;
	head.initiatorID = initiatorID;
	head.dataSize = 0;
	REQUIRE(write(s, &head, sizeof(head)) == (ssize_t) sizeof(head));
	close(s);
}

neutrino_msg_t next(CRCInput &rc, int wait_ms)
{
	neutrino_msg_t msg = 0;
	neutrino_msg_data_t data = 0;
	rc.getMsg_ms(&msg, &data, wait_ms);
	return msg;
}

} // namespace

/* The loop keeps the pointer it is given for its node. First of the cases
   here, with the node as the cases before left it. */
TEST_CASE("a case that moved the node of the loop leaves the shipped one behind", "[rcinput][ahead]")
{
	const std::string before = injectedKeyNodes().back();
	{
		LoopPipe loop;
		REQUIRE(injectedKeyNodes().back() == loop.path);
	}
	// Takes the memory a text of that length gave back last.
	const std::string taken(before.size(), 'x');
	REQUIRE(injectedKeyNodes().back() == before);
}

TEST_CASE("a key that was sent moves the mark of the keys, another message does not", "[rcinput][ahead]")
{
	requireFreeEventSocket();
	LoopPipe loop;
	CRCInput rc;

	const unsigned int mark = rc.keyMark();
	REQUIRE_FALSE(rc.inputPending());
	REQUIRE_FALSE(rc.keysSince(mark));

	// Any message that waits is input that waits, and only a key is a key.
	REQUIRE(rc.postMsg(NeutrinoMessages::SHOW_INFOBAR, 0));
	REQUIRE(rc.keyMark() == mark);
	REQUIRE(rc.inputPending());
	REQUIRE_FALSE(rc.keysSince(mark));

	REQUIRE(rc.postMsg(CRCInput::RC_ok, 0));
	REQUIRE(rc.keyMark() != mark);
	REQUIRE(rc.keysSince(mark));

	// Read by now, the key came in since that mark all the same.
	REQUIRE(next(rc, 0) == NeutrinoMessages::SHOW_INFOBAR);
	REQUIRE(next(rc, 0) == CRCInput::RC_ok);
	REQUIRE_FALSE(rc.inputPending());
	REQUIRE(rc.keysSince(mark));
	REQUIRE_FALSE(rc.keysSince(rc.keyMark()));
}

TEST_CASE("a key the queue had no room for counts as one that came", "[rcinput][ahead]")
{
	requireFreeEventSocket();
	LoopPipe loop;
	CRCInput rc;

	REQUIRE(fillQueue(rc, false) > 0);
	const unsigned int mark = rc.keyMark();
	REQUIRE_FALSE(rc.postMsg(CRCInput::RC_ok, 0, false));
	REQUIRE(rc.keysSince(mark));
	// Not so a message that is no key.
	const unsigned int then = rc.keyMark();
	REQUIRE_FALSE(rc.postMsg(NeutrinoMessages::SHOW_INFOBAR, 0, false));
	REQUIRE_FALSE(rc.keysSince(then));
}

TEST_CASE("a key that waits at a node is input that waits and a key that came", "[rcinput][ahead]")
{
	requireFreeEventSocket();
	LoopPipe loop;
	CRCInput rc;

	const unsigned int mark = rc.keyMark();
	loop.put(EV_KEY, KEY_OK, 1);
	loop.put(EV_SYN, SYN_REPORT, 0);
	REQUIRE(rc.inputPending());
	REQUIRE(rc.keysSince(mark));
	REQUIRE(rc.keyMark() == mark);

	REQUIRE(next(rc, 500) == CRCInput::RC_ok);
	REQUIRE_FALSE(rc.inputPending());
	REQUIRE_FALSE(rc.keysSince(mark));
}

TEST_CASE("a look at a node that stops at its bound counts as input", "[rcinput][ahead]")
{
	requireFreeEventSocket();
	LoopPipe loop;
	CRCInput rc;

	// More than one look reads, none of it a key: the first look cannot tell.
	loop.putOthers(300);
	REQUIRE(rc.inputPending());
	REQUIRE_FALSE(rc.inputPending());

	const unsigned int mark = rc.keyMark();
	loop.putOthers(300);
	REQUIRE(rc.keysSince(mark));
	REQUIRE_FALSE(rc.keysSince(mark));

	// A key behind what one look reads.
	loop.putOthers(256);
	loop.put(EV_KEY, KEY_OK, 1);
	REQUIRE(rc.inputPending());
	REQUIRE(rc.keyPending());
	REQUIRE(next(rc, 500) == CRCInput::RC_ok);
	REQUIRE_FALSE(rc.inputPending());

	// Whether a key waits is told as before: none within what one look reads.
	loop.putOthers(256);
	loop.put(EV_KEY, KEY_OK, 1);
	REQUIRE_FALSE(rc.keyPending());
	REQUIRE(rc.keyPending());
}

TEST_CASE("what waits at the event socket is input that waits and no key", "[rcinput][ahead]")
{
	requireFreeEventSocket();
	LoopPipe loop;
	CRCInput rc;

	const unsigned int mark = rc.keyMark();
	sendEvent(NeutrinoMessages::STANDBY_TOGGLE, CEventServer::INITID_HTTPD);
	REQUIRE(rc.inputPending());
	REQUIRE_FALSE(rc.keysSince(mark));

	REQUIRE(next(rc, 500) == NeutrinoMessages::STANDBY_TOGGLE);
	REQUIRE_FALSE(rc.inputPending());
}
