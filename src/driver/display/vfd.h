/*
	LCD-Daemon  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/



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
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef __vfd__
#define __vfd__

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <driver/display.h>
#include <pthread.h>
#include <string>

#include <cs_frontpanel.h>

class CVFD : public CDisplay
{
	public:

		enum MODES
		{
			MODE_TVRADIO,
			MODE_AVINPUT,
			MODE_SHUTDOWN,
			MODE_STANDBY,
			MODE_MENU_UTF8,
			MODE_AUDIO
		};
		enum AUDIOMODES
		{
			AUDIO_MODE_PLAY,
			AUDIO_MODE_STOP,
			AUDIO_MODE_FF,
			AUDIO_MODE_PAUSE,
			AUDIO_MODE_REV
		};


	private:
#ifdef BOXMODEL_CST_HD2
		fp_display_caps_t		caps;
#endif
		MODES				mode;

		std::string			servicename;
		int				service_number;
		bool				support_text;
		bool				support_numbers;
		char				volume;
		unsigned char			percentOver;
		bool				muted;
		bool				showclock;
		pthread_t			thrTime;
		int                             last_toggle_state_power;
		bool				clearClock;
		unsigned int                    timeout_cnt;
		unsigned int                    switch_name_time_cnt;
		int fd;
		int brightness;
		std::string text;

		void count_down();

		CVFD();

		static void* TimeThread(void*);
		void setlcdparameter(int dimm, int power);
		void setled(int led1, int led2);
	public:

		~CVFD();
		bool has_lcd;
		bool has_led_segment;
		void setlcdparameter(void);
		void setled(void);
		void setled(bool on_off);
		void setBacklight(bool on_off);
		static CVFD* getInstance();
		void init(const char * fontfile, const char * fontname);

		void setMode(const MODES m, const char * const title = "");

		void showServicename(const std::string & name, int number = -1); // UTF-8
		void setEPGTitle(const std::string) { return; }
		void showTime(bool force = false);
		/** blocks for duration seconds */
		void showRCLock(int duration = 2);
		void showVolume(const char vol, const bool perform_update = true);
		void setVolume(const char vol);
		void showPercentOver(const unsigned char perc, const bool perform_update = true, const MODES origin = MODE_TVRADIO);
		void showMenuText(const int position, const char * text, const int highlight = -1, const bool utf_encoded = false);
		void showAudioTrack(const std::string & artist, const std::string & title, const std::string & album);
		void showAudioPlayMode(AUDIOMODES m=AUDIO_MODE_PLAY);
		void showAudioProgress(const unsigned char perc);
		void setBrightness(int);
		int getBrightness();

		void setBrightnessStandby(int);
		int getBrightnessStandby();
		void setBrightnessDeepStandby(int);
		int getBrightnessDeepStandby();

		void setScrollMode(int) { return; }

		void setPower(int);
		int getPower();

		void togglePower(void);

		void setInverse(int);
		int getInverse();

		void setMuted(bool);

		void resume();
		void pause();
		void Lock();
		void Unlock();
		void Clear();
		void UpdateIcons() { return; }
		void ShowIcon(fp_icon icon, bool show);
		void ShowText(const char *str);
		void ShowNumber(int number);
		void wake_up();
		MODES getMode(void) { return mode; };
		std::string getServicename(void) { return servicename; }
};


#endif
