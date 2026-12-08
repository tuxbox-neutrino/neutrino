/*
 * test_picturestart.cpp - which files begin as a picture does
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * A channel's logo is sent as the file it is, and the name of that file can
 * come out of a channel list. What is sent has to begin as a picture does:
 * PNG, JPEG, GIF, WebP, or an SVG drawing, whose first element may stand
 * behind a byte order mark, white space, processing instructions, comments
 * and one document type declaration. Asked of a descriptor, the first bytes
 * of the file are read wherever the descriptor stands, and it stays there.
 */

#include "support/catch.hpp"

#include "coreapi/base/picturestart.h"

#include <cstdlib>
#include <string>

#include <fcntl.h>
#include <unistd.h>

using coreapi::picturestart::beginsAsPicture;
using coreapi::picturestart::isPictureStart;
using coreapi::picturestart::kWindow;

namespace
{

const std::string kPng("\x89PNG\r\n\x1A\n", 8);
const std::string kJpeg("\xFF\xD8\xFF", 3);
const std::string kWebp("RIFF\x24\x00\x00\x00WEBP", 12);
const std::string kBom("\xEF\xBB\xBF", 3);

bool is(const std::string &bytes)
{
	return isPictureStart(bytes.data(), bytes.size());
}

// A file of its own with these bytes; the name is gone at once, the
// descriptor stands behind the last byte and is the caller's to close.
int fileWith(const std::string &bytes)
{
	char name[] = "/tmp/picturestart-test-XXXXXX";
	const int fd = mkstemp(name);
	REQUIRE(fd >= 0);
	unlink(name);
	REQUIRE(write(fd, bytes.data(), bytes.size()) == (ssize_t) bytes.size());
	return fd;
}

bool fileIs(const std::string &bytes)
{
	const int fd = fileWith(bytes);
	const bool got = beginsAsPicture(fd);
	close(fd);
	return got;
}

} // namespace

TEST_CASE("the four packed kinds are known by their first bytes", "[coreapi][picturestart]")
{
	CHECK(is(kPng));
	CHECK(is(kPng + "whatever follows"));
	CHECK(is(kJpeg));
	CHECK(is(kJpeg + "\xE0\x00\x10JFIF"));
	CHECK(is("GIF87a"));
	CHECK(is("GIF89a\x01\x00\x01\x00"));
	CHECK(is(kWebp));
	CHECK(is(kWebp + "VP8 "));
}

TEST_CASE("a start that is cut short or off by one byte is no picture", "[coreapi][picturestart]")
{
	CHECK_FALSE(is(""));
	CHECK_FALSE(isPictureStart(NULL, 0));
	CHECK_FALSE(isPictureStart(NULL, 8));	// no bytes at all, whatever the length says
	for (size_t n = 0; n < kPng.size(); n++)
		CHECK_FALSE(is(kPng.substr(0, n)));
	for (size_t n = 0; n < kJpeg.size(); n++)
		CHECK_FALSE(is(kJpeg.substr(0, n)));
	for (size_t n = 0; n < kWebp.size(); n++)
		CHECK_FALSE(is(kWebp.substr(0, n)));
	CHECK_FALSE(is("GIF89"));

	// every byte of the PNG start counts, the last ones as well
	for (size_t i = 0; i < kPng.size(); i++)
	{
		std::string off = kPng + "IHDR";
		off[i] ^= 0x01;
		INFO(i);
		CHECK_FALSE(is(off));
	}
	CHECK_FALSE(is(std::string("\xFF\xD8\x00", 3)));
	CHECK_FALSE(is("GIF88a"));
	CHECK_FALSE(is("gif89a"));
	CHECK_FALSE(is(std::string("RIFF\x24\x00\x00\x00WAVE", 12)));
	CHECK_FALSE(is(std::string("RIFX\x24\x00\x00\x00WEBP", 12)));
	// the start has to be at the first byte
	CHECK_FALSE(is(" " + kPng));
	CHECK_FALSE(is("\n" + kJpeg));
}

TEST_CASE("a drawing begins with the element svg", "[coreapi][picturestart]")
{
	CHECK(is("<svg>"));
	CHECK(is("<svg xmlns=\"http://www.w3.org/2000/svg\"/>"));
	CHECK(is("<svg/>"));
	CHECK(is("<svg\n width=\"8\">"));
	CHECK(is("<svg\twidth=\"8\">"));
	CHECK(is("<svg\r\n>"));
}

TEST_CASE("what may stand before the element svg", "[coreapi][picturestart]")
{
	CHECK(is("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg>"));
	CHECK(is(kBom + "<?xml version=\"1.0\"?><svg>"));
	CHECK(is(kBom + "<svg>"));
	CHECK(is(" \t\r\n<svg>"));
	CHECK(is("<!-- made by a program --><svg>"));
	CHECK(is("<?xml version=\"1.0\"?>\n<!-- one -->\n<!-- two -->\n<?style sheet?>\n<svg>"));
	CHECK(is("<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd\">\n<svg>"));
	// a '>' inside the bracketed part does not end the declaration
	CHECK(is("<?xml version=\"1.0\"?>\n<!DOCTYPE svg [\n<!ENTITY ns \"http://example.org/\">\n]>\n<svg>"));
	// a comment may hold what looks like another element
	CHECK(is("<!-- <html> --><svg>"));
}

TEST_CASE("a document type declaration ends where its own '>' stands", "[coreapi][picturestart]")
{
	// not at a '>' in a quoted text, before the bracketed part or in it
	CHECK(is("<!DOCTYPE svg PUBLIC \"-//made>up//EN\" 'made>up.dtd'>\n<svg>"));
	CHECK(is("<!DOCTYPE svg [\n<!ENTITY close \"]>\">\n]>\n<svg>"));
	CHECK(is("<!DOCTYPE svg [\n<!ENTITY close ']>'>\n]>\n<svg>"));
	// a bracket in a quoted text opens and closes nothing
	CHECK(is("<!DOCTYPE svg [\n<!ENTITY open \"[\">\n]>\n<svg>"));
	CHECK(is("<!DOCTYPE svg [\n<!ENTITY shut \"]\">\n<!ENTITY more \"x\">\n]>\n<svg>"));
	// nor does anything in a comment or a processing instruction of the bracketed part
	CHECK(is("<!DOCTYPE svg [\n<!-- isn't ]> the end -->\n]>\n<svg>"));
	CHECK(is("<!DOCTYPE svg [\n<?made up ]> \" ?>\n]>\n<svg>"));
	// white space may stand between the bracketed part and the '>'
	CHECK(is("<!DOCTYPE svg [ ] \n><svg>"));

	// a quoted text, a comment or an instruction that is never closed closes nothing
	CHECK_FALSE(is("<!DOCTYPE svg \"never closed><svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg [ <!ENTITY a 'never closed> ]><svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg [ <!-- never closed ]><svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg [ <?never closed ]><svg>"));
	// the bracketed part has to be left before the '>'
	CHECK_FALSE(is("<!DOCTYPE svg [ ><svg>"));
	// and there is one at most: no '[' in it or behind it, no ']' outside it
	CHECK_FALSE(is("<!DOCTYPE svg [[ ]><svg/>"));
	CHECK_FALSE(is("<!DOCTYPE svg [ ] [ ]><svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg ]><svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg [ ] ]><svg>"));
	// outside it there is no comment and no instruction: the quote counts
	CHECK_FALSE(is("<!DOCTYPE svg <!-- ' --> ><svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg <? ' ?> ><svg>"));
	// the name of the declaration ends at white space
	CHECK_FALSE(is("<!DOCTYPEsvg><svg>"));
	CHECK_FALSE(is("<!DOCTYPE><svg>"));
	CHECK_FALSE(is("<!DOCTYPE"));
}

TEST_CASE("a text that is no drawing is no picture", "[coreapi][picturestart]")
{
	CHECK_FALSE(is("<svgx>"));
	CHECK_FALSE(is("<svg"));	// nothing says the name ends here
	CHECK_FALSE(is("<svg:svg xmlns:svg=\"http://www.w3.org/2000/svg\">"));
	CHECK_FALSE(is("<SVG>"));
	CHECK_FALSE(is("<html><body><svg></svg></body></html>"));
	CHECK_FALSE(is("<?xml version=\"1.0\"?>\n<settings secret=\"made-up\" />\n"));
	CHECK_FALSE(is("<?xml version=\"1.0\"?>\n"));
	CHECK_FALSE(is("name=value\n<svg>\n"));
	CHECK_FALSE(is("x<svg>"));
	// the byte order mark only at the first byte, and only once
	CHECK_FALSE(is(" " + kBom + "<svg>"));
	CHECK_FALSE(is(kBom + kBom + "<svg>"));
	// what is opened has to be closed
	CHECK_FALSE(is("<!-- never closed <svg>"));
	CHECK_FALSE(is("<?xml never closed <svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg [ <!ENTITY a \"b\"> <svg>"));
	CHECK_FALSE(is("<!DOCTYPE svg <svg"));
	// one document type declaration, not two
	CHECK_FALSE(is("<!DOCTYPE svg><!DOCTYPE svg><svg>"));
	// another declaration is none of the things that may stand there
	CHECK_FALSE(is("<!ENTITY a \"b\"><svg>"));
}

TEST_CASE("the file is asked from its first byte and the descriptor stays where it was", "[coreapi][picturestart]")
{
	const std::string bytes = kPng + std::string(100, 'x');
	const int fd = fileWith(bytes);
	// behind the last byte after the write: a plain read would get nothing
	REQUIRE(lseek(fd, 0, SEEK_CUR) == (off_t) bytes.size());
	CHECK(beginsAsPicture(fd));
	CHECK(lseek(fd, 0, SEEK_CUR) == (off_t) bytes.size());

	REQUIRE(lseek(fd, 3, SEEK_SET) == 3);
	CHECK(beginsAsPicture(fd));
	CHECK(lseek(fd, 0, SEEK_CUR) == 3);
	close(fd);

	// and a file that is none stays none wherever the descriptor stands
	const int other = fileWith("xx" + kPng);
	REQUIRE(lseek(other, 2, SEEK_SET) == 2);
	CHECK_FALSE(beginsAsPicture(other));
	CHECK(lseek(other, 0, SEEK_CUR) == 2);
	close(other);
}

TEST_CASE("a file shorter than the bytes looked at is asked whole", "[coreapi][picturestart]")
{
	CHECK(fileIs("<svg/>"));
	CHECK(fileIs(kJpeg));
	CHECK_FALSE(fileIs(""));
	CHECK_FALSE(fileIs("secret=made-up\n"));
}

TEST_CASE("a drawing's first element has to begin within the bytes looked at", "[coreapi][picturestart]")
{
	const std::string open = "<!--";
	const std::string close_and_svg = "--><svg>";
	// the last byte looked at is the one behind "<svg"
	const std::string fits = open + std::string(kWindow - open.size() - close_and_svg.size(), ' ') + close_and_svg;
	REQUIRE(fits.size() == kWindow);
	CHECK(fileIs(fits));
	CHECK(fileIs(fits + std::string(kWindow, 'x')));

	const std::string late = open + std::string(kWindow - open.size() - close_and_svg.size() + 1, ' ') + close_and_svg;
	REQUIRE(late.size() == kWindow + 1);
	CHECK_FALSE(fileIs(late));
	// asked of the bytes themselves, the same text is a drawing
	CHECK(is(late));
}

TEST_CASE("what is no regular file holds no picture", "[coreapi][picturestart]")
{
	/* The answer is held, not which step gives it: a read from a given place
	   is refused for a directory and a pipe as well, and /dev/null holds no
	   byte, so no file a case can make tells whether the kind of file was
	   asked first. */
	int fd = open("/tmp", O_RDONLY | O_DIRECTORY);
	REQUIRE(fd >= 0);
	CHECK_FALSE(beginsAsPicture(fd));
	close(fd);

	fd = open("/dev/null", O_RDONLY);
	REQUIRE(fd >= 0);
	CHECK_FALSE(beginsAsPicture(fd));
	close(fd);

	// a pipe that holds the first bytes of a picture, which stay in it
	int ends[2];
	REQUIRE(pipe(ends) == 0);
	REQUIRE(write(ends[1], kPng.data(), kPng.size()) == (ssize_t) kPng.size());
	CHECK_FALSE(beginsAsPicture(ends[0]));
	char back[16];
	CHECK(read(ends[0], back, sizeof(back)) == (ssize_t) kPng.size());
	close(ends[0]);
	close(ends[1]);
}

TEST_CASE("a descriptor nothing can be read from holds no picture", "[coreapi][picturestart]")
{
	char name[] = "/tmp/picturestart-test-XXXXXX";
	int fd = mkstemp(name);
	REQUIRE(fd >= 0);
	REQUIRE(write(fd, kPng.data(), kPng.size()) == (ssize_t) kPng.size());
	close(fd);
	fd = open(name, O_WRONLY);
	REQUIRE(fd >= 0);
	unlink(name);
	CHECK_FALSE(beginsAsPicture(fd));
	close(fd);

	CHECK_FALSE(beginsAsPicture(-1));
}
