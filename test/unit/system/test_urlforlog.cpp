/*
 * test_urlforlog.cpp - tests for the form an address takes in a log line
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
 */

#include "support/catch.hpp"

#include <system/urlforlog.h>

TEST_CASE("an address in a log line keeps scheme, host and port", "[urlforlog]")
{
	CHECK(urlForLog("https://example.org") == "https://example.org");
	CHECK(urlForLog("https://example.org/") == "https://example.org");
	CHECK(urlForLog("http://192.0.2.6:8080/x") == "http://192.0.2.6:8080");
	CHECK(urlForLog("http://[2001:db8::1]:8080/x") == "http://[2001:db8::1]:8080");
	CHECK(urlForLog("http://[2001:db8::1]/x") == "http://[2001:db8::1]");
	CHECK(urlForLog("HTTP://example.org/x") == "HTTP://example.org");
	CHECK(urlForLog("socks5h://my_proxy-1:1080") == "socks5h://my_proxy-1:1080");
	CHECK(urlForLog("proxy:3128") == "proxy:3128");
	CHECK(urlForLog("proxy") == "proxy");
	CHECK(urlForLog("") == "");
}

TEST_CASE("an address in a log line leaves out path, query and fragment", "[urlforlog]")
{
	// a login or a key can stand in the path as well
	CHECK(urlForLog("http://example.org:8080/live/user/pass/1.ts") == "http://example.org:8080");
	CHECK(urlForLog("example.org/user/pass") == "example.org");
	CHECK(urlForLog("https://example.org/a?api_key=1&q=b") == "https://example.org");
	CHECK(urlForLog("https://example.org?api_key=1") == "https://example.org");
	CHECK(urlForLog("https://example.org#b?c") == "https://example.org");
	CHECK(urlForLog("https://example.org/a?to=http://example.net/") == "https://example.org");
}

TEST_CASE("an address in a log line leaves out user and password", "[urlforlog]")
{
	CHECK(urlForLog("http://user:pass@192.0.2.6:8080/x?api_key=1#f") == "http://192.0.2.6:8080");
	CHECK(urlForLog("http://user@192.0.2.6/x") == "http://192.0.2.6");
	CHECK(urlForLog("http://us@er:p@ss@192.0.2.6/x") == "http://192.0.2.6");
	CHECK(urlForLog("http://user:pass@192.0.2.6") == "http://192.0.2.6");
	CHECK(urlForLog("user:pass@proxy:3128") == "proxy:3128");
	CHECK(urlForLog("user:pass@192.0.2.6/x?to=http://example.net/") == "192.0.2.6");
	CHECK(urlForLog("http://user:pass@[2001:db8::1]:8080/x") == "http://[2001:db8::1]:8080");
}

TEST_CASE("an address that cannot be read for certain is not shown", "[urlforlog]")
{
	// one or three slashes behind the scheme, which curl takes for two
	CHECK(urlForLog("https:/user:pass@example.org/x") == "...");
	CHECK(urlForLog("https:///user:pass@example.org/x") == "https://...");
	CHECK(urlForLog("https:///example.org/user/pass") == "https://...");
	// no scheme we know: a user or a key, with // as the start of its password
	CHECK(urlForLog("key123://x@proxy.example:3128") == "...");
	CHECK(urlForLog("key123://proxy.example:3128") == "...");
	CHECK(urlForLog("key123://proxy.example") == "...");
	CHECK(urlForLog("httpkey://x@proxy.example:3128") == "...");
	CHECK(urlForLog("htt://x@proxy.example:3128") == "...");
	// a password with one of / ? # as it is, which ends the host for curl too
	CHECK(urlForLog("http://user:pa/ss@192.0.2.6/x") == "http://...");
	CHECK(urlForLog("http://user:12/ss@192.0.2.6/x") == "http://...");
	CHECK(urlForLog("http://user:12?ss@192.0.2.6/x") == "http://...");
	CHECK(urlForLog("http://user:12#ss@192.0.2.6/x") == "http://...");
	CHECK(urlForLog("user:12/ss@proxy:3128") == "...");
	CHECK(urlForLog("user:pa://ss@proxy:3128") == "...");
	// an address without a host, or with a port that is none
	CHECK(urlForLog("http://") == "http://...");
	CHECK(urlForLog("http://user:pass@/x") == "http://...");
	CHECK(urlForLog("user:pass") == "...");
	CHECK(urlForLog("user:") == "...");
	CHECK(urlForLog("user:123456") == "...");
	CHECK(urlForLog("://user:pass") == "...");
	CHECK(urlForLog("http://[2001:db8::1") == "http://...");
	CHECK(urlForLog("http://[]:80") == "http://...");
	CHECK(urlForLog("http://[2001:db8::1]pass") == "http://...");
}

TEST_CASE("an address puts nothing into a log line that ends it", "[urlforlog]")
{
	CHECK(urlForLog("http://example.org\nuser/x") == "http://...");
	CHECK(urlForLog("example.org\r\n") == "...");
	CHECK(urlForLog("ht\ntp://example.org") == "...");
	CHECK(urlForLog("http://example.org/a\nb") == "http://example.org");
	CHECK(urlForLog(std::string("http://exa\0mple.org/", 20)) == "http://...");
	CHECK(urlForLog(" http://user:pass@example.org") == "...");
}
