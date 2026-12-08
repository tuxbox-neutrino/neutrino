/*
 * test_dvbstring.cpp - the conversion of DVB text to UTF-8
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * convertDVBUTF8 turns the text of service information and of CI modules
 * into UTF-8: a table selector in front, one or two bytes a character.
 * These cases drive the shipped object.
 */

#include "support/catch.hpp"

#include <string>
#include <vector>

#include <eitd/edvbstring.h>

namespace
{

// The text sits at the very end of its own allocation, so a read behind it
// is one a memory checker reports.
std::string convert(const std::vector<unsigned char> &bytes)
{
	std::vector<char> exact(bytes.begin(), bytes.end());
	return convertDVBUTF8(exact.data(), (int) exact.size(), 0);
}

} // namespace

TEST_CASE("text without a table byte passes as it is", "[dvbstring]")
{
	REQUIRE(convert({'M', 'e', 'n', 'u'}) == "Menu");
}

TEST_CASE("the one byte table selector names an ISO 8859 table", "[dvbstring]")
{
	// 0x05 selects ISO 8859-9, where 0xFC is u with diaeresis
	REQUIRE(convert({0x05, 'M', 'e', 'n', 0xFC}) == "Men\xC3\xBC");
}

TEST_CASE("the three byte table selector names an ISO 8859 table", "[dvbstring]")
{
	// 0x10 0x00 0x01 selects ISO 8859-1
	REQUIRE(convert({0x10, 0x00, 0x01, 'M', 'e', 'n', 0xFC}) == "Men\xC3\xBC");
}

TEST_CASE("a three byte table selector cut short gives no text", "[dvbstring]")
{
	REQUIRE(convert({0x10}) == "");
	REQUIRE(convert({0x10, 0x00}) == "");
	// whole, with nothing behind it
	REQUIRE(convert({0x10, 0x00, 0x01}) == "");
}

TEST_CASE("sixteen bit text is read in pairs", "[dvbstring]")
{
	REQUIRE(convert({0x11, 0x00, 'O', 0x00, 'K'}) == "OK");
	// a byte above 0x7F as the low and as the high half
	REQUIRE(convert({0x11, 0x00, 0xFC}) == "\xC3\xBC");
	REQUIRE(convert({0x11, 0xFF, 0x21}) == "\xEF\xBC\xA1");
}

TEST_CASE("sixteen bit text with a byte left over ends there", "[dvbstring]")
{
	REQUIRE(convert({0x11, 0x00, 'O', 0x00, 'K', 0x00}) == "OK");
	REQUIRE(convert({0x11, 0x00}) == "");
}

TEST_CASE("the line break code becomes a newline", "[dvbstring]")
{
	REQUIRE(convert({'a', 0x8A, 'b'}) == "a\nb");
	REQUIRE(convert({0x11, 0x00, 'a', 0x00, 0x8A, 0x00, 'b'}) == "a\nb");
}

TEST_CASE("text marked as UTF-8 passes as it is", "[dvbstring]")
{
	REQUIRE(convert({0x15, 'M', 'e', 'n', 0xC3, 0xBC}) == "Men\xC3\xBC");
}
