/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

	Kommentar:

	Diese GUI wurde von Grund auf neu programmiert und sollte nun vom
	Aufbau und auch den Ausbaumoeglichkeiten gut aussehen. Neutrino basiert
	auf der Client-Server Idee, diese GUI ist also von der direkten DBox-
	Steuerung getrennt. Diese wird dann von Daemons uebernommen.


	License: GPL

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/

#ifndef __rcinput_h__
#define __rcinput_h__

#include <config.h>
#include <linux/input.h>
#include <stdint.h>
#include <sys/types.h>
#include <atomic>
#include <deque>
#include <string>
#include <vector>

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

#ifdef BOXMODEL_CST_HD2
#ifdef HAVE_COOLSTREAM_CS_IR_GENERIC_H
#include <cs_ir_generic.h>
#endif
#else
#ifdef HAVE_COOLSTREAM_NEVIS_IR_H
#include <nevis_ir.h>
#endif
#endif

#include <driver/neutrino_msg_t.h>
#include <driver/rcinput_fake.h>

/* Which nodes a key put in from outside has to be written to for the loop
   below to read it back, the likeliest first. Answered here because this is
   where the nodes the loop opens are decided, and a writer keeping its own
   list would be a second answer to one question: a build with no input
   hardware reads a single file and no /dev/input node at all, and a key
   written to an event node there is a key nobody reads.

   Not an environment variable, for the reason the event socket path above is
   not one. */
std::vector<std::string> injectedKeyNodes();
void setInjectedKeyNodeForTest(const char *path);

/* Whether a key written to the node open on fd comes back off it. An event
   node passes on only the keys its driver says it has and drops every other
   one without a word, and the write that carried it still succeeds: a key
   such as mute on, which no handset has, written there is a key nothing acts
   on. A node that is not an event node at all (the fifo a build with no input
   hardware reads) hands back whatever was written, so it carries every key.
   The code is the one that goes on the wire.

   The seam is for a case that needs a node lacking a key, which no test
   machine has to hand; NULL puts the box's own answer back. */
bool nodeCarriesKey(int fd, unsigned int code);
void setNodeCarriesKeyForTest(bool (*probe)(int fd, unsigned int code));

/* For a case that checks what is written to an event node, which no test
   machine has one of to hand: path is opened as one in every build, beside
   what /dev/input holds, and the next wait for a message checks the nodes
   again, as a change of /dev/input makes it do. NULL takes the node away
   from the next check on. */
void setEventNodeForTest(const char *path);

/* The reading of the bits an event node answers EVIOCGBIT(EV_KEY) with, kept
   apart from the ioctl so the reading can be checked without a node. In longs
   and not in bytes, because that is how the kernel lays them out, and on a
   big-endian box the two orders differ. A code past the end is a key the node
   does not have. */
bool keyInBits(const unsigned long *bits, size_t longs, unsigned int code);

class CRCInput
{
	private:
		struct event
		{
			neutrino_msg_t msg;
			neutrino_msg_data_t data;
		};

		struct timer
		{
			uint id;
			uint64_t interval;
			uint64_t times_out;
			bool correct_time;
		};

		struct in_dev
		{
			int fd;
			std::string path;
			bool releases; // the node handed a key release in so far
			// key events keyPending() read ahead, handed out first
			std::deque<struct input_event> peeked;
			in_dev() : fd(-1), releases(false) {}
		};

		uint32_t timerid;
		std::vector<timer> timers;

		uint32_t *repeatkeys;
		uint64_t longPressEnd;
		/* Key releases handed out as key | RC_Release, see wantKeyRelease() */
		bool release_events;
		/* whether the node the key handed out last came from handed a key
		   release in so far; the coolstream drivers (hd1 nevis_ir, hd2 cs_ir)
		   are not counted on to */
		bool releases_seen;
		/* whether the key handed out last came from a key held down */
		bool last_key_repeated;
		/* counts the keys sent to the pipes, each before its pipe has it,
		   see keyMark() */
		std::atomic<unsigned int> posted_keys;
		/* the keys that are counted and not yet in their pipe */
		std::atomic<unsigned int> posting_keys;
		bool longPressAny;
		int fd_pipe_high_priority[2];
		int fd_pipe_low_priority[2];
		int fd_gamerc;
		std::vector<in_dev> indev;
		// What setKeyRepeatDelay() was given last, for nodes opened later.
		unsigned int repeat_start_ms;
		unsigned int repeat_period_ms;
		bool repeat_given;
		int fd_keyb;
		int fd_event;
		int fd_max;
		__u16 rc_last_key;
		OpenThreads::Mutex mutex;
		OpenThreads::Mutex timer_mutex;
		/* see setTick(); under timer_mutex */
		void (*tick_fn)(void);
		uint64_t tick_interval;
		uint64_t tick_due;
		/* what postMsgFirst() put ahead; a lock of its own, as getMsg is
		   called from more than one thread */
		std::deque<event> first_msgs;
		OpenThreads::Mutex first_mutex;

		void open(bool recheck = false);
		bool checkpath(in_dev id);
		bool checkdev();
		void close();
		int translate(int code);
		int translate_revert(int code);
		void calculateMaxFd(void);
		/* in a build that reads the keyboard: a character waits at the
		   standard input */
		bool keyboardPending(void);
		/* a sender waits at the event socket; what it brings is known only
		   once it is read */
		bool eventPending(void);
		/* keyPending(); cut, where given, is set where the look at a node
		   ended at one of its bounds and not with the node run dry */
		bool keyAhead(bool *cut);
		/* a key waits at an input node, or the look at one ended at a
		   bound, behind which a key may wait */
		bool nodePending(void);
		void writeKeyRepeatDelay(size_t first);
		int checkTimers();
		// the wait of getMsg_us()
		void waitMsg_us(neutrino_msg_t *msg, neutrino_msg_data_t *data, uint64_t Timeout, bool bAllowRepeatLR);
		bool mayRepeat(uint32_t key, bool bAllowRepeatLR = false);
		bool mayLongPress(uint32_t key, bool bAllowRepeatLR = false);
#ifdef IOC_IR_SET_PRI_PROTOCOL
		void set_rc_hw(ir_protocol_t ir_protocol, unsigned int ir_address);
#endif
	public:
		// rc-code definitions; see /include/linux/input.h
		static const neutrino_msg_t RC_Repeat   = 0x0400;
		static const neutrino_msg_t RC_Release  = 0x0800;
		static const neutrino_msg_t RC_MaxRC    = KEY_MAX | RC_Repeat | RC_Release;
		static const neutrino_msg_t RC_KeyBoard = 0x4000;
		static const neutrino_msg_t RC_Events   = 0x80000000;
		static const neutrino_msg_t RC_Messages = 0x90000000;
		static const neutrino_msg_t RC_WithData = 0xA0000000;
		/* One class past the one above, and the exclusive end of the numbers
		   whose data word is a block somebody has to free. Named because the
		   queue frees a refused payload by that range and readers outside this
		   file have to be able to ask the same question the same way. */
		static const neutrino_msg_t RC_WithDataEnd = 0xB0000000;
		enum
		{
			/* RC_0 should be the first entry. See src/tools/rcsim_h-creation.sh */

			RC_0		= KEY_0,
			RC_1		= KEY_1,
			RC_2		= KEY_2,
			RC_3		= KEY_3,
			RC_4		= KEY_4,
			RC_5		= KEY_5,
			RC_6		= KEY_6,
			RC_7		= KEY_7,
			RC_8		= KEY_8,
			RC_9		= KEY_9,
			RC_backspace	= KEY_BACKSPACE,
			RC_up		= KEY_UP,
			RC_left		= KEY_LEFT,
			RC_right	= KEY_RIGHT,
			RC_down		= KEY_DOWN,
			RC_spkr		= KEY_MUTE,
			RC_minus	= KEY_VOLUMEDOWN,
			RC_plus		= KEY_VOLUMEUP,
			RC_standby	= KEY_POWER,
			RC_help		= KEY_HELP,
			RC_back		= KEY_BACK,
			RC_home		= KEY_HOME,
			RC_setup	= KEY_MENU,
			RC_topleft	= KEY_TOPLEFT,
			RC_topright	= KEY_TOPRIGHT,
			RC_page_up	= KEY_PAGEUP,
			RC_page_down	= KEY_PAGEDOWN,
			RC_ok		= KEY_OK,
			RC_red		= KEY_RED,
			RC_green	= KEY_GREEN,
			RC_yellow	= KEY_YELLOW,
			RC_blue		= KEY_BLUE,
			RC_top_left	= KEY_TOPLEFT,
			RC_top_right	= KEY_TOPRIGHT,
			RC_bottom_left	= KEY_BOTTOMLEFT,
			RC_bottom_right	= KEY_BOTTOMRIGHT,

			RC_aux		= KEY_AUX,
			RC_audio	= KEY_AUDIO,
			RC_video	= KEY_VIDEO,
			RC_tv		= KEY_TV,
			RC_tv2		= KEY_TV2,
			RC_radio	= KEY_RADIO,
			RC_text		= KEY_TEXT,
			RC_info		= KEY_INFO,
			RC_epg		= KEY_EPG,
			RC_recall	= KEY_LAST,
			RC_favorites	= KEY_FAVORITES,
			RC_sat		= KEY_SAT,
			RC_sat2		= KEY_SAT2,
			RC_record	= KEY_RECORD,
			RC_play		= KEY_PLAY,
			RC_pause	= KEY_PAUSE,
			RC_pvr		= KEY_PVR,
			RC_forward	= KEY_FORWARD,
			RC_rewind	= KEY_REWIND,
			RC_stop		= KEY_STOP,
			RC_timer	= KEY_TIME,
			RC_timeshift	= KEY_TIME,
			RC_mode		= KEY_MODE,
			RC_switchvideomode = KEY_SWITCHVIDEOMODE,
			RC_games	= KEY_GAMES,
			RC_next		= KEY_NEXT,
			RC_prev		= KEY_PREVIOUS,
			RC_www		= KEY_WWW,
			RC_sub		= KEY_SUBTITLE,
			RC_pos		= KEY_MOVE,
			RC_sleep	= KEY_SLEEP,
			RC_nextsong	= KEY_NEXTSONG,
			RC_previoussong	= KEY_PREVIOUSSONG,
			RC_bookmarks	= KEY_BOOKMARKS,
			RC_program	= KEY_PROGRAM,
			RC_playpause	= KEY_PLAYPAUSE,
			RC_touchpad_toggle = KEY_TOUCHPAD_TOGGLE,
			RC_vod		= KEY_VOD,

			RC_f1		= KEY_F1,
			RC_f2		= KEY_F2,
			RC_f3		= KEY_F3,
			RC_f4		= KEY_F4,
			RC_f5		= KEY_F5,
			RC_f6		= KEY_F6,
			RC_f7		= KEY_F7,
			RC_f8		= KEY_F8,
			RC_f9		= KEY_F9,
			RC_f10		= KEY_F10,

			RC_power_on	= KEY_POWERON,
			RC_power_off	= KEY_POWEROFF,
			RC_standby_on	= KEY_STANDBYON,
			RC_standby_off	= KEY_STANDBYOFF,
			RC_mute_on	= KEY_MUTEON,
			RC_mute_off	= KEY_MUTEOFF,
			RC_analog_on	= KEY_ANALOGON,
			RC_analog_off	= KEY_ANALOGOFF,

			/* RC_analog_off should be the last entry. See src/tools/rcsim_h-creation.sh */

			RC_timeout	= 0xFFFFFFFF,
			RC_nokey	= RC_NOKEY
		};

		// rc-hardware definitions
		enum
		{
			RC_HW_COOLSTREAM = 0,
			RC_HW_DBOX = 1,
			RC_HW_PHILIPS = 2
		};
		void set_rc_hw(void);

		void stopInput(const bool ext = false);
		void restartInput(const bool ext = false);
		bool isLocked(void);

		uint64_t repeat_block;
		uint64_t repeat_block_generic;
		bool firstKey;
		CRCInput(); //constructor - opens rc-device and starts needed threads
		~CRCInput(); //destructor - closes rc-device

		static bool isNumeric(const neutrino_msg_t key);
		static int getNumericValue(const neutrino_msg_t key);
		static unsigned int convertDigitToKey(const unsigned int digit);
		static const char *getUnicodeValue(const neutrino_msg_t key);
		uint32_t *setAllowRepeat(uint32_t *);

		// NULL for a key the table has no name for, where getSpecialKeyName says
		// "unknown" and prints a line, which a walk over every code must not.
		static const char *findSpecialKeyName(const unsigned int key);
		static const char *getSpecialKeyName(const unsigned int key);
		static const char *getKeyNameC(const unsigned int key);
		static std::string getKeyName(const unsigned int key);

		int addTimer(uint64_t Interval, bool oneshot = true, bool correct_time = true);
		int addTimer(struct timeval Timeout);
		int addTimer(const time_t *Timeout);

		void killTimer(uint32_t &id);

		/* Calls fn every interval (µs) for as long as getMsg*() waits, in
		   the thread that waits. No message goes out: a reader gets its
		   timeout when it is due and nothing it has to pass on, whereas a
		   timer shorter than a reader's timeout keeps it from ever running
		   out. fn has to be quick and must not read messages itself: what
		   falls due while it runs goes out once it has returned, a timer
		   before the timeout. There is one tick; NULL ends it. A call
		   from another thread is noticed when the next message or timeout
		   ends a wait, and a call of fn that has begun may still run on
		   after it. */
		void setTick(void (*fn)(void), uint64_t interval);

		static int64_t calcTimeoutEnd_MS(const int timeout_in_milliseconds);
		static int64_t calcTimeoutEnd(const int timeout_in_seconds);

		void getMsgAbsoluteTimeout(neutrino_msg_t *msg, neutrino_msg_data_t *data, uint64_t *TimeoutEnd, bool bAllowRepeatLR = false);
		/* For a caller that does its expensive work only once a held key is
		   let go: while on, the release of a key is handed out as
		   key | RC_Release with data 1 (RC_standby's stays as it was). Off
		   by default, as the loops in general do not expect it; a caller
		   turns it on around its own wait only, so the loops it opens never
		   see one. Returns the old state. */
		bool wantKeyRelease(bool on) { bool old = release_events; release_events = on; return old; }
		/* The key the last getMsg handed out came from a key held down, and
		   not from a press of its own. */
		bool lastKeyRepeated(void) const { return last_key_repeated; }
		/* The node the last key came from delivers key releases at all. Until
		   it handed one, a caller waiting for a release can not count on one
		   coming. */
		bool keyReleasesSeen(void) const { return releases_seen; }
		/* A key is pressed, or held, and not yet handed out: for a caller
		   that would rather not start a long piece of work now. Reads what
		   the input nodes have ahead, without waiting, and keeps it for the
		   next getMsg, so nothing is lost and the order stays; a release
		   alone does not count. */
		bool keyPending(void);
		void getMsg(neutrino_msg_t *msg, neutrino_msg_data_t *data, int Timeout, bool bAllowRepeatLR = false);         // get message, timeout in 1/10 secs
		void getMsg_ms(neutrino_msg_t *msg, neutrino_msg_data_t *data, int Timeout, bool bAllowRepeatLR = false);      // get message, timeout in msecs
		void getMsg_us(neutrino_msg_t *msg, neutrino_msg_data_t *data, uint64_t Timeout, bool bAllowRepeatLR = false); // get message, timeout in µsecs
		bool postMsg(const neutrino_msg_t msg, const neutrino_msg_data_t data, const bool Priority = true);            // push message back into buffer, false if the queue would not take it
		/* postMsg() without its line on the console where the queue does not
		   take the message, for a caller that may not wait for the console
		   either. The reason is left in errno. */
		bool offerMsg(const neutrino_msg_t msg, const neutrino_msg_data_t data, const bool Priority = true);
		/* Puts a message ahead of everything the next call of getMsg hands
		   out: expired timers, keys, both pipes and the event socket; a call
		   that is already waiting does not see it. Several come out in the
		   order they were put, and nothing refuses one. The data go along
		   unchanged: whoever reads the message releases a payload as one sent
		   with postMsg. A message nobody read has its data released with this
		   object if it lies from RC_WithData up to RC_WithDataEnd, as postMsg
		   does with one its pipe refused. */
		void postMsgFirst(const neutrino_msg_t msg, const neutrino_msg_data_t data);
		/* Puts a message just read back where it was: ahead of everything,
		   ahead of what postMsgFirst() put there as well, all of which came
		   after it. The data go along as with postMsgFirst(). */
		void putMsgBack(const neutrino_msg_t msg, const neutrino_msg_data_t data);
		/* whether a message postMsgFirst() or putMsgBack() put ahead waits
		   to be read */
		bool firstPending(void);
		/* whether a message postMsg() sent waits to be read */
		bool postedPending(void);
		/* Whether the next getMsg would find something, or may: a message
		   put ahead or sent, a key that is being sent, a sender at the
		   event socket, a key at an input node, in a build that reads the
		   keyboard a character at the standard input. A look at an input
		   node that ended at one of its bounds counts as well. */
		bool inputPending(void);
		/* For a caller that is about to show something whose keys have to
		   be meant for it, on the thread that reads the messages. keyMark()
		   is read before the caller makes sure that nothing waits
		   (inputPending()). keysSince() with that mark tells whether a key
		   came in since: one sent with postMsg() or postInjectedKey(), read
		   by now or not, also one the queue had no room for; one that waits
		   at an input node, with a look that ended at a bound counting as
		   one; in a build that reads the keyboard a character at the
		   standard input; any message put ahead counts as one. Other
		   messages sent do not count, so that a sender of events does not
		   hold the caller up. For the same reason the event socket is not
		   looked at: a key that comes through it in between is not seen. */
		unsigned int keyMark(void) const;
		bool keysSince(unsigned int mark);
		void clearRCMsg();
		/* Drops the keys at the very front of what was put ahead, up to the
		   first message; that message and all after it stay. */
		void dropFrontKeys(void);

		int messageLoop(bool anyKeyCancels = false, int timeout = -1);

		int translateRevert(int c) { return translate_revert(c); };
		/* A key handed to the loop without going through a node, as what the
		   loop would have made of it off one, and reported on the console in
		   the line a key read off a node is. False for a code that is no key,
		   and for a queue that would not take it. */
		bool postInjectedKey(int wire);
		void setLongPressAny(bool b) { longPressAny = b; };
		void setKeyRepeatDelay(unsigned int start_ms, unsigned int repeat_ms);
};

#endif
