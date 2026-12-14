//=============================================================================
// YHTTPD
// ystatic : where a request for a file ends up, and whether it may be
// answered without a login
//=============================================================================
#ifndef __yhttpd_ystatic_h__
#define __yhttpd_ystatic_h__

#include <string>
#include <vector>

#include <sys/stat.h>

class CyhookHandler;

namespace ystatic
{

// Where the file a request names lies, in the order the server has always
// looked: the override directory, then the web directory, each also as .gz,
// then, with Y_CONFIG_FEATUE_SENDFILE_CAN_ACCESS_ALL, the name as it stands
// elsewhere on the box: in the hosted folder, or where the test the program
// set (setRawPlaceTest) lets its real path through; without a test, in the
// hosted folder only.
struct Target
{
	enum Origin { NONE, CORE, OVERRIDE, RAW };
	Origin origin;
	std::string file;	// the file to open, as found (for RAW, its real path)
	bool fallback;		// the web directory's index.html for a page path
	Target() : origin(NONE), fallback(false) {}
};

// path and filename as the request's UrlData holds them. A name with a ..
// segment or a NUL in it is found nowhere.
Target resolveName(CyhookHandler *hh, const std::string &path, const std::string &filename);

// Which files outside the web folders a request may read by their own name,
// asked with the real path after every link is followed and with the
// address the request came from (UrlData["clientaddr"]). Set once by the
// program that runs the server; until then, and in a server without one,
// no such file goes out.
typedef bool (*RawPlaceTest)(const std::string &real, const std::string &client);
void setRawPlaceTest(RawPlaceTest test);

// The rule the box sets: a file inside one of dirs (each taken by its own
// real path; an empty one counts for nothing, and so does one rootRefused
// below refuses as a web folder), or a .png directly in tmp, where the box
// writes the pictures of its screens. For a client on the box itself
// (on_box) also a playlist, .m3u8 or .m3u, directly in tmp: a plugin may
// write one there and hand its address on to a player that reads only over
// HTTP. A file named by its extension alone is none of these. real is a
// real path, as realpath answers it.
bool rawPlaceAllowed(const std::string &real, const std::vector<std::string> &dirs,
		     const std::string &tmp = "/tmp", bool on_box = false);

// Whether the file opened for a RAW target is still one of those places, as
// /proc/self/fd names it after the open: a link swapped in between the test
// and the open does not take the request along. Without /proc, no.
// by_test, where given, says in the same look which rule let the file
// through: true for the program's test, which is asked before the hosted
// folder, and false for the hosted folder alone and for a file that is not
// let through.
bool rawOpenedAllowed(CyhookHandler *hh, int fd, bool *by_test = NULL);

// The request's own file, or, with WebsiteMain.spa_fallback switched on, the
// web directory's index.html for a GET or HEAD whose last path segment has
// no file extension (also one ending in /), that names no file and no
// reserved space: a page of a single-page interface reloaded at its own
// address.
Target resolve(CyhookHandler *hh);

// Whether the decoded URL lies in a space another hook answers or that is
// never open: /api, /control, /cgi-bin, /fb, /y, /hosted, /extensions,
// /login and /logout, each as itself or with anything below it.
bool inReservedSpace(const std::string &url);

// A template of the old pages or a script, by its name (any case, also as
// .gz): such a file is never handed out without a login.
bool templateOrScript(const std::string &name);

// Whether the browser may keep the static answer the handler holds for a day
// instead of asking again (no-cache, which a 304 answers while the file is
// unchanged). Not a page: it names the scripts and styles it loads by their
// version, so an update reaches the browser with the next page it opens. Not a
// script or style named without its version (?v=) either: the pages of an
// extension name the interface's own files that way, and would otherwise go on
// with the copy from before an update for a day.
bool mayBeKept(CyhookHandler *hh);

// Whether the web directory has its own sign-in page, /login.html, that goes
// out without a login (openPublic). Only to that page are browsers sent to
// sign in: a web directory without one (another interface in its place), or
// with only a copy in the override directory, must not send them to a page
// that is itself behind the login.
bool ownLoginPage(CyhookHandler *hh);

// Whether the page the descriptor fd holds (opened by openPublic for target
// t) waits for the login all the same: an HTML page, by the name asked for
// or the file reached, of a web directory that has a login.html of its own
// (in the directory itself; a copy in the override directory keeps the pages
// behind the login), other than the file the sign-in page goes out from. The
// pages of this interface open once somebody signed in, as they did while
// they were templates; their scripts, styles, texts and pictures stay open,
// and so does every file of another interface in the web directory's place,
// which signs in by itself.
bool pageNeedsLogin(CyhookHandler *hh, const Target &t, int fd);

// Whether the opened descriptor fd is a regular file of the web directory:
// inside it as /proc/self/fd names it after every link, not under its
// extensions/, and not unlinked since (an unlinked file has no name left
// that tells what it is). below is that name below the web directory.
bool ownOpened(CyhookHandler *hh, int fd, std::string &below);

// Opens the target and answers the descriptor when the opened file may go
// out without a login, else -1. What is checked is the file actually
// opened, through /proc/self/fd, and not the name: a regular file that came
// from the web directory, lies within it after every link is followed, not
// under its extensions/ (ownOpened), is neither template nor script, and is
// none of the files that hold who may reach the box, by whatever name
// (yprotect). A FIFO is not waited on. The caller sends from this
// descriptor and never opens the name again, so a file swapped for a link
// after the check is not what goes out. Without /proc (a server in a chroot)
// nothing is open.
int openPublic(CyhookHandler *hh, const Target &t);

// Opens name for an answer that sends the file it names wherever it lies, as
// a channel logo does: a regular file, a FIFO not waited on, none of the
// files that hold who may reach the box, and none lying in the places no
// answer is sent out of (yprotect), asked of what was opened; config_ok
// lets the configuration directory through, for a name the program fixes
// there itself. The descriptor, with st read off it, or -1. The caller
// sends from this descriptor and never opens the name again.
int openToSend(const std::string &name, struct stat &st, bool config_ok = false);

// The name as a URL the server's second analyzeURL pass turns back into
// exactly this name: that pass decodes %XX and + and cuts at ?.
std::string reparseSafe(const std::string &name);

// The places no web folder may be, hold or lie in: the configuration
// directory, which holds who may reach the box and the keys of the
// services it uses, and the kernel's trees /proc, /sys and /dev, whose
// files name what the program holds open, an unlinked capture among them.
std::vector<std::string> keptPlaces();

// Why root may not be a web folder (the web directory, the override
// directory or the hosted one), empty where it may: it is not an absolute
// path, has a .. segment, is, holds or lies in one of kept, or is or holds
// /tmp, each taken with every link followed where it is there, as written
// where it is not. A folder below /tmp may be one.
std::string rootRefused(const std::string &root, const std::vector<std::string> &kept);

} // namespace ystatic

#endif // __yhttpd_ystatic_h__
