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


#ifndef __infoview__
#define __infoview__

#include <sectionsdclient/sectionsdclient.h>

#include <driver/neutrino_msg_t.h>
#include <system/settings.h>
#include <string>
#include <vector>
#include <zapit/channel.h>
#include <gui/components/cc.h>
#include <gui/weather.h>
#include "widget/record_info.h"

class CFrameBuffer;
class COSDFader;
class CInfoViewerBB;
class CInfoViewer : public sigc::trackable
{
 private:

	CFrameBuffer *frameBuffer;
	CInfoViewerBB *infoViewerBB;
	CComponentsFrmClock *clock;
	CComponentsShapeSquare *header, *numbox, *body;
	CComponentsTextTransp *txt_curr_start, *txt_curr_event, *txt_curr_rest, *txt_next_start, *txt_next_event, *txt_next_in;
	CRecInfo *rec;
	CWeather *weather;

	bool           gotTime;
	bool           recordModeActive;

#ifndef SKIP_CA_STATUS
	bool           CA_Status;
#endif
	
	int            InfoHeightY;
	bool	       fileplay;

	int            ButtonWidth;

        // dimensions of radiotext window
        int             rt_x;
        int             rt_y;
        int             rt_h;
        int             rt_w;
	
	std::string ChannelName;

	int            ChanNameX;
	int            ChanNameY;
	int            ChanWidth;
	int            ChanHeight;
	int            numbox_offset;
	int            numbox_maxtxtwidth;
	// the line above the channel number, see receptionName()
	t_satellite_position reception_position;
	std::string    reception_name;
	std::vector<fb_pixel_t> reception_bg; // the box behind it

	/* what the bar shows, and the front display with it; without a bar it is
	   the live channel */
	CSectionsdClient::CurrentNextInfo info_CurrentNext;
        t_channel_id   current_channel_id;
        t_channel_id   current_epg_id;
	/* the EPG of the live channel, see reportEPG() */
	CSectionsdClient::CurrentNextInfo live_info;

	COSDFader	fader;

	int time_width;
	int time_height;
	int info_time_width;
	int header_height;
	bool newfreq ;
	static const short bar_width = 72;
	static t_event_id last_curr_id, last_next_id;
	uint64_t timeoutEnd;
	void setInfobarTimeout(int timeout_ext = 0);

	CChannelEventList               evtlist;
	CChannelEventList::iterator     eli;

	int lastsnr, lastsig, lasttime;
	CProgressBar *timescale;
	CSignalBox *sigbox;

	bool casysChange;
	bool channellogoChange;
	uint32_t lcdUpdateTimer;
	int	 zap_mode;

	void paintBackground(int col_Numbox);
	void paintHead();
	void paintBody();
	/* Where the channel the bar shows comes from, cut to the width there is:
	   its satellite, or the box that lends the tuner it plays from. */
	std::string receptionName() const;
	/* again: over the line that is there, if it says something else now.
	   Goes before showSNR(), whose frequency touches the line. */
	void paintReception(bool again);
	void show_Data( bool calledFromEvent = false );
	int liveProgress(char *rest, size_t size);
	/* the programme of a live stream the infobar shows */
	std::string live_info1;
	void display_Info(const char *current, const char *next,
			  bool starttimes = true, const int pb_pos = -1,
			  const char *runningStart = NULL, const char *runningRest = NULL,
			  const char *nextStart = NULL, const char *nextDuration = NULL,
			  bool update_current = true, bool update_next = true);
	void initClock();
	void showRecordIcon(const bool show);
	void showIcon_Tuner() const;

	void showFailure(t_channel_id failed_channel_id = 0);
	void showMotorMoving(int duration);
   	void showLcdPercentOver();
	int showChannelLogo(const t_channel_id logo_channel_id, const int channel_number_width);
	void enableRadiotext();

	//small infobox, shows a small textbox with a short message text,
	//text must be located in a file named /tmp/infobar.txt
	CComponentsInfoBox *infobar_txt;
	void showInfoFile();
	void killInfobarText();

	void loop(bool show_dot);
	std::string eventname;
	void show_current_next(bool new_chan, int  epgpos);
	void reset_allScala();
	void check_channellogo_ca_SettingsChange();
	void followLive();
	/* a web channel's stream info on the two event lines; again: over a
	   bar that was painted anew */
	bool showLivestreamInfo(bool again = false);

 public:
	bool     chanready;
	bool	 is_visible;
	/* Set by the movie player while sound alone plays: showMovieTitle()
	   paints the bar and returns at once, without fading or sliding it in;
	   the bar stays up and the player keeps the keys. */
	bool     stay_up;
	/* the bar is up and shows a file, not a channel */
	bool	 showsFile() const { return is_visible && fileplay; }

	char     aspectRatio;
	uint32_t sec_timer_id;

	int	BoxStartX;
	int	BoxStartY;
	int      BoxEndX;
	int      BoxEndY;
	int      ChanInfoX;
	bool     showButtonBar;
	bool     isVolscale;

	CInfoViewer();
	~CInfoViewer();

	void	start();
	void	showEpgInfo();
	void	showTitle(CZapitChannel * channel, const bool calledFromNumZap = false, int epgpos = 0, bool forcePaintButtonBar = false);
	void	showTitle(t_channel_id channel_id, const bool calledFromNumZap = false, int epgpos = 0, bool forcePaintButtonBar = false);
	void	showMovieTitle(const int playState, const t_channel_id &channel_id, const std::string &title,
				const std::string &g_file_epg, const std::string &g_file_epg1,
				const int duration, const int curr_pos, const int repeat_mode, const int _zap_mode = IV_MODE_DEFAULT);
	void lookAheadEPG(const int ChanNum, const std::string & Channel, const t_channel_id new_channel_id = 0, const bool calledFromNumZap = false); //alpha: fix for nvod subchannel update
	void	killTitle();
	/* the progress of what showMovieTitle() shows, the bar alone */
	void	updateMovieProgress(int percent);
	/* Looks up the EPG of the live channel, whatever the bar shows, and sends
	   a message where it is not the one reported last. The message that there
	   is none stays out with only_known. */
	void	reportEPG(const bool only_known = false);
	/* the next EPG is reported in any case */
	void	forgetEPG();
	/* of the live channel, as reported last */
	CSectionsdClient::CurrentNextInfo getCurrentNextInfo() const { return live_info; }
	
	void	showSubchan();
	//void	Set_CA_Status(int Status);
	
	int     handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data);

	enum{
		IV_MODE_DEFAULT		= 0,
		IV_MODE_VIRTUAL_ZAP 	= 1,
		IV_MODE_NUMBER_ZAP	= 2
	};/*iv_switch_mode_t*/
	/**sets mode for infoviewer.
	* @param[in]  mode
	* 	@li IV_MODE_DEFAULT
	* 	@li IV_MODE_VIRTUAL_ZAP 	means the virtual zap mode, user is typing keys for virtual channel switch
	* 	@li IV_MODE_NUMBER_ZAP 		means number mode, user is typing number keys into screen
	* @return
	*	void
	* @see
	* 	resetSwitchMode()
	* 	getSwitchMode()
	*/
	void	setSwitchMode(const int& mode) {zap_mode = mode;}
	int	getSwitchMode() {return zap_mode;}
	void    resetSwitchMode() {setSwitchMode(IV_MODE_DEFAULT);}

	/* What the web channel that plays says about its stream: title and
	   data, empty while nothing is known. The displays ask from threads of
	   their own, so each caller gets copies. */
	void	getLivestreamInfo(std::string &info1, std::string &info2);

	void    changePB();
	void 	ResetPB();
	void    showSNR();
	void    Init(void);
	bool    SDT_freq_update;
	void	setUpdateTimer(uint64_t interval);
	uint32_t getUpdateTimer(void) { return lcdUpdateTimer; }
	inline t_channel_id get_current_channel_id(void) { return current_channel_id; }
	void 	ResetModules();
	bool 	hasTimeout();
	sigc::signal<void> OnAfterKillTitle;
	sigc::signal<void> OnEnableRadiotext;
};
#endif
