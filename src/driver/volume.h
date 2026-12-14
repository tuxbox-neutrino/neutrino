/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	volume bar - Neutrino-GUI
	Copyright (C) 2011-2013 M. Liebmann (micha-bbg)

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

#ifndef __CVOLUME__
#define __CVOLUME__

#include <atomic>

#include <gui/volumebar.h>

class CFramebuffer;
class CVolume : public CChangeObserver
{
	private:
		CFrameBuffer *frameBuffer;
		CVolumeBar *volscale;

		int mute_ax, mute_ay, mute_dx, mute_dy;
		int m_mode;
		// volume adjustment variables
		t_channel_id channel_id;
		int apid;
		/* what viaCec() said when the CEC settings last reached
		   libstb-hal, over a link libstb-hal opened, while the device
		   answers, as libstb-hal last heard it; atomic, as a script may ask
		   from a thread of its own */
		static std::atomic<bool> cecRoute;
		// whether libstb-hal opened the CEC link when the mode last reached it
		static bool cecLink;
		// what viaCec() said when the CEC settings last reached libstb-hal
		static bool cecVia;
		/* the box's own level while the device takes volume and mute and
		   the box plays at 100 */
		static int boxVolume;

	public:
		CVolume();
		~CVolume();
		static CVolume *getInstance();
		/* whether the settings send volume and mute over the HDMI CEC link
		   to the device the CEC menu names rather than to the box's own
		   audio */
		static bool viaCec();
		/* whether volume and mute go over the HDMI CEC link now: viaCec() as
		   it was when the CEC settings last reached libstb-hal, if libstb-hal
		   opened the link then, and the device answers, as libstb-hal last
		   heard it */
		static bool toCec();
		/* the box's own level, which the settings save: kept aside while the
		   device takes volume and mute */
		static int ownVolume();
		/* takes up the CEC mode that has just reached libstb-hal, with its
		   answer whether the link is open, and then the route as
		   followCecRoute() does */
		static void followCecLink(bool open);
		/* takes up viaCec() where the CEC volume control has just reached
		   libstb-hal, over the link the mode left, and then the device's
		   answer as followCecAnswer(true) does */
		static void followCecRoute();
		/* takes up whether the device answers, as libstb-hal last heard it,
		   with wait after asking it if nothing was heard, and hands volume
		   and mute over to the other side when the route changed */
		static void followCecAnswer(bool wait);

		void setvol(int vol);
		void setVolume(const neutrino_msg_t key);
		void setVolumeExt(int vol);

		void SetCurrentPid(int pid) { apid = pid; }
		void SetCurrentChannel(t_channel_id id) { channel_id = id; }
		bool hideVolscale();
		void showVolscale();
		bool changeNotify(const neutrino_locale_t OptionName, void *);
};

#endif // __CVOLUME__
