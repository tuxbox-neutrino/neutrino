/*
 * osd.cpp - volume, mute, messages, and what the screen shows
 *
 * Copyright (C) 2026 NI-Team
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include "osd.h"
#include "coreapi/base/errors.h"

#include "coreapi/base/deps.h"
#include "coreapi/base/eventbus.h"

#include <cerrno>
#include <cstdio>
#include <utility>

#include <pthread.h>
#include <time.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

/* The names the box's keys travel under and the codes behind them, generated
   from the input layer's own header. The kernel's header first, because the
   generated one only fills in the names that one does not carry. */
#include <linux/input.h>
#include <src/tools/rcsim.h>

namespace coreapi
{
namespace osd
{

namespace
{

/* The message sent through message() that holds the screen: its number, 0 for
   none, whether the loop has taken it up to show it, and when it was sent. A
   message waiting to be shown and one on the screen are told apart because only
   the first may run out. Set by the caller's thread, taken up and cleared by the
   thread that draws the screen. */
pthread_mutex_t g_message_lock = PTHREAD_MUTEX_INITIALIZER;
uint32_t g_message_id = 0;
uint32_t g_message_last_id = 0;
bool g_message_shown = false;
long g_message_since = 0;
long g_message_clock_for_test = 0;

long messageClock()
{
	if (g_message_clock_for_test != 0)
		return g_message_clock_for_test;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long) ts.tv_sec;
}

} // namespace

Result<void> message(MessageKind kind, const std::string &text, const std::string &from)
{
	// The box draws an empty frame for an empty message and waits for it to be
	// dismissed, so nothing is sent for one.
	if (text.empty())
		return fail(Status::InvalidArgument, ErrorCode::EmptyMessage,
			    "a message needs words");
	// The length travels to the other end as the size of an allocation and of
	// the read that follows it, both on the thread the box draws on, so a
	// caller cannot be allowed to name it freely.
	if (text.size() > MAX_MESSAGE_BYTES)
	{
		char bound[32];
		snprintf(bound, sizeof(bound), "%u", (unsigned) MAX_MESSAGE_BYTES);
		return fail(Status::InvalidArgument, ErrorCode::MessageTooLong,
			    std::string("a message is at most ") + bound + " bytes long");
	}
	// The text travels ended by a zero byte, so one inside it would cut it short.
	if (text.find('\0') != std::string::npos)
		return fail(Status::InvalidArgument, ErrorCode::MessageHasZeroByte,
			    "a message has no zero byte in it");

	pthread_mutex_lock(&g_message_lock);
	const long now = messageClock();
	const bool held = g_message_id != 0 &&
		(g_message_shown || now - g_message_since < MESSAGE_PENDING_SECONDS);
	uint32_t id = 0;
	if (!held)
	{
		if (++g_message_last_id == 0)
			g_message_last_id = 1;
		id = g_message_last_id;
		g_message_id = id;
		g_message_shown = false;
		g_message_since = now;
	}
	pthread_mutex_unlock(&g_message_lock);
	if (held)
		return fail(Status::Conflict, ErrorCode::MessageOnScreen,
			    "a message is on the screen; send the next one once it is gone");

	/* The layout the loop reads: a kind byte, the message's number in this
	   machine's byte order, then the sender and the text, each ending in a zero
	   byte, because nothing else says where either ends. A zero byte inside the
	   sender would end it early and move the text, so the sender is taken up to
	   the first one. */
	std::string body;
	body.reserve(1 + sizeof(id) + from.size() + 1 + text.size() + 1);
	body += (char) (kind == MessageKind::Box ? 1 : 0);
	body.append((const char *) &id, sizeof(id));
	body += from.c_str();
	body += '\0';
	body += text;
	body += '\0';
	Result<void> sent = postEvent(BoxEvent::Message, body.data(), body.size());
	if (!sent.ok())
		messageGone(id);
	return sent;
}

bool takeMessage(uint32_t id)
{
	pthread_mutex_lock(&g_message_lock);
	// Once: a second delivery of the same message would open a second window over the first.
	const bool ours = id != 0 && id == g_message_id && !g_message_shown;
	if (ours)
		g_message_shown = true;
	pthread_mutex_unlock(&g_message_lock);
	return ours;
}

void messageGone(uint32_t id)
{
	pthread_mutex_lock(&g_message_lock);
	if (id != 0 && id == g_message_id)
	{
		g_message_id = 0;
		g_message_shown = false;
	}
	pthread_mutex_unlock(&g_message_lock);
}

void forgetMessageForTest()
{
	pthread_mutex_lock(&g_message_lock);
	g_message_id = 0;
	g_message_shown = false;
	pthread_mutex_unlock(&g_message_lock);
}

void setMessageClockForTest(long now)
{
	g_message_clock_for_test = now;
}

Result<int> volume()
{
	int out = 0;
	Status s = systemSource().volume(out);
	if (s != Status::Ok)
		return fail(s, ErrorCode::VolumeUnavailable,
			    "the volume could not be read");
	return ok(out);
}

Result<void> setVolume(int percent)
{
	if (percent < 0 || percent > 100)
		return fail(Status::InvalidArgument, ErrorCode::VolumeOutOfRange,
			    "the volume is a percentage");

	char value = (char) percent;
	return postEvent(BoxEvent::SetVolume, &value, sizeof(value));
}

void announceVolume(int percent)
{
	Event e;
	e.type = EventType::Volume;
	e.value = percent;
	EventBus::instance().publish(e);
}

Result<bool> muted()
{
	bool out = false;
	Status s = systemSource().muted(out);
	if (s != Status::Ok)
		return fail(s, ErrorCode::MuteUnavailable,
			    "the mute state could not be read");
	return ok(out);
}

Result<void> setMuted(bool on)
{
	char value = on ? 1 : 0;
	return postEvent(BoxEvent::SetMute, &value, sizeof(value));
}

void announceMute(bool on)
{
	Event e;
	e.type = EventType::Mute;
	e.value = on ? 1 : 0;
	EventBus::instance().publish(e);
}

namespace
{

const size_t KEY_COUNT = sizeof(keyname) / sizeof(keyname[0]);

// The first row of that name, which is the reading the copied interface has:
// one name stands against two codes there, and the row written first is the
// one a press has always reached.
bool codeForName(const std::string &name, unsigned long &out)
{
	for (size_t i = 0; i < KEY_COUNT; i++)
	{
		if (name == keyname[i].name)
		{
			out = keyname[i].code;
			return true;
		}
	}
	return false;
}

} // anonymous namespace

Result<KeyNameList> keyNames()
{
	KeyNameList names;
	names.reserve(KEY_COUNT);
	for (size_t i = 0; i < KEY_COUNT; i++)
		names.push_back(keyname[i].name);
	return ok(std::move(names));
}

Result<void> sendKey(const std::string &name)
{
	/* Bounded before the walk and not inside it, so that a name of a megabyte
	   is one comparison of two lengths rather than a hundred of a megabyte. */
	if (name.size() > MAX_KEY_NAME_BYTES)
		return fail(Status::InvalidArgument, ErrorCode::NoSuchKey,
			    "the remote control has no key of that name");

	unsigned long code = 0;
	if (!codeForName(name, code))
		return fail(Status::InvalidArgument, ErrorCode::NoSuchKey,
			    "the remote control has no key of that name");

	Status s = inputDevice().sendKey(code);
	if (s != Status::Ok)
		return fail(s, ErrorCode::KeyNotSent, "the box did not take the key");
	return ok();
}

Result<bool> locked()
{
	bool out = false;
	Status s = inputDevice().locked(out);
	if (s != Status::Ok)
		return fail(s, ErrorCode::RemoteLockUnreadable,
			    "whether the remote control is locked could not be read");
	return ok(out);
}

Result<void> setLocked(bool on)
{
	return postEvent(on ? BoxEvent::LockRemote : BoxEvent::UnlockRemote);
}

namespace
{

/* Where a picture lands. One name per kind and per form, for the reason the
   header gives. The suffix is the form the file is in and not decoration: a name
   saying one thing while holding the other is the one way this can be wrong that
   nobody looking at the answer would catch. Every picture of this file is named
   /tmp/neutrino-*: screenshotNameOk() keeps the captures of /control and the
   script API, which take any other name in /tmp, out of those, and out of the
   picture LCD4Linux draws. */
const char SCREEN_PICTURE_PNG[] = "/tmp/neutrino-screenshot.png";
const char SCREEN_PICTURE_JPEG[] = "/tmp/neutrino-screenshot.jpg";
// Where a capture is written before it replaces the name above.
const char SCREEN_TAKING_PNG[] = "/tmp/neutrino-screenshot-taking.png";
const char SCREEN_TAKING_JPEG[] = "/tmp/neutrino-screenshot-taking.jpg";

const char *screenPictureFor(PictureFormat f)
{
	// No default, so a form added to the enumeration is a warning here rather
	// than a file written under the name of another form.
	switch (f)
	{
		case PictureFormat::Png:  return SCREEN_PICTURE_PNG;
		case PictureFormat::Jpeg: return SCREEN_PICTURE_JPEG;
	}
	// Only a value cast into the enumeration from outside it reaches this, and
	// the form it is answered with is the one every caller of this can read.
	return SCREEN_PICTURE_PNG;
}

const char *screenTakingFor(PictureFormat f)
{
	return f == PictureFormat::Jpeg ? SCREEN_TAKING_JPEG : SCREEN_TAKING_PNG;
}

/* One capture at a time per kind. Two writers on one name leave a file that is
   neither picture, and the callers here are the web layer's own workers, of which
   there are several. Made on the first ask, so this translation unit still has
   nothing to run at startup. */
OpenThreads::Mutex &screenGuard()
{
	static OpenThreads::Mutex m;
	return m;
}

OpenThreads::Mutex &displayGuard()
{
	static OpenThreads::Mutex m;
	return m;
}

/* Gives back a lock the caller has already taken, however the call leaves.
   ScopedLock takes the lock itself, which is the one thing a caller that must
   not wait for it can let it do. */
class Held
{
	public:
		explicit Held(OpenThreads::Mutex &m) : m_(m) {}
		~Held() { m_.unlock(); }

	private:
		OpenThreads::Mutex &m_;
		Held(const Held &);
		Held &operator=(const Held &);
};

/* One of the pictures above, opened for reading by the caller of the capture that
   put it under its name, or -1 with nothing left open.

   Only a plain file is a picture. Anything that may write in /tmp can leave a
   pipe under one of these names instead, and opening a pipe for reading waits for
   a writer that may never come, on the thread that answers a request: so the open
   does not wait (O_NONBLOCK), and the flag is taken off again once the file is
   known to be a plain one, for which it means nothing. The names are this layer's
   own, so a link under one is never its picture and is not followed. */
int openPicture(const std::string &path)
{
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	struct stat st;
	const int flags = (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) ? ::fcntl(fd, F_GETFL) : -1;
	if (flags == -1 || ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) == -1)
	{
		::close(fd);
		return -1;
	}
	return fd;
}

} // anonymous namespace

Result<std::string> screenshot(bool osd, bool video, PictureFormat format, int *opened)
{
	const std::string path = screenPictureFor(format);

	/* One lock for both names and not one each. What two captures at once
	   contend for is the screen and not the file: the layer below reads one
	   video decoder and one framebuffer.

	   Tried and not waited for. The capture below reads the box's framebuffer
	   through a driver call that has no deadline of its own, so a caller that
	   queued here would hand its thread to the same stuck read. The web server
	   answers each connection on a thread of its own, up to its limit, or all
	   of them on one, and the page asks for a picture on every key: callers
	   waiting here would hold the threads the channel list and the guide are
	   answered on, or the only one there is. Refusing costs one picture. */
	if (screenGuard().trylock() != 0)
		return fail(Status::Busy, ErrorCode::ScreenNotCaptured,
			    "the box is already taking a picture of its screen");
	Held held(screenGuard());
	/* Written aside and renamed over the name while still held. An answer that
	   is still sending the last picture keeps its own file that way, where
	   writing the name itself would truncate that picture under it. */
	const std::string taking = screenTakingFor(format);
	const Status s = screenshotSource().captureScreen(osd, video, format, taking);
	if (s == Status::Conflict)
	{
		std::remove(taking.c_str());
		return fail(Status::Conflict, ErrorCode::PasswordOnScreen,
			    "the television is showing a password, and no picture of the screen is taken while it does");
	}
	if (s != Status::Ok)
	{
		std::remove(taking.c_str());
		return fail(s, ErrorCode::ScreenNotCaptured,
			    "the box could not take a picture of its screen");
	}
	if (std::rename(taking.c_str(), path.c_str()) != 0)
	{
		std::remove(taking.c_str());
		return fail(Status::Internal, ErrorCode::ScreenNotCaptured,
			    "the picture the box took could not be put in place");
	}
	/* Opened while the lock is still held, so that the caller reads the picture this
	   call took: the next capture may rename its own over the name, asked for other
	   halves of the screen, as soon as this one has let go. */
	if (opened != NULL)
	{
		*opened = openPicture(path);
		if (*opened < 0)
			return fail(Status::Internal, ErrorCode::ScreenNotCaptured,
				    "the picture the box took could not be read");
	}
	return ok(path);
}

Result<std::string> screenshotBytes(bool osd, bool video, PictureFormat format, size_t max_bytes)
{
	int fd = -1;
	Result<std::string> taken = screenshot(osd, video, format, &fd);
	if (!taken.ok())
		return taken;

	/* Whole or not at all. One byte more than the most is asked for, so that a picture
	   larger than that is told from one of exactly that size; a read that fails is not a
	   picture that ended early. */
	std::string bytes;
	char buf[65536];
	ssize_t n = 0;
	for (;;)
	{
		const size_t left = max_bytes - bytes.size();
		n = ::read(fd, buf, left < sizeof(buf) ? left + 1 : sizeof(buf));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		bytes.append(buf, (size_t) n);
		if (bytes.size() > max_bytes)
			break;
	}
	::close(fd);
	if (n < 0)
		return fail(Status::Internal, ErrorCode::ScreenNotCaptured,
			    "the picture the box took could not be read");
	if (bytes.size() > max_bytes)
		return fail(Status::Internal, ErrorCode::OutputTooLarge,
			    "the picture the box took is too large to be read whole");
	return ok(std::move(bytes));
}

namespace
{

const char kGraphlcd[] = "graphlcd";
const char kLcd4linux[] = "lcd4linux";

// Where a picture of the named display is put, one name each so that two
// displays asked for at once are two files.
std::string displayPictureFor(const std::string &name)
{
	return "/tmp/neutrino-display-" + name + ".png";
}

bool knownDisplay(const std::string &name)
{
	return name == kGraphlcd || name == kLcd4linux;
}

bool settingOn(const char *key)
{
	long v = 0;
	return settingsSource().readInt(key, v) == Status::Ok && v != 0;
}

// What the settings say is only half of it: the driver has to be writing too.
bool displayDrawing(const std::string &name)
{
	/* The driver keeps its bitmap after it is switched off, so only the setting
	   says that it stopped. */
	if (name == kGraphlcd && !settingOn("glcd_enable"))
		return false;
	if (name == kLcd4linux && !(settingOn("lcd4l_support") && settingOn("lcd4l_screenshots")))
		return false;
	return screenshotSource().displayLive(name);
}

} // namespace

Result<std::vector<Display> > displays()
{
	std::vector<Display> out;
	if (displayDrawing(kGraphlcd))
	{
		Display d;
		d.name = kGraphlcd;
		d.title = "GraphLCD";
		out.push_back(d);
	}
	if (displayDrawing(kLcd4linux))
	{
		Display d;
		d.name = kLcd4linux;
		d.title = "LCD4Linux";
		out.push_back(d);
	}
	return ok(std::move(out));
}

Result<std::string> displayScreenshot(const std::string &name, int *opened)
{
	if (!knownDisplay(name))
		return fail(Status::NotFound, ErrorCode::NoSuchDisplay,
			    "this box has no display called " + name);
	if (!displayDrawing(name))
		return fail(Status::NotSupported, ErrorCode::DisplayNotCaptured,
			    "the display " + name + " is not running on this box");

	const std::string path = displayPictureFor(name);

	/* Waited for, unlike the screen above. What is under this lock is an encode of
	   a bitmap this process already holds or a copy of a small file, with no
	   device read in it; and nothing asks for this picture but a press of the
	   button beside it, so two at once means two people pressing at the same
	   moment. A refusal would cost that press a picture and buy nothing. */
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(displayGuard());
	const Status s = screenshotSource().captureDisplay(name, path);
	// A display that mirrors the OSD is not pictured while it shows a password.
	if (s == Status::Conflict)
		return fail(Status::Conflict, ErrorCode::PasswordOnScreen,
			    "the television is showing a password, and no picture of a display that can mirror it is taken while it does");
	if (s != Status::Ok)
		return fail(s, ErrorCode::DisplayNotCaptured,
			    "the box could not take a picture of its display");
	/* Opened while the lock is still held, for the reason screenshot() gives: the
	   next capture of this display may rename its own picture over the name as
	   soon as this one has let go. */
	if (opened != NULL)
	{
		*opened = openPicture(path);
		if (*opened < 0)
			return fail(Status::Internal, ErrorCode::DisplayNotCaptured,
				    "the picture the box took of its display could not be read");
	}
	return ok(path);
}

Result<std::string> displayScreenshot(int *opened)
{
	Result<std::vector<Display> > all = displays();
	if (!all.ok())
		return fail(all.error());
	if (all.value().empty())
		return fail(Status::NotSupported, ErrorCode::DisplayNotCaptured,
			    "no display on the front of this box is drawing");
	return displayScreenshot(all.value()[0].name, opened);
}

bool displayUnlockedForTest()
{
	if (displayGuard().trylock() != 0)
		return false;
	displayGuard().unlock();
	return true;
}

namespace
{

/* The two settings the state is made of, and what the box writes in the second.
   The numbers are the skins as the box stores them (the stilled lines in
   src/neutrino.cpp call the last one INFOICONS_POPUP); this tree builds no code
   that draws the icons. The row that declares the skin lists the same three. */
const char *const kModeKey = "mode_icons";
const char *const kSkinKey = "mode_icons_skin";

const long kSkinStatic     = 0;
const long kSkinInfoviewer = 1;
const long kSkinPopup      = 2;

/* The pair a state is written as. Off is the one that reads the skin the box is
   in, because it only moves it off infoviewer and leaves every other skin
   standing. False for a value that is none of the four, because either key taken
   from such a value would be a number nobody meant. */
bool infoIconsPair(InfoIcons state, long skin_now, long &mode, long &skin)
{
	switch (state)
	{
		case InfoIcons::Static:
			mode = 1;
			skin = kSkinStatic;
			return true;
		case InfoIcons::Popup:
			mode = 1;
			skin = kSkinPopup;
			return true;
		case InfoIcons::Infoviewer:
			mode = 0;
			skin = kSkinInfoviewer;
			return true;
		case InfoIcons::Off:
			mode = 0;
			skin = (skin_now == kSkinInfoviewer) ? kSkinStatic : skin_now;
			return true;
	}
	return false;
}

} // namespace

Result<InfoIcons> infoIcons()
{
	long mode = 0;
	Status s = settingsSource().readInt(kModeKey, mode);
	if (s != Status::Ok)
		return fail(s, ErrorCode::SettingUnreadable,
			    "whether the box draws the icons could not be read");

	long skin = 0;
	s = settingsSource().readInt(kSkinKey, skin);
	if (s != Status::Ok)
		return fail(s, ErrorCode::SettingUnreadable,
			    "which skin the icons are drawn in could not be read");

	/* The skin the infobar draws is not a skin this draws in, so with the
	   drawing on it reads as the plain one: what the box does with that pairing
	   is draw the plain icons. */
	if (mode != 0)
		return ok(skin == kSkinPopup ? InfoIcons::Popup : InfoIcons::Static);

	return ok(skin == kSkinInfoviewer ? InfoIcons::Infoviewer : InfoIcons::Off);
}

Result<void> setInfoIcons(InfoIcons state)
{
	long skin_now = 0;
	Status s = settingsSource().readInt(kSkinKey, skin_now);
	if (s != Status::Ok)
		return fail(s, ErrorCode::SettingUnreadable,
			    "which skin the icons are drawn in could not be read");

	long mode = 0;
	long skin = 0;
	if (!infoIconsPair(state, skin_now, mode, skin))
		return fail(Status::InvalidArgument, ErrorCode::NotAListedValue,
			    "that is not a state the icons can be put in");

	s = settingsSource().writeInt(kModeKey, mode);
	if (s == Status::Ok)
		s = settingsSource().writeInt(kSkinKey, skin);
	if (s != Status::Ok)
		return fail(s, ErrorCode::SettingNotWritten,
			    "the state of the icons could not be written");

	/* One save for the two, because the pair is one state. What this asks for is
	   that both of them reach the box together. */
	s = settingsSource().persist();
	if (s != Status::Ok)
		return fail(s, ErrorCode::SettingNotWritten,
			    "the state of the icons was taken and not saved");
	return ok();
}

} // namespace osd
} // namespace coreapi
