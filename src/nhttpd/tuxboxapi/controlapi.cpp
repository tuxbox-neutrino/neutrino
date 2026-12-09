//=============================================================================
// NHTTPD
// Neutrino ControlAPI
//=============================================================================
#include <config.h>
// C
#include <stdio.h>
#include <stdint.h>
#include <cctype>

// C++
#include <string>
#include <fstream>
#include <map>
#include <vector>
#include <algorithm>
// system
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/vfs.h> // for statfs
#include <mntent.h> // for getmntent
#include <ifaddrs.h> // for getifaddrs
#include <net/if.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <pwd.h>
#include <grp.h>
#include <time.h>
#include <locale.h>
#include <langinfo.h>
#include <dirent.h>
// tuxbox
#include <global.h>
#include <neutrinoMessages.h>
#include <zapit/client/zapittools.h>
#include <zapit/zapit.h>
#include <eitd/sectionsd.h>
#include <configfile.h>
#include <system/configure_network.h>
#include <system/helpers.h>
#include <system/supportinfo.h>
#include <cs_api.h>
#include <gui/plugins.h>//for relodplugins
#include <neutrino.h>
#include <driver/captureguard.h>
#include <driver/display.h>
#include <driver/record.h>
#include <driver/screenshot.h>
#include <gui/rc_lock.h>
#include <httpd/login_bridge.h>
#include <httpd/webconfig.h>
#include <coreapi/backup.h>
#include <coreapi/channels.h>
#include <coreapi/base/accessfiles.h>
#include <coreapi/base/picturestart.h>
#include <coreapi/websources.h>
#include <coreapi/webui.h>
#include <mod_auth.h>
#include <src/tools/rcsim.h> // rcsim.h is located in $(top_builddir)
#include <driver/pictureviewer/pictureviewer.h>
extern CPictureViewer *g_PicViewer;

// yhttpd
#include <yhttpd.h>
#include <ytypes_globals.h>
#include <ylogging.h>
#include <helper.h>
#include <ystatic.h>
#include <yprotect.h>
// nhttpd
#include "neutrinoapi.h"
#include "controlapi.h"
// the counting seam /api/v1/system/legacy-usage answers with
#include <httpd/compat/mount.h>
#include <hardware/video.h>
#include <hardware/audio.h>
#include <zapit/femanager.h>

extern cVideo * videoDecoder;
extern cAudio * audioDecoder;

extern CPlugins *g_Plugins;//for relodplugins
extern CBouquetManager *g_bouquetManager;
extern void yhttpd_reload_config();

#if HAVE_CST_HARDWARE
#ifndef RC_DEVICE
#define RC_DEVICE "/dev/input/nevis_ir"
#endif
#ifndef RC_DEVICE_FALLBACK
#define RC_DEVICE_FALLBACK "/dev/input/event0"
#endif

#elif BOXMODEL_H7
#ifndef RC_DEVICE
#define RC_DEVICE "/dev/input/event2"
#endif
#ifndef RC_DEVICE_FALLBACK
#define RC_DEVICE_FALLBACK "/dev/input/event1"
#endif

#elif BOXMODEL_MULTIBOX || BOXMODEL_MULTIBOXSE || BOXMODEL_OSMIO4K || BOXMODEL_OSMIO4KPLUS
#ifndef RC_DEVICE
#define RC_DEVICE "/dev/input/event0"
#endif
#ifndef RC_DEVICE_FALLBACK
#define RC_DEVICE_FALLBACK "/dev/input/event1"
#endif

#else
#ifndef RC_DEVICE
#define RC_DEVICE "/dev/input/event1"
#endif
#ifndef RC_DEVICE_FALLBACK
#define RC_DEVICE_FALLBACK "/dev/input/event0"
#endif

#endif

//-----------------------------------------------------------------------------
//=============================================================================
// Initialization of static variables
//=============================================================================
std::string CControlAPI::PLUGIN_DIRS[PLUGIN_DIR_COUNT];

static const char *getVersionInfoPath()
{
	if (access(IMAGE_METADATA_FILE, R_OK) == 0)
		return IMAGE_METADATA_FILE;

	return IMAGE_VERSION_FILE;
}

// The most an image's version file may hold to be answered with; the ones
// images carry are around a thousand bytes.
static const size_t VERSION_INFO_MAX = 64 * 1024;

/* The image's version file as an answer, without the lines that hold a
   secret: the file is a list of name=value lines, and one of them can be a
   key (withoutSecretLines). It is opened once, checked on what was opened
   (ystatic::openToSend), read whole and written as text; nothing of it is
   sent by its name. 404 where there is no such file, where it may not go
   out, cannot be read or is longer than VERSION_INFO_MAX. */
static void sendVersionInfo(CyhookHandler *hh)
{
	struct stat statbuf;
	const int fd = ystatic::openToSend(getVersionInfoPath(), statbuf);
	std::string text;
	const bool read_ok = fd >= 0 && readWhole(fd, VERSION_INFO_MAX, text);
	if (fd >= 0)
		close(fd);
	if (!read_ok)
	{
		hh->SetError(HTTP_NOT_FOUND);
		return;
	}
	hh->Write(withoutSecretLines(text));
}

//=============================================================================
// constructor und destructor
//=============================================================================
/* The files outside the web folders the old clients read by their own
   name, and no others: the channel logos /control/get_logo and logolist
   name, in the folders the logos are looked up in, and the pictures
   /control/screenshot writes to /tmp. What this lets through, mod_sendfile
   sends under the picture policy (CyhookHandler::Sandboxed): a logo can be
   a drawing, and one opened as a page of its own runs no script that way. */
static bool boxRawPlace(const std::string &real)
{
	std::vector<std::string> dirs;
	dirs.push_back(settingsText(g_settings.logo_hdd_dir));
	dirs.push_back(LOGODIR_VAR);
	dirs.push_back(LOGODIR);
	return ystatic::rawPlaceAllowed(real, dirs);
}

/* The files the web servers of this box keep who may reach it in: the access
   store, the name it had before (which a box may still carry), and nhttpd.conf,
   which holds the old page login's password and the addresses let in without
   one until the first start carries the account over. Each with the working
   file a write puts its new content in first; and what a restore left there
   that the start could not keep (coreapi::backup::keepLeftovers). Where that
   directory cannot be read to its end, no file goes out at all. */
static std::vector<std::string> accessFiles()
{
	static const char *const stores[] = { HTTPD_ACCESS_FILE, HTTPD_SERVER_FILE, HTTPD_ACCESS_FORMER_FILE };
	std::vector<std::string> names;
	for (size_t i = 0; i < sizeof(stores) / sizeof(stores[0]); i++) {
		names.push_back(stores[i]);
		names.push_back(httpd::workingFile(stores[i]));
	}
	std::vector<std::string> left;
	if (!coreapi::backup::leftovers(&left)) {
		coreapi::accessfiles::closeEveryFile(true);
		aprintf("[controlapi] the configuration directory could not be read to its end, so what a restore "
			"left there is not known to be held back; the web server sends no file at all until a start "
			"reads it whole\n");
	}
	names.insert(names.end(), left.begin(), left.end());
	return names;
}

CControlAPI::CControlAPI(CNeutrinoAPI *_NeutrinoAPI)
{
	NeutrinoAPI = _NeutrinoAPI;
	seedLegacyUsage();
	ystatic::setRawPlaceTest(boxRawPlace);
	/* A file there is that could not be kept is still held back by its name,
	   and a writer keeps it before it replaces it; said, so a box that ran out
	   of descriptors at its start does not leave that unsaid. */
	if (!yprotect::setFiles(accessFiles()))
		aprintf("[controlapi] a file that holds who may reach the box could not be kept by what it is; "
			"it is held back by its name\n");
}
//-----------------------------------------------------------------------------
/* The plugin folders only. The web folder, the override folder and the
   scripts/ below them used to be searched first, for the scripts the
   template pages ran; those pages are gone, and a script put where the
   web server serves files, an extension's among them, is no longer one
   this route runs. An extension's own scripts run through
   POST /api/v1/webui/extensions/{dir}/scripts/{name}. */
void CControlAPI::init(CyhookHandler *)
{
	if(PLUGIN_DIRS[0].empty())
	{
		PLUGIN_DIRS[0]=GAMESDIR;
		PLUGIN_DIRS[1]=settingsText(g_settings.plugin_hdd_dir);
		PLUGIN_DIRS[2]=PLUGINDIR_MNT;
		PLUGIN_DIRS[3]=PLUGINDIR_VAR;
		PLUGIN_DIRS[4]=PLUGINDIR;
	}
}

//=============================================================================
// Hooks!
//=============================================================================
//-----------------------------------------------------------------------------
THandleStatus CControlAPI::Hook_PrepareResponse(CyhookHandler *hh)
{
	init(hh);

	if(hh->UrlData["path"] == "/control/"
			|| hh->UrlData["path"] == "/cgi-bin/"
			|| hh->UrlData["path"] == "/fb/"
			|| hh->UrlData["path"] == "/api/v4/"
	  )
		return HANDLED_READY;
	else
		return HANDLED_NONE;
}
//-----------------------------------------------------------------------------
// HOOK: response_hook Handler
// This is the main dispatcher for this module
//-----------------------------------------------------------------------------
THandleStatus CControlAPI::Hook_SendResponse(CyhookHandler *hh)
{
	hh->status = HANDLED_NONE;

//	log_level_printfX(4,"CControlAPI hook start url:%s\n",hh->UrlData["url"].c_str());
	init(hh);

	if(hh->UrlData["path"] == "/control/"
			|| hh->UrlData["path"] == "/cgi-bin/")
		Execute(hh);
	if(hh->UrlData["path"] == "/api/v4/")
		ExecuteV4(hh);
	if(hh->UrlData["path"] == "/fb/")		// fb-compatibility for timer-calls
		compatibility_Timer(hh);
//	log_level_printfX(4,"CControlAPI hook ende status:%d\n",(int)hh->status);
//	log_level_printfX(5,"CControlAPI hook result:%s\n",hh->yresult.c_str());

	return hh->status;
}

//=============================================================================
//-------------------------------------------------------------------------
// timer compatibility
// do add/modify/remove and Return (redirect) Timerlist
//-------------------------------------------------------------------------
void CControlAPI::compatibility_Timer(CyhookHandler *hh)
{
	log_level_printf(4,"CControlAPI Compatibility Timer Start url:%s\n",ylog::text(hh->UrlData["url"]).c_str());
	if(NeutrinoAPI->Timerd->isTimerdAvailable() && !hh->ParamList.empty() )
	{
		if(hh->ParamList["action"] == "remove")
		{
			unsigned removeId = atoi(hh->ParamList["id"].c_str());
			NeutrinoAPI->Timerd->removeTimerEvent(removeId);
		}
		else if(hh->ParamList["action"] == "modify")
			doModifyTimer(hh);
		else if(hh->ParamList["action"] == "new")
			doNewTimer(hh);
	}
	hh->SendRedirect("/timer.html");
}

//=============================================================================
// Main Dispatcher / Call definitions
//=============================================================================
const CControlAPI::TyCgiCall CControlAPI::yCgiCallList[]=
{
	// channel & bouquet & epg & zapping handling
	{"getservicesxml",	&CControlAPI::GetServicesxmlCGI,	""},
	{"getbouquetsxml",	&CControlAPI::GetBouquetsxmlCGI,	""},
	{"getubouquetsxml",	&CControlAPI::GetUBouquetsxmlCGI,	""},
	{"channellist",		&CControlAPI::ChannellistCGI,		"text/plain"},
	{"logolist",		&CControlAPI::LogolistCGI,		"text/plain"},
	{"getbouquet",		&CControlAPI::GetBouquetCGI,		"+xml"},
	{"getchannel",		&CControlAPI::GetChannelCGI,		""},
	{"getbouquets",		&CControlAPI::GetBouquetsCGI,		"+xml"},
	{"getmode",		&CControlAPI::GetModeCGI,		"text/plain"},
	{"setmode",		&CControlAPI::SetModeCGI,		"text/plain"},
	{"epgsearchxml",	&CControlAPI::EpgSearchXMLCGI,		""},
	{"epgsearch",		&CControlAPI::EpgSearchCGI,		""},
	{"epg",			&CControlAPI::EpgCGI,			""},
	{"zapto",		&CControlAPI::ZaptoCGI,			"text/plain"},
	{"signal",		&CControlAPI::SignalInfoCGI,		"text/plain"},
	{"tuners",		&CControlAPI::TunersCGI,		"application/json"},
	{"getonidsid",		&CControlAPI::GetChannelIDCGI,		"text/plain"},
	{"getchannelid",	&CControlAPI::GetChannelIDCGI,		""},
	{"getchannelinfo",	&CControlAPI::GetChannelInfoCGI,	""},
	{"getepgid",		&CControlAPI::GetEpgIDCGI,		""},
	{"currenttpchannels",	&CControlAPI::GetTPChannel_IDCGI,	"text/plain"},
	// boxcontrol - system
	{"standby",		&CControlAPI::StandbyCGI,		"text/plain"},
	{"shutdown",		&CControlAPI::ShutdownCGI,		"text/plain"},
	{"reboot",		&CControlAPI::RebootCGI,		"text/plain"},
	{"restart",		&CControlAPI::RestartCGI,		"text/plain"},
	{"getdate",		&CControlAPI::GetDateCGI,		"text/plain"},
	{"gettime",		&CControlAPI::GetTimeCGI,		"text/plain"},
	{"info",		&CControlAPI::InfoCGI,			"text/plain"},
	{"boxinfo",		&CControlAPI::BoxInfoCGI,		"text/plain"},
	{"osinfo",		&CControlAPI::OsInfoCGI,		"text/plain"},
	{"sysinfo",		&CControlAPI::SysInfoCGI,		"application/json"},
	{"paths",		&CControlAPI::PathsCGI,			"application/json"},
	{"version",		&CControlAPI::VersionCGI,		"text/plain"},
	{"versions",		&CControlAPI::VersionsCGI,		"application/json"},
	{"reloadsetup",		&CControlAPI::ReloadNeutrinoSetupCGI,	""},
	{"reloadplugins",	&CControlAPI::ReloadPluginsCGI,		""},
	{"reloadchannels",	&CControlAPI::ReloadChannelsCGI,	""},
#ifdef SCREENSHOT
	{"screenshot",		&CControlAPI::ScreenshotCGI,		""},
#endif
#ifdef ENABLE_GRAPHLCD
	{"glcdscreenshot",	&CControlAPI::GlcdScreenshotCGI,	""},
#endif
	// boxcontrol - devices
	{"volume",		&CControlAPI::VolumeCGI,		"text/plain"},
	{"lcd",			&CControlAPI::LCDAction,		"text/plain"},
	{"system",		&CControlAPI::SystemCGI,		"text/plain"},
	{"message",		&CControlAPI::MessageCGI,		"text/plain"},
	{"rc",			&CControlAPI::RCCGI,			"text/plain"},
	{"rcem",		&CControlAPI::RCEmCGI,			"text/plain"},
	// Start skripts, plugins
	{"startplugin",		&CControlAPI::StartPluginCGI,		"text/plain"},
	{"plugins",		&CControlAPI::PluginsCGI,		"application/json"},
	{"exec",		&CControlAPI::ExecCGI,			"text/plain"},
	{"yweb",		&CControlAPI::YWebCGI,			"text/plain"},
	// video & Audio handling
	{"aspectratio",		&CControlAPI::AspectRatioCGI,		"text/plain"},
	{"videoformat",		&CControlAPI::VideoFormatCGI,		"text/plain"},
	{"videooutput",		&CControlAPI::VideoOutputCGI,		"text/plain"},
	{"vcroutput",		&CControlAPI::VCROutputCGI,		"text/plain"},
	{"avinputmode",		&CControlAPI::AVInputModeCGI,		"text/plain"},
	{"audio",		&CControlAPI::AudioCGI,			"text/plain"},
	{"crypt",		&CControlAPI::CryptCGI,			"text/plain"},
	// timer
	{"timer",		&CControlAPI::TimerCGI,			"text/plain"},
	{"sendalltimers",		&CControlAPI::TimerSendCGI,			"text/plain"},
	// bouquet editing
	{"setbouquet",		&CControlAPI::setBouquetCGI,		"text/plain"},
	{"savebouquet",		&CControlAPI::saveBouquetCGI,		"text/plain"},
	{"movebouquet",		&CControlAPI::moveBouquetCGI,		"text/plain"},
	{"deletebouquet",	&CControlAPI::deleteBouquetCGI,		"text/plain"},
	{"addbouquet",		&CControlAPI::addBouquetCGI,		"text/plain"},
	{"renamebouquet",	&CControlAPI::renameBouquetCGI,		"text/plain"},
	{"changebouquet",	&CControlAPI::changeBouquetCGI,		"text/plain"},
	{"updatebouquet",	&CControlAPI::updateBouquetCGI,		"text/plain"},
	// xmltv
	{"xmltv.data",		&CControlAPI::xmltvepgCGI,		"+xml"},
	{"xmltv.xml",		&CControlAPI::xmltvepgCGI,		"+xml"},
	{"xmltv.m3u",		&CControlAPI::xmltvm3uCGI,		""},
	{"xmltvlist",		&CControlAPI::xmltvlistCGI,		"text/plain"},
	// utils
	{"build_live_url",	&CControlAPI::build_live_url,		""},
	{"build_playlist",	&CControlAPI::build_playlist,		""},
	{"get_logo",		&CControlAPI::logoCGI,			"text/plain"},
	// settings
	{"config",		&CControlAPI::ConfigCGI,		"text/plain"},
	// filehandling
	{"file",		&CControlAPI::FileCGI,			"+xml"},
	{"statfs",		&CControlAPI::StatfsCGI,		"+xml"},
	{"getdir",		&CControlAPI::getDirCGI,		"+xml"},
	{"getmovies",		&CControlAPI::getMoviesCGI,		"+xml"}
};

//-----------------------------------------------------------------------------
// API v4 dispatcher table (/api/v4/<name>) — JSON, except for the entries that
// carry a non-json mime type: exec and cmd return raw text, logo returns a raw
// image and picks its content type itself (empty mime type = handler decides).
// Reuses the existing CGI handlers; JSON is enforced in ExecuteV4().
//-----------------------------------------------------------------------------
const CControlAPI::TyCgiCall CControlAPI::yCgiCallListV4[] =
{
	// system & status
	{"sysinfo",	&CControlAPI::SysInfoCGI,	"application/json"},
	{"paths",	&CControlAPI::PathsCGI,		"application/json"},
	{"boxinfo",	&CControlAPI::BoxInfoCGI,	"application/json"},
	{"signal",	&CControlAPI::SignalInfoCGI,	"application/json"},
	{"tuners",	&CControlAPI::TunersCGI,	"application/json"},
	{"mode",	&CControlAPI::GetModeCGI,	"application/json"},
	{"volume",	&CControlAPI::VolumeCGI,	"application/json"},
	// channels & bouquets
	{"bouquets",	&CControlAPI::GetBouquetsCGI,	"application/json"},
	{"bouquet",	&CControlAPI::GetBouquetCGI,	"application/json"},
	{"channel",	&CControlAPI::GetChannelCGI,	"application/json"},
	{"channellist",	&CControlAPI::ChannellistCGI,	"application/json"},
	{"zapto",	&CControlAPI::ZaptoCGI,		"application/json"},
	{"logo",	&CControlAPI::LogoCGI,		""},
	// epg & timer
	{"epg",		&CControlAPI::EpgCGI,		"application/json"},
	{"epgsearch",	&CControlAPI::EpgSearchCGI,	"application/json"},
	{"timer",	&CControlAPI::TimerCGI,		"application/json"},
	// files & config
	{"config",	&CControlAPI::ConfigCGI,	"application/json"},
	{"file",	&CControlAPI::FileCGI,		"application/json"},
	{"statfs",	&CControlAPI::StatfsCGI,	"application/json"},
	{"getdir",	&CControlAPI::getDirCGI,	"application/json"},
	{"getmovies",	&CControlAPI::getMoviesCGI,	"application/json"},
	// system, power, mode & input
	{"standby",	&CControlAPI::StandbyCGI,	"application/json"},
	{"shutdown",	&CControlAPI::ShutdownCGI,	"application/json"},
	{"reboot",	&CControlAPI::RebootCGI,	"application/json"},
	{"restart",	&CControlAPI::RestartCGI,	"application/json"},
	{"getdate",	&CControlAPI::GetDateCGI,	"application/json"},
	{"gettime",	&CControlAPI::GetTimeCGI,	"application/json"},
	{"info",	&CControlAPI::InfoCGI,		"application/json"},
	{"versions",	&CControlAPI::VersionsCGI,	"application/json"},
	{"osinfo",	&CControlAPI::OsInfoCGI,	"application/json"},
	{"setmode",	&CControlAPI::SetModeCGI,	"application/json"},
	{"message",	&CControlAPI::MessageCGI,	"application/json"},
	{"rc",		&CControlAPI::RCCGI,		"application/json"},
	{"rcem",	&CControlAPI::RCEmCGI,		"application/json"},
	// scripts, plugins & media
	{"exec",	&CControlAPI::ExecCGI,		"text/plain"},
	{"startplugin",	&CControlAPI::StartPluginCGI,	"application/json"},
	{"plugins",	&CControlAPI::PluginsCGI,	"application/json"},
	{"reloadplugins",	&CControlAPI::ReloadPluginsCGI,	"application/json"},
	{"reloadchannels",	&CControlAPI::ReloadChannelsCGI,	"application/json"},
	{"xmltvlist",	&CControlAPI::xmltvlistCGI,	"application/json"},
#ifdef SCREENSHOT
	{"screenshot",	&CControlAPI::ScreenshotCGI,	"application/json"},
#endif
#ifdef ENABLE_GRAPHLCD
	{"glcdscreenshot",	&CControlAPI::GlcdScreenshotCGI,	"application/json"},
#endif
	// bouquet editing
	{"setbouquet",	&CControlAPI::setBouquetCGI,	"application/json"},
	{"savebouquet",	&CControlAPI::saveBouquetCGI,	"application/json"},
	{"movebouquet",	&CControlAPI::moveBouquetCGI,	"application/json"},
	{"deletebouquet",	&CControlAPI::deleteBouquetCGI,	"application/json"},
	{"addbouquet",	&CControlAPI::addBouquetCGI,	"application/json"},
	{"renamebouquet",	&CControlAPI::renameBouquetCGI,	"application/json"},
	{"changebouquet",	&CControlAPI::changeBouquetCGI,	"application/json"},
	{"updatebouquet",	&CControlAPI::updateBouquetCGI,	"application/json"},
};

//-----------------------------------------------------------------------------
// Main Dispatcher for /api/v4/ — always JSON, own table, JSON errors
//-----------------------------------------------------------------------------
void CControlAPI::ExecuteV4(CyhookHandler *hh)
{
	std::string filename = hh->UrlData["filename"];
	for (unsigned int i = 0; i < filename.length(); i++)
		filename[i] = tolower(filename[i]);
	func_req = filename;

	int index = -1;
	for (unsigned int i = 0; i < (sizeof(yCgiCallListV4)/sizeof(yCgiCallListV4[0])); i++)
		if (func_req == yCgiCallListV4[i].func_name)
		{
			index = i;
			break;
		}

	if (index == -1)
	{
		hh->SetHeader(HTTP_NOT_FOUND, "application/json; charset=UTF-8", HANDLED_READY);
		hh->WriteLn("{\"success\": \"false\", \"error\":{\"msg\": \"unknown endpoint\", \"endpoint\": \"" + func_req + "\"}}");
		return;
	}

	// force JSON for json endpoints WITHOUT touching ParamList: handlers
	// keep their parameter semantics (ParamList.empty() guards, action
	// dispatch, format checks) exactly as with a plain legacy call, while
	// getOutType()/outStart() and SendOk()/SendError()/SendResult() see
	// the preset type. Entries with a non-json mime type (e.g. exec, cmd)
	// keep raw output.
	if (std::string(yCgiCallListV4[index].mime_type) == "application/json")
	{
		hh->outType = json;
		hh->outTypeForced = true;
	}

	hh->SetHeader(HTTP_OK, yCgiCallListV4[index].mime_type);
	hh->status = HANDLED_READY;
	if (hh->Method == M_HEAD)
		return;
	(this->*yCgiCallListV4[index].pfunc)(hh);
	// outStart() in reused handlers resets the Content-Type for json to
	// "text/plain"; enforce the v4 contract again, but keep any error
	// status a handler has set via SetError().
	// Entries with an empty mime type deliver binary content and have set
	// their own content type — do not overwrite it here.
	if (hh->httpStatus == HTTP_OK && yCgiCallListV4[index].mime_type[0] != '\0')
		hh->SetHeader(HTTP_OK, yCgiCallListV4[index].mime_type);
}
//-----------------------------------------------------------------------------
// The known half of /api/v1/system/legacy-usage: the dispatch table's own
// names, in its own order, so the two cannot go out of step. Defined below
// the table because sizeof needs its completed type; called from the
// constructor so the full listing stands before the first request.
// knowName is idempotent under its own lock.
//-----------------------------------------------------------------------------
void CControlAPI::seedLegacyUsage(void)
{
	for (unsigned int i = 0; i < (sizeof(yCgiCallList) / sizeof(yCgiCallList[0])); i++)
		httpd::compat::knowName(yCgiCallList[i].func_name);
}
//-----------------------------------------------------------------------------
// Main Dispatcher
//-----------------------------------------------------------------------------
void CControlAPI::Execute(CyhookHandler *hh)
{
	int index = -1;
	std::string filename = hh->UrlData["filename"];

	log_level_printf(4,"ControlAPI.Execute filename:(%s)\n",ylog::text(filename).c_str());
	// tolower(filename)
	for(unsigned int i = 0; i < filename.length(); i++)
		filename[i] = tolower(filename[i]);

	func_req = filename;

	// Counted before the lookup decides whether anything answers, so the
	// demand a name has seen is what /api/v1/system/legacy-usage reports,
	// asked-for-and-missing names included.
	httpd::compat::record(func_req);

	// debugging informations
	if(CLogging::getInstance()->getDebug())
	{
		dprintf("Execute CGI : %s\n", ylog::text(func_req).c_str());
		for(CStringList::iterator it = hh->ParamList.begin(); it != hh->ParamList.end(); ++it)
			// a value by its length only: these come off the query too
			dprintf("  Parameter %s : %s\n", ylog::text(it->first).c_str(),
				ylog::withheld(it->second).c_str());
	}

	// get function index
	for(unsigned int i = 0; i < (sizeof(yCgiCallList)/sizeof(yCgiCallList[0])); i++)
		if (func_req == yCgiCallList[i].func_name)
		{
			index = i;
			break;
		}

	if(index == -1) // function not found
	{
		hh->SetError(HTTP_NOT_IMPLEMENTED, HANDLED_NOT_IMPLEMENTED);
		return;
	}
	// send header
	else if(std::string(yCgiCallList[index].mime_type).empty())	// decide in function
		;
	else if(std::string(yCgiCallList[index].mime_type) == "+xml")		// Parameter xml?
		if (hh->getOutType() == xml)
			hh->SetHeader(HTTP_OK, "text/xml; charset=UTF-8");
		else
			hh->SetHeader(HTTP_OK, "text/html; charset=UTF-8");
	else
		hh->SetHeader(HTTP_OK, yCgiCallList[index].mime_type);

	// response
	hh->status = HANDLED_READY;
	if (hh->Method == M_HEAD)	// HEAD or function call
		return;
	else
	{
		(this->*yCgiCallList[index].pfunc)(hh);
		return;
	}
}

//=============================================================================
// CGI Functions
// CyhookHandler contains input/output abstractions
//=============================================================================
void CControlAPI::TimerCGI(CyhookHandler *hh)
{
	hh->outStart();

	if (NeutrinoAPI->Timerd->isTimerdAvailable())
	{
		if (!hh->ParamList.empty() && hh->ParamList["format"].empty())
		{
			if (hh->ParamList["action"] == "new")
				doNewTimer(hh);
			else if (hh->ParamList["action"] == "modify")
				doModifyTimer(hh);
			else if (hh->ParamList["action"] == "remove")
			{
				unsigned removeId = atoi(hh->ParamList["id"].c_str());
				NeutrinoAPI->Timerd->removeTimerEvent(removeId);
				hh->SendOk();
			}
			else if(!hh->ParamList["get"].empty())
			{
				int pre=0,post=0;
				NeutrinoAPI->Timerd->getRecordingSafety(pre,post);
				if(hh->ParamList["get"] == "pre")
					hh->printf("%d\n", pre);
				else if(hh->ParamList["get"] == "post")
					hh->printf("%d\n", post);
				else
					hh->SendError();
			}
		}
		else {
			if (hh->getOutType() == plain)
				SendTimersPlain(hh);
			else
				SendTimers(hh);
		}
	}
	else
		hh->SendError();
}

void CControlAPI::TimerSendCGI(CyhookHandler *hh)
{
	hh->outStart();

	if (NeutrinoAPI->Timerd->isTimerdAvailable())
	{
		if (!hh->ParamList.empty())
		{
			bool force = (hh->ParamList["force"] == "1") || (hh->ParamList["force"] == "true");
			if(!hh->ParamList["ip"].empty())
			{
				NeutrinoAPI->SendAllTimers(hh->ParamList["ip"],force);
				hh->SendOk();
			}
			else if(!hh->ParamList["name"].empty())
			{
				NeutrinoAPI->SendAllTimers(NeutrinoAPI->GetRemoteBoxIP(decodeString(hh->ParamList["name"])),force);
				hh->SendOk();
			}
			else
				hh->SendError();
		}
	}
	else
		hh->SendError();
}
//-----------------------------------------------------------------------------

void CControlAPI::SetModeCGI(CyhookHandler *hh)
{
	if (!(hh->ParamList.empty()))
	{
		if (hh->ParamList["1"] == "status")	// display recording status
		{
			bool recording = NeutrinoAPI->Zapit->isRecordModeActive();

			if (hh->getOutType() == json)
			{
				hh->SetHeader(HTTP_OK, "application/json");
				hh->printf("{\"recording\":%s}\n", recording ? "true" : "false");
			}
			else
			{
				hh->WriteLn(recording ? "on" : "off");
			}
			return;
		}

		if (hh->ParamList["1"] == "radio")	// switch to radio mode
		{
			if(CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby){
				neutrino_msg_data_t mode = NeutrinoModes::mode_radio;
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::CHANGEMODE, CEventServer::INITID_HTTPD, (void *)&mode,sizeof(neutrino_msg_data_t));
				sleep(1);
				NeutrinoAPI->UpdateBouquets();
			}else{
				extern CRemoteControl * g_RemoteControl;
				g_RemoteControl->radioMode();
			}
		}
		else if (hh->ParamList["1"] == "tv")	// switch to tv mode
		{
			if(CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby){
				neutrino_msg_data_t mode = NeutrinoModes::mode_tv;
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::CHANGEMODE, CEventServer::INITID_HTTPD, (void *)&mode,sizeof(neutrino_msg_data_t));
				sleep(1);
				NeutrinoAPI->UpdateBouquets();
			}else{
				extern CRemoteControl * g_RemoteControl;
				g_RemoteControl->tvMode();
			}
		}
		else if (hh->ParamList["record"] == "start")	// start record mode
		{
#if 0
			if(hh->ParamList["stopplayback"] == "true")
				NeutrinoAPI->Zapit->stopPlayBack();
			NeutrinoAPI->Sectionsd->setPauseScanning(true);
			NeutrinoAPI->Zapit->setRecordMode(true);
#endif
			CTimerd::RecordingInfo recinfo;
			recinfo.eventID = 0;
			NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::RECORD_START, CEventServer::INITID_HTTPD, (void *)&recinfo, sizeof(CTimerd::RecordingInfo));
		}
		else if (hh->ParamList["record"] == "stop")	// stop record mode
		{
			/* Values taken under the manager's lock, and the stop asked for
			   by number: a copy of the map would hold pointers to recordings
			   the loop may be deleting meanwhile. */
			std::vector<rec_running_t> running;
			CRecordManager::getInstance()->GetRunningRecordings(running);
			for (size_t i = 0; i < running.size(); ++i)
			{
				if (running[i].timeshift)
					continue;
				CTimerd::RecordingStopInfo stopinfo;
				stopinfo.eventID = running[i].recording_id;
				stopinfo.channel_id = running[i].channel_id;
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::RECORD_STOP,
					CEventServer::INITID_HTTPD, (void *)&stopinfo,
					sizeof(CTimerd::RecordingStopInfo));
				break; // stop first non-timeshift recording
			}
		}
		hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::GetModeCGI(CyhookHandler *hh)
{
	std::string modeStr = "";
	bool isStandby = false;

	// Determine current mode
	if (hh->ParamList_exist("channelsmode") && hh->ParamList["channelsmode"] != "false")
	{
		int mode = NeutrinoAPI->Zapit->getMode();
		if (mode == CZapitClient::MODE_TV)
			modeStr = "tv";
		else if (mode == CZapitClient::MODE_RADIO)
			modeStr = "radio";
		else
			modeStr = "unknown";
	}
	else
	{
		int mode = CNeutrinoApp::getInstance()->getMode();
		if (mode == NeutrinoModes::mode_tv)
			modeStr = "tv";
		else if (mode == NeutrinoModes::mode_radio)
			modeStr = "radio";
		else if (mode == NeutrinoModes::mode_avinput)
			modeStr = "avinput";
		else if (mode == NeutrinoModes::mode_standby) {
			modeStr = "standby";
			isStandby = true;
		}
		else if (mode == NeutrinoModes::mode_audio)
			modeStr = "audio";
		else if (mode == NeutrinoModes::mode_pic)
			modeStr = "pic";
		else if (mode == NeutrinoModes::mode_ts)
			modeStr = "ts";
		else if (mode == NeutrinoModes::mode_webtv)
			modeStr = "webtv";
		else if (mode == NeutrinoModes::mode_upnp)
			modeStr = "upnp";
		else if (mode == NeutrinoModes::mode_webradio)
			modeStr = "webradio";
		else
			modeStr = "unknown";
	}

	// JSON format
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"mode\":\"%s\",\"standby\":%s}\n", modeStr.c_str(), isStandby ? "true" : "false");
		return;
	}

	// Legacy format (text/xml)
	hh->outStart();
	if (!modeStr.empty())
	{
		std::string result = modeStr;
		std::string key = hh->ParamList_exist("channelsmode") ? "channelsmode" : "mode";
		if (hh->getOutType() != plain)
		{
			result = hh->outPair(key, result, false);
			result = hh->outObject("getmode", result);
		}
		hh->SendResult(result);
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::ExecCGI(CyhookHandler *hh)
{
	std::string script, result;
	if (!hh->ParamList.empty() )
	{
		script = hh->ParamList["1"];
		unsigned int len = hh->ParamList.size();
		for(unsigned int y=2; y<=len; y++)
			if(!hh->ParamList[itoa(y)].empty())
			{
				script += " ";
				script += hh->ParamList[itoa(y)];
			}
		result = yExecuteScript(script);
	}
	else
	{
		log_level_printf(0, "[%s] no script given\n", __func__);
		result = "error";
	}

	if (result == "error")
		hh->SetError(HTTP_NOT_FOUND);
	else
		hh->WriteLn(result);
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
void CControlAPI::SystemCGI(CyhookHandler *hh)
{
	if (!(hh->ParamList.empty()))
	{
		//FIXME: No system information until now
		hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::StandbyCGI(CyhookHandler *hh)
{
	bool isStandby = (CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby);
	bool jsonFormat = (hh->getOutType() == json);

	// JSON format: return standby status
	if (jsonFormat && (hh->ParamList["1"].empty() || hh->ParamList["1"] == "status"))
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"standby\":%s}\n", isStandby ? "true" : "false");
		return;
	}

	if (!(hh->ParamList.empty()) && !hh->ParamList["1"].empty())
	{
		bool CEC_HDMI_off = false;
		if (!(hh->ParamList["cec"].empty())){
			if(hh->ParamList["cec"]=="off"){
				CEC_HDMI_off = true;
			}
		}

		if (hh->ParamList["1"] == "on")	// standby mode on
		{
			//dont use CEC with standbyoff (TV off) --- use: control/standby?off&cec=off
			if(g_settings.hdmi_cec_standby && CEC_HDMI_off){
				videoDecoder->SetCECAutoStandby(0);
			}

			if(CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby)
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::STANDBY_ON, CEventServer::INITID_HTTPD);

			if (jsonFormat) {
				hh->SetHeader(HTTP_OK, "application/json");
				hh->printf("{\"success\":true,\"action\":\"standby_on\"}\n");
			} else {
				hh->SendOk();
			}

			if(g_settings.hdmi_cec_standby && CEC_HDMI_off){//dont use CEC with standbyoff (TV off)
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::EVT_HDMI_CEC_STANDBY, CEventServer::INITID_HTTPD);
			}
		}
		else if (hh->ParamList["1"] == "off")// standby mode off
		{
			//dont use CEC with with view on (TV on) --- use: control/standby?off&cec=off
			if(g_settings.hdmi_cec_view_on && CEC_HDMI_off){
				videoDecoder->SetCECAutoView(0);
			}

			NeutrinoAPI->Zapit->setStandby(false);
			if(CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::STANDBY_OFF, CEventServer::INITID_HTTPD);

			if (jsonFormat) {
				hh->SetHeader(HTTP_OK, "application/json");
				hh->printf("{\"success\":true,\"action\":\"standby_off\"}\n");
			} else {
				hh->SendOk();
			}

			if(g_settings.hdmi_cec_view_on && CEC_HDMI_off){//dont use CEC with view on (TV on)
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::EVT_HDMI_CEC_VIEW_ON, CEventServer::INITID_HTTPD);
			}
		}
		else if (hh->ParamList["1"] == "status")
		{
			// Legacy status query
			hh->WriteLn(isStandby ? "on" : "off");
		}
		else
			hh->SendError();
	}
	else
		hh->WriteLn(isStandby ? "on" : "off");
}

//-----------------------------------------------------------------------------
void CControlAPI::RCCGI(CyhookHandler *hh)
{
	bool locked = CRCLock::getInstance()->isLocked();

	if (hh->ParamList.empty() || hh->ParamList["1"] == "status")
	{
		if (locked)
			hh->WriteLn("off");
		else
			hh->WriteLn("on");
	}
	else
	{
		if (hh->ParamList["1"] == "lock")
		{
			if (!locked)
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::LOCK_RC, CEventServer::INITID_HTTPD);
		}
		else if (hh->ParamList["1"] == "unlock")
		{
			if (locked)
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::UNLOCK_RC, CEventServer::INITID_HTTPD);
		}
		else
		{
			hh->SendError();
			return;
		}
		hh->SendOk();
	}
}

//-----------------------------------------------------------------------------
// Get actual Date
//-----------------------------------------------------------------------------
void CControlAPI::GetDateCGI(CyhookHandler *hh)
{
	// JSON format
	if (hh->getOutType() == json)
	{
		time_t now = time(0);
		struct tm *t = localtime(&now);
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"date\":\"%04d-%02d-%02d\",\"day\":%d,\"month\":%d,\"year\":%d}\n",
			t->tm_year + 1900, t->tm_mon + 1, t->tm_mday,
			t->tm_mday, t->tm_mon + 1, t->tm_year + 1900);
		return;
	}

	if (hh->ParamList.empty())
	{
		std::string timestr = getNowTimeStr("%d.%m.%Y\n");
		hh->Write(timestr);
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
// Get actual Time
//-----------------------------------------------------------------------------
void CControlAPI::GetTimeCGI(CyhookHandler *hh)
{
	// JSON format
	if (hh->getOutType() == json)
	{
		time_t now = time(0);
		struct tm *t = localtime(&now);
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"time\":\"%02d:%02d:%02d\",\"hour\":%d,\"minute\":%d,\"second\":%d,\"timestamp\":%ld}\n",
			t->tm_hour, t->tm_min, t->tm_sec,
			t->tm_hour, t->tm_min, t->tm_sec, now);
		return;
	}

	if (hh->ParamList.empty())
	{
		std::string timestr = getNowTimeStr("%H:%M:%S\n");
		hh->Write(timestr);
	}
	else if (hh->ParamList["1"].compare("rawtime") == 0)
	{
		time_t now = time(0);
		hh->printf("%ld\n",now);
	}
	else
		hh->SendError();
}
//-----------------------------------------------------------------------------
// send services.xml
void CControlAPI::GetServicesxmlCGI(CyhookHandler *hh)
{
	hh->SendFile(ZAPITDIR "/services.xml");
}

//-----------------------------------------------------------------------------
// send bouquets.xml
void CControlAPI::GetBouquetsxmlCGI(CyhookHandler *hh)
{
	hh->SendFile(ZAPITDIR "/bouquets.xml");
}
//-----------------------------------------------------------------------------

// send ubouquets.xml
void CControlAPI::GetUBouquetsxmlCGI(CyhookHandler *hh)
{
	hh->SendFile(ZAPITDIR "/ubouquets.xml");
}

//-------------------------------------------------------------------------
/** Display channel id's
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/getonidsid
 * /control/getchannelid[?format=plain|json|xml]
 * @endcode
 *
 * @par output
 * @code
 * /control/getonidsid
 * @endcode
 *
 * @code
 * 3f300012b66
 * @endcode
 *
 * @par output (xml)
 * @code
 * /control/getchannelid?format=xml
 * @endcode
 *
 * @code
 * <id>
 *     <id>361d03f300012b66</id>
 *     <short_id>3f300012b66</short_id>
 * </id>
 * @endcode
 */
//-----------------------------------------------------------------------------
// get actual channel_id
void CControlAPI::GetChannelIDCGI(CyhookHandler *hh)
{
	t_channel_id channel_id = CZapit::getInstance()->GetCurrentChannelID();
	if (func_req == "getonidsid") //what a terrible name!
	{
		hh->WriteLn(string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id & 0xFFFFFFFFFFFFULL));
		return;
	}

	hh->outStart();
	std::string result = "";
	result = hh->outPair("id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id), true);
	result += hh->outPair("short_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id & 0xFFFFFFFFFFFFULL), false);
	result = hh->outObject("id", result);
	hh->SendResult(result);
}

// get actual channel_info
void CControlAPI::GetChannelInfoCGI(CyhookHandler *hh)
{
	t_channel_id channel_id = CZapit::getInstance()->GetCurrentChannelID();
	CZapitChannel *channel = CServiceManager::getInstance()->FindChannel48(channel_id);

	/* outObject() wraps its content in braces, so every field came out as
	   "name": {Das Erste} - no json parser accepts that. These were also the
	   last places where an outValue() result did not reach outPair(), the one
	   place that escapes for json; a name containing a quote went out raw.
	   outStart(true) keeps the plain output at bare values. */
	hh->outStart(true /*old mode*/);
	std::string result = "";
	result = hh->outPair("name", hh->outValue(channel->getName()), true);

	CShortEPGData epg;
	CSectionsdClient::CurrentNextInfo CurrentNext;
	CEitManager *eitManager = CEitManager::getInstance();
	if (eitManager)
		eitManager->getCurrentNextServiceKey(channel_id, CurrentNext);

	if (CurrentNext.flags & CSectionsdClient::epgflags::has_current)
	{
		result += hh->outPair("epg_now", hh->outValue(CurrentNext.current_name), true);
		result += hh->outPair("duration", string_printf("%d/", (abs(time(NULL) - CurrentNext.current_zeit.startzeit) + 30) / 60) + string_printf("%d", CurrentNext.current_zeit.dauer / 60), true);
	}
	else
	{
		result += hh->outPair("epg_now", "", true);
		result += hh->outPair("duration", "0/0", true);
	}

	if (CurrentNext.flags & CSectionsdClient::epgflags::has_next)
	{
		result += hh->outPair("epg_next", hh->outValue(CurrentNext.next_name), false);
	}
	else
		result += hh->outPair("epg_next", "", false);

	hh->SendResult(result);
}

//-------------------------------------------------------------------------
/** Display epg id's
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/getepgid[?format=plain|json|xml]
 * @endcode
 *
 * @par output (xml)
 * @code
 * /control/getepgid?format=xml
 * @endcode
 *
 * @code
 * <epg_id>
 *     <epg_id>361d03f300012b66</epg_id>
 *     <short_epg_id>3f300012b66</short_epg_id>
 * </id>
 * @endcode
 */
//-----------------------------------------------------------------------------
// get actual epg_id
void CControlAPI::GetEpgIDCGI(CyhookHandler *hh)
{
	t_channel_id channel_id = CZapit::getInstance()->GetCurrentChannelID();
	t_channel_id epg_id = channel_id;
	CZapitChannel * ch = CServiceManager::getInstance()->FindChannel(channel_id);
	if (ch)
		epg_id = ch->getEpgID();

	hh->outStart();
	std::string result = "";
	result = hh->outPair("epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, epg_id), true);
	result += hh->outPair("short_epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, epg_id & 0xFFFFFFFFFFFFULL), false);
	result = hh->outObject("epg_id", result);
	hh->SendResult(result);
}

//-----------------------------------------------------------------------------
void CControlAPI::GetTPChannel_IDCGI(CyhookHandler *hh)
{
	SendChannelList(hh, true);
}

//-----------------------------------------------------------------------------
void CControlAPI::MessageCGI(CyhookHandler *hh)
{
	std::string message;
	int event = 0;

	if (!(hh->ParamList["popup"].empty()))
	{
		message = hh->ParamList["popup"];
		event = NeutrinoMessages::EVT_POPUP;
	}
	else if (!(hh->ParamList["nmsg"].empty()))
	{
		message = hh->ParamList["nmsg"];
		event = NeutrinoMessages::EVT_EXTMSG;
	}
	else
	{
		hh->SendError();
		return;
	}

	if (!(hh->ParamList["timeout"].empty()))
	{
		message += "&timeout=";
		message += hh->ParamList["timeout"];
	}

	if (event != 0)
	{
		//message=decodeString(message);
		NeutrinoAPI->EventServer->sendEvent(event, CEventServer::INITID_HTTPD, (void *) message.c_str(), message.length() + 1);
		hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::InfoCGI(CyhookHandler *hh)
{
	if (hh->ParamList.empty())
		hh->Write(PACKAGE_NAME " " PACKAGE_VERSION "\n");
	else
	{
		if (hh->ParamList["1"] == "streaminfo")		// print streaminfo
			SendStreamInfo(hh);
		else if (hh->ParamList["1"] == "version")	// send version file
			sendVersionInfo(hh);
		else if (hh->ParamList["1"] == "httpdversion")	// print httpd version typ (just for compatibility)
			hh->Write("3");
		else if (hh->ParamList["1"] == "nhttpd_version")// print nhttpd version
			hh->printf("%s\n", HTTPD_VERSION);
		else if (hh->ParamList["1"] == "hwinfo")	// print hwinfo
			HWInfoCGI(hh);
		else
			hh->SendError();
	}
}

void CControlAPI::BoxInfoCGI(CyhookHandler *hh)
{
	std::string vendor(g_info.hw_caps->boxvendor);
	/*
	   I don't know the current legal situation.
	   So better let's change the vendor's name to CST.
	*/

	if (vendor.compare("Coolstream") == 0) {
		vendor = "CST";
	}
	std::string boxname(g_info.hw_caps->boxname);
	if (strcmp(boxname.c_str(), "Neo") == 0)
	{
		// detecting Neo Twin by counting frontends
		if (CFEManager::getInstance()->getFrontendCount() > 1)
			boxname = "Neo Twin";
	}
	std::string boxarch(g_info.hw_caps->boxarch);

	// JSON format
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"vendor\":\"%s\",\"boxname\":\"%s\",\"boxarch\":\"%s\"}\n",
			vendor.c_str(), boxname.c_str(), boxarch.c_str());
		return;
	}

	// Legacy text format
	std::string boxinfo;
	boxinfo  = "vendor=" + vendor;
	boxinfo += "\n";
	boxinfo += "boxname=";
	boxinfo += boxname;
	boxinfo += "\n";
	boxinfo += "boxarch=";
	boxinfo += boxarch;

	hh->printf("%s\n", boxinfo.c_str());
}

void CControlAPI::HWInfoCGI(CyhookHandler *hh)
{
	static CNetAdapter netadapter; 
	std::string eth_id = netadapter.getMacAddr();
	std::transform(eth_id.begin(), eth_id.end(), eth_id.begin(), ::tolower);

	std::string boxvendor(g_info.hw_caps->boxvendor);
	/*
	   I don't know the current legal situation.
	   So better let's change the vendor's name to CST.
	*/
	if (boxvendor.compare("Coolstream") == 0)
		boxvendor = "CST";

	hh->printf("%s %s (%s)\nMAC:%s\n", boxvendor.c_str(), g_info.hw_caps->boxname, g_info.hw_caps->boxarch, eth_id.c_str());
}

//-----------------------------------------------------------------------------
void CControlAPI::OsInfoCGI(CyhookHandler *hh)
{
	std::ifstream osrelease("/etc/os-release");
	if (!osrelease.is_open())
	{
		hh->SendError();
		return;
	}

	// JSON format
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{");
		std::string line;
		bool first = true;
		while (std::getline(osrelease, line))
		{
			if (line.empty() || line[0] == '#')
				continue;
			size_t pos = line.find('=');
			if (pos == std::string::npos)
				continue;

			std::string key = line.substr(0, pos);
			std::string value = line.substr(pos + 1);

			// Remove quotes from value
			if (value.length() >= 2 && value[0] == '"' && value[value.length()-1] == '"')
				value = value.substr(1, value.length() - 2);

			// Convert key to lowercase for JSON
			std::transform(key.begin(), key.end(), key.begin(), ::tolower);

			if (!first) hh->printf(",");
			first = false;
			hh->printf("\"%s\":\"%s\"", key.c_str(), value.c_str());
		}
		hh->printf("}\n");
		osrelease.close();
		return;
	}

	// Legacy format
	std::string result;
	std::string line;
	while (std::getline(osrelease, line))
	{
		if (!line.empty())
			result += line + "\n";
	}
	osrelease.close();
	hh->printf("%s", result.c_str());
}

//-----------------------------------------------------------------------------
void CControlAPI::SysInfoCGI(CyhookHandler *hh)
{
	// Hostname
	char hostname[HOST_NAME_MAX];
	if (gethostname(hostname, HOST_NAME_MAX) != 0)
		strcpy(hostname, "unknown");

	// Uptime from /proc/uptime
	long uptime_sec = 0;
	std::ifstream uptime_file("/proc/uptime");
	if (uptime_file.is_open())
	{
		double uptime_val;
		uptime_file >> uptime_val;
		uptime_sec = static_cast<long>(uptime_val);
		uptime_file.close();
	}

	// Load average from /proc/loadavg
	double load1 = 0, load5 = 0, load15 = 0;
	int processes_running = 0, processes_total = 0;
	std::ifstream loadavg_file("/proc/loadavg");
	if (loadavg_file.is_open())
	{
		char slash;
		loadavg_file >> load1 >> load5 >> load15 >> processes_running >> slash >> processes_total;
		loadavg_file.close();
	}

	// CPU usage from /proc/stat (requires two measurements)
	int cpu_percent = 0;
	int cpu_cores = 0;
	{
		auto read_cpu_stats = []() -> std::vector<unsigned long long> {
			std::vector<unsigned long long> stats(7, 0);
			std::ifstream stat_file("/proc/stat");
			if (stat_file.is_open())
			{
				std::string line;
				std::getline(stat_file, line);
				if (line.compare(0, 3, "cpu") == 0)
				{
					sscanf(line.c_str(), "cpu %llu %llu %llu %llu %llu %llu %llu",
						&stats[0], &stats[1], &stats[2], &stats[3],
						&stats[4], &stats[5], &stats[6]);
				}
				stat_file.close();
			}
			return stats;
		};

		// Count CPU cores
		std::ifstream cpuinfo("/proc/cpuinfo");
		if (cpuinfo.is_open())
		{
			std::string line;
			while (std::getline(cpuinfo, line))
			{
				if (line.compare(0, 9, "processor") == 0)
					cpu_cores++;
			}
			cpuinfo.close();
		}
		if (cpu_cores == 0)
			cpu_cores = 1;

		// First measurement
		auto stats1 = read_cpu_stats();
		usleep(100000); // 100ms delay
		// Second measurement
		auto stats2 = read_cpu_stats();

		// Calculate delta: user, nice, system, idle, iowait, irq, softirq
		unsigned long long total1 = 0, total2 = 0;
		unsigned long long idle1 = stats1[3] + stats1[4]; // idle + iowait
		unsigned long long idle2 = stats2[3] + stats2[4];
		for (int i = 0; i < 7; i++)
		{
			total1 += stats1[i];
			total2 += stats2[i];
		}

		unsigned long long total_delta = total2 - total1;
		unsigned long long idle_delta = idle2 - idle1;

		if (total_delta > 0)
			cpu_percent = (int)(((total_delta - idle_delta) * 100) / total_delta);
	}

	// Memory info from /proc/meminfo
	long mem_total = 0, mem_free = 0, mem_buffers = 0, mem_cached = 0;
	std::ifstream meminfo("/proc/meminfo");
	if (meminfo.is_open())
	{
		std::string line;
		while (std::getline(meminfo, line))
		{
			if (line.compare(0, 9, "MemTotal:") == 0)
				sscanf(line.c_str(), "MemTotal: %ld", &mem_total);
			else if (line.compare(0, 8, "MemFree:") == 0)
				sscanf(line.c_str(), "MemFree: %ld", &mem_free);
			else if (line.compare(0, 8, "Buffers:") == 0)
				sscanf(line.c_str(), "Buffers: %ld", &mem_buffers);
			else if (line.compare(0, 7, "Cached:") == 0)
				sscanf(line.c_str(), "Cached: %ld", &mem_cached);
		}
		meminfo.close();
	}
	long mem_used = mem_total - mem_free - mem_buffers - mem_cached;
	int mem_percent = (mem_total > 0) ? (int)((mem_used * 100) / mem_total) : 0;

	// Disk info for root filesystem
	long disk_total = 0, disk_free = 0, disk_used = 0;
	int disk_percent = 0;
	struct statfs sfs;
	if (statfs("/", &sfs) == 0)
	{
		disk_total = (long)((sfs.f_blocks * sfs.f_bsize) / 1024);
		disk_free = (long)((sfs.f_bavail * sfs.f_bsize) / 1024);
		disk_used = disk_total - disk_free;
		disk_percent = (disk_total > 0) ? (int)((disk_used * 100) / disk_total) : 0;
	}

	// All mounted storage filesystems: real block devices, flash
	// filesystems and network mounts. Pseudo filesystems and duplicate
	// mounts of the same device (bind mounts) are skipped. 64-bit sizes
	// so disks >2TB survive on 32-bit boxes.
	struct SysDiskInfo
	{
		std::string device;
		std::string mount;
		std::string fstype;
		long long total;
		long long used;
		long long free;
		int percent;
	};
	std::vector<SysDiskInfo> disks;
	FILE *mtab = setmntent("/proc/mounts", "r");
	if (mtab)
	{
		struct mntent *mnt;
		while ((mnt = getmntent(mtab)) != NULL)
		{
			std::string fsname = mnt->mnt_fsname;
			std::string fstype = mnt->mnt_type;
			bool is_dev = (fsname.compare(0, 5, "/dev/") == 0);
			bool is_flash = (fstype == "ubifs" || fstype == "jffs2" || fstype == "yaffs2");
			bool is_net = (fstype == "nfs" || fstype == "nfs4" || fstype == "cifs" || fstype == "smb3");
			bool is_root = (strcmp(mnt->mnt_dir, "/") == 0);
			if (!is_dev && !is_flash && !is_net && !is_root)
				continue;
			bool seen = false;
			for (size_t i = 0; i < disks.size() && !seen; i++)
				seen = (disks[i].device == fsname);
			if (seen)
				continue;
			struct statfs dfs;
			if (statfs(mnt->mnt_dir, &dfs) != 0 || dfs.f_blocks == 0)
				continue;
			SysDiskInfo d;
			d.device = fsname;
			d.mount = mnt->mnt_dir;
			d.fstype = fstype;
			d.total = (long long)(((unsigned long long)dfs.f_blocks * dfs.f_bsize) / 1024);
			d.free = (long long)(((unsigned long long)dfs.f_bavail * dfs.f_bsize) / 1024);
			d.used = d.total - d.free;
			d.percent = (d.total > 0) ? (int)((d.used * 100) / d.total) : 0;
			disks.push_back(d);
		}
		endmntent(mtab);
	}

	// CPU temperature from thermal zones
	// Search for CPU package temp first (x86_pkg_temp, coretemp), then fall back to any available
	int cpu_temp = -1;
	std::vector<int> core_temps;
	std::string temp_zone_type;

	for (int zone = 0; zone < 20; zone++)
	{
		char zone_num[8];
		snprintf(zone_num, sizeof(zone_num), "%d", zone);
		std::string zone_path = std::string("/sys/class/thermal/thermal_zone") + zone_num;
		std::ifstream type_file(zone_path + "/type");
		if (!type_file.is_open())
			break;

		std::string type;
		std::getline(type_file, type);
		type_file.close();

		std::ifstream temp_file(zone_path + "/temp");
		if (!temp_file.is_open())
			continue;

		int temp_milli;
		temp_file >> temp_milli;
		temp_file.close();
		int temp = temp_milli / 1000;

		// CPU package temperature (preferred)
		if (type == "x86_pkg_temp" || type.find("pkg") != std::string::npos)
		{
			cpu_temp = temp;
			temp_zone_type = type;
		}
		// Core temperatures
		else if (type.find("core") != std::string::npos || type.find("Core") != std::string::npos)
		{
			core_temps.push_back(temp);
		}
		// Fallback: use first zone if no CPU-specific found yet
		else if (cpu_temp < 0 && zone == 0)
		{
			cpu_temp = temp;
			temp_zone_type = type;
		}
	}

	// If no package temp but have core temps, use max core temp
	if (cpu_temp < 0 && !core_temps.empty())
	{
		cpu_temp = *std::max_element(core_temps.begin(), core_temps.end());
		temp_zone_type = "coretemp";
	}

	// CPU model from /proc/cpuinfo
	std::string cpu_model;
	std::ifstream cpuinfo("/proc/cpuinfo");
	if (cpuinfo.is_open())
	{
		std::string line;
		while (std::getline(cpuinfo, line))
		{
			if (line.compare(0, 10, "model name") == 0)
			{
				size_t pos = line.find(':');
				if (pos != std::string::npos)
				{
					cpu_model = line.substr(pos + 2);
					break;
				}
			}
			// ARM/embedded systems may use "Processor" instead
			if (line.compare(0, 9, "Processor") == 0 || line.compare(0, 8, "Hardware") == 0)
			{
				size_t pos = line.find(':');
				if (pos != std::string::npos && cpu_model.empty())
					cpu_model = line.substr(pos + 2);
			}
		}
		cpuinfo.close();
	}

	// Kernel version from /proc/version
	std::string kernel_version;
	std::ifstream version_file("/proc/version");
	if (version_file.is_open())
	{
		std::getline(version_file, kernel_version);
		// Extract just the version number
		size_t pos = kernel_version.find(' ');
		if (pos != std::string::npos)
		{
			size_t pos2 = kernel_version.find(' ', pos + 1);
			if (pos2 != std::string::npos)
			{
				size_t pos3 = kernel_version.find(' ', pos2 + 1);
				if (pos3 != std::string::npos)
					kernel_version = kernel_version.substr(pos2 + 1, pos3 - pos2 - 1);
			}
		}
		version_file.close();
	}

	// Box info
	std::string boxvendor(g_info.hw_caps->boxvendor);
	std::string boxname(g_info.hw_caps->boxname);
	std::string boxarch(g_info.hw_caps->boxarch);

	// MAC address (legacy, kept for compatibility)
	static CNetAdapter netadapter;
	std::string mac_addr = netadapter.getMacAddr();

	// Network interfaces
	struct NetworkInterface {
		std::string name;
		std::string ip;
		std::string mac;
		bool up;
	};
	std::vector<NetworkInterface> interfaces;

	struct ifaddrs *ifaddr, *ifa;
	if (getifaddrs(&ifaddr) == 0)
	{
		for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next)
		{
			if (ifa->ifa_addr == NULL)
				continue;

			// Skip loopback
			if (strcmp(ifa->ifa_name, "lo") == 0)
				continue;

			// Check if interface already in list
			NetworkInterface *iface = nullptr;
			for (auto &i : interfaces)
			{
				if (i.name == ifa->ifa_name)
				{
					iface = &i;
					break;
				}
			}

			if (!iface)
			{
				interfaces.push_back({ifa->ifa_name, "", "", (ifa->ifa_flags & IFF_UP) != 0});
				iface = &interfaces.back();
			}

			// Get IPv4 address
			if (ifa->ifa_addr->sa_family == AF_INET)
			{
				char ip[INET_ADDRSTRLEN];
				struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
				inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof(ip));
				iface->ip = ip;
			}

			// Get MAC address from /sys/class/net/<iface>/address
			if (iface->mac.empty())
			{
				std::string mac_path = "/sys/class/net/" + iface->name + "/address";
				std::ifstream mac_file(mac_path);
				if (mac_file.is_open())
				{
					std::getline(mac_file, iface->mac);
					mac_file.close();
				}
			}
		}
		freeifaddrs(ifaddr);
	}

	// Escape strings for JSON
	auto escapeJson = [](const std::string& s) -> std::string {
		std::string result;
		for (char c : s) {
			switch (c) {
				case '"': result += "\\\""; break;
				case '\\': result += "\\\\"; break;
				case '\n': result += "\\n"; break;
				case '\r': result += "\\r"; break;
				case '\t': result += "\\t"; break;
				default: result += c;
			}
		}
		return result;
	};

	// Build JSON response
	hh->printf("{\n");
	hh->printf("  \"hostname\": \"%s\",\n", escapeJson(hostname).c_str());
	hh->printf("  \"uptime\": %ld,\n", uptime_sec);
	hh->printf("  \"load\": [%.2f, %.2f, %.2f],\n", load1, load5, load15);
	hh->printf("  \"cpu\": {\"percent\": %d, \"cores\": %d},\n", cpu_percent, cpu_cores);
	hh->printf("  \"processes\": {\"running\": %d, \"total\": %d},\n", processes_running, processes_total);
	hh->printf("  \"memory\": {\n");
	hh->printf("    \"total\": %ld,\n", mem_total);
	hh->printf("    \"used\": %ld,\n", mem_used);
	hh->printf("    \"free\": %ld,\n", mem_free + mem_buffers + mem_cached);
	hh->printf("    \"percent\": %d\n", mem_percent);
	hh->printf("  },\n");
	hh->printf("  \"disk\": {\n");
	hh->printf("    \"total\": %ld,\n", disk_total);
	hh->printf("    \"used\": %ld,\n", disk_used);
	hh->printf("    \"free\": %ld,\n", disk_free);
	hh->printf("    \"percent\": %d\n", disk_percent);
	hh->printf("  },\n");
	hh->printf("  \"disks\": [\n");
	for (size_t i = 0; i < disks.size(); i++)
	{
		const SysDiskInfo &d = disks[i];
		hh->printf("    {\"device\": \"%s\", \"mount\": \"%s\", \"fstype\": \"%s\", \"total\": %lld, \"used\": %lld, \"free\": %lld, \"percent\": %d}%s\n",
			escapeJson(d.device).c_str(),
			escapeJson(d.mount).c_str(),
			escapeJson(d.fstype).c_str(),
			d.total, d.used, d.free, d.percent,
			(i < disks.size() - 1) ? "," : "");
	}
	hh->printf("  ],\n");
	if (cpu_temp >= 0)
		hh->printf("  \"temperature\": %d,\n", cpu_temp);
	else
		hh->printf("  \"temperature\": null,\n");
	hh->printf("  \"cpu_model\": \"%s\",\n", escapeJson(cpu_model).c_str());
	hh->printf("  \"kernel\": \"%s\",\n", escapeJson(kernel_version).c_str());
	hh->printf("  \"box\": {\n");
	hh->printf("    \"vendor\": \"%s\",\n", escapeJson(boxvendor).c_str());
	hh->printf("    \"name\": \"%s\",\n", escapeJson(boxname).c_str());
	hh->printf("    \"arch\": \"%s\"\n", escapeJson(boxarch).c_str());
	hh->printf("  },\n");
	hh->printf("  \"mac\": \"%s\",\n", escapeJson(mac_addr).c_str());
	hh->printf("  \"interfaces\": [\n");
	for (size_t i = 0; i < interfaces.size(); i++)
	{
		const auto &iface = interfaces[i];
		hh->printf("    {\"name\": \"%s\", \"ip\": \"%s\", \"mac\": \"%s\", \"up\": %s}%s\n",
			escapeJson(iface.name).c_str(),
			escapeJson(iface.ip).c_str(),
			escapeJson(iface.mac).c_str(),
			iface.up ? "true" : "false",
			(i < interfaces.size() - 1) ? "," : "");
	}
	hh->printf("  ]\n");
	hh->printf("}\n");
}

//-----------------------------------------------------------------------------
// PathsCGI - return system paths as JSON
// Example: /control/paths
//-----------------------------------------------------------------------------
void CControlAPI::PathsCGI(CyhookHandler *hh)
{
	hh->printf("{\n");
	hh->printf("  \"configdir\": \"%s\",\n", CONFIGDIR);
	hh->printf("  \"zapitdir\": \"%s\",\n", ZAPITDIR);
	hh->printf("  \"datadir\": \"%s\",\n", DATADIR);
	hh->printf("  \"datadir_var\": \"%s\",\n", DATADIR_VAR);
	hh->printf("  \"controldir\": \"%s\",\n", CONTROLDIR);
	hh->printf("  \"controldir_var\": \"%s\",\n", CONTROLDIR_VAR);
	hh->printf("  \"fontdir\": \"%s\",\n", FONTDIR);
	hh->printf("  \"fontdir_var\": \"%s\",\n", FONTDIR_VAR);
	hh->printf("  \"libdir\": \"%s\",\n", LIBDIR);
	hh->printf("  \"gamesdir\": \"%s\",\n", GAMESDIR);
	hh->printf("  \"iconsdir\": \"%s\",\n", ICONSDIR);
	hh->printf("  \"iconsdir_var\": \"%s\",\n", ICONSDIR_VAR);
	hh->printf("  \"localedir\": \"%s\",\n", LOCALEDIR);
	hh->printf("  \"localedir_var\": \"%s\",\n", LOCALEDIR_VAR);
	hh->printf("  \"plugindir\": \"%s\",\n", PLUGINDIR);
	hh->printf("  \"plugindir_var\": \"%s\",\n", PLUGINDIR_VAR);
	hh->printf("  \"plugindir_mnt\": \"%s\",\n", PLUGINDIR_MNT);
	hh->printf("  \"luaplugindir\": \"%s\",\n", LUACLIENTSCRIPTDIR);
	hh->printf("  \"luaplugindir_var\": \"%s\",\n", LUACLIENTSCRIPTDIR_VAR);
	hh->printf("  \"themesdir\": \"%s\",\n", THEMESDIR);
	hh->printf("  \"themesdir_var\": \"%s\",\n", THEMESDIR_VAR);
	hh->printf("  \"webradiodir\": \"%s\",\n", WEBRADIODIR);
	hh->printf("  \"webradiodir_var\": \"%s\",\n", WEBRADIODIR_VAR);
	hh->printf("  \"webtvdir\": \"%s\",\n", WEBTVDIR);
	hh->printf("  \"webtvdir_var\": \"%s\",\n", WEBTVDIR_VAR);
	hh->printf("  \"logodir\": \"%s\",\n", LOGODIR);
	hh->printf("  \"logodir_var\": \"%s\",\n", LOGODIR_VAR);
	hh->printf("  \"lcd4l_iconsdir\": \"%s\",\n", LCD4L_ICONSDIR);
	hh->printf("  \"lcd4l_iconsdir_var\": \"%s\",\n", LCD4L_ICONSDIR_VAR);
	hh->printf("  \"private_httpddir\": \"%s\",\n", PRIVATE_HTTPDDIR);
	hh->printf("  \"public_httpddir\": \"%s\",\n", PUBLIC_HTTPDDIR);
	hh->printf("  \"hosted_httpddir\": \"%s\",\n", HOSTED_HTTPDDIR);
	hh->printf("  \"flagdir\": \"%s\"\n", FLAGDIR);
	hh->printf("}\n");
}

//-----------------------------------------------------------------------------
void CControlAPI::ShutdownCGI(CyhookHandler *hh)
{
	bool jsonFormat = (hh->getOutType() == json);

	if (hh->ParamList.empty() || jsonFormat)
	{
		NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::SHUTDOWN, CEventServer::INITID_HTTPD);
		if (jsonFormat)
		{
			hh->SetHeader(HTTP_OK, "application/json");
			hh->printf("{\"success\":true,\"action\":\"shutdown\"}\n");
		}
		else
			hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::RebootCGI(CyhookHandler *hh)
{
	bool jsonFormat = (hh->getOutType() == json);

	if (hh->ParamList.empty() || jsonFormat)
	{
		NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::REBOOT, CEventServer::INITID_HTTPD);
		if (jsonFormat)
		{
			hh->SetHeader(HTTP_OK, "application/json");
			hh->printf("{\"success\":true,\"action\":\"reboot\"}\n");
		}
		else
			hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::RestartCGI(CyhookHandler *hh)
{
	bool jsonFormat = (hh->getOutType() == json);

	if (hh->ParamList.empty() || jsonFormat)
	{
		NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::RESTART, CEventServer::INITID_HTTPD);
		if (jsonFormat)
		{
			hh->SetHeader(HTTP_OK, "application/json");
			hh->printf("{\"success\":true,\"action\":\"restart\"}\n");
		}
		else
			hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------

void CControlAPI::rc_sync(int fd)
{
	struct input_event ev;

// Check if input_event_sec macro is defined
#ifdef input_event_sec
		// Use input_event_sec and input_event_usec macros if they are defined
		struct timeval tv;
		gettimeofday(&tv, NULL);
		ev.input_event_sec = tv.tv_sec;
		ev.input_event_usec = tv.tv_usec;
#else
		// Fallback for older versions that use timeval directly
		gettimeofday(&ev.time, NULL);
#endif

	ev.type = EV_SYN;
	ev.code = SYN_REPORT;
	ev.value = 0;
	write(fd, &ev, sizeof(ev));
}

int CControlAPI::rc_send(int fd, unsigned int code, unsigned int value)
{
	struct input_event ev;

	ev.type = EV_KEY;
	ev.code = code;
	ev.value = value;
	return write(fd, &ev, sizeof(ev));
}

//-----------------------------------------------------------------------------
// The code here is based on rcsim. Thx Carjay!
void CControlAPI::RCEmCGI(CyhookHandler *hh)
{
	if (hh->ParamList.empty()) {
		hh->SendError();
		return;
	}
	std::string _keyname = hh->ParamList["1"];
	int sendcode = -1;
	for (unsigned int i = 0; sendcode == -1 && i < sizeof(keyname)
			/ sizeof(key); i++) {
		if (!strcmp(_keyname.c_str(), keyname[i].name))
			sendcode = keyname[i].code;
	}

	if (sendcode == -1) {
		printf("[nhttpd] Key %s not found\n", ylog::text(_keyname).c_str());
		hh->SendError();
		return;
	}
#if 0
	unsigned int repeat = 1;
	unsigned int delay = 250;
	if (!hh->ParamList["delay"].empty())
		delay = atoi(hh->ParamList["delay"].c_str());
	if (!hh->ParamList["duration"].empty())
		repeat = atoi(hh->ParamList["duration"].c_str()) * 1000 / delay;
	if (!hh->ParamList["repeat"].empty())
		repeat = atoi(hh->ParamList["repeat"].c_str());
#endif
	int evd = open(RC_DEVICE, O_RDWR);
	if (evd < 0)
		evd = open(RC_DEVICE_FALLBACK, O_RDWR);

	if (evd >= 0) {
		sendcode = g_RCInput->translateRevert(sendcode);
		if (rc_send(evd, sendcode, KEY_PRESSED) < 0) {
			perror("writing 'KEY_PRESSED' event failed");
			hh->SendError();
			close(evd);
			return;
		}
		rc_sync(evd);
		if (rc_send(evd, sendcode, KEY_RELEASED) < 0) {
			perror("writing 'KEY_RELEASED' event failed");
			hh->SendError();
			close(evd);
			return;
		}
		rc_sync(evd);
		close(evd);
	} else {
		g_RCInput->postMsg((neutrino_msg_t) sendcode, 0);
	}
	hh->SendOk();
}
//-----------------------------------------------------------------------------
void CControlAPI::AspectRatioCGI(CyhookHandler *hh)
{
	std::string ratio = NeutrinoAPI->getVideoAspectRatioAsString();

	// JSON format
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"aspectratio\":\"%s\"}\n", ratio.c_str());
		return;
	}

	hh->printf("%s", ratio.c_str());
}
//-----------------------------------------------------------------------------
void CControlAPI::VideoFormatCGI(CyhookHandler *hh)
{
	// JSON format for status query
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"videoformat\":\"%s\"}\n", (NeutrinoAPI->getVideoAspectRatioAsString()).c_str());
		return;
	}

	if (hh->ParamList["1"].empty() || hh->ParamList["1"] == "status") {
		hh->printf("%s",(NeutrinoAPI->getVideoAspectRatioAsString()).c_str());
		return;
	}
	if (NeutrinoAPI->setVideoAspectRatioAsString(hh->ParamList["1"]) != -1)
		hh->SendOk();
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::VideoOutputCGI(CyhookHandler *hh)
{
// FIXME: not implemented
	hh->SendOk();
}

//-----------------------------------------------------------------------------
void CControlAPI::VCROutputCGI(CyhookHandler *hh)
{
// FIXME: not implemented
	hh->SendOk();
}

//-----------------------------------------------------------------------------
void CControlAPI::AVInputModeCGI(CyhookHandler *hh)
{
// FIXME: not implemented
	hh->SendOk();
}

//-----------------------------------------------------------------------------
void CControlAPI::AudioCGI(CyhookHandler *hh)
{
	// JSON format
	if (hh->getOutType() == json)
	{
		int type = 0, layer = 0, freq = 0, mode = 0, bitrate = 0;
		if (audioDecoder)
			audioDecoder->getAudioInfo(type, layer, freq, bitrate, mode);

		const char *codec = (type == 0) ? "MPEG" : "DD";
		const char *mpegmodes[] = { "stereo", "joint_stereo", "dual_channel", "single_channel" };
		const char *ddmodes[] = { "CH1/CH2", "C", "L/R", "L/C/R", "L/R/S", "L/C/R/S", "L/R/SL/SR", "L/C/R/SL/SR" };

		const char *mode_str;
		if (type == 0)
			mode_str = (mode >= 0 && mode < 4) ? mpegmodes[mode] : "unknown";
		else
			mode_str = (mode >= 0 && mode < 8) ? ddmodes[mode] : "unknown";

		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"codec\":\"%s\",\"mode\":\"%s\",\"frequency\":%d,\"bitrate\":%d}\n",
			codec, mode_str, freq, bitrate);
		return;
	}

	if (hh->ParamList["1"].empty() || hh->ParamList["1"] == "info") {
		hh->printf("%s",(NeutrinoAPI->getAudioInfoAsString()).c_str());
		return;
	}
	//TODO: more
}

//-------------------------------------------------------------------------
void CControlAPI::VolumeCGI(CyhookHandler *hh)
{
	// JSON format: return volume and mute status
	if (hh->getOutType() == json)
	{
		unsigned int volume;
		NeutrinoAPI->Zapit->getVolume(&volume, &volume);
		bool muted = NeutrinoAPI->Zapit->getMuteStatus();
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"volume\":%u,\"muted\":%s}\n", volume, muted ? "true" : "false");
		return;
	}

	if (hh->ParamList.empty()) {//without param: show actual volumen
		unsigned int volume;
		NeutrinoAPI->Zapit->getVolume(&volume, &volume);
		hh->printf("%d", volume);
	}
	else if (hh->ParamList["1"].compare("mute") == 0)
	{
		char mute = 1;
		NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::EVT_SET_MUTE, CEventServer::INITID_HTTPD, (void *)&mute, sizeof(char));
		hh->SendOk();
	}
	else if (hh->ParamList["1"].compare("unmute") == 0)
	{
		char mute = 0;
		NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::EVT_SET_MUTE, CEventServer::INITID_HTTPD, (void *)&mute, sizeof(char));
		hh->SendOk();
	}
	else if (hh->ParamList["1"].compare("status") == 0) { // Mute status
		(NeutrinoAPI->Zapit->getMuteStatus()) ? hh->Write("1") :  hh->Write("0");
	}
	else if(!hh->ParamList["1"].empty()) { //set volume
		char vol = atol( hh->ParamList["1"].c_str() );
		NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::EVT_SET_VOLUME, CEventServer::INITID_HTTPD, (void *)&vol, sizeof(char));
		hh->SendOk();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::CryptCGI(CyhookHandler *hh)
{
	// JSON format
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");

		CZapitChannel *channel = CZapit::getInstance()->GetCurrentChannel();
		if (channel && !channel->camap.empty())
		{
			hh->printf("{\"encrypted\":true,\"caids\":[");
			bool first = true;
			for (casys_map_iterator_t it = channel->camap.begin(); it != channel->camap.end(); ++it)
			{
				if (!first) hh->printf(",");
				first = false;
				hh->printf("%d", *it);
			}
			hh->printf("]}\n");
		}
		else
		{
			hh->printf("{\"encrypted\":false,\"caids\":[]}\n");
		}
		return;
	}

	if (hh->ParamList.empty() || hh->ParamList["1"] == "info") {
		hh->printf("%s",(NeutrinoAPI->getCryptInfoAsString()).c_str());
		return;
	}
	//TODO: more
}

//-----------------------------------------------------------------------------
void CControlAPI::ChannellistCGI(CyhookHandler *hh)
{
	SendChannelList(hh);
}

void CControlAPI::LogolistCGI(CyhookHandler *hh)
{
	hh->outStart();

	std::string result = "";
	bool isFirstLine = true;
	if (!g_bouquetManager) {
		result = hh->outArray("logolist", result);
		hh->SendResult(result);
		return;
	}

	bool files = false;
	unsigned int s = hh->ParamList.size();
	for (unsigned int i = 1; i <= s; i++)
	{
		files = (hh->ParamList[itoa(i)] == "files" && hh->ParamList["files"] != "false");
		if (files)
			break;
	}

	int mode = NeutrinoAPI->Zapit->getMode();
	CBouquetManager::ChannelIterator cit = mode == CZapitClient::MODE_RADIO ? g_bouquetManager->radioChannelsBegin() : g_bouquetManager->tvChannelsBegin();
	for (; !(cit.EndOfChannels()); cit++)
	{
		std::string item = "";
		std::string id = "";
		std::string logo = "";

		std::vector<t_channel_id> v;
		CZapitChannel * channel = *cit;
		size_t pos = std::find(v.begin(), v.end(), channel->getChannelID()) - v.begin();
		if (pos < v.size())
			continue;
		v.push_back(channel->getChannelID());

		std::string logo_used = "";
		std::string logo_real = "";
		if (files)
		{
			char _real[PATH_MAX + 1] = {0};
			if (g_PicViewer->GetLogoName(channel->getChannelID(), NeutrinoAPI->GetServiceName(channel->getChannelID()), logo_used, NULL, NULL))
			{
				realpath(logo_used.c_str(), _real);
				logo_real = std::string(_real);
				if (strcmp(logo_used.c_str(), logo_real.c_str()) == 0)
					logo_real.clear();
			}
		}

		if (hh->outType == plain)
		{
			std::string outLine = string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS";%s;" PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS"", channel->getChannelID(), channel->getName().c_str(), (channel->getChannelID() & 0xFFFFFFFFFFFFULL));
			if (files)
			{
				if (!logo_used.empty())
					outLine += string_printf(";%s", logo_used.c_str());
				if (!logo_real.empty())
					outLine += string_printf(";%s", logo_real.c_str());
			}
			item = hh->outSingle(outLine);
		}
		else
		{
			item = hh->outPair("name", hh->outValue(channel->getName()), true);

			id = hh->outPair("id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID()), true);
			id += hh->outPair("short_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID() & 0xFFFFFFFFFFFFULL), false);
			item += hh->outObject("id", id, files);

			if (files)
			{
				logo = hh->outPair("used", logo_used, true);
				logo += hh->outPair("real", logo_real, false);
				item += hh->outObject("logo", logo);
			}
		}
		if (isFirstLine)
			isFirstLine = false;
		else
			result += hh->outNext();
		result += hh->outArrayItem("channel", item, false);
	}
	result = hh->outArray("logolist", result);

	hh->SendResult(result);
}
//-----------------------------------------------------------------------------
// get actual and next event data for given channel
//-----------------------------------------------------------------------------
std::string CControlAPI::_GetBouquetActualEPGItem(CyhookHandler *hh, CZapitChannel * channel)
{
	std::string result, firstEPG, secondEPG = "";
	t_channel_id current_channel = CZapit::getInstance()->GetCurrentChannelID();
	std::string timestr;
	CShortEPGData epg;

	CSectionsdClient::responseGetCurrentNextInfoChannelID currentNextInfo;
	CChannelEvent event;
	NeutrinoAPI->GetChannelEvent(channel->getChannelID(), event);

	bool return_epginfo = (hh->ParamList["epginfo"] != "false");
	CEitManager *eitManager = CEitManager::getInstance();

	result += hh->outPair("isActiveChannel", (channel->getChannelID() == current_channel) ? "true" : "false", false);

	if (event.eventID) {
		int percentage = 100;
		if (event.duration > 0)
			percentage = 100 * (time(NULL) - event.startTime) / event.duration;
		if (eitManager)
			eitManager->getCurrentNextServiceKey(channel->getChannelID(), currentNextInfo);
		timestr = timeString(event.startTime);

		firstEPG += hh->outPair("eventid", string_printf("%llu", currentNextInfo.current_uniqueKey), true);
		firstEPG += hh->outPair("description", hh->outValue(event.description), true);
		if (return_epginfo && eitManager && eitManager->getEPGidShort(currentNextInfo.current_uniqueKey, &epg))
		{
			firstEPG += hh->outPair("info1", hh->outValue(epg.info1), true);
			firstEPG += hh->outPair("info2", hh->outValue(epg.info2), true);
		}
		firstEPG += hh->outPair("startTime", timestr, true);
		firstEPG += hh->outPair("timeTotal", string_printf("%d", event.duration / 60), true);
		firstEPG += hh->outPair("timeElapsed", string_printf("%d", (time(NULL) - event.startTime) / 60), true);
		firstEPG += hh->outPair("percentage", string_printf("%d", percentage), false);

		if (currentNextInfo.flags & CSectionsdClient::epgflags::has_next) {
			timestr = timeString(currentNextInfo.next_zeit.startzeit);
			secondEPG += hh->outPair("eventid", string_printf("%llu", currentNextInfo.next_uniqueKey), true);
			secondEPG += hh->outPair("description", hh->outValue(currentNextInfo.next_name), true);
			if (return_epginfo && eitManager && eitManager->getEPGidShort(currentNextInfo.next_uniqueKey, &epg))
			{
				secondEPG += hh->outPair("info1", hh->outValue(epg.info1), true);
				secondEPG += hh->outPair("info2", hh->outValue(epg.info2), true);
			}
			secondEPG += hh->outPair("startTime", timestr, true);
			secondEPG += hh->outPair("timeTotal", string_printf("%d", currentNextInfo.next_zeit.dauer / 60), false);
		}
	}

	if(!firstEPG.empty()) {
		result += hh->outNext();
		result += hh->outObject("firstEPG", firstEPG);
	}
	if(!secondEPG.empty()) {
		result += hh->outNext();
		result += hh->outObject("secondEPG", secondEPG);
	}
	return result;
}

//-----------------------------------------------------------------------------
// produce data (collection) for given channel
std::string CControlAPI::_GetBouquetWriteItem(CyhookHandler *hh, CZapitChannel * channel, int bouquetNr, int channelNr)
{
	std::string result = "";
	bool isEPGdetails = !(hh->ParamList["epg"].empty());
	if (hh->outType == json || hh->outType == xml) {
		if (channelNr > -1)
			result += hh->outPair("number", string_printf("%u", channelNr), true);
		result += hh->outPair("id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID()), true);
		result += hh->outPair("short_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID() & 0xFFFFFFFFFFFFULL), true);
		result += hh->outPair("epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getEpgID()), true);
		result += hh->outPair("short_epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getEpgID() & 0xFFFFFFFFFFFFULL), true);
		result += hh->outPair("name", hh->outValue(channel->getName()), true);
		// api v4 hands out the logo endpoint, never a filesystem path; the
		// legacy /control/ routes keep the resolved path they always had.
		// outTypeForced is request local and only set by ExecuteV4().
		std::string logo = NeutrinoAPI->getLogoFile(channel->getChannelID());
		if (hh->outTypeForced && !logo.empty())
			logo = string_printf("/api/v4/logo?id=" PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID());
		result += hh->outPair("logo", hh->outValue(logo), false);
		if (bouquetNr > -1)
		{
			result += hh->outNext();
			result += hh->outPair("bouquetnr", string_printf("%d", bouquetNr), false);
		}
		if (isEPGdetails)
		{
			result += hh->outNext();
			result += _GetBouquetActualEPGItem(hh, channel);
		}
		result = hh->outArrayItem("channel", result, false);
	}
	else {
		CChannelEvent event;
		NeutrinoAPI->GetChannelEvent(channel->getChannelID(), event);

		if (event.eventID && isEPGdetails) {
			result += string_printf("%u "
					PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS
					" %s (%s)\n",
					channelNr,
					channel->getChannelID(),
					channel->getName().c_str(), event.description.c_str());
		} else {
			result += string_printf("%u "
					PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS
					" %s\n",
					channelNr,
					channel->getChannelID(),
					channel->getName().c_str());
		}
	}
	return result;
}
//-------------------------------------------------------------------------
// mode=tv|radio|all for the bouquet calls. /control/getmode answers in lower
// case, so accept any spelling instead of silently falling back. Zapit reports
// MODE_CURRENT while neither tv nor radio is active - callers count channels
// per mode and would come up empty on it, so never hand that out.
static int requestedChannelsMode(CyhookHandler *hh, int fallback)
{
	std::string mode = hh->ParamList["mode"];
	std::transform(mode.begin(), mode.end(), mode.begin(), ::tolower);

	if (mode == "tv")
		return CZapitClient::MODE_TV;
	if (mode == "radio")
		return CZapitClient::MODE_RADIO;
	if (mode == "all")
		return CZapitClient::MODE_ALL;

	if (fallback == CZapitClient::MODE_TV || fallback == CZapitClient::MODE_RADIO || fallback == CZapitClient::MODE_ALL)
		return fallback;
	return CZapitClient::MODE_TV;
}

//-------------------------------------------------------------------------
/** List all channels for given bouquet (or all) or show actual bouquet number
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * Get bouquet list (all) oder filtered to a given bouquet number
 * Option epg=true for actual and next epg data for each channel
 * @code
 * /control/getbouquet?[bouquet=<bouquet number>][&mode=tv|radio|all][&epg=true[&epginfo=false]]
 * @endcode
 * Get the actual used bouquet number
 * @code
 * /control/getbouquet?actual
 * @endcode
 *
 * @par output (json)
 * @code
 * /control/getbouquet?bouquet=2&format=json
 * @endcode
 * @code
 * {"success": "true",
 * "data": {
 *     "channels": [
 *         {
 *             "number": "1",
 *             "id": "12ea043100016e3d",
 *             "short_id": "43100016e3d",
 *             "epg_id": "12ea043100016e3d",
 *             "short_epg_id": "43100016e3d",
 *             "name": "ARD-TEST-1",
 *             "logo": "",
 *             "bouquetnr": "1"
 *         },
 * [...snip...]
 *         {
 *             "number": "1376",
 *             "id": "ffffffffa8aae742",
 *             "short_id": "ffffa8aae742",
 *             "epg_id": "6e5d040f00012887",
 *             "short_epg_id": "40f00012887",
 *             "name": "Tagesschau24 (WebTV)",
 *             "logo": "/share/tuxbox/neutrino/icons/logo/ffffa8aae742.png",
 *             "bouquetnr": "1"
 *         }
 *     ]
 * }
 * }
 * @endcode
 *
 * @par output (plain) output only (channel number, channel id, channel name)
 * @code
 * /control/getbouquet?bouquet=2
 * @endcode
 * @code
 * 1 12ea043100016e3d ARD-TEST-1
 * [...snip...]
 * 1376 ffffffffa8aae742 Tagesschau24 (WebTV)
 * @endcode
 *
 * @par output (xml)
 * @code
 * /control/getbouquet?bouquet=2&format=xml
 * @endcode
 * @code
 * <channels>
 * <channel>
 * 	<number>1</number>
 * 	<id>12ea043100016e3d</id>
 * 	<short_id>43100016e3d</short_id>
 * 	<epg_id>12ea043100016e3d</epg_id>
 * 	<short_epg_id>43100016e3d</short_epg_id>
 * 	<name><![CDATA[ARD-TEST-1]]></name>
 * 	<logo><![CDATA[]]></logo>
 * 	<bouquet>1</bouquet>
 * </channel>
 * [...snip...]
 * <channel>
 * 	<number>1376</number>
 * 	<id>ffffffffa8aae742</id>
 * 	<short_id>ffffa8aae742</short_id>
 * 	<epg_id>6e5d040f00012887</epg_id>
 * 	<short_epg_id>40f00012887</short_epg_id>
 * 	<name><![CDATA[Tagesschau24 (WebTV)]]></name>
 * 	<logo><![CDATA[/share/tuxbox/neutrino/icons/logo/ffffa8aae742.png]]></logo>
 * 	<bouquet>1</bouquet>
 * </channel>
 * </channels>
 * @endcode
 */
//-------------------------------------------------------------------------
void CControlAPI::GetBouquetCGI(CyhookHandler *hh)
{
	if (g_bouquetManager ==  NULL)
		return;

	TOutType outType = hh->outStart(true /*old mode*/);

	std::string result = "";
	if (!(hh->ParamList.empty())) {
		int mode = requestedChannelsMode(hh, NeutrinoAPI->Zapit->getMode());

		// Get Bouquet Number. First matching current channel
		if (hh->ParamList["1"] == "actual") {
			int actual = 0;
			for (int i = 0; i < (int) g_bouquetManager->Bouquets.size(); i++) {
				if (g_bouquetManager->existsChannelInBouquet(i, CZapit::getInstance()->GetCurrentChannelID())) {
					actual = i + 1;
					break;
				}
			}
			hh->printf("%d", actual);
		}
		else {
			int BouquetNr = -1; // -1 = all bouquets
			int startBouquet = 0;
			int bsize = (int) g_bouquetManager->Bouquets.size();
			if (!hh->ParamList["bouquet"].empty()) {
				// list for given bouquet
				BouquetNr = atoi(hh->ParamList["bouquet"].c_str());
				if (BouquetNr < 0)
					BouquetNr = 0;
				if (BouquetNr > 0)
					BouquetNr--;
				if((BouquetNr > 0) && (BouquetNr >= bsize))
					BouquetNr = bsize-1;

				startBouquet = BouquetNr;
				bsize = BouquetNr+1;
			}
			if (!(hh->ParamList["epg"].empty()))
				NeutrinoAPI->GetChannelEvents();
			const char *json_delimiter = "";
			if (mode == CZapitClient::MODE_RADIO || mode == CZapitClient::MODE_ALL)
				for (int i = startBouquet; i < bsize; i++) {
					// Bounds check (defensive against concurrent modification)
					if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
						continue;
					ZapitChannelList channels = g_bouquetManager->Bouquets[i]->radioChannels;
					int num = 1 + g_bouquetManager->radioChannelsBegin().getNrofFirstChannelofBouquet(i);
					int size = (int) channels.size();
					for (int j = 0; j < size; j++) {
						CZapitChannel * channel = channels[j];
						result += json_delimiter;
						json_delimiter = (outType == json) ? ",\n" : "";
						result += _GetBouquetWriteItem(hh, channel, i, num + j);
					}
				}
			if (mode == CZapitClient::MODE_TV || mode == CZapitClient::MODE_ALL)
				for (int i = startBouquet; i < bsize; i++) {
					// Bounds check (defensive against concurrent modification)
					if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
						continue;
					ZapitChannelList channels = g_bouquetManager->Bouquets[i]->tvChannels;
					int num = 1 + g_bouquetManager->tvChannelsBegin().getNrofFirstChannelofBouquet(i);
					int size = (int) channels.size();
					for (int j = 0; j < size; j++) {
						CZapitChannel * channel = channels[j];
						result += json_delimiter;
						json_delimiter = (outType == json) ? ",\n" : "";
						result += _GetBouquetWriteItem(hh, channel, i, num + j);
					}
				}
			result = hh->outArray("channels", result);

			hh->SendResult(result);
		}
	}
	else
		hh->SendError("no parameter");
}

//-------------------------------------------------------------------------
/** Show some infos about current or given (by full ID!) channel
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/getchannel[?format=plain|xml|json][&id=<channel_id>][&epg=true[&epginfo=false]]
 * @endcode
 *
 * @par output (json)
 * @code
 * /control/getchannel?format=json
 * @endcode
 *
 * @code
 * {
 * "success": "true",
 * "data": {
 *     "channel": [
 *         {
 *             "id": "361d03f300012b66",
 *             "short_id": "3f300012b66",
 *             "epg_id": "361d03f300012b66",
 *             "short_epg_id": "3f300012b66",
 *             "name": "ZDF HD",
 *             "logo": "/share/tuxbox/neutrino/icons/logo/3f300012b66.png"
 *         }
 *     ]
 * }
 * }
 * @endcode
 */
//-------------------------------------------------------------------------
// get actual channel info
void CControlAPI::GetChannelCGI(CyhookHandler *hh)
{
	hh->outStart();

	std::string result = "";

	t_channel_id channel_id = 0;
	if (hh->ParamList["id"].empty())
		channel_id = CZapit::getInstance()->GetCurrentChannelID();
	else
		sscanf(hh->ParamList["id"].c_str(), SCANF_CHANNEL_ID_TYPE, &channel_id);

	if (channel_id != 0)
	{
		NeutrinoAPI->GetChannelEvents();
		CZapitChannel * channel = CServiceManager::getInstance()->FindChannel48(channel_id);
		if (channel)
		{
			result = _GetBouquetWriteItem(hh, channel, -1, -1);
			result = hh->outArray("channel", result);
			hh->SendResult(result);
		}
		else
			hh->SendError(hh->ParamList["id"] + " seems wrong");
	}
	else
		hh->SendError();
}

//-------------------------------------------------------------------------
// Is bouquet i part of the requested listing? Used twice per bouquet: once for
// the bouquet itself and once to look ahead for the array separator.
static bool listedBouquet(int i, int mode, bool show_hidden, bool fav, bool show_empty)
{
	CZapitBouquet *b = g_bouquetManager->Bouquets[i];
	unsigned int channel_count = 0;

	switch (mode) {
		case CZapitClient::MODE_RADIO:
			channel_count = b->radioChannels.size();
			break;
		case CZapitClient::MODE_TV:
			channel_count = b->tvChannels.size();
			break;
		case CZapitClient::MODE_ALL:
			channel_count = b->radioChannels.size() + b->tvChannels.size();
	}
	return (channel_count || show_empty) && (!b->bHidden || show_hidden) && (!fav || b->bUser);
}

//-------------------------------------------------------------------------
/** Return all bouquets
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/getbouquets?[showhidden=true|false][&encode=true|false][&mode=tv|radio|all][&format=|xml|json]
 *
 * @endcode
 * @par
 * @e showhidden = true (default) | false -> show hidden bouquets
 * @n @e encode = true | false (default) use URLencode
 * @n @e Result: bouquet number, bouquet name *
 *
 * @par output (json)
 * @code
 * /control/getbouquets&format=json
 * @endcode
 * @code
 * {"success": "true", "data":{"bouquets": [{"number": "2",
 * "name": "ARD"
 * },
 * {"number": "12",
 * "name": "Digital Free"
 * },
 * [...snip...]
 * {"number": "23",
 * "name": "Other"
 * }
 * ]
 * }}
 * @endcode
 *
 * @par output (plain)
 * @code
 * /control/getbouquets
 * @endcode
 * @code
 * 2 ARD
 * 12 Digital Free
 * [...snip...]
 * 22 ZDFvision
 * 23 Other
 * @endcode
 *
 * @par output (xml)
 * @code
 * /control/getbouquets&format=xml
 * @endcode
 * @code
 * <bouquets>
 * <bouquet>
 * <number>2</number>
 * <name>ARD</name>
 * </bouquet>
 * [...snip...]
 * <number>23</number>
 * <name>Other</name>
 * </bouquet>
 * </bouquets>
 * @endcode
 */
//-------------------------------------------------------------------------
void CControlAPI::GetBouquetsCGI(CyhookHandler *hh)
{
	bool show_hidden = true;
	bool encode = false;
	std::string result = "";

	TOutType outType = hh->outStart();

	if (!g_bouquetManager) {
		result = hh->outArray("bouquets", result);
		hh->SendResult(result);
		return;
	}

	if (hh->ParamList["showhidden"] == "false")
		show_hidden = false;

	if (hh->ParamList["encode"] == "true")
		encode = true;

	bool fav = false;
	if (hh->ParamList["fav"] == "true")
		fav = true;

	// list bouquets without channels too (bouquet editor needs freshly
	// created, still empty bouquets); default keeps legacy filtering
	bool show_empty = (hh->ParamList["showempty"] == "true");

	int mode = requestedChannelsMode(hh, NeutrinoAPI->Zapit->getMode());

	std::string bouquet;
	for (int i = 0, size = (int) g_bouquetManager->Bouquets.size(); i < size; i++) {
		// Bounds check (defensive against concurrent modification)
		if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
			continue;

		if (!listedBouquet(i, mode, show_hidden, fav, show_empty))
			continue;

		/* The separator belongs after the last *listed* bouquet, not after the
		   last one in Bouquets. Filtered-out entries at the end of the list
		   would otherwise leave a trailing comma and break the json. */
		bool has_next = false;
		for (int j = i + 1; j < size && !has_next; j++)
			has_next = listedBouquet(j, mode, show_hidden, fav, show_empty);

		std::string item = "";
		bouquet = std::string(g_bouquetManager->Bouquets[i]->bName.c_str());
		if (encode)
			bouquet = encodeString(bouquet); // encode (URLencode) the bouquetname
		if (outType == plain)
			item = string_printf("%u", i + 1) + " " + bouquet + "\n";
		else
		{
			item = hh->outPair("number", string_printf("%u", i + 1), true);
			item += hh->outPair("name", hh->outValue(bouquet), false);
		}
		result += hh->outArrayItem("bouquet", item, has_next);
	}
	result = hh->outArray("bouquets", result);

	hh->SendResult(result);
}
//-----------------------------------------------------------------------------
//	details EPG Information for channelid
//-----------------------------------------------------------------------------
std::string CControlAPI::channelEPGformated(CyhookHandler *hh, int bouquetnr, t_channel_id channel_id, int max, long stoptime, long starttime)
{
	std::string result = "";
	std::string channelData = "";

	t_channel_id epg_id = channel_id;
	CZapitChannel * ch = CServiceManager::getInstance()->FindChannel(channel_id);
	if (ch)
		epg_id = ch->getEpgID();

	channelData += hh->outPair("channel_name", hh->outValue(NeutrinoAPI->GetServiceName(channel_id)), true);
	channelData += hh->outPair("channel_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id), true);
	channelData += hh->outPair("channel_short_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id & 0xFFFFFFFFFFFFULL), true);
	channelData += hh->outPair("epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, epg_id), true);
	channelData += hh->outPair("short_epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, epg_id & 0xFFFFFFFFFFFFULL), (bouquetnr > -1));
	if (bouquetnr > -1)
		channelData += hh->outPair("bouquetnr", string_printf("%d", bouquetnr), false);
	if (hh->outType == json)
		channelData = hh->outObject("channelData", channelData);
	int i = 0;
	CChannelEventList::iterator eventIterator;
	bool isFirstLine = true;

	CChannelEventList eList;
	CEitManager *eitManager = CEitManager::getInstance();
	if (eitManager)
		eitManager->getEventsServiceKey(epg_id, eList);

	for (eventIterator = eList.begin(); eventIterator != eList.end(); ++eventIterator) {
		// Skip events that end before starttime (filter out past events)
		if (starttime != -1 && (eventIterator->startTime + (long)eventIterator->duration) <= starttime)
			continue;
		if ((max != -1 && i >= max) || (stoptime != -1 && eventIterator->startTime >= stoptime))
			break;
		i++;
		std::string prog = "";
		if (hh->outType == plain)
			prog += hh->outSingle("");

		prog += hh->outPair("bouquetnr", string_printf("%d", bouquetnr), true);
		prog += hh->outPair("channel_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id), true);
		prog += hh->outPair("epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, epg_id), true);
		prog += hh->outPair("eventid", string_printf("%llu", eventIterator->eventID), true);
		prog += hh->outPair("eventid_hex", string_printf("%llx", eventIterator->eventID), true);
		prog += hh->outPair("start_sec", string_printf("%ld", eventIterator->startTime), true);
		char zbuffer[32] = { 0 };
		struct tm *mtime = localtime(&eventIterator->startTime);
		if (mtime) {
			strftime(zbuffer, sizeof(zbuffer) - 1, "%H:%M", mtime);
			prog += hh->outPair("start_t", std::string(zbuffer), true);
			memset(zbuffer, 0, sizeof(zbuffer));
			strftime(zbuffer, sizeof(zbuffer) - 1, "%d.%m.%Y", mtime);
			prog += hh->outPair("date", std::string(zbuffer), true);
		} else {
			prog += hh->outPair("start_t", std::string("--:--"), true);
			prog += hh->outPair("date", std::string(""), true);
		}
		prog += hh->outPair("stop_sec", string_printf("%ld", eventIterator->startTime + eventIterator->duration), true);
		time_t _stoptime = eventIterator->startTime + eventIterator->duration;
		mtime = localtime(&_stoptime);
		if (mtime) {
			strftime(zbuffer, sizeof(zbuffer) - 1, "%H:%M", mtime);
			prog += hh->outPair("stop_t", std::string(zbuffer), true);
		} else {
			prog += hh->outPair("stop_t", std::string("--:--"), true);
		}
		prog += hh->outPair("duration_min", string_printf("%d", (int) (eventIterator->duration / 60)), true);

		if (!(hh->ParamList["details"].empty())) {
			CShortEPGData epg;
			if (eitManager && eitManager->getEPGidShort(eventIterator->eventID, &epg)) {
				prog += hh->outPair("info1", hh->outValue(epg.info1), true);
				prog += hh->outPair("info2", hh->outValue(epg.info2), true);
			}
		}
		prog += hh->outPair("description", hh->outValue(eventIterator->description), false);

		if(isFirstLine)
			isFirstLine = false;
		else
			result += hh->outNext();
		result += hh->outArrayItem("prog", prog, false);
	}
	if(hh->outType == json)
		result = hh->outArray("progData", result);
	result = channelData + hh->outNext() + result;
	return result;
}


//-----------------------------------------------------------------------------
// Detailed EPG list in XML or JSON
//-----------------------------------------------------------------------------
void CControlAPI::epgDetailList(CyhookHandler *hh)
{
	// ------ get parameters -------
	// max = maximal output items
	int max = -1;
	if (!(hh->ParamList["max"].empty()))
		max = atoi(hh->ParamList["max"].c_str());

	// stoptime = maximal output items until starttime >= stoptime
	long stoptime = -1;
	if (!(hh->ParamList["stoptime"].empty()))
		stoptime = atol(hh->ParamList["stoptime"].c_str());

	// starttime = skip events that end before this time (filter past events)
	long starttime = -1;
	if (!(hh->ParamList["starttime"].empty()))
		starttime = atol(hh->ParamList["starttime"].c_str());

	// determine channelid
	t_channel_id channel_id = (t_channel_id) -1;
	if (!(hh->ParamList["channelid"].empty())) {
		sscanf(hh->ParamList["channelid"].c_str(), SCANF_CHANNEL_ID_TYPE, &channel_id);
	}
	else if (!(hh->ParamList["channelname"].empty())) {
		channel_id = NeutrinoAPI->ChannelNameToChannelId(hh->ParamList["channelname"].c_str());
	}

	// or determine bouquetnr -> iterate the bouquet
	int bouquetnr = -1;
	bool all_bouquets = false;

	if (hh->ParamList["bouquetnr"] == "all")
		all_bouquets = true;
	else if (!(hh->ParamList["bouquetnr"].empty())) {
		int tmp = atoi(hh->ParamList["bouquetnr"].c_str());
		if (tmp >= 1)  // bouquetnr is 1-based from API
			bouquetnr = tmp - 1;
	}

	// fallback
	if ((channel_id == (t_channel_id) -1) && (bouquetnr == -1))
	{
		channel_id = CZapit::getInstance()->GetCurrentChannelID();
		//all_bouquets = true; //better, but broken
	}

	// ------ validate before output ------
	// Cache bouquet size once to avoid race conditions (TOCTOU)
	int cached_bouquet_size = 0;
	if (bouquetnr >= 0 || all_bouquets) {
		if (!g_bouquetManager) {
			hh->SendError();
			return;
		}
		cached_bouquet_size = (int) g_bouquetManager->Bouquets.size();
		if (bouquetnr >= 0 && !all_bouquets && bouquetnr >= cached_bouquet_size) {
			hh->SendError();
			return;
		}
	}

	// ------ generate output ------
	hh->outStart(true /*old mode*/);
	std::string result = "";

	if (bouquetnr >= 0 || all_bouquets) {
		int bouquet_size = cached_bouquet_size;  // use cached size
		int start_bouquet = 0;

		if(bouquetnr >= 0 && !all_bouquets) {
			start_bouquet = bouquetnr;
			bouquet_size = bouquetnr+1;
		}
		// list all bouquets			if(encode)
		ZapitChannelList channels;
		int mode = NeutrinoAPI->Zapit->getMode();

		for (int i = start_bouquet; i < bouquet_size; i++) {
			// Bounds check (defensive against concurrent modification)
			if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
				continue;
			channels = mode == CZapitClient::MODE_RADIO ? g_bouquetManager->Bouquets[i]->radioChannels : g_bouquetManager->Bouquets[i]->tvChannels;
			std::string bouquet = std::string(g_bouquetManager->Bouquets[i]->bName.c_str());
			bouquet = encodeString(bouquet); // encode (URLencode) the bouquetname
			std::string res_channels = "";

			for (int j = 0, csize = (int) channels.size(); j < csize; j++) {
				CZapitChannel * channel = channels[j];
				res_channels += hh->outArrayItem("channel", channelEPGformated(hh, j + 1, channel->getChannelID(), max, stoptime, starttime), j<csize-1);
			}
			if(all_bouquets) {
				res_channels = hh->outPair("number", string_printf("%d", i + 1), true) +
						hh->outPair("name", hh->outValue(bouquet), true) +
						res_channels;
				result += hh->outArrayItem("bouquet", res_channels, i < bouquet_size-1);
			}
			else
				result += res_channels;
		}
	}
	else
		// list one channel, no bouquetnr given
		result = channelEPGformated(hh, 0, channel_id, max, stoptime, starttime);

	result = hh->outObject("epglist", result);

	hh->SendResult(result);
}
//-------------------------------------------------------------------------------------------------
inline static bool sortByDateTime (const CChannelEvent& a, const CChannelEvent& b)
{
	return a.startTime < b.startTime;
}
extern const char * GetGenre(const unsigned char contentClassification); // UTF-8

void CControlAPI::EpgSearchXMLCGI(CyhookHandler *hh) 
{
	SendFoundEvents(hh, true);
}

//-------------------------------------------------------------------------
/** Return EPG search data
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/epgsearch?<keywords>
 * or
 * /control/epgsearch?search=<keywords>[&epginfo=true|false|search][&format=plain|xml|json]
 * @endcode
 */

//-------------------------------------------------------------------------
void CControlAPI::EpgSearchCGI(CyhookHandler *hh)
{
	SendFoundEvents(hh);
}

void CControlAPI::SendFoundEvents(CyhookHandler *hh, bool xml_format)
{
	if (hh->ParamList.empty())
	{
		hh->SendError();
		return;
	}

	std::string result ="";
	std::string item = "";
	CChannelEventList evtlist;

	bool search_epginfo = (hh->ParamList["epginfo"] != "false");
	bool return_epginfo = (hh->ParamList["epginfo"] == "true" || hh->ParamList["epginfo"].empty());

	std::string search_keyword = (hh->ParamList["search"].empty()) ? hh->ParamList["1"] : hh->ParamList["search"];
	const int search_epg_item = search_epginfo ? 5 /*SEARCH_EPG_ALL*/ : 1 /*SEARCH_EPG_TITLE*/;

	if (xml_format) // to stay backward compatible :/
		hh->ParamList["format"] = "xml";
	hh->outStart(true /*old mode*/);

	/* TODO: maybe add following options as in tuxbox neutrino
		hh->ParamList["epgitem"]
		hh->ParamList["mode"]
		hh->ParamList["channelid"]
		hh->ParamList["channelname"]
		hh->ParamList["bouquet"]
	*/

	/* The list objects belong to the main thread, which deletes and
	   creates them again while this runs on a connection thread; the ids
	   are a copy channelsInit() makes when it builds the lists. */
	std::vector<t_channel_id> v = CNeutrinoApp::getInstance()->getActiveListChannelIds();
	std::map<t_channel_id, t_channel_id> ch_id_map;
	std::vector<t_channel_id>::iterator it;
	for (it = v.begin(); it != v.end(); ++it)
	{
		ch_id_map[*it & 0xFFFFFFFFFFFFULL] = *it;
	}

	CEitManager *eitManager = CEitManager::getInstance();
	if (eitManager)
		eitManager->getEventsServiceKey(0, evtlist, search_epg_item, search_keyword, true);

	if (!evtlist.empty())
	{
		std::map<t_channel_id, t_channel_id>::iterator map_it;
		CChannelEventList::iterator e;
		for (e = evtlist.begin(); e != evtlist.end(); ++e)
		{
			map_it = ch_id_map.find(e->channelID);
			if (map_it != ch_id_map.end())
			{
				e->channelID = map_it->second;//map channelID48 to channelID
			}
			else
			{
				evtlist.erase(e--);// remove event for not found channels in channelList
			}
		}
	}
	if (!evtlist.empty())
	{
		sort(evtlist.begin(), evtlist.end(), sortByDateTime);
	}

	time_t azeit=time(NULL);
	CShortEPGData epg;
	CEPGData longepg;
	char tmpstr[256] ={0};
	std::string genre;
	CChannelEventList::iterator eventIterator;
	unsigned int u_azeit = ( azeit > -1)? azeit:0;
	for (eventIterator = evtlist.begin(); eventIterator != evtlist.end(); ++eventIterator)
	{
		bool got_next = (eventIterator != (evtlist.end() - 1));
		if (eitManager && eitManager->getEPGidShort(eventIterator->eventID, &epg))
		{
			if( (eventIterator->startTime+eventIterator->duration) < u_azeit)
				continue;

			t_channel_id chan_id = eventIterator->channelID;
			t_channel_id epg_id = chan_id;
			{
				/* zapit changes the channel map under this lock */
				CServiceManager::ChannelGuard guard;
				CZapitChannel * ch = CServiceManager::getInstance()->FindChannel(chan_id);
				if (ch)
					epg_id = ch->getEpgID();
			}

			struct tm *tmStartZeit = localtime(&eventIterator->startTime);
			item.clear();
			if (hh->outType == json || hh->outType == xml)
			{
				item += hh->outPair("channelname", NeutrinoAPI->GetServiceName(chan_id), true);
				item += hh->outPair("epgtitle", hh->outValue(epg.title), true);
				if (return_epginfo) {
					item += hh->outPair("info1", hh->outValue(epg.info1), true);
					item += hh->outPair("info2", hh->outValue(epg.info2), true);
				}
				if (eitManager && eitManager->getEPGid(eventIterator->eventID, eventIterator->startTime, &longepg))
					{
					item += hh->outPair("fsk", string_printf("%u", longepg.fsk), true);
					genre = "";
#ifdef FULL_CONTENT_CLASSIFICATION
					if (!longepg.contentClassification.empty())
						genre = GetGenre(longepg.contentClassification[0]);
#else
					if (longepg.contentClassification)
						genre = GetGenre(longepg.contentClassification);
#endif
					item += hh->outPair("genre", ZapitTools::UTF8_to_UTF8XML(genre.c_str()), true);
				}
				strftime(tmpstr, sizeof(tmpstr), "%Y-%m-%d", tmStartZeit );
				item += hh->outPair("date", tmpstr, true);
				strftime(tmpstr, sizeof(tmpstr), "%H:%M", tmStartZeit );
				item += hh->outPair("time", tmpstr, true);
				item += hh->outPair("duration", string_printf("%d", eventIterator->duration / 60), true);
				item += hh->outPair("channel_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, chan_id), true);
				item += hh->outPair("epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, epg_id), true);
				item += hh->outPair("eventid", string_printf("%llu", eventIterator->eventID), false);

				result += hh->outArrayItem("item", item, got_next);
			}
			else // outType == plain
			{
				std::string datetimer_str ;
				strftime(tmpstr, sizeof(tmpstr), "%Y-%m-%d %H:%M", tmStartZeit );
				datetimer_str = tmpstr;
				datetimer_str += " ";
				datetimer_str += g_Locale->getText(CLocaleManager::getMonth(tmStartZeit));
				datetimer_str += " ";
				datetimer_str += g_Locale->getText(CLocaleManager::getWeekday(tmStartZeit));
				snprintf(tmpstr, sizeof(tmpstr)," [%d min]",eventIterator->duration / 60);
				datetimer_str += tmpstr;

				result += hh->outSingle(datetimer_str);
				result += hh->outSingle(NeutrinoAPI->GetServiceName(chan_id));
				result += hh->outSingle(epg.title);
				if (return_epginfo) {
					if(!epg.info1.empty())
						result += hh->outSingle(epg.info1);
					if(!epg.info2.empty())
						result += hh->outSingle(epg.info2);
				}
				if (eitManager && eitManager->getEPGid(eventIterator->eventID, eventIterator->startTime, &longepg)) {
					result += hh->outSingle(string_printf("fsk:%u", longepg.fsk));
					genre = "";
#ifdef FULL_CONTENT_CLASSIFICATION
					if (!longepg.contentClassification.empty())
						genre = GetGenre(longepg.contentClassification[0]);
#else
					if (longepg.contentClassification)
						genre = GetGenre(longepg.contentClassification);
#endif
					if(!genre.empty())
						result += hh->outSingle(ZapitTools::UTF8_to_UTF8XML(genre.c_str()));
				}
				result += hh->outSingle("----------------------------------------------------------");
			}
		}
	}
	result = hh->outArray("epgsearch", result);

	hh->SendResult(result);
}

//-------------------------------------------------------------------------
/** Return EPG data
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/epg
 * /control/epg?<channelid64> 64Bit, hex
 * /control/epg?id=<channelid>
 * /control/epg?search=<keywords>
 * /control/epg?eventid=<eventid>
 * /control/epg?ext
 * /control/epg?xml=true&channelid=<channelid>|channelname=<channel name>[&details=true][&max=<max items>][&stoptime=<long:stop time>][&starttime=<long:start time>]
 *  	details=true : Show EPG Info1 and info2
 *		stoptime : show only items until starttime >= stoptime
 *		starttime : skip items that end before starttime (filter past events)
 * @endcode
 */

//-------------------------------------------------------------------------
void CControlAPI::EpgCGI(CyhookHandler *hh)
{
	bool param_empty = hh->ParamList.empty();
	hh->SetHeader(HTTP_OK, "text/plain; charset=UTF-8"); // default
	// Detailed EPG list in XML or JSON
	if (hh->getOutType() == xml || hh->getOutType() == json || !hh->ParamList["detaillist"].empty()) {
		epgDetailList(hh);
	}
	// Standard list normal or extended
	else if (param_empty || hh->ParamList["1"] == "ext") {
		hh->SetHeader(HTTP_OK, "text/plain; charset=UTF-8");
		bool isExt = (hh->ParamList["1"] == "ext");
		CChannelEvent event;
		NeutrinoAPI->GetChannelEvents();

		int mode = NeutrinoAPI->Zapit->getMode();
		CBouquetManager::ChannelIterator cit = mode == CZapitClient::MODE_RADIO ? g_bouquetManager->radioChannelsBegin() : g_bouquetManager->tvChannelsBegin();
		for (; !(cit.EndOfChannels()); cit++) {
			CZapitChannel *channel = *cit;
			NeutrinoAPI->GetChannelEvent(channel->getChannelID(), event);
			if (event.eventID) {
				if (!isExt) {
					hh->printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS " %" PRIu64 " %s\n", channel->getChannelID(), event.eventID, event.description.c_str());
				}
				else { // ext output
					hh->printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS " %" PRIdMAX " %u %" PRIu64 " %s\n", channel->getChannelID(), static_cast<intmax_t>(event.startTime), event.duration, event.eventID, event.description.c_str());
				}
			}
		}
	}
	else if (!hh->ParamList["search"].empty())
	{
		SendFoundEvents(hh, (hh->getOutType() == xml));
	}
	// query details for given eventid
	else if (!hh->ParamList["eventid"].empty()) {
		//special epg query
		uint64_t epgid = 0;
		sscanf(hh->ParamList["eventid"].c_str(), "%" SCNu64 "", &epgid);
		CShortEPGData epg;
		CEitManager *eitManager = CEitManager::getInstance();
		if (eitManager && eitManager->getEPGidShort(epgid, &epg)) {
			hh->WriteLn(epg.title);
			hh->WriteLn(epg.info1);
			hh->WriteLn(epg.info2);
		}
	}
	else if (!hh->ParamList["eventid2fsk"].empty()) {
		if (!hh->ParamList["starttime"].empty()) {
			uint64_t epgid = 0;
			sscanf(hh->ParamList["fskid"].c_str(), "%" SCNu64 "", &epgid);
			// Use strtoll for portable time_t parsing (avoids type mismatch on 32-bit systems)
			time_t starttime = (time_t) strtoll(hh->ParamList["starttime"].c_str(), NULL, 10);
			CEPGData longepg;
			CEitManager *eitManager = CEitManager::getInstance();
			if (eitManager && eitManager->getEPGid(epgid, starttime, &longepg)) {
				hh->printf("%u\n", longepg.fsk);
				return;
			}
		}
		hh->SendError();
	}
	// list EPG for channel id
	else if (!(hh->ParamList["id"].empty())) {
		t_channel_id channel_id = 0;
		sscanf(hh->ParamList["id"].c_str(), SCANF_CHANNEL_ID_TYPE, &channel_id);
		CChannelEventList eList;
		CEitManager *eitManager = CEitManager::getInstance();
		if (eitManager)
			eitManager->getEventsServiceKey(channel_id, eList);
		CChannelEventList::iterator eventIterator;
		for (eventIterator = eList.begin(); eventIterator != eList.end(); ++eventIterator) {
			CShortEPGData epg;
			if (eitManager && eitManager->getEPGidShort(eventIterator->eventID, &epg)) {
				hh->printf("%" PRIu64 " %" PRIdMAX " %d\n", eventIterator->eventID, static_cast<intmax_t>(eventIterator->startTime), eventIterator->duration);
				hh->printf("%s\n", epg.title.c_str());
				hh->printf("%s\n", epg.info1.c_str());
				hh->printf("%s\n\n", epg.info2.c_str());
			}
		}
	}
	// list EPG for channelID 64Bit
	else {
		//eventlist for a chan
		t_channel_id channel_id = 0;
		sscanf(hh->ParamList["1"].c_str(), SCANF_CHANNEL_ID_TYPE, &channel_id);
		SendEventList(hh, channel_id);
	}
}

//-----------------------------------------------------------------------------
void CControlAPI::VersionCGI(CyhookHandler *hh)
{
	sendVersionInfo(hh);
}
//-----------------------------------------------------------------------------
// JSON endpoint for all software versions and support info
void CControlAPI::VersionsCGI(CyhookHandler *hh)
{
	// The web interface's version from the version.txt its pages ship
	// Use runtime config paths (same priority as mod_sendfile: public -> private -> hosted)
	std::string yweb_version = "";
	std::string yweb_date = "";

	std::vector<std::string> search_paths;
	search_paths.push_back(hh->WebserverConfigList["WebsiteMain.override_directory"]); // public
	search_paths.push_back(hh->WebserverConfigList["WebsiteMain.directory"]);          // private
	search_paths.push_back(hh->WebserverConfigList["WebsiteMain.hosted_directory"]);   // hosted

	for (size_t i = 0; i < search_paths.size() && yweb_version.empty(); i++)
	{
		if (search_paths[i].empty())
			continue;
		std::string path = search_paths[i] + "/version.txt";
		std::ifstream yweb_file(path);
		if (yweb_file.is_open())
		{
			std::string line;
			while (std::getline(yweb_file, line))
			{
				if (line.compare(0, 8, "version=") == 0)
					yweb_version = line.substr(8);
				else if (line.compare(0, 5, "date=") == 0)
					yweb_date = line.substr(5);
			}
			yweb_file.close();
		}
	}

	// Get support URLs from central source (shared with imageinfo GUI)
	CSupportInfo &support = CSupportInfo::getInstance();

	hh->printf("{\n");
	hh->printf("  \"neutrino\": \"%s\",\n", PACKAGE_VERSION);
	hh->printf("  \"neutrino_name\": \"%s\",\n", PACKAGE_NAME);
#ifdef PACKAGE_VERSION_GIT
	hh->printf("  \"neutrino_git\": \"%s\",\n", PACKAGE_VERSION_GIT);
#endif
	hh->printf("  \"api\": \"%s\",\n", HTTPD_VERSION);
	// Kept for readers that ask for it; the core has no version of its own any more.
	hh->printf("  \"yhttpd\": \"%s\",\n", HTTPD_VERSION);
	if (!yweb_version.empty())
	{
		hh->printf("  \"yweb\": \"%s\",\n", yweb_version.c_str());
		if (!yweb_date.empty())
			hh->printf("  \"yweb_date\": \"%s\",\n", yweb_date.c_str());
	}
	hh->printf("  \"server\": \"%s\",\n", WEBSERVERNAME);
	// Support URLs from CSupportInfo (central source)
	hh->Write("  \"links\": {\n");
	if (support.hasHomepage())
		hh->printf("    \"homepage\": \"%s\",\n", support.getHomepage().c_str());
	hh->printf("    \"docs\": \"%s\",\n", support.getDocs().c_str());
	hh->printf("    \"forum\": \"%s\"\n", support.getForum().c_str());
	hh->Write("  },\n");
	// Copyright from CSupportInfo (central source)
	hh->Write("  \"copyright\": {\n");
	hh->printf("    \"holder\": \"%s\",\n", support.getCopyrightHolder().c_str());
	hh->printf("    \"year\": \"%s\",\n", support.getCopyrightYear().c_str());
	hh->printf("    \"text\": \"%s\"\n", support.getCopyright().c_str());
	hh->Write("  }\n");
	hh->Write("}\n");
}
//-----------------------------------------------------------------------------
void CControlAPI::ReloadNeutrinoSetupCGI(CyhookHandler *hh)
{
	NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::RELOAD_SETUP, CEventServer::INITID_HTTPD);
	hh->SendOk();
}

void CControlAPI::ReloadPluginsCGI(CyhookHandler *hh)
{
	if (g_Plugins ==  NULL)
		return;

	g_Plugins->loadPlugins();
	hh->SendOk();
}

//-----------------------------------------------------------------------------
// List available plugins
// Example: /control/plugins?format=json  /api/v4/plugins
//-----------------------------------------------------------------------------
void CControlAPI::PluginsCGI(CyhookHandler *hh)
{
	hh->SetHeader(HTTP_OK, "application/json");

	if (g_Plugins == NULL)
	{
		hh->SendError("no plugins available");
		return;
	}

	hh->printf("{\"plugins\":[");
	int count = g_Plugins->getNumberOfPlugins();
	for (int i = 0; i < count; i++)
	{
		hh->printf("%s{\"number\":%d,\"name\":\"%s\",\"type\":%d,\"description\":\"%s\",\"hidden\":%s}",
			(i > 0) ? "," : "",
			i,
			json_convert_string(g_Plugins->getName(i)).c_str(),
			g_Plugins->getType(i),
			json_convert_string(g_Plugins->getDescription(i)).c_str(),
			g_Plugins->isHidden(i) ? "true" : "false");
	}
	hh->printf("]}\n");
}

/* What a bouquet command answers while the box edits or reloads its bouquets:
   the command changes nothing then (coreapi::editgate). */
static const char kBouquetsEdited[] = "the box is editing or reloading its bouquets";

void CControlAPI::ReloadChannelsCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	coreapi::channels::BouquetWrite::markSent();
	if(hh->ParamList["hardreload"].empty())
		CServiceManager::getInstance()->SaveServices(true, true);
	if (g_bouquetManager)
		g_bouquetManager->setWebchannelsReloadReason(hh->ParamList["hardreload"].empty() ? "webif_reload" : "webif_hardreload");
	NeutrinoAPI->Zapit->reinitChannels();
	CNeutrinoApp::getInstance()->SDTreloadChannels = false;
	hh->SendOk();
}

#if defined(SCREENSHOT) || defined(ENABLE_GRAPHLCD)
/* A picture's name names a file directly in /tmp: no slash, which would
   lead out of it, and no control character, a NUL among them, which would
   cut the name short or break the lines the capture writes it into. */
static bool screenshotNameOk(const std::string &name)
{
	if (name.empty() || name.find('/') != std::string::npos)
		return false;
	for (size_t i = 0; i < name.size(); i++)
		if ((unsigned char) name[i] < 0x20 || name[i] == 0x7f)
			return false;
	return true;
}
#endif

#ifdef SCREENSHOT
void CControlAPI::ScreenshotCGI(CyhookHandler *hh)
{
	bool enableOSD = true;
	bool enableVideo = true;
	std::string filename = "screenshot";

	if(hh->ParamList["osd"] == "0")
		enableOSD = false;
	if(hh->ParamList["video"] == "0")
		enableVideo = false;
	if(!hh->ParamList["name"].empty())
		filename = hh->ParamList["name"];
	// a name and not a path: the picture stays in /tmp, where it is read
	if (!screenshotNameOk(filename)) {
		hh->SendError();
		return;
	}

	CScreenShot * screenshot = new CScreenShot("/tmp/" + filename + ".png", (CScreenShot::screenshot_format_t)0 /*PNG*/);
	if(screenshot){
		screenshot->EnableOSD(enableOSD);
		screenshot->EnableVideo(enableVideo);
		if (screenshot->StartSync())
			hh->SendOk();
		else if (screenshot->Excluded())
			// nothing was written: the TV showed a password
			hh->SendError("the screen shows a password");
		else
			hh->SendError();
		delete screenshot;
	}
}
#endif

#ifdef ENABLE_GRAPHLCD
void CControlAPI::GlcdScreenshotCGI(CyhookHandler *hh)
{
	std::string filename = "screenshot-glcd";

	if(!hh->ParamList["name"].empty())
		filename = hh->ParamList["name"];
	if (!screenshotNameOk(filename)) {
		hh->SendError();
		return;
	}

	filename = "/tmp/" + filename + ".png";

	/* Never made by a request, and written by the display's own call, which
	   keeps it from being deleted meanwhile. */
	if (!cGLCD::displayReady()) {
		hh->SendError();
		return;
	}
	/* The display can mirror the OSD, so it is pictured like the screen
	   (captureguard): the bitmap is written into a file no name reaches,
	   and that is given the name only once captureguard still agrees. */
	captureguard::Capture capture;
	if (!capture.admitted()) {
		hh->SendError("the screen shows a password");
		return;
	}
	captureguard::Staging staging;
	const bool written = staging.ok()
		&& cGLCD::dumpDisplay(cGLCD::PNG, staging.path().c_str());
	if (written && !capture.clean()) {
		hh->SendError("the screen shows a password");
		return;
	}
	if (written && staging.publish(filename))
		hh->SendOk();
	else
		hh->SendError();
}
#endif

//-----------------------------------------------------------------------------
void CControlAPI::ZaptoCGI(CyhookHandler *hh)
{
	if (hh->ParamList.empty())
	{
		hh->printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS
			   "\n",
			   NeutrinoAPI->Zapit->getCurrentServiceID());
		return;
	}
	else
	{
		if (hh->ParamList["1"] == "getpids")		// getpids !
			SendcurrentVAPid(hh);
		else if (hh->ParamList["1"] == "getallpids")		// getpids !
			SendAllCurrentVAPid(hh);
		else if (hh->ParamList["1"] == "stopplayback")
		{
			if(NeutrinoAPI->Zapit->isPlayBackActive()){
				NeutrinoAPI->Zapit->stopPlayBack();
				NeutrinoAPI->Sectionsd->setPauseScanning(true);
			}
			hh->SendOk();
		}
		else if (hh->ParamList["1"] == "startplayback")
		{
			if(!NeutrinoAPI->Zapit->isPlayBackActive()){
				NeutrinoAPI->Zapit->startPlayBack();
				NeutrinoAPI->Sectionsd->setPauseScanning(false);
				dprintf("start playback requested..\n");
			}
			hh->SendOk();
		}
		else if (hh->ParamList["1"] == "statusplayback")
			hh->Write((char *) (NeutrinoAPI->Zapit->isPlayBackActive() ? "1" : "0"));
		else if (hh->ParamList["1"] == "stopsectionsd")
		{
			NeutrinoAPI->Sectionsd->setPauseScanning(true);
			hh->SendOk();
		}
		else if (hh->ParamList["1"] == "startsectionsd")
		{
			NeutrinoAPI->Sectionsd->setPauseScanning(false);
			hh->SendOk();
		}
		else if (hh->ParamList["1"] == "statussectionsd")
			hh->Write((char *) (NeutrinoAPI->Sectionsd->getIsScanningActive() ? "1" : "0"));
		else if (hh->ParamList["1"] == "getallsubchannels")
		{
			t_channel_id current_channel = NeutrinoAPI->Zapit->getCurrentServiceID();
			CSectionsdClient::LinkageDescriptorList desc;
			CSectionsdClient::responseGetCurrentNextInfoChannelID currentNextInfo;
			CEitManager *eitManager = CEitManager::getInstance();
			if (eitManager)
				eitManager->getCurrentNextServiceKey(current_channel, currentNextInfo);

			if (eitManager && currentNextInfo.flags & CSectionsdClient::epgflags::current_has_linkagedescriptors &&
			    eitManager->getLinkageDescriptorsUniqueKey(currentNextInfo.current_uniqueKey, desc))
			{
				CZapitChannel * channel = CServiceManager::getInstance()->FindChannel(current_channel);
				t_satellite_position satellitePosition = channel->getSatellitePosition();
				for(unsigned int i=0; i< desc.size(); i++)
				{
					t_channel_id sub_channel_id =
						      ((uint64_t) ( satellitePosition >= 0 ? satellitePosition : (uint64_t)(0xF000+ abs(satellitePosition))) << 48) |
						      (uint64_t) CREATE_CHANNEL_ID(desc[i].serviceId, desc[i].originalNetworkId, desc[i].transportStreamId);
					hh->printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS
						   " %s\n",
						   sub_channel_id,
						   (desc[i].name).c_str());
				}
			}
		}
		else if (!hh->ParamList["subchannel"].empty())
		{
			extern CRemoteControl * g_RemoteControl;
			if (!g_RemoteControl->subChannels.empty())
			{
				NeutrinoAPI->ZapToSubService(hh->ParamList["subchannel"].c_str());
				hh->SendOk();
			}
			else
				hh->SendError();
		}
		else if (!hh->ParamList["name"].empty())
		{
			t_channel_id channel_id;
			channel_id = NeutrinoAPI->ChannelNameToChannelId(hh->ParamList["name"]);
			if(channel_id != (t_channel_id)-1)
			{
				NeutrinoAPI->ZapToChannelId(channel_id);
				hh->SendOk();
			}
			else
				hh->SendError();
		}
		else
		{
			NeutrinoAPI->ZapTo(hh->ParamList["1"].c_str());

			hh->SendOk();
		}
		return;
	}
	hh->SendError();
	return;
}

//-----------------------------------------------------------------------------
void CControlAPI::StartPluginCGI(CyhookHandler *hh)
{
	std::string pluginname;
	if (!(hh->ParamList.empty()))
	{
		if (!hh->ParamList["name"].empty())
		{
			pluginname = hh->ParamList["name"];
			//pluginname=decodeString(pluginname);
			NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::EVT_START_PLUGIN,
							    CEventServer::INITID_HTTPD,
							    (void *) pluginname.c_str(),
							    pluginname.length() + 1);

			hh->SendOk();
		}
		else
			hh->SendError();
	}
	else
		hh->SendError();
}

//-----------------------------------------------------------------------------
void CControlAPI::LCDAction(CyhookHandler *hh)
{
	// JSON format: return LCD settings
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"power\":%s,\"brightness\":%d,\"standby_brightness\":%d,\"dim_brightness\":%d,\"scroll\":%s}\n",
			g_settings.lcd_setting[SNeutrinoSettings::LCD_POWER] ? "true" : "false",
			g_settings.lcd_setting[SNeutrinoSettings::LCD_BRIGHTNESS],
			g_settings.lcd_setting[SNeutrinoSettings::LCD_STANDBY_BRIGHTNESS],
			g_settings.lcd_setting_dim_brightness,
			g_settings.lcd_scroll ? "true" : "false");
		return;
	}

	hh->SendOk();
}

//-------------------------------------------------------------------------
// Send functions (for ExecuteCGI)
//-------------------------------------------------------------------------
void CControlAPI::SendEventList(CyhookHandler *hh, t_channel_id channel_id)
{
	int pos = 0;
	CChannelEventList eList;
	CEitManager *eitManager = CEitManager::getInstance();
	if (eitManager)
		eitManager->getEventsServiceKey(channel_id, eList);
	CChannelEventList::iterator eventIterator;

	for (eventIterator = eList.begin(); eventIterator != eList.end(); ++eventIterator, pos++)
		hh->printf("%llu %ld %d %s\n", eventIterator->eventID, eventIterator->startTime, eventIterator->duration, eventIterator->description.c_str());
}

//-----------------------------------------------------------------------------
void CControlAPI::SendChannelList(CyhookHandler *hh, bool currentTP)
{
	t_channel_id current_channel = 0;
	std::vector<t_channel_id> v;

	if(currentTP){
		current_channel = CZapit::getInstance()->GetCurrentChannelID();
		current_channel=(current_channel>>16);
	}

	// JSON format
	if (hh->getOutType() == json)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		if (!g_bouquetManager)
		{
			hh->printf("{\"channels\":[]}\n");
			return;
		}

		int mode = NeutrinoAPI->Zapit->getMode();
		CBouquetManager::ChannelIterator cit = mode == CZapitClient::MODE_RADIO ? g_bouquetManager->radioChannelsBegin() : g_bouquetManager->tvChannelsBegin();

		hh->printf("{\"mode\":\"%s\",\"channels\":[", mode == CZapitClient::MODE_RADIO ? "radio" : "tv");
		bool first = true;
		for (; !(cit.EndOfChannels()); cit++)
		{
			CZapitChannel *channel = *cit;
			if (!currentTP || (channel->getChannelID() >> 16) == current_channel)
			{
				size_t pos = std::find(v.begin(), v.end(), channel->getChannelID()) - v.begin();
				if (pos < v.size())
					continue;
				v.push_back(channel->getChannelID());

				if (!first) hh->printf(",");
				first = false;

				// Escape channel name for JSON
				std::string name = channel->getName();
				std::string escaped;
				for (size_t i = 0; i < name.length(); i++)
				{
					char c = name[i];
					if (c == '"') escaped += "\\\"";
					else if (c == '\\') escaped += "\\\\";
					else if (c == '\n') escaped += "\\n";
					else if (c == '\r') escaped += "\\r";
					else if (c == '\t') escaped += "\\t";
					else escaped += c;
				}

				hh->printf("{\"id\":\"" PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS "\",\"name\":\"%s\",\"number\":%d}",
					channel->getChannelID(), escaped.c_str(), channel->number);
			}
		}
		hh->printf("]}\n");
		return;
	}

	hh->SetHeader(HTTP_OK, "text/plain; charset=UTF-8");
	if (!g_bouquetManager)
		return;
	int mode = NeutrinoAPI->Zapit->getMode();
	CBouquetManager::ChannelIterator cit = mode == CZapitClient::MODE_RADIO ? g_bouquetManager->radioChannelsBegin() : g_bouquetManager->tvChannelsBegin();
	for (; !(cit.EndOfChannels()); cit++) {
		CZapitChannel * channel = *cit;
		if(!currentTP || (channel->getChannelID() >>16) == current_channel){

			size_t pos = std::find(v.begin(), v.end(), channel->getChannelID()) - v.begin();
			if( pos < v.size() )
				continue;
			v.push_back(channel->getChannelID());

			hh->printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS " %s\n", channel->getChannelID(), channel->getName().c_str());
		}
	}
}

//-----------------------------------------------------------------------------
// /control/signal[?sig|snr|ber][&format=json]
// JSON format returns all values in one response:
// {"sig":61,"snr":83,"ber":0}
//-----------------------------------------------------------------------------
void CControlAPI::SignalInfoCGI(CyhookHandler *hh)
{
	CFrontend *frontend = CFEManager::getInstance()->getLiveFE();
	if(frontend){
		unsigned int sig = frontend->getSignalStrength() & 0xFFFF;
		sig = (sig & 0xFFFF) * 100 / 65535;
		unsigned int snr = frontend->getSignalNoiseRatio() & 0xFFFF;
		snr = (snr & 0xFFFF) * 100 / 65535;
		unsigned int ber = frontend->getBitErrorRate();

		// JSON format: return all values
		if (hh->getOutType() == json) {
			hh->SetHeader(HTTP_OK, "application/json");
			hh->printf("{\"sig\":%u,\"snr\":%u,\"ber\":%u}\n", sig, snr, ber);
			return;
		}

		// Legacy text format
		bool parame_empty = hh->ParamList["1"].empty();

		if ( parame_empty || (hh->ParamList["1"] == "sig") ){
			if (parame_empty)
				hh->printf("SIG: ");
			hh->printf("%3u\n", sig);
		}
		if ( parame_empty || (hh->ParamList["1"] == "snr") ){
			if (parame_empty)
				hh->printf("SNR: ");
			hh->printf("%3u\n", snr);
		}
		if ( parame_empty || (hh->ParamList["1"] == "ber") ){
			if (parame_empty)
				hh->printf("BER: ");
			hh->printf("%3u\n", ber);
		}
	}else
		hh->SendError();
}

//-----------------------------------------------------------------------------
// /control/tuners[?id=N]
// Returns JSON with all tuners or a specific tuner
// {"tuners":[{"id":0,"name":"...","type":"DVB-S2","sig":61,"snr":83,"ber":0,"locked":true,"channel":"Das Erste HD","state":"viewing"}]}
//-----------------------------------------------------------------------------
void CControlAPI::TunersCGI(CyhookHandler *hh)
{
	hh->SetHeader(HTTP_OK, "application/json");

	int count = CFEManager::getInstance()->getFrontendCount();
	int requestedId = -1;

	// Check if specific tuner ID requested
	if (!hh->ParamList["id"].empty())
		requestedId = atoi(hh->ParamList["id"].c_str());

	// Get current channel info
	t_channel_id live_channel_id = CZapit::getInstance()->GetCurrentChannelID();
	CZapitChannel *live_channel = CServiceManager::getInstance()->FindChannel48(live_channel_id);
	CFrontend *live_fe = CFEManager::getInstance()->getLiveFE();
	bool isRecording = NeutrinoAPI->Zapit->isRecordModeActive();

	hh->printf("{\"tuners\":[");

	bool first = true;
	for (int i = 0; i < count; i++)
	{
		if (requestedId >= 0 && requestedId != i)
			continue;

		CFrontend *fe = CFEManager::getInstance()->getFE(i);
		if (!fe)
			continue;

		if (!first)
			hh->printf(",");
		first = false;

		// Get signal info
		unsigned int sig = fe->getSignalStrength() & 0xFFFF;
		sig = (sig & 0xFFFF) * 100 / 65535;
		unsigned int snr = fe->getSignalNoiseRatio() & 0xFFFF;
		snr = (snr & 0xFFFF) * 100 / 65535;
		unsigned int ber = fe->getBitErrorRate();

		// Determine tuner type
		const char *type = "Unknown";
		if (fe->hasSat())
			type = "DVB-S2";
		else if (fe->hasCable())
			type = "DVB-C";
		else if (fe->hasTerr())
			type = "DVB-T2";

		// Determine state and channel
		const char *state = "idle";
		std::string channelName = "";
		bool locked = fe->Locked();

		if (fe == live_fe && live_channel)
		{
			channelName = live_channel->getName();
			state = isRecording ? "recording" : "viewing";
		}
		else if (locked)
		{
			state = "busy";
		}

		hh->printf("{\"id\":%d,\"name\":\"%s\",\"type\":\"%s\",\"sig\":%u,\"snr\":%u,\"ber\":%u,\"locked\":%s,\"channel\":\"%s\",\"state\":\"%s\"}",
			i,
			fe->getName(),
			type,
			sig, snr, ber,
			locked ? "true" : "false",
			channelName.c_str(),
			state);
	}

	hh->printf("]}\n");
}

//-----------------------------------------------------------------------------
// /control/info?streaminfo[&format=json]
// JSON format returns structured data:
// {"resolution":"1920x1080","width":1920,"height":1080,"aspect":"16:9","fps":"25fps","audio":"DD 5.1 (48000)"}
//-----------------------------------------------------------------------------
void CControlAPI::SendStreamInfo(CyhookHandler *hh)
{
	std::string resolution = NeutrinoAPI->getVideoResolutionAsString();
	std::string aspect = NeutrinoAPI->getVideoAspectRatioAsString();
	std::string fps = NeutrinoAPI->getVideoFramerateAsString();
	std::string audio = NeutrinoAPI->getAudioInfoAsString();

	// JSON format
	if (hh->getOutType() == json) {
		// Parse resolution to get width and height
		int width = 0, height = 0;
		sscanf(resolution.c_str(), "%dx%d", &width, &height);

		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"resolution\":\"%s\",\"width\":%d,\"height\":%d,\"aspect\":\"%s\",\"fps\":\"%s\",\"audio\":\"%s\"}\n",
			resolution.c_str(), width, height, aspect.c_str(), fps.c_str(), audio.c_str());
		return;
	}

	// Legacy text format
	hh->WriteLn(resolution);
	hh->WriteLn(aspect);
	hh->WriteLn(fps);
	hh->WriteLn(audio);
}

//-----------------------------------------------------------------------------
void CControlAPI::SendcurrentVAPid(CyhookHandler *hh)
{
	CZapitClient::responseGetPIDs pids;
	pids.PIDs.vpid=0;
	NeutrinoAPI->Zapit->getPIDS(pids);

	hh->printf("%u\n", pids.PIDs.vpid);
	if(!pids.APIDs.empty())
		hh->printf("%u\n", pids.APIDs[0].pid);
	else
		hh->printf("0\n");
}

//-----------------------------------------------------------------------------
void CControlAPI::SendAllCurrentVAPid(CyhookHandler *hh)
{
	static bool init_iso=true;
	if(init_iso)
	{
		if(_initialize_iso639_map())
			init_iso=false;
	}
	bool eit_not_ok=true;
	CZapitClient::responseGetPIDs pids;

	CSectionsdClient::ComponentTagList tags;
	pids.PIDs.vpid=0;
	NeutrinoAPI->Zapit->getPIDS(pids);

	bool jsonFormat = (hh->getOutType() == json);

	// Collect audio PID info for both JSON and text output
	struct AudioPidInfo {
		unsigned int pid;
		std::string desc;
		bool is_ac3;
		bool is_aac;
		bool is_eac3;
	};
	std::vector<AudioPidInfo> audioPids;

	t_channel_id current_channel = NeutrinoAPI->Zapit->getCurrentServiceID();
	CSectionsdClient::responseGetCurrentNextInfoChannelID currentNextInfo;
	CEitManager *eitManager = CEitManager::getInstance();
	if (eitManager)
		eitManager->getCurrentNextServiceKey(current_channel, currentNextInfo);
	if (eitManager && eitManager->getComponentTagsUniqueKey(currentNextInfo.current_uniqueKey,tags))
	{
		for (unsigned int i=0; i< tags.size(); i++)
		{
			for (unsigned short j=0; j< pids.APIDs.size(); j++)
			{
				if ( pids.APIDs[j].component_tag == tags[i].componentTag )
				{
					AudioPidInfo api;
					api.pid = pids.APIDs[j].pid;
					api.is_ac3 = pids.APIDs[j].is_ac3;
					api.is_aac = pids.APIDs[j].is_aac;
					api.is_eac3 = pids.APIDs[j].is_eac3;

					if(!tags[i].component.empty())
					{
						if(!(isalnum(tags[i].component[0])))
							tags[i].component=tags[i].component.substr(1,tags[i].component.length()-1);
						api.desc = tags[i].component;
					}
					else
					{
						if(!(init_iso))
						{
							std::string tmp_desc = _getISO639Description( pids.APIDs[j].desc);
							strncpy(pids.APIDs[j].desc, tmp_desc.c_str(), DESC_MAX_LEN -1);
						}
						api.desc = pids.APIDs[j].desc;
					}
					audioPids.push_back(api);
					eit_not_ok=false;
					break;
				}
			}
		}
	}
	if(eit_not_ok)
	{
		unsigned short i = 0;
		for (CZapitClient::APIDList::iterator it = pids.APIDs.begin(); it!=pids.APIDs.end(); ++it)
		{
			if(!(init_iso))
			{
				strncpy( pids.APIDs[i].desc, _getISO639Description( pids.APIDs[i].desc ),DESC_MAX_LEN-1 );
			}
			AudioPidInfo api;
			api.pid = it->pid;
			api.desc = pids.APIDs[i].desc;
			api.is_ac3 = pids.APIDs[i].is_ac3;
			api.is_aac = pids.APIDs[i].is_aac;
			api.is_eac3 = pids.APIDs[i].is_eac3;
			audioPids.push_back(api);
			i++;
		}
	}

	// JSON format output
	if (jsonFormat)
	{
		hh->SetHeader(HTTP_OK, "application/json");
		hh->printf("{\"vpid\":%u,\"apids\":[", pids.PIDs.vpid);

		for (size_t i = 0; i < audioPids.size(); i++)
		{
			if (i > 0) hh->printf(",");
			hh->printf("{\"pid\":%u,\"desc\":\"%s\",\"ac3\":%s,\"aac\":%s,\"eac3\":%s}",
				audioPids[i].pid,
				audioPids[i].desc.c_str(),
				audioPids[i].is_ac3 ? "true" : "false",
				audioPids[i].is_aac ? "true" : "false",
				audioPids[i].is_eac3 ? "true" : "false");
		}

		hh->printf("],\"vtxtpid\":%u,\"pmtpid\":%u,\"pcrpid\":%u}\n",
			pids.PIDs.vtxtpid, pids.PIDs.pmtpid, pids.PIDs.pcrpid);
		return;
	}

	// Legacy text format output
	hh->printf("%05u\n", pids.PIDs.vpid);

	for (size_t i = 0; i < audioPids.size(); i++)
	{
		const char* codec = "";
		if (audioPids[i].is_ac3) codec = " (AC3)";
		else if (audioPids[i].is_aac) codec = " (AAC)";
		else if (audioPids[i].is_eac3) codec = " (EAC3)";
		hh->printf("%05u %s%s\n", audioPids[i].pid, audioPids[i].desc.c_str(), codec);
	}

	if(audioPids.empty())
		hh->printf("0\n"); // shouldnt happen, but print at least one apid
	if(pids.PIDs.vtxtpid)
		hh->printf("%05u vtxt\n",pids.PIDs.vtxtpid);
	if (pids.PIDs.pmtpid)
		hh->printf("%05u pmt\n",pids.PIDs.pmtpid);
	if (pids.PIDs.pcrpid)
		hh->printf("%05u pcr\n",pids.PIDs.pcrpid);
}
//-----------------------------------------------------------------------------
void CControlAPI::SendTimersPlain(CyhookHandler *hh)
{
	CTimerd::TimerList timerlist;			// List of bouquets
	bool send_id = false;

	if (hh->ParamList["format"] == "id")
		send_id = true;

	timerlist.clear();
	NeutrinoAPI->Timerd->getTimerList(timerlist);

	CTimerd::TimerList::iterator timer = timerlist.begin();

	for(; timer != timerlist.end(); ++timer)
	{
		// Add Data
		char zAddData[22+1] = { 0 };
		if (send_id)
		{
			zAddData[0] = '0';
			zAddData[1] = 0;
		}

		switch(timer->eventType) {
		//case CTimerd::TIMER_NEXTPROGRAM:
		case CTimerd::TIMER_ZAPTO:
		case CTimerd::TIMER_RECORD:
			if (!send_id)
			{
				strncpy(zAddData, NeutrinoAPI->GetServiceName(timer->channel_id).c_str(), 22);
				if (zAddData[0] == 0)
					strcpy(zAddData, CServiceManager::getInstance()->IsChannelTVChannel(timer->channel_id) ?
							"Unknown TV-Channel" : "Unknown Radio-Channel");
			}
			else
				snprintf(zAddData,sizeof(zAddData), PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, timer->channel_id);

			zAddData[22]=0;

			break;

		case CTimerd::TIMER_STANDBY:
			if (!send_id)
				snprintf(zAddData,sizeof(zAddData),"Standby: %s",(timer->standby_on ? "ON" : "OFF"));
			break;

		case CTimerd::TIMER_REMIND :
			if (!send_id)
				strncpy(zAddData, timer->message, 22);
			zAddData[22]=0;
			break;

		default:
			break;
		}

		hh->printf("%d %d %d %d %d %d %d %s\n",
			   timer->eventID,
			   (int)timer->eventType,
			   (int)timer->eventRepeat,
			   (int)timer->repeatCount,
			   (int)timer->announceTime,
			   (int)timer->alarmTime,
			   (int)timer->stopTime,
			   zAddData);
	}
}

//-----------------------------------------------------------------------------
std::string CControlAPI::_SendTime(CyhookHandler *hh, struct tm *Time, int digits) {
	char zTime[25] = {0};
	char zDate[25] = {0};
	strftime(zTime,20,"%H:%M",Time);
	strftime(zDate,20,"%d.%m.%Y",Time);
	std::string result = "";

	result += hh->outPair("text", string_printf("%s %s", zDate, zTime), true);
	result += hh->outPair("date", string_printf("%s", zDate), true);
	result += hh->outPair("time", string_printf("%s", zTime), true);
	result += hh->outPair("digits", string_printf("%d", digits), true);
	result += hh->outPair("day", string_printf("%d", Time->tm_mday), true);
	result += hh->outPair("month", string_printf("%d", Time->tm_mon+1), true);
	result += hh->outPair("year", string_printf("%d", Time->tm_year+1900), true);
	result += hh->outPair("hour", string_printf("%d", Time->tm_hour), true);
	result += hh->outPair("min", string_printf("%d", Time->tm_min), false);

	return result;
}
//-----------------------------------------------------------------------------
// build json/xml for all timer data (needed for yWeb 3)
//-----------------------------------------------------------------------------
void CControlAPI::SendTimers(CyhookHandler *hh)
{
	// Init local timer iterator
	CTimerd::TimerList timerlist;			// List of timers
	timerlist.clear();
	NeutrinoAPI->Timerd->getTimerList(timerlist);
	sort(timerlist.begin(), timerlist.end());		// sort timer
	CTimerd::TimerList::iterator timer = timerlist.begin();
	std::string result = "";
	std::string config = "";
	std::string timer_list = "";

	// Look for Recording Safety Timers too
	int pre=0, post=0;
	NeutrinoAPI->Timerd->getRecordingSafety(pre,post);
	config += hh->outPair("pre_delay", string_printf("%d", pre), true);
	config += hh->outPair("post_delay", string_printf("%d", post), false);

	result += hh->outObject("config", config, true);

	for(int i = 0; timer != timerlist.end(); ++timer)
	{
		if (i > 0)
			timer_list += hh->outNext();

		std::string timer_item = "";

		timer_item += hh->outPair("type", NeutrinoAPI->timerEventType2Str(timer->eventType), true);
		timer_item += hh->outPair("id", string_printf("%d", timer->eventID), true);
		timer_item += hh->outPair("state", string_printf("%d", (int)timer->eventState), true);
		timer_item += hh->outPair("type_number", string_printf("%d", (int)timer->eventType), true);

		// alarmtime
		std::string alarm = "";

		struct tm *alarmTime = localtime(&(timer->alarmTime));
		alarm += hh->outArrayItem("normal", _SendTime(hh, alarmTime, (int)timer->alarmTime), true);

		time_t real_alarmTimeT = timer->alarmTime - pre;
		struct tm *safetyAlarmTime = localtime(&real_alarmTimeT);
		alarm += hh->outArrayItem("safety", _SendTime(hh, safetyAlarmTime, (int)real_alarmTimeT), false);

		timer_item += hh->outArray("alarm", alarm, true);

		// announcetime
		std::string announce = "";

		struct tm *announceTime = localtime(&(timer->announceTime));
		announce += hh->outArrayItem("normal", _SendTime(hh, announceTime, (int)timer->announceTime), true);

		time_t real_announceTimeT = timer->announceTime - pre;
		struct tm *safetyAnnounceTime = localtime(&real_announceTimeT);
		announce += hh->outArrayItem("safety", _SendTime(hh, safetyAnnounceTime, (int)real_announceTimeT), false);

		timer_item += hh->outArray("announce", announce, true);

		// stoptime
		if(timer->stopTime > 0) {
			std::string stop = "";

			struct tm *stopTime = localtime(&(timer->stopTime));
			stop += hh->outArrayItem("normal", _SendTime(hh, stopTime, (int)timer->stopTime), true);

			time_t real_stopTimeT = timer->stopTime - post;
			struct tm *safetyStopTime = localtime(&real_stopTimeT);
			stop += hh->outArrayItem("safety", _SendTime(hh, safetyStopTime, (int)real_stopTimeT), false);

			timer_item += hh->outArray("stop", stop, true);
		}

		// epg_starttime
		std::string start = "";
		struct tm *startTime = localtime(&(timer->epg_starttime));
		start += hh->outArrayItem("normal", _SendTime(hh, startTime, (int)timer->epg_starttime), false);

		timer_item += hh->outArray("start", start, true);

		// repeat
		std::string repeat = "";

		std::string zRep = NeutrinoAPI->timerEventRepeat2Str(timer->eventRepeat);
		std::string zRepCount;
		if (timer->eventRepeat == CTimerd::TIMERREPEAT_ONCE)
			zRepCount = "-";
		else
			zRepCount = (timer->repeatCount == 0) ? "&#x221E;" : string_printf("%dx",timer->repeatCount);
		std::string weekdays;
		NeutrinoAPI->Timerd->setWeekdaysToStr(timer->eventRepeat, weekdays);

		repeat += hh->outPair("count", zRepCount, true);
		repeat += hh->outPair("number", string_printf("%d", (int)timer->eventRepeat), true);
		repeat += hh->outPair("text", zRep, true);
		repeat += hh->outPair("weekdays", weekdays, false);

		timer_item += hh->outObject("repeat", repeat, false);

		// channel infos
		std::string channel_name = NeutrinoAPI->GetServiceName(timer->channel_id);
		if (channel_name.empty())
			channel_name = CServiceManager::getInstance()->IsChannelTVChannel(timer->channel_id) ? "Unknown TV-Channel" : "Unknown Radio-Channel";

		// epg title
		std::string title = timer->epgTitle;
		if(timer->epg_id!=0) {
			CEPGData epgdata;
			CEitManager *eitManager = CEitManager::getInstance();
			if (eitManager && eitManager->getEPGid(timer->epg_id, timer->epg_starttime, &epgdata))
				title = epgdata.title;
		}

		// timer specific data
		switch(timer->eventType)
		{
#if 0
		case CTimerd::TIMER_NEXTPROGRAM : {
			timer_item += hh->outPair("channel_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, timer->channel_id), true);
			timer_item += hh->outPair("channel_name", channel_name, true);
			timer_item += hh->outPair("title", title, false);
		}
		break;
#endif

		case CTimerd::TIMER_ZAPTO : {
			timer_item += hh->outNext();
			timer_item += hh->outPair("channel_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, timer->channel_id), true);
			timer_item += hh->outPair("channel_name", channel_name, true);
			timer_item += hh->outPair("title", title, false);
		}
		break;

		case CTimerd::TIMER_RECORD : {
			timer_item += hh->outNext();
			timer_item += hh->outPair("channel_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, timer->channel_id), true);
			timer_item += hh->outPair("channel_name", channel_name, true);
			timer_item += hh->outPair("title", title, true);

			// audio
			std::string audio = "";
			std::string apids_conf = "true";
			std::string apids_std = "false";
			std::string apids_alt = "false";
			std::string apids_ac3 = "false";

			if (timer->apids != TIMERD_APIDS_CONF)
			{
				apids_conf = "false";
				if (timer->apids & TIMERD_APIDS_STD)
					apids_std = "true";
				if (timer->apids & TIMERD_APIDS_ALT)
					apids_alt = "true";
				if (timer->apids & TIMERD_APIDS_AC3)
					apids_ac3 = "true";
			}

			audio += hh->outPair("apids_conf", apids_conf, true);
			audio += hh->outPair("apids_std", apids_std, true);
			audio += hh->outPair("apids_alt", apids_alt, true);
			audio += hh->outPair("apids_ac3", apids_ac3, false);

			timer_item += hh->outObject("audio", audio, true);

			timer_item += hh->outPair("recording_dir", timer->recordingDir, true);
			timer_item += hh->outPair("epg_id", string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, timer->epg_id), false);
		}
		break;

		case CTimerd::TIMER_STANDBY : {
			timer_item += hh->outNext();
			timer_item += hh->outPair("status", (timer->standby_on) ? "on" : "off", false);
		}
		break;

		case CTimerd::TIMER_REMIND : {
			std::string _message;
			_message = std::string(timer->message).substr(0,20);
			timer_item += hh->outNext();
			timer_item += hh->outPair("message", _message, false);
		}
		break;

		case CTimerd::TIMER_EXEC_PLUGIN : {
			timer_item += hh->outNext();
			timer_item += hh->outPair("plugin", timer->pluginName, false);
		}
		break;

		case CTimerd::TIMER_SLEEPTIMER : {
		}
		break;

		case CTimerd::TIMER_IMMEDIATE_RECORD : {
		}
		break;

		default:
		{}
		}
		timer_list += hh->outArrayItem("timer", timer_item, false);
		i++;
	}
	result += hh->outArray("timer_list", timer_list);
	if (hh->getOutType() == json)
		result = hh->outArrayItem("timer", result, false);
	result = hh->outArray("timer", result);

	hh->SendResult(result);
}

//-----------------------------------------------------------------------------
// yweb : Extentions
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
// Dispatcher
//-----------------------------------------------------------------------------
void CControlAPI::YWebCGI(CyhookHandler *hh)
{
	bool status=true;
	if (!hh->ParamList["video_stream_pids"].empty())
	{
		int para=0;
		sscanf( hh->ParamList["video_stream_pids"].c_str(), "%d", &para);
		YWeb_SendVideoStreamingPids(hh, para);
	}
	else if (hh->ParamList["1"] == "radio_stream_pid")
		YWeb_SendRadioStreamingPid(hh);

	if(!status)
		hh->SendError();
}

//-----------------------------------------------------------------------------
// Get Streaming Pids 0x$pmt,0x$vpid,0x$apid with apid_no is the Number of Audio-Pid
//-----------------------------------------------------------------------------
void CControlAPI::YWeb_SendVideoStreamingPids(CyhookHandler *hh, int apid_no)
{
	CZapitClient::responseGetPIDs pids;
	int apid=0,apid_idx=0;
	pids.PIDs.vpid=0;
	NeutrinoAPI->Zapit->getPIDS(pids);

	if( apid_no < (int)pids.APIDs.size())
		apid_idx=apid_no;
	if(!pids.APIDs.empty())
		apid = pids.APIDs[apid_idx].pid;
	if(!hh->ParamList["no_commas"].empty())
	{
		hh->printf("0x%04x 0x%04x 0x%04x",pids.PIDs.pmtpid,pids.PIDs.vpid,apid);
		if (pids.PIDs.pcrpid != pids.PIDs.vpid)
			hh->printf(" 0x%04x", pids.PIDs.pcrpid);
	}
	else
	{
		hh->printf("0x%04x,0x%04x,0x%04x",pids.PIDs.pmtpid,pids.PIDs.vpid,apid);
		if (pids.PIDs.pcrpid != pids.PIDs.vpid)
			hh->printf(",0x%04x", pids.PIDs.pcrpid);
	}
}

//-----------------------------------------------------------------------------
// Get Streaming Pids 0x$pmt,0x$vpid,0x$apid with apid_no is the Number of Audio-Pid
//-----------------------------------------------------------------------------
void CControlAPI::YWeb_SendRadioStreamingPid(CyhookHandler *hh)
{
	CZapitClient::responseGetPIDs pids;
	int apid=0;
	NeutrinoAPI->Zapit->getPIDS(pids);

	if(!pids.APIDs.empty())
		apid = pids.APIDs[0].pid;
	hh->printf("0x%04x",apid);
}

//-----------------------------------------------------------------------------
void CControlAPI::doModifyTimer(CyhookHandler *hh)
{
	hh->ParamList["update"]="1";
	doNewTimer(hh);
}
//-------------------------------------------------------------------------
void CControlAPI::doNewTimer(CyhookHandler *hh)
{
	time_t	announceTimeT = 0,
		stopTimeT = 0,
		alarmTimeT = 0,
		tnull = 0;
	unsigned int repCount = 0;
	int alHour=0;

	// if alarm given then in parameters im time_t format
	if(!hh->ParamList["alarm"].empty())
	{
		alarmTimeT = atoi(hh->ParamList["alarm"].c_str());
		if(!hh->ParamList["stop"].empty())
			stopTimeT = atoi(hh->ParamList["stop"].c_str());
		if(!hh->ParamList["announce"].empty())
			announceTimeT = atoi(hh->ParamList["announce"].c_str());
		else
			announceTimeT = alarmTimeT;
	}
	else if(!hh->ParamList["alDate"].empty()) //given formatted
	{
		// Alarm Date - Format exact! DD.MM.YYYY
		tnull = time(NULL);
		struct tm *alarmTime=localtime(&tnull);
		alarmTime->tm_sec = 0;
		if(sscanf(hh->ParamList["alDate"].c_str(),"%2d.%2d.%4d",&(alarmTime->tm_mday), &(alarmTime->tm_mon), &(alarmTime->tm_year)) == 3)
		{
			alarmTime->tm_mon -= 1;
			alarmTime->tm_year -= 1900;
		}

		// Alarm Time - Format exact! HH:MM
		if(!hh->ParamList["alTime"].empty())
			sscanf(hh->ParamList["alTime"].c_str(),"%2d.%2d",&(alarmTime->tm_hour), &(alarmTime->tm_min));
		alHour = alarmTime->tm_hour;
		correctTime(alarmTime);
		alarmTimeT = mktime(alarmTime);
		announceTimeT = alarmTimeT;
		struct tm *stopTime = localtime(&alarmTimeT);
		stopTime->tm_sec = 0;
		// Stop Time - Format exact! HH:MM
		if(!hh->ParamList["stTime"].empty())
			sscanf(hh->ParamList["stTime"].c_str(),"%2d.%2d",&(stopTime->tm_hour), &(stopTime->tm_min));

		// Stop Date - Format exact! DD.MM.YYYY
		if(!hh->ParamList["stDate"].empty())
			if(sscanf(hh->ParamList["stDate"].c_str(),"%2d.%2d.%4d",&(stopTime->tm_mday), &(stopTime->tm_mon), &(stopTime->tm_year)) == 3)
			{
				stopTime->tm_mon -= 1;
				stopTime->tm_year -= 1900;
			}
		correctTime(stopTime);
		stopTimeT = mktime(stopTime);
		if(hh->ParamList["stDate"].empty() && alHour > stopTime->tm_hour)
			stopTimeT += 24* 60 * 60; // add 1 Day
	}
	else	// alarm/stop time given in pieces
	{
		// alarm time
		time_t now = time(NULL);
		struct tm *alarmTime=localtime(&now);
		if(!hh->ParamList["ad"].empty())
			alarmTime->tm_mday = atoi(hh->ParamList["ad"].c_str());
		if(!hh->ParamList["amo"].empty())
			alarmTime->tm_mon = atoi(hh->ParamList["amo"].c_str())-1;
		if(!hh->ParamList["ay"].empty())
			alarmTime->tm_year = atoi(hh->ParamList["ay"].c_str())-1900;
		if(!hh->ParamList["ah"].empty())
			alarmTime->tm_hour = atoi(hh->ParamList["ah"].c_str());
		if(!hh->ParamList["ami"].empty())
			alarmTime->tm_min = atoi(hh->ParamList["ami"].c_str());
		alarmTime->tm_sec = 0;
		correctTime(alarmTime);
		alarmTimeT = mktime(alarmTime);
		announceTimeT = alarmTimeT;

		// stop time
		struct tm *stopTime = alarmTime;
		if(!hh->ParamList["sd"].empty())
			stopTime->tm_mday = atoi(hh->ParamList["sd"].c_str());
		if(!hh->ParamList["smo"].empty())
			stopTime->tm_mon = atoi(hh->ParamList["smo"].c_str())-1;
		if(!hh->ParamList["sy"].empty())
			stopTime->tm_year = atoi(hh->ParamList["sy"].c_str())-1900;
		if(!hh->ParamList["sh"].empty())
			stopTime->tm_hour = atoi(hh->ParamList["sh"].c_str());
		if(!hh->ParamList["smi"].empty())
			stopTime->tm_min = atoi(hh->ParamList["smi"].c_str());
		stopTime->tm_sec = 0;
		correctTime(stopTime);
		stopTimeT = mktime(stopTime);
	}

	if(announceTimeT != 0)
		announceTimeT -= 60;

	CTimerd::CTimerEventTypes type;
	if(!hh->ParamList["type"].empty())
		type  = (CTimerd::CTimerEventTypes) atoi(hh->ParamList["type"].c_str());
	else // default is: record
		type = CTimerd::TIMER_RECORD;

	// repeat
	if(!hh->ParamList["repcount"].empty())
	{
		repCount = atoi(hh->ParamList["repcount"].c_str());
	}
	CTimerd::CTimerEventRepeat rep;
	if(!hh->ParamList["rep"].empty())
		rep = (CTimerd::CTimerEventRepeat) atoi(hh->ParamList["rep"].c_str());
	else // default: no repeat
		rep = (CTimerd::CTimerEventRepeat)0;
	if(((int)rep) >= ((int)CTimerd::TIMERREPEAT_WEEKDAYS) && !hh->ParamList["wd"].empty())
		NeutrinoAPI->Timerd->getWeekdaysFromStr(&rep, hh->ParamList["wd"]);

	// apids
	bool changeApids=false;
	unsigned char apids=0;
	if(hh->ParamList["apcf"] == "on")
	{
		changeApids=true;
		apids=0;
	}
	else
	{
		if(hh->ParamList["apst"] == "on")
		{
			changeApids=true;
			apids |= TIMERD_APIDS_STD;
		}
		if(hh->ParamList["apal"] == "on")
		{
			changeApids=true;
			apids |= TIMERD_APIDS_ALT;
		}
		if(hh->ParamList["apac"] == "on")
		{
			changeApids=true;
			apids |= TIMERD_APIDS_AC3;
		}
	}

	CTimerd::RecordingInfo recinfo;
	CTimerd::EventInfo eventinfo;
	eventinfo.epg_id = 0;
	eventinfo.epg_starttime = atoi(hh->ParamList["start"].c_str());
	eventinfo.apids = TIMERD_APIDS_CONF;
	eventinfo.recordingSafety = (hh->ParamList["rs"] == "1") || (hh->ParamList["rs"] == "on");
	eventinfo.autoAdjustToEPG = (hh->ParamList["aj"] == "1") || (hh->ParamList["aj"] == "on");

	// channel by Id or name
	if(!hh->ParamList["channel_id"].empty())
		sscanf(hh->ParamList["channel_id"].c_str(),
		SCANF_CHANNEL_ID_TYPE,
		&eventinfo.channel_id);
	else
		eventinfo.channel_id = NeutrinoAPI->ChannelNameToChannelId(hh->ParamList["channel_name"]);

	CZapitChannel * channel = CServiceManager::getInstance()->FindChannel48(eventinfo.channel_id);
	if(channel)
		eventinfo.channel_id = channel->getChannelID();

	std::string _rec_dir = hh->ParamList["rec_dir"];
	void *data=NULL;
	bool standby_on = false;
	char msg[256];
	static_assert(EXEC_PLUGIN_NAME_MAXLEN <= sizeof(msg) && REMINDER_MESSAGE_MAXLEN <= sizeof(msg), "Timer msg size mismatch");
	if(type == CTimerd::TIMER_RECORD)
		announceTimeT-=120;
	if(type == CTimerd::TIMER_STANDBY)
	{
		standby_on = (hh->ParamList["sbon"]=="1");
		data=&standby_on;
	}
	/* else if(type==CTimerd::TIMER_NEXTPROGRAM || type==CTimerd::TIMER_ZAPTO) */
	else if (type == CTimerd::TIMER_ZAPTO)
		data= &eventinfo;
	else if (type==CTimerd::TIMER_RECORD)
	{
		if(_rec_dir.empty())
		{
			// get Default Recordingdir
			CConfigFile *Config = new CConfigFile(',');
			Config->loadConfig(NEUTRINO_CONFIGFILE);
			_rec_dir = Config->getString("network_nfs_recordingdir", "/mnt/filme");
			delete Config;
		}
		if(changeApids)
			eventinfo.apids = apids;
		recinfo = eventinfo;
		strncpy(recinfo.recordingDir, _rec_dir.c_str(), RECORD_DIR_MAXLEN-1);
		data = &recinfo;
	}
	else if(type==CTimerd::TIMER_REMIND)
	{
		memset(msg, 0, REMINDER_MESSAGE_MAXLEN);
		strncpy(msg, hh->ParamList["msg"].c_str(),REMINDER_MESSAGE_MAXLEN-1);
		data = msg;
	}
	else if(type==CTimerd::TIMER_EXEC_PLUGIN)
	{
		memset(msg, 0, EXEC_PLUGIN_NAME_MAXLEN);
		strncpy(msg, hh->ParamList["PluginName"].c_str(),EXEC_PLUGIN_NAME_MAXLEN-1);
		data = msg;
	}
	// update or add timer
	if(hh->ParamList["update"]=="1")
	{
		if(!hh->ParamList["id"].empty())
		{
			unsigned modyId = atoi(hh->ParamList["id"].c_str());
			if(type == CTimerd::TIMER_RECORD)
				NeutrinoAPI->Timerd->modifyRecordTimerEvent(modyId, announceTimeT, alarmTimeT, stopTimeT, rep,repCount,_rec_dir.c_str());
			else
				NeutrinoAPI->Timerd->modifyTimerEvent(modyId, announceTimeT, alarmTimeT, stopTimeT, rep,repCount);
//					NeutrinoAPI->Timerd->removeTimerEvent(modyId);
			if(changeApids)
				NeutrinoAPI->Timerd->modifyTimerAPid(modyId,apids);
		}
		else
		{
			CTimerd::TimerList timerlist;
			timerlist.clear();
			NeutrinoAPI->Timerd->getTimerList(timerlist);
			CTimerd::TimerList::iterator timer = timerlist.begin();

			// Look for Recording Safety Timers too
			time_t real_alarmTimeT = alarmTimeT;
			if(eventinfo.recordingSafety)
			{
				int pre,post;
				NeutrinoAPI->Timerd->getRecordingSafety(pre,post);
				real_alarmTimeT -= pre;
			}

			for(; timer != timerlist.end();++timer)
				if(timer->alarmTime == real_alarmTimeT)
				{
					NeutrinoAPI->Timerd->removeTimerEvent(timer->eventID);
					break;
				}
			NeutrinoAPI->Timerd->addTimerEvent(type,data,announceTimeT,alarmTimeT,stopTimeT,rep,repCount);
		}
	}
	else
		NeutrinoAPI->Timerd->addTimerEvent(type,data,announceTimeT,alarmTimeT,stopTimeT,rep,repCount);

	hh->SendOk();
}
//-------------------------------------------------------------------------
void CControlAPI::setBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	if (!hh->ParamList["selected"].empty()) {
		int selected = atoi(hh->ParamList["selected"].c_str());
		coreapi::channels::BouquetWrite::markSent();
		if(hh->ParamList["action"].compare("hide") == 0)
			NeutrinoAPI->Zapit->setBouquetHidden(selected - 1,true);
		else if(hh->ParamList["action"].compare("show") == 0)
			NeutrinoAPI->Zapit->setBouquetHidden(selected - 1,false);
		else if(hh->ParamList["action"].compare("lock") == 0)
			NeutrinoAPI->Zapit->setBouquetLock(selected - 1,true);
		else if(hh->ParamList["action"].compare("unlock") == 0)
			NeutrinoAPI->Zapit->setBouquetLock(selected - 1,false);
		hh->SendOk();
	}
	else
		hh->SendError();
}
//-------------------------------------------------------------------------
void CControlAPI::saveBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	coreapi::channels::BouquetWrite::markSent();
	if (!NeutrinoAPI->Zapit->saveBouquets())
		printf("[controlapi] saving the bouquet files failed\n");
	NeutrinoAPI->UpdateBouquets();
	hh->SendOk();
}
//-------------------------------------------------------------------------
void CControlAPI::moveBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	if (!hh->ParamList["selected"].empty() && (
				hh->ParamList["action"] == "up" ||
				hh->ParamList["action"] == "down"))
	{
		int selected = atoi(hh->ParamList["selected"].c_str());
		coreapi::channels::BouquetWrite::markSent();
		if (hh->ParamList["action"] == "up") {
			NeutrinoAPI->Zapit->moveBouquet(selected - 1, (selected - 1) - 1);
			selected--;
		} else {
			NeutrinoAPI->Zapit->moveBouquet(selected - 1, (selected + 1) - 1);
			selected++;
		}
		hh->SendOk();
	}
	else
		hh->SendError();
}
//-------------------------------------------------------------------------
void CControlAPI::deleteBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	if (!hh->ParamList["selected"].empty()) {
		int selected = atoi(hh->ParamList["selected"].c_str());
		coreapi::channels::BouquetWrite::markSent();
		NeutrinoAPI->Zapit->deleteBouquet(selected - 1);
		hh->SendOk();
	}
	else
		hh->SendError();
}
//-------------------------------------------------------------------------
void CControlAPI::addBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	if (!hh->ParamList["name"].empty())
	{
		std::string tmp = hh->ParamList["name"];
		if (NeutrinoAPI->Zapit->existsBouquet(tmp.c_str()) == -1)
		{
			coreapi::channels::BouquetWrite::markSent();
			NeutrinoAPI->Zapit->addBouquet(tmp.c_str());
			hh->SendOk();
		}
		else
			hh->SendError();
	}
}
//-------------------------------------------------------------------------
void CControlAPI::renameBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	if (!hh->ParamList["selected"].empty())
	{
		if (!hh->ParamList["nameto"].empty())
		{
			if (NeutrinoAPI->Zapit->existsBouquet((hh->ParamList["nameto"]).c_str()) == -1)
			{
				coreapi::channels::BouquetWrite::markSent();
				NeutrinoAPI->Zapit->renameBouquet(atoi(hh->ParamList["selected"].c_str()) - 1, hh->ParamList["nameto"].c_str());
				hh->SendOk();
				return;
			}
		}
	}
	hh->SendError();
}
//-------------------------------------------------------------------------
void CControlAPI::changeBouquetCGI(CyhookHandler *hh)
{
	coreapi::channels::BouquetWrite write;
	if (!write.admitted())
	{
		hh->SendError(kBouquetsEdited);
		return;
	}
	if (!(hh->ParamList["selected"].empty()))
	{
		int selected = atoi(hh->ParamList["selected"].c_str());
		coreapi::channels::BouquetWrite::markSent();
		CZapitClient::BouquetChannelList BChannelList;
		NeutrinoAPI->Zapit->getBouquetChannels(selected - 1, BChannelList, CZapitClient::MODE_CURRENT, true);
		CZapitClient::BouquetChannelList::iterator channels = BChannelList.begin();
		for(; channels != BChannelList.end(); ++channels)
		{
			NeutrinoAPI->Zapit->removeChannelFromBouquet(selected - 1, channels->channel_id);
		}

		t_channel_id channel_id;
		int delta;
		const char * bchannels = hh->ParamList["bchannels"].c_str();
		while (sscanf(bchannels,
				SCANF_CHANNEL_ID_TYPE
				"%n",
				&channel_id,
				&delta) > 0)
		{
			NeutrinoAPI->Zapit->addChannelToBouquet(selected - 1, channel_id);
			bchannels += (delta + 1); // skip the separating ',', too
		}

		NeutrinoAPI->Zapit->renumChannellist();
		NeutrinoAPI->UpdateBouquets();
		if(!hh->ParamList["redirect"].empty())
			hh->SendRewrite(hh->ParamList["redirect"]);
		else
			hh->SendOk();
	}
	else
		hh->SendError();
}
//-------------------------------------------------------------------------
void CControlAPI::updateBouquetCGI(CyhookHandler *hh)
{
	NeutrinoAPI->UpdateBouquets();
	hh->SendOk();
}
//-----------------------------------------------------------------------------
//	details EPG Information in xmltv format from all user bouquets
//-----------------------------------------------------------------------------
void CControlAPI::xmltvepgCGI(CyhookHandler *hh)
{
	hh->ParamList["format"] = "xml";
	hh->outStart();

	int mode;
	if (hh->ParamList["mode"] == "tv")
		mode = CZapitClient::MODE_TV;
	else if (hh->ParamList["mode"] == "radio")
		mode = CZapitClient::MODE_RADIO;
	else
		mode = CZapitClient::MODE_ALL;

	bool xml_cdata = false;
	t_channel_id channel_id;
	std::string result = "";
	std::string channelTag = "", channelData = "";
	std::string programmeTag = "", programmeData = "";

	ZapitChannelList chanlist;
	CChannelEventList eList;
	CChannelEventList::iterator eventIterator;
	CEitManager *eitManager = CEitManager::getInstance();

	int cached_bsize = (int) g_bouquetManager->Bouquets.size();
	for (int i = 0; i < cached_bsize; i++)
	{
		// Bounds check (defensive against concurrent modification)
		if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
			continue;
		g_bouquetManager->Bouquets[i]->getTvChannels(chanlist);

		for (int m = CZapitClient::MODE_TV; m < CZapitClient::MODE_ALL; m++)
		{
			if (mode == CZapitClient::MODE_RADIO || m == CZapitClient::MODE_RADIO)
				g_bouquetManager->Bouquets[i]->getRadioChannels(chanlist);
			else
				g_bouquetManager->Bouquets[i]->getTvChannels(chanlist);

			if(!chanlist.empty() && !g_bouquetManager->Bouquets[i]->bHidden && g_bouquetManager->Bouquets[i]->bUser)
			{
				for(unsigned int j = 0; j < chanlist.size(); j++)
				{
					CZapitChannel * channel = chanlist[j];
					channel_id = channel->getChannelID() & 0xFFFFFFFFFFFFULL;
					channelTag = "channel id=\""+string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id)+"\"";
					channelData = hh->outPair("display-name", hh->outValue(channel->getName(), xml_cdata), true);
					result += hh->outObject(channelTag, channelData);

					eList.clear();

					if (eitManager)
						eitManager->getEventsServiceKey(channel_id, eList);

					if (eList.size() == 0)
						continue;

					if (eList.size() > 50)
						eList.erase(eList.begin()+50,eList.end());

					for (eventIterator = eList.begin(); eventIterator != eList.end(); ++eventIterator)
					{
						if (eventIterator->get_channel_id() == channel_id)
						{
							programmeTag  = "programme ";
							programmeTag += "channel=\""+string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel_id)+"\" ";
							char zbuffer[32] = { 0 };
							struct tm mtime;
							if (gmtime_r(&eventIterator->startTime, &mtime))
								strftime(zbuffer, sizeof(zbuffer) - 1, "%Y%m%d%H%M%S %z", &mtime);
							programmeTag += "start=\""+std::string(zbuffer)+"\" ";
							time_t _stoptime = eventIterator->startTime + eventIterator->duration;
							if (gmtime_r(&_stoptime, &mtime))
								strftime(zbuffer, sizeof(zbuffer) - 1, "%Y%m%d%H%M%S %z", &mtime);
							programmeTag += "stop=\""+std::string(zbuffer)+"\" ";

							programmeData  = hh->outPair("title lang=\"de\"", hh->outValue(eventIterator->description, xml_cdata), false);
							programmeData += hh->outPair("desc lang=\"de\"", hh->outValue(eventIterator->text, xml_cdata), true);

							result += hh->outArrayItem(programmeTag, programmeData, false);
						}
					}
				}
			}
		}
	}

	result = hh->outObject("tv generator-info-name=\"Neutrino XMLTV Generator v1.0\"", result);

	result = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE tv SYSTEM \"xmltv.dtd\">\n" + result;

	hh->SendResult(result);
}

void CControlAPI::xmltvm3uCGI(CyhookHandler *hh)
{
	//hh->outStart();

	int mode;
	if (hh->ParamList["mode"] == "tv")
		mode = CZapitClient::MODE_TV;
	else if (hh->ParamList["mode"] == "radio")
		mode = CZapitClient::MODE_RADIO;
	else
		mode = CZapitClient::MODE_ALL;

	std::string host = "";
	if (!hh->ParamList["host"].empty())
		host = "http://" + hh->ParamList["host"];
	else
		host = "http://" + hh->HeaderList["Host"];

	// get hostname
	char hostname[HOST_NAME_MAX];
	gethostname(hostname, HOST_NAME_MAX);

	std::string result("#EXTM3U");
	result += " tvg-url=\"" + host + "/control/xmltv.xml";

	if (mode == CZapitClient::MODE_TV)
		result += "?mode=tv";
	else if (mode == CZapitClient::MODE_RADIO)
		result += "?mode=radio";

	result += "\"\n";

	// build url
	std::string url = host;
	/* strip off optional custom port */
	if (url.rfind(":") != 4)
		url = url.substr(0, url.rfind(":")); // strip off optional custom port
	url += ":";
	url += to_string(g_settings.streaming_port);
	url += "/id=";

	int cached_bsize_m3u = (int) g_bouquetManager->Bouquets.size();
	for (int i = 0; i < cached_bsize_m3u; i++)
	{
		// Bounds check (defensive against concurrent modification)
		if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
			continue;
		ZapitChannelList chanlist;

		for (int m = CZapitClient::MODE_TV; m < CZapitClient::MODE_ALL; m++)
		{
			if (mode == CZapitClient::MODE_RADIO || m == CZapitClient::MODE_RADIO)
				g_bouquetManager->Bouquets[i]->getRadioChannels(chanlist);
			else
				g_bouquetManager->Bouquets[i]->getTvChannels(chanlist);

			if (!chanlist.empty() && !g_bouquetManager->Bouquets[i]->bHidden && g_bouquetManager->Bouquets[i]->bUser)
			{
				for (unsigned int j = 0; j < chanlist.size(); j++)
				{
					CZapitChannel *channel = chanlist[j];
					std::string bouq_name = g_bouquetManager->Bouquets[i]->bName;
					std::string chan_name = channel->getName();
					std::string chan_id_short = string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID() & 0xFFFFFFFFFFFFULL);
					result += "#EXTINF:-1 tvg-id=\"" + chan_id_short + "\"";
					result += " tvg-name=\"" + str_replace(",", ".", chan_name) + "\"";
					if (!NeutrinoAPI->getLogoFile(channel->getChannelID()).empty())
						result += " tvg-logo=\"" + host + NeutrinoAPI->getLogoFile(channel->getChannelID()) + "\"";
					else
						result += " tvg-logo=\"\"";
					if (mode == CZapitClient::MODE_RADIO || m == CZapitClient::MODE_RADIO)
						result += " radio=\"true\"";
					else
						result += " radio=\"\"";
					result += " group-prefix=\"" + std::string(hostname) + "\"";
					result += " group-title=\"" + bouq_name + "\",";
					result += channel->getName() + "\n";
					result += url + string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID()) + "\n";
				}
			}

			if (mode != CZapitClient::MODE_ALL)
				break;
		}
	}

	hh->SendResult(result);
}

void CControlAPI::xmltvlistCGI(CyhookHandler *hh)
{
	/* Through the web layer's own lists (coreapi/websources.h), which the
	   program's loop takes over and saves: written here, on a connection
	   thread, they were the program's lists rebuilt while its loop reads them,
	   and nothing saved them. A list left out or empty is emptied, as before;
	   all three are checked before any is written. */
	const char *const names[] = { "webtv", "webradio", "xmltv" };
	const coreapi::websources::Kind kinds[] = {
		coreapi::websources::WebTv, coreapi::websources::WebRadio, coreapi::websources::XmlTv
	};
	std::vector<std::string> lists[3];
	for (int i = 0; i < 3; i++)
	{
		const std::vector<std::string> lines = ::split(hh->ParamList[names[i]], '\n');
		for (std::vector<std::string>::const_iterator it = lines.begin(); it != lines.end(); ++it)
		{
			std::string entry = *it;
			entry.erase(std::remove(entry.begin(), entry.end(), '\r'), entry.end());
			entry.erase(std::remove(entry.begin(), entry.end(), '\t'), entry.end());
			if (!entry.empty())
				lists[i].push_back(entry);
		}
		const coreapi::Result<void> passes = coreapi::websources::check(kinds[i], lists[i]);
		if (!passes.ok())
		{
			hh->SendError(passes.error().message);
			return;
		}
	}
	for (int i = 0; i < 3; i++)
	{
		const coreapi::Result<void> written = coreapi::websources::write(kinds[i], lists[i], false);
		if (!written.ok())
		{
			hh->SendError(written.error().message);
			return;
		}
	}
	hh->SendOk();
}
//-------------------------------------------------------------------------
// host : (optional) ip of dbox
void CControlAPI::build_live_url(CyhookHandler *hh)
{
	int mode = NeutrinoAPI->Zapit->getMode();
	// build url
	std::string url = "";
	if(!hh->ParamList["host"].empty())
		url = "http://"+hh->ParamList["host"];
	else
		url = "http://"+hh->HeaderList["Host"];
	/* strip off optional custom port */
	if (url.rfind(":") != 4)
		url = url.substr(0, url.rfind(":"));

	url += ":";
	url += to_string(g_settings.streaming_port);
	url += "/id=";

	// the list itself, as the answer: it used to go to /tmp/vlc.m3u and the
	// client was sent there, which needed the server to hand out any file
	if(!hh->ParamList["vlc_link"].empty())
	{
		std::string m3u = "#EXTM3U\n";
		int cached_bsize_vlc = (int) g_bouquetManager->Bouquets.size();
		for (int i = 0; i < cached_bsize_vlc; i++)
		{
			// Bounds check (defensive against concurrent modification)
			if (i >= (int) g_bouquetManager->Bouquets.size() || !g_bouquetManager->Bouquets[i])
				continue;
			ZapitChannelList chanlist;
			if (mode == CZapitClient::MODE_RADIO)
				g_bouquetManager->Bouquets[i]->getRadioChannels(chanlist);
			else
				g_bouquetManager->Bouquets[i]->getTvChannels(chanlist);
			if (!chanlist.empty() && !g_bouquetManager->Bouquets[i]->bHidden && g_bouquetManager->Bouquets[i]->bUser)
			{
				for (int j = 0; j < (int) chanlist.size(); j++)
				{
					CZapitChannel * channel = chanlist[j];
					//printf("---> %s/n",channel->getName().c_str());
					m3u += "#EXTINF:-1,"+channel->getName()+"\n";
					m3u += url+string_printf(PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, channel->getChannelID())+"\n";
				}
			}
		}
		hh->SetHeader(HTTP_OK, "audio/x-mpegurl; charset=UTF-8");
		hh->Write(m3u);
	} else
		hh->SendError();
}

//-------------------------------------------------------------------------
void CControlAPI::build_playlist(CyhookHandler *hh)
{
	// build url
	std::string url = "";
	if(!hh->ParamList["host"].empty())
		url = "http://"+hh->ParamList["host"];
	else
		url = "http://"+hh->HeaderList["Host"];
	/* strip off optional custom port */
	if (url.rfind(":") != 4)
		url = url.substr(0, url.rfind(":"));

	url += ":";
	url += to_string(g_settings.streaming_port);
	url += "/id=";

	if (!hh->ParamList["id"].empty())
	{
		url += hh->ParamList["id"];
		t_channel_id channel_id;
		sscanf(hh->ParamList["id"].c_str(), SCANF_CHANNEL_ID_TYPE, &channel_id);
		// the list itself, as the answer, as build_live_url sends it
		hh->SetHeader(HTTP_OK, "audio/x-mpegurl; charset=UTF-8");
		hh->Write("#EXTM3U\n#EXTINF:-1," + NeutrinoAPI->Zapit->getChannelName(channel_id) + "\n" + url + "\n");
	}
	else
		hh->SendError();
}
//-------------------------------------------------------------------------
void CControlAPI::logoCGI(CyhookHandler *hh)
{
	t_channel_id channel_id;
	sscanf(hh->ParamList["1"].c_str(),
	       SCANF_CHANNEL_ID_TYPE,
	       &channel_id);
	hh->Write(NeutrinoAPI->getLogoFile(channel_id));
}

/* API keys, tokens, passwords and PINs are left out of what /control/config answers.
   A password or PIN can sit inside the name, as network_nfs_password_<n> and
   ci_pincode_<n> do; a key or an ID only at its end, so keyboard_layout and the
   ac3_pass/dts_pass passthrough settings stay readable. The password kept for
   another box is timer_remotebox_pass_<n>: _pass_ followed by its number. */
static bool config_key_is_secret(const std::string &key)
{
	const char *suffixes[] = { "_key", "_dev_id" };
	for (unsigned i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
		size_t n = strlen(suffixes[i]);
		if (key.size() >= n && key.compare(key.size() - n, n, suffixes[i]) == 0)
			return true;
	}
	const size_t pass = key.rfind("_pass_");
	if (pass != std::string::npos && pass + 6 < key.size()
	    && key.find_first_not_of("0123456789", pass + 6) == std::string::npos)
		return true;
	return key.find("password") != std::string::npos
		|| key.find("pincode") != std::string::npos
		|| key.find("_token") != std::string::npos;
}

// A parameter of /control/config as the file names its key: "_dot_" for ".", "_bind_" for "-".
static std::string config_key_of(const std::string &param)
{
	std::string key = param;
	replace(key, "_dot_", ".");
	replace(key, "_bind_", "-");
	return key;
}

//-------------------------------------------------------------------------
/** Send the channel logo as an image (api v4).
 *
 * Unlike get_logo, which returns the resolved path as text, this delivers the
 * file itself and picks the content type from the file extension.
 *
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /api/v4/logo[?id=<channel_id>]
 * @endcode
 *
 * Without id the current channel is used. 404 means "no logo resolvable" — the
 * channel itself is not looked up. A file that does not begin as a PNG, JPEG,
 * GIF or WebP picture or as an SVG drawing is no logo and gets the 404 as well.
 *
 * The file is sent with SendOpenedPicture() and with nothing else: a drawing
 * opened as a page of its own would run what is written in it as a page of
 * this server, so every file goes out under the policy that call stands for,
 * whatever its type.
 *
 * @par output
 * @code
 * the image, as image/png, image/jpeg, image/gif, image/svg+xml or image/webp,
 * with Content-Security-Policy: sandbox; default-src 'none';
 * style-src 'unsafe-inline' and X-Content-Type-Options: nosniff
 * @endcode
 */
void CControlAPI::LogoCGI(CyhookHandler *hh)
{
	t_channel_id channel_id = 0;
	if (hh->ParamList["id"].empty())
		channel_id = CZapit::getInstance()->GetCurrentChannelID();
	else
		sscanf(hh->ParamList["id"].c_str(), SCANF_CHANNEL_ID_TYPE, &channel_id);

	std::string logo = NeutrinoAPI->getLogoFile(channel_id);
	/* Opened once, checked on what was opened and sent from that descriptor:
	   a channel list can name any file as a channel's picture, and none of
	   the files that hold who may reach the box goes out (yprotect). A file
	   that does not begin as a picture is no logo either and is answered
	   like a channel without one. */
	struct stat statbuf;
	int fd = ystatic::openToSend(logo, statbuf);
	if (fd >= 0 && !coreapi::picturestart::beginsAsPicture(fd))
	{
		close(fd);
		fd = -1;
	}
	if (fd < 0)
	{
		hh->SetHeader(HTTP_NOT_FOUND, "application/json; charset=UTF-8", HANDLED_READY);
		hh->WriteLn("{\"success\": \"false\", \"error\":{\"msg\": \"no logo\"}}");
		return;
	}

	hh->ContentLength = statbuf.st_size;
	hh->LastModified = statbuf.st_mtime;
	hh->RangeStart = 0;
	hh->RangeEnd = hh->ContentLength - 1;

	std::string mime = "application/octet-stream";
	std::string ext = getFileExt(logo);
	std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
	if (ext == "png")
		mime = "image/png";
	else if (ext == "jpg" || ext == "jpeg")
		mime = "image/jpeg";
	else if (ext == "gif")
		mime = "image/gif";
	else if (ext == "svg")
		mime = "image/svg+xml";
	else if (ext == "webp")
		mime = "image/webp";

	// BuildHeader() announces Accept-Ranges for HANDLED_SENDFILE, so honour a
	// Range request. Note that mod_sendfile only switches to 206 when
	// RangeStart is non-zero, which would answer "bytes=0-9" with a 200 —
	// every satisfiable range gets a 206 here.
	HttpResponseType status = HTTP_OK;
	if (!hh->HeaderList["Range"].empty())
	{
		const char *range = hh->HeaderList["Range"].c_str();
		long long start = 0, end = (long long) hh->ContentLength - 1;
		if (((sscanf(range, "bytes=%lld-%lld", &start, &end) != 2)
		  && (sscanf(range, "bytes=%lld-", &start) != 1))
		 || start < 0 || start > end || end > (long long) hh->ContentLength - 1)
		{
			// no body: BuildHeader() forces Content-Length: 0 for 416 anyway
			close(fd);
			hh->SetHeader(HTTP_REQUEST_RANGE_NOT_SATISFIABLE, mime, HANDLED_READY);
			return;
		}
		hh->RangeStart = (off_t) start;
		hh->RangeEnd = (off_t) end;
		status = HTTP_PARTIAL_CONTENT;
	}

	// set the status last: SetHeader() would otherwise reset 206 back to 200
	hh->SetHeader(status, mime);
	hh->SendOpenedPicture(fd, ystatic::reparseSafe(logo));
}
//-------------------------------------------------------------------------
/** Get Config File or save values to given config file
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/config?config=neutrino|nhttpd|yweb[&action=submit&key1=value1&key2=value2&...][&format=|xml|json]
 * @endcode
 *
 * @par example:
 * @code
 * /control/config?config=neutrino
 * /control/config?config=neutrino&format=json
 * /control/config?config=neutrino&action=submit&epg_dir=/media/sda1/epg
 * @endcode
 *
 * @par output (json)
 * /control/config?config=neutrino&format=json
 * @code
 * {"success": "true", "data":{"analog_mode1": "16",
 * "analog_mode2": "1",
 * [...snip...]
 * "zap_cycle": "0",
 * "zapto_pre_time": "0",
 * }}
 * @endcode
 *
 * @par output (plain)
 * /control/config?config=neutrino
 * @code
 * analog_mode1=16
 * analog_mode2=1
 * [...snip...]
 * zap_cycle=0
 * zapto_pre_time=0
 * @endcode
 *
 * @par output (xml)
 * /control/config?config=neutrino&format=xml
 * @code
 * <config>
 * <analog_mode1>16</analog_mode1>
 * <analog_mode2>1</analog_mode2>
 * [...snip...]
 * <zap_cycle>0</zap_cycle>
 * <zapto_pre_time>0</zapto_pre_time>
 * </config>
 * @endcode
 */
//-------------------------------------------------------------------------
void CControlAPI::ConfigCGI(CyhookHandler *hh)
{
	bool load = (hh->ParamList["action"] != "submit");
	CConfigFile *Config = NULL;
	bool own_config = false;
	std::string config_filename = "";
	std::string error = "";
	std::string result = "";
	std::string configFileName = hh->ParamList["config"];

	/* nhttpd: the account goes to nhttpd-access.conf through the one login and never
	   into nhttpd.conf, and an empty field leaves that half as it is, which is what a
	   page that cannot show the password sends. With the page login off nothing in
	   front of this asks who the caller is, and the account is what opens the REST
	   layer, so a request naming it is taken only with the Basic pair of the account,
	   which carries the password in effect, or from the box itself, where root can
	   write nhttpd-access.conf anyway; a browser signed in changes the account in the
	   settings of the web interface. That is decided
	   here: login_bridge::mayChange before any lock is taken, so no key derivation
	   runs under one, and then a second look under the account's lock, held to the
	   last write, so a reset at the box or another change landing in between leaves
	   the request unwritten. Refused by either, nothing of the request is written,
	   the other keys of the file included, and those are written only once the
	   account went through. */
	std::string login_user, login_password;
	if (configFileName == "nhttpd" && !load) {
		for (CStringList::iterator it = hh->ParamList.begin(); it != hh->ParamList.end(); ++it) {
			const std::string key = config_key_of(it->first);
			if (key == "mod_auth.username")
				login_user = it->second;
			else if (key == "mod_auth.password")
				login_password = it->second;
		}
	}
	const bool names_account = !login_user.empty() || !login_password.empty();
	login_bridge::Ask from;
	// the account's lock, from the second look below to the last write
	login_bridge::Transaction *account = NULL;
	if (names_account) {
		std::string why;
		login_bridge::Admitted admitted;
		from = CmAuth::AskOf(hh);
		if (!login_bridge::mayChange(from, login_user, login_password, &why, &admitted))
			error = "the settings were not written: " + why;
		else {
			account = new login_bridge::Transaction;
			if (!account->admits(admitted, &why)) {
				error = "the settings were not written: " + why;
				// nothing is written from here on: the account's lock goes at once
				delete account;
				account = NULL;
			}
		}
	}
	const bool refused = !error.empty();

	/* The web interface's own file is also read and written over /api/v1, in
	   this same program: one at a time, or each could write over the other. */
	coreapi::webui::FileLock *yweb_lock = NULL;
	if (configFileName == "yweb")
		yweb_lock = new coreapi::webui::FileLock;
	/* nhttpd's own file likewise, against the REST route, the menu at the box and
	   nhttpd's own read of it. Taken inside the account's transaction where the
	   request names the account, that lock coming first everywhere, and released
	   before nhttpd reads the file again. A refused request neither takes it nor
	   reads the file. */
	httpd::ServerFileLock *server_lock = NULL;
	if (configFileName == "nhttpd" && !refused)
		server_lock = new httpd::ServerFileLock;

	hh->outStart();

	// For "neutrino": use Neutrino's own configfile instance (shared with saveSetup/loadSetup)
	if (configFileName == "neutrino") {
		config_filename = NEUTRINO_CONFIGFILE;
		Config = CNeutrinoApp::getInstance()->getConfigFile();
	}
	else {
		// For nhttpd, yweb, moviebrowser: use a separate instance (disk-only)
		own_config = true;
		Config = new CConfigFile(',');
		if (configFileName == "moviebrowser")
			config_filename = MOVIEBROWSER_CONFIGFILE;
		else if (configFileName == "nhttpd")
			config_filename = HTTPD_CONFIGFILE;
		else if (configFileName == "yweb")
			config_filename = WEBUI_CONFIGFILE;

		if (!config_filename.empty() && !refused)
			Config->loadConfig(config_filename);
	}

	if (Config && !config_filename.empty()) {
		if (load) {	// get and output list
			ConfigDataMap conf = Config->getConfigDataMap();
			ConfigDataMap::iterator it, end;
			// the separator goes before every entry but the first one written,
			// which is not the first one in the map once that one is left out
			bool first = true;
			for (it = conf.begin(), end = conf.end(); it != end; ++it) {
				if (config_key_is_secret(it->first))
					continue;
				std::string key = it->first;
				replace(key, ".", "_dot_");
				replace(key, "-", "_bind_");
				if (!first)
					result += hh->outNext();
				result += hh->outPair(key, it->second, false);
				first = false;
			}
			if (configFileName == "nhttpd") {
				// the account lives in nhttpd-access.conf, hashed: its name and
				// two status bits, never the password
				if (!result.empty())
					result += hh->outNext();
				result += hh->outPair("mod_auth_dot_username", login_bridge::user(), false);
				result += hh->outNext();
				result += hh->outPair("mod_auth_dot_password_set", login_bridge::passwordSet() ? "true" : "false", false);
				result += hh->outNext();
				result += hh->outPair("mod_auth_dot_password_default", login_bridge::passwordOwed() ? "true" : "false", false);
			}
		}
		else if (!refused) { // set values and save list
			// neutrino: saveSetup() rewrites every g_settings-backed key
			// from RAM, so flushing has to happen BEFORE the submitted
			// values go into the shared instance — the old order silently
			// clobbered every submitted key g_settings knows about.
			if (configFileName == "neutrino")
				CNeutrinoApp::getInstance()->saveSetup(NEUTRINO_SETTINGS_FILE);
			for (CStringList::iterator it = hh->ParamList.begin(); it != hh->ParamList.end(); ++it) {
				const std::string key = config_key_of(it->first);
				// nhttpd: the account was read off the request above
				if (configFileName == "nhttpd" && (key == "mod_auth.username" || key == "mod_auth.password"
				    || key == "mod_auth.session_timeout"))
					continue;
				if (key != "_dc" && key != "action" && key != "format" && key != "config"
			    && !key.empty() && key.find_first_not_of("0123456789") != std::string::npos)
					Config->setString(key, it->second);
			}
			if (configFileName == "nhttpd") {
				// the account first, inside its transaction, and the other keys
				// only once it went through
				if (account != NULL) {
					std::string why;
					if (!account->change(login_user, login_password, &why, &from))
						error = "the login was not changed: " + why;
					// a session that asked goes on under new tokens, the cookie sent here
					else if (!account->session().empty())
						hh->HookVarList["Set-Cookie"] = login_bridge::sessionCookie(account->session());
				}
				if (error.empty() && !httpd::saveServerFile(config_filename, Config->getConfigDataMap()))
					error = "the settings were not written: " + config_filename;
				// both locks given up before nhttpd reads its file again, which takes nhttpd.conf's
				delete server_lock;
				server_lock = NULL;
				delete account;
				account = NULL;
				// pick up new auth credentials without a restart,
				// same as the legacy do_reload_httpd_config block
				yhttpd_reload_config();
			}
			else if (configFileName == "neutrino") {
				Config->saveConfig(config_filename);
				// apply on the GUI thread; same path as /control/reloadsetup
				NeutrinoAPI->EventServer->sendEvent(NeutrinoMessages::RELOAD_SETUP, CEventServer::INITID_HTTPD);
			}
			else if (own_config) {
				Config->saveConfig(config_filename);
			}
		}
	}
	else {
		if(!configFileName.empty())
			error = string_printf("no config defined for %s", configFileName.c_str());
	}

	if (hh->outType == json)
	{
		// json: emit ONE valid document with the v4 envelope; the historic
		// double output (bare outObject line plus SendResult block) was no
		// parseable json at all and forced clients into manual parsing
		if (error.empty())
			hh->SendResult(hh->outObject("config", result));
		else
			hh->SendError(error);
	}
	else
	{
		hh->WriteLn(hh->outObject("config", result));

		if (error.empty())
			hh->SendResult(result);
		else
			hh->SendError(error);
	}

	login_password.assign(login_password.size(), '\0');
	if (own_config)
		delete Config;
	delete server_lock;
	delete account;
	delete yweb_lock;
}

//-----------------------------------------------------------------------------
/** Get a list of files with attributtes for a given path
 *
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/file?action=list&path={path}[&format=|xml|json][&sort=false]
 * @endcode
 *
 * @par example:
 * @code
 * /control/file?action=list&path=/
 * /control/file?action=list&path=/&format=json
 * /control/file?action=list&path=/&format=json&sort=false
 * @endcode
 *
 * @par output
 * @code
 * {"success": "true", "data":{"filelist": [{"name": "timeshift",
 * "type_str": "dir",
 * "type": "4",
 * "fullname": "/timeshift",
 * "mode": "41ffld",
 * "nlink": "2",
 * "user": "root",
 * "group": "root",
 * "size": "1024",
 * "time": "Sun Sep  4 07:38:10 2011",
 * "time_t": "1315114690"
 * },
 * @endcode
 * ... snip ...
 * @code
 * {"name": "root",
 * "type_str": "dir",
 * "type": "4",
 * "fullname": "/root",
 * "mode": "41edld",
 * "nlink": "2",
 * "user": "1000",
 * "group": "1000",
 * "size": "1024",
 * "time": "Wed Aug 31 12:09:29 2011",
 * "time_t": "1314785369"
 * },
 * ]
 * }}
 * @endcode
 *
 *  @par Not implemented now:
 *  action =new_folder|delete|read_file|write_file|set_properties
 */
//-----------------------------------------------------------------------------
void CControlAPI::FileCGI(CyhookHandler *hh)
{
	std::string result = "";

	if (hh->ParamList["action"] == "list") { // directory list: action=list&path=<path>
		DIR *dirp;

		hh->outStart();

		std::string path = hh->ParamList["path"];
		if ((dirp = opendir(path.c_str()))) {
			struct dirent *entry;
			std::vector<FileCGI_List> filelist;
			while ((entry = readdir(dirp))) {
				if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
					continue;
				std::string ftype;
				if (entry->d_type == DT_DIR)
					ftype = "dir";
				else if (entry->d_type == DT_LNK)
					ftype = "lnk";
				else if (entry->d_type == 8)
					ftype = "file";
				if (path[path.length() - 1] != '/')
					path += "/";
				std::string fullname = path + entry->d_name;

				FileCGI_List listitem;
				listitem.name = std::string(entry->d_name);
				listitem.type_str = ftype;
				listitem.type = entry->d_type;
				listitem.fullname = fullname;

				filelist.push_back(listitem);
			}
			closedir(dirp);

			if (hh->ParamList["sort"] != "false")
				sort(filelist.begin(), filelist.end(), fsort);

			for(std::vector<FileCGI_List>::iterator f = filelist.begin(); f != filelist.end(); ++f)
			{
				bool got_next = (f != filelist.end()-1);

				std::string item = "";
				struct stat statbuf;
				bool have_stat = (stat(f->fullname.c_str(), &statbuf) != -1);

				item += hh->outPair("name",	hh->outValue(f->name.c_str()), true);
				item += hh->outPair("type_str",	hh->outValue(f->type_str.c_str()), true);
				item += hh->outPair("type",	string_printf("%d", (int) f->type), true);
				item += hh->outPair("fullname",	hh->outValue(f->fullname.c_str()), have_stat);

				if (have_stat) {
					item += hh->outPair("mode", string_printf("%xld", (long) statbuf.st_mode), true);

					/* Print out type, permissions, and number of links. */
					//TODO:	hh->printf("\t\t<permission>%10.10s</permission>\n", sperm (statbuf.st_mode));
					item += hh->outPair("nlink", string_printf("%d", statbuf.st_nlink), true);

					/* Print out owner's name if it is found using getpwuid(). */
					struct passwd *pwd;
					if ((pwd = getpwuid(statbuf.st_uid)) != NULL)
						item += hh->outPair("user", pwd->pw_name, true);
					else
						item += hh->outPair("user", string_printf("%d", statbuf.st_uid), true);

					/* Print out group name if it is found using getgrgid(). */
					struct group *grp;
					if ((grp = getgrgid(statbuf.st_gid)) != NULL)
						item += hh->outPair("group", grp->gr_name, true);
					else
						item += hh->outPair("group", string_printf("%d", statbuf.st_gid), true);

					/* Print size of file. */
					item += hh->outPair("size", string_printf("%jd", (intmax_t) statbuf.st_size), true);

					struct tm *tm = localtime(&statbuf.st_mtime);
					char datestring[256] = {0};
					/* Get localized date string. */
					strftime(datestring, sizeof(datestring), nl_langinfo(D_T_FMT), tm);
					item += hh->outPair("time", hh->outValue(datestring), true);
					item += hh->outPair("time_t", string_printf("%ld", (long) statbuf.st_mtime), false);
				}
				result += hh->outArrayItem("item", item, got_next);
			}
		}
		result = hh->outArray("filelist", result);

		hh->SendResult(result);
	}
	// create new folder
	else if (hh->ParamList["action"] == "new_folder") {
		hh->SetHeader(HTTP_OK, "text/plain; charset=UTF-8");
		//TODO
	}
	else if (hh->ParamList["action"] == "delete") {
		hh->SetHeader(HTTP_OK, "text/plain; charset=UTF-8");
		//TODO
	}
}

//-----------------------------------------------------------------------------
/** Get a list of statfs output for a given path
 *
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/statfs[?path={path}][&format=plain|xml|json]
 * @endcode
 *
 * @par example:
 * @code
 * /control/statfs
 * /control/statfs?path=/media/sda1/movies&format=json
 * @endcode
 *
 * @par output
 * @code
 * {"success": "true", "data":
 * {
 * 	"statfs": {
 * 		"path": "/media/sda1/movies",
 * 		"f_type": "0x4d44",
 * 		"f_bsize": "4096",
 * 		"f_blocks": "488444",
 * 		"f_bfree": "365874",
 * 		"f_bavail": "365874",
 * 		"f_files": "0",
 * 		"f_ffree": "0",
 * 		"f_fsid": "0x801, 0",
 * 		"f_namelen": "1530",
 * 		"f_frsize": "24"
 * 	}
 * }}
 * @endcode
 */
//-----------------------------------------------------------------------------
void CControlAPI::StatfsCGI(CyhookHandler *hh)
{
	std::string result = "";

	if (hh->ParamList["path"].empty())
		hh->ParamList["path"] = "/";

	hh->outStart();

	std::string path = hh->ParamList["path"];
	struct statfs s;
	if (::statfs(path.c_str(), &s) == 0)
	{
		std::string item = "";
		item += hh->outPair("path", path.c_str(), true);
		item += hh->outPair("f_type", string_printf("%#lx", (unsigned long) s.f_type), true);
		item += hh->outPair("f_bsize", string_printf("%lu", (unsigned long) s.f_bsize), true);
		item += hh->outPair("f_blocks", string_printf("%lu", (unsigned long) s.f_blocks), true);
		item += hh->outPair("f_bfree", string_printf("%lu", (unsigned long) s.f_bfree), true);
		item += hh->outPair("f_bavail", string_printf("%lu", (unsigned long) s.f_bavail), true);
		item += hh->outPair("f_files", string_printf("%lu", (unsigned long) s.f_files), true);
		item += hh->outPair("f_ffree", string_printf("%lu", (unsigned long) s.f_ffree), true);
		item += hh->outPair("f_fsid", string_printf("%#x, %#x", (unsigned) s.f_fsid.__val[0], (unsigned) s.f_fsid.__val[1]), true);
		item += hh->outPair("f_namelen", string_printf("%lu", (unsigned long) s.f_namelen), true);
		item += hh->outPair("f_frsize", string_printf("%lu", (unsigned long) s.f_frsize), false);

		result = hh->outObject("statfs", item);

		hh->SendResult(result);
	}
	else
		hh->SendError("statfs failed");
}

//-----------------------------------------------------------------------------
/** Get neutrino directories
 *
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/getdir?dir=allmoviedirs&[&subdirs=true][&format=|xml|json]
 * @endcode
 *
{"success": "true", "data":{"dirs": [{"dir": "/mnt/series/",
"used": "1"
}
,{"dir": "/mnt/movies/",
"used": "1"
}
,{"dir": "/mnt/movies/subdir"
}
{"dir": "/media/sda1/movie"
}
,]
}}
 * @endcode
 *
 */
//-----------------------------------------------------------------------------
void CControlAPI::getDirCGI(CyhookHandler *hh)
{
	std::string result = "";
	std::string item = "";
	bool isFirstLine = true;

	hh->outStart(true /*old mode*/);

	//Shows all 7 directories stored in the moviebrowser.conf
	if (hh->ParamList["dir"] == "moviedir" || hh->ParamList["dir"] == "allmoviedirs" ) {
		CConfigFile *Config = new CConfigFile(',');
		Config->loadConfig(MOVIEBROWSER_CONFIGFILE);
		char index[21];
		std::string mb_dir;

		for(int i=0;i<8;i++) {
			snprintf(index, sizeof(index), "%d", i);
			mb_dir = "mb_dir_";
			mb_dir = mb_dir + index;
			mb_dir = Config->getString(mb_dir, "");

			if(!mb_dir.empty()) {
				item += hh->outPair("dir", hh->outValue(mb_dir), false);
				if(isFirstLine) {
					isFirstLine = false;
				}
				else {
					result += hh->outNext();
				}
				result += hh->outArrayItem("item", item, false);
				item = "";
				if (hh->ParamList["subdirs"] == "true") {
					result = getSubdirectories(hh, mb_dir, result);
				}
			}
		}
	}

	//Shows the neutrino recording dir
	if (hh->ParamList["dir"] == "recordingdir" || hh->ParamList["dir"] == "allmoviedirs" ) {
		item += hh->outPair("dir", hh->outValue(settingsText(g_settings.network_nfs_recordingdir)), false);
		if(isFirstLine) {
			isFirstLine = false;
		}
		else {
			result += hh->outNext();
		}
		result += hh->outArrayItem("item", item, false);
		if (hh->ParamList["subdirs"] == "true") {
			result = getSubdirectories(hh, settingsText(g_settings.network_nfs_recordingdir), result);
		}
	}


	result = hh->outArray("dirs", result);

	hh->SendResult(result);
}

//Helpfunction to get subdirs of a dir
std::string CControlAPI::getSubdirectories(CyhookHandler *hh, std::string path, std::string result)
{
	std::string item = "";
	DIR *dirp;
	struct dirent *entry;

	if ((dirp = opendir(path.c_str()))) {
		while ((entry = readdir(dirp))) {
			if (entry->d_type == DT_DIR && entry->d_name[0] != '.') {
				if (path[path.length() - 1] != '/') {
					path += "/";
				}
				std::string fullname = path + entry->d_name;
				item += hh->outPair("dir", hh->outValue(fullname), false);
				result += hh->outNext();
				result += hh->outArrayItem("item", item, false);
				item = "";
				result = getSubdirectories(hh, fullname, result);
			}
		}
		closedir(dirp);
	}
	return result;
}


//-----------------------------------------------------------------------------
/** Get neutrino movies
 *
 * @param hh CyhookHandler
 *
 * @par nhttpd-usage
 * @code
 * /control/getmovies?ir=allmoviedirs&[&subdirs=true][&format=|xml|json]
 * @endcode
 *
{"success": "true", "data":{"movies": [{"title": "Sample.mkv",
"path": "/media/sda1/movies/Sample.mkv",
"size": "1136242099"
}
,{"title": "Aufnahme1.ts",
"path": "/media/sda1/recording/Aufnahme1.ts",
"size": "941"
}
,{"title": "Aufnahme2.ts",
"path": "/media/sda1/recording/Aufnahme2.ts",
"size": "941"
}
]
}}
 * @endcode
 *
 */
//-----------------------------------------------------------------------------
void CControlAPI::getMoviesCGI(CyhookHandler *hh) {
	std::string result = "";
	bool subdirs = true;

	if(hh->ParamList["subdirs"] == "false") {
		subdirs = false;
	}

	hh->outStart();

	//Shows all movies with path in moviebrowser.conf
	if (hh->ParamList["dir"] == "moviedir" || hh->ParamList["dir"] == "allmoviedirs" ) {
		CConfigFile *Config = new CConfigFile(',');
		Config->loadConfig(MOVIEBROWSER_CONFIGFILE);
		char index[21];
		std::string mb_dir;

		for(int i=0;i<8;i++) {
			snprintf(index, sizeof(index), "%d", i);
			mb_dir = "mb_dir_";
			mb_dir = mb_dir + index;
			mb_dir = Config->getString(mb_dir, "");

			if(!mb_dir.empty()) {
				result = readMovies(hh, mb_dir, result, subdirs);
			}
		}
	}

	//Shows all movies in the recordingdir
	if (hh->ParamList["dir"] == "recordingdir" || hh->ParamList["dir"] == "allmoviedirs" ) {
		result = readMovies(hh, settingsText(g_settings.network_nfs_recordingdir), result, subdirs);
	}

	//Shows movie from a given path
	if (hh->ParamList["dir"][0] == '/') {
		result = readMovies(hh, hh->ParamList["dir"], result, subdirs);
	}

	result = hh->outArray("movies", result);

	hh->SendResult(result);
}

//Helpfunction to get movies of a dir
std::string CControlAPI::readMovies(CyhookHandler *hh, std::string path, std::string result, bool subdirs) {
	std::string item = "";
	std::string fullname;
	DIR *dirp;
	struct dirent *entry;

	if ((dirp = opendir(path.c_str()))) {
		if (path[path.length() - 1] != '/') {
			path += "/";
		}
		while ((entry = readdir(dirp))) {
			if(entry->d_type == 8) {
				fullname = path + entry->d_name;
				item += hh->outPair("title", hh->outValue(entry->d_name),true);
				item += hh->outPair("path", hh->outValue(fullname), true);
				struct stat statbuf;
				if (stat(fullname.c_str(), &statbuf) != -1) {
					/* Print size of file. */
					item += hh->outPair("size", string_printf("%jd", (intmax_t) statbuf.st_size), false);
				}
				if(!result.empty()) {
					result += hh->outNext();
				}
				result += hh->outArrayItem("item", item, false);
				item = "";
			}
		}
		closedir(dirp);
		if ((dirp = opendir(path.c_str()))) {
			if(subdirs)
			{
				while ((entry = readdir(dirp))) {
					if (entry->d_type == DT_DIR && entry->d_name[0] != '.') {
						fullname = path + entry->d_name;
						result = readMovies(hh, fullname, result, subdirs);
					}
				}
			}
			closedir(dirp);
		}
	}
	return result;
}
