/*
 * test_satipfind.cpp - the SAT>IP servers in the home network
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP client setup, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The cases read descriptions, among them the one the server of a box sends,
 * and search the loopback interface, on which a few made servers answer from
 * addresses of their own.
 */

#include "support/catch.hpp"

#include <driver/satip/satipask.h>
#include <driver/satip/satipdesc.h>
#include <driver/satip/satipfind.h>
#include <driver/satip/satiprtp.h>
#include <driver/satip/satipssdp.h>

#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace satip;

namespace
{

struct in_addr ip(const char *text)
{
	struct in_addr a;
	REQUIRE(inet_pton(AF_INET, text, &a) == 1);
	return a;
}

Device device(const std::string &name, const std::string &uuid, unsigned tuners)
{
	Device d;
	d.friendly_name = name;
	d.model = "Box";
	d.uuid = uuid;
	d.tuners = tuners;
	return d;
}

std::string answerWith(const std::string &xml, const std::string &headers = "")
{
	return "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\n" + headers + "\r\n" + xml;
}

std::string xmlOf(const std::string &inside)
{
	return "<?xml version=\"1.0\"?>\n<root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device>" + inside + "</device></root>";
}

/* A server that answers a search at one address and gives out its
   description there. */
struct Made
{
	std::string address;
	std::string answer;    // to a request for the description; "" keeps silent
	int         times;     // it answers a search
	std::string location;  // "": its own

	Made(const std::string &a, const std::string &text) : address(a), answer(text), times(1) {}
};

class Net
{
	public:
		explicit Net(const std::vector<Made> &m) : made(m), stop(false), asked(0), taken(0), search_fd(-1), port_nr(0)
		{
			search_fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
			struct sockaddr_in a = at("0.0.0.0", 0);
			socklen_t len = sizeof(a);
			REQUIRE(bind(search_fd, (struct sockaddr *) &a, sizeof(a)) == 0);
			struct ip_mreq group;
			group.imr_multiaddr = ip(kSsdpGroup);
			group.imr_interface = ip("127.0.0.1");
			REQUIRE(setsockopt(search_fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof(group)) == 0);
			REQUIRE(getsockname(search_fd, (struct sockaddr *) &a, &len) == 0);
			port_nr = ntohs(a.sin_port);
			for (size_t i = 0; i < made.size(); ++i) {
				struct sockaddr_in me = at(made[i].address, 0);
				const int tcp = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
				REQUIRE(bind(tcp, (struct sockaddr *) &me, sizeof(me)) == 0);
				REQUIRE(listen(tcp, 4) == 0);
				len = sizeof(me);
				REQUIRE(getsockname(tcp, (struct sockaddr *) &me, &len) == 0);
				listen_fds.push_back(tcp);
				ports.push_back(ntohs(me.sin_port));
			}
			serves = std::thread([this]() { run(); });
		}

		~Net()
		{
			stop = true;
			serves.join();
			close(search_fd);
			for (size_t i = 0; i < listen_fds.size(); ++i)
				close(listen_fds[i]);
			for (size_t i = 0; i < open_fds.size(); ++i)
				close(open_fds[i]);
		}

		FindConfig config() const
		{
			FindConfig c;
			c.collect_ms = 200;
			c.fetch_ms = 150;
			c.whole_ms = 2000;
			c.loopback = true;
			c.search_port = port_nr;
			return c;
		}

		// The requests for a description.
		int requests() const { return asked; }
		// The connections, also those without a request.
		int connections() const { return taken; }

	private:
		static struct sockaddr_in at(const std::string &address, int port)
		{
			struct sockaddr_in a;
			memset(&a, 0, sizeof(a));
			a.sin_family = AF_INET;
			a.sin_port = htons((uint16_t) port);
			inet_pton(AF_INET, address.c_str(), &a.sin_addr);
			return a;
		}

		void search()
		{
			char buf[2000];
			struct sockaddr_in from;
			socklen_t len = sizeof(from);
			const ssize_t n = recvfrom(search_fd, buf, sizeof(buf), 0, (struct sockaddr *) &from, &len);
			SsdpIn in;
			if (n <= 0 || !readSsdp(buf, n, in) || !in.discover)
				return;
			for (size_t i = 0; i < made.size(); ++i) {
				Identity id;
				id.uuid = "one-of-" + made[i].address;
				const std::string own = "http://" + made[i].address + ":" + std::to_string(ports[i]) + "/desc.xml";
				const std::string text = searchAnswer(id, SsdpType, made[i].location.empty() ? own : made[i].location, httpDate(0));
				const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
				struct sockaddr_in me = at(made[i].address, 0);
				if (bind(fd, (struct sockaddr *) &me, sizeof(me)) == 0)
					for (int t = 0; t < made[i].times; ++t)
						(void) !sendto(fd, text.data(), text.size(), 0, (struct sockaddr *) &from, len);
				close(fd);
			}
		}

		void describe(size_t i)
		{
			const int fd = accept4(listen_fds[i], NULL, NULL, SOCK_CLOEXEC);
			char buf[2000];
			struct pollfd p = { fd, POLLIN, 0 };
			if (fd < 0)
				return;
			taken++;
			if (poll(&p, 1, 100) == 1 && recv(fd, buf, sizeof(buf), 0) > 0)
				asked++;
			if (made[i].answer.empty()) {
				open_fds.push_back(fd);
				return;
			}
			(void) !send(fd, made[i].answer.data(), made[i].answer.size(), MSG_NOSIGNAL);
			close(fd);
		}

		void run()
		{
			while (!stop) {
				std::vector<struct pollfd> p;
				struct pollfd s = { search_fd, POLLIN, 0 };
				p.push_back(s);
				for (size_t i = 0; i < listen_fds.size(); ++i) {
					struct pollfd l = { listen_fds[i], POLLIN, 0 };
					p.push_back(l);
				}
				if (poll(&p[0], p.size(), 5) <= 0)
					continue;
				if (p[0].revents)
					search();
				for (size_t i = 0; i < listen_fds.size(); ++i)
					if (p[i + 1].revents)
						describe(i);
			}
		}

		std::vector<Made> made;
		std::atomic<bool> stop;
		std::atomic<int>  asked;
		std::atomic<int>  taken;
		int               search_fd;
		int               port_nr;
		std::vector<int>  listen_fds, ports, open_fds;
		std::thread       serves;
};

// The description of a box, as its own server sends it.
std::string boxAnswer(const std::string &name, const std::string &uuid, unsigned tuners = 2)
{
	return httpAnswer(200, "text/xml", description(device(name, uuid, tuners), 1), 554);
}

} // namespace

TEST_CASE("satipfind: a description is fetched only from who answered", "[driver][satipfind]")
{
	const struct in_addr from = ip("192.168.7.20");
	int port = 0;
	std::string path;
	REQUIRE(readLocation("http://192.168.7.20:8875/desc.xml", from, port, path));
	CHECK(port == 8875);
	CHECK(path == "/desc.xml");
	REQUIRE(readLocation("HTTP://192.168.7.20", from, port, path));
	CHECK(port == 80);
	CHECK(path == "/");
	REQUIRE(readLocation("http://192.168.7.20/a/b?c=d", from, port, path));
	CHECK(port == 80);
	CHECK(path == "/a/b?c=d");

	const char *const bad[] = {
		"", "http://", "https://192.168.7.20/desc.xml", "http://192.168.7.21/desc.xml", "http://some.host/desc.xml",
		"http://192.168.7.20:0/d", "http://192.168.7.20:65536/d", "http://192.168.7.20:/d", "http://192.168.7.20:80a/d",
		"http://192.168.7.20:-1/d", "http://a@192.168.7.20/d", "http://192.168.7.20/a b", "http://192.168.7.20/a\r\nX: y",
		"http://192.168.7.20/\xc3\xa4", "http://192.168.7.20?d", "http://192.168.7.2",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
		INFO(bad[i]);
		CHECK_FALSE(readLocation(bad[i], from, port, path));
	}
	CHECK_FALSE(readLocation("http://192.168.7.20/" + std::string(2000, 'x'), from, port, path));
}

TEST_CASE("satipfind: the description of a box is read back", "[driver][satipfind]")
{
	const char uuid[] = "50c958a8-e839-4b96-b7ae-8f9d989e136c";
	Found f;
	REQUIRE(readDescription(httpAnswer(200, "text/xml", description(device("Neutrino <A> & \"B\"", uuid, 3), 1), 8554), f));
	CHECK(f.name == "Neutrino <A> & \"B\"");
	CHECK(f.uuid == uuid);
	CHECK(f.tuners == 3);
	CHECK(f.port == 8554);
	REQUIRE(readDescription(httpAnswer(200, "text/xml", description(device("x", uuid, 1), 1), 0), f));
	CHECK(f.port == 554);
}

TEST_CASE("satipfind: the descriptions of other servers", "[driver][satipfind]")
{
	const std::string cap = "<satip:X_SATIPCAP xmlns:satip=\"urn:ses-com:satip\">";
	struct Case
	{
		const char *cap;  // NULL: the element is not there
		int tuners;       // 0: not offered
	} cases[] = {
		{ NULL, 1 }, { "DVBS2-4,DVBT-2", 4 }, { "DVBT-2, DVBS2-8", 8 }, { " DVBS2-1 ", 1 }, { "DVBC-2", 0 },
		{ "DVBS2-0", 0 }, { "DVBS2-", 0 }, { "DVBS2-x", 0 }, { "", 0 }, { "XDVBS2-4", 0 }, { "DVBS2-99999999999", 0 },
		// one for each card
		{ "DVBS2-2,DVBS2-4", 6 }, { "DVBS2-0,DVBT-2,DVBS2-1", 1 },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		INFO("case " << i);
		std::string in = "<friendlyName>S</friendlyName><UDN>uuid:u</UDN>";
		if (cases[i].cap)
			in += cap + cases[i].cap + "</satip:X_SATIPCAP>";
		Found f;
		CHECK(readDescription(answerWith(xmlOf(in)), f) == (cases[i].tuners > 0));
		if (cases[i].tuners > 0)
			CHECK(f.tuners == cases[i].tuners);
	}

	Found f;
	const std::string s2 = cap + "DVBS2-2</satip:X_SATIPCAP>";
	REQUIRE(readDescription(answerWith(xmlOf("<!-- <friendlyName>no</friendlyName> --><friendlyName a=\"1>2\" >  T&#246;ne &#x263a;\n</friendlyName >"
						 "<deviceList><device><friendlyName>inner</friendlyName></device></deviceList>" + s2)), f));
	CHECK(f.name == "T\xc3\xb6ne \xe2\x98\xba");
	CHECK(f.uuid == "");
	CHECK(f.tuners == 2);
	REQUIRE(readDescription(answerWith(xmlOf("<friendlyName><![CDATA[A & B]]></friendlyName><friendlyName/>" + s2)), f));
	CHECK(f.name == "A & B");
	REQUIRE(readDescription(answerWith(xmlOf("<friendlyName>a&bogus;b&#0;\x01" "c\xff</friendlyName><UDN>u</UDN>" + s2)), f));
	CHECK(f.name == "a&bogus;bc");
	CHECK(f.uuid == "u");

	// A long name ends before the character that has no room.
	REQUIRE(readDescription(answerWith(xmlOf("<friendlyName>" + std::string(62, 'x') + "\xc3\xb6y</friendlyName>" + s2)), f));
	CHECK(f.name == std::string(62, 'x'));

	const char *const ports[] = { "0", "65536", "-1", "x", "554x", "" };
	for (size_t i = 0; i < sizeof(ports) / sizeof(ports[0]); ++i) {
		INFO("port " << ports[i]);
		REQUIRE(readDescription(answerWith(xmlOf(s2), std::string("X-SATIP-RTSP-Port: ") + ports[i] + "\r\n"), f));
		CHECK(f.port == 554);
	}
	REQUIRE(readDescription(answerWith(xmlOf(s2), "x-satip-rtsp-port:  8554 \r\n"), f));
	CHECK(f.port == 8554);
}

TEST_CASE("satipfind: what is no description", "[driver][satipfind]")
{
	const std::string xml = xmlOf("<friendlyName>S</friendlyName>");
	std::vector<std::string> bad;
	bad.push_back("");
	bad.push_back(xml);
	bad.push_back("HTTP/1.1 200 OK\r\nX: y\r\n");
	bad.push_back("HTTP/1.1 404 Not Found\r\n\r\n" + xml);
	bad.push_back("HTTP/1.1 2000 OK\r\n\r\n" + xml);
	bad.push_back("RTSP/1.0 200 OK\r\n\r\n" + xml);
	bad.push_back(answerWith("<html><body>Login</body></html>"));
	bad.push_back(answerWith(""));
	bad.push_back(answerWith(xml, "X: " + std::string(5000, 'x') + "\r\n"));
	bad.push_back(answerWith(xml + std::string(70000, ' ')));
	for (size_t i = 0; i < bad.size(); ++i) {
		INFO("answer " << i);
		Found f;
		CHECK_FALSE(readDescription(bad[i], f));
	}
	// Cut off anywhere it is read without a fault, whatever comes out.
	const std::string whole = answerWith(xmlOf("<friendlyName a=\"b\">x&amp;y</friendlyName><![CDATA[z]]><!-- c -->"));
	for (size_t n = 0; n < whole.size(); ++n) {
		Found f;
		readDescription(whole.substr(0, n), f);
	}
}

TEST_CASE("satipfind: a search lists each server once, with what it says of itself", "[driver][satipfind]")
{
	std::vector<Made> m;
	m.push_back(Made("127.0.0.11", boxAnswer("One", "u1", 1)));
	m.push_back(Made("127.0.0.12", boxAnswer("Two", "u2", 4)));
	m[1].times = 3;
	m.push_back(Made("127.0.0.13", httpAnswer(404, "", "", 0)));
	m.push_back(Made("127.0.0.14", boxAnswer("Four", "u4")));
	m[3].location = "http://127.0.0.11:80/desc.xml"; // someone else's
	m.push_back(Made("127.0.0.15", boxAnswer("Two again", "u2")));
	Net net(m);

	std::vector<Found> found;
	REQUIRE(find(found, -1, net.config()));
	REQUIRE(found.size() == 2);
	CHECK(found[0].name == "One");
	CHECK(found[0].address == "127.0.0.11");
	CHECK(found[0].uuid == "u1");
	CHECK(found[0].port == 554);
	CHECK(found[0].tuners == 1);
	CHECK(found[1].name == "Two");
	CHECK(found[1].address == "127.0.0.12");
	CHECK(found[1].tuners == 4);
	CHECK(net.requests() == 4);
}

TEST_CASE("satipfind: a server that keeps silent costs its time and no more", "[driver][satipfind]")
{
	std::vector<Made> m;
	m.push_back(Made("127.0.0.11", ""));
	m.push_back(Made("127.0.0.12", ""));
	m.push_back(Made("127.0.0.13", boxAnswer("Three", "u3")));
	Net net(m);
	std::vector<Found> found;
	const int64_t t = monoMs();
	REQUIRE(find(found, -1, net.config()));
	const int64_t took = monoMs() - t;
	REQUIRE(found.size() == 1);
	CHECK(found[0].name == "Three");
	CHECK(took >= 500);
	CHECK(took < 1000);

	/* And all of them together no more than the whole time. Those whose turn
	   comes after it are left alone. */
	FindConfig c = net.config();
	c.fetch_ms = 5000;
	c.whole_ms = 400;
	const int before = net.connections();
	const int64_t t2 = monoMs();
	REQUIRE(find(found, -1, c));
	CHECK(found.empty());
	CHECK(monoMs() - t2 < 800);
	usleep(200 * 1000);
	CHECK(net.connections() == before + 1);
}

TEST_CASE("satipfind: of many servers the first ones are taken", "[driver][satipfind]")
{
	std::vector<Made> m;
	for (int i = 0; i < 17; ++i)
		m.push_back(Made("127.0.0." + std::to_string(20 + i), boxAnswer("S" + std::to_string(i), "u" + std::to_string(i))));
	Net net(m);
	std::vector<Found> found;
	REQUIRE(find(found, -1, net.config()));
	CHECK(found.size() == kMaxFound);
	CHECK(net.requests() == (int) kMaxFound);
}

TEST_CASE("satipfind: a search can be ended at any time", "[driver][satipfind]")
{
	std::vector<Made> m(1, Made("127.0.0.11", ""));
	Net net(m);
	int wake[2];
	REQUIRE(pipe2(wake, O_CLOEXEC) == 0);
	FindConfig c = net.config();
	std::vector<Found> found;

	// Amid the wait for answers, and amid the wait for a description.
	const int collect[] = { 5000, 100 };
	for (int i = 0; i < 2; ++i) {
		c.collect_ms = collect[i];
		c.fetch_ms = 5000;
		c.whole_ms = 20000;
		std::thread ends([&]() {
			usleep(250 * 1000);
			(void) !write(wake[1], "", 1);
		});
		const int64_t t = monoMs();
		CHECK_FALSE(find(found, wake[0], c));
		CHECK(monoMs() - t < 1000);
		ends.join();
		char b;
		REQUIRE(read(wake[0], &b, 1) == 1);
	}
	close(wake[0]);
	close(wake[1]);
}

TEST_CASE("satipfind: a search on a thread of its own", "[driver][satipfind]")
{
	std::vector<Made> m(1, Made("127.0.0.11", boxAnswer("One", "u1")));
	Net net(m);
	std::vector<Found> found(1);
	{
		Search s;
		REQUIRE(s.start(net.config()));
		CHECK_FALSE(s.start(net.config()));
		CHECK_FALSE(s.done());
		for (int i = 0; i < 200 && !s.done(); ++i)
			usleep(10 * 1000);
		REQUIRE(s.done());
		REQUIRE(s.finish(found));
		REQUIRE(found.size() == 1);
		CHECK(found[0].name == "One");
		CHECK_FALSE(s.finish(found));
		CHECK(found.empty());
	}

	// Ended by its caller, or with it.
	FindConfig c = net.config();
	c.collect_ms = 10000;
	c.whole_ms = 20000;
	for (int i = 0; i < 2; ++i) {
		const int64_t t = monoMs();
		{
			Search s;
			REQUIRE(s.start(c));
			usleep(50 * 1000);
			found.resize(1);
			if (i == 0) {
				CHECK_FALSE(s.finish(found));
				CHECK(found.empty());
			}
		}
		CHECK(monoMs() - t < 1000);
	}

	Search never;
	CHECK_FALSE(never.finish(found));
}
