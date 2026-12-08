/*
 * test_versionfile.cpp - what of the image's version file an answer carries
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * The version file of an image is a list of name=value lines, and one of
 * them can hold a key. An answer made of that file leaves out every line
 * whose name says its value is not to be shown, by the rule the log uses
 * for the values of a request (ylog::secretParam), and carries every other
 * byte as it is. The file is read whole, up to a limit that holds while it
 * is read.
 */

#include "support/catch.hpp"

#include "helper.h"

#include <cstdlib>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace
{

// A file of its own with these bytes, read from its start; the name is gone
// at once, the descriptor is the caller's to close.
int fileWith(const std::string &bytes)
{
	char name[] = "/tmp/versionfile-test-XXXXXX";
	const int fd = mkstemp(name);
	REQUIRE(fd >= 0);
	unlink(name);
	REQUIRE(write(fd, bytes.data(), bytes.size()) == (ssize_t) bytes.size());
	REQUIRE(lseek(fd, 0, SEEK_SET) == 0);
	return fd;
}

} // namespace

TEST_CASE("the line that holds a key is left out and every other byte stays", "[nhttpd]")
{
	const std::string text =
		"distro=tuxbox\n"
		"version=1.2.3\n"
		"image_service_key=made-up-for-this-test\n"
		"creator=somebody\n";
	CHECK(withoutSecretLines(text) ==
		"distro=tuxbox\n"
		"version=1.2.3\n"
		"creator=somebody\n");
}

TEST_CASE("a name is read without its case and the blanks around it", "[nhttpd]")
{
	CHECK(withoutSecretLines("a=1\n  IMAGE_SERVICE_KEY\t= made-up\nb=2\n") == "a=1\nb=2\n");
	CHECK(withoutSecretLines("Image_Service_Key=made-up\n") == "");
}

TEST_CASE("a line without the sign stays, whatever it says", "[nhttpd]")
{
	const std::string text = "image_service_key\na line of words\n\n=\nx=1\n";
	CHECK(withoutSecretLines(text) == text);
}

TEST_CASE("a name ends where its line ends", "[nhttpd]")
{
	// the sign of a later line makes no earlier line a name=value line
	CHECK(withoutSecretLines("password\nx=1\n") == "password\nx=1\n");
	CHECK(withoutSecretLines("plain\nimage_service_key=made-up\n") == "plain\n");
	CHECK(withoutSecretLines("api_token\n\nb=2") == "api_token\n\nb=2");
}

TEST_CASE("a value that names a key does not make its line one", "[nhttpd]")
{
	const std::string text = "note=see image_service_key=elsewhere\nurl=http://192.0.2.1/?token=x\n";
	CHECK(withoutSecretLines(text) == text);
}

TEST_CASE("a text with nothing in it stays empty", "[nhttpd]")
{
	CHECK(withoutSecretLines("") == "");
}

TEST_CASE("a last line without its line end is kept or left out like any other", "[nhttpd]")
{
	CHECK(withoutSecretLines("a=1\nb=2") == "a=1\nb=2");
	CHECK(withoutSecretLines("a=1\nimage_service_key=made-up") == "a=1\n");
	CHECK(withoutSecretLines("image_service_key=made-up\nb=2") == "b=2");
}

TEST_CASE("a carriage return before the line end stays with its line", "[nhttpd]")
{
	CHECK(withoutSecretLines("a=1\r\nimage_service_key=made-up\r\nb=2\r\n") == "a=1\r\nb=2\r\n");
}

TEST_CASE("a text of nothing but such lines becomes empty", "[nhttpd]")
{
	CHECK(withoutSecretLines("image_service_key=one\napi_token=two\nweb_password=three\n") == "");
}

TEST_CASE("of the names an image writes into its version file only the key is left out", "[nhttpd]")
{
	static const char *const names[] = {
		"distro", "distro_name", "distro_version", "distro_codename", "machine", "box_model",
		"imagedir", "version", "imagedescription", "image_name", "image_version",
		"image_base_version", "image_patch_version", "image_patch_source", "meta_tuxbox_dirty",
		"meta_tuxbox_git_hash", "meta_tuxbox_describe", "image_file_name", "flash_backend",
		"channel", "image_update_url", "image_update_info_file", "image_manifest_file",
		"image_discovery_api_url", "image_service_key", "build_date", "creator", "builddate",
		"imagename", "imageversion", "git_hash", "describe",
	};
	std::string text, want;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		const std::string line = std::string(names[i]) + "=value\n";
		text += line;
		if (std::string(names[i]) != "image_service_key")
			want += line;
	}
	CHECK(withoutSecretLines(text) == want);
}

TEST_CASE("a file is read whole, a long one too", "[nhttpd]")
{
	std::string bytes;
	for (int i = 0; i < 3000; i++)
		bytes += "0123456789\n";
	const int fd = fileWith(bytes);
	std::string got = "left from before";
	CHECK(readWhole(fd, 64 * 1024, got));
	CHECK(got == bytes);
	close(fd);
}

TEST_CASE("an empty file is read as an empty text", "[nhttpd]")
{
	const int fd = fileWith("");
	std::string got = "left from before";
	CHECK(readWhole(fd, 16, got));
	CHECK(got.empty());
	close(fd);
}

TEST_CASE("a file as long as the limit is read, one byte more is not", "[nhttpd]")
{
	const std::string fits(16, 'x');
	int fd = fileWith(fits);
	std::string got;
	CHECK(readWhole(fd, 16, got));
	CHECK(got == fits);
	close(fd);

	fd = fileWith(fits + "y");
	got = "left from before";
	CHECK_FALSE(readWhole(fd, 16, got));
	CHECK(got.empty());
	close(fd);
}

TEST_CASE("the limit counts the whole file, however many reads it takes", "[nhttpd]")
{
	// longer than one read takes, so the limit is met with text already kept
	const size_t limit = 64 * 1024;
	const std::string fits(limit, 'x');
	int fd = fileWith(fits + "y");
	std::string got = "left from before";
	CHECK_FALSE(readWhole(fd, limit, got));
	CHECK(got.empty());
	close(fd);

	fd = fileWith(fits);
	CHECK(readWhole(fd, limit, got));
	CHECK(got == fits);
	close(fd);
}

TEST_CASE("a descriptor nothing can be read from fails and leaves no text", "[nhttpd]")
{
	const int fd = open("/tmp", O_RDONLY | O_DIRECTORY);
	REQUIRE(fd >= 0);
	std::string got = "left from before";
	CHECK_FALSE(readWhole(fd, 16, got));
	CHECK(got.empty());
	close(fd);
}
