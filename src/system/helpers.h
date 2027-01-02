
#ifndef __system_helpers__
#define __system_helpers__

/*
	Neutrino-HD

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

#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include <sstream>
#include <vector>
#include <sys/stat.h>
#include <sys/types.h>
#include <map>

#include <curl/curl.h>
#include <curl/easy.h>

#define AGENT "Mozilla/5.0 (Windows NT 6.1; Win64; x64; rv:59.0) Gecko/20100101 Firefox/59.0"

typedef uint64_t t_channel_id;

int my_system(const char *cmd);
/* An argument "&" ends the list and runs the command detached through
   /bin/sh: the call does not wait for it and cannot report its exit status. */
int my_system(int argc, const char *arg, ...); /* argc is number of arguments including command */

FILE *my_popen(pid_t &pid, const char *cmdstring, const char *type);
/* In a child before it execs: closes every descriptor from 3 up. With
   one close_range() call where the build knows SYS_close_range and the
   kernel has it; otherwise one by one below maxfd, the caller's
   getdtablesize(), which misses a descriptor at or above a limit lowered
   after it was opened. A child of vfork() runs in the caller's memory
   until it execs: it gets maxfd taken before the fork, and this makes
   only system calls, which such a child may make on Linux. */
void closeFdsFrom3(int maxfd);
int run_pty(pid_t &pid, const char *cmdstring);

void safe_strncpy(char *dest, const char *src, size_t num);
int safe_mkdir(const char *path);
inline int safe_mkdir(std::string path) { return safe_mkdir(path.c_str()); }
off_t file_size(const char *filename);
bool file_exists(const char *filename);

/* A file written over is half written for as long as the writing lasts, and a
   write that stops partway leaves it that way for whoever reads it next. This
   writes beside the file instead and puts what it wrote in the file's place in
   one step, so a reader sees either all of the new content or all of the old.
   file() is what the caller writes into and commit() is the only way anything
   replaces anything; every other way out leaves the file that was there and
   takes the side file away again.

   The side file has one name per file, not one per write: a write cut short by
   the end of the process, before commit() or the destructor could take the
   side file away, leaves no more than that one file behind, and the next write
   of that file through this writer opens it again. Two writes of one file at
   the same time would share it, though: a caller that may write a file from
   two threads keeps those writes apart itself. */
class CAtomicFileWriter
{
	public:
		/* What a target that is a link gets. Followed, the file it names
		   gets the bytes and the link stays, which is what a user who keeps
		   a file as a link wants. Replaced, a file of its own takes the
		   link's place and what the link named stays as it was, which is
		   what a caller wants that checked the name itself and must not be
		   led elsewhere by a link put there after its check. */
		enum LinkPolicy { FollowLink, ReplaceLink };
		static const mode_t DefaultMode = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;

		explicit CAtomicFileWriter(const std::string &path, mode_t file_mode = DefaultMode,
					   LinkPolicy links = FollowLink);
		~CAtomicFileWriter();

		/* The name the bytes go to before they take the file's place. Reachable
		   so that a caller who has to know whether one write is already running
		   can ask rather than spell the name a second time, and a second
		   spelling is one that can drift from the one actually opened. Asked
		   by the constructor and by any caller that refuses to start a write
		   while one is there. The constructor asks with the name it writes
		   to: the file a followed link leads to, or the name it was given
		   when it replaces a link. A caller that checks for a write already
		   running asks with the name it will hand the constructor. */
		static std::string sideNameFor(const std::string &path);

		// Null when the side file could not be opened, or when a link could
		// not be followed or did not end in a plain file and none was tried.
		FILE *file() const { return fh; }

		// True once the new content is in the file's place, synced, and its
		// directory synced, so that a power cut keeps it; on a filesystem
		// that cannot sync a directory (EINVAL) the file's own sync is all
		// there is. False otherwise, also when the content is in place but
		// the directory sync failed.
		bool commit() __attribute__((warn_unused_result));

	private:
		CAtomicFileWriter(const CAtomicFileWriter &);
		CAtomicFileWriter &operator=(const CAtomicFileWriter &);

		std::string target;
		std::string sidecar;
		mode_t      mode;
		FILE       *fh;
};

/* Puts a copy of from in the place of to, through a CAtomicFileWriter: unless
   the copy is whole, to keeps what it held. Answers like commit(). */
bool copyFileAtomic(const std::string &from, const std::string &to) __attribute__((warn_unused_result));

void wakeup_hdd(const char *hdd_dir);
int check_dir(const char *dir, bool allow_tmp = false);
bool get_fs_usage(const char *dir, uint64_t &btotal, uint64_t &bused, long *bsize = NULL);
struct statfs;
/* The size of the units statfs() counts f_blocks, f_bfree and f_bavail in:
   the fragment size f_frsize where the filesystem reports one, else f_bsize,
   the same choice statvfs() and df make; 0 where neither is above zero. */
uint64_t statfs_block_unit(const struct statfs &s);
int mySleep(int sec);

std::string find_executable(const char *name);
bool exec_controlscript(std::string script, std::string command = "");
bool exec_initscript(std::string script, std::string command = "start", std::string system_command = "service");
/* basically what "foo=`command`" does in the shell */
std::string backtick(std::string command);

bool hdd_get_standby(const char *fname);
void hdd_flush(const char *fname);

std::string getPathName(std::string &path);
std::string getBaseName(std::string &path);
std::string getFileName(std::string &file);
std::string getFileExt(std::string &file);
std::string getUrlExt(const std::string &url);
std::string getBackupSuffix();
std::string getNowTimeStr(const char *format);
std::string trim(std::string &str, const std::string &trimChars = " \n\r\t");
std::string ltrim(std::string &str, const std::string &trimChars = " \n\r\t");
std::string rtrim(std::string &str, const std::string &trimChars = " \n\r\t");
/* v handed to the shell as one word, whatever it holds: in single quotes, a
   quote in it closed, escaped and opened again. */
std::string shellWord(const std::string &v);
/* What is left of a name typed for a file in a known folder: '/' and bytes
   below 0x20 dropped, spaces at both ends trimmed, then a typed suffix at the
   end dropped once if suffix is not empty. Empty when nothing is left or
   nothing but dots. */
std::string typedFileName(const std::string &typed, const std::string &suffix = std::string());
/* A picture's name names a file directly in /tmp: no slash, which would
   lead out of it, and no ASCII control character (a byte below 0x20, a
   NUL among them, or 0x7f), which would cut the name short or break the
   lines the capture writes it into. A name beginning with neutrino- and
   the name lcd4linux are refused as well: those are the box's own
   pictures. */
bool screenshotNameOk(const std::string &name);
/* The plugin a file in a plugin folder describes, by the file's name: the
   name without its ".cfg" ending. Empty when the name does not end in
   ".cfg", like a copy such as "x.cfg.bak" or "x.cfg~", or when nothing
   stands before the ending. */
std::string pluginCfgName(const std::string &file);
/* The line without the byte order mark of UTF-8 before it, which some editors
   put at the start of a text file. */
std::string withoutByteOrderMark(const std::string &line);
/* The bit of one menu a plugin can stand in, by its number, one of
   PLUGIN_INTEGRATION_*. 0 for a number that has no bit in the word. */
uint32_t pluginPlace(const int number);
/* The menus "integration=" in a .cfg file names, as bits of pluginPlace():
   one number, or several with a comma between two of them. What names no
   menu does not count. Where nothing is left it is the plugin list: in no
   menu at all the plugin would be out of reach. */
uint32_t pluginPlaces(const std::string &value);
class Font;
/* str without blanks at its ends, and cut to width with "..." behind it where
   it is wider. msgFont is a place in g_Font. */
std::string cutString(const std::string str, int msgFont, const int width);
std::string cutString(const std::string &str, Font *font, const int width);
std::string strftime(const char *format, const struct tm *tm);
std::string strftime(const char *format, time_t when, bool gm = false);
time_t toEpoch(std::string &date);
std::string &str_replace(const std::string &search, const std::string &replace, std::string &text, size_t start_pos = 0);
std::string &htmlEntityDecode(std::string &text);
const char *neutrinoMode_to_string(int mode);

struct helpersDebugInfo
{
	std::string msg;
	std::string file;
	std::string func;
	int line;
};

class CFileHelpers
{
	private:
		uint32_t FileBufMaxSize;
		bool ConsoleQuiet;
		helpersDebugInfo DebugInfo;
		void setDebugInfo(const char *msg, const char *file, const char *func, int line);
		void printDebugInfo();
		bool fail(const std::string &what, const char *func, int line);

	public:
		CFileHelpers();
		~CFileHelpers();
		static CFileHelpers *getInstance();

		void clearDebugInfo();
		void readDebugInfo(helpersDebugInfo *di);
		void setConsoleQuiet(bool q) { ConsoleQuiet = q; };
		bool getConsoleQuiet() { return ConsoleQuiet; };

		bool cp(const char *Src, const char *Dst, const char *Flags = "");
		bool copyFile(const char *Src, const char *Dst, mode_t forceMode = 0);
		bool copyDir(const char *Src, const char *Dst, bool backupMode = false);
		static bool createDir(std::string &Dir, mode_t mode = 0755);
		static bool createDir(const char *Dir, mode_t mode = 0755) {std::string dir = std::string(Dir); return createDir(dir, mode);}
		static bool removeDir(const char *Dir);
		static uint64_t getDirSize(const char *dir);
		static uint64_t getDirSize(const std::string &dir) {return getDirSize(dir.c_str());};
};

#if 0
uint32_t GetWidth4FB_HW_ACC(const uint32_t _x, const uint32_t _w, const bool max = true);
#endif

#if __cplusplus < 201103L
std::string to_string(int);
std::string to_string(unsigned int);
std::string to_string(long);
std::string to_string(unsigned long);
std::string to_string(long long);
std::string to_string(unsigned long long);
std::string to_string(char);
#else
using std::to_string;
#endif

std::string itoa(int value, int base);

inline int atoi(std::string &s) { return atoi(s.c_str()); }
inline int atoi(const std::string &s) { return atoi(s.c_str()); }
inline int access(std::string &s, int mode) { return access(s.c_str(), mode); }
inline int access(const std::string &s, int mode) { return access(s.c_str(), mode); }

inline void cstrncpy(char *dest, const char *const src, size_t n) { n--; strncpy(dest, src, n); dest[n] = 0; }
inline void cstrncpy(char *dest, const std::string &src, size_t n) { n--; strncpy(dest, src.c_str(), n); dest[n] = 0; }

std::vector<std::string> split(const std::string &s, char delim);

bool split_config_string(const std::string &str, std::map<std::string, std::string> &smap);

std::string getJFFS2MountPoint(int mtdPos);
std::string Lang2ISO639_1(std::string &lang);
std::string readLink(std::string lnk);

int getpidof(const char *process);
std::string filehash(const char *file);
std::string get_path(const char *path);
inline bool file_exists(const std::string file) { return file_exists(file.c_str()); }

std::string readFile(std::string file);

std::string iso_8859_1_to_utf8(std::string &str);
bool utf8_check_is_valid(const std::string &str);

std::string randomString(unsigned int length = 10);
std::string randomFile(std::string suffix = "tmp", std::string directory = "/tmp", unsigned int length = 10);
std::string downloadUrlToRandomFile(std::string url, std::string directory = "/tmp", unsigned int length = 10, unsigned int timeout = 1);
std::string downloadUrlToLogo(std::string url, std::string directory = "/tmp", t_channel_id channel_id = 0, unsigned int timeout = 1);

// curl
size_t CurlWriteToString(void *ptr, size_t size, size_t nmemb, void *data);

std::string encodeUrl(std::string txt);
std::string decodeUrl(std::string url);

/* The proxy of the settings as the address the programs Neutrino starts read
   out of http_proxy; empty without a server. */
std::string proxyAddress(const std::string &server, const std::string &user, const std::string &password);
/* Puts that address into the environment, or takes it out without a server.
   The box itself is asked without the proxy: no_proxy names it, unless the
   environment brought a no_proxy or NO_PROXY of its own. */
void exportProxySettings();

bool getUrl(std::string &url, std::string &answer, const std::string userAgent = AGENT, unsigned int timeout = 60);

/* The most bytes downloadUrl and downloadListedUrl write for one download, by
   kind: a picture (channel logo, cover, poster), a channel list or any other
   file, and a guide. Most of them go to /tmp, which is held in memory on a
   receiver; a cover can go beside its recording. */
const uint64_t DOWNLOAD_LIMIT_IMAGE = 8ULL << 20;
const uint64_t DOWNLOAD_LIMIT_LIST = 64ULL << 20;
const uint64_t DOWNLOAD_LIMIT_GUIDE = 256ULL << 20;

/* Fetches url into file. The download is written into a file of its own
   beside file and renamed into place once complete: until then file holds
   what it held, a download that fails leaves it so, and a file that is a
   symbolic link is replaced by the download, not written through. A download
   longer than limit bytes fails, whether the server announces its length or
   not. */
bool downloadUrl(std::string url, std::string file, const std::string userAgent = AGENT, unsigned int timeout = 60,
		 uint64_t limit = DOWNLOAD_LIMIT_LIST);

/* Fetches an address a channel list names, a logo or a guide source, into
   file, written as downloadUrl writes it. The box fetches these by itself,
   so the list decides where it connects: such a fetch takes http and https
   only, connects to no address of this machine (checked for every address
   curl connects to, so a name that resolves to this machine counts as well)
   and to no proxy, not even one the environment names. If curl does not
   take the check of each connection, or the empty proxy for a reason other
   than being built without proxies, nothing is fetched. refused, where
   given, comes back true only when the fetch failed and these rules stopped
   it; each such failure logs a line that ends in
   "[downloadListedUrl] refused (protocol|address): <address>", with a
   control character of the address written as \xNN and a long address cut
   off with "...". limit is the one of downloadUrl. */
bool downloadListedUrl(const std::string &url, const std::string &file, const std::string &userAgent,
		       unsigned int timeout, bool *refused = NULL, uint64_t limit = DOWNLOAD_LIMIT_LIST);

/* Whether addr, a numeric address as text, is this machine for a listed
   fetch: 127.0.0.0/8, 0.0.0.0/8, ::/96 (unspecified, loopback and the IPv4
   compatible form), any of these in the IPv4 mapped form, and every address
   in own. An IPv6 zone is ignored. An empty text, one with a null byte and
   one that is no address count as this machine. */
bool listedFetchIsThisMachine(const std::string &addr, const std::vector<std::string> &own);

/* For the unit tests: the addresses in addrs take the place of everything
   that counts as this machine (an empty list counts none), NULL restores the
   rule. The rule about the form of an address and the one about proxies
   stay. Set while no listed fetch runs. */
void setListedFetchRefusedForTest(const std::vector<std::string> *addrs);
// For the unit tests: the connections listed fetches have refused so far.
unsigned listedFetchRefusalsForTest();

bool isDigitWord(std::string str);

time_t GetBuildTime();
int getBoxMode();
int getActivePartition();
bool getDefaultNetworkInterface(std::string &ifname, bool prefer_route = true);

std::string GetSpecialName(std::string NormalName);
#endif
