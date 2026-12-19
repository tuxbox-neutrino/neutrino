/*
 * satipserver.h - the SAT>IP server: RTSP connections and their sessions
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server)
 *
 * License: GPL-2.0-or-later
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
 * Two threads.
 *
 * The server thread accepts connections from the home network, reads RTSP
 * requests, keeps the table of sessions (satip::Sessions) and carries out
 * what the table decides. It answers every request at once and never waits
 * for a tuner: whether a session has one, its client reads from the lock
 * flag in RTCP. While a session may send and has no tuner, this thread
 * sends its RTCP, with lock 0. What a client's socket does not take of an
 * answer waits with the connection, which is not read from until it is out.
 * A GET of HTTP finds nothing on the port and ends its connection.
 *
 * The lend thread asks the box for a tuner and gives tuners back, one job
 * after the other, since an ask can take seconds. An answer comes back to
 * the server thread with the count of the tune data it was asked for
 * (View::gen), so an answer the client has overtaken is told apart and its
 * tuner given back. An ask that still waits in the queue follows its
 * session: what a request, an ended connection or a timeout changes in the
 * table is changed under the queue's lock, and in the same hold of it the
 * waiting ask takes the new tune data or leaves with its session.
 *
 * The two datagram sockets of a session are made at its SETUP and belong
 * to it. An ask gets copies of them, which the backend takes over on every
 * way out.
 */

#ifndef __satipserver_h__
#define __satipserver_h__

#include <atomic>
#include <pthread.h>
#include <stdint.h>

#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <netinet/in.h>

#include <driver/satip/satipmatch.h>
#include <driver/satip/satipnet.h>
#include <driver/satip/satiprtp.h>
#include <driver/satip/satipsession.h>

namespace satip
{

/* What lends tuners. ask and end are called on the lend thread, update and
   state on the server thread; update and state wait neither for a tuner nor
   for a stream of another kind that is being set up. */
class Backend
{
	public:
		virtual ~Backend() {}

		struct Lend
		{
			uint64_t channel;
			uint32_t serial;
			/* What the tuner is tuned to, as the RTCP of the lend
			   tells it. */
			Tuned    tuned;
			Lend() : channel(0), serial(0), tuned() {}
		};
		/* What a lend sends as, and where to: two connected datagram
		   sockets, and the count of the session's sender, which the lend
		   goes on from and keeps up to date. */
		struct Sender
		{
			int      rtp_fd;
			int      rtcp_fd;
			uint32_t ssrc;
			std::shared_ptr<SenderCount> count;
			Sender() : rtp_fd(-1), rtcp_fd(-1), ssrc(0) {}
		};
		/* A tuner for the transponder ask names, sending nothing yet.
		   The answer is one of AskGranted to AskNoAnswer; out is set
		   when granted. The two sockets of to are taken over on every
		   way out. */
		virtual int ask(const satipmatch::Ask &ask, const Sender &to, Lend &out) = 0;
		/* The PIDs the lend sends and whether it sends. Once this
		   returns with play false, the lend sends nothing more. False:
		   the lend is gone. */
		virtual bool update(const Lend &l, const std::set<uint16_t> &pids, bool play) = 0;
		/* Gone: the box took the tuner. Failed: its filter could not
		   be set. Displaced: its demux went to something else. */
		enum State { Runs, Gone, Failed, Displaced };
		virtual State state(const Lend &l) = 0;
		virtual void end(const Lend &l) = 0;
};

struct ServerConfig
{
	Config   sessions;
	/* A connection without a session ends after this long without a
	   request. */
	unsigned idle_conn_s;
	unsigned rtcp_ms;
	unsigned max_conns;
	unsigned max_conns_per_peer;
	/* The send buffer of a connection in bytes; 0: as the system sets it. */
	int      sndbuf;
};

/* The limits the box runs the server with, for max_sessions sessions. */
ServerConfig defaultConfig(unsigned max_sessions);

}

class CSatipServer
{
	public:
		CSatipServer(satip::Backend &backend, const satip::ServerConfig &config);
		~CSatipServer();

		/* port 0: any free one. False when the port cannot be had or a
		   thread does not start. */
		bool Start(int port);
		/* Ends every session and gives every tuner back; returns once
		   both threads have ended, which is after the ask under way and
		   after the backend has taken every lend back. */
		void Stop();
		bool Running() const { return started; }
		/* The port while the server runs, else 0. */
		int Port() const { return port; }

	private:
		CSatipServer(const CSatipServer &);
		CSatipServer &operator=(const CSatipServer &);

		struct Conn
		{
			int         fd;
			struct sockaddr_in peer;
			struct in_addr local;
			std::string in;
			/* What the client has not taken yet of an answer, and since
			   when it has taken nothing of it. */
			std::string out;
			int64_t     out_ms;
			int64_t     last_request_ms;
			bool        close;
		};
		/* What a session has beside its entry in the table. */
		struct Media
		{
			int      conn;
			int      rtp_fd;
			int      rtcp_fd;
			uint32_t ssrc;
			/* Of the session's sender, whichever lend sends for it. */
			std::shared_ptr<satip::SenderCount> count;
			bool     has_lend;
			satip::Backend::Lend lend;
			int64_t  rtcp_due_ms;
		};
		struct Job
		{
			enum Kind { Ask, End } kind;
			int             stream;
			unsigned        gen;
			satipmatch::Ask ask;
			// Ask: copies of the session's sockets, the job's own.
			satip::Backend::Sender to;
			satip::Backend::Lend lend;
		};
		struct Done
		{
			int      stream;
			unsigned gen;
			int      verdict;
			satip::Backend::Lend lend;
		};

		static void *serverEntry(void *self);
		static void *lendEntry(void *self);
		void serve();
		void lendLoop();

		void acceptSome(int64_t now);
		void readFrom(int id, Conn &c, int64_t now);
		void parseIn(int id, Conn &c, int64_t now);
		void handle(int id, Conn &c, const satip::Request &rq, int64_t now);
		void carryOut(const std::vector<satip::Step> &steps, int64_t now);
		void reply(int id, const std::string &text, int64_t now);
		void flush(Conn &c, int64_t now);
		void dropConn(int id, int64_t now);
		void giveBack(const satip::Backend::Lend &l);
		void release(Media &m);
		void watchLends(int64_t now);
		void takeAnswers(int64_t now);
		void queueAsks(int64_t now);
		void settleAsksLocked();
		void sendNoLock(int64_t now);
		bool makeSockets(const Conn &c, int client_rtp, int client_rtcp, int fds[2], int ports[2]);
		void post(const Job &j);
		void wake();

		satip::Backend &backend;
		satip::ServerConfig config;
		/* Set before the threads start and left alone while they run. */
		int port;
		int64_t started_s;
		bool started;

		pthread_t server_thread;
		pthread_t lend_thread;
		int listen_fd;
		int wake_fd[2];
		std::atomic<bool> stopping;

		/* The server thread's own. What renews or ends an ask is changed in
		   sessions under lock, with the queue. */
		satip::Sessions sessions;
		std::map<int, Conn> conns;
		std::map<int, Media> media;
		int next_conn;

		/* Between the two threads, under lock. */
		pthread_mutex_t lock;
		pthread_cond_t  work;
		std::list<Job>  jobs;
		std::list<Done> done;
		bool            lend_stop;
};

#endif
