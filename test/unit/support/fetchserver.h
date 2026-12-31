/*
 * fetchserver.h - a small HTTP server on this machine for the fetch tests
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Answers each path with the reply a case set up for it and counts the
 * connections it accepts, so that a case can say a fetch never reached it.
 * A reply can stop part way and wait for a gate the case opens, so that a
 * case can look at a file while a fetch into it is under way, and can tell
 * the case through a gate of its own that it got that far.
 */

#ifndef __test_unit_support_fetchserver_h__
#define __test_unit_support_fetchserver_h__

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <pthread.h>

struct FetchReply
{
	int         status;
	std::string body;
	// a gate waited on before anything of the reply is sent, empty for none
	std::string after;
	// how much of the body goes out first; all of it when not below its size
	size_t      first;
	// a gate opened once the first part is out, empty for none
	std::string sent;
	// a gate waited on before the rest of the body, empty for none
	std::string until;
	// the connection is closed after the first part, short of the length
	// the head announced
	bool        cut;
	// the head announces no length; the body ends where the connection does
	bool        unsized;

	FetchReply();
	explicit FetchReply(const std::string &b, int s = 200);
};

class FetchServer
{
	public:
		FetchServer();
		// opens every gate and ends every connection, so that a case that
		// failed half way leaves nothing waiting
		~FetchServer();

		// Listens on one numeric address ("127.0.0.1", "0.0.0.0", "::1",
		// "::") at a port the system picks, and holds the same port of the
		// other family without answering there. A fetch from "localhost"
		// tries both families, and another program's server must not be the
		// one it finds. False where this host cannot.
		bool start(const std::string &address);
		void stop();

		int port() const { return port_; }
		// http://<host>:<port><path>, a host with a colon in brackets
		std::string url(const std::string &host, const std::string &path) const;

		// the reply for one path; "*" answers every path without one
		void reply(const std::string &path, const FetchReply &r);
		unsigned connections();

		void open(const std::string &gate);
		// true once the gate is open, false after ms without it
		bool waitFor(const std::string &gate, unsigned ms);

	private:
		struct Connection
		{
			FetchServer *server;
			int          fd;
		};

		int                                 fd_;
		// the port in the other family, -1 on a host without that family
		int                                 held_;
		int                                 port_;
		bool                                running_;
		bool                                stopping_;
		pthread_t                           acceptor_;
		pthread_mutex_t                     lock_;
		pthread_cond_t                      changed_;
		std::map<std::string, FetchReply>   replies_;
		std::set<std::string>               gates_;
		std::set<int>                       open_fds_;
		std::vector<pthread_t>              workers_;
		unsigned                            connections_;

		void closeSockets();
		static void *acceptLoop(void *cls);
		static void *serveOne(void *cls);
		void serve(int fd);
		bool lookup(const std::string &path, FetchReply &out);
		bool waitLocked(const std::string &gate, unsigned ms);

		FetchServer(const FetchServer &);
		FetchServer &operator=(const FetchServer &);
};

#endif
