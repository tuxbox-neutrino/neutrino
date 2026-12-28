/*
 * types used for clientlib <-> zapit communication - d-box2 linux project
 *
 * (C) 2002 by thegoodguy <thegoodguy@berlios.de>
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

#ifndef __msgtypes_h__
#define __msgtypes_h__


#include <time.h>

#include <connection/basicmessage.h>
#include "zapitclient.h"


#define ZAPIT_UDS_NAME "/tmp/zapit.sock"
#define RESPONSE_GET_BOUQUETS_END_MARKER 0xFFFFFFFF
#define SATNAMES_END_MARKER 0xFFFFFFFF


class CZapitMessages
{
 public:
	static const char ACTVERSION = 7;

	enum commands
		{
			CMD_SHUTDOWN		           =  1,

			CMD_REGISTEREVENTS                 =  2,
			CMD_UNREGISTEREVENTS               =  3,

			CMD_ZAPTO                          =  4,
			CMD_ZAPTO_CHANNELNR                =  5,
			CMD_ZAPTO_SERVICEID                =  6,
			CMD_ZAPTO_SUBSERVICEID             =  7,
			CMD_ZAPTO_SERVICEID_NOWAIT         =  8,
			CMD_ZAPTO_SUBSERVICEID_NOWAIT      =  9,

			CMD_STOP_VIDEO                     = 10,		// not supported yet
			CMD_SET_MODE                       = 11,
			CMD_GET_MODE                       = 12,
			CMD_GET_LAST_CHANNEL               = 13,
			CMD_GET_APID_VPID                  = 14,		// not supported yet
			CMD_GET_VTXT_PID                   = 15,		// not supported yet
			CMD_GET_NVOD_CHANNELS              = 16,		// not supported yet
			CMD_REINIT_CHANNELS                = 17,
			CMD_GET_CHANNELS                   = 18,
			CMD_GET_BOUQUETS                   = 19,
			CMD_GET_BOUQUET_CHANNELS           = 20,
			CMD_GET_CA_INFO                    = 21,		// not supported yet
			CMD_GET_CURRENT_SERVICEID          = 22,
			CMD_GET_CURRENT_SERVICEINFO        = 23,
			CMD_GET_DELIVERY_SYSTEM            = 24,
			CMD_GET_CURRENT_SATELLITE_POSITION = 25,
			CMD_GET_CURRENT_TP                 = 26,

			CMD_SCANSTART                      = 27,
			CMD_SCAN_TP                        = 28,
			CMD_SCANREADY                      = 29,
			CMD_SCANGETSATLIST                 = 30,
			CMD_SCANSETSCANSATLIST             = 31,
			CMD_SCANSETSCANMOTORPOSLIST        = 32,
			CMD_SCANSETDISEQCTYPE              = 33,
			CMD_SCANSETDISEQCREPEAT            = 34,
			CMD_SCANSETBOUQUETMODE             = 35,

			CMD_BQ_ADD_BOUQUET                 = 36,
			CMD_BQ_MOVE_BOUQUET                = 37,
			CMD_BQ_MOVE_CHANNEL                = 38,
			CMD_BQ_DELETE_BOUQUET              = 39,
			CMD_BQ_RENAME_BOUQUET              = 40,
			CMD_BQ_EXISTS_BOUQUET              = 41,
			CMD_BQ_SET_LOCKSTATE               = 42,
			CMD_BQ_SET_HIDDENSTATE             = 43,
			CMD_BQ_ADD_CHANNEL_TO_BOUQUET      = 44,
			CMD_BQ_EXISTS_CHANNEL_IN_BOUQUET   = 45,
			CMD_BQ_REMOVE_CHANNEL_FROM_BOUQUET = 46,
			CMD_BQ_RENUM_CHANNELLIST           = 47,
			CMD_BQ_RESTORE                     = 48,
			/* unused:			CMD_BQ_COMMIT_CHANGE               = 49, */
			CMD_BQ_SAVE_BOUQUETS               = 50,

			CMD_SET_RECORD_MODE                = 51,
			CMD_GET_RECORD_MODE                = 52,
			CMD_SB_START_PLAYBACK              = 53,
			CMD_SB_STOP_PLAYBACK               = 54,
			CMD_SB_GET_PLAYBACK_ACTIVE         = 55,
			CMD_SET_DISPLAY_FORMAT             = 56,
			CMD_SET_AUDIO_MODE                 = 57,
			CMD_READY                          = 58,
			CMD_GETPIDS                        = 59,
			CMD_SETSUBSERVICES                 = 60,
			CMD_SET_AUDIOCHAN                  = 61,
			CMD_MUTE                           = 62,
			CMD_SET_VOLUME                     = 63,
			CMD_SET_STANDBY                    = 64,
			CMD_SET_VIDEO_SYSTEM               = 65,
			CMD_SET_NTSC                       = 66,

			CMD_NVOD_SUBSERVICE_NUM            = 67,
			CMD_SEND_MOTOR_COMMAND             = 68,

			CMD_GET_CHANNEL_NAME               = 69,
			CMD_IS_TV_CHANNEL                  = 70,

			CMD_GET_FE_SIGNAL                  = 71,

			CMD_SET_AE_IEC_ON                  = 73,
			CMD_SET_AE_IEC_OFF                 = 74,
			CMD_GET_AE_IEC_STATE               = 75,
			CMD_SET_AE_PLAYBACK_SPTS           = 76,
			CMD_SET_AE_PLAYBACK_PES            = 77,
			CMD_GET_AE_PLAYBACK_STATE          = 78,

			CMD_SCANSETTYPE                    = 79,
			CMD_RELOAD_CURRENTSERVICES	   = 80,

			CMD_TUNE_TP                        = 91,
			CMD_SB_LOCK_PLAYBACK		   = 92,
			CMD_SB_UNLOCK_PLAYBACK		   = 93,
			CMD_GET_BOUQUET_NCHANNELS          = 94,
			CMD_SET_EVENT_MODE                 = 95,
			CMD_REZAP		  	   = 96,
			CMD_GETCONFIG		  	   = 97,
			CMD_SETCONFIG		  	   = 98,
			CMD_SCANSTOP			   = 99,
			CMD_GET_VOLUME			   = 104,
			CMD_GET_AUDIO_MODE		   = 105,
			CMD_GET_MUTE_STATUS		   = 106,
			CMD_GET_OSD_RES			   = 107,
			CMD_SET_OSD_RES			   = 108,
			CMD_GET_ASPECTRATIO		   = 109,
			CMD_SET_ASPECTRATIO		   = 110,
			CMD_GET_MODE43			   = 111,
			CMD_SET_MODE43			   = 112,
			CMD_GET_VIDEO_FORMAT	   = 113,
			CMD_STOP_PIP			   = 114,
			CMD_ZAPTO_EPG			   = 115,
			CMD_LOCKRC				   = 116,
			CMD_STREAM_HOLD			   = 117,
			CMD_STREAM_PROBE		   = 118,
			CMD_STREAM_YIELD		   = 119,
			CMD_STREAM_SWITCH		   = 120,
			CMD_SB_SHOW_PICTURE		   = 121
		};

	struct commandBoolean
	{
		bool truefalse;
		commandBoolean():truefalse(false){}
	};

	struct commandInt
	{
		int val;
		commandInt():val(0){}
	};

	struct commandVolume
	{
		unsigned int left;
		unsigned int right;
		commandVolume():left(0),right(0){}
	};

	struct commandSetRecordMode
	{
		bool activate;
		commandSetRecordMode():activate(false){}
	};

	struct commandZapto
	{
		unsigned int bouquet;
		unsigned int channel;
		commandZapto():bouquet(0),channel(0){}
	};

	struct commandZaptoChannelNr
	{
		unsigned int channel;
		commandZaptoChannelNr():channel(0){}
	};

	struct commandZaptoServiceID
	{
		t_channel_id channel_id;
		bool record;
		bool pip;
		int pip_dev;
		bool epg;
		bool own_only;   // a recording takes no tuner of another box for it
		bool show;       // the picture held back for the PIN ends with the zap
		commandZaptoServiceID():channel_id(0), record(false), pip(false), pip_dev(0), epg(false), own_only(false), show(false){}
	};
	struct commandShowPicture
	{
		t_channel_id channel_id;
		t_channel_id sub_channel_id;
		commandShowPicture():channel_id(0), sub_channel_id(0){}
	};
	struct commandZaptoEpg
	{
		t_channel_id channel_id;
		bool standby;
		commandZaptoEpg():channel_id(0),standby(false){}
	};

	struct commandSetAudioChannel
	{
		unsigned int channel;
		commandSetAudioChannel():channel(0){}
	};

	struct commandGetBouquets
	{
		bool emptyBouquetsToo;
		CZapitClient::channelsMode mode;
		commandGetBouquets():emptyBouquetsToo(0){}
	};

	struct commandSetMode
	{
		CZapitClient::channelsMode mode;
	};

	struct commandGetBouquetChannels
	{
		unsigned int               bouquet;
		CZapitClient::channelsMode mode;
	};

	struct commandGetChannels
	{
		CZapitClient::channelsMode  mode;
		CZapitClient::channelsOrder order;
	};

	struct commandExistsChannelInBouquet
	{
		unsigned int bouquet;
		t_channel_id channel_id;
		commandExistsChannelInBouquet():bouquet(0),channel_id(0){}
	};


	struct commandAddChannelToBouquet
	{
		unsigned int bouquet;
		t_channel_id channel_id;
		commandAddChannelToBouquet():bouquet(0),channel_id(0){}
	};

	struct commandRemoveChannelFromBouquet
	{
		unsigned int bouquet;
		t_channel_id channel_id;
		commandRemoveChannelFromBouquet():bouquet(0),channel_id(0){}
	};

	struct commandDeleteBouquet
	{
		unsigned int bouquet;
		commandDeleteBouquet():bouquet(0){}
	};

	struct commandRenameBouquet
	{
		unsigned int bouquet;
		commandRenameBouquet():bouquet(0){}
	};

	struct commandMoveBouquet
	{
		unsigned int bouquet;
		unsigned int newPos;
		commandMoveBouquet():bouquet(0),newPos(0){}
	};

	struct commandStartScan
	{
		unsigned int satelliteMask;
		commandStartScan():satelliteMask(0){}
	};

	struct commandBouquetState
	{
		unsigned int bouquet;
		bool	     state;
		commandBouquetState():bouquet(0),state(false){}
	};

	struct commandMoveChannel
	{
		unsigned int               bouquet;
		unsigned int               oldPos;
		unsigned int               newPos;
		CZapitClient::channelsMode mode;
		commandMoveChannel():bouquet(0),oldPos(0),newPos(0){}
	};




	struct responseGeneralTrueFalse
	{
		bool status;
		responseGeneralTrueFalse():status(false){}
	};

	struct responseGeneralInteger
	{
		int number;
		responseGeneralInteger():number(0){}
	};

	struct responseGetChannelName
	{
		char name[CHANNEL_NAME_SIZE];
	};

	struct responseGetRecordModeState
	{
		bool activated;
		responseGetRecordModeState():activated(false){}
	};

	struct responseGetMode
	{
		CZapitClient::channelsMode  mode;
	};

	struct responseGetPlaybackState
	{
		bool activated;
		responseGetPlaybackState():activated(false){}
	};

	struct responseGetCurrentServiceID
	{
		t_channel_id channel_id;
		responseGetCurrentServiceID():channel_id(0){}
	};

	/* The clock a stream hold's deadline is on: CLOCK_MONOTONIC in
	   milliseconds, read the same way by the client and by zapit, which
	   run in one process. */
	static int64_t streamHoldClockMs()
	{
		struct timespec ts;
		if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
			return 0;
		return (int64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	}

	/* A stream asks for a frontend until deadline_ms on that clock; a
	   recording asks for the streams in its way to end with the same
	   request (CMD_STREAM_YIELD), and the GUI asks for the picture to be
	   switched for a stream (CMD_STREAM_SWITCH). With ask_switch a refused
	   hold or probe says whether switching the picture would free a
	   frontend. no_ca: the box does not descramble the stream (an e2 stream
	   with streaming_decryptmode off), so it does not need the CI module.
	   no_pids: the stream needs no PIDs of the channel, only a frontend on
	   its transponder, so the hold does not depend on the channel's PAT and
	   PMT; such a stream is not descrambled either. own_only: the recording
	   takes no tuner of another box, so none is a reason to keep a stream. */
	struct commandStreamHold
	{
		t_channel_id channel_id;
		int64_t      deadline_ms;
		int32_t      ask_switch;
		int32_t      no_ca;
		int32_t      no_pids;
		int32_t      own_only;
		commandStreamHold() : channel_id(0), deadline_ms(0), ask_switch(0), no_ca(0), no_pids(0), own_only(0) {}
	};

	struct responseZapComplete
	{
		unsigned int zapStatus;
		responseZapComplete():zapStatus(0){}
	};

	struct responseCmd
	{
		unsigned char cmd;
		responseCmd():cmd(0){}
	};

	struct responseIsScanReady
	{
		bool scanReady;
		unsigned int satellite;
		unsigned int processed_transponder;
		unsigned int transponder;
		unsigned int services;
		responseIsScanReady():scanReady(false),satellite(0),processed_transponder(0),transponder(0),services(0){}
	};

	struct responseDeliverySystem
	{
		delivery_system_t system;
	};

	struct commandMotor
	{
		uint8_t cmdtype;
		uint8_t cmd;
		uint8_t address;
		uint8_t num_parameters;
		uint8_t param1;
		uint8_t param2;
		commandMotor():cmdtype(0),cmd(0),address(0),num_parameters(0),param1(0),param2(0){}
	};


};


#endif /* __msgtypes_h__ */
