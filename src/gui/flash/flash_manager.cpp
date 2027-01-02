/*
 * flash_manager.cpp - flash images into the slots of a multiboot receiver
 *
 * Copyright (C) 2026 Tuxbox-Project
 *
 * License: GPL-2.0-or-later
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
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>
#include <neutrino.h>

#include "flash_manager.h"
#include "flash_progress.h"
#include "flash_rules.h"
#include "flash_unpack.h"

#include <coreapi/backup.h>
#include <coreapi/base/bootmode.h>
#include <driver/abstime.h>
#include <driver/record.h>
#include <gui/filebrowser.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/icons.h>
#include <gui/widget/msgbox.h>
#include <gui/widget/progresswindow.h>
#include <system/debug.h>
#include <system/heldmessages.h>
#include <system/helpers.h>
#include <system/helpers-json.h>
#include <system/httptool.h>
#include <system/locals.h>
#include <system/set_threadname.h>
#include <system/urlforlog.h>
#include <timerdclient/timerdclient.h>
#include <video_hal.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace
{
/* Single-quote shell-escape: wrap value in '...' and replace embedded
 * quotes with '\''. Safe for arbitrary content in /bin/sh. */
std::string shellQuote(const std::string &value)
{
	std::string out;
	out.reserve(value.size() + 2);
	out += '\'';
	for (size_t i = 0; i < value.size(); ++i)
	{
		if (value[i] == '\'')
			out += "'\\''";
		else
			out += value[i];
	}
	out += '\'';
	return out;
}

std::string toLowerCopy(const std::string &value)
{
	std::string lower = value;
	for (size_t i = 0; i < lower.length(); ++i)
		lower[i] = (char)tolower((unsigned char)lower[i]);
	return lower;
}

bool isDirectory(const std::string &path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

/* Whether path is mounted on its own and not a directory of the running
 * system, where start files may lie that no box starts from. */
bool isOwnFileSystem(const std::string &path)
{
	struct stat dir, root;
	return stat(path.c_str(), &dir) == 0 && S_ISDIR(dir.st_mode)
		&& stat("/", &root) == 0 && dir.st_dev != root.st_dev;
}

bool isExecutableFile(const std::string &path)
{
	return !path.empty() && access(path.c_str(), X_OK) == 0;
}

bool startsWith(const std::string &value, const std::string &prefix)
{
	return value.length() >= prefix.length()
		&& value.compare(0, prefix.length(), prefix) == 0;
}

std::string readCommandOutput(const std::string &command, size_t maxBytes)
{
	FILE *pipe = popen(command.c_str(), "r");
	if (!pipe)
		return "";

	std::string output;
	char buffer[512];
	while (!feof(pipe) && output.length() < maxBytes)
	{
		const size_t want = std::min(sizeof(buffer), maxBytes - output.length());
		const size_t got = fread(buffer, 1, want, pipe);
		if (got > 0)
			output.append(buffer, got);
		else
			break;
	}
	pclose(pipe);
	return output;
}

std::string trimWhitespace(const std::string &s)
{
	size_t first = 0;
	while (first < s.length() && isspace((unsigned char)s[first]))
		++first;
	size_t last = s.length();
	while (last > first && isspace((unsigned char)s[last - 1]))
		--last;
	return s.substr(first, last - first);
}

std::string baseName(const std::string &path)
{
	const size_t slash = path.find_last_of('/');
	return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string findImageVersionMember(const std::string &listing)
{
	size_t start = 0;
	while (start <= listing.length())
	{
		const size_t end = listing.find('\n', start);
		std::string entry = trimWhitespace(listing.substr(start, end == std::string::npos ? std::string::npos : end - start));
		if (!entry.empty() && baseName(entry) == "imageversion")
			return entry;
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return "";
}

std::string joinPath(const std::string &base, const std::string &name)
{
	if (base.empty())
		return name;
	if (base[base.length() - 1] == '/')
		return base + name;
	return base + "/" + name;
}

std::string findOfgwriteHandoff()
{
	static const char *internalPath = "/usr/libexec/tuxbox/ofgwrite-handoff";
	if (isExecutableFile(internalPath))
		return internalPath;

	const std::string fallback = find_executable("ofgwrite_handoff");
	if (!fallback.empty())
		return fallback;

	return find_executable("ofgwrite-handoff");
}

std::string readTextFile(const char *path)
{
	FILE *fp = fopen(path, "r");
	if (!fp)
		return "";

	std::string content;
	char buffer[512];
	size_t bytesRead = 0;
	while ((bytesRead = fread(buffer, 1, sizeof(buffer), fp)) > 0)
		content.append(buffer, bytesRead);
	/* Half a file may say something else than the whole. */
	if (ferror(fp))
		content.clear();

	fclose(fp);
	return content;
}

/* Puts text in the place of a file, which keeps what it held unless the whole
 * text is there. */
bool writeTextFile(const std::string &path, const std::string &text)
{
	CAtomicFileWriter out(path);
	return out.file() != NULL
		&& fwrite(text.data(), 1, text.length(), out.file()) == text.length()
		&& out.commit();
}

std::string extractBlkDevParts(const std::string &bootargs)
{
	const std::string key = "blkdevparts=";
	const size_t start = bootargs.find(key);
	if (start == std::string::npos)
		return "";

	size_t end = start + key.length();
	while (end < bootargs.length())
	{
		const char ch = bootargs[end];
		if (ch == '\0' || isspace((unsigned char)ch))
			break;
		++end;
	}

	return bootargs.substr(start + key.length(), end - start - key.length());
}

std::string partitionDeviceForLabel(const std::string &blkdevparts, const char *label)
{
	size_t devicePos = 0;
	while (devicePos <= blkdevparts.length())
	{
		const size_t deviceEnd = blkdevparts.find(';', devicePos);
		const std::string deviceSpec = blkdevparts.substr(devicePos, deviceEnd == std::string::npos ? std::string::npos : deviceEnd - devicePos);
		const size_t colon = deviceSpec.find(':');
		if (colon != std::string::npos)
		{
			const std::string deviceName = deviceSpec.substr(0, colon);
			std::string devicePrefix = "/dev/" + deviceName;
			if (!deviceName.compare(0, 6, "mmcblk") || !deviceName.compare(0, 4, "nvme") || !deviceName.compare(0, 4, "loop"))
				devicePrefix += "p";

			const std::string partitions = deviceSpec.substr(colon + 1);
			size_t partitionPos = 0;
			int partitionIndex = 0;
			while (partitionPos <= partitions.length())
			{
				const size_t partitionEnd = partitions.find(',', partitionPos);
				const std::string partitionSpec = partitions.substr(partitionPos, partitionEnd == std::string::npos ? std::string::npos : partitionEnd - partitionPos);
				++partitionIndex;

				const size_t nameStart = partitionSpec.find('(');
				const size_t nameEnd = partitionSpec.find(')', nameStart == std::string::npos ? 0 : nameStart + 1);
				if (nameStart != std::string::npos && nameEnd != std::string::npos)
				{
					const std::string partitionName = partitionSpec.substr(nameStart + 1, nameEnd - nameStart - 1);
					if (partitionName == label)
						return devicePrefix + to_string(partitionIndex);
				}

				if (partitionEnd == std::string::npos)
					break;
				partitionPos = partitionEnd + 1;
			}
		}

		if (deviceEnd == std::string::npos)
			break;
		devicePos = deviceEnd + 1;
	}

	return "";
}

std::string findPartitionDeviceByLabel(const char *label)
{
	static const char *bootargFiles[] = {
		"/sys/firmware/devicetree/base/chosen/bootargs",
		"/proc/cmdline"
	};

	for (size_t i = 0; i < sizeof(bootargFiles) / sizeof(bootargFiles[0]); ++i)
	{
		const std::string bootargs = readTextFile(bootargFiles[i]);
		if (bootargs.empty())
			continue;

		const std::string blkdevparts = extractBlkDevParts(bootargs);
		if (blkdevparts.empty())
			continue;

		const std::string device = partitionDeviceForLabel(blkdevparts, label);
		if (!device.empty())
			return device;
	}

	return "";
}

/* Where the partition behind a device node is mounted already. */
std::string mountPointOfNode(const std::string &node)
{
	struct stat st;
	if (stat(node.c_str(), &st) != 0 || !S_ISBLK(st.st_mode))
		return "";
	return flash_rules::mountPointOfDevice(readTextFile("/proc/self/mountinfo"), major(st.st_rdev), minor(st.st_rdev));
}

/* The boot partition as the Flash-Manager mounts it itself: for reading
 * only, and for writing just as long as one of these lives. A mount made by
 * others stays as it is. */
class CBootWritable
{
public:
	explicit CBootWritable(bool ownMount) : own(ownMount)
	{
		if (own)
			remount("remount,rw");
	}
	~CBootWritable()
	{
		if (own)
			remount("remount,ro");
	}

private:
	CBootWritable(const CBootWritable &);
	CBootWritable &operator=(const CBootWritable &);

	static void remount(const char *options)
	{
		const std::string mountCmd = find_executable("mount");
		if (mountCmd.empty() || my_system(4, mountCmd.c_str(), "-o", options, "/boot") != 0)
			dprintf(DEBUG_NORMAL, "[flash_manager] %s of /boot failed\n", options);
	}

	const bool own;
};

/* Whether the archive, or the directory the handoff unpacks it in, lies
 * in the tree of the running system. Before it writes the running slot,
 * ofgwrite moves to a root of its own, takes along only the other mounts
 * and replaces the directory of the running slot, so the files the
 * handoff unpacks are out of its reach then. The handoff unpacks beside
 * the name it is given, which a link may take elsewhere than the archive
 * itself. */
bool archiveInRunningRoot(const std::string &archivePath)
{
	const std::string mountinfo = readTextFile("/proc/self/mountinfo");
	const size_t slash = archivePath.find_last_of('/');
	const std::string dir = slash == std::string::npos ? std::string(".")
		: slash == 0 ? std::string("/") : archivePath.substr(0, slash);
	/* Beside an archive it cannot write to, the handoff takes /tmp. */
	const std::string names[] = { archivePath, dir, access(dir.c_str(), W_OK) == 0 ? dir : std::string("/tmp") };
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
	{
		char *resolved = realpath(names[i].c_str(), NULL);
		if (resolved == NULL)
			continue;
		const std::string path = resolved;
		free(resolved);
		if (flash_rules::pathInRunningRoot(mountinfo, path))
			return true;
	}
	return false;
}

/* The image archives on the top level of a directory. device and inode tell
 * whether two names lead to the same one. */
struct ImageDir
{
	unsigned long long device;
	unsigned long long inode;
	std::vector<std::pair<std::string, time_t> > files;
};

bool readImageDir(const std::string &path, ImageDir &dir)
{
	const int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	struct stat st;
	DIR *entries = fstat(fd, &st) == 0 ? fdopendir(fd) : NULL;
	if (entries == NULL)
	{
		close(fd);
		return false;
	}
	dir.device = st.st_dev;
	dir.inode = st.st_ino;

	const struct dirent *entry;
	while ((entry = readdir(entries)) != NULL)
	{
		/* By name first: the other files are none of our business, and
		 * a link may lead where nobody answers. */
		if (flash_rules::isImageArchiveName(entry->d_name)
			&& fstatat(fd, entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0
			&& S_ISREG(st.st_mode))
			dir.files.push_back(std::make_pair(joinPath(path, entry->d_name), st.st_mtime));
	}
	closedir(entries);
	return true;
}

/* The update directory is one the user sets, on a network share too. When
 * its server is gone, every call that touches it hangs, so a thread of its
 * own reads it into a record nobody else looks at before done is set. */
struct UpdateDirRead
{
	std::string path;
	ImageDir dir;
	bool readable;
	std::atomic<bool> done;
	UpdateDirRead() : dir(), readable(false), done(false) {}
};

void *updateDirThread(void *arg)
{
	set_threadname("n:flashdir");
	std::unique_ptr<std::shared_ptr<UpdateDirRead> > held(static_cast<std::shared_ptr<UpdateDirRead> *>(arg));
	UpdateDirRead &read = **held;
	read.readable = readImageDir(read.path, read.dir);
	read.done = true;
	return NULL;
}

const uint64_t kWaitUs = 10 * 1000 * 1000;
const uint64_t kQuietUs = 300 * 1000;

/* Waits until done, with a hint on the screen when it takes longer. False
 * when it was not done in time. */
bool waitWithHint(const std::function<bool()> &done)
{
	std::unique_ptr<CHintBox> hintBox;
	const uint64_t start = time_monotonic_us();
	bool isDone;
	while (!(isDone = done()))
	{
		const uint64_t waited = time_monotonic_us() - start;
		if (waited >= kWaitUs)
			break;
		if (waited >= kQuietUs && !hintBox)
		{
			hintBox.reset(new CHintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_OPKG_MESSAGEBOX_PLEASE_WAIT));
			hintBox->paint();
		}
		usleep(10000);
	}
	if (hintBox)
		hintBox->hide();
	return isDone;
}

/* What lies in the update directory, or nothing when it does not answer in
 * time. A thread that still hangs is not waited for again, and no second one
 * joins it. */
std::shared_ptr<UpdateDirRead> readUpdateDir(const std::string &path)
{
	static std::shared_ptr<UpdateDirRead> last;
	if (last && !last->done)
		return std::shared_ptr<UpdateDirRead>();

	last.reset(new UpdateDirRead);
	last->path = path;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	std::unique_ptr<std::shared_ptr<UpdateDirRead> > arg(new std::shared_ptr<UpdateDirRead>(last));
	pthread_t thread;
	const bool started = pthread_create(&thread, &attr, updateDirThread, arg.get()) == 0;
	pthread_attr_destroy(&attr);
	if (!started)
	{
		last.reset();
		return last;
	}
	arg.release();

	waitWithHint([]() { return last->done.load(); });
	/* It may have answered since the last look. */
	if (!last->done)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] update directory %s does not answer\n", path.c_str());
		return std::shared_ptr<UpdateDirRead>();
	}
	return last->readable ? last : std::shared_ptr<UpdateDirRead>();
}

/* The program that reads the slots, until it is known to have ended. A disk
 * that does not answer keeps it even after SIGKILL, and beyond the time the
 * flash manager is open; what is left of it then stays until the next look. */
pid_t slotReader = -1;

bool slotReaderEnded()
{
	if (slotReader > 0)
	{
		const pid_t ended = waitpid(slotReader, NULL, WNOHANG);
		if (ended == slotReader || (ended < 0 && errno == ECHILD))
			slotReader = -1;
	}
	return slotReader <= 0;
}

/* Starts a program in a session of its own and returns without waiting for
 * it. What it prints goes to out, or where neutrino prints with -1. */
pid_t startProgram(const std::vector<std::string> &command, int out)
{
	std::vector<char *> argv;
	for (size_t i = 0; i < command.size(); ++i)
		argv.push_back(const_cast<char *>(command[i].c_str()));
	argv.push_back(NULL);

	const int maxfd = getdtablesize();
	const pid_t pid = vfork();
	if (pid == 0)
	{
		if (out == STDOUT_FILENO)
			fcntl(STDOUT_FILENO, F_SETFD, 0);
		else if (out >= 0)
			dup2(out, STDOUT_FILENO);
		closeFdsFrom3(maxfd);
		setsid();
		execv(argv[0], argv.data());
		_exit(127);
	}
	return pid;
}

/* Starts the program that reads the slots. Returns where its report comes
 * from, without waiting for it, or -1. */
int startSlotReader(const std::vector<std::string> &arguments)
{
	const std::string program = find_executable("flashslots");
	if (program.empty())
		return -1;

	std::vector<std::string> command(1, program);
	command.insert(command.end(), arguments.begin(), arguments.end());

	int ends[2];
	if (pipe2(ends, O_CLOEXEC) != 0)
		return -1;
	fcntl(ends[0], F_SETFL, O_NONBLOCK);

	const pid_t pid = startProgram(command, ends[1]);
	close(ends[1]);
	if (pid < 0)
	{
		close(ends[0]);
		return -1;
	}
	slotReader = pid;
	return ends[0];
}

/* Adds to report what has come from fd. False when nothing more will. */
bool takeReport(int fd, std::string &report)
{
	const size_t kMaxReport = 16 * 1024;
	char part[512];
	ssize_t length;
	while (report.length() < kMaxReport && (length = read(fd, part, sizeof(part))) != 0)
	{
		if (length < 0)
			return errno == EAGAIN || errno == EINTR;
		report.append(part, length);
	}
	return false;
}

/* What flashslots reports for arguments, as far as it gets in time. */
std::string readSlotReport(const std::vector<std::string> &arguments)
{
	std::string report;
	if (!slotReaderEnded())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] the slots are still being read\n");
		return report;
	}
	const int fd = startSlotReader(arguments);
	if (fd < 0)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] cannot start flashslots\n");
		return report;
	}

	bool more = true;
	const bool ended = waitWithHint([&]()
	{
		more = more && takeReport(fd, report);
		return !more && slotReaderEnded();
	});
	close(fd);
	if (!ended)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] reading the slots takes too long\n");
		kill(slotReader, SIGKILL);
		for (int i = 0; i < 100 && !slotReaderEnded(); ++i)
			usleep(10000);
	}
	return report;
}

/* Asks with a box that waits for its answer. Once a standby has begun it is
 * gone like after Back. False when all menus are to close. */
bool ask(neutrino_locale_t title, const std::string &text, CMsgBox::msg_result_t preset, int buttons, int &answer)
{
	CMsgBox box(text.c_str(), g_Locale->getText(title), NEUTRINO_ICON_UPDATE, NULL,
		MSGBOX_MIN_WIDTH, MSGBOX_MIN_HEIGHT, buttons, preset);
	box.setTimeOut(NO_TIMEOUT);
	box.closeOnStandby();
	box.paint();
	const int result = box.exec();
	answer = box.getResult();
	box.hide();
	return result != menu_return::RETURN_EXIT_ALL
		&& CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby;
}

/* Whether a recording timer is to start within 15 minutes. One that runs
 * does not count: with its state timerd has sent the message that starts
 * the recording, and what comes of that is asked elsewhere. */
bool recordingDue()
{
	CTimerd::TimerList timers;
	if (g_Timerd == NULL || !g_Timerd->getTimerList(timers))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] no list of timers\n");
		return false;
	}
	const time_t now = time(NULL);
	for (size_t i = 0; i < timers.size(); ++i)
	{
		const CTimerd::responseGetTimer &timer = timers[i];
		if (timer.eventType == CTimerd::TIMER_RECORD
			&& (timer.eventState == CTimerd::TIMERSTATE_SCHEDULED || timer.eventState == CTimerd::TIMERSTATE_PREANNOUNCE)
			&& timer.stopTime > now && timer.alarmTime <= now + 15 * 60)
			return true;
	}
	return false;
}

bool isPowerKey(neutrino_msg_t msg)
{
	return msg == CRCInput::RC_standby || msg == CRCInput::RC_standby_on || msg == CRCInput::RC_power_off
		|| msg == (neutrino_msg_t)g_settings.key_power_off;
}

/* Whether a message asks for something that goes before a flash: to switch
 * off, to restart, or to run something in place of the menu. */
bool isOrder(neutrino_msg_t msg, neutrino_msg_data_t data)
{
	if (isPowerKey(msg))
		return data == 0;	/* 1 is its release */
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	/* The main loop makes a standby of it. */
	if (msg == NeutrinoMessages::EVT_HDMI_CEC_REQUEST)
		return data == (neutrino_msg_data_t)VIDEO_HDMI_CEC_EVENT_SLEEP
			&& g_settings.hdmi_cec_mode != VIDEO_HDMI_CEC_MODE_OFF && g_settings.hdmi_cec_sleep;
#endif
	return msg == NeutrinoMessages::SLEEPTIMER || CHeldMessages::toHold(msg, data);
}

enum QueueContent
{
	QUEUE_FREE,		/* nothing that speaks against a flash */
	QUEUE_RECORDING,	/* a recording is to start */
	QUEUE_ORDER		/* something the main loop has to do first */
};

/* What waits in the message queue. It is only looked at: the messages go
 * back in their order, and just the keys pressed meanwhile are dropped. */
QueueContent lookIntoQueue()
{
	std::vector<std::pair<neutrino_msg_t, neutrino_msg_data_t> > waiting;
	QueueContent content = QUEUE_FREE;

	/* A timeout alone does not say that nothing is left: it also comes
	 * where the time ran out over an event that was dropped. The wait gives
	 * timerd and others the time to send again what found no room. */
	const uint64_t end = time_monotonic_us() + 5 * 1000 * 1000;
	bool empty = false;
	while (!empty && time_monotonic_us() < end)
	{
		neutrino_msg_t msg;
		neutrino_msg_data_t data;
		g_RCInput->getMsg_ms(&msg, &data, 300);
		if (msg == CRCInput::RC_timeout)
			empty = !g_RCInput->inputPending();
		if (msg == CRCInput::RC_timeout || msg == CRCInput::RC_nokey
			|| (msg <= CRCInput::RC_MaxRC && !isPowerKey(msg)))
			continue;

		waiting.push_back(std::make_pair(msg, data));
		if (isOrder(msg, data))
			content = QUEUE_ORDER;
		else if (msg == NeutrinoMessages::RECORD_START && content == QUEUE_FREE)
			content = QUEUE_RECORDING;
	}
	if (!empty && g_RCInput->inputPending())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] messages keep coming, not flashing\n");
		content = QUEUE_ORDER;
	}

	for (size_t i = waiting.size(); i > 0; --i)
		g_RCInput->putMsgBack(waiting[i - 1].first, waiting[i - 1].second);
	return content;
}

/* The first line of an imageversion file, short enough for a message. */
std::string imageVersionForMessage(const std::string &imageVersion)
{
	std::string line = imageVersion.substr(0, imageVersion.find_first_of("\r\n"));
	if (line.length() > 96)
		line = line.substr(0, 93) + "...";
	return line;
}

/* Results of a flash that did not begin, because settings are being
 * restored or because a recording runs; outside the exit codes of the
 * ofgwrite handoff and of what my_system() gives back. */
const int kFlashRestoreRunning = 1000;
const int kFlashRecordingRunning = 1001;

neutrino_locale_t resultLocale(int exitCode)
{
	switch (exitCode)
	{
		case 0:
			return LOCALE_FLASHMANAGER_SUCCESS;
		case kFlashRestoreRunning:
			return LOCALE_FLASHUPDATE_RESTORE_RUNNING;
		case kFlashRecordingRunning:
			return LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING;
		case 2:
			return LOCALE_FLASHMANAGER_ERROR_INPUT;
		case 3:
			return LOCALE_FLASHMANAGER_ERROR_PREFLIGHT;
		case 4:
			return LOCALE_FLASHMANAGER_ERROR_WRITE;
		case 5:
			return LOCALE_FLASHMANAGER_ERROR_VERIFY;
		case 6:
			return LOCALE_FLASHMANAGER_ERROR_ACTIVE_SLOT;
		case 127:
			return LOCALE_FLASHMANAGER_ERROR_NO_BACKEND;
		default:
			return LOCALE_FLASHMANAGER_ERROR_GENERIC;
	}
}

enum OnlineManifestResult
{
	ONLINE_MANIFEST_OK = 0,
	ONLINE_MANIFEST_FETCH_FAILED = 1,
	ONLINE_MANIFEST_PARSE_FAILED = 2,
	ONLINE_MANIFEST_TLS_FAILED = 3
};

enum OnlineDownloadResult
{
	ONLINE_DOWNLOAD_OK = 0,
	ONLINE_DOWNLOAD_FETCH_FAILED = 1,
	ONLINE_DOWNLOAD_HASH_UNAVAILABLE = 2,
	ONLINE_DOWNLOAD_HASH_MISMATCH = 3,
	ONLINE_DOWNLOAD_TLS_FAILED = 4,
	ONLINE_DOWNLOAD_RECORDING_SOON = 5
};

/* Update address owned by a package, so that a package update can change
 * it; /etc/image-version only changes with a new image. */
const char *const kImageUpdateConfPath = "/etc/tuxbox/image-update.conf";

/* Where the online flow puts the downloaded archive. */
const char *const kOnlineDownloadDir = "/tmp";

/* There while /boot is mounted by the Flash-Manager. A neutrino that ends in
 * its menu leaves both behind, and the next one takes the mount over. */
const char *const kBootMountMark = "/tmp/.flash_manager_boot";

/* Kept free beyond archive and payload when the running slot is flashed:
 * the box keeps running until ofgwrite has taken over. */
const long long kRunningSlotReserveBytes = 64LL * 1024 * 1024;

/* Archive sizes above this are counted as this, which no box has room
 * for; keeps the space arithmetic far from overflowing. */
const long long kMaxArchiveBytes = 1LL << 40;

/* How often the timers are looked at while an archive loads. */
const uint64_t kRecordingLookUs = 30 * 1000 * 1000;

#ifndef TMPFS_MAGIC
#define TMPFS_MAGIC 0x01021994
#endif

neutrino_locale_t onlineHttpErrorLocale(long httpCode, neutrino_locale_t fallback)
{
	switch (httpCode)
	{
		case 0:
			return LOCALE_FLASHMANAGER_ONLINE_ERROR_SERVER;
		case 401:
			return LOCALE_FLASHMANAGER_ONLINE_ERROR_SERVICE_KEY_MISSING;
		case 403:
			return LOCALE_FLASHMANAGER_ONLINE_ERROR_SERVICE_KEY_REJECTED;
		case 429:
			return LOCALE_FLASHMANAGER_ONLINE_ERROR_RATE_LIMITED;
		default:
			return fallback;
	}
}

bool parseKeyValueFile(const std::string &path, std::map<std::string, std::string> &keys)
{
	FILE *fp = fopen(path.c_str(), "r");
	if (!fp)
		return false;

	char line[1024];
	while (fgets(line, sizeof(line), fp))
	{
		std::string l = line;
		size_t hash = l.find('#');
		if (hash != std::string::npos)
			l = l.substr(0, hash);
		size_t eq = l.find('=');
		if (eq == std::string::npos)
			continue;
		std::string k = trimWhitespace(l.substr(0, eq));
		std::string v = trimWhitespace(l.substr(eq + 1));
		if (v.length() >= 2 && v[0] == '"' && v[v.length() - 1] == '"')
			v = v.substr(1, v.length() - 2);
		if (!k.empty())
			keys[k] = v;
	}
	fclose(fp);
	return true;
}

std::string mapValue(const std::map<std::string, std::string> &values, const char *key)
{
	std::map<std::string, std::string>::const_iterator it = values.find(key);
	return it == values.end() ? std::string() : it->second;
}

std::string joinUrl(const std::string &base, const std::string &path)
{
	if (base.empty())
		return path;
	if (path.empty())
		return base;
	bool baseSlash = base[base.length() - 1] == '/';
	bool pathSlash = path[0] == '/';
	if (baseSlash && pathSlash)
		return base + path.substr(1);
	if (!baseSlash && !pathSlash)
		return base + "/" + path;
	return base + path;
}

bool isPlaceholderServiceKey(const std::string &key)
{
	if (key.empty())
		return true;

	bool allX = key.length() >= 8;
	for (size_t i = 0; i < key.length(); ++i)
	{
		if (key[i] != 'X' && key[i] != 'x')
		{
			allX = false;
			break;
		}
	}
	return allX;
}

std::string hostFromUrl(const std::string &url)
{
	size_t pos = url.find("://");
	pos = (pos == std::string::npos) ? 0 : pos + 3;
	size_t end = url.find_first_of("/?#", pos);
	std::string hostport = url.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
	if (hostport.empty())
		return "";

	if (hostport[0] == '[')
	{
		size_t close = hostport.find(']');
		return close == std::string::npos ? hostport : hostport.substr(1, close - 1);
	}

	size_t colon = hostport.find(':');
	return colon == std::string::npos ? hostport : hostport.substr(0, colon);
}

bool isPrivateIpv4Host(const std::string &host)
{
	int parts[4] = {0, 0, 0, 0};
	size_t pos = 0;
	for (int i = 0; i < 4; ++i)
	{
		if (pos >= host.length())
			return false;
		char *endptr = NULL;
		long value = strtol(host.c_str() + pos, &endptr, 10);
		if (endptr == host.c_str() + pos || value < 0 || value > 255)
			return false;
		parts[i] = (int)value;
		pos = (size_t)(endptr - host.c_str());
		if (i < 3)
		{
			if (pos >= host.length() || host[pos] != '.')
				return false;
			++pos;
		}
	}
	if (pos != host.length())
		return false;

	return parts[0] == 10
		|| parts[0] == 127
		|| (parts[0] == 192 && parts[1] == 168)
		|| (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31)
		|| (parts[0] == 169 && parts[1] == 254);
}

bool isLocalFeedUrl(const std::string &url)
{
	const std::string host = toLowerCopy(hostFromUrl(url));
	if (host.empty())
		return false;
	if (host == "localhost" || host == "::1")
		return true;
	if (host.length() > 6 && host.compare(host.length() - 6, 6, ".local") == 0)
		return true;
	if (host.find('.') == std::string::npos && host.find(':') == std::string::npos)
		return true;
	return isPrivateIpv4Host(host);
}

/* MemAvailable from /proc/meminfo in bytes, -1 when it cannot be read. */
long long memAvailableBytes()
{
	FILE *fp = fopen("/proc/meminfo", "r");
	if (!fp)
		return -1;

	long long result = -1;
	char line[128];
	while (fgets(line, sizeof(line), fp))
	{
		unsigned long long kb = 0;
		if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1)
		{
			result = (long long)kb * 1024;
			break;
		}
	}
	fclose(fp);
	return result;
}

/* Bytes that can still be written under dir: the free space of its file
 * system, and on a tmpfs at most MemAvailable, since a tmpfs without swap
 * is held in memory. -1 when unknown. */
long long availableBytesIn(const char *dir)
{
	struct statvfs vfs;
	if (statvfs(dir, &vfs) != 0)
		return -1;
	long long available = (long long)vfs.f_bavail * (long long)vfs.f_frsize;

	struct statfs fs;
	if (statfs(dir, &fs) == 0 && (unsigned long)fs.f_type == (unsigned long)TMPFS_MAGIC)
	{
		const long long memAvailable = memAvailableBytes();
		if (memAvailable >= 0 && memAvailable < available)
			available = memAvailable;
	}
	return available;
}

/* The downloaded archive, in a directory only neutrino and the handoff use.
 * The handoff unpacks beside the archive, and what it leaves there goes with
 * this object, or before. */
class CDownload
{
public:
	CFlashFile file;

	CDownload() {}
	~CDownload() { remove(); }

	bool create()
	{
		std::string name = joinPath(kOnlineDownloadDir, "flash-manager-online-XXXXXX");
		std::vector<char> path(name.begin(), name.end());
		path.push_back('\0');
		if (mkdtemp(&path[0]) == NULL)
			return false;
		dir = &path[0];
		return true;
	}

	std::string pathOf(const std::string &name) const { return joinPath(dir, name); }

	void remove()
	{
		file.close();
		if (!dir.empty())
			CFileHelpers::removeDir(dir.c_str());
		dir.clear();
	}

	/* For the running slot: ofgwrite still reads from it until the box
	 * restarts. */
	void keep() { dir.clear(); }

private:
	CDownload(const CDownload &);
	CDownload &operator=(const CDownload &);

	std::string dir;
};

/* Value of key in obj as text. Empty when obj is not an object, when the
 * key is missing and when the value is an array or an object. */
std::string jsonString(const Json::Value &obj, const char *key)
{
	if (!obj.isObject() || !obj.isMember(key))
		return "";
	const Json::Value &value = obj[key];
	if (!value.isConvertibleTo(Json::stringValue))
		return "";
	return value.asString();
}

std::string toLowerHex(const std::string &s)
{
	std::string r;
	r.reserve(s.length());
	for (size_t i = 0; i < s.length(); ++i)
		r.push_back((char)tolower((unsigned char)s[i]));
	return r;
}

std::string computeSha256(const std::string &filePath)
{
	const std::string sha256Cmd = find_executable("sha256sum");
	if (sha256Cmd.empty())
		return "";

	std::string quoted = filePath;
	for (size_t i = 0; i < quoted.length(); ++i)
	{
		if (quoted[i] == '\'' || quoted[i] == '"' || quoted[i] == '`' || quoted[i] == '\\' || quoted[i] == '$')
			return "";
	}

	std::string command = sha256Cmd + " '" + filePath + "'";
	FILE *pipe = popen(command.c_str(), "r");
	if (!pipe)
		return "";

	char buf[160] = {0};
	const char *ok = fgets(buf, sizeof(buf), pipe);
	pclose(pipe);
	if (!ok)
		return "";

	std::string line = buf;
	size_t sp = line.find_first_of(" \t");
	if (sp == std::string::npos || sp < 64)
		return "";
	return toLowerHex(line.substr(0, 64));
}

/* What a restart with startFile does to box mode 12, as text. Empty when
 * there is nothing to tell. */
std::string boxModeText(const std::string &startFile)
{
	switch (flash_rules::boxModeAfter(readTextFile("/proc/cmdline"), readTextFile(startFile.c_str())))
	{
		case flash_rules::BOXMODE_KEPT:
			return g_Locale->getText(LOCALE_FLASHMANAGER_BOXMODE_KEPT);
		case flash_rules::BOXMODE_LOST:
			return g_Locale->getText(LOCALE_FLASHMANAGER_BOXMODE_LOST);
		case flash_rules::BOXMODE_NOTHING:
			break;
	}
	return "";
}

/* How often the display is brought up to date while the handoff works. */
const int kLookMs = 200;

/* The bytes the handoff unpacks from an archive, or 0. Only a zip archive
 * tells them without being unpacked. */
long long bytesToUnpack(const std::string &archivePath)
{
	const std::string zip = ".zip";
	const std::string unzipCmd = find_executable("unzip");
	if (unzipCmd.empty() || archivePath.length() < zip.length()
		|| archivePath.compare(archivePath.length() - zip.length(), zip.length(), zip) != 0)
		return 0;
	return flash_rules::unpackedSize(readCommandOutput(shellQuote(unzipCmd) + " -l " + shellQuote(archivePath) + " 2>/dev/null", 65536));
}

/* Brings the bar for the unpacking up to date. */
void showUnpacking(CFlashUnpack &unpack, CFlashProgress &progress)
{
	const int percent = unpack.percent();
	if (percent >= 0)
		progress.setBar(percent);
}

/* Shows a step ofgwrite reports. */
void showWriteStep(const flash_rules::WriteStep &step, CFlashProgress &progress)
{
	std::string text;
	switch (flash_rules::writeStage(step.stage))
	{
		case flash_rules::STAGE_PREPARE:
			text = g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_PREPARE);
			break;
		case flash_rules::STAGE_SYNC:
			text = g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_SYNC);
			break;
		case flash_rules::STAGE_SYSTEM:
			text = g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_SYSTEM);
			break;
		case flash_rules::STAGE_KERNEL:
			text = g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_KERNEL);
			break;
		case flash_rules::STAGE_RESTORE:
			text = g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_RESTORE);
			break;
		case flash_rules::STAGE_OTHER:
			text = step.stage;
			break;
	}
	if (step.total > 0)
		text = "[" + to_string(step.step) + "/" + to_string(step.total) + "] " + text;
	progress.show(text);
	progress.setBar(step.percent);
	if (step.total > 0)
		progress.setWhole(((step.step - 1) * 100 + step.percent) / step.total);
}

/* Shows what the handoff does until it ends. Returns its exit code, or -1. */
int followHandoff(FILE *pipe, CFlashUnpack &unpack, CFlashProgress &progress)
{
	bool unpacking = true;
	std::string output;
	while (true)
	{
		struct pollfd look = { fileno(pipe), POLLIN, 0 };
		const int ready = poll(&look, 1, kLookMs);
		if (ready > 0)
		{
			char part[512];
			const ssize_t length = read(look.fd, part, sizeof(part));
			if (length > 0)
				output.append(part, length);
			else if (length == 0 || errno != EINTR)
				break;
		}
		else if (ready < 0 && errno != EINTR)
			break;

		size_t end;
		while ((end = output.find_first_of("\r\n")) != std::string::npos)
		{
			const std::string line = output.substr(0, end);
			output.erase(0, end + 1);
			if (!line.empty())
				dprintf(DEBUG_INFO, "[flash_manager] ofgwrite: %s\n", line.c_str());

			flash_rules::WriteStep step;
			if (line == "PROGRESS done")
			{
				progress.setWhole(100);
				progress.showEnd(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_DONE));
			}
			else if (flash_rules::parseWriteStep(line, step))
				showWriteStep(step, progress);
			else if (line.find("creating settings backup") != std::string::npos)
				progress.show(g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_SETTINGS));
			else
				continue;
			unpacking = false;
		}

		if (unpacking)
			showUnpacking(unpack, progress);
		progress.tick();
	}

	const int status = pclose(pipe);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
}

CFlashManager::CFlashManager()
{
	width = 100;
	activeSlot = -1;
	selectedSlot = -1;
	bootMountedByManager = false;
	updateDirRead = false;
	updateSourceFromPackage = false;
	ofgwriteHandoff = findOfgwriteHandoff();
	bootDir.clear();
}

bool CFlashManager::isOfgwriteFlashAvailable()
{
	std::map<std::string, std::string> profile;
	if (!parseKeyValueFile("/etc/tuxbox/flash-machine-profile.conf", profile))
		return false;
	return !findOfgwriteHandoff().empty()
		&& profile["FLASH_MACHINE_CAP_OFGWRITE"] == "1";
}

bool CFlashManager::isLegacyFlashAvailable()
{
	return !isOfgwriteFlashAvailable();
}

bool CFlashManager::isFlashAllowedNow()
{
	return !CRecordManager::getInstance()->RecordingStatus()
		|| CRecordManager::getInstance()->TimeshiftOnly();
}

bool CFlashManager::checkPrerequisites()
{
	ofgwriteHandoff = findOfgwriteHandoff();

	if (ofgwriteHandoff.empty())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_NO_BACKEND));
		return false;
	}

	if (!loadMachineProfile() || !machineProfileSupportsOfgwrite())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_PREFLIGHT));
		return false;
	}

	if (!isFlashAllowedNow())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING));
		return false;
	}

	if (!ensureBootMount() || countSlots() <= 0)
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	return true;
}

bool CFlashManager::loadMachineProfile()
{
	machineProfileKeys.clear();
	if (!parseKeyValueFile("/etc/tuxbox/flash-machine-profile.conf", machineProfileKeys))
		return false;

	static const char *requiredKeys[] = {
		"FLASH_MACHINE",
		"FLASH_IMAGE_DIR",
		"FLASH_MTD_KERNEL",
		"FLASH_MTD_ROOTFS",
		"FLASH_KERNEL_FILE",
		"FLASH_ROOTFS_FILE",
		"FLASH_IMAGE_FSTYPES",
		"FLASH_MACHINE_CAP_OFGWRITE"
	};

	for (size_t i = 0; i < sizeof(requiredKeys) / sizeof(requiredKeys[0]); ++i)
	{
		if (machineProfileKeys[requiredKeys[i]].empty())
		{
			dprintf(DEBUG_NORMAL, "[flash_manager] machine profile missing %s\n", requiredKeys[i]);
			return false;
		}
	}
	return true;
}

bool CFlashManager::machineProfileSupportsOfgwrite() const
{
	std::map<std::string, std::string>::const_iterator it = machineProfileKeys.find("FLASH_MACHINE_CAP_OFGWRITE");
	return it != machineProfileKeys.end() && it->second == "1";
}

int CFlashManager::profileSlotCount() const
{
	std::map<std::string, std::string>::const_iterator it = machineProfileKeys.find("FLASH_SLOT_COUNT");
	if (it == machineProfileKeys.end() || it->second.empty())
		return 0;

	char *endptr = NULL;
	errno = 0;
	long value = strtol(it->second.c_str(), &endptr, 10);
	if (errno != 0 || endptr == it->second.c_str() || value < 1 || value > 31)
		return 0;
	return (int)value;
}

bool CFlashManager::ensureBootMount()
{
	std::vector<std::string> dirs;
	const std::string profileBootDir = mapValue(machineProfileKeys, "FLASH_BOOT_DIR_PATH");
	if (!profileBootDir.empty())
		dirs.push_back(profileBootDir);
	const size_t named = dirs.size();
	dirs.push_back("/media/boot-mmcblk0p1");
	dirs.push_back("/boot");
	dirs.push_back("/media/boot");

	for (size_t i = 0; i < dirs.size(); ++i)
	{
		if (i < named ? !isDirectory(dirs[i]) : !isOwnFileSystem(dirs[i]))
			continue;
		bootDir = dirs[i];
		std::string startupPath;
		if (startupFileForSlot(1, startupPath))
		{
			bootMountedByManager = bootDir == "/boot"
				&& access(kBootMountMark, F_OK) == 0
				&& isOwnFileSystem(bootDir);
			return true;
		}
	}

	bootDir.clear();
	const std::string mountCmd = find_executable("mount");
	static const char *partitionLabels[] = {
		"bootoptions",
		"boot"
	};

	for (size_t i = 0; i < sizeof(partitionLabels) / sizeof(partitionLabels[0]); ++i)
	{
		const std::string device = findPartitionDeviceByLabel(partitionLabels[i]);
		if (device.empty())
			continue;

		/* One that is mounted for writing elsewhere cannot be mounted a
		 * second time for reading only. */
		std::string startupPath;
		bootDir = mountPointOfNode(device);
		if (!bootDir.empty())
		{
			if (startupFileForSlot(1, startupPath))
				return true;
			bootDir.clear();
			continue;
		}

		/* FAT writes nothing to a partition that is mounted like this. */
		if (mountCmd.empty() || !isDirectory("/boot")
			|| my_system(7, mountCmd.c_str(), "-t", "vfat", "-o", "ro", device.c_str(), "/boot") != 0)
			continue;

		bootMountedByManager = true;
		bootDir = "/boot";
		const int mark = open(kBootMountMark, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
		if (mark >= 0)
			close(mark);
		if (startupFileForSlot(1, startupPath))
			return true;

		cleanupBootMount();
	}

	return false;
}

std::string CFlashManager::rootfsPrefix() const
{
	const std::string prefix = mapValue(machineProfileKeys, "FLASH_ROOTFS_SUBDIR_PREFIX");
	return prefix.empty() ? std::string("linuxrootfs") : prefix;
}

bool CFlashManager::startupFileForSlot(int slot, std::string &startupPath) const
{
	if (slot <= 0 || bootDir.empty())
		return false;

	const std::string startupBase = g_info.hw_caps && g_info.hw_caps->startup_file[0]
		? std::string(g_info.hw_caps->startup_file)
		: std::string();
	/* The start file of the mode the box runs in comes first, so that the
	 * new slot starts in that mode as well. */
	const bool modeTwelve = coreapi::bootModeIsTwelve(readTextFile("/proc/cmdline").c_str());
	const std::vector<std::string> names = flash_rules::startupNamesForSlot(slot, startupBase, modeTwelve);

	for (size_t i = 0; i < names.size(); ++i)
	{
		const std::string candidate = joinPath(bootDir, names[i]);
		if (file_exists(candidate.c_str()))
		{
			startupPath = candidate;
			return true;
		}
	}

	const std::string genericStartup = joinPath(bootDir, "STARTUP");
	if (!file_exists(genericStartup.c_str()))
		return false;

	if (flash_rules::slotOfStartLine(readTextFile(genericStartup.c_str()), rootfsPrefix()) != slot)
		return false;

	startupPath = genericStartup;
	return true;
}

bool CFlashManager::startSlotReady(int slot) const
{
	std::string startFile;
	if (!startupFileForSlot(slot, startFile)
		|| flash_rules::slotOfStartLine(readTextFile(startFile.c_str()), rootfsPrefix()) != slot)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] no start file for slot %d in %s\n", slot, bootDir.c_str());
		return false;
	}

	/* The restart leaves STARTUP alone when that names the slot already. */
	const std::string startup = joinPath(bootDir, "STARTUP");
	if (startFile == startup)
		return true;

	struct stat st;
	if (lstat(startup.c_str(), &st) == 0 ? !S_ISREG(st.st_mode) : errno != ENOENT)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] %s is no file that can be replaced\n", startup.c_str());
		return false;
	}

	/* The way the restart goes, with a name no box starts from and no file
	 * has yet. */
	std::string probe = joinPath(bootDir, "STARTUP.flash-XXXXXX");
	const CBootWritable writable(bootMountedByManager);
	const int fd = mkostemp(&probe[0], O_CLOEXEC);
	const bool written = fd >= 0 && copyFileAtomic(startFile, probe);
	if (fd >= 0)
	{
		close(fd);
		unlink(probe.c_str());
	}
	if (!written)
		dprintf(DEBUG_NORMAL, "[flash_manager] cannot write to %s\n", bootDir.c_str());
	return written;
}

/* Count contiguous multiboot slots via known STARTUP layout variants.
 * Gaps are not supported: if slot 2 is missing, slot 3+ are ignored. */
int CFlashManager::countSlots()
{
	const int profileSlots = profileSlotCount();
	if (profileSlots > 0)
		return profileSlots;

	if (bootDir.empty())
		return 0;

	int slots = 0;
	for (int i = 1; i < 32; ++i)
	{
		std::string startupPath;
		if (!startupFileForSlot(i, startupPath))
			break;
		slots = i;
	}
	return slots;
}

bool CFlashManager::hasSuffix(const std::string &value, const std::string &suffix) const
{
	const std::string lowerValue = toLowerCopy(value);
	const std::string lowerSuffix = toLowerCopy(suffix);

	if (lowerValue.length() < lowerSuffix.length())
		return false;
	return lowerValue.compare(lowerValue.length() - lowerSuffix.length(), lowerSuffix.length(), lowerSuffix) == 0;
}

bool CFlashManager::isSupportedArchive(const std::string &archivePath) const
{
	return flash_rules::isImageArchiveName(baseName(archivePath));
}

std::string CFlashManager::readArchiveImageVersion(const std::string &name, const std::string &readPath) const
{
	std::string listCommand;
	std::string catCommandPrefix;

	if (hasSuffix(name, ".zip"))
	{
		const std::string unzipCmd = find_executable("unzip");
		if (unzipCmd.empty())
			return "";

		std::string content = readCommandOutput(shellQuote(unzipCmd) + " -p " + shellQuote(readPath) + " " + shellQuote("*/imageversion") + " 2>/dev/null", 4096);
		if (trimWhitespace(content).empty())
			content = readCommandOutput(shellQuote(unzipCmd) + " -p " + shellQuote(readPath) + " " + shellQuote("imageversion") + " 2>/dev/null", 4096);
		return trimWhitespace(content);
	}
	else
	{
		const std::string tarCmd = find_executable("tar");
		if (tarCmd.empty())
			return "";

		std::string flag;
		if (hasSuffix(name, ".tgz") || hasSuffix(name, ".tar.gz"))
			flag = "z";
		else if (hasSuffix(name, ".tar.bz2"))
			flag = "j";
		else if (hasSuffix(name, ".tar.xz"))
			flag = "J";
		else
			return "";

		listCommand = shellQuote(tarCmd) + " -t" + flag + "f " + shellQuote(readPath) + " 2>/dev/null";
		catCommandPrefix = shellQuote(tarCmd) + " -O -x" + flag + "f " + shellQuote(readPath) + " ";
	}

	const std::string listing = readCommandOutput(listCommand, 65536);
	const std::string member = findImageVersionMember(listing);
	if (member.empty())
		return "";

	const std::string content = readCommandOutput(catCommandPrefix + "-- " + shellQuote(member) + " 2>/dev/null", 4096);
	return trimWhitespace(content);
}

std::string CFlashManager::archiveNamePrefixes() const
{
	std::string prefixes = mapValue(machineProfileKeys, "FLASH_ARCHIVE_NAME_PREFIXES");
	if (!prefixes.empty())
		return prefixes;

	/* The entries the profile has by default, the name of the
	 * distribution among them. */
	const std::string machine = mapValue(machineProfileKeys, "FLASH_MACHINE");
	const std::string machineBuild = mapValue(machineProfileKeys, "FLASH_MACHINEBUILD");
	if (!machine.empty())
		prefixes = "tuxbox-image=" + machine;
	if (!machineBuild.empty())
	{
		if (!prefixes.empty())
			prefixes += ";";
		prefixes += "tuxbox=" + machineBuild + ";Tuxbox-OS=" + machineBuild;
	}
	return prefixes;
}

flash_rules::ArchiveOrigin CFlashManager::archiveOrigin(const std::string &name, const std::string &readPath, std::string &imageVersion) const
{
	imageVersion = readArchiveImageVersion(name, readPath);
	return flash_rules::imageVersionOrigin(imageVersion, archiveNamePrefixes());
}

void CFlashManager::refuseOtherBoxImage(const std::string &imageVersion) const
{
	const std::string thisBox = flash_rules::boxName(mapValue(machineProfileKeys, "FLASH_MACHINE"),
		mapValue(machineProfileKeys, "FLASH_MACHINEBUILD"), g_Locale->getText(LOCALE_FLASHMANAGER_BOX_NAMES));
	const std::string image = imageVersionForMessage(imageVersion);
	dprintf(DEBUG_NORMAL, "[flash_manager] image for another box (%s): %s\n", thisBox.c_str(), image.c_str());

	char text[768];
	snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_OTHER_BOX), thisBox.c_str(), image.c_str());
	DisplayErrorMessage(text);
}

bool CFlashManager::manifestAllowsSettingsRestore(const Json::Value &manifest, const std::string &archiveSha256, std::string &reason) const
{
	const std::string localDistro = imageVersionKeys.count("distro")
		? imageVersionKeys.at("distro") : std::string();
	if (localDistro.empty())
	{
		reason = "local image-version has no distro";
		return false;
	}
	const std::string distro = jsonString(manifest, "distro");
	if (distro.empty())
	{
		reason = "manifest has no distro";
		return false;
	}
	if (distro != localDistro)
	{
		reason = "manifest distro does not match local distro";
		return false;
	}
	if (jsonString(manifest, "machine").empty())
	{
		reason = "manifest has no machine";
		return false;
	}
	if (jsonString(manifest, "imagedir").empty())
	{
		reason = "manifest has no imagedir";
		return false;
	}
	if (archiveSha256.empty())
	{
		reason = "selected archive has no sha256";
		return false;
	}
	return true;
}

std::vector<CFlashManager::FoundImage> CFlashManager::findImageFiles()
{
	std::vector<std::string> paths(1, "/tmp");
	const std::vector<std::string> disks = flash_rules::storageMountPoints(readTextFile("/proc/self/mountinfo"));
	paths.insert(paths.end(), disks.begin(), disks.end());

	std::vector<ImageDir> dirs;
	std::vector<std::string> places;
	for (size_t i = 0; i < paths.size(); ++i)
	{
		ImageDir dir = ImageDir();
		if (readImageDir(paths[i], dir))
		{
			dirs.push_back(dir);
			places.push_back(paths[i]);
		}
	}
	updateDirRead = false;
	if (!g_settings.update_dir.empty())
	{
		const std::shared_ptr<UpdateDirRead> update = readUpdateDir(g_settings.update_dir);
		if (update)
		{
			updateDirRead = true;
			dirs.push_back(update->dir);
			places.push_back(update->path);
		}
	}

	std::vector<FoundImage> found;
	for (size_t i = 0; i < dirs.size(); ++i)
	{
		bool seen = false;
		for (size_t j = 0; j < i && !seen; ++j)
			seen = dirs[j].device == dirs[i].device && dirs[j].inode == dirs[i].inode;
		for (size_t j = 0; j < dirs[i].files.size() && !seen; ++j)
		{
			FoundImage image;
			image.path = dirs[i].files[j].first;
			image.place = places[i];
			image.mtime = dirs[i].files[j].second;
			found.push_back(image);
		}
	}
	/* The newest first, those of one second by name. */
	std::sort(found.begin(), found.end(), [](const FoundImage &a, const FoundImage &b)
	{
		return a.mtime != b.mtime ? a.mtime > b.mtime : a.path < b.path;
	});
	return found;
}

/* Which file is wanted and where to put it. */
std::string CFlashManager::imageHint() const
{
	std::map<std::string, std::string> keys;
	parseKeyValueFile("/etc/image-version", keys);
	const std::string name = flash_rules::exampleArchiveName(mapValue(keys, "image_file_name"), mapValue(keys, "image_version"));
	char text[512];
	snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_HINT_IMAGE), name.c_str());
	return text;
}

CFlashManager::Step CFlashManager::chooseImage(ImageChoice &choice)
{
	const std::string hint = imageHint();
	while (true)
	{
		const std::vector<FoundImage> found = findImageFiles();

		int selection = -1;
		CMenuSelectorTarget selector(&selection);
		CMenuWidget menu(LOCALE_FLASHMANAGER_CHOOSE_IMAGE, NEUTRINO_ICON_UPDATE, width);
		menu.addIntroItems(NONEXISTANT_LOCALE, LOCALE_FLASHMANAGER_SECTION_FOUND);
		for (size_t i = 0; i < found.size(); ++i)
		{
			CMenuForwarder *item = new CMenuForwarder(baseName(found[i].path), true, found[i].place.c_str(),
				&selector, to_string((int)i).c_str());
			item->setHint("", hint);
			menu.addItem(item, i == 0);
		}
		if (found.empty())
			menu.addItem(new CMenuForwarder(LOCALE_FLASHMANAGER_NO_IMAGE_FOUND, false));
		menu.addItem(GenericMenuSeparatorLine);
		CMenuForwarder *other = new CMenuForwarder(LOCALE_FLASHMANAGER_OTHER_FOLDER, true, NULL,
			&selector, to_string((int)found.size()).c_str());
		other->setHint("", hint);
		menu.addItem(other, found.empty());

		if (menu.exec(NULL, "") == menu_return::RETURN_EXIT_ALL)
			return STEP_EXIT_ALL;
		if (selection < 0)
			return STEP_BACK;

		std::string path;
		if (selection < (int)found.size())
			path = found[selection].path;
		else
		{
			const Step step = browseForImage(path);
			if (step == STEP_EXIT_ALL)
				return step;
			if (step == STEP_BACK)
				continue;
		}
		if (takeImage(path, choice))
			return STEP_ON;
	}
}

CFlashManager::Step CFlashManager::browseForImage(std::string &path)
{
	CFileBrowser browser;
	CFileFilter filter;

	filter.addFilter(".zip");
	filter.addFilter(".tgz");
	filter.addFilter(".tar.gz");
	filter.addFilter(".tar.bz2");
	filter.addFilter(".tar.xz");
	browser.Filter = &filter;
	browser.Allow_Delete = false;
	browser.Hide_system = true;

	const std::string startDir = updateDirRead ? g_settings.update_dir : std::string("/media");
	const bool selected = browser.exec(startDir.c_str());
	if (browser.getMenuRet() == menu_return::RETURN_EXIT_ALL)
		return STEP_EXIT_ALL;
	const CFile *file = selected ? browser.getSelectedFile() : NULL;
	if (file == NULL)
		return STEP_BACK;
	path = file->Name;
	return STEP_ON;
}

/* Opens and checks an image, and only a usable one replaces the choice made
 * before. */
bool CFlashManager::takeImage(const std::string &path, ImageChoice &choice) const
{
	if (!isSupportedArchive(path))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}

	ImageChoice taken;
	if (!taken.file.open(path))
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE));
		return false;
	}

	std::string imageVersion;
	{
		/* tar archives are scanned sequentially; show feedback while reading */
		CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_CHECKING_ARCHIVE);
		hintBox.paint();
		taken.origin = archiveOrigin(path, taken.file.readPath(), imageVersion);
		hintBox.hide();
	}
	if (!taken.file.unchanged())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_IMAGE_CHANGED));
		return false;
	}
	if (taken.origin == flash_rules::ARCHIVE_OTHER_BOX)
	{
		refuseOtherBoxImage(imageVersion);
		return false;
	}
	if (taken.origin != flash_rules::ARCHIVE_THIS_BOX)
		dprintf(DEBUG_NORMAL, "[flash_manager] local image not eligible for settings restore: %s\n",
			imageVersion.empty() ? "archive has no imageversion"
				: ("archive imageversion does not match profile: " + imageVersion).c_str());

	taken.title = imageVersion.empty() ? baseName(path) : imageVersionForMessage(imageVersion);
	choice = std::move(taken);
	return true;
}

bool CFlashManager::runningSlotKnown() const
{
	return flash_rules::slotOfStartLine(readTextFile("/proc/cmdline"), rootfsPrefix()) == activeSlot;
}

bool CFlashManager::findRunningSlot()
{
	activeSlot = getActivePartition();
	if (activeSlot < 1 || activeSlot > countSlots())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INPUT));
		return false;
	}
	if (!runningSlotKnown())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] the kernel command line does not name slot %d\n", activeSlot);
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_NO_BACKEND));
		return false;
	}
	return true;
}

void CFlashManager::readSlotImages()
{
	/* The flash manager is opened more than once. */
	slotImages.clear();

	const std::string prefix = rootfsPrefix();
	const int slotCount = countSlots();
	std::vector<std::string> arguments;
	for (int slot = 1; slot <= slotCount; ++slot)
	{
		std::string startupPath;
		if (slot == activeSlot || !startupFileForSlot(slot, startupPath))
			continue;
		const flash_rules::SlotPlace place = flash_rules::slotPlace(readTextFile(startupPath.c_str()), prefix, slot);
		if (place.device.empty())
			continue;
		arguments.push_back(to_string(slot));
		arguments.push_back(place.device);
		arguments.push_back(place.directory);
	}
	if (!arguments.empty())
		slotImages = flash_rules::parseSlotReport(readSlotReport(arguments), slotCount);
}

flash_rules::SlotImage CFlashManager::slotImage(int slot) const
{
	flash_rules::SlotImage image;
	if (slot == activeSlot)
	{
		image.title = flash_rules::imageTitle(readTextFile("/etc/image-version"));
		if (!image.title.empty())
			image.state = flash_rules::SlotImage::IMAGE;
	}
	else if (slot >= 1 && (size_t)slot <= slotImages.size())
		image = slotImages[slot - 1];
	return image;
}

/* What lies in a slot, for the menu and the questions. */
std::string CFlashManager::slotTitle(const flash_rules::SlotImage &image)
{
	if (image.state == flash_rules::SlotImage::IMAGE)
		return image.title;
	return g_Locale->getText(image.state == flash_rules::SlotImage::EMPTY
		? LOCALE_FLASHMANAGER_SLOT_EMPTY : LOCALE_FLASHMANAGER_SLOT_UNKNOWN);
}

CFlashManager::Step CFlashManager::overview(ImageChoice *choice, const std::string &fixedImage)
{
	const int kChooseImage = 0;	/* the slots count from 1 */
	const int slotCount = countSlots();
	const std::string hint = choice != NULL ? imageHint() : std::string();
	char text[512];
	snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_RUNNING), activeSlot, slotTitle(slotImage(activeSlot)).c_str());
	const std::string running = text;

	selectedSlot = -1;
	/* A message box before this one may have ended with a standby, which
	 * leaves the screen frozen. */
	if (CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
		return STEP_EXIT_ALL;

	while (true)
	{
		const bool haveImage = choice == NULL || !choice->file.path().empty();
		/* The online flash starts on the running slot, which is the one to
		 * update as a rule. For a file nobody but the user knows the slot,
		 * and slot 1 often holds the rescue image: the cursor stays at the
		 * image until the user moves it. */
		const int slotAtCursor = choice == NULL ? activeSlot : 0;

		int selection = -1;
		CMenuSelectorTarget selector(&selection);
		CMenuWidget menu(choice != NULL ? LOCALE_FLASHMANAGER_HEAD : LOCALE_FLASHMANAGER_ONLINE_HEAD, NEUTRINO_ICON_UPDATE, width);
		menu.addIntroItems(running, LOCALE_FLASHMANAGER_SECTION_IMAGE);

		if (choice != NULL)
		{
			std::string image = choice->title;
			if (!haveImage)
			{
				const int found = (int)findImageFiles().size();
				snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_IMAGES_FOUND), found);
				image = found > 0 ? text : g_Locale->getText(LOCALE_FLASHMANAGER_NO_IMAGE_FOUND);
			}
			CMenuForwarder *item = new CMenuForwarder(LOCALE_FLASHMANAGER_FLASH_IMAGE, true, image.c_str(),
				&selector, to_string(kChooseImage).c_str());
			item->setHint("", hint);
			menu.addItem(item, slotAtCursor == 0);
		}
		else
			menu.addItem(new CMenuForwarder(LOCALE_FLASHMANAGER_ONLINE_NEW_IMAGE, false, fixedImage.c_str()));

		menu.addItem(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_FLASHMANAGER_SECTION_SLOT));
		for (int slot = 1; slot <= slotCount; ++slot)
		{
			const flash_rules::SlotImage image = slotImage(slot);
			const std::string title = slotTitle(image);
			const bool runs = slot == activeSlot;
			const bool update = choice == NULL && runs;
			std::string name = std::string(g_Locale->getText(LOCALE_FLASHMANAGER_SLOT)) + " " + to_string(slot);
			if (update)
			{
				snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_SLOT_UPDATE), slot);
				name = text;
			}
			CMenuForwarder *item = new CMenuForwarder(name, haveImage, title.c_str(), &selector, to_string(slot).c_str(),
				CRCInput::convertDigitToKey(slot));
			item->setMarked(runs);
			item->iconName_Info_right = runs ? NEUTRINO_ICON_MARKER_DIALOG_OK : NULL;
			snprintf(text, sizeof(text), g_Locale->getText(update ? LOCALE_FLASHMANAGER_HINT_SLOT_UPDATE
				: image.state == flash_rules::SlotImage::EMPTY ? LOCALE_FLASHMANAGER_HINT_SLOT_EMPTY
				: LOCALE_FLASHMANAGER_HINT_SLOT), title.c_str());
			item->setHint("", std::string(text));
			menu.addItem(item, slot == slotAtCursor);
		}

		if (menu.exec(NULL, "") == menu_return::RETURN_EXIT_ALL)
			return STEP_EXIT_ALL;
		if (selection < 0)
			return STEP_BACK;
		if (selection != kChooseImage)
		{
			selectedSlot = selection;
			return STEP_ON;
		}

		const Step step = chooseImage(*choice);
		if (step == STEP_EXIT_ALL)
			return step;
	}
}

CFlashManager::Step CFlashManager::askSettings(bool &restoreSettings) const
{
	int answer = CMsgBox::mbrCancel;
	if (!ask(LOCALE_FLASHMANAGER_HEAD, g_Locale->getText(LOCALE_FLASHMANAGER_APPLY_SETTINGS), CMsgBox::mbrYes,
		CMsgBox::mbYes | CMsgBox::mbNo | CMsgBox::mbCancel, answer))
		return STEP_EXIT_ALL;
	restoreSettings = answer == CMsgBox::mbrYes;
	return answer == CMsgBox::mbrYes || answer == CMsgBox::mbrNo ? STEP_ON : STEP_BACK;
}

CFlashManager::Step CFlashManager::confirmWrite(const std::string &image, bool restoreSettings) const
{
	char line[512];
	snprintf(line, sizeof(line), g_Locale->getText(LOCALE_FLASHMANAGER_CONFIRM_WRITE), image.c_str(), selectedSlot);
	std::string text = line;
	text += "\n\n";
	const flash_rules::SlotImage held = slotImage(selectedSlot);
	snprintf(line, sizeof(line), g_Locale->getText(held.state == flash_rules::SlotImage::EMPTY
		? LOCALE_FLASHMANAGER_CONFIRM_SLOT_EMPTY : LOCALE_FLASHMANAGER_CONFIRM_SLOT_HOLDS), selectedSlot, slotTitle(held).c_str());
	text += line;
	text += "\n";
	text += g_Locale->getText(restoreSettings ? LOCALE_FLASHMANAGER_CONFIRM_SETTINGS_YES : LOCALE_FLASHMANAGER_CONFIRM_SETTINGS_NO);
	text += "\n\n";
	text += g_Locale->getText(LOCALE_FLASHMANAGER_CONFIRM_WAIT);
	if (selectedSlot == activeSlot)
	{
		/* A box started once in this slot goes back to the one STARTUP
		 * names, which the flash leaves as it is. */
		const std::string startup = joinPath(bootDir, "STARTUP");
		const int startSlot = flash_rules::slotOfStartLine(readTextFile(startup.c_str()), rootfsPrefix());
		text += "\n";
		if (startSlot > 0 && startSlot != activeSlot)
		{
			snprintf(line, sizeof(line), g_Locale->getText(LOCALE_FLASHMANAGER_CONFIRM_RESTART_SLOT), startSlot);
			text += line;
		}
		else
			text += g_Locale->getText(LOCALE_FLASHMANAGER_CONFIRM_RESTART);
		const std::string mode = boxModeText(startup);
		if (!mode.empty())
			text += "\n" + mode;
	}

	int answer = CMsgBox::mbrNo;
	if (!ask(LOCALE_FLASHMANAGER_HEAD, text, CMsgBox::mbrNo, CMsgBox::mbYes | CMsgBox::mbNo, answer))
		return STEP_EXIT_ALL;
	return answer == CMsgBox::mbrYes ? STEP_ON : STEP_BACK;
}

CFlashManager::Step CFlashManager::readyToWrite(neutrino_locale_t &refusal) const
{
	if (CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
		return STEP_EXIT_ALL;

	/* The timers before the queue: one that starts in between is still in
	 * the list as waiting, or its message is in the queue already. */
	const bool recordingSoon = recordingDue();
	const QueueContent queue = lookIntoQueue();
	if (queue == QUEUE_ORDER)
		return STEP_EXIT_ALL;

	if (queue == QUEUE_RECORDING)
		refusal = LOCALE_FLASHMANAGER_ERROR_RECORDING_SOON;
	else if (!isFlashAllowedNow())
		refusal = LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING;
	else if (recordingSoon)
		refusal = LOCALE_FLASHMANAGER_ERROR_RECORDING_SOON;
	else if (!slotReaderEnded())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] a disk with slots does not answer\n");
		refusal = LOCALE_FLASHMANAGER_ERROR_PREFLIGHT;
	}
	else if (selectedSlot != activeSlot && !startSlotReady(selectedSlot))
		refusal = LOCALE_FLASHMANAGER_ERROR_START_SLOT;
	else
		return STEP_ON;
	return STEP_BACK;
}

void CFlashManager::cleanupBootMount()
{
	if (!bootMountedByManager)
		return;

	const std::string umountCmd = find_executable("umount");
	if (!umountCmd.empty() && my_system(2, umountCmd.c_str(), "/boot") == 0)
		unlink(kBootMountMark);

	bootMountedByManager = false;
	bootDir.clear();
}

int CFlashManager::flashSlot(int slot, const std::string &archivePath, bool allowActiveSlot, bool restoreSettings, bool injectBackupToTarget)
{
	/* A restore of the settings ends with a restart that would come down on
	 * the write: none begins while a slot is written, and with one under way
	 * or waiting for its restart nothing is written. */
	coreapi::backup::MenuRestore turn;
	if (!turn.taken())
		return kFlashRestoreRunning;

	/* A timer can have started a recording since checkPrerequisites()
	 * looked: the questions on the way here handle its message. */
	if (!isFlashAllowedNow())
		return kFlashRecordingRunning;

	const std::string slotArg = to_string(slot);

	/* Neutrino calls only the internal ofgwrite handoff; /usr/bin/flash is
	 * meant for scripts and plugins and is not called here. */
	std::string env;
	if (allowActiveSlot)
		env += "FLASH_ALLOW_ACTIVE_SLOT=1 ";
	/* The settings come from the backup taken before the flash. An image can
	 * be built to flash without one; asked for here, there is a backup, or
	 * the backend stops before it writes. flashActiveSlot() does not ask:
	 * without a backup the backend refuses the running slot by default, and
	 * it makes one there only after it has stopped neutrino, where nobody
	 * would see it fail. */
	if (restoreSettings)
		env += "FLASH_BACKUP_BEFORE_ANY_FLASH=1 ";
	env += "FLASH_RESTORE_SETTINGS=";
	env += restoreSettings ? "1 " : "0 ";
	env += "FLASH_INJECT_BACKUP_TO_TARGET=";
	env += injectBackupToTarget ? "1 " : "0 ";

	std::string cmd = env;
	cmd += shellQuote(ofgwriteHandoff);
	cmd += " --slot ";
	cmd += shellQuote(slotArg);
	cmd += " --archive ";
	cmd += shellQuote(archivePath);
	cmd += " --machine-progress";
	if (allowActiveSlot)
		cmd += " --allow-active-slot";
	cmd += " 2>&1";

	{
		/* The handoff says nothing until it has unpacked the archive. */
		CFlashProgress progress(g_Locale->getText(LOCALE_FLASHMANAGER_PROGRESS_UNPACK));
		CFlashUnpack unpack(archivePath, bytesToUnpack(archivePath));
		FILE *pipe = popen(cmd.c_str(), "r");
		if (pipe)
			return followHandoff(pipe, unpack, progress);
	}

	dprintf(DEBUG_NORMAL, "[flash_manager] popen failed for ofgwrite handoff\n");
	CHintBox hintBox(LOCALE_FLASHMANAGER_HEAD, LOCALE_FLASHMANAGER_STARTING);
	hintBox.paint();
	std::string fallbackCmd = env + shellQuote(ofgwriteHandoff)
		+ " --slot " + shellQuote(slotArg)
		+ " --archive " + shellQuote(archivePath);
	if (allowActiveSlot)
		fallbackCmd += " --allow-active-slot";
	const int rc = my_system(3, "/bin/sh", "-c", fallbackCmd.c_str());
	hintBox.hide();
	return rc;
}

int CFlashManager::flashActiveSlot(int slot, const std::string &archivePath, bool restoreSettings, bool injectBackupToTarget)
{
	/* As in flashSlot(): no restore restarts the box during the handoff,
	 * nor after it: once it is back, ofgwrite goes on writing the running
	 * slot in a unit of its own until the box restarts. */
	coreapi::backup::MenuRestore turn;
	if (!turn.taken())
		return kFlashRestoreRunning;

	// As in flashSlot(); here the restart would end the recording.
	if (!isFlashAllowedNow())
		return kFlashRecordingRunning;

	CFlashProgress progress(g_Locale->getText(LOCALE_FLASHMANAGER_HANDOFF_ACTIVE));
	CFlashUnpack unpack(archivePath, bytesToUnpack(archivePath));
	const std::string slotArg = to_string(slot);
	std::string cmd = "FLASH_ALLOW_ACTIVE_SLOT=1 ";
	cmd += "FLASH_RESTORE_SETTINGS=";
	cmd += restoreSettings ? "1 " : "0 ";
	cmd += "FLASH_INJECT_BACKUP_TO_TARGET=";
	cmd += injectBackupToTarget ? "1 " : "0 ";
	cmd += shellQuote(ofgwriteHandoff);
	cmd += " --slot ";
	cmd += shellQuote(slotArg);
	cmd += " --archive ";
	cmd += shellQuote(archivePath);
	cmd += " --allow-active-slot";

	/* Its output goes where that of neutrino goes and not through a pipe:
	 * it ends neutrino, and ofgwrite can be the same process that would
	 * then write into a pipe nobody reads. */
	std::vector<std::string> command(1, "/bin/sh");
	command.push_back("-c");
	command.push_back(cmd);
	const pid_t handoff = startProgram(command, -1);
	if (handoff < 0)
		return -1;

	int status = 0;
	pid_t ended;
	while ((ended = waitpid(handoff, &status, WNOHANG)) == 0 || (ended < 0 && errno == EINTR))
	{
		showUnpacking(unpack, progress);
		progress.tick();
		usleep(kLookMs * 1000);
	}
	const int rc = ended == handoff && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	if (rc == 0)
		turn.holdUntilRestart();
	return rc;
}

void CFlashManager::refuse(neutrino_locale_t reason) const
{
	/* Only some of the reasons name the slot. */
	char text[512];
	snprintf(text, sizeof(text), g_Locale->getText(reason), selectedSlot);
	DisplayErrorMessage(text);
}

bool CFlashManager::switchStartupAndReboot()
{
	if (selectedSlot <= 0)
		return false;

	/* The question for the restart handles messages as well. ExitRun() asks
	 * about a recording only once STARTUP names the new slot, and a No there
	 * would leave it so for the next start. */
	if (!isFlashAllowedNow())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING));
		return false;
	}

	const std::string startupTarget = joinPath(bootDir, "STARTUP");
	std::string startupNew;
	bool switched = startupFileForSlot(selectedSlot, startupNew);
	if (switched)
	{
		/* The start file may be another one than before the flash. What is
		 * looked at here is what STARTUP gets. */
		const std::string wanted = readTextFile(startupNew.c_str());
		switched = flash_rules::slotOfStartLine(wanted, rootfsPrefix()) == selectedSlot;
		if (switched && startupNew != startupTarget)
		{
			/* A write answered as failed is in place all the same when
			 * only the sync of the directory failed, and the reboot syncs
			 * it. */
			const CBootWritable writable(bootMountedByManager);
			switched = writeTextFile(startupTarget, wanted)
				|| readTextFile(startupTarget.c_str()) == wanted;
		}
	}
	if (!switched)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] could not switch %s to the start file of slot %d\n",
			startupTarget.c_str(), selectedSlot);
		char text[512];
		snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_STARTUP_SWITCH), selectedSlot);
		DisplayErrorMessage(text);
		return false;
	}

	/* The restart ends the process, and nothing after it runs. */
	cleanupBootMount();
	CNeutrinoApp::getInstance()->exec(NULL, "reboot");
	return true;
}

void CFlashManager::showResult(int exitCode)
{
	if (exitCode == 0)
	{
		std::string text = g_Locale->getText(LOCALE_FLASHMANAGER_SUCCESS);
		text += "\n\n";
		std::string startFile;
		const std::string mode = startupFileForSlot(selectedSlot, startFile) ? boxModeText(startFile) : std::string();
		if (!mode.empty())
			text += mode + "\n\n";
		text += g_Locale->getText(LOCALE_FLASHMANAGER_REBOOT_NOW);

		/* No is the default: Yes rewrites STARTUP, which boxes with a
		 * fallback or one-time boot setup do not want by a single OK. */
		if (ShowMsg(LOCALE_FLASHMANAGER_HEAD, text, CMsgBox::mbrNo, CMsgBox::mbYes | CMsgBox::mbNo, NEUTRINO_ICON_UPDATE) == CMsgBox::mbrYes)
			switchStartupAndReboot();
		return;
	}

	DisplayErrorMessage(g_Locale->getText(resultLocale(exitCode)));
}

bool CFlashManager::readImageVersionKeys()
{
	imageVersionKeys.clear();
	updateSourceFromPackage = false;
	/* Without it the package may still name an address. */
	parseKeyValueFile("/etc/image-version", imageVersionKeys);

	/* When the package-owned file names an address, address, manifest name
	 * and service key all come from it and none from /etc/image-version. */
	std::map<std::string, std::string> packageKeys;
	if (parseKeyValueFile(kImageUpdateConfPath, packageKeys)
		&& !mapValue(packageKeys, "image_update_url").empty())
	{
		const std::string manifestFile = mapValue(packageKeys, "image_manifest_file");
		imageVersionKeys["image_update_url"] = mapValue(packageKeys, "image_update_url");
		imageVersionKeys["image_manifest_file"] = manifestFile.empty() ? std::string("manifest.json") : manifestFile;
		imageVersionKeys["image_service_key"] = mapValue(packageKeys, "image_service_key");
		updateSourceFromPackage = true;
	}
	return !imageVersionKeys["image_update_url"].empty();
}

bool CFlashManager::updateAddressAllowed() const
{
	const std::string url = toLowerCopy(mapValue(imageVersionKeys, "image_update_url"));
	if (startsWith(url, "https://"))
		return true;
	const std::string plain = "http://";
	if (!startsWith(url, plain))
		return false;
	/* curl takes the host behind an @, hostFromUrl() the text before it. */
	const std::string server = url.substr(plain.length(), url.find_first_of("/?#", plain.length()) - plain.length());
	return server.find('@') == std::string::npos && isLocalFeedUrl(url);
}

std::string CFlashManager::resolveServiceKey() const
{
	const std::string configuredKey = mapValue(imageVersionKeys, "image_service_key");
	if (!isPlaceholderServiceKey(configuredKey))
		return configuredKey;
#ifdef ONLINE_SERVICE_KEY
	/* The key built into the program goes only to the address the image
	 * names, not to one from the package-owned file. */
	if (!updateSourceFromPackage && ONLINE_SERVICE_KEY[0] != '\0' && !isPlaceholderServiceKey(ONLINE_SERVICE_KEY))
		return std::string(ONLINE_SERVICE_KEY);
#endif
	if (isLocalFeedUrl(mapValue(imageVersionKeys, "image_update_url")))
		return "LOCAL_SERVICE_KEY";
	return "";
}

int CFlashManager::fetchManifest(const std::string &serviceKey, Json::Value &manifest, long &httpCode)
{
	httpCode = 0;
	const std::string updateUrl = imageVersionKeys["image_update_url"];
	const std::string manifestFile = imageVersionKeys.count("image_manifest_file")
		? imageVersionKeys["image_manifest_file"] : std::string("manifest.json");
	if (updateUrl.empty() || manifestFile.empty())
		return ONLINE_MANIFEST_FETCH_FAILED;

	const std::string manifestUrl = joinUrl(updateUrl, manifestFile);

	CHTTPTool http;
	http.setVerifyTls(true);
	if (!serviceKey.empty())
		http.setExtraHeader("X-Tuxbox-Service-Key: " + serviceKey);

	std::string jsonText = http.downloadString(manifestUrl, -1, 5000, 30);
	httpCode = http.getLastHttpCode();
	if (jsonText.empty())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest fetch failed for %s (http %ld%s)\n",
			urlForLog(manifestUrl).c_str(), httpCode, http.lastFailureWasTls() ? ", tls" : "");
		return http.lastFailureWasTls() ? ONLINE_MANIFEST_TLS_FAILED : ONLINE_MANIFEST_FETCH_FAILED;
	}

	std::string errMsg;
	if (!parseJsonFromString(jsonText, &manifest, &errMsg))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest parse error: %s\n", errMsg.c_str());
		return ONLINE_MANIFEST_PARSE_FAILED;
	}
	if (!manifest.isObject())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest is not a JSON object\n");
		return ONLINE_MANIFEST_PARSE_FAILED;
	}
	return ONLINE_MANIFEST_OK;
}

bool CFlashManager::manifestMatchesLocal(const Json::Value &manifest, std::string &mismatchReason) const
{
	const std::string localMachine = imageVersionKeys.count("machine")
		? imageVersionKeys.at("machine") : std::string();
	const std::string localImagedir = imageVersionKeys.count("imagedir")
		? imageVersionKeys.at("imagedir") : std::string();
	const std::string localDistro = imageVersionKeys.count("distro")
		? imageVersionKeys.at("distro") : std::string();

	const std::string machine = jsonString(manifest, "machine");
	const std::string imagedir = jsonString(manifest, "imagedir");
	const std::string distro = jsonString(manifest, "distro");

	if (!localMachine.empty() && machine.empty())
	{
		mismatchReason = "manifest has no machine";
		return false;
	}
	if (!localMachine.empty() && machine != localMachine)
	{
		mismatchReason = "machine " + machine + " != " + localMachine;
		return false;
	}
	if (!localImagedir.empty() && imagedir.empty())
	{
		mismatchReason = "manifest has no imagedir";
		return false;
	}
	if (!localImagedir.empty() && imagedir != localImagedir)
	{
		mismatchReason = "imagedir " + imagedir + " != " + localImagedir;
		return false;
	}
	if (!localDistro.empty() && manifest.isMember("distro") && distro != localDistro)
	{
		mismatchReason = "distro " + distro + " != " + localDistro;
		return false;
	}
	return true;
}

bool CFlashManager::pickPrimaryArchive(const Json::Value &manifest, std::string &name, std::string &sha256Hex,
                                      long long &sizeBytes, bool &missingSha) const
{
	missingSha = false;
	sizeBytes = 0;
	if (!manifest.isMember("files") || !manifest["files"].isArray() || manifest["files"].empty())
		return false;

	const Json::Value &files = manifest["files"];
	const std::string preferredName = imageVersionKeys.count("image_file_name")
		? imageVersionKeys.at("image_file_name") : std::string();

	int primaryIndex = 0;
	if (!preferredName.empty())
	{
		for (Json::ArrayIndex i = 0; i < files.size(); ++i)
		{
			if (jsonString(files[i], "name") == preferredName)
			{
				primaryIndex = (int)i;
				break;
			}
		}
	}

	const Json::Value &entry = files[primaryIndex];
	name = jsonString(entry, "name");
	if (entry.isObject() && entry.isMember("size") && entry["size"].isNumeric() && entry["size"].asDouble() > 0)
	{
		/* A size beyond the signed range counts as the largest one checked. */
		const Json::Value &size = entry["size"];
		sizeBytes = size.isInt64() ? (long long)size.asLargestInt() : kMaxArchiveBytes;
	}
	/* The name goes into a file name under /tmp and into the download URL:
	 * a plain file name of a supported archive type only. */
	if (name.empty() || name.find('/') != std::string::npos || !isSupportedArchive(name))
		return false;
	const std::string sha256 = jsonString(entry, "sha256");
	if (sha256.empty())
	{
		missingSha = true;
		return false;
	}

	sha256Hex = toLowerHex(sha256);
	return sha256Hex.length() == 64
		&& sha256Hex.find_first_not_of("0123456789abcdef") == std::string::npos;
}

int CFlashManager::downloadAndVerify(const std::string &url, const std::string &serviceKey,
                                      const std::string &destPath, const std::string &expectedSha256,
                                      CFlashFile &file, long &httpCode)
{
	httpCode = 0;
	CProgressWindow progress;
	progress.showHeader(false);
	progress.setTitle(LOCALE_FLASHMANAGER_ONLINE_HEAD);
	progress.paint();
	progress.showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_DOWNLOADING));
	progress.showGlobalStatus(0);
	progress.showLocalStatus(0);

	CHTTPTool http;
	http.setStatusViewer(&progress);
	http.setVerifyTls(true);
	if (!serviceKey.empty())
		http.setExtraHeader("X-Tuxbox-Service-Key: " + serviceKey);

	/* No message is handled while the archive loads, so a recording that
	 * begins in the meantime would wait for the end of it. */
	bool recordingSoon = false;
	uint64_t nextLook = time_monotonic_us() + kRecordingLookUs;
	http.setAbortCheck([&recordingSoon, &nextLook]() {
		if (time_monotonic_us() >= nextLook)
		{
			recordingSoon = recordingDue();
			nextLook = time_monotonic_us() + kRecordingLookUs;
		}
		return recordingSoon;
	});

	/* Download occupies 0-90% of the global bar. */
	const bool dlOk = http.downloadFile(url, destPath.c_str(), 90, 10000, 1800);
	httpCode = http.getLastHttpCode();
	if (recordingSoon)
	{
		progress.hide();
		dprintf(DEBUG_NORMAL, "[flash_manager] download ended for a recording\n");
		return ONLINE_DOWNLOAD_RECORDING_SOON;
	}
	if (!dlOk)
	{
		progress.hide();
		dprintf(DEBUG_NORMAL, "[flash_manager] archive download failed for %s (http %ld%s)\n",
			urlForLog(url).c_str(), httpCode, http.lastFailureWasTls() ? ", tls" : "");
		return http.lastFailureWasTls() ? ONLINE_DOWNLOAD_TLS_FAILED : ONLINE_DOWNLOAD_FETCH_FAILED;
	}

	/* What is checked from here on is what gets flashed. */
	if (!file.open(destPath))
	{
		progress.hide();
		dprintf(DEBUG_NORMAL, "[flash_manager] cannot open %s\n", destPath.c_str());
		return ONLINE_DOWNLOAD_FETCH_FAILED;
	}

	/* Verify step: shared with download in the same progress window. */
	progress.showGlobalStatus(90);
	progress.showLocalStatus(0);
	progress.showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_VERIFYING));

	const std::string actual = computeSha256(file.readPath());
	progress.showLocalStatus(100);
	progress.showGlobalStatus(100);
	progress.hide();

	if (actual.empty())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] sha256 computation failed for %s\n", destPath.c_str());
		return ONLINE_DOWNLOAD_HASH_UNAVAILABLE;
	}
	if (actual != toLowerHex(expectedSha256))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] sha256 mismatch: got %s, expected %s\n",
			actual.c_str(), expectedSha256.c_str());
		return ONLINE_DOWNLOAD_HASH_MISMATCH;
	}
	return ONLINE_DOWNLOAD_OK;
}

bool CFlashManager::checkOnlineSpace(long long archiveBytes, bool runningSlot)
{
	/* A manifest without a size leaves nothing to check against. */
	if (archiveBytes <= 0)
		return true;
	if (archiveBytes > kMaxArchiveBytes)
		archiveBytes = kMaxArchiveBytes;
	const long long available = availableBytesIn(kOnlineDownloadDir);
	if (available < 0)
		return true;

	/* The handoff unpacks the archive next to it; the payload is about as
	 * large as the archive, whose members are compressed already. */
	long long needed = 2 * archiveBytes;
	if (runningSlot)
		needed += kRunningSlotReserveBytes;
	if (available >= needed)
		return true;

	const long long mib = 1024 * 1024;
	dprintf(DEBUG_NORMAL, "[flash_manager] not enough space in %s: need %lld, have %lld bytes\n",
		kOnlineDownloadDir, needed, available);
	char text[512];
	snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_ERROR_NO_SPACE),
		(int)((needed + mib - 1) / mib), (int)(available / mib));
	DisplayErrorMessage(text);
	return false;
}

bool CFlashManager::findOnlineImage(OnlineImage &image)
{
	Json::Value manifest;
	long httpCode = 0;
	int manifestStatus;
	{
		CHintBox hintBox(LOCALE_FLASHMANAGER_ONLINE_HEAD, LOCALE_FLASHMANAGER_ONLINE_FETCHING);
		hintBox.paint();
		manifestStatus = fetchManifest(resolveServiceKey(), manifest, httpCode);
		hintBox.hide();
	}
	if (manifestStatus == ONLINE_MANIFEST_FETCH_FAILED && httpCode == 404)
	{
		/* No image has been released for this box so far. */
		DisplayInfoMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_NO_NEW_IMAGE), LOCALE_FLASHMANAGER_ONLINE_HEAD);
		return false;
	}
	if (manifestStatus != ONLINE_MANIFEST_OK)
	{
		neutrino_locale_t errorLocale = onlineHttpErrorLocale(httpCode, LOCALE_FLASHUPDATE_GETINFOFILEERROR);
		if (manifestStatus == ONLINE_MANIFEST_PARSE_FAILED)
			errorLocale = LOCALE_FLASHMANAGER_ONLINE_ERROR_MANIFEST;
		else if (manifestStatus == ONLINE_MANIFEST_TLS_FAILED)
			errorLocale = LOCALE_FLASHMANAGER_ONLINE_ERROR_TLS;
		DisplayErrorMessage(g_Locale->getText(errorLocale));
		return false;
	}

	std::string reason;
	if (!manifestMatchesLocal(manifest, reason))
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] manifest mismatch: %s\n", reason.c_str());
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_ERROR_WRONG_IMAGE));
		return false;
	}

	bool missingSha = false;
	if (!pickPrimaryArchive(manifest, image.archiveName, image.sha256, image.bytes, missingSha))
	{
		DisplayErrorMessage(g_Locale->getText(missingSha
			? LOCALE_FLASHMANAGER_ONLINE_ERROR_MISSING_SHA
			: LOCALE_FLASHMANAGER_ONLINE_ERROR_MANIFEST));
		return false;
	}

	const std::string localVersion = mapValue(imageVersionKeys, "image_version");
	const std::string localBuild = mapValue(imageVersionKeys, "build_date");
	const std::string version = jsonString(manifest, "image_version");
	const std::string build = jsonString(manifest, "build_date");
	const flash_rules::ImageOffer offer = flash_rules::compareImages(localVersion, localBuild, version, build);
	if (offer != flash_rules::OFFER_NEWER)
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] no newer image: '%s' of '%s' runs, '%s' of '%s' is on the server\n",
			localVersion.c_str(), localBuild.c_str(), version.c_str(), build.c_str());
		if (offer == flash_rules::OFFER_INVALID)
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_ERROR_MANIFEST));
		else
			DisplayInfoMessage(g_Locale->getText(offer == flash_rules::OFFER_CURRENT
				? LOCALE_FLASHMANAGER_ONLINE_NO_NEW_IMAGE
				: LOCALE_FLASHMANAGER_ONLINE_VERSION_UNKNOWN), LOCALE_FLASHMANAGER_ONLINE_HEAD);
		return false;
	}

	const std::string distro = jsonString(manifest, "distro");
	image.version = version;
	image.title = imageVersionForMessage((distro.empty() ? distro : distro + " ") + version + " (" + build + ")");
	image.settings = manifestAllowsSettingsRestore(manifest, image.sha256, reason);
	if (!image.settings)
		dprintf(DEBUG_NORMAL, "[flash_manager] online image not eligible for settings restore: %s\n", reason.c_str());
	return true;
}

int CFlashManager::execOnline()
{
	if (!checkPrerequisites() || !findRunningSlot())
		return menu_return::RETURN_REPAINT;

	if (!readImageVersionKeys())
	{
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_NO_URL));
		return menu_return::RETURN_REPAINT;
	}
	const std::string updateUrl = mapValue(imageVersionKeys, "image_update_url");
	if (!updateAddressAllowed())
	{
		dprintf(DEBUG_NORMAL, "[flash_manager] refusing update address without https: %s\n", urlForLog(updateUrl).c_str());
		DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_ERROR_INSECURE_URL));
		return menu_return::RETURN_REPAINT;
	}

	OnlineImage image;
	if (!findOnlineImage(image))
		return menu_return::RETURN_REPAINT;

	readSlotImages();
	while (true)
	{
		Step step = overview(NULL, image.title);
		if (step != STEP_ON)
			return step == STEP_EXIT_ALL ? menu_return::RETURN_EXIT_ALL : menu_return::RETURN_REPAINT;

		if (selectedSlot == activeSlot && !image.settings)
		{
			refuse(LOCALE_FLASHMANAGER_ERROR_INCOMPATIBLE_IMAGE);
			continue;
		}
		if (!checkOnlineSpace(image.bytes, selectedSlot == activeSlot))
			continue;

		/* Everything that can speak against the flash comes before the
		 * download, which takes a while. */
		neutrino_locale_t refusal = NONEXISTANT_LOCALE;
		bool restoreSettings = false;
		step = image.settings ? askSettings(restoreSettings) : STEP_ON;
		if (step == STEP_ON)
			step = confirmWrite(image.title, restoreSettings);
		if (step == STEP_ON)
		{
			step = readyToWrite(refusal);
			if (step == STEP_BACK)
				refuse(refusal);
		}
		if (step == STEP_EXIT_ALL)
			return menu_return::RETURN_EXIT_ALL;
		if (step == STEP_BACK)
			continue;

		CDownload download;
		if (!download.create())
		{
			dprintf(DEBUG_NORMAL, "[flash_manager] no directory for the download: %s\n", strerror(errno));
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_ERROR_DOWNLOAD));
			return menu_return::RETURN_REPAINT;
		}
		const std::string archivePath = download.pathOf(image.archiveName);
		long httpCode = 0;
		const int downloadStatus = downloadAndVerify(joinUrl(updateUrl, image.archiveName), resolveServiceKey(),
			archivePath, image.sha256, download.file, httpCode);
		if (downloadStatus == ONLINE_DOWNLOAD_RECORDING_SOON)
		{
			download.remove();
			refuse(LOCALE_FLASHMANAGER_ERROR_RECORDING_SOON);
			continue;
		}
		if (downloadStatus != ONLINE_DOWNLOAD_OK)
		{
			neutrino_locale_t errorLocale = onlineHttpErrorLocale(httpCode, LOCALE_FLASHMANAGER_ONLINE_ERROR_DOWNLOAD);
			if (downloadStatus == ONLINE_DOWNLOAD_HASH_UNAVAILABLE)
				errorLocale = LOCALE_FLASHMANAGER_ERROR_VERIFY;
			else if (downloadStatus == ONLINE_DOWNLOAD_HASH_MISMATCH)
				errorLocale = LOCALE_FLASHMANAGER_ONLINE_ERROR_SHA_MISMATCH;
			else if (downloadStatus == ONLINE_DOWNLOAD_TLS_FAILED)
				errorLocale = LOCALE_FLASHMANAGER_ONLINE_ERROR_TLS;
			download.remove();
			DisplayErrorMessage(g_Locale->getText(errorLocale));
			return menu_return::RETURN_REPAINT;
		}

		std::string imageVersion;
		flash_rules::ArchiveOrigin origin;
		{
			/* tar archives are scanned sequentially; show feedback while reading */
			CHintBox hintBox(LOCALE_FLASHMANAGER_ONLINE_HEAD, LOCALE_FLASHMANAGER_CHECKING_ARCHIVE);
			hintBox.paint();
			origin = archiveOrigin(archivePath, download.file.readPath(), imageVersion);
			hintBox.hide();
		}
		if (origin == flash_rules::ARCHIVE_OTHER_BOX)
		{
			download.remove();
			refuseOtherBoxImage(imageVersion);
			return menu_return::RETURN_REPAINT;
		}
		if (origin == flash_rules::ARCHIVE_THIS_BOX && flash_rules::namesOtherVersion(imageVersion, image.version))
		{
			dprintf(DEBUG_NORMAL, "[flash_manager] archive holds another image than the one on offer: '%s'\n",
				imageVersionForMessage(imageVersion).c_str());
			download.remove();
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ONLINE_ERROR_MANIFEST));
			return menu_return::RETURN_REPAINT;
		}
		const bool restoreCompatible = image.settings && origin == flash_rules::ARCHIVE_THIS_BOX;
		if (!restoreCompatible && (selectedSlot == activeSlot || restoreSettings))
		{
			/* The last question promised something else. */
			dprintf(DEBUG_NORMAL, "[flash_manager] archive does not say it is for this box: '%s'\n",
				imageVersionForMessage(imageVersion).c_str());
			download.remove();
			refuse(selectedSlot == activeSlot ? LOCALE_FLASHMANAGER_ERROR_INCOMPATIBLE_IMAGE
				: LOCALE_FLASHMANAGER_ONLINE_ERROR_WRONG_IMAGE);
			return menu_return::RETURN_REPAINT;
		}

		/* No message was handled during the download. */
		step = readyToWrite(refusal);
		if (step == STEP_EXIT_ALL)
			return menu_return::RETURN_EXIT_ALL;
		if (step == STEP_ON && !download.file.unchanged())
		{
			refusal = LOCALE_FLASHMANAGER_ERROR_IMAGE_CHANGED;
			step = STEP_BACK;
		}
		if (step == STEP_BACK)
		{
			download.remove();
			refuse(refusal);
			continue;
		}

		int rc;
		if (selectedSlot == activeSlot)
		{
			rc = flashActiveSlot(selectedSlot, archivePath, restoreSettings, restoreCompatible);
			if (rc == 0)
			{
				download.keep();
				return menu_return::RETURN_EXIT_ALL;
			}
		}
		else
			rc = flashSlot(selectedSlot, archivePath, false, restoreSettings, restoreCompatible);

		/* Before the result, which may end in a restart and not come back. */
		download.remove();
		showResult(rc);
		return menu_return::RETURN_REPAINT;
	}
}

int CFlashManager::exec(CMenuTarget *parent, const std::string &actionKey)
{
	if (parent)
		parent->hide();

	selectedSlot = -1;
	activeSlot = -1;
	const BootMountEnd bootMountEnd(*this);

	if (actionKey == "online")
		return execOnline();

	if (!checkPrerequisites() || !findRunningSlot())
		return menu_return::RETURN_REPAINT;

	readSlotImages();
	ImageChoice choice;
	while (true)
	{
		Step step = overview(&choice, "");
		if (step != STEP_ON)
			return step == STEP_EXIT_ALL ? menu_return::RETURN_EXIT_ALL : menu_return::RETURN_REPAINT;

		const std::string &archivePath = choice.file.path();
		if (selectedSlot == activeSlot && archiveInRunningRoot(archivePath))
		{
			dprintf(DEBUG_NORMAL, "[flash_manager] archive on the running root file system: %s\n", archivePath.c_str());
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_ARCHIVE_ON_ROOTFS));
			continue;
		}

		/* An archive without imageversion, or with that of another project,
		 * may go into a free slot, but without the settings of this box. */
		const bool restoreCompatible = choice.origin == flash_rules::ARCHIVE_THIS_BOX;
		if (selectedSlot == activeSlot && !restoreCompatible)
		{
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_INCOMPATIBLE_IMAGE));
			continue;
		}

		/* What the settings are taken from is there in either case, for an
		 * image of this box; the answer decides whether they are used. */
		bool restoreSettings = false;
		const bool injectBackupToTarget = restoreCompatible;
		step = restoreCompatible ? askSettings(restoreSettings) : STEP_ON;
		if (step == STEP_ON)
			step = confirmWrite(choice.title, restoreSettings);
		if (step == STEP_ON)
		{
			neutrino_locale_t refusal = NONEXISTANT_LOCALE;
			step = readyToWrite(refusal);
			if (step == STEP_BACK)
				refuse(refusal);
		}
		if (step == STEP_EXIT_ALL)
			return menu_return::RETURN_EXIT_ALL;
		if (step == STEP_BACK)
			continue;

		/* From here on no message is handled until the flash has begun. */
		if (!choice.file.unchanged())
		{
			dprintf(DEBUG_NORMAL, "[flash_manager] image is gone or was replaced: %s\n", archivePath.c_str());
			choice = ImageChoice();
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_IMAGE_CHANGED));
			continue;
		}
		if (selectedSlot == activeSlot && archiveInRunningRoot(archivePath))
		{
			DisplayErrorMessage(g_Locale->getText(LOCALE_FLASHMANAGER_ERROR_ARCHIVE_ON_ROOTFS));
			continue;
		}

		if (selectedSlot == activeSlot)
		{
			/* Active slot: hand the raw archive to the ofgwrite handoff. The
			 * backend unpacks it and ofgwrite reboots the box, so nothing is
			 * extracted here. */
			const int rc = flashActiveSlot(selectedSlot, archivePath, restoreSettings, injectBackupToTarget);
			if (rc == 0)
				return menu_return::RETURN_EXIT_ALL;

			showResult(rc);
			return menu_return::RETURN_REPAINT;
		}

		showResult(flashSlot(selectedSlot, archivePath, false, restoreSettings, injectBackupToTarget));
		return menu_return::RETURN_REPAINT;
	}
}
