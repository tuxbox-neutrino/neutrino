/*
 * test_fileext.cpp - tests for the ending getFileExt() reads off a file name
 * and getUrlExt() off an address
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
 * The ending of a file or an address is what follows the last dot of the
 * last part of its path; a last part without a dot has none, whatever dots
 * the host or the folders hold. A file's last part ends at a question mark,
 * which a file named after an address keeps from the query, and a hash is
 * part of it. An address's path ends at the first question mark or hash and
 * starts at the first slash behind the host, which follows the scheme where
 * there is one.
 */

#include "support/catch.hpp"

#include <string>

#include <system/helpers.h>

namespace
{

std::string fileExt(const std::string &name)
{
	std::string n = name;
	return getFileExt(n);
}

} // namespace

TEST_CASE("an address takes its ending from the last part of its path", "[helpers][fileext]")
{
	CHECK(getUrlExt("https://host.tld/list.m3u") == "m3u");
	CHECK(getUrlExt("https://host.tld/epg/guide.xml.gz") == "gz");
	CHECK(getUrlExt("https://host.tld/list") == "");
	CHECK(getUrlExt("https://host.tld/logos/123") == "");
	CHECK(getUrlExt("http://127.0.0.1:8080/logo") == "");
	CHECK(getUrlExt("https://host.tld/logos/") == "");
	CHECK(getUrlExt("https://host.tld") == "");
	CHECK(getUrlExt("file:///tmp/pics.d/plain") == "");
	CHECK(getUrlExt("file:///tmp/pics.d/logo.png") == "png");
}

TEST_CASE("an address ends its path at the first question mark or hash", "[helpers][fileext]")
{
	CHECK(getUrlExt("https://host.tld/guide.xml?a=1?b=2") == "xml");
	CHECK(getUrlExt("https://host.tld/guide.xml?name=x.png") == "xml");
	CHECK(getUrlExt("https://host.tld/guide.xml?source=/feeds/daily.gz") == "xml");
	CHECK(getUrlExt("https://host.tld/guide.xml#part.2") == "xml");
	CHECK(getUrlExt("https://host.tld/guide.xml#/part/2.gz") == "xml");
	CHECK(getUrlExt("https://host.tld/get?file=list.m3u") == "");
	CHECK(getUrlExt("https://host.tld?x=a.b") == "");
}

TEST_CASE("an address without a scheme has its path behind the host", "[helpers][fileext]")
{
	// as a list or guide source may be entered
	CHECK(getUrlExt("host.tld/list.m3u?mode=tv") == "m3u");
	CHECK(getUrlExt("host.tld/get.php?f=/a/b.xml") == "php");
	CHECK(getUrlExt("127.0.0.1:8080") == "");
	CHECK(getUrlExt("host.tld") == "");
}

TEST_CASE("a file takes its ending from its last part", "[helpers][fileext]")
{
	CHECK(fileExt("/var/tuxbox/webtv/list.xml") == "xml");
	CHECK(fileExt("/var/tuxbox/webtv/list.XML") == "XML");
	CHECK(fileExt("/var/lists.d/plain") == "");
	CHECK(fileExt("updates/image.img") == "img");
	CHECK(fileExt("plain") == "");
	CHECK(fileExt("image.img") == "img");
	CHECK(fileExt("name.") == "");
	CHECK(fileExt("") == "");
	// a hash is part of a file's name
	CHECK(fileExt("/var/tuxbox/webtv/list#1.xml") == "xml");
	CHECK(fileExt("updates/image#1.img") == "img");
	CHECK(fileExt("/media/hdd/tv#1/list.xml") == "xml");
	CHECK(fileExt("/media/hdd/tv.1#2/list") == "");
	// a question mark in a folder ends nothing
	CHECK(fileExt("/media/hdd/what?/list.xml") == "xml");
}

TEST_CASE("a file named after an address ends its name at the query", "[helpers][fileext]")
{
	CHECK(fileExt("/var/update/image.img?v=1.2") == "img");
	CHECK(fileExt("/var/update/image.img?a=1?b=2.3") == "img");
}
