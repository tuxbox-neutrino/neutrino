/*
  Neutrino-GUI  -   DBoxII-Project

  Copyright (C) 2003,2004 gagga
  Homepage: http://www.giggo.de/dbox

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

#ifndef __movieplayergui__
#define __movieplayergui__

#include <config.h>
#include <configfile.h>
#include <gui/filebrowser.h>
#include <gui/bookmarkmanager.h>
#include <gui/widget/menue.h>
#include <gui/moviebrowser/mb.h>
#include <driver/movieinfo.h>
#include <gui/widget/hintbox.h>
#include <gui/timeosd.h>
#include <driver/record.h>
#include <playback_hal.h>

#include <stdio.h>

#include <atomic>
#include <string>
#include <vector>

/* PyObject, without dragging Python.h into this header: a script of that
   language can leave the player an info function as well. */
struct _object;

#include <OpenThreads/Thread>
#include <OpenThreads/Condition>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#ifndef MAX_PLAYBACK_PIDS
#define MAX_PLAYBACK_PIDS 40
#endif

class CFrameBuffer;
class CMoviePlayerGui : public CMenuTarget
{
 public:
	/* a programme of the schedule of a live stream: start and end in
	   seconds since the epoch, and its title, which may be empty */
	struct live_programme_t
	{
		time_t start;
		time_t end;
		std::string title;
	};

	enum state
		{
		    STOPPED     =  0,
		    PREPARING   =  1,
		    STREAMERROR =  2,
		    PLAY        =  3,
		    PAUSE       =  4,
		    FF          =  5,
		    REW         =  6
		};

	enum
		{
		    PLUGIN_PLAYSTATE_NORMAL    = 0,
		    PLUGIN_PLAYSTATE_STOP      = 1,
		    PLUGIN_PLAYSTATE_NEXT      = 2,
		    PLUGIN_PLAYSTATE_PREV      = 3,
		    PLUGIN_PLAYSTATE_LEAVE_ALL = 4
		};

	enum repeat_mode_enum { REPEAT_OFF = 0, REPEAT_TRACK = 1, REPEAT_ALL = 2 };

	enum tshift_mode
	{
		TSHIFT_MODE_OFF = 0,
		TSHIFT_MODE_ON = 1,
		TSHIFT_MODE_PAUSE = 2,
		TSHIFT_MODE_REWIND = 3
	};

 private:
	typedef struct livestream_info_t
	{
		std::string url;
		std::string url2;//separate audio file
		std::string name;
		std::string resolution;
		std::string header;//cookie
		int res1;
		int bandwidth;
	} livestream_info_struct_t;

	enum webtv_error_reason_t
	{
		WEBTV_ERROR_NONE = 0,
		WEBTV_ERROR_NORMAL_CONNECT_FAILED,
		WEBTV_ERROR_CONNECTION_RESET_BY_PEER,
		WEBTV_ERROR_DNS_FAILED,
		WEBTV_ERROR_DNS_TIMEOUT,
		WEBTV_ERROR_DNS_BLOCKER_SUSPECTED,
		WEBTV_ERROR_DNS_OK_CONNECTION_FAILED,
		WEBTV_ERROR_HTTP_SERVER_ERROR,
		WEBTV_ERROR_USER_ZAP_CANCELLED_RETRY,
		WEBTV_ERROR_IMMEDIATE_EXIT,
		WEBTV_ERROR_INVALID_DATA,
		WEBTV_ERROR_USER_ABORT
	};

	enum webtv_abort_reason_t
	{
		WEBTV_ABORT_NONE = 0,
		WEBTV_ABORT_USER_BACK_STOP,
		WEBTV_ABORT_USER_QUICKZAP,
		WEBTV_ABORT_STOP_PLAYBACK
	};

	typedef struct webtv_request_t
	{
		std::string original_url;
		std::string script;
		std::string display_name;
		std::string resolved_url;
		std::string resolved_url2;
		std::string resolved_header;
		t_channel_id channel_id;
		uint64_t generation;
		int restart_attempts;
	} webtv_request_struct_t;

	typedef struct webtv_failure_t
	{
		bool valid;
		webtv_error_reason_t reason;
		t_channel_id channel_id;
		uint64_t generation;
		int ffmpeg_code;
		std::string ffmpeg_message;
		std::string host;
		std::string address;
	} webtv_failure_struct_t;

	typedef struct webtv_dns_result_t
	{
		bool checked;
		webtv_error_reason_t reason;
		std::string host;
		std::string address;
		int gai_error;
		int sys_errno;
	} webtv_dns_result_struct_t;

	std::string livestreamInfo1;
	std::string livestreamInfo2;

	CFrameBuffer * frameBuffer;
	int            m_LastMode;
	int            m_ThisMode;

#ifdef ENABLE_GRAPHLCD
	struct		tm *tm_struct;
	int		glcd_position;
	std::string	glcd_channel;
	std::string	glcd_epg;
	std::string	glcd_duration;
	std::string	glcd_start;
	std::string	glcd_end;
#endif

	std::string	file_name;
	std::string	second_file_name;//separate audio file for ARM BOX
	std::string	pretty_name;
	std::string	cookie_header;
	std::string	info_1, info_2;
	std::string    	currentaudioname;
	bool		playing;
	bool		time_forced;
	int FileTimeOSD_tmp;
	CMoviePlayerGui::state playstate;
	int keyPressed;
	bool isScriptPlay;
	bool haveLuaInfoFunc;
	lua_State* luaState;
	bool havePythonInfoFunc;
	struct _object* pythonState;
	bool blockedFromPlugin;
	int speed;
	int startposition;
	int position;
	int duration;
	int currentVideoSystem;
	uint32_t currentOsdResolution;

	unsigned short numpida;
	unsigned short vpid;
	unsigned short vtype;
	std::string    language[MAX_PLAYBACK_PIDS];
	unsigned short apids[MAX_PLAYBACK_PIDS];
	unsigned short ac3flags[MAX_PLAYBACK_PIDS];
	unsigned short currentapid, currentac3;
	repeat_mode_enum repeat_mode;

	/* subtitles vars */
	unsigned short numsubs;
	std::string    slanguage[MAX_PLAYBACK_PIDS];
	unsigned short spids[MAX_PLAYBACK_PIDS];
	unsigned short sub_supported[MAX_PLAYBACK_PIDS];
	int currentspid;
	int min_x, min_y, max_x, max_y;
	int64_t end_time;
	bool ext_subs;
	bool lock_subs;
	uint64_t last_read;

	/* playback from MB */
	bool isMovieBrowser;
	bool isHTTP;
	bool isUPNP;
	bool isWebChannel;
	std::atomic<bool> showStartingHint;	// also read by other threads
	static CMovieBrowser* moviebrowser;
	MI_MOVIE_INFO movie_info;
	P_MI_MOVIE_LIST milist;
	MI_MOVIE_INFO *movieInfoOf(const CFile &file);
	MI_MOVIE_INFO added_info;
	MI_MOVIE_INFO *loadAddedInfo(const CFile &file);
	std::string recording_to_play;
	bool recording_done;
	bool selecting;
	bool handing_over;
	MI_MOVIE_INFO recording_info;
	const static short MOVIE_HINT_BOX_TIMER = 5;	// time to show bookmark hints in seconds

	/* playback from file */
	bool is_file_player;
	bool is_audio_playing;
	/* sound alone plays (an audio file, or a file or stream without
	   video): the still picture, the spectrum and the infobar up all the
	   time (CAudioView); what the bar showed last, to repaint it on a
	   change */
	bool audio_view;
	bool av_radio;		// web radio in the background: the bars alone
	bool av_repaint;
	int av_prozent, av_minute, av_playstate;
	time_t av_clock;	// the minute the bar's clock shows
	/* until when (time_monotonic_ms()) a title picked by left/right in the
	   play list waits for OK; 0: none does */
	int64_t av_vzap_end;
	void keepInfoViewer();
	void dropInfoViewer();
	void waitAudioView(neutrino_msg_t *msg, neutrino_msg_data_t *data);
	/* a live stream from a UPnP server or a script: its length is only
	   what has been buffered so far, so there is no position or remaining
	   time to show */
	bool is_live;
	/* the schedule of a script's live stream, as the script knows it;
	   the lcd4l thread reads it too, so it is only touched under
	   live_mutex */
	std::vector<live_programme_t> live_programmes;
	OpenThreads::Mutex live_mutex;
	/* the caller holds live_mutex */
	int liveProgrammeNow();
	void updatePercent();
	bool iso_file;
	bool stopped;
	CFileBrowser * filebrowser;
	CFileFilter filefilter_video;
	CFileFilter filefilter_audio;
	CFileList filelist;
	CFileList::iterator filelist_it;
	/* the file that plays was taken out of filelist: filelist_it is at the
	   one that comes next, or at the end */
	bool playing_removed;
	CFileList::iterator vzap_it;
	/* vzap_it is at a file picked by left/right, not at the one that plays */
	bool vzap_picked;
	void set_vzap_it(bool up);
	bool fromInfoviewer;
	std::string Path_local;
	int menu_ret;
	bool autoshot_done;
	bool timeshift_deletion;
	//std::vector<livestream_info_t> liveStreamList;

	/* playback from bookmark */
	static CBookmarkManager * bookmarkmanager;
	bool isBookmark;

	static OpenThreads::Mutex mutex;
	static OpenThreads::Mutex bgmutex;
	static OpenThreads::Condition cond;
	static pthread_t bgThread;
	static bool webtv_started;
	static bool webtv_starting;
	static bool webtv_stopping;
	static bool webtv_retry_pending;
	static bool webtv_restart_transition;
	static uint64_t webtv_generation;
	static uint64_t webtv_abort_generation;
	static int64_t webtv_last_stable_playback_ms;
	static webtv_abort_reason_t webtv_abort_reason;
	static webtv_request_t webtv_request;
	static webtv_failure_t webtv_failure;

	static cPlayback *playback;
	static CMoviePlayerGui* instance_mp;
	static CMoviePlayerGui* instance_bg;

	void Init(void);
	void PlayFile();
	bool PlayFileStart();
	void PlayFileLoop();
	void PlayFileEnd(bool restore = true);
	void cutNeutrino();
	bool StartWebtv();
	bool waitForWebtvNetwork(uint64_t generation, t_channel_id chan);
	bool checkWebtvDns(uint64_t generation, t_channel_id chan, const std::string &url, webtv_dns_result_t &dns);
	bool waitUntilPlaybackStopped(const char *reason, int timeoutMs);

	void quickZap(neutrino_msg_t msg);
	void showHelp(void);
	void callInfoViewer(bool init_vzap_it = true);
	void fillPids();
	bool getAudioName(int pid, std::string &apidtitle);
	void getCurrentAudioName( bool file_player, std::string &audioname);
	unsigned short playerAudioPid();
	void addAudioFormat(int count, std::string &apidtitle, bool& enabled );

	void handleMovieBrowser(neutrino_msg_t msg, int position = 0);
	bool SelectFile();
	void updateLcd(bool display_playtime = false);

	bool convertSubtitle(std::string &text);
	int selectChapter();
	void selectAutoLang();
	void parsePlaylist(CFile *file);
	bool mountIso();
	void makeFilename();
	bool prepareFile(CFile *file);
	void makeScreenShot(bool autoshot = false, bool forcover = false);

	void Cleanup();
	void ClearFlags();
	void ClearQueue();
	void enableOsdElements(bool mute);
	void disableOsdElements(bool mute);
	static void *ShowStartHint(void *arg);
	static void liveUrlHintToggle(bool script_ui_open, void *hint);
	static void* bgPlayThread(void *arg);
	static bool sortStreamList(livestream_info_t info1, livestream_info_t info2);
	static const char *webtvErrorReasonToString(webtv_error_reason_t reason);
	static const char *webtvAbortReasonToString(webtv_abort_reason_t reason);
	static void clearWebtvFailureLocked();
	static void markWebtvAbortLocked(webtv_abort_reason_t reason);
	static void recordWebtvFailure(webtv_error_reason_t reason, t_channel_id chan, uint64_t generation, const std::string &host = "", const std::string &address = "", int ffmpeg_code = 0, const std::string &ffmpeg_message = "");
	static bool isWebtvSilentFailureLocked(t_channel_id chan, uint64_t generation);
	static bool prepareWebtvRestartLocked(t_channel_id chan, uint64_t generation);
	static bool handleStaleWebtvStart(t_channel_id chan, uint64_t generation, const char *stage);
	static bool getPlaybackLastOpenError(int &code, std::string &message);
	static webtv_error_reason_t classifyWebtvOpenError(int code, bool dns_ok);
	static bool classifyWebtvDnsErrorText(const std::string &text, const std::string &source_url, webtv_error_reason_t &reason, std::string &host);
	bool selectLivestream(std::vector<livestream_info_t> &streamList, int res, livestream_info_t* info);
	bool scriptGetUrl(const std::string &script, const std::string &file, std::vector<livestream_info_t> &streamList, std::string *error_string = NULL, const std::string &display_name = std::string(), bool show_hint = true);
	bool getLiveUrlDetailed(const std::string &url, const std::string &script, std::string &realUrl, std::string &_pretty_name, std::string &info1, std::string &info2, std::string &header, std::string &url2, webtv_error_reason_t *failure_reason = NULL, std::string *failure_host = NULL, std::string *failure_message = NULL, bool show_hint = true);
#if HAVE_CST_HARDWARE
	bool fh_mediafile_id(const char *fname);
#endif

	CMoviePlayerGui(const CMoviePlayerGui&) {};
	CMoviePlayerGui();

 public:
	~CMoviePlayerGui();

	static CMoviePlayerGui& getInstance(bool background = false);
	/* Unlocked read of mutex-protected flags: only a hint to skip redundant
	 * restarts; PlayBackgroundStart() re-checks the transition under mutex. */
	static bool IsWebtvStarting() { return webtv_starting || webtv_stopping; }
	/* a webtv stream is starting, stopping or running - a queued terminal
	 * failure that meets this is stale (or already being handled) and
	 * must not trigger a second stop; reads the state under the mutex */
	static bool IsWebtvActive();
	static bool ConsumeWebtvFailureMessage(t_channel_id failed_channel_id, std::string &message);

	MI_MOVIE_INFO * p_movie_info;
	int exec(CMenuTarget* parent, const std::string & actionKey);
	bool Playing() { return playing; };
	std::string CurrentAudioName() { return currentaudioname; };
	int GetSpeed() { return speed; }
	int GetPosition() { return position; }
	int GetDuration() { return duration; }
	int getState() { return playstate; }
	void UpdatePosition();
	/* the schedule of the next live stream of a script, empty for none;
	   see is_live */
	void setLiveProgrammes(const std::vector<live_programme_t> &programmes);
	/* the programme a live stream plays now, false without one */
	bool getLiveProgramme(time_t &start, time_t &end);
	/* the programme on air and the next one, as "HH:MM title", for the
	   infobar; false, and both untouched, where the schedule has no title
	   for the programme on air */
	bool getLiveInfo(std::string &info1, std::string &info2);
	tshift_mode timeshift;
	void deleteTimeshift() { timeshift_deletion = true; }
	int file_prozent;
	static cPlayback *getPlayback();
	void SetFile(std::string &name, std::string &file, std::string info1="", std::string info2="", std::string file2="") { pretty_name = name; file_name = file; info_1 = info1; info_2 = info2; second_file_name = file2; }
	bool PlayBackgroundStart(const std::string &file, const std::string &name, t_channel_id chan, const std::string &script="");
	/* Plays the recording ts and returns once that has ended. True when it
	   took the play, whether the file then opened or not; false, without
	   trying, while this player runs its select-and-play loop, whatever
	   that loop shows or plays: its file browser, a file chosen there, a
	   recording asked for by path or a timeshift. */
	bool playRecording(const std::string &ts);
	/* For a teardown of the program: ends the plays scripts have on other
	   threads (stopsignal::Guest) and waits for them, a second at most. One on
	   this very thread, which does not come back to it, is closed. One on the
	   thread of the message loops is left alone by a teardown on another: that
	   thread stands still. */
	static void endScriptPlays();
	/* For a message a loop opened inside the player took instead of it: ends the playback and
	   posts the message again, with its payload, for after it. A timeshift only with with_shift;
	   false where no play loop runs, and then nothing was ended. */
	bool endFor(neutrino_msg_t msg, neutrino_msg_data_t data, bool with_shift);
	/* Copies of the strings: they can belong to a channel that a reload frees
	   while the start asks for the PIN. */
	bool RestartBackground(std::string file, std::string name, t_channel_id chan, std::string script="");
	bool RestartLastWebtv(t_channel_id chan);
	void stopPlayBack(bool keep_webtv_failure = false);
	void stopTimeshift(void);
	void setLastMode(int m) { m_LastMode = m; }
	void Pause(bool b = true);
	void selectAudioPid(void);
	unsigned int getAPID(void);
	std::string getAPIDDesc(unsigned int i);
	bool SetPosition(int pos, bool absolute = false);
	void selectSubtitle();
	void showSubtitle(neutrino_msg_data_t data);
	void clearSubtitle(bool lock = false);
	int getKeyPressed() { return keyPressed; };
	size_t GetReadCount();
	std::string GetFile() { return pretty_name; }
	void restoreNeutrino();
	void setFromInfoviewer(bool f) { fromInfoviewer = f; };
	void setBlockedFromPlugin(bool b) { blockedFromPlugin = b; };
	bool getBlockedFromPlugin() { return blockedFromPlugin; };
	void setLuaInfoFunc(lua_State* L, bool func) { luaState = L; haveLuaInfoFunc = func; };
	/* A Python script hands its info function over the same way, and the
	   player calls it with the four numbers the Lua one is called with. */
	void setPythonInfoFunc(struct _object* obj, bool func) { pythonState = obj; havePythonInfoFunc = func; };
	void getLivestreamInfo(std::string *i1, std::string *i2) { *i1=livestreamInfo1; *i2=livestreamInfo2; };
	/* for the stream server and recordings, which work in the background:
	   without the "Stream wird geladen" hint, which would land on whatever
	   the user is looking at */
	bool getLiveUrl(const std::string &url, const std::string &script, std::string &realUrl, std::string &_pretty_name, std::string &info1, std::string &info2, std::string &header, std::string &url2);
	bool IsAudioPlaying() { return is_audio_playing; };
	/* the PTS of what is heard now (90 kHz); false: nothing plays, or the
	   player is busy just now */
	/* static: getInstance() would wait for the mutex this does not wait for */
	static bool GetAudioPts(uint64_t &pts);
	bool IsLive() { return is_live; };
	void showMovieInfo();
};

#endif
