/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
                      2003 thegoodguy

	Copyright (C) 2008-2014,2016-2017 Stefan Seyfried
	Copyright (C) 2013-2014 martii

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

#include <driver/rcinput.h>
#include <driver/abstime.h>
#include <driver/fb_generic.h>
#include <system/helpers.h>
#include <system/stopsignal.h>

#include <stdio.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/time.h>
#include <linux/input.h>
#include <utime.h>
#include <stdlib.h>
#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
#include <termio.h>
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>

#include <sys/un.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include <dirent.h>

#include <algorithm>

#include <connection/acceptretry.h>
#include <eventserver.h>

#include <global.h>
#include <driver/shutdown_count.h>
//#include <neutrino.h>
#include <neutrinoMessages.h>
#include <timerd/timermanager.h>
#include <timerdclient/timerdclient.h>
#include <sectionsdclient/sectionsdclient.h>
#include <cs_api.h>

//#define RCDEBUG

#define ENABLE_REPEAT_CHECK

typedef struct input_event t_input_event;

#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
static struct termio orig_termio;
static bool          saved_orig_termio = false;
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */
static bool input_stopped = false;
static struct timespec devinput_mtime = { 0, 0 };

// A pointer to a string literal, so moving it costs nothing before main and
// leaving it alone costs nothing at all.
static const char *event_socket_path = NEUTRINO_UDS_NAME;

const char *currentEventSocketPath()
{
	return event_socket_path;
}

void setEventSocketPathForTest(const char *path)
{
	event_socket_path = path;
}

/* The node open() below adds to whatever /dev/input holds, and the only one it
   adds on a build with no input hardware. A key put in from outside is written
   to it through the list below rather than to a path written down a second
   time somewhere else: a key written to a node nobody has open is a key
   nothing acts on. */
static const char *loop_input_node = "/tmp/neutrino.input";

void setInjectedKeyNodeForTest(const char *path)
{
	loop_input_node = path;
}

/* Where a key put in from outside goes, most likely first. Which nodes a box
   carries is a question about the box and is answered out of what the build
   was made for, as every such question here is. The loop opens the whole of
   /dev/input where there is one, so any of those is read back; the node above
   closes the list because it is the one the loop always has, and on a build
   that reads no /dev/input at all it is the only one there is. */
std::vector<std::string> injectedKeyNodes()
{
	std::vector<std::string> out;
#if HAVE_CST_HARDWARE
	out.push_back("/dev/input/nevis_ir");
	out.push_back("/dev/input/event0");
#elif BOXMODEL_H7
	out.push_back("/dev/input/event2");
	out.push_back("/dev/input/event1");
#elif BOXMODEL_MULTIBOX || BOXMODEL_MULTIBOXSE || BOXMODEL_OSMIO4K || BOXMODEL_OSMIO4KPLUS || BOXMODEL_OSMINI4K
	out.push_back("/dev/input/event0");
	out.push_back("/dev/input/event1");
#elif !HAVE_GENERIC_HARDWARE
	out.push_back("/dev/input/event1");
	out.push_back("/dev/input/event0");
#endif
	out.push_back(loop_input_node);
	return out;
}

bool keyInBits(const unsigned long *bits, size_t longs, unsigned int code)
{
	const size_t per_long = sizeof(unsigned long) * CHAR_BIT;
	if (code / per_long >= longs)
		return false;
	return (bits[code / per_long] >> (code % per_long)) & 1UL;
}

static bool probeNode(int fd, unsigned int code)
{
	unsigned long bits[KEY_MAX / (sizeof(unsigned long) * CHAR_BIT) + 1];
	memset(bits, 0, sizeof(bits));
	/* Refused by anything that is not an event node, and that is a node that
	   hands back what was written to it rather than one that sorts it. */
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) < 0)
		return true;
	return keyInBits(bits, sizeof(bits) / sizeof(bits[0]), code);
}

static bool (*node_carries_key)(int, unsigned int) = probeNode;

bool nodeCarriesKey(int fd, unsigned int code)
{
	return node_carries_key(fd, code);
}

void setNodeCarriesKeyForTest(bool (*probe)(int fd, unsigned int code))
{
	node_carries_key = probe ? probe : probeNode;
}

/* A node open() opens as it opens an event node under /dev/input, in every
   build, and a recheck of the nodes on the next wait for a message, as a
   change of /dev/input brings one. */
static const char *test_event_node = NULL;
static bool test_recheck = false;

void setEventNodeForTest(const char *path)
{
	test_event_node = path;
	test_recheck = path != NULL;
}

#ifdef RCDEBUG
#define d_printf printf
#else
#define d_printf(...)
#endif

/*********************************************************************************
*	Constructor - opens rc-input device, selects rc-hardware and starts threads
*
*********************************************************************************/
CRCInput::CRCInput()
{
	timerid= 1;
	tick_fn = NULL;
	tick_interval = tick_due = 0;
	repeatkeys = NULL;
	longPressAny = false;
	release_events = false;
	releases_seen = false;
	last_key_repeated = false;
	posted_keys = 0;
	posting_keys = 0;

	// pipe for internal event-queue
	// -----------------------------
	if (pipe(fd_pipe_high_priority) < 0)
	{
		perror("fd_pipe_high_priority");
		exit(-1);
	}

	fcntl(fd_pipe_high_priority[0], F_SETFL, O_NONBLOCK );
	fcntl(fd_pipe_high_priority[1], F_SETFL, O_NONBLOCK );

	if (pipe(fd_pipe_low_priority) < 0)
	{
		perror("fd_pipe_low_priority");
		exit(-1);
	}

	fcntl(fd_pipe_low_priority[0], F_SETFL, O_NONBLOCK );
	fcntl(fd_pipe_low_priority[1], F_SETFL, O_NONBLOCK );


	// open event-library
	// -----------------------------
	fd_event = 0;

	//network-setup
	struct sockaddr_un servaddr;
	int    clilen;
	memset(&servaddr, 0, sizeof(struct sockaddr_un));
	servaddr.sun_family = AF_UNIX;
	cstrncpy(servaddr.sun_path, currentEventSocketPath(), sizeof(servaddr.sun_path));
	clilen = sizeof(servaddr.sun_family) + strlen(servaddr.sun_path);
	unlink(currentEventSocketPath());

	//network-setup
	if ((fd_event = socket(AF_UNIX, SOCK_STREAM, 0)) < 0)
	{
		perror("[neutrino] socket\n");
	}

	if ( bind(fd_event, (struct sockaddr*) &servaddr, clilen) <0 )
	{
		perror("[neutrino] bind failed...\n");
		exit(-1);
	}


	if (listen(fd_event, 25) !=0)
	{
		perror("[neutrino] listen failed...\n");
		exit( -1 );
	}

	/* An event wakes every thread that waits for a message, and one of them
	   takes it. The others go back to their wait: a blocking accept() would
	   hold them until the next event comes. */
	fcntl(fd_event, F_SETFL, O_NONBLOCK);

	repeat_block = repeat_block_generic = 0;
	repeat_start_ms = repeat_period_ms = 0;
	repeat_given = false;
	checkdev();
	open();
	rc_last_key =  KEY_MAX;
	firstKey = true;
	longPressEnd = 0;

	//select and setup remote control hardware
	set_rc_hw();
}

bool CRCInput::checkdev()
{
	/* stat()ing the directory is fast and cheap. If a device gets added or
	 * removed, the mtime of /dev/input/ will change, which in turn
	 * warrants a more thorough investigation */
	if (test_recheck) {
		test_recheck = false;
		return true;
	}
	struct stat st;
	if (stat("/dev/input/", &st) == 0) {
		if (st.st_mtim.tv_sec != devinput_mtime.tv_sec ||
		    st.st_mtim.tv_nsec != devinput_mtime.tv_nsec) {
			devinput_mtime.tv_sec  = st.st_mtim.tv_sec;
			devinput_mtime.tv_nsec = st.st_mtim.tv_nsec;
			printf("[rcinput:%s] /dev/input mtime changed\n", __func__);
			return true;
		}
		return false; /* still the same... */
	}
	printf("[rcinput:%s] stat /dev/input failed: %m\n", __func__);
	return true; /* need to check anyway... */
}

bool CRCInput::checkpath(in_dev id)
{
	for (std::vector<in_dev>::iterator it = indev.begin(); it != indev.end(); ++it) {
		if ((*it).path == id.path) {
			printf("[rcinput:%s] skipping already opened %s\n", __func__, id.path.c_str());
			return true;
		}
	}
	return false;
}

/* if recheck == true, only not already opened devices are opened, if not, close then (re)open all */
void CRCInput::open(bool recheck)
{
	if (recheck == false)
		close();
	/* close() takes the lock, too... */
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	struct in_dev id;
	// The nodes this call adds are the ones from here on.
	const size_t first_new = indev.size();

#if !HAVE_GENERIC_HARDWARE
	DIR *dir;
	dir = opendir("/dev/input");
	if (! dir) {
		printf("[rcinput:%s] opendir failed: %m\n", __func__);
		return;
	}
	unsigned long evbit;
	struct dirent *dentry;
	while ((dentry = readdir(dir)) != NULL)
	{
		id.path = "/dev/input/" + std::string(dentry->d_name);
		/* hack: on hd2, the device is called "/dev/cs_ir",
		   there are links in /dev/input: pointing to it nevis_ir and event0 (WTF???)
		   so if nevis_ir points to cs_ir, accept it, even though it is a symlink...
		   a better solution would be to simply mknod /dev/input/nevis_ir c 240 0, creating
		   a second instance of /dev/cs_ir named /dev/input/nevis_ir (or to fix the driver
		   to actually create a real event0 device via udev)
		   Note: i'm deliberately not using event0, because this might be replaced by a "real"
		   event0 device if e.g. an USB keyboard is plugged in*/
		if (dentry->d_type == DT_LNK &&
		    id.path == "/dev/input/nevis_ir") {
			if (readLink(id.path) != "/dev/cs_ir")
				continue;
		} else if (dentry->d_type != DT_CHR) {
			d_printf("[rcinput:%s] skipping '%s'\n", __func__, dentry->d_name);
			continue;
		}
		d_printf("[rcinput:%s] considering '%s'\n", __func__, dentry->d_name);
		if (checkpath(id))
			continue;
		id.fd = ::open(id.path.c_str(), O_RDWR|O_NONBLOCK|O_CLOEXEC);
		if (id.fd == -1) {
			printf("[rcinput:%s] open %s failed: %m\n", __func__, id.path.c_str());
			continue;
		}
		if (ioctl(id.fd, EVIOCGBIT(0, EV_MAX), &evbit) < 0) {
			::close(id.fd); /* not a proper input device, e.g. /dev/input/mice */
			continue;
		}
		if ((evbit & (1 << EV_KEY)) == 0) {
			printf("[rcinput:%s] %s is bad; no EV_KEY support (0x%lx)\n", __func__, id.path.c_str(), evbit);
			::close(id.fd);
			continue;
		}
		printf("[rcinput:%s] opened %s (fd %d) ev 0x%lx\n", __func__, id.path.c_str(), id.fd, evbit);
		indev.push_back(id);
	}
	closedir(dir);
#endif
	if (test_event_node) {
		id.path = test_event_node;
		if (!checkpath(id)) {
			id.fd = ::open(id.path.c_str(), O_RDWR|O_NONBLOCK|O_CLOEXEC);
			if (id.fd != -1)
				indev.push_back(id);
		}
	}
	/* What the settings gave, for the nodes just added, such as a keyboard
	   plugged in: a node keeps what it was given, so the ones open before
	   are left alone. */
	writeKeyRepeatDelay(first_new);
	id.path = loop_input_node;
	if (! checkpath(id)) {
		id.fd = ::open(id.path.c_str(), O_RDWR|O_NONBLOCK|O_CLOEXEC);
		if (id.fd == -1) {
			/* debug, because it only matters for HAVE_GENERIC_HARDWARE */
			d_printf("[rcinput:%s] open %s failed: %m\n", __func__, id.path.c_str());
		} else {
			printf("[rcinput:%s] opened %s (fd %d)\n", __func__, id.path.c_str(), id.fd);
			indev.push_back(id);
		}
	}

	//+++++++++++++++++++++++++++++++++++++++
#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
	fd_keyb = STDIN_FILENO;
	if (indev[0].fd < 0)
		indev[0].fd = fd_keyb;
#else
	fd_keyb = 0;
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */
	/*
	   ::open("/dev/dbox/rc0", O_RDONLY);
	   if (fd_keyb<0)
	   {
	   perror("/dev/stdin");
	   exit(-1);
	   }
	   */
#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
	::fcntl(fd_keyb, F_SETFL, O_NONBLOCK);

	struct termio new_termio;

	::ioctl(STDIN_FILENO, TCGETA, &orig_termio);

	saved_orig_termio      = true;

	new_termio             = orig_termio;
	new_termio.c_lflag    &= ~ICANON;
	//	new_termio.c_lflag    &= ~(ICANON|ECHO);
	new_termio.c_cc[VMIN ] = 1;
	new_termio.c_cc[VTIME] = 0;

	::ioctl(STDIN_FILENO, TCSETA, &new_termio);

#else
	//fcntl(fd_keyb, F_SETFL, O_NONBLOCK );

	//+++++++++++++++++++++++++++++++++++++++
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */

	calculateMaxFd();
}

void CRCInput::close()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	for (unsigned int i = 0; i < indev.size(); i++)
		::close(indev[i].fd);
	indev.clear();
#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
	if (saved_orig_termio)
	{
		::ioctl(STDIN_FILENO, TCSETA, &orig_termio);
		printf("Original terminal settings restored.\n");
	}
#else
/*
	if(fd_keyb)
	{
		::close(fd_keyb);
	}
*/
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */
	calculateMaxFd();
}

void CRCInput::calculateMaxFd()
{
	fd_max = fd_event;

	for (unsigned int i = 0; i < indev.size(); i++)
		if (indev[i].fd > fd_max)
			fd_max = indev[i].fd;

	if(fd_pipe_high_priority[0] > fd_max)
		fd_max = fd_pipe_high_priority[0];
	if(fd_pipe_low_priority[0] > fd_max)
		fd_max = fd_pipe_low_priority[0];
}

/**************************************************************************
*	Destructor - close the input-device
*
**************************************************************************/
CRCInput::~CRCInput()
{
	/* a payload put ahead that nobody read, by the rule postMsg() applies
	   to one the pipe refused */
	for (std::deque<event>::iterator it = first_msgs.begin(); it != first_msgs.end(); ++it)
		if (it->msg >= RC_WithData && it->msg < RC_WithDataEnd)
			delete[] (unsigned char *) it->data;

	close();

	if(fd_pipe_high_priority[0])
		::close(fd_pipe_high_priority[0]);
	if(fd_pipe_high_priority[1])
		::close(fd_pipe_high_priority[1]);

	if(fd_pipe_low_priority[0])
		::close(fd_pipe_low_priority[0]);
	if(fd_pipe_low_priority[1])
		::close(fd_pipe_low_priority[1]);

	if(fd_event)
		::close(fd_event);
}

/**************************************************************************
*	stopInput - stop reading rcin for plugins
*
**************************************************************************/
void CRCInput::stopInput(const bool ext)
{
	if (isLocked())
		return;

	input_stopped = true;
	close();
	if (ext)
		postMsg(NeutrinoMessages::LOCK_RC_EXTERN, 0);
}

bool CRCInput::isLocked(void)
{
	return input_stopped;
}

/**************************************************************************
*	restartInput - restart reading rcin after calling plugins
*
**************************************************************************/
void CRCInput::restartInput(const bool ext)
{
	if (!isLocked())
		return;

	close();
	open();
	input_stopped = false;
	if (ext)
		postMsg(NeutrinoMessages::UNLOCK_RC_EXTERN, 0);
}
#if 0 
//never used
int CRCInput::messageLoop( bool anyKeyCancels, int timeout )
{
	neutrino_msg_t      msg;
	neutrino_msg_data_t data;

	int res = menu_return::RETURN_REPAINT;

	bool doLoop = true;

	if ( timeout == -1 )
		timeout = g_settings.timing[SNeutrinoSettings::TIMING_MENU];

	uint64_t timeoutEnd = CRCInput::calcTimeoutEnd(timeout);

	while (doLoop)
	{
		g_RCInput->getMsgAbsoluteTimeout( &msg, &data, &timeoutEnd );

	if ( ( msg == CRCInput::RC_timeout ) ||
		CNeutrinoApp::getInstance()->backKey(msg) ||
		( msg == CRCInput::RC_ok ) )
			doLoop = false;
		else if (CNeutrinoApp::getInstance()->listModeKey(msg)) {
			// do nothing
		}
		else
		{
			int mr = CNeutrinoApp::getInstance()->handleMsg( msg, data );

			if ( mr & messages_return::cancel_all )
			{
				res = menu_return::RETURN_EXIT_ALL;
				doLoop = false;
			}
			else if ( mr & messages_return::unhandled )
			{
				if ((msg <= CRCInput::RC_MaxRC) &&
				    (data == 0))                     /* <- button pressed */
				{
					if ( anyKeyCancels )
						doLoop = false;
					else
						timeoutEnd = CRCInput::calcTimeoutEnd(timeout);
				}
			}
		}


	}
	return res;
}
#endif

int CRCInput::addTimer(uint64_t Interval, bool oneshot, bool correct_time )
{
	uint64_t timeNow = time_monotonic_us();

	timer _newtimer;
	if (!oneshot)
		_newtimer.interval = Interval;
	else
		_newtimer.interval = 0;

	_newtimer.id = timerid++;
	/* in theory, this uint32_t could overflow... */
	/* ...and timerid == 0 is used as "no timer" in many places. */
	if (timerid == 0)
		timerid++;

	if ( correct_time )
		_newtimer.times_out = timeNow+ Interval;
	else
		_newtimer.times_out = Interval;

	_newtimer.correct_time = correct_time;
//printf("adding timer %d (0x%" PRIx64 ", 0x%" PRIx64 ")\n", _newtimer.id, _newtimer.times_out, Interval);

	timer_mutex.lock();

	std::vector<timer>::iterator e;
	for ( e= timers.begin(); e!= timers.end(); ++e )
		if ( e->times_out> _newtimer.times_out )
			break;

	timers.insert(e, _newtimer);

	timer_mutex.unlock();
	return _newtimer.id;
}

void CRCInput::killTimer(uint32_t &id)
{
//printf("killing timer %d\n", id);
	if(id == 0)
		return;

	timer_mutex.lock();
	std::vector<timer>::iterator e;
	for ( e= timers.begin(); e!= timers.end(); ++e )
		if ( e->id == id )
		{
			timers.erase(e);
			break;
		}
	id = 0;
	timer_mutex.unlock();
}

void CRCInput::setTick(void (*fn)(void), uint64_t interval)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(timer_mutex);
	tick_fn = fn;
	tick_interval = interval;
	tick_due = time_monotonic_us() + interval;
}

int CRCInput::checkTimers()
{
	int _id = 0;
	uint64_t timeNow = time_monotonic_us();
	timer_mutex.lock();
	std::vector<timer>::iterator e;
	for ( e= timers.begin(); e!= timers.end(); ++e )
		if ( e->times_out< timeNow+ 2000 )
		{
//printf("timeout timer %d %llx %llx\n",e->id,e->times_out,timeNow );
			_id = e->id;
			if ( e->interval != 0 )
			{
				timer _newtimer;
				_newtimer.id = e->id;
				_newtimer.interval = e->interval;
				_newtimer.correct_time = e->correct_time;
				if ( _newtimer.correct_time )
					_newtimer.times_out = timeNow + e->interval;
				else
					_newtimer.times_out = e->times_out + e->interval;

				timers.erase(e);
				for ( e= timers.begin(); e!= timers.end(); ++e )
					if ( e->times_out> _newtimer.times_out )
						break;

				timers.insert(e, _newtimer);
			}
			else
				timers.erase(e);

			break;
        }
//        else
//    		printf("skipped timer %d %llx %llx\n",e->id,e->times_out, timeNow );
//printf("checkTimers: return %d\n", _id);
	timer_mutex.unlock();
	return _id;
}

int64_t CRCInput::calcTimeoutEnd(const int _timeout_in_seconds)
{
	uint64_t timeout_in_seconds = (_timeout_in_seconds == 0) ? INT_MAX : _timeout_in_seconds;
	return time_monotonic_us() + (timeout_in_seconds * 1000000);
}

int64_t CRCInput::calcTimeoutEnd_MS(const int timeout_in_milliseconds)
{
	return time_monotonic_us() + (timeout_in_milliseconds * 1000);
}

void CRCInput::getMsgAbsoluteTimeout(neutrino_msg_t * msg, neutrino_msg_data_t * data, uint64_t *TimeoutEnd, bool bAllowRepeatLR)
{
	uint64_t timeNow = time_monotonic_us();
	uint64_t diff;

	if ( *TimeoutEnd < timeNow+ 100 )
		diff = 100;  // Minimum Differenz...
	else
		diff = ( *TimeoutEnd - timeNow );

//printf("CRCInput::getMsgAbsoluteTimeout diff %llx TimeoutEnd %llx now %llx\n", diff, *TimeoutEnd, timeNow);
	getMsg_us( msg, data, diff, bAllowRepeatLR );
}

void CRCInput::getMsg(neutrino_msg_t * msg, neutrino_msg_data_t * data, int Timeout, bool bAllowRepeatLR)
{
	getMsg_us(msg, data, (uint64_t) Timeout * 100 * 1000, bAllowRepeatLR);
}

void CRCInput::getMsg_ms(neutrino_msg_t * msg, neutrino_msg_data_t * data, int Timeout, bool bAllowRepeatLR)
{
	getMsg_us(msg, data, (uint64_t) Timeout * 1000, bAllowRepeatLR);
}

uint32_t *CRCInput::setAllowRepeat(uint32_t *rk) {
	uint32_t *r = repeatkeys;
	repeatkeys = rk;
	return r;
}

bool checkLongPress(uint32_t key); // keybind_setup.cpp

bool CRCInput::mayLongPress(uint32_t key, bool bAllowRepeatLR)
{
	if (mayRepeat(key, bAllowRepeatLR))
		return false;
	if (longPressAny)
		return true;
	return checkLongPress(key);
}

bool CRCInput::mayRepeat(uint32_t key, bool bAllowRepeatLR)
{
	if((key == RC_up) || (key == RC_down)
	|| (key == RC_plus) || (key == RC_minus)
	|| (key == RC_page_down) || (key == RC_page_up)
	|| ((bAllowRepeatLR) && ((key == RC_left ) || (key == RC_right))))
		return true;

	if (repeatkeys) {
		uint32_t *k = repeatkeys;
		while (*k != RC_nokey) {
			if (*k == key) {
				return true;
			}
			k++;
		}
	}
	return false;
}

/* Whether a message asks the play of a script to end, and there is none on this
   thread. It is dropped then: it would close the windows here, and a teardown
   sends it again for as long as it waits for the play. */
static bool asksAnotherThread(const neutrino_msg_t msg, const neutrino_msg_data_t data)
{
	return msg == NeutrinoMessages::LEAVE_ALL && data != 0 && !stopsignal::playsHere();
}

void CRCInput::getMsg_us(neutrino_msg_t * msg, neutrino_msg_data_t * data, uint64_t Timeout, bool bAllowRepeatLR)
{
	/* whoever comes for a message has finished drawing, and goes on with it
	   after that; a program without a framebuffer draws nothing */
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	if (fb)
		fb->paintDone();
	waitMsg_us(msg, data, Timeout, bAllowRepeatLR);
	if (fb)
		fb->paintBegin();
}

void CRCInput::waitMsg_us(neutrino_msg_t * msg, neutrino_msg_data_t * data, uint64_t Timeout, bool bAllowRepeatLR)
{
	static uint64_t last_keypress = 0ULL;
	//uint64_t getKeyBegin;

	//static __u16 rc_last_key =  KEY_MAX;
	static __u16 rc_last_repeat_key =  KEY_MAX;

	struct timeval tvselect;
	uint64_t InitialTimeout = Timeout;
	int64_t targetTimeout;

	int timer_id;
	fd_set rfds;

	static CAcceptRetry event_retry;
	/* An event whose connection could not be taken keeps the event socket
	   readable: up to this time the loop waits for everything but that socket. */
	uint64_t event_pause_end = 0;

	*data = 0;
	last_key_repeated = false;

	/* SIGTERM or SIGINT came, or another thread takes the program down: then
	   the GUI thread gets no message any more, one that was put first neither */
	stopsignal::checkpoint();
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(first_mutex);
		while (!first_msgs.empty())
		{
			const struct event first = first_msgs.front();
			first_msgs.pop_front();
			if (asksAnotherThread(first.msg, first.data))
				continue;
			*msg = first.msg;
			*data = first.data;
			return;
		}
	}

	/* reopen a missing input device
	 * TODO: real hot-plugging, e.g. of keyboards and triggering this loop...
	 *       right now it is only run if some event is happening "by accident" */
	if (!input_stopped) {
		if (checkdev())
			open(true);
	}

	// wiederholung reinmachen - dass wirklich die ganze zeit bis timeout gewartet wird!
	uint64_t getKeyBegin = time_monotonic_us();

	while(1) {
		// SIGTERM or SIGINT came: does not return on the GUI thread
		stopsignal::checkpoint();
		/* what is left, counted from the start each time: a tick, a key
		   nobody gets or a timer removed meanwhile begins no new wait */
		const uint64_t passed = time_monotonic_us() - getKeyBegin;
		Timeout = InitialTimeout > passed ? InitialTimeout - passed : 0;
		timer_id = 0;
		/* the first timer to fall due and the tick, read under the lock:
		   other threads set them, and a timer added or removed moves the
		   list */
		uint32_t next_id = 0;
		uint64_t next_out = 0;
		timer_mutex.lock();
		if ( !timers.empty() )
		{
			next_id = timers[0].id;
			next_out = timers[0].times_out;
		}
		void (*tick)(void) = tick_fn;
		const uint64_t tick_out = tick_due;
		timer_mutex.unlock();
		const uint64_t wait_begin = time_monotonic_us();

		if ( next_id != 0 )
		{
			uint64_t t_n = wait_begin;
			if ( next_out< t_n )
			{
				timer_id = checkTimers();
				if ( timer_id == 0 )
					continue; // removed meanwhile
				*msg = NeutrinoMessages::EVT_TIMER;
				*data = timer_id;
				return;
			}
			else
			{
				targetTimeout = next_out - t_n;
				if ( (uint64_t) targetTimeout> Timeout)
					targetTimeout= Timeout;
				else
					timer_id = next_id;
			}
		}
		else
			targetTimeout= Timeout;

		// the tick only shortens the wait: what ends it stays the same
		bool wait_for_tick = false;
		if ( tick != NULL )
		{
			const uint64_t left = tick_out > wait_begin ? tick_out - wait_begin : 0;
			if ( left < (uint64_t) targetTimeout )
			{
				targetTimeout = left;
				wait_for_tick = true;
			}
		}

		// and so does the end of the event socket's pause
		const bool event_pause = event_pause_end > wait_begin;
		bool wait_for_event = false;
		if ( event_pause && event_pause_end - wait_begin < (uint64_t) targetTimeout )
		{
			targetTimeout = event_pause_end - wait_begin;
			wait_for_event = true;
		}

		tvselect.tv_sec = targetTimeout/1000000;
		tvselect.tv_usec = targetTimeout%1000000;

		FD_ZERO(&rfds);
		for (unsigned int i = 0; i < indev.size(); i++)
		{
			if (indev[i].fd != -1)
				FD_SET(indev[i].fd, &rfds);
		}
#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
		if (true)
#else
			if (fd_keyb> 0)
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */
				FD_SET(fd_keyb, &rfds);

		if (!event_pause)
			FD_SET(fd_event, &rfds);
		FD_SET(fd_pipe_high_priority[0], &rfds);
		FD_SET(fd_pipe_low_priority[0], &rfds);
		const int fd_stop = stopsignal::wakeFd();
		if (fd_stop != -1)
			FD_SET(fd_stop, &rfds);

		/* events keyPending() read ahead come first, so do not wait */
		bool have_peeked = false;
		for (unsigned int i = 0; i < indev.size(); i++)
			if (indev[i].fd != -1 && !indev[i].peeked.empty())
				have_peeked = true;
		if (have_peeked)
			tvselect.tv_sec = tvselect.tv_usec = 0;

		int status =  select(std::max(fd_max, fd_stop) + 1, &rfds, NULL, NULL, &tvselect);
		// nothing is read any more once the program is being taken down
		if (status != -1)
			stopsignal::checkpoint();

		if (have_peeked && status != -1) {
			for (unsigned int i = 0; i < indev.size(); i++)
				if (indev[i].fd != -1 && !indev[i].peeked.empty())
					FD_SET(indev[i].fd, &rfds);
			if (status == 0)
				status = 1;
		}

		if ( status == -1 )
		{
			// a signal handler ran: the wait goes on
			if (errno == EINTR)
				continue;
			perror("[neutrino - getMsg_us]: select returned ");
			// in case of an error return timeout...?!
			*msg = RC_timeout;
			*data = 0;
			return;
		}
		else if ( status == 0 ) // Timeout!
		{
			if ( wait_for_event )
				continue;
			if ( wait_for_tick )
			{
				tick();
				timer_mutex.lock();
				tick_due = time_monotonic_us() + tick_interval;
				timer_mutex.unlock();
				continue;
			}
			if ( timer_id != 0 )
			{
				timer_id = checkTimers();
				if ( timer_id != 0 )
				{
					*msg = NeutrinoMessages::EVT_TIMER;
					*data = timer_id;
					return;
				}
				else
					continue;
			}
			else
			{
				*msg = RC_timeout;
				*data = 0;
				return;
			}
		}

		if(FD_ISSET(fd_pipe_high_priority[0], &rfds))
		{
			struct event buf;

			// another thread that waits as well may have taken it
			if (read(fd_pipe_high_priority[0], &buf, sizeof(buf)) == (ssize_t) sizeof(buf))
			{
				if (asksAnotherThread(buf.msg, buf.data))
					continue;

				*msg  = buf.msg;
				*data = buf.data;

				// printf("got event from high-pri pipe %x %x\n", *msg, *data );

				return;
			}
		}


#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
		if (FD_ISSET(fd_keyb, &rfds))
		{
			uint32_t trkey = 0;
			char key = 0;
			read(fd_keyb, &key, sizeof(key));

			switch(key)
			{
				case 27: // <- Esc
					trkey = KEY_HOME;
					break;
				case 10: // <- Return
				case 'o':
					trkey = KEY_OK;
					break;
				case 'p':
					trkey = KEY_POWER;
					break;
				case 's':
					trkey = KEY_MENU;
					break;
				case 'h':
					trkey = KEY_HELP;
					break;
				case 'i':
					trkey = KEY_UP;
					break;
				case 'm':
					trkey = KEY_DOWN;
					break;
				case 'j':
					trkey = KEY_LEFT;
					break;
				case 'k':
					trkey = KEY_RIGHT;
					break;
				case 'r':
					trkey = KEY_RED;
					break;
				case 'g':
					trkey = KEY_GREEN;
					break;
				case 'y':
					trkey = KEY_YELLOW;
					break;
				case 'b':
					trkey = KEY_BLUE;
					break;
				case '0':
					trkey = RC_0;
					break;
				case '1':
					trkey = RC_1;
					break;
				case '2':
					trkey = RC_2;
					break;
				case '3':
					trkey = RC_3;
					break;
				case '4':
					trkey = RC_4;
					break;
				case '5':
					trkey = RC_5;
					break;
				case '6':
					trkey = RC_6;
					break;
				case '7':
					trkey = RC_7;
					break;
				case '8':
					trkey = RC_8;
					break;
				case '9':
					trkey = RC_9;
					break;
				case '+':
					trkey = RC_plus;
					break;
				case '-':
					trkey = RC_minus;
					break;
				case 'a':
					trkey = KEY_A;
					break;
				case 'u':
					trkey = KEY_U;
					break;
				case '/':
					trkey = KEY_SLASH;
					break;
				case '\\':
					trkey = KEY_BACKSLASH;
					break;
				default:
					trkey = RC_nokey;
			}
			if (trkey != RC_nokey)
			{
				*msg = trkey;
				*data = 0; /* <- button pressed */
				return;
			}
		}
#else
		/*
		   if(FD_ISSET(fd_keyb, &rfds))
		   {
		   char key = 0;
		   read(fd_keyb, &key, sizeof(key));
		   printf("keyboard: %d\n", rc_key);
		   }
		   */
#endif /* KEYBOARD_INSTEAD_OF_REMOTE_CONTROL */

		int fd_eventclient = -1;
		if(FD_ISSET(fd_event, &rfds)) {
			//printf("[neutrino] event - accept!\n");
			socklen_t          clilen;
			struct sockaddr_in cliaddr;
			clilen = sizeof(cliaddr);
			fd_eventclient = accept(fd_event, (struct sockaddr *) &cliaddr, &clilen);
			if (fd_eventclient >= 0)
				event_retry.taken();
			else if (event_retry.failed(errno, "neutrino event"))
				event_pause_end = time_monotonic_us() + CAcceptRetry::pause_ms * 1000;
		}

		if (fd_eventclient >= 0) {
			*msg = RC_nokey;
			//printf("[neutrino] network event - read!\n");
			CEventServer::eventHead emsg;
			int read_bytes= recv(fd_eventclient, &emsg, sizeof(emsg), MSG_WAITALL);
			//printf("[neutrino] event read %d bytes - following %d bytes\n", read_bytes, emsg.dataSize );
			if ( read_bytes == sizeof(emsg) && emsg.dataSize > EVENT_BODY_MAX ) {
				/* The size is the sender's. One no event has is not read at
				   all: all ones would make the buffer below one byte longer
				   than the largest number, which is no buffer. */
				printf("[neutrino] event 0x%x from 0x%x claims %u bytes, not read\n",
					emsg.eventID, emsg.initiatorID, emsg.dataSize);
			}
			else if ( read_bytes == sizeof(emsg) ) {
				bool dont_delete_p = false;

				unsigned char* p;
				p= new unsigned char[ emsg.dataSize + 1 ];
				if ( p!=NULL )
				{
					// an event without a body is the header alone; a read of nothing
					// would wait until the sender has closed its end
					read_bytes = emsg.dataSize ? recv(fd_eventclient, p, emsg.dataSize, MSG_WAITALL) : 0;
					//printf("[neutrino] eventbody read %d bytes - initiator %x\n", read_bytes, emsg.initiatorID );
					// a text whose sender left the end off ends here all the same
					p[emsg.dataSize] = 0;

					/* A sender that ran out of time part way through a body
					   closes and keeps the event to send again whole. What
					   came is less than the header says and is not handed on:
					   read as the event, it would be read past what arrived,
					   and the event would come a second time with the retry. */
					if (read_bytes < 0 || (unsigned int) read_bytes != emsg.dataSize)
						printf("[neutrino] event 0x%x from 0x%x cut short (%d of %u bytes), dropped\n",
							emsg.eventID, emsg.initiatorID, read_bytes, emsg.dataSize);
					else
#if 0
					if ( emsg.initiatorID == CEventServer::INITID_CONTROLD )
					{
						switch(emsg.eventID)
						{
							case CControldClient::EVT_VOLUMECHANGED :
								*msg = NeutrinoMessages::EVT_VOLCHANGED;
								*data = 0;
								break;
							case CControldClient::EVT_MUTECHANGED :
								*msg = NeutrinoMessages::EVT_MUTECHANGED;
								*data = (unsigned) p;
								dont_delete_p = true;
								break;
							case CControldClient::EVT_VCRCHANGED :
								*msg = NeutrinoMessages::EVT_VCRCHANGED;
								*data = *(int*) p;
								break;
							case CControldClient::EVT_MODECHANGED :
								*msg = NeutrinoMessages::EVT_MODECHANGED;
								*data = *(int*) p;
								break;
							default:
								printf("[neutrino] event INITID_CONTROLD - unknown eventID 0x%x\n",  emsg.eventID );
						}
					}
					else 
#endif
					if ( emsg.initiatorID == CEventServer::INITID_HTTPD )
					{
						switch(emsg.eventID)
						{
							case NeutrinoMessages::SHUTDOWN :
								*msg = NeutrinoMessages::SHUTDOWN;
								*data = 0;
								break;
							case NeutrinoMessages::REBOOT :
								*msg = NeutrinoMessages::REBOOT;
								*data = 0;
								break;
							case NeutrinoMessages::RESTART :
								*msg = NeutrinoMessages::RESTART;
								*data = 0;
								break;
							case NeutrinoMessages::EVT_POPUP :
								*msg = NeutrinoMessages::EVT_POPUP;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case NeutrinoMessages::EVT_EXTMSG :
								*msg = NeutrinoMessages::EVT_EXTMSG;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case NeutrinoMessages::EVT_API_MESSAGE :
							{
								/* A kind byte, the message's number, then the
								   sender and the text, each ending in a zero byte,
								   the text's the last byte. The reader has only the
								   pointer, so a body laid out otherwise is dropped
								   here, where its size is still known. */
								const unsigned head = 1 + sizeof(uint32_t);
								// The size first: no offset is taken into a body too short to hold one.
								const unsigned char *last = emsg.dataSize >= head + 2 ? p + emsg.dataSize - 1 : NULL;
								const unsigned char *sender_end = last != NULL
									? (const unsigned char *) memchr(p + head, 0, emsg.dataSize - head - 1) : NULL;
								if (sender_end != NULL && p[0] <= 1 && *last == 0 &&
								    memchr(sender_end + 1, 0, last - (sender_end + 1)) == NULL)
								{
									*msg = NeutrinoMessages::EVT_API_MESSAGE;
									*data = (unsigned long) p;
									dont_delete_p = true;
								}
								else
									printf("[neutrino] event INITID_HTTPD - message of %u bytes not laid out as one, dropped\n",
										emsg.dataSize);
								break;
							}
							case NeutrinoMessages::CHANGEMODE :	// Change
								*msg = NeutrinoMessages::CHANGEMODE;
								*data = *(unsigned long*) p;
								break;
							case NeutrinoMessages::STANDBY_TOGGLE :
								*msg = NeutrinoMessages::STANDBY_TOGGLE;
								*data = 0;
								break;
							case NeutrinoMessages::STANDBY_ON :
								*msg = NeutrinoMessages::STANDBY_ON;
								*data = 0;
								break;
							case NeutrinoMessages::STANDBY_OFF :
								*msg = NeutrinoMessages::STANDBY_OFF;
								*data = 0;
								break;
							case NeutrinoMessages::EVT_START_PLUGIN :
								*msg = NeutrinoMessages::EVT_START_PLUGIN;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case NeutrinoMessages::EVT_RELOAD_PLUGINS :
								*msg = NeutrinoMessages::EVT_RELOAD_PLUGINS;
								*data = 0;
								break;
							case NeutrinoMessages::EVT_START_TIMESHIFT :
								*msg = NeutrinoMessages::EVT_START_TIMESHIFT;
								*data = 0;
								break;
							case NeutrinoMessages::EVT_STOP_TIMESHIFT :
								*msg = NeutrinoMessages::EVT_STOP_TIMESHIFT;
								*data = 0;
								break;
							case NeutrinoMessages::LOCK_RC :
								*msg = NeutrinoMessages::LOCK_RC;
								*data = 0;
								break;
							case NeutrinoMessages::UNLOCK_RC :
								*msg = NeutrinoMessages::UNLOCK_RC;
								*data = 0;
								break;
							case NeutrinoMessages::RELOAD_SETUP :
								*msg = NeutrinoMessages::RELOAD_SETUP;
								*data = 0;
								break;
							case NeutrinoMessages::EVT_HDMI_CEC_VIEW_ON:
								*msg          = NeutrinoMessages::EVT_HDMI_CEC_VIEW_ON;
								*data         = 0;
								break;
							case NeutrinoMessages::EVT_HDMI_CEC_STANDBY:
								*msg          = NeutrinoMessages::EVT_HDMI_CEC_STANDBY;
								*data         = 0;
								break;
							case NeutrinoMessages::EVT_SET_MUTE :
								*msg = NeutrinoMessages::EVT_SET_MUTE;
								*data = *(char*) p;
								break;
							case NeutrinoMessages::EVT_SET_VOLUME :
								*msg = NeutrinoMessages::EVT_SET_VOLUME;
								*data = *(char*) p;
								break;
							case NeutrinoMessages::RECORD_START :
								*msg = NeutrinoMessages::RECORD_START;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case NeutrinoMessages::RECORD_STOP :
								*msg = NeutrinoMessages::RECORD_STOP;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							default:
								printf("[neutrino] event INITID_HTTPD - unknown eventID 0x%x\n",  emsg.eventID );
						}
					}
					else if ( emsg.initiatorID == CEventServer::INITID_SECTIONSD )
					{
						//printf("[neutrino] event - from SECTIONSD %x %x\n", emsg.eventID, *(unsigned*) p);
						switch(emsg.eventID)
						{
							case CSectionsdClient::EVT_TIMESET:
							{
								printf("[neutrino] CSectionsdClient::EVT_TIMESET: timediff %" PRId64 "\n", *(int64_t*) p);
								/* compensate last_keypress for autorepeat / long press detection
								 * I doubt this works correcty, if we had kernel 3.4+, using
								 * EVIOCSCLOCKID ioctl would be better.
								 * Still guessing the logic behind the condition... */
								if ((int64_t)last_keypress > *(int64_t*)p)
									last_keypress += *(int64_t *)p;

								*msg          = NeutrinoMessages::EVT_TIMESET;
								*data         = (neutrino_msg_data_t) p;
								dont_delete_p = true;
								break;
							}
							case CSectionsdClient::EVT_GOT_CN_EPG:
								printf("[neutrino] CSectionsdClient::EVT_GOT_CN_EPG\n");
								*msg          = NeutrinoMessages::EVT_CURRENTNEXT_EPG;
								*data         = (neutrino_msg_data_t) p;
								dont_delete_p = true;
								break;
							case CSectionsdClient::EVT_WRITE_SI_FINISHED:
								*msg          = NeutrinoMessages::EVT_SI_FINISHED;
								*data         = 0;
								break;
							case CSectionsdClient::EVT_EIT_COMPLETE:
								printf("[neutrino] CSectionsdClient::EVT_EIT_COMPLETE\n");
								*msg          = NeutrinoMessages::EVT_EIT_COMPLETE;
								*data         = (neutrino_msg_data_t) p;
								dont_delete_p = true;
								break;
#if 0
							case CSectionsdClient::EVT_SERVICES_UPDATE:
								*msg          = NeutrinoMessages::EVT_SERVICES_UPD;
								*data         = 0;
								break;
							case CSectionsdClient::EVT_BOUQUETS_UPDATE:
								break;
#endif
							case CSectionsdClient::EVT_RELOAD_XMLTV:
								*msg          = NeutrinoMessages::EVT_RELOAD_XMLTV;
								*data         = 0;
								break;
							default:
								printf("[neutrino] event INITID_SECTIONSD - unknown eventID 0x%x\n",  emsg.eventID );
						}
					}
					else if ( emsg.initiatorID == CEventServer::INITID_ZAPIT )
					{
						//printf("[neutrino] event - from ZAPIT %x %x\n", emsg.eventID, *(unsigned*) p);
						switch(emsg.eventID)
						{
							case CZapitClient::EVT_RECORDMODE_ACTIVATED:
								*msg  = NeutrinoMessages::EVT_RECORDMODE;
								*data = true;
								break;
							case CZapitClient::EVT_RECORDMODE_DEACTIVATED:
								*msg  = NeutrinoMessages::EVT_RECORDMODE;
								*data = false;
								break;
							case CZapitClient::EVT_ZAP_COMPLETE:
								*msg = NeutrinoMessages::EVT_ZAP_COMPLETE;
								break;
							case CZapitClient::EVT_ZAP_FAILED:
								*msg = NeutrinoMessages::EVT_ZAP_FAILED;
								break;
							case CZapitClient::EVT_ZAP_SUB_FAILED:
								*msg = NeutrinoMessages::EVT_ZAP_SUB_FAILED;
								break;
							case CZapitClient::EVT_ZAP_COMPLETE_IS_NVOD:
								*msg = NeutrinoMessages::EVT_ZAP_ISNVOD;
								break;
							case CZapitClient::EVT_ZAP_SUB_COMPLETE:
								*msg = NeutrinoMessages::EVT_ZAP_SUB_COMPLETE;
								break;
							case CZapitClient::EVT_SCAN_COMPLETE:
								*msg  = NeutrinoMessages::EVT_SCAN_COMPLETE;
								*data = 0;
								break;
							case CZapitClient::EVT_SCAN_NUM_TRANSPONDERS:
								*msg  = NeutrinoMessages::EVT_SCAN_NUM_TRANSPONDERS;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_REPORT_NUM_SCANNED_TRANSPONDERS:
								*msg  = NeutrinoMessages::EVT_SCAN_REPORT_NUM_SCANNED_TRANSPONDERS;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_FOUND_A_CHAN:
								*msg = NeutrinoMessages::EVT_SCAN_FOUND_A_CHAN;
								break;
							case CZapitClient::EVT_SCAN_SERVICENAME:
								*msg = NeutrinoMessages::EVT_SCAN_SERVICENAME;
								break;
							case CZapitClient::EVT_SCAN_FOUND_TV_CHAN:
								*msg  = NeutrinoMessages::EVT_SCAN_FOUND_TV_CHAN;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_FOUND_RADIO_CHAN:
								*msg  = NeutrinoMessages::EVT_SCAN_FOUND_RADIO_CHAN;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_FOUND_DATA_CHAN:
								*msg  = NeutrinoMessages::EVT_SCAN_FOUND_DATA_CHAN;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_REPORT_FREQUENCYP:
								*msg  = NeutrinoMessages::EVT_SCAN_REPORT_FREQUENCYP;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_NUM_CHANNELS:
								*msg = NeutrinoMessages::EVT_SCAN_NUM_CHANNELS;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_PROVIDER:
								*msg = NeutrinoMessages::EVT_SCAN_PROVIDER;
								break;
							case CZapitClient::EVT_SCAN_SATELLITE:
								*msg = NeutrinoMessages::EVT_SCAN_SATELLITE;
								break;
							case CZapitClient::EVT_BOUQUETS_CHANGED:
								*msg  = NeutrinoMessages::EVT_BOUQUETSCHANGED;
								*data = 0;
								break;
							case CZapitClient::EVT_SERVICES_CHANGED:
								*msg  = NeutrinoMessages::EVT_SERVICESCHANGED;
								*data = 0;
								break;
							case CZapitClient::EVT_ZAP_CA_CLEAR:
								*msg  = NeutrinoMessages::EVT_ZAP_CA_CLEAR;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_ZAP_CA_LOCK:
								*msg  = NeutrinoMessages::EVT_ZAP_CA_LOCK;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_ZAP_CA_FTA:
								*msg  = NeutrinoMessages::EVT_ZAP_CA_FTA;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_ZAP_CA_ID :
								*msg = NeutrinoMessages::EVT_ZAP_CA_ID;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SCAN_FAILED:
								*msg  = NeutrinoMessages::EVT_SCAN_FAILED;
								*data = 0;
								break;
							case CZapitClient::EVT_ZAP_MOTOR:
								*msg  = NeutrinoMessages::EVT_ZAP_MOTOR;
								*data = *(unsigned*) p;
								break;
							case CZapitClient::EVT_SDT_CHANGED:
								*msg          = NeutrinoMessages::EVT_SERVICES_UPD;
								*data         = 0;
								break;
							case CZapitClient::EVT_PMT_CHANGED:
								*msg          = NeutrinoMessages::EVT_PMT_CHANGED;
								*data = (neutrino_msg_data_t) p;
								dont_delete_p = true;
								break;
							case CZapitClient::EVT_TUNE_COMPLETE:
								*msg          = NeutrinoMessages::EVT_TUNE_COMPLETE;
								*data = (neutrino_msg_data_t) p;
								break;
							case CZapitClient::EVT_BACK_ZAP_COMPLETE:
								*msg          = NeutrinoMessages::EVT_BACK_ZAP_COMPLETE;
								*data = (neutrino_msg_data_t) p;
								break;
							case CZapitClient::EVT_WEBTV_ZAP_COMPLETE:
								*msg          = NeutrinoMessages::EVT_WEBTV_ZAP_COMPLETE;
								*data = (neutrino_msg_data_t) p;
								break;
							case CZapitClient::EVT_TUNER_BACK:
								*msg          = NeutrinoMessages::EVT_TUNER_BACK;
								*data         = 0;
								break;
							default:
								printf("[neutrino] event INITID_ZAPIT - unknown eventID 0x%x\n",  emsg.eventID );
						}
						if (((*msg) >= CRCInput::RC_WithData) && ((*msg) < CRCInput::RC_WithDataEnd))
						{
							*data         = (neutrino_msg_data_t) p;
							dont_delete_p = true;
						}
					}
					else if ( emsg.initiatorID == CEventServer::INITID_TIMERD )
					{
						/*
						   if (emsg.eventID==CTimerdClient::EVT_ANNOUNCE_NEXTPROGRAM)
						   {
						   }

						   if (emsg.eventID==CTimerdClient::EVT_NEXTPROGRAM)
						   {
						 *msg = NeutrinoMessages::EVT_NEXTPROGRAM;
						 *data = (neutrino_msg_data_t) p;
						 dont_delete_p = true;
						 }
						 */
						switch(emsg.eventID)
						{
							case CTimerdClient::EVT_ANNOUNCE_RECORD :
								*msg = NeutrinoMessages::ANNOUNCE_RECORD;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_ANNOUNCE_ZAPTO :
								*msg = NeutrinoMessages::ANNOUNCE_ZAPTO;
								*data = (neutrino_msg_data_t)p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_ANNOUNCE_SHUTDOWN :
								*msg = NeutrinoMessages::ANNOUNCE_SHUTDOWN;
								*data = 0;
								break;
							case CTimerdClient::EVT_ANNOUNCE_SLEEPTIMER :
								*msg = NeutrinoMessages::ANNOUNCE_SLEEPTIMER;
								*data = 0;
								break;
							case CTimerdClient::EVT_SLEEPTIMER :
								*msg = NeutrinoMessages::SLEEPTIMER;
								*data = 0;
								break;
							case CTimerdClient::EVT_RECORD_START :
								*msg = NeutrinoMessages::RECORD_START;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_RECORD_STOP :
								*msg = NeutrinoMessages::RECORD_STOP;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_ZAPTO :
								*msg = NeutrinoMessages::ZAPTO;
								*data = (unsigned long)  p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_SHUTDOWN :
								*msg = NeutrinoMessages::SHUTDOWN;
								*data = 0;
								break;
							case CTimerdClient::EVT_STANDBY_ON :
								*msg = NeutrinoMessages::STANDBY_ON;
								*data = 0;
								break;
							case CTimerdClient::EVT_STANDBY_OFF :
								*msg = NeutrinoMessages::STANDBY_OFF;
								*data = 0;
								break;
							case CTimerdClient::EVT_REMIND :
								*msg = NeutrinoMessages::REMIND;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_EXEC_PLUGIN :
								*msg = NeutrinoMessages::EVT_START_PLUGIN;
								*data = (unsigned long) p;
								dont_delete_p = true;
								break;
							case CTimerdClient::EVT_TIMERLIST_CHANGED :
								*msg = NeutrinoMessages::EVT_TIMERLIST_CHANGED;
								*data = 0;
								break;
							default :
								printf("[neutrino] event INITID_TIMERD - unknown eventID 0x%x\n",  emsg.eventID );

						}
					}
					else if (emsg.initiatorID == CEventServer::INITID_NEUTRINO)
					{
						printf("CRCInput::getMsg_us: INITID_NEUTRINO: msg %x size %d data %p\n", (int) emsg.eventID, emsg.dataSize, p);
						if (emsg.eventID == NeutrinoMessages::EVT_HOTPLUG) {
							printf("EVT_HOTPLUG: [%s]\n", (char *) p);
							*msg  = emsg.eventID;
							*data = (neutrino_msg_data_t) p;
							dont_delete_p = true;
						}
#if 0
						if ((emsg.eventID == NeutrinoMessages::EVT_RECORDING_ENDED) &&
								(read_bytes == sizeof(stream2file_status2_t)))
						{
							*msg  = NeutrinoMessages::EVT_RECORDING_ENDED;
							*data = (neutrino_msg_data_t) p;
							dont_delete_p = true;
						}
#endif
					}
					else if (emsg.initiatorID == CEventServer::INITID_GENERIC_INPUT_EVENT_PROVIDER)
					{
						if (read_bytes == sizeof(int))
						{
							*msg  = *(int *)p;
							*data = emsg.eventID;
						}
					}
					else
						printf("[neutrino] event - unknown initiatorID 0x%x\n",  emsg.initiatorID);

					if (!dont_delete_p) {
						delete[] p;
						p = NULL;
					}
				}
			}
			else
			{
				printf("[neutrino] event - read failed!\n");
			}

			::close(fd_eventclient);

			if ( *msg != RC_nokey )
			{
				// raus hier :)
				//printf("[neutrino] event 0x%x\n", *msg);
				return;
			}
		}

		/* iterate backwards or the vector will be corrupted by the indev.erase(i) */
		std::vector<in_dev>::iterator i = indev.end();
		while (i != indev.begin()) {
			--i;
			if (((*i).fd != -1) && (FD_ISSET((*i).fd, &rfds))) {
				uint64_t now_pressed = 0;
				t_input_event ev;
				memset(&ev, 0, sizeof(ev));
				/* we later check for ev.type = EV_SYN = 0x00, so set something invalid here... */
				ev.type = EV_MAX;
				int ret;
				if (!(*i).peeked.empty()) {
					ev = (*i).peeked.front();
					(*i).peeked.pop_front();
					ret = sizeof(t_input_event);
				} else
					ret = read((*i).fd, &ev, sizeof(t_input_event));
				if (ret != sizeof(t_input_event)) {
					if (errno == ENODEV) {
						/* hot-unplugged? */
						::close((*i).fd);
						i = indev.erase(i);
					}
					continue;
				}
				if (ev.type != EV_KEY)
					continue; /* ignore... */
				/* The coolstream driver hands a written EV_SYN back as key 0. Taken
				   as a key, it ends a pending long press as a short press of key 0. */
				if (ev.code == KEY_RESERVED)
					continue;
				/* try to compensate for possible changes in wall clock
				 * kernel ev.time default uses CLOCK_REALTIME, as does gettimeofday().
				 * so subtract gettimeofday() from ev.time and then add
				 * CLOCK_MONOTONIC, which is supposed to not change with settimeofday.
				 * Everything would be much easier if we could use the post-kernel 3.4
				 * EVIOCSCLOCKID ioctl :-) */
				struct timespec t1;
				// Check if input_event_sec macro is defined
				#ifdef input_event_sec
					// Use input_event_sec and input_event_usec macros if they are defined
					now_pressed = ev.input_event_sec * 1000000ULL + ev.input_event_usec;
				#else
					// Fallback for older versions that use timeval directly
					now_pressed = ev.time.tv_sec * 1000000ULL + ev.time.tv_usec;
				#endif

				// Get the current time using clock_gettime
				if (!clock_gettime(CLOCK_MONOTONIC, &t1)) {
					struct timeval t2;
					// Get the current time using gettimeofday
					gettimeofday(&t2, NULL);
					// Calculate now_pressed using timespec and timeval
					now_pressed += t1.tv_sec * 1000000ULL + t1.tv_nsec / 1000;
					now_pressed -= (t2.tv_usec + t2.tv_sec * 1000000ULL);
				}
				SHTDCNT::getInstance()->resetSleepTimer();
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
				if ((ev.code == 0 || ev.code == 1) && ev.value && firstKey)
					continue;
#endif
				if (ev.value && firstKey) {
					firstKey = false;
					CTimerManager::getInstance()->cancelShutdownOnWakeup();
				}

				/* Whether this node hands releases at all decides how a
				   caller waiting for one can count on it; learnt per node, as
				   a usb keyboard does while a coolstream remote may not. */
				if (ev.value == 0)
					(*i).releases = true;
				releases_seen = (*i).releases;
				uint32_t trkey = translate(ev.code);
				d_printf("key: %04x value %d, translate: %04x -%s-\n", ev.code, ev.value, trkey, getKeyName(trkey).c_str());
				if (trkey == RC_nokey)
					continue;

				if (g_settings.longkeypress_duration > LONGKEYPRESS_OFF) {
					uint64_t longPressNow = time_monotonic_us();
					if (ev.value == 0 && longPressEnd) {
						if (longPressNow < longPressEnd) {
							// Key was a potential long press, but wasn't pressed long enough
							longPressEnd = 0;
							ev.value = 1;
						} else {
							// Long-press, key released after time limit
							longPressEnd = 0;
							continue;
						}
					} else if (ev.value == 1 && mayLongPress(trkey, bAllowRepeatLR)) {
						// A long-press may start here.
						longPressEnd = longPressNow + 1000 * g_settings.longkeypress_duration;
						rc_last_key = KEY_MAX;
						continue;
					} else if (ev.value == 2 && longPressEnd) {
						if (longPressEnd < longPressNow) {
							// Key was pressed long enough.
							ev.value = 1;
							trkey |= RC_Repeat;
						} else {
							// Long-press, but key still not released. Skip.
							continue;
						}
					}
				}

				if (ev.value) {
					d_printf("rc_last_key %04x rc_last_repeat_key %04x\n\n", rc_last_key, rc_last_repeat_key);
					bool keyok = true;
					/* A key held down: the same key again before it was let go.
					   A driver that hands no release (hd1/hd2 may not) leaves
					   rc_last_key set, so a second press of its own counts as
					   held only while it comes as fast as the driver repeats. */
					bool held = (trkey == rc_last_key);
					if (held && !releases_seen) {
						uint64_t hold_us = 1000ULL * (repeat_start_ms > repeat_period_ms ? repeat_start_ms : repeat_period_ms) + 150000ULL;
						if (now_pressed < last_keypress || now_pressed > last_keypress + hold_us)
							held = false;
					}
#if 0
					uint64_t now_pressed;
					tv = ev.time;
					now_pressed = (uint64_t) tv.tv_usec + (uint64_t)((uint64_t) tv.tv_sec * (uint64_t) 1000000);
#endif
					if (trkey == rc_last_key) {
						/* only allow selected keys to be repeated */
						if (mayRepeat(trkey, bAllowRepeatLR) ||
						    (g_settings.shutdown_real_rcdelay && ((trkey == RC_standby) &&
#if HAVE_CST_HARDWARE
						    (cs_get_revision() > 7)
#else
						    (g_info.hw_caps->can_shutdown)
#endif
						)))
						{
#ifdef ENABLE_REPEAT_CHECK
							if (rc_last_repeat_key != trkey) {
								if ((now_pressed > last_keypress + repeat_block) ||
										/* accept all keys after time discontinuity: */
										(now_pressed < last_keypress))
									rc_last_repeat_key = trkey;
								else
									keyok = false;
							}
#endif
						}
						else
							keyok = false;
					}
					else
						rc_last_repeat_key = KEY_MAX;

					rc_last_key = trkey;

					if (keyok) {
#ifdef ENABLE_REPEAT_CHECK
						if ((now_pressed > last_keypress + repeat_block_generic) ||
								/* accept all keys after time discontinuity: */
								(now_pressed < last_keypress))
							rc_last_repeat_key = trkey;
#endif
						{
							last_keypress = now_pressed;
							last_key_repeated = held;

							*msg = trkey;
							*data = 0; /* <- button pressed */
							return;
						}
					} /*if keyok */
				} /* if (ev.value) */
				else {
					// clear rc_last_key on keyup event
					rc_last_key = KEY_MAX;
					if (trkey == RC_standby) {
						*msg = RC_standby;
						*data = 1; /* <- button released */
						return;
					}
					if (release_events) {
						*msg = trkey | RC_Release;
						*data = 1; /* <- button released */
						return;
					}
				}
			}/* if FDSET */
		} /* for NUMBER_OF_EVENT_DEVICES */

		if(FD_ISSET(fd_pipe_low_priority[0], &rfds))
		{
			struct event buf;

			// as with the pipe above
			if (read(fd_pipe_low_priority[0], &buf, sizeof(buf)) == (ssize_t) sizeof(buf))
			{
				if (asksAnotherThread(buf.msg, buf.data))
					continue;

				*msg  = buf.msg;
				*data = buf.data;

				// printf("got event from low-pri pipe %x %x\n", *msg, *data );

				return;
			}
		}

		if ( InitialTimeout == 0 )
		{
			//nicht warten wenn kein key da ist
			*msg = RC_timeout;
			*data = 0;
			return;
		}
		else
		{
			const uint64_t spent = time_monotonic_us() - getKeyBegin;
			if( InitialTimeout <= spent )
			{
				*msg = RC_timeout;
				*data = 0;
				return;
			}
		}
	}
}

bool CRCInput::postInjectedKey(int wire)
{
	/* The line the read loop writes for a press, in the builds it writes it
	   in, so a key that never went through a node is on the console with the
	   others. A press only: the loop is handed no release. */
	const uint32_t trkey = translate(wire);
	d_printf("key: %04x value %d, translate: %04x -%s-\n", wire, 1, trkey, getKeyName(trkey).c_str());
	if (trkey == RC_nokey)
		return false;
	return postMsg((neutrino_msg_t) trkey, 0);
}

bool CRCInput::postMsg(const neutrino_msg_t msg, const neutrino_msg_data_t data, const bool Priority)
{
//	printf("postMsg %x %x %d\n", msg, data, Priority );

	if (offerMsg(msg, data, Priority))
		return true;

	printf("[rcinput] postMsg: queue refused msg 0x%lx: %s\n", msg, strerror(errno));
	return false;
}

bool CRCInput::offerMsg(const neutrino_msg_t msg, const neutrino_msg_data_t data, const bool Priority)
{
	struct event buf;
	buf.msg  = msg;
	buf.data = data;

	const int fd = Priority ? fd_pipe_high_priority[1] : fd_pipe_low_priority[1];

	/* A key is counted before the pipe has it and told as on its way until
	   then, in that order, see keyMark(). */
	const bool key = msg < RC_Events;
	if (key)
	{
		++posting_keys;
		++posted_keys;
	}
	const bool taken = write(fd, &buf, sizeof(buf)) == (ssize_t) sizeof(buf);
	const int refused = errno;
	if (key)
		--posting_keys;
	if (taken)
		return true;

	/* A record this small never lands in a pipe by halves, so a short count
	   means nothing arrived and the reader will not free the payload. */
	if (msg >= RC_WithData && msg < RC_WithDataEnd)
		delete[] (unsigned char *) data;

	errno = refused;
	return false;
}

void CRCInput::postMsgFirst(const neutrino_msg_t msg, const neutrino_msg_data_t data)
{
	struct event buf;
	buf.msg  = msg;
	buf.data = data;

	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(first_mutex);
	first_msgs.push_back(buf);
}

void CRCInput::putMsgBack(const neutrino_msg_t msg, const neutrino_msg_data_t data)
{
	struct event buf;
	buf.msg  = msg;
	buf.data = data;

	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(first_mutex);
	first_msgs.push_front(buf);
}

bool CRCInput::firstPending(void)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(first_mutex);
	return !first_msgs.empty();
}

bool CRCInput::postedPending(void)
{
	struct pollfd p[2];
	p[0].fd = fd_pipe_high_priority[0];
	p[1].fd = fd_pipe_low_priority[0];
	p[0].events = p[1].events = POLLIN;
	p[0].revents = p[1].revents = 0;
	return poll(p, 2, 0) > 0 && ((p[0].revents | p[1].revents) & POLLIN);
}

bool CRCInput::keyboardPending(void)
{
#ifdef KEYBOARD_INSTEAD_OF_REMOTE_CONTROL
	/* The characters that wait, not whether a read would come back: at the
	   end of a file, and on a device that has none, one comes back at once
	   with nothing. */
	int waiting = 0;
	return ioctl(fd_keyb, FIONREAD, &waiting) == 0 && waiting > 0;
#else
	return false;
#endif
}

bool CRCInput::eventPending(void)
{
	struct pollfd p;
	p.fd = fd_event;
	p.events = POLLIN;
	p.revents = 0;
	return poll(&p, 1, 0) > 0 && (p.revents & POLLIN);
}

bool CRCInput::nodePending(void)
{
	bool cut = false;
	return keyAhead(&cut) || cut;
}

bool CRCInput::inputPending(void)
{
	/* A key on its way first: by the time the pipes are looked at it is in
	   one of them or still counted as on its way. */
	return posting_keys != 0 || firstPending() || postedPending() || eventPending() || keyboardPending() || nodePending();
}

unsigned int CRCInput::keyMark(void) const
{
	return posted_keys;
}

bool CRCInput::keysSince(unsigned int mark)
{
	return posted_keys != mark || firstPending() || keyboardPending() || nodePending();
}

bool CRCInput::keyPending(void)
{
	return keyAhead(NULL);
}

bool CRCInput::keyAhead(bool *cut)
{
	/* bounds what is held back, should a node never run dry */
	static const size_t max_peeked = 64;
	/* bounds the records read from a node in one call, kept or dropped, so
	   a node that keeps handing records ends the loop all the same; what is
	   left stays queued for getMsg */
	static const unsigned int max_reads = 256;
	bool pending = false;

	/* close() empties indev under this lock and is reached from other
	   threads too (stopInput() for a remote control lock sent to zapit);
	   held here, a node and the events kept for it stay while they are
	   read. The reads do not block and are bounded, so close() waits only
	   briefly. */
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	for (unsigned int i = 0; i < indev.size(); i++)
	{
		in_dev &d = indev[i];
		if (d.fd == -1)
			continue;
		t_input_event ev;
		unsigned int reads = 0;
		bool dry = false;
		/* the nodes are opened O_NONBLOCK: this ends with what is there */
		while (!dry && d.peeked.size() < max_peeked && reads++ < max_reads)
		{
			if (read(d.fd, &ev, sizeof(t_input_event)) != sizeof(t_input_event))
				dry = true;
			/* what getMsg drops anyway (EV_SYN after every key, the
			   coolstream driver's echo as key 0) is not kept */
			else if (ev.type == EV_KEY && ev.code != KEY_RESERVED)
				d.peeked.push_back(ev);
		}
		// Ended at a bound: what the node has behind that is not known.
		if (!dry && cut)
			*cut = true;
		for (std::deque<t_input_event>::const_iterator it = d.peeked.begin(); it != d.peeked.end(); ++it)
			if (it->value != 0)
				pending = true;
	}
	return pending;
}

void CRCInput::clearRCMsg()
{
	t_input_event ev;

	for (unsigned int i = 0; i < indev.size(); i++)
	{
		indev[i].peeked.clear();
		if (indev[i].fd != -1)
		{
			while (read(indev[i].fd, &ev, sizeof(t_input_event)) == sizeof(t_input_event))
				;
		}
	}
	rc_last_key =  KEY_MAX;
}

void CRCInput::dropFrontKeys(void)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(first_mutex);
	while (!first_msgs.empty() && first_msgs.front().msg < RC_Events)
		first_msgs.pop_front();
}

/**************************************************************************
*       isNumeric - test if key is 0..9
*
**************************************************************************/
bool CRCInput::isNumeric(const neutrino_msg_t key)
{
	return ((key == RC_0) || ((key >= RC_1) && (key <= RC_9)));
}

/**************************************************************************
*       getNumericValue - return numeric value of the key or -1
*
**************************************************************************/
int CRCInput::getNumericValue(const neutrino_msg_t key)
{
	return ((key == RC_0) ? (int)0 : (((key >= RC_1) && (key <= RC_9)) ? (int)(key - RC_1 + 1) : (int)-1));
}

/**************************************************************************
*       convertDigitToKey - return key representing digit or RC_nokey
*
**************************************************************************/
static const unsigned int digit_to_key[10] = {CRCInput::RC_0, CRCInput::RC_1, CRCInput::RC_2, CRCInput::RC_3, CRCInput::RC_4, CRCInput::RC_5, CRCInput::RC_6, CRCInput::RC_7, CRCInput::RC_8, CRCInput::RC_9};

unsigned int CRCInput::convertDigitToKey(const unsigned int digit)
{
	return (digit < 10) ? digit_to_key[digit] : RC_nokey;
}

/**************************************************************************
*       getUnicodeValue - return unicode value of the key or \0
*
**************************************************************************/
#define UNICODE_VALUE_SIZE 58
static const char unicode_value[UNICODE_VALUE_SIZE * 2] =
	"\0\0" "\0\0" "1\0"  "2\0" "3\0" "4\0"  "5\0"  "6\0"  "7\0"    "8\0"  "9\0"  "0\0"  "-\0"  "=\0" "\0\0" "\0\0"
	 "Q\0"  "W\0" "E\0"  "R\0" "T\0" "Y\0"  "U\0"  "I\0"  "O\0"    "P\0"  "{\0"  "}\0" "\0\0" "\0\0"  "A\0"  "S\0"
	 "D\0"  "F\0" "G\0"  "H\0" "J\0" "K\0"  "L\0"  ";\0"  "'\0" "\140\0" "\0\0" "\\\0"  "Z\0"  "X\0"  "C\0"  "V\0"
	 "B\0"  "N\0" "M\0" "\0\0" ".\0" "/\0" "\0\0" "\0\0" "\0\0"      " ";

const char *CRCInput::getUnicodeValue(const neutrino_msg_t key)
{
	if (key < UNICODE_VALUE_SIZE)
		return unicode_value + key * 2;
	return ""; 
}

/**************************************************************************
*       transforms the rc-key to const char *
*
**************************************************************************/
const char *CRCInput::findSpecialKeyName(const unsigned int key)
{
	switch(key)
	{
			case RC_standby:
				return "standby";
			case RC_home:
				return "home";
			case RC_back:
				return "back";
			case RC_setup:
				return "menu";
			case RC_red:
				return "red button";
			case RC_green:
				return "green button";
			case RC_yellow:
				return "yellow button";
			case RC_blue:
				return "blue button";
			case RC_page_up:
				return "page up";
			case RC_page_down:
				return "page down";
			case RC_up:
				return "cursor up";
			case RC_down:
				return "cursor down";
			case RC_left:
				return "cursor left";
			case RC_right:
				return "cursor right";
			case RC_ok:
				return "ok";
			case RC_plus:
				return "vol. inc";
			case RC_minus:
				return "vol. dec";
			case RC_spkr:
				return "mute";
			case RC_help:
				return "help";
			case RC_info:
				return "info";
			case RC_topleft:
				return "topleft";
			case RC_topright:
				return "topright";
			case RC_audio:
				return "audio";
			case RC_video:
				return "video";
			case RC_tv:
				return "tv";
			case RC_tv2:
				return "tv2";
			case RC_radio:
				return "radio";
			case RC_text:
				return "text";
			case RC_epg:
				return "epg";
			case RC_recall:
				return "recall";
			case RC_favorites:
				return "favorites";
			case RC_sat:
				return "sat";
			case RC_sat2:
				return "sat2";
			case RC_timeout:
				return "timeout";
			case RC_play:
				return "play";
			case RC_stop:
				return "stop";
			case RC_forward:
				return "forward";
			case RC_rewind:
				return "rewind";
			case RC_timeshift:
				return "timeshift";
			case RC_mode:
				return "mode";
			case RC_record:
				return "record";
			case RC_pause:
				return "pause";
			case RC_games:
				return "games";
			case RC_next:
				return "next";
			case RC_prev:
				return "prev";
			case RC_nokey:
				return "none";
			case RC_power_on:
				return "power on";
			case RC_power_off:
				return "power off";
			case RC_standby_on:
				return "standby on";
			case RC_standby_off:
				return "standby off";
			case RC_mute_on:
				return "mute on";
			case RC_mute_off:
				return "mute off";
			case RC_analog_on:
				return "analog on";
			case RC_analog_off:
				return "analog off";
			case RC_www:
				return "www";
			case RC_sub:
				return "sub";
			case RC_pos:
				return "pos";
			case RC_sleep:
				return "sleep";
			case RC_nextsong:
				return "next song";
			case RC_previoussong:
				return "previous song";
			case RC_bookmarks:
				return "bookmarks";
			case RC_program:
				return "program";
			case RC_playpause:
				return "play / pause";
			case RC_pvr:
				return "pvr";
			case RC_touchpad_toggle:
				return "touchpad toggle";
			case RC_vod:
				return "vod";
			case RC_f1:
				return "f1";
			case RC_f2:
				return "f2";
			case RC_f3:
				return "f3";
			case RC_f4:
				return "f4";
			case RC_f5:
				return "f5";
			case RC_f6:
				return "f6";
			case RC_f7:
				return "f7";
			case RC_f8:
				return "f8";
			case RC_f9:
				return "f9";
			case RC_f10:
				return "f10";
			default:
				return NULL;
	}
}

const char *CRCInput::getSpecialKeyName(const unsigned int key)
{
	const char *name = findSpecialKeyName(key);
	if (name != NULL)
		return name;
	printf("unknown key: %d (0x%x) \n", key, key);
	return "unknown";
}

std::string CRCInput::getKeyName(const unsigned int key)
{
	std::string res;
	if (key > RC_MaxRC)
		res = getKeyNameC(key); /* will only resolve RC_nokey or "unknown" */
	else {
		res = (getKeyNameC(key & ~RC_Repeat));
		if ((key & RC_Repeat) && res != "unknown")
			res += " (long)";
	}
	return res;
}

const char *CRCInput::getKeyNameC(const unsigned int key)
{
	const char *lunicode_value = getUnicodeValue(key);
	if (*lunicode_value)
		return lunicode_value;
	return getSpecialKeyName(key);
}

/**************************************************************************
*	transforms the rc-key to generic - internal use only!
*
**************************************************************************/
int CRCInput::translate(int code)
{
	switch(code)
	{
		case KEY_EXIT:
			return RC_home;
		case 0x100: // FIXME -- needed?
			return RC_up;
		case 0x101: // FIXME -- needed?
			return RC_down;
		case KEY_PROGRAM:
			return RC_timer;
		case KEY_CHANNELUP:
			return RC_page_up;
		case KEY_CHANNELDOWN:
			return RC_page_down;
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
		case KEY_TV2:
			return RC_tv;
		case KEY_SWITCHVIDEOMODE:
			return RC_mode;
#if BOXMODEL_OSMIO4K || BOXMODEL_OSMIO4KPLUS
		/* the video format key of their remote sends KEY_VIDEO */
		case KEY_VIDEO:
			return RC_mode;
#endif
		case KEY_FASTFORWARD:
			return RC_forward;
		case 0xb0: // vuplus timer key
			return RC_timer;
#endif
		default:
			break;
	}
	if ((code >= 0) && (code <= KEY_MAX))
		return code;

	return (int)RC_nokey;
}

/**************************************************************************
*	revert the transformations above - used by controlapi
*
**************************************************************************/
int CRCInput::translate_revert(int code)
{
	switch(code)
	{
		case RC_home:
			return KEY_EXIT;
		case RC_page_up:
			return KEY_CHANNELUP;
		case RC_page_down:
			return KEY_CHANNELDOWN;
#ifdef HAVE_ARM_HARDWARE
		case RC_tv:
			return KEY_TV2;
		case RC_mode:
			return KEY_SWITCHVIDEOMODE;
		case RC_forward:
			return KEY_FASTFORWARD;
		case RC_play:
		case RC_pause:
			return KEY_PLAYPAUSE;
#endif
		default:
			break;
	}
	return code;
}

void CRCInput::setKeyRepeatDelay(unsigned int start_ms, unsigned int repeat_ms)
{
	repeat_start_ms = start_ms;
	repeat_period_ms = repeat_ms;
	repeat_given = true;
	writeKeyRepeatDelay(0);
}

/* The delays setKeyRepeatDelay() was given last, written to the nodes from
   index first on. Nothing before it was called, so a node opened before the
   settings are applied keeps the driver's own. */
void CRCInput::writeKeyRepeatDelay(size_t first)
{
	if (!repeat_given)
		return;
	const unsigned int start_ms = repeat_start_ms;
	const unsigned int repeat_ms = repeat_period_ms;
	/* iterate backwards or the vector will be corrupted by the indev.erase(i) */
	std::vector<in_dev>::iterator it = indev.end();
	while (it != indev.begin() + first) {
		--it;
		int fd = (*it).fd;
		std::string path = (*it).path;
		if (path == loop_input_node)
			continue; /* setting repeat rate does not work here */
#ifdef BOXMODEL_CST_HD1
		/* this is ugly, but the driver does not support anything advanced... */
		if (path == "/dev/input/nevis_ir") {
			d_printf("[rcinput:%s] %s(fd %d) using proprietary ioctl\n", __func__, path.c_str(), fd);
			ioctl(fd, IOC_IR_SET_F_DELAY, start_ms);
			ioctl(fd, IOC_IR_SET_X_DELAY, repeat_ms);
			continue;
		}
#endif
		d_printf("[rcinput:%s] %s(fd %d) writing EV_REP (%d->%d)\n",
				__func__, path.c_str(), fd, start_ms, repeat_ms);
		/* if we have a good input device, we don't need the private ioctl above */
		struct input_event ie;
		memset(&ie, 0, sizeof(ie));
		ie.type = EV_REP;
		/* increase by 10 ms to trick the repeat checker code in the
		 * rcinput loop into accepting the key event... */
		ie.value = start_ms + 10;
		ie.code = REP_DELAY;
		if (write(fd, &ie, sizeof(ie)) == -1) {
			if (errno == ENODEV) {
				printf("[rcinput:%s] %s(fd %d) ENODEV??\n", __func__, path.c_str(), fd);
				/* hot-unplugged? */
				::close(fd);
				it = indev.erase(it);
				devinput_mtime.tv_sec = 0; /* force check */
				continue;
			}
			printf("[rcinput:%s] %s(fd %d) write %s: %m\n", __func__, path.c_str(), fd, "REP_DELAY");
		}

		ie.value = repeat_ms + 10;
		ie.code = REP_PERIOD;
		if (write(fd, &ie, sizeof(ie)) == -1)
			printf("[rcinput:%s] %s(fd %d) write %s: %m\n", __func__, path.c_str(), fd, "REP_PERIOD");
	}
}

#ifdef IOC_IR_SET_PRI_PROTOCOL
// hint: ir_protocol_t and other useful things are defined in cs_ir_generic.h
void CRCInput::set_rc_hw(ir_protocol_t ir_protocol, unsigned int ir_address)
{
	int ioctl_ret = -1;
	if (indev.empty()) {
		printf("[rcinput:%s] indev is empty!\n", __func__);
		return;
	}
	int fd = -1;
	for (std::vector<in_dev>::iterator it = indev.begin(); it != indev.end(); ++it) {
		if ((*it).path == "/dev/input/nevis_ir") {
			fd = (*it).fd;
			break;
		}
	}
	if (fd == -1) {
		printf("[rcinput:%s] no nevis_ir input device found??\n", __func__);
		return;
	}
	ioctl_ret = ::ioctl(fd, IOC_IR_SET_PRI_PROTOCOL, ir_protocol);
	if(ioctl_ret < 0)
		perror("IOC_IR_SET_PRI_PROTOCOL");
	else
		printf("CRCInput::set_rc_hw: Set IOCTRL : IOC_IR_SET_PRI_PROTOCOL, %05X\n", ir_protocol);

	//bypass setting of IR Address with ir_address=0
	if(ir_address > 0)
	{
		//fixme?: for now fd_rc[] is hardcoded to 0 since only fd_rc[0] is used at the moment
		ioctl_ret = ::ioctl(fd, IOC_IR_SET_PRI_ADDRESS, ir_address);
		if(ioctl_ret < 0)
			perror("IOC_IR_SET_PRI_ADDRESS");
		else
			printf("CRCInput::set_rc_hw: Set IOCTRL : IOC_IR_SET_PRI_ADDRESS,  %05X\n", ir_address);
	}
}

// hint: ir_protocol_t and other useful things are defined in cs_ir_generic.h
void CRCInput::set_rc_hw(void)
{
	ir_protocol_t ir_protocol = IR_PROTOCOL_UNKNOWN;
	unsigned int ir_address = 0x00;

	switch(g_settings.remote_control_hardware)
	{
		case RC_HW_COOLSTREAM:
			ir_protocol = IR_PROTOCOL_NECE;
			ir_address  = 0xFF80;
			break;
		case RC_HW_DBOX:
			ir_protocol = IR_PROTOCOL_NRC17;
			ir_address  = 0x00C5;
			break;
		case RC_HW_PHILIPS:
			ir_protocol = IR_PROTOCOL_RC5;
			ir_address  = 0x000A;
			break;
		default:
			ir_protocol = IR_PROTOCOL_NECE;
			ir_address  = 0xFF80;
	}
	
	set_rc_hw(ir_protocol, ir_address);
}
#else
void CRCInput::set_rc_hw(void)
{
}
#endif
