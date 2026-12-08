/*
 * test_camtext.cpp - the text of a CI module as lines of UTF-8
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * camtext turns the text a module sends for its menus into lines: the
 * selector in front holds for every line, the break code splits them, and
 * what is no character is left out. These cases drive the shipped object.
 */

#include "support/catch.hpp"

#include <cstring>
#include <string>
#include <vector>

#include <gui/cam/cam_text.h>

namespace
{

typedef std::vector<std::string> Lines;

// The text sits at the very end of its own allocation, so a read behind it
// is one a memory checker reports.
Lines linesOf(const std::vector<unsigned char> &bytes, bool cut_at_end = false)
{
	std::vector<char> exact(bytes.begin(), bytes.end());
	return camtext::lines(exact.data(), exact.size(), cut_at_end);
}

// A field the way a module message carries it: zero behind the text.
Lines fieldOf(const std::vector<unsigned char> &bytes, size_t size)
{
	std::vector<char> field(size, 0);
	if (!bytes.empty())
		memcpy(field.data(), bytes.data(), bytes.size());
	return camtext::fieldLines(field.data(), field.size());
}

} // namespace

TEST_CASE("T1: text without a selector is one line", "[gui][camtext]")
{
	REQUIRE(linesOf({'M', 'e', 'n', 'u'}) == Lines{"Menu"});
	// the table of today's menus: a byte above 0x9F is the character of that number
	REQUIRE(linesOf({'M', 'e', 'n', 0xFC}) == Lines{"Men\xC3\xBC"});
}

TEST_CASE("T2: no text gives no line", "[gui][camtext]")
{
	REQUIRE(linesOf({}).empty());
	REQUIRE(camtext::lines(NULL, 4).empty());
	// a zero byte in front ends the text before it began
	REQUIRE(linesOf({0x00, 'a'}).empty());
	// a selector with nothing behind it
	REQUIRE(linesOf({0x05}).empty());
	REQUIRE(linesOf({0x11}).empty());
	REQUIRE(linesOf({0x15}).empty());
}

TEST_CASE("T3: the selector holds for every line", "[gui][camtext]")
{
	// 0x05 selects ISO 8859-9, where 0xFD is the dotless i: U+0131
	REQUIRE(linesOf({0x05, 0xFD, 0x8A, 0xFD}) == Lines{"\xC4\xB1", "\xC4\xB1"});
	// the three byte form, ISO 8859-9 again
	REQUIRE(linesOf({0x10, 0x00, 0x09, 0xFD, 0x8A, 0xFD}) == Lines{"\xC4\xB1", "\xC4\xB1"});
}

TEST_CASE("T4: the break code splits the line in every coding", "[gui][camtext]")
{
	REQUIRE(linesOf({'a', 0x8A, 'b'}) == Lines{"a", "b"});
	// 0x01 selects ISO 8859-5, for which the conversion makes a blank of the break
	REQUIRE(linesOf({0x01, 'a', 0x8A, 'b'}) == Lines{"a", "b"});
	// two bytes a character: the code plain and in the private area
	REQUIRE(linesOf({0x11, 0x00, 'a', 0x00, 0x8A, 0x00, 'b', 0xE0, 0x8A, 0x00, 'c'}) == Lines{"a", "b", "c"});
	// UTF-8: the same two characters
	REQUIRE(linesOf({0x15, 'a', 0xC2, 0x8A, 'b', 0xEE, 0x82, 0x8A, 'c'}) == Lines{"a", "b", "c"});
	// a plain newline breaks as well
	REQUIRE(linesOf({'a', '\n', 'b'}) == Lines{"a", "b"});
}

TEST_CASE("T5: a three byte selector cut short gives no line", "[gui][camtext]")
{
	REQUIRE(linesOf({0x10}).empty());
	REQUIRE(linesOf({0x10, 0x00}).empty());
	// whole, with nothing behind it
	REQUIRE(linesOf({0x10, 0x00, 0x01}).empty());
}

TEST_CASE("T6: a zero byte ends a text of one byte characters", "[gui][camtext]")
{
	REQUIRE(linesOf({'a', 'b', 0x00, 'c'}) == Lines{"ab"});
	REQUIRE(linesOf({0x15, 'a', 'b', 0x00, 'c'}) == Lines{"ab"});
	// the zero byte in the table number belongs to the selector
	REQUIRE(linesOf({0x10, 0x00, 0x01, 'a', 0xFC, 0x00, 'c'}) == Lines{"a\xC3\xBC"});
}

TEST_CASE("T7: two byte characters keep their zero bytes", "[gui][camtext]")
{
	REQUIRE(linesOf({0x11, 0x00, 'O', 0x00, 'K'}) == Lines{"OK"});
	// a low byte above 0x7F: a with diaeresis
	REQUIRE(linesOf({0x11, 0x00, 0xE4}) == Lines{"\xC3\xA4"});
	REQUIRE(linesOf({0x11, 0x20, 0xAC}) == Lines{"\xE2\x82\xAC"});
	// a high byte above 0x7F: the fullwidth A is U+FF21
	REQUIRE(linesOf({0x11, 0xFF, 0x21}) == Lines{"\xEF\xBC\xA1"});
}

TEST_CASE("T8: a zero byte that ends two byte text is put back", "[gui][camtext]")
{
	// U+0041, then U+0100: its low byte looks like the fill of the field
	REQUIRE(fieldOf({0x11, 0x00, 'A', 0x01, 0x00}, 16) == Lines{"A\xC4\x80"});
	REQUIRE(linesOf({0x11, 0x00, 'A', 0x01}) == Lines{"A\xC4\x80"});
}

TEST_CASE("T9: half a character at the end of the field is dropped", "[gui][camtext]")
{
	// the field is full: the last byte is the first half of a character
	REQUIRE(fieldOf({0x11, 0x00, 'A', 0x00, 'B', 0x00, 'C', 0x01}, 8) == Lines{"ABC"});
	// one byte free at the end is the end mark, the text still reaches it
	REQUIRE(fieldOf({0x11, 0x00, 'A', 0x00, 'B', 0x00, 'C', 0x01}, 9) == Lines{"ABC"});
	// two bytes free: the zero byte was part of the text
	REQUIRE(fieldOf({0x11, 0x00, 'A', 0x00, 'B', 0x00, 'C', 0x01}, 10) == Lines{"ABC\xC4\x80"});
}

TEST_CASE("T10: bytes that form no character are left out", "[gui][camtext]")
{
	// a sequence cut off at the end
	REQUIRE(linesOf({0x15, 'a', 0xC3}) == Lines{"a"});
	REQUIRE(linesOf({0x15, 'a', 0xE2, 0x82}) == Lines{"a"});
	// a byte that starts nothing, a stray second byte
	REQUIRE(linesOf({0x15, 'a', 0xFF, 'b', 0x80, 'c'}) == Lines{"abc"});
	// a first byte without its second
	REQUIRE(linesOf({0x15, 'a', 0xC3, 'b'}) == Lines{"ab"});
	// one near the end that is not followed by its own bytes
	REQUIRE(linesOf({0x15, 'a', 0xE2, 'b'}) == Lines{"ab"});
	REQUIRE(linesOf({0x15, 'a', 0xF0, 0x9F, 'b'}) == Lines{"ab"});
	// a longer form than the character needs
	REQUIRE(linesOf({0x15, 'a', 0xC0, 0x80, 'b'}) == Lines{"ab"});
}

TEST_CASE("T11: control codes are left out", "[gui][camtext]")
{
	// emphasis on and off, in each coding
	REQUIRE(linesOf({'a', 0x86, 'b', 0x87}) == Lines{"ab"});
	REQUIRE(linesOf({0x11, 0x00, 'a', 0x00, 0x86, 0x00, 'b', 0xE0, 0x87}) == Lines{"ab"});
	REQUIRE(linesOf({0x15, 'a', 0xC2, 0x86, 'b', 0xEE, 0x82, 0x87}) == Lines{"ab"});
	// a carriage return goes, a tab becomes a blank
	REQUIRE(linesOf({'a', '\r', '\n', 'b', '\t', 'c'}) == Lines{"a", "b c"});
}

TEST_CASE("T12: blanks at the end of a line and empty lines at both ends go", "[gui][camtext]")
{
	REQUIRE(linesOf({0x8A, 'a', ' ', ' ', 0x8A, 0x8A, ' ', 'b', 0x8A, ' ', 0x8A}) == Lines{"a", "", " b"});
	REQUIRE(linesOf({' ', 0x8A, ' '}).empty());
}

TEST_CASE("T13: the length of a field ends at its last byte that is not zero", "[gui][camtext]")
{
	const char filled[8] = {'M', 'e', 'n', 'u', 0, 0, 0, 0};
	REQUIRE(camtext::fieldLength(filled, sizeof(filled)) == 4);

	const char inner[8] = {0x11, 0, 'O', 0, 'K', 0, 0, 0};
	REQUIRE(camtext::fieldLength(inner, sizeof(inner)) == 5);

	const char empty[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	REQUIRE(camtext::fieldLength(empty, sizeof(empty)) == 0);

	const char full[4] = {'f', 'u', 'l', 'l'};
	REQUIRE(camtext::fieldLength(full, sizeof(full)) == 4);

	REQUIRE(camtext::fieldLength(NULL, 8) == 0);
}

TEST_CASE("T14: a field is read up to its length", "[gui][camtext]")
{
	REQUIRE(fieldOf({'M', 'e', 'n', 0xFC}, 255) == Lines{"Men\xC3\xBC"});
	REQUIRE(fieldOf({0x10, 0x00, 0x01, 'M', 'e', 'n', 0xFC}, 255) == Lines{"Men\xC3\xBC"});
	REQUIRE(fieldOf({0x11, 0x00, 'M', 0x00, 0xFC}, 255) == Lines{"M\xC3\xBC"});
	REQUIRE(fieldOf({}, 255).empty());
	// a field without a free byte at its end
	REQUIRE(fieldOf({'f', 'u', 'l', 'l'}, 4) == Lines{"full"});
}

TEST_CASE("T15: lines join with what stands between them", "[gui][camtext]")
{
	REQUIRE(camtext::joined(Lines{"a", "b", "c"}, "\n") == "a\nb\nc");
	REQUIRE(camtext::joined(Lines{"a"}, " ") == "a");
	REQUIRE(camtext::joined(Lines(), " ") == "");
}

TEST_CASE("T16: only the first byte of a text names a table", "[gui][camtext]")
{
	// no selector: a tab in front of the second line is a blank, and 0xE8
	// stays the character of that number
	REQUIRE(linesOf({'I', 'n', 'f', 'o', 0x8A, 0x09, 0xE8, 't', 0xE9}) == Lines{"Info", " \xC3\xA8t\xC3\xA9"});
	// nor does the second line switch to two bytes a character or to UTF-8
	REQUIRE(linesOf({'a', 0x8A, 0x11, 'b', 'c'}) == Lines{"a", "bc"});
	REQUIRE(linesOf({'a', 0x8A, 0x15, 0xFC}) == Lines{"a", "\xC3\xBC"});
	// a newline there breaks the line as it does elsewhere
	REQUIRE(linesOf({'a', 0x8A, '\n', 'b'}) == Lines{"a", "", "b"});
	// with a selector the second line is read in its table as before
	REQUIRE(linesOf({0x05, 'a', 0x8A, 0x09, 0xFD}) == Lines{"a", " \xC4\xB1"});
}

TEST_CASE("T17: a byte that names no table of a module text is a control code", "[gui][camtext]")
{
	// the reserved ones, and the selectors of tables a module text has not
	REQUIRE(linesOf({0x0C, 'a', 'b'}) == Lines{"ab"});
	REQUIRE(linesOf({0x12, 'a', 'b'}) == Lines{"ab"});
	REQUIRE(linesOf({0x13, 'a', 0xE9}) == Lines{"a\xC3\xA9"});
	REQUIRE(linesOf({0x14, 'a', 0x8A, 'b'}) == Lines{"a", "b"});
	REQUIRE(linesOf({0x1F, 0x01, 'a', 'b'}) == Lines{"ab"});
	// the last one-byte table still is one: ISO 8859-15 with the euro sign
	REQUIRE(linesOf({0x0B, 0xA4}) == Lines{"\xE2\x82\xAC"});
}
