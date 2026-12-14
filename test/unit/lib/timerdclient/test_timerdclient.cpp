/*
 * test_timerdclient.cpp - tests for what the timer client sends and reads back
 *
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

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <connection/basicmessage.h>
#include <timerdclient/timerdclient.h>
#include <timerdclient/timerdmsg.h>
#include <timerdclient/timerdtypes.h>

namespace
{

/* An address of this process's own: TIMERD_UDS_NAME is the fixed name the
   daemon of a running box listens on. */
std::string socketPath(const char *name)
{
	char buf[80];
	std::snprintf(buf, sizeof(buf), "/tmp/coreapi-timerdclient-%s-%d", name, (int) getpid());
	return std::string(buf);
}

/* One request of the client and the daemon's side of it: how many bytes follow
   the header, and the answer. An empty answer hangs up without a word, which is
   what a daemon that went away looks like from the client. */
struct Exchange
{
	unsigned char command;
	size_t        request;
	std::string   answer;
};

template <typename T>
std::string bytesOf(const T &value)
{
	return std::string(reinterpret_cast<const char *>(&value), sizeof(value));
}

/* Speaks the daemon's side of the exchanges given, in order, each on a
   connection of its own because the client closes after every request. A
   request with the command its exchange names is kept and answered; any
   other is hung up on, so it shows as a request missing from what was kept.
   Both lists are read once finish() has returned. */
class ScriptedTimerd
{
	public:
		ScriptedTimerd(const std::string &p, const std::vector<Exchange> &s)
			: path(p), script(s), listen_fd(-1), joined(false)
		{
			unlink(path.c_str());

			listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
			REQUIRE(listen_fd != -1);
			sockaddr_un addr;
			std::memset(&addr, 0, sizeof(addr));
			addr.sun_family = AF_UNIX;
			std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
			REQUIRE(bind(listen_fd, (sockaddr *) &addr, sizeof(addr)) == 0);
			REQUIRE(listen(listen_fd, 4) == 0);

			/* An accept nobody satisfies would be joined below and hang the
			   whole run with nothing to read about why. */
			struct timeval tv;
			tv.tv_sec = 30;
			tv.tv_usec = 0;
			REQUIRE(setsockopt(listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0);

			REQUIRE(pthread_create(&thread, 0, serve, this) == 0);
		}

		~ScriptedTimerd()
		{
			finish();
			if (listen_fd != -1)
				close(listen_fd);
			unlink(path.c_str());
		}

		void finish()
		{
			if (joined)
				return;
			joined = true;
			pthread_join(thread, 0);
		}

		/* The command of every request that arrived, and the bytes that
		   followed the header of each one that matched its exchange. */
		std::vector<unsigned char> commands;
		std::vector<std::string>   requests;

	private:
		static void *serve(void *arg)
		{
			static_cast<ScriptedTimerd *>(arg)->loop();
			return 0;
		}

		void loop()
		{
			for (size_t i = 0; i < script.size(); i++)
			{
				int fd = accept(listen_fd, 0, 0);
				if (fd < 0)
					return;
				struct timeval tv;
				tv.tv_sec = 30;
				tv.tv_usec = 0;
				setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

				CBasicMessage::Header head;
				if (readAll(fd, &head, sizeof(head)))
				{
					commands.push_back(head.cmd);
					std::string body(script[i].request, '\0');
					if (head.cmd == script[i].command &&
					    (body.empty() || readAll(fd, &body[0], body.size())))
					{
						requests.push_back(body);
						writeAll(fd, script[i].answer.data(), script[i].answer.size());
					}
				}
				close(fd);
			}
		}

		static bool readAll(int fd, void *into, size_t bytes)
		{
			char *at = static_cast<char *>(into);
			size_t left = bytes;
			while (left > 0)
			{
				ssize_t got = recv(fd, at, left, 0);
				if (got < 0 && errno == EINTR)
					continue;
				if (got <= 0)
					return false;
				at += got;
				left -= (size_t) got;
			}
			return true;
		}

		static void writeAll(int fd, const char *from, size_t bytes)
		{
			while (bytes > 0)
			{
				ssize_t put = send(fd, from, bytes, MSG_NOSIGNAL);
				if (put < 0 && errno == EINTR)
					continue;
				if (put <= 0)
					return;
				from += put;
				bytes -= (size_t) put;
			}
		}

		std::string           path;
		std::vector<Exchange> script;
		int                   listen_fd;
		bool                  joined;
		pthread_t             thread;
};

/* The shipped client with its address replaced and nothing else. */
class ProbeTimerd : public CTimerdClient
{
	public:
		explicit ProbeTimerd(const std::string &p) : path(p) {}

	private:
		const char *getSocketName() const { return path.c_str(); }

		std::string path;
};

/* Writes a pattern over 32 KiB of the stack below the caller. Called right
   before the client from the same frame, the client's frames start where this
   one did, so a block on its stack lies in the area written as long as its
   frames take less than that. A byte of such a block the client does not set
   then holds the pattern rather than a zero an earlier call left there. For a
   bool, 1 is the byte of true and any other non-zero byte no value a bool can
   have. Reading such a byte before the client sets it stays undefined, so the
   pattern makes a defect likely to show, not certain to. */
void __attribute__((noinline)) dirtyStack(unsigned char pattern = 0x5a)
{
	volatile unsigned char area[32768];
	for (size_t i = 0; i < sizeof(area); i++)
		area[i] = pattern;
}

/* How many bytes of a field behind the end of the string it holds are not zero. */
size_t strayBytes(const char *field, size_t size)
{
	size_t stray = 0;
	for (size_t i = strnlen(field, size); i < size; i++)
		if (field[i] != 0)
			stray++;
	return stray;
}

} // namespace

/* A caller may fill the directory field to its last byte, and the daemon
   reads it as a string: what goes out has to end inside the field. */
TEST_CASE("a recording directory that fills its field reaches the daemon terminated", "[timerdclient][ipc]")
{
	CTimerdMsg::generalInteger none;
	none.number = 0;
	CTimerdMsg::responseAddTimer added;
	added.eventID = 4711;

	std::vector<Exchange> script;
	// The list the client reads to see whether the timer is already there.
	script.push_back(Exchange{CTimerdMsg::CMD_GETTIMERLIST, 0, bytesOf(none)});
	script.push_back(Exchange{CTimerdMsg::CMD_ADDTIMER,
				  sizeof(CTimerdMsg::commandAddTimer) + sizeof(CTimerd::TransferRecordingInfo),
				  bytesOf(added)});

	std::string path = socketPath("adddir");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	CTimerd::RecordingInfo asked;
	asked.channel_id = 0x2b66;
	asked.epg_id = 0;
	asked.epg_starttime = 0;
	asked.apids = TIMERD_APIDS_CONF;
	asked.recordingSafety = false;
	asked.autoAdjustToEPG = false;
	asked.eventID = 0;
	std::memset(asked.recordingDir, 'd', sizeof(asked.recordingDir));
	std::strcpy(asked.epgTitle, "Tatort");

	const int id = client.addTimerEvent(CTimerd::TIMER_RECORD, &asked, 0, 2000, 3000,
					    CTimerd::TIMERREPEAT_ONCE, 0);
	peer.finish();

	REQUIRE(id == 4711);
	REQUIRE(peer.requests.size() == 2);
	CTimerd::TransferRecordingInfo sent;
	std::memcpy(&sent, peer.requests[1].data() + sizeof(CTimerdMsg::commandAddTimer), sizeof(sent));
	CHECK(sent.recordingDir[RECORD_DIR_MAXLEN - 1] == '\0');
	CHECK(std::string(sent.recordingDir, strnlen(sent.recordingDir, RECORD_DIR_MAXLEN)) ==
	      std::string(RECORD_DIR_MAXLEN - 1, 'd'));
}

/* The block for a changed directory is filled on the client's stack, so a byte
   it does not set would carry whatever lay there to the daemon. */
TEST_CASE("a changed recording directory reaches the daemon with nothing behind it", "[timerdclient][ipc]")
{
	CTimerdMsg::responseStatus done;
	done.status = true;

	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_MODIFYTIMER,
				  sizeof(CTimerdMsg::commandModifyTimer) + sizeof(CTimerdMsg::commandRecordDir),
				  bytesOf(done)});

	std::string path = socketPath("modifydir");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	dirtyStack();
	const bool changed = client.modifyRecordTimerEvent(5, 1000, 2000, 3000, CTimerd::TIMERREPEAT_ONCE, 0,
							   "/media/hdd/movie");
	peer.finish();

	REQUIRE(changed);
	REQUIRE(peer.requests.size() == 1);
	CTimerdMsg::commandRecordDir sent;
	std::memcpy(&sent, peer.requests[0].data() + sizeof(CTimerdMsg::commandModifyTimer), sizeof(sent));
	CHECK(std::string(sent.recDir, strnlen(sent.recDir, RECORD_DIR_MAXLEN)) == "/media/hdd/movie");
	CHECK(strayBytes(sent.recDir, sizeof(sent.recDir)) == 0);
}

/* The same for a directory that fills the field: the copy may take all but its
   last byte, and that byte has to be the end. */
TEST_CASE("a changed recording directory that fills its field reaches the daemon terminated", "[timerdclient][ipc]")
{
	CTimerdMsg::responseStatus done;
	done.status = true;

	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_MODIFYTIMER,
				  sizeof(CTimerdMsg::commandModifyTimer) + sizeof(CTimerdMsg::commandRecordDir),
				  bytesOf(done)});

	std::string path = socketPath("modifylongdir");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	const std::string longest(RECORD_DIR_MAXLEN, 'd');
	dirtyStack();
	const bool changed = client.modifyRecordTimerEvent(5, 1000, 2000, 3000, CTimerd::TIMERREPEAT_ONCE, 0,
							   longest.c_str());
	peer.finish();

	REQUIRE(changed);
	REQUIRE(peer.requests.size() == 1);
	CTimerdMsg::commandRecordDir sent;
	std::memcpy(&sent, peer.requests[0].data() + sizeof(CTimerdMsg::commandModifyTimer), sizeof(sent));
	CHECK(sent.recDir[RECORD_DIR_MAXLEN - 1] == '\0');
	CHECK(std::string(sent.recDir, strnlen(sent.recDir, RECORD_DIR_MAXLEN)) ==
	      std::string(RECORD_DIR_MAXLEN - 1, 'd'));
}

/* The answer to a move is read into a block on the client's stack. A client
   that takes the status of an answer that never came reads it unset; the
   pattern 1 below is the byte of true, so such a client likely says done. */
TEST_CASE("a reschedule the daemon does not answer is not reported as done", "[timerdclient][ipc]")
{
	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_RESCHEDULETIMER, sizeof(CTimerdMsg::commandModifyTimer), ""});

	std::string path = socketPath("reschedulesilent");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	dirtyStack(1);
	const bool moved = client.rescheduleTimerEvent(5, 60, 60, 60);
	peer.finish();

	REQUIRE(peer.requests.size() == 1);
	CHECK_FALSE(moved);
}

TEST_CASE("a reschedule with one difference reports the daemon's answer", "[timerdclient][ipc]")
{
	CTimerdMsg::responseStatus refused;
	refused.status = false;
	CTimerdMsg::responseStatus done;
	done.status = true;

	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_RESCHEDULETIMER, sizeof(CTimerdMsg::commandModifyTimer), bytesOf(refused)});
	script.push_back(Exchange{CTimerdMsg::CMD_RESCHEDULETIMER, sizeof(CTimerdMsg::commandModifyTimer), bytesOf(done)});

	std::string path = socketPath("rescheduleshort");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	const bool first = client.rescheduleTimerEvent(5, 60);
	const bool second = client.rescheduleTimerEvent(5, 60);
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK_FALSE(first);
	CHECK(second);
}

namespace
{

bool zeroBytes(const void *from, size_t size)
{
	const unsigned char *at = static_cast<const unsigned char *>(from);
	for (size_t i = 0; i < size; i++)
		if (at[i] != 0)
			return false;
	return true;
}

/* What the client hands back for a timer it could not read: every member
   zero, the answer the daemon gives for an id it does not know. Members are
   read as bytes, so a bool left from the stack is never read as a bool, and
   padding is left out, as the copy to the caller need not carry it. */
bool allZero(const CTimerd::responseGetTimer &t)
{
	return zeroBytes(&t.eventID, sizeof(t.eventID)) &&
	       zeroBytes(&t.eventType, sizeof(t.eventType)) &&
	       zeroBytes(&t.eventState, sizeof(t.eventState)) &&
	       zeroBytes(&t.eventRepeat, sizeof(t.eventRepeat)) &&
	       zeroBytes(&t.repeatCount, sizeof(t.repeatCount)) &&
	       zeroBytes(&t.alarmTime, sizeof(t.alarmTime)) &&
	       zeroBytes(&t.announceTime, sizeof(t.announceTime)) &&
	       zeroBytes(&t.stopTime, sizeof(t.stopTime)) &&
	       zeroBytes(&t.channel_id, sizeof(t.channel_id)) &&
	       zeroBytes(&t.epg_id, sizeof(t.epg_id)) &&
	       zeroBytes(&t.epg_starttime, sizeof(t.epg_starttime)) &&
	       zeroBytes(&t.apids, sizeof(t.apids)) &&
	       zeroBytes(&t.standby_on, sizeof(t.standby_on)) &&
	       zeroBytes(t.message, sizeof(t.message)) &&
	       zeroBytes(t.pluginName, sizeof(t.pluginName)) &&
	       zeroBytes(t.recordingDir, sizeof(t.recordingDir)) &&
	       zeroBytes(t.epgTitle, sizeof(t.epgTitle)) &&
	       zeroBytes(t.remotebox_name, sizeof(t.remotebox_name)) &&
	       zeroBytes(&t.rem_pre, sizeof(t.rem_pre)) &&
	       zeroBytes(&t.rem_post, sizeof(t.rem_post));
}

} // namespace

/* The answer is read into a block on the client's stack and copied to the
   caller. The caller's timer is filled with 0xff first, so a client that
   leaves it alone fails; dirtyStack() makes one that hands back its unset
   block likely to fail as well. */
TEST_CASE("a timer the daemon does not answer for comes back zeroed", "[timerdclient][ipc]")
{
	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_GETTIMER, sizeof(unsigned), ""});

	std::string path = socketPath("gettimersilent");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	CTimerd::responseGetTimer timer;
	std::memset(&timer, 0xff, sizeof(timer));
	dirtyStack();
	client.getTimer(timer, 7);
	peer.finish();

	REQUIRE(peer.requests.size() == 1);
	CHECK(allZero(timer));
}

/* An answer cut off part way has written its first bytes and nothing behind
   them; a timer made of both is no timer the daemon has. */
TEST_CASE("a timer whose answer is cut short comes back zeroed", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer known;
	std::memset(&known, 0, sizeof(known));
	known.eventID = 7;
	known.eventType = CTimerd::TIMER_SLEEPTIMER;
	known.alarmTime = 1790954280;

	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_GETTIMER, sizeof(unsigned), bytesOf(known).substr(0, sizeof(known) / 2)});

	std::string path = socketPath("gettimershort");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	CTimerd::responseGetTimer timer;
	std::memset(&timer, 0xff, sizeof(timer));
	dirtyStack();
	client.getTimer(timer, 7);
	peer.finish();

	REQUIRE(peer.requests.size() == 1);
	CHECK(allZero(timer));
}

/* And an answer that arrives whole still reaches the caller, or the two above
   would be met by a client that zeroes every timer. */
TEST_CASE("a timer the daemon answers for keeps its id, type and alarm time", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer known;
	std::memset(&known, 0, sizeof(known));
	known.eventID = 7;
	known.eventType = CTimerd::TIMER_SLEEPTIMER;
	known.alarmTime = 1790954280;

	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_GETTIMER, sizeof(unsigned), bytesOf(known)});

	std::string path = socketPath("gettimerwhole");
	ScriptedTimerd peer(path, script);
	ProbeTimerd client(path);

	CTimerd::responseGetTimer timer;
	std::memset(&timer, 0xff, sizeof(timer));
	client.getTimer(timer, 7);
	peer.finish();

	REQUIRE(peer.requests.size() == 1);
	CHECK(timer.eventID == 7);
	CHECK(timer.eventType == CTimerd::TIMER_SLEEPTIMER);
	CHECK(timer.alarmTime == known.alarmTime);
	unsigned asked = 0;
	std::memcpy(&asked, peer.requests[0].data(), sizeof(asked));
	CHECK(asked == 7);
}

namespace
{

/* The two exchanges of one look at the sleep timer: its id, then that timer. */
std::vector<Exchange> sleepTimerScript(int id, const std::string &timer)
{
	CTimerdMsg::responseGetSleeptimer sleeper;
	sleeper.eventID = id;

	std::vector<Exchange> script;
	script.push_back(Exchange{CTimerdMsg::CMD_GETSLEEPTIMER, 0, bytesOf(sleeper)});
	script.push_back(Exchange{CTimerdMsg::CMD_GETTIMER, sizeof(unsigned), timer});
	return script;
}

} // namespace

/* Between the two requests the sleep timer can fire or be deleted; once the
   daemon has dropped it, it answers for the id with a zeroed timer. */
TEST_CASE("a sleep timer that is gone by the second request leaves no minutes", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer unknown;
	std::memset(&unknown, 0, sizeof(unknown));

	std::string path = socketPath("sleepgone");
	ScriptedTimerd peer(path, sleepTimerScript(7, bytesOf(unknown)));
	ProbeTimerd client(path);

	const int minutes = client.getSleepTimerRemaining();
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK(minutes == 0);
}

/* A deleted sleep timer stays with the daemon, marked terminated, until its
   timer thread removes it, and is answered for as it is. */
TEST_CASE("a sleep timer deleted by the second request leaves no minutes", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer deleted;
	std::memset(&deleted, 0, sizeof(deleted));
	deleted.eventID = 7;
	deleted.eventType = CTimerd::TIMER_SLEEPTIMER;
	deleted.eventState = CTimerd::TIMERSTATE_TERMINATED;
	deleted.alarmTime = time(NULL) + 600;

	std::string path = socketPath("sleepdeleted");
	ScriptedTimerd peer(path, sleepTimerScript(7, bytesOf(deleted)));
	ProbeTimerd client(path);

	const int minutes = client.getSleepTimerRemaining();
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK(minutes == 0);
}

/* A stopped sleep timer, and an overdue repeating one the daemon read back
   at start, stay marked finished until its timer thread reschedules or
   removes them; the alarm time they carry no longer counts. */
TEST_CASE("a sleep timer that has finished leaves no minutes", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer finished;
	std::memset(&finished, 0, sizeof(finished));
	finished.eventID = 7;
	finished.eventType = CTimerd::TIMER_SLEEPTIMER;
	finished.eventState = CTimerd::TIMERSTATE_HASFINISHED;
	finished.alarmTime = time(NULL) + 600;

	std::string path = socketPath("sleepfinished");
	ScriptedTimerd peer(path, sleepTimerScript(7, bytesOf(finished)));
	ProbeTimerd client(path);

	const int minutes = client.getSleepTimerRemaining();
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK(minutes == 0);
}

/* Only the answer for the id asked for describes the sleep timer. */
TEST_CASE("an answer for another timer leaves no sleep timer minutes", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer other;
	std::memset(&other, 0, sizeof(other));
	other.eventID = 8;
	other.eventType = CTimerd::TIMER_SLEEPTIMER;
	other.eventState = CTimerd::TIMERSTATE_SCHEDULED;
	other.alarmTime = time(NULL) + 600;

	std::string path = socketPath("sleepother");
	ScriptedTimerd peer(path, sleepTimerScript(7, bytesOf(other)));
	ProbeTimerd client(path);

	const int minutes = client.getSleepTimerRemaining();
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK(minutes == 0);
}

TEST_CASE("a sleep timer the daemon does not answer for leaves no minutes", "[timerdclient][ipc]")
{
	std::string path = socketPath("sleepsilent");
	ScriptedTimerd peer(path, sleepTimerScript(7, ""));
	ProbeTimerd client(path);

	const int minutes = client.getSleepTimerRemaining();
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK(minutes == 0);
}

/* And one that is there still counts its minutes, or the zero-minute cases
   above would be met by a client that never reports any. */
TEST_CASE("a sleep timer that is there counts its remaining minutes", "[timerdclient][ipc]")
{
	CTimerd::responseGetTimer sleeper;
	std::memset(&sleeper, 0, sizeof(sleeper));
	sleeper.eventID = 7;
	sleeper.eventType = CTimerd::TIMER_SLEEPTIMER;
	sleeper.alarmTime = time(NULL) + 600;

	std::string path = socketPath("sleepthere");
	ScriptedTimerd peer(path, sleepTimerScript(7, bytesOf(sleeper)));
	ProbeTimerd client(path);

	const int minutes = client.getSleepTimerRemaining();
	peer.finish();

	REQUIRE(peer.requests.size() == 2);
	CHECK(minutes >= 10);
	CHECK(minutes <= 11);
}
