/*
 * test_mcp_wire.cpp - /mcp on nhttpd, from the head of a request to its carried answer
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * The endpoint as the server answers it: the admission the bridge registers
 * and the request reader asks before the body, the branch of the send pass
 * that takes what the admission decided, and the call carried on a thread of
 * its own. Most cases go over a real socket into nhttpd
 * (support/wireserver.h), once with connection threads and once with the
 * accept thread serving every connection itself, as webserver.threading=false
 * has it on a box. A few call the admission and the branch the way the reader
 * and the send pass call them, where a case needs an address or a step that a
 * socket on the loopback cannot give it.
 *
 * A refusal before the body is asked for with the body announced and held
 * back (Expect: 100-continue): an answer that arrives while the body was never
 * sent was given before a byte of it was read, and a reader that waited for
 * the body would have answered nothing within the case's deadline. The
 * endpoint is wired to tools and a verifier of the case's own, which count
 * what reaches them, but where the box's own tools and tokens are the subject.
 */

#include "support/catch.hpp"
#include "support/fakes.h"
#include "support/wireserver.h"

#include <config.h>

#include "httpd/auth.h"
#include "httpd/carry.h"
#include "httpd/credentials.h"
#include "httpd/endpoint.h"
#include "httpd/events.h"
#include "httpd/http.h"
#include "httpd/login_bridge.h"
#include "httpd/netmatch.h"
#include "httpd/nhttpd_bridge.h"
#include "httpd/router.h"
#include "httpd/webconfig.h"
#include "httpd/mcp/callrunner.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/endpoint.h"
#include "httpd/mcp/jsonrpc.h"
#include "httpd/mcp/limits.h"
#include "httpd/mcp/mcpfakes.h"
#include "httpd/mcp/ratelimit.h"
#include "httpd/mcp/tokens.h"
#include "httpd/mcp/toolgroups.h"
#include "httpd/mcp/wiring.h"

#include "coreapi/base/errors.h"
#include "coreapi/base/result.h"

#include "yhook.h"
#include "ytypes_globals.h"

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{

// ---- what the endpoint is wired to here

httpd::mcp::ToolDef caseTool(const char *name, httpd::AuthLevel level)
{
	httpd::mcp::ToolDef d;
	d.name = name;
	d.title = name;
	d.description = std::string("The case's tool ") + name;
	d.input = "{\"type\":\"object\"}";
	d.level = level;
	d.read_only = (level == httpd::AuthLevel::Read);
	d.destructive = false;
	d.idempotent = true;
	d.group = 1u;
	return d;
}

/* echo answers with its arguments, hold waits until the case lets it go (ten
   seconds at most), set_timer needs the write level and does nothing. Counted,
   so a case sees whether a request reached a tool at all. */
class CaseTools : public httpd::mcp::ToolSource
{
	public:
		CaseTools() : calls_(0), holding_(0), release_(false) {}

		std::vector<httpd::mcp::ToolDef> list()
		{
			std::vector<httpd::mcp::ToolDef> out;
			out.push_back(caseTool("echo", httpd::AuthLevel::Read));
			out.push_back(caseTool("hold", httpd::AuthLevel::Read));
			out.push_back(caseTool("set_timer", httpd::AuthLevel::Write));
			return out;
		}

		coreapi::Result<httpd::mcp::JsonText> call(const httpd::mcp::Caller &, const std::string &name,
		                                           const httpd::mcp::JsonText &args)
		{
			++calls_;
			if (name == "hold")
			{
				++holding_;
				for (int waited = 0; waited < 10000 && !release_.load(); waited += 5)
					napMs(5);
				--holding_;
				return coreapi::ok(std::string("{\"held\":true}"));
			}
			if (name == "set_timer")
				return coreapi::ok(std::string("{\"set\":true}"));
			return coreapi::ok(args);
		}

		std::string hint(const std::string &, coreapi::ErrorCode) const
		{
			return std::string();
		}

		void reset()
		{
			calls_ = 0;
			release_ = false;
		}
		void release() { release_ = true; }
		int calls() const { return calls_.load(); }
		int holding() const { return holding_.load(); }

	private:
		std::atomic<int>  calls_;
		std::atomic<int>  holding_;
		std::atomic<bool> release_;
};

// One for the whole run: a tool thread the endpoint gave up on may still be inside it.
CaseTools &tools()
{
	static CaseTools t;
	return t;
}

std::atomic<int> &verified()
{
	static std::atomic<int> n(0);
	return n;
}

// tok-read and tok-write from the home network, nothing else; every question counted.
coreapi::Result<httpd::mcp::Caller> countingVerify(const std::string &bearer, httpd::Origin origin,
                                                   const std::string &)
{
	++verified();
	httpd::mcp::Caller c;
	if (origin == httpd::Origin::Lan && bearer == "tok-read")
		c.level = httpd::AuthLevel::Read;
	else if (origin == httpd::Origin::Lan && bearer == "tok-write")
		c.level = httpd::AuthLevel::Write;
	else
		return coreapi::fail<httpd::mcp::Caller>(coreapi::Status::Denied, coreapi::ErrorCode::NotPermitted,
		                                         "not a token of this case");
	c.client_id = "client-" + bearer;
	c.user = "case";
	c.external = false;
	c.groups = ~0u;
	return coreapi::ok(c);
}

void switchAccess(bool on)
{
	httpd::mcp::FileLine enabled;
	enabled.named = true;
	enabled.readable = true;
	enabled.value = on ? "true" : "false";
	httpd::mcp::takeSwitchLines(enabled, httpd::mcp::FileLine());
}

void wireCase()
{
	const httpd::mcp::Wiring w = { &tools(), &countingVerify };
	httpd::mcp::install(w);
}

// Jobs of calls held where they start, while the case says so.
std::atomic<bool> &holdJobs()
{
	static std::atomic<bool> b(false);
	return b;
}

std::atomic<int> &heldJobs()
{
	static std::atomic<int> n(0);
	return n;
}

void holdCallJobs(httpd::carry::Point p, httpd::carry::Job *j)
{
	if (p != httpd::carry::JobStarted || j == NULL || !httpd::carry::answerOf(*j).call)
		return;
	++heldJobs();
	for (int waited = 0; waited < 10000 && holdJobs().load(); waited += 5)
		napMs(5);
}

/* The endpoint wired to the case's tools and verifier, the access switched on
   and every figure the endpoint keeps forgotten, on the way in and out. Made
   after the server, whose start wires the box's own tools, and gone before it. */
struct CaseWiring
{
	CaseWiring()
	{
		httpd::mcp::forgetAccessForTest();
		switchAccess(true);
		httpd::mcp::setLimits(httpd::mcp::defaultLimits());
		httpd::mcp::forgetRatesForTest();
		httpd::mcp::setRateClockForTest(0);
		verified() = 0;
		tools().reset();
		holdJobs() = false;
		heldJobs() = 0;
		wireCase();
	}

	~CaseWiring()
	{
		holdJobs() = false;
		tools().release();
		httpd::carry::setPointHookForTest(NULL);
		httpd::carry::setWriterForTest(NULL);
		httpd::mcp::uninstall();
		for (int waited = 0; waited < 5000 && httpd::mcp::runningCalls() > 0; waited += 5)
			napMs(5);
		httpd::mcp::setLimits(httpd::mcp::defaultLimits());
		httpd::mcp::forgetRatesForTest();
		httpd::mcp::setRateClockForTest(0);
		httpd::mcp::forgetAccessForTest();
	}

private:
	CaseWiring(const CaseWiring &);
	CaseWiring &operator=(const CaseWiring &);
};

/* An access file of the case's own, loaded as the program loads it, with the
   access switched on and one client made through the store: the box's own
   tokens, for the cases about them. Made before the server, whose start wires
   the box's own tools and verifier. */
struct HomeAccess
{
	std::string dir;
	std::string path;
	std::string token;

	explicit HomeAccess(unsigned scopes)
	{
		httpd::mcp::forgetAccessForTest();
		httpd::mcp::forgetRatesForTest();
		char where[] = "/tmp/test_mcp_wire_XXXXXX";
		REQUIRE(::mkdtemp(where) != NULL);
		dir = where;
		path = dir + "/nhttpd-access.conf";
		{
			std::ofstream f(path.c_str(), std::ios::out | std::ios::trunc);
			REQUIRE(f.good());
			f << "username=owner\nmcp_enabled=true\n";
		}
		REQUIRE(httpd::load(path));
		REQUIRE(httpd::mcp::accessOn());
		const coreapi::Result<httpd::mcp::NewClient> made =
			httpd::mcp::createClient("wire", scopes, httpd::mcp::kDefaultGroups);
		REQUIRE(made.ok());
		token = made.value().token;
	}

	~HomeAccess()
	{
		httpd::mcp::forgetAccessForTest();
		httpd::mcp::forgetRatesForTest();
		httpd::forgetApiTokens();
		httpd::setConfigForTest(httpd::defaultWebConfig());
		::unlink(httpd::workingFile(path).c_str());
		::unlink(path.c_str());
		::rmdir(dir.c_str());
	}

private:
	HomeAccess(const HomeAccess &);
	HomeAccess &operator=(const HomeAccess &);
};

// ---- requests

typedef std::vector<std::pair<std::string, std::string> > Fields;

void add(Fields &f, const char *name, const std::string &value)
{
	f.push_back(std::make_pair(std::string(name), value));
}

// f with name set to value, in place of every field of that name in any spelling.
Fields with(Fields f, const char *name, const std::string &value)
{
	for (size_t i = 0; i < f.size();)
	{
		if (strcasecmp(f[i].first.c_str(), name) == 0)
			f.erase(f.begin() + (std::ptrdiff_t) i);
		else
			++i;
	}
	add(f, name, value);
	return f;
}

Fields without(Fields f, const char *name)
{
	for (size_t i = 0; i < f.size();)
	{
		if (strcasecmp(f[i].first.c_str(), name) == 0)
			f.erase(f.begin() + (std::ptrdiff_t) i);
		else
			++i;
	}
	return f;
}

// What a client of the newest revision sends with a request of method, and its token where it has one.
Fields modern(const std::string &method, const std::string &token = "tok-read")
{
	Fields f;
	add(f, "Host", "box");
	add(f, "Content-Type", "application/json");
	add(f, "Accept", "application/json, text/event-stream");
	add(f, "MCP-Protocol-Version", "2026-07-28");
	add(f, "Mcp-Method", method);
	if (!token.empty())
		add(f, "Authorization", "Bearer " + token);
	return f;
}

// A tools/call of the newest revision, which names its tool in a header as well.
Fields calling(const std::string &tool, const std::string &token = "tok-read")
{
	Fields f = modern("tools/call", token);
	add(f, "Mcp-Name", tool);
	return f;
}

// What a client of an older revision sends: its version once it has one, and no method header.
Fields older(const std::string &version, const std::string &token = "tok-read")
{
	Fields f;
	add(f, "Host", "box");
	add(f, "Content-Type", "application/json");
	add(f, "Accept", "application/json, text/event-stream");
	if (!version.empty())
		add(f, "MCP-Protocol-Version", version);
	if (!token.empty())
		add(f, "Authorization", "Bearer " + token);
	return f;
}

std::string lines(const std::string &method, const std::string &target, const Fields &f)
{
	std::string r = method + " " + target + " HTTP/1.1\r\n";
	for (size_t i = 0; i < f.size(); ++i)
		r += f[i].first + ": " + f[i].second + "\r\n";
	return r;
}

std::string post(const Fields &f, const std::string &body, const std::string &target = "/mcp")
{
	return lines("POST", target, f) + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

// The head alone, its body announced and held back until the box asks for it.
std::string withheld(const Fields &f, size_t length, const std::string &method = "POST",
                     const std::string &target = "/mcp")
{
	return lines(method, target, f) + "Content-Length: " + std::to_string(length) +
	       "\r\nExpect: 100-continue\r\n\r\n";
}

std::string bodiless(const std::string &method, const Fields &f, const std::string &target = "/mcp")
{
	return lines(method, target, f) + "\r\n";
}

std::string discover()
{
	return mcpfake::modernBody("1", "server/discover");
}

std::string listing()
{
	return mcpfake::modernBody("2", "tools/list");
}

std::string callOf(const std::string &tool, const std::string &args = "{}")
{
	return mcpfake::modernBody("3", "tools/call", "\"name\":\"" + tool + "\",\"arguments\":" + args);
}

std::string initialize(const std::string &version)
{
	return "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"" + version +
	       "\",\"capabilities\":{},\"clientInfo\":{\"name\":\"wire\",\"version\":\"1\"}}}";
}

// A call of echo whose body is exactly total bytes long.
std::string paddedCall(size_t total)
{
	const std::string head = "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"echo\","
	                         "\"arguments\":{\"pad\":\"";
	const std::string tail = "\"},\"_meta\":{\"io.modelcontextprotocol/protocolVersion\":\"2026-07-28\","
	                         "\"io.modelcontextprotocol/clientCapabilities\":{}}}}";
	REQUIRE(total > head.size() + tail.size());
	return head + std::string(total - head.size() - tail.size(), 'x') + tail;
}

// ---- answers

struct Reply
{
	// the box closed the connection after what it sent
	bool        whole;
	int         code;
	std::string head;
	std::string body;

	Reply() : whole(false), code(0) {}

	// case-insensitive, the value up to the end of its line, empty for none
	std::string field(const char *name) const
	{
		const size_t n = std::strlen(name);
		for (size_t at = head.find("\r\n"); at != std::string::npos && at + 2 < head.size();)
		{
			const size_t from = at + 2;
			const size_t end = head.find("\r\n", from);
			const std::string line = head.substr(from, (end == std::string::npos) ? std::string::npos : end - from);
			if (line.size() > n && line[n] == ':' && strncasecmp(line.c_str(), name, n) == 0)
			{
				std::string v = line.substr(n + 1);
				while (!v.empty() && v[0] == ' ')
					v.erase(0, 1);
				return v;
			}
			at = end;
		}
		return std::string();
	}

	// Whether a header whose name starts with prefix is among them.
	bool names(const char *prefix) const
	{
		const size_t n = std::strlen(prefix);
		for (size_t at = head.find("\r\n"); at != std::string::npos; at = head.find("\r\n", at + 2))
		{
			if (head.size() > at + 2 + n && strncasecmp(head.c_str() + at + 2, prefix, n) == 0)
				return true;
		}
		return false;
	}
};

Reply replyOf(const std::string &got, bool eof)
{
	Reply r;
	r.whole = eof;
	const size_t end = got.find("\r\n\r\n");
	if (got.compare(0, 5, "HTTP/") != 0 || end == std::string::npos)
	{
		r.body = got;
		return r;
	}
	r.head = got.substr(0, end + 2);
	r.body = got.substr(end + 4);
	const size_t space = r.head.find(' ');
	r.code = (space == std::string::npos) ? 0 : std::atoi(r.head.c_str() + space + 1);
	return r;
}

// One request on a connection of its own: written at once, read when the case asks.
class Exchange
{
	public:
		Exchange(int port, const std::string &request) : fd_(-1), sent_(false), eof_(false)
		{
			fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
			if (fd_ < 0)
				return;
			struct sockaddr_in a;
			std::memset(&a, 0, sizeof(a));
			a.sin_family = AF_INET;
			a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			a.sin_port = htons((uint16_t) port);
			if (::connect(fd_, (struct sockaddr *) &a, sizeof(a)) != 0)
				return;
			size_t at = 0;
			while (at < request.size())
			{
				const ssize_t n = ::send(fd_, request.data() + at, request.size() - at, MSG_NOSIGNAL);
				if (n <= 0)
					return;
				at += (size_t) n;
			}
			sent_ = true;
		}

		~Exchange()
		{
			if (fd_ >= 0)
				::close(fd_);
		}

		bool sent() const { return sent_; }

		// Everything until the box closes the connection, within the deadline.
		Reply reply(int wait_ms = 5000)
		{
			const int64_t deadline = wireNowMs() + wait_ms;
			while (readSome(deadline))
			{
			}
			return replyOf(got_, eof_);
		}

		// Whether the box closed the connection within the deadline without sending a byte.
		bool closedEmpty(int wait_ms)
		{
			const int64_t deadline = wireNowMs() + wait_ms;
			while (readSome(deadline))
			{
			}
			return eof_ && got_.empty();
		}

	private:
		bool readSome(int64_t deadline)
		{
			const int64_t left = deadline - wireNowMs();
			if (left <= 0 || fd_ < 0 || eof_)
				return false;
			struct pollfd p;
			p.fd = fd_;
			p.events = POLLIN;
			p.revents = 0;
			if (::poll(&p, 1, (int) left) <= 0)
				return false;
			char buf[16384];
			const ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
			if (n <= 0)
			{
				eof_ = true;
				return false;
			}
			got_.append(buf, (size_t) n);
			return true;
		}

		int         fd_;
		bool        sent_;
		bool        eof_;
		std::string got_;

		Exchange(const Exchange &);
		Exchange &operator=(const Exchange &);
};

Reply ask(int port, const std::string &request)
{
	Exchange e(port, request);
	REQUIRE(e.sent());
	return e.reply();
}

// The code a problem document names, empty for an answer that is none.
std::string problemOf(const std::string &body)
{
	const httpd::mcp::JsonValue doc = mcpfake::parsed(body);
	if (!doc.isObject() || !doc["type"].isString())
		return std::string();
	const std::string type = doc["type"].asString();
	return (type.compare(0, 8, "/errors/") == 0) ? type.substr(8) : std::string();
}

std::string toolText(const std::string &body)
{
	return mcpfake::parsed(body)["result"]["content"][0]["text"].asString();
}

/* A refusal given while the body was still unsent, and the connection closed
   after it. Its status line is the first the box sent: a 100 Continue ahead of
   it would be read as the code. */
bool refusedUnread(const Reply &r, int code)
{
	return r.code == code && r.whole;
}

template <class Predicate>
bool soon(Predicate p, int budget_ms = 3000)
{
	for (int waited = 0; waited < budget_ms; waited += 5)
	{
		if (p())
			return true;
		napMs(5);
	}
	return p();
}

httpd::NetPrefix prefixOf(const char *text)
{
	httpd::NetPrefix p;
	REQUIRE(httpd::parsePrefix(text, &p));
	return p;
}

const WireServer::Mode kModes[] = { WireServer::Threaded, WireServer::Serial };
const size_t kModeCount = sizeof(kModes) / sizeof(kModes[0]);

const char *modeName(WireServer::Mode m)
{
	return (m == WireServer::Serial) ? "one thread accepts and serves every connection"
	                                 : "a thread per connection";
}

// ---- the admission and the branch, called as the reader and the send pass call them

TApiAdmission admissionOfMcp()
{
	size_t limit = 0;
	TApiAdmission a = NULL;
	REQUIRE(CyhookHandler::apiTargetRules("/mcp", limit, a));
	REQUIRE(a != NULL);
	return a;
}

// A request to /mcp on a handler filled as session_init fills it for the reader.
struct Asked
{
	CyhookHandler hh;

	Asked(THttp_Method m, const Fields &f, const std::string &peer = "127.0.0.1",
	      const std::string &local = "127.0.0.1:80", bool https = false)
	{
		CStringList params, url, headers, config;
		url["target"] = "/mcp";
		url["url"] = "/mcp";
		url["clientaddr"] = peer;
		url["localaddr"] = local;
		for (size_t i = 0; i < f.size(); ++i)
			headers[f[i].first] = f[i].second;
		if (https)
			config["SSL"] = "true";
		hh.session_init(params, url, headers, config, m, false);
	}

	THandleStatus admit(bool over_limit = false)
	{
		return admissionOfMcp()(&hh, hh.UrlData["clientaddr"], over_limit);
	}

	int code() const { return (int) hh.httpStatus; }
	std::string problem() const { return problemOf(hh.yresult); }

	std::string field(const char *name) const
	{
		for (size_t i = 0; i < hh.ResponseHeaders.size(); ++i)
		{
			if (strcasecmp(hh.ResponseHeaders[i].first.c_str(), name) == 0)
				return hh.ResponseHeaders[i].second;
		}
		return std::string();
	}
};

int foreignReleases = 0;

void releaseForeign(void *p)
{
	++foreignReleases;
	delete static_cast<int *>(p);
}

// ---- seams on the carried calls

std::atomic<int> &callFd()
{
	static std::atomic<int> fd(-1);
	return fd;
}

std::atomic<int> &callWrites()
{
	static std::atomic<int> n(0);
	return n;
}

void noteCallJob(httpd::carry::Point p, httpd::carry::Job *j)
{
	if (p == httpd::carry::JobStarted && j != NULL && httpd::carry::answerOf(*j).call)
		callFd() = httpd::carry::descriptorOf(*j);
}

ssize_t countCallWrites(int fd, const char *bytes, size_t n)
{
	if (fd == callFd().load())
		++callWrites();
	return ::send(fd, bytes, n, MSG_NOSIGNAL | MSG_DONTWAIT);
}

void *stopServer(void *)
{
	CApiBridge::stopStreams();
	return NULL;
}

} // namespace

TEST_CASE("/mcp is an exact target the reader asks before its body and holds to the endpoint's limit",
          "[mcp][mcp-wire]")
{
	CyhookHandler::clearApiPrefixes();
	CApiBridge::registerPrefixes();
	size_t limit = 0;
	TApiAdmission admission = NULL;
	CHECK(CyhookHandler::isApiTarget("/mcp"));
	REQUIRE(CyhookHandler::apiTargetRules("/mcp", limit, admission));
	CHECK(limit == httpd::mcp::maxBodyBytes());
	CHECK(limit == 64u * 1024u);
	CHECK(admission != NULL);
	// the query is not part of the target
	CHECK(CyhookHandler::apiTargetRules("/mcp?session=1", limit, admission));
	const char *const others[] = { "/mcp/", "/mcp/tools", "/MCP", "/mcpx", "/api/v1/mcp", "/api/v1/system/info" };
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
	{
		INFO(others[i]);
		CHECK_FALSE(CyhookHandler::apiTargetRules(others[i], limit, admission));
	}
	CyhookHandler::clearApiPrefixes();
	httpd::setPasswordOwed(NULL);
}

TEST_CASE("the admission asks its own questions first, in their order, and the endpoint's last", "[mcp][mcp-wire]")
{
	/* Every reason to refuse at once, taken away one at a time: each answer is
	   the next question's, so each is asked before the ones after it. None of
	   them looks at the token but the endpoint's own, which a sender held back
	   reaches as well. */
	WireServer serving;
	CaseWiring wired;
	const std::string peer = "127.0.0.1";
	const httpd::WebConfig shipped = httpd::config();

	httpd::WebConfig outside = shipped;
	outside.lan_read.clear();
	outside.lan_read.push_back(prefixOf("192.0.2.0/24"));
	outside.username = "owner";
	outside.password_hash = httpd::hashSecret(httpd::kShippedPassword, 2000);
	httpd::setConfigForTest(outside);
	httpd::mcp::uninstall();
	switchAccess(false);
	// a clock that stands still: the hold asked at the end is still whole
	httpd::mcp::setTokenClocksForTest(100000);
	for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens; ++i)
		httpd::mcp::noteWrongToken(peer);
	REQUIRE(httpd::mcp::senderHeldBack(peer, NULL));
	REQUIRE(login_bridge::passwordOwed());

	const Fields none = modern("server/discover", "");
	{
		Asked a(M_POST, none, peer);
		CHECK(a.admit(true) == HANDLED_ERROR);
		CHECK(a.code() == 404);
		CHECK(a.problem() == "no-such-route");
		CHECK(a.hh.Admitted == NULL);
	}
	wireCase();
	{
		Asked a(M_POST, none, peer);
		CHECK(a.admit(true) == HANDLED_ERROR);
		CHECK(a.code() == 403);
		CHECK(a.problem() == "not-permitted");
		CHECK(a.hh.yresult.find("home network only") != std::string::npos);
		CHECK(a.hh.ResponseMimeType == "application/problem+json");
	}
	httpd::WebConfig home = outside;
	home.lan_read = shipped.lan_read;
	httpd::setConfigForTest(home);
	{
		Asked a(M_POST, none, peer);
		CHECK(a.admit(true) == HANDLED_ERROR);
		CHECK(a.code() == 403);
		CHECK(a.problem() == "not-permitted");
		CHECK(a.hh.yresult.find("switched off") != std::string::npos);
	}
	switchAccess(true);
	{
		// held back, and the body too long: a body too long is too long whoever sends it
		Asked a(M_POST, none, peer);
		CHECK(a.admit(true) == HANDLED_ERROR);
		CHECK(a.code() == 413);
		CHECK(a.problem() == "body-too-large");
		CHECK(a.hh.yresult.find("65536 bytes") != std::string::npos);
	}
	{
		// held back: what the endpoint refuses is answered as the hold, the password unsaid
		Asked a(M_POST, none, peer);
		CHECK(a.admit(false) == HANDLED_ERROR);
		CHECK(a.code() == 429);
		CHECK(a.problem() == "too-many-attempts");
		CHECK(a.field("Retry-After") == std::to_string(httpd::mcp::kWrongTokenHold));
	}
	CHECK(verified() == 0);
	{
		// a token that counts gets past the hold and clears the sender, and then meets the password
		Asked a(M_POST, modern("server/discover"), peer);
		CHECK(a.admit(false) == HANDLED_ERROR);
		CHECK(a.code() == 403);
		CHECK(a.problem() == "password-change-required");
		CHECK(a.hh.Admitted == NULL);
	}
	CHECK(verified() == 1);
	CHECK_FALSE(httpd::mcp::senderHeldBack(peer, NULL));
	{
		// the endpoint's own questions, of which the token is one, come before the password
		Asked a(M_POST, none, peer);
		CHECK(a.admit(false) == HANDLED_ERROR);
		CHECK(a.code() == 401);
		CHECK(a.field("WWW-Authenticate") == "Bearer");
	}
	CHECK(verified() == 1);
	httpd::WebConfig owned = home;
	owned.password_hash = httpd::hashSecret("a password of the owner's own", 2000);
	httpd::setConfigForTest(owned);
	REQUIRE_FALSE(login_bridge::passwordOwed());
	{
		Asked a(M_POST, modern("server/discover"), peer);
		CHECK(a.admit(false) == HANDLED_CONTINUE);
		CHECK(a.hh.Admitted != NULL);
		CHECK(a.hh.yresult.empty());
	}
	CHECK(verified() == 2);
	httpd::setConfigForTest(shipped);
}

TEST_CASE("a page's Origin is held to the scheme and the Host, or to the address the connection arrived on",
          "[mcp][mcp-wire]")
{
	WireServer serving;
	CaseWiring wired;
	struct Seen
	{
		const char *host;   // NULL for none
		bool        https;
		const char *local;
		const char *origin;
		int         refused;   // 0 for let in
	};
	const Seen seen[] = {
		{ "box", false, "127.0.0.1:80", "http://box", 0 },
		{ "box", false, "127.0.0.1:80", "https://box", 403 },
		{ "box", true, "127.0.0.1:443", "https://box", 0 },
		{ "box", true, "127.0.0.1:443", "http://box", 403 },
		{ "box:8080", false, "127.0.0.1:80", "http://box:8080", 0 },
		{ "box:8080", false, "127.0.0.1:80", "http://box", 403 },
		{ NULL, false, "127.0.0.1:8080", "http://127.0.0.1:8080", 0 },
		{ NULL, false, "127.0.0.1:8080", "http://box", 403 },
		// the default port is no part of an origin, on either side
		{ NULL, false, "127.0.0.1:80", "http://127.0.0.1", 0 },
	};
	for (size_t i = 0; i < sizeof(seen) / sizeof(seen[0]); ++i)
	{
		INFO("Host " << (seen[i].host ? seen[i].host : "(none)") << ", Origin " << seen[i].origin);
		Fields f = without(modern("server/discover"), "Host");
		if (seen[i].host != NULL)
			add(f, "Host", seen[i].host);
		add(f, "Origin", seen[i].origin);
		Asked a(M_POST, f, "127.0.0.1", seen[i].local, seen[i].https);
		const THandleStatus s = a.admit();
		if (seen[i].refused == 0)
			CHECK(s == HANDLED_CONTINUE);
		else
		{
			CHECK(s == HANDLED_ERROR);
			CHECK(a.code() == seen[i].refused);
		}
	}

	// with neither a Host nor an address to stand for it the endpoint says so
	Asked a(M_POST, without(modern("server/discover"), "Host"), "127.0.0.1", "");
	CHECK(a.admit() == HANDLED_ERROR);
	CHECK(a.code() == 503);
	CHECK(a.problem() == "webserver-not-configured");
}

TEST_CASE("the branch takes the admission off the handler, asks the home network again and never the token",
          "[mcp][mcp-wire]")
{
	WireServer serving;
	CaseWiring wired;
	CApiBridge bridge;
	const size_t held_before = httpd::carry::heldAnswersForTest();
	{
		Asked a(M_POST, calling("echo"));
		REQUIRE(a.admit() == HANDLED_CONTINUE);
		REQUIRE(a.hh.Admitted != NULL);
		a.hh.RawBody = callOf("echo");
		REQUIRE(bridge.Hook_SendResponse(&a.hh) == HANDLED_STREAM);
		CHECK(a.hh.Admitted == NULL);
		CHECK(a.hh.AdmittedRelease == NULL);
		REQUIRE(a.hh.Carried != NULL);
		CHECK(a.hh.CarriedRelease == &httpd::carry::release);
		const httpd::Response *parked = (const httpd::Response *) a.hh.Carried;
		httpd::carry::Kind k = httpd::carry::Fetch;
		CHECK(httpd::carry::carried(*parked, &k));
		CHECK(k == httpd::carry::Call);
		CHECK(httpd::carry::heldAnswersForTest() == held_before + 1);
		// the tool runs on the job, which the stream pass starts
		CHECK(tools().calls() == 0);
		CHECK(verified() == 1);
	}
	CHECK(httpd::carry::heldAnswersForTest() == held_before);
	{
		// what the hooks have of the request says it was forwarded after all
		Asked a(M_POST, calling("echo"));
		REQUIRE(a.admit() == HANDLED_CONTINUE);
		a.hh.HeaderList["X-Forwarded-For"] = "192.0.2.30";
		a.hh.RawBody = callOf("echo");
		REQUIRE(bridge.Hook_SendResponse(&a.hh) == HANDLED_READY);
		CHECK(a.code() == 403);
		CHECK(a.problem() == "not-permitted");
		CHECK(a.hh.Admitted == NULL);
		CHECK(a.hh.Carried == NULL);
		CHECK(verified() == 2);
	}
	{
		// no admission at all: the endpoint's answer for a request it did not admit
		Asked a(M_POST, calling("echo"));
		a.hh.RawBody = callOf("echo");
		REQUIRE(bridge.Hook_SendResponse(&a.hh) == HANDLED_READY);
		CHECK(a.code() == 404);
		CHECK(a.problem() == "no-such-route");
		CHECK(a.hh.Carried == NULL);
	}
	{
		// an object of another kind in the slot is released, never read as an admission
		foreignReleases = 0;
		Asked a(M_POST, calling("echo"));
		a.hh.Admitted = new int(7);
		a.hh.AdmittedRelease = &releaseForeign;
		a.hh.RawBody = callOf("echo");
		REQUIRE(bridge.Hook_SendResponse(&a.hh) == HANDLED_READY);
		CHECK(a.code() == 404);
		CHECK(foreignReleases == 1);
		CHECK(a.hh.Admitted == NULL);
	}
	CHECK(verified() == 2);
	CHECK(tools().calls() == 0);
}

TEST_CASE("the head an admission keeps for the call carries no bearer token, and the call is answered without it",
          "[mcp][mcp-wire]")
{
	WireServer serving;
	CaseWiring wired;
	{
		Asked a(M_POST, calling("echo"));
		REQUIRE(a.admit() == HANDLED_CONTINUE);
		std::string kept = "not looked at";
		REQUIRE(nhttpd_bridge::admittedAuthorizationForTest(&a.hh, &kept));
		CHECK(kept.empty());
		// the request itself still has it: the head is what the call keeps
		CHECK(a.hh.HeaderList["Authorization"] == "Bearer tok-read");
	}
	{
		// nothing of a refusal is kept
		Asked a(M_POST, calling("echo", "tok-wrong"));
		REQUIRE(a.admit() == HANDLED_ERROR);
		std::string kept;
		CHECK_FALSE(nhttpd_bridge::admittedAuthorizationForTest(&a.hh, &kept));
	}
	CHECK(verified() == 2);

	// and nothing after the admission needs it: a call over the wire is answered as before
	const Reply r = ask(serving.port, post(calling("echo"), callOf("echo", "{\"x\":1}")));
	CHECK(r.code == 200);
	CHECK(mcpfake::errorCode(r.body) == 0);
	CHECK(mcpfake::parsed(r.body)["result"]["structuredContent"]["x"].asInt() == 1);
	CHECK(verified() == 3);
}

TEST_CASE("each revision's handshake, its tool list and a call are answered over the wire", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		int asked = 0;

		const char *const versions[] = { "2025-06-18", "2025-11-25" };
		for (size_t v = 0; v < sizeof(versions) / sizeof(versions[0]); ++v)
		{
			INFO(versions[v]);
			const Reply hello = ask(serving.port, post(older(""), initialize(versions[v])));
			++asked;
			CHECK(hello.code == 200);
			CHECK(mcpfake::parsed(hello.body)["result"]["protocolVersion"].asString() == versions[v]);
			CHECK(hello.field("Mcp-Session-Id").empty());

			const Reply noted = ask(serving.port, post(older(versions[v]),
			                                           "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}"));
			++asked;
			CHECK(noted.code == 202);
			CHECK(noted.body.empty());
			CHECK(noted.field("Content-Length") == "0");

			const Reply listed = ask(serving.port, post(older(versions[v]), mcpfake::legacyBody("2", "tools/list")));
			++asked;
			CHECK(listed.code == 200);
			const httpd::mcp::JsonValue tools_listed = mcpfake::parsed(listed.body)["result"]["tools"];
			REQUIRE(tools_listed.isArray());
			// the token reads, so the tool that writes is not offered
			CHECK(tools_listed.size() == 2u);
		}

		/* The newest revision has no handshake of its own: an initialize naming it
		   is answered with the newest older one, and its clients discover. */
		const Reply hello = ask(serving.port, post(older(""), initialize("2026-07-28")));
		++asked;
		CHECK(hello.code == 200);
		CHECK(mcpfake::parsed(hello.body)["result"]["protocolVersion"].asString() == "2025-11-25");

		const Reply found = ask(serving.port, post(modern("server/discover"), discover()));
		++asked;
		CHECK(found.code == 200);
		CHECK(mcpfake::parsed(found.body)["result"]["resultType"].asString() == "complete");

		const Reply listed = ask(serving.port, post(modern("tools/list"), listing()));
		++asked;
		CHECK(listed.code == 200);
		CHECK(mcpfake::parsed(listed.body)["result"]["tools"].size() == 2u);

		const Reply called = ask(serving.port, post(calling("echo"), callOf("echo", "{\"said\":\"hello\"}")));
		++asked;
		CHECK(called.code == 200);
		CHECK(mcpfake::errorCode(called.body) == 0);
		CHECK(mcpfake::parsed(called.body)["result"]["structuredContent"]["said"].asString() == "hello");
		CHECK(tools().calls() == 1);

		// what the transport makes of an answer the endpoint gave
		CHECK(called.whole);
		CHECK(called.field("Content-Type") == "application/json");
		CHECK(called.field("Content-Length") == std::to_string(called.body.size()));
		CHECK(called.field("Cache-Control") == "no-store");
		CHECK(called.field("Connection") == "close");
		CHECK(called.field("Access-Control-Allow-Origin").empty());
		CHECK(called.field("Mcp-Session-Id").empty());

		// one look at the token for each request, however it went on
		CHECK(verified() == asked);
	}
}

TEST_CASE("from outside the home network, through a proxy or forwarded, /mcp refuses before the body",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const httpd::WebConfig shipped = httpd::config();

		struct Way
		{
			const char *what;
			const char *lan_read;   // NULL for the shipped list, "" for none
			const char *proxy;      // NULL for none
		};
		const Way ways[] = {
			{ "the loopback outside a narrowed home network", "192.0.2.0/24", NULL },
			{ "a home network of no network at all", "", NULL },
			{ "the loopback, listed as a proxy", NULL, "127.0.0.1/32" },
			{ "the loopback, while a proxy elsewhere is configured", NULL, "192.0.2.10/32" },
		};
		for (size_t w = 0; w < sizeof(ways) / sizeof(ways[0]); ++w)
		{
			INFO(ways[w].what);
			httpd::WebConfig c = shipped;
			if (ways[w].lan_read != NULL)
			{
				c.lan_read.clear();
				if (*ways[w].lan_read != '\0')
					c.lan_read.push_back(prefixOf(ways[w].lan_read));
			}
			if (ways[w].proxy != NULL)
				c.trusted_proxies.push_back(prefixOf(ways[w].proxy));
			httpd::setConfigForTest(c);
			const Reply r = ask(serving.port, withheld(modern("server/discover"), 64));
			CHECK(refusedUnread(r, 403));
			CHECK(problemOf(r.body) == "not-permitted");
			CHECK(r.body.find("home network only") != std::string::npos);
		}
		httpd::setConfigForTest(shipped);

		const char *const forwarding[] = { "X-Forwarded-For", "forwarded", "X-Real-IP", "x-forwarded-proto" };
		for (size_t i = 0; i < sizeof(forwarding) / sizeof(forwarding[0]); ++i)
		{
			INFO(forwarding[i]);
			const Reply r = ask(serving.port, withheld(with(modern("server/discover"), forwarding[i], "192.0.2.30"), 64));
			CHECK(refusedUnread(r, 403));
			CHECK(problemOf(r.body) == "not-permitted");
		}
		CHECK(verified() == 0);

		// and straight from the home network the same request is answered
		CHECK(ask(serving.port, post(modern("server/discover"), discover())).code == 200);
	}
}

TEST_CASE("the Host of a request to /mcp is the request boundary's: another box, two, and none", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;

		Reply r = ask(serving.port, withheld(with(modern("server/discover"), "Host", "other.example"), 64));
		CHECK(refusedUnread(r, 400));
		CHECK(problemOf(r.body) == "no-authority");

		Fields twice = modern("server/discover");
		add(twice, "Host", "box");
		r = ask(serving.port, withheld(twice, 64));
		CHECK(refusedUnread(r, 400));
		CHECK(problemOf(r.body) == "no-authority");

		Fields spelt = modern("server/discover");
		add(spelt, "host", "box");
		r = ask(serving.port, withheld(spelt, 64));
		CHECK(refusedUnread(r, 400));
		CHECK(verified() == 0);

		// none at all is taken, and the address the request arrived on stands for it
		const Fields empty = with(modern("server/discover"), "Host", "");
		r = ask(serving.port, post(with(empty, "Origin", "http://127.0.0.1:" + std::to_string(serving.port)), discover()));
		CHECK(r.code == 200);
		r = ask(serving.port, withheld(with(empty, "Origin", "http://box"), 64));
		CHECK(refusedUnread(r, 403));
		CHECK(verified() == 1);
	}
}

TEST_CASE("switched off /mcp turns every client away before the body, and while the owner still owes a password every client whose token counts",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const httpd::WebConfig shipped = httpd::config();

		switchAccess(false);
		Reply r = ask(serving.port, withheld(modern("server/discover"), 64));
		CHECK(refusedUnread(r, 403));
		CHECK(problemOf(r.body) == "not-permitted");
		CHECK(r.body.find("switched off") != std::string::npos);
		switchAccess(true);
		CHECK(verified() == 0);

		httpd::WebConfig owed = shipped;
		owed.username = "owner";
		owed.password_hash = httpd::hashSecret(httpd::kShippedPassword, 2000);
		httpd::setConfigForTest(owed);
		// a caller without a token that counts is not told what the password is like
		r = ask(serving.port, withheld(modern("server/discover", ""), 64));
		CHECK(refusedUnread(r, 401));
		CHECK(r.body.find("password") == std::string::npos);
		r = ask(serving.port, withheld(modern("server/discover", "tok-wrong"), 64));
		CHECK(refusedUnread(r, 401));
		CHECK(r.body.find("password") == std::string::npos);
		r = ask(serving.port, withheld(modern("server/discover"), 64));
		CHECK(refusedUnread(r, 403));
		CHECK(problemOf(r.body) == "password-change-required");
		httpd::setConfigForTest(shipped);
		CHECK(verified() == 2);

		CHECK(ask(serving.port, post(modern("server/discover"), discover())).code == 200);
	}
}

TEST_CASE("ten wrong tokens of a sender are answered as such, and then only a token that counts lets it in",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const time_t now = 100000;
		httpd::mcp::setTokenClocksForTest(now);

		for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens; ++i)
		{
			const Reply r = ask(serving.port, withheld(modern("server/discover", "tok-wrong"), 64));
			REQUIRE(refusedUnread(r, 401));
			CHECK(r.field("WWW-Authenticate") == "Bearer error=\"invalid_token\"");
		}
		CHECK(verified() == (int) httpd::mcp::kFreeWrongTokens);
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 1u);

		// held back: a wrong token is looked at, answered as the hold and makes it longer
		httpd::mcp::setTokenClocksForTest(now + 30);
		Reply r = ask(serving.port, withheld(modern("server/discover", "tok-wrong"), 64));
		CHECK(refusedUnread(r, 429));
		CHECK(problemOf(r.body) == "too-many-attempts");
		CHECK(r.field("Retry-After") == std::to_string(httpd::mcp::kWrongTokenHold));
		CHECK(verified() == (int) httpd::mcp::kFreeWrongTokens + 1);

		// a request without a token is answered as the hold, and holds it no longer
		httpd::mcp::setTokenClocksForTest(now + 31);
		r = ask(serving.port, withheld(modern("server/discover", ""), 64));
		CHECK(refusedUnread(r, 429));
		CHECK(r.field("Retry-After") == std::to_string(httpd::mcp::kWrongTokenHold - 1));
		CHECK(verified() == (int) httpd::mcp::kFreeWrongTokens + 1);

		// a token that counts, as another client behind the same address has, gets in and clears the record
		r = ask(serving.port, post(modern("server/discover"), discover()));
		CHECK(r.code == 200);
		CHECK(verified() == (int) httpd::mcp::kFreeWrongTokens + 2);
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);

		// and a wrong token after it is one wrong token again
		r = ask(serving.port, withheld(modern("server/discover", "tok-wrong"), 64));
		CHECK(refusedUnread(r, 401));
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 1u);
	}
}

TEST_CASE("eleven requests without a token hold their sender back no more than one does", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const Fields none = modern("server/discover", "");
		for (unsigned i = 0; i < httpd::mcp::kFreeWrongTokens + 1; ++i)
		{
			const Reply r = ask(serving.port, withheld(none, 64));
			REQUIRE(refusedUnread(r, 401));
			CHECK(r.field("WWW-Authenticate") == "Bearer");
		}
		// nor does a scheme other than Bearer, or a token in the query
		Reply r = ask(serving.port, withheld(with(none, "Authorization", "Basic cm9vdDpzZWNyZXQ="), 64));
		CHECK(refusedUnread(r, 401));
		r = ask(serving.port, withheld(none, 64, "POST", "/mcp?access_token=tok-read"));
		CHECK(refusedUnread(r, 401));
		CHECK(verified() == 0);
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);

		CHECK(ask(serving.port, post(modern("server/discover"), discover())).code == 200);
	}
}

TEST_CASE("a body above the endpoint's 64 KiB is refused before it is read, whoever sends it", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const size_t limit = httpd::mcp::maxBodyBytes();

		Reply r = ask(serving.port, withheld(calling("echo"), 65 * 1024));
		CHECK(refusedUnread(r, 413));
		CHECK(problemOf(r.body) == "body-too-large");
		CHECK(r.field("Content-Type") == "application/problem+json");
		r = ask(serving.port, withheld(calling("echo", ""), limit + 1));
		CHECK(refusedUnread(r, 413));
		// before the endpoint looks at where the request comes from
		r = ask(serving.port, withheld(with(calling("echo"), "Origin", "http://other.example"), limit + 1));
		CHECK(refusedUnread(r, 413));
		CHECK(verified() == 0);

		// one at the limit is read whole and answered
		r = ask(serving.port, post(calling("echo"), paddedCall(limit)));
		CHECK(r.code == 200);
		CHECK(mcpfake::parsed(r.body)["result"]["structuredContent"]["pad"].asString().size() > limit - 256);
		CHECK(verified() == 1);
	}
}

TEST_CASE("the endpoint's own refusals come before the body as well: the Origin, the method, the type",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;

		// a page of another site, with a token or without one
		const char *const tokens[] = { "tok-read", "" };
		for (size_t t = 0; t < 2; ++t)
		{
			INFO("token " << tokens[t]);
			Reply r = ask(serving.port, withheld(with(modern("server/discover", tokens[t]), "Origin",
			                                          "http://other.example"), 64));
			CHECK(refusedUnread(r, 403));
			CHECK(mcpfake::errorCode(r.body) == httpd::mcp::kInvalidRequest);

			r = ask(serving.port, bodiless("GET", modern("server/discover", tokens[t])));
			CHECK(refusedUnread(r, 405));
			CHECK(r.field("Allow") == "POST");
		}
		CHECK(verified() == 0);
		// a page of the box itself is taken
		CHECK(ask(serving.port, post(with(modern("server/discover"), "Origin", "http://box"), discover())).code == 200);

		Reply r = ask(serving.port, bodiless("HEAD", modern("server/discover")));
		CHECK(refusedUnread(r, 405));
		CHECK(r.body.empty());
		r = ask(serving.port, bodiless("DELETE", modern("server/discover")));
		CHECK(refusedUnread(r, 405));
		r = ask(serving.port, withheld(modern("server/discover"), 64, "PUT"));
		CHECK(refusedUnread(r, 405));
		CHECK(r.field("Allow") == "POST");
		CHECK(verified() == 1);

		// the type of the body, asked once the token is
		r = ask(serving.port, withheld(with(modern("server/discover"), "Content-Type", "text/plain"), 64));
		CHECK(refusedUnread(r, 415));
		CHECK(verified() == 2);
	}
}

TEST_CASE("thirty requests of one client in a row are answered and the thirty-first is told when to come back",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		httpd::mcp::setRateClockForTest(5000);
		const unsigned burst = httpd::mcp::limits().rate_burst;
		CHECK(burst == 30u);
		for (unsigned i = 0; i < burst; ++i)
			REQUIRE(ask(serving.port, post(modern("server/discover"), discover())).code == 200);

		const Reply over = ask(serving.port, withheld(modern("server/discover"), 64));
		CHECK(refusedUnread(over, 429));
		CHECK_FALSE(over.field("Retry-After").empty());
		CHECK(mcpfake::errorCode(over.body) == httpd::mcp::kRateLimited);
		CHECK(verified() == (int) burst + 1);
		// a client held to its rate presented a right token
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);
	}
}

TEST_CASE("OPTIONS ends at the request line with nothing a browser's preflight could take", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		Fields f;
		add(f, "Host", "box");
		add(f, "Origin", "http://other.example");
		add(f, "Access-Control-Request-Method", "POST");
		add(f, "Access-Control-Request-Headers", "authorization, content-type");
		const Reply r = ask(serving.port, bodiless("OPTIONS", f));
		CHECK(r.code == 501);
		CHECK_FALSE(r.names("Access-Control-"));
		CHECK(verified() == 0);
	}
}

TEST_CASE("what the body asks for is the endpoint's to answer: too deep, an unknown tool, a tool above the token",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;

		const std::string deep = mcpfake::modernBody("5", "tools/list", "\"nested\":" + mcpfake::deeplyNested(40));
		Reply r = ask(serving.port, post(modern("tools/list"), deep));
		CHECK(r.code == 400);
		CHECK(mcpfake::errorCode(r.body) == httpd::mcp::kParseError);

		r = ask(serving.port, post(calling("no_such_tool"), callOf("no_such_tool")));
		CHECK(r.code == 200);
		CHECK(mcpfake::errorCode(r.body) == httpd::mcp::kInvalidParams);
		CHECK(r.body.find("Unknown tool") != std::string::npos);

		r = ask(serving.port, post(calling("set_timer"), callOf("set_timer")));
		CHECK(r.code == 403);
		CHECK(mcpfake::errorCode(r.body) == httpd::mcp::kInsufficientScope);
		CHECK(r.field("WWW-Authenticate").find("error=\"insufficient_scope\"") != std::string::npos);
		CHECK(tools().calls() == 0);

		r = ask(serving.port, post(calling("set_timer", "tok-write"), callOf("set_timer")));
		CHECK(r.code == 200);
		CHECK(tools().calls() == 1);
		CHECK(verified() == 4);
	}
}

TEST_CASE("a fifth call while four tools still run is told the box is busy", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const unsigned most = httpd::mcp::limits().max_running_calls;
		CHECK(most == 4u);

		std::vector<Exchange *> running;
		for (unsigned i = 0; i < most; ++i)
		{
			running.push_back(new Exchange(serving.port, post(calling("hold"), callOf("hold"))));
			REQUIRE(running.back()->sent());
		}
		REQUIRE(soon([]() { return tools().holding() == 4; }));

		const Reply busy = ask(serving.port, post(calling("echo"), callOf("echo")));
		CHECK(busy.code == 200);
		CHECK(mcpfake::parsed(busy.body)["result"]["isError"].asBool());
		CHECK(toolText(busy.body).find("still working on earlier requests") != std::string::npos);
		CHECK(tools().calls() == 4);

		tools().release();
		for (size_t i = 0; i < running.size(); ++i)
		{
			const Reply r = running[i]->reply();
			CHECK(r.code == 200);
			CHECK(mcpfake::parsed(r.body)["result"]["structuredContent"]["held"].asBool());
			delete running[i];
		}
	}
}

TEST_CASE("a seventh call while six are carried is refused by the transport and told when to come back",
          "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		const size_t seats = httpd::carry::seatsOf(httpd::carry::Call);
		CHECK(seats == 6u);
		holdJobs() = true;
		httpd::carry::setPointHookForTest(&holdCallJobs);

		std::vector<Exchange *> carried;
		for (size_t i = 0; i < seats; ++i)
		{
			carried.push_back(new Exchange(serving.port, post(calling("echo"), callOf("echo"))));
			REQUIRE(carried.back()->sent());
		}
		REQUIRE(soon([]() { return heldJobs() == 6; }));
		CHECK(httpd::carry::seatsTaken(httpd::carry::Call) == seats);

		const Reply over = ask(serving.port, post(calling("echo"), callOf("echo")));
		CHECK(over.code == 503);
		CHECK(over.field("Retry-After") == "5");
		CHECK(over.field("Content-Type") == "application/problem+json");
		CHECK(problemOf(over.body) == "too-many-calls");
		// let in, and only then without a seat
		CHECK(verified() == (int) seats + 1);

		/* Let go at once, the six meet the endpoint's own limit: it runs four
		   tools at once and tells a call on top of them the box is busy, which
		   reaches no tool. */
		holdJobs() = false;
		int ran = 0;
		for (size_t i = 0; i < carried.size(); ++i)
		{
			const Reply r = carried[i]->reply();
			CHECK(r.code == 200);
			if (!mcpfake::parsed(r.body)["result"]["isError"].asBool())
				++ran;
			delete carried[i];
		}
		httpd::carry::setPointHookForTest(NULL);
		CHECK(ran >= (int) httpd::mcp::limits().max_running_calls);
		CHECK(tools().calls() == ran);
	}
}

TEST_CASE("a tool that takes its time holds up no other request, not even where one thread serves them all",
          "[mcp][mcp-wire]")
{
	// what the other request reads
	FakeSystemSource box;
	InstalledSystemSource installed(&box);
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		CaseWiring wired;
		Exchange slow(serving.port, post(calling("hold"), callOf("hold")));
		REQUIRE(slow.sent());
		REQUIRE(soon([]() { return tools().holding() == 1; }));

		const int64_t from = wireNowMs();
		const Reply info = ask(serving.port, "GET /api/v1/system/info HTTP/1.0\r\nHost: box\r\n\r\n");
		CHECK(info.code == 200);
		CHECK(wireNowMs() - from < 1000);
		CHECK(ask(serving.port, post(calling("echo"), callOf("echo"))).code == 200);
		CHECK(tools().holding() == 1);

		tools().release();
		const Reply answered = slow.reply();
		CHECK(answered.code == 200);
		CHECK(mcpfake::parsed(answered.body)["result"]["structuredContent"]["held"].asBool());
	}
}

TEST_CASE("a stop while a tool runs writes nothing more on its call and holds up no other stream", "[mcp][mcp-wire]")
{
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 100, kModes[m]);
		CaseWiring wired;
		callFd() = -1;
		callWrites() = 0;
		httpd::carry::setPointHookForTest(&noteCallJob);
		httpd::carry::setWriterForTest(&countCallWrites);

		Exchange call(serving.port, post(calling("hold"), callOf("hold")));
		REQUIRE(call.sent());
		REQUIRE(soon([]() { return tools().holding() == 1; }));
		WireStream events(serving.port);
		REQUIRE(events.ok());
		REQUIRE(events.code() == 200);

		pthread_t stopper;
		REQUIRE(pthread_create(&stopper, NULL, &stopServer, NULL) == 0);
		// the event stream ends while the tool is still running
		CHECK(events.closedWithin(2000));
		CHECK(tools().holding() == 1);
		// the call's connection with it, and nothing on it
		CHECK(call.closedEmpty(2000));
		CHECK_FALSE(httpd::mcp::installed(NULL));

		tools().release();
		pthread_join(stopper, NULL);
		CHECK(soon([]() { return httpd::carry::running() == 0; }));
		CHECK(callFd().load() >= 0);
		CHECK(callWrites().load() == 0);
		CHECK(soon([]() { return httpd::mcp::runningCalls() == 0; }));
	}
}

TEST_CASE("after a restart of the web server /mcp is wired to the box's tools again and answers", "[mcp][mcp-wire]")
{
	HomeAccess access(httpd::mcp::ScopeRead);
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		for (int start = 0; start < 2; ++start)
		{
			INFO("start " << start + 1);
			WireServer serving(4, 5000, kModes[m]);
			CHECK(httpd::mcp::installed(NULL));
			const Reply r = ask(serving.port, post(modern("tools/list", access.token), listing()));
			CHECK(r.code == 200);
			CHECK(mcpfake::errorCode(r.body) == 0);
			CHECK(mcpfake::parsed(r.body)["result"]["tools"].size() > 0u);
		}
		CHECK_FALSE(httpd::mcp::installed(NULL));
	}
}

TEST_CASE("a start of the web server after the drain at the end of the program leaves /mcp shut",
          "[mcp][mcp-wire][mcp-drain]")
{
	HomeAccess access(httpd::mcp::ScopeRead);
	// on a box the end is for good; the cases after this one need /mcp back
	struct Reopen
	{
		~Reopen() { httpd::mcp::reopenCallsForTest(); }
	} reopen;
	mcpfake::StderrLines said;
	REQUIRE(said.ok());
	{
		WireServer serving;
		REQUIRE(httpd::mcp::installed(NULL));
		CHECK(said.count("httpd: /mcp wired with ", " tools") == 1u);
		REQUIRE(httpd::mcp::drain(1000));
		CHECK_FALSE(httpd::mcp::installed(NULL));
		const Reply r = ask(serving.port, post(modern("tools/list", access.token), listing()));
		CHECK(r.code == 404);
		CHECK(problemOf(r.body) == "no-such-route");
	}
	// the stop and the start the server takes, as a change of its settings does while the program ends
	WireServer again;
	CHECK_FALSE(httpd::mcp::installed(NULL));
	CHECK(said.count("httpd: /mcp wired with ") == 1u);
	const Reply r = ask(again.port, post(modern("tools/list", access.token), listing()));
	CHECK(r.code == 404);
	CHECK(problemOf(r.body) == "no-such-route");
}

TEST_CASE("nothing but the token of an AI client lets a request into /mcp, and only a wrong one counts",
          "[mcp][mcp-wire]")
{
	HomeAccess access(httpd::mcp::ScopeRead);
	const std::string api_token = "00112233445566778899aabbccddeeff";
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		httpd::mcp::forgetRatesForTest();
		REQUIRE(httpd::addApiToken(httpd::tokenLookupPrefix(api_token), httpd::hashSecret(api_token, 2000),
		                           httpd::AuthLevel::System));
		const std::string session = httpd::openSessionForTest(httpd::loginInEffect().username);
		REQUIRE_FALSE(session.empty());
		const std::string cookie = std::string(httpd::sessionCookieName()) + "=" + session;
		{
			// both are credentials of the API
			Fields f;
			add(f, "Host", "box");
			add(f, "Cookie", cookie);
			CHECK(ask(serving.port, bodiless("GET", f, "/api/v1/ai/clients")).code == 200);
			f = with(without(f, "Cookie"), "Authorization", "Bearer " + api_token);
			CHECK(ask(serving.port, bodiless("GET", f, "/api/v1/ai/clients")).code == 200);
		}

		const Fields none = modern("server/discover", "");
		Reply r = ask(serving.port, withheld(none, 64));
		CHECK(refusedUnread(r, 401));
		CHECK(r.field("WWW-Authenticate") == "Bearer");
		r = ask(serving.port, withheld(with(none, "Cookie", cookie), 64));
		CHECK(refusedUnread(r, 401));
		CHECK(r.field("WWW-Authenticate") == "Bearer");
		r = ask(serving.port, withheld(none, 64, "POST", std::string("/mcp?") + httpd::queryTokenName() + "=" + access.token));
		CHECK(refusedUnread(r, 401));
		r = ask(serving.port, withheld(none, 64, "POST", "/mcp?access_token=" + access.token));
		CHECK(refusedUnread(r, 401));
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);

		// a token of the API is a token, and a wrong one here
		r = ask(serving.port, withheld(modern("server/discover", api_token), 64));
		CHECK(refusedUnread(r, 401));
		CHECK(r.field("WWW-Authenticate") == "Bearer error=\"invalid_token\"");
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 1u);

		r = ask(serving.port, post(modern("server/discover", access.token), discover()));
		CHECK(r.code == 200);
		CHECK(httpd::mcp::wrongTokenSendersForTest() == 0u);
		REQUIRE(httpd::closeSession(session));
		httpd::forgetApiTokens();
	}
}

TEST_CASE("a token of /mcp opens nothing under /api/v1, not even the routes that manage it", "[mcp][mcp-wire]")
{
	HomeAccess access(httpd::mcp::kAllScopes);
	for (size_t m = 0; m < kModeCount; ++m)
	{
		INFO(modeName(kModes[m]));
		WireServer serving(4, 5000, kModes[m]);
		Fields f;
		add(f, "Host", "box");
		add(f, "Authorization", "Bearer " + access.token);

		const Reply listed = ask(serving.port, bodiless("GET", f, "/api/v1/ai/clients"));
		CHECK(listed.code != 200);
		CHECK((listed.code == 401 || listed.code == 403));
		CHECK(listed.body.find("\"clients\"") == std::string::npos);

		const Reply made = ask(serving.port, post(with(f, "Content-Type", "application/json"),
		                                          "{\"name\":\"by a token of mcp\",\"scopes\":\"read\"}",
		                                          "/api/v1/ai/clients"));
		CHECK(made.code != 201);
		CHECK((made.code == 401 || made.code == 403));
		CHECK(httpd::mcp::listClients().size() == 1u);

		// where it is a token, it is taken
		CHECK(ask(serving.port, post(modern("server/discover", access.token), discover())).code == 200);
	}
}
