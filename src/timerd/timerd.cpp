/*
	Timer-Daemon  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

	$Id: timerd.cpp,v 1.60 2006/02/28 21:51:00 zwen Exp $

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

#include <stdio.h>
#include <string.h>
#include <sstream>
#include <signal.h>
#include <unistd.h> /* fork */
#include <syscall.h>

#include <sectionsdclient/sectionsdclient.h>
#include <connection/basicserver.h>
#include <timerdclient/timerdmsg.h>
#include <system/set_threadname.h>

#include "debug.h"
#include "timermanager.h"

int timerd_debug = 0;

bool timerd_parse_command(CBasicMessage::Header &rmsg, int connfd)
{
//	CTimerEvent_NextProgram::EventMap::iterator it = NULL;
	CTimerEventMap events;
	CTimerdMsg::commandModifyTimer msgModifyTimer;
	CTimerdMsg::responseGetSleeptimer rspGetSleeptimer;
	CTimerEventMap::iterator pos;
	switch (rmsg.cmd)
	{

		case CTimerdMsg::CMD_REGISTEREVENT :
			CTimerManager::getInstance()->getEventServer()->registerEvent(connfd);
			break;

		case CTimerdMsg::CMD_UNREGISTEREVENT :
			CTimerManager::getInstance()->getEventServer()->unRegisterEvent(connfd);
			break;

		case CTimerdMsg::CMD_GETSLEEPTIMER:
			rspGetSleeptimer.eventID = 0;
			CTimerManager::getInstance()->lockEvents();
			if (CTimerManager::getInstance()->listEvents(events))
			{
				for (pos = events.begin(); pos != events.end(); ++pos)
				{
//					printf("ID: %u type: %u\n",pos->second->eventID,pos->second->eventType);
					if(pos->second->eventType == CTimerd::TIMER_SLEEPTIMER && pos->second->eventState != CTimerd::TIMERSTATE_TERMINATED)
					{
						rspGetSleeptimer.eventID = pos->second->eventID;
						break;
					}
				}
			}
			CTimerManager::getInstance()->unlockEvents();
			CBasicServer::send_data(connfd, &rspGetSleeptimer, sizeof(rspGetSleeptimer));
			break;

		case CTimerdMsg::CMD_GETTIMER:						// query timer data
			CTimerdMsg::commandGetTimer msgGetTimer;
			CTimerd::responseGetTimer resp;
			memset(&resp, 0, sizeof(resp));
			/* A read cut short leaves part of the id unset, and an id made
			   partly of what the stack held can name another timer. */
			if (!CBasicServer::receive_data(connfd,&msgGetTimer, sizeof(msgGetTimer)))
				break;
			CTimerManager::getInstance()->lockEvents();
			if(CTimerManager::getInstance()->listEvents(events))
			{
				if(events[msgGetTimer.eventID])
				{
					CTimerEvent *event = events[msgGetTimer.eventID];
					resp.eventID = event->eventID;
					resp.eventState = event->eventState;
					resp.eventType = event->eventType;
					resp.eventRepeat = event->eventRepeat;
					resp.announceTime = event->announceTime;
					resp.alarmTime = event->alarmTime;
					resp.stopTime = event->stopTime;
					resp.repeatCount = event->repeatCount;

					if(event->eventType == CTimerd::TIMER_STANDBY)
						resp.standby_on = static_cast<CTimerEvent_Standby*>(event)->standby_on;
#if 0
					else if(event->eventType == CTimerd::TIMER_NEXTPROGRAM)
					{
						resp.epg_id = static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.epg_id;
						resp.epg_starttime = static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.epg_starttime;
						resp.channel_id = static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.channel_id;
						resp.apids = static_cast<CTimerEvent_Record*>(event)->eventInfo.apids;
					}
#endif
					else if(event->eventType == CTimerd::TIMER_RECORD)
					{
						CTimerEvent_Record* ev= static_cast<CTimerEvent_Record*>(event);
						resp.epg_id = ev->eventInfo.epg_id;
						resp.epg_starttime = ev->eventInfo.epg_starttime;
						resp.channel_id = ev->eventInfo.channel_id;
						resp.apids = ev->eventInfo.apids;
						strcpy(resp.recordingDir, ev->recordingDir.substr(0,sizeof(resp.recordingDir)-1).c_str());
						strcpy(resp.epgTitle, ev->epgTitle.substr(0,sizeof(resp.epgTitle)-1).c_str());
						resp.epgTitleGiven = ev->epgTitleGiven;
					}
					else if(event->eventType == CTimerd::TIMER_ZAPTO)
					{
						CTimerEvent_Zapto* ev= static_cast<CTimerEvent_Zapto*>(event);
						resp.epg_id = ev->eventInfo.epg_id;
						resp.epg_starttime = ev->eventInfo.epg_starttime;
						resp.channel_id = ev->eventInfo.channel_id;
						resp.apids = ev->eventInfo.apids;
						strcpy(resp.epgTitle, ev->epgTitle.substr(0,sizeof(resp.epgTitle)-1).c_str());
					}
					else if(event->eventType == CTimerd::TIMER_REMIND)
					{
						memset(resp.message, 0, sizeof(resp.message));
						strncpy(resp.message, static_cast<CTimerEvent_Remind*>(event)->message, sizeof(resp.message));
					}
					else if (event->eventType == CTimerd::TIMER_EXEC_PLUGIN)
					{
						memset(resp.pluginName, 0, sizeof(resp.pluginName));
						strncpy(resp.pluginName, static_cast<CTimerEvent_ExecPlugin*>(event)->name, sizeof(resp.pluginName));
					}
				}
			}
			CTimerManager::getInstance()->unlockEvents();
			CBasicServer::send_data(connfd, &resp, sizeof(CTimerd::responseGetTimer));
			break;

		case CTimerdMsg::CMD_GETTIMERLIST:
			CTimerdMsg::generalInteger responseInteger;
			CTimerManager::getInstance()->lockEvents();
			responseInteger.number = (CTimerManager::getInstance()->listEvents(events)) ? events.size() : 0;

			if (CBasicServer::send_data(connfd, &responseInteger, sizeof(responseInteger)) == true)
			{
				for(CTimerEventMap::iterator lpos = events.begin();lpos != events.end();++lpos)
				{
					CTimerd::responseGetTimer lresp;
					memset(&lresp, 0, sizeof(lresp)); /* valgrind... */

					CTimerEvent *event = lpos->second;

					lresp.eventID = event->eventID;
					lresp.eventState = event->eventState;
					lresp.eventType = event->eventType;
					lresp.eventRepeat = event->eventRepeat;
					lresp.announceTime = event->announceTime;
					lresp.alarmTime = event->alarmTime;
					lresp.stopTime = event->stopTime;
					lresp.repeatCount = event->repeatCount;

					if(event->eventType == CTimerd::TIMER_STANDBY)
						lresp.standby_on = static_cast<CTimerEvent_Standby*>(event)->standby_on;
#if 0
					else if(event->eventType == CTimerd::TIMER_NEXTPROGRAM)
					{
						lresp.epg_id = static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.epg_id;
						lresp.epg_starttime = static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.epg_starttime;
						lresp.channel_id = static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.channel_id;
						lresp.apids = static_cast<CTimerEvent_Record*>(event)->eventInfo.apids;
					}
#endif
					else if(event->eventType == CTimerd::TIMER_RECORD)
					{
						CTimerEvent_Record* ev= static_cast<CTimerEvent_Record*>(event);
						lresp.epg_id = ev->eventInfo.epg_id;
						lresp.epg_starttime = ev->eventInfo.epg_starttime;
						lresp.channel_id = ev->eventInfo.channel_id;
						lresp.apids = ev->eventInfo.apids;
						strcpy(lresp.recordingDir, ev->recordingDir.substr(0,sizeof(lresp.recordingDir)-1).c_str());
						strcpy(lresp.epgTitle, ev->epgTitle.substr(0,sizeof(lresp.epgTitle)-1).c_str());
						lresp.epgTitleGiven = ev->epgTitleGiven;
					}
					else if(event->eventType == CTimerd::TIMER_ZAPTO)
					{
						CTimerEvent_Zapto* ev= static_cast<CTimerEvent_Zapto*>(event);
						lresp.epg_id = ev->eventInfo.epg_id;
						lresp.epg_starttime = ev->eventInfo.epg_starttime;
						lresp.channel_id = ev->eventInfo.channel_id;
						lresp.apids = ev->eventInfo.apids;
						strcpy(lresp.epgTitle, ev->epgTitle.substr(0,sizeof(lresp.epgTitle)-1).c_str());
					}
					else if(event->eventType == CTimerd::TIMER_REMIND)
					{
						strcpy(lresp.message, static_cast<CTimerEvent_Remind*>(event)->message);
					}
					else if(event->eventType == CTimerd::TIMER_EXEC_PLUGIN)
					{
						strcpy(lresp.pluginName, static_cast<CTimerEvent_ExecPlugin*>(event)->name);
					}
					CBasicServer::send_data(connfd, &lresp, sizeof(CTimerd::responseGetTimer));
				}
			}
			CTimerManager::getInstance()->unlockEvents();
			break;

		case CTimerdMsg::CMD_RESCHEDULETIMER:			// reschedule event forward or backward
			{
				if (!CBasicServer::receive_data(connfd,&msgModifyTimer, sizeof(msgModifyTimer)))
					break;
				int ret=CTimerManager::getInstance()->rescheduleEvent(msgModifyTimer.eventID,msgModifyTimer.announceTime,msgModifyTimer.alarmTime, msgModifyTimer.stopTime);
				if (ret != 0)
					CTimerManager::getInstance()->announceListChanged();
				CTimerdMsg::responseStatus rspStatus;
				rspStatus.status = (ret!=0);
				CBasicServer::send_data(connfd, &rspStatus, sizeof(rspStatus));
				break;
			}

		case CTimerdMsg::CMD_MODIFYTIMER:				// set new times
			{
				if (!CBasicServer::receive_data(connfd,&msgModifyTimer, sizeof(msgModifyTimer)))
					break;
				CTimerd::responseGetTimer data;
				CTimerd::CTimerEventTypes *type = CTimerManager::getInstance()->getEventType(msgModifyTimer.eventID);

				if (type && *type == CTimerd::TIMER_RECORD)
				{
					CTimerdMsg::commandRecordDir rdir;
					if (!CBasicServer::receive_data(connfd,&rdir, sizeof(CTimerdMsg::commandRecordDir)))
						break;
					rdir.recDir[sizeof(rdir.recDir) - 1] = 0;
					strcpy(data.recordingDir,rdir.recDir);
				}
				int ret=CTimerManager::getInstance()->modifyEvent(msgModifyTimer.eventID,msgModifyTimer.announceTime,msgModifyTimer.alarmTime,
										msgModifyTimer.stopTime,msgModifyTimer.repeatCount,msgModifyTimer.eventRepeat,
										data);
				if (ret != 0)
					CTimerManager::getInstance()->announceListChanged();
				CTimerdMsg::responseStatus rspStatus;
				rspStatus.status = (ret!=0);
				CBasicServer::send_data(connfd, &rspStatus, sizeof(rspStatus));
				break;
			}

		case CTimerdMsg::CMD_ADDTIMER:						// add new timer
			CTimerdMsg::commandAddTimer msgAddTimer;
			/* A timer is made only from a request that arrived whole. What
			   a client that broke off part way through left in these
			   buffers is the stack's, and it reads no answer either; one
			   whose payload stops short is answered 0, its "not made". */
			if (!CBasicServer::receive_data(connfd,&msgAddTimer, sizeof(msgAddTimer)))
				break;

			CTimerdMsg::responseAddTimer rspAddTimer;
			CTimerEvent* event;
			CTimerd::TransferEventInfo evInfo;
			rspAddTimer.eventID = 0; /* silence valgrind */
			switch(msgAddTimer.eventType)
			{
				case CTimerd::TIMER_STANDBY :
					CTimerdMsg::commandSetStandby standby;
					if (!CBasicServer::receive_data(connfd, &standby, sizeof(CTimerdMsg::commandSetStandby)))
						break;

					event = new CTimerEvent_Standby(
						msgAddTimer.announceTime,
						msgAddTimer.alarmTime,
						standby.standby_on,
						msgAddTimer.eventRepeat,
						msgAddTimer.repeatCount);
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					break;

				case CTimerd::TIMER_SHUTDOWN :
					event = new CTimerEvent_Shutdown(
						msgAddTimer.announceTime,
						msgAddTimer.alarmTime,
						msgAddTimer.eventRepeat,
						msgAddTimer.repeatCount);
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					break;

				case CTimerd::TIMER_SLEEPTIMER :
					event = new CTimerEvent_Sleeptimer(
						msgAddTimer.announceTime,
						msgAddTimer.alarmTime,
						msgAddTimer.eventRepeat,
						msgAddTimer.repeatCount);
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					break;

				case CTimerd::TIMER_RECORD :
				{

					CTimerd::TransferRecordingInfo recInfo;
					if (!CBasicServer::receive_data(connfd, &recInfo, sizeof(CTimerd::TransferRecordingInfo)))
						break;
					// read as strings below: a title or a directory that
					// fills its field ends inside it all the same
					recInfo.epgTitle[sizeof(recInfo.epgTitle) - 1] = 0;
					recInfo.recordingDir[sizeof(recInfo.recordingDir) - 1] = 0;
					if(recInfo.recordingSafety)
					{
						int pre = 0,post = 0;
						CTimerManager::getInstance()->getRecordingSafety(pre,post);
						if (msgAddTimer.announceTime > 0)
							msgAddTimer.announceTime -= pre;
						msgAddTimer.alarmTime -= pre;
						msgAddTimer.stopTime += post;
					}
					event = new CTimerEvent_Record(
						msgAddTimer.announceTime,
						msgAddTimer.alarmTime,
						msgAddTimer.stopTime,
						recInfo.channel_id,
						recInfo.epg_id,
						recInfo.epg_starttime,
						recInfo.apids,
						msgAddTimer.eventRepeat,
						msgAddTimer.repeatCount,
						recInfo.recordingDir,
						recInfo.recordingSafety,
						recInfo.autoAdjustToEPG,
						recInfo.epgTitle);
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);

					break;
				}
				case CTimerd::TIMER_IMMEDIATE_RECORD :
					if (!CBasicServer::receive_data(connfd, &evInfo, sizeof(CTimerd::TransferEventInfo)))
						break;
					event = new CTimerEvent_Record(
						msgAddTimer.announceTime,
						msgAddTimer.alarmTime,
						msgAddTimer.stopTime,
						evInfo.channel_id,
						evInfo.epg_id,
						evInfo.epg_starttime,
						evInfo.apids,
						msgAddTimer.eventRepeat,
						msgAddTimer.repeatCount);
					event->eventState = CTimerd::TIMERSTATE_ISRUNNING;
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					break;

				case CTimerd::TIMER_ZAPTO :
					if (!CBasicServer::receive_data(connfd, &evInfo, sizeof(CTimerd::TransferEventInfo)))
						break;
					if(evInfo.channel_id > 0)
					{
						event = new CTimerEvent_Zapto(
							msgAddTimer.announceTime,
							msgAddTimer.alarmTime,
							evInfo.channel_id,
							evInfo.epg_id,
							evInfo.epg_starttime,
							msgAddTimer.eventRepeat,
							msgAddTimer.repeatCount);
						rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					}
					break;

#if 0
				case CTimerd::TIMER_NEXTPROGRAM :
//					CTimerd::EventInfo evInfo;
					CBasicServer::receive_data(connfd, &evInfo, sizeof(CTimerd::TransferEventInfo));
/*
					it = CTimerEvent_NextProgram::events.find(evInfo.uniqueKey);
					if (it == CTimerEvent_NextProgram::events.end())
					{
						event = new CTimerEvent_NextProgram(
							msgAddTimer.announceTime,
							msgAddTimer.alarmTime,
							msgAddTimer.stopTime,
							msgAddTimer.eventRepeat);
						static_cast<CTimerEvent_NextProgram*>(event)->eventInfo = evInfo;
						CTimerEvent_NextProgram::events.insert(make_pair(static_cast<CTimerEvent_NextProgram*>(event)->eventInfo.uniqueKey, static_cast<CTimerEvent_NextProgram*>(event)));
						rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					}
					else
					{
						event = it->second;
						static_cast<CTimerEvent_NextProgram*>(event)->eventInfo = evInfo;
						event->alarmtime.tm_mon  = msgAddTimer.month;
						event->alarmtime.tm_mday = msgAddTimer.day;
						event->alarmtime.tm_hour = msgAddTimer.hour;
						event->alarmtime.tm_min  = msgAddTimer.min;
						rspAddTimer.eventID = event->eventID;
					}
*/
					break;
#endif
				case CTimerd::TIMER_REMIND :
					CTimerdMsg::commandRemind remind;
					if (!CBasicServer::receive_data(connfd, &remind, sizeof(CTimerdMsg::commandRemind)))
						break;
					event = new CTimerEvent_Remind(msgAddTimer.announceTime,
									msgAddTimer.alarmTime,
									remind.message,
									msgAddTimer.eventRepeat,
									msgAddTimer.repeatCount);
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					break;

				case CTimerd::TIMER_EXEC_PLUGIN :
					CTimerdMsg::commandExecPlugin pluginMsg;
					if (!CBasicServer::receive_data(connfd, &pluginMsg, sizeof(CTimerdMsg::commandExecPlugin)))
						break;
					event = new CTimerEvent_ExecPlugin(msgAddTimer.announceTime,
									msgAddTimer.alarmTime,
									pluginMsg.name,
									msgAddTimer.eventRepeat,
									msgAddTimer.repeatCount);
					rspAddTimer.eventID = CTimerManager::getInstance()->addEvent(event);
					break;
				default:
					printf("[timerd] Unknown TimerType\n");
			}

			if (rspAddTimer.eventID != 0)
				CTimerManager::getInstance()->announceListChanged();

			CBasicServer::send_data(connfd, &rspAddTimer, sizeof(rspAddTimer));

			break;
		case CTimerdMsg::CMD_REMOVETIMER:						// remove timer
			dprintf("TIMERD: command remove\n");
			CTimerdMsg::commandRemoveTimer msgRemoveTimer;
			if (!CBasicServer::receive_data(connfd,&msgRemoveTimer, sizeof(msgRemoveTimer)))
				break;
			dprintf("TIMERD: command remove %d\n",msgRemoveTimer.eventID);
			if (CTimerManager::getInstance()->removeEvent(msgRemoveTimer.eventID))
				CTimerManager::getInstance()->announceListChanged();
			break;

		case CTimerdMsg::CMD_STOPTIMER:						// stop timer
			dprintf("TIMERD: command stop\n");
			CTimerdMsg::commandRemoveTimer msgStopTimer;
			if (!CBasicServer::receive_data(connfd,&msgStopTimer, sizeof(msgStopTimer)))
				break;
			dprintf("TIMERD: command stop %d\n",msgStopTimer.eventID);
			if (CTimerManager::getInstance()->stopEvent(msgStopTimer.eventID))
				CTimerManager::getInstance()->announceListChanged();
			break;

		case CTimerdMsg::CMD_TIMERDAVAILABLE:					// check if server is running ;)
			{
				CTimerdMsg::responseAvailable rspAvailable;
				rspAvailable.available = true;
				CBasicServer::send_data(connfd, &rspAvailable, sizeof(rspAvailable));
			}
			break;
		case CTimerdMsg::CMD_SHUTDOWN:
			{
				bool ret=CTimerManager::getInstance()->shutdown();
				CTimerdMsg::responseStatus rspStatus;
				rspStatus.status = ret;
				CBasicServer::send_data(connfd, &rspStatus, sizeof(rspStatus));
				return false;
			}
			break;
		case CTimerdMsg::CMD_SETAPID:				  // set apid
			{
				CTimerdMsg::commandSetAPid data;
				if (!CBasicServer::receive_data(connfd,&data, sizeof(data)))
					break;
				if (CTimerManager::getInstance()->modifyEvent(data.eventID , data.apids) != 0)
					CTimerManager::getInstance()->announceListChanged();
			}
			break;
		case CTimerdMsg::CMD_SETRECSAFETY:				  // set recording correction
			{
				CTimerdMsg::commandRecordingSafety data;
				/* a request cut short leaves the rest of data unset, and taken
				   as it is that would replace both margins */
				if (!CBasicServer::receive_data(connfd,&data, sizeof(data)))
					break;
				CTimerManager::getInstance()->setRecordingSafety(data.pre , data.post);
			}
			break;
		case CTimerdMsg::CMD_GETRECSAFETY:				  // read recording correction
			{
				CTimerdMsg::commandRecordingSafety data;
				CTimerManager::getInstance()->getRecordingSafety(data.pre , data.post);
				CBasicServer::send_data(connfd, &data, sizeof(data));
			}
			break;
		default:
			dprintf("unknown command\n");
	}
	return true;
}

void *timerd_main_thread(void *data)
{
	pthread_setcanceltype (PTHREAD_CANCEL_ASYNCHRONOUS, 0);
	set_threadname("n:timerd");
	printf("timerd startup, tid %ld\n", syscall(__NR_gettid));

	CBasicServer timerd_server;

	if (!timerd_server.prepare(TIMERD_UDS_NAME)) {
		*(long *)data = -2; /* signal neutrino that waiting is pointless */
		fprintf(stderr, "Error: Failed to prepare timerd server with UDS name: %s\n", TIMERD_UDS_NAME);
		return (void*)EXIT_FAILURE;   // return as a `void*`-pointer
	}

	// Start timer thread
	CTimerManager::getInstance();
	CTimerManager::getInstance()->wakeup = !!(*(long *)data);

	*(long *)data = -1; /* signal we're up and running */

	timerd_server.run(timerd_parse_command, CTimerdMsg::ACTVERSION);
	printf("timerd shutdown complete\n");
	return NULL;
}
