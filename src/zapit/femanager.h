/*
 * Copyright (C) 2011 CoolStream International Ltd
 *
 * License: GPLv2
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */

#ifndef __femanager_h__
#define __femanager_h__

#include <inttypes.h>
#include <configfile.h>
#include "types.h"
#include "settings.h"
#include "getservices.h"
#include "frontend_c.h"
#include "fesearch.h"
#include "fenetwork.h"
#include <map>
#include <set>
#include <vector>

#include <OpenThreads/ReentrantMutex>

#if BOXMODEL_VUULTIMO4K
#define MAX_FE 24
#elif BOXMODEL_VUSOLO4K || BOXMODEL_VUDUO4K || BOXMODEL_VUDUO4KSE || BOXMODEL_VUUNO4KSE || BOXMODEL_VUUNO4K
#define MAX_FE 16
#else
#define MAX_FE 4
#endif

#define MAX_ADAPTERS 4
//#define DYNAMIC_DEMUX
//#define MAKE_FE_KEY(adapter, number) ((adapter << 8) | (number & 0xFF))

#define FECONFIGFILE      ZAPITDIR "/frontend.conf"

typedef std::map<unsigned short, CFrontend*> fe_map_t;
typedef fe_map_t::iterator fe_map_iterator_t;
typedef std::map<unsigned short, CFrontend::fe_open_result_t> fe_open_state_map_t;
typedef fe_open_state_map_t::const_iterator fe_open_state_iterator_t;

typedef std::map<CFrontend*, t_channel_id> fe_channel_map_t;
typedef fe_channel_map_t::iterator fe_channel_map_iterator_t;

typedef std::set<fe_type_t> fe_type_list_t;

typedef struct common_fe_config {
	double gotoXXLatitude, gotoXXLongitude;
	int gotoXXLaDirection, gotoXXLoDirection;
	int repeatUsals;
	int feTimeout;
} common_fe_config_t;

class CFeDmx
{
	private:
		int num;
		transponder_id_t tpid;
		int usecount;

		friend class CFEManager;
	public:
		CFeDmx(int i);
		void Lock(transponder_id_t id);
		void Unlock();
};

// What zapit has frontends in use for at the moment, besides the recordings.
struct FrontendUsers
{
	CFrontend *			picture;
	CFrontend *			testing;  // the signal test
	std::vector<CFrontend *>	pips;
	std::vector<CFrontend *>	streams;
	bool				starting; // a PiP starts, and may take any frontend
	bool				scanning; // a channel scan, on any frontend

	FrontendUsers() : picture(NULL), testing(NULL), starting(false), scanning(false) {}
};

class CFEManager
{
	public:
		typedef enum {
			FE_MODE_SINGLE,
			FE_MODE_LOOP,
			FE_MODE_TWIN,
			FE_MODE_ALONE
		} fe_mode_t;
		typedef enum {
			FE_FMODE_HYBRID,
			FE_FMODE_CABLE,
			FE_FMODE_TERR,
			FE_FMODE_SAT
		} fe_fmode_t;
	private:
		fe_map_t		femap;
		fe_open_state_map_t	fe_open_state;
		fe_mode_t		mode;
		int			enabled_count;
		int			own_enabled_count;
		CConfigFile		configfile;
		common_fe_config_t	config;
		bool			config_exist;

		bool			have_sat;
		bool			have_cable;
		bool			have_terr;
		bool			have_locked;
		OpenThreads::ReentrantMutex	mutex;

		std::vector<CFeDmx>	dmap;

		CFrontend *		livefe;
		int			recording_starts;

		std::vector<fenetwork::Entry>	network_entries;
		// the entry of a network tuner, for those of which it is known
		std::map<CFrontend *, int>	network_entry;
		// network tuners whose demux the HAL does not know by a fixed number
		std::set<CFrontend *>		network_no_demux;
		std::map<CFrontend *, fenetwork::NetIdle>	network_idle;

		void		loadNetworkFrontends();
		void		loadNetworkSettings(CFrontend * fe, const fenetwork::Entry * entry);
		uint32_t	getConfigValue(CFrontend * fe, const char * name, uint32_t defval);
		void		setConfigValue(CFrontend * fe, const char * name, uint32_t val);
		void		setSatelliteConfig(CFrontend * fe, sat_config_t &satconfig);
		bool		getSatelliteConfig(CFrontend * fe, sat_config_t &satconfig);

		bool		loopCanTune(CFrontend * fe, CZapitChannel * channel);
		// The use counts of fes, in their order, for the kept zap (fesearch.h).
		static std::vector<int *> useCounts(const std::vector<CFrontend *> &fes);
		/* Every frontend, in the order a search takes them: the tuners of the
		   box as the map has them, then those over the network. */
		std::vector<CFrontend *> frontends();
		/* Those of them a search for channel's tuner may use
		   (fenetwork::order). silent: the free network tuners left out only
		   because their box does not answer. */
		std::vector<CFrontend *> searchOrder(CZapitChannel * channel, fenetwork::Among among,
						     std::vector<CFrontend *> &silent);
		bool		setUpFor(CFrontend * fe, CZapitChannel * channel);
		/* Whether a tuner is tuned to channel's transponder, so that sharing it
		   takes no tune. One of the box says so too while its transponder is
		   not known (sameTsidOnid), a network tuner does not. */
		static bool	onTransponder(CFrontend * fe, CZapitChannel * channel);
		/* What a view of a frontend says for whatever is searched: how it is
		   used and linked. */
		void		linkViews(std::vector<CFrontend *> &fes, std::vector<fesearch::FeView> &views);
		void		streamViews(CZapitChannel * channel, std::vector<CFrontend *> &fes,
					    std::vector<fesearch::FeView> &views, const std::vector<int> &scanned);
		// Whether a scan of the satellite can tune fe: it has it, and an input of its own.
		bool		scans(CFrontend * fe, t_satellite_position satellitePosition);
		void		copySettings(CFrontend * from, CFrontend * to);
		/* A unicable setup gives each tuner an address of its own on the one
		 * cable, so a link does not share its root's input: each of them
		 * tunes for itself, and nothing is tied to anything. */
		bool		feIsUnicable(CFrontend * fe);
		bool		isFBCAuto(CFrontend * fe);
		bool		fbcInUse(CFrontend * fe);
		CFrontend *	fbcRootOf(CFrontend * link);
		bool		fbcLinksCanTune(CFrontend * root, CZapitChannel * channel);
		void		routeFBC();
		void		fbcTie(CFrontend * fe, CZapitChannel * channel, const std::vector<int> &scanned = std::vector<int>());
		void		fbcUntie(CFrontend * fe);

		static CFEManager * manager;
		CFEManager();
	public:
		static CFEManager *getInstance();
		~CFEManager();

		bool		Init();
		void		Close();
		void		Close(int _fe);
		void		Open();
		void		Open(int _fe);

		CFrontend *	getFE(int index = 0);
		CFrontend::fe_open_result_t getFrontendOpenState(int adapter,
							       int number) const;
		CFrontend *	getLiveFE() { return livefe; };
		void		setLiveFE(CFrontend * fe);

		// among, left_out: as getFrontend takes them
		CFrontend *	allocateFE(CZapitChannel * channel, bool forrecord = false,
					   fenetwork::Among among = fenetwork::AllTuners, CFrontend ** left_out = NULL);

		/* The frontend a stream of channel may take: one nobody uses and
		   whose number is not in held, found the way getFrontend walks the
		   frontends but never one that is busy (fesearch.h). With bind, the
		   channel's record and stream demux become the frontend's and the
		   demux reads from it; with no_same_fe the frontend carries the
		   channel, and with lock it is locked, an automatic FBC link tied
		   to its root first as allocateFE ties it. own_only: a tuner of the
		   box only, for a stream that lends it. scanned: the frontends a
		   scan or the signal test tunes, by number, which no FBC link is
		   tied to. For fixed demux numbers only. */
		CFrontend *	pickIdleForStream(CZapitChannel * channel, const std::vector<int> &held,
						  const std::vector<int> &scanned,
					  bool bind, bool lock, bool no_same_fe, bool own_only);
		// Whether a network tuner receives the channel's transponder now.
		bool		networkReceives(CZapitChannel * channel);
		/* The picture's frontend for a stream of the live channel or of
		   another channel on its transponder: the channel's record and
		   stream demux become the frontend's and the demux reads from it
		   again - a PiP that ended leaves its source as it was - and with
		   lock it is locked. The frontend is not tuned. For fixed demux
		   numbers only; with dynamic demux the channel is left as it is. */
		void		holdLiveForStream(CFrontend * live, CZapitChannel * channel, bool lock);
		/* For a recording of channel that found no frontend: the stage at
		   which the walk getFrontend makes finds one, and the frontends
		   whose streams have to end for it (fesearch::streamsToEnd).
		   stream_fes holds the frontend of every stream hold, once per
		   hold; live is the picture's frontend while the picture runs,
		   else NULL; pip_fes are the frontends active PiPs show from. With
		   holds_lock a stream hold is one of its frontend's use count.
		   own_only: the recording takes a tuner of the box itself only. */
		fesearch::StreamsToEnd streamsToEndFor(CZapitChannel * channel,
						       const std::vector<CFrontend *> &stream_fes,
						       CFrontend * live, const std::vector<CFrontend *> &pip_fes,
						       bool holds_lock, bool no_same_fe, bool own_only);
		/* The frontend a zap of channel would take: getFrontend as
		   allocateFE runs it, with every frontend in keep counted as busy
		   once more. Nothing is bound, tied or locked, and the use counts and
		   channel ids getFrontend may set are put back as they were. Who
		   asks again and again leaves the settings as they were read for
		   the zap before: they are read into zapitCfg, which the menus
		   work on. */
		CFrontend *	zapFrontendFor(CZapitChannel * channel, const std::vector<CFrontend *> &keep,
					       bool settings = true);
		/* The frontend a recording of channel is to lock once zapit has tuned
		   for it: the one the channel's record demux reads from. zapit
		   searches once more for that tune, and finds another one than
		   chosen where a network tuner went or came back in between. For
		   fixed demux numbers only; with dynamic demux it is chosen. */
		CFrontend *	recordFrontend(CZapitChannel * channel, CFrontend * chosen);
		// Whether tuning channel on fe may drive a motor, of fe or of the master it is linked to.
		bool		mayTurnDish(CFrontend * fe, CZapitChannel * channel);
		/* Counts every frontend in keep as busy once more, for the length of a
		   zap that must take none of them, and back again. Neither ties nor
		   unties an FBC link; the release works out have_locked again, as
		   unlockFrontend does. */
		void		keepForZap(const std::vector<CFrontend *> &keep);
		void		releaseKept(const std::vector<CFrontend *> &keep);

		fe_mode_t	getMode() { return mode; };

		/* The tuner for channel, one of those among names (fenetwork::order),
		   a free one of the box before a free one over the network.
		   Where there is none, left_out becomes a network tuner for the
		   channel whose box does not answer, and stays as it was if none
		   was left out for that. */
		CFrontend *	getFrontend(CZapitChannel * channel, fenetwork::Among among = fenetwork::AllTuners,
					    CFrontend ** left_out = NULL);
		int		getFrontendCount() { return femap.size(); };
		int		getEnabledCount();
		// The tuners in the box itself, without those other boxes lend it.
		int		getOwnFrontendCount();
		int		getOwnEnabledCount();
		/* The first satellite tuner in the box itself, NULL where it has none.
		   with_input: that is switched on and has an input of its own. */
		CFrontend *	getOwnSat(bool with_input = false);
		bool		haveOwnSat(bool with_input = false) { return getOwnSat(with_input) != NULL; }
		/* What the client's file says about the tuners it reaches over the
		   network, one entry for each it starts a session for. To be set
		   before Init(); loadSettings() sets the network tuners up from it. */
		void		setNetworkEntries(const std::vector<fenetwork::Entry> &entries);
		// The place in those entries a network tuner belongs to, -1 where that is not known.
		int		networkEntry(CFrontend * fe);
		// The name of the box that lends a network tuner, "" where that is not known.
		std::string	networkLabel(CFrontend * fe);
		/* Gives every network tuner back that nothing has used for a while
		   (fenetwork::NetIdle). To be called again and again by the thread
		   that tunes, between two tunes: under the lock a recording takes
		   its frontend under, so that none can take this one meanwhile. */
		void		releaseIdleNetwork(const FrontendUsers &users, int64_t now_ms);
		/* Closes what is left of the network tuners whose client has ended,
		   names those in went, and opens one again when its client is back:
		   in a later call, so that a caller finds those in went gone. awake:
		   zapit keeps its frontends open. To be called as the one above. It
		   does nothing while another thread may tune one of them, for a
		   channel scan or for a PiP or a recording that starts: that one
		   waits on the number of the device, which another file may get once
		   it is closed. */
		void		followNetworkDevices(bool awake, const FrontendUsers &users, std::vector<CFrontend *> &went);

		/* The root an FBC link should tune from for a channel: a root of the
		 * link's own set that is already tuning something the link can share
		 * - the same transponder, or a transponder the same input carries.
		 * That is what lets one input serve several demodulators. Answers
		 * NULL where there is none, and the link is tied to the root of its
		 * set then, which tunes for the link itself. A root out of scanned, by
		 * its number, is none: a scan tunes it to something else next. */
		CFrontend *	findFBCRoot(CFrontend * link, CZapitChannel * channel,
					    const std::vector<int> &scanned = std::vector<int>());

		/* The tuner a scan of the satellite or its signal test takes, of
		   the box before one over the network, and one nobody uses before
		   one in use (fesearch::pickScan), by a stream as well; left_out: as
		   getFrontend takes it. among: one of these only. */
		CFrontend *	getScanFrontend(t_satellite_position satellitePosition, CFrontend ** left_out = NULL,
						const std::vector<CFrontend *> * among = NULL);
		/* The tuners that lose what they receive once a scan or the signal
		   test tunes fe, fe among them (fesearch::sharedInput). */
		std::vector<CFrontend *> scanTakes(CFrontend * fe);
		bool		canTune(CZapitChannel * channel, fenetwork::Among among = fenetwork::AllTuners);

		bool		configExist() { return config_exist; };
		bool		loadSettings();
		void		saveSettings(bool write = true);

		/* A recording counts here from before it looks for its frontend
		   until its start has locked that frontend; no stream is admitted
		   meanwhile, so none can take the frontend in between. */
		void		beginRecordingStart();
		void		endRecordingStart();
		bool		recordingStarting();

		bool		lockFrontend(CFrontend * fe, CZapitChannel * channel = NULL);
		bool		unlockFrontend(CFrontend * fe, bool unlock_demux = false);
		bool		haveFreeFrontend();
		void		linkFrontends(bool init = true);
		void		copySettings(CFrontend * fe);
		int		getDemux(transponder_id_t id, int feNum);
		bool		lockDemux(int i, transponder_id_t id);
		void		unlockDemux(int i);
		bool		haveFreeDemux();
		bool		haveSat() { return have_sat; }
		bool		haveCable() { return have_cable; }
		bool		haveTerr() { return have_terr; }
		bool		satOnly() { return (have_sat && !have_cable && !have_terr); }
		bool		cableOnly() { return (have_cable && !have_sat && ! have_terr); }
		bool		terrOnly() { return (have_terr && !have_sat && ! have_cable); }
		void		Lock() { mutex.lock(); }
		void		Unlock() { mutex.unlock(); }
};
#endif /* __femanager_h__ */
