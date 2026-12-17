/*
 * test_screenshot.cpp - tests for screenshots
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (fixes, tests)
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

#include "support/catch.hpp"
#include "support/fakes.h"

#include "coreapi/base/errors.h"
#include "coreapi/box/displaypicture.h"
#include "coreapi/base/result.h"
#include "coreapi/osd.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <string>
#include <vector>

#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include <zlib.h>

using namespace coreapi;

namespace
{

bool exists(const std::string &path)
{
	struct stat st;
	return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

void restFor(int ms)
{
	struct timespec ts;
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (long)(ms % 1000) * 1000 * 1000;
	nanosleep(&ts, NULL);
}

/* How long a capture below is allowed to sit inside the box. A ceiling and not a
   wait for a signal, because the whole point of the case that uses it is a build
   that queues the second capture behind this one: such a build leaves this
   thread waiting on a thread that is waiting on it, and a suite that hangs says
   nothing about anything. Nothing waits this out when the refusal comes back. */
const int kHeldMs = 3000;

/* A capture that does not leave the box until it is let go. Counted before it is
   held, so a capture that reached the box and is still in there is one the
   counter has already seen. */
struct HeldScreenshotSource : public FakeScreenshotSource
{
	std::atomic<bool> inside;
	std::atomic<bool> let_go;

	HeldScreenshotSource() : inside(false), let_go(false) {}

	coreapi::Status captureScreen(bool osd, bool video, coreapi::PictureFormat format,
				      const std::string &path)
	{
		const coreapi::Status s =
			FakeScreenshotSource::captureScreen(osd, video, format, path);
		inside = true;
		for (int waited = 0; waited < kHeldMs && !let_go; waited += 10)
			restFor(10);
		return s;
	}

	// Whether a capture got as far as the box, rather than whether one was
	// started: a thread that never ran leaves the same silence as one that is
	// being kept out.
	bool waitInside(int budget_ms)
	{
		for (int waited = 0; waited < budget_ms && !inside; waited += 10)
			restFor(10);
		return inside;
	}
};

/* One capture on a thread of its own, let go and joined from the destructor
   whichever line the case leaves through: a check that fails unwinds past
   whatever came after it, and a case that left this thread sitting in the box
   would take the ceiling above with it for nothing. */
struct CaptureInFlight
{
	HeldScreenshotSource &source;
	pthread_t thread;
	bool started;
	std::atomic<bool> took;

	explicit CaptureInFlight(HeldScreenshotSource &s)
		: source(s), thread(), started(false), took(false)
	{
		started = pthread_create(&thread, NULL, &run, this) == 0;
	}

	~CaptureInFlight()
	{
		source.let_go = true;
		if (started)
			pthread_join(thread, NULL);
	}

	static void *run(void *arg)
	{
		CaptureInFlight *f = static_cast<CaptureInFlight *>(arg);
		f->took = osd::screenshot(true, true, PictureFormat::Png).ok();
		return NULL;
	}

	private:
		CaptureInFlight(const CaptureInFlight &);
		CaptureInFlight &operator=(const CaptureInFlight &);
};

std::string readFrom(int fd)
{
	std::string out;
	char buf[256];
	ssize_t n = 0;
	while ((n = ::read(fd, buf, sizeof(buf))) > 0)
		out.append(buf, (size_t) n);
	return out;
}

std::string readPath(const std::string &path)
{
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return "(no file)";
	const std::string out = readFrom(fd);
	::close(fd);
	return out;
}

// A descriptor closed whichever line a case leaves through.
struct OpenFile
{
	int fd;
	explicit OpenFile(const std::string &path) : fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC)) {}
	~OpenFile() { if (fd >= 0) ::close(fd); }

	private:
		OpenFile(const OpenFile &);
		OpenFile &operator=(const OpenFile &);
};

} // namespace

/* The lock is given back before the server opens the file and sends it, so the
   next capture may run while an answer is still going out. That answer has to
   keep the picture it opened, whole. */
TEST_CASE("a picture still being sent is not rewritten by the next capture", "[screenshot]")
{
	FakeScreenshotSource source;
	source.content = "the first picture";
	InstalledScreenshotSource installed(&source);

	const std::string path = osd::screenshot(true, true, PictureFormat::Jpeg).value();
	OpenFile sending(path);
	REQUIRE(sending.fd >= 0);

	source.content = "the second";
	REQUIRE(osd::screenshot(true, true, PictureFormat::Jpeg).value() == path);

	REQUIRE(readFrom(sending.fd) == "the first picture");
	REQUIRE(readPath(path) == "the second");
}

/* While a capture is being written the name still holds the last whole picture,
   and it holds the new one once the capture has finished. */
TEST_CASE("the name holds the last whole picture while the next is taken", "[screenshot]")
{
	HeldScreenshotSource source;
	source.content = "the picture before";
	source.let_go = true;
	InstalledScreenshotSource installed(&source);
	const std::string path = osd::screenshot(true, true, PictureFormat::Png).value();
	REQUIRE(readPath(path) == "the picture before");

	source.let_go = false;
	source.inside = false;
	source.content = "the picture after";
	std::string during;
	{
		CaptureInFlight next(source);
		REQUIRE(source.waitInside(kHeldMs));
		during = readPath(path);
	}
	REQUIRE(during == "the picture before");
	REQUIRE(readPath(path) == "the picture after");
}

/* What the box's capture answers when the television shows a password, here
   after it has already put something under the name it was given, as a
   capture that was reading when the password came on may have. */
struct PasswordShown : public FakeScreenshotSource
{
	bool shown;

	PasswordShown() : shown(false) {}

	coreapi::Status captureScreen(bool osd, bool video, coreapi::PictureFormat format,
				      const std::string &path)
	{
		const coreapi::Status s =
			FakeScreenshotSource::captureScreen(osd, video, format, path);
		return shown ? coreapi::Status::Conflict : s;
	}
};

TEST_CASE("while the television shows a password nothing is kept and the last picture stays", "[screenshot]")
{
	PasswordShown source;
	source.content = "the picture before";
	InstalledScreenshotSource installed(&source);
	const std::string path = osd::screenshot(true, true, PictureFormat::Png).value();

	source.shown = true;
	source.content = "the password";
	Result<std::string> refused = osd::screenshot(true, true, PictureFormat::Png);
	REQUIRE_FALSE(refused.ok());
	REQUIRE(refused.error().status == Status::Conflict);
	REQUIRE(refused.error().code == ErrorCode::PasswordOnScreen);
	REQUIRE(readPath(path) == "the picture before");
	// Nor is it left beside the name.
	REQUIRE(source.last_path != path);
	REQUIRE_FALSE(exists(source.last_path));

	source.shown = false;
	source.content = "the picture after";
	REQUIRE(osd::screenshot(true, true, PictureFormat::Png).value() == path);
	REQUIRE(readPath(path) == "the picture after");
}

namespace
{

// A capture whose picture says which halves of the screen it was asked for.
struct HalvesShown : public FakeScreenshotSource
{
	coreapi::Status captureScreen(bool osd, bool video, coreapi::PictureFormat format,
				      const std::string &path)
	{
		content = std::string(osd ? "menus" : "no menus") + (video ? " with video" : " without video");
		return FakeScreenshotSource::captureScreen(osd, video, format, path);
	}
};

/* A capture that leaves a directory under the name instead of a picture. Opened
   for the caller, it is turned away as no plain file before anything is read,
   which answers the same refusal as a picture that cannot be read. */
struct DirectoryLeft : public FakeScreenshotSource
{
	coreapi::Status captureScreen(bool, bool, coreapi::PictureFormat, const std::string &path)
	{
		screen_shots++;
		last_path = path;
		return ::mkdir(path.c_str(), 0700) == 0 ? coreapi::Status::Ok : coreapi::Status::Internal;
	}
};

// A descriptor closed whichever line a case leaves through.
struct OpenedPicture
{
	int fd;
	explicit OpenedPicture(int f) : fd(f) {}
	~OpenedPicture() { if (fd >= 0) ::close(fd); }

	private:
		OpenedPicture(const OpenedPicture &);
		OpenedPicture &operator=(const OpenedPicture &);
};

// A directory taken away whichever line a case leaves through.
struct DirectoryGone
{
	std::string path;
	explicit DirectoryGone(const std::string &p) : path(p) {}
	~DirectoryGone() { ::rmdir(path.c_str()); }
};

/* A pipe put where a picture is looked for, as anything that may write in /tmp
   could put one there. The name is cleared first, so that the pipe is what the
   name holds. False where none could be made: a case asserts that before it
   believes a refusal that came after. */
bool pipeAt(const std::string &path)
{
	::unlink(path.c_str());
	return ::mkfifo(path.c_str(), 0600) == 0;
}

bool pipeIsAt(const std::string &path)
{
	struct stat st;
	return ::lstat(path.c_str(), &st) == 0 && S_ISFIFO(st.st_mode);
}

// Whether nothing at all is under the name, a pipe included, which exists() passes over.
bool nothingAt(const std::string &path)
{
	struct stat st;
	return ::lstat(path.c_str(), &st) != 0 && errno == ENOENT;
}

// A capture that leaves a pipe under the name it was given instead of a picture.
struct PipeLeft : public FakeScreenshotSource
{
	unsigned pipes;

	PipeLeft() : pipes(0) {}

	coreapi::Status captureScreen(bool, bool, coreapi::PictureFormat, const std::string &path)
	{
		screen_shots++;
		last_path = path;
		return leave(path);
	}

	coreapi::Status captureDisplay(const std::string &name, const std::string &path)
	{
		display_shots++;
		last_display = name;
		last_path = path;
		return leave(path);
	}

	private:
		coreapi::Status leave(const std::string &path)
		{
			if (!pipeAt(path))
				return coreapi::Status::Internal;
			pipes++;
			return coreapi::Status::Ok;
		}
};

/* The pipes a case put under these names, taken away whichever line it leaves
   through. One left under a picture's name would hold the next read of that
   name, and one under the name a capture writes the next capture, until
   something opened its other end. Only pipes: a picture is another case's. */
struct PipesGone
{
	std::vector<std::string> paths;

	~PipesGone()
	{
		for (size_t i = 0; i < paths.size(); ++i)
		{
			if (pipeIsAt(paths[i]))
				::unlink(paths[i].c_str());
		}
	}
};

/* The writer that a call opening a pipe for reading waits for, let in only once
   the call has had its chance to answer without one.

   Up to the ceiling above the call is left alone. A call still out by then is
   waiting on the pipe: released is set first, and only after that is the pipe
   opened for writing, every 10 ms, until the call is back. A call waiting on the
   pipe comes back only after a writer opened it, which is after released was
   set, so a call that is back with released clear answered without waiting. A
   mark set once the writer had opened would race the reader's return instead.

   Joined from the destructor whichever line the case leaves through. */
class LateWriter
{
	public:
		explicit LateWriter(const std::string &path)
			: path_(path), back_(false), released_(false), thread_(), started_(false)
		{
			started_ = pthread_create(&thread_, NULL, &run, this) == 0;
		}

		~LateWriter()
		{
			back();
			if (started_)
				pthread_join(thread_, NULL);
		}

		bool started() const { return started_; }

		// Said once the call is back: whether the writer had been let in by then.
		bool back()
		{
			back_ = true;
			return released_;
		}

	private:
		const std::string path_;
		std::atomic<bool> back_;
		std::atomic<bool> released_;
		pthread_t thread_;
		bool started_;

		static void *run(void *arg)
		{
			LateWriter *w = static_cast<LateWriter *>(arg);
			for (int waited = 0; waited < kHeldMs && !w->back_; waited += 10)
				restFor(10);
			if (w->back_)
				return NULL;
			w->released_ = true;
			while (!w->back_)
			{
				const int fd = ::open(w->path_.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
				if (fd >= 0)
					::close(fd);
				restFor(10);
			}
			return NULL;
		}

		LateWriter(const LateWriter &);
		LateWriter &operator=(const LateWriter &);
};

/* The reader that a call opening a pipe for writing waits for, let in as
   LateWriter lets its writer in. It keeps its end open until the call is
   back, so what the call writes stays in the pipe and no write meets a pipe
   without a reader. */
class LateReader
{
	public:
		explicit LateReader(const std::string &path)
			: path_(path), back_(false), released_(false), thread_(), started_(false)
		{
			started_ = pthread_create(&thread_, NULL, &run, this) == 0;
		}

		~LateReader()
		{
			back();
			if (started_)
				pthread_join(thread_, NULL);
		}

		bool started() const { return started_; }

		bool back()
		{
			back_ = true;
			return released_;
		}

	private:
		const std::string path_;
		std::atomic<bool> back_;
		std::atomic<bool> released_;
		pthread_t thread_;
		bool started_;

		static void *run(void *arg)
		{
			LateReader *r = static_cast<LateReader *>(arg);
			for (int waited = 0; waited < kHeldMs && !r->back_; waited += 10)
				restFor(10);
			if (r->back_)
				return NULL;
			r->released_ = true;
			int fd = -1;
			while (!r->back_)
			{
				if (fd < 0)
					fd = ::open(r->path_.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
				restFor(10);
			}
			if (fd >= 0)
				::close(fd);
			return NULL;
		}

		LateReader(const LateReader &);
		LateReader &operator=(const LateReader &);
};

} // namespace

/* The lock is given back before the caller reads the picture, and the next capture,
   asked for other halves of the screen, may rename its own over the name at once.
   What the first call answers is still its own picture: it was opened before the
   lock went. */
TEST_CASE("a capture's descriptor holds its own picture once the next is put under the name", "[screenshot]")
{
	HalvesShown source;
	InstalledScreenshotSource installed(&source);

	int fd = -1;
	const Result<std::string> first = osd::screenshot(true, false, PictureFormat::Jpeg, &fd);
	REQUIRE(first.ok());
	REQUIRE(fd >= 0);
	OpenedPicture held(fd);

	REQUIRE(osd::screenshot(true, true, PictureFormat::Jpeg).value() == first.value());
	REQUIRE(source.last_video);
	REQUIRE(readPath(first.value()) == "menus with video");
	REQUIRE(readFrom(fd) == "menus without video");
}

TEST_CASE("the bytes of a capture are the whole picture or a refusal", "[screenshot]")
{
	FakeScreenshotSource source;
	InstalledScreenshotSource installed(&source);

	// Across several reads, up to exactly the most.
	source.content = std::string(200000, 'p');
	const Result<std::string> whole = osd::screenshotBytes(true, true, PictureFormat::Jpeg, 200000);
	REQUIRE(whole.ok());
	REQUIRE(whole.value() == source.content);

	// One byte more is refused rather than cut to the most.
	const Result<std::string> larger = osd::screenshotBytes(true, true, PictureFormat::Jpeg, 199999);
	REQUIRE_FALSE(larger.ok());
	REQUIRE(larger.error().code == ErrorCode::OutputTooLarge);
	REQUIRE(larger.error().status == Status::Internal);

	source.content = "eleven byte";
	REQUIRE(osd::screenshotBytes(true, true, PictureFormat::Jpeg, 10).error().code == ErrorCode::OutputTooLarge);
	REQUIRE(osd::screenshotBytes(true, true, PictureFormat::Jpeg, 11).value() == "eleven byte");
}

TEST_CASE("a capture that cannot be read is refused, not answered as what was read of it", "[screenshot]")
{
	std::string path;
	{
		FakeScreenshotSource plain;
		InstalledScreenshotSource installed(&plain);
		path = osd::screenshot(true, true, PictureFormat::Jpeg).value();
	}
	// A directory takes the name only where nothing holds it.
	REQUIRE(std::remove(path.c_str()) == 0);
	DirectoryGone gone(path);

	DirectoryLeft source;
	InstalledScreenshotSource installed(&source);
	const Result<std::string> got = osd::screenshotBytes(true, true, PictureFormat::Jpeg, 1024);
	REQUIRE(source.screen_shots == 1);
	struct stat st;
	REQUIRE(::stat(path.c_str(), &st) == 0);
	REQUIRE(S_ISDIR(st.st_mode));
	REQUIRE_FALSE(got.ok());
	REQUIRE(got.error().code == ErrorCode::ScreenNotCaptured);
	REQUIRE(got.error().status == Status::Internal);
}

/* A pipe under the name a capture writes is renamed onto the picture's name as a
   picture would be, and opened there for the caller. Opening a pipe for reading
   waits for a writer nothing promises, on a thread that answers a request; so it
   is refused at once instead, as a picture that cannot be read. */
TEST_CASE("a pipe left where a capture writes is refused, not waited on", "[screenshot]")
{
	const std::string picture = "/tmp/neutrino-screenshot.png";
	PipesGone gone;
	gone.paths.push_back("/tmp/neutrino-screenshot-taking.png");
	gone.paths.push_back(picture);
	PipeLeft source;
	InstalledScreenshotSource installed(&source);

	int fd = -1;
	LateWriter writer(picture);
	REQUIRE(writer.started());
	const Result<std::string> got = osd::screenshot(true, true, PictureFormat::Png, &fd);
	const bool released = writer.back();
	OpenedPicture held(fd);

	REQUIRE(source.pipes == 1u);
	REQUIRE(pipeIsAt(picture));
	CHECK_FALSE(released);
	REQUIRE_FALSE(got.ok());
	CHECK(got.error().status == Status::Internal);
	CHECK(got.error().code == ErrorCode::ScreenNotCaptured);
	CHECK(fd < 0);
}

/* The two drivers run side by side, so the list is built from what each says
   and the settings of the one that has them. */
struct DisplaysOn
{
	FakeScreenshotSource source;
	FakeSettingsSource settings;
	InstalledScreenshotSource installed_source;
	InstalledSettingsSource installed_settings;

	DisplaysOn() : installed_source(&source), installed_settings(&settings)
	{
		source.display_status = Status::Ok;
		settings.ints["glcd_enable"] = 1;
	}
};

static std::vector<std::string> namesOf(const std::vector<osd::Display> &all)
{
	std::vector<std::string> names;
	for (size_t i = 0; i < all.size(); ++i)
		names.push_back(all[i].name);
	return names;
}

TEST_CASE("no display running lists none", "[screenshot]")
{
	DisplaysOn on;
	Result<std::vector<osd::Display> > got = osd::displays();
	REQUIRE(got.ok());
	REQUIRE(got.value().empty());
}

TEST_CASE("graphlcd is listed when it is drawing, lcd4linux only with both settings", "[screenshot]")
{
	DisplaysOn on;
	on.source.live_displays.insert("graphlcd");
	on.source.live_displays.insert("lcd4linux");

	// The picture file is there but the settings do not ask for it.
	REQUIRE(namesOf(osd::displays().value()) == std::vector<std::string>(1, "graphlcd"));

	on.settings.ints["lcd4l_support"] = 2;
	REQUIRE(namesOf(osd::displays().value()) == std::vector<std::string>(1, "graphlcd"));

	on.settings.ints["lcd4l_screenshots"] = 1;
	std::vector<std::string> both;
	both.push_back("graphlcd");
	both.push_back("lcd4linux");
	REQUIRE(namesOf(osd::displays().value()) == both);
	REQUIRE(osd::displays().value()[1].title == "LCD4Linux");

	// Settings on and no picture being written is not a display.
	on.source.live_displays.erase("lcd4linux");
	REQUIRE(namesOf(osd::displays().value()) == std::vector<std::string>(1, "graphlcd"));
}

/* The driver keeps its bitmap once it has drawn, so a box that switched GraphLCD
   off still answers that it is live. Only the setting tells the two apart. */
TEST_CASE("graphlcd switched off is not listed and not captured", "[screenshot]")
{
	DisplaysOn on;
	on.source.live_displays.insert("graphlcd");
	REQUIRE(namesOf(osd::displays().value()) == std::vector<std::string>(1, "graphlcd"));

	on.settings.ints["glcd_enable"] = 0;
	REQUIRE(osd::displays().value().empty());
	Result<std::string> taken = osd::displayScreenshot("graphlcd");
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().status == Status::NotSupported);
	REQUIRE(on.source.display_shots == 0u);
}

static void writeText(const std::string &path, const std::string &body)
{
	FILE *f = fopen(path.c_str(), "wb");
	REQUIRE(f != NULL);
	fwrite(body.data(), 1, body.size(), f);
	fclose(f);
}

static void chunk(std::string &out, const char *type, const std::string &data)
{
	const unsigned long n = data.size();
	out += (char) (n >> 24);
	out += (char) (n >> 16);
	out += (char) (n >> 8);
	out += (char) n;
	const std::string body = std::string(type, 4) + data;
	out += body;
	const unsigned long crc = crc32(crc32(0L, Z_NULL, 0), (const Bytef *) body.data(), body.size());
	out += (char) (crc >> 24);
	out += (char) (crc >> 16);
	out += (char) (crc >> 8);
	out += (char) crc;
}

/* A PNG that is whole as far as the copy checks it: IHDR, image data as one zlib
   stream cut into IDAT chunks of the size given, IEND. The data is the bytes given
   and no picture anybody could draw. Level is zlib's; at 0 nothing is packed, so
   two pictures of the same length have their chunks at the same places. */
static std::string pngOf(const std::string &data, size_t idat = 4096, int level = 0)
{
	uLongf packed = compressBound(data.size());
	std::string stream(packed, '\0');
	REQUIRE(compress2((Bytef *) &stream[0], &packed, (const Bytef *) data.data(), data.size(), level) == Z_OK);
	stream.resize(packed);

	std::string out("\x89PNG\r\n\x1a\n", 8);
	chunk(out, "IHDR", std::string(13, '\0'));
	for (size_t at = 0; at < stream.size(); at += idat)
		chunk(out, "IDAT", stream.substr(at, idat));
	chunk(out, "IEND", "");
	return out;
}

static std::string pngOf(size_t payload, char fill)
{
	return pngOf(std::string(payload, fill));
}

static std::string readText(const std::string &path)
{
	std::string out;
	FILE *f = fopen(path.c_str(), "rb");
	if (f == NULL)
		return out;
	char buf[512];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		out.append(buf, n);
	fclose(f);
	return out;
}

// The one part of the display path that runs on the generic build.
TEST_CASE("the lcd4linux picture is copied whole and and a display is live only while its program runs", "[screenshot]")
{
	const std::string tag = std::to_string((long) getpid());
	const std::string source = "/tmp/ni-lcd4l-test-" + tag + ".png";
	const std::string target = "/tmp/ni-lcd4l-test-copy-" + tag + ".png";
	unlink(source.c_str());
	unlink(target.c_str());

	// Not written: not a display, and a copy says so.
	REQUIRE_FALSE(displayPictureLive(source.c_str(), true));
	REQUIRE_FALSE(displayPictureLive(source.c_str(), false));
	REQUIRE(copyDisplayPicture(source.c_str(), target) == Status::NotSupported);
	REQUIRE_FALSE(exists(target));

	const std::string body = pngOf(10000, 'x');
	writeText(source, body);
	REQUIRE(displayPictureLive(source.c_str(), true));
	REQUIRE_FALSE(displayPictureLive(source.c_str(), false));
	REQUIRE(copyDisplayPicture(source.c_str(), target) == Status::Ok);
	REQUIRE(readText(target) == body);
	REQUIRE_FALSE(exists(target + ".tmp"));

	// A picture that has stood still for hours is still live while the program runs.
	struct utimbuf old = { time(NULL) - 3600, time(NULL) - 3600 };
	REQUIRE(utime(source.c_str(), &old) == 0);
	REQUIRE(displayPictureLive(source.c_str(), true));

	// Nowhere to write: a fault, and nothing left under either name.
	REQUIRE(copyDisplayPicture(source.c_str(), "/nonexistent-dir/x.png") == Status::Internal);
	unlink(source.c_str());
	unlink(target.c_str());
}

TEST_CASE("a display picture caught half written is not sent, the last whole one is", "[screenshot]")
{
	const std::string whole = pngOf(5000, 'a');
	REQUIRE(wholePng(whole));
	REQUIRE_FALSE(wholePng(""));
	REQUIRE_FALSE(wholePng(whole + "x"));

	const std::string tag = std::to_string((long) getpid());
	const std::string source = "/tmp/test-lcd4l-half-" + tag + ".png";
	const std::string target = "/tmp/test-lcd4l-half-copy-" + tag + ".png";
	unlink(source.c_str());
	unlink(target.c_str());

	// Cut short, as a writer that paused would leave it, with no whole one yet.
	writeText(source, whole.substr(0, 3000));
	REQUIRE(copyDisplayPicture(source.c_str(), target) == Status::Internal);
	REQUIRE_FALSE(exists(target));
	REQUIRE_FALSE(exists(target + ".tmp"));

	writeText(source, whole);
	REQUIRE(copyDisplayPicture(source.c_str(), target) == Status::Ok);
	REQUIRE(readText(target) == whole);

	// Rewritten in place: the same size, part old picture and part new.
	std::string mixed = pngOf(5000, 'b');
	mixed.replace(0, 2000, whole.substr(0, 2000));
	writeText(source, mixed);
	REQUIRE(copyDisplayPicture(source.c_str(), target) == Status::Ok);
	REQUIRE(readText(target) == whole);
	REQUIRE_FALSE(exists(target + ".tmp"));

	// The same, cut where one chunk ends: every chunk is whole, each from
	// one of the two pictures, and only the image data's own checksum says
	// they do not belong together.
	const std::string first = pngOf(20000, 'c');
	const std::string second = pngOf(20000, 'd');
	REQUIRE(first.size() == second.size());
	const size_t cut = 8 + (12 + 13) + 2 * (12 + 4096);
	const std::string spliced = first.substr(0, cut) + second.substr(cut);
	REQUIRE(wholePng(first));
	REQUIRE(wholePng(second));
	REQUIRE_FALSE(wholePng(spliced));
	writeText(source, spliced);
	REQUIRE(copyDisplayPicture(source.c_str(), target) == Status::Ok);
	REQUIRE(readText(target) == whole);

	// Image data that would unpack to far more than any display shows.
	REQUIRE_FALSE(wholePng(pngOf(std::string(65u * 1024u * 1024u, '\0'), 1u << 20, 9)));

	unlink(source.c_str());
	unlink(target.c_str());
}

/* The file is read where LCD4Linux writes it, and whatever may write there can
   leave a pipe instead. Opened for reading, a pipe waits for a writer, and what
   a writer sends through it is no file of a display. Refused without waiting,
   and not answered with the last copy either, which would be a picture this
   call never checked. */
TEST_CASE("a display picture that is a pipe is refused, not waited on", "[screenshot]")
{
	const std::string tag = std::to_string((long) getpid());
	const std::string source = "/tmp/test-lcd4l-pipe-" + tag + ".png";
	const std::string target = "/tmp/test-lcd4l-pipe-copy-" + tag + ".png";
	PipesGone gone;
	gone.paths.push_back(source);
	gone.paths.push_back(target);
	unlink(target.c_str());
	unlink((target + ".tmp").c_str());
	REQUIRE(pipeAt(source));

	// No copy yet: nothing is written under either name.
	{
		LateWriter writer(source);
		REQUIRE(writer.started());
		const Status copied = copyDisplayPicture(source.c_str(), target);
		CHECK_FALSE(writer.back());
		CHECK(copied == Status::Internal);
		CHECK(nothingAt(target));
		CHECK(nothingAt(target + ".tmp"));
	}

	// A whole copy from before is left as it was, and is not the answer.
	const std::string whole = pngOf(5000, 'a');
	writeText(target, whole);
	{
		LateWriter writer(source);
		REQUIRE(writer.started());
		const Status copied = copyDisplayPicture(source.c_str(), target);
		CHECK_FALSE(writer.back());
		CHECK(copied == Status::Internal);
		CHECK(readText(target) == whole);
		CHECK(nothingAt(target + ".tmp"));
	}

	/* A pipe under the copy's name is no last whole copy: a picture still not
	   whole on the second read leaves nothing to answer with. Nor is that pipe
	   waited on. */
	unlink(source.c_str());
	writeText(source, whole.substr(0, 3000));
	REQUIRE(pipeAt(target));
	{
		LateWriter writer(target);
		REQUIRE(writer.started());
		const Status copied = copyDisplayPicture(source.c_str(), target);
		CHECK_FALSE(writer.back());
		CHECK(copied == Status::Internal);
		CHECK(pipeIsAt(target));
		CHECK(nothingAt(target + ".tmp"));
	}

	unlink(source.c_str());
}

/* The copy is written under a name beside its own before it gets that name,
   in a folder others can write to. A link left there is not written through
   into the file it names, and a pipe left there is not waited on for a
   reader. Either is refused and taken away, so the next copy is made. */
TEST_CASE("a link or a pipe where the display copy is written aside is not written through", "[screenshot]")
{
	const std::string tag = std::to_string((long) getpid());
	const std::string source = "/tmp/test-lcd4l-aside-" + tag + ".png";
	const std::string target = "/tmp/test-lcd4l-aside-copy-" + tag + ".png";
	const std::string aside = target + ".tmp";
	const std::string other = "/tmp/test-lcd4l-aside-other-" + tag;
	PipesGone gone;
	gone.paths.push_back(aside);
	gone.paths.push_back(target);
	unlink(target.c_str());
	unlink(aside.c_str());
	const std::string body = pngOf(6000, 'b');
	writeText(source, body);

	writeText(other, "not the display");
	REQUIRE(::symlink(other.c_str(), aside.c_str()) == 0);
	CHECK(copyDisplayPicture(source.c_str(), target) == Status::Internal);
	CHECK(readText(other) == "not the display");
	CHECK(nothingAt(target));
	CHECK(nothingAt(aside));
	CHECK(copyDisplayPicture(source.c_str(), target) == Status::Ok);
	CHECK(readText(target) == body);

	unlink(target.c_str());
	REQUIRE(pipeAt(aside));
	{
		LateReader reader(aside);
		REQUIRE(reader.started());
		const Status copied = copyDisplayPicture(source.c_str(), target);
		CHECK_FALSE(reader.back());
		CHECK(copied == Status::Internal);
		CHECK(nothingAt(target));
		CHECK(nothingAt(aside));
	}
	CHECK(copyDisplayPicture(source.c_str(), target) == Status::Ok);
	CHECK(readText(target) == body);

	unlink(source.c_str());
	unlink(target.c_str());
	unlink(other.c_str());
}

TEST_CASE("the display is a capture of its own", "[screenshot]")
{
	DisplaysOn on;
	on.source.live_displays.insert("graphlcd");

	Result<std::string> taken = osd::displayScreenshot("graphlcd");
	REQUIRE(taken.ok());
	REQUIRE(on.source.display_shots == 1u);
	REQUIRE(on.source.last_display == "graphlcd");
	// The screen was not asked, which is what makes these two captures and not
	// one with a flag.
	REQUIRE(on.source.screen_shots == 0u);
	REQUIRE(exists(taken.value()));
	// A file of its own as well, or one would be answered as the other.
	REQUIRE(taken.value() != osd::screenshot(true, true, PictureFormat::Png).value());

	on.source.live_displays.insert("lcd4linux");
	on.settings.ints["lcd4l_support"] = 1;
	on.settings.ints["lcd4l_screenshots"] = 1;
	Result<std::string> second = osd::displayScreenshot("lcd4linux");
	REQUIRE(second.ok());
	REQUIRE(second.value() != taken.value());
}

TEST_CASE("a display that can mirror the OSD is refused while the television shows a password", "[screenshot]")
{
	DisplaysOn on;
	on.source.live_displays.insert("graphlcd");
	on.source.display_status = Status::Conflict;

	Result<std::string> taken = osd::displayScreenshot("graphlcd");
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().status == Status::Conflict);
	REQUIRE(taken.error().code == ErrorCode::PasswordOnScreen);
	// The older route that names none answers the same.
	taken = osd::displayScreenshot();
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().code == ErrorCode::PasswordOnScreen);

	on.source.display_status = Status::Ok;
	REQUIRE(osd::displayScreenshot("graphlcd").ok());
}

/* A display's picture is opened for the caller as the screen's is, and a pipe under
   its name is refused the same way: at once, as a picture that could not be read. */
TEST_CASE("a pipe left where a display's picture goes is refused, not waited on", "[screenshot]")
{
	const std::string picture = "/tmp/neutrino-display-graphlcd.png";
	PipesGone gone;
	gone.paths.push_back(picture);
	PipeLeft source;
	source.live_displays.insert("graphlcd");
	FakeSettingsSource settings;
	settings.ints["glcd_enable"] = 1;
	InstalledScreenshotSource installed_source(&source);
	InstalledSettingsSource installed_settings(&settings);

	int fd = -1;
	LateWriter writer(picture);
	REQUIRE(writer.started());
	const Result<std::string> got = osd::displayScreenshot("graphlcd", &fd);
	const bool released = writer.back();
	OpenedPicture held(fd);

	REQUIRE(source.pipes == 1u);
	REQUIRE(pipeIsAt(picture));
	CHECK_FALSE(released);
	REQUIRE_FALSE(got.ok());
	CHECK(got.error().status == Status::Internal);
	CHECK(got.error().code == ErrorCode::DisplayNotCaptured);
	CHECK(fd < 0);
}

TEST_CASE("a display that is not running says so rather than failing", "[screenshot]")
{
	DisplaysOn on;

	Result<std::string> taken = osd::displayScreenshot("graphlcd");
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().status == Status::NotSupported);
	REQUIRE(taken.error().code == ErrorCode::DisplayNotCaptured);
	REQUIRE(on.source.display_shots == 0u);

	// Running, but switched off by the settings.
	on.source.live_displays.insert("lcd4linux");
	taken = osd::displayScreenshot("lcd4linux");
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().code == ErrorCode::DisplayNotCaptured);
}

TEST_CASE("a display nobody has is told apart from one that is off", "[screenshot]")
{
	DisplaysOn on;
	Result<std::string> taken = osd::displayScreenshot("tft");
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().status == Status::NotFound);
	REQUIRE(taken.error().code == ErrorCode::NoSuchDisplay);
	// Not a path either.
	REQUIRE(osd::displayScreenshot("../etc/passwd").error().code == ErrorCode::NoSuchDisplay);
}
