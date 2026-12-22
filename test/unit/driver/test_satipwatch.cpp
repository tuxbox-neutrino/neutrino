/*
 * test_satipwatch.cpp - whether the servers a box borrows tuners from answer
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup, tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <driver/satip/satiprtp.h>
#include <driver/satip/satipwatch.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace satip;
using fenetwork::NetState;

namespace
{

const char *const kOk = "RTSP/1.0 200 OK\r\nCSeq: 1\r\nPublic: OPTIONS, SETUP\r\n\r\n";

/* A server on the loopback interface that answers every connection the same
   way: with the pieces of an answer, a little apart, and then either by
   closing or by keeping the connection open. */
class Server
{
	public:
		explicit Server(const std::vector<std::string> &answer, bool keeps_open = false)
			: stay(keeps_open), stop(false), asked(0), pieces(answer), fd(-1), port_nr(0)
		{
			struct sockaddr_in a;
			socklen_t len = sizeof(a);
			memset(&a, 0, sizeof(a));
			a.sin_family = AF_INET;
			a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
			REQUIRE(fd >= 0);
			REQUIRE(bind(fd, (struct sockaddr *) &a, sizeof(a)) == 0);
			REQUIRE(listen(fd, 8) == 0);
			REQUIRE(getsockname(fd, (struct sockaddr *) &a, &len) == 0);
			port_nr = ntohs(a.sin_port);
			serves = std::thread([this]() { run(); });
		}

		~Server()
		{
			stop = true;
			serves.join();
			close(fd);
		}

		int port() const { return port_nr; }
		// The connections that sent a whole request.
		int questions() const { return asked; }
		std::string request() const
		{
			std::lock_guard<std::mutex> held(lock);
			return last;
		}
		// The answer from the next request on.
		void answerWith(const std::vector<std::string> &answer)
		{
			std::lock_guard<std::mutex> held(lock);
			pieces = answer;
		}

	private:
		bool readable(int s, int ms)
		{
			struct pollfd p = { s, POLLIN, 0 };
			return poll(&p, 1, ms) == 1;
		}

		void run()
		{
			while (!stop) {
				if (!readable(fd, 5))
					continue;
				const int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
				if (c < 0)
					continue;
				std::string got;
				char buf[512];
				while (!stop && got.find("\r\n\r\n") == std::string::npos) {
					if (!readable(c, 5))
						continue;
					const ssize_t n = recv(c, buf, sizeof(buf), 0);
					if (n <= 0)
						break;
					got.append(buf, n);
				}
				std::vector<std::string> answer;
				{
					std::lock_guard<std::mutex> held(lock);
					answer = pieces;
					if (got.find("\r\n\r\n") != std::string::npos) {
						last = got;
						asked++;
					}
				}
				for (size_t i = 0; i < answer.size() && !stop; ++i) {
					if (i)
						usleep(20 * 1000);
					if (send(c, answer[i].data(), answer[i].size(), MSG_NOSIGNAL) < 0)
						break;
				}
				while (stay && !stop && !(readable(c, 5) && recv(c, buf, sizeof(buf), 0) <= 0))
					;
				close(c);
			}
		}

		const bool               stay;
		std::atomic<bool>        stop;
		std::atomic<int>         asked;
		mutable std::mutex       lock;    // of the next two
		std::vector<std::string> pieces;
		std::string              last;
		int                      fd;
		int                      port_nr;
		std::thread              serves;
};

std::vector<std::string> one(const std::string &s)
{
	return std::vector<std::string>(1, s);
}

// Waits for what another thread does, at most ms.
template <class F> bool within(int ms, F f)
{
	const int64_t end = monoMs() + ms;
	while (!f()) {
		if (monoMs() >= end)
			return false;
		usleep(5 * 1000);
	}
	return true;
}

Watched watched(int port, const std::string &address = "127.0.0.1")
{
	Watched w;
	w.address = address;
	w.port = port;
	w.state = std::make_shared<NetState>();
	return w;
}

typedef std::vector<std::shared_ptr<NetState> > Tuners;

// What the driver says of the devices of the cases.
std::atomic<bool> away(false);

bool isAway(int)
{
	return away;
}

} // namespace

TEST_CASE("satipwatch: a server that answers OPTIONS is there", "[driver][satipwatch]")
{
	{
		Server s(one(kOk));
		CHECK(probe("127.0.0.1", s.port(), 1000));
		CHECK(s.questions() == 1);
		const std::string asked = s.request();
		CHECK(asked.find("OPTIONS rtsp://127.0.0.1:" + std::to_string(s.port()) + "/ RTSP/1.0\r\n") == 0);
		CHECK(asked.find("\r\nCSeq: 1\r\n") != std::string::npos);
	}
	{
		Server s(one(kOk), true);
		CHECK(probe("127.0.0.1", s.port(), 1000));
	}
	{
		std::vector<std::string> pieces;
		pieces.push_back("RTS");
		pieces.push_back("P/1.0 2");
		pieces.push_back("00 OK\r\nCSeq: 1\r");
		pieces.push_back("\n\r\n");
		Server s(pieces);
		CHECK(probe("127.0.0.1", s.port(), 1000));
	}
}

TEST_CASE("satipwatch: any other answer does not count", "[driver][satipwatch]")
{
	const char *const answers[] = {
		"RTSP/1.0 403 Forbidden\r\nCSeq: 1\r\n\r\n",
		"RTSP/1.0 2000 OK\r\nCSeq: 1\r\n\r\n",
		"HTTP/1.1 200 OK\r\n\r\n",
		"RTSP/1.0 20",
		"",
	};
	for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); ++i) {
		INFO("answer " << i);
		Server s(one(answers[i]));
		CHECK_FALSE(probe("127.0.0.1", s.port(), 1000));
	}
}

TEST_CASE("satipwatch: a question ends in its time", "[driver][satipwatch]")
{
	{
		// takes the connection and says nothing
		Server s(std::vector<std::string>(), true);
		const int64_t t = monoMs();
		CHECK_FALSE(probe("127.0.0.1", s.port(), 200));
		const int64_t took = monoMs() - t;
		CHECK(took >= 190);
		CHECK(took < 1000);
	}
	{
		// never comes to the end of its answer, which says that it is there
		std::vector<std::string> endless(1, "RTSP/1.0 200 OK\r\n");
		endless.insert(endless.end(), 500, "X-More: x\r\n");
		Server s(endless);
		const int64_t t = monoMs();
		CHECK(probe("127.0.0.1", s.port(), 300));
		const int64_t took = monoMs() - t;
		CHECK(took >= 290);
		CHECK(took < 1000);
	}
	{
		// Nor does this one, and more than 4 KiB of it are not read.
		Server s(one("RTSP/1.0 200 OK\r\nX-More: " + std::string(8000, 'x')), true);
		const int64_t t = monoMs();
		CHECK(probe("127.0.0.1", s.port(), 3000));
		CHECK(monoMs() - t < 1000);
	}
	{
		int port;
		{
			Server s(one(kOk));
			port = s.port();
		}
		const int64_t t = monoMs();
		CHECK_FALSE(probe("127.0.0.1", port, 1000));
		CHECK(monoMs() - t < 900);
	}
	CHECK_FALSE(probe("localhost", 554, 1000));
	CHECK_FALSE(probe("", 554, 1000));
	CHECK_FALSE(probe("127.0.0.1", 0, 1000));
	CHECK_FALSE(probe("127.0.0.1", 65536, 1000));
}

TEST_CASE("satipwatch: who is asked for goes before who is due", "[driver][satipwatch]")
{
	ProbePlan p(3);
	// All are due at first, in their order.
	CHECK(p.next(1000) == 0);
	p.asked(0, true, 1000);
	CHECK(p.next(1000) == 1);
	p.asked(1, false, 1000);
	p.want(0);
	p.want(1);
	p.want(0);
	CHECK(p.next(1000) == 0);
	p.asked(0, true, 2000);
	CHECK(p.next(2000) == 1);
	p.asked(1, false, 2000);
	CHECK(p.next(2000) == 2);
	p.asked(2, true, 2000);
	CHECK(p.next(2000) == -1);

	// One that did not answer comes sooner, and the one that waits longest first.
	CHECK(p.next(3999) == -1);
	CHECK(p.next(4000) == 1);
	p.asked(1, true, 25000);
	CHECK(p.next(31999) == -1);
	CHECK(p.next(60000) == 0);
	p.asked(0, true, 60000);
	CHECK(p.next(60000) == 2);
	p.asked(2, true, 60000);
	CHECK(p.next(60000) == 1);

	// One asked for that does not exist is no one.
	p.asked(1, true, 60000);
	p.want(3);
	CHECK(p.next(60000) == -1);
	ProbePlan none(0);
	CHECK(none.next(0) == -1);
}

TEST_CASE("satipwatch: a server is asked often while its silence is new", "[driver][satipwatch]")
{
	ProbePlan p(1);
	// Its first silence begins with the first question, as at the start of the box.
	int64_t now = 5000;
	int asked = 0;
	for (int64_t t = now; t < now + 60000; t += 100)
		if (p.next(t) == 0) {
			p.asked(0, false, t);
			asked++;
		}
	CHECK(asked == 30);
	// After a minute it is asked more rarely.
	CHECK(p.next(65000) == 0);
	p.asked(0, false, 65000);
	CHECK(p.next(74999) == -1);
	CHECK(p.next(75000) == 0);
	// A question a zap wants does not make the silence new.
	p.want(0);
	CHECK(p.next(70000) == 0);
	p.asked(0, false, 70000);
	CHECK(p.next(79999) == -1);
	CHECK(p.next(80000) == 0);
	// An answer does.
	p.asked(0, true, 80000);
	CHECK(p.next(109999) == -1);
	CHECK(p.next(110000) == 0);
	p.asked(0, false, 110000);
	CHECK(p.next(111999) == -1);
	CHECK(p.next(112000) == 0);
}

TEST_CASE("satipwatch: the thread tells the frontends which servers answer", "[driver][satipwatch]")
{
	Server there(one(kOk));
	int gone;
	{
		Server s(one(kOk));
		gone = s.port();
	}
	std::vector<Watched> w;
	w.push_back(watched(there.port()));
	w.push_back(watched(gone));
	w.push_back(watched(gone, "some.host"));
	w[0].state->reachable = false;

	sigset_t before, after;
	pthread_sigmask(SIG_SETMASK, NULL, &before);
	REQUIRE(startWatch(w, Tuners()));
	pthread_sigmask(SIG_SETMASK, NULL, &after);
	for (int s = 1; s < 32; ++s)
		CHECK(sigismember(&before, s) == sigismember(&after, s));

	CHECK_FALSE(startWatch(w, Tuners()));
	CHECK(within(2000, [&]() { return w[0].state->reachable && !w[1].state->reachable; }));
	CHECK(w[2].state->reachable);

	// Asked for, it is asked soon and not only when it is due.
	const int n = there.questions();
	there.answerWith(one("RTSP/1.0 503 Service Unavailable\r\n\r\n"));
	w[0].state->probe_wanted = true;
	CHECK(within(2000, [&]() { return !w[0].state->reachable; }));
	CHECK(there.questions() == n + 1);
	CHECK_FALSE(w[0].state->probe_wanted);
	stopWatch();
}

TEST_CASE("satipwatch: the thread ends amid a question, and starts again", "[driver][satipwatch]")
{
	stopWatch();
	CHECK_FALSE(startWatch(std::vector<Watched>(), Tuners()));
	CHECK_FALSE(startWatch(std::vector<Watched>(1, watched(554, "some.host")), Tuners()));

	Server mute(std::vector<std::string>(), true);
	std::vector<Watched> w(1, watched(mute.port()));
	REQUIRE(startWatch(w, Tuners()));
	CHECK(within(2000, [&]() { return mute.questions() == 1; }));
	const int64_t t = monoMs();
	stopWatch();
	CHECK(monoMs() - t < 500);
	// A question that was cut off says nothing about the server.
	CHECK(w[0].state->reachable);

	REQUIRE(startWatch(w, Tuners()));
	stopWatch();
	stopWatch();
}

// The thread that watches `w` closes the device of a tuner whose client has ended, and only that.
static void closesTheDevice(const std::vector<Watched> &w)
{
	int p[2];
	REQUIRE(pipe2(p, O_NONBLOCK | O_CLOEXEC) == 0);
	const auto isClosed = [&]() {
		char c;
		return read(p[0], &c, 1) == 0;
	};
	Tuners tuners;
	tuners.push_back(std::make_shared<NetState>(isAway));
	tuners.push_back(std::make_shared<NetState>(isAway));
	away = false;
	// The first is one that is not open.
	tuners[1]->device.opened(p[1]);
	REQUIRE(startWatch(w, tuners));
	usleep(100 * 1000);
	CHECK_FALSE(isClosed());
	away = true;
	CHECK(within(2500, isClosed));
	CHECK(within(100, [&]() { return tuners[1]->device.gone(); }));
	CHECK_FALSE(tuners[0]->device.gone());
	stopWatch();
	tuners[1]->device.close();
	close(p[0]);
}

TEST_CASE("satipwatch: the thread closes the frontend of a client that has ended", "[driver][satipwatch][netdevice]")
{
	SECTION("where no server can be asked") { closesTheDevice(std::vector<Watched>(1, watched(554, "some.host"))); }
	SECTION("beside a server that takes its time")
	{
		Server mute(std::vector<std::string>(), true);
		closesTheDevice(std::vector<Watched>(1, watched(mute.port())));
	}
}
