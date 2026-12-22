/*
 * test_satipfiles.cpp - the files of a SAT>IP server
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, files, tests)
 *
 * License: GPL-2.0-or-later
 *
 * Every case works in a folder of its own under /tmp.
 */

#include "support/catch.hpp"

#include <driver/satip/satipfiles.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

using namespace satip;

namespace
{

const unsigned char kRnd[16] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
				 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff };

Hw hw(const std::string &name, unsigned char last)
{
	Hw h;
	h.name = name;
	const unsigned char mac[6] = { 0x00, 0x1d, 0xec, 0x0a, 0x0b, last };
	memcpy(h.mac, mac, sizeof(mac));
	return h;
}

std::vector<Hw> hws(const Hw *a = NULL, const Hw *b = NULL)
{
	std::vector<Hw> v;
	if (a) v.push_back(*a);
	if (b) v.push_back(*b);
	return v;
}

// 8-4-4-4-12 in lower case hex.
bool uuidForm(const std::string &u)
{
	if (u.size() != 36)
		return false;
	for (size_t i = 0; i < u.size(); ++i)
	{
		const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
		const bool hex = (u[i] >= '0' && u[i] <= '9') || (u[i] >= 'a' && u[i] <= 'f');
		if (dash ? u[i] != '-' : !hex)
			return false;
	}
	return true;
}

const Hw kEth = hw("eth0", 0x01);
const Hw kWlan = hw("wlan0", 0x02);

int removeEntry(const char *path, const struct stat *, int, struct FTW *)
{
	return remove(path);
}

// A folder of its own for a case, gone with it.
struct Dir
{
	std::string path, state, access;

	Dir()
	{
		char dir[] = "/tmp/test_satipfiles_XXXXXX";
		REQUIRE(mkdtemp(dir) != NULL);
		path = dir;
		state = path + "/satip_server.state";
		access = path + "/satip_access.list";
	}
	~Dir()
	{
		chmod(path.c_str(), 0700);
		nftw(path.c_str(), removeEntry, 16, FTW_DEPTH | FTW_PHYS);
	}
};

std::string readFile(const std::string &path)
{
	std::string text;
	FILE *f = fopen(path.c_str(), "rb");
	if (!f)
		return "?";
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		text.append(buf, n);
	fclose(f);
	return text;
}

void writeFile(const std::string &path, const std::string &text, mode_t mode = 0600)
{
	FILE *f = fopen(path.c_str(), "wb");
	REQUIRE(f != NULL);
	REQUIRE(fwrite(text.data(), 1, text.size(), f) == text.size());
	REQUIRE(fclose(f) == 0);
	REQUIRE(chmod(path.c_str(), mode) == 0);
}

// The names in a folder, without the two every folder has.
size_t entries(const std::string &dir)
{
	size_t n = 0;
	DIR *d = opendir(dir.c_str());
	REQUIRE(d != NULL);
	while (struct dirent *e = readdir(d))
		n += std::string(e->d_name) != "." && std::string(e->d_name) != "..";
	closedir(d);
	return n;
}

struct stat statOf(const std::string &path)
{
	struct stat st;
	memset(&st, 0, sizeof(st));
	REQUIRE(lstat(path.c_str(), &st) == 0);
	return st;
}

bool same(const State &a, const State &b)
{
	return a.uuid == b.uuid && a.hw == b.hw && a.boot == b.boot;
}

State someState(unsigned boot)
{
	State s;
	identify(s, hws(&kEth, &kWlan), kRnd);
	s.boot = boot;
	return s;
}

// Whether the running kernel takes O_PATH: one that does not leaves the flag out of what it opened.
bool kernelHasOPath()
{
#ifdef O_PATH
	const int fd = open(".", O_PATH | O_CLOEXEC);
	if (fd < 0)
		return false;
	const int flags = fcntl(fd, F_GETFL);
	close(fd);
	return flags >= 0 && (flags & O_PATH) != 0;
#else
	return false;
#endif
}

// Two devices, one of them allowed.
AccessList someList()
{
	AccessList l;
	l.seen("hw:02005e100001", "192.0.2.10", "TestPlayer/2.1", -1, 1798000000);
	l.seen("ip:192.0.2.20", "192.0.2.20", "", -1, 1798000000);
	l.decide("hw:02005e100001", Allowed);
	return l;
}

// Bytes as a picture has them, different for each i.
std::string picture(int i, size_t size)
{
	std::string data(size, '\0');
	for (size_t at = 0; at < size; ++at)
		data[at] = (char) ((at * 7 + i * 31) & 0xff);
	return data;
}

} // namespace

TEST_CASE("the state file is read back as it was stored, for its owner only", "[driver][satipfiles]")
{
	Dir d;
	const State s = someState(41);

	// Nothing of the mode is left to the mask of the program.
	const mode_t mask = umask(0);
	const bool stored = storeState(d.state, s);
	umask(mask);
	REQUIRE(stored);

	const struct stat st = statOf(d.state);
	REQUIRE(S_ISREG(st.st_mode));
	REQUIRE((st.st_mode & 07777) == 0600);
	REQUIRE(readFile(d.state) == writeState(s));
	// Nothing is left beside it.
	REQUIRE(entries(d.path) == 1);

	State back;
	back.uuid = "x";
	REQUIRE(loadState(d.state, back));
	REQUIRE(same(back, s));
}

TEST_CASE("a stored state takes the place of the one before", "[driver][satipfiles]")
{
	Dir d;
	REQUIRE(storeState(d.state, someState(1)));
	REQUIRE(storeState(d.state, someState(2)));
	State back;
	REQUIRE(loadState(d.state, back));
	REQUIRE(back.boot == 2);
	REQUIRE(entries(d.path) == 1);

	// A file others may read becomes one of the owner only.
	writeFile(d.state, "old", 0644);
	REQUIRE(storeState(d.state, someState(3)));
	REQUIRE((statOf(d.state).st_mode & 07777) == 0600);
	REQUIRE(readFile(d.state) == writeState(someState(3)));

	// What a store that was cut short left behind is in no one's way.
	writeFile(d.state + ".new", "half a state and more text than a state has", 0644);
	REQUIRE(storeState(d.state, someState(4)));
	REQUIRE((statOf(d.state).st_mode & 07777) == 0600);
	REQUIRE(readFile(d.state) == writeState(someState(4)));
	REQUIRE(entries(d.path) == 1);

	// A link in the place of the new file is not written through.
	const std::string other = d.path + "/other";
	writeFile(other, "untouched");
	REQUIRE(symlink(other.c_str(), (d.state + ".new").c_str()) == 0);
	REQUIRE(storeState(d.state, someState(5)));
	REQUIRE(readFile(other) == "untouched");
	REQUIRE(S_ISREG(statOf(d.state).st_mode));
	REQUIRE(readFile(d.state) == writeState(someState(5)));
	REQUIRE(entries(d.path) == 2);
}

TEST_CASE("a state that cannot be stored leaves the file as it was", "[driver][satipfiles]")
{
	Dir d;
	// No folder to write to.
	REQUIRE_FALSE(storeState(d.path + "/none/satip_server.state", someState(1)));
	REQUIRE(entries(d.path) == 0);

	// A folder in the place of the file: the new file does not stay.
	REQUIRE(mkdir(d.state.c_str(), 0700) == 0);
	REQUIRE_FALSE(storeState(d.state, someState(1)));
	REQUIRE(S_ISDIR(statOf(d.state).st_mode));
	REQUIRE(entries(d.path) == 1);
	REQUIRE(rmdir(d.state.c_str()) == 0);

	// A folder that takes no new file. The system's user may write anywhere.
	if (geteuid() != 0)
	{
		REQUIRE(storeState(d.state, someState(7)));
		REQUIRE(chmod(d.path.c_str(), 0500) == 0);
		REQUIRE_FALSE(storeState(d.state, someState(8)));
		State back;
		REQUIRE(loadState(d.state, back));
		REQUIRE(back.boot == 7);
		REQUIRE(chmod(d.path.c_str(), 0700) == 0);
		REQUIRE(entries(d.path) == 1);
	}
}

TEST_CASE("a state whose new name cannot be put on the disk is told as not stored", "[driver][satipfiles]")
{
	// The system's user may open any folder.
	if (geteuid() == 0)
		return;
	Dir d;
	REQUIRE(storeState(d.state, someState(7)));
	// A folder that takes the file and cannot be opened.
	REQUIRE(chmod(d.path.c_str(), 0300) == 0);
	REQUIRE_FALSE(storeState(d.state, someState(8)));
	REQUIRE(chmod(d.path.c_str(), 0700) == 0);
	// The file holds the new state all the same, and nothing else is left.
	State back;
	REQUIRE(loadState(d.state, back));
	REQUIRE(back.boot == 8);
	REQUIRE(entries(d.path) == 1);
}

TEST_CASE("what is no state file is not read", "[driver][satipfiles]")
{
	Dir d;
	State s = someState(5);
	REQUIRE_FALSE(loadState(d.state, s));
	REQUIRE(s.uuid.empty());
	REQUIRE(s.hw.empty());
	REQUIRE(s.boot == 0);

	writeFile(d.state, "no state\n");
	s = someState(5);
	REQUIRE_FALSE(loadState(d.state, s));
	REQUIRE(s.uuid.empty());
	REQUIRE(s.boot == 0);

	// A state as long as a file may be, and one byte more.
	std::string longest = writeState(someState(9));
	longest += "later=" + std::string(kMaxStateFile - longest.size() - 7, 'x') + "\n";
	REQUIRE(longest.size() == kMaxStateFile);
	writeFile(d.state, longest);
	REQUIRE(loadState(d.state, s));
	REQUIRE(same(s, someState(9)));
	writeFile(d.state, longest + "\n");
	REQUIRE_FALSE(loadState(d.state, s));
	REQUIRE(s.uuid.empty());

	// A folder and a pipe under the name: neither is read or waited for.
	REQUIRE(unlink(d.state.c_str()) == 0);
	REQUIRE(mkdir(d.state.c_str(), 0700) == 0);
	REQUIRE_FALSE(loadState(d.state, s));
	REQUIRE(rmdir(d.state.c_str()) == 0);
	REQUIRE(mkfifo(d.state.c_str(), 0600) == 0);
	REQUIRE_FALSE(loadState(d.state, s));
}

TEST_CASE("a box keeps its uuid over its runs and counts each announcement", "[driver][satipfiles]")
{
	Dir d;
	State first;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, true, true, first));
	REQUIRE(uuidForm(first.uuid));
	REQUIRE(first.hw.size() == 1);
	REQUIRE(first.boot == 1);
	REQUIRE(readFile(d.state) == writeState(first));

	// The next runs, with other random bytes at hand.
	const unsigned char other[16] = { 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9 };
	State second;
	REQUIRE(startState(d.state, hws(&kEth), other, true, true, second));
	REQUIRE(second.uuid == first.uuid);
	REQUIRE(second.boot == 2);
	State third;
	third.uuid = "stale";
	third.boot = 77;
	REQUIRE(startState(d.state, hws(&kEth), other, true, true, third));
	REQUIRE(third.uuid == first.uuid);
	REQUIRE(third.boot == 3);
	REQUIRE(readFile(d.state) == writeState(third));

	// A run that announces nothing counts nothing and writes nothing.
	const ino_t before = statOf(d.state).st_ino;
	State silent;
	REQUIRE(startState(d.state, hws(&kEth), other, false, true, silent));
	REQUIRE(same(silent, third));
	REQUIRE(statOf(d.state).st_ino == before);

	// An address that came is written down, also by a run that announces nothing.
	State more;
	REQUIRE(startState(d.state, hws(&kEth, &kWlan), other, false, true, more));
	REQUIRE(more.uuid == first.uuid);
	REQUIRE(more.hw.size() == 2);
	REQUIRE(more.boot == 3);
	REQUIRE(readFile(d.state) == writeState(more));
	REQUIRE(statOf(d.state).st_ino != before);

	// The announcements of a run after its first.
	REQUIRE(nextAnnouncement(d.state, more));
	REQUIRE(more.boot == 4);
	REQUIRE(readFile(d.state) == writeState(more));
	more.boot = 2147483647;
	REQUIRE(nextAnnouncement(d.state, more));
	REQUIRE(more.boot == 1);
	State back;
	REQUIRE(loadState(d.state, back));
	REQUIRE(same(back, more));
}

TEST_CASE("a box that cannot write its state down still has one for the run", "[driver][satipfiles]")
{
	Dir d;
	const std::string nowhere = d.path + "/none/satip_server.state";
	State a, b;
	REQUIRE_FALSE(startState(nowhere, hws(&kEth), kRnd, true, true, a));
	REQUIRE_FALSE(startState(nowhere, hws(&kEth), kRnd, true, true, b));
	// The uuid follows the hardware, so it is the same every time.
	REQUIRE(uuidForm(a.uuid));
	REQUIRE(a.uuid == b.uuid);
	REQUIRE(a.boot == 1);
	REQUIRE(b.boot == 1);

	REQUIRE_FALSE(nextAnnouncement(nowhere, a));
	REQUIRE(a.boot == 2);
	REQUIRE(entries(d.path) == 0);

	// A file that holds no state gives way to a new one.
	writeFile(d.state, "uuid=x\nhw=\nboot=4\n");
	State c;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, false, true, c));
	REQUIRE(c.uuid == a.uuid);
	REQUIRE(c.boot == 0);
	REQUIRE(readFile(d.state) == writeState(c));
}

TEST_CASE("a count the file did not take does not come again when the server starts anew", "[driver][satipfiles]")
{
	Dir d;
	State s;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, true, true, s));
	REQUIRE(s.boot == 1);

	// The file takes nothing new: a folder is in the way of the new file.
	REQUIRE(mkdir((d.state + ".new").c_str(), 0700) == 0);
	REQUIRE_FALSE(nextAnnouncement(d.state, s));
	REQUIRE(s.boot == 2);
	// The server stops and starts in the same program, which still holds the state.
	REQUIRE_FALSE(startState(d.state, hws(&kEth), kRnd, true, false, s));
	REQUIRE(s.boot == 3);
	State file;
	REQUIRE(loadState(d.state, file));
	REQUIRE(file.boot == 1);

	// The file takes it again: a start that announces nothing writes down what the program holds.
	REQUIRE(rmdir((d.state + ".new").c_str()) == 0);
	REQUIRE(startState(d.state, hws(&kEth), kRnd, false, false, s));
	REQUIRE(s.boot == 3);
	REQUIRE(readFile(d.state) == writeState(s));
	// What the file holds already is not written once more.
	const ino_t before = statOf(d.state).st_ino;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, false, true, s));
	REQUIRE(statOf(d.state).st_ino == before);

	// Without the file the program's state counts as well.
	REQUIRE(unlink(d.state.c_str()) == 0);
	REQUIRE(startState(d.state, hws(&kEth), kRnd, true, true, s));
	REQUIRE(s.boot == 4);
	REQUIRE(readFile(d.state) == writeState(s));

	// A file that names another box is the state from then on.
	State other;
	identify(other, hws(&kWlan), kRnd);
	other.boot = 40;
	REQUIRE(other.uuid != s.uuid);
	REQUIRE(storeState(d.state, other));
	REQUIRE(startState(d.state, hws(&kWlan), kRnd, true, true, s));
	REQUIRE(s.uuid == other.uuid);
	REQUIRE(s.boot == 41);
}

TEST_CASE("a count goes on where the file still names another box", "[driver][satipfiles]")
{
	Dir d;
	// The file of another box, and it takes nothing new: a folder is in the way of the new file.
	State other;
	identify(other, hws(&kWlan), kRnd);
	other.boot = 40;
	REQUIRE(storeState(d.state, other));
	REQUIRE(mkdir((d.state + ".new").c_str(), 0700) == 0);

	State s;
	REQUIRE_FALSE(startState(d.state, hws(&kEth), kRnd, true, true, s));
	REQUIRE(s.uuid != other.uuid);
	REQUIRE(s.boot == 41);
	const std::string uuid = s.uuid;
	// The server starts anew in the same program: the file leads to the uuid the program holds.
	REQUIRE_FALSE(startState(d.state, hws(&kEth), kRnd, true, false, s));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.boot == 42);
	REQUIRE_FALSE(startState(d.state, hws(&kEth), kRnd, false, false, s));
	REQUIRE(s.boot == 42);
	REQUIRE(readFile(d.state) == writeState(other));

	// The file takes it again.
	REQUIRE(rmdir((d.state + ".new").c_str()) == 0);
	REQUIRE(startState(d.state, hws(&kEth), kRnd, true, false, s));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.boot == 43);
	REQUIRE(readFile(d.state) == writeState(s));
}

TEST_CASE("an address the file did not take still stands for the box when the server starts anew",
	  "[driver][satipfiles]")
{
	Dir d;
	State s;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, true, true, s));
	const std::string uuid = s.uuid;
	// A second address comes, and the file takes nothing new: a folder is in the way of the new file.
	REQUIRE(mkdir((d.state + ".new").c_str(), 0700) == 0);
	REQUIRE_FALSE(startState(d.state, hws(&kEth, &kWlan), kRnd, true, true, s));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.hw.size() == 2);
	REQUIRE(s.boot == 2);
	// The first address is gone. The file names it alone; the program knows the one that is left.
	REQUIRE_FALSE(startState(d.state, hws(&kWlan), kRnd, true, false, s));
	REQUIRE(s.uuid == uuid);
	REQUIRE(s.hw.size() == 2);
	REQUIRE(s.boot == 3);

	// The file takes it again, and a later program finds the box in it.
	REQUIRE(rmdir((d.state + ".new").c_str()) == 0);
	REQUIRE(startState(d.state, hws(&kWlan), kRnd, false, false, s));
	REQUIRE(readFile(d.state) == writeState(s));
	State later;
	REQUIRE(startState(d.state, hws(&kWlan), kRnd, true, true, later));
	REQUIRE(later.uuid == uuid);
	REQUIRE(later.boot == 4);
}

TEST_CASE("a state that was not written for good is written again when the server starts anew",
	  "[driver][satipfiles]")
{
	// The system's user may open any folder.
	if (geteuid() == 0)
		return;
	Dir d;
	State s;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, true, true, s));
	// A folder that takes the file and cannot be opened: the file holds the count under a name not on the disk.
	REQUIRE(chmod(d.path.c_str(), 0300) == 0);
	REQUIRE_FALSE(nextAnnouncement(d.state, s));
	REQUIRE(s.boot == 2);
	// A start that announces nothing finds what it holds in the file, and still has it to write.
	REQUIRE_FALSE(startState(d.state, hws(&kEth), kRnd, false, false, s));
	REQUIRE(chmod(d.path.c_str(), 0700) == 0);
	REQUIRE(readFile(d.state) == writeState(s));

	const ino_t before = statOf(d.state).st_ino;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, false, false, s));
	REQUIRE(statOf(d.state).st_ino != before);
	REQUIRE(s.boot == 2);
	REQUIRE(readFile(d.state) == writeState(s));
	REQUIRE(entries(d.path) == 1);
	// Written for good, it is not written once more.
	const ino_t after = statOf(d.state).st_ino;
	REQUIRE(startState(d.state, hws(&kEth), kRnd, false, true, s));
	REQUIRE(statOf(d.state).st_ino == after);
}

TEST_CASE("the icons are read from their folder, each under its path", "[driver][satipfiles]")
{
	Dir d;
	for (int i = 0; i < kIcons; ++i)
		writeFile(d.path + "/" + kIconFiles[i], picture(i, 1000 + i));
	writeFile(d.path + "/other.png", "not an icon");

	std::vector<Icon> icons(1);
	icons[0].path = "/stale";
	loadIcons(d.path, icons);
	REQUIRE(icons.size() == (size_t) kIcons);
	for (int i = 0; i < kIcons; ++i)
	{
		INFO(kIconFiles[i]);
		REQUIRE(icons[i].path == kIconPaths[i]);
		REQUIRE(icons[i].type == iconType(kIconPaths[i]));
		REQUIRE(icons[i].data == picture(i, 1000 + i));
	}
}

TEST_CASE("an icon that is missing, empty or too large is left out", "[driver][satipfiles]")
{
	Dir d;
	// The largest an icon may be, one byte more, nothing at all, and none.
	writeFile(d.path + "/" + kIconFiles[0], picture(0, kMaxIcon));
	writeFile(d.path + "/" + kIconFiles[1], picture(1, kMaxIcon + 1));
	writeFile(d.path + "/" + kIconFiles[2], "");

	std::vector<Icon> icons;
	loadIcons(d.path, icons);
	REQUIRE(icons.size() == 1);
	REQUIRE(icons[0].path == kIconPaths[0]);
	REQUIRE(icons[0].data == picture(0, kMaxIcon));

	// A folder under the name of an icon.
	REQUIRE(mkdir((d.path + "/" + kIconFiles[3]).c_str(), 0700) == 0);
	loadIcons(d.path, icons);
	REQUIRE(icons.size() == 1);

	// No folder of icons.
	loadIcons(d.path + "/none", icons);
	REQUIRE(icons.empty());
}

TEST_CASE("the list of devices is read back as it was stored, for its owner only", "[driver][satipfiles]")
{
	Dir d;
	const AccessList l = someList();

	// Nothing of the mode is left to the mask of the program.
	const mode_t mask = umask(0);
	const bool stored = storeAccess(d.access, l);
	umask(mask);
	REQUIRE(stored);

	const struct stat st = statOf(d.access);
	REQUIRE(S_ISREG(st.st_mode));
	REQUIRE((st.st_mode & 07777) == 0600);
	REQUIRE(readFile(d.access) == l.write());
	REQUIRE(entries(d.path) == 1);

	AccessList back;
	unsigned skipped = 9;
	REQUIRE(loadAccess(d.access, back, skipped));
	REQUIRE(skipped == 0);
	REQUIRE(back.entries().size() == 2);
	REQUIRE(back.write() == l.write());
}

TEST_CASE("a stored list of devices takes the place of the one before", "[driver][satipfiles]")
{
	Dir d;
	const AccessList l = someList();

	// A file others may read becomes one of the owner only.
	writeFile(d.access, "old", 0644);
	REQUIRE(storeAccess(d.access, l));
	REQUIRE((statOf(d.access).st_mode & 07777) == 0600);
	REQUIRE(readFile(d.access) == l.write());

	// What a store that was cut short left behind is in no one's way.
	writeFile(d.access + ".new", "half a list", 0644);
	REQUIRE(storeAccess(d.access, AccessList()));
	REQUIRE(readFile(d.access) == AccessList().write());
	REQUIRE(entries(d.path) == 1);
}

TEST_CASE("a list of devices that cannot be stored leaves the file as it was", "[driver][satipfiles]")
{
	Dir d;
	const AccessList l = someList();
	// No folder to write to.
	REQUIRE_FALSE(storeAccess(d.path + "/none/satip_access.list", l));
	REQUIRE(entries(d.path) == 0);

	// A folder that takes no new file. The system's user may write anywhere.
	if (geteuid() != 0)
	{
		REQUIRE(storeAccess(d.access, l));
		REQUIRE(chmod(d.path.c_str(), 0500) == 0);
		REQUIRE_FALSE(storeAccess(d.access, AccessList()));
		REQUIRE(chmod(d.path.c_str(), 0700) == 0);
		REQUIRE(readFile(d.access) == l.write());
		REQUIRE(entries(d.path) == 1);
	}
}

TEST_CASE("no file is an empty list of devices, a file that is no list is told", "[driver][satipfiles]")
{
	Dir d;
	unsigned skipped = 9;
	AccessList l = someList();
	REQUIRE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());
	REQUIRE(skipped == 0);
	// Nor a folder the file could be in.
	l = someList();
	REQUIRE(loadAccess(d.path + "/none/satip_access.list", l, skipped));
	REQUIRE(l.entries().empty());

	writeFile(d.access, "no list\n");
	l = someList();
	REQUIRE_FALSE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());

	// A list as long as a file may be, and one byte more.
	std::string longest = someList().write();
	longest += "later\t" + std::string(kMaxAccessFile - longest.size() - 7, 'x') + "\n";
	REQUIRE(longest.size() == kMaxAccessFile);
	writeFile(d.access, longest);
	REQUIRE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().size() == 2);
	REQUIRE(l.write() == longest);
	writeFile(d.access, longest + "\n");
	REQUIRE_FALSE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());

	// A line about a device that is not right is passed over and counted.
	writeFile(d.access, someList().write() + "client\tnonsense\n");
	REQUIRE(loadAccess(d.access, l, skipped));
	REQUIRE(skipped == 1);
	REQUIRE(l.entries().size() == 2);
}

TEST_CASE("a pipe under the name of the list of devices is not read, nor opened where the kernel has O_PATH",
	  "[driver][satipfiles]")
{
	Dir d;
	REQUIRE(mkfifo(d.access.c_str(), 0600) == 0);
	// The other end with something in it: an open or a read that waited for either comes back.
	const int writer = open(d.access.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
	REQUIRE(writer >= 0);
	REQUIRE(write(writer, "x\n", 2) == 2);
	// Tells every open of the pipe from here on, however short.
	const int watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	REQUIRE(watch >= 0);
	REQUIRE(inotify_add_watch(watch, d.access.c_str(), IN_OPEN) >= 0);

	unsigned skipped = 9;
	AccessList l = someList();
	const bool loaded = loadAccess(d.access, l, skipped);
	char events[256];
	const ssize_t told = read(watch, events, sizeof(events));
	const int told_errno = errno;

	// The watch does tell an open: this one. What was written is still there.
	const int reader = open(d.access.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	const ssize_t told_then = read(watch, events, sizeof(events));
	char left[8];
	const ssize_t unread = reader >= 0 ? read(reader, left, sizeof(left)) : -1;
	if (reader >= 0)
		close(reader);
	close(watch);
	close(writer);

	REQUIRE_FALSE(loaded);
	REQUIRE(l.entries().empty());
	REQUIRE(reader >= 0);
	REQUIRE(told_then >= (ssize_t) sizeof(struct inotify_event));
	REQUIRE(unread == 2);
	// A kernel without O_PATH opens the pipe to learn what it is.
	if (!kernelHasOPath())
		return;
	REQUIRE(told == -1);
	REQUIRE(told_errno == EAGAIN);
}

TEST_CASE("a link to nothing under the name of the list of devices is no missing list", "[driver][satipfiles]")
{
	Dir d;
	unsigned skipped = 9;
	AccessList l = someList();
	// Nothing under the name: the box has no list yet.
	REQUIRE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());
	// Nor where a folder on the way is not there.
	l = someList();
	REQUIRE(loadAccess(d.path + "/none/access", l, skipped));
	REQUIRE(l.entries().empty());

	// A link whose target is not there: a list that cannot be read.
	const std::string target = d.path + "/target";
	l = someList();
	REQUIRE(symlink(target.c_str(), d.access.c_str()) == 0);
	REQUIRE_FALSE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());

	// With its target the list is read through the link.
	writeFile(target, someList().write());
	REQUIRE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().size() == 2);
	REQUIRE(unlink(target.c_str()) == 0);
}

TEST_CASE("what is no file under the name of the list of devices is not read", "[driver][satipfiles]")
{
	Dir d;
	unsigned skipped = 9;
	AccessList l = someList();

	REQUIRE(mkdir(d.access.c_str(), 0700) == 0);
	REQUIRE_FALSE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());
	REQUIRE(skipped == 0);
	REQUIRE(rmdir(d.access.c_str()) == 0);

	// A pipe is not waited for.
	l = someList();
	REQUIRE(mkfifo(d.access.c_str(), 0600) == 0);
	REQUIRE_FALSE(loadAccess(d.access, l, skipped));
	REQUIRE(l.entries().empty());
	REQUIRE(unlink(d.access.c_str()) == 0);

	// A device that would hand out a list is not asked for one.
	const std::string source = d.path + "/source";
	writeFile(source, someList().write());
	REQUIRE(loadAccess(source, l, skipped));
	REQUIRE(l.entries().size() == 2);
	const int master = posix_openpt(O_RDWR | O_NOCTTY);
	if (master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0)
	{
		const char *slave = ptsname(master);
		REQUIRE(slave != NULL);
		// What is written to the one end can be read at the other.
		const std::string text = someList().write();
		REQUIRE(write(master, text.data(), text.size()) == (ssize_t) text.size());
		REQUIRE(symlink(slave, d.access.c_str()) == 0);
		l = someList();
		REQUIRE_FALSE(loadAccess(d.access, l, skipped));
		REQUIRE(l.entries().empty());
		REQUIRE(unlink(d.access.c_str()) == 0);
	}
	if (master >= 0)
		close(master);

	// A file that may not be read is no list either. The system's user may read anything.
	if (geteuid() != 0)
	{
		writeFile(d.access, someList().write(), 0000);
		l = someList();
		REQUIRE_FALSE(loadAccess(d.access, l, skipped));
		REQUIRE(l.entries().empty());
	}
}

TEST_CASE("a configuration file is read as it is, and one that is not there is empty", "[driver][satipfiles]")
{
	Dir dir;
	const std::string conf = dir.path + "/conf";
	std::string text = "x";
	CHECK(loadConf(conf, text));
	CHECK(text == "");

	const std::string stored = "# a line\n\n0=a:b\n";
	REQUIRE(storeText(conf, stored));
	CHECK(loadConf(conf, text));
	CHECK(text == stored);
	struct stat st;
	REQUIRE(stat(conf.c_str(), &st) == 0);
	CHECK((st.st_mode & 07777) == 0600);

	REQUIRE(storeText(conf, std::string(kMaxConfFile, 'x')));
	CHECK(loadConf(conf, text));
	CHECK(text.size() == kMaxConfFile);
	REQUIRE(storeText(conf, std::string(kMaxConfFile + 1, 'x')));
	CHECK_FALSE(loadConf(conf, text));
	CHECK(text == "");
	CHECK_FALSE(loadConf(dir.path, text));
}
