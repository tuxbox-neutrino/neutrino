/*
 * test_listedfetch.cpp - what a fetch of an address a channel list names refuses
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * A channel list names addresses the box fetches by itself: logos and guide
 * sources. Such a fetch takes http and https only, connects to no address of
 * this machine and to no proxy. The cases fetch from servers of their own on
 * this machine; where a fetch has to get through, the rule about this machine
 * is swapped for a list of the case's own.
 */

#include "support/catch.hpp"
#include "support/fetchserver.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <system/helpers.h>
#include <system/settings.h>

extern SNeutrinoSettings g_settings;

namespace
{

/* A folder of the case's own, with "from" for what a file address names and
   "to" for what is fetched. Removed however the case ends. */
struct Folder
{
	std::string dir;
	std::string from;
	std::string to;

	Folder()
	{
		char made[] = "/tmp/test_listedfetch_XXXXXX";
		REQUIRE(mkdtemp(made) != NULL);
		dir = made;
		from = dir + "/from";
		to = dir + "/to";
		REQUIRE(mkdir(from.c_str(), 0700) == 0);
		REQUIRE(mkdir(to.c_str(), 0700) == 0);
	}

	~Folder()
	{
		(void) system(("rm -rf " + dir).c_str());
	}

	// what lies in "to"
	std::vector<std::string> fetched() const
	{
		std::vector<std::string> names;
		DIR *d = opendir(to.c_str());
		if (d == NULL)
			return names;
		while (struct dirent *e = readdir(d))
		{
			if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0)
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
	char buf[256];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		got.append(buf, n);
	fclose(f);
	return got;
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

// One variable of the environment, set or removed for the case and put back.
struct EnvVar
{
	std::string name;
	bool        had;
	std::string was;

	EnvVar(const char *n, const char *value) : name(n), had(false)
	{
		const char *v = getenv(n);
		had = v != NULL;
		if (had)
			was = v;
		if (value != NULL)
			setenv(n, value, 1);
		else
			unsetenv(n);
	}
	~EnvVar()
	{
		if (had)
			setenv(name.c_str(), was.c_str(), 1);
		else
			unsetenv(name.c_str());
	}
};

// The box's proxy setting for the case, put back after.
struct ProxySetting
{
	std::string was;

	explicit ProxySetting(const std::string &value)
	{
		CSettingsTextGuard lock;
		was = g_settings.softupdate_proxyserver;
		g_settings.softupdate_proxyserver = value;
	}
	~ProxySetting()
	{
		CSettingsTextGuard lock;
		g_settings.softupdate_proxyserver = was;
	}
};

// The first IPv4 address of an interface that is up and is no loopback.
std::string firstInterfaceAddress()
{
	std::string found;
	struct ifaddrs *list = NULL;
	if (getifaddrs(&list) != 0)
		return found;
	for (struct ifaddrs *i = list; i != NULL && found.empty(); i = i->ifa_next)
	{
		if (i->ifa_addr == NULL || i->ifa_addr->sa_family != AF_INET)
			continue;
		if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK))
			continue;
		char buf[INET_ADDRSTRLEN];
		const struct sockaddr_in *v4 = (const struct sockaddr_in *) i->ifa_addr;
		if (inet_ntop(AF_INET, &v4->sin_addr, buf, sizeof(buf)) != NULL)
			found = buf;
	}
	freeifaddrs(list);
	return found;
}

// What "localhost" resolves to on this host, as numeric text.
std::set<std::string> localhostAddresses()
{
	std::set<std::string> found;
	struct addrinfo hints;
	std::memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo *res = NULL;
	if (getaddrinfo("localhost", NULL, &hints, &res) != 0)
		return found;
	for (struct addrinfo *i = res; i != NULL; i = i->ai_next)
	{
		char buf[INET6_ADDRSTRLEN];
		const void *where = NULL;
		if (i->ai_family == AF_INET)
			where = &((const struct sockaddr_in *) i->ai_addr)->sin_addr;
		else if (i->ai_family == AF_INET6)
			where = &((const struct sockaddr_in6 *) i->ai_addr)->sin6_addr;
		if (where != NULL && inet_ntop(i->ai_family, where, buf, sizeof(buf)) != NULL)
			found.insert(buf);
	}
	freeaddrinfo(res);
	return found;
}

// A fetch a rule has to stop: not made, said to be refused, nothing written.
void refusedFetch(const std::string &address, Folder &f)
{
	INFO("address: " << address);
	bool refused = false;
	CHECK_FALSE(downloadListedUrl(address, f.to + "/got", " ", 5, &refused));
	CHECK(refused);
	CHECK(f.fetched().empty());
}

// A fetch that has to get through, with what the server sent.
void madeFetch(const std::string &address, Folder &f, const std::string &text)
{
	INFO("address: " << address);
	bool refused = true;
	CHECK(downloadListedUrl(address, f.to + "/got", " ", 5, &refused));
	CHECK_FALSE(refused);
	CHECK(textOf(f.to + "/got") == text);
	unlink((f.to + "/got").c_str());
}

} // namespace

TEST_CASE("the rule about this machine takes loopback, the zero networks and the own addresses", "[helpers][listed-fetch]")
{
	std::vector<std::string> own;
	own.push_back("10.1.2.3");
	own.push_back("2001:db8::5");
	own.push_back("fe80::1");
	own.push_back("fe80::2%eth1");

	const char *const machine[] =
	{
		"127.0.0.1", "127.1.2.3", "0.0.0.0", "0.1.2.3",
		"::1", "::", "::127.0.0.1", "::ffff:127.0.0.1", "::ffff:0.0.0.0",
		"10.1.2.3", "2001:db8::5", "fe80::1", "fe80::1%eth0", "fe80::2",
		"::ffff:10.1.2.3",
		// a name, a short form and an IPv4 address with a zone are no addresses
		"", "localhost", "8.8.8", "10.1.2.3%eth0"
	};
	for (size_t i = 0; i < sizeof(machine) / sizeof(machine[0]); ++i)
	{
		INFO("address: '" << machine[i] << "'");
		CHECK(listedFetchIsThisMachine(machine[i], own));
	}
	// a text with a null byte in it is no address either
	CHECK(listedFetchIsThisMachine(std::string("8.8.8.8\0", 8), own));

	const char *const other[] =
	{
		// a neighbour in the own network is another machine
		"10.1.2.4", "8.8.8.8", "2001:db8::1", "::ffff:8.8.8.8", "fe80::3"
	};
	for (size_t i = 0; i < sizeof(other) / sizeof(other[0]); ++i)
	{
		INFO("address: " << other[i]);
		CHECK_FALSE(listedFetchIsThisMachine(other[i], own));
	}
}

TEST_CASE("a fetch of a listed address takes http and https only", "[helpers][listed-fetch]")
{
	FetchServer s;
	REQUIRE(s.start("127.0.0.1"));
	s.reply("*", FetchReply("fetched"));
	Folder f;
	put(f.from + "/secret", "a file of the box");
	char port[16];
	std::snprintf(port, sizeof(port), "%d", s.port());

	{
		// https gets as far as the connection, which the rule about this
		// machine then refuses; an address of another form ends before
		const unsigned before = listedFetchRefusalsForTest();
		refusedFetch(std::string("https://127.0.0.1:") + port + "/x", f);
		CHECK(listedFetchRefusalsForTest() - before == 1);
	}

	// nothing counts as this machine, so only the rule about the form refuses
	const std::vector<std::string> none;
	Rules rules(&none);

	refusedFetch("file://" + f.from + "/secret", f);
	refusedFetch(std::string("ftp://127.0.0.1:") + port + "/x", f);
	refusedFetch(std::string("gopher://127.0.0.1:") + port + "/_GET%20/x%20HTTP/1.0%0D%0A%0D%0A", f);
	refusedFetch(std::string("dict://127.0.0.1:") + port + "/d:x", f);
	refusedFetch(" " + s.url("127.0.0.1", "/x"), f);
	refusedFetch(s.url("127.0.0.1", "/x\r\nX-Added: 1"), f);
	refusedFetch(s.url("127.0.0.1", "/x y"), f);
	// each control character on its own, with no space beside it
	refusedFetch(s.url("127.0.0.1", "/x\ry"), f);
	refusedFetch(s.url("127.0.0.1", "/x\ny"), f);
	refusedFetch(s.url("127.0.0.1", "/x\ty"), f);
	refusedFetch(s.url("127.0.0.1", "/x\x7f" "y"), f);
	// curl would read the address only up to the null byte
	refusedFetch(s.url("127.0.0.1", std::string("/x\0y", 4)), f);

	const std::string base = s.url("127.0.0.1", "/");
	refusedFetch(base + std::string(4097 - base.size(), 'a'), f);
	CHECK(s.connections() == 0);

	// one character less is still taken
	madeFetch(base + std::string(4096 - base.size(), 'a'), f, "fetched");
	CHECK(s.connections() == 1);
}

TEST_CASE("a fetch of a listed address never connects to this machine", "[helpers][listed-fetch]")
{
	FetchServer v4;
	REQUIRE(v4.start("127.0.0.1"));
	v4.reply("*", FetchReply("fetched"));
	FetchServer v6;
	const bool has_v6 = v6.start("::1");
	if (has_v6)
		v6.reply("*", FetchReply("fetched"));

	Folder f;
	refusedFetch(v4.url("127.0.0.1", "/logo.png"), f);
	refusedFetch(v4.url("127.1.2.3", "/logo.png"), f);
	refusedFetch(v4.url("localhost", "/logo.png"), f);
	refusedFetch(v4.url("0.0.0.0", "/logo.png"), f);
	refusedFetch(v4.url("::ffff:127.0.0.1", "/logo.png"), f);
	if (has_v6)
	{
		refusedFetch(v6.url("::1", "/logo.png"), f);
		refusedFetch(v6.url("::", "/logo.png"), f);
	}
	else
	{
		WARN("this host has no IPv6 loopback: [::1] and [::] are left to the rule itself");
	}

	// the logo lookup goes the same way and gives the address back
	const std::string logo = v4.url("127.0.0.1", "/logo.png");
	CHECK(downloadUrlToLogo(logo, f.to, 0x2b66) == logo);
	CHECK(f.fetched().empty());

	CHECK(v4.connections() == 0);
	if (has_v6)
		CHECK(v6.connections() == 0);
}

TEST_CASE("a fetch of a listed address does not connect to an address of this box's interfaces", "[helpers][listed-fetch]")
{
	const std::string own = firstInterfaceAddress();
	if (own.empty())
	{
		WARN("no interface besides loopback is up: left to the rule itself");
		SUCCEED();
		return;
	}
	FetchServer s;
	REQUIRE(s.start("0.0.0.0"));
	s.reply("*", FetchReply("fetched"));

	Folder f;
	refusedFetch(s.url(own, "/logo.png"), f);
	CHECK(s.connections() == 0);
}

TEST_CASE("with nothing counted as this machine the same fetches get through", "[helpers][listed-fetch]")
{
	const std::vector<std::string> none;
	Rules rules(&none);

	FetchServer v4;
	REQUIRE(v4.start("0.0.0.0"));
	v4.reply("*", FetchReply("fetched"));
	FetchServer v6;
	const bool has_v6 = v6.start("::");
	if (has_v6)
		v6.reply("*", FetchReply("fetched over IPv6"));

	Folder f;
	unsigned made = 0;
	madeFetch(v4.url("127.0.0.1", "/logo.png"), f, "fetched");
	madeFetch(v4.url("127.1.2.3", "/logo.png"), f, "fetched");
	madeFetch(v4.url("localhost", "/logo.png"), f, "fetched");
	madeFetch(v4.url("0.0.0.0", "/logo.png"), f, "fetched");
	madeFetch(v4.url("::ffff:127.0.0.1", "/logo.png"), f, "fetched");
	// the scheme in capitals is the same scheme
	std::string upper = v4.url("127.0.0.1", "/logo.png");
	upper.replace(0, 4, "HTTP");
	madeFetch(upper, f, "fetched");
	made = 6;

	const std::string own = firstInterfaceAddress();
	if (!own.empty())
	{
		madeFetch(v4.url(own, "/logo.png"), f, "fetched");
		++made;
	}
	CHECK(v4.connections() == made);

	if (has_v6)
	{
		madeFetch(v6.url("::1", "/logo.png"), f, "fetched over IPv6");
		madeFetch(v6.url("::", "/logo.png"), f, "fetched over IPv6");
		CHECK(v6.connections() == 2);
	}
}

TEST_CASE("a fetch of a listed address goes past every proxy", "[helpers][listed-fetch]")
{
	const std::vector<std::string> none;
	Rules rules(&none);

	FetchServer far;
	REQUIRE(far.start("127.0.0.1"));
	far.reply("*", FetchReply("fetched"));
	FetchServer proxy;
	REQUIRE(proxy.start("127.0.0.1"));
	proxy.reply("*", FetchReply("from the proxy"));

	char at[64];
	std::snprintf(at, sizeof(at), "127.0.0.1:%d", proxy.port());
	const std::string via = std::string("http://") + at;
	// with these, curl would leave a loopback address to no proxy at all
	EnvVar n1("no_proxy", NULL);
	EnvVar n2("NO_PROXY", NULL);

	// An ordinary fetch of the same address goes through the proxy each
	// time, which shows that the proxy was there to be taken.
	Folder f;
	{
		// the environment alone names the proxy
		ProxySetting setting("");
		EnvVar e1("http_proxy", via.c_str());
		EnvVar e2("HTTP_PROXY", via.c_str());
		EnvVar e3("ALL_PROXY", via.c_str());
		EnvVar e4("all_proxy", via.c_str());
		madeFetch(far.url("127.0.0.1", "/logo.png"), f, "fetched");
		CHECK(far.connections() == 1);
		CHECK(proxy.connections() == 0);
		(void) downloadUrl(far.url("127.0.0.1", "/logo.png"), f.to + "/plain", " ", 5);
		CHECK(proxy.connections() == 1);
	}
	{
		// the box's setting alone names it
		ProxySetting setting(at);
		EnvVar e1("http_proxy", NULL);
		EnvVar e2("HTTP_PROXY", NULL);
		EnvVar e3("ALL_PROXY", NULL);
		EnvVar e4("all_proxy", NULL);
		madeFetch(far.url("127.0.0.1", "/logo.png"), f, "fetched");
		CHECK(far.connections() == 2);
		CHECK(proxy.connections() == 1);
		(void) downloadUrl(far.url("127.0.0.1", "/logo.png"), f.to + "/plain", " ", 5);
		CHECK(proxy.connections() == 2);
	}
}

TEST_CASE("a refused address of several leaves the fetch to the next one", "[helpers][listed-fetch]")
{
	std::set<std::string> wanted;
	wanted.insert("127.0.0.1");
	wanted.insert("::1");
	if (localhostAddresses() != wanted)
	{
		WARN("localhost does not resolve to exactly 127.0.0.1 and ::1 here: left to the rule itself");
		return;
	}
	{
		FetchServer probe;
		if (!probe.start("::1"))
		{
			WARN("this host has no IPv6 loopback: left to the rule itself");
			return;
		}
	}

	Folder f;
	const unsigned before = listedFetchRefusalsForTest();
	{
		// IPv6 refused, the server on IPv4
		std::vector<std::string> only;
		only.push_back("::1");
		Rules rules(&only);
		FetchServer s;
		REQUIRE(s.start("127.0.0.1"));
		s.reply("*", FetchReply("over IPv4"));
		madeFetch(s.url("localhost", "/logo.png"), f, "over IPv4");
	}
	{
		// IPv4 refused, the server on IPv6
		std::vector<std::string> only;
		only.push_back("127.0.0.1");
		Rules rules(&only);
		FetchServer s;
		REQUIRE(s.start("::1"));
		s.reply("*", FetchReply("over IPv6"));
		madeFetch(s.url("localhost", "/logo.png"), f, "over IPv6");
	}
	// whichever family curl tries first, one of the two runs meets its
	// refused address before the one that answers
	CHECK(listedFetchRefusalsForTest() - before >= 1);
}

TEST_CASE("a listed download stopped for its size is not refused, also after a refused address", "[helpers][listed-fetch][download-limit]")
{
	std::set<std::string> wanted;
	wanted.insert("127.0.0.1");
	wanted.insert("::1");
	if (localhostAddresses() != wanted)
	{
		WARN("localhost does not resolve to exactly 127.0.0.1 and ::1 here: left to the rule itself");
		return;
	}
	{
		FetchServer probe;
		if (!probe.start("::1"))
		{
			WARN("this host has no IPv6 loopback: left to the rule itself");
			return;
		}
	}

	const size_t limit = 4 * 16384;
	const char *families[] = { "127.0.0.1", "::1" };
	Folder f;
	const unsigned before = listedFetchRefusalsForTest();
	for (size_t i = 0; i < 2; ++i)
	{
		// the other family refused, the server on this one
		std::vector<std::string> only;
		only.push_back(families[1 - i]);
		Rules rules(&only);
		FetchServer s;
		REQUIRE(s.start(families[i]));
		FetchReply unsized(std::string(limit + 1, 'x'));
		unsized.unsized = true;
		s.reply("*", unsized);
		INFO("server on " << families[i]);
		bool refused = true;
		CHECK_FALSE(downloadListedUrl(s.url("localhost", "/logo.png"), f.to + "/got", " ", 5, &refused, limit));
		CHECK_FALSE(refused);
		CHECK(f.fetched().empty());
	}
	// as above: one of the two runs meets its refused address first
	CHECK(listedFetchRefusalsForTest() - before >= 1);
}

TEST_CASE("an ordinary fetch still takes a file address", "[helpers][listed-fetch]")
{
	Folder f;
	put(f.from + "/own", "a file of the box");
	CHECK(downloadUrl("file://" + f.from + "/own", f.to + "/got", " ", 5));
	CHECK(textOf(f.to + "/got") == "a file of the box");
}
