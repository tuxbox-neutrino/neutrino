/*
        Neutrino-GUI  -   DBoxII-Project

        Copyright (C) 2011-2012 CoolStream International Ltd

        License: GPLv2

        This program is free software; you can redistribute it and/or modify
        it under the terms of the GNU General Public License as published by
        the Free Software Foundation;

        This program is distributed in the hope that it will be useful,
        but WITHOUT ANY WARRANTY; without even the implied warranty of
        MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
        GNU General Public License for more details.

        You should have received a copy of the GNU General Public License
        along with this program; if not, write to the Free Software
        Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/

#ifndef __streamts_h__
#define __streamts_h__

#include <OpenThreads/Thread>
#include <OpenThreads/Condition>

#include <dmx_hal.h>
#include <zapit/client/zapittypes.h>
#include <zapit/femanager.h>
#include <set>
#include <memory>
#include <vector>
#include <map>
#include <atomic>

#include <driver/listenport.h>
#include <driver/satip/satiprtp.h>
#include <driver/satip/satipsignal.h>
#include <driver/streamsetup.h>
#include <driver/tsgrid.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(59, 0, 100)
#include <libavcodec/bsf.h>
#endif
}

typedef std::set<int> stream_pids_t;
typedef std::set<int> stream_fds_t;

class CStreamInstance : public OpenThreads::Thread
{
	protected:
		bool	running;
		cDemux * dmx;
		CFrontend * frontend;
		OpenThreads::Mutex mutex;
		unsigned char * buf;

		t_channel_id channel_id;
		/* The hold zapit keeps the frontend under for this stream, dropped
		   when the stream is deleted, or by its own thread once zapit has
		   asked for the frontend back (streamhold::stands); 0 for a web
		   channel. */
		uint32_t hold_id;
		stream_pids_t pids;
		stream_fds_t fds;
		/* What each client in fds is still owed, under mutex. */
		tsgrid::Clients clients;
		/* The part of a packet the last read of buf ended in. */
		tsgrid::Collector grid;
		/* r bytes of whole packets, at _buf or else at buf. */
		virtual bool Send(ssize_t r, const unsigned char * _buf = NULL);
		/* A read that brought no whole packet: the clients that stopped
		   taking are still held to the stall (tsgrid::Clients::expire). */
		void Expire();
		virtual void Close();
		virtual void run();
		/* Gives the frontend back, after zapit has asked for it and once
		   nothing of the stream is open on it, and then keeps its
		   clients hung up until the manager has removed the stream. */
		void GiveBack();
		/* The buffer a stream asks its demux for, and the size of buf. */
		static const int kDemuxBuffer;
		static const size_t kReadSize;
		/* A stream without a client of the stream server, and without pids
		   of a channel: what it sends, and where to, is the derived
		   class's. */
		explicit CStreamInstance(t_channel_id chid);
		friend class CStreamManager;
	public:
		CStreamInstance(int clientfd, t_channel_id chid, stream_pids_t &pids);
		virtual ~CStreamInstance();
		/* Whether the stream is a lend: it has no client of the stream
		   server and takes none. */
		virtual bool IsLend() const { return false; }
		/* Whether zapit has its frontend back, or has asked for it: the
		   stream ends, takes no client any more and hands nothing out. */
		bool Ends() const;
		// Whether it takes another client of the stream server.
		bool TakesClients() const { return !IsLend() && !Ends(); }
		virtual bool Open();
		virtual bool Start();
		virtual bool Stop();
		void AddClient(int clientfd);
		void RemoveClient(int clientfd);
		bool HasFd(int fd);
		stream_fds_t & GetFds() { return fds; }
		void GetFdsCopy(stream_fds_t &out);
		size_t GetFdCount();
		t_channel_id GetChannelId() { return channel_id; }
		/* Whether the box descrambles the stream: not for an e2 stream with
		   streaming_decryptmode off. Decided once, before the hold zapit is
		   told it with, so the CA is started and stopped on what zapit
		   admitted. */
		bool uses_ca;
		/* An e2 request from the box itself: the client descrambles with
		   the control words the CA hands it and needs the packets as
		   received, also while the CA runs for it. */
		bool raw_ts;
};

class CStreamStream : public CStreamInstance, private tsgrid::Out
{
	private:
		/* ffmpeg's muxer writes into buf, its own buffer: the part of a
		   packet left over is kept here and not in front of buf. */
		tsgrid::CopyCollector collector;
		AVFormatContext *ifcx;
		AVFormatContext *ofcx;
#if LIBAVCODEC_VERSION_INT < AV_VERSION_INT(57, 48, 100)
		AVBitStreamFilterContext *bsfc;
#else
		AVBSFContext *bsfc;
#endif
		AVIOContext *avio_ctx;

		bool stopped;
		bool interrupt;
		void run();
		void Close();
		void whole(const unsigned char *p, size_t n);

	public:
		CStreamStream(int clientfd, t_channel_id chid, stream_pids_t &pids);
		~CStreamStream();

		bool Open();
		bool Start();
		bool Stop();

		static int Interrupt(void * data);
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(61, 1, 100)
		static int write_packet(void *opaque, const uint8_t *buffer, int buf_size);
#else
		static int write_packet(void *opaque, uint8_t *buffer, int buf_size);
#endif
};

typedef std::pair<t_channel_id, CStreamInstance*> streammap_pair_t;
typedef std::map<t_channel_id, CStreamInstance*> streammap_t;
typedef streammap_t::iterator streammap_iterator_t;

class CStreamManager : public OpenThreads::Thread
{
	private:
		bool	enabled; // until Stop()
		std::atomic<bool> running;
		int	port;
		CListenPort listener;

		OpenThreads::Mutex mutex;
		static	CStreamManager * sm;
		CZapitClient zapit;

		streammap_t streams;
		/* Counts the setups between accept and the streams map, under
		 * mutex. StreamStatus treats them as live so that a standby
		 * triggered by the previous stream's stop does not take the box
		 * down while the next stream is mid-setup. */
		streamsetup::StartGate gate;

		class SetupOps;
		class LendOps;
		/* One setup and one end of a stream's last client at a time, from
		   whichever thread: each sees the streams as the one before left
		   them, and what they announce to the GUI is queued in the order of
		   the changes. Taken before the recording manager's lock, this
		   manager's and an instance's. */
		OpenThreads::Mutex serial;
		/* Numbers the lends, under serial. */
		uint32_t lend_serial;
		/* Under serial: tells the GUI what a setup left behind, or with
		   setup NULL that the last stream ended (ended_idle). */
		void	Announce(const streamsetup::Outcome *setup, bool ended_idle);
		CStreamInstance *FindLendLocked(t_channel_id channel, uint32_t serial_no);
		/* One switch of the picture for a stream at a time, and where its
		   setup waits for the GUI's answer. */
		OpenThreads::Mutex switch_mutex;
		streamsetup::SwitchWait switch_wait;
		/* Asks the GUI to switch the picture for a stream of the channel
		   and waits for its answer: whether the picture shows it. */
		int	RequestSwitch(t_channel_id channel_id, uint64_t since);
		streamsetup::Ops::Read Parse(int fd, streamsetup::Target &target);
		void	PreparePids(CZapitChannel * channel, stream_pids_t &pids, bool is_e2);
		void	CheckStandby(bool enter);
		bool	StopAll();
		/* Removes the client on fd and announces the end of the last
		   stream; answers whether that ended the last stream with no setup
		   under way, decided under the manager's lock. A descriptor whose
		   stream is gone already ends nothing. */
		bool	RemoveClient(int fd);
		void	run();
		CStreamManager();
	public:
		~CStreamManager();
		static CStreamManager * getInstance();
		bool Start(int port = 0);
		bool Stop();
		bool StopStream(t_channel_id channel_id = 0);
		bool StopStream(CFrontend * fe);
		/* Stops the streams on every frontend whose number has its bit set
		   in fe_mask, and keeps a stream being set up on one of them from
		   being published. */
		bool StopStreamsOn(uint32_t fe_mask);
		// Whether a stream runs or a setup is under way.
		bool StreamStatus();
		/* Whether a stream carries the channel; takes_clients: whether the port
		   hands the channel out from it, or refuses it while it stands. */
		bool Carries(t_channel_id channel_id, bool &takes_clients);
		bool SetPort(int newport);
		int GetPort() { return port; }
		bool Running() const { return running; }
		/* Takes a client the accept loop has: Refused leaves the
		   descriptor to the caller, Consumed means a stream has it. What
		   the setup changed is announced to the GUI. */
		streamsetup::Outcome AddClient(int fd);

		/* A lend: a transponder sent to a device on the network as RTP. It
		   is a stream of one of the transponder's channels, which stands in
		   for it: zapit holds a frontend for that channel as for any stream,
		   and whatever stops a stream of that channel or on that frontend
		   stops the lend. The four calls below may come from any thread but
		   the manager's own. */
		struct LendAsk
		{
			/* The channels that may stand in, in the order to try them. */
			std::vector<t_channel_id> candidates;
			/* Connected datagram sockets. AddLend takes them over on every
			   way out: the lend closes them when it ends, or AddLend does. */
			int rtp_fd;
			int rtcp_fd;
			uint32_t ssrc;
			/* Where the sender stands that the lend goes on for; the
			   lend keeps it up to date. */
			std::shared_ptr<satip::SenderCount> count;
			/* As the device is told; fe is set here. */
			satip::Tuned tuned;
			/* Reads the frontend the lend holds, for the signal the
			   device is told of; NULL: of none. Called on a thread of
			   the lend, until the lend is stopped. */
			satip::ReadFrontend read;
			LendAsk() : rtp_fd(-1), rtcp_fd(-1), ssrc(0), tuned(), read(NULL) {}
		};
		struct Lend
		{
			t_channel_id channel;
			uint32_t serial;
			int fenumber;
			Lend() : channel(0), serial(0), fenumber(-1) {}
		};
		enum LendState
		{
			LendRuns,
			LendGone,       // no such lend: the box ended it
			LendFailed,     // its demux could not be set up
			LendDisplaced,  // its demux was given another input
			LendRecalled    // zapit asked for the frontend, and it let go
		};
		/* Holds a frontend for one of the candidates that have no stream
		   and no recording, as lendask::pick chooses it, and starts the
		   lend muted and without pids. The whole call takes about
		   budget_ms: zapit gets what is left of it when it is asked, and a
		   second try, for the channel the box shows, what the first left.
		   Answers 0 with out set; where zapit had come to the ask and had
		   about the whole time to tune (lendask::ask), 3 when the hold
		   failed and 4 when no answer came by about the end of that time;
		   1 for anything else: zapit busy, no candidate free and known to
		   zapit, zapit at another command or silent after a wait, a
		   stream that did not start, the setup taken back, the server
		   stopping. */
		int AddLend(const LendAsk &ask, unsigned budget_ms, Lend &out);
		/* The pids the lend sends and whether it sends at all. Once this
		   returns with play false, the lend sends nothing more. False: no
		   such lend. Like LendStatus it takes neither the order lock nor
		   the manager's: it waits for no setup and no stop. */
		bool UpdateLend(const Lend &l, const std::set<uint16_t> &pids, bool play);
		LendState LendStatus(const Lend &l);
		void RemoveLend(const Lend &l);

		/* What EVT_STREAM_SWITCH carries to the GUI. */
		struct SwitchAsk
		{
			t_channel_id channel_id;
			uint32_t     seq;
		};
		/* Whether the box is in a state in which a stream of the channel may
		   switch the picture at all, setting aside the setting: live
		   television or radio of the channel's own kind, no PIN to ask for
		   the channel or the one the picture shows, and nothing recording.
		   Whether the GUI holds the picture back only the GUI checks. */
		static bool SwitchEligible(t_channel_id channel_id);
		/* The GUI's half of a switch request (streamsetup::serveSwitch): a
		   request whose setup gave up is not carried out. */
		bool ServeSwitch(uint32_t seq, t_channel_id channel_id, streamsetup::SwitchPicture &picture)
		{
			return streamsetup::serveSwitch(switch_wait, seq, channel_id, picture);
		}
};
#endif
