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
 * flag in RTCP. A playing session's sender is one at a time, the server
 * thread or the session's lend, by the turn (satip::SenderCount). While the
 * turn is this thread's, without a tuner, before the lend has taken it or
 * while the lend has given it up, this thread sends for the session: an
 * empty RTP packet kRtpEmptyMs after the session's last packet, whoever
 * sent that, and RTCP with lock 0 on the session's beat. A client whose RTP
 * port is closed (satip::portClosed()) ended or was started anew without a
 * word, and its session runs out at once. The thread waits for the earliest
 * of what it has to send and of the time the next packet of a lend that has
 * the turn is due; a lend found behind then that still runs is looked at
 * again 20 ms later. A lend that gives the turn up wakes it. What a client's
 * socket does not take of an answer waits with the connection, which is not
 * read from until it is out. It reads its clock anew for each request it
 * hands to the table, and once more after the requests of a round, for what
 * runs out, closes, is taken and is sent in it.
 *
 * A session belongs to the address that set it up and outlives the
 * connections it is managed through (SAT>IP 3.5.1). A connection closes
 *  - at once when the client ended it or a send failed, and when an answer
 *    has waited idle_conn_s for the client to take any of it;
 *  - behind its answer after a request with "Connection: close", whatever
 *    the answer; what came behind that request is not read;
 *  - when the last session managed through it times out: what it owes goes
 *    out, a request behind the one that found the session run out is not
 *    handled, also where it would make a session;
 *  - ten seconds (kTeardownKeepMs) after the answer to the TEARDOWN of the
 *    last session managed through it is out, on each connection the session
 *    was managed through and that manages none after it; or after its own
 *    connection closed, where the answer never went out, by the clock as
 *    that is found. A request on it that leaves it managing a session
 *    again keeps it; nothing that comes at or past the end of the ten
 *    seconds is handled or answered, what is no request included;
 *  - after idle_conn_s without a request and without a byte sent, while it
 *    manages no session and none of the above runs for it.
 * A new connection of a peer at max_conns_per_peer takes the place of the
 * peer's connection that has been silent longest, for idle_conn_s at least,
 * that owes no answer, has nothing begun or waiting to be read, is not
 * closing and runs none of the ten seconds; the sessions managed through it
 * go on. Without such a connection the new one is refused. One that closes
 * other than at once sends what it owes and then its end, and reads and
 * drops what still comes until the client's end, kDrainBytes or kDrainMs;
 * until then it counts to the limits.
 *
 * The server thread also makes the server known in the home network. It
 * sends the rounds of an announcement from every address of the box there,
 * answers the searches that reach its SSDP socket, and hands out the
 * description and the icons to a GET of HTTP on the RTSP port, which ends
 * its connection. Lending does not depend on any of this: a server that
 * cannot have the SSDP port runs without announcing itself. The thread
 * reads no file for it; what the messages carry comes from the caller.
 *
 * The lend thread asks the box for a tuner and gives tuners back, one job
 * after the other, since an ask can take seconds. An answer comes back to
 * the server thread with the count of the tune data it was asked for
 * (View::gen), so an answer the client has overtaken is told apart and its
 * tuner given back. An ask that still waits in the queue follows its
 * session: what a request, a timeout, new rules or the stop changes in the
 * table is changed under the queue's lock, and in the same hold of it the
 * waiting ask takes the new tune data or leaves with its session.
 *
 * The two datagram sockets of a session are made at its SETUP and belong
 * to it. An ask gets copies of them, which the backend takes over on every
 * way out.
 *
 * Which devices may borrow, the caller says with rules (satip::AccessRules).
 * The server thread checks every request that can reach a session: SETUP,
 * DESCRIBE, every request with a Session header, also an empty one, and
 * every request of a connection a session is managed through. The rest,
 * OPTIONS before a SETUP for one, is answered for every device and looks
 * nobody up. It knows the device of a connection by a key it settles at the
 * first request it checks there: the hardware address where the neighbour
 * table knows one, else the address. A key of the address is provisional:
 * each checked request of the connection asks the table again, until it
 * knows the hardware address, which then stays with the connection. Once a
 * hardware address is found for an address, the sessions and connections
 * still known by that address are known by it as well. A device that may
 * not borrow is turned away with 403, and nothing else comes of the
 * request; where it turns out to be the device behind such sessions, they
 * end and its connections close behind their answers. The sessions of a
 * device that may no longer borrow by new rules end, whether a connection of
 * it is open or not, and its connections close. It leaves a note about
 * every SETUP and DESCRIBE it checked, for the caller to take.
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
#include <poll.h>
#include <sys/types.h>

#include <driver/satip/satipaccess.h>
#include <driver/satip/satipdesc.h>
#include <driver/satip/satipmatch.h>
#include <driver/satip/satipnet.h>
#include <driver/satip/satiprtp.h>
#include <driver/satip/satipsession.h>
#include <driver/satip/satipssdp.h>

namespace satip
{

/* What lends tuners. ask and end are called on the lend thread, update and
   state on the server thread; update and state wait neither for a tuner nor
   for a stream of another kind that is being set up. A lend sends for its
   session only while it has the turn of the session's sender: it takes the
   turn when it plays, and gives it up, waking the server, before it changes
   its filter and when it cannot go on. The server takes the turn back only
   where the lend sends nothing more, as update and state tell it. */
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
		   the lend is gone, and its thread has ended. */
		virtual bool update(const Lend &l, const std::set<uint16_t> &pids, bool play) = 0;
		/* Gone: the box took the tuner, and the lend's thread has
		   ended. Failed: its filter could not be set. Displaced: its
		   demux went to something else. Recalled: the box asked for the
		   tuner back, and the lend has let go of it. */
		enum State { Runs, Gone, Failed, Displaced, Recalled };
		virtual State state(const Lend &l) = 0;
		virtual void end(const Lend &l) = 0;
		/* The lines of the channel list, a copy of those the last
		   catalog came with. Called on the server thread for each
		   request of the list. */
		virtual void channels(std::vector<satipmatch::ListEntry> &out) = 0;
};

/* A device whose request the server checked. refused_ms: when it was
   turned away last, on the monotonic clock; -1 for never. */
struct SeenEvent
{
	Peer        peer;
	std::string agent;
	int64_t     refused_ms;
};

class Watcher
{
	public:
		virtual ~Watcher() {}
		/* On the server thread, with no lock held: TakeSeen() has
		   something where it had nothing. */
		virtual void deviceSeen() = 0;
};

/* The devices the server keeps notes about until they are taken. */
const size_t kMaxSeen = 32;

/* How long a connection stays open after the reply to the TEARDOWN of the
   last session managed through it is out (SAT>IP 3.5.1). */
const int64_t kTeardownKeepMs = 10000;
/* A connection that is to close sends what it owes, then its end, and then
   reads and drops what still comes until the client's end, until this much
   is dropped or until this long has passed, before it is closed. */
const size_t kDrainBytes = 64 * 1024;
const int64_t kDrainMs = 2000;

struct ServerConfig
{
	Config   sessions;
	/* A connection that manages no session ends after this long without a
	   request and without a byte sent; one whose answer the client takes
	   nothing of for this long ends as well. A peer at max_conns_per_peer
	   loses one silent this long to a new connection. */
	unsigned idle_conn_s;
	/* The beat of the reports of a playing session in milliseconds,
	   whoever sends them; 0 takes kRtcpEveryMs. */
	unsigned rtcp_ms;
	unsigned max_conns;
	unsigned max_conns_per_peer;
	/* The send buffer of a connection in bytes; 0: as the system sets it. */
	int      sndbuf;
	/* Whether the server announces itself from its start on. */
	bool     announce;
	/* The port searches arrive on. 0: the server neither announces itself
	   nor answers a search. */
	int      ssdp_port;
	/* Where the rounds of an announcement go to. */
	struct sockaddr_in ssdp_to;
	/* The loopback interface stands in for the home network. */
	bool     loopback;
	/* What the messages of an announcement carry. Its config_id is not
	   read: the server keeps the number of its description itself. */
	Identity identity;
	Device   device;
	/* What a GET of the path of an icon brings. */
	std::vector<Icon> icons;
	/* The rules the server starts with. */
	AccessRules access;
	/* May be NULL. */
	Watcher *watcher;
	/* The hardware address of a peer on an interface, as
	   satip::neighbourHw() tells it. NULL: every device is known by its
	   address. */
	bool (*hw_of)(const struct sockaddr_in &peer, const std::string &ifname, unsigned char mac[6]);
	/* The clock of the server thread, in milliseconds. NULL:
	   satip::monoMs. */
	int64_t (*clock)();
	/* What sends to the RTSP connections and what waits for them. NULL:
	   ::send and ::poll. */
	ssize_t (*send)(int fd, const void *buf, size_t len, int flags);
	int (*poll)(struct pollfd *fds, nfds_t nfds, int timeout);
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
		/* The announcement on or off, carried out by the server thread.
		   boot_id: the count of the announcement that begins, 0 where
		   none does. Nothing where it is on or off already, where the
		   server has no SSDP socket, or while it does not run. */
		void SetAnnounce(bool on, unsigned boot_id);
		/* A description that differs from the one the server has, taken
		   over by the server thread. A running announcement ends, and one
		   of d begins with boot_id as its count; without one only the
		   description changes. Nothing while the server does not run.
		   What this and SetAnnounce() hand over before the server thread
		   comes by counts as one change: where it leaves the announcement
		   and the description as they are, nothing happens; else the
		   count is the last one a call that changed something handed
		   over. */
		void SetDevice(const satip::Device &d, unsigned boot_id);
		/* The rules from now on, taken over by the server thread. In the
		   pass that takes them over, the sessions of every device that
		   loses its right to borrow with them end and its connections
		   are closed. Nothing while the server does not run. */
		void SetAccess(const satip::AccessRules &rules);
		/* The notes that wait, one for each device and in the order of
		   what each device sent last, also after Stop(). A start drops
		   what was not taken. */
		void TakeSeen(std::vector<satip::SeenEvent> &out);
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
			/* broken: the client ended it or a send failed; nothing more
			   goes out, and it closes in this round. ending: no request
			   is read any more; what it owes goes out, then it closes. */
			bool        broken;
			bool        ending;
			/* Its end went out at shut_ms; what comes after it is
			   dropped, until done. */
			bool        shut;
			int64_t     shut_ms;
			size_t      dropped;
			bool        drained;
			/* The answer to a TEARDOWN whose being out starts its ten
			   seconds, 0 for none; the one out holds, 0 for none; and
			   when the ten seconds end, satip::kNoDue while none run. */
			uint64_t    wait_mark;
			uint64_t    out_mark;
			int64_t     keep_until;
			/* The device, once the first request checked on the
			   connection has settled it, and its key. One known by its
			   address is settled anew at each request checked. */
			bool        who_set;
			satip::Peer who;
			std::string key;
			/* A request of it was turned away, and the log says so. */
			bool        refused;
			/* Answers handed to the socket in full, counted so that a
			   round reads no request sent after one of them. */
			unsigned    answers;
		};
		/* What a session has beside its entry in the table. */
		struct Media
		{
			int      rtp_fd;
			int      rtcp_fd;
			uint32_t ssrc;
			/* Of the session's sender, whichever lend sends for it. */
			std::shared_ptr<satip::SenderCount> count;
			bool     has_lend;
			satip::Backend::Lend lend;
			/* While its lend has the turn and the session plays: when
			   the server looks at the lend's sending next. satip::kNoDue
			   while the server has the turn. */
			int64_t  check_ms;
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
		struct Change
		{
			enum Kind { Announce, NewDevice, Access } kind;
			bool          on;
			unsigned      boot_id;
			satip::Device device;
			satip::AccessRules rules;
		};
		struct Seen
		{
			std::string      key;
			satip::SeenEvent event;
		};

		static void *serverEntry(void *self);
		static void *lendEntry(void *self);
		void serve();
		void lendLoop();

		// False when the last try to take a connection failed for a reason that may last.
		bool acceptSome(int64_t now);
		void readFrom(int id, Conn &c, unsigned answered);
		void parseIn(int id, Conn &c);
		void handle(int id, Conn &c, const satip::Request &rq, int64_t now);
		void carryOut(const std::vector<satip::Step> &steps, int64_t now);
		void reply(int id, const std::string &text, int64_t now,
			   const std::vector<int> &keep = std::vector<int>());
		void flush(Conn &c, int64_t now);
		void keepFrom(uint64_t mark);
		void drain(Conn &c);
		void closeSome(int64_t now);
		int evictable(const struct in_addr &peer, int64_t now);
		void closeConn(int id);
		void giveBack(const satip::Backend::Lend &l);
		void release(Media &m);
		void toServer(Media &m);
		bool tell(Media &m, const satip::View &v);
		void watchClients(int64_t now);
		void watchLends(int64_t now);
		void takeAnswers(int64_t now);
		void queueAsks(int64_t now);
		void settleAsksLocked();
		void sendIdle(int64_t now);
		int64_t nextDue(int64_t now);
		static void wakeEntry(void *self);
		bool makeSockets(const Conn &c, int client_rtp, int client_rtcp, int fds[2], int ports[2]);
		void post(const Job &j);
		void change(const Change &c);
		void wake();

		void openSsdp();
		void readIfaces(int64_t now);
		void takeChanges(int64_t now);
		void applyAccess(const satip::AccessRules &rules, int64_t now);
		void identify(Conn &c);
		void note(const Conn &c, const std::string &agent, int64_t refused_ms);
		/* Settles the device on c and whether it may borrow, for a
		   request that is checked (see handle()), and logs a refusal
		   once per connection. noted: the request is one a device is
		   noted for, with agent as its User-Agent. rekeyed: what was
		   still known by the device's address, its connections and any
		   sessions, now goes by its hardware key; where the device may
		   not borrow, those sessions have ended. */
		bool admit(Conn &c, const std::string &agent, bool noted, int64_t now, bool &rekeyed);
		/* After a refusal that rekeyed: every connection of the device
		   ends behind what it owes. */
		void endRefused(const Conn &c);
		void ssdpIn(int64_t now);
		void announce(int64_t now);
		bool sendRound(bool alive, const satip::Identity &id, int64_t now);
		bool sendFrom(unsigned index, const struct in_addr &addr, const struct sockaddr_in &to,
			      const std::string &text);
		std::string location(const struct in_addr &addr) const;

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
		/* The last mark an answer to a TEARDOWN got. */
		uint64_t last_mark;

		/* The announcement. Set before the threads start, the server
		   thread's own while they run. */
		int ssdp_fd;
		/* The addresses the rounds go out from, and when they are read
		   again. */
		std::vector<satip::Iface> ifaces;
		int64_t ifaces_due_ms;
		satip::Announcer announcer;
		bool announcing;
		/* The interfaces whose group the socket could not join. */
		std::vector<unsigned> unjoined;
		/* What the messages carry now, and the description they point to. */
		satip::Identity identity;
		satip::Device device;
		/* What the last alive round that went out said, and the
		   description it pointed to; before the first such round what
		   the server started with. */
		satip::Identity heard;
		satip::Device heard_device;
		unsigned pause_seed;

		/* Between the two threads, under lock. */
		pthread_mutex_t lock;
		pthread_cond_t  work;
		std::list<Job>  jobs;
		std::list<Done> done;
		bool            lend_stop;
		/* From the caller to the server thread, under lock. */
		std::list<Change> changes;

		/* The rules in force. Set before the threads start, the server
		   thread's own while they run. */
		satip::AccessRules access;
		/* From the server thread to the caller, under lock. */
		std::vector<Seen> seen;
};

#endif
