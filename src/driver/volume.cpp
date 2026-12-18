/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	volume bar - Neutrino-GUI
	Copyright (C) 2011-2013 M. Liebmann (micha-bbg)
	Copyright (C) 2012,2013 Stefan Seyfried

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public
	License along with this program; if not, write to the
	Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
	Boston, MA  02110-1301, USA.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <global.h>
#include <neutrino.h>
#include <coreapi/osd.h>
#include <gui/infoclock.h>
#include <gui/keybind_setup.h>
#include <system/debug.h>
#include <audio_hal.h>
#include <video_hal.h>
#include <system/settings.h>
#include <system/helpers.h>
#include <daemonc/remotecontrol.h>
#include <driver/display.h>
#include <driver/volume.h>
#include <driver/display.h>
#include <gui/audiomute.h>
#include <gui/mediaplayer.h>
#include <zapit/zapit.h>

#include <mutex>

// VOLUME_SCRIPT should be handled as a controlscript
#define VOLUME_SCRIPT CONFIGDIR "/volume.sh"

extern CRemoteControl *g_RemoteControl;
extern cAudio *audioDecoder;
extern CVolume *g_volume;

std::atomic<bool> CVolume::cecRoute(false);
bool CVolume::cecLink(false);
bool CVolume::cecVia(false);
int CVolume::boxVolume(0);
/* the route with the level that goes with it, which the settings are saved
   from on other threads as well */
static std::mutex levelLock;

CVolume::CVolume()
{
	frameBuffer = CFrameBuffer::getInstance();
	volscale = NULL;
	mute_ax = 0;
	mute_ay = 0;
	mute_dx = 0;
	mute_dy = 0;
	m_mode = CNeutrinoApp::getInstance()->getMode();
	channel_id = 0;
	apid = 0;
}

CVolume::~CVolume()
{
	delete volscale;
}

CVolume *CVolume::getInstance()
{
	static CVolume *Volume = NULL;
	if (!Volume)
		Volume = new CVolume();
	return Volume;
}

bool CVolume::viaCec()
{
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	/* The destination stays in the settings while CEC is off, and a key
	   handed to the closed link reaches no device. */
	return g_settings.hdmi_cec_mode != VIDEO_HDMI_CEC_MODE_OFF && g_settings.hdmi_cec_volume;
#else
	return false;
#endif
}

bool CVolume::toCec()
{
	return cecRoute;
}

int CVolume::ownVolume()
{
	std::lock_guard<std::mutex> lock(levelLock);
	return toCec() ? boxVolume : g_settings.current_volume;
}

/* Whether the device volume and mute go to answers, as libstb-hal heard it,
   with wait after asking it if nothing was heard. A device not heard yet
   counts as silent, so that the box never plays at 100 for one that answers
   late or not at all; volume and mute go to it once it answers
   (cecRequest). A build without the CEC volume path hears no device. */
static bool cecAnswers(bool wait)
{
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	hdmi_cec *cec = hdmi_cec::getInstance();
	return (wait ? cec->AwaitAudioState(500) : cec->GetAudioState()) == VIDEO_HDMI_CEC_AUDIO_ANSWERS;
#else
	(void) wait;
	return false;
#endif
}

void CVolume::followCecLink(bool open)
{
	cecLink = open;
	followCecRoute();
}

/* Called where the CEC settings have just reached libstb-hal, so that volume
   and mute move with the CEC link and not with a setting the link has not
   taken up. Over a link libstb-hal could not open a key would reach no
   device, so they stay on the box then. */
void CVolume::followCecRoute()
{
	cecVia = viaCec();
	followCecAnswer(true);
}

/* Also called where the device may have begun or stopped answering: on its
   word from libstb-hal, before a volume or mute key, on leaving standby. A
   device not heard yet, or found silent, leaves volume and mute on the box
   until it answers. The side that takes over starts from what the
   box really does. Under the device, which sets the loudness, the box plays
   at 100, and at its own level otherwise, which it keeps aside meanwhile;
   zapit still scales either by the volume percentage of the audio stream.
   The level goes with the route also at the start. Back on the box, the mute
   shown is the box's own, read from the decoder itself, as a request over
   the zapit socket that fails still returns a value. On to the device, the
   box is unmuted: the device's mute key turns its mute around, the box takes
   the device for unmuted, and a box left muted would keep it silent. The
   unmute goes to zapit without asking the decoder first, which does not show
   a mute zapit has yet to carry out; zapit carries its commands out in turn.
   Back on the box before zapit has carried out that unmute, the decoder still
   shows the earlier mute, and the box restates it: muted again, as before
   the device took over, and shown so. At the start the volume control is
   made later and sets the mute itself. */
void CVolume::followCecAnswer(bool wait)
{
	// the device asked last, so that the box waits for it only where the route goes to it
	const bool route = cecLink && cecVia && cecAnswers(wait);
	if (route == cecRoute)
		return;
	{
		std::lock_guard<std::mutex> lock(levelLock);
		if (route)
		{
			boxVolume = g_settings.current_volume;
			g_settings.current_volume = 100;
		}
		else
			g_settings.current_volume = boxVolume;
		// before the hand-over, as AudioMute asks for the route
		cecRoute = route;
	}
	CZapit::getInstance()->SetVolume(g_settings.current_volume);
	if (!g_volume)
		return;
	// the level on the display, set as at the start
	if (g_info.hw_caps->display_has_statusline)
		CVFD::getInstance()->showVolume(g_settings.current_volume, false);
	else
		CVFD::getInstance()->setVolume(g_settings.current_volume);
	coreapi::osd::announceVolume(CZapit::getInstance()->GetVolume());

	CNeutrinoApp *neutrino = CNeutrinoApp::getInstance();
	if (cecRoute)
	{
		g_Zapit->muteAudio(false);
		if (neutrino->isMuted())
		{
			// with the flag cleared first, AudioMute sends no key to the device
			neutrino->setCurrentMuted(0);
			CAudioMute::getInstance()->AudioMute(0, true);
			coreapi::osd::announceMute(0);
		}
	}
	else
		CAudioMute::getInstance()->AudioMute(audioDecoder->getMuteStatus(), true);
}

void CVolume::setvol(int vol)
{
	CZapit::getInstance()->SetVolume(vol);
	// The clamped level, which is what a reader gets back.
	coreapi::osd::announceVolume(CZapit::getInstance()->GetVolume());
}

/* The level a client of the box asks for. While the device takes volume and
   mute the box stays at 100, as it does for the scripts, and the client hears
   the level the box plays at. */
void CVolume::setVolumeExt(int vol)
{
	if (toCec())
	{
		coreapi::osd::announceVolume(CZapit::getInstance()->GetVolume());
		return;
	}
	g_settings.current_volume = vol;
	CZapit::getInstance()->SetVolume(vol);
	CVFD::getInstance()->showVolume(vol);
	coreapi::osd::announceVolume(CZapit::getInstance()->GetVolume());
	if (CNeutrinoApp::getInstance()->isMuted() && vol > 0)
		CAudioMute::getInstance()->AudioMute(false, true);
}

void CVolume::setVolume(const neutrino_msg_t key)
{
	if (!g_RCInput) // don't die...
		return;

	int mode = CNeutrinoApp::getInstance()->getMode();
	if (mode == NeutrinoModes::mode_standby)
		return;

	neutrino_msg_t msg = key;
	static bool do_vol = true; // false if volume is handled by VOLUME_SCRIPT

	if (msg <= CRCInput::RC_MaxRC)
	{
		if (m_mode != mode)
		{
			m_mode = mode;
			setVolume(msg);
			return;
		}
	}

	// a device that began or stopped answering since the last key
	followCecAnswer(false);
	hideVolscale();
	showVolscale();

	neutrino_msg_data_t data = 0;
	uint64_t timeoutEnd = 0;
	bool routed = toCec();
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	if (toCec())
		g_settings.current_volume = hdmi_cec::getInstance()->GetVolume();
#endif
	int vol = g_settings.current_volume;

	do
	{
		if (msg <= CRCInput::RC_MaxRC)
		{
			bool sub_chan_keybind = g_settings.mode_left_right_key_tv == SNeutrinoSettings::VOLUME
				&& g_RemoteControl && g_RemoteControl->subChannels.size() < 1;
			if ((msg == (neutrino_msg_t) g_settings.key_volumeup || msg == (neutrino_msg_t) g_settings.key_volumedown) ||
				(sub_chan_keybind && (msg == CRCInput::RC_right || msg == CRCInput::RC_left)))
			{
				int dir = (msg == (neutrino_msg_t) g_settings.key_volumeup || msg == CRCInput::RC_right) ? 1 : -1;
				followCecAnswer(false);
				if (my_system(2, VOLUME_SCRIPT, dir > 0 ? "up" : "down") == 0)
				{
					do_vol = false;
					// clear all repeated events
					neutrino_msg_t tmp = msg;
					while (msg == tmp)
						g_RCInput->getMsg(&tmp, &data, 0);
					/* back to the front: it came before what is queued */
					if (tmp != CRCInput::RC_timeout)
						g_RCInput->putMsgBack(tmp, data);
				}
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
				else if (toCec())
				{
					(dir > 0) ? hdmi_cec::getInstance()->vol_up() : hdmi_cec::getInstance()->vol_down();
					do_vol = false;
					g_settings.current_volume = hdmi_cec::getInstance()->GetVolume();
					printf("Volume: %d\n", g_settings.current_volume);
				}
#endif
				else
					do_vol = true;

				if (CNeutrinoApp::getInstance()->isMuted() && (dir > 0 || g_settings.current_volume > 0))
				{
					hideVolscale();
					if (do_vol)
					{
						CAudioMute::getInstance()->AudioMute(false, true);
						setVolume(msg);
						return;
					}
				}

				if (do_vol && !CNeutrinoApp::getInstance()->isMuted())
				{
					// current_volume is char, we need signed to catch v < 0
					int v = g_settings.current_volume;
					v += dir * g_settings.current_volume_step;
					if (v > 100)
						v = 100;
					else if (v < 1)
					{
						v = 0;
						g_settings.current_volume = 0;
						if (g_settings.show_mute_icon)
						{
							hideVolscale();
							CAudioMute::getInstance()->AudioMute(true, true);
							setVolume(msg);
							return;
						}
					}
					g_settings.current_volume = v;
#ifdef ENABLE_GRAPHLCD
					cGLCD::ShowVolume(true);
#endif
				}
			}
			else if (CNeutrinoApp::getInstance()->backKey(msg))
				break;
			else
			{
				g_RCInput->postMsg(msg, data);
				break;
			}

			if (do_vol)
				setvol(g_settings.current_volume);

			timeoutEnd = CRCInput::calcTimeoutEnd(g_settings.timing[SNeutrinoSettings::TIMING_VOLUMEBAR]);
		}
		else if (msg == NeutrinoMessages::EVT_VOLCHANGED)
		{
			timeoutEnd = CRCInput::calcTimeoutEnd(g_settings.timing[SNeutrinoSettings::TIMING_VOLUMEBAR]);
		}
		else
		{
			const int res = CNeutrinoApp::getInstance()->handleMsg(msg, data);
			if (res & messages_return::unhandled)
			{
				g_RCInput->postMsg(msg, data);
				break;
			}
			if (res & messages_return::cancel_all)
				break;
		}

		// the bar shows the box's own volume only
		if (toCec() != routed)
		{
			routed = toCec();
			hideVolscale();
			showVolscale();
		}
		if (volscale)
		{
			if (vol != g_settings.current_volume)
			{
				vol = g_settings.current_volume;
				volscale->paint();
			}
		}

		CVFD::getInstance()->showVolume(g_settings.current_volume);
		if (msg != CRCInput::RC_timeout)
		{
			/* a message held for the bouquet editors below closes the bar;
			   asked here, after what was read is handled */
			if (CNeutrinoApp::getInstance()->systemMsgWaiting())
				break;
			g_RCInput->getMsgAbsoluteTimeout(&msg, &data, &timeoutEnd, true);
		}
	}
	while (msg != CRCInput::RC_timeout);

#ifdef ENABLE_GRAPHLCD
	cGLCD::ShowVolume(false);
#endif
	hideVolscale();
}

bool CVolume::hideVolscale()
{
	bool ret = false;
	if (volscale)
	{
		if (volscale->isPainted())
		{
			volscale->hide();
			ret = true;
		}
		delete volscale;
		volscale = NULL;
	}
	return ret;
}

void CVolume::showVolscale()
{
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	if (toCec())
		return;
#endif

	if (volscale == NULL)
	{
		volscale = new CVolumeBar();
		volscale->paint();
	}
}

bool CVolume::changeNotify(const neutrino_locale_t OptionName, void *data)
{
	bool ret = false;
	if (ARE_LOCALES_EQUAL(OptionName, NONEXISTANT_LOCALE))
	{
		int percent = *(int *) data;
		int vol = CZapit::getInstance()->GetVolume();

		// keep resulting volume = (vol * percent)/100 not more than 115
		if (vol * percent > 11500)
			percent = 11500 / vol;

		printf("CVolume::changeNotify: percent %d\n", percent);
		CZapit::getInstance()->SetPidVolume(channel_id, apid, percent);
		CZapit::getInstance()->SetVolumePercent(percent);
		*(int *) data = percent;
	}
	return ret;
}
