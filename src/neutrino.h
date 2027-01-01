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


#ifndef __neutrino__
#define __neutrino__

#include <neutrinoMessages.h>
#include "daemonc/remotecontrol.h"    /* st_rmsg      */
#include "gui/channellist.h"          /* CChannelList */
#include "gui/personalize.h"
#include "gui/user_menue.h"
#include <timerdclient/timerdtypes.h>
#include <sigc++/signal.h>
#include <OpenThreads/Mutex>
#include <atomic>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <coreapi/base/editgate.h>
#include <system/heldmessages.h>

#define ANNOUNCETIME (1 * 60)

/**************************************************************************************
*                                                                                     *
*          CNeutrinoApp -  main run-class                                             *
*                                                                                     *
**************************************************************************************/

class CFrameBuffer;
class CConfigFile;
class CScanSettings;

class CNeutrinoApp : public CMenuTarget, CChangeObserver, public sigc::trackable
{
public:
	/*
	 * Shutdown action requested from ExitRun(). The follow-up action
	 * (power off, reboot, ...) is primarily handed to the start script via an
	 * action file (see write_exit_action() in neutrino.cpp); the numeric value
	 * below is only kept as a legacy exit-code fallback for old start scripts.
	 */
	enum
	{
		EXIT_ERROR = -1,
		EXIT_NORMAL = 0,	// g_info.hw_caps->can_shutdown == 0
		EXIT_SHUTDOWN = 1,	// g_info.hw_caps->can_shutdown == 1
		EXIT_REBOOT = 2,
		EXIT_RESTART = 3
	};

	enum
	{
		RECORDING_OFF = 0,
		RECORDING_FILE = 1
	};

private:
	CFrameBuffer * frameBuffer;

	CMenuWidget			*mainMenu;
	CConfigFile			configfile;
	CScanSettings			scanSettings;
	CPersonalizeGui			personalize;
	int                             network_dhcp;
	int                             network_automatic_start;

	/* written by the main thread, read on other threads (web server,
	   stream server, API) */
	std::atomic<int>		mode;
	std::atomic<int>		lastMode;
	/* the list channelList points to, 1 radio, 0 TV, -1 before the
	   first one, for threads that must not touch the list objects */
	std::atomic<int>		activeList;
	/* the ids of both lists, 0 TV, 1 radio, as channelsInit() built
	   them and in their order, for threads that must not touch the list
	   objects */
	std::vector<t_channel_id>	listChannelIds[2];
	OpenThreads::Mutex		listChannelIdsMutex;
	bool 				init_cec_setting;
	int				lastChannelMode;
	struct timeval                  standby_pressed_at;

	time_t				neutrino_start_time;

	int				current_muted;

	bool                            lockStandbyCall;
	/* Set by the main loop right before it hands a message to handleMsg, and
	   taken back by handleMsg as it starts: a screen with a loop of its own
	   that passes a message on leaves it false. */
	bool                            top_level_msg;
	// A reload of the plugin list asked for while a screen was open.
	bool                            plugins_reload_pending;
	// A shift asked for over the wire while a screen was open.
	bool                            timeshift_pending;
	// What handleMsg holds back while a SystemMsgHold lives.
	CHeldMessages                   held_msgs;
	/* The hold of the channel list and the bouquet list on the gate between
	   the box's bouquet edits and the interfaces (coreapi::editgate): taken by
	   their menus before those read what they change, given back at the top
	   of the main loop, where no list is open any more, after what they marked
	   is saved there. */
	coreapi::editgate::BoxEdit      list_edits;
	// channelsInit found the gate held and could not create the favourites.
	bool                            favorites_missing;
	/* Holds kept until the channel daemon confirms, each with what is said
	   once it has, whose thread could not be started yet (startBoxSettles). */
	std::vector<std::pair<coreapi::editgate::BoxEdit *, unsigned> > unstarted_settles;
	/* Reloads of the channel lists asked for while a bouquet edit may be open,
	   run in order at the top of the main loop, each under a hold of its own;
	   a job answers whether it sent the channel daemon anything. */
	std::vector<std::function<bool()> > queued_reloads;
	bool saveMarkedListEdits();
	bool createFavoritesBouquet();
	void settleBoxEdit(coreapi::editgate::BoxEdit *edit, unsigned after = 0);
	void startBoxSettles();
	void finishBoxEdits();
	void runQueuedReloads();
	// Settings written over the wire while a string input was open.
	bool                            settings_apply_pending;
	bool				deferred_deepstandby;
	uint32_t			deferred_recheck_timer;
	uint32_t			pip_timer;
	void closeLockedPip();
	bool				webchannels_boot_check_done;
	uint32_t			webchannels_retry_timer;
	uint32_t			xmltv_delay_timer;
	time_t				xmltv_delay_deadline;
	time_t				xmltv_delay_due;
	time_t				xmltv_last_webtv_start;
	void xmltv_arm_timer(int sec);
	bool xmltv_drop_lost_timer(time_t now);
	void xmltv_webtv_started();
	bool 				pbBlinkChange;
	bool				channels_changed;
	bool				favorites_changed;
	bool				bouquets_changed;
	bool				channels_init;
	// The change of the lists kept for the open list views, 0 while none is.
	neutrino_msg_t			list_change;
	bool keepListChange(const neutrino_msg_t msg);
	// The remote control is to be locked once the open list views have closed.
	bool				rc_lock_waits;
	bool                            timer_wakeup;
	// A reload of the settings asked for while a string input was open.
	bool				reload_setup_pending;
	int tvsort[LIST_MODE_LAST];
	int radiosort[LIST_MODE_LAST];

	bool				channelList_allowed;
	bool				channelList_painted;
	int				first_mode_found;
	int				osd_resolution_tmp;
	bool				frameBufferInitialized;

	void SDT_ReloadChannels();
	void setupNetwork( bool force= false );
	void setupNFS();

	void tvMode( bool rezap = true );
	void radioMode( bool rezap = true );
	void AVInputMode( bool bOnOff );
	void standbyMode( bool bOnOff, bool fromDeepStandby = false );
	bool wakeOnto(const t_channel_id channel_id, bool tv);
	int switchPictureForStream(const t_channel_id channel_id);
	void cancelDeferredDeepStandby(void);
	void getAnnounceEpgName(CTimerd::RecordingInfo * eventinfo, std::string &name);

	void ExitRun(int can_shutdown = 0);
	void RealRun();
	void startAskedTimeshift();
	void InitZapper();
	void InitTimerdClient();
	void InitZapitClient();
	void InitSectiondClient();

	void migrateConfig(const char *fname);

	//menues
	void InitMenu();
 	void InitMenuMain();
	void InitMenuSettings();
	void InitMenuService();

	void SetupFrameBuffer();
	void CmdParser(int argc, char **argv);
	void Cleanup();
	void CheckFastScan(bool standby = false, bool reload = true);
	CNeutrinoApp();

public:
	CUserMenu usermenu;

	bool saveSetup(const char * fname);
	int loadSetup(const char * fname);
	void setScreenSettings();
	void upgradeSetup(const char * fname);
	void loadKeys(const char * fname = NULL);
	void saveKeys(const char * fname = NULL);
	void SetupTiming();
	void SetupFonts(int fmode = CNeutrinoFonts::FONTSETUP_ALL);
	void setupRecordingDevice(void);

	~CNeutrinoApp();
	CScanSettings& getScanSettings() {
		return scanSettings;
	};

	CChannelList			*TVchannelList;
	CChannelList			*RADIOchannelList;
	CChannelList			*channelList;

	static CNeutrinoApp* getInstance();
	/* A message for the screens from a thread beside the main loop, offered
	   once under inputPostLock(): false, with a line in the log, where the
	   input is not there or its queue is full. */
	static bool postToScreens(neutrino_msg_t msg, neutrino_msg_data_t data);
	/* The same for a thread that may not wait, for the log either: false,
	   without a line in the log, also where another thread holds
	   inputPostLock() at that moment. */
	static bool offerToScreens(neutrino_msg_t msg, neutrino_msg_data_t data);

	void channelsInit(bool bOnly = false);
	int run(int argc, char **argv);

#if ENABLE_PIP
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	bool avinput_pip;
	void StartAVInputPiP();
	void StopAVInputPiP();
#endif
	int pip_recalc_pos_x(int x, int width, int corner);
	int pip_recalc_pos_y(int y, int height, int corner);
	/* puts a PiP window where the settings want it in that mode: radio has
	   a place and a size of its own, and Quad PiP one for each window */
	void placePip(int for_mode, int pip = 0);
	void pip_rotate(int cw);
#endif

	//callback stuff only....
	int exec(CMenuTarget* parent, const std::string & actionKey);

// 	//onchange
 	bool changeNotify(const neutrino_locale_t OptionName, void *);

	bool listModeKey(const neutrino_msg_t msg);
	bool backKey(const neutrino_msg_t msg);

	int handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data);

	int getMode() {
		return mode;
	}
	int getLastMode() {
		return lastMode;
	}
	int getActiveList() {
		return activeList;
	}
	/* a copy of the ids of the active list, empty before the first one */
	std::vector<t_channel_id> getActiveListChannelIds();
	int getVideoFormat() { return g_settings.video_Format; }
	void switchTvRadioMode(const int prev_mode = NeutrinoModes::mode_unknown);

	time_t getStartTime() { return neutrino_start_time; }

	bool isMuted() {return current_muted; }

	void registerSettingsAppliers(); // one settings applier per section for the coreapi settings layer
	/* lock_held: the caller holds the channel lock, the full reload does */
	void invalidateChannelLists(bool lock_held = false);
	void setCurrentMuted(int m) { current_muted = m; }
	/* written by the main thread, read on other threads (web server,
	   stream server, API) */
	std::atomic<int> recordingstatus;
	void MakeSectionsdConfig(CSectionsdClient::epg_config& config);
	void SendSectionsdConfig(void);
	void reloadSetup();
	void carryWaitingSettings();
	/* Takes the gate between the box's bouquet edits and the interfaces for a
	   screen about to change bouquets in place: once, without waiting. Where
	   a writer over the network holds it, or the channel daemon reloads the
	   lists, a short notice says so without handling any message, and the
	   answer is false: the screen then reads and changes nothing. */
	bool takeBouquetEdit(coreapi::editgate::BoxEdit &edit);
	/* While one lives, handleMsg holds back standby, shutdown, a reboot or
	   restart and the other messages CHeldMessages names, instead of running
	   them under windows that keep unsaved changes, or while the start has
	   not set the mode yet; the windows close first, asking
	   systemMsgWaiting() before they read. As it ends, it puts what was held
	   ahead of everything else, in the order it came. */
	class SystemMsgHold
	{
		public:
			SystemMsgHold();
			~SystemMsgHold();
		private:
			SystemMsgHold(const SystemMsgHold &);
			SystemMsgHold &operator=(const SystemMsgHold &);
	};
	/* The selected channel of the GUI's channel list, copied under the
	   channel lock for a thread beside the main loop: the lists are swapped
	   and the channels freed under that lock. False while there is no list
	   or no selected entry. */
	bool copyActiveChannel(t_channel_id &id, t_channel_id &epg_id, int &number, std::string *name = NULL);
	/* List views open on screen, and zaps through a list: they hand
	   messages on to handleMsg, in their own loop or in that of a window
	   they show, and use their lists afterwards. While one is, handleMsg
	   keeps a change of the lists, which deletes them, and standbyMode
	   leaves the reload of the SDT changes for later. */
	std::atomic<int> list_views_open;
	/* Counts a list view or a zap as open for its scope. The last one to
	   close sends again what was kept for it. */
	class ListViewOpen
	{
		public:
			ListViewOpen() { CNeutrinoApp::getInstance()->list_views_open++; }
			~ListViewOpen();
		private:
			ListViewOpen(const ListViewOpen &);
			ListViewOpen &operator=(const ListViewOpen &);
	};
	/* A change of the lists, or a lock of the remote control, waits for the open
	   views to close: it came in the loop of a window over them. A view asks
	   before it goes on with its list. */
	bool listViewsEnd() const { return list_change != 0 || rc_lock_waits; }
	bool listChangeWaits() const { return list_change != 0; }
	/* InitZapper has yet to set the mode and to build the channel lists: the
	   box cannot change its mode, go into standby or zap. */
	bool stillStarting() const { return mode == NeutrinoModes::mode_unknown || !channelList; }
	// A message is held, and the windows open on screen are to close.
	bool systemMsgWaiting() const { return held_msgs.waiting(); }
	// A SystemMsgHold lives.
	bool holdingSystemMsgs() const { return held_msgs.active(); }
	// The hold of the channel list and the bouquet list, taken first by their menus.
	bool beginListEdit();
	// The favourites bouquet, created where it is missing, under the gate.
	void ensureFavoritesBouquet();
	/* What a hold kept until the channel daemon confirms says once it has: to
	   readers over the network that the bouquets changed, and to the screens
	   that they rebuild their lists, for a discard that read the files back. */
	enum { SETTLED_PUBLISH = 1, SETTLED_REBUILD = 2 };
	/* A box hold whose save or discard the channel daemon did not confirm: kept,
	   on another object, until it does (settleBoxEdit), the screen going on;
	   after is what is said then. */
	void keepUntilSettled(coreapi::editgate::BoxEdit &hold, unsigned after);
	/* A save of the bouquets from a screen outside the editors, under the gate
	   and held until the channel daemon has confirmed it. */
	void saveBouquetsWhenFree();
	// A reload of the channel lists, run at the top of the main loop (runQueuedReloads).
	void queueChannelReload(const std::function<bool()> &job);
	int GetChannelMode(void) {
		return lastChannelMode;
	};
	/* mirror_deferred: where given, gets true instead of the display update
	   of the radio mode, which the caller then makes itself */
	void SetChannelMode(int mode, bool *mirror_deferred = NULL);
	void MarkChannelsChanged(void) { channels_changed = true; };
	void MarkFavoritesChanged(void) { favorites_changed = true; };
	void MarkBouquetsChanged(void) { bouquets_changed = true; };
	void MarkChannelsInit(void) { channels_init = true; };
	void quickZap(int msg);
	void numericZap(int msg);
	void StopSubtitles(bool enable_glcd_mirroring = true);
	void StartSubtitles(bool show = true);
	bool StartPip(const t_channel_id channel_id, int pip = 0);
	void StartRadioPip();
	/* to be called by whoever starts PiP other than by StartPip */
	void watchPip();
	void SelectSubtitles();
	void showInfo(void);
	void showMainMenu(void);
	CConfigFile* getConfigFile() {return &configfile;};
	std::atomic<bool> SDTreloadChannels;

	void saveEpg(int _mode);
	void stopDaemonsForFlash();
	int showChannelList(const neutrino_msg_t msg, bool from_menu = false);
	void allowChannelList(bool allow){channelList_allowed = allow;}
	CPersonalizeGui & getPersonalizeGui() { return personalize; }
	bool getChannellistIsVisible() { return channelList_painted; }
	void zapTo(t_channel_id channel_id);
	bool zapPossible(const t_channel_id channel_id);
	/* whether the box shows the live channel, and not a film or another
	   function in its place, or nothing in standby */
	bool showsLive() const;
	/* On the way back to the live channel from standby, a film, music or
	   pictures: holds back the picture of a locked one until its time
	   without a new PIN is checked. The zap that follows does not leave the
	   channel then, so that time does not start over. */
	void holdLockedPicture();
	bool wakeupFromStandby(void);
	void standbyToStandby(void);
	bool hasPendingRecording(void);
	void tryDeferredDeepStandby(void);
	bool refusedWhileStarting(const neutrino_msg_t msg) const;
	void lockPlayBack(bool blank = true);
	void stopPlayBack(bool lock = false);
	/* mirror_deferred: handed on to SetChannelMode() */
	bool adjustToChannelID(const t_channel_id channel_id, bool *mirror_deferred = NULL);
	//signal/event handler before restart of neutrino gui
	sigc::signal<void> OnBeforeRestart;
	sigc::signal<void> OnShutDown;
	sigc::signal<void> OnAfterSetupFonts;
	sigc::signal<void> OnBeforeSetupFonts;
	void channelRezap();
	void pointRadiotextAtLiveAudio();
	void resumeRadiotext();

	void g_settings_video_Mode(int value) { g_settings.video_Mode = value; }

	/* Both under the lock settingsCopy takes: they run on the channel
	   daemon's thread while the box's loop may be copying the list. */
	void g_settings_xmltv_xml_auto_clear()
	{
		CSettingsTextGuard lock;
		g_settings.xmltv_xml_auto.clear();
	}
	void g_settings_xmltv_xml_auto_pushback(std::string _xmltv_url)
	{
		CSettingsTextGuard lock;
		if (find(g_settings.xmltv_xml_auto.begin(), g_settings.xmltv_xml_auto.end(), _xmltv_url) == g_settings.xmltv_xml_auto.end())
			g_settings.xmltv_xml_auto.push_back(_xmltv_url);
	}
	void xmltv_xml_readepg()
	{
		for (std::list<std::string>::iterator it = g_settings.xmltv_xml.begin(); it != g_settings.xmltv_xml.end(); it++)
			g_Sectionsd->readSIfromXMLTV((*it).c_str());
	}
	/* Reads both XMLTV lists a while after start and wake-up, not with the
	   first zap: on a slow box the download and parsing of a large guide
	   starve a web channel that starts at the same time. */
	void xmltv_readepg_delayed(int delay = -1);
	void xmltv_xml_auto_readepg()
	{
		/* A copy, as above: a channel reload empties and fills this list from
		   the channel daemon's thread. The channel lists named these sources,
		   so sectionsd fetches them under the rules of downloadListedUrl. A
		   file of the box is here only if a list of the box named it
		   (addListedGuide in bouquets.cpp), and is read as one of the user's. */
		std::list<std::string> xmltv = settingsCopy(g_settings.xmltv_xml_auto);
		for (std::list<std::string>::iterator it = xmltv.begin(); it != xmltv.end(); it++)
		{
			if (it->compare(0, 1, "/") == 0)
				g_Sectionsd->readSIfromXMLTV(it->c_str());
			else
				g_Sectionsd->readSIfromListedXMLTV(it->c_str());
		}
	}
};
#endif
