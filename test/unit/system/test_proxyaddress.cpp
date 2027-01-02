/*
 * test_proxyaddress.cpp - tests for the proxy address in http_proxy
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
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
 *
 * The programs Neutrino starts take their proxy from http_proxy. The cases
 * read the address with the URL parser of libcurl, which takes http_proxy
 * apart the same way.
 */

#include "support/catch.hpp"

#include <cstdlib>
#include <string>

#include <curl/curl.h>

#include <global.h>
#include <system/helpers.h>
#include <system/settings.h>

namespace
{

// One part of the address, decoded; empty when the address does not parse.
std::string partOf(const std::string &address, CURLUPart part)
{
	std::string got;
	char *text = NULL;
	CURLU *u = curl_url();
	if (curl_url_set(u, CURLUPART_URL, address.c_str(), 0) == CURLUE_OK
	    && curl_url_get(u, part, &text, CURLU_URLDECODE) == CURLUE_OK)
		got = text;
	curl_free(text);
	curl_url_cleanup(u);
	return got;
}

// The proxy settings, http_proxy and both spellings of no_proxy, put back
// after the case.
struct ProxyGuard
{
	std::string server, user, password, was, was_none, was_upper;
	bool had, had_none, had_upper;

	ProxyGuard() : had(getenv("http_proxy") != NULL), had_none(getenv("no_proxy") != NULL),
		had_upper(getenv("NO_PROXY") != NULL)
	{
		if (had)
			was = getenv("http_proxy");
		if (had_none)
			was_none = getenv("no_proxy");
		if (had_upper)
			was_upper = getenv("NO_PROXY");
		CSettingsTextGuard lock;
		server = g_settings.softupdate_proxyserver;
		user = g_settings.softupdate_proxyusername;
		password = g_settings.softupdate_proxypassword;
	}
	~ProxyGuard()
	{
		set(server, user, password);
		if (had)
			setenv("http_proxy", was.c_str(), 1);
		else
			unsetenv("http_proxy");
		if (had_none)
			setenv("no_proxy", was_none.c_str(), 1);
		else
			unsetenv("no_proxy");
		if (had_upper)
			setenv("NO_PROXY", was_upper.c_str(), 1);
		else
			unsetenv("NO_PROXY");
	}
	static void set(const std::string &s, const std::string &u, const std::string &p)
	{
		CSettingsTextGuard lock;
		g_settings.softupdate_proxyserver = s;
		g_settings.softupdate_proxyusername = u;
		g_settings.softupdate_proxypassword = p;
	}
};

} // namespace

TEST_CASE("a name and a password are read out of the proxy address as they were typed", "[helpers][proxyaddress]")
{
	const char *const typed[] = {
		"plain-1._~", "a#b", "a@b", "a/b", "a?b", "a\\b", "a b", "a&b=c+d", "100%", "\xc3\xa4\xc3\xb6",
	};
	for (size_t i = 0; i < sizeof(typed) / sizeof(typed[0]); ++i)
	{
		INFO("typed: " << typed[i]);
		const std::string address = proxyAddress("proxy.example.org:8080", typed[i], typed[i]);
		CHECK(partOf(address, CURLUPART_USER) == typed[i]);
		CHECK(partOf(address, CURLUPART_PASSWORD) == typed[i]);
		CHECK(partOf(address, CURLUPART_HOST) == "proxy.example.org");
		CHECK(partOf(address, CURLUPART_PORT) == "8080");
	}
}

TEST_CASE("a colon in a password stays a part of it", "[helpers][proxyaddress]")
{
	const std::string address = proxyAddress("proxy.example.org:8080", "name", "a:b");
	CHECK(partOf(address, CURLUPART_USER) == "name");
	CHECK(partOf(address, CURLUPART_PASSWORD) == "a:b");
}

TEST_CASE("a value typed percent-encoded goes into the proxy address as it is", "[helpers][proxyaddress]")
{
	CHECK(proxyAddress("proxy:3128", "na%40me", "pa%23ss") == "http://na%40me:pa%23ss@proxy:3128");
}

TEST_CASE("a plain name and password go into the proxy address as they are", "[helpers][proxyaddress]")
{
	CHECK(proxyAddress("proxy:3128", "name", "Pass-1._~") == "http://name:Pass-1._~@proxy:3128");
}

TEST_CASE("without a name there is no password, and without a server no proxy address", "[helpers][proxyaddress]")
{
	CHECK(proxyAddress("proxy:3128", "", "secret") == "http://proxy:3128");
	CHECK(proxyAddress("", "name", "secret") == "");
}

TEST_CASE("http_proxy follows the proxy settings", "[helpers][proxyaddress]")
{
	ProxyGuard guard;

	ProxyGuard::set("proxy:3128", "name", "a#b");
	exportProxySettings();
	const char *now = getenv("http_proxy");
	REQUIRE(now != NULL);
	CHECK(std::string(now) == "http://name:a%23b@proxy:3128");

	ProxyGuard::set("", "name", "a#b");
	exportProxySettings();
	CHECK(getenv("http_proxy") == NULL);
}

TEST_CASE("no_proxy names the box itself", "[helpers][proxyaddress]")
{
	ProxyGuard guard;
	unsetenv("no_proxy");
	unsetenv("NO_PROXY");

	ProxyGuard::set("proxy:3128", "", "");
	exportProxySettings();
	const char *now = getenv("no_proxy");
	REQUIRE(now != NULL);
	CHECK(std::string(now) == "localhost,127.0.0.1");
}

TEST_CASE("a no_proxy the environment brought stays as it is", "[helpers][proxyaddress]")
{
	ProxyGuard guard;
	setenv("no_proxy", "192.168.0.1", 1);

	ProxyGuard::set("proxy:3128", "", "");
	exportProxySettings();
	const char *now = getenv("no_proxy");
	REQUIRE(now != NULL);
	CHECK(std::string(now) == "192.168.0.1");
}

TEST_CASE("a NO_PROXY the environment brought is not hidden", "[helpers][proxyaddress]")
{
	ProxyGuard guard;
	unsetenv("no_proxy");
	setenv("NO_PROXY", "192.168.0.1", 1);

	ProxyGuard::set("proxy:3128", "", "");
	exportProxySettings();
	CHECK(getenv("no_proxy") == NULL);
	const char *now = getenv("NO_PROXY");
	REQUIRE(now != NULL);
	CHECK(std::string(now) == "192.168.0.1");
}
