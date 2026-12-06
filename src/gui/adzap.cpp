/*
	adzap.cpp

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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <global.h>
#include <neutrino.h>
#include <algorithm>
#include <gui/adzap.h>
#include <gui/widget/menue_options.h>
#include <gui/widget/hintbox.h>
#include <eitd/sectionsd.h>
#include <driver/screen_max.h>
#include <system/helpers.h>
#include <system/set_threadname.h>
#include <OpenThreads/ScopedLock>

#define ZAPBACK_ALERT_PERIOD 15 // seconds
#define ADZAP_DATA "/tmp/adzap.data"

static const struct button_label CAdZapMenuFooterButtons[] = {
	//{ NEUTRINO_ICON_BUTTON_RED,	LOCALE_ADZAP_DISABLE },
	{ NEUTRINO_ICON_BUTTON_GREEN,	LOCALE_ADZAP_ENABLE },
	{ NEUTRINO_ICON_BUTTON_BLUE,	LOCALE_ADZAP_MONITOR }
};
#define CAdZapMenuFooterButtonCount (sizeof(CAdZapMenuFooterButtons)/sizeof(button_label))

static CAdZapMenu *azm = NULL;

CAdZapMenu *CAdZapMenu::getInstance()
{
	if (!azm)
		azm = new CAdZapMenu();
	return azm;
}

CAdZapMenu::CAdZapMenu()
{
	frameBuffer = CFrameBuffer::getInstance();
	width = 35;

	sem_init(&sem, 0, 0);

	channelId = -1;
	armed = false;
	monitor = false;
	alerted = false;
	due = DUE_NONE;
	stopping = false;
	zapBackTime.tv_sec = 0;
	zapBackTime.tv_nsec = 0;
	monitorLifeTime.tv_sec = 0;
	monitorLifeTime.tv_nsec = 0;

	thread_started = (pthread_create(&thread, 0, CAdZapMenu::Run, this) == 0);
	if (!thread_started)
		fprintf(stderr, "ERROR: pthread_create(CAdZapMenu::CAdZapMenu)\n");
}

static bool sortByDateTime(const CChannelEvent & a, const CChannelEvent & b)
{
	return a.startTime < b.startTime;
}

void CAdZapMenu::Init()
{
	CChannelList *channelList = CNeutrinoApp::getInstance()->channelList;
	t_channel_id id = channelList ? channelList->getActiveChannel_ChannelID() : -1;
	std::string name;
	if(channelList)
		name = channelList->getActiveChannelName();
	evtlist.clear();
	CEitManager::getInstance()->getEventsServiceKey(id & 0xFFFFFFFFFFFFULL, evtlist);
	time_t lifeTime = 0;
	if (!evtlist.empty())
	{
		sort(evtlist.begin(), evtlist.end(), sortByDateTime);
		lifeTime = getMonitorLifeTime();
	}
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
	channelId = id;
	if(channelList)
		channelName = name;
	monitorLifeTime.tv_sec = lifeTime;
	if (!evtlist.empty())
		Update();
	printf("CAdZapMenu::%s: monitorLifeTime.tv_sec: %d\n", __func__, (uint) monitorLifeTime.tv_sec);
}

time_t CAdZapMenu::getMonitorLifeTime()
{
	if (evtlist.empty())
		return 0;

	CChannelEventList::iterator eli;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	for (eli = evtlist.begin(); eli != evtlist.end(); ++eli)
	{
		if ((u_int) eli->startTime + (u_int) eli->duration > (u_int) ts.tv_sec)
			return (uint) eli->startTime + eli->duration;
	}
	return 0;
}

void CAdZapMenu::Update()
{
	/* the user's action drops what was posted and not yet taken */
	due = DUE_NONE;
	clock_gettime(CLOCK_REALTIME, &zapBackTime);
	zapBackTime.tv_sec += g_settings.adzap_zapBackPeriod - ZAPBACK_ALERT_PERIOD;
	sem_post(&sem);
}

void *CAdZapMenu::Run(void *arg)
{
	CAdZapMenu *me = (CAdZapMenu *) arg;
	me->Run();
	return NULL;
}

/* The worker keeps the time, the monitor and the data file. The
   announcement and the zap back read keys and the channel list: it posts
   them to the GUI as EVT_ADZAP. */
void CAdZapMenu::Run()
{
	set_threadname("CAdZapMenu::Run");
	/* whether a pass compares the running channel: while the monitor
	   runs; without the monitor, once the time of an armed zap back has
	   come (mutex held) */
	auto compares = [this](const struct timespec &now)
	{
		return monitor ? monitorLifeTime.tv_sec > now.tv_sec
			: (armed && now.tv_sec >= zapBackTime.tv_sec);
	};
	/* a pass that finds only late that it compares starts over at once */
	bool again = false;
	while (true)
	{
		struct timespec ts;
		struct timespec until;
		bool poll;
		bool timed;
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			if (stopping)
				break;
			/* each second while monitoring, while the data file counts down
			   and while a posted action waits for the GUI */
			poll = monitor || due != DUE_NONE || (armed && g_settings.adzap_writeData);
			timed = armed;
			until = zapBackTime;
		}
		if (again)
			again = false;
		else if (poll)
		{
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 1;
			sem_timedwait(&sem, &ts);
		}
		else if (timed)
			sem_timedwait(&sem, &until);
		else
			sem_wait(&sem);

		/* The running channel is read only when this look says that the
		   pass compares it: under the channel lock, not under AdZap's
		   own. The look after the read decides whether the pass uses it. */
		bool compare;
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			if (stopping)
				break;
			clock_gettime(CLOCK_REALTIME, &ts);
			compare = compares(ts);
		}
		t_channel_id curChannelId = 0;
		t_channel_id epgId = 0;
		int number = 0;
		if (compare && !CNeutrinoApp::getInstance()->copyActiveChannel(curChannelId, epgId, number))
			curChannelId = 0;

		int post = DUE_NONE;
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			if (stopping)
				break;
			/* the time after the read, which may have waited for the
			   channel lock */
			clock_gettime(CLOCK_REALTIME, &ts);
			if (!compare && compares(ts))
			{
				/* set to monitor, armed anew or come due since the
				   look above */
				again = true;
				continue;
			}
			if (monitor)
			{
				if (monitorLifeTime.tv_sec > ts.tv_sec)
				{
					if (!armed && (channelId != curChannelId))
					{
						armed = true;
						zapBackTime = ts;
						zapBackTime.tv_sec += g_settings.adzap_zapBackPeriod - ZAPBACK_ALERT_PERIOD;
						alerted = false;
					}
					else if (channelId == curChannelId)
					{
						armed = false;
						alerted = false;
						due = DUE_NONE;
					}
				}
				else
				{
					monitor = false;
					armed = false;
					alerted = false;
					due = DUE_NONE;
				}
			}

			if (armed && ts.tv_sec >= zapBackTime.tv_sec)
			{
				if (!alerted)
				{
					if (channelId != curChannelId)
						due = DUE_ANNOUNCE;
					alerted = true;
					/* from this moment, as the announcement names the
					   time that is left */
					zapBackTime = ts;
					zapBackTime.tv_sec += ZAPBACK_ALERT_PERIOD;
				}
				else
				{
					alerted = false;
					armed = false;
					due = (channelId != curChannelId) ? DUE_ZAPBACK : DUE_NONE;
				}
			}
			post = due;

			if (g_settings.adzap_writeData && (monitor || armed))
				WriteData(ts);
			else
				RemoveData();
		}
		if (post != DUE_NONE)
			CNeutrinoApp::postToScreens(NeutrinoMessages::EVT_ADZAP, post);
	}
}

void CAdZapMenu::WriteData(const struct timespec &now)
{
	int zp = g_settings.adzap_zapBackPeriod;
	long int zb = armed ? zapBackTime.tv_sec + ZAPBACK_ALERT_PERIOD - now.tv_sec : 0;

	if (FILE *f = fopen(ADZAP_DATA, "w"))
	{
		fprintf(f, "%" PRIx64 "\n%s\n%d\n%d:%02d\n%ld\n%ld:%02ld\n",
				channelId,
				channelName.c_str(),
				zp,
				zp / 60, zp % 60,
				zb,
				zb / 60, zb % 60);
		fclose(f);
	}
	else
		printf("CAdZapMenu::%s: failed.\n", __func__);
}

void CAdZapMenu::RemoveData()
{
	if (access(ADZAP_DATA, F_OK) == 0)
		unlink(ADZAP_DATA);
}

bool CAdZapMenu::isActive()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
	return armed || monitor;
}

int CAdZapMenu::handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data)
{
	if (msg != NeutrinoMessages::EVT_ADZAP)
		return messages_return::unhandled;
	if (azm)
		azm->TakeDue((int) data);
	return messages_return::handled;
}

void CAdZapMenu::TakeDue(int what)
{
	t_channel_id id;
	std::string name;
	long left;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
		/* a copy posted again, or an action the user dropped since */
		if (what == DUE_NONE || due != what)
			return;
		due = DUE_NONE;
		id = channelId;
		name = channelName;
		/* the seconds up to the zap back, rounded: fewer than the alert
		   period when the GUI takes the announcement late */
		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		left = (long) (zapBackTime.tv_sec - now.tv_sec + (zapBackTime.tv_nsec - now.tv_nsec) / 1e9 + 0.5);
		if (left > ZAPBACK_ALERT_PERIOD)
			left = ZAPBACK_ALERT_PERIOD;
	}
	CChannelList *channelList = CNeutrinoApp::getInstance()->channelList;
	if (!channelList || channelList->getActiveChannel_ChannelID() == id)
		return;
	if (what == DUE_ANNOUNCE)
	{
		if (left <= 0)
			return;
		char text[1024];
		snprintf(text, sizeof(text)-1, g_Locale->getText(LOCALE_ADZAP_ANNOUNCE), (int) left, name.c_str());
		ShowHint(LOCALE_ADZAP, text);
	}
	else
		channelList->zapTo_ChannelID(id);
}

void CAdZapMenu::Stop()
{
	if (!azm || !azm->thread_started)
		return;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(azm->mutex);
		azm->stopping = true;
		azm->due = DUE_NONE;
	}
	sem_post(&azm->sem);
	pthread_join(azm->thread, NULL);
	azm->thread_started = false;
}

int CAdZapMenu::exec(CMenuTarget *parent, const std::string & actionKey)
{
	Init();

	int res = menu_return::RETURN_EXIT_ALL;
	bool marked_ok = (actionKey.length() == 1 && g_settings.adzap_zapBackPeriod == (actionKey[0] - '0') * 60);

	if (actionKey == "enable" || marked_ok)
	{
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			if (!monitor)
				armed = true;
			alerted = false;
			Update();
		}
		if (g_settings.adzap_zapOnActivation != SNeutrinoSettings::ADZAP_ZAP_OFF && CNeutrinoApp::getInstance()->channelList)
			Zap_On_Activation(CNeutrinoApp::getInstance()->channelList->getActiveChannel_ChannelID());

		return res;
	}
	if (actionKey == "disable")
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
		armed = false;
		monitor = false;
		alerted = false;
		Update();
		return res;
	}
	if (actionKey == "monitor")
	{
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			armed = false;
			monitor = true;
			alerted = false;
			if (!evtlist.empty())
				monitorLifeTime.tv_sec = getMonitorLifeTime();
			printf("CAdZapMenu::%s: monitorLifeTime.tv_sec: %d\n", __func__, (uint) monitorLifeTime.tv_sec);
			Update();
		}
		if (g_settings.adzap_zapOnActivation != SNeutrinoSettings::ADZAP_ZAP_OFF && CNeutrinoApp::getInstance()->channelList)
			Zap_On_Activation(CNeutrinoApp::getInstance()->channelList->getActiveChannel_ChannelID());
		return res;
	}
	if (actionKey == "adzap")
	{
		bool active;
		{
			OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
			active = armed || monitor;
			if (active) {
				armed = false;
				monitor = false;
				alerted = false;
				Update();
			}
		}
		if (active) {
			ShowHint(LOCALE_ADZAP, LOCALE_ADZAP_CANCEL, 450, 1);
			return res;
		}
	}
	if (actionKey.length() == 1)
	{
		g_settings.adzap_zapBackPeriod = actionKey[0] - '0';
		for (int shortcut = 1; shortcut < 10; shortcut++)
		{
			bool selected = (g_settings.adzap_zapBackPeriod == shortcut);
			forwarders[shortcut - 1]->setMarked(selected);
			forwarders[shortcut - 1]->iconName_Info_right = selected ? NEUTRINO_ICON_MARKER_DIALOG_OK : NULL;
		}
		nc->setMarked(false);
		g_settings.adzap_zapBackPeriod *= 60;
		return menu_return::RETURN_REPAINT;
	}

	if (parent)
		parent->hide();

	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
		monitor = false;
	}
	ShowMenu();

	return res;
}

void CAdZapMenu::ShowMenu()
{
	#define ADZAP_ZAP_OPTION_COUNT 3
	const CMenuOptionChooser::keyval ADZAP_ZAP_OPTIONS[ADZAP_ZAP_OPTION_COUNT] =
	{
		{ SNeutrinoSettings::ADZAP_ZAP_OFF, LOCALE_ADZAP_ZAP_OFF },
		{ SNeutrinoSettings::ADZAP_ZAP_TO_LAST, LOCALE_ADZAP_ZAP_TO_LAST_CHANNEL },
		{ SNeutrinoSettings::ADZAP_ZAP_TO_START, LOCALE_ADZAP_ZAP_TO_START_CHANNEL },
	};

	bool show_monitor = monitorLifeTime.tv_sec;

	CMenuWidget *menu = new CMenuWidget(LOCALE_ADZAP, NEUTRINO_ICON_SETTINGS, width);
	//menu->addKey(CRCInput::RC_red, this, "disable");
	menu->addKey(CRCInput::RC_green, this, "enable");
	menu->addKey(CRCInput::RC_blue, this, "monitor");
	menu->addIntroItems();

	CMenuOptionChooser *oc = new CMenuOptionChooser(LOCALE_ADZAP_WRITEDATA, &g_settings.adzap_writeData, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, true);
	oc->setHint(NEUTRINO_ICON_HINT_ADZAP, LOCALE_MENU_HINT_ADZAP_WRITEDATA);
	menu->addItem(oc);

	CMenuOptionChooser *oc_zap = new CMenuOptionChooser(LOCALE_ADZAP_ZAP, &g_settings.adzap_zapOnActivation, ADZAP_ZAP_OPTIONS, ADZAP_ZAP_OPTION_COUNT, true);
	oc_zap->setHint(NEUTRINO_ICON_HINT_ADZAP, LOCALE_MENU_HINT_ADZAP_ZAP);
	menu->addItem(oc_zap);

	menu->addItem(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_ADZAP_SWITCHBACK));

	neutrino_locale_t minute = LOCALE_ADZAP_MINUTE;
	for (int shortcut = 1; shortcut < 10; shortcut++) {
		char actionKey[2];
		actionKey[0] = '0' + shortcut;
		actionKey[1] = 0;
		bool selected = g_settings.adzap_zapBackPeriod == 60 * shortcut;
		forwarders[shortcut - 1] = new CMenuForwarder(minute, true, NULL, this, actionKey, CRCInput::convertDigitToKey(shortcut));
		forwarders[shortcut - 1]->setMarked(selected);
		forwarders[shortcut - 1]->iconName_Info_right = selected ? NEUTRINO_ICON_MARKER_DIALOG_OK : NULL;
		forwarders[shortcut - 1]->setHint(NEUTRINO_ICON_HINT_ADZAP, "");
		menu->addItem(forwarders[shortcut - 1], selected);
		minute = LOCALE_ADZAP_MINUTES;
	}

	menu->addItem(GenericMenuSeparator);

	int zapBackPeriod = g_settings.adzap_zapBackPeriod / 60;
	nc = new CMenuOptionNumberChooser(minute, &zapBackPeriod, true, 10, 120, this, CRCInput::RC_0);
	nc->setMarked(g_settings.adzap_zapBackPeriod / 60 > 9);
	nc->setHint(NEUTRINO_ICON_HINT_ADZAP, "");
	menu->addItem(nc);

	menu->setFooter(CAdZapMenuFooterButtons, CAdZapMenuFooterButtonCount - (show_monitor ? 0 : 1));
	menu->exec(NULL, "");
	menu->hide();
	delete menu;
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(mutex);
	Update();
}

bool CAdZapMenu::changeNotify(const neutrino_locale_t, void * data)
{
	int z = (*(int *)data);
	g_settings.adzap_zapBackPeriod = z * 60;
	for (int shortcut = 1; shortcut < 10; shortcut++)
		forwarders[shortcut - 1]->setMarked(false);
	nc->setMarked(true);
	return false;
}

void CAdZapMenu::Zap_On_Activation(t_channel_id channel_id)
{
	if (g_settings.adzap_zapOnActivation == SNeutrinoSettings::ADZAP_ZAP_TO_LAST)
	{
		CNeutrinoApp::getInstance()->channelList->numericZap(g_settings.key_lastchannel);
	}
	else if (g_settings.adzap_zapOnActivation == SNeutrinoSettings::ADZAP_ZAP_TO_START)
	{
		int mode = CNeutrinoApp::getInstance()->getMode();
		bool isRadioMode = (mode == NeutrinoModes::mode_radio || mode == NeutrinoModes::mode_webradio);
		const t_channel_id cur_channel_id = isRadioMode ? g_settings.startchannelradio_id : g_settings.startchanneltv_id;
		if (cur_channel_id != channel_id)
			CNeutrinoApp::getInstance()->channelList->zapTo_ChannelID(cur_channel_id, true);
		else
			CNeutrinoApp::getInstance()->channelList->numericZap(g_settings.key_lastchannel);
	}
}
