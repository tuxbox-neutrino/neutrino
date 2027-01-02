/*
 * $Id: getservices.h,v 1.51.2.7 2003/06/10 12:37:19 digi_casi Exp $
 *
 * (C) 2002 by Andreas Oberritter <obi@tuxbox.org>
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
 *
 */

#ifndef __getservices_h__
#define __getservices_h__

#include <linux/dvb/frontend.h>

#include <eventserver.h>

#include "types.h"
#include "channel.h"
#include "bouquets.h"
#include "satconfig.h"
#include "transponder.h"
#include <xmltree/xmlinterface.h>

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

#include <map>
#include <set>
#include <list>
#include <vector>

extern transponder_list_t transponders;

typedef std::map <t_satellite_position, transponder_list_t> sat_transponder_map_t;

typedef std::map<t_channel_id, CZapitChannel> channel_map_t;
typedef channel_map_t::iterator channel_map_iterator_t;
typedef std::pair<t_channel_id, CZapitChannel> channel_pair_t;
typedef std::pair<channel_map_iterator_t,bool> channel_insert_res_t;

struct provider_replace
{
	t_transport_stream_id transport_stream_id;
	t_original_network_id original_network_id;
	int frequency;
	std::string name;
	std::string newname;
};

typedef std::list<provider_replace> prov_replace_map_t;
typedef prov_replace_map_t::iterator prov_replace_map_iterator_t;

typedef std::set<int> service_number_map_t;

class CServiceManager
{
	private:
		xmlDocPtr scanInputParser;

		int service_count;
		int tp_count;
		uint32_t fake_tid;
		uint32_t fake_nid;
		uint32_t fake_t_pos;
		uint32_t fake_c_pos;
		int newfound;

		tallchans allchans;
		tallchans curchans;
		tallchans nvodchannels;

		prov_replace_map_t replace_map;
		service_number_map_t tv_numbers;
		service_number_map_t radio_numbers;
		bool services_changed;

		/* Web and GUI threads read the three channel maps while zapit
		 * rebuilds them. */
		OpenThreads::Mutex channels_mutex;

		/* LoadServices has an entry point on the zapit thread and one on the
		 * GUI thread, and the scan lists it reads first are outside
		 * channels_mutex. It holds this for its whole run; the GUI's
		 * channelsInit() holds it, through LoadGuard, while it builds its
		 * lists from the services and the satellite map. Nothing else takes
		 * it, and it is always taken before channels_mutex, never under
		 * it. */
		OpenThreads::Mutex service_load_mutex;

		bool keep_numbers;
		bool have_numbers;
		bool dup_numbers;

		satellite_map_t satellitePositions;
		sat_transponder_map_t satelliteTransponders;

		bool ParseScanXml(delivery_system_t delsys);
		void ParseTransponders(xmlNodePtr node, t_satellite_position satellitePosition, delivery_system_t delsys);
		void ParseChannels(xmlNodePtr node, const t_transport_stream_id transport_stream_id, const t_original_network_id original_network_id, t_satellite_position satellitePosition, freq_id_t freq, uint8_t polarization, delivery_system_t delsys);
		void FindTransponder(xmlNodePtr search);
		void ParseSatTransponders(delivery_system_t delsys, xmlNodePtr search, t_satellite_position satellitePosition);

		bool LoadScanXml(delivery_system_t delsys);

		void WriteSatHeader(FILE * fd, const sat_config_t &config);
		void WriteCurrentService(FILE * fd, bool &satfound, bool &tpdone,
				bool &updated, char * satstr, transponder &tp, CZapitChannel &channel, const char * action);

		static CServiceManager * manager;
		CServiceManager();

	public:
		~CServiceManager();
		static CServiceManager * getInstance();

		static bool CopyFile(const char * from, const char * to);

		bool InitSatPosition(t_satellite_position position, const char * name = NULL, bool force = false, delivery_system_t delsys = DVB_S, uint16_t nid = 0);
		/* forget_borrowed, where given, is called under the channel lock before a
		   full reload destroys a single channel: whatever holds borrowed pointers
		   into the map empties itself there, so no reader that holds the channel
		   lock ever finds a freed channel in it. It must take neither the channel
		   lock nor the load lock itself. */
		bool LoadServices(bool only_current, void (*forget_borrowed)() = NULL);
		void SaveServices(bool tocopy, bool if_changed = false, bool no_deleted = false);
		bool SaveCurrentServices(transponder_id_t tpid);
		/* restored, where given, is set when a service that was marked as
		   removed is among the transponder's current ones again. */
		bool CopyCurrentServices(transponder_id_t tpid, bool *restored = NULL);

		bool AddChannel(CZapitChannel * &channel);
		/* The same for a caller that holds the channel lock already. */
		bool AddChannelLocked(CZapitChannel * &channel);
		bool AddCurrentChannel(CZapitChannel * &channel);
		bool AddNVODChannel(CZapitChannel * &channel);

		void ResetChannelNumbers(bool bouquets = true, bool numbers = false);
		/* The same for a caller that holds the channel lock already: the
		   bouquet manager zeroes the numbers and hands them out again under
		   one hold, so that no reader finds them half handed out. */
		void ResetChannelNumbersLocked(bool bouquets = true, bool numbers = false);
		// Every channel's count of locked bouquets back to nought; the caller holds the channel lock.
		void ResetLockCountsLocked();
		/* Channels borrow the name of their provider bouquet; those that hold
		   one of these are left without. The caller holds the channel lock. */
		void ForgetProvidersLocked(const std::set<const char *> &names);
		/* A copy of that name, empty without one. Takes the channel lock:
		   the bouquet may be renamed or freed on another thread. */
		std::string GetProviderName(const CZapitChannel *channel);
		void RemoveChannel(const t_channel_id channel_id);
		void RemovePosition(t_satellite_position satellitePosition);
		void RemoveAllChannels();
		void RemoveCurrentChannels();
		void RemoveNVODChannels();

		CZapitChannel* FindChannel(const t_channel_id channel_id, bool * current_is_nvod = NULL);
		CZapitChannel* FindChannelByName(std::string name);
		CZapitChannel* FindChannelByPattern(std::string pattern);
		CZapitChannel* FindCurrentChannel(const t_channel_id channel_id);
		CZapitChannel* FindChannel48(const t_channel_id channel_id);
		CZapitChannel* FindChannel48Pos(const t_channel_id channel_id,
						const t_satellite_position pos);
		CZapitChannel* FindChannelFuzzy(const t_channel_id channel_id,
						const t_satellite_position pos, const freq_id_t freq);

		CZapitChannel * GetCurrentChannel(void);

		std::string GetServiceName(t_channel_id channel_id);

		/* Every accessor that hands out a pointer into a channel map stays
		 * unlocked, because the whole GUI holds such pointers across calls.
		 * Whoever keeps one has to hold this for as long as it is used.
		 * GetServiceName, GetProviderName, CopyChannel, GetLogoKeys and
		 * GetEpgId hand back values and take it themselves, so none of
		 * them may be called under it. */
		void LockChannels() { channels_mutex.lock(); }
		bool TryLockChannels() { return channels_mutex.trylock() == 0; }
		void UnlockChannels() { channels_mutex.unlock(); }

		enum NoWait_t { NoWait };
		class ChannelGuard
		{
			public:
				ChannelGuard() : has(true) { CServiceManager::getInstance()->LockChannels(); }
				/* Does without the lock where another thread has it,
				   which held() tells: for one that the other may be
				   waiting for. */
				explicit ChannelGuard(NoWait_t) : has(CServiceManager::getInstance()->TryLockChannels()) {}
				~ChannelGuard()
				{
					if (has)
						CServiceManager::getInstance()->UnlockChannels();
				}
				bool held() const { return has; }
			private:
				ChannelGuard(const ChannelGuard &);
				ChannelGuard & operator=(const ChannelGuard &);
				const bool has;
		};

		/* service_load_mutex for a scope, for channelsInit(): declared
		 * right before a ChannelGuard, so both locks are taken in the order
		 * LoadServices takes them. */
		class LoadGuard
		{
			public:
				LoadGuard() { CServiceManager::getInstance()->service_load_mutex.lock(); }
				~LoadGuard() { CServiceManager::getInstance()->service_load_mutex.unlock(); }
			private:
				LoadGuard(const LoadGuard &);
				LoadGuard & operator=(const LoadGuard &);
		};

		/* Snapshots, so a caller cannot keep a pointer into a map that the
		 * next channel reload frees. A copied channel carries the pids, the
		 * flags and the CA containers, but no audio tracks, subtitles or
		 * PMT, see CZapitChannel::owned_t. Its strings are copied as well,
		 * and several of them are written without this lock - by the GUI's
		 * rename, the channel list's refresh of the current and the next
		 * event, and the web channel load - so a caller off the box's loop
		 * reads what it needs through an accessor of its own instead, as the
		 * logo lookup does. */
		bool CopyChannel(const t_channel_id channel_id, CZapitChannel &out);
		/* What the logo lookup needs of a channel and nothing more, read
		 * under the lock: the service type, the satellite position and the
		 * alternate logo. Every writer of the service type and the alternate
		 * logo of a channel in the map holds the lock; the satellite
		 * position is only set when a channel is made. */
		bool GetLogoKeys(const t_channel_id channel_id, unsigned char &service_type,
				 t_satellite_position &position, std::string &alternate_logo);
		/* The EPG id of a channel, NVOD channels included, read under the
		 * lock: false where neither map knows the channel. */
		bool GetEpgId(const t_channel_id channel_id, t_channel_id &epg_id);

		tallchans* GetAllChannels(){ return &allchans; };
		bool GetAllRadioChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
		bool GetAllTvChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
		bool GetAllHDChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
		bool GetAllUHDChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
		bool GetAllWebTVChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
		bool GetAllWebRadioChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);
		bool GetAllSatelliteChannels(ZapitChannelList &list, t_satellite_position position, int flags = CZapitChannel::PRESENT);
		bool GetAllTransponderChannels(ZapitChannelList &list, transponder_id_t tpid, int flags = CZapitChannel::PRESENT);
		bool GetAllUnusedChannels(ZapitChannelList &list, int flags = CZapitChannel::PRESENT);

		bool IsChannelTVChannel(const t_channel_id channel_id);

		std::string GetSatelliteName(t_satellite_position position)
		{
			sat_iterator_t it = satellitePositions.find(position);
			if(it != satellitePositions.end())
				return it->second.name;
			return "";
		}
		t_satellite_position GetSatellitePosition(std::string name)
		{
			for(sat_iterator_t sit = satellitePositions.begin(); sit != satellitePositions.end(); ++sit) {
				if(name == sit->second.name)
					return sit->second.position;
			}
			return 0;
		}
		satellite_map_t & SatelliteList() { return satellitePositions; }
		xmlDocPtr ScanXml();

		bool LoadProviderMap();
		bool ReplaceProviderName(std::string &name, t_transport_stream_id tsid, t_original_network_id onid);
		int  GetFreeNumber(bool radio);
		int  GetNextNumberLocked(bool radio);
		void FreeNumber(int number, bool radio);
		void UseNumber(int number, bool radio);
		void SetServicesChanged(bool changed) { services_changed = changed; }
		void UpdateSatTransponders(t_satellite_position satellitePosition);

		bool GetTransponder(transponder_id_t tid, transponder &t);
		transponder_list_t & GetTransponders() { return transponders; }
		transponder_list_t & GetSatelliteTransponders(t_satellite_position position) { return satelliteTransponders[position]; }
		void KeepNumbers(bool enable) { keep_numbers = enable; };
		bool KeepNumbers() const { return keep_numbers; }
		void SetCIFilter(void);
};
#endif /* __getservices_h__ */
