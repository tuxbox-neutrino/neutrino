/*
 * $Id: zapit.h,v 1.68 2004/10/27 16:08:40 lucgas Exp $
 */

#ifndef __zapit_h__
#define __zapit_h__

#include <atomic>

#include <OpenThreads/Thread>
#include <OpenThreads/ReentrantMutex>
#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>
#include <configfile.h>
#include <eventserver.h>
#include <connection/basicserver.h>
#include <xmltree/xmlinterface.h>
#include <ca_hal.h>

#include <zapit/client/zapitclient.h>

#include "channel.h"
#include "bouquets.h"
#include "femanager.h"
#include "streamadmission.h"
#include "fastscan.h"
#if ENABLE_AITSCAN
#include "scanait.h"
#endif

#define PAL	0
#define NTSC	1
#define AUDIO_CONFIG_FILE	ZAPITDIR "/audio.conf"
#define VOLUME_CONFIG_FILE	ZAPITDIR "/volume.conf"

typedef std::map<t_channel_id, audio_map_set_t> audio_map_t;
typedef audio_map_t::iterator audio_map_iterator_t;
typedef std::map<transponder_id_t, time_t> sdt_tp_map_t;

typedef std::pair<int, int> pid_pair_t;
typedef std::pair<t_channel_id, pid_pair_t> volume_pair_t;
typedef std::multimap<t_channel_id, pid_pair_t> volume_map_t;
typedef volume_map_t::iterator volume_map_iterator_t;
typedef std::pair<volume_map_iterator_t,volume_map_iterator_t> volume_map_range_t;

/* complete zapit start thread-parameters in a struct */
typedef struct ZAPIT_start_arg
{
	t_channel_id startchanneltv_id;
	t_channel_id startchannelradio_id;
	int uselastchannel;
	int video_mode;
	uint32_t osd_resolution;
	int volume;
	int ci_clock[4];
	int ci_op[4];
#if BOXMODEL_VUPLUS_ALL
	int ci_delay;
	int ci_rpr[4];
#endif
	std::list<std::string> *webtv_xml;
	std::list<std::string> *webradio_xml;
} Z_start_arg;

enum {
	MODE_WEBTV = 0,
	MODE_WEBRADIO
};

typedef struct Zapit_config {
	int writeChannelsNames;
	int saveLastChannel;
	int rezapTimeout;
	int scanPids;
	int scanSDT;
	int cam_ci;
	/* FE common */
	int feTimeout;
	int feRetries;
	int noSameFE;
	int gotoXXLaDirection;
	int gotoXXLoDirection;
	double gotoXXLatitude;
	double gotoXXLongitude;
	int repeatUsals;
	/* FE specific */
	int highVoltage;
	int motorRotationSpeed;
} t_zapit_config;


class CZapitSdtMonitor : public OpenThreads::Thread
{
	private:
		std::atomic<bool> started;
		std::atomic<bool> sdt_wakeup;

		sdt_tp_map_t sdt_tp;

		void run();

	public:
		CZapitSdtMonitor();
		~CZapitSdtMonitor();
		bool Start();
		bool Stop();
		void Wakeup();
};

/* Why a zap failed, where a tuner of another box is the reason: its frontend
   is gone from this box or cannot be opened, that box does not answer, the tune
   got no signal, or it did and the channel did not come in. */
struct NetworkFailure
{
	enum Why { None, NoDevice, Unreachable, NoSignal, NoChannel } why;
	std::string box; // the name of that box, "" where it is not known

	NetworkFailure() : why(None) {}
	// There was nothing to tune with, which may come back.
	bool noTuner() const { return why == NoDevice || why == Unreachable; }
};

class CZapit : public OpenThreads::Thread
{
	private:
		enum {
			TV_MODE = 0x01,
			RADIO_MODE = 0x02,
			RECORD_MODE = 0x04
		};

		OpenThreads::ReentrantMutex	mutex;
		OpenThreads::Mutex zapit_mutex;
		bool started;
		/* LoadSettings() ran at least once -- the gate SaveSettings()
		 * checks, because 'started' is already false again during the
		 * thread's own teardown save */
		bool settings_loaded;
		bool event_mode;
		bool firstzap;
		bool playing;
		bool list_changed;

		int audio_mode;
		int def_audio_mode;
		int mosd;
		int aspectratio;
		int mode43;
#if 0
		unsigned int volume_left;
		unsigned int volume_right;
#endif
		int current_volume;
		int volume_percent;

		std::list<std::string> *webtv_xml;
		std::list<std::string> *webradio_xml;

		int currentMode;
		/* The three below change together, on zapit's thread and on the one
		   of the program. */
		OpenThreads::Mutex hold_mutex;
		std::atomic<bool> playbackStopForced;
		/* Set where playbackStopForced is for a player or for standby, and not
		   where it is for a channel that is locked. */
		std::atomic<bool> decoders_lent;
		/* Set where it is for a picture held back for the PIN, which the end
		   of a player or of standby does not show. */
		std::atomic<bool> picture_held;
		//diseqc_t diseqcType;

		//int video_mode;
		//Zapit_config config;
		//CConfigFile configfile;
		CEventServer *eventServer;
		CBasicServer zapit_server;

		CZapitChannel * current_channel;
		t_channel_id live_channel_id;
		/* While the live channel is lent to the EPG scan, whose zaps in
		   standby make its own channels the live one: the channel the box
		   returns to, and which is stored as the last one. Under
		   live_lent_mutex. */
		bool live_lent;
		t_channel_id live_home;
		OpenThreads::Mutex live_lent_mutex;
#ifdef ENABLE_PIP
		t_channel_id pip_channel_id[3];
#endif
		t_channel_id lock_channel_id;
		t_channel_id last_channel_id;
		/* scan params */
		TP_params TP;
		fast_scan_type_t scant;

		CFrontend * live_fe;
		/* The frontend the picture runs from, NULL while there is none:
		   live_fe stays what it was when the picture ends. Only for whether
		   a network tuner is used, see giveNetworkBack(), and whose it is.
		   The program's thread clears it as well. */
		std::atomic<CFrontend *> picture_fe;
		// The zap that set picture_fe has come through, see PictureOver().
		std::atomic<bool> picture_in;
		// The frontend the signal test tuned last, NULL once that has ended.
		CFrontend * test_fe;
		/* The frontends the last channel scan or signal test took from the
		   streams (TakeForScan), which get none of them for as long as it
		   runs. On this thread only. */
		std::vector<CFrontend *> scan_fes;
		/* PiPs being started, from before they look for a frontend until
		   pip_fe names it. */
		std::atomic<int> pip_starts;
		int64_t network_checked_ms;
#ifdef ENABLE_PIP
		CFrontend * pip_fe[3];
#endif

		/* The EPG scan's last zap: the channel, the frontend it tuned and
		   that frontend's tune count right after, under epg_tune_mutex. */
		t_channel_id epg_tune_channel;
		CFrontend * epg_tune_fe;
		unsigned epg_tune_count;
		OpenThreads::Mutex epg_tune_mutex;

		// Of the last zap: its channel and what GetNetworkFailure() tells of it.
		t_channel_id net_failure_channel;
		NetworkFailure net_failure;
		OpenThreads::Mutex net_failure_mutex;
		// Whether the last zap is to be made again, and when that was looked at.
		fenetwork::ZapAgain zap_again;
		int64_t tuner_asked_ms;
		/* A zap found no frontend: the live channel is still the one before
		   it, while the program goes on with the one it asked for, until
		   ZapTo() makes its next zap. */
		std::atomic<bool> zap_refused;

		audio_map_t audio_map;
		volume_map_t vol_map;
		OpenThreads::Mutex vol_map_mutex;
		int volume_percent_ac3;
		int volume_percent_pcm;
		//bool current_is_nvod;
		//bool standby;
		t_channel_id  lastChannelRadio;
		t_channel_id  lastChannelTV;
		int abort_zapit;
		/* The box is in standby, set by the program whether zapit sleeps
		   or not: nothing is shown, and a stream's admission keeps no
		   frontend for the picture. */
		std::atomic<bool> box_standby;
		// The program stops: see RequestStop.
		std::atomic<bool> stopping;
		/* Set by Stop(): the program stops while another thread may still
		   be in the GUI, so what the GUI shares with zapit is not freed. */
		std::atomic<bool> beside_gui;
		int pmt_update_fd;
#if ENABLE_AITSCAN
		CAit *ait;
#endif
		//void LoadAudioMap();
		void SaveAudioMap();
		void SaveVolumeMap();
		t_channel_id HomeChannelID();
		void SaveSettings(bool write_conf);
		//void SaveChannelPids(CZapitChannel* channel);
		void RestoreChannelPids(CZapitChannel* channel);
		//void ConfigFrontend();

		/* Gives the tuners of other boxes back that nothing here uses any
		   more, and follows those that go or come with satipclient. For
		   zapit's loop: what tunes on another thread, a channel scan and a
		   PiP of the quad PiP setup, counts as a use of them all from its
		   start. */
		void giveNetworkBack();
		// Nothing is noted for a tuner of the box itself.
		void noteNetworkFailure(t_channel_id channel_id, NetworkFailure::Why why, CFrontend * fe);
		/* The picture stands still, as the client of the network tuner fe it
		   came in over has ended. What was asked for last is made again: the
		   zap of that picture, or one that failed since and left it on. */
		void pictureLost(CFrontend * fe);
		/* Tells the program that the last zap, which a box that did not answer
		   failed, would find a tuner now, where nothing is shown since. For
		   zapit's loop. */
		void tellTunerBack();

		bool TuneChannel(CFrontend *frontend, CZapitChannel * channel, bool &transponder_change, bool send_event = true);
		/* With stop, reading the PMT is not begun once it is set. */
		bool ParsePatPmt(CZapitChannel * channel, const std::atomic<bool> *stop = NULL);

		bool send_data_count(int connfd, int data_count);
		void sendAPIDs(int connfd);
		void internalSendChannels(int connfd, ZapitChannelList* channels, const unsigned int first_channel_nr, bool nonames);
		void sendBouquets(int connfd, const bool emptyBouquetsToo, CZapitClient::channelsMode mode);
		void sendBouquetChannels(int connfd, const unsigned int bouquet, const CZapitClient::channelsMode mode, bool nonames);
		void sendChannels(int connfd, const CZapitClient::channelsMode mode, const CZapitClient::channelsOrder order);
		void SendConfig(int connfd);
		void SendCmdReady(int connfd);

		bool StartPlayBack(CZapitChannel *thisChannel);
		//bool StopPlayBack(bool send_pmt);
		void SendPMT(bool forupdate = false);
		void SetAudioStreamType(CZapitAudioChannel::ZapitAudioChannelType audioChannelType);

		void enterStandby();
		//void leaveStandby();
		unsigned int ZapTo(const unsigned int bouquet, const unsigned int pchannel);
		unsigned int ZapTo(t_channel_id channel_id, bool isSubService = false,
				   fenetwork::Among among = fenetwork::AllTuners, bool show = false);
		unsigned int ZapTo(const unsigned int pchannel);
		void PrepareScan();
		/* Ends the streams on the frontends a channel scan or the signal
		   test is about to tune, and on those that share their input, and
		   waits for that; on this thread, before the first tune. */
		class StreamRecallOps;
		bool TakeForScan(const std::vector<CFrontend *> &fes);

		/* The frontend for a zap to channel, NULL where there is none. A zap
		   of the viewer ends streams for it, as far as the setting
		   streaming_tv_priority goes. left_out becomes what
		   CFEManager::getFrontend tells there, else NULL. */
		class PictureTunerOps;
		CFrontend * TunerForZap(CZapitChannel * channel, bool forupdate, fenetwork::Among among,
					CFrontend * &left_out);
#ifdef ENABLE_PIP
		/* The same for a PiP. keep_live: the picture's frontend is taken
		   only where it need not be tuned to something else. */
		CFrontend * TunerForPip(CZapitChannel * channel, bool keep_live);
#endif

		/* Holds or probes a frontend for a stream (CMD_STREAM_HOLD,
		   CMD_STREAM_PROBE), on this thread. */
		class StreamHoldOps;
		void HoldForStream(int connfd, bool probe);
		/* Ends the stream holds a recording needs (CMD_STREAM_YIELD), on
		   this thread. */
		class StreamYieldOps;
		void YieldStreams(int connfd);
		/* Switches the picture for a stream that found no frontend
		   (CMD_STREAM_SWITCH), where the prediction of the hold holds again;
		   on this thread, which only the GUI asks. */
		class StreamSwitchOps;
		void SwitchForStream(int connfd);
		/* The frontends of every stream hold and of every PiP slot, which a
		   zap for a stream must leave alone. */
		void StreamKeep(std::vector<CFrontend *> &keep);
		/* Set while a zap for a stream runs: no PiP is stopped to find a
		   frontend for it. */
		bool zap_keeps_pip;
		/* What a stream's admission and a recording's yield read of the
		   picture and the PiPs; under the frontend manager's lock. */
		void StreamFacts(streamadmission::Facts &f);

		//CZapitSdtMonitor SdtMonitor;

		void run();
	protected:
		diseqc_t diseqcType;
		int video_mode;
		CConfigFile configfile;
		bool current_is_nvod;
		bool standby;
		Zapit_config config;
		CZapitSdtMonitor SdtMonitor;
		void LoadAudioMap();
		void LoadVolumeMap();
		void SaveChannelPids(CZapitChannel* channel);
		virtual void ConfigFrontend();
		bool StopPlayBack(bool send_pmt, bool blank = true);
		virtual void leaveStandby();

		static CZapit * zapit;
		CZapit();
	public:
		~CZapit();
		static CZapit * getInstance();
		void ClearVolumeMap();

		virtual void LoadSettings();
		virtual bool Start(Z_start_arg* ZapStart_arg);
		bool Stop();
		bool ParseCommand(CBasicMessage::Header &rmsg, int connfd);
		// among: the tuners to choose from (CFEManager::getFrontend)
		/* show: a picture held back for the PIN ends where zapit leaves its
		   channel. */
		bool ZapIt(const t_channel_id channel_id, bool for_update = false, bool startplayback = true,
			   fenetwork::Among among = fenetwork::AllTuners, bool show = false);
		void NoteLock(const bool sendpmt);
		void LetGoPicture();
		/* Whether a zap of the viewer to channel, which finds no tuner as
		   things are, would find one once streams have ended for it. For any
		   thread. */
		bool StreamsGiveWay(CZapitChannel * channel);
		/* Whether a stream keeps its tuner from a zap of the viewer, so that
		   the setting streaming_tv_priority matters: a matter of the build. */
		static bool StreamsKeepTuner();
		/* Whether the picture takes the tuner of any stream where it needs
		   one, as streaming_tv_priority may say. */
		static bool PictureOutranksStreams();
		/* Whether a stream that finds no tuner free may switch the picture
		   to its channel: by streaming_switch_picture, and never where the
		   picture outranks the streams. The two would take the channel from
		   each other. */
		static bool StreamsMaySwitchPicture();
		bool ZapForRecord(const t_channel_id channel_id, fenetwork::Among among);
		bool ZapForEpg(const t_channel_id channel_id, bool standby);
		bool ChangeAudioPid(uint8_t index);
		void SetRadioMode();
		void SetTVMode();
		void SetRecordMode(bool enable);
		int getMode();

		bool PrepareChannels();
		bool StartScan(int scan_mode);
		bool StartScanTP(TP_params * TPparams);
		bool StartFastScan(int scan_mode, int opid);

		void addChannelToBouquet(const unsigned int bouquet, const t_channel_id channel_id);
		void SetConfig(Zapit_config * Cfg);
		void GetConfig(Zapit_config &Cfg);
		// This setting alone, without a copy of all of them.
		bool NoSameFE() const { return config.noSameFE != 0; }
		/* the single place the built-in defaults live; LoadSettings() reads
		 * the file over the top of them, so both callers agree by construction */
		void SetConfigDefaults();
		/* rejects values no configuration could have meant; every input
		 * (file, GUI, socket) passes through it */
		void SanitiseConfig();

		virtual void SendEvent(const unsigned int eventID, const void* eventbody = NULL, const unsigned int eventbodysize = 0);

		audio_map_set_t * GetSavedPids(const t_channel_id channel_id);

		/* inlines */
		void Abort() { abort_zapit = 1; };
		/* No picture outlives the change: none is shown in standby, and a
		   zap follows the way out of it. */
		void SetBoxStandby(bool on)
		{
			if (box_standby.exchange(on) != on)
				picture_fe = NULL;
		}
		/* The program stops: a stream hold that is tuning ends without a
		   hold, a motor wait and a wait for a tuner end within a slice, the
		   sdt monitor gives up the tables it reads. Safe to call more than
		   once and from any thread. */
		void RequestStop();
		bool Recording() { return currentMode & RECORD_MODE; };
		int GetScanSDT() { return config.scanSDT; };
		void SetScanSDT(int _scanSDT) { config.scanSDT = _scanSDT; };
		bool scanPids() { return config.scanPids; };
		void scanPids(bool enable) { config.scanPids = enable; };

		void GetAudioMode(int &mode) { mode = audio_mode; }

		CZapitChannel * GetCurrentChannel();
		t_channel_id GetCurrentChannelID() { return live_channel_id; };
#ifdef ENABLE_PIP
		t_channel_id GetPipChannelID(int pip = 0) { return pip_channel_id[pip]; };
#endif
		t_channel_id GetLastTVChannel() { return lastChannelTV; }
		t_channel_id GetLastRADIOChannel() { return lastChannelRadio; }
		/* Before each zap of the EPG scan in standby, with the channel to
		   return to. */
		void LendLiveChannel(const t_channel_id home);
		bool LiveChannelLent();
		/* Ends a loan. zapit makes the scan's zaps later, on its own thread:
		   one that is still to come leaves the live channel alone then. */
		void SetCurrentChannelID(const t_channel_id channel_id);
		void SetLiveFrontend(CFrontend * fe)
		{
			if (fe) {
				live_fe = fe;
				picture_fe = NULL;
			}
		}
		CFrontend * GetLiveFrontend() { return live_fe; };
		/* Whether the picture comes in over fe: the last zap took it and got
		   its channel. False while that zap waits for a lock or the tables. */
		bool PictureOver(CFrontend * fe) { return fe && picture_fe == fe && picture_in; }
		// NULL without a picture, as after a zap that failed.
		CFrontend * GetPictureFrontend() { return picture_fe; };
		/* Whether a stream holds the live frontend on another transponder
		   than the live channel's, so that a zap to the live channel is
		   not the no-op it looks like. zapit's state is read without a
		   lock, as a hint; the channel is read under the channel lock,
		   which is not recursive: a caller must not hold it. */
		bool LiveDisplaced();
		/* Whether a zap to the channel shown already changes something: a
		   zap found no frontend, so that the program and zapit stand on
		   two channels, the last one to it failed over the network, or
		   the live channel is displaced. For the caller the same holds as
		   for LiveDisplaced(). */
		bool ZapAnew(t_channel_id channel_id);
		/* The frontend the EPG scan's last zap of channel_id tuned and its
		   tune count right after that tune. False when the last zap was of
		   another channel or failed. */
		bool GetEpgScanTune(t_channel_id channel_id, CFrontend * &fe, unsigned &count);
		/* Why the last zap failed, as far as a network tuner is the reason;
		   none when that zap was to another channel. */
		NetworkFailure GetNetworkFailure(t_channel_id channel_id);
#ifdef ENABLE_PIP
		CFrontend * GetPipFrontend(int pip = 0) { return pip_fe[pip]; };
		// Whether a PiP shows from fe; under the frontend manager's lock.
		bool PipShowsFrom(const CFrontend * fe) const
		{
			for (size_t i = 0; i < sizeof(pip_fe) / sizeof(pip_fe[0]); i++)
				if (pip_fe[i] == fe)
					return true;
			return false;
		}
#endif

		int GetPidVolume(t_channel_id channel_id, int pid, bool ac3 = false);
		void SetPidVolume(t_channel_id channel_id, int pid, int percent);
		void SetVolume(int vol);
		int GetVolume() { return current_volume; };
		int SetVolumePercent(int percent);
		void SetVolumePercent(int default_ac3, int default_pcm);
#ifdef ENABLE_PIP
		bool OpenPip(int pip = 0, int dnum = -1);
		bool StartPip(const t_channel_id channel_id, int pip = 0);
		bool StopPip(int pip = 0);
#endif
		void Lock() { mutex.lock(); }
		void Unlock() { mutex.unlock(); }
		void EnablePlayback(bool enable)
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex);
			playbackStopForced = !enable || picture_held;
			decoders_lent = !enable;
		}
		/* Whether a picture is held back for the PIN: of the live channel,
		   or of the one zapit still stands on after a zap without a tuner. */
		bool PictureHeld() { return picture_held; }
		void lockPlayBack(const bool sendpmt = true);
		void unlockPlayBack(const bool sendpmt = true);
		/* The channel whose playback comes back: where a player has the
		   decoders the one from before it, as PiP may have taken its tuner
		   since and changed the live one. */
		t_channel_id ReturnChannelID()
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex);
			return decoders_lent ? lock_channel_id : live_channel_id;
		}
		void ShowPicture(const t_channel_id channel_id, const t_channel_id sub_channel_id);
		void Rezap();
		std::list<std::string> *GetWebTVXML(void) { return webtv_xml; }
		std::list<std::string> *GetWebRadioXML(void) { return webradio_xml; }
		void SetWebTVXML(std::list<std::string> *xml) { webtv_xml = xml; }
		void SetWebRadioXML(std::list<std::string> *xml) { webradio_xml = xml; }
		/* Held around every change to the two lists above and around the copy
		   a reload of the channels takes of them on this thread: the program
		   changes them on its own loop (its screens, a reload of its settings,
		   a write over the web API) while a reload may be running here. */
		static OpenThreads::Mutex &webListsMutex();
		bool getUseChannelFilter();
		void setMoviePlayer(bool enable);
};
#endif /* __zapit_h__ */
