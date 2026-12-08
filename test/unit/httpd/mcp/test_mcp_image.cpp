/*
 * test_mcp_image.cpp - a flagged route answering a picture, as image content
 *
 * Copyright (C) 2026 NI-Team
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
#include "support/fakes.h"

#include "httpd/endpoint.h"
#include "httpd/http.h"
#include "httpd/nhttpd_bridge.h"
#include "httpd/router.h"
#include "httpd/mcp/composed.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/picture.h"
#include "httpd/mcp/routetools.h"
#include "httpd/mcp/toolgroups.h"
#include "httpd/mcp/toolguard.h"
#include "httpd/mcp/wiring.h"

#include "mcpfakes.h"
#include "toolcaller.h"

#include "yhook.h"
#include "yprotect.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <jpeglib.h>

using namespace httpd;

namespace
{

// The gate the bridge installs, put in for a case and taken out again however it ends.
struct GateInstalled
{
	GateInstalled() { mcp::setFileHeldBack(&nhttpd_bridge::heldBack); }
	~GateInstalled() { mcp::setFileHeldBack(NULL); }
};

// A JPEG of that size; noisy pictures stay large after scaling, flat ones shrink.
std::string jpegOf(unsigned w, unsigned h, bool noisy)
{
	jpeg_compress_struct c;
	jpeg_error_mgr err;
	c.err = jpeg_std_error(&err);
	jpeg_create_compress(&c);
	unsigned char *mem = NULL;
	unsigned long size = 0;
	jpeg_mem_dest(&c, &mem, &size);
	c.image_width = w;
	c.image_height = h;
	c.input_components = 3;
	c.in_color_space = JCS_RGB;
	jpeg_set_defaults(&c);
	jpeg_set_quality(&c, 95, TRUE);
	jpeg_start_compress(&c, TRUE);
	std::vector<unsigned char> row(w * 3);
	srand(7);
	while (c.next_scanline < h)
	{
		for (unsigned x = 0; x < w * 3; ++x)
			row[x] = noisy ? (unsigned char) (rand() & 255) : (unsigned char) (x % 200);
		JSAMPROW r = &row[0];
		jpeg_write_scanlines(&c, &r, 1);
	}
	jpeg_finish_compress(&c);
	const std::string out((const char *) mem, size);
	jpeg_destroy_compress(&c);
	free(mem);
	return out;
}

std::string &pictureFile() { static std::string p; return p; }
std::string &pictureType() { static std::string t; return t; }

std::string writeTemp(const std::string &bytes)
{
	char tmpl[] = "/tmp/mcp_image_XXXXXX";
	const int fd = mkstemp(tmpl);
	if (fd < 0)
		return std::string();
	const ssize_t n = ::write(fd, bytes.data(), bytes.size());
	::close(fd);
	return n == (ssize_t) bytes.size() ? std::string(tmpl) : std::string();
}

Response logo(const Request &)
{
	const int fd = ::open(pictureFile().c_str(), O_RDONLY | O_CLOEXEC);
	Response out;
	out.code = StatusOk;
	out.content_type = pictureType();
	answerFromDescriptor(out, fd);
	return out;
}

const Param kLogoParams[] = {
	HTTPD_SEGMENT("id", ParamType::ChannelId, "the channel, hexadecimal"),
};

const RouteRefusal kLogoRefusals[] = {
	HTTPD_REFUSES(NotFound, NoSuchLogo, "the box has no picture for that channel"),
};

const Endpoint kLogo[] = {
	{ Method::Get, "/api/v1/things/{id}/logo", AuthLevel::Read, "a picture", NULL,
	  HTTPD_PARAMS(kLogoParams), NULL, &logo, false, Answers200 | Answers206, HTTPD_REFUSALS(kLogoRefusals) },
};

const ToolFlag kLogoTools[] = {
	HTTPD_TOOL_IMAGE(Method::Get, "/api/v1/things/{id}/logo", "thing_logo", "The picture of one thing."),
};

const RouteTable kLogoTable = { HTTPD_TABLE_WITH_TOOLS("things", kLogo, kLogoTools) };
const RouteTable *const kTables[] = { &kLogoTable };

mcp::RouteTools &tools()
{
	static mcp::RouteTools t(kTables, 1, mcp::composedTable());
	return t;
}

} // namespace

TEST_CASE("an image flag is a tool with no output schema that answers a picture", "[image]")
{
	GateInstalled gate;
	REQUIRE(tools().refusal().empty());
	const std::vector<mcp::ToolDef> all = tools().list();
	const mcp::ToolDef *d = NULL;
	for (size_t i = 0; i < all.size(); ++i)
		d = all[i].name == "thing_logo" ? &all[i] : d;
	REQUIRE(d != NULL);
	REQUIRE(d->image);
	REQUIRE(d->output.empty());

	pictureFile() = writeTemp(std::string("\x89PNG\r\n\x1a\n" "data", 12));
	pictureType() = "image/png";
	coreapi::Result<mcp::JsonText> r = tools().call(callerAt(AuthLevel::Read), "thing_logo", "{\"id\":\"283d\"}");
	REQUIRE(r.ok());
	REQUIRE(r.value() == "{\"mime_type\":\"image/png\",\"data\":\"" +
	                     mcp::encodeBase64(std::string("\x89PNG\r\n\x1a\n" "data", 12)) + "\"}");
	unlink(pictureFile().c_str());
}

TEST_CASE("a WebP logo is handed on as a picture with the bytes of its file", "[image]")
{
	GateInstalled gate;
	const std::string webp("RIFF\x1a\0\0\0WEBPVP8 data", 20);
	pictureFile() = writeTemp(webp);
	pictureType() = "image/webp";
	coreapi::Result<mcp::JsonText> r = tools().call(callerAt(AuthLevel::Read), "thing_logo", "{\"id\":\"283d\"}");
	REQUIRE(r.ok());
	REQUIRE(r.value() == "{\"mime_type\":\"image/webp\",\"data\":\"" + mcp::encodeBase64(webp) + "\"}");
	unlink(pictureFile().c_str());
}

TEST_CASE("a vector logo and a picture over the cap are refused", "[image]")
{
	GateInstalled gate;
	pictureFile() = writeTemp("<svg xmlns=\"http://www.w3.org/2000/svg\"/>");
	pictureType() = "image/svg+xml";
	coreapi::Result<mcp::JsonText> svg = tools().call(callerAt(AuthLevel::Read), "thing_logo", "{\"id\":\"283d\"}");
	REQUIRE_FALSE(svg.ok());
	REQUIRE(svg.error().code == coreapi::ErrorCode::NoSuchLogo);
	unlink(pictureFile().c_str());

	pictureFile() = writeTemp(std::string(mcp::kMaxImageText, 'x'));
	pictureType() = "image/png";
	coreapi::Result<mcp::JsonText> big = tools().call(callerAt(AuthLevel::Read), "thing_logo", "{\"id\":\"283d\"}");
	REQUIRE_FALSE(big.ok());
	REQUIRE(big.error().code == coreapi::ErrorCode::OutputTooLarge);
	unlink(pictureFile().c_str());
}

TEST_CASE("a content type other than png jpeg gif or webp is refused and so is an empty file", "[image]")
{
	GateInstalled gate;
	pictureFile() = writeTemp("not a picture at all");
	pictureType() = "application/octet-stream";
	coreapi::Result<mcp::JsonText> odd = tools().call(callerAt(AuthLevel::Read), "thing_logo", "{\"id\":\"283d\"}");
	REQUIRE_FALSE(odd.ok());
	REQUIRE(odd.error().code == coreapi::ErrorCode::NoSuchLogo);
	unlink(pictureFile().c_str());

	pictureFile() = writeTemp(std::string());
	pictureType() = "image/png";
	coreapi::Result<mcp::JsonText> empty = tools().call(callerAt(AuthLevel::Read), "thing_logo", "{\"id\":\"283d\"}");
	REQUIRE_FALSE(empty.ok());
	REQUIRE(empty.error().code == coreapi::ErrorCode::NoSuchLogo);
	unlink(pictureFile().c_str());
}

namespace
{

// What the bridge installs as the server starts, taken back however a case ends.
struct BridgeStarted
{
	BridgeStarted()
	{
		mcp::setFileHeldBack(NULL);
		CyhookHandler::clearApiPrefixes();
		CApiBridge::registerPrefixes();
	}
	~BridgeStarted()
	{
		CyhookHandler::clearApiPrefixes();
		httpd::setPasswordOwed(NULL);
		mcp::setFileHeldBack(NULL);
	}
};

// The descriptors this process holds, so that a case can tell a refusal gave its file back.
size_t openDescriptors()
{
	size_t n = 0;
	DIR *d = opendir("/proc/self/fd");
	if (d == NULL)
		return 0;
	while (readdir(d) != NULL)
		n++;
	closedir(d);
	return n;
}

void putBytes(const std::string &path, const std::string &bytes)
{
	const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	REQUIRE(fd >= 0);
	const ssize_t n = ::write(fd, bytes.data(), bytes.size());
	::close(fd);
	REQUIRE(n == (ssize_t) bytes.size());
}

const char kPng[] = "\x89PNG\r\n\x1a\n" "data";

std::string png()
{
	return std::string(kPng, sizeof(kPng) - 1);
}

/* A directory of channel pictures. In it lie an access file that is held back by its
   name and a folder that is held back as a place, the way /proc is: channel 1 has a plain
   picture, and the pictures of channels 2 to 4 are links to what is held back, a symbolic
   and a hard link to the access file and a symbolic link into that folder. The access
   file and the file in the folder begin as a picture does, so it is the gate that has to
   hold them back. Removed however a case ends; a REQUIRE that fails in fill() leaves
   nothing behind either. */
struct LogoDir
{
	std::string dir;
	std::string store;
	std::string plain;
	std::string linked;
	std::string hard;
	std::string place;
	std::string placed;
	std::string into_place;

	explicit LogoDir(FakeLogoSource &logos)
	{
		char made[] = "/tmp/test_mcp_image_XXXXXX";
		REQUIRE(::mkdtemp(made) != NULL);
		dir = made;
		store = dir + "/nhttpd-access.conf";
		plain = dir + "/1.png";
		linked = dir + "/2.png";
		hard = dir + "/3.png";
		place = dir + "/kept";
		placed = place + "/status.png";
		into_place = dir + "/4.png";
		try
		{
			fill(logos);
		}
		catch (...)
		{
			clear();
			throw;
		}
	}

	~LogoDir()
	{
		clear();
	}

	void fill(FakeLogoSource &logos)
	{
		putBytes(store, png() + "\napi_tokens=SECRET-TOKEN\n");
		putBytes(plain, png());
		REQUIRE(::mkdir(place.c_str(), 0700) == 0);
		putBytes(placed, png());
		REQUIRE(::symlink(store.c_str(), linked.c_str()) == 0);
		REQUIRE(::link(store.c_str(), hard.c_str()) == 0);
		REQUIRE(::symlink(placed.c_str(), into_place.c_str()) == 0);
		yprotect::setFiles(std::vector<std::string>(1, store));
		// the first place is the configuration directory's, which this gate lets through
		std::vector<std::string> places;
		places.push_back(dir + "/config");
		places.push_back(place);
		yprotect::setKeptPlacesForTest(places);
		logos.put(1, plain);
		logos.put(2, linked);
		logos.put(3, hard);
		logos.put(4, into_place);
	}

	void clear()
	{
		yprotect::setKeptPlacesForTest(std::vector<std::string>());
		yprotect::setFiles(std::vector<std::string>());
		::unlink(into_place.c_str());
		::unlink(placed.c_str());
		::rmdir(place.c_str());
		::unlink(hard.c_str());
		::unlink(linked.c_str());
		::unlink(plain.c_str());
		::unlink(store.c_str());
		::rmdir(dir.c_str());
	}

	private:
		LogoDir(const LogoDir &);
		LogoDir &operator=(const LogoDir &);
};

coreapi::Result<mcp::JsonText> logoOf(const char *id)
{
	return mcp::boxTools().call(callerAt(AuthLevel::Read), "channel_logo", std::string("{\"id\":\"") + id + "\"}");
}

// Refused in the words of a picture that cannot be read, its file given back.
void refusedLogo(const char *id)
{
	INFO("channel " << id);
	const size_t before = openDescriptors();
	const coreapi::Result<mcp::JsonText> r = logoOf(id);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().code == coreapi::ErrorCode::NoSuchLogo);
	REQUIRE(r.error().status == coreapi::Status::NotFound);
	REQUIRE(r.error().message == "the picture could not be read");
	REQUIRE(openDescriptors() == before);
}

} // namespace

TEST_CASE("channel_logo hands out no file that a file answer holds back", "[image]")
{
	InstalledDependencies box;
	LogoDir logos(box.logos);
	GateInstalled gate;

	const coreapi::Result<mcp::JsonText> plain = logoOf("1");
	REQUIRE(plain.ok());
	REQUIRE(mcpfake::parsed(plain.value())["data"].asString() == mcp::encodeBase64(png()));
	refusedLogo("2");
	refusedLogo("3");
	refusedLogo("4");
}

TEST_CASE("channel_logo hands out no file that begins as no picture", "[image]")
{
	InstalledDependencies box;
	GateInstalled gate;
	char made[] = "/tmp/test_mcp_image_XXXXXX";
	REQUIRE(::mkdtemp(made) != NULL);
	const std::string dir = made;
	const std::string file = dir + "/6.png";
	putBytes(file, "password=made-up\n");
	box.logos.put(6, file);

	const size_t before = openDescriptors();
	const coreapi::Result<mcp::JsonText> r = logoOf("6");
	CHECK_FALSE(r.ok());
	if (!r.ok())
	{
		CHECK(r.error().code == coreapi::ErrorCode::NoSuchLogo);
		CHECK(r.error().status == coreapi::Status::NotFound);
		CHECK(r.error().message == "the picture the box named could not be read");
	}
	CHECK(openDescriptors() == before);

	{
		mcpfake::BoxWired wired(AuthLevel::Read, mcp::kAllGroups);
		const mcp::JsonValue c = mcpfake::calledTool("channel_logo", "{\"id\":\"6\"}");
		CHECK(c["result"]["isError"].asBool());
		CHECK(c["result"]["content"][0]["type"].asString() == "text");
		CHECK(c["result"]["content"][0]["text"].asString().find("made-up") == std::string::npos);
	}
	::unlink(file.c_str());
	::rmdir(dir.c_str());
}

namespace
{

// Base64 read back by hand, so that a picture is compared to its file without the encoder
// the tool itself uses. Strict: whole groups of four, padding only at the end, nothing after it.
bool decodeBase64Strictly(const std::string &text, std::string &out)
{
	const char *const letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	out.clear();
	if (text.size() % 4 != 0)
		return false;
	for (size_t at = 0; at < text.size(); at += 4)
	{
		const bool last = at + 4 == text.size();
		unsigned acc = 0;
		size_t pad = 0;
		for (size_t k = 0; k < 4; ++k)
		{
			const char c = text[at + k];
			if (c == '=')
			{
				if (!last || k < 2)
					return false;
				++pad;
				acc <<= 6;
				continue;
			}
			const char *hit = c != '\0' ? ::strchr(letters, c) : NULL;
			if (pad != 0 || hit == NULL)
				return false;
			acc = (acc << 6) | (unsigned) (hit - letters);
		}
		// The bits the padding leaves unused have to be zero, or two texts would stand for one.
		if ((pad == 2 && (acc & 0xffff) != 0) || (pad == 1 && (acc & 0xff) != 0))
			return false;
		out += (char) ((acc >> 16) & 0xff);
		if (pad < 2)
			out += (char) ((acc >> 8) & 0xff);
		if (pad < 1)
			out += (char) (acc & 0xff);
	}
	return true;
}

std::string decodedBase64(const std::string &text)
{
	std::string out;
	REQUIRE(decodeBase64Strictly(text, out));
	return out;
}

unsigned littleEndian32(const std::string &b, size_t at)
{
	return (unsigned) (unsigned char) b[at] | ((unsigned) (unsigned char) b[at + 1] << 8) |
	       ((unsigned) (unsigned char) b[at + 2] << 16) | ((unsigned) (unsigned char) b[at + 3] << 24);
}

// A lossless WebP of one pixel: a RIFF of the file's size less 8 holding one VP8L chunk, whose
// 13 bytes are followed by the pad byte an odd chunk carries.
std::string webpBytes()
{
	static const unsigned char file[] = {
		'R', 'I', 'F', 'F', 0x1a, 0x00, 0x00, 0x00, 'W', 'E', 'B', 'P',
		'V', 'P', '8', 'L', 0x0d, 0x00, 0x00, 0x00,
		0x2f, 0x00, 0x00, 0x00, 0x10, 0x07, 0x10, 0x11, 0x11, 0x88, 0x88, 0xfe, 0x07, 0x00
	};
	return std::string((const char *) file, sizeof(file));
}

} // namespace

TEST_CASE("channel_logo hands out a WebP logo file byte for byte", "[image]")
{
	InstalledDependencies box;
	GateInstalled gate;
	char made[] = "/tmp/test_mcp_image_XXXXXX";
	REQUIRE(::mkdtemp(made) != NULL);
	const std::string dir = made;
	const std::string file = dir + "/5.webp";
	const std::string bytes = webpBytes();
	std::string scratch;
	REQUIRE(decodeBase64Strictly("AA==", scratch));
	REQUIRE(scratch == std::string(1, '\0'));
	REQUIRE_FALSE(decodeBase64Strictly("AB==", scratch));
	REQUIRE_FALSE(decodeBase64Strictly("AAB=", scratch));
	REQUIRE_FALSE(decodeBase64Strictly("AA=A", scratch));
	REQUIRE_FALSE(decodeBase64Strictly("AAA", scratch));
	REQUIRE(littleEndian32(bytes, 4) == bytes.size() - 8);
	REQUIRE(bytes.compare(8, 8, "WEBPVP8L") == 0);
	REQUIRE(littleEndian32(bytes, 16) + 1 + 20 == bytes.size());
	putBytes(file, bytes);
	box.logos.put(5, file);

	const coreapi::Result<mcp::JsonText> r = logoOf("5");
	REQUIRE(r.ok());
	const mcp::JsonValue v = mcpfake::parsed(r.value());
	REQUIRE(v["mime_type"].asString() == "image/webp");
	REQUIRE(decodedBase64(v["data"].asString()) == bytes);

	{
		mcpfake::BoxWired wired(AuthLevel::Read, mcp::kAllGroups);
		const mcp::JsonValue c = mcpfake::calledTool("channel_logo", "{\"id\":\"5\"}");
		REQUIRE(c["result"]["content"][0]["type"].asString() == "image");
		REQUIRE(c["result"]["content"][0]["mimeType"].asString() == "image/webp");
		REQUIRE(decodedBase64(c["result"]["content"][0]["data"].asString()) == bytes);
		REQUIRE_FALSE(c["result"]["isError"].asBool());
	}
	::unlink(file.c_str());
	::rmdir(dir.c_str());
}

TEST_CASE("a picture tool without the gate hands out no file at all", "[image]")
{
	InstalledDependencies box;
	LogoDir logos(box.logos);
	mcp::setFileHeldBack(NULL);
	refusedLogo("1");
}

TEST_CASE("the bridge installs the gate a picture tool asks", "[image]")
{
	InstalledDependencies box;
	LogoDir logos(box.logos);
	BridgeStarted started;
	REQUIRE(logoOf("1").ok());
	refusedLogo("2");
}

namespace
{

// One image tool through the whole endpoint.
class PictureTools : public mcp::ToolSource
{
	public:
		std::vector<mcp::ToolDef> list()
		{
			mcp::ToolDef d = mcpfake::tool("look", AuthLevel::Read, true, false, true,
			                               "{\"type\":\"object\"}", "");
			d.image = true;
			return std::vector<mcp::ToolDef>(1, d);
		}
		coreapi::Result<mcp::JsonText> call(const mcp::Caller &, const std::string &, const mcp::JsonText &)
		{
			return coreapi::ok(std::string("{\"mime_type\":\"image/jpeg\",\"data\":\"/9j/\",\"width\":1280,\"height\":720}"));
		}
		std::string hint(const std::string &, coreapi::ErrorCode) const { return std::string(); }
};

// Answers a kind of JSON an image tool must not, to prove the endpoint refuses it instead of
// reading a member of something that is not an object.
class OddPictureTools : public mcp::ToolSource
{
	public:
		std::string answer;
		std::vector<mcp::ToolDef> list()
		{
			mcp::ToolDef d = mcpfake::tool("look", AuthLevel::Read, true, false, true,
			                               "{\"type\":\"object\"}", "");
			d.image = true;
			return std::vector<mcp::ToolDef>(1, d);
		}
		coreapi::Result<mcp::JsonText> call(const mcp::Caller &, const std::string &, const mcp::JsonText &)
		{
			return coreapi::ok(answer);
		}
		std::string hint(const std::string &, coreapi::ErrorCode) const { return std::string(); }
};

} // namespace

TEST_CASE("the endpoint sends an image tool's answer as image content", "[image]")
{
	mcpfake::Wired wired;
	static PictureTools pictures;
	const mcp::Wiring w = { &pictures, &mcpfake::verify };
	mcp::install(w);

	const Response listed = mcpfake::roundTrip(mcpfake::modernHead("tools/list"),
	                                           mcpfake::modernBody("1", "tools/list", ""));
	const mcp::JsonValue l = mcpfake::parsed(listed.body);
	REQUIRE(l["result"]["tools"][0]["name"].asString() == "look");
	REQUIRE_FALSE(l["result"]["tools"][0].isMember("outputSchema"));

	const Response called = mcpfake::roundTrip(mcpfake::modernHead("tools/call", "look"),
	                                           mcpfake::modernBody("1", "tools/call", "\"name\":\"look\""));
	const mcp::JsonValue c = mcpfake::parsed(called.body);
	REQUIRE(c["result"]["content"][0]["type"].asString() == "image");
	REQUIRE(c["result"]["content"][0]["mimeType"].asString() == "image/jpeg");
	REQUIRE(c["result"]["content"][0]["data"].asString() == "/9j/");
	REQUIRE(c["result"]["content"][1]["text"].asString() == "1280x720 image/jpeg");
	REQUIRE_FALSE(c["result"].isMember("structuredContent"));
	REQUIRE_FALSE(c["result"]["isError"].asBool());
}

TEST_CASE("the endpoint sends a WebP picture as image content of that type", "[image]")
{
	mcpfake::Wired wired;
	static OddPictureTools pictures;
	const mcp::Wiring w = { &pictures, &mcpfake::verify };
	mcp::install(w);

	pictures.answer = "{\"mime_type\":\"image/webp\",\"data\":\"UklGRg==\"}";
	const Response called = mcpfake::roundTrip(mcpfake::modernHead("tools/call", "look"),
	                                           mcpfake::modernBody("1", "tools/call", "\"name\":\"look\""));
	const mcp::JsonValue c = mcpfake::parsed(called.body);
	REQUIRE(c["result"]["content"][0]["type"].asString() == "image");
	REQUIRE(c["result"]["content"][0]["mimeType"].asString() == "image/webp");
	REQUIRE(c["result"]["content"][0]["data"].asString() == "UklGRg==");
	REQUIRE_FALSE(c["result"]["isError"].asBool());
}

TEST_CASE("the endpoint sends an image tool's answer as image content in the older era", "[image]")
{
	mcpfake::Wired wired;
	static PictureTools pictures;
	const mcp::Wiring w = { &pictures, &mcpfake::verify };
	mcp::install(w);

	const Response called = mcpfake::roundTrip(mcpfake::legacyHead(),
	                                           mcpfake::legacyBody("1", "tools/call", "\"name\":\"look\""));
	const mcp::JsonValue c = mcpfake::parsed(called.body);
	REQUIRE(c["result"]["content"][0]["type"].asString() == "image");
	REQUIRE(c["result"]["content"][0]["mimeType"].asString() == "image/jpeg");
	REQUIRE(c["result"]["content"][0]["data"].asString() == "/9j/");
	REQUIRE(c["result"]["content"][1]["text"].asString() == "1280x720 image/jpeg");
	REQUIRE_FALSE(c["result"]["isError"].asBool());
}

TEST_CASE("an image tool answering something that is not an object is refused and not an assertion", "[image]")
{
	mcpfake::Wired wired;
	static OddPictureTools pictures;
	const mcp::Wiring w = { &pictures, &mcpfake::verify };
	mcp::install(w);

	pictures.answer = "[1,2,3]";
	Response called = mcpfake::roundTrip(mcpfake::modernHead("tools/call", "look"),
	                                     mcpfake::modernBody("1", "tools/call", "\"name\":\"look\""));
	mcp::JsonValue c = mcpfake::parsed(called.body);
	REQUIRE(c["result"]["isError"].asBool());

	pictures.answer = "\"plain text\"";
	called = mcpfake::roundTrip(mcpfake::modernHead("tools/call", "look"),
	                            mcpfake::modernBody("1", "tools/call", "\"name\":\"look\""));
	c = mcpfake::parsed(called.body);
	REQUIRE(c["result"]["isError"].asBool());
}

TEST_CASE("screenshot answers the screen scaled to fit as a JPEG picture", "[image][screenshot]")
{
	FakeScreenshotSource screen;
	InstalledScreenshotSource in_screen(&screen);
	screen.content = jpegOf(1920, 1080, false);
	mcp::ToolSource &box = mcp::boxTools();
	coreapi::Result<mcp::JsonText> r = box.call(callerAt(AuthLevel::Read), "screenshot", "{\"video\":false}");
	REQUIRE(r.ok());
	const mcp::JsonValue v = mcpfake::parsed(r.value());
	REQUIRE(v["mime_type"].asString() == "image/jpeg");
	REQUIRE(v["width"].asUInt() <= 1280);
	REQUIRE(v["data"].asString().size() <= mcp::kMaxImageText);
	REQUIRE(screen.last_format == coreapi::PictureFormat::Jpeg);
	REQUIRE(screen.last_osd);
	REQUIRE_FALSE(screen.last_video);
}

TEST_CASE("a screen that cannot be read or decoded is refused as not captured", "[image][screenshot]")
{
	FakeScreenshotSource screen;
	InstalledScreenshotSource in_screen(&screen);
	screen.screen_status = coreapi::Status::Internal;
	mcp::ToolSource &box = mcp::boxTools();
	REQUIRE(box.call(callerAt(AuthLevel::Read), "screenshot", "{}").error().code ==
	        coreapi::ErrorCode::ScreenNotCaptured);
	screen.screen_status = coreapi::Status::Ok;
	screen.content = "not a picture";
	REQUIRE(box.call(callerAt(AuthLevel::Read), "screenshot", "{}").error().code ==
	        coreapi::ErrorCode::ScreenNotCaptured);
}

namespace
{

// Asks for a second picture while the first is being taken.
struct NestedScreen : public FakeScreenshotSource
{
	coreapi::Error inner;

	coreapi::Status captureScreen(bool osd, bool video, coreapi::PictureFormat format, const std::string &path)
	{
		if (screen_shots == 0)
		{
			coreapi::Result<mcp::JsonText> r = mcp::boxTools().call(callerAt(AuthLevel::Read), "screenshot", "{}");
			if (!r.ok())
				inner = r.error();
		}
		return FakeScreenshotSource::captureScreen(osd, video, format, path);
	}
};

} // namespace

TEST_CASE("a picture asked for while another is taken is refused busy, as the tool declares", "[image][screenshot]")
{
	NestedScreen screen;
	InstalledScreenshotSource in_screen(&screen);
	screen.content = jpegOf(64, 48, false);
	REQUIRE(mcp::boxTools().call(callerAt(AuthLevel::Read), "screenshot", "{}").ok());
	REQUIRE(screen.inner.code == coreapi::ErrorCode::ScreenNotCaptured);
	REQUIRE(screen.inner.message.find("already taking") != std::string::npos);

	const RouteTable &c = mcp::composedTable();
	bool declared = false;
	for (size_t e = 0; e < c.count; ++e)
	{
		if (std::string(c.endpoints[e].path) != "/mcp/tools/screenshot")
			continue;
		for (size_t r = 0; r < c.endpoints[e].refusal_count; ++r)
			declared = declared || (c.endpoints[e].refusals[r].status == coreapi::Status::Busy &&
			                        c.endpoints[e].refusals[r].code == coreapi::ErrorCode::ScreenNotCaptured);
	}
	REQUIRE(declared);
}

TEST_CASE("a capture that starts like a JPEG but breaks off is too large to answer", "[image][screenshot]")
{
	FakeScreenshotSource screen;
	InstalledScreenshotSource in_screen(&screen);
	screen.content = std::string("\xFF\xD8", 2) + std::string(500, 'x');
	mcp::ToolSource &box = mcp::boxTools();
	REQUIRE(box.call(callerAt(AuthLevel::Read), "screenshot", "{}").error().code ==
	        coreapi::ErrorCode::OutputTooLarge);
}
