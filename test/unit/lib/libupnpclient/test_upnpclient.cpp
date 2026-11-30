/*
 * test_upnpclient.cpp - tests for the UPnP client the UPnP browser uses
 *
 * Copyright (C) 2026 NI-Team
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
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include "support/catch.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <errno.h>
#include <map>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

#include "libupnpclient/upnpclient.h"

namespace
{

const char kContentDirectory[] = "urn:schemas-upnp-org:service:ContentDirectory:1";

long long now_ms()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int bound_socket(int type, int &port)
{
	int fd = socket(AF_INET, type, 0);
	REQUIRE(fd >= 0);
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	REQUIRE(bind(fd, (struct sockaddr *) &addr, sizeof(addr)) == 0);
	socklen_t len = sizeof(addr);
	REQUIRE(getsockname(fd, (struct sockaddr *) &addr, &len) == 0);
	port = ntohs(addr.sin_port);
	return fd;
}

/* A port nobody listens on, for a connection that is refused at once. */
int closed_port()
{
	int port;
	close(bound_socket(SOCK_STREAM, port));
	return port;
}

/* A media server on loopback. What it does depends on the path asked for:
     /desc.xml   a complete device description
     /flaky.xml  the first request is closed unanswered, later ones as desc.xml
     /cut.xml    a Content-Length of 4000 and then 100 bytes and the end
     /slow.xml   the head, five seconds of silence, then the body
     /stall.xml  the head and then nothing until the server is stopped
     /open.xml   as desc.xml, but the connection stays open after it
     /ctl        a Browse answer
   Nothing in the threads asserts: an assertion throws, and nothing up there
   would catch it. */
class MediaServer
{
	public:
		MediaServer() : stop(false)
		{
			fd = bound_socket(SOCK_STREAM, port);
			REQUIRE(listen(fd, 16) == 0);
			acceptor = std::thread(&MediaServer::accept_loop, this);
		}

		~MediaServer()
		{
			stop = true;
			acceptor.join();
			for (size_t i = 0; i < handlers.size(); i++)
				handlers[i].join();
			close(fd);
		}

		std::string url(const std::string &path) const
		{
			char buf[64];
			snprintf(buf, sizeof(buf), "http://127.0.0.1:%d", port);
			return buf + path;
		}

		int hits(const std::string &path)
		{
			std::lock_guard<std::mutex> lock(mutex);
			return counts[path];
		}

	private:
		int fd;
		int port;
		std::atomic<bool> stop;
		std::thread acceptor;
		std::vector<std::thread> handlers;
		std::mutex mutex;
		std::map<std::string, int> counts;

		void accept_loop()
		{
			while (!stop)
			{
				struct pollfd p = { fd, POLLIN, 0 };
				if (poll(&p, 1, 50) <= 0)
					continue;
				int conn = accept(fd, NULL, NULL);
				if (conn >= 0)
					handlers.push_back(std::thread(&MediaServer::serve, this, conn));
			}
		}

		/* waits, but gives up as soon as the server is stopped */
		void pause(int ms)
		{
			for (long long until = now_ms() + ms; !stop && now_ms() < until; )
				usleep(20000);
		}

		static void put(int conn, const std::string &text)
		{
			ssize_t ignored = send(conn, text.data(), text.size(), MSG_NOSIGNAL);
			(void) ignored;
		}

		std::string description(const std::string &name)
		{
			return "<?xml version=\"1.0\"?>\n"
				"<root xmlns=\"urn:schemas-upnp-org:device-1-0\">"
				"<device>"
				"<deviceType>urn:schemas-upnp-org:device:MediaServer:1</deviceType>"
				"<friendlyName>" + name + "</friendlyName>"
				"<serviceList><service>"
				"<serviceType>" + std::string(kContentDirectory) + "</serviceType>"
				"<controlURL>/ctl</controlURL>"
				"<eventSubURL>/event</eventSubURL>"
				"</service></serviceList>"
				"</device></root>\n";
		}

		static std::string head(size_t length)
		{
			char buf[160];
			snprintf(buf, sizeof(buf), "HTTP/1.1 200 OK\r\nContent-Type: text/xml; charset=\"utf-8\"\r\n"
				"Content-Length: %zu\r\nConnection: close\r\n\r\n", length);
			return buf;
		}

		void serve(int conn)
		{
			std::string request;
			char buf[2048];
			while (request.find("\r\n\r\n") == std::string::npos)
			{
				struct pollfd p = { conn, POLLIN, 0 };
				if (poll(&p, 1, 2000) <= 0)
					break;
				ssize_t n = recv(conn, buf, sizeof(buf), 0);
				if (n <= 0)
					break;
				request.append(buf, n);
			}
			std::string::size_type sp1 = request.find(' ');
			std::string::size_type sp2 = request.find(' ', sp1 + 1);
			std::string path = sp1 == std::string::npos ? "" : request.substr(sp1 + 1, sp2 - sp1 - 1);

			int hit;
			{
				std::lock_guard<std::mutex> lock(mutex);
				hit = ++counts[path];
			}

			if (path == "/desc.xml" || (path == "/flaky.xml" && hit > 1))
			{
				std::string body = description("Box" + path);
				put(conn, head(body.size()) + body);
			}
			else if (path == "/cut.xml")
			{
				put(conn, head(4000) + description("Box").substr(0, 100));
			}
			else if (path == "/slow.xml")
			{
				std::string body = description("Box" + path);
				put(conn, head(body.size()));
				pause(5000);
				put(conn, body);
			}
			else if (path == "/open.xml")
		{
			std::string body = description("Box" + path);
			put(conn, head(body.size()) + body);
			pause(60000);
		}
		else if (path == "/stall.xml")
			{
				put(conn, head(500));
				pause(60000);
			}
			else if (path == "/ctl")
			{
				std::string body = "<?xml version=\"1.0\"?>\n"
					"<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
					"<u:BrowseResponse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">"
					"<Result>items</Result><NumberReturned>3</NumberReturned><TotalMatches>3</TotalMatches>"
					"</u:BrowseResponse></s:Body></s:Envelope>\n";
				put(conn, head(body.size()) + body);
			}
			close(conn);
		}
};

/* Answers SSDP searches on a loopback port the way a server on the network
   answers the multicast group; the first search is lost on the way. */
class SsdpResponder
{
	public:
		explicit SsdpResponder(const std::vector<std::string> &locations)
			: stop(false), searches(0), answers(locations)
		{
			fd = bound_socket(SOCK_DGRAM, port);
			worker = std::thread(&SsdpResponder::loop, this);
		}

		~SsdpResponder()
		{
			stop = true;
			worker.join();
			close(fd);
		}

		int port;
		std::atomic<bool> stop;
		std::atomic<int> searches;

	private:
		int fd;
		std::vector<std::string> answers;
		std::thread worker;

		void loop()
		{
			char buf[2048];
			while (!stop)
			{
				struct pollfd p = { fd, POLLIN, 0 };
				if (poll(&p, 1, 50) <= 0)
					continue;
				struct sockaddr_in from;
				socklen_t len = sizeof(from);
				ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *) &from, &len);
				if (n <= 0 || strncmp(buf, "M-SEARCH", 8))
					continue;
				if (++searches == 1)
					continue;
				for (size_t i = 0; i < answers.size(); i++)
					sendto(fd, answers[i].data(), answers[i].size(), 0, (struct sockaddr *) &from, len);
			}
		}
};

std::string ssdp_answer(const std::string &location)
{
	return "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nEXT:\r\n"
		"LOCATION: " + location + "\r\nSERVER: test UPnP/1.0\r\n"
		"ST: " + std::string(kContentDirectory) + "\r\nUSN: uuid:test\r\n\r\n";
}

} // namespace

/* One search went out before, and a server whose answer to it was lost was
   missing from the list. A description that could not be read once left its
   server out as well. */
TEST_CASE("discovery searches more than once and asks for a description again", "[upnp]")
{
	MediaServer server;

	std::vector<std::string> answers;
	answers.push_back(ssdp_answer(server.url("/desc.xml")));
	answers.push_back(ssdp_answer(server.url("/desc.xml")));
	answers.push_back(ssdp_answer(server.url("/flaky.xml")));
	char refused[64];
	snprintf(refused, sizeof(refused), "http://127.0.0.1:%d/gone.xml", closed_port());
	answers.push_back(ssdp_answer(refused));
	/* exactly the size of the receive buffer: the end marker went one byte
	   past it before */
	std::string big = ssdp_answer(server.url("/desc.xml"));
	big.insert(big.size() - 2, "X-PAD: " + std::string(1536 - big.size() - 9, 'x') + "\r\n");
	REQUIRE(big.size() == 1536);
	answers.push_back(big);

	SsdpResponder responder(answers);
	CUPnPSocket socket;

	long long start = now_ms();
	std::vector<CUPnPDevice> devices = socket.Discover(kContentDirectory, "127.0.0.1", responder.port);
	long long took = now_ms() - start;

	CHECK(responder.searches.load() == 3);
	REQUIRE(devices.size() == 2);
	CHECK(devices[0].friendlyname == "Box/desc.xml");
	CHECK(devices[1].friendlyname == "Box/flaky.xml");
	CHECK(server.hits("/desc.xml") == 1);
	CHECK(server.hits("/flaky.xml") == 2);
	/* the listening window is fixed, it is not stretched by every answer */
	CHECK(took < 6000);

	/* the devices are copies of the ones Discover built; asking them still
	   reaches the server */
	std::list<UPnPAttribute> attribs;
	attribs.push_back(UPnPAttribute("ObjectID", "0"));
	std::list<UPnPAttribute> result = devices[0].SendSOAP(kContentDirectory, "Browse", attribs);
	REQUIRE(result.size() == 3);
	CHECK(result.front().first == "Result");
	CHECK(result.front().second == "items");
}

TEST_CASE("an answer shorter than its Content-Length is an error", "[upnp]")
{
	MediaServer server;
	try
	{
		CUPnPDevice device(server.url("/cut.xml"));
		FAIL("a cut description was read");
	}
	catch (std::runtime_error &error)
	{
		CHECK(std::string(error.what()) == "reply incomplete");
	}
}

/* Four seconds of silence ended the answer before, and what had arrived so
   far was parsed as if it were all. */
TEST_CASE("an answer with a pause of five seconds is read whole", "[upnp]")
{
	MediaServer server;
	CUPnPDevice device(server.url("/slow.xml"));
	CHECK(device.friendlyname == "Box/slow.xml");
	CHECK(device.GetServices().size() == 1);
}

TEST_CASE("an answer that stops coming is a timeout, not a short answer", "[upnp]")
{
	MediaServer server;
	long long start = now_ms();
	try
	{
		CUPnPDevice device(server.url("/stall.xml"));
		FAIL("a stalled description was read");
	}
	catch (std::runtime_error &error)
	{
		CHECK(std::string(error.what()) == "reply timeout");
	}
	long long took = now_ms() - start;
	CHECK(took >= 9000);
	CHECK(took < 13000);
}

/* Some servers keep the connection open after their answer, the request's
   Connection: Close notwithstanding: the answer is whole once its body has
   the length the head names. */
TEST_CASE("an answer that has its Content-Length is read without waiting for the close", "[upnp]")
{
	MediaServer server;
	long long start = now_ms();
	CUPnPDevice device(server.url("/open.xml"));
	CHECK(device.friendlyname == "Box/open.xml");
	CHECK(now_ms() - start < 2000);
}

TEST_CASE("a refused connection fails at once", "[upnp]")
{
	char url[64];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/desc.xml", closed_port());
	long long start = now_ms();
	CHECK_THROWS_AS(CUPnPDevice(url), std::runtime_error);
	CHECK(now_ms() - start < 1000);
}

/* xupnpd's channel lists come as size="0" without a duration; the UPnP
   browser plays them as live streams, without position or progress. */
TEST_CASE("a resource without size and duration is a live stream", "[upnp]")
{
	CHECK(upnpResourceIsLive("0", ""));
	CHECK(upnpResourceIsLive("", ""));
	CHECK_FALSE(upnpResourceIsLive("1610612736", ""));
	CHECK_FALSE(upnpResourceIsLive("0", "01:30:00.000"));
	CHECK_FALSE(upnpResourceIsLive("1610612736", "01:30:00.000"));
}
