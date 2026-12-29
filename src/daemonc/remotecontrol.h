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

#ifndef __remotecontrol__
#define __remotecontrol__

#include <driver/neutrino_msg_t.h>

#include <zapit/client/zapitclient.h>

#include <vector>
#include <string>

struct st_rmsg
{
	unsigned char version;
	unsigned char cmd;
	unsigned char param;
	unsigned short param2;
	char param3[30];
};

class CSubService
{
	private:
		struct CZapitClient::commandAddSubServices service;
		t_satellite_position satellitePosition;

	public:
		time_t startzeit;
		unsigned dauer;
		std::string subservice_name;

		CSubService(const t_original_network_id, const t_service_id, const t_transport_stream_id, const std::string &asubservice_name);
		CSubService(const t_original_network_id, const t_service_id, const t_transport_stream_id, const time_t astartzeit, const unsigned adauer);

		t_channel_id getChannelID(void) const;
		inline const struct CZapitClient::commandAddSubServices getAsZapitSubService(void) const { return service; }
};

typedef std::vector<CSubService> CSubServiceListSorted;

class CRemoteControl
{
		//unsigned int current_programm_timer;
		uint64_t zap_completion_timeout;
		std::string current_channel_name;
		int current_channel_num;
		t_channel_id current_sub_channel_id;

		void getNVODs();
		void getSubChannels();
		void copySubChannelsToZapit(void);
		bool waitsForPin() const;
		// goes along with a lock status and changes with every zap
		uint16_t zap_mark;
		void postLockStatus(const int status);

	public:
		t_channel_id current_channel_id;
		uint64_t current_EPGid;
		//uint64_t next_EPGid;
		CZapitClient::responseGetPIDs current_PIDs;

		// APID - Details
		bool has_ac3;
		bool has_unresolved_ctags;

		// SubChannel/NVOD - Details
		CSubServiceListSorted subChannels;
		int selected_subchannel;
		bool are_subchannels;
		bool needs_nvods;
		int director_mode;

		// Video / Parental-Lock
		bool is_video_started;

		CRemoteControl();
		void zapTo_ChannelID(const t_channel_id channel_id, const std::string &channame, int channum, const bool start_video = true);
		/* Whether the zap sent last is still pending: until its answer
		   comes, or for 2 s at most, zapTo_ChannelID only notes the channel
		   asked for and sends nothing. */
		bool zapPending() const;
		/* Whether the picture of the channel zapit stands on may be shown:
		   it is the channel shown here and not held back for the PIN. While
		   a zap is under way, the two can stand on different channels. */
		bool shows(const t_channel_id channel_id) const
		{
			return is_video_started && (channel_id == current_channel_id || channel_id == current_sub_channel_id);
		}
		/* What an EVT_PROGRAMLOCKSTATUS carries: the status and the mark of
		   the zap it belongs to. */
		neutrino_msg_data_t lockStatusData(const int status) const { return ((neutrino_msg_data_t) zap_mark << 16) | status; }
		/* The status in the data of an EVT_PROGRAMLOCKSTATUS, -1 where the
		   channel was changed since it was sent: it is about the one before. */
		int lockStatusOf(const neutrino_msg_data_t data) const { return (data >> 16) == zap_mark ? (int) (data & 0xFFFF) : -1; }
		void startvideo();
		void stopvideo();
		void queryAPIDs();
		void setAPID(uint32_t APID);
		/* Names the audio tracks. choose: and picks one, by the preferred
		   languages. Only for tracks just read: a name replaces the code of
		   the language. */
		void processAPIDnames(const bool choose = true);
		const std::string &setSubChannel(const int numSub, const bool force_zap = false);
		const std::string &subChannelUp(void);
		const std::string &subChannelDown(void);

		void radioMode();
		void tvMode();

		int handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data);
		/* the number the EPG of the live channel goes by */
		t_channel_id currentEpgID() const;
		/* whether a number of sectionsd's, which has 48 bits, stands for the
		   live channel or the subservice that plays */
		bool isLiveService(const t_channel_id service) const
		{
			const t_channel_id mask = 0xFFFFFFFFFFFFULL;
			return service == (current_channel_id & mask) ||
			       (current_sub_channel_id != 0 && service == (current_sub_channel_id & mask));
		}
		inline const std::string &getCurrentChannelName(void) const { return current_channel_name; }
		inline const int &getCurrentChannelNumber(void) const { return current_channel_num; }
};

#endif
