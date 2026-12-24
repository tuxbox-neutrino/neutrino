/*
 * test_audioplay.cpp - the thread of the audio player, from its start to its end
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 *
 * Whoever stops the player waits for its thread, and that is the thread of the
 * screen. The cases answer for the decoders behind the player and, on the
 * loopback interface, for the station it plays.
 *
 * The play thread writes to the audio output, which goes at the end of the
 * program. The player is one for the whole program and does not come back after
 * its shutdown(), so the cases for that go through it in a child process, whose
 * exit code names the step that failed.
 */

#include "support/catch.hpp"

#include <atomic>
#include <fstream>
#include <limits>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <driver/abstime.h>
#include <driver/audioplay.h>

// From driver/netfile.h, which cannot be included: it redefines fopen() and more.
extern "C" FILE *f_open(const char *, const char *);
extern "C" size_t f_read(void *, size_t, size_t, FILE *);
extern "C" int f_close(FILE *);

namespace
{

enum Manner
{
	Plays,		// until it is asked to stop
	Stalls,		// whatever it is asked
	Ends,		// at once, as at the end of a track
	Jumps,		// as Plays, but is in the middle of a jump at the first stop
	Reads		// what it is given to play, until there is no more
};

std::atomic<Manner> decoder(Plays);
std::atomic<int> entered(0);	// how often the player went into a decoder
std::atomic<int> left(0);	// and came out of one
std::atomic<int> lookups(0);	// how often the address of a host was looked up

// Whether something holds within ten seconds.
template <typename Holds> bool soon(Holds holds)
{
	const int64_t end = time_monotonic_ms() + 10000;
	while (!holds())
	{
		if (time_monotonic_ms() > end)
			return false;
		usleep(1000);
	}
	return true;
}

int64_t msToStop()
{
	const int64_t begin = time_monotonic_ms();
	CAudioPlayer::getInstance()->stop();
	return time_monotonic_ms() - begin;
}

// What the steps return in a child process, or -1 if they do not come to their end.
int inChild(int (*steps)(CAudioPlayer *, const CAudiofile *))
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	player->stop();	// so that no thread is left to join, which the child would not have
	const pid_t pid = fork();
	if (pid == 0)
	{
		const CAudiofile file("/media/a.mp3", CFile::FILE_MP3);
		alarm(60);
		entered = left = 0;
		_exit(steps(player, &file));
	}
	int status = -1;
	if (pid > 0)
		waitpid(pid, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

size_t addressSpace()
{
	size_t pages = 0;
	std::ifstream("/proc/self/statm") >> pages;
	return pages * sysconf(_SC_PAGESIZE);
}

size_t stackOfAThread()
{
	pthread_attr_t attr;
	size_t size = 0;
	pthread_getattr_default_np(&attr);
	pthread_attr_getstacksize(&attr, &size);
	pthread_attr_destroy(&attr);
	return size;
}

// A socket on the loopback interface that listens on a port of its own.
class Listener
{
	public:
		const int fd;
		struct sockaddr_in addr;

		explicit Listener(int backlog) : fd(socket(AF_INET, SOCK_STREAM, 0)), addr()
		{
			addr.sin_family = AF_INET;
			addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			socklen_t len = sizeof(addr);
			REQUIRE(bind(fd, (struct sockaddr *) &addr, len) == 0);
			REQUIRE(listen(fd, backlog) == 0);
			REQUIRE(getsockname(fd, (struct sockaddr *) &addr, &len) == 0);
		}
		~Listener() { close(fd); }
		std::string url() const { return "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)) + "/"; }

		// Whether a connection to this port is in that state at its other end, with nothing left to read there.
		bool hasPeerIn(unsigned int wanted) const
		{
			std::ifstream connections("/proc/net/tcp");
			std::string line;
			while (std::getline(connections, line))
			{
				unsigned int to, port, state, unread;
				if (sscanf(line.c_str(), " %*d: %*x:%*x %x:%x %x %*x:%x", &to, &port, &state, &unread) == 4 &&
				    to == addr.sin_addr.s_addr && port == ntohs(addr.sin_port) && state == wanted && unread == 0)
					return true;
			}
			return false;
		}
};

// A station that takes one request, says its piece and then hangs up or keeps silent for ten seconds.
class Station : public Listener
{
		std::atomic<bool> spoken, over;
		std::thread server;

		void serve(const std::string &piece, bool hangs_up)
		{
			const int client = accept(fd, NULL, NULL);
			std::string request;
			char c;
			while (request.find("\r\n\r\n") == std::string::npos && recv(client, &c, 1, 0) == 1)
				request += c;
			spoken = send(client, piece.data(), piece.size(), MSG_NOSIGNAL) == (ssize_t) piece.size();
			if (!hangs_up)
				soon([this] { return over.load(); });
			close(client);
		}

	public:
		explicit Station(const std::string &piece, bool hangs_up = false) : Listener(1), spoken(false), over(false)
		{
			server = std::thread([this, piece, hangs_up] { serve(piece, hangs_up); });
		}
		~Station()
		{
			over = true;
			shutdown(fd, SHUT_RDWR);
			server.join();
		}
		bool hasSpoken() const { return soon([this] { return spoken.load(); }); }
};

}

extern "C" struct hostent *gethostbyname(const char *name)
{
	typedef struct hostent *(*Lookup)(const char *);
	static const Lookup real = (Lookup) dlsym(RTLD_NEXT, "gethostbyname");
	lookups++;
	return real(name);
}

CBaseDec::RetCode CBaseDec::DecoderBase(CAudiofile * const in, const int, SharedState * const state, time_t * const, unsigned int * const)
{
	entered++;
	const Manner how = decoder;
	if (how == Reads)
	{
		FILE *f = f_open(in->Filename.c_str(), "r");
		char c;
		while (f != NULL && *state != STOP_REQ && f_read(&c, 1, 1, f) == 1);
		if (f != NULL)
			f_close(f);
	}
	else if (how != Ends)
	{
		while (how == Stalls && decoder == Stalls)
			usleep(1000);
		if (how == Jumps)
		{
			soon([state] { return *state == STOP_REQ; });
			*state = PLAY;	// as the decoders do after a jump
		}
		soon([state] { return *state == STOP_REQ; });
		usleep(100000);
	}
	left++;
	return OK;
}

bool CBaseDec::GetMetaDataBase(CAudiofile * const, const bool)
{
	return false;
}

void CBaseDec::Init()
{
}

TEST_CASE("tracks that end by themselves do not use up the address space", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const CAudiofile file("/media/a.mp3", CFile::FILE_MP3);
	const bool reopened = GENERATE(false, true);
	const int tracks = 40;
	size_t before = 0;

	INFO("the screen is opened anew for each track: " << reopened);
	decoder = Ends;
	for (int i = 0; i <= tracks; ++i)
	{
		if (reopened)
			player->init();
		REQUIRE(player->play(&file));
		REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
		if (i == 0)
			before = addressSpace();
	}
	// A thread that nobody joined keeps its stack.
	CHECK(addressSpace() < before + tracks / 2 * stackOfAThread());
}

TEST_CASE("a player that gets no thread is stopped", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const CAudiofile file("/media/a.mp3", CFile::FILE_MP3);
	const int was = entered;

	// There is no room for a stack of this size.
	pthread_attr_t usual, huge;
	REQUIRE(pthread_getattr_default_np(&usual) == 0);
	REQUIRE(pthread_attr_init(&huge) == 0);
	REQUIRE(pthread_attr_setstacksize(&huge, std::numeric_limits<size_t>::max() / 2 + 1) == 0);
	REQUIRE(pthread_setattr_default_np(&huge) == 0);
	const bool started = player->play(&file);
	REQUIRE(pthread_setattr_default_np(&usual) == 0);

	CHECK_FALSE(started);
	CHECK(player->getState() == CBaseDec::STOP);
	CHECK(entered == was);

	// And it plays again when there is one.
	decoder = Plays;
	REQUIRE(player->play(&file));
	player->stop();
	CHECK(left == was + 1);
}

TEST_CASE("a stop in the middle of a jump stops the player", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const CAudiofile file("/media/a.mp3", CFile::FILE_MP3);

	decoder = Jumps;
	REQUIRE(player->play(&file));
	CHECK(msToStop() < 5000);
	CHECK(player->getState() == CBaseDec::STOP);
	CHECK(left == entered);
}

TEST_CASE("a jump goes the way it was asked for in the middle of a scan", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const CAudiofile file("/media/a.mp3", CFile::FILE_MP3);

	decoder = Plays;
	REQUIRE(player->play(&file));
	player->rev();
	player->rev(30);
	CHECK(player->getState() == CBaseDec::REV);
	player->ff();
	player->ff(30);
	CHECK(player->getState() == CBaseDec::FF);
	// without the seconds it is the same key again, which ends the scan
	player->ff();
	CHECK(player->getState() == CBaseDec::PLAY);
	player->stop();
}

TEST_CASE("a station that goes silent lets the player stop", "[audioplay]")
{
	const std::string start = "HTTP/1.0", answer = start + " 200 OK\r\nContent-Type: audio/mpeg\r\n";
	const std::string piece = GENERATE_COPY(std::string(), start, answer, answer + "\r\nmusic");

	INFO("after it said: " << piece);
	Station station(piece);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
	decoder = Reads;
	REQUIRE(CAudioPlayer::getInstance()->play(&file));
	REQUIRE(station.hasSpoken());
	REQUIRE(soon([&station] { return station.hasPeerIn(TCP_ESTABLISHED); }));
	usleep(100000);	// until the player, which has read all of it, waits for more
	CHECK(msToStop() < 5000);
	CHECK(left == entered);
}

TEST_CASE("a station that is not reached lets the player stop", "[audioplay]")
{
	// Nobody accepts here and there is room for one to wait, so the next gets no answer.
	const Listener station(0);
	const int first = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(connect(first, (const struct sockaddr *) &station.addr, sizeof(station.addr)) == 0);

	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
	const int were = lookups;
	decoder = Reads;
	REQUIRE(CAudioPlayer::getInstance()->play(&file));
	REQUIRE(soon([&station] { return station.hasPeerIn(TCP_SYN_SENT); }));
	usleep(100000);	// until the player waits for the connection
	CHECK(msToStop() < 3000);
	CHECK(left == entered);
	// It would try again, but a stop cannot end a lookup, so each attempt looks for one before it.
	CHECK(lookups == were + 1);
	close(first);
}

TEST_CASE("an answer that breaks off ends the playback", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string piece = GENERATE(as<std::string>(), "HTTP/1.0", "HTTP/1.0 200 OK\r",
					   "HTTP/1.0 200 OK\r\nContent-Length:\r", "HTTP/1.0 302 Found\r\nLocation");

	INFO("after it said: " << piece);
	Station station(piece, true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
	const int were = lookups;
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(station.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(left == entered);
	CHECK(lookups == were + 1);	// and it leads nowhere else
}

TEST_CASE("a station that has moved is found even if its answer lacks the empty line", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	Station here("HTTP/1.0 302 Found\r\nLocation: " + there.url() + "\r\n", true);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);

	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(left == entered);
}

TEST_CASE("a station that has moved is followed to the address it names and no other", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string field = GENERATE(as<std::string>(), "Content-Location: ", "X-Location-Hint: ");
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true), other("HTTP/1.0 200 OK\r\n\r\nnoise", true);
	Station here("HTTP/1.0 302 Found\r\n" + field + other.url() + "\r\nLocation: " + there.url() + "\r\n\r\n", true);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);

	INFO("ahead of the address there is another one in the field " << field);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
}

TEST_CASE("a station that has moved and names no address ends the playback", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const bool empty = GENERATE(false, true), again = GENERATE(false, true);
	Station other("HTTP/1.0 200 OK\r\n\r\nnoise", true);
	Station there("HTTP/1.0 302 Found\r\n" + (empty ? "Location:\r\nServer: " + other.url() + "\r\n" : "") + "\r\n", true);
	Station here("HTTP/1.0 302 Found\r\nLocation: " + there.url() + "\r\n\r\n", true);
	const CAudiofile file(again ? here.url() : there.url(), CFile::STREAM_AUDIO);
	const int were = lookups;

	INFO("it has the field for the address, but empty: " << empty);
	INFO("the player was sent there by another station: " << again);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	player->stop();
	CHECK(lookups == were + 1 + again);
}

TEST_CASE("the audio player is out of its decoder before the program goes on to end", "[audioplay]")
{
	CHECK(inChild([](CAudioPlayer *player, const CAudiofile *file) {
		// A play and a stop, as the screen does them.
		decoder = Plays;
		if (!player->play(file))
			return 1;
		player->stop();
		if (entered != 1 || left != 1)
			return 2;

		if (!player->play(file) || !player->shutdown(30000))
			return 3;
		if (entered != 2 || left != 2 || player->getState() != CBaseDec::STOP)
			return 4;

		// Nothing plays after it, and there is nothing left to wait for.
		if (player->play(file) || !player->shutdown(0))
			return 5;
		return entered == 2 ? 0 : 6;
	}) == 0);
}

TEST_CASE("a decoder that stalls holds up the end of the program no longer than told", "[audioplay]")
{
	CHECK(inChild([](CAudioPlayer *player, const CAudiofile *file) {
		decoder = Stalls;
		if (!player->play(file) || !soon([] { return entered == 1; }))
			return 1;

		// It is asked to stop even if nobody waits for it.
		if (player->shutdown(0) || player->getState() != CBaseDec::STOP_REQ)
			return 2;

		const int64_t begin = time_monotonic_ms();
		if (player->shutdown(50))
			return 3;
		const int64_t waited = time_monotonic_ms() - begin;
		if (waited < 50 || waited > 3000)
			return 4;

		// A play() does not wait for it either.
		if (player->play(file))
			return 5;
		return left == 0 ? 0 : 6;
	}) == 0);
}

TEST_CASE("a track that waits for the one before does not start after the end", "[audioplay]")
{
	CHECK(inChild([](CAudioPlayer *player, const CAudiofile *file) {
		decoder = Stalls;
		if (!player->play(file) || !soon([] { return entered == 1; }))
			return 1;

		static std::atomic<bool> played(true);
		std::thread([player, file] { played = player->play(file); }).detach();
		if (!soon([player] { return player->getState() == CBaseDec::STOP_REQ; }))
			return 2;
		if (player->shutdown(50))
			return 3;

		decoder = Plays;
		if (!soon([] { return !played; }))
			return 4;
		return entered == 1 && left == 1 ? 0 : 5;
	}) == 0);
}
