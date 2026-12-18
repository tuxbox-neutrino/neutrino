/*
 * test_download_whole.cpp - a download reaches its file whole or not at all
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * A download is written into a file of its own beside the file it is for and
 * renamed into place once it is complete. While it runs, the file holds what
 * it held; a download that fails leaves it so; and of two downloads into one
 * file, the one that ends last gives it its whole content. A download longer
 * than its limit fails, with a length in the head or without. The cases fetch
 * from a server of their own on this machine, which can hold a reply back
 * part way until the case lets it go on.
 */

#include "support/catch.hpp"
#include "support/fetchserver.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <system/helpers.h>

namespace
{

// How long a case waits for a download to get somewhere.
const unsigned kWaitMs = 20000;

/* A folder of the case's own. Removed however the case ends. */
struct Folder
{
	std::string dir;

	Folder()
	{
		char made[] = "/tmp/test_download_whole_XXXXXX";
		REQUIRE(mkdtemp(made) != NULL);
		dir = made;
	}

	~Folder()
	{
		(void) system(("rm -rf " + dir).c_str());
	}

	// the files in it a download writes beside the file it is for
	std::vector<std::string> sideFiles() const
	{
		std::vector<std::string> names;
		DIR *d = opendir(dir.c_str());
		if (d == NULL)
			return names;
		while (struct dirent *e = readdir(d))
		{
			if (std::strncmp(e->d_name, ".download-", 10) == 0)
				names.push_back(e->d_name);
		}
		closedir(d);
		return names;
	}

	private:
		Folder(const Folder &);
		Folder &operator=(const Folder &);
};

void put(const std::string &path, const std::string &text)
{
	FILE *f = fopen(path.c_str(), "wb");
	REQUIRE(f != NULL);
	REQUIRE(fwrite(text.data(), 1, text.size(), f) == text.size());
	REQUIRE(fclose(f) == 0);
}

std::string textOf(const std::string &path)
{
	std::string got;
	FILE *f = fopen(path.c_str(), "rb");
	if (f == NULL)
		return got;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		got.append(buf, n);
	fclose(f);
	return got;
}

bool exists(const std::string &path)
{
	struct stat st;
	return lstat(path.c_str(), &st) == 0;
}

// n letters that differ at every place from those of another seed below 26
std::string letters(size_t n, unsigned seed)
{
	std::string s(n, 'a');
	for (size_t i = 0; i < n; ++i)
		s[i] = (char) ('a' + (seed + i + i / 26) % 26);
	return s;
}

// The rule about this machine as the case sets it, the shipped one after.
struct Rules
{
	explicit Rules(const std::vector<std::string> *list)
	{
		setListedFetchRefusedForTest(list);
	}
	~Rules()
	{
		setListedFetchRefusedForTest(NULL);
	}
};

/* A download on a thread of its own, so that the case can look at the file
   while it runs. Waited for at the latest when it goes. */
struct Download
{
	std::string url;
	std::string file;
	bool        listed;
	bool        result;
	bool        running;
	pthread_t   thread;

	Download(const std::string &u, const std::string &f, bool l = false)
		: url(u), file(f), listed(l), result(false), running(false)
	{
		running = pthread_create(&thread, NULL, &Download::run, this) == 0;
		REQUIRE(running);
	}

	~Download()
	{
		join();
	}

	// what the download returned, once it has
	bool join()
	{
		if (running)
		{
			pthread_join(thread, NULL);
			running = false;
		}
		return result;
	}

	private:
		static void *run(void *cls)
		{
			Download *d = (Download *) cls;
			d->result = d->listed ? downloadListedUrl(d->url, d->file, " ", 60)
					      : downloadUrl(d->url, d->file, " ", 60);
			return NULL;
		}

		Download(const Download &);
		Download &operator=(const Download &);
};

/* Opens the server's gates the case names when it goes. Declared after the
   downloads it goes before them, so that a case that ends early leaves no
   download waiting for a gate. */
struct Gates
{
	FetchServer             &server;
	std::vector<std::string> names;

	Gates(FetchServer &s, const char *a, const char *b = NULL) : server(s)
	{
		names.push_back(a);
		if (b != NULL)
			names.push_back(b);
	}

	~Gates()
	{
		for (size_t i = 0; i < names.size(); ++i)
			server.open(names[i]);
	}
};

// The umask for the case, put back after.
struct Umask
{
	mode_t was;

	explicit Umask(mode_t m) : was(umask(m)) {}
	~Umask()
	{
		umask(was);
	}
};

// The current folder for the case, put back after.
struct InFolder
{
	int was;

	explicit InFolder(const std::string &dir) : was(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC))
	{
		REQUIRE(was >= 0);
		if (chdir(dir.c_str()) != 0)
		{
			close(was);
			FAIL("cannot change to " << dir);
		}
	}

	~InFolder()
	{
		if (fchdir(was) != 0)
			perror("fchdir");
		close(was);
	}
};

// A reply that sends half of body, then waits for the gate "rest".
FetchReply halfway(const std::string &body)
{
	FetchReply r(body);
	r.first = body.size() / 2;
	r.sent = "half";
	r.until = "rest";
	return r;
}

// True once the server has taken n connections, false after kWaitMs.
bool connected(FetchServer &s, unsigned n)
{
	for (unsigned waited = 0; waited < kWaitMs; waited += 10)
	{
		if (s.connections() >= n)
			return true;
		struct timespec pause = { 0, 10 * 1000 * 1000 };
		nanosleep(&pause, NULL);
	}
	return s.connections() >= n;
}

} // namespace

TEST_CASE("a download leaves its file as it was until the download is complete", "[helpers][download-whole]")
{
	Folder f;
	const std::string file = f.dir + "/guide.xml";
	put(file, "the old guide");
	const std::string body = letters(100000, 1);

	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("/guide.xml", halfway(body));
	{
		Download d(s.url("127.0.0.1", "/guide.xml"), file);
		Gates g(s, "rest");
		REQUIRE(s.waitFor("half", kWaitMs));
		CHECK(textOf(file) == "the old guide");
		CHECK(f.sideFiles().size() == 1);
		s.open("rest");
		CHECK(d.join());
	}
	CHECK((textOf(file) == body));
	CHECK(f.sideFiles().empty());
}

TEST_CASE("a file a listed download makes is not there until the download is complete", "[helpers][download-whole]")
{
	const std::vector<std::string> none;
	Rules rules(&none);
	Folder f;
	const std::string file = f.dir + "/logo.png";
	const std::string body = letters(100000, 2);

	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("/logo.png", halfway(body));
	{
		Download d(s.url("127.0.0.1", "/logo.png"), file, true);
		Gates g(s, "rest");
		REQUIRE(s.waitFor("half", kWaitMs));
		CHECK_FALSE(exists(file));
		s.open("rest");
		CHECK(d.join());
	}
	CHECK((textOf(file) == body));
	CHECK(f.sideFiles().empty());
}

TEST_CASE("a download that fails leaves the file as it was", "[helpers][download-whole]")
{
	Folder f;
	const std::string file = f.dir + "/cover.jpg";
	put(file, "the old cover");

	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("/error", FetchReply("the server failed", 500));
	// the head announces all of it, the connection ends half way
	FetchReply cut(letters(100000, 3));
	cut.first = 50000;
	cut.cut = true;
	s.reply("/cut", cut);

	CHECK_FALSE(downloadUrl(s.url("127.0.0.1", "/error"), file, " ", 10));
	CHECK(textOf(file) == "the old cover");
	CHECK(f.sideFiles().empty());

	CHECK_FALSE(downloadUrl(s.url("127.0.0.1", "/cut"), file, " ", 10));
	CHECK(textOf(file) == "the old cover");
	CHECK(f.sideFiles().empty());
	CHECK(s.connections() == 2);
}

TEST_CASE("a download longer than its limit fails and leaves the file as it was", "[helpers][download-whole][download-limit]")
{
	const std::vector<std::string> none;
	Rules rules(&none);
	Folder f;
	const std::string file = f.dir + "/guide.xml";
	put(file, "the old guide");
	// Four times the most curl hands its writer at once (CURL_MAX_WRITE_SIZE),
	// so the body passes the limit only over several pieces.
	const size_t limit = 4 * 16384;

	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("/sized", FetchReply(letters(limit + 1, 6)));
	FetchReply unsized(letters(limit + 1, 7));
	unsized.unsized = true;
	s.reply("/unsized", unsized);

	CHECK_FALSE(downloadUrl(s.url("127.0.0.1", "/sized"), file, " ", 10, limit));
	CHECK(textOf(file) == "the old guide");
	CHECK(f.sideFiles().empty());

	CHECK_FALSE(downloadUrl(s.url("127.0.0.1", "/unsized"), file, " ", 10, limit));
	CHECK(textOf(file) == "the old guide");
	CHECK(f.sideFiles().empty());

	bool refused = true;
	CHECK_FALSE(downloadListedUrl(s.url("127.0.0.1", "/unsized"), f.dir + "/logo.png", " ", 10, &refused, limit));
	CHECK_FALSE(refused);
	CHECK_FALSE(exists(f.dir + "/logo.png"));
	CHECK(f.sideFiles().empty());
	CHECK(s.connections() == 3);
}

TEST_CASE("a download as long as its limit is complete", "[helpers][download-whole][download-limit]")
{
	Folder f;
	const std::string file = f.dir + "/guide.xml";
	const size_t limit = 4 * 16384;
	const std::string body = letters(limit, 8);

	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("/sized", FetchReply(body));
	FetchReply unsized(body);
	unsized.unsized = true;
	s.reply("/unsized", unsized);

	CHECK(downloadUrl(s.url("127.0.0.1", "/sized"), file, " ", 10, limit));
	CHECK((textOf(file) == body));
	CHECK(unlink(file.c_str()) == 0);
	CHECK(downloadUrl(s.url("127.0.0.1", "/unsized"), file, " ", 10, limit));
	CHECK((textOf(file) == body));
	CHECK(f.sideFiles().empty());
}

TEST_CASE("a download into a folder that is not there fails and writes nothing", "[helpers][download-whole]")
{
	Folder f;
	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("*", FetchReply("fetched"));

	CHECK_FALSE(downloadUrl(s.url("127.0.0.1", "/x"), f.dir + "/missing/file.txt", " ", 10));
	CHECK_FALSE(exists(f.dir + "/missing"));
	CHECK(f.sideFiles().empty());
	CHECK(s.connections() == 0);
}

TEST_CASE("of two downloads into one file the one that ends last gives it all its content", "[helpers][download-whole]")
{
	Folder f;
	const std::string file = f.dir + "/guide.xml";
	// both larger than what stdio holds back
	const std::string a = letters(256 * 1024, 4);
	const std::string b = letters(192 * 1024, 5);

	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	// B starts once the case has seen both downloads connected, A once the
	// first 64 KiB of B are out, and B's rest waits until A has returned
	FetchReply ra(a);
	ra.after = "b-started";
	s.reply("/a", ra);
	FetchReply rb(b);
	rb.after = "go";
	rb.first = 64 * 1024;
	rb.sent = "b-started";
	rb.until = "a-done";
	s.reply("/b", rb);
	{
		Download da(s.url("127.0.0.1", "/a"), file);
		Download db(s.url("127.0.0.1", "/b"), file);
		Gates g(s, "go", "a-done");
		REQUIRE(connected(s, 2));
		s.open("go");
		REQUIRE(s.waitFor("b-started", kWaitMs));
		CHECK(da.join());
		s.open("a-done");
		CHECK(db.join());
	}
	const std::string got = textOf(file);
	CHECK(got.size() == b.size());
	CHECK((got == b));
	CHECK(f.sideFiles().empty());
}

TEST_CASE("a downloaded file gets the mode the umask gives a new file, in the current folder too", "[helpers][download-whole]")
{
	Folder f;
	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("*", FetchReply("fetched"));
	const std::string url = s.url("127.0.0.1", "/x");
	struct stat st;
	{
		Umask m(022);
		REQUIRE(downloadUrl(url, f.dir + "/open.txt", " ", 10));
		REQUIRE(stat((f.dir + "/open.txt").c_str(), &st) == 0);
		CHECK((st.st_mode & 0777) == 0644);
	}
	{
		Umask m(077);
		REQUIRE(downloadUrl(url, f.dir + "/own.txt", " ", 10));
		REQUIRE(stat((f.dir + "/own.txt").c_str(), &st) == 0);
		CHECK((st.st_mode & 0777) == 0600);
	}
	{
		InFolder here(f.dir);
		CHECK(downloadUrl(url, "plain.txt", " ", 10));
	}
	CHECK(textOf(f.dir + "/plain.txt") == "fetched");
	CHECK(f.sideFiles().empty());
}
