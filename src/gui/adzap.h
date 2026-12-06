/*
	adzap.h

	(C) 2012-2013 by martii
	(C) 2016 Sven Hoefer (svenhoefer)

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

#ifndef __adzap__
#define __adzap__

#include "widget/menue.h"
#include <zapit/channel.h>
#include <system/localize.h>
#include <string>
#include <semaphore.h>
#include <pthread.h>
#include <driver/neutrino_msg_t.h>
#include <OpenThreads/Mutex>

class CAdZapMenu: public CMenuTarget, CChangeObserver
{
	private:
		/* what the worker asks the GUI to do, posted as EVT_ADZAP */
		enum { DUE_NONE = 0, DUE_ANNOUNCE = 1, DUE_ZAPBACK = 2 };
		CFrameBuffer * frameBuffer;
		int width;
		/* guards what the worker shares with the GUI: armed, alerted,
		   monitor, due, stopping, zapBackTime, monitorLifeTime, channelId
		   and channelName */
		OpenThreads::Mutex mutex;
		bool armed;
		bool alerted;
		bool monitor;
		/* the action posted to the GUI and not yet taken; posted again
		   each second until the GUI takes it */
		int due;
		bool stopping;
		struct timespec zapBackTime;
		std::string channelName;
		CMenuForwarder *forwarders[9];
		CMenuOptionNumberChooser *nc;
		CChannelEventList evtlist;
		struct timespec monitorLifeTime;
		t_channel_id channelId;
		sem_t sem;
		pthread_t thread;
		bool thread_started;
		CAdZapMenu();
		void Init();
		time_t getMonitorLifeTime();
		void ShowMenu();
		/* with the mutex held */
		void Update();
		void Run(void);
		/* with the mutex held */
		void WriteData(const struct timespec &now);
		void RemoveData(void);
		void TakeDue(int what);
		static void *Run(void *arg);
	public:
		static CAdZapMenu *getInstance();
		int exec(CMenuTarget * parent, const std::string & actionKey);
		bool changeNotify(const neutrino_locale_t, void * data);
		bool isActive();
		void Zap_On_Activation(t_channel_id channel_id);
		/* takes EVT_ADZAP: shows the announcement or zaps back */
		static int handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data);
		/* ends the worker; at exit, before the channel lists go */
		static void Stop();
};
#endif // __adzap__
