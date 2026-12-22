/*
 * test_acceptretry.cpp - when a server tries again after a failed accept()
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 */

#include "support/catch.hpp"

#include <connection/acceptretry.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

#include <unistd.h>

namespace
{

// What a call of the server's prints on stderr.
class Printed
{
	public:
		Printed() : to(tmpfile()), was(-1)
		{
			REQUIRE(to != NULL);
			fflush(stderr);
			was = dup(STDERR_FILENO);
			REQUIRE(was >= 0);
			REQUIRE(dup2(fileno(to), STDERR_FILENO) == STDERR_FILENO);
		}

		~Printed()
		{
			back();
			fclose(to);
		}

		std::string text()
		{
			back();
			std::string all;
			rewind(to);
			for (int c = fgetc(to); c != EOF; c = fgetc(to))
				all += (char) c;
			return all;
		}

	private:
		FILE *to;
		int was;

		void back()
		{
			if (was < 0)
				return;
			fflush(stderr);
			dup2(was, STDERR_FILENO);
			close(was);
			was = -1;
		}

		Printed(const Printed &);
		Printed &operator=(const Printed &);
};

std::string line(int err)
{
	return std::string("[server] accept: ") + strerror(err) + "\n";
}

} // namespace

TEST_CASE("a server pauses for as long as accept() fails and logs the cause once", "[connection]")
{
	CAcceptRetry retry;
	Printed printed;
	int pauses = 0;
	for (int i = 0; i < 5; i++)
		pauses += retry.failed(EMFILE, "server");
	// another cause, and the same one after a connection was taken
	pauses += retry.failed(ENOBUFS, "server");
	retry.taken();
	pauses += retry.failed(ENOBUFS, "server");
	pauses += retry.failed(ENOBUFS, "server");
	const std::string got = printed.text();
	CHECK(pauses == 8);
	CHECK(got == line(EMFILE) + line(ENOBUFS) + line(ENOBUFS));
}

TEST_CASE("a server tries again at once where the next connection may be fine", "[connection]")
{
	CAcceptRetry retry;
	Printed printed;
	const bool paused = retry.failed(EINTR, "server") || retry.failed(ECONNABORTED, "server") ||
			    retry.failed(EAGAIN, "server");
	const std::string got = printed.text();
	CHECK_FALSE(paused);
	CHECK(got == "");
}
