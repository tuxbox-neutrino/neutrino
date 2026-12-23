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

#include <system/setting_helpers.h>
#include "configure_network.h"
#ifdef __UCLIBC__
#include "tzif-display.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <netinet/in.h>
#include <fcntl.h>
#include <signal.h>
#include <libnet.h>
#include <linux/if.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/ioctl.h>

#include <config.h>

#include <global.h>
#include <neutrino.h>
#include <gui/widget/stringinput.h>
#include <gui/infoclock.h>
#include <gui/infoviewer.h>
#include <coreapi/base/settingswrites.h>
#include <driver/display.h>
#include <driver/record.h>
#include <driver/volume.h>
#include <httpd/webconfig.h>
#include <system/helpers.h>
#include <system/debug.h>

#include <gui/widget/msgbox.h>
#include <gui/widget/hintbox.h>

#include <gui/plugins.h>
#include <daemonc/remotecontrol.h>
#include <xmlinterface.h>
#include <audio_hal.h>
#include <video_hal.h>
#include <dmx_hal.h>
#include <cs_api.h>
#include <pwrmngr.h>
#include <libdvbsub/dvbsub.h>
#include <libtuxtxt/teletext.h>
#include <zapit/satconfig.h>
#include <zapit/zapit.h>

extern CPlugins *g_Plugins; /* neutrino.cpp */
extern CRemoteControl *g_RemoteControl; /* neutrino.cpp */
extern cVideo *videoDecoder;
extern cAudio *audioDecoder;

extern cDemux *videoDemux;
extern cDemux *audioDemux;
extern cDemux *pcrDemux;

extern "C" int pinghost(const char *hostname);

COnOffNotifier::COnOffNotifier(int OffValue)
{
	offValue = OffValue;
}

bool COnOffNotifier::changeNotify(const neutrino_locale_t, void *Data)
{
	bool active = (*(int *)(Data) != offValue);

	for (std::vector<CMenuItem *>::iterator it = toDisable.begin(); it != toDisable.end(); it++)
		(*it)->setActive(active);

	return false;
}

void COnOffNotifier::addItem(CMenuItem *menuItem)
{
	toDisable.push_back(menuItem);
}

bool CSectionsdConfigNotifier::changeNotify(const neutrino_locale_t locale, void *data)
{
	char *str = (char *) data;
	if (locale == LOCALE_MISCSETTINGS_EPG_CACHE)
		g_settings.epg_cache = atoi(str);
	else if (locale == LOCALE_MISCSETTINGS_EPG_EXTENDEDCACHE)
		g_settings.epg_extendedcache = atoi(str);
	else if (locale == LOCALE_MISCSETTINGS_EPG_OLD_EVENTS)
		g_settings.epg_old_events = atoi(str);
	else if (locale == LOCALE_MISCSETTINGS_EPG_MAX_EVENTS)
		g_settings.epg_max_events = atoi(str);

	CNeutrinoApp::getInstance()->SendSectionsdConfig();
	return false;
}

bool CTouchFileNotifier::changeNotify(const neutrino_locale_t, void *data)
{
	if ((*(int *)data) != 0)
	{
		FILE *fd = fopen(filename, "w");
		if (fd)
			fclose(fd);
		else
			return false;
	}
	else
		remove(filename);
	return true;
}

bool CFlagFileNotifier::changeNotify(const neutrino_locale_t, void *data)
{
	std::string flagfile = FLAGDIR;
	flagfile += "/.";
	flagfile += filename;

	if ((*(int *)data) != 0)
	{
		FILE *fd = fopen(flagfile.c_str(), "w");
		if (fd)
		{
			fclose(fd);
			if (strstr(filename, "scart_osd_fix"))
			{
				// change to scart-osd-fix values
				g_settings.screen_StartX_b_0 = 30;
				g_settings.screen_StartY_b_0 = 45;
				g_settings.screen_EndX_b_0 = 690;
				g_settings.screen_EndY_b_0 = 535;
				g_settings.screen_preset = 1;

				// set values
				g_settings.screen_StartX = g_settings.screen_StartX_b_0;
				g_settings.screen_StartY = g_settings.screen_StartY_b_0;
				g_settings.screen_EndX = g_settings.screen_EndX_b_0;
				g_settings.screen_EndY = g_settings.screen_EndY_b_0;

				CFrameBuffer::getInstance()->Clear();

				g_settings.font_scaling_x = 100;
				g_settings.font_scaling_y = 100;
			}
			else
			{
				printf("[CFlagFileNotifier] executing \"service %s start\"\n", filename);
				if (my_system(3, "service", filename, "start") != 0)
					printf("[CFlagFileNotifier] executing failed\n");
			}
		}
	}
	else
	{
		if (strstr(filename, "scart_osd_fix"))
		{
			// reset to defaults
			g_settings.screen_StartX_b_0 = 22;
			g_settings.screen_StartY_b_0 = 12;
			g_settings.screen_EndX_b_0 = 1259 - g_settings.screen_StartX_b_0 - 1;
			g_settings.screen_EndY_b_0 =  708 - g_settings.screen_StartY_b_0 - 1;

			// set values
			g_settings.screen_StartX = g_settings.screen_preset ? g_settings.screen_StartX_b_0 : g_settings.screen_StartX_a_0;
			g_settings.screen_StartY = g_settings.screen_preset ? g_settings.screen_StartY_b_0 : g_settings.screen_StartY_a_0;
			g_settings.screen_EndX = g_settings.screen_preset ? g_settings.screen_EndX_b_0 : g_settings.screen_EndX_a_0;
			g_settings.screen_EndY = g_settings.screen_preset ? g_settings.screen_EndY_b_0 : g_settings.screen_EndY_a_0;

			CFrameBuffer::getInstance()->Clear();

			g_settings.font_scaling_x = 105;
			g_settings.font_scaling_y = 105;
		}
		else
		{
			printf("[CFlagFileNotifier] executing \"service %s stop\"\n", filename);
			if (my_system(3, "service", filename, "stop") != 0)
				printf("[CFlagFileNotifier] executing failed\n");
		}
		remove(flagfile.c_str());
	}
	if (strstr(filename, "ciplushelper"))
		CNeutrinoApp::getInstance()->exec(NULL, "need_reboot");
	return menu_return::RETURN_REPAINT;
}

void CColorSetupNotifier::setPalette()
{
	CFrameBuffer *frameBuffer = CFrameBuffer::getInstance();
	SNeutrinoTheme &t = g_settings.theme;

	// setting colors
	frameBuffer->paletteGenFade(COL_MENUHEAD,
		convertSetupColor2RGB(t.menu_Head_red, t.menu_Head_green, t.menu_Head_blue),
		convertSetupColor2RGB(t.menu_Head_Text_red, t.menu_Head_Text_green, t.menu_Head_Text_blue),
		8, convertSetupAlpha2Alpha(t.menu_Head_alpha));

	frameBuffer->paletteGenFade(COL_MENUCONTENT,
		convertSetupColor2RGB(t.menu_Content_red, t.menu_Content_green, t.menu_Content_blue),
		convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue),
		8, convertSetupAlpha2Alpha(t.menu_Content_alpha));

	frameBuffer->paletteGenFade(COL_MENUCONTENTDARK,
		convertSetupColor2RGB(int(t.menu_Content_red * 0.6), int(t.menu_Content_green * 0.6), int(t.menu_Content_blue * 0.6)),
		convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue),
		8, convertSetupAlpha2Alpha(t.menu_Content_alpha));

	frameBuffer->paletteGenFade(COL_MENUCONTENTSELECTED,
		convertSetupColor2RGB(t.menu_Content_Selected_red, t.menu_Content_Selected_green, t.menu_Content_Selected_blue),
		convertSetupColor2RGB(t.menu_Content_Selected_Text_red, t.menu_Content_Selected_Text_green, t.menu_Content_Selected_Text_blue),
		8, convertSetupAlpha2Alpha(t.menu_Content_Selected_alpha));

	frameBuffer->paletteGenFade(COL_MENUCONTENTINACTIVE,
		convertSetupColor2RGB(t.menu_Content_inactive_red, t.menu_Content_inactive_green, t.menu_Content_inactive_blue),
		convertSetupColor2RGB(t.menu_Content_inactive_Text_red, t.menu_Content_inactive_Text_green, t.menu_Content_inactive_Text_blue),
		8, convertSetupAlpha2Alpha(t.menu_Content_inactive_alpha));

	frameBuffer->paletteGenFade(COL_MENUFOOT,
		convertSetupColor2RGB(t.menu_Foot_red, t.menu_Foot_green, t.menu_Foot_blue),
		convertSetupColor2RGB(t.menu_Foot_Text_red, t.menu_Foot_Text_green, t.menu_Foot_Text_blue),
		8, convertSetupAlpha2Alpha(t.menu_Foot_alpha));

	frameBuffer->paletteGenFade(COL_INFOBAR,
		convertSetupColor2RGB(t.infobar_red, t.infobar_green, t.infobar_blue),
		convertSetupColor2RGB(t.infobar_Text_red, t.infobar_Text_green, t.infobar_Text_blue),
		8, convertSetupAlpha2Alpha(t.infobar_alpha));

	frameBuffer->paletteGenFade(COL_SHADOW,
		convertSetupColor2RGB(int(t.shadow_red), int(t.shadow_green), int(t.shadow_blue)),
		convertSetupColor2RGB(t.shadow_red, t.shadow_green, t.shadow_blue),
		8, convertSetupAlpha2Alpha(t.shadow_alpha));

	frameBuffer->paletteGenFade(COL_INFOBAR_CASYSTEM,
		convertSetupColor2RGB(t.infobar_casystem_red, t.infobar_casystem_green, t.infobar_casystem_blue),
		convertSetupColor2RGB(t.infobar_Text_red, t.infobar_Text_green, t.infobar_Text_blue),
		8, convertSetupAlpha2Alpha(t.infobar_casystem_alpha));

	frameBuffer->paletteGenFade(COL_COLORED_EVENTS_INFOBAR,
		convertSetupColor2RGB(t.infobar_red, t.infobar_green, t.infobar_blue),
		convertSetupColor2RGB(t.colored_events_red, t.colored_events_green, t.colored_events_blue),
		8, convertSetupAlpha2Alpha(t.infobar_alpha));

	frameBuffer->paletteGenFade(COL_COLORED_EVENTS_CHANNELLIST,
		convertSetupColor2RGB(int(t.menu_Content_red * 0.6), int(t.menu_Content_green * 0.6), int(t.menu_Content_blue * 0.6)),
		convertSetupColor2RGB(t.colored_events_red, t.colored_events_green, t.colored_events_blue),
		8, convertSetupAlpha2Alpha(t.infobar_alpha));

	frameBuffer->paletteGenFade(COL_PROGRESSBAR,
		convertSetupColor2RGB(t.progressbar_passive_red, t.progressbar_passive_green, t.progressbar_passive_blue),
		convertSetupColor2RGB(t.progressbar_active_red, t.progressbar_active_green, t.progressbar_active_blue),
		8, convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// ##### TEXT COLORS #####
	// COL_COLORED_EVENTS_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 0,
		convertSetupColor2RGB(t.colored_events_red, t.colored_events_green, t.colored_events_blue),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_INFOBAR_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 1,
		convertSetupColor2RGB(t.infobar_Text_red, t.infobar_Text_green, t.infobar_Text_blue),
		convertSetupAlpha2Alpha(t.infobar_alpha));

	// COL_MENUFOOT_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 2,
		convertSetupColor2RGB(t.menu_Foot_Text_red, t.menu_Foot_Text_green, t.menu_Foot_Text_blue),
		convertSetupAlpha2Alpha(t.menu_Foot_alpha));

	// COL_MENUHEAD_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 3,
		convertSetupColor2RGB(t.menu_Head_Text_red, t.menu_Head_Text_green, t.menu_Head_Text_blue),
		convertSetupAlpha2Alpha(t.menu_Head_alpha));

	// COL_MENUCONTENT_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 4,
		convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENT_TEXT_PLUS_1
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 5,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue), -16),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENT_TEXT_PLUS_2
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 6,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue), -32),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENT_TEXT_PLUS_3
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 7,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue), -48),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENTDARK_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 8,
		convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENTDARK_TEXT_PLUS_1
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 9,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue), -52),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENTDARK_TEXT_PLUS_2
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 10,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Text_red, t.menu_Content_Text_green, t.menu_Content_Text_blue), -60),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_MENUCONTENTSELECTED_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 11,
		convertSetupColor2RGB(t.menu_Content_Selected_Text_red, t.menu_Content_Selected_Text_green, t.menu_Content_Selected_Text_blue),
		convertSetupAlpha2Alpha(t.menu_Content_Selected_alpha));

	// COL_MENUCONTENTSELECTED_TEXT_PLUS_1
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 12,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Selected_Text_red, t.menu_Content_Selected_Text_green, t.menu_Content_Selected_Text_blue), -16),
		convertSetupAlpha2Alpha(t.menu_Content_Selected_alpha));

	// COL_MENUCONTENTSELECTED_TEXT_PLUS_2
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 13,
		changeBrightnessRGBRel(convertSetupColor2RGB(t.menu_Content_Selected_Text_red, t.menu_Content_Selected_Text_green, t.menu_Content_Selected_Text_blue), -32),
		convertSetupAlpha2Alpha(t.menu_Content_Selected_alpha));

	// COL_MENUCONTENTINACTIVE_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 14,
		convertSetupColor2RGB(t.menu_Content_inactive_Text_red, t.menu_Content_inactive_Text_green, t.menu_Content_inactive_Text_blue),
		convertSetupAlpha2Alpha(t.menu_Content_inactive_alpha));

	// COL_INFOCLOCK_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 15,
		convertSetupColor2RGB(t.clock_Digit_red, t.clock_Digit_green, t.clock_Digit_blue),
		convertSetupAlpha2Alpha(t.clock_Digit_alpha));

	// COL_PROGRESSBAR_ACTIVE
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 16,
		convertSetupColor2RGB(t.progressbar_active_red, t.progressbar_active_green, t.progressbar_active_blue),
		convertSetupAlpha2Alpha(t.menu_Content_alpha));

	// COL_CHANNELLIST_DESCRIPTION_TEXT
	frameBuffer->paletteSetColor(COL_NEUTRINO_TEXT + 22,
		convertSetupColor2RGB(t.channellist_Description_Text_red, t.channellist_Description_Text_green, t.channellist_Description_Text_blue),
		convertSetupAlpha2Alpha(t.channellist_Description_Text_alpha));

	frameBuffer->paletteSet();
}

bool CColorSetupNotifier::changeNotify(const neutrino_locale_t, void *)
{
	setPalette();
	return false;
}

bool CAudioSetupNotifier::changeNotify(const neutrino_locale_t OptionName, void *)
{
	//printf("notify: %d\n", OptionName);
#if 0
	// FIXME to do ? manual audio delay
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_PCMOFFSET))
	{
	}
#endif
	if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_ANALOG_MODE))
	{
		g_Zapit->setAudioMode(g_settings.audio_AnalogMode);
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_ANALOG_OUT))
	{
		audioDecoder->EnableAnalogOut(g_settings.analog_out ? true : false);
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_AC3))
	{
		audioDecoder->SetHdmiDD(g_settings.ac3_pass ? true : false);
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_DTS))
	{
		audioDecoder->SetSpdifDD(g_settings.dts_pass ? true : false);
#else
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_HDMI_DD))
	{
		audioDecoder->SetHdmiDD((HDMI_ENCODED_MODE) g_settings.hdmi_dd);
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_SPDIF_DD))
	{
		audioDecoder->SetSpdifDD(g_settings.spdif_dd ? true : false);
#endif
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIOMENU_AVSYNC))
	{
		videoDecoder->SetSyncMode((AVSYNC_TYPE)g_settings.avsync);
		audioDecoder->SetSyncMode((AVSYNC_TYPE)g_settings.avsync);
		videoDemux->SetSyncMode((AVSYNC_TYPE)g_settings.avsync);
		audioDemux->SetSyncMode((AVSYNC_TYPE)g_settings.avsync);
		pcrDemux->SetSyncMode((AVSYNC_TYPE)g_settings.avsync);
	}
	else if (ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIO_SRS_ALGO) ||
		ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIO_SRS_NMGR) ||
		ARE_LOCALES_EQUAL(OptionName, LOCALE_AUDIO_SRS_VOLUME))
	{
		audioDecoder->SetSRS(g_settings.srs_enable, g_settings.srs_nmgr_enable, g_settings.srs_algo, g_settings.srs_ref_volume);
	}
	return false;
}

// used in ./gui/osd_setup.cpp:
bool CFontSizeNotifier::changeNotify(const neutrino_locale_t, void *)
{
	CHintBox hintBox(LOCALE_MESSAGEBOX_INFO, g_Locale->getText(LOCALE_FONTSIZE_HINT));
	hintBox.paint();

	CNeutrinoApp::getInstance()->SetupFonts(CNeutrinoFonts::FONTSETUP_NEUTRINO_FONT);

	hintBox.hide();
	// recalculate infoclock/muteicon/volumebar
	CVolumeHelper::getInstance()->refresh();
	return true;
}

int CSubtitleChangeExec::exec(CMenuTarget * /*parent*/, const std::string &actionKey)
{
	printf("CSubtitleChangeExec::exec: action %s\n", actionKey.c_str());
	if (actionKey == "off")
	{
		tuxtx_stop_subtitle();
		dvbsub_stop();
		return menu_return::RETURN_EXIT;
	}
	if (!strncmp(actionKey.c_str(), "DVB", 3))
	{
		char const *pidptr = strchr(actionKey.c_str(), ':');
		int pid = atoi(pidptr + 1);
		tuxtx_stop_subtitle();
		dvbsub_pause();
		dvbsub_start(pid);
	}
	else
	{
		char const *ptr = strchr(actionKey.c_str(), ':');
		ptr++;
		int pid = atoi(ptr);
		ptr = strchr(ptr, ':');
		ptr++;
		int page = strtol(ptr, NULL, 16);
		ptr = strchr(ptr, ':');
		ptr++;
		printf("CSubtitleChangeExec::exec: TTX, pid %x page %x lang %s\n", pid, page, ptr);
		tuxtx_stop_subtitle();
		tuxtx_set_pid(pid, page, ptr);
		dvbsub_stop();
		tuxtx_main(pid, page);
	}
	return menu_return::RETURN_EXIT;
}

int CNVODChangeExec::exec(CMenuTarget *parent, const std::string &actionKey)
{
	//printf("CNVODChangeExec exec: %s\n", actionKey.c_str());
	unsigned sel = atoi(actionKey.c_str());
	g_RemoteControl->setSubChannel(sel);

	parent->hide();
	g_InfoViewer->showSubchan();
	return menu_return::RETURN_EXIT;
}

int CMoviePluginChangeExec::exec(CMenuTarget *parent, const std::string &actionKey)
{
	if (parent)
		parent->hide();

	if (actionKey == "---")
	{
		setSettingsText(g_settings.movieplayer_plugin, actionKey);
	}
	else
	{
		int sel = atoi(actionKey.c_str());
		if (sel >= 0)
			setSettingsText(g_settings.movieplayer_plugin, g_Plugins->getName(sel));
	}

	return menu_return::RETURN_EXIT;
}

long CNetAdapter::mac_addr_sys(u_char *addr) // only for function getMacAddr()
{
	struct ifreq ifr;
	struct ifreq *IFR;
	struct ifconf ifc;
	char buf[1024];
	int s, i;
	int ok = 0;
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s == -1)
	{
		return -1;
	}

	ifc.ifc_len = sizeof(buf);
	ifc.ifc_buf = buf;
	ioctl(s, SIOCGIFCONF, &ifc);
	IFR = ifc.ifc_req;
	for (i = ifc.ifc_len / sizeof(struct ifreq); --i >= 0; IFR++)
	{
		strcpy(ifr.ifr_name, IFR->ifr_name);
		if (ioctl(s, SIOCGIFFLAGS, &ifr) == 0)
		{
			if (!(ifr.ifr_flags & IFF_LOOPBACK))
			{
				if (ioctl(s, SIOCGIFHWADDR, &ifr) == 0)
				{
					ok = 1;
					break;
				}
			}
		}
	}
	close(s);
	if (ok)
	{
		memmove(addr, ifr.ifr_hwaddr.sa_data, 6);
	}
	else
	{
		return -1;
	}
	return 0;
}

std::string CNetAdapter::getMacAddr(void)
{
	long stat;
	u_char addr[6];
	stat = mac_addr_sys(addr);
	if (stat == 0)
	{
		std::stringstream mac_tmp;
		for (int i = 0; i < 6; ++i)
			mac_tmp << std::hex << std::setfill('0') << std::setw(2) << (int)addr[i] << ':';
		return mac_tmp.str().substr(0, 17);
	}
	else
	{
		printf("[neutrino] eth-id not detected...\n");
		return "";
	}
}

static std::string getZoneinfoPath(const std::string &zone)
{
	const std::string standard = std::string(TARGET_PREFIX) + "/usr/share/zoneinfo/" + zone;
	if (!access(standard.c_str(), R_OK))
		return standard;

	const std::string legacy = std::string(TARGET_PREFIX) + "/share/zoneinfo/" + zone;
	if (!access(legacy.c_str(), R_OK))
		return legacy;

	return standard;
}

bool CTZChangeNotifier::changeNotify(const neutrino_locale_t, void *Data)
{
	bool found = false;
	std::string name, zoneinfo, zone;
	printf("CTZChangeNotifier::changeNotify: %s\n", (char *) Data);

	xmlDocPtr parser = parseXmlFile("/etc/timezone.xml");
	if (parser != NULL)
	{
		xmlNodePtr search = xmlDocGetRootElement(parser);
		search = xmlChildrenNode(search);
		while (search)
		{
			if (!strcmp(xmlGetName(search), "zone"))
			{
				const char *nptr = xmlGetAttribute(search, "name");
				if (nptr)
					name = nptr;

				if (g_settings.timezone == name)
				{
					const char *zptr = xmlGetAttribute(search, "zone");
					if (zptr)
						zone = zptr;
					zoneinfo = getZoneinfoPath(zone);
					if (!access(zoneinfo.c_str(), R_OK))
						found = true;
					else
						dprintf(DEBUG_NORMAL, "[CTZChangeNotifier] [%s - %d] %s not found\n", __func__, __LINE__, zoneinfo.c_str());
					break;
				}
			}
			search = xmlNextNode(search);
		}
		xmlFreeDoc(parser);
	}
	if (found)
	{
		printf("Timezone: %s -> %s\n", name.c_str(), zone.c_str());
		std::string cmd = zoneinfo;
		printf("symlink %s to /etc/localtime\n", cmd.c_str());
		if (unlink("/etc/localtime"))
			perror("unlink failed");
		if (symlink(cmd.c_str(), "/etc/localtime"))
			perror("symlink failed");
		// for yocto tzdata compatibility
		FILE *f = fopen("/etc/timezone", "w");
		if (f)
		{
			fprintf(f, "%s\n", zone.c_str());
			fclose(f);
		}
#ifdef __UCLIBC__
		const char *tzif_rule = get_tzif_rule(cmd.c_str());
		if (tzif_rule == NULL)
			return false;
		f = fopen("/etc/TZ", "w");
		if (f)
		{
			fprintf(f, "%s\n", tzif_rule);
			fclose(f);
		}
		cmd = tzif_rule;
#else
		cmd = ":" + zone;
#endif
		setenv("TZ", cmd.c_str(), 1);
		tzset();
	}

	return false;
}

extern Zapit_config zapitCfg;

int CDataResetNotifier::exec(CMenuTarget * /*parent*/, const std::string &actionKey)
{
	bool delete_all = (actionKey == "all");
	bool delete_chan = (actionKey == "channels") || delete_all;
	bool delete_set = (actionKey == "settings") || delete_all;
	bool delete_removed = (actionKey == "delete_removed");
	neutrino_locale_t msg = delete_all ? LOCALE_RESET_ALL : delete_chan ? LOCALE_RESET_CHANNELS : LOCALE_RESET_SETTINGS;
	int ret = menu_return::RETURN_REPAINT;

	// no need to confirm if we only remove deleted channels
	if (!delete_removed)
	{
		int result = ShowMsg(msg, g_Locale->getText(LOCALE_RESET_CONFIRM), CMsgBox::mbrNo, CMsgBox::mbYes | CMsgBox::mbNo);
		if (result != CMsgBox::mbrYes)
			return true;
	}

	if (delete_all)
	{
		/* The reboot at the end asks the user while something is recorded
		   (ExitRun), and a No there would leave the box running with its
		   settings gone: a recording refuses the reset before that. A
		   timeshift does not, it is stopped here as it is there. */
		if (CRecordManager::getInstance()->RecordingStatus() && !CRecordManager::getInstance()->TimeshiftOnly())
		{
			DisplayErrorMessage(g_Locale->getText(LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING));
			return ret;
		}
		CRecordManager::getInstance()->StopAutoRecord();

		my_system(3, "/bin/sh", "-c", "rm -f " ZAPITDIR "/*.conf");
		CServiceManager::getInstance()->SatelliteList().clear();
		CZapit::getInstance()->LoadSettings();
		CZapit::getInstance()->GetConfig(zapitCfg);
#ifdef BOXMODEL_CST_HD2
		// flag file to erase /var partition on factory reset
		// will be done by init scripts
		FILE *fp = fopen("/var_init/etc/.reset", "w");
		if (fp)
			fclose(fp);
#endif
		ret = menu_return::RETURN_EXIT_ALL;
	}
	if (delete_set)
	{
		unlink(NEUTRINO_SETTINGS_FILE);
		//unlink(NEUTRINO_SCAN_SETTINGS_FILE);
		CNeutrinoApp::getInstance()->loadSetup(NEUTRINO_SETTINGS_FILE);
		CNeutrinoApp::getInstance()->saveSetup(NEUTRINO_SETTINGS_FILE);
		//CNeutrinoApp::getInstance()->loadColors(NEUTRINO_SETTINGS_FILE);
		CNeutrinoApp::getInstance()->SetupFonts();
		CColorSetupNotifier::setPalette();
		CVFD::getInstance()->setlcdparameter();
		CFrameBuffer::getInstance()->Clear();
	}
	if (delete_chan)
	{
		my_system(3, "/bin/sh", "-c", "rm -f " ZAPITDIR "/*.xml");
		g_Zapit->reinitChannels();
	}
	if (delete_removed)
	{
		CHintBox chb(LOCALE_MESSAGEBOX_INFO, g_Locale->getText(LOCALE_SERVICEMENU_RELOAD_HINT));
		chb.paint();
		CServiceManager::getInstance()->SaveServices(true, false, true);
		g_Zapit->reinitChannels();
		chb.hide();
	}
	if (delete_all)
	{
		/* The web server's login, its tokens and its port go with the
		   settings, and the next start draws a new first password. After the
		   saves above, and with none behind it that would put a file back
		   before the reboot. The reboot is posted last: a message window takes
		   what was posted before it opened. */
		coreapi::SettingsWrite::freeze();
		if (!httpd::removeConfigFiles(HTTPD_SERVER_FILE, HTTPD_ACCESS_FILE, HTTPD_ACCESS_FORMER_FILE))
			DisplayErrorMessage(g_Locale->getText(LOCALE_NETWORKMENU_HTTPD_RESET_PASSWORD_FAILED));
		g_RCInput->postMsg(NeutrinoMessages::REBOOT, 0);
	}
	return ret;
}

#if HAVE_CST_HARDWARE
void CFanControlNotifier::setSpeed(unsigned int speed)
{
	printf("FAN Speed %d\n", speed);
#ifndef BOXMODEL_CST_HD2
	int cfd = open("/dev/cs_control", O_RDONLY);
	if (cfd < 0)
	{
		perror("Cannot open /dev/cs_control");
		return;
	}
	if (ioctl(cfd, IOC_CONTROL_PWM_SPEED, speed) < 0)
		perror("IOC_CONTROL_PWM_SPEED");

	close(cfd);
#endif
}

bool CFanControlNotifier::changeNotify(const neutrino_locale_t, void *data)
{
	unsigned int speed = * (int *) data;
	setSpeed(speed);
	return false;
}
#else
void CFanControlNotifier::setSpeed(unsigned int)
{
}

bool CFanControlNotifier::changeNotify(const neutrino_locale_t, void *)
{
	return false;
}
#endif

bool CCpuFreqNotifier::changeNotify(const neutrino_locale_t, void *data)
{
	extern cCpuFreqManager *cpuFreq;
	int freq = * (int *) data;

	printf("CCpuFreqNotifier: %d Mhz\n", freq);
	freq *= 1000 * 1000;

	if (cpuFreq)
		cpuFreq->SetCpuFreq(freq);
	return false;
}

extern CMenuOptionChooser::keyval_ext VIDEOMENU_VIDEOMODE_OPTIONS[];
bool CAutoModeNotifier::changeNotify(const neutrino_locale_t /*OptionName*/, void * /*data*/)
{
	int i;
	int modes[VIDEO_STD_MAX + 1];

	memset(modes, 0, sizeof(modes));

	for (i = 0; i < VIDEOMENU_VIDEOMODE_OPTION_COUNT; i++)
	{
		if (VIDEOMENU_VIDEOMODE_OPTIONS[i].key < 0) // not available on this platform
			continue;
		if (VIDEOMENU_VIDEOMODE_OPTIONS[i].key >= VIDEO_STD_MAX)
		{
			// this must not happen
			printf("CAutoModeNotifier::changeNotify VIDEOMODE_OPTIONS[%d].key = %d (>= %d)\n",
				i, VIDEOMENU_VIDEOMODE_OPTIONS[i].key, VIDEO_STD_MAX);
			continue;
		}
#ifdef BOXMODEL_CST_HD2
		for (i = 0; i < VIDEOMENU_VIDEOMODE_OPTION_COUNT; i++)
		{
			// A slot this box does not draw has no mode to set.
			if (VIDEOMENU_VIDEOMODE_OPTIONS[i].key < 0)
				continue;
			modes[VIDEOMENU_VIDEOMODE_OPTIONS[i].key] = g_settings.enabled_auto_modes[i];
		}
#else
		modes[VIDEOMENU_VIDEOMODE_OPTIONS[i].key] = g_settings.enabled_video_modes[i];
#endif
	}
	videoDecoder->SetAutoModes(modes);
	return false;
}
