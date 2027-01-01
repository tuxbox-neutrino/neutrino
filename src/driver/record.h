/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Copyright (C) 2011 CoolStream International Ltd

	License: GPLv2

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation;

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/

#ifndef __record_h__
#define __record_h__

#include <atomic>
#include <string>
#include <map>
#include <list>
#include <vector>

#include <timerdclient/timerdtypes.h>

#include <neutrinoMessages.h>
#include <driver/movieinfo.h>

#include <record_hal.h>

#include <OpenThreads/Mutex>
#include <OpenThreads/Thread>


#if 0
extern "C" {
#include <libavformat/avformat.h>
}
#endif

#define REC_MAX_APIDS 10
#define FILENAMEBUFFERSIZE 1024
#define RECORD_MAX_COUNT 8

class CFrontend;
class CZapitChannel;
class CGenPsi;

//FIXME
enum record_error_msg_t
{
        RECORD_OK			=  0,
        RECORD_BUSY			= -1,
        RECORD_INVALID_DIRECTORY	= -2,
        RECORD_INVALID_CHANNEL		= -3,
        RECORD_FAILURE			= -4,
        // the folder lies on the box's own storage (rootdisk.h)
        RECORD_INTERNAL_DIRECTORY	= -5,
        // no tuner is free for the channel, or none received it
        RECORD_NO_TUNER			= -6
};

class CRecordInstance
{
	protected:
		typedef struct {
			uint32_t apid;
			unsigned int index;//FIXME not used ?
			bool ac3;
		} APIDDesc;
		typedef std::list<APIDDesc> APIDList;

		t_channel_id	channel_id;
		t_event_id	epg_id;
		std::string	epgTitle;
		bool		epgTitleGiven;	// epgTitle is the timer's own, not the guide's
		std::string	epgInfo1;
		unsigned char	apidmode;
		time_t		epg_time;
		time_t		start_time;
		bool		StreamVTxtPid;
		bool		StreamSubtitlePids;
		bool		StreamPmtPid;
		/*
		 * What a pid in apids[] is being recorded as. Captured while the pid
		 * list is built, never derived from the pid value later: on radio the
		 * pcr commonly shares the audio pid, so a value based guess would drop
		 * the only audio stream.
		 */
		enum apid_role_t
		{
			APID_ROLE_AUDIO = 0,
			APID_ROLE_PCR,
			APID_ROLE_TELETEXT,
			APID_ROLE_DVBSUB
		};
		unsigned short	apids[REC_MAX_APIDS];
		unsigned char	apid_roles[REC_MAX_APIDS];
		unsigned int	numpids;
		CZapitClient::responseGetPIDs allpids;
		int		recording_id;
		bool		autoshift;
		/*
		 * Whether the timer daemon already held a timer for this recording
		 * when it was built. Captured here because it stops being readable a
		 * moment later: a recording begun without one is given one as soon as
		 * it starts, to carry its end time, and from then on the two look
		 * alike from the outside.
		 */
		bool		from_timer;

		std::string	Directory;
		char		filename[FILENAMEBUFFERSIZE];
		std::string	rec_stop_msg;

		CMovieInfo *	cMovieInfo;
		MI_MOVIE_INFO *	recMovieInfo;
		cRecord *	record;

		virtual void GetPids(CZapitChannel * channel);
		virtual void FillMovieInfo(CZapitChannel * channel, APIDList & apid_list);
		record_error_msg_t Start(CZapitChannel * channel);
		const char * GetAudioPidLang(CZapitChannel * channel, unsigned short pid);
		const char * GetDvbSubPidLang(CZapitChannel * channel, unsigned short pid);
		void CollectRecordPids(CZapitChannel * channel);
		void AddAudioPidToPsi(CGenPsi & psi, CZapitChannel * channel, unsigned short pid);
		void AddRecordPidsToPsi(CGenPsi & psi, CZapitChannel * channel);
		void RefreshFilePmt(CZapitChannel * channel);
		void ProcessAPIDnames();
		void FilterPids(APIDList & apid_list);
		record_error_msg_t MakeFileName(CZapitChannel * channel, bool may_wait = true);
		bool SaveXml();
		void StopTimer(bool remove_event, bool quiet);
		void WaitRecMsg(time_t StartTime, time_t WaitTime);
		void MakeExtFileName(CZapitChannel * channel, std::string &FilenameTemplate);
		void StringReplace(std::string &str, const std::string search, const std::string rstr);
	public:
		CRecordInstance(const CTimerd::RecordingInfo * const eventinfo, std::string &dir, bool timeshift = false, bool stream_vtxt_pid = false, bool stream_pmt_pid = false, bool stream_subtitle_pids = false);
		virtual ~CRecordInstance();

		virtual record_error_msg_t Record();
		/* quiet: from a thread beside the GUI's. Nothing is painted, and
		   timerd is told over a connection of its own. */
		virtual bool Stop(bool remove_event = true, bool quiet = false);
		/* ended: the recording was stopped for new PIDs and did not start
		   again, so nothing of it runs any more */
		bool Update(bool &ended);

		void SetRecordingId(int id) { recording_id = id; };
		int GetRecordingId(void) { return recording_id; };
		t_channel_id GetChannelId(void) { return channel_id; };
		std::string GetEpgTitle(void) { return epgTitle; };
		MI_MOVIE_INFO * GetMovieInfo(void) { return recMovieInfo; };
		void GetRecordString(std::string& str, std::string &dur);
		const char * GetFileName() { return filename; };
		time_t GetStartTime(void) { return start_time; };
		bool FromTimer(void) { return from_timer; };
		bool Timeshift() { return autoshift; };
		int tshift_mode;
		void SetStopMessage(const char* text) {rec_stop_msg = text;} ;
		int  GetStatus();

		CFrontend *	frontend;
};

/*
 * One running recording, copied out of the instance that is taking it, for a
 * reader that is not the thread the record manager runs on. The instances
 * themselves may not leave: the map holding them is rebuilt whenever a
 * recording starts or stops, and an instance is deleted the moment it does, so
 * a pointer taken out of it names something that can be gone before it is read.
 */
struct rec_running_t
{
	int		recording_id;
	t_channel_id	channel_id;
	std::string	epg_title;
	time_t		start_time;
	std::string	file;
	bool		timeshift;
	bool		from_timer;
};

typedef std::pair<int, CRecordInstance*> recmap_pair_t;
typedef std::map<int, CRecordInstance*> recmap_t;
typedef recmap_t::iterator recmap_iterator_t;

typedef std::list<CTimerd::RecordingInfo *> nextmap_t;
typedef nextmap_t::iterator nextmap_iterator_t;

class CRecordManager : public CMenuTarget /*, public CChangeObserver*/
{
	private:
		static CRecordManager *  manager;

		recmap_t	recmap;
		nextmap_t	nextmap;
		nextmap_t	nextmap_starting; // of those the ones being tried, see recordtuner::startWaiting()
		unsigned	nextmap_walks; // how often they were gone through, see there
		std::string	Directory;
		std::string	TimeshiftDirectory;
		std::vector<std::string> durations;
		bool		StreamVTxtPid;
		bool		StreamSubtitlePids;
		bool		StreamPmtPid;
		bool		StopSectionsd;
		int		last_mode;
		bool		autoshift;
		bool		shut_down; // by Shutdown(): no recording starts any more
		uint32_t	shift_timer;
		uint32_t	check_timer;
		bool		error_display;
		bool		warn_display;

		OpenThreads::Mutex mutex;
		static OpenThreads::Mutex sm;

		bool CutBackNeutrino(const t_channel_id channel_id, CFrontend * &frontend, bool &streams_ended);
		void RestoreNeutrino(void);
		void StartNextRecording();
		void StopPostProcess();
		void StopInstance(CRecordInstance * inst, bool remove_event = true, bool stopped = false);
		CRecordInstance * FindInstance(t_channel_id);
		CRecordInstance * FindInstanceID(int recid);
		CRecordInstance * FindTimeshift();

		/* Private, so that nothing deletes the manager: threads of the web
		   server, the stream server and the front display ask it until the
		   process exits. Shutdown() ends what it holds instead. */
		~CRecordManager();

	public:
		enum record_modes_t
		{
			RECMODE_OFF = 0,
			RECMODE_REC = 1,
			RECMODE_TSHIFT = 2,
			RECMODE_REC_TSHIFT = 3
		};
		
		CRecordManager();

		static CRecordManager * getInstance();
		/*
		 * At the end of the program: every recording stopped and every
		 * pending one forgotten, under this manager's lock, so a reader on
		 * another thread finds either all of them or none. The lock is only
		 * tried for a while, because the thread that ends the program may
		 * hold it already (a loop a recording start runs ends the program),
		 * or the thread it runs beside, which hangs; the recordings then stay
		 * as they are on disc, and false is answered. No recording starts
		 * after it. quiet as for the recording's own Stop(); what the GUI's
		 * thread may be using without the lock stays as it is then.
		 */
		bool Shutdown(bool quiet = false);

		bool Record(const CTimerd::RecordingInfo * const eventinfo, const char * dir = NULL, bool timeshift = false, bool silent = false);
		bool Record(const t_channel_id channel_id, const char * dir = NULL, bool timeshift = false, bool silent = false);
		bool Stop(const t_channel_id channel_id); 
		bool Stop(const CTimerd::RecordingStopInfo * recinfo); 
		bool IsRecording(const CTimerd::RecordingStopInfo * recinfo);
		bool Update(const t_channel_id channel_id);
		bool ShowMenu(void);
		bool AskToStop(const t_channel_id channel_id, const int recid = 0);
		int  exec(CMenuTarget* parent, const std::string & actionKey);
		bool StartAutoRecord(bool silent = false);
		bool StopAutoRecord(bool lock = true);
		void StopAutoTimer();
		bool CheckRecordingId_if_Timeshift(int recid);
		recmap_t GetRecordMap()const{return recmap;}

		MI_MOVIE_INFO * GetMovieInfo(const t_channel_id channel_id, bool timeshift = true);
		const std::string GetFileName(const t_channel_id channel_id, bool timeshift = true);

		bool RunStartScript(void);
		bool RunStopScript(void);

		void Config(const bool stopsectionsd, const bool stream_vtxt_pid, const bool stream_pmt_pid, bool stream_subtitle_pids )
		{
			StopSectionsd		= stopsectionsd;
			StreamVTxtPid		= stream_vtxt_pid;
			StreamSubtitlePids	= stream_subtitle_pids;
			StreamPmtPid		= stream_pmt_pid;
		};
		void SetDirectory(std::string directory) { Directory	= directory; };
		void SetTimeshiftDirectory(std::string directory) { TimeshiftDirectory	= directory; };
		bool RecordingStatus(const t_channel_id channel_id = 0);
		/* RecordingStatus() for a thread that may not wait for the lock: it is
		   tried until until_ms on the monotonic clock and while go holds.
		   False if it was not had; recording is then left as it was. */
		bool RecordingStatusUntil(const t_channel_id channel_id, int64_t until_ms, const std::atomic<bool> &go, bool &recording);
		bool TimeshiftOnly();
		bool Timeshift() { return (autoshift || shift_timer); };
		bool SameTransponder(const t_channel_id channel_id);
		int  handleMsg(const neutrino_msg_t _msg, neutrino_msg_data_t data);
		// mimic old behavior for start/stop menu option chooser, still actual ?
		// Under the lock: the LCD4Linux thread asks it too.
		int GetRecordCount() { mutex.lock(); const int n = recmap.size(); mutex.unlock(); return n; };
		/*
		 * Every running recording as plain values, taken while the lock is
		 * held. GetRecordMap() above cannot answer this from another thread:
		 * it copies the map without the lock and the copy holds pointers into
		 * instances the neutrino thread may be deleting.
		 */
		void GetRunningRecordings(std::vector<rec_running_t> &out);
		/*
		 * Whether one of the running recordings is the shift. Asked before
		 * starting one, because starting a second shift of the same channel is
		 * not something the manager turns down on its own.
		 */
		bool TimeshiftRunning();
		void StartTimeshift();
		int GetRecordMode(const t_channel_id channel_id=0);
		CRecordInstance* getRecordInstance(std::string file);
		CRecordInstance* getUseCI();
		// old code
#if 0
		bool MountDirectory(const char *recordingDir);
		bool ChooseRecDir(std::string &dir);
		int recordingstatus;
		bool doGuiRecord();
		bool changeNotify(const neutrino_locale_t OptionName, void * /*data*/);
#endif
};

#if 0
class CStreamRec : public CRecordInstance, OpenThreads::Thread
{
	private:
		AVFormatContext *ifcx;
		AVFormatContext *ofcx;
		AVBitStreamFilterContext *bsfc;
		bool stopped;
		bool interrupt;
		time_t time_started;
		int  stream_index;

		void GetPids(CZapitChannel * channel);
		void FillMovieInfo(CZapitChannel * channel, APIDList & apid_list);
		bool Start();

		void Close();
		bool Open(CZapitChannel * channel);
		void run();
		void WriteHeader(uint32_t duration);
	public:
		CStreamRec(const CTimerd::RecordingInfo * const eventinfo, std::string &dir, bool timeshift = false, bool stream_vtxt_pid = false, bool stream_pmt_pid = false, bool stream_subtitle_pids = false);
		~CStreamRec();
		record_error_msg_t Record();
		bool Stop(bool remove_event = true);
		static int Interrupt(void * data);
};
#endif

#endif
