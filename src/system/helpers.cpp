/*
	Neutrino-HD

	License: GPL

	(C) 2012-2013 the neutrino-hd developers
	(C) 2012-2017 Stefan Seyfried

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

#include <iostream>
#include <sstream>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <unistd.h>
#include <pty.h>	/* forkpty*/
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <inttypes.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/vfs.h>    /* or <sys/statfs.h> */
#include <sys/time.h>	/* gettimeofday */
#include <string.h>
#include <fcntl.h>
#include <dirent.h>
#include <stdarg.h>
#include <algorithm>
#include <mntent.h>
#include <fstream>
#include <linux/hdreg.h>
#include <linux/fs.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <strings.h>
#include <time.h>
#include <atomic>
#include "debug.h"

#include <global.h>
#include <neutrinoMessages.h>
#include <plugin.h>
#include <driver/fontrenderer.h>
//#include <driver/framebuffer.h>
#include <system/helpers.h>
#include <system/helpers-json.h>
#include <system/urlforlog.h>
#include <lib/libnet/libnet.h>
#include <gui/update_ext.h>
#include <libmd5sum.h>
#define MD5_DIGEST_LENGTH 16
using namespace std;

#if LIBCURL_VERSION_NUM < 0x071507
#include <curl/types.h>
#endif

#if 0

#include <vector>
#include <fstream>

#define MD5_DIGEST_LENGTH 16
#include <gui/widget/hintbox.h>
#endif

const char *neutrinoMode_to_string(int mode)
{
	const char *modestr;

	switch (mode & (int)NeutrinoModes::mode_mask)
	{
		case NeutrinoModes::mode_unknown:  modestr = "MODE_UNKNOWN";  break;
		case NeutrinoModes::mode_tv:       modestr = "MODE_TV";       break;
		case NeutrinoModes::mode_radio:    modestr = "MODE_RADIO";    break;
		case NeutrinoModes::mode_avinput:  modestr = "MODE_AVINPUT";  break;
		case NeutrinoModes::mode_standby:  modestr = "MODE_STANDBY";  break;
		case NeutrinoModes::mode_audio:    modestr = "MODE_AUDIO";    break;
		case NeutrinoModes::mode_pic:      modestr = "MODE_PIC";      break;
		case NeutrinoModes::mode_ts:       modestr = "MODE_TS";       break;
		case NeutrinoModes::mode_off:      modestr = "MODE_OFF";      break;
		case NeutrinoModes::mode_webtv:    modestr = "MODE_WEBTV";    break;
		case NeutrinoModes::mode_upnp:     modestr = "MODE_UPNP";     break;
		case NeutrinoModes::mode_webradio: modestr = "MODE_WEBRADIO"; break;
		default:  modestr = "UNKNOWN_MODE";  break;
	}

	if (mode & (int)NeutrinoModes::norezap) {
		static thread_local char flagbuf[64];
		snprintf(flagbuf, sizeof(flagbuf), "%s | NO_REZAP", modestr);
		return flagbuf;
	}

	return modestr;
}

int mySleep(int sec)
{
	struct timeval timeout;

	timeout.tv_sec = sec;
	timeout.tv_usec = 0;
	return select(0, 0, 0, 0, &timeout);
}

off_t file_size(const char *filename)
{
	struct stat stat_buf;
	if (::stat(filename, &stat_buf) == 0)
	{
		return stat_buf.st_size;
	}
	else
	{
		return 0;
	}
}

bool file_exists(const char *filename)
{
	struct stat stat_buf;
	if (::stat(filename, &stat_buf) == 0)
	{
		return true;
	}
	else
	{
		return false;
	}
}

/* Beside the file and not under /tmp, because putting the side file in the
   file's place is a rename and a rename only works within one filesystem: the
   configuration directory is its own on the box, so a side file elsewhere
   could never be moved into it. */
std::string CAtomicFileWriter::sideNameFor(const std::string &path)
{
	return path + ".new";
}

/* A file the user keeps as a link stays one: the bytes go to the file the
   link names, the side file is opened beside that one, and the rename puts
   the new content in its place and leaves the link alone. A plain fopen("w")
   always followed such a link; renaming over it replaced the link with a
   file of its own and left the storage it pointed to stale. A chain of up to
   sixteen links is followed to its end, and a link whose file does not exist
   yet leads to where that file would be, as fopen("w") would create it there.
   A link that cannot be followed - a loop or a longer chain, a directory that
   is not there, a target too long to read - or that ends in something other
   than a plain file, such as a device, yields an empty name: nothing is
   written then, and the link stays. */
static std::string throughLink(const std::string &path)
{
	std::string name = path;
	int hops = 0;
	int found;
	struct stat st;
	while ((found = lstat(name.c_str(), &st)) == 0 && S_ISLNK(st.st_mode))
	{
		if (++hops > 16)
			return std::string();
		char buf[PATH_MAX];
		const ssize_t len = readlink(name.c_str(), buf, sizeof(buf) - 1);
		if (len <= 0 || len >= (ssize_t) sizeof(buf) - 1)
			return std::string();
		buf[len] = '\0';
		std::string next(buf);
		const std::string::size_type slash = name.rfind('/');
		if (next[0] != '/' && slash != std::string::npos)
			next = name.substr(0, slash + 1) + next;
		name = next;
	}
	if (hops == 0)
		return path;
	// a device, a FIFO, a socket or a directory is no file to put in place
	if (found == 0 && !S_ISREG(st.st_mode))
		return std::string();

	// The directory resolved and the file name kept: the file may not exist yet.
	const std::string::size_type slash = name.rfind('/');
	const std::string dir = slash == std::string::npos ? std::string(".")
		: slash == 0 ? std::string("/") : name.substr(0, slash);
	const std::string base = slash == std::string::npos ? name : name.substr(slash + 1);
	char *real = realpath(dir.c_str(), NULL);
	if (real == NULL || base.empty())
	{
		free(real);
		return std::string();
	}
	std::string resolved(real);
	free(real);
	if (resolved != "/")
		resolved += "/";
	return resolved + base;
}

CAtomicFileWriter::CAtomicFileWriter(const std::string &path, mode_t file_mode, LinkPolicy links)
	: target(links == FollowLink ? throughLink(path) : path),
	  sidecar(target.empty() ? std::string() : sideNameFor(target)),
	  mode(file_mode), fh(NULL)
{
	if (target.empty())
	{
		fprintf(stderr, "[CAtomicFileWriter] %s: a link that cannot be followed or does not end in a plain file, nothing written\n", path.c_str());
		return;
	}

	/* Opened rather than fopen'd for the two flags a mode string cannot say.
	   O_NOFOLLOW, because the side name sits in the same directory as the file
	   and is derived rather than given: something planted there as a link would
	   otherwise be followed and this would write through it to wherever it
	   pointed, which is the one way a write meant for one directory lands in
	   another. And the create mode, so that the bytes are never readable by
	   anyone else while they are still arriving; what the file ends up carrying
	   is set by the commit, before the file is synced and takes the name. */
	const int fd = open(sidecar.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);
	if (fd < 0)
	{
		perror(sidecar.c_str());
		return;
	}
	/* The create mode counts only for a side file that is created. One that a
	   write cut short by the end of the process left behind is opened again and
	   keeps its mode, which is already the file's own when the cut came between
	   the commit's fchmod and its rename. */
	if (fchmod(fd, S_IRUSR | S_IWUSR) != 0)
	{
		perror(sidecar.c_str());
		close(fd);
		return;
	}
	fh = fdopen(fd, "w");
	if (fh == NULL)
	{
		perror(sidecar.c_str());
		close(fd);
	}
}

CAtomicFileWriter::~CAtomicFileWriter()
{
	if (fh != NULL)
	{
		fclose(fh);
		fh = NULL;
	}
	// Empty from the start when a link could not be followed or did not end
	// in a plain file and nothing was opened, and emptied by commit(), which
	// has put the side file in place or removed it.
	if (!sidecar.empty())
		unlink(sidecar.c_str());
}

/* Syncs the directory a file sits in, so that an entry just made in it - a
   rename into place - survives a power cut. A filesystem that cannot sync a
   directory answers EINVAL, and there is nothing more to wait for there. */
static bool syncDirectoryOf(const std::string &path)
{
	const std::string::size_type slash = path.rfind('/');
	const std::string dir = slash == std::string::npos ? std::string(".")
		: slash == 0 ? std::string("/") : path.substr(0, slash);
	const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
	{
		perror(dir.c_str());
		return false;
	}
	bool ok = true;
	if (fsync(fd) != 0 && errno != EINVAL)
	{
		perror(dir.c_str());
		ok = false;
	}
	close(fd);
	return ok;
}

bool CAtomicFileWriter::commit()
{
	if (fh == NULL)
		return false;

	/* Three questions about the one write, because a write can fail at three
	   removes: what the stream already knows went wrong, what is still in its
	   buffer and has not reached the kernel, and what the close reports, which
	   is where a write the kernel put off surfaces. The order matters: a sync
	   asked before the flush syncs a file the buffered half has not reached. */
	bool ok = (ferror(fh) == 0);
	if (ok && fflush(fh) != 0)
		ok = false;
	// Set on the open file before the sync rather than on the file
	// afterwards, so that the file never exists under the name callers read
	// with a mode nobody asked for, and the mode reaches the storage with the
	// bytes: fsync and not fdatasync, which may leave the mode behind.
	if (ok && fchmod(fileno(fh), mode) != 0)
		ok = false;
	if (ok && fsync(fileno(fh)) != 0)
		ok = false;
	if (fclose(fh) != 0)
		ok = false;
	fh = NULL;

	if (!ok)
	{
		perror(sidecar.c_str());
		unlink(sidecar.c_str());
		sidecar.clear();
		return false;
	}

	if (rename(sidecar.c_str(), target.c_str()) != 0)
	{
		perror(target.c_str());
		unlink(sidecar.c_str());
		sidecar.clear();
		return false;
	}

	sidecar.clear();

	/* The rename is an entry in the directory, which the file's own sync does
	   not reach: until the directory is synced as well, a power cut can bring
	   back the file that was there. Nothing is undone when this fails, the new
	   content being in place, but the save is not answered as one that holds. */
	return syncDirectoryOf(target);
}

bool copyFileAtomic(const std::string &from, const std::string &to)
{
	FILE *in = fopen(from.c_str(), "re");
	if (in == NULL)
	{
		perror(from.c_str());
		return false;
	}

	CAtomicFileWriter out(to);
	bool ok = (out.file() != NULL);
	char buf[4096];
	size_t n;
	while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0)
		ok = (fwrite(buf, 1, n, out.file()) == n);
	if (ferror(in))
	{
		perror(from.c_str());
		ok = false;
	}
	fclose(in);

	return ok && out.commit();
}

void  wakeup_hdd(const char *hdd_dir)
{
#if 0
	bool msg = false;
	CHintBox loadBox(LOCALE_MESSAGEBOX_INFO, g_Locale->getText(LOCALE_HDD_WAKEUP_START));

	if (!g_settings.hdd_wakeup_msg)
		msg = false;
	if (msg)
		loadBox.paint();

	std::string wakeup_sh = find_executable("wakeup.sh");
	if (!wakeup_sh.empty())
		my_system(2, wakeup_sh.c_str(), hdd_dir);

	if (!g_settings.hdd_wakeup)
	{
		printf("[hdd] internal wakeup disabled\n");
		if (msg)
			loadBox.hide();
		return;
	}
#endif
	if (!check_dir(hdd_dir) && hdd_get_standby(hdd_dir))
	{
		std::string wakeup_file = hdd_dir;
		wakeup_file += "/.wakeup";
		int fd = open(wakeup_file.c_str(), O_SYNC | O_WRONLY | O_CREAT | O_TRUNC, S_IWUSR);
		if (fd >= 0)
		{
			unsigned char buf[512];
			memset(buf, 0xFF, sizeof(buf));
			for (int i = 0; i < 20; i++)
			{
				if (write(fd, buf, sizeof(buf)) < 0)
				{
					perror("write to .wakeup");
					break;
				}
			}
			fdatasync(fd);
			close(fd);
		}
		hdd_flush(hdd_dir);
		remove(wakeup_file.c_str());
	}
#if 0
	if (msg)
		loadBox.hide();
#endif
}
//use for script with full path
int my_system(const char *cmd)
{
	if (!file_exists(cmd))
		return -1;

	return my_system(1, cmd);
}

int my_system(int argc, const char *arg, ...)
{
	// Per call, and never shared: the ampersand belongs to the one command that
	// carried it, and a value that outlived the call would detach commands that
	// did not ask.
	// volatile only to keep gcc's -Wclobbered quiet: the flag is live across
	// vfork(), and the child reads it to pick what it execs.
	volatile bool background = false;
	int i = 0, ret, childExit = 0;
#define ARGV_MAX 64
	/* static right now but could be made dynamic if necessary */
	int argv_max = ARGV_MAX;
	const char *argv[ARGV_MAX + 1]; /* ARGV_MAX arguments and the sentinel */
	va_list args;
	argv[0] = arg;
	va_start(args, arg);

	while (++i < argc)
	{
		if (i == argv_max)
		{
			fprintf(stderr, "my_system: too many arguments!\n");
			va_end(args);
			return -1;
		}
		argv[i] = va_arg(args, const char *);

		// The argument has to be the ampersand, not merely carry one: a file
		// name such as "Film & Serie.iso" is a value and not a request to
		// detach, and matching it here would cut the argument list short at
		// that point.
		if (argv[i] != NULL && strcmp(argv[i], "&") == 0)
		{
			background = true;
			printf("%s: start processes as background job\n", __func__);
			argv[i] = NULL;
		}

	}
	argv[i] = NULL; /* sentinel */
	//fprintf(stderr,"%s:", __func__);for(i=0;argv[i];i++)fprintf(stderr," '%s'",argv[i]);fprintf(stderr,"\n");

	pid_t pid;
	int maxfd = getdtablesize();// sysconf(_SC_OPEN_MAX);
	/* A command to run detached is handed to a shell that starts it in the
	   background and ends at once: the call waits for that shell alone, and
	   the command, left without its parent, is collected by init. SIGCHLD
	   stays as it is, so every other child of this process still tells what
	   it exits with. The shell looks the command up by itself, so a name it
	   has as a builtin (echo, kill, test) runs as that builtin. Put together
	   before vfork(): the child only reads it. */
	const char *detach[ARGV_MAX + 5];
	if (background)
	{
		int n = 0;
		detach[n++] = "sh";
		detach[n++] = "-c";
		detach[n++] = "\"$@\" &";
		detach[n++] = "sh";
		for (int k = 0; argv[k] != NULL; k++)
			detach[n++] = argv[k];
		detach[n] = NULL;
	}
	switch (pid = vfork())
	{
		case -1: /* can't vfork */
			perror("vfork");
			ret = -errno;
			break;
		case 0: /* child process */
			ret = 0;
			closeFdsFrom3(maxfd);
			if (setsid() == -1)
				perror("my_system setsid");
			if (background ? execv("/bin/sh", (char *const *)detach)
				       : execvp(argv[0], (char *const *)argv))
			{
				ret = -errno;
				if (errno != ENOENT) /* don't complain if argv[0] only does not exist */
					fprintf(stderr, "ERROR: my_system \"%s\": %m\n", argv[0]);
			}
			_exit(ret); // terminate c h i l d proces s only
		default: /* parent returns to calling process */
			ret = 0;
			/* for a detached command the shell that started it, which ends
			   at once */
			pid_t waited;
			while ((waited = waitpid(pid, &childExit, 0)) == -1 && errno == EINTR)
				;
			/* Without a status nobody knows how the command ended, so it
			   does not count as done. A command ended by a signal has no
			   exit code: report the one a shell gives it, 128 plus the
			   number of the signal. */
			if (waited == -1)
				ret = -errno;
			else if (WIFSIGNALED(childExit))
				ret = (signed char)(128 + WTERMSIG(childExit));
			else if (WEXITSTATUS(childExit) != 0)
				ret = (signed char)WEXITSTATUS(childExit);
			break;
	}
	va_end(args);
	return ret;
}

FILE *my_popen(pid_t &pid, const char *cmdstring, const char *type)
{
	int     pfd[2] = {-1, -1};
	FILE    *fp = NULL;

	/* only allow "r" or "w" */
	if ((type[0] != 'r' && type[0] != 'w') || type[1] != 0)
	{
		errno = EINVAL;     /* required by POSIX */
		return (NULL);
	}

	if (pipe(pfd) < 0)
		return (NULL);  /* errno set by pipe() */

	const int maxfd = getdtablesize();
	if ((pid = vfork()) < 0)
	{
		return (NULL);  /* errno set by vfork() */
	}
	else if (pid == 0)                               /* child */
	{
		if (*type == 'r')
		{
			close(pfd[0]);
			if (pfd[1] != STDOUT_FILENO)
			{
				dup2(pfd[1], STDOUT_FILENO);
				close(pfd[1]);
			}
		}
		else
		{
			close(pfd[1]);
			if (pfd[0] != STDIN_FILENO)
			{
				dup2(pfd[0], STDIN_FILENO);
				close(pfd[0]);
			}
		}
		closeFdsFrom3(maxfd);
		if (setsid() == -1)
			perror("my_popen setsid");
		execl("/bin/sh", "sh", "-c", cmdstring, (char *)0);
		/* Until it execs, the child of vfork() runs in the parent's
		   memory: exit() would run the parent's exit handlers and flush
		   its stdio buffers. 127 is the exit status system() and
		   pclose() report when the shell cannot be run. */
		_exit(127);
	}

	/* parent continues... */
	if (*type == 'r')
	{
		close(pfd[1]);
		if ((fp = fdopen(pfd[0], type)) == NULL)
			return (NULL);
	}
	else
	{
		close(pfd[0]);
		if ((fp = fdopen(pfd[1], type)) == NULL)
			return (NULL);
	}
	return (fp);
}

void closeFdsFrom3(int maxfd)
{
	/* With a high soft limit, a million descriptors in some service and
	   container setups, the loop alone takes over a second. */
#if defined(SYS_close_range)
	if (syscall(SYS_close_range, 3U, ~0U, 0U) == 0)
		return;
#endif
	for (int i = 3; i < maxfd; i++)
		close(i);
}

int run_pty(pid_t &pid, const char *cmdstring)
{
	int master = -1;
	if ((pid = forkpty(&master, NULL, NULL, NULL)) < 0)
		return -1;
	else if (pid == 0)
	{
		closeFdsFrom3(getdtablesize());
		execl("/bin/sh", "sh", "-c", cmdstring, (char *)0);
		/* exit() would write the copy of the stdio buffers this child
		   inherited a second time and run the exit handlers of the
		   program. 127 is the exit status system() and pclose()
		   report when the shell cannot be run. */
		_exit(127);
	}
	return master;
}

/* This function is a replacement which makes sure that a \0 is always added,
   cuz standard strncpy does not terminate the string if the source is exactly
   as long or longer as the specified size. This can raise security issues.
   num should be the real size of char array (do not subtract -1)
*/
void safe_strncpy(char *dest, const char *src, size_t num)
{
	if (!src)
	{
		dest[0] = '\0';
		return;
	}

	uint32_t l, size = strlen(src);
	if (size > num - 1)
		l = num - 1;
	else
		l = size;

	memcpy(dest, src, l);
	dest[l] = '\0';
}

int safe_mkdir(const char *path)
{
	struct statfs s;
	size_t l = strlen(path);
	/* Room for the whole path and its terminator; the parent with the dot
	   and the terminator appended below is never longer. */
	char d[l + 1];
	memcpy(d, path, l + 1);

	// skip trailing slashes
	while (l > 0 && d[l - 1] == '/')
		l--;
	// find last slash
	while (l > 0 && d[l - 1] != '/')
		l--;
	if (!l)
		return -1;
	// append a single dot
	d[l++] = '.';
	d[l] = 0;

	if (statfs(d, &s) || (s.f_type == 0x72b6 /* jffs2 */))
		return -1;
	return mkdir(path, 0755);
}

/* function used to check is this dir writable, i.e. not flash, for record etc */
int check_dir(const char *dir, bool allow_tmp)
{
	/* default to return, if statfs fail */
	int ret = -1;
	struct statfs s;
	if (::statfs(dir, &s) == 0)
	{
		switch ((long unsigned int)s.f_type)
		{
			case 0x858458f6L: 	// ramfs
			case 0x1021994L: 	// tmpfs
				if (allow_tmp)
					ret = 0;//ok
			case 0x72b6L:		// jffs2
				break;
			default:
				ret = 0;	// ok
		}
		if (ret == -1)
			printf("Wrong Filessystem Type: 0x%llx\n", (unsigned long long)s.f_type);
	}
	return ret;
}

bool get_fs_usage(const char *dir, uint64_t &btotal, uint64_t &bused, long *bsize/*=NULL*/)
{
	btotal = bused = 0;
	struct statfs s;

	if (::statfs(dir, &s) == 0 && s.f_blocks)
	{
		btotal = s.f_blocks;
		bused = s.f_blocks - s.f_bfree;
		if (bsize != NULL)
			*bsize = (long) statfs_block_unit(s);
		//printf("fs (%s): total %llu used %llu\n", dir, btotal, bused);
		return true;
	}
	return false;
}

uint64_t statfs_block_unit(const struct statfs &s)
{
	if (s.f_frsize > 0)
		return (uint64_t) s.f_frsize;
	return s.f_bsize > 0 ? (uint64_t) s.f_bsize : 0;
}

std::string find_executable(const char *name)
{
	struct stat s;
	char *tmpPath = getenv("PATH");
	char *p, *n, *path;
	if (tmpPath)
		path = strdupa(tmpPath);
	else
		path = strdupa("/bin:/usr/bin:/usr/local/bin:/sbin:/usr/sbin:/usr/local/sbin");
	if (name[0] == '/')   /* full path given */
	{
		if (!access(name, X_OK) && !stat(name, &s) && S_ISREG(s.st_mode))
			return std::string(name);
		return "";
	}

	p = path;
	while (p)
	{
		n = strchr(p, ':');
		if (n)
			*n++ = '\0';
		if (*p != '\0')
		{
			std::string tmp = std::string(p) + "/" + std::string(name);
			const char *f = tmp.c_str();
			if (!access(f, X_OK) && !stat(f, &s) && S_ISREG(s.st_mode))
				return tmp;
		}
		p = n;
	}
	return "";
}

bool exec_controlscript(std::string script, std::string command)
{
	std::string controlscript = (std::string)CONTROLDIR + "/" + script;
	if (access((std::string)CONTROLDIR_VAR + "/" + script.c_str(), X_OK) == 0)
		controlscript = (std::string)CONTROLDIR_VAR + "/" + script;

	dprintf(DEBUG_DEBUG, "executing %s\n", controlscript.c_str());
	int ret = my_system(2, controlscript.c_str(), command.c_str());
	if (ret)
		dprintf(DEBUG_NORMAL, "Error: [helpers] exec control script [%s %s] failed\n", controlscript.c_str(), command.c_str());

	return ret == 0 ? true : false;
}

bool exec_initscript(std::string script, std::string command, std::string system_command)
{
#if HAVE_GENERIC_HARDWARE
	if (getuid())
		dprintf(DEBUG_NORMAL, "[helpers] [%s - %d] WARNING: current user is not root!\n", __func__, __LINE__);
#endif

	if (system_command.empty())
		system_command = "service";

	std::string sys_command = system_command;
	bool use_systemd = (sys_command == "systemctl");

	if (find_executable(sys_command.c_str()).empty())
	{
		dprintf(DEBUG_NORMAL, "[helpers] [%s - %d] WARNING: %s not found at system!\n", __func__, __LINE__, sys_command.c_str());
		if (use_systemd)
		{
			sys_command = "service";
			use_systemd = false;
			if (find_executable(sys_command.c_str()).empty())
			{
				dprintf(DEBUG_NORMAL, "[helpers] [%s - %d] WARNING: %s not found at system!\n", __func__, __LINE__, sys_command.c_str());
				return false;
			}
		}
		else
		{
			return false;
		}
	}
	std::string cmd = command;
	int ret = 1;

	if (!use_systemd) // default
	{
		dprintf(DEBUG_DEBUG, "executing %s %s %s\n", sys_command.c_str(), script.c_str(), cmd.c_str());
		ret = my_system(3, sys_command.c_str(), script.c_str(), cmd.c_str());
	}
	else // systemctl is in use
	{
		dprintf(DEBUG_DEBUG, "executing %s %s %s\n", sys_command.c_str(), cmd.c_str(), script.c_str());
		ret = my_system(3, sys_command.c_str(), cmd.c_str(), script.c_str());
	}

	if (ret)
	{
		dprintf(DEBUG_NORMAL, "[helpers] Error: executing [ %s(%s, %s, %s) ] failed\n", __func__, script.c_str(), command.c_str(), system_command.c_str());
		return false;
	}
	return true;
}

std::string backtick(std::string command)
{
	char *buf = NULL;
	size_t n = 0;
	pid_t pid;
	FILE *p = my_popen(pid, command.c_str(), "r");
	if (! p)
		return "";
	std::string out = "";
	while (getline(&buf, &n, p) >= 0)
		out.append(std::string(buf));
	free(buf);
	fclose(p);
	waitpid(pid, NULL, 0);
	return out;
}

std::string _getPathName(std::string &path, std::string sep)
{
	size_t pos = path.find_last_of(sep);
	if (pos == std::string::npos)
		return path;
	return path.substr(0, pos);
}

std::string _getBaseName(std::string &path, std::string sep)
{
	size_t pos = path.find_last_of(sep);
	if (pos == std::string::npos)
		return path;
	if (path.length() == pos + 1)
		return "";
	return path.substr(pos + 1);
}

std::string getPathName(std::string &path)
{
	return _getPathName(path, "/");
}

std::string getBaseName(std::string &path)
{
	std::string p = path;
	p = _getPathName(p, "?");
	return _getBaseName(p, "/");
}

std::string getFileName(std::string &file)
{
	return _getPathName(file, ".");
}

// what follows the last dot of a path's last part, nothing without one
static std::string endingOf(const std::string &part)
{
	const std::string::size_type dot = part.find_last_of('.');
	if (dot == std::string::npos)
		return "";
	return part.substr(dot + 1);
}

std::string getFileExt(std::string &file)
{
	// the last part of the path; a '?' ends it, as a file named after an
	// address keeps the address's query in its name, and a '#' is part of it
	const std::string name = file.substr(file.find_last_of('/') + 1);
	return endingOf(name.substr(0, name.find('?')));
}

std::string getUrlExt(const std::string &url)
{
	// the path ends at the first '?' or '#' and starts at the first '/'
	// behind the host, which follows the scheme's "://" where there is one
	const std::string address = url.substr(0, url.find_first_of("?#"));
	const std::string::size_type scheme = address.find("://");
	if (address.find('/', scheme == std::string::npos ? 0 : scheme + 3) == std::string::npos)
		return "";
	return endingOf(address.substr(address.find_last_of('/') + 1));
}

std::string getBackupSuffix()
{
	std::string hostName = "";
	netGetHostname(hostName);

	return hostName + getNowTimeStr("_%Y%m%d_%H%M");
}

std::string getNowTimeStr(const char *format)
{
	char tmpStr[256];
	struct timeval tv;
	struct tm t;
	gettimeofday(&tv, NULL);
	strftime(tmpStr, sizeof(tmpStr), format, localtime_r(&tv.tv_sec, &t));
	return (std::string)tmpStr;
}

std::string trim(std::string &str, const std::string &trimChars /*= " \n\r\t"*/)
{
	std::string result = str.erase(str.find_last_not_of(trimChars) + 1);
	return result.erase(0, result.find_first_not_of(trimChars));
}

std::string ltrim(std::string &str, const std::string &trimChars)
{
	str.erase(0, str.find_first_not_of(trimChars));
	return str;
}

std::string rtrim(std::string &str, const std::string &trimChars)
{
	str.erase(str.find_last_not_of(trimChars) + 1);
	return str;
}

std::string shellWord(const std::string &v)
{
	std::string out = "'";
	for (size_t i = 0; i < v.size(); ++i)
	{
		if (v[i] == '\'')
			out += "'\\''";
		else
			out += v[i];
	}
	return out + "'";
}

std::string typedFileName(const std::string &typed, const std::string &suffix)
{
	/* A '/' would put the file outside the folder the name is typed for,
	 * a control character makes the name unreadable in a file list. */
	std::string clean;
	for (size_t i = 0; i < typed.size(); i++) {
		const char c = typed[i];
		if (c == '/' || (unsigned char)c < 0x20)
			continue;
		clean += c;
	}

	const size_t first = clean.find_first_not_of(' ');
	const size_t last = clean.find_last_not_of(' ');
	if (first == std::string::npos)
		clean.clear();
	else
		clean = clean.substr(first, last - first + 1);

	/* The caller appends its suffix itself: a typed one would come twice,
	 * <name>.m3u.m3u. */
	if (!suffix.empty() && clean.size() >= suffix.size() &&
	    clean.compare(clean.size() - suffix.size(), suffix.size(), suffix) == 0)
		clean.erase(clean.size() - suffix.size());

	/* A name of nothing but dots would name the folder itself, its parent
	 * or a hidden file, and reads as punctuation in a list. Treat it like
	 * an empty name. */
	if (clean.find_first_not_of('.') == std::string::npos)
		clean.clear();

	return clean;
}

bool screenshotNameOk(const std::string &name)
{
	if (name.empty() || name.find('/') != std::string::npos)
		return false;
	/* /tmp/neutrino-* are the pictures the box takes itself and hands on
	   while they are written and sent (coreapi/osd.cpp), and
	   /tmp/lcd4linux.png is the one LCD4Linux draws, which they copy. A
	   capture under such a name would write into a picture those answers
	   read or send. */
	if (name.compare(0, 9, "neutrino-") == 0 || name == "lcd4linux")
		return false;
	for (size_t i = 0; i < name.size(); i++)
		if ((unsigned char) name[i] < 0x20 || name[i] == 0x7f)
			return false;
	return true;
}

std::string pluginCfgName(const std::string &file)
{
	static const std::string ending(".cfg");
	if (file.size() <= ending.size()
	    || file.compare(file.size() - ending.size(), ending.size(), ending) != 0)
		return std::string();
	return file.substr(0, file.size() - ending.size());
}

std::string withoutByteOrderMark(const std::string &line)
{
	static const std::string mark("\xef\xbb\xbf");
	if (line.compare(0, mark.size(), mark) != 0)
		return line;
	return line.substr(mark.size());
}

uint32_t pluginPlace(const int number)
{
	if (number < 0 || number > 31)
		return 0;
	return (uint32_t)1 << number;
}

uint32_t pluginPlaces(const std::string &value)
{
	uint32_t places = 0;
	std::istringstream entries(value);
	std::string entry;
	while (std::getline(entries, entry, ','))
	{
		char *end;
		const long number = strtol(entry.c_str(), &end, 10);
		if (end == entry.c_str()) // no digit, which strtol() answers with 0 as well
			continue;
		switch (number)
		{
			case PLUGIN_INTEGRATION_DISABLED:
			case PLUGIN_INTEGRATION_MAIN:
			case PLUGIN_INTEGRATION_MULTIMEDIA:
			case PLUGIN_INTEGRATION_SETTING:
			case PLUGIN_INTEGRATION_SERVICE:
			case PLUGIN_INTEGRATION_INFORMATION:
			case PLUGIN_INTEGRATION_SOFTWARE_MANAGE:
			case PLUGIN_INTEGRATION_POWER:
			case PLUGIN_INTEGRATION_NETWORK:
			case PLUGIN_INTEGRATION_SCAN:
			case PLUGIN_INTEGRATION_DRIVES:
			case PLUGIN_INTEGRATION_OSD:
			case PLUGIN_INTEGRATION_DISPLAY:
				places |= pluginPlace(number);
				break;
			default:
				break;
		}
	}
	return places ? places : pluginPlace(PLUGIN_INTEGRATION_DISABLED);
}

std::string cutString(const std::string str, int msgFont, const int width)
{
	return cutString(str, g_Font[msgFont], width);
}

std::string cutString(const std::string &str, Font *font, const int width)
{
	std::string ret = str;
	ret = trim(ret);
	int sw = font->getRenderWidth(ret);
	if (sw <= width)
		return ret;
	else
	{
		std::string z = "...";
		int zw = font->getRenderWidth(z);
		if (width <= 2 * zw)
			return ret;
		do
		{
			// all bytes of the last character: the font stops at a part of one
			size_t end = ret.length() - 1;
			while (end > 0 && ((unsigned char) ret[end] & 0xc0) == 0x80)
				end--;
			ret.resize(end);
			sw = font->getRenderWidth(ret);
		}
		while (sw + zw > width);
		ret = trim(ret) + z;
	}
	return ret;
}

std::string strftime(const char *format, const struct tm *tm)
{
	char buf[4096];
	*buf = 0;
	strftime(buf, sizeof(buf), format, tm);
	return std::string(buf);
}

std::string strftime(const char *format, time_t when, bool gm)
{
	struct tm *t = gm ? gmtime(&when) : localtime(&when);
	return strftime(format, t);
}

time_t toEpoch(std::string &date)
{
	struct tm t;
	memset(&t, 0, sizeof(t));
	char *p = strptime(date.c_str(), "%Y-%m-%d", &t);
	if (p)
		return mktime(&t);

	return 0;

}

/**
 * Replaces all occurrences of a substring with another string in a given text,
 * starting from a specified position.
 *
 * @param search The substring to search for.
 * @param replace The string to replace the occurrences of `search` with.
 * @param text The text to perform the replacement on.
 * @param start_pos The position to start searching for `search` in `text`.
 *            Default value is 0.
 *
 * @return The modified text after all replacements have been made.
 */
std::string &str_replace(const std::string &search, const std::string &replace, std::string &text, size_t start_pos)
{
	if (search.empty() || text.empty())
		return text;

	size_t searchLen = search.length();
	size_t startPos = text.find(search, start_pos);

	while (startPos != std::string::npos)
	{
		text.replace(startPos, searchLen, replace);
		startPos = text.find(search, startPos + replace.length());
	}
	return text;
}

std::string &htmlEntityDecode(std::string &text)
{
	// every entity below starts with '&'
	if (text.find('&') == std::string::npos)
		return text;

	struct decode_table
	{
		const char *code;
		const char *htmlCode;
	};
	decode_table dt[] =
	{
		{"\n", "&#x0a;"},
		{"\n", "&#x0d;"},
		{" ",  "&nbsp;"},
		{"&",  "&amp;"},
		{"<",  "&lt;"},
		{">",  "&gt;"},
		{"\"", "&quot;"},
		{"'",  "&apos;"},
		{"€",  "&euro;"},
		{"–",  "&#8211;"},
		{"“",  "&#8220;"},
		{"”",  "&#8221;"},
		{"„",  "&#8222;"},
		{"•",  "&#8226;"},
		{"…",  "&#8230;"},
		{"'",  "&#39;"},
		{NULL,  NULL}
	};
	for (int i = 0; dt[i].code != NULL; i++)
		text = str_replace(dt[i].htmlCode, dt[i].code, text);

	return text;
}

CFileHelpers::CFileHelpers()
{
	FileBufMaxSize	= 0xFFFF;
	ConsoleQuiet	= false;
	clearDebugInfo();
}

CFileHelpers::~CFileHelpers()
{
}

CFileHelpers *CFileHelpers::getInstance()
{
	static CFileHelpers *FileHelpers = NULL;
	if (!FileHelpers)
		FileHelpers = new CFileHelpers();
	return FileHelpers;
}

void CFileHelpers::clearDebugInfo()
{
	DebugInfo.msg.clear();
	DebugInfo.file.clear();
	DebugInfo.func.clear();
	DebugInfo.line = 0;
}

void CFileHelpers::setDebugInfo(const char *msg, const char *file, const char *func, int line)
{
	DebugInfo.msg  = msg;
	DebugInfo.file = file;
	DebugInfo.func = func;
	DebugInfo.line = line;
}

void CFileHelpers::readDebugInfo(helpersDebugInfo *di)
{
	di->msg  = DebugInfo.msg;
	di->file = DebugInfo.file;
	di->func = DebugInfo.func;
	di->line = DebugInfo.line;
}

void CFileHelpers::printDebugInfo()
{
	if (!ConsoleQuiet)
		printf(">>>> [%s:%d] %s\n", DebugInfo.func.c_str(), DebugInfo.line, DebugInfo.msg.c_str());
}

static bool isDirectory(const std::string &path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

/* Whether path lies in the directory dir or is the same, for a path that need
 * not be there yet. */
static bool isWithin(std::string path, const std::string &dir)
{
	char buf[PATH_MAX];
	if (realpath(dir.c_str(), buf) == NULL)
		return false;
	// All there is lies in the root directory.
	if (strcmp(buf, "/") == 0)
		return true;
	const std::string outer = std::string(buf) + "/";
	while (realpath(path.c_str(), buf) == NULL)
	{
		const size_t pos = path.find_last_of("/");
		if (pos == std::string::npos || pos == 0)
			return false;
		path.erase(pos);
	}
	return (std::string(buf) + "/").compare(0, outer.length(), outer) == 0;
}

/* Copies the link from as a link, also over a file or a link to. What stands
 * there goes only once the new link is made beside it: a FAT storage knows no
 * links, a full one has no room for it. */
static bool copyLink(const std::string &from, const std::string &to)
{
	char target[PATH_MAX];
	const ssize_t len = readlink(from.c_str(), target, sizeof(target) - 1);
	if (len == -1)
		return false;
	target[len] = '\0';
	if (symlink(target, to.c_str()) == 0)
		return true;
	for (int i = 0; errno == EEXIST && i < 100; i++)
	{
		const std::string made = to.substr(0, to.find_last_of("/") + 1) + ".link" + to_string(i);
		if (symlink(target, made.c_str()) != 0)
			continue;
		if (rename(made.c_str(), to.c_str()) == 0)
			return true;
		const int err = errno;
		unlink(made.c_str());
		errno = err;
		return false;
	}
	return false;
}

bool CFileHelpers::fail(const std::string &what, const char *func, int line)
{
	setDebugInfo(what.c_str(), __path_file__, func, line);
	printDebugInfo();
	return false;
}

bool CFileHelpers::cp(const char *Src, const char *Dst, const char *Flags/*=""*/)
{
	clearDebugInfo();
	if ((Src == NULL) || (Dst == NULL))
		return fail("One or more parameters are NULL", __func__, __LINE__);

	std::string src = Src;
	src = trim(src);
	if (src.find_first_of("/") != 0)
		src = "./" + src;
	while (src.length() > 1 && src[src.length() - 1] == '/')
		src.erase(src.length() - 1);

	std::string dst = Dst;
	dst = trim(dst);
	if (dst.find_first_of("/") != 0)
		dst = "./" + dst;
	size_t pos = dst.find_last_of("/");
	if (pos == dst.length() - 1)
		dst = dst.substr(0, pos);

	bool recursive      = ((strchr(Flags, 'r') != NULL) || (strchr(Flags, 'a') != NULL));
	bool no_dereference = ((strchr(Flags, 'd') != NULL) || (strchr(Flags, 'a') != NULL));

	if (src.find("*") != std::string::npos)
		return fail("Wildcard feature not yet realized.", __func__, __LINE__);
	struct stat own;
	const bool asLink = no_dereference && lstat(src.c_str(), &own) == 0 && S_ISLNK(own.st_mode);
	struct stat info;
	if (stat(src.c_str(), &info) != 0)
	{
		// As a link, one that leads nowhere is copied as well.
		if (!asLink)
			return fail("Source file not exist", __func__, __LINE__);
		info = own;
	}
	if (!asLink && S_ISDIR(info.st_mode))
	{
		if (!recursive)
			return fail("'recursive flag' must be set to copy dir.", __func__, __LINE__);
		if (isWithin(dst, src))
			return fail("cannot copy " + src + " into itself", __func__, __LINE__);
		// The directory a link leads to, not one more link to it.
		char real[PATH_MAX];
		if (realpath(src.c_str(), real) == NULL)
			return fail("copy " + src + ": " + strerror(errno), __func__, __LINE__);
		return copyDir(real, dst.c_str());
	}
	if (!asLink && !S_ISREG(info.st_mode))
		return fail("Currently unsupported st_mode.", __func__, __LINE__);

	// Into a directory under the name of the source.
	if (isDirectory(dst))
		dst += src.substr(src.find_last_of("/"));

	// The copy takes the place of what stands under the new name.
	struct stat there;
	if (lstat(dst.c_str(), &there) == 0 && ((there.st_dev == info.st_dev && there.st_ino == info.st_ino)
			|| (asLink && there.st_dev == own.st_dev && there.st_ino == own.st_ino)))
		return fail(src + " and " + dst + " are the same file", __func__, __LINE__);

	if (asLink ? !copyLink(src, dst) : !copyFile(src.c_str(), dst.c_str(), info.st_mode & 0x0FFF))
		return fail("copy " + src + " to " + dst + ": " + strerror(errno), __func__, __LINE__);
	return true;
}

// returns:	 true - Dst holds what Src holds.
//		 false - errno is set
bool CFileHelpers::copyFile(const char *Src, const char *Dst, mode_t forceMode/*=0*/)
{
	/*
	set mode for Dst
	----------------
	when forceMode==0 (default) then
	    when Dst exists
	        mode = mode from Dst
	    else
	        mode = mode from Src
	else
	    mode = forceMode
	*/
	mode_t mode = forceMode & 0x0FFF;
	if (mode == 0)
	{
		struct stat FileInfo;
		const char *f = Dst;
		if (!file_exists(Dst))
			f = Src;
		if (lstat(f, &FileInfo) == -1)
			return false;
		mode = FileInfo.st_mode & 0x0FFF;
	}

	int in = open(Src, O_RDONLY);
	if (in < 0)
		return false;
	// Also a link that leads nowhere: the file would be made where it points.
	// A link that stays, as in a directory that is read-only, is not followed.
	const int kept = unlink(Dst) == 0 ? 0 : errno;
	int out = open(Dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
	int err = out < 0 ? errno : 0;
	if (err == ELOOP && kept != 0)
		err = kept;

	// Up to the end, not up to the size: a file in /proc tells none.
	std::vector<char> buf(FileBufMaxSize);
	while (err == 0)
	{
		const ssize_t got = read(in, &buf[0], buf.size());
		if (got == 0)
			break;
		if (got < 0 && errno != EINTR)
			err = errno;
		for (ssize_t done = 0; err == 0 && done < got;)
		{
			const ssize_t put = write(out, &buf[done], got - done);
			if (put > 0)
				done += put;
			else if (put == 0)
				err = ENOSPC;
			else if (errno != EINTR)
				err = errno;
		}
	}
	close(in);
	// A network storage may tell only now that it has no room.
	if (out >= 0 && close(out) != 0 && err == 0)
		err = errno;
	errno = err;
	return err == 0;
}

// returns:	 true - all of Src is in Dst.
//		 false - something is missing there, the rest was copied
bool CFileHelpers::copyDir(const char *Src, const char *Dst, bool backupMode)
{
	struct stat FileInfo;
	if (lstat(Src, &FileInfo) == -1)
		return fail(std::string("copy ") + Src + ": " + strerror(errno), __func__, __LINE__);
	if (S_ISLNK(FileInfo.st_mode))
		return copyLink(Src, Dst) || fail(std::string("copy ") + Src + " to " + Dst + ": " + strerror(errno), __func__, __LINE__);

	DIR *Directory = opendir(Src);
	if (Directory == NULL)
		return fail(std::string("copy ") + Src + ": " + strerror(errno), __func__, __LINE__);
	if (!createDir(Dst, FileInfo.st_mode & 0x0FFF))
	{
		fail(std::string("creating directory ") + Dst + ": " + strerror(errno), __func__, __LINE__);
		closedir(Directory);
		return false;
	}

	bool ok = true;
	while (true)
	{
		// The end and an error look the same but for errno.
		errno = 0;
		const struct dirent *CurrentFile = readdir(Directory);
		if (CurrentFile == NULL)
		{
			if (errno != 0)
				ok = fail(std::string("reading ") + Src + ": " + strerror(errno), __func__, __LINE__);
			break;
		}
		// ignore '.' and '..'
		if (!strcmp(CurrentFile->d_name, ".") || !strcmp(CurrentFile->d_name, ".."))
			continue;
		const std::string srcPath = std::string(Src) + "/" + CurrentFile->d_name;
		const std::string dstPath = std::string(Dst) + "/" + CurrentFile->d_name;
		const bool known = lstat(srcPath.c_str(), &FileInfo) == 0;
		if (known && S_ISDIR(FileInfo.st_mode))
		{
			// names what went wrong itself
			ok = copyDir(srcPath.c_str(), dstPath.c_str()) && ok;
			continue;
		}
		bool copied = false;
		if (known && S_ISLNK(FileInfo.st_mode))
			copied = copyLink(srcPath, dstPath);
		else if (known && S_ISREG(FileInfo.st_mode))
		{
			std::string save = "";
			(void)backupMode; /* squelch unused parameter warning */
#if ENABLE_EXTUPDATE
			if (backupMode && (CExtUpdate::getInstance()->isBlacklistEntry(srcPath)))
				save = ".save";
#endif
			copied = copyFile(srcPath.c_str(), (dstPath + save).c_str()); /* mode is set by copyFile */
		}
		else if (known)
			errno = EOPNOTSUPP;
		if (!copied)
			ok = fail("copy " + srcPath + " to " + dstPath + ": " + strerror(errno), __func__, __LINE__);
	}
	closedir(Directory);
	return ok;
}

// returns:	 true - success.
//		 false - errno is set
bool CFileHelpers::createDir(string &Dir, mode_t mode)
{
	CFileHelpers *fh = CFileHelpers::getInstance();
	fh->clearDebugInfo();
	for (string::iterator iter = Dir.begin() ; iter != Dir.end();)
	{
		string::iterator newIter = find(iter, Dir.end(), '/');
		string newPath = string(Dir.begin(), newIter);
		const int err = newPath.empty() || isDirectory(newPath) || mkdir(newPath.c_str(), mode) == 0 ? 0 : errno;
		// Somebody else may have made it in between.
		if (err != 0 && !isDirectory(newPath))
		{
			// We can assume that if an error
			// occured, following will fail too,
			// so end here.
			const std::string what = "creating directory " + newPath + ": " + strerror(err);
			if (!fh->getConsoleQuiet())
				dprintf(DEBUG_NORMAL, "[CFileHelpers %s] %s\n", __func__, what.c_str());
			fh->setDebugInfo(what.c_str(), __path_file__, __func__, __LINE__);
			errno = err;
			return false;
		}
		iter = newIter;
		if (newIter != Dir.end())
			++ iter;
	}

	return true;
}

/* Removes a directory with all that is in it, a link in it as the link it is.
 * What cannot be removed does not keep the rest from going; failed names the
 * first of it, with the reason. */
static bool removeTree(const std::string &path, std::string &failed)
{
	bool ok = true;
	DIR *dir = opendir(path.c_str());
	struct dirent *entry;
	while (dir != NULL && (entry = readdir(dir)) != NULL)
	{
		if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
			continue;
		const std::string sub = path + "/" + entry->d_name;
		// Not every file system tells the type here.
		struct stat st;
		bool isDir = entry->d_type == DT_DIR;
		if (entry->d_type == DT_UNKNOWN)
			isDir = lstat(sub.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
		if (isDir)
			ok = removeTree(sub, failed) && ok;
		else if (unlink(sub.c_str()) != 0 && errno != ENOENT)
		{
			if (failed.empty())
				failed = sub + ": " + strerror(errno);
			ok = false;
		}
	}
	if (dir != NULL)
		closedir(dir);
	if (rmdir(path.c_str()) == 0 || errno == ENOENT)
		return ok;
	if (failed.empty())
		failed = path + ": " + strerror(errno);
	return false;
}

// returns: true  - Dir is gone, or was not there. Of a link only the link
//                  goes, what it points to stays.
//          false - something of it is still there
bool CFileHelpers::removeDir(const char *Dir)
{
	CFileHelpers *fh = CFileHelpers::getInstance();
	fh->clearDebugInfo();

	// With a slash behind it a link names what it points to.
	std::string path = Dir;
	while (path.length() > 1 && path[path.length() - 1] == '/')
		path.erase(path.length() - 1);

	std::string failed;
	struct stat st;
	int res = lstat(path.c_str(), &st);
	if (res != 0 && errno == ENOENT)
		return true;
	if (res == 0 && S_ISDIR(st.st_mode))
	{
		if (removeTree(path, failed))
			return true;
	}
	else
	{
		if (res == 0 && S_ISLNK(st.st_mode))
		{
			if (unlink(path.c_str()) == 0)
				return true;
		}
		else if (res == 0)
			errno = ENOTDIR;
		failed = path + ": " + strerror(errno);
	}

	if (!fh->getConsoleQuiet())
		dprintf(DEBUG_NORMAL, "[CFileHelpers %s] remove directory %s\n", __func__, failed.c_str());
	fh->setDebugInfo(("remove directory " + failed).c_str(), __path_file__, __func__, __LINE__);
	return false;
}

u_int64_t CFileHelpers::getDirSize(const char *dirname)
{
	DIR *dir;
	char fullDirName[500];
	struct dirent *dirPnt;
	struct stat cur_file;
	uint64_t total_size = 0;

	//open current dir
	sprintf(fullDirName, "%s/", dirname);
	if ((dir = opendir(fullDirName)) == NULL)
	{
		fprintf(stderr, "Couldn't open %s\n", fullDirName);
		return 0;
	}

	//go through the directory
	while ((dirPnt = readdir(dir)) != NULL)
	{
		if (strcmp((*dirPnt).d_name, "..") == 0 || strcmp((*dirPnt).d_name, ".") == 0)
			continue;

		//create current filepath
		sprintf(fullDirName, "%s/%s", dirname, (*dirPnt).d_name);
		if (stat(fullDirName, &cur_file) == -1)
			continue;

		if (cur_file.st_mode & S_IFREG) //file...
			total_size += cur_file.st_size;
		else if (cur_file.st_mode & S_IFDIR) //dir...
			total_size += getDirSize(fullDirName);
	}
	closedir(dir);

	return total_size;
}

static int hdd_open_dev(const char *fname)
{
	FILE *fp;
	struct mntent *mnt;
	dev_t dev;
	struct stat st;
	int fd = -1;

	if (stat(fname, &st) != 0)
	{
		perror(fname);
		return fd;
	}

	dev = st.st_dev;
	fp = setmntent("/proc/mounts", "r");
	if (fp == NULL)
	{
		perror("setmntent");
		return fd;
	}

	while ((mnt = getmntent(fp)) != NULL)
	{
		if (stat(mnt->mnt_fsname, &st) != 0)
			continue;
		if (S_ISBLK(st.st_mode) && st.st_rdev == dev)
		{
			printf("[hdd] file [%s] -> dev [%s]\n", fname, mnt->mnt_fsname);
			fd = open(mnt->mnt_fsname, O_RDONLY | O_NONBLOCK);
			if (fd < 0)
				perror(mnt->mnt_fsname);
			break;
		}
	}
	endmntent(fp);
	return fd;
}

bool hdd_get_standby(const char *fname)
{
	bool standby = false;

	int fd = hdd_open_dev(fname);
	if (fd >= 0)
	{
		unsigned char args[4] = {WIN_CHECKPOWERMODE1, 0, 0, 0};
		int ret = ioctl(fd, HDIO_DRIVE_CMD, args);
		if (ret)
		{
			args[0] = WIN_CHECKPOWERMODE2;
			ret = ioctl(fd, HDIO_DRIVE_CMD, args);
		}
		if ((ret == 0) && (args[2] != 0xFF))
			standby = true;

		printf("[hdd] %s\n", standby ? "standby" : "active");
		close(fd);
	}
	return standby;
}

void hdd_flush(const char *fname)
{
	int fd = hdd_open_dev(fname);
	if (fd >= 0)
	{
		printf("[hdd] flush buffers...\n");
		fsync(fd);
		if (ioctl(fd, BLKFLSBUF, NULL))
			perror("BLKFLSBUF");
		else
			ioctl(fd, HDIO_DRIVE_CMD, NULL);
		close(fd);
	}
}

/* split string like PARAM1=value1 PARAM2=value2 into map */
bool split_config_string(const std::string &str, std::map<std::string, std::string> &smap)
{
	smap.clear();
	std::string::size_type start = 0;
	std::string::size_type end = 0;
	while ((end = str.find(" ", start)) != std::string::npos)
	{
		std::string param = str.substr(start, end - start);
		std::string::size_type i = param.find("=");
		if (i != std::string::npos)
		{
			smap[param.substr(0, i).c_str()] = param.substr(i + 1).c_str();
		}
		start = end + 1;
	}
	return !smap.empty();
}

#if 0
/* align for hw blit */
uint32_t GetWidth4FB_HW_ACC(const uint32_t _x, const uint32_t _w, const bool max)
{
	uint32_t ret = _w;
	static uint32_t xRes = 0;
	if (xRes == 0)
		xRes = CFrameBuffer::getInstance()->getScreenWidth(true);
	if ((_x + ret) >= xRes)
		ret = xRes - _x - 1;
	if (ret % 4 == 0)
		return ret;

	int add = (max) ? 3 : 0;
	ret = ((ret + add) / 4) * 4;
	if ((_x + ret) >= xRes)
		ret -= 4;

	return ret;
}
#endif

std::vector<std::string> split(const std::string &s, char delim)
{
	std::vector<std::string> vec;
	std::stringstream ss(s);
	std::string item;
	while (std::getline(ss, item, delim))
		vec.push_back(item);
	return vec;
}

#if __cplusplus < 201103L
std::string to_string(int i)
{
	std::stringstream s;
	s << i;
	return s.str();
}

std::string to_string(unsigned int i)
{
	std::stringstream s;
	s << i;
	return s.str();
}

std::string to_string(long i)
{
	std::stringstream s;
	s << i;
	return s.str();
}

std::string to_string(unsigned long i)
{
	std::stringstream s;
	s << i;
	return s.str();
}

std::string to_string(long long i)
{
	std::stringstream s;
	s << i;
	return s.str();
}

std::string to_string(unsigned long long i)
{
	std::stringstream s;
	s << i;
	return s.str();
}

std::string to_string(char i)
{
	std::stringstream s;
	s << i;
	return s.str();
}
#endif

/**
 * C++ version 0.4 std::string style "itoa":
 * Contributions from Stuart Lowe, Ray-Yuan Sheu,

 * Rodrigo de Salvo Braz, Luc Gallant, John Maloney
 * and Brian Hunt
 */
std::string itoa(int value, int base)
{
	std::string buf;

	// check that the base if valid
	if (base < 2 || base > 16)
		return buf;

	enum { kMaxDigits = 35 };
	buf.reserve(kMaxDigits);   // Pre-allocate enough space.

	int quotient = value;

	// Translating number to string with base:
	do
	{
		buf += "0123456789abcdef"[ std::abs(quotient % base) ];
		quotient /= base;
	}
	while (quotient);

	// Append the negative sign
	if (value < 0)
		buf += '-';

	std::reverse(buf.begin(), buf.end());
	return buf;
}

std::string getJFFS2MountPoint(int mtdPos)
{
	FILE *fd = fopen("/proc/mounts", "r");
	if (!fd)
		return "";
	int iBlock;
	char lineRead[1024], sMount[512], sFs[512];
	memset(lineRead, '\0', sizeof(lineRead));
	while (fgets(lineRead, sizeof(lineRead) - 1, fd))
	{
		sscanf(lineRead, "/dev/mtdblock%d %511s %511s", &iBlock, sMount, sFs);
		if ((iBlock == mtdPos) && (strstr(sMount, "/") != NULL) && (strstr(sFs, "jffs2") != NULL))
		{
			fclose(fd);
			return sMount;
		}
		memset(lineRead, '\0', sizeof(lineRead));
	}
	fclose(fd);
	return "";
}

std::string Lang2ISO639_1(std::string &lang)
{
	std::string ret = "";
	if ((lang == "deutsch") || (lang == "bayrisch") || (lang == "ch-baslerdeutsch") || (lang == "ch-berndeutsch"))
		ret = "de";
	else if (lang == "english")
		ret = "en";
	else if (lang == "nederlands")
		ret = "nl";
	else if (lang == "slovak")
		ret = "sk";
	else if (lang == "bosanski")
		ret = "bs";
	else if (lang == "czech")
		ret = "cs";
	else if (lang == "francais")
		ret = "fr";
	else if (lang == "italiano")
		ret = "it";
	else if (lang == "polski")
		ret = "pl";
	else if (lang == "portugues")
		ret = "pt";
	else if (lang == "russkij")
		ret = "ru";
	else if (lang == "suomi")
		ret = "fi";
	else if (lang == "svenska")
		ret = "sv";

	return ret;
}

// returns the pid of the first process found in /proc
int getpidof(const char *process)
{
	DIR *dp;
	struct dirent *entry;

	if ((dp = opendir("/proc")) == NULL)
	{
		fprintf(stderr, "Cannot open directory /proc\n");
		return -1;
	}

	while ((entry = readdir(dp)) != NULL)
	{
		// files under /proc which start with a digit are processes
		if (!isdigit(entry->d_name[0]))
			continue;

		// 14 chars for /proc//status + 0
		char procpath[14 + strlen(entry->d_name)];
		char procname[50];
		FILE *file;

		sprintf(procpath, "/proc/%s/status", entry->d_name);

		if (!(file = fopen(procpath, "r")))
			continue;

		int n = fscanf(file, "%*s %49s", procname);
		fclose(file);

		// only 15 char available
		if (n == 1 && strncmp(procname, process, 15) == 0)
		{
			int pid = atoi(entry->d_name);
			closedir(dp);
			return pid;
		}
	}
	closedir(dp);
	return 0;
}

std::string filehash(const char *file)
{
#if 0
	int fd;
	int i;
	unsigned long size;
	struct stat s_stat;
	unsigned char hash[MD5_DIGEST_LENGTH];
	void *buff;
	std::ostringstream os;

	memset(hash, 0, MD5_DIGEST_LENGTH);

	fd = open(file, O_RDONLY | O_NONBLOCK);
	if (fd > 0)
	{
		// Get the size of the file by its file descriptor
		fstat(fd, &s_stat);
		size = s_stat.st_size;

		buff = mmap(0, size, PROT_READ, MAP_SHARED, fd, 0);
		MD5((const unsigned char *)buff, size, hash);
		munmap(buff, size);

		// Print the MD5 sum as hex-digits.
		for (i = 0; i < MD5_DIGEST_LENGTH; ++i)
		{
			os.width(2);
			os.fill('0');
			os << std::hex << static_cast<int>(hash[i]);
		}
		close(fd);
	}
	return os.str();
#endif
	int i;
	unsigned char hash[MD5_DIGEST_LENGTH];
	std::ostringstream os;

	md5_file(file, 1, (unsigned char *) hash);
	// Print the MD5 sum as hex-digits.
	for (i = 0; i < MD5_DIGEST_LENGTH; ++i)
	{
		os.width(2);
		os.fill('0');
		os << std::hex << static_cast<int>(hash[i]);
	}
	return os.str();
}

std::string get_path(const char *path)
{
	if (path[0] == '/' && strstr(path, "/var") == 0)
	{
		std::string varc = "/var";
		varc += path;

		if (file_exists(varc.c_str()))
			return varc;
	}

	return path;
}

string readLink(string lnk)
{
	char buf[PATH_MAX];
	memset(buf, 0, sizeof(buf) - 1);
	if (readlink(lnk.c_str(), buf, sizeof(buf) - 1) != -1)
		return (string)buf;

	return "";
}

string readFile(string file)
{
	string ret_s;
	ifstream tmpData(file.c_str(), ifstream::binary);
	if (tmpData.is_open())
	{
		tmpData.seekg(0, tmpData.end);
		int length = tmpData.tellg();
		if (length > 0xffff)   /* longer than 64k? better read in chunks! */
		{
			cerr << __func__ << ": file " << file << " too big (" << length << " bytes)" << endl;
			return "";
		}
		tmpData.seekg(0, tmpData.beg);
		char *buffer = new char[length + 1];
		if (! buffer)
		{
			cerr << __func__ << ": allocating " << (length + 1) << " bytes for buffer failed" << endl;
			return "";
		}
		tmpData.read(buffer, length);
		tmpData.close();
		buffer[length] = '\0';
		ret_s = (string)buffer;
		delete [] buffer;
	}
	else
	{
		cerr << "Error read " << file << endl;
		return "";
	}

	return ret_s;
}

bool parseJsonFromFile(string &jFile, Json::Value *root, string *errMsg)
{
	string jData = readFile(jFile);
	bool ret = parseJsonFromString(jData, root, errMsg);
	jData.clear();
	return ret;
}

bool parseJsonFromString(string &jData, Json::Value *root, string *errMsg)
{
	Json::CharReaderBuilder builder;
	Json::CharReader *reader(builder.newCharReader());
	JSONCPP_STRING errs = "";
	const char *jData_c = jData.c_str();

	bool ret = reader->parse(jData_c, jData_c + strlen(jData_c), root, &errs);
	if (!ret || (!errs.empty()))
	{
		ret = false;
		if (errMsg != NULL)
			*errMsg = errs;
	}
	delete reader;
	return ret;
}

std::string iso_8859_1_to_utf8(std::string &str)
{
	std::string strOut;
	for (std::string::iterator it = str.begin(); it != str.end(); ++it)
	{
		uint8_t ch = *it;
		if (ch < 0x80)
		{
			strOut.push_back(ch);
		}
		else
		{
			strOut.push_back(0xc0 | ch >> 6);
			strOut.push_back(0x80 | (ch & 0x3f));
		}
	}
	return strOut;
}

bool utf8_check_is_valid(const std::string &str)
{
	int c, i, ix, n, j;
	for (i = 0, ix = str.length(); i < ix; i++)
	{
		c = (unsigned char) str[i];
		/*
		if (c==0x09 || c==0x0a || c==0x0d || (0x20 <= c && c <= 0x7e))
			n = 0; // is_printable_ascii
		*/
		if (0x00 <= c && c <= 0x7f)
			n = 0; // 0bbbbbbb
		else if ((c & 0xE0) == 0xC0)
			n = 1; // 110bbbbb
		else if (c == 0xed && i < (ix - 1) && ((unsigned char)str[i + 1] & 0xa0) == 0xa0)
			return false; // U+d800 to U+dfff
		else if ((c & 0xF0) == 0xE0)
			n = 2; // 1110bbbb
		else if ((c & 0xF8) == 0xF0)
			n = 3; // 11110bbb
		/*
		else if (($c & 0xFC) == 0xF8)
			n=4; // 111110bb //byte 5, unnecessary in 4 byte UTF-8
		else if (($c & 0xFE) == 0xFC)
			n=5; // 1111110b //byte 6, unnecessary in 4 byte UTF-8
		*/
		else
			return false;

		for (j = 0; j < n && i < ix; j++) // n bytes matching 10bbbbbb follow?
		{
			if ((++i == ix) || (((unsigned char)str[i] & 0xC0) != 0x80))
				return false;
		}
	}
	return true;
}

std::string randomString(unsigned int length)
{
	std::string random = "";
	const char alphanum[] =
		"0123456789"
		"ABCDEFGHIJKLMNOPQRSTUVWXYZ"
		"abcdefghijklmnopqrstuvwxyz";
	unsigned int i;
	for (i = 0; i < length; ++i)
		random += alphanum[rand() % (sizeof(alphanum) - 1)];
	return random;
}

std::string randomFile(std::string suffix, std::string directory, unsigned int length)
{
	mkdir(directory.c_str(), 0755);
	std::string file = directory + "/" + randomString(length);
	if (!suffix.empty())
		file += "." + suffix;
	return file;
}

std::string downloadUrlToRandomFile(std::string url, std::string directory, unsigned int length, unsigned int timeout)
{
	if (strstr(url.c_str(), "://"))
	{
		// a last path part without a dot gives a name without an ending
		std::string file = randomFile(getUrlExt(url), directory, length);
		if (downloadListedUrl(url, file, " ", timeout, NULL, DOWNLOAD_LIMIT_IMAGE))
			return file;
	}
	return url;
}

std::string downloadUrlToLogo(std::string url, std::string directory, t_channel_id channel_id, unsigned int timeout)
{

	if (channel_id == 0)
		return downloadUrlToRandomFile(url, directory);

	if (strstr(url.c_str(), "://"))
	{
		//get channel id as string
		char strChnId[16];
		snprintf(strChnId, 16, "%llx", channel_id & 0xFFFFFFFFFFFFULL);
		strChnId[15] = '\0';

		// a last path part without a dot gives a name without an ending
		std::string file = directory + "/" + strChnId;
		const std::string ext = getUrlExt(url);
		if (!ext.empty())
			file += "." + ext;
		if (file_exists(file))
			return file;
		if (downloadListedUrl(url, file, " ", timeout, NULL, DOWNLOAD_LIMIT_IMAGE))
			return file;
	}
	return url;
}

// curl
size_t CurlWriteToString(void *ptr, size_t size, size_t nmemb, void *data)
{
	std::string *pStr = (std::string *) data;
	pStr->append((char *) ptr, nmemb);

	return size * nmemb;
}

bool getUrl(std::string &url, std::string &answer, std::string userAgent, unsigned int timeout)
{
	dprintf(DEBUG_NORMAL, "getUrl: url: %s\n", urlForLog(url).c_str());

	CURL *curl_handle = curl_easy_init();

	curl_easy_setopt(curl_handle, CURLOPT_URL, url.c_str());
	curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, &CurlWriteToString);
	curl_easy_setopt(curl_handle, CURLOPT_FILE, (void *)&answer);
	curl_easy_setopt(curl_handle, CURLOPT_FAILONERROR, 1);
	curl_easy_setopt(curl_handle, CURLOPT_TIMEOUT, timeout);
	curl_easy_setopt(curl_handle, CURLOPT_NOSIGNAL, (long)1);
	curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, false);
	curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, userAgent.c_str());

	/* Copied under the lock: the weather fetch reaches this from the front
	   display threads, and the box's loop assigns to the same members from a
	   screen. */
	const std::string proxy = settingsText(g_settings.softupdate_proxyserver);
	if (!proxy.empty())
	{
		curl_easy_setopt(curl_handle, CURLOPT_PROXY, proxy.c_str());
		const std::string proxyuser = settingsText(g_settings.softupdate_proxyusername);
		if (!proxyuser.empty())
		{
			std::string tmp = proxyuser + ":" + settingsText(g_settings.softupdate_proxypassword);
			curl_easy_setopt(curl_handle, CURLOPT_PROXYUSERPWD, tmp.c_str());
		}
	}

	CURLcode httpres = curl_easy_perform(curl_handle);
	long http_code = 0;
	curl_easy_getinfo(curl_handle, CURLINFO_RESPONSE_CODE, &http_code);

	curl_easy_cleanup(curl_handle);

	if (httpres != 0 || answer.empty())
	{
		/* Not the text curl writes into CURLOPT_ERRORBUFFER: that can quote
		   the proxy together with its login. */
		dprintf(DEBUG_NORMAL, "getUrl: error: %s, HTTP %ld (%s)\n",
			httpres != 0 ? curl_easy_strerror(httpres) : "empty answer", http_code, urlForLog(url).c_str());
		return false;
	}

	return true;
}

namespace
{

/* What counts as this machine for a listed fetch in place of the rule, NULL
   for the rule. Set by the unit tests while no fetch runs. */
const std::vector<std::string> *listed_refused_override_ = NULL;
// every connection a listed fetch refused
std::atomic<unsigned> listed_refusals_(0);

/* A numeric address as bytes, four for IPv4 and sixteen for IPv6. An IPv4
   address in the IPv6 mapped form comes out as IPv4, so that both spellings
   of one address compare equal. The zone of an IPv6 address is dropped: it
   names the link, not the machine. */
struct ListedAddress
{
	int           family;
	unsigned char bytes[16];
};

bool readListedAddress(const std::string &text, ListedAddress &out)
{
	memset(&out, 0, sizeof(out));
	if (text.empty() || text.find('\0') != std::string::npos)
		return false;
	if (text.find(':') != std::string::npos)
	{
		const std::string bare = text.substr(0, text.find('%'));
		struct in6_addr a;
		if (inet_pton(AF_INET6, bare.c_str(), &a) != 1)
			return false;
		if (IN6_IS_ADDR_V4MAPPED(&a))
		{
			out.family = AF_INET;
			memcpy(out.bytes, &a.s6_addr[12], 4);
		}
		else
		{
			out.family = AF_INET6;
			memcpy(out.bytes, a.s6_addr, 16);
		}
		return true;
	}
	struct in_addr a;
	if (inet_pton(AF_INET, text.c_str(), &a) != 1)
		return false;
	out.family = AF_INET;
	memcpy(out.bytes, &a, 4);
	return true;
}

bool amongListedAddresses(const ListedAddress &a, const std::vector<std::string> &list)
{
	for (size_t i = 0; i < list.size(); ++i)
	{
		ListedAddress b;
		if (!readListedAddress(list[i], b) || b.family != a.family)
			continue;
		if (memcmp(a.bytes, b.bytes, a.family == AF_INET ? 4 : 16) == 0)
			return true;
	}
	return false;
}

/* The addresses of this box's interfaces, as text. False when they cannot all
   be listed, which the caller takes as a refusal: an address left out would
   be one let through. */
bool ownInterfaceAddresses(std::vector<std::string> &out)
{
	struct ifaddrs *list = NULL;
	if (getifaddrs(&list) != 0)
		return false;
	bool complete = true;
	for (struct ifaddrs *i = list; i != NULL && complete; i = i->ifa_next)
	{
		if (i->ifa_addr == NULL)
			continue;
		const int family = i->ifa_addr->sa_family;
		const void *where;
		if (family == AF_INET)
			where = &((const struct sockaddr_in *) i->ifa_addr)->sin_addr;
		else if (family == AF_INET6)
			where = &((const struct sockaddr_in6 *) i->ifa_addr)->sin6_addr;
		else
			continue;
		char buf[INET6_ADDRSTRLEN];
		if (inet_ntop(family, where, buf, sizeof(buf)) == NULL)
			complete = false;
		else
			out.push_back(buf);
	}
	freeifaddrs(list);
	return complete;
}

// The address curl is about to connect to, as text; false for another family.
bool listedSocketText(const struct curl_sockaddr *a, std::string &out)
{
	const void *where;
	if (a->family == AF_INET)
		where = &((const struct sockaddr_in *) &a->addr)->sin_addr;
	else if (a->family == AF_INET6)
		where = &((const struct sockaddr_in6 *) &a->addr)->sin6_addr;
	else
		return false;
	char buf[INET6_ADDRSTRLEN];
	if (inet_ntop(a->family, where, buf, sizeof(buf)) == NULL)
		return false;
	out = buf;
	return true;
}

/* Where each connection of a listed fetch is decided, including every further
   address curl tries for one name. Deciding on the address curl connects to,
   not on the name the list gives, also refuses a name that resolves to this
   machine, and leaves nothing between the check and the connection. */
curl_socket_t listedOpenSocket(void *cls, curlsocktype purpose, struct curl_sockaddr *address)
{
	(void) purpose;
	bool refuse = true;
	std::string text;
	if (listedSocketText(address, text))
	{
		const std::vector<std::string> *instead = listed_refused_override_;
		if (instead != NULL)
		{
			ListedAddress a;
			refuse = !readListedAddress(text, a) || amongListedAddresses(a, *instead);
		}
		else
		{
			std::vector<std::string> own;
			refuse = !ownInterfaceAddresses(own) || listedFetchIsThisMachine(text, own);
		}
	}
	if (refuse)
	{
		*(bool *) cls = true;
		++listed_refusals_;
		return CURL_SOCKET_BAD;
	}
	const int fd = ::socket(address->family, address->socktype, address->protocol);
	return fd < 0 ? CURL_SOCKET_BAD : (curl_socket_t) fd;
}

/* The form a listed address has to have before curl sees it: http or https,
   no space and no control character, at most 4096 characters. */
bool listedUrlAcceptable(const std::string &url)
{
	if (url.empty() || url.size() > 4096)
		return false;
	for (size_t i = 0; i < url.size(); ++i)
	{
		const unsigned char c = (unsigned char) url[i];
		if (c <= 0x20 || c == 0x7F)
			return false;
	}
	return strncasecmp(url.c_str(), "http://", 7) == 0 || strncasecmp(url.c_str(), "https://", 8) == 0;
}

/* An address or a path as a line of the log shows it: a control character
   written as \xNN, so that the line stays one, and a long one cut off with
   "...". Kept on the stack, so that writing the line allocates nothing. */
struct LoggedText
{
	char text[512];

	explicit LoggedText(const std::string &s)
	{
		size_t n = 0;
		for (size_t i = 0; i < s.size(); ++i)
		{
			const unsigned char c = (unsigned char) s[i];
			const bool control = c < 0x20 || c == 0x7F;
			// room for this character, "..." and the closing null
			if (n + (control ? 4 : 1) + 4 > sizeof(text))
			{
				memcpy(text + n, "...", 4);
				return;
			}
			if (control)
			{
				snprintf(text + n, 5, "\\x%02x", c);
				n += 4;
			}
			else
				text[n++] = (char) c;
		}
		text[n] = '\0';
	}
};

// how many side file names the process has made without /dev/urandom
std::atomic<unsigned> side_names_(0);

/* Eight characters from 0-9a-z for the name of a side file: lowercase only,
   because vfat and cifs compare names regardless of case. They come from
   /dev/urandom; where it cannot be read, from the process, a count of the
   process's own (fetches run on several threads at once) and the clock. The
   name only has to be unique, and O_EXCL refuses one that is taken. */
std::string sideNameCharacters()
{
	static const char kChars[] = "0123456789abcdefghijklmnopqrstuvwxyz";
	unsigned char bytes[8];
	bool got = false;
	const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd >= 0)
	{
		got = read(fd, bytes, sizeof(bytes)) == (ssize_t) sizeof(bytes);
		close(fd);
	}
	std::string name(sizeof(bytes), '0');
	if (got)
	{
		for (size_t i = 0; i < name.size(); ++i)
			name[i] = kChars[bytes[i] % 36];
		return name;
	}
	struct timespec now;
	if (clock_gettime(CLOCK_REALTIME, &now) != 0)
	{
		now.tv_sec = 0;
		now.tv_nsec = 0;
	}
	unsigned long long v = (unsigned long long) getpid();
	v = v * 0x9E3779B97F4A7C15ULL ^ side_names_.fetch_add(1);
	v = v * 0x9E3779B97F4A7C15ULL ^ (unsigned long long) now.tv_sec;
	v = v * 0x9E3779B97F4A7C15ULL ^ (unsigned long long) now.tv_nsec;
	v ^= v >> 29;
	for (size_t i = 0; i < name.size(); ++i)
	{
		name[i] = kChars[v % 36];
		v /= 36;
	}
	return name;
}

/* A new file beside path, in its folder (the current one for a path without
   a slash, / for a path right under it), named ".download-" and eight
   characters; side gets its name. The name does not depend on path, so a
   long name does not fail for want of room. O_EXCL refuses a name that is
   taken, a symbolic link among them, and a few more are tried then. The
   mode follows the umask, as that of fopen does, with no fchmod, which fails
   on vfat, exfat and cifs. -1 when no such file can be made. */
int openBeside(const std::string &path, std::string &side)
{
	const std::string::size_type slash = path.rfind('/');
	const std::string dir = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
	for (int tries = 0; tries < 8; ++tries)
	{
		side = dir + ".download-" + sideNameCharacters();
		const int fd = open(side.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
		if (fd >= 0 || errno != EEXIST)
			return fd;
	}
	return -1;
}

/* Where fetchToFile's writer puts the body, and how much of it may come. */
struct FetchSink
{
	FILE     *fp;
	uint64_t  written;
	uint64_t  limit;
	bool      over;
};

/* Writes a piece of the body unless it takes the total past the limit; a
   count short of the piece makes curl end the transfer with an error. */
size_t fetchWrite(char *ptr, size_t size, size_t nmemb, void *data)
{
	FetchSink *sink = (FetchSink *) data;
	const size_t n = size * nmemb;
	if (n > sink->limit - sink->written)
	{
		sink->over = true;
		return 0;
	}
	const size_t put = fwrite(ptr, 1, n, sink->fp);
	sink->written += put;
	return put;
}

/* The fetch behind downloadUrl and downloadListedUrl; listed applies the rules
   of downloadListedUrl, and refused is what it says there. */
bool fetchToFile(const std::string &url, const std::string &file, const std::string &userAgent,
		 unsigned int timeout, bool listed, bool *refused, uint64_t limit)
{
	dprintf(DEBUG_INFO, "[%s] url: %s\tfile: %s\tuserAgent: %s\n", listed ? "downloadListedUrl" : "downloadUrl",
		LoggedText(urlForLog(url)).text, LoggedText(file).text, userAgent.c_str());
	if (refused != NULL)
		*refused = false;

	if (listed && !listedUrlAcceptable(url))
	{
		dprintf(DEBUG_NORMAL, "[downloadListedUrl] refused (protocol): %s\n", LoggedText(urlForLog(url)).text);
		if (refused != NULL)
			*refused = true;
		return false;
	}

	/* Written into a file of its own beside file and renamed into place once
	   complete: whoever reads file meanwhile finds what it held, a fetch that
	   fails leaves it so, and of two fetches into one file the one renamed
	   last leaves its whole content there. */
	std::string side;
	const int fd = openBeside(file, side);
	if (fd < 0)
	{
		perror(file.c_str());
		return false;
	}
	FILE *fp = fdopen(fd, "wb");
	if (fp == NULL)
	{
		perror(side.c_str());
		close(fd);
		unlink(side.c_str());
		return false;
	}
	CURL *curl_handle = curl_easy_init();
	if (curl_handle == NULL)
	{
		fclose(fp);
		unlink(side.c_str());
		return false;
	}

	FetchSink sink = { fp, 0, limit, false };
	curl_easy_setopt(curl_handle, CURLOPT_URL, url.c_str());
	curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, &fetchWrite);
	/* fetchWrite alone holds the limit, for a body with an announced length
	   and one without, alike on every curl: before curl 8.4,
	   CURLOPT_MAXFILESIZE looks at the announced length only. */
	curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, &sink);
	curl_easy_setopt(curl_handle, CURLOPT_FAILONERROR, 1);
	curl_easy_setopt(curl_handle, CURLOPT_TIMEOUT, timeout);
	/* A server that does not answer, or stops sending, is given up long
	   before the time a whole guide may take. */
	curl_easy_setopt(curl_handle, CURLOPT_CONNECTTIMEOUT, 30L);
	curl_easy_setopt(curl_handle, CURLOPT_LOW_SPEED_LIMIT, 1L);
	curl_easy_setopt(curl_handle, CURLOPT_LOW_SPEED_TIME, 120L);
	curl_easy_setopt(curl_handle, CURLOPT_NOSIGNAL, (long)1);
	curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, false);
	curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, userAgent.c_str());

	bool connection_refused = false;
	if (listed)
	{
		const bool checked = curl_easy_setopt(curl_handle, CURLOPT_OPENSOCKETFUNCTION, &listedOpenSocket) == CURLE_OK
				     && curl_easy_setopt(curl_handle, CURLOPT_OPENSOCKETDATA, &connection_refused) == CURLE_OK;
		/* The same limit for a redirection, so that it does not depend on
		   redirections staying off. */
#if CURL_AT_LEAST_VERSION(7, 85, 0)
		curl_easy_setopt(curl_handle, CURLOPT_PROTOCOLS_STR, "http,https");
		curl_easy_setopt(curl_handle, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
		curl_easy_setopt(curl_handle, CURLOPT_PROTOCOLS, (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
		curl_easy_setopt(curl_handle, CURLOPT_REDIR_PROTOCOLS, (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
		/* No proxy, not even one the environment names: through a proxy the
		   address checked would be the proxy's, and the proxy would connect
		   wherever the list says. A curl built without proxies refuses the
		   option as unknown or not built in, and has none to go through. */
		const CURLcode proxy = curl_easy_setopt(curl_handle, CURLOPT_PROXY, "");
		if (!checked || (proxy != CURLE_OK && proxy != CURLE_UNKNOWN_OPTION && proxy != CURLE_NOT_BUILT_IN))
		{
			dprintf(DEBUG_NORMAL, "[downloadListedUrl] not fetched, its rules could not be set: %s\n",
				LoggedText(urlForLog(url)).text);
			curl_easy_cleanup(curl_handle);
			fclose(fp);
			unlink(side.c_str());
			return false;
		}
	}
	else
	{
		/* Copied under the lock: the channel daemon's web channel download and
		   the XMLTV import reach this off the box's loop, and the box's loop
		   assigns to the same members from a screen. */
		const std::string proxy = settingsText(g_settings.softupdate_proxyserver);
		if (!proxy.empty())
		{
			curl_easy_setopt(curl_handle, CURLOPT_PROXY, proxy.c_str());
			const std::string proxyuser = settingsText(g_settings.softupdate_proxyusername);
			if (!proxyuser.empty())
			{
				std::string tmp = proxyuser + ":" + settingsText(g_settings.softupdate_proxypassword);
				curl_easy_setopt(curl_handle, CURLOPT_PROXYUSERPWD, tmp.c_str());
			}
		}
	}

	CURLcode httpres = curl_easy_perform(curl_handle);
	long http_code = 0;
	curl_easy_getinfo(curl_handle, CURLINFO_RESPONSE_CODE, &http_code);
	curl_easy_cleanup(curl_handle);

	// what stdio still holds has to reach the file as well
	const bool written = fflush(fp) == 0 && !ferror(fp);
	const bool closed = fclose(fp) == 0;

	if (httpres != 0)
	{
		// as in getUrl(), without the text of CURLOPT_ERRORBUFFER
		dprintf(DEBUG_NORMAL, "curl error: %s, HTTP %ld (%s)\n",
			curl_easy_strerror(httpres), http_code, LoggedText(urlForLog(url)).text);
		if (sink.over)
			dprintf(DEBUG_NORMAL, "[%s] stopped, more than %" PRIu64 " bytes: %s\n",
				listed ? "downloadListedUrl" : "downloadUrl", limit, LoggedText(urlForLog(url)).text);
		unlink(side.c_str());
		/* A download stopped for its size was not stopped by the rules,
		   even when an address tried before the one that answered was. */
		if (connection_refused && !sink.over)
		{
			dprintf(DEBUG_NORMAL, "[downloadListedUrl] refused (address): %s\n", LoggedText(urlForLog(url)).text);
			if (refused != NULL)
				*refused = true;
		}
		return false;
	}
	if (!written || !closed || rename(side.c_str(), file.c_str()) != 0)
	{
		perror(file.c_str());
		unlink(side.c_str());
		return false;
	}

	return true;
}

} // namespace

bool downloadUrl(std::string url, std::string file, std::string userAgent, unsigned int timeout, uint64_t limit)
{
	return fetchToFile(url, file, userAgent, timeout, false, NULL, limit);
}

bool downloadListedUrl(const std::string &url, const std::string &file, const std::string &userAgent,
		       unsigned int timeout, bool *refused, uint64_t limit)
{
	return fetchToFile(url, file, userAgent, timeout, true, refused, limit);
}

bool listedFetchIsThisMachine(const std::string &addr, const std::vector<std::string> &own)
{
	ListedAddress a;
	if (!readListedAddress(addr, a))
		return true;
	if (a.family == AF_INET)
	{
		// 127.0.0.0/8 and 0.0.0.0/8
		if (a.bytes[0] == 127 || a.bytes[0] == 0)
			return true;
	}
	else
	{
		// ::/96, which holds :: and ::1
		static const unsigned char zeros[12] = { 0 };
		if (memcmp(a.bytes, zeros, sizeof(zeros)) == 0)
			return true;
	}
	return amongListedAddresses(a, own);
}

void setListedFetchRefusedForTest(const std::vector<std::string> *addrs)
{
	listed_refused_override_ = addrs;
}

unsigned listedFetchRefusalsForTest()
{
	return listed_refusals_.load();
}

std::string decodeUrl(std::string url)
{
	CURL *curl_handle = curl_easy_init();

	char *str = curl_easy_unescape(curl_handle, url.c_str(), 0, NULL);

	curl_easy_cleanup(curl_handle);

	if (str)
		url = str;
	curl_free(str);
	return url;
}

std::string encodeUrl(std::string txt)
{
	CURL *curl_handle = curl_easy_init();

	char *str = curl_easy_escape(curl_handle, txt.c_str(), txt.length());

	curl_easy_cleanup(curl_handle);

	if (str)
		txt = str;
	curl_free(str);

	return txt;
}

/* A name or a password as a part of the proxy address. A "#", "/", "?" or "@"
   would end the part, so what is neither letter, digit nor one of -._~ goes in
   as %XX. A "%" stays as typed: the readers of the address decode %XX, as
   libcurl does for CURLOPT_PROXYUSERPWD, so one spelling means the same to
   both. */
static std::string proxyAddressPart(const std::string &text)
{
	std::string part = encodeUrl(text);
	return str_replace("%25", "%", part);
}

std::string proxyAddress(const std::string &server, const std::string &user, const std::string &password)
{
	if (server.empty())
		return "";

	std::string address = "http://";
	if (!user.empty())
		address += proxyAddressPart(user) + ":" + proxyAddressPart(password) + "@";
	return address + server;
}

void exportProxySettings()
{
	const std::string address = proxyAddress(settingsText(g_settings.softupdate_proxyserver),
						 settingsText(g_settings.softupdate_proxyusername),
						 settingsText(g_settings.softupdate_proxypassword));
	if (address.empty())
		unsetenv("http_proxy");
	else
		setenv("http_proxy", address.c_str(), 1);

	/* Without a proxy it changes nothing, so it is never taken out. curl
	   asks for no_proxy first and would not see a NO_PROXY behind it. */
	if (getenv("NO_PROXY") == NULL)
		setenv("no_proxy", "localhost,127.0.0.1", 0);
}

bool isDigitWord(std::string str)
{
	for (size_t i = 0; i < str.size(); i++)
		if (!isdigit(str[i]))
			return false;

	return true;
}

time_t GetBuildTime()
{
	static const char *built = __DATE__ " " __TIME__;
	struct tm t;
	t.tm_isdst = -1;
	strptime(built, "%b %d %Y %H:%M:%S", &t);
	return mktime(&t);
}

int getBoxMode()
{
	int boxmode = -1;

#if BOXMODEL_HD51 || BOXMODEL_BRE2ZE4K || BOXMODEL_H7
	FILE *f = fopen("/proc/cmdline", "r");
	if (f)
	{
		char buf[256] = "";
		while (fgets(buf, sizeof(buf), f) != NULL)
		{
			if (strstr(buf, "boxmode=12") != NULL)
				boxmode = 12;
			else
				boxmode = 1;
		}
		fclose(f);
	}
#endif

	return boxmode;
}

int getActivePartition()
{
	int c = -1;

#if BOXMODEL_VUPLUS_ARM
	FILE *f;
	f = fopen("/proc/cmdline", "r");
	if (f)
	{
		char buf[256] = "";
		while (fgets(buf, sizeof(buf), f) != NULL)
		{
#if BOXMODEL_VUUNO4K || BOXMODEL_VUUNO4KSE || BOXMODEL_VUSOLO4K || BOXMODEL_VUULTIMO4K
			if (strstr(buf, "mmcblk0p5") != NULL)
			{
				c = 1;
				break;
			}
			if (strstr(buf, "mmcblk0p7") != NULL)
			{
				c = 2;
				break;
			}
			if (strstr(buf, "mmcblk0p9") != NULL)
			{
				c = 3;
				break;
			}
			if (strstr(buf, "mmcblk0p11") != NULL)
			{
				c = 4;
				break;
			}
#elif BOXMODEL_VUZERO4K
			if (strstr(buf, "mmcblk0p8") != NULL)
			{
				c = 1;
				break;
			}
			if (strstr(buf, "mmcblk0p10") != NULL)
			{
				c = 2;
				break;
			}
			if (strstr(buf, "mmcblk0p12") != NULL)
			{
				c = 3;
				break;
			}
			if (strstr(buf, "mmcblk0p14") != NULL)
			{
				c = 4;
				break;
			}
#elif BOXMODEL_VUDUO4K
			if (strstr(buf, "mmcblk0p10") != NULL)
			{
				c = 1;
				break;
			}
			if (strstr(buf, "mmcblk0p12") != NULL)
			{
				c = 2;
				break;
			}
			if (strstr(buf, "mmcblk0p14") != NULL)
			{
				c = 3;
				break;
			}
			if (strstr(buf, "mmcblk0p16") != NULL)
			{
				c = 4;
				break;
			}
#endif
		}
		fclose(f);
	}
#elif BOXMODEL_HD51 || BOXMODEL_BRE2ZE4K || BOXMODEL_H7 || BOXMODEL_E4HDULTRA || BOXMODEL_PROTEK4K || BOXMODEL_HD60 || BOXMODEL_HD61 || BOXMODEL_MULTIBOX || BOXMODEL_MULTIBOXSE || BOXMODEL_OSMINI4K || BOXMODEL_OSMIO4K || BOXMODEL_OSMIO4KPLUS
	FILE *f;
	// first check for subdirboot layout
	f = fopen("/sys/firmware/devicetree/base/chosen/bootargs", "r");
	if (f)
	{
		char line[1024];
		char *p;
		if (fgets(line, sizeof(line), f) != NULL)
		{
			p = strtok(line, " =");
			while (p != NULL)
			{
				if (strncmp("linuxrootfs", p, 11) == 0)
				{
					c = atoi(p + 11);
					break;
				}
				p = strtok(NULL, " =");
			}
		}
		fclose(f);
	}
	// then check for classic layout
	if (c < 0)
	{
		f = fopen("/sys/firmware/devicetree/base/chosen/kerneldev", "r");
		if (f)
		{
			if (fseek(f, -2, SEEK_END) == 0)
			{
				c = (int)fgetc(f);
			}
			fclose(f);
		}
	}
#if BOXMODEL_OSMINI4K || BOXMODEL_OSMIO4K || BOXMODEL_OSMIO4KPLUS
	/* the Edision boxes boot root=/dev/mmcblk1p3, p5, p7 or p9 for the
	   slots 1 to 4 (the STARTUP files the image writes into /boot), in
	   case the device tree names no kernel device */
	if (c < 0)
	{
		f = fopen("/proc/cmdline", "r");
		if (f)
		{
			char line[1024];
			if (fgets(line, sizeof(line), f) != NULL)
			{
				const char *root = strstr(line, "root=/dev/mmcblk1p");
				if (root)
				{
					int part = atoi(root + strlen("root=/dev/mmcblk1p"));
					if (part == 3 || part == 5 || part == 7 || part == 9)
					{
						c = (part - 1) / 2;
						dprintf(DEBUG_NORMAL, "Current partition from root: %d\n", c);
					}
				}
			}
			fclose(f);
		}
	}
#endif
#endif

	return c;
}

bool getDefaultNetworkInterface(std::string &ifname, bool prefer_route)
{
	std::vector<std::string> ifnames;
	DIR *dir = opendir("/sys/class/net");
	if (!dir)
		return !ifname.empty();

	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL)
	{
		if (entry->d_name[0] == '.')
			continue;
		if (!strcmp(entry->d_name, "lo"))
			continue;
		ifnames.push_back(entry->d_name);
	}
	closedir(dir);

	if (ifnames.empty())
		return false;

	if (!ifname.empty())
	{
		if (std::find(ifnames.begin(), ifnames.end(), ifname) != ifnames.end())
			return true;
		ifname.clear();
	}

	if (ifnames.size() == 1)
	{
		ifname = ifnames[0];
		return true;
	}

	std::string route_if;
	std::string gateway;
	if (prefer_route && netDefaultRoute(route_if, gateway) && route_if != "lo" &&
	    std::find(ifnames.begin(), ifnames.end(), route_if) != ifnames.end())
	{
		ifname = route_if;
		return true;
	}

	return false;
}

// Why different name conventions ?
// i put them all together here, and keep the simplest
//name = str_replace(" ", "_", name);
//name = str_replace("ä", "a", name);
//name = str_replace("ö", "o", name);
//name = str_replace("ü", "u", name);
//name = str_replace("+", "___plus___", name);
//name = str_replace("&", "___and___", name);
std::string GetSpecialName(std::string name)
{
	std::transform(name.begin(), name.end(), name.begin(), ::tolower);
	name = str_replace(" ", "-", name);
	name = str_replace("ä", "ae", name);
	name = str_replace("ö", "oe", name);
	name = str_replace("ü", "ue", name);
	name = str_replace("ß", "ss", name);
	name = str_replace("ø", "o", name);
	name = str_replace("+", "-", name);
	name = str_replace("&", "-", name);
	name = str_replace("!", "-", name);
	name = str_replace(",", "-", name);
	name = str_replace(";", "-", name);
	name = str_replace(":", "-", name);
	name = str_replace("*", "-", name);
	name = str_replace("'", "-", name);
	name = str_replace("?", "-", name);
	name = str_replace("|", "-", name);
	name = str_replace("/", "-", name);
	name = str_replace("\\", "-", name);

	return name;
}
