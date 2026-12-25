/*
	Neutrino-GUI  -   DBoxII-Project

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
	Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA
*/


#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <libmd5sum.h>
#include <system/flashtool.h>
#include <system/fsmounter.h>
#include <system/helpers.h>
#include <system/debug.h>
#include <system/stopsignal.h>
#include <coreapi/backup.h>
#include <eitd/sectionsd.h>
#include <system/progressscale.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <libgen.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/reboot.h>

#include <linux/version.h>

#include <memory>

#include <global.h>
#include <neutrino.h>
#include <driver/display.h>
#include <gui/widget/msgbox.h>

#ifdef ENABLE_LCD4LINUX
#include <driver/lcd4l.h>
#endif

static bool flashVersionHasDigits(const std::string &value, size_t pos, size_t len)
{
	if (pos + len > value.size())
		return false;

	for (size_t i = pos; i < pos + len; i++)
	{
		if (value[i] < '0' || value[i] > '9')
			return false;
	}

	return true;
}

static int flashVersionNumber(const std::string &value, size_t pos, size_t len)
{
	if (!flashVersionHasDigits(value, pos, len))
		return 0;

	return atoi(value.substr(pos, len).c_str());
}

static bool isBadBlock(int fd, uint32_t offset)
{
	loff_t at = offset;
	return ioctl(fd, MEMGETBADBLOCK, &at) != 0;
}

CFlashTool::CFlashTool()
{
	statusViewer = NULL;
	mtdDevice = 	"";
	ErrorMessage = 	"";
}

CFlashTool::~CFlashTool()
{
}

const std::string & CFlashTool::getErrorMessage(void) const
{
	return ErrorMessage;
}

void CFlashTool::setMTDDevice( const std::string & mtddevice )
{
	mtdDevice = mtddevice;
	printf("flashtool.cpp: set mtd device to %s\n", mtddevice.c_str());
}

void CFlashTool::setStatusViewer( CProgressWindow* statusview )
{
	statusViewer = statusview;
}

bool CFlashTool::readFromMTD( const std::string & filename, int globalProgressEnd )
{
	int fd1;

	if(statusViewer)
		statusViewer->showLocalStatus(0);

	if (mtdDevice.empty()) {
		ErrorMessage = "mtd-device not set";
		return false;
	}

	if( (fd = open( mtdDevice.c_str(), O_RDONLY )) < 0 ) {
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENMTD);
		return false;
	}
	if (!getInfo()) {
		close(fd);
		return false;
	}

	if( (fd1 = open( filename.c_str(), O_WRONLY | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR  |  S_IRGRP | S_IWGRP  |  S_IROTH | S_IWOTH)) < 0 ) {
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE);
		close(fd);
		return false;
	}

	mtdimage::Result res = mtdimage::read(partition(), fd1, progressTo(globalProgressEnd));
	close(fd);
	// a file on a network share may name its error only now
	if (close(fd1) != 0 && res.outcome == mtdimage::Done)
		res = mtdimage::Result(mtdimage::ImageFailed, meminfo.size, errno);

	if (res.outcome != mtdimage::Done) {
		// what is there of it is no copy of the partition
		unlink(filename.c_str());
		setError(res.outcome == mtdimage::ImageFailed ? LOCALE_FLASHUPDATE_FILEWRITEFAILED : LOCALE_FLASHUPDATE_READFAILED, res.offset, res.error);
		return false;
	}

	if(statusViewer)
		statusViewer->showLocalStatus(100);

	return true;
}

/* Copies the image to where it is flashed from, and moves the bars while it does.
   A copy that comes up short is a failure rather than something to flash: the
   copy used to be taken as done whatever it wrote, and /tmp running full on the
   way would have left a truncated image to be written to the flash. */
bool CFlashTool::copyImage(const std::string &from, const std::string &to, int globalProgressEnd)
{
	unsigned int globalProgressBegin = 0;

	if (statusViewer)
	{
		statusViewer->showLocalStatus(0);
		globalProgressBegin = statusViewer->getGlobalStatus();
	}

	int in = open(from.c_str(), O_RDONLY);
	if (in < 0)
	{
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE);
		return false;
	}

	struct stat st;
	int64_t total = (fstat(in, &st) == 0) ? (int64_t) st.st_size : 0;

	unlink(to.c_str());
	int out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (out < 0)
	{
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE);
		close(in);
		return false;
	}

	std::vector<char> buf(64 * 1024);
	int64_t done = 0;
	bool ok = true;
	while (ok)
	{
		ssize_t n = read(in, &buf[0], buf.size());
		if (n == 0)
			break;
		if (n < 0)
		{
			ok = (errno == EINTR);
			continue;
		}

		ssize_t written = 0;
		while (ok && written < n)
		{
			ssize_t w = write(out, &buf[written], n - written);
			if (w < 0 && errno == EINTR)
				continue;
			ok = (w > 0);
			if (ok)
				written += w;
		}
		done += written;

		if (statusViewer)
		{
			unsigned int prog = progressPercent(done, total);
			statusViewer->showLocalStatus(prog);
			if (globalProgressEnd != -1)
				statusViewer->showGlobalStatus(progressBetween(globalProgressBegin, globalProgressEnd, prog));
		}
	}

	close(in);
	if (close(out) != 0)
		ok = false;

	if (!ok)
	{
		printf("CFlashTool::copyImage: copy of %s to %s failed after %lld bytes: %s\n", from.c_str(), to.c_str(), (long long) done, strerror(errno));
		unlink(to.c_str());
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE);
		return false;
	}

	if (statusViewer)
	{
		statusViewer->showLocalStatus(100);
		if (globalProgressEnd != -1)
			statusViewer->showGlobalStatus(progressBetween(globalProgressBegin, globalProgressEnd, 100));
	}
	return true;
}

bool CFlashTool::program( const std::string & filename, int globalProgressEndErase, int globalProgressEndFlash )
{
	int fd1;
	ssize_t filesize;

	if(g_settings.epg_save)
		CNeutrinoApp::getInstance()->saveEpg(NeutrinoModes::mode_off);

	if(statusViewer)
		statusViewer->showLocalStatus(0);

	if (mtdDevice.empty()) {
		ErrorMessage = "mtd-device not set";
		return false;
	}

	/* The restart that ends a restore of the settings would come down on the
	   flash: with one under way nothing is written, and none begins now. */
	coreapi::backup::MenuRestore turn;
	if (!turn.taken())
	{
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_RESTORE_RUNNING);
		return false;
	}

	if (!checkRoom(filename))
		return false;

	char buf1[1024];
	memset(buf1, 0, sizeof(buf1));
	strncpy(buf1, filename.c_str(), sizeof(buf1)-1);
	char* dn = dirname(buf1);
	std::string flashfile;

	bool skipCopy = false;
#ifdef BOXMODEL_CST_HD2
	if (strcmp(dn, "/tmp") != 0) {
		uint64_t btotal = 0, bused = 0;
		long bsize = 0;
		if (get_fs_usage("/tmp", btotal, bused, &bsize)) {
			uint64_t fileSize = (uint64_t)file_size(filename.c_str()) / 1024ULL;
			uint64_t backupMaxSize = (int)((btotal - bused) * bsize);
			uint64_t res = 10; // Reserved 10% of available space
			backupMaxSize = (backupMaxSize - ((backupMaxSize * res) / 100ULL)) / 1024ULL;
			if (backupMaxSize < fileSize)
				skipCopy = true;
		}
		else
			skipCopy = true;
	}
#endif

	if ((strcmp(dn, "/tmp") != 0) && !skipCopy) {
		memset(buf1, 0, sizeof(buf1));
		strncpy(buf1, filename.c_str(), sizeof(buf1)-1);
		flashfile = (std::string)"/tmp/" + basename(buf1);
		printf("##### [CFlashTool::program] copy flashfile to %s\n", flashfile.c_str());
		if(statusViewer)
			statusViewer->showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHUPDATE_COPY_IMAGE));
		// The copy gets a fixed share of the bar ahead of whatever the caller
		// left for the erase, as it always has, but now moves through it.
		int globalProgressEndCopy = -1;
		if (statusViewer && globalProgressEndErase != -1)
			globalProgressEndCopy = (int) statusViewer->getGlobalStatus() + 5;
		if (!copyImage(filename, flashfile, globalProgressEndCopy))
			return false;
		sync();
	}
	else
		flashfile = filename;

	// Unmount all NFS & CIFS volumes
	if (!skipCopy) {
		nfs_mounted_once = false;
		CFSMounter::umount();
	}

	if( (fd1 = open( flashfile.c_str(), O_RDONLY )) < 0 ) {
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENFILE);
		return false;
	}

	filesize = (ssize_t)lseek( fd1, 0, SEEK_END);
	lseek( fd1, 0, SEEK_SET);

	if(filesize<=0) {
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_FILEIS0BYTES);
		close(fd1);
		return false;
	}

	if(statusViewer) {
		statusViewer->showLocalStatus(0);
		statusViewer->showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHUPDATE_ENTER_FLASH_SCRIPT)); // UTF-8
	}
	stopDaemons();

	// what the menus work with is gone now, so none of the ways from here leads back to them
	const unsigned int globalProgressBegin = statusViewer ? statusViewer->getGlobalStatus() : 0;
	while (!flash(fd1, filesize, globalProgressEndErase, globalProgressEndFlash))
	{
		CVFD::getInstance()->ShowText("Flash failed");
		if (!askToTryAgain())
			reboot();
		// the next write is the end of a teardown as well
		stopsignal::begin();
		if (statusViewer)
			statusViewer->showGlobalStatus(globalProgressBegin);
	}

	close(fd1);
	return true;
}

/* Erases the partition and writes the whole image to it. */
bool CFlashTool::flash(int image, uint64_t length, int globalProgressEndErase, int globalProgressEndFlash)
{
	// a flash that is only half written starts no system
	std::unique_ptr<stopsignal::Critical> writing(new stopsignal::Critical);

	if(statusViewer) {
		statusViewer->showLocalStatus(0);
		statusViewer->showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHUPDATE_ERASING)); // UTF-8
	}

	if(!erase(globalProgressEndErase))
		return false;

	if(statusViewer) {
		if(globalProgressEndErase!=-1)
			statusViewer->showGlobalStatus(globalProgressEndErase);
		statusViewer->showLocalStatus(0);
		statusViewer->showStatusMessageUTF(g_Locale->getText(LOCALE_FLASHUPDATE_PROGRAMMINGFLASH)); // UTF-8
	}
	CVFD::getInstance()->ShowText("Write Flash");

	if( (fd = open( mtdDevice.c_str(), O_WRONLY )) < 0 ) {
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENMTD);
		return false;
	}

	printf("CFlashTool::flash: write size %d, erase size %d\n", meminfo.writesize, meminfo.erasesize);
	lseek(image, 0, SEEK_SET);
	const mtdimage::Result res = mtdimage::write(image, length, partition(), progressTo(globalProgressEndFlash));
	close(fd);

	switch (res.outcome)
	{
		case mtdimage::Done:
			break;
		case mtdimage::ImageFailed:
			setError(LOCALE_FLASHUPDATE_FILEREADFAILED, res.offset, res.error);
			return false;
		case mtdimage::FlashFailed:
			setError(LOCALE_FLASHUPDATE_WRITEFAILED, res.offset, res.error);
			return false;
		case mtdimage::NoRoom: // blocks went bad since checkRoom()
			setError(LOCALE_FLASHUPDATE_WRITEFAILED, res.offset, ENOSPC);
			return false;
	}

	if(statusViewer)
		statusViewer->showLocalStatus(100);

	CVFD::getInstance()->ShowText("Flash OK.");
	// from here to the restart of the box neither SIGTERM nor SIGINT ends the program
	writing.release();
	return true;
}

/* After a flash that failed: true to write the image again, false to restart
   the box. The services are stopped and the partition is incomplete. */
bool CFlashTool::askToTryAgain()
{
	const std::string text = ErrorMessage + "\n\n" + g_Locale->getText(LOCALE_FLASHUPDATE_WRITE_AGAIN_ASK);
	CMsgBox box(text.c_str(), LOCALE_MESSAGEBOX_ERROR, NEUTRINO_ICON_ERROR, NULL, 500, MSGBOX_MIN_HEIGHT, CMsgBox::mbYes | CMsgBox::mbNo, CMsgBox::mbrYes, DEFAULT_MSGBOX_TEXT_MODE, COL_RED);
	box.setButtonText(CMsgBox::mbYes, LOCALE_FLASHUPDATE_WRITE_AGAIN);
	box.setButtonText(CMsgBox::mbNo, LOCALE_MAINMENU_REBOOT);
	box.setTimeOut(NO_TIMEOUT);
	box.standAlone();

	// the tick asks a player that is gone
	g_RCInput->setTick(NULL, 0);
	// keys pressed during the write are no answer
	g_RCInput->clearRCMsg();

	box.paint();
	box.exec();
	box.hide();
	return box.getResult() == CMsgBox::mbrYes;
}

bool CFlashTool::getInfo()
{
	if (ioctl( fd, MEMGETINFO, &meminfo ) != 0 ) {
		// TODO: localize error message
		ErrorMessage = "can't get mtd-info";
		return false;
	}
	if (meminfo.writesize < 1024)
		meminfo.writesize = 1024;

	isnand = (meminfo.type == MTD_NANDFLASH);
	printf("CFlashTool::getInfo: NAND: %s writesize %d\n", isnand ? "yes" : "no", meminfo.writesize);
	return true;
}

mtdimage::Partition CFlashTool::partition() const
{
	mtdimage::Partition p;
	p.fd = fd;
	p.size = meminfo.size;
	p.erasesize = meminfo.erasesize;
	p.writesize = meminfo.writesize;
	p.bad = isnand ? isBadBlock : NULL;
	return p;
}

/* Moves the bars along with an image, the global one up to globalProgressEnd. */
mtdimage::Progress CFlashTool::progressTo(int globalProgressEnd)
{
	CProgressWindow *viewer = statusViewer;
	if (!viewer)
		return mtdimage::Progress();

	const unsigned int globalProgressBegin = viewer->getGlobalStatus();
	return [viewer, globalProgressBegin, globalProgressEnd](uint64_t done, uint64_t total)
	{
		const unsigned int prog = progressPercent(done, total);
		viewer->showLocalStatus(prog);
		if (globalProgressEnd != -1)
			viewer->showGlobalStatus(progressBetween(globalProgressBegin, globalProgressEnd, prog));
	};
}

/* What failed, where, and why as far as that is known. */
void CFlashTool::setError(neutrino_locale_t what, uint32_t offset, int error)
{
	char where[16];
	snprintf(where, sizeof(where), " (0x%08x", offset);

	ErrorMessage = g_Locale->getText(what);
	ErrorMessage += where;
	if (error)
		ErrorMessage += std::string(": ") + strerror(error);
	ErrorMessage += ")";
	printf("CFlashTool: %s\n", ErrorMessage.c_str());
}

/* An image that does not fit is refused while nothing is stopped or erased. */
bool CFlashTool::checkRoom(const std::string &filename)
{
	if ((fd = open(mtdDevice.c_str(), O_RDONLY)) < 0)
	{
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENMTD);
		return false;
	}
	if (!getInfo())
	{
		close(fd);
		return false;
	}
	const uint64_t room = mtdimage::room(partition());
	close(fd);

	const uint64_t length = file_size(filename.c_str());
	if (length <= room)
		return true;

	char text[500];
	snprintf(text, sizeof(text), g_Locale->getText(LOCALE_FLASHUPDATE_IMAGETOOBIG), (unsigned int) ((length + 1023) / 1024), (unsigned int) (room / 1024));
	ErrorMessage = text;
	return false;
}

void CFlashTool::stopDaemons()
{
#ifdef ENABLE_LCD4LINUX
	if (g_settings.lcd4l_support)
		CLCD4l::getInstance()->StopLCD4l();
#endif
	CNeutrinoApp::getInstance()->stopDaemonsForFlash();
}

bool CFlashTool::erase(int globalProgressEnd)
{
	erase_info_t lerase;
	unsigned int globalProgressBegin = 0;

	if( (fd = open( mtdDevice.c_str(), O_RDWR )) < 0 )
	{
		printf("CFlashTool::erase: cant open %s\n", mtdDevice.c_str());
		ErrorMessage = g_Locale->getText(LOCALE_FLASHUPDATE_CANTOPENMTD);
		return false;
	}

	if (!getInfo()) {
		close(fd);
		return false;
	}

	CVFD::getInstance()->ShowText("Erase Flash");

	if(statusViewer) {
		globalProgressBegin = statusViewer->getGlobalStatus();
		statusViewer->paint();
		statusViewer->showLocalStatus(0);
		statusViewer->showGlobalStatus(globalProgressBegin);
	}

	lerase.length = meminfo.erasesize;

	for (lerase.start = 0; lerase.start < meminfo.size; lerase.start += meminfo.erasesize)
	{
		/* printf( "Erasing %s erase size %x start %x size %x\n",
		                 mtdDevice.c_str(), meminfo.erasesize, lerase.start,
		                 meminfo.size ); */
		unsigned int prog = progressPercent(lerase.start, meminfo.size);
		if (statusViewer)
		{
			statusViewer->showLocalStatus(prog);
			if (globalProgressEnd != -1)
				statusViewer->showGlobalStatus(progressBetween(globalProgressBegin, globalProgressEnd, prog));
		}
		if (isnand) {
			loff_t offset = lerase.start;
			int ret = ioctl(fd, MEMGETBADBLOCK, &offset);
			if (ret > 0) {
				printf("Erasing: bad block at %x, skipping..\n", lerase.start);
				continue;
			}
		}
		if(ioctl( fd, MEMERASE, &lerase) != 0)
		{
			setError(LOCALE_FLASHUPDATE_ERASEFAILED, lerase.start, errno);
			close(fd);
			return false;
		}
		printf( "Erasing %u Kbyte @ 0x%08X -- %2u %% complete.\n", meminfo.erasesize/1024, lerase.start, prog);
	}
	printf("\n");

	close(fd);
	return true;
}
#if 0 
//never used
bool CFlashTool::check_cramfs( const std::string & /*filename*/ )
{
	int retVal =  0; //cramfs_crc( (char*) filename.c_str() );
	printf("flashcheck returned: %d\n", retVal);
	return retVal==1;
}
#endif
#define FROMHEX(c) ((c)>='a' ? (c)-'a'+10 : ((c)>='A' ? (c)-'A'+10 : (c)-'0'))
bool CFlashTool::check_md5( const std::string & filename, const std::string & smd5)
{
	unsigned char md5[16];
	unsigned char omd5[16];

	const char * ptr = smd5.c_str();

	if(strlen(ptr) < 32)
		return false;
//printf("[flashtool] check file %s md5 %s\n", filename.c_str(), ptr);

	for(int i = 0; i < 16; i++)
		omd5[i] = (unsigned char)(FROMHEX(ptr[i*2])*16 + FROMHEX(ptr[i*2+1]));

	md5_file(filename.c_str(), 1, md5);
	if(memcmp(md5, omd5, 16))
		return false;
	return true;
}

void CFlashTool::reboot()
{
	dprintf(DEBUG_NORMAL, "[CFlashTool] [%s - %d] reboot start\n", __func__, __LINE__);
	::reboot(RB_AUTOBOOT);
	dprintf(DEBUG_NORMAL, "[CFlashTool] [%s - %d] reboot returned\n", __func__, __LINE__);
	::exit(0);
}

//-----------------------------------------------------------------------------------------------------------------
CFlashVersionInfo::CFlashVersionInfo(const std::string & _versionString)
{
	std::string versionString = _versionString;
	size_t typePos = std::string::npos;
	size_t versionPos = std::string::npos;
	size_t versionLen = 0;
	size_t yearPos = std::string::npos;
	size_t monthPos = std::string::npos;
	size_t dayPos = std::string::npos;
	size_t hourPos = std::string::npos;
	size_t minutePos = std::string::npos;

	snapshot = '?';
	version = 0;
	strcpy(vstring, "0.00");
	strcpy(date, "00.00.0000");
	strcpy(time, "00:00");
	datetime = 0;

	// Calendar-version stamp with explicit type: SYYYYMMYYYYMMDDHHMM.
	if (versionString.size() >= 19 && flashVersionHasDigits(versionString, 1, 18))
	{
		typePos = 0;
		versionPos = 1;
		versionLen = 6;
		yearPos = 7;
		monthPos = 11;
		dayPos = 13;
		hourPos = 15;
		minutePos = 17;
	}
	// Legacy: SBBBYYYYMMDDHHMM.
	else if (versionString.size() >= 16 && flashVersionHasDigits(versionString, 1, 15))
	{
		typePos = 0;
		versionPos = 1;
		versionLen = 3;
		yearPos = 4;
		monthPos = 8;
		dayPos = 10;
		hourPos = 12;
		minutePos = 14;
	}
	// Builder timestamp without encoded type: YYYYMMDDHHMM[SS].
	else if (versionString.size() >= 12 && flashVersionHasDigits(versionString, 0, 12))
	{
		snapshot = '9';
		versionPos = 0;
		versionLen = 6;
		yearPos = 0;
		monthPos = 4;
		dayPos = 6;
		hourPos = 8;
		minutePos = 10;
	}
	else
	{
		return;
	}

	if (typePos != std::string::npos)
		snapshot = versionString[typePos];

	// human readable version
	if (versionLen == 6)
	{
		vstring[0] = versionString[versionPos];
		vstring[1] = versionString[versionPos + 1];
		vstring[2] = versionString[versionPos + 2];
		vstring[3] = versionString[versionPos + 3];
		vstring[4] = '.';
		vstring[5] = versionString[versionPos + 4];
		vstring[6] = versionString[versionPos + 5];
		vstring[7] = 0;
	}
	else
	{
		vstring[0] = versionString[versionPos];
		vstring[1] = '.';
		vstring[2] = versionString[versionPos + 1];
		vstring[3] = versionString[versionPos + 2];
		vstring[4] = 0;
	}

	version = flashVersionNumber(versionString, versionPos, versionLen);

	// recover date
	struct tm tt;
	memset(&tt, 0, sizeof(tt));
	date[0] = versionString[dayPos];
	date[1] = versionString[dayPos + 1];
	date[2] = '.';
	tt.tm_mday = atoi(&date[0]);

	date[3] = versionString[monthPos];
	date[4] = versionString[monthPos + 1];
	date[5] = '.';
	tt.tm_mon = atoi(&date[3]) - 1;

	date[6] = versionString[yearPos];
	date[7] = versionString[yearPos + 1];
	date[8] = versionString[yearPos + 2];
	date[9] = versionString[yearPos + 3];
	date[10] = 0;
	tt.tm_year = atoi(&date[6]) - 1900;

	// recover time stamp
	time[0] = versionString[hourPos];
	time[1] = versionString[hourPos + 1];
	time[2] = ':';
	tt.tm_hour = atoi(&time[0]);

	time[3] = versionString[minutePos];
	time[4] = versionString[minutePos + 1];
	time[5] = 0;
	tt.tm_min = atoi(&time[3]);
	tt.tm_isdst = -1;

	datetime = mktime(&tt);
}

const char *CFlashVersionInfo::getDate(void) const
{
	return date;
}

const char *CFlashVersionInfo::getTime(void) const
{
	return time;
}

const char *CFlashVersionInfo::getType(bool localized) const
{
	switch (snapshot)
	{
	case '0':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_RELEASE)	: "Release");
	case '1':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_BETA)	: "Beta");
	case '2':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_NIGHTLY)	: "Nightly");
	case '9':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_SELFMADE)	: "Self-made");
	case 'L':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_LOCALE)	: "Locale");
	case 'S':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_SETTINGS)	: "Settings");
	case 'A':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_ADDON)	: "Addon");
	case 'U':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_UPDATE)	: "Update");
	case 'T':
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_TEXT)	: "Text");
	default:
		return (localized ? g_Locale->getText(LOCALE_FLASHUPDATE_TYPE_UNKNOWN)	: "Unknown");
	}
}

int CFlashVersionInfo::getVersion(void) const
{
	return version;
}

const char *CFlashVersionInfo::getVersionString(void) const
{
	return vstring;
}

//-----------------------------------------------------------------------------------------------------------------

CMTDInfo::CMTDInfo()
{
	getPartitionInfo();
}

CMTDInfo::~CMTDInfo()
{
	for(int x=0;x<getMTDCount();x++)
	{
		delete mtdData[x];
	}
	mtdData.clear();
}


CMTDInfo* CMTDInfo::getInstance()
{
	static CMTDInfo* MTDInfo = NULL;

	if(!MTDInfo)
	{
		MTDInfo = new CMTDInfo();
	}
	return MTDInfo;
}

void CMTDInfo::getPartitionInfo()
{
	FILE* fd = fopen("/proc/mtd", "r");
	if(!fd)
	{
		perror("cannot read /proc/mtd");
		return;
	}
	char buf[1000];
	fgets(buf,sizeof(buf),fd);
	while(!feof(fd))
	{
		if(fgets(buf,sizeof(buf),fd)!=NULL)
		{
			char mtdname[50]="";
			int mtdnr=0;
			int mtdsize=0;
			int mtderasesize=0;
			sscanf(buf, "mtd%d: %x %x \"%s\"\n", &mtdnr, &mtdsize, &mtderasesize, mtdname);
			SMTDPartition* tmp = new SMTDPartition;
				tmp->size = mtdsize;
				tmp->erasesize = mtderasesize;
				std::string tmpstr = buf;
				tmp->name = tmpstr.substr( tmpstr.find('\"')+1, tmpstr.rfind('\"')-tmpstr.find('\"')-1);
				sprintf((char*) &buf, "/dev/mtd%d", mtdnr);
				tmp->filename = buf;
			mtdData.push_back(tmp);
		}
	}
	fclose(fd);
}

int CMTDInfo::getMTDCount()
{
	return mtdData.size();
}

std::string CMTDInfo::getMTDName(const int pos)
{
	// TODO: check /proc/mtd specification to determine mtdname encoding

	if (pos >= 0)
		return FILESYSTEM_ENCODING_TO_UTF8_STRING(mtdData[pos]->name);
	return "";
}

std::string CMTDInfo::getMTDFileName(const int pos)
{
	if (pos >= 0)
		return mtdData[pos]->filename;
	return "";
}

int CMTDInfo::getMTDSize(const int pos)
{
	if (pos >= 0)
		return mtdData[pos]->size;
	return 0;
}

int CMTDInfo::getMTDEraseSize(const int pos)
{
	if (pos >= 0)
		return mtdData[pos]->erasesize;
	return 0;
}

int CMTDInfo::findMTDNumber(const std::string & filename)
{
	for(int x=0;x<getMTDCount();x++)
	{
		if(filename == getMTDFileName(x))
		{
			return x;
		}
	}
	return -1;
}

int CMTDInfo::findMTDNumberFromName(const char* name)
{
	for (int i = 0; i < getMTDCount(); i++) {
		if ((std::string)name == getMTDName(i))
			return i;
	}
	return -1;
}

std::string CMTDInfo::getMTDName(const std::string & filename)
{
	return getMTDName( findMTDNumber(filename) );
}

int CMTDInfo::getMTDSize( const std::string & filename )
{
	return getMTDSize( findMTDNumber(filename) );
}

int CMTDInfo::getMTDEraseSize( const std::string & filename )
{
	return getMTDEraseSize( findMTDNumber(filename) );
}

std::string CMTDInfo::findMTDsystem()
{
#ifdef BOXMODEL_CST_HD2
	std::string sysfs = "root0";
#else
	std::string sysfs = "systemFS";
#endif

	for(int i = 0; i < getMTDCount(); i++) {
		if(getMTDName(i) == sysfs) {
printf("systemFS: %d dev %s\n", i, getMTDFileName(i).c_str());
			return getMTDFileName(i);
		}
	}
	return "";
}
