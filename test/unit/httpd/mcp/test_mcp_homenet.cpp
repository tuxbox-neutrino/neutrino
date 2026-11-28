/*
 * test_mcp_homenet.cpp - the home network rule of /mcp, without a socket
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * The rule is handed the address of the far end, the headers and a
 * configuration, and the cases hand it each on its own. The addresses are
 * the loopback and the ranges kept for documentation; a network of the home
 * is one of those put into lan_read, as an owner puts the network of a VPN
 * there.
 */

#include "support/catch.hpp"

#include "httpd/http.h"
#include "httpd/netmatch.h"
#include "httpd/webconfig.h"
#include "httpd/mcp/homenet.h"

#include <map>
#include <string>
#include <vector>

using httpd::mcp::HomeNetwork;
using httpd::mcp::homeNetworkOf;

namespace
{

typedef std::map<std::string, std::string> Headers;

httpd::NetPrefix prefix(const char *text)
{
	httpd::NetPrefix p;
	REQUIRE(httpd::parsePrefix(text, &p));
	return p;
}

// The shipped list and, as the home of these cases, 192.0.2.0/24 and 2001:db8:1::/48.
httpd::WebConfig home()
{
	httpd::WebConfig c = httpd::defaultWebConfig();
	REQUIRE_FALSE(c.lan_read.empty());
	c.lan_read.push_back(prefix("192.0.2.0/24"));
	c.lan_read.push_back(prefix("2001:db8:1::/48"));
	return c;
}

Headers plain()
{
	Headers h;
	h["Host"] = "box";
	h["Content-Type"] = "application/json";
	return h;
}

} // namespace

TEST_CASE("the home network is the networks the box lets read without a password", "[mcp][homenet]")
{
	const httpd::WebConfig c = home();
	CHECK(homeNetworkOf("192.0.2.20", plain(), c) == HomeNetwork::Home);
	CHECK(homeNetworkOf("2001:db8:1::20", plain(), c) == HomeNetwork::Home);
	CHECK(homeNetworkOf("127.0.0.1", plain(), c) == HomeNetwork::Home);
	CHECK(homeNetworkOf("::1", plain(), c) == HomeNetwork::Home);

	CHECK(homeNetworkOf("198.51.100.7", plain(), c) == HomeNetwork::Outside);
	CHECK(homeNetworkOf("203.0.113.9", plain(), c) == HomeNetwork::Outside);
	CHECK(homeNetworkOf("2001:db8:2::1", plain(), c) == HomeNetwork::Outside);
	// nothing that is not an address is anywhere
	CHECK(homeNetworkOf("", plain(), c) == HomeNetwork::Outside);
	CHECK(homeNetworkOf("box", plain(), c) == HomeNetwork::Outside);
}

TEST_CASE("an empty list of the home network takes nobody, the loopback included", "[mcp][homenet]")
{
	httpd::WebConfig c = home();
	c.lan_read.clear();
	CHECK(homeNetworkOf("127.0.0.1", plain(), c) == HomeNetwork::Outside);
	CHECK(homeNetworkOf("192.0.2.20", plain(), c) == HomeNetwork::Outside);

	// narrowed by the owner to one network, what the shipped list held is out
	c.lan_read.push_back(prefix("192.0.2.0/25"));
	CHECK(homeNetworkOf("192.0.2.20", plain(), c) == HomeNetwork::Home);
	CHECK(homeNetworkOf("192.0.2.200", plain(), c) == HomeNetwork::Outside);
	CHECK(homeNetworkOf("127.0.0.1", plain(), c) == HomeNetwork::Outside);
}

TEST_CASE("a request that says it was forwarded is refused, whatever it says and in any spelling", "[mcp][homenet]")
{
	const httpd::WebConfig c = home();
	const char *const names[] = {
		"X-Forwarded-For", "x-forwarded-for", "Forwarded", "FORWARDED", "X-Real-IP", "x-real-ip",
		"X-Forwarded-Host", "X-Forwarded-Proto", "x-FORWARDED-proto",
		"Via", "VIA", "X-Forwarded-Server", "x-forwarded-port", "CF-Connecting-IP", "cf-connecting-ip",
		"True-Client-IP", "TRUE-CLIENT-IP",
		// every name that begins as the X-Forwarded- ones do, whatever proxy wrote it
		"X-Forwarded-Hostname", "X-Forwarded-Ssl", "x-forwarded-prefix", "X-Forwarded-"
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
	{
		INFO(names[i]);
		Headers h = plain();
		h[names[i]] = "192.0.2.30";
		CHECK(homeNetworkOf("192.0.2.20", h, c) == HomeNetwork::Forwarded);
		h[names[i]] = "";
		CHECK(homeNetworkOf("192.0.2.20", h, c) == HomeNetwork::Forwarded);
	}
	// a name that only looks like one of them is none
	const char *const others[] = {
		"Forwarded-By", "X-Forwarded", "X-Forwardedfor", "Via-Proxy", "X-Via", "CF-Ray", "True-Client"
	};
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
	{
		INFO(others[i]);
		Headers h = plain();
		h[others[i]] = "192.0.2.30";
		CHECK(homeNetworkOf("192.0.2.20", h, c) == HomeNetwork::Home);
	}
}

TEST_CASE("a proxy is not the home network, and behind one the loopback is not either", "[mcp][homenet]")
{
	httpd::WebConfig c = home();
	c.trusted_proxies.push_back(prefix("192.0.2.10/32"));
	// the proxy itself, inside lan_read
	CHECK(homeNetworkOf("192.0.2.10", plain(), c) == HomeNetwork::Proxy);
	// the loopback, which a proxy on the box sends every request from
	CHECK(homeNetworkOf("127.0.0.1", plain(), c) == HomeNetwork::Proxy);
	CHECK(homeNetworkOf("::1", plain(), c) == HomeNetwork::Proxy);
	CHECK(homeNetworkOf("::ffff:127.0.0.1", plain(), c) == HomeNetwork::Proxy);
	// another address of the home network is still itself
	CHECK(homeNetworkOf("192.0.2.20", plain(), c) == HomeNetwork::Home);

	// a proxy line the file named and that could not be read is a proxy configured
	httpd::WebConfig named = home();
	named.trusted_proxies_named = true;
	CHECK(homeNetworkOf("127.0.0.1", plain(), named) == HomeNetwork::Proxy);
	CHECK(homeNetworkOf("192.0.2.20", plain(), named) == HomeNetwork::Home);

	// with no proxy configured the loopback is the box's own
	CHECK(homeNetworkOf("127.0.0.1", plain(), home()) == HomeNetwork::Home);
}

TEST_CASE("the rule asks the address first, so a forwarded request from outside is outside", "[mcp][homenet]")
{
	httpd::WebConfig c = home();
	c.trusted_proxies.push_back(prefix("203.0.113.0/24"));
	Headers h = plain();
	h["X-Forwarded-For"] = "192.0.2.20";
	CHECK(homeNetworkOf("203.0.113.9", h, c) == HomeNetwork::Outside);
	CHECK(homeNetworkOf("192.0.2.20", h, c) == HomeNetwork::Forwarded);
}

TEST_CASE("every way of not being the home network is answered alike", "[mcp][homenet]")
{
	const httpd::Response r = httpd::mcp::homeNetworkRefusal();
	CHECK(r.code == 403);
	CHECK(r.content_type == "application/problem+json");
	CHECK(r.body.find("\"type\":\"/errors/not-permitted\"") != std::string::npos);
	CHECK(r.body.find("home network only") != std::string::npos);
	bool no_store = false;
	for (size_t i = 0; i < r.headers.size(); ++i)
		no_store = no_store || (r.headers[i].first == "Cache-Control" && r.headers[i].second == "no-store");
	CHECK(no_store);
}
