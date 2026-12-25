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

#include <algorithm>
#include <atomic>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <driver/abstime.h>
#include <driver/audioplay.h>

// From driver/netfile.h, which cannot be included: it redefines fopen() and more.
extern "C" FILE *f_open(const char *, const char *);
extern "C" size_t f_read(void *, size_t, size_t, FILE *);
extern "C" int f_close(FILE *);
extern "C" int f_status(FILE *, void (*)(void *));

namespace
{

enum Manner
{
	Plays,		// until it is asked to stop
	Stalls,		// whatever it is asked
	Ends,		// at once, as at the end of a track
	Jumps,		// as Plays, but is in the middle of a jump at the first stop
	Reads,		// what it is given to play, until there is no more
	Listens,	// as Reads, and to what a station says about itself
	ListensLate	// as Listens, but not before it has read everything
};

std::atomic<Manner> decoder(Plays);
std::atomic<int> entered(0);	// how often the player went into a decoder
std::atomic<int> left(0);	// and came out of one
std::atomic<int> lookups(0);	// how often the address of a host was looked up
std::atomic<bool> listening(false);	// whether the player would take what a station says about itself
std::atomic<size_t> atOnce(1);	// how much the decoder asks for at a time
std::atomic<int> port80(0);	// the port that stands in for 80, where only root may listen
std::atomic<int> port443(0);	// and the one for 443
std::string heard;		// what the decoder last read, for whoever has seen the player stop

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

size_t openFiles()
{
	size_t count = 0;
	DIR *dir = opendir("/proc/self/fd");
	while (dir != NULL && readdir(dir) != NULL)
		++count;
	if (dir != NULL)
		closedir(dir);
	return count;
}

// The program ignores this signal, since whoever it talks to may hang up at any time.
class NoPipeSignal
{
		const sighandler_t before;

	public:
		NoPipeSignal() : before(signal(SIGPIPE, SIG_IGN)) {}
		~NoPipeSignal() { signal(SIGPIPE, before); }
};

// The TLS library is not to be taken apart at the end of the program: the thread that passed the last station on may
// still be using it then. Neutrino leaves it as it is, too.
const int keepsLibrary = OPENSSL_init_crypto(OPENSSL_INIT_NO_ATEXIT, NULL);

// What the encrypted stations show for themselves: a certificate that nobody has signed but them.
SSL_CTX *certificate()
{
	static SSL_CTX *ctx = NULL;
	if (ctx != NULL)
		return ctx;

	EVP_PKEY *key = NULL;
	EVP_PKEY_CTX *maker = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);
	REQUIRE(EVP_PKEY_keygen_init(maker) == 1);
	REQUIRE(EVP_PKEY_CTX_set_ec_paramgen_curve_nid(maker, NID_X9_62_prime256v1) == 1);
	REQUIRE(EVP_PKEY_keygen(maker, &key) == 1);
	EVP_PKEY_CTX_free(maker);

	X509 *cert = X509_new();
	X509_set_version(cert, 2);
	ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
	X509_gmtime_adj(X509_getm_notBefore(cert), -3600);
	X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
	X509_NAME_add_entry_by_txt(X509_get_subject_name(cert), "CN", MBSTRING_ASC, (const unsigned char *) "station", -1, -1, 0);
	X509_set_issuer_name(cert, X509_get_subject_name(cert));
	X509_set_pubkey(cert, key);
	REQUIRE(X509_sign(cert, key, EVP_sha256()) > 0);

	ctx = SSL_CTX_new(TLS_server_method());
	REQUIRE(SSL_CTX_use_certificate(ctx, cert) == 1);
	REQUIRE(SSL_CTX_use_PrivateKey(ctx, key) == 1);
	X509_free(cert);
	EVP_PKEY_free(key);
	return ctx;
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
		std::string url(const std::string &protocol = "http") const
		{
			return protocol + "://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)) + "/";
		}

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

// Whether the player gives up its connection to a station by itself. The stations here hang up after ten seconds.
bool isLeft(const Listener &station)
{
	const int64_t begin = time_monotonic_ms();
	return soon([&station] { return !station.hasPeerIn(TCP_ESTABLISHED); }) && time_monotonic_ms() - begin < 3000;
}

enum Wire
{
	Clear,
	Encrypted,
	WithGoodbye,	// encrypted as well, but this one says so before it hangs up
	WithNewKeys,	// asks for new keys before it listens
	WithoutNewKeys	// asks for them as well, but then does not go on
};

// A station that takes one request, says its piece and then hangs up or keeps silent for ten seconds.
// What it is to say later it adds as soon as the player listens, and it may have a piece for a second request.
class Station : public Listener
{
		const NoPipeSignal ignored;
		const Wire wire;
		SSL_CTX *const tls;
		std::atomic<bool> spoken, over;
		std::string request;
		std::thread server;

		static void hold(int client, int on) { setsockopt(client, IPPROTO_TCP, TCP_CORK, &on, sizeof(on)); }

		bool serve(const std::string &piece, bool hangs_up, const std::string &later, bool last)
		{
			const int client = accept(fd, NULL, NULL);
			SSL *const ssl = tls != NULL ? SSL_new(tls) : NULL;
			const bool renews = wire == WithNewKeys || wire == WithoutNewKeys;
			if (renews)
			{
				// only the protocols before TLS 1.3 know this; the wish goes out together with the last words of the start
				SSL_set_max_proto_version(ssl, TLS1_2_VERSION);
				hold(client, 1);
			}
			if (ssl != NULL && (SSL_set_fd(ssl, client) != 1 || SSL_accept(ssl) != 1))
				shutdown(client, SHUT_RDWR);
			if (renews)
			{
				if (SSL_renegotiate(ssl) != 1 || SSL_do_handshake(ssl) != 1)
					shutdown(client, SHUT_RDWR);
				hold(client, 0);
			}
			const auto hear = [=](char *c) { return (ssl != NULL ? SSL_read(ssl, c, 1) : recv(client, c, 1, 0)) == 1; };
			const auto say = [=](const std::string &what)
			{
				const ssize_t size = what.size();
				return size == 0 || (ssl != NULL ? SSL_write(ssl, what.data(), size) : send(client, what.data(), size, MSG_NOSIGNAL)) == size;
			};
			char c;
			request.clear();
			while (wire != WithoutNewKeys && request.find("\r\n\r\n") == std::string::npos && hear(&c))
				request += c;
			bool all = wire == WithoutNewKeys || say(piece);
			if (!later.empty())
				all = all && soon([] { return listening.load(); }) && say(later);
			spoken = all && last;
			if (!hangs_up)
				soon([this] { return over.load(); });
			if (wire == WithGoodbye)
				SSL_shutdown(ssl);
			SSL_free(ssl);
			close(client);
			return all;
		}

	public:
		explicit Station(const std::string &piece, bool hangs_up = false, const std::string &later = "",
				 const std::string &second = "", Wire by = Clear)
			: Listener(1), wire(by), tls(by != Clear ? certificate() : NULL), spoken(false), over(false)
		{
			server = std::thread([=] {
				if (serve(piece, hangs_up, later, second.empty()) && !second.empty())
					serve(second, hangs_up, "", true);
			});
		}
		~Station()
		{
			over = true;
			shutdown(fd, SHUT_RDWR);
			server.join();
		}
		std::string url() const { return Listener::url(wire != Clear ? "https" : "http"); }
		bool hasSpoken() const { return soon([this] { return spoken.load(); }); }
		void hangUp() { over = true; }
		const std::string &wasAsked() const { return request; }	// last, for whoever knows that it has spoken
};

// A file with a name of its own that ends as told.
class TempFile
{
	public:
		std::string name;

		TempFile(const std::string &ending, const std::string &text) : name("/tmp/test_audioplay.XXXXXX" + ending)
		{
			const int fd = mkstemps(&name[0], ending.size());
			REQUIRE(fd >= 0);
			close(fd);
			std::ofstream(name) << text;
		}
		~TempFile() { unlink(name.c_str()); }
};

// Sound as a station sends it, with what it says about itself after each so many bytes.
std::string withTitles(const std::string &sound, size_t every, const std::vector<std::string> &said)
{
	std::string all;
	for (size_t at = 0, i = 0; at < sound.size(); at += every, ++i)
	{
		const std::string text = i < said.size() ? said[i] : "";
		const size_t blocks = (text.size() + 15) / 16;
		all += sound.substr(at, every);
		if (at + every <= sound.size())
			all += (char) blocks + text + std::string(16 * blocks - text.size(), '\0');
	}
	return all;
}

std::string inChunks(const std::string &all, size_t size)
{
	std::string out;
	char head[16];
	for (size_t at = 0; at < all.size(); at += size)
	{
		snprintf(head, sizeof(head), "%zx\r\n", std::min(size, all.size() - at));
		out += head + all.substr(at, size) + "\r\n";
	}
	return out + "0\r\n\r\n";
}

// Leaves something behind on the stack for what is called next and does not say how it starts.
__attribute__((noinline)) void soilTheStack()
{
	volatile char used[65536];
	for (size_t i = 0; i < sizeof(used); ++i)
		used[i] = 'Z';
}

}

extern "C" struct hostent *gethostbyname(const char *name)
{
	typedef struct hostent *(*Lookup)(const char *);
	static const Lookup real = (Lookup) dlsym(RTLD_NEXT, "gethostbyname");
	lookups++;
	return real(name);
}

extern "C" int connect(int fd, const struct sockaddr *to, socklen_t len)
{
	typedef int (*Connect)(int, const struct sockaddr *, socklen_t);
	static const Connect real = (Connect) dlsym(RTLD_NEXT, "connect");
	struct sockaddr_in there;
	if (to->sa_family != AF_INET || len != sizeof(there))
		return real(fd, to, len);
	memcpy(&there, to, len);
	if (port80 != 0 && there.sin_port == htons(80))
		there.sin_port = htons(port80);
	if (port443 != 0 && there.sin_port == htons(443))
		there.sin_port = htons(port443);
	return real(fd, (const struct sockaddr *) &there, len);
}

CBaseDec::RetCode CBaseDec::DecoderBase(CAudiofile * const in, const int, SharedState * const state, time_t * const played, unsigned int * const)
{
	entered++;
	const Manner how = decoder;
	if (how == Reads || how == Listens || how == ListensLate)
	{
		soilTheStack();
		*played = 42;
		// as the player does it
		FILE *f = f_open(in->Filename.c_str(), in->Filename.find(".flv") == std::string::npos ? "r" : "rc");
		const auto listen = [f] { f_status(f, [](void *said) { CAudioPlayer::getInstance()->sc_callback(said); }); };
		if (f != NULL && how == Listens)
			listen();
		listening = true;
		heard.clear();
		std::vector<char> piece(atOnce);
		size_t size;
		while (f != NULL && *state != STOP_REQ && (size = f_read(piece.data(), 1, piece.size(), f)) > 0)
			heard.append(piece.data(), size);
		if (f != NULL && how == ListensLate)
			listen();
		if (f != NULL)
			f_close(f);
		listening = false;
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

TEST_CASE("a station that has moved is found whichever way it says so", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string answer = GENERATE(as<std::string>(), "301 Moved Permanently", "302 Found", "303 See Other",
					    "307 Temporary Redirect", "308 Permanent Redirect");
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	Station here("HTTP/1.0 " + answer + "\r\nLocation: " + there.url() + "\r\n\r\n", true);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);

	INFO("it says " << answer);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
}

TEST_CASE("a station that has moved within its server is asked there for the new path", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Station station("HTTP/1.0 302 Found\r\nLocation: /new?of=http://127.0.0.1:1/old\r\n\r\n", true, "",
			"HTTP/1.0 200 OK\r\n\r\nmusic");
	const CAudiofile file("http://me:mine@" + station.url().substr(7), CFile::STREAM_AUDIO);

	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(station.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET /new?of=http://127.0.0.1:1/old HTTP/1.1\r\n"));
	CHECK_THAT(station.wasAsked(), Catch::Matchers::Contains("\r\nAuthorization: Basic bWU6bWluZQ==\r\n"));
	CHECK(heard == "music");
}

TEST_CASE("a station that has moved to an address without a port is asked at port 80", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	Station here("HTTP/1.0 302 Found\r\nLocation: http://127.0.0.1/\r\n\r\n", true);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);

	port80 = ntohs(there.addr.sin_port);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	port80 = 0;
}

TEST_CASE("the answer of a station counts to its end even if it is long", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string much = "Set-Cookie: " + std::string(6000, 'x') + "\r\n";
	Station there("HTTP/1.0 200 OK\r\n" + much + "icy-name: Radio Eins\r\n\r\nmusic", true);
	Station here("HTTP/1.0 302 Found\r\n" + much + "Location: " + there.url() + "\r\n\r\n", true);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);

	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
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

TEST_CASE("a station is asked for the address it has unless that is too long", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const size_t length = GENERATE(100, 2047, 2048, 2200, 5000);
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	const std::string address = station.url() + std::string(length - station.url().size(), 'x');
	const CAudiofile file(address, CFile::STREAM_AUDIO);

	INFO("the address has a length of " << length);
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	if (length < 2048)
	{
		CHECK(station.hasSpoken());
		CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET " + address.substr(address.find('x') - 1) + " HTTP/1.1\r\n"));
	}
	CHECK(heard == (length < 2048 ? "music" : ""));
}

TEST_CASE("a station gets the login its address has", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string login = GENERATE(as<std::string>(), "a", "me:mine", "you:yours", "us:ours!", "user:" + std::string(1900, 'x'));
	const std::string field = login == "a" ? "YQ==" : login == "me:mine" ? "bWU6bWluZQ==" : login == "you:yours" ? "eW91OnlvdXJz" :
				  login == "us:ours!" ? "dXM6b3VycyE=" : "";
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	const CAudiofile file("http://" + login + "@" + station.url().substr(7), CFile::STREAM_AUDIO);

	INFO("it is " << login);
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(station.hasSpoken());
	if (!field.empty())
		CHECK_THAT(station.wasAsked(), Catch::Matchers::Contains("\r\nAuthorization: Basic " + field + "\r\n"));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
}

TEST_CASE("blanks ahead of the address of a station do not count", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string blanks = GENERATE(as<std::string>(), " ", "   ", "\t ");
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	std::string path;
	for (int i = 0; path.size() < 300; ++i)
		path += std::to_string(i);
	const CAudiofile file(blanks + station.url() + path, CFile::STREAM_AUDIO);

	INFO("there are " << blanks.size());
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(station.hasSpoken());
	CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET /" + path + " HTTP/1.1\r\n"));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
}

TEST_CASE("the name of another protocol further on in an address does not count", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string name = GENERATE(as<std::string>(), "newscast", "musicast", "icy");
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	const CAudiofile file(station.url() + name, CFile::STREAM_AUDIO);

	INFO("it goes on with " << name);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
	CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET /" + name + " HTTP/1.1\r\n"));
}

TEST_CASE("a file that holds the address of a station leads to it", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string ahead = GENERATE(as<std::string>(), "", "URL=", "[InternetShortcut]\r\nURL=");
	const std::string behind = GENERATE(as<std::string>(), "\nand a second line\n", "\r\nIconIndex=0\r\n", "");
	const std::string ending = GENERATE(as<std::string>(), ".url", ".URL");
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	const TempFile kept(ending, ahead + station.url() + "icy" + behind);
	const CAudiofile file(kept.name, CFile::STREAM_AUDIO);

	INFO("its name ends in " << ending << ", ahead of the address it has: " << ahead << ", behind it: " << behind);
	decoder = Reads;
	CHECK(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
	CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET /icy HTTP/1.1\r\n"));
}

TEST_CASE("a name with .url in the middle and the address of a station stand for themselves", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const bool on_disk = GENERATE(true, false);
	const std::string there = GENERATE(as<std::string>(), "my.url.files/live", "live.url", "live.URL");
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true);
	const TempFile song(".url.mp3", "music");
	const CAudiofile file(on_disk ? song.name : station.url() + there, on_disk ? CFile::FILE_MP3 : CFile::STREAM_AUDIO);

	INFO("it is " << file.Filename);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
}

TEST_CASE("the sound of a station comes whole and without what it says in between", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const size_t every = GENERATE(0, 100, 1000, 1023, 1024, 16000);	// 0 for a station that says nothing
	const size_t chunk = GENERATE(0, 1, 700, 1024, 5000);			// 0 for one that sends it in one piece
	std::string sound, answer = "HTTP/1.1 200 OK\r\n";
	std::vector<std::string> said;

	for (int i = 0; i < 100000; ++i)
		sound += (char) (i * 31 % 251);
	// blocks of many lengths up to the longest, among them some that end with a kilobyte of what is sent
	for (size_t length = 0; length <= 4080; length += 16 * (1 + length % 3))
		said.push_back(("StreamTitle='" + std::to_string(length) + "';" + std::string(4080, ' ')).substr(0, length));
	if (every != 0)
		answer += "icy-metaint: " + std::to_string(every) + "\r\n";
	if (chunk != 0)
		answer += "transfer-encoding: chunked\r\n";
	const std::string all = every != 0 ? withTitles(sound, every, said) : sound;
	Station station(answer + "\r\n" + (chunk != 0 ? inChunks(all, chunk) : all), true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("it says something every " << every << " bytes, in chunks of " << chunk);
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard.size() == sound.size());
	CHECK(heard == sound);
}

TEST_CASE("the sound of a station comes whole even if it is ahead of the decoder", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	std::string sound;

	atOnce = GENERATE(1, 1000, 4096, 300000);
	// ten times what the player keeps of it, or twice if that is to be read byte by byte
	for (int i = 0; i < (atOnce == 1 ? 400000 : 2000000); ++i)
		sound += (char) (i * 31 % 251);
	Station station("HTTP/1.0 200 OK\r\n\r\n" + sound, true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("the decoder asks for " << atOnce << " bytes at a time");
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard.size() == sound.size());
	CHECK(heard == sound);
	atOnce = 1;
}

TEST_CASE("the end of the sound is played even if the decoder asks for more", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string sound = GENERATE(as<std::string>(), "music", std::string(1024, 'm'));	// a kilobyte is passed on at once
	const std::string rest = GENERATE(as<std::string>(), "", " and speech");
	const bool lingers = GENERATE(true, false);
	Station station("HTTP/1.0 200 OK\r\n\r\n" + sound, !lingers, rest);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("there are " << sound.size() << " bytes of it and then " << rest.size() << ", and the station hangs up later: " << lingers);
	atOnce = 4096;
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(station.hasSpoken());
	if (lingers)
		usleep(100000);	// until the decoder, which has got all of it, waits for more
	station.hangUp();
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == sound + rest);
	atOnce = 1;
}

TEST_CASE("the size of a chunk is told from what else its line holds", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string before = GENERATE(as<std::string>{}, "", "000", std::string(31, '0'));
	const std::string behind = GENERATE(as<std::string>{}, "", "  ", ";a=1", " ; a=\"b 2\"");
	const std::string eol = GENERATE(as<std::string>{}, "\r\n", "\n");
	const std::string end = behind + eol;
	Station station("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + before + "5" + end + "music" + eol +
			before + "B" + end + " and speech" + eol + "0" + end + eol, true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("the player was sent " << before << "5" << behind << (eol.size() == 1 ? " with a mere line feed" : ""));
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music and speech");
}

TEST_CASE("artist and title are what a station says", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	std::string said, artist, title;
	std::tie(said, artist, title) = GENERATE(table<std::string, std::string, std::string>({
		{ "StreamTitle='Queen - Innuendo';StreamUrl='';", "Queen", "Innuendo" },
		{ "StreamTitle='Udo Jürgens - Über sieben Brücken';", "Udo Jürgens", "Über sieben Brücken" },
		{ "StreamTitle='The Rolling Stones - (I Can't Get No) Satisfaction';", "The Rolling Stones", "(I Can't Get No) Satisfaction" },
		{ "StreamTitle='Queen - Rock &amp; Roll';StreamUrl='x';", "Queen", "Rock &amp; Roll" },
		{ "StreamTitle='Queen -  - Innuendo';", "Queen", "Innuendo" },
		{ "StreamTitle='Queen, Innuendo';", "Queen", "Innuendo" },
		{ "StreamTitle='Queen - -1';", "Queen", "-1" },
		{ "StreamTitle='Queen - ';", "Queen", "" },
		{ "StreamTitle='Nachrichten';StreamUrl='http://127.0.0.1/a - b';", "", "Nachrichten" },
		{ "StreamTitle='Nachrichten'", "", "Nachrichten" },
		{ "StreamTitle=Nachrichten;", "", "Nachrichten" },
		{ "StreamTitle=Radio - Nachrichten;", "Radio", "Nachrichten" },
		{ "StreamTitle='';", "", "" },
	}));
	const std::string sound(1000, '.');
	Station station("HTTP/1.0 200 OK\r\nicy-metaint: 500\r\n\r\n", true, withTitles(sound, 500, { "StreamTitle='a - b';", said }));
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("it says " << said);
	decoder = Listens;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == sound);
	CHECK(player->getMetaData().artist == artist);
	CHECK(player->getMetaData().title == title);
}

TEST_CASE("a station sends chunks when the field for that says so", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	std::string field;
	bool chunks;
	std::tie(field, chunks) = GENERATE(table<std::string, bool>({
		{ "Transfer-Encoding: chunked", true },
		{ "transfer-encoding:chunked", true },
		{ "Transfer-Encoding:\tchunked", true },
		{ "Transfer-Encoding: identity", false },
		{ "X-Transfer-Encoding: chunked", false },
	}));
	Station station("HTTP/1.1 200 OK\r\n" + field + "\r\n\r\n" + (chunks ? inChunks("music", 2) : "music"), true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("it says " << field);
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == "music");
}

TEST_CASE("the first line of its answer says whether a station plays", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	std::string answer;
	bool plays;
	std::tie(answer, plays) = GENERATE(table<std::string, bool>({
		{ "ICY 200 OK", true },
		{ "\r\nHTTP/1.1 200 OK", true },
		{ "HTTP/1.0 200 OK\r\nVia: HTTP/1.1 proxy", true },
		{ "HTTP/1.0 404 Not Found\r\nX-Note: HTTP/1.1 200 OK", false },
		{ "SIP/2.0 200 OK\r\nVia: HTTP/1.1 200 OK", false },
	}));
	Station station(answer + "\r\n\r\nmusic", true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("it says " << answer);
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == (plays ? "music" : ""));
}

TEST_CASE("a station plays without a cache as well", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const bool moved = GENERATE(true, false);
	const std::string sent = withTitles(std::string(1000, '.'), 500, { "StreamTitle='a - b';" });
	Station there("ICY 200 OK\r\nicy-metaint: 500\r\n\r\n" + sent, true);
	const std::string address = "icy" + there.url().substr(4) + "live.flv";	// for these the player has none
	Station here("HTTP/1.0 307 Temporary Redirect\r\nLocation: " + address + "\r\n\r\n", true);
	const CAudiofile file(moved ? here.url() + "live.flv" : address, CFile::STREAM_AUDIO);

	INFO("the player was sent there by another station: " << moved);
	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard == sent);
}

TEST_CASE("the sound of an encrypted station comes whole", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const Wire wire = GENERATE(Encrypted, WithGoodbye);
	const size_t size = GENERATE(5, 1000000);	// the latter is more than fits in between
	std::string sound;

	for (size_t i = 0; i < size; ++i)
		sound += (char) (i * 31 % 251);
	Station station("HTTP/1.1 200 OK\r\nicy-metaint: 1000\r\nTransfer-Encoding: chunked\r\n\r\n" +
			inChunks(withTitles(sound, 1000, { "StreamTitle='a - b';" }), 1024), true, "", "", wire);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("there are " << size << " bytes of it, and at the end the station says goodbye: " << (wire == WithGoodbye));
	atOnce = 1000;
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(heard.size() == sound.size());
	CHECK(heard == sound);
	CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET / HTTP/1.1\r\nHost: " + station.url().substr(8, 9) + ":" +
								   std::to_string(ntohs(station.addr.sin_port)) + "\r\n"));
	atOnce = 1;
}

TEST_CASE("an encrypted station without a port in its address is asked at port 443", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const bool moved = GENERATE(false, true);
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true, "", "", Encrypted);
	Station here("HTTP/1.0 302 Found\r\nLocation: https://127.0.0.1/\r\n\r\n", true);
	const CAudiofile file(moved ? here.url() : "https://127.0.0.1/", CFile::STREAM_AUDIO);

	INFO("the player was sent there by another station: " << moved);
	port443 = ntohs(there.addr.sin_port);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK_THAT(there.wasAsked(), Catch::Matchers::Contains("\r\nHost: 127.0.0.1\r\n"));
	CHECK(heard == "music");
	port443 = 0;
}

TEST_CASE("a station that has moved is found whether it is encrypted there or here", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Wire from, to;
	std::tie(from, to) = GENERATE(table<Wire, Wire>({ { Clear, Encrypted }, { Encrypted, Clear }, { Encrypted, Encrypted } }));
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true, "", "", to);
	Station here("HTTP/1.0 301 Moved Permanently\r\nLocation: " + there.url() + "new\r\n\r\n", true, "", "", from);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);

	INFO("it has moved from " << here.url() << " to " << there.url());
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK_THAT(there.wasAsked(), Catch::Matchers::StartsWith("GET /new HTTP/1.1\r\n"));
	CHECK(heard == "music");
}

TEST_CASE("the protocol in the address of a station may come in capitals", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string protocol = GENERATE(as<std::string>(), "HTTPS", "Https", "HTTP");
	const bool moved = GENERATE(false, true);
	Station there("HTTP/1.0 200 OK\r\n\r\nmusic", true, "", "", protocol == "HTTP" ? Clear : Encrypted);
	const std::string address = there.Listener::url(protocol) + "New";
	Station here("HTTP/1.0 302 Found\r\nLocation: " + address + "\r\n\r\n", true, "", "", Encrypted);
	const CAudiofile file(moved ? here.url() : address, CFile::STREAM_AUDIO);

	INFO("it is " << address << ", and the player was sent there by another station: " << moved);
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(there.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK_THAT(there.wasAsked(), Catch::Matchers::StartsWith("GET /New HTTP/1.1\r\n"));
	CHECK(heard == "music");
}

TEST_CASE("a station that has moved to another protocol ends the playback", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const std::string protocol = GENERATE(as<std::string>(), "rtsp", "ftp", "scast");
	const Wire from = GENERATE(Clear, Encrypted);
	const Listener there(1);
	Station here("HTTP/1.0 302 Found\r\nLocation: " + there.url(protocol) + "\r\n\r\n", true, "", "", from);
	const CAudiofile file(here.url(), CFile::STREAM_AUDIO);
	const int were = lookups;

	INFO("it has moved from " << here.url() << " to " << there.url(protocol));
	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(here.hasSpoken());
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	player->stop();
	CHECK(lookups == were + (from == Clear));
	CHECK(heard == "");
}

TEST_CASE("an encrypted station that has moved within its server stays encrypted", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Station station("HTTP/1.0 302 Found\r\nLocation: /new\r\n\r\n", true, "", "HTTP/1.0 200 OK\r\n\r\nmusic", Encrypted);
	const CAudiofile file("https://me:mine@" + station.url().substr(8), CFile::STREAM_AUDIO);

	decoder = Reads;
	REQUIRE(player->play(&file));
	REQUIRE(station.hasSpoken());
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK_THAT(station.wasAsked(), Catch::Matchers::StartsWith("GET /new HTTP/1.1\r\n"));
	CHECK_THAT(station.wasAsked(), Catch::Matchers::Contains("\r\nAuthorization: Basic bWU6bWluZQ==\r\n"));
	CHECK(heard == "music");
}

TEST_CASE("a station that is to be asked encrypted is never asked in the clear", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const NoPipeSignal ignored;
	const Listener station(5);
	std::string asked;
	std::thread server([&]
	{
		int client;
		while ((client = accept(station.fd, NULL, NULL)) >= 0)
		{
			const std::string piece = "HTTP/1.0 200 OK\r\n\r\nmusic";
			char all[4096];
			const ssize_t size = recv(client, all, sizeof(all), 0);
			asked += std::string(all, std::max<ssize_t>(size, 0));
			send(client, piece.data(), piece.size(), MSG_NOSIGNAL);
			close(client);
		}
	});
	const CAudiofile file("https://me:mine@" + station.url().substr(7), CFile::STREAM_AUDIO);

	decoder = Reads;
	CHECK(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	shutdown(station.fd, SHUT_RDWR);
	server.join();
	CHECK_THAT(asked, Catch::Matchers::StartsWith("\x16\x03"));	// as TLS begins
	CHECK_THAT(asked, !Catch::Matchers::Contains("GET /") && !Catch::Matchers::Contains("bWU6bWluZQ"));
	CHECK(heard == "");
}

TEST_CASE("an encrypted station that nobody answers for ends the playback", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const NoPipeSignal ignored;
	std::string address;
	{
		const Listener gone(1);
		address = gone.url("https");
	}
	const CAudiofile file(address, CFile::STREAM_AUDIO);

	decoder = Reads;
	REQUIRE(player->play(&file));
	CHECK(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(left == entered);
	CHECK(heard == "");
}

TEST_CASE("a program that is started does not get the connection to an encrypted station", "[audioplay]")
{
	Station station("HTTP/1.0 200 OK\r\n\r\nmusic", false, "", "", Encrypted);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	decoder = Reads;
	REQUIRE(CAudioPlayer::getInstance()->play(&file));
	REQUIRE(station.hasSpoken());
	int connections = 0;
	for (int fd = 0; fd < 1024; ++fd)
	{
		struct sockaddr_in peer;
		socklen_t len = sizeof(peer);
		if (getpeername(fd, (struct sockaddr *) &peer, &len) != 0 || peer.sin_family != AF_INET || peer.sin_port != station.addr.sin_port)
			continue;
		++connections;
		CHECK((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0);
	}
	CHECK(connections == 1);
	CHECK(msToStop() < 3000);
}

TEST_CASE("an encrypted station that goes silent lets the player stop", "[audioplay]")
{
	const std::string start = "HTTP/1.0", answer = start + " 200 OK\r\nContent-Type: audio/mpeg\r\n";
	const std::string piece = GENERATE_COPY(std::string(), start, answer, answer + "\r\nmusic");
	const size_t open = openFiles();

	INFO("after it said: " << piece);
	{
		Station station(piece, false, "", "", Encrypted);
		const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
		decoder = Reads;
		REQUIRE(CAudioPlayer::getInstance()->play(&file));
		REQUIRE(station.hasSpoken());
		REQUIRE(soon([&station] { return station.hasPeerIn(TCP_ESTABLISHED); }));
		usleep(100000);	// until the player, which has read all of it, waits for more
		CHECK(msToStop() < 5000);
		CHECK(left == entered);
		CHECK(isLeft(station));
	}
	CHECK(soon([open] { return openFiles() == open; }));
}

TEST_CASE("an encrypted station may ask for new keys before it listens", "[audioplay]")
{
	const size_t open = openFiles();
	{
		CAudioPlayer *player = CAudioPlayer::getInstance();
		Station station("HTTP/1.0 200 OK\r\n\r\nmusic", true, "", "", WithNewKeys);
		const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
		decoder = Reads;
		REQUIRE(player->play(&file));
		REQUIRE(station.hasSpoken());
		REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
		CHECK(heard == "music");
	}
	CHECK(soon([open] { return openFiles() == open; }));
}

TEST_CASE("an encrypted station that asks for new keys and goes silent is left", "[audioplay]")
{
	const size_t open = openFiles();
	{
		Station station("", false, "", "", WithoutNewKeys);
		const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
		decoder = Reads;
		REQUIRE(CAudioPlayer::getInstance()->play(&file));
		REQUIRE(station.hasSpoken());
		usleep(100000);	// until the player has something to say
		CHECK(msToStop() < 3000);
		CHECK(left == entered);
		CHECK(isLeft(station));
	}
	CHECK(soon([open] { return openFiles() == open; }));
}

TEST_CASE("an encrypted station that is not reached lets the player stop", "[audioplay]")
{
	// Nobody accepts here. One or two may wait, and whoever waits gets no answer when it wants to encrypt.
	const NoPipeSignal ignored;
	const bool waits = GENERATE(true, false);
	const size_t open = openFiles();

	INFO("the player is connected but gets no answer: " << waits);
	{
		const Listener station(waits ? 1 : 0);
		const int first = socket(AF_INET, SOCK_STREAM, 0);
		if (!waits)
			REQUIRE(connect(first, (const struct sockaddr *) &station.addr, sizeof(station.addr)) == 0);

		const unsigned int state = waits ? TCP_ESTABLISHED : TCP_SYN_SENT;
		const CAudiofile file(station.url("https"), CFile::STREAM_AUDIO);
		decoder = Reads;
		REQUIRE(CAudioPlayer::getInstance()->play(&file));
		REQUIRE(soon([&station, state] { return station.hasPeerIn(state); }));
		usleep(100000);	// until the player waits for the answer
		CHECK(msToStop() < 3000);
		CHECK(left == entered);
		CHECK(soon([&station, state] { return !station.hasPeerIn(state); }));
		close(first);
	}
	CHECK(soon([open] { return openFiles() == open; }));
}

TEST_CASE("the player stops while an encrypted station has more to say than fits in between", "[audioplay]")
{
	const size_t open = openFiles();
	{
		Station station("HTTP/1.0 200 OK\r\n\r\n" + std::string(50000000, '.'), true, "", "", Encrypted);
		const CAudiofile file(station.url(), CFile::STREAM_AUDIO);
		decoder = Reads;
		REQUIRE(CAudioPlayer::getInstance()->play(&file));
		REQUIRE(soon([] { return listening.load(); }));
		usleep(100000);	// until it all waits for the decoder
		CHECK(msToStop() < 3000);
		CHECK(left == entered);
	}
	CHECK(soon([open] { return openFiles() == open; }));
}

TEST_CASE("a station has the name and the genre it says and else none", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const bool named = GENERATE(true, false);
	Station station("HTTP/1.0 200 OK\r\nicy-metaint: 500\r\n" +
			std::string(named ? "icy-name: Radio Eins\r\nicy-genre: Schlager\r\n" : "") + "\r\n",
			true, withTitles(std::string(500, '.'), 500, { "StreamTitle='Queen - Innuendo';" }));
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("it says who it is: " << named);
	decoder = Listens;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(player->getMetaData().title == "Innuendo");
	CHECK(player->getMetaData().sc_station == (named ? "Radio Eins" : ""));
	CHECK(player->getMetaData().genre == (named ? "Schlager" : ""));
}

TEST_CASE("the title a station says before the player listens is not lost", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Station station("HTTP/1.0 200 OK\r\nicy-metaint: 500\r\nicy-name: Radio Eins\r\n\r\n" +
			withTitles(std::string(1000, '.'), 500, { "StreamTitle='a - b';", "StreamTitle='Queen - Innuendo';" }), true);
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	decoder = ListensLate;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(player->getMetaData().artist == "Queen");
	CHECK(player->getMetaData().title == "Innuendo");
	CHECK(player->getMetaData().sc_station == "Radio Eins");
}

TEST_CASE("a new title is new until the screen has seen it", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	const bool again = GENERATE(false, true);
	const std::string title = "StreamTitle='Queen - Innuendo';";
	Station station("HTTP/1.0 200 OK\r\nicy-metaint: 500\r\n\r\n", true,
			withTitles(std::string(1000, '.'), 500, { title, again ? title : "" }));
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	INFO("it says the title again: " << again);
	decoder = Listens;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	if (!again)
		CHECK(player->getMetaData().title == "Innuendo");	// read by somebody else
	CHECK(player->hasMetaDataChanged());
	CHECK_FALSE(player->hasMetaDataChanged());
}

TEST_CASE("a song is copied whole while the station goes on to the next", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	// each has one letter for its artist and its title, and as many of them as no other
	std::vector<std::string> songs, said;
	for (size_t i = 0; i < 26; ++i)
		songs.push_back(std::string(20 + i * 7 % 26 * 70, 'a' + i));
	for (size_t i = 0; i < 4000; ++i)
		said.push_back("StreamTitle='" + songs[i % songs.size()] + " - " + songs[i % songs.size()] + "';");
	Station station("HTTP/1.0 200 OK\r\nicy-metaint: 16\r\n\r\n", true,
			withTitles(std::string(16 * said.size(), '.'), 16, said));
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	decoder = Listens;
	REQUIRE(player->play(&file));
	size_t torn = 0;
	const int64_t end = time_monotonic_ms() + 10000;
	while (player->getState() != CBaseDec::STOP && time_monotonic_ms() < end)
	{
		const CAudioMetaData copy = player->getMetaData();
		if (copy.artist != copy.title ||
		    (!copy.title.empty() && std::find(songs.begin(), songs.end(), copy.title) == songs.end()))
			torn++;
	}
	player->stop();
	CHECK(torn == 0);
	CHECK(player->getMetaData().title == songs[(said.size() - 1) % songs.size()]);
}

TEST_CASE("the clock of a station does not start anew with each title", "[audioplay]")
{
	CAudioPlayer *player = CAudioPlayer::getInstance();
	Station station("HTTP/1.0 200 OK\r\nicy-metaint: 500\r\n\r\n", true,
			withTitles(std::string(500, '.'), 500, { "StreamTitle='Queen - Innuendo';" }));
	const CAudiofile file(station.url(), CFile::STREAM_AUDIO);

	decoder = Listens;
	REQUIRE(player->play(&file));
	REQUIRE(soon([player] { return player->getState() == CBaseDec::STOP; }));
	CHECK(player->getMetaData().title == "Innuendo");
	CHECK(player->getTimePlayed() == 42);
}

TEST_CASE("the tags of Ogg and FLAC files go by their whole names", "[audioplay]")
{
	CAudioMetaData data;
	const auto take = [&data](const std::string &comment)
	{
		// just as much memory as it needs, for the address sanitizer
		std::vector<char> exact(comment.c_str(), comment.c_str() + comment.size() + 1);
		data.setComment(exact.data());
	};
	for (const char *comment : { "ARTIST=Nena", "title=99 Luftballons", "Album=Nena", "genre=Pop", "DATE=1983", "TrackNumber=3" })
		take(comment);
	// other names with a known one in them, a known one within a value, and names without a value
	for (const char *comment : { "ALBUMARTIST=Various", "SUBTITLE=live", "COMMENT=ends with TITLE", "RELEASEDATE=2002", "ARTIST", "DATE", "" })
		take(comment);
	CHECK(data.artist == "Nena");
	CHECK(data.title == "99 Luftballons");
	CHECK(data.album == "Nena");
	CHECK(data.genre == "Pop");
	CHECK(data.date == "1983");
	CHECK(data.track == "3");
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
