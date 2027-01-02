/*
 * $Id: channel.h,v 1.26 2003/10/14 12:48:57 thegoodguy Exp $
 *
 * (C) 2002 Steffen Hehn <mcclean@berlios.de>
 * (C) 2002-2003 Andreas Oberritter <obi@tuxbox.org>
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

#ifndef __zapit_channel_h__
#define __zapit_channel_h__

/* system */
#include <string>
#include <inttypes.h>
#include <cstdlib>
#include <xmltree/xmlinterface.h>
#include <sectionsdclient/sectionsdclient.h>
#include <set>

/* zapit */
#include "types.h"
//#include <audio_hal.h>

#define DEFAULT_CH_LOCKED   false
#define DEFAULT_CH_UNAME    ""

typedef struct audio_map_set {
        unsigned short apid;
        int mode;
        unsigned int volume;
        int subpid;
	int ttxpid;
	int ttxpage;
} audio_map_set_t;

/* subtitling support */
class CZapitAbsSub
{
 public:
	virtual ~CZapitAbsSub() = default;
    unsigned short pId;
    std::string ISO639_language_code;
    enum ZapitSubtitleType {
        TTX,
        DVB,
        SUB
    };
    ZapitSubtitleType thisSubType;
};

class CZapitDVBSub:public CZapitAbsSub {
	public:
		unsigned short subtitling_type;
		/*
		 * possible values:
		 * 0x01 EBU Teletex subtitles
		 * 0x10 DVB subtitles (normal) with no monitor aspect ratio criticality
		 * 0x11 DVB subtitles (normal) for display on 4:3 aspect ratio monitor
		 * 0x12 DVB subtitles (normal) for display on 16:9 aspect ratio monitor
		 * 0x13 DVB subtitles (normal) for display on 2.21:1 aspect ratio monitor
		 * 0x20 DVB subtitles (for the hard of hearing) with no monitor aspect ratio criticality
		 * 0x21 DVB subtitles (for the hard of hearing) for display on 4:3 aspect ratio monitor
		 * 0x22 DVB subtitles (for the hard of hearing) for display on 16:9 aspect ratio monitor
		 * 0x23 DVB subtitles (for the hard of hearing) for display on 2.21:1 aspect ratio monitor
		 */
		unsigned int composition_page_id;
		unsigned int ancillary_page_id;

		CZapitDVBSub(){thisSubType=DVB;};
};

class CZapitTTXSub:public CZapitAbsSub
{
public:
    unsigned short teletext_magazine_number;
    unsigned short teletext_page_number; // <- the actual important stuff here
    bool hearingImpaired;

    CZapitTTXSub(){thisSubType=TTX;};
};

class CZapitAudioChannel
{
	public:
		unsigned short		pid;
		std::string		description;
		unsigned char		componentTag;

	enum ZapitAudioChannelType {
		MPEG = 1,
		AC3 = 0,
		AAC = 8,
		AACPLUS = 9,
		DTS = 2,
		LPCM = 6,
		DTSHD = 0x10,
		EAC3 = 0x22,
		UNKNOWN
	};
	ZapitAudioChannelType audioChannelType;
};

class CChannelList;

typedef std::set<int> casys_map_t;
typedef std::set<int> casys_pids_t;
typedef casys_map_t::iterator casys_map_iterator_t;
typedef casys_pids_t::iterator casys_pids_iterator_t;

/* pname borrows the name buffer of the bouquet the channel sits in, so a copy
 * of the channel must not carry it. Held in a base of its own because the
 * member is public and read on live channels all over the tree, which a copy
 * with no name still has to compile against. */
class CZapitChannelProvider
{
	public:
		char *				pname;

		CZapitChannelProvider() : pname(NULL) {}
		CZapitChannelProvider(const CZapitChannelProvider &) : pname(NULL) {}
		CZapitChannelProvider & operator=(const CZapitChannelProvider &) { pname = NULL; return *this; }
};

class CZapitChannel : public CZapitChannelProvider
{
	private:
		/* channel name */
		std::string name;
		/* scripts for webtv/webradio livestreams */
		std::string script;
		/* TODO : Enable different unames in different bouquets ( generated bouquetID ? ) */
		std::string uname;
		/* EPG Name/ID mapping */
		std::string epgmapper;
		t_channel_id epg_id;
		/* Whether epg_id points to a channel that holds the events for this
		   one as well (shareEPG), and what it was before. */
		bool epg_shared;
		t_channel_id epg_id_unshared;

		/* WebTV/WebRadio */
		std::string url;
		std::string desc;
		std::string altlogo;

		/* The channel deletes the subtitle, audio and PMT allocations, so a
		 * copy must not take them over. Grouped into a member with its own
		 * copy operations, which keeps the ones the compiler writes for the
		 * channel correct whatever is added to the class later. A copy
		 * therefore carries every other member - the metadata, the pids,
		 * the flags and the CA containers - but none of these allocations. */
		struct owned_t
		{
			std::vector <CZapitAbsSub *> channelSubs;
			std::vector <CZapitAudioChannel *> audioChannels;
			unsigned char *			rawPmt;
			int				pmtLen;

			owned_t() : rawPmt(NULL), pmtLen(0) {}
			owned_t(const owned_t &) : rawPmt(NULL), pmtLen(0) {}
			/* Drops what the target held, so an assigned channel ends up
			 * in the same state a constructed copy does. */
			owned_t & operator=(const owned_t &other);
		};
		owned_t				owned;

		unsigned short			pcrPid;
		unsigned short			pmtPid;
#if ENABLE_AITSCAN
		unsigned short			aitPid;
#endif
		unsigned short			teletextPid;
		unsigned short			videoPid;
		unsigned short			audioPid;
		/*unsigned short			privatePid;*/

		/* set true when pids are set up, for the PMT pid the channel has */
		bool				pidsFlag;

		/* last selected audio channel */
		unsigned char			currentAudioChannel;

		/* chosen subtitle stream */
		unsigned char                   currentSub;

		/* read only properties, set by constructor */
		t_service_id			service_id;
		t_transport_stream_id		transport_stream_id;
		t_original_network_id		original_network_id;
		t_satellite_position		satellitePosition;

		/* read/write properties (write possibility needed by scan) */
		unsigned char			serviceType;

		/* the conditional access program map table of this channel */
		//CCaPmt * 			caPmt;
		uint8_t				pmt_version;

		/* from neutrino CChannel class */
		uint64_t			last_unlocked_EPGid;
		time_t				last_unlocked_time;

		std::string			ttx_language_code;

		uint8_t				record_demux;
#ifdef ENABLE_PIP
		uint8_t				pip_demux;
#endif
		uint8_t				stream_demux;

		void				Init();
		friend class CChannelList;

	public:
		typedef enum channel_flags {
			NEW		= 0x01,
			REMOVED		= 0x02,
			UPDATED		= 0x04,
			NOT_FOUND	= 0x08,
			PRESENT		= 0x05, // NEW + UPDATED
			NOT_PRESENT	= 0x0A, // REMOVED + NOT_FOUND
			FASTSCAN	= 0x10,
			ANY		= 0xFF
		} channel_flags_t;
		casys_map_t			camap;
		casys_pids_t			capids;

		unsigned int			bLockCount;
		bool				bLocked;
		bool				bUseCI;

		int				number;
		CChannelEvent			currentEvent,nextEvent;
		int				type;
		t_channel_id			channel_id;
		unsigned char			scrambled;
		bool				has_bouquet;
		uint8_t				polarization;
		int				flags;
		delivery_system_t		delsys;
		freq_id_t			freq;

		/* constructor, desctructor */
		CZapitChannel(const std::string & p_name, t_service_id p_sid, t_transport_stream_id p_tsid, t_original_network_id p_onid, unsigned char p_service_type, t_satellite_position p_satellite_position, freq_id_t freq, const std::string script_name="");
		CZapitChannel(const std::string & p_name, t_channel_id p_channel_id, unsigned char p_service_type, t_satellite_position p_satellite_position, freq_id_t p_freq, const std::string script_name="");
		CZapitChannel(const char *p_name, t_channel_id p_channel_id, const char *p_url, const char *p_desc, t_channel_id epgid = 0, const char* script_name=NULL, int MODE = 0 /*MODE_WEBTV*/);
		~CZapitChannel(void);

		/* get methods - read only variables */
		t_service_id		getServiceId(void)         	const { return service_id; }
		t_transport_stream_id	getTransportStreamId(void) 	const { return transport_stream_id; }
		t_original_network_id	getOriginalNetworkId(void) 	const { return original_network_id; }
		std::string		getScriptName(void)		const { return script; }
		inline void		setScriptName(const std::string &pscript) { script = pscript; }
		std::string		getEPGmap(void)		const { return epgmapper; }
		inline void		setEPGmap(const std::string &pepgmapper) { epgmapper = pepgmapper; }
		unsigned char        	getServiceType(bool real=false);
		bool			isUHD();
		bool			isHD();
		t_channel_id         	getChannelID(void)         	const { return channel_id; }
		transponder_id_t        getTransponderId(void)          const { return CREATE_TRANSPONDER_ID64(freq, satellitePosition,original_network_id,transport_stream_id); }
		freq_id_t		getFreqId()			const { return freq; }


		/* get methods - read and write variables */
		const std::string&	getName(void)			const { return (!uname.empty() ? uname : name); }
		const std::string&	getRealname(void)		const { return name; }
		const std::string&	getUrl(void)			const { return url; }
		const std::string&	getDesc(void)			const { return desc; }
		t_satellite_position	getSatellitePosition(void)	const { return satellitePosition; }
		unsigned char 		getAudioChannelCount(void)	{ return (unsigned char) owned.audioChannels.size(); }
		unsigned short		getPcrPid(void)			{ return pcrPid; }
		unsigned short		getPmtPid(void)			{ return pmtPid; }
#if ENABLE_AITSCAN
		unsigned short		getAitPid(void)			{ return aitPid; }
#endif
		unsigned short		getTeletextPid(void)		{ return teletextPid; }
		const char *		getTeletextLang(void)		{ return ttx_language_code.c_str(); }
		unsigned short		getVideoPid(void)		{ return videoPid; }
		/*unsigned short		getPrivatePid(void)		{ return privatePid; }*/
		unsigned short		getPreAudioPid(void)		{ return audioPid; }
		bool			getPidsFlag(void)		{ return pidsFlag; }
		//CCaPmt *		getCaPmt(void)			{ return caPmt; }
		unsigned char *		getRawPmt(int &len)		{ len = owned.pmtLen; return owned.rawPmt; };
		uint8_t			getPmtVersion(void)		{ return pmt_version; };

		CZapitAudioChannel * 	getAudioChannel(unsigned char index = 0xFF);
		unsigned short 		getAudioPid(unsigned char index = 0xFF);
		unsigned char  		getAudioChannelIndex(void)	{ return currentAudioChannel; }

		int addAudioChannel(const unsigned short pid, const CZapitAudioChannel::ZapitAudioChannelType audioChannelType, const std::string & description, const unsigned char componentTag);

		/* set methods */
		/* Radio with an advanced codec has a service type of its own, 0x0A. A
		   channel keeps it as radio, as the scan stores it: any type but
		   radio counts as television. */
		static unsigned char keptServiceType(const unsigned char type);
		void setServiceType(const unsigned char pserviceType);
		inline void setName(const std::string &pName)            { name = pName; }
		inline void setUserName(const std::string &pName)            { uname = pName; }
		void setAudioChannel(unsigned char pAudioChannel)	{ if (pAudioChannel < owned.audioChannels.size()) currentAudioChannel = pAudioChannel; }
		void setPcrPid(unsigned short pPcrPid)			{ pcrPid = pPcrPid; }
		/* The other pids came from the PMT the old pid named: until a PMT
		   is read again, or the caller sets the flag, they are not vouched for. */
		void setPmtPid(unsigned short pPmtPid)			{ if (pPmtPid != pmtPid) pidsFlag = false; pmtPid = pPmtPid; }
#if ENABLE_AITSCAN
		void setAitPid(unsigned short pAitPid)			{ aitPid = pAitPid; }
#endif
		void setTeletextPid(unsigned short pTeletextPid)	{ teletextPid = pTeletextPid; }
		void setTeletextLang(std::string lang)			{ ttx_language_code = lang; };
		void setVideoPid(unsigned short pVideoPid)		{ videoPid = pVideoPid; }
		void setAudioPid(unsigned short pAudioPid)		{ audioPid = pAudioPid; }
		/*void setPrivatePid(unsigned short pPrivatePid)		{ privatePid = pPrivatePid; }*/
		void setPidsFlag(void)					{ pidsFlag = true; }
		//void setCaPmt(CCaPmt *pCaPmt);
		void setPmtVersion(uint8_t version)			{ pmt_version = version; }
		void setRawPmt(unsigned char * pmt, int len = 0);
		/* cleanup methods */
		void resetPids(void);
		/* subtitling related methods */
		void addTTXSubtitle(const unsigned int pid, const std::string langCode, const unsigned char magazine_number, const unsigned char page_number, const bool impaired=false);

		void addDVBSubtitle(const unsigned int pid, const std::string langCode, const unsigned char subtitling_type, const unsigned short composition_page_id, const unsigned short ancillary_page_id);

		size_t getSubtitleCount() const { return owned.channelSubs.size(); };
		CZapitAbsSub* getChannelSub(int index = -1);
		int getChannelSubIndex(void);
		void setChannelSub(int subIdx);

		void dumpServiceXml(FILE * fd, const char * action = NULL);
		void dumpBouquetXml(FILE * fd, bool bUser);

		void setRecordDemux(uint8_t num) { record_demux = num; };
		int  getRecordDemux() { return record_demux; };

#ifdef ENABLE_PIP
		void setPipDemux(uint8_t num) { pip_demux = num; };
		int  getPipDemux() { return pip_demux; };
#endif

		void setStreamDemux(uint8_t num) { stream_demux = num; };
		int  getStreamDemux() { return stream_demux; };

		static t_channel_id makeChannelId(t_satellite_position sat, freq_id_t freq,
				t_transport_stream_id tsid, t_original_network_id onid, t_service_id sid)
		{
			return (((uint64_t)(sat+freq*4) << 48) | ((uint64_t) tsid << 32) | ((uint64_t)onid << 16) | (uint64_t)sid);
		};
		bool Locked() { return (bLocked || !!bLockCount); }
		t_channel_id getEpgID(void) const { return epg_id; }
		// what unshareEPG() goes back to: the channel itself, or the one it was mapped to
		t_channel_id getUnsharedEpgID(void) const { return epg_shared ? epg_id_unshared : epg_id; }
		void setEPGid(t_channel_id pEPGid) { epg_id = pEPGid; epg_shared = false; } //remap epg_id
		/* Points the channel to another one that holds the events of the
		   guide both carry. unshareEPG() takes that back, and only that: an
		   EPG ID set since stays. */
		void shareEPG(t_channel_id holder)
		{
			if (!epg_shared)
				epg_id_unshared = epg_id;
			epg_shared = true;
			epg_id = holder;
		}
		void unshareEPG()
		{
			if (epg_shared)
				epg_id = epg_id_unshared;
			epg_shared = false;
		}
		std::string	getAlternateLogo(void) const { return altlogo; }
		inline void	setAlternateLogo(const std::string &pLogo) { altlogo = pLogo; }
};

struct CmpChannelBySat
{
	static bool comparetolower(const char a, const char b)
	{
		return tolower(a) < tolower(b);
	};

	bool operator() (const CZapitChannel * const c1, const CZapitChannel * const c2)
	{
		if(c1->getSatellitePosition() == c2->getSatellitePosition())
			return std::lexicographical_compare(c1->getName().begin(), c1->getName().end(), c2->getName().begin(), c2->getName().end(), comparetolower);
		else
			return c1->getSatellitePosition() < c2->getSatellitePosition();
		;
	};
};

struct CmpChannelByFreq
{
	static bool comparetolower(const char a, const char b)
	{
		return tolower(a) < tolower(b);
	};

	bool operator() (const CZapitChannel * const c1, const CZapitChannel * const c2)
	{
		if((c1->getTransponderId() == c2->getTransponderId()) && ((uint64_t)c1->getFreqId() <<32 | c1->polarization <<16 | c1->getSatellitePosition()) == ((uint64_t)c2->getFreqId()<<32 | c2->polarization <<16| c2->getSatellitePosition()))
			return std::lexicographical_compare(c1->getName().begin(), c1->getName().end(), c2->getName().begin(), c2->getName().end(), comparetolower);
		else
			return ((int64_t)c1->getSatellitePosition() <<32 | c1->getFreqId()<<16 | c1->polarization ) < ((int64_t)c2->getSatellitePosition() << 32 | c2->getFreqId()<<16 | c2->polarization);		;
		;
	};
};

struct CmpChannelByChName
{
	static bool comparetolower(const char a, const char b)
	{
		return tolower(a) < tolower(b);
	};

	bool operator() (const CZapitChannel * const c1, const CZapitChannel * const c2)
	{
		return std::lexicographical_compare(c1->getName().begin(), c1->getName().end(), c2->getName().begin(), c2->getName().end(), comparetolower);
	};
};

struct CmpChannelByChNum
{
	bool operator() (const CZapitChannel * const c1, const CZapitChannel * const c2)
	{
		return c1->number < c2->number;
		;
	};
};


#endif /* __zapit_channel_h__ */
