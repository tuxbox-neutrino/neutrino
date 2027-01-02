/*
 * $Id: bouquets.h,v 1.57 2004/08/02 08:13:45 thegoodguy Exp $
 */

#ifndef __bouquets_h__
#define __bouquets_h__

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <map>
#include <vector>
#include <list>
#include <string.h>
#include <ctype.h>

#include <OpenThreads/Thread>
#include <OpenThreads/Mutex>

#include <inttypes.h>
#include <zapit/client/zapitclient.h>

#include "channel.h"

typedef std::map<t_channel_id, CZapitChannel> tallchans;
typedef tallchans::iterator tallchans_iterator;

typedef std::vector<CZapitChannel*> ZapitChannelList;
typedef ZapitChannelList::iterator zapit_list_it_t;

#define DEFAULT_BQ_ID	0
#define DEFAULT_BQ_HIDDEN    false
#define DEFAULT_BQ_LOCKED    false
#define DEFAULT_BQ_OTHER    false
#define DEFAULT_BQ_SCANEPG    false

#define DEFAULT_BQ_NAME_FAV   "Favorites"
#define DEFAULT_BQ_NAME_ALL   "All Channels"
#define DEFAULT_BQ_NAME_OTHER "Other"

class CZapitBouquet
{
	public:

	std::string Name;
	std::string bName; // localized bouquet name, defaults to Name
	bq_id_t	 BqID;
	bool        bHidden;
	bool        bLocked;
	bool        bUser;
	bool        bFav;
	bool        bOther;
	int         bScanEpg;
	bool        bWebtv; // dont save
	bool        bWebradio; // dont save
	int         bUseCI;
	t_satellite_position satellitePosition;

	ZapitChannelList radioChannels;
	ZapitChannelList tvChannels;

	/* Given when the bouquet is made and never to another one, so that a
	   caller that let go of the channel lock can tell this bouquet from one
	   made later at the same address. Counted up and never back, on
	   whatever thread a bouquet is made. A bouquet is neither copied nor
	   assigned over: either would leave two bouquets under one number. */
	unsigned int serial;
	static unsigned int makeSerial()
	{
		static std::atomic<unsigned int> last(0);
		return ++last;
	}
	CZapitBouquet(const CZapitBouquet &) = delete;
	CZapitBouquet &operator=(const CZapitBouquet &) = delete;

	inline CZapitBouquet(const std::string name)
	{
		serial = makeSerial();
		Name = name;
		bName = name;
		BqID=DEFAULT_BQ_ID;
		bHidden = DEFAULT_BQ_HIDDEN;
		bLocked = DEFAULT_BQ_LOCKED;
		bUser = false;
		bOther = DEFAULT_BQ_OTHER;
		bScanEpg = DEFAULT_BQ_SCANEPG;
		bWebtv = false;
		bWebradio = false;
		bUseCI = false;
	}

	/* A rename by the user has to move both names at once. Name is the
	   identity the bouquet is written to file under and the one
	   existsBouquet compares a new name against; bName is what every list
	   on screen prints, and it only ever differs from Name for the two
	   built in bouquets whose caption comes from the locale. Leaving bName
	   behind lets a second bouquet be created under the caption the renamed
	   one still shows. The caller holds the channel manager's lock:
	   threads other than the writer's read both names under it. */
	void setName(const std::string &name)
	{
		Name = name;
		bName = name;
	}

	/* The three below change the length of one of the two lists this holds,
	   and threads other than the one calling walk those lists under the
	   channel manager's lock, so each takes it. Their Locked forms are for a
	   caller that already holds it; taking it twice would stop the thread. */
	void addService(CZapitChannel* newChannel);
	void addServiceLocked(CZapitChannel* newChannel);

	void removeService(CZapitChannel* oldChannel);
	void removeServiceLocked(CZapitChannel* oldChannel);
	void removeService(const t_channel_id channel_id, unsigned char serviceType = ST_RESERVED) { removeService(getChannelByChannelID(channel_id, serviceType)); }

	void moveService (const unsigned int oldPosition, const unsigned int newPosition, const unsigned char serviceType);
	void moveServiceLocked (const unsigned int oldPosition, const unsigned int newPosition, const unsigned char serviceType);

#if 0
	size_t recModeRadioSize(const transponder_id_t transponder_id);
	size_t recModeTVSize   (const transponder_id_t transponder_id);
#endif
	CZapitChannel* getChannelByChannelID(const t_channel_id channel_id, const unsigned char serviceType = ST_RESERVED);
	// Reorders both lists in place, which is a walk of them seeing one order
	// or the other and never a length that is not there.
	void sortBouquet(void);
	void sortBouquetByNumber(void);
	bool getTvChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
	bool getRadioChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
	bool getChannels(ZapitChannelList &list, bool tv, int flags = CZapitChannel::PRESENT);
};

typedef std::vector<CZapitBouquet *> BouquetList;

class CBouquetManager : public OpenThreads::Thread
{
	private:
		CZapitBouquet * remainChannels;

		void renumChannels(ZapitChannelList &list, int &counter, char * pname = NULL, bool web = true);
		void makeRemainingChannelsBouquet(void);
		void parseBouquetsXml            (const char * fname, bool ub = false);
		void writeBouquetHeader          (FILE * bouq_fd, uint32_t i, const char * bouquetName);
		void writeBouquetFooter          (FILE * bouq_fd);
		void writeBouquetChannels        (FILE * bouq_fd, uint32_t i, bool bUser = false);
		void writeChannels(FILE * bouq_fd, ZapitChannelList &list, bool bUser);
		void writeBouquet(FILE * bouq_fd, uint32_t i, bool bUser);
		bool writeBouquetFile(const char * const filename, bool userBouquets) __attribute__((warn_unused_result));
		//remap epg_id
		std::map<t_channel_id, t_channel_id> EpgIDMapping;
		std::map<t_channel_id, std::string> EpgXMLMapping;
		// Caller holds the channel manager's lock, for all three.
		void deleteBouquetLocked(const CZapitBouquet* bouquet);
		CZapitBouquet* addBouquetLocked(const std::string & name, bool ub = false, bool myfav = false, bool to_begin = false);
		void setBouquetLockLocked(CZapitBouquet* bouquet, bool state);
		void readEPGMapping();
		t_channel_id reMapEpgID(t_channel_id channelid);
		std::string reMapEpgXML(t_channel_id channelid);
		void convert_E2_EPGMapping(std::string mapfile_in, std::string mapfile_out = "/tmp/epgmap.xml");
		void dump_EPGMapping(std::string mapfile_out = "/tmp/epgmap.xml");
		//logo downloads
		void run();
		bool LogoStart();
		bool LogoStop();
		void clearBouquets(bool user, bool providers);
		bool logo_running;
		std::list<t_channel_id> LogoList;
		/* handover slot, written by GUI/webif threads under mutex */
		OpenThreads::Mutex webchannels_reason_mutex;
		std::string webchannels_reload_reason;
		/* zapit-thread-local copy for one reload pass */
		std::string webchannels_active_reason;
		int webchannels_failed_downloads;
		// How many rebuilds of the list are under way, on any thread.
		std::atomic<int> rebuilds;
	public:
		CBouquetManager() : rebuilds(0) { remainChannels = NULL; logo_running = false; webchannels_reload_reason = "boot"; webchannels_active_reason = "boot"; webchannels_failed_downloads = 0; };
		~CBouquetManager();
		/* Whether the list is being rebuilt, for a thread other than the one rebuilding
		   it: from before a reload of the services frees the channels the bouquets
		   borrow until the bouquets are read in again, through every reading of the
		   bouquet files, and while a scan writes its bouquets into the list. A walk that
		   sees it set has a list in front of it that is half built. */
		bool rebuilding() const { return rebuilds.load() > 0; }
		/* Marks a rebuild from its making until end() or its end. Counted, so that a
		   rebuild inside another, the reading of the bouquet files inside a reload of
		   the services, does not end the outer one. */
		class Rebuild
		{
			public:
				explicit Rebuild(CBouquetManager *m) : owner(m) { if (owner != NULL) ++owner->rebuilds; }
				~Rebuild() { end(); }
				void end() { if (owner != NULL) --owner->rebuilds; owner = NULL; }
			private:
				CBouquetManager *owner;
				Rebuild(const Rebuild &);
				Rebuild &operator=(const Rebuild &);
		};
		class ChannelIterator
		{
			private:
				CBouquetManager* Owner;
				bool tv;           // true -> tvChannelIterator, false -> radioChannelIterator
				unsigned int b;
				int c;
				ZapitChannelList* getBouquet() { return (tv ? &(Owner->Bouquets[b]->tvChannels) : &(Owner->Bouquets[b]->radioChannels)); };
			public:
				ChannelIterator(CBouquetManager* owner, const bool TV = true);
				ChannelIterator operator ++(int);
				CZapitChannel* operator *();
				ChannelIterator FindChannelNr(const unsigned int channel);
				//int getLowestChannelNumberWithChannelID(const t_channel_id channel_id);
				int getNrofFirstChannelofBouquet(const unsigned int bouquet_nr);
				bool EndOfChannels() { return (c == -2); };
		};

		ChannelIterator tvChannelsBegin() { return ChannelIterator(this, true); };
		ChannelIterator radioChannelsBegin() { return ChannelIterator(this, false); };

		BouquetList Bouquets;

		/* Whether the file the next start reads was written and synced to
		   the storage. The overload below is a different thing under the
		   same name: it moves scanned bouquets into the list this manager
		   holds and writes nothing. */
		bool saveBouquets(void) __attribute__((warn_unused_result));
		bool saveUBouquets(void) __attribute__((warn_unused_result));
		void saveBouquets(const CZapitClient::bouquetMode bouquetMode, const char * const providerName, t_satellite_position satellitePosition = INVALID_SAT_POSITION);
		/* With keepProviders the bouquets of the providers stay as they are in the
		   list and their file is not read: during a scan the list is ahead of it. */
		void loadBouquets(bool keepProviders = false);
		void renumServices();

		CZapitBouquet* addBouquet(const std::string & name, bool ub = false, bool myfav = false, bool to_begin = false);
		CZapitBouquet* addBouquetIfNotExist(const std::string & name, bool webtv);
		/* Makes the favourites bouquet unless there is one; whether it did. */
		bool addFavoritesIfMissing();
		void deleteBouquet(const unsigned int id);
		void deleteBouquet(const CZapitBouquet* bouquet);
		int  existsBouquet(char const * const name, bool ignore_user = false);
		int  existsUBouquet(char const * const name, bool myfav = false);
		void moveBouquet(const unsigned int oldId, const unsigned int newId);
		bool existsChannelInBouquet(unsigned int bq_id, const t_channel_id channel_id);

		void clearAll(bool user = true);
		/* Drops the user's bouquets, those of the web channels and the one of the
		   remaining channels. The caller sees to the lock counts, see recountLocks(). */
		void clearAllButProviders();
		/* Every bouquet lets go of its channels, and keeps itself. For a
		   full reload of the services, which destroys the channels: the
		   caller holds the channel lock, so this does not take it. */
		void forgetChannelsLocked();
		void deletePosition(t_satellite_position satellitePosition);
		/* For bouquets about to be freed or renamed: the channels that show
		   the name of one as their provider let go of it. The caller holds
		   the channel lock. */
		static void forgetNamesLocked(const BouquetList &bouquets);
		/* Each channel's count of the locked bouquets holding it, counted again from the bouquets
		   as they stand. For the manager the box runs on, after a way that drops bouquets
		   without giving their counts back, and only while every channel its bouquets hold is
		   alive. Takes the channel lock. */
		void recountLocks();

		void sortBouquets(void);
		void setBouquetLock(const unsigned int id, bool state);
		bool toggleBouquetLock(const unsigned int id);
		void loadWebtv();
		void loadWebradio();
		void loadLogos();
		void loadWebchannels(int mode);
		void setWebchannelsReloadReason(const std::string &reason);
		int getWebchannelsFailedDownloads() { return webchannels_failed_downloads; }
		std::string ReadMarkerValue(std::string strLine, const char* strMarkerName);
		//bouquet writeChannelsNames selection options
		enum{
			BWN_NEVER,
			BWN_UBOUQUETS,
			BWN_BOUQUETS,
			BWN_EVER
		};
};

struct dirent;
/* Whether autoloading takes this file of the WebTV and WebRadio directories.
   A filter for scandir(), for the box's own list of these files as well. */
int webchannelAutoFileFilter(const struct dirent *entry);

/*
 * Struct for channel comparison by channel names 
 *
 * TODO:
 * Channel names are not US-ASCII, but UTF-8 encoded.
 * Hence we need a compare function that considers the whole unicode charset.
 * For instance all countless variants of the letter a have to be regarded as the same letter.
 */

struct CmpBouquetByChName
{
	static bool comparetolower(const char a, const char b)
		{
			return tolower(a) < tolower(b);
		};

	bool operator() (const CZapitBouquet * const c1, const CZapitBouquet * const c2)
		{
			return std::lexicographical_compare(c1->Name.begin(), c1->Name.end(), c2->Name.begin(), c2->Name.end(), comparetolower);
			//return strcasecmp(c1->Name.c_str(), c2->Name.c_str());
		};
};

#endif /* __bouquets_h__ */
