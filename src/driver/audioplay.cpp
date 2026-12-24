/*
	Neutrino-GUI  -   DBoxII-Project

	audioplayer
	Copyright (C) 2002 Bjoern Kalkbrenner <terminar@cyberphoria.org>
	Copyright (C) 2002,2003 Dirch
	Copyright (C) 2002,2003,2004 Zwen
	Homepage: http://www.dbox2.info/

	Kommentar:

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

#define DBOX

/****************************************************************************
 * Includes																	*
 ****************************************************************************/
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <global.h>
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <sched.h>

#include <algorithm>

#include <neutrino.h>
#include <driver/abstime.h>
#include <driver/audioplay.h>
#include <driver/netfile.h>
#include <eitd/edvbstring.h> // UTF8
#include <system/set_threadname.h>

void CAudioPlayer::stop()
{
	state = CBaseDec::STOP_REQ;
	while (thrPlay && pthread_tryjoin_np(thrPlay, NULL) == EBUSY)
	{
		usleep(10000);
		// each time, as a decoder that is done with a jump sets it to PLAY
		state = CBaseDec::STOP_REQ;
	}
	thrPlay = 0;
	state = CBaseDec::STOP;
}
bool CAudioPlayer::shutdown(int timeout_ms)
{
	const int64_t end = time_monotonic_ms() + timeout_ms;
	m_shut = true;
	while (m_decoding > 0)
	{
		// each time, as a decoder that is done with a jump sets it to PLAY
		state = CBaseDec::STOP_REQ;
		const int64_t left = end - time_monotonic_ms();
		if (left <= 0)
			return false;
		usleep(std::min<int64_t>(left, 10) * 1000);
	}
	// the last request can have come when the decoder was done already
	state = CBaseDec::STOP;
	return true;
}
void CAudioPlayer::pause()
{
   if(state==CBaseDec::PLAY || state==CBaseDec::FF || state==CBaseDec::REV)
      state=CBaseDec::PAUSE;
   else if(state==CBaseDec::PAUSE)
      state=CBaseDec::PLAY;
}
void CAudioPlayer::ff(unsigned int seconds)
{
	// ends a scan the other way first, or the decoder could take the seconds for that way
	CBaseDec::State scan = CBaseDec::REV;
	state.compare_exchange_strong(scan, CBaseDec::PLAY);
	m_SecondsToSkip = seconds;
	if(state==CBaseDec::PLAY || state==CBaseDec::PAUSE)
		state=CBaseDec::FF;
	else if(state==CBaseDec::FF && !seconds)
		state=CBaseDec::PLAY;
}
void CAudioPlayer::rev(unsigned int seconds)
{
	CBaseDec::State scan = CBaseDec::FF;
	state.compare_exchange_strong(scan, CBaseDec::PLAY);
	m_SecondsToSkip = seconds;
	if(state==CBaseDec::PLAY || state==CBaseDec::PAUSE)
		state=CBaseDec::REV;
	else if(state==CBaseDec::REV && !seconds)
		state=CBaseDec::PLAY;
}
CAudioPlayer* CAudioPlayer::getInstance()
{
	// made by the first caller, whichever thread that is on
	static CAudioPlayer* const AudioPlayer = new CAudioPlayer();
	return AudioPlayer;
}

void* CAudioPlayer::PlayThread( void* /*dummy*/ )
{
	int soundfd = -1;
	set_threadname("audio:play");
	/* Decode stdin to stdout. */
	CBaseDec::RetCode Status =
		CBaseDec::DecoderBase( &getInstance()->m_Audiofile, soundfd,
				&getInstance()->state,
				&getInstance()->m_played_time,
				&getInstance()->m_SecondsToSkip );

	if (Status != CBaseDec::OK)
	{
		fprintf( stderr, "Error during decoding: %s.\n",
				( Status == CBaseDec::READ_ERR ) ? "READ_ERR" :
				( Status == CBaseDec::WRITE_ERR ) ? "WRITE_ERR" :
				( Status == CBaseDec::DSPSET_ERR ) ? "DSPSET_ERR" :
				( Status == CBaseDec::DATA_ERR ) ? "DATA_ERR" :
				( Status == CBaseDec::INTERNAL_ERR ) ? "INTERNAL_ERR" :
				"unknown" );
	}

	getInstance()->state = CBaseDec::STOP;
	getInstance()->m_decoding--;
	pthread_exit(0);
	return NULL;
}

bool CAudioPlayer::play(const CAudiofile* file, const bool highPrio)
{
	// the decoder that held up a shutdown() would hold up the stop() as well
	if (m_shut)
		return false;

	// a thread that came to its end by itself is still to be joined
	if (state != CBaseDec::STOP || thrPlay)
		stop();
	// not before the stop(), as the threads that end there may wait for this
	std::unique_lock<std::mutex> guard(m_Audiofile.MetaData.lock);
	getInstance()->clearFileData();

	/* + transfer information from CAudiofile to member variable,
		 so that it does not have to be gathered again
	   + this assignment is important, otherwise the player would
		 crash if the file currently played was deleted from the
		 playlist
	*/
	m_Audiofile = *file;
	guard.unlock();

	/* Counted and set to PLAY before the check, so that either this sees the
	   shutdown() or shutdown() sees this decoder, and its request to stop is
	   not written over. After the stop(), which can take longer than shutdown()
	   waits. */
	m_decoding++;
	state = CBaseDec::PLAY;
	if (m_shut)
	{
		state = CBaseDec::STOP;
		m_decoding--;
		return false;
	}
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
	if(highPrio)
	{
		struct sched_param param;
		pthread_attr_setschedpolicy(&attr, SCHED_RR);
		param.sched_priority=1;
		pthread_attr_setschedparam(&attr, &param);
		usleep(100000); // give the event thread some time to handle his stuff
						// without this sleep there were duplicated events...
	}

	bool ret = true;
	//#warning fixme: There must be a way to call the playing thread without arguments. (NULL did not work for me)
	if (pthread_create (&thrPlay, &attr, PlayThread, (void*)&ret) != 0 )
	{
		perror("audioplay: pthread_create(PlayThread)");
		thrPlay = 0;
		state = CBaseDec::STOP;
		m_decoding--;
		ret = false;
	}

	pthread_attr_destroy(&attr);
	return ret;
}

CAudioPlayer::CAudioPlayer() : thrPlay(0), m_decoding(0), m_shut(false)
{
	init();
}

void CAudioPlayer::init()
{
	CBaseDec::Init();
	state = CBaseDec::STOP;
	m_SecondsToSkip = 0;
}

void CAudioPlayer::sc_callback(void *arg)
{
  bool changed=false;
  CSTATE *stat = (CSTATE*)arg;

  const std::string artist	= isUTF8(stat->artist)	? stat->artist	: convertLatin1UTF8(stat->artist);
  const std::string title	= isUTF8(stat->title)	? stat->title	: convertLatin1UTF8(stat->title);
  const std::string station	= isUTF8(stat->station)	? stat->station	: convertLatin1UTF8(stat->station);
  const std::string genre	= isUTF8(stat->genre)	? stat->genre	: convertLatin1UTF8(stat->genre);

  std::lock_guard<std::mutex> guard(m_Audiofile.MetaData.lock);
  if(m_Audiofile.MetaData.artist != artist)
  {
	  m_Audiofile.MetaData.artist = artist;
	  changed=true;
  }
  if (m_Audiofile.MetaData.title != title)
  {
	  m_Audiofile.MetaData.title = title;
	  changed=true;
  }
  if (m_Audiofile.MetaData.sc_station != station)
  {
	  m_Audiofile.MetaData.sc_station = station;
	  changed=true;
  }
  if (m_Audiofile.MetaData.genre != genre)
  {
	  m_Audiofile.MetaData.genre = genre;
	  changed=true;
  }
  m_sc_buffered = stat->buffered;
  // stays until hasMetaDataChanged(), as some stations say the same again before
  if(changed)
	  m_Audiofile.MetaData.changed = true;
  //printf("Callback %s %s %s %d\n",stat->artist, stat->title, stat->station, stat->buffered);
}

void CAudioPlayer::clearFileData()
{
	m_Audiofile.clear();
	m_played_time=0;
	m_sc_buffered=0;
	m_SecondsToSkip = 0;
}

CAudioMetaData CAudioPlayer::getMetaData()
{
	std::lock_guard<std::mutex> guard(m_Audiofile.MetaData.lock);
	return m_Audiofile.MetaData;
}

/* true once for each change, no matter who has read the data meanwhile */
bool CAudioPlayer::hasMetaDataChanged()
{
	std::lock_guard<std::mutex> guard(m_Audiofile.MetaData.lock);
	if (!m_Audiofile.MetaData.changed)
		return false;
	m_Audiofile.MetaData.changed = false;
	return true;
}

time_t CAudioPlayer::getTimeTotal()
{
	std::lock_guard<std::mutex> guard(m_Audiofile.MetaData.lock);
	return m_Audiofile.MetaData.total_time;
}

bool CAudioPlayer::readMetaData(CAudiofile* const file, const bool nice)
{
	return CBaseDec::GetMetaDataBase(file, nice);
}

