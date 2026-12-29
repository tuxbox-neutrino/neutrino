/*
 * $Id: zapit.cpp,v 1.290.2.50 2003/06/13 10:53:15 digi_casi Exp $
 *
 * zapit - d-box2 linux project
 *
 * (C) 2001, 2002 by Philipp Leusmann <faralla@berlios.de>
 * (C) 2007-2013 Stefan Seyfried
 * Copyright (C) 2011 CoolStream International Ltd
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
 *
 */

/* system headers */
#include <cctype>
#include <cerrno>
#include <cmath>
#include <algorithm>
#include <fcntl.h>
#include <sys/poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <syscall.h>

#include <pthread.h>

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

/* zapit headers */
#include "capmt.h"
#include "client/msgtypes.h"
#include "debug.h"
#include "getservices.h"
#include "livetp.h"
#include "pat.h"
#include "picturetuner.h"
#include "scanpmt.h"
#include "scan.h"
//#include "fastscan.h"
#include "scansdt.h"
#include "settings.h"
#include "zapit.h"
#include <xmlinterface.h>

#include "satconfig.h"
#include "femanager.h"
#include "streamadmission.h"
#include "streamhold.h"
#include "streamholdcmd.h"
#include "streamrecall.h"
#include "streamyield.h"
#include "waitslice.h"

#if HAVE_CST_HARDWARE
#include <record_cs.h>
#include <playback_cs.h>
#include <pwrmngr.h>
#endif

#include <audio_hal.h>
#include <ca_hal.h>
#include <dmx_hal.h>
#include <video_hal.h>

#include <driver/abstime.h>
#include <driver/audioplay.h>
#include <driver/signalhold.h>
#include <system/set_threadname.h>
#include <system/stopsignal.h>
#include <libdvbsub/dvbsub.h>
#include <OpenThreads/ScopedLock>
#include <libtuxtxt/teletext.h>

#include <neutrino.h>
#include <gui/osd_helpers.h>
#include <coreapi/base/settingswrites.h>

#ifdef PEDANTIC_VALGRIND_SETUP
#define VALGRIND_PARANOIA(x) memset(&x, 0, sizeof(x))
#else
#define VALGRIND_PARANOIA(x) {}
#endif

/* globals */
int sig_delay = 2; // seconds between signal check

/* the bouquet manager */
CBouquetManager *g_bouquetManager = NULL;

//int cam_ci = 2; // CA_INIT_SC 0 or CA_INIT_CI 1 or CA_INIT_BOTH 2
cCA *ca = NULL;
extern cDemux *pmtDemux;
extern cVideo *videoDecoder;
extern cAudio *audioDecoder;
extern cDemux *audioDemux;
extern cDemux *videoDemux;

#if ENABLE_PIP
extern cVideo *pipVideoDecoder[3];
extern cDemux *pipVideoDemux[3];
#if !HAVE_CST_HARDWARE
extern cAudio * pipAudioDecoder[3];
extern cDemux * pipAudioDemux[3];
#endif
#endif

cDemux *pcrDemux = NULL;

/* the map which stores the wanted cable/satellites */
scan_list_t scanProviders;

int zapit_debug = 0;

/* transponder scan */
transponder_list_t transponders;

CZapitClient::bouquetMode bouquetMode = CZapitClient::BM_UPDATEBOUQUETS;
//static CZapitClient::scanType scanType = CZapitClient::ST_TVRADIO;

//static TP_params TP;

static bool update_pmt = true;
/******************************************************************************/
CZapit * CZapit::zapit = NULL;
CZapit::CZapit()
	: configfile(',', false)
{
	started = false;
	epg_tune_channel = 0;
	epg_tune_fe = NULL;
	epg_tune_count = 0;
	net_failure_channel = 0;
	tuner_asked_ms = 0;
	zap_refused = false;
	box_standby = false;
	stopping = false;
	beside_gui = false;
	pmt_update_fd = -1;
	audio_mode = 0;
	mosd = 0;
	aspectratio = 0;
	mode43 = 0;
	def_audio_mode = 0;
	playbackStopForced = false;
	decoders_lent = false;
	picture_held = false;
	standby = true;
	event_mode = true;
	firstzap = true;
	zap_keeps_pip = false;
	playing = false;
	list_changed = false; // flag to indicate, allchans was changed
	currentMode = 0;
	current_volume = 100;
	volume_percent = 0;
	lock_channel_id = 0;
	/* Everything below is only ever assigned by LoadSettings(), PrepareChannels()
	 * or a path further down Start() -- and Start() returns early when no frontend
	 * could be opened (see "no frontend found?" below), which leaves the object
	 * half built while the GUI keeps talking to it. current_channel was the worst
	 * of them: SaveSettings() dereferences it, so pressing "next" in the start
	 * wizard's tuner page segfaulted on a PC without a tuner. */
	current_channel = NULL;
	eventServer = NULL;
	settings_loaded = false;
	live_fe = NULL;
	picture_fe = NULL;
	picture_in = false;
	test_fe = NULL;
	pip_starts = 0;
	network_checked_ms = 0;
	video_mode = 0;
	volume_percent_ac3 = 0;
	volume_percent_pcm = 0;
	diseqcType = NO_DISEQC;
	live_channel_id = 0;
	live_lent = false;
	live_home = 0;
	last_channel_id = 0;
	lastChannelRadio = 0;
	lastChannelTV = 0;
	abort_zapit = 0;
	current_is_nvod = false;
	SetConfigDefaults();
#if ENABLE_PIP
	for (unsigned int i = 0; i < 3; i++)
	{
		pip_channel_id[i] = 0;
		pip_fe[i] = NULL;
	}
#endif
#if ENABLE_AITSCAN
	ait = new CAit();
#endif
}

CZapit::~CZapit()
{
#if ENABLE_AITSCAN
	delete ait;
#endif
	Stop();
}

CZapit * CZapit::getInstance()
{
	if(zapit == NULL)
		zapit = new CZapit();
	return zapit;
}

void CZapit::SendEvent(const unsigned int eventID, const void* eventbody, const unsigned int eventbodysize)
{
	if(event_mode && eventServer)
		eventServer->sendEvent(eventID, CEventServer::INITID_ZAPIT, eventbody, eventbodysize);
}

void CZapit::LendLiveChannel(const t_channel_id home)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(live_lent_mutex);
	live_home = home;
	live_lent = true;
}

void CZapit::SetCurrentChannelID(const t_channel_id channel_id)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(live_lent_mutex);
	live_channel_id = channel_id;
	live_lent = false;
}

bool CZapit::LiveChannelLent()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(live_lent_mutex);
	return live_lent;
}

// The live channel, or the one the box returns to while that is lent.
t_channel_id CZapit::HomeChannelID()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(live_lent_mutex);
	return live_lent ? live_home : live_channel_id;
}

void CZapit::SaveSettings(bool write)
{
	// settings put back from an archive wait for the restart that reads them
	coreapi::SettingsWrite may;
	if (write && !may.allowed())
	{
		printf("[zapit] settings are being put back, zapit.conf left alone\n");
		return;
	}
	/* Start() gives up before LoadSettings() when it found no usable frontend,
	 * so nothing here was ever read from the file. Writing now would put
	 * whatever the members happen to hold into zapit.conf, where it outlives
	 * the session -- rezapTimeout alone turns a bad value into a sleep() of
	 * years on every rezap. Say nothing rather than save nonsense.
	 * Deliberately NOT keyed on 'started': the thread's own teardown save at
	 * the end of run() executes after Stop() already cleared that flag, and
	 * a failed socket setup bails out of Start() after LoadSettings() ran --
	 * both hold real state that must still be written. */
	if (!settings_loaded) {
		INFO("zapit settings were never loaded, not saving them");
		return;
	}

	if (current_channel) {
		if ((currentMode & RADIO_MODE))
			lastChannelRadio = current_channel->getChannelID();
		else
			lastChannelTV = current_channel->getChannelID();
	}

	if (write) {
		configfile.setBool("saveLastChannel", config.saveLastChannel);
		if (config.saveLastChannel) {
			configfile.setInt32("lastChannelMode", (currentMode & RADIO_MODE) ? 1 : 0);
			configfile.setInt64("lastChannelRadio", lastChannelRadio);
			configfile.setInt64("lastChannelTV", lastChannelTV);
			configfile.setInt64("lastChannel", HomeChannelID());
			configfile.setInt64("lastOTAChannel", last_channel_id);
		}

		configfile.setInt32("writeChannelsNames", config.writeChannelsNames);
		configfile.setInt32("feTimeout", config.feTimeout);
		configfile.setInt32("feRetries", config.feRetries);

		configfile.setInt32("rezapTimeout", config.rezapTimeout);
		configfile.setBool("scanPids", config.scanPids);
		configfile.setInt32("scanSDT", config.scanSDT);
		configfile.setInt32("cam_ci", config.cam_ci);

		/* FIXME FE global */
		configfile.setInt32("noSameFE", config.noSameFE);
		/* -180..180 with six decimals needs 12 characters; 32 leaves room for
		 * a value the sanitiser somehow missed, and the snprintf result is
		 * checked rather than trusted -- a truncated coordinate written to the
		 * file would come back as a plausible wrong one. */
		char tempd[32];
		int written = snprintf(tempd, sizeof(tempd), "%3.6f", config.gotoXXLatitude);
		if (written > 0 && written < (int) sizeof(tempd))
			configfile.setString("gotoXXLatitude", tempd);
		else
			WARN("gotoXXLatitude %f does not format, not saving it", config.gotoXXLatitude);
		written = snprintf(tempd, sizeof(tempd), "%3.6f", config.gotoXXLongitude);
		if (written > 0 && written < (int) sizeof(tempd))
			configfile.setString("gotoXXLongitude", tempd);
		else
			WARN("gotoXXLongitude %f does not format, not saving it", config.gotoXXLongitude);

		configfile.setInt32("gotoXXLaDirection", config.gotoXXLaDirection);
		configfile.setInt32("gotoXXLoDirection", config.gotoXXLoDirection);
		configfile.setInt32("repeatUsals", config.repeatUsals);

#if 1
		/* FIXME FE specific */
		configfile.setBool("highVoltage", config.highVoltage);
		if (live_fe)
		{
			configfile.setInt32("lastSatellitePosition", live_fe->getRotorSatellitePosition());
			configfile.setInt32("diseqcRepeats", live_fe->getDiseqcRepeats());
			configfile.setInt32("diseqcType", live_fe->getDiseqcType());
		}
		configfile.setInt32("motorRotationSpeed", config.motorRotationSpeed);

#endif
		if (configfile.getModifiedFlag())
			configfile.saveConfig(ZAPITCONFIGFILE);
	}
}

void CZapit::LoadAudioMap()
{
	FILE *audio_config_file = fopen(AUDIO_CONFIG_FILE, "r");
	audio_map.clear();
	if (!audio_config_file) {
		perror(AUDIO_CONFIG_FILE);
		return;
	}
	t_channel_id chan;
	int apid = 0, subpid = 0, ttxpid = 0, ttxpage = 0;
	int mode = 0;
	int volume = 0;
	char s[1000];
	while (fgets(s, sizeof(s), audio_config_file)) {
		sscanf(s, "%" SCNx64 " %d %d %d %d %d %d", &chan, &apid, &mode, &volume, &subpid, &ttxpid, &ttxpage);
		audio_map[chan].apid = apid;
		audio_map[chan].subpid = subpid;
		audio_map[chan].mode = mode;
		audio_map[chan].volume = volume;
		audio_map[chan].ttxpid = ttxpid;
		audio_map[chan].ttxpage = ttxpage;
	}
	fclose(audio_config_file);
}

void CZapit::SaveAudioMap()
{
	coreapi::SettingsWrite may;
	if (!may.allowed())
		return;
	FILE *audio_config_file = fopen(AUDIO_CONFIG_FILE, "w");
	if (!audio_config_file) {
		perror(AUDIO_CONFIG_FILE);
		return;
	}
	for (audio_map_iterator_t audio_map_it = audio_map.begin(); audio_map_it != audio_map.end(); audio_map_it++) {
		fprintf(audio_config_file, "%" PRIx64 " %d %d %d %d %d %d\n", (uint64_t) audio_map_it->first,
			(int) audio_map_it->second.apid, (int) audio_map_it->second.mode, (int) audio_map_it->second.volume,
			(int) audio_map_it->second.subpid, (int) audio_map_it->second.ttxpid, (int) audio_map_it->second.ttxpage);
	}
	fdatasync(fileno(audio_config_file));
	fclose(audio_config_file);
}

void CZapit::LoadVolumeMap()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(vol_map_mutex);
	vol_map.clear();
	FILE *volume_config_file = fopen(VOLUME_CONFIG_FILE, "r");
	if (!volume_config_file) {
		perror(VOLUME_CONFIG_FILE);
		return;
	}
	t_channel_id chan;
	int apid = 0;
	int volume = 0;
	char s[1000];
	while (fgets(s, sizeof(s), volume_config_file)) {
		if (sscanf(s, "%" SCNx64 " %d %d", &chan, &apid, &volume) == 3)
			vol_map.insert(volume_pair_t(chan, pid_pair_t(apid, volume)));
	}
	fclose(volume_config_file);
}

void CZapit::SaveVolumeMap()
{
	coreapi::SettingsWrite may;
	if (!may.allowed())
		return;
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(vol_map_mutex);
	FILE *volume_config_file = fopen(VOLUME_CONFIG_FILE, "w");
	if (!volume_config_file) {
		perror(VOLUME_CONFIG_FILE);
		return;
	}
	for (volume_map_iterator_t it = vol_map.begin(); it != vol_map.end(); ++it)
		fprintf(volume_config_file, "%" PRIx64 " %d %d\n", (uint64_t) it->first, it->second.first, it->second.second);

	fdatasync(fileno(volume_config_file));
	fclose(volume_config_file);
}

void CZapit::ClearVolumeMap()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(vol_map_mutex);
	vol_map.clear();
	unlink(VOLUME_CONFIG_FILE);
	if (current_channel) {
		CZapitAudioChannel *currentAudioChannel = current_channel->getAudioChannel();
		if (currentAudioChannel && (currentAudioChannel->audioChannelType == CZapitAudioChannel::AC3 || currentAudioChannel->audioChannelType == CZapitAudioChannel::EAC3)) {
			SetVolumePercent(volume_percent_ac3);
			return;
		}
	}
	SetVolumePercent(volume_percent_pcm);
}

/* Reading a coordinate back is the one place a configuration file can hand us a
 * value that is not a number at all. strtod() signals "parsed nothing" only
 * through its end pointer and overflow only through errno, so a plain
 * strtod(text, NULL) turns both "banana" and "1e400" into something that looks
 * like a coordinate. Ask it properly, and keep the default when it cannot say. */
static double zapit_parse_double(const std::string &text, double fallback, const char *key)
{
	const char *begin = text.c_str();
	char *end = NULL;

	errno = 0;
	double value = strtod(begin, &end);
	/* trailing junk ("48.1oops") must not pass as 48.1 -- only whitespace
	 * may follow the number. All of it, not just blanks: a CRLF-edited
	 * file leaves a '\r' on the value, and that is still a valid entry. */
	while (end && isspace((unsigned char)*end))
		end++;
	if (end == begin || *end != '\0' || errno == ERANGE || !std::isfinite(value)) {
		WARN("%s: '%s' is not a usable number, keeping %f", key, text.c_str(), fallback);
		return fallback;
	}
	return value;
}

/* Deliberately NOT the menu's bounds. scan_setup.cpp offers 6..100 for feTimeout,
 * but nothing in the runtime says a hand-written 150 is invalid, and silently
 * trimming somebody's configuration is its own kind of damage. These are sanity
 * limits: they catch a value that cannot have been meant, and let everything else
 * through untouched. */
static bool zapit_sane_int(const char *key, int &value, int low, int high, int fallback)
{
	if (value >= low && value <= high)
		return false;

	WARN("%s=%d out of range [%d..%d], using %d", key, value, low, high, fallback);
	value = fallback;
	return true;
}

static bool zapit_sane_double(const char *key, double &value, double limit, double fallback)
{
	if (std::isfinite(value) && value >= -limit && value <= limit)
		return false;

	WARN("%s=%f out of range, using %f", key, value, fallback);
	value = fallback;
	return true;
}

/* The built-in defaults, in one place. LoadSettings() calls this first and then
 * reads the configuration file over the top, so the fallbacks it passes to the
 * getters are these very values -- there is no second list to keep in step. The
 * constructor calls it too, which is what makes the struct defined even when
 * Start() never gets as far as LoadSettings(). */
static void zapit_config_defaults(Zapit_config &cfg)
{
	cfg.saveLastChannel		= true;
	cfg.writeChannelsNames		= CBouquetManager::BWN_EVER;
	cfg.scanPids			= 0;
	cfg.scanSDT			= 0;
	cfg.cam_ci			= 2;
	cfg.rezapTimeout		= 1;

	cfg.feTimeout			= 40;
	cfg.feRetries			= 1;
	cfg.noSameFE			= 0;
	cfg.highVoltage			= 0;

	cfg.gotoXXLatitude		= 0.0;
	cfg.gotoXXLongitude		= 0.0;
	cfg.gotoXXLaDirection		= 1;
	cfg.gotoXXLoDirection		= 0;
	cfg.repeatUsals			= 0;

	cfg.motorRotationSpeed		= 18; // default: 1.8 degrees per second
}

void CZapit::SetConfigDefaults()
{
	zapit_config_defaults(config);
}

/* Every way a value gets into config -- the file, the menu, the socket -- runs
 * through here. A tuner-less start used to copy indeterminate memory into
 * zapit.conf, and the damage outlived the session: rezapTimeout became a sleep()
 * measured in years, feTimeout a poll() that never returns. Catching it on the
 * way out is not enough, because a file written by an older build is already out
 * there. */
void CZapit::SanitiseConfig()
{
	Zapit_config defaults;
	zapit_config_defaults(defaults);

	zapit_sane_int("saveLastChannel", config.saveLastChannel, 0, 1, defaults.saveLastChannel);
	zapit_sane_int("writeChannelsNames", config.writeChannelsNames,
		       CBouquetManager::BWN_NEVER, CBouquetManager::BWN_EVER, defaults.writeChannelsNames);
	zapit_sane_int("scanPids", config.scanPids, 0, 1, defaults.scanPids);
	zapit_sane_int("scanSDT", config.scanSDT, 0, 2, defaults.scanSDT);
	zapit_sane_int("cam_ci", config.cam_ci, 0, 2, defaults.cam_ci);
	/* seconds slept on every rezap (see ZapIt): an hour is already absurd */
	zapit_sane_int("rezapTimeout", config.rezapTimeout, 0, 3600, defaults.rezapTimeout);
	/* hundredths of a second, fed to poll() as feTimeout*100 ms; 36000 is an hour */
	zapit_sane_int("feTimeout", config.feTimeout, 1, 36000, defaults.feTimeout);
	zapit_sane_int("feRetries", config.feRetries, 0, 1000, defaults.feRetries);
	zapit_sane_int("noSameFE", config.noSameFE, 0, 1, defaults.noSameFE);
	zapit_sane_int("highVoltage", config.highVoltage, 0, 1, defaults.highVoltage);
	zapit_sane_int("gotoXXLaDirection", config.gotoXXLaDirection, 0, 1, defaults.gotoXXLaDirection);
	zapit_sane_int("gotoXXLoDirection", config.gotoXXLoDirection, 0, 1, defaults.gotoXXLoDirection);
	zapit_sane_int("repeatUsals", config.repeatUsals, 0, 100, defaults.repeatUsals);
	/* divisor in CFrontend::setSatellitePosition; 0 is handled there, negative is not */
	zapit_sane_int("motorRotationSpeed", config.motorRotationSpeed, 0, 1000, defaults.motorRotationSpeed);

	/* The direction lives in gotoXXLaDirection/gotoXXLoDirection, so these two
	 * carry an amount -- 180 is a generous bound for either, not a domain clamp. */
	zapit_sane_double("gotoXXLatitude", config.gotoXXLatitude, 180.0, defaults.gotoXXLatitude);
	zapit_sane_double("gotoXXLongitude", config.gotoXXLongitude, 180.0, defaults.gotoXXLongitude);
}

void CZapit::LoadSettings()
{
	/* Defaults first, so a key missing from the file lands on the documented
	 * value rather than on whatever the previous load left behind. */
	SetConfigDefaults();

	if (!configfile.loadConfig(ZAPITCONFIGFILE)) {
		WARN("%s not found", ZAPITCONFIGFILE);
		/* loadConfig() keeps its in-memory map on failure. After a factory
		 * reset deletes the file and calls us again, the getters below would
		 * resurrect every stale value over the fresh defaults -- so the reset
		 * would not reset. Clearing here is local to zapit; the 47 other
		 * CConfigFile users keep their contract. */
		configfile.clear();
	}

	live_channel_id				= configfile.getInt64("lastChannel", 0);
	lastChannelRadio			= configfile.getInt64("lastChannelRadio", 0);
	lastChannelTV				= configfile.getInt64("lastChannelTV", 0);
	last_channel_id				= configfile.getInt64("lastOTAChannel", 0);

	config.saveLastChannel			= configfile.getBool("saveLastChannel", config.saveLastChannel);
	config.writeChannelsNames		= configfile.getInt32("writeChannelsNames", config.writeChannelsNames);
	config.scanPids				= configfile.getBool("scanPids", config.scanPids);
	config.scanSDT				= configfile.getInt32("scanSDT", config.scanSDT);
	config.cam_ci				= configfile.getInt32("cam_ci", config.cam_ci);
	config.rezapTimeout			= configfile.getInt32("rezapTimeout", config.rezapTimeout);

	config.feTimeout			= configfile.getInt32("feTimeout", config.feTimeout);
	config.feRetries			= configfile.getInt32("feRetries", config.feRetries);
	config.noSameFE				= configfile.getInt32("noSameFE", config.noSameFE);
	config.highVoltage			= configfile.getBool("highVoltage", config.highVoltage);

	config.gotoXXLatitude			= zapit_parse_double(configfile.getString("gotoXXLatitude", "0.0"),
							config.gotoXXLatitude, "gotoXXLatitude");
	config.gotoXXLongitude			= zapit_parse_double(configfile.getString("gotoXXLongitude", "0.0"),
							config.gotoXXLongitude, "gotoXXLongitude");
	config.gotoXXLaDirection		= configfile.getInt32("gotoXXLaDirection", config.gotoXXLaDirection);
	config.gotoXXLoDirection		= configfile.getInt32("gotoXXLoDirection", config.gotoXXLoDirection);
	config.repeatUsals			= configfile.getInt32("repeatUsals", config.repeatUsals);

	/* FIXME FE specific, to be removed */
	diseqcType				= (diseqc_t)configfile.getInt32("diseqcType", NO_DISEQC);
	config.motorRotationSpeed		= configfile.getInt32("motorRotationSpeed", config.motorRotationSpeed);

	/* an older build wrote indeterminate memory into this file; heal it here,
	 * with a WARN per field, instead of running on it (WORK-222) */
	SanitiseConfig();

	printf("[zapit.cpp] diseqc type = %d\n", diseqcType);

	CFEManager::getInstance()->loadSettings();
	/**/

	LoadAudioMap();
	LoadVolumeMap();

	settings_loaded = true;
}

void CZapit::ConfigFrontend()
{
	int count = CFEManager::getInstance()->getFrontendCount();
	for(int i = 0; i < count; i++) {
		CFrontend * fe = CFEManager::getInstance()->getFE(i);
		if(!fe)
			continue;

		fe->setTimeout(config.feTimeout);
		// all the rest of a network tuner is set by its entry
		if (fe->isNetwork())
			continue;
		fe->configUsals(config.gotoXXLatitude, config.gotoXXLongitude,
				config.gotoXXLaDirection, config.gotoXXLoDirection, config.repeatUsals);

		if(!CFEManager::getInstance()->configExist()) {
			INFO("New frontend config not exist");
			fe->configRotor(config.motorRotationSpeed, config.highVoltage);
			fe->setDiseqcType(diseqcType);
			fe->setDiseqcRepeats(configfile.getInt32("diseqcRepeats", 0));
			fe->setRotorSatellitePosition(configfile.getInt32("lastSatellitePosition", 0));
			fe->setSatellites(CServiceManager::getInstance()->SatelliteList());
		}
	}
}

void CZapit::SendPMT(bool forupdate)
{
	if(!current_channel || (!forupdate && playbackStopForced))
		return;

	CCamManager::getInstance()->Start(current_channel->getChannelID(), CCamManager::PLAY, forupdate);
}

void CZapit::SaveChannelPids(CZapitChannel* channel)
{
	if(channel == NULL)
		return;

	printf("[zapit] saving channel, apid %x sub pid %x mode %d volume %d\n", channel->getAudioPid(), dvbsub_getpid(), audio_mode, current_volume);
	/* A channel read again in standby has no tracks, as its transponder is not
	   tuned: the one chosen before stays. */
	if (channel->getAudioChannelCount() > 0)
		audio_map[channel->getChannelID()].apid = channel->getAudioPid();
	audio_map[channel->getChannelID()].mode = audio_mode;
	audio_map[channel->getChannelID()].volume = current_volume;
	audio_map[channel->getChannelID()].subpid = dvbsub_getpid();
	tuxtx_subtitle_running(&audio_map[channel->getChannelID()].ttxpid, &audio_map[channel->getChannelID()].ttxpage, NULL);
}

void CZapit::RestoreChannelPids(CZapitChannel * channel)
{
	audio_map_set_t * pidmap = GetSavedPids(channel->getChannelID());
	if(pidmap) {
		printf("[zapit] channel found, audio pid %x, subtitle pid %x mode %d volume %d\n",
				pidmap->apid, pidmap->subpid, pidmap->mode, pidmap->volume);

		if(channel->getAudioChannelCount() > 1) {
			for (int i = 0; i < channel->getAudioChannelCount(); i++) {
				if (channel->getAudioChannel(i)->pid == pidmap->apid ) {
					DBG("***** Setting audio!\n");
					channel->setAudioChannel(i);
				}
			}
		}
		audio_mode = pidmap->mode;

		dvbsub_setpid(pidmap->subpid);

		std::string tmplang;
		for (int i = 0 ; i < (int)channel->getSubtitleCount() ; ++i) {
			CZapitAbsSub* s = channel->getChannelSub(i);
			if(s->pId == pidmap->ttxpid) {
				tmplang = s->ISO639_language_code;
				break;
			}
		}
		if(tmplang.empty())
			tuxtx_set_pid(pidmap->ttxpid, pidmap->ttxpage, (char *) channel->getTeletextLang());
		else
			tuxtx_set_pid(pidmap->ttxpid, pidmap->ttxpage, (char *) tmplang.c_str());
	} else {
		audio_mode = def_audio_mode;
		tuxtx_set_pid(0, 0, (char *) channel->getTeletextLang());
	}
	/* restore saved stereo / left / right channel mode */
	audioDecoder->setChannel(audio_mode);
}

audio_map_set_t * CZapit::GetSavedPids(const t_channel_id channel_id)
{
	audio_map_iterator_t audio_map_it = audio_map.find(channel_id);
	if(audio_map_it != audio_map.end())
		return &audio_map_it->second;

	return NULL;
}

bool CZapit::TuneChannel(CFrontend * frontend, CZapitChannel * channel, bool &transponder_change, bool send_event)
{
	if(channel == NULL || frontend == NULL)
		return false;

	/* Whether the box behind a network tuner is there is asked now: the
	   answer is in before the wait for a lock, or for the tables where
	   nothing has to be tuned, ends in vain. */
	frontend->askReachable();
	transponder_change = frontend->setInput(channel, current_is_nvod);
	if(transponder_change && !current_is_nvod) {
		int waitForMotor = frontend->driveToSatellitePosition(channel->getSatellitePosition());
		if(waitForMotor > 0) {
			printf("[zapit] waiting %d seconds for motor to turn satellite dish.\n", waitForMotor);
			if (send_event)
				SendEvent(CZapitClient::EVT_ZAP_MOTOR, &waitForMotor, sizeof(waitForMotor));
			for(int i = 0; i < waitForMotor; i++) {
				sleep(1);
				if(abort_zapit || stopping) {
					abort_zapit = 0;
					return false;
				}
			}
		}
	}

	/* if channel's transponder does not match frontend's tuned transponder ... */
	if (transponder_change /* || current_is_nvod*/) {
		if (frontend->tuneChannel(channel, current_is_nvod) == false) {
			return false;
		}
	}
	return true;
}

bool CZapit::ParsePatPmt(CZapitChannel * channel, const std::atomic<bool> *stop)
{
	if(channel == NULL)
		return false;

	CPat pat(channel->getRecordDemux());
	CPmt pmt(channel->getRecordDemux());
	DBG("looking up pids for channel_id " PRINTF_CHANNEL_ID_TYPE "\n", channel->getChannelID());

	if(!pat.Parse(channel)) {
		printf("[zapit] pat parsing failed\n");
		return false;
	}
	if (stop && *stop)
		return false;
	if (!pmt.Parse(channel)) {
		printf("[zapit] pmt parsing failed\n");
		return false;
	}
	return true;
}

/* Have the next TuneChannel() tune the frontend again. Not where a running
 * recording or a stream holds it and it has its signal: that one is on this
 * transponder already, and tuning it again would cut a gap into it. Without a
 * signal nothing is read that a tune could cut, and one may bring it back. */
static void tuneAgain(CFrontend * frontend)
{
	if (!frontend->Locked() || !frontend->getStatus())
		frontend->tuned = false;
}

bool CZapit::ZapIt(const t_channel_id channel_id, bool forupdate, bool startplayback, fenetwork::Among among, bool show)
{
	bool transponder_change = false;
	bool failed = false;
	CZapitChannel* newchannel;

	abort_zapit = 0;
	test_fe = NULL;
	noteNetworkFailure(channel_id, NetworkFailure::None, NULL);
	if((newchannel = CServiceManager::getInstance()->FindChannel(channel_id, &current_is_nvod)) == NULL) {
		INFO("channel_id " PRINTF_CHANNEL_ID_TYPE " not found", channel_id);
		return false;
	}

	INFO("[zapit] zap to %s (%" PRIx64 " tp %" PRIx64 ")", newchannel->getName().c_str(), newchannel->getChannelID(), newchannel->getTransponderId());
	if (!firstzap && current_channel)
		SaveChannelPids(current_channel);

	/* firstzap right now does nothing but control saving the audio channel */
	firstzap = false;

	if (IS_WEBCHAN(newchannel->getChannelID()) && !newchannel->getUrl().empty()) {
		dvbsub_stop();
		picture_fe = NULL;

		if (current_channel && current_channel->getChannelID() == newchannel->getChannelID() && !newchannel->getScriptName().empty()){
			INFO("[zapit] stop rezap to channel %s id %" PRIx64 ")", newchannel->getName().c_str(), newchannel->getChannelID());
			SetCurrentChannelID(newchannel->getChannelID());
			if (show)
				LetGoPicture();
			SendEvent(CZapitClient::EVT_WEBTV_ZAP_COMPLETE, &live_channel_id, sizeof(t_channel_id));
			return true;
		}

		if (!IS_WEBCHAN(live_channel_id))
			CCamManager::getInstance()->Stop(live_channel_id, CCamManager::PLAY);

		SetCurrentChannelID(newchannel->getChannelID());
		lock_channel_id = live_channel_id;
		if (show)
			LetGoPicture();

		current_channel = newchannel;
		if (newchannel->getServiceType() == ST_DIGITAL_RADIO_SOUND_SERVICE)
			lastChannelRadio = channel_id;
		else
			lastChannelTV = channel_id;
		SendEvent(CZapitClient::EVT_WEBTV_ZAP_COMPLETE, &live_channel_id, sizeof(t_channel_id));
		return true;
	}

	CFrontend * left_out = NULL;
	CFrontend * fe = TunerForZap(newchannel, forupdate, among, left_out);
	if(fe == NULL) {
		// Its box may be back since it was asked last.
		if (left_out)
			left_out->askReachable();
		noteNetworkFailure(channel_id, NetworkFailure::Unreachable, left_out);
		zap_refused = true;
		ERROR("Cannot get frontend\n");
		return false;
	}
	sig_delay = 2;
	pmt_stop_update_filter(&pmt_update_fd);

	/* stop playback on the old frontend... */
	StopPlayBack(!forupdate);

	/* then select the new one... */
	picture_in = false;
	live_fe = fe;
	CFEManager::getInstance()->setLiveFE(live_fe);
	picture_fe = live_fe;

	/* Under the channel lock, so that a reload, which destroys every channel
	   in the map under it, cannot free this one in the middle of the reset,
	   the REST layer's read of a channel's tracks (coreapi's channelStreams,
	   on the web server's threads) never walks the ones being deleted, and a
	   copy taken through CopyChannel, which nothing in this tree takes at
	   present, never sees the pids and flags half cleared. The audio tracks
	   and the subtitle list it deletes are walked without the lock by the
	   stream server, the recorder, the front display, nhttpd's own pages and
	   the GUI. */
	if(!forupdate && current_channel) {
		CServiceManager::ChannelGuard guard;
		current_channel->resetPids();
	}

	current_channel = newchannel;

	SetCurrentChannelID(current_channel->getChannelID());
	lock_channel_id = live_channel_id;
	if (show)
		LetGoPicture();
	last_channel_id = live_channel_id;
	SaveSettings(false);
	srand(time(NULL));

	/* retry tuning, at least twice when using unicable, TODO: EN50494 sect.8 specifies 4 retries... */
	int retry = std::max(config.feRetries, (live_fe->getDiseqcType() == DISEQC_UNICABLE) * 2);
 again:
	if(!TuneChannel(live_fe, newchannel, transponder_change)) {
		if (!fenetwork::retryTune(live_fe->isNetwork(), live_fe->tuned, retry)) {
			picture_fe = NULL;
			noteNetworkFailure(channel_id, NetworkFailure::NoSignal, live_fe);
			t_channel_id chid = 0;
			SendEvent(CZapitClient::EVT_TUNE_COMPLETE, &chid, sizeof(t_channel_id));
			return false;
		}
		int rand_us = (rand() * 1000000LL / RAND_MAX); /* max. 1 second delay */
		printf("[zapit] %s:1 SCR retry tuning %d after %dms\n", __func__, retry, rand_us / 1000);
		/* EN50494 sect.8 specifies an elaborated way of calculating the delay, but I'm
		 * pretty sure rand() is not much worse :-) */
		usleep(rand_us);
		tuneAgain(live_fe);
		retry--;
		goto again;
	}
	SendEvent(CZapitClient::EVT_TUNE_COMPLETE, &live_channel_id, sizeof(t_channel_id));

#if ENABLE_PIP
	if (transponder_change && (live_fe == pip_fe[0]))
		StopPip();
#endif

#ifdef BOXMODEL_CST_HD2
	if (CCamManager::getInstance()->GetCITuner() < 0)
		cCA::GetInstance()->SetTS((CA_DVBCI_TS_INPUT)live_fe->getNumber());
#endif

	if (current_channel->getServiceType() == ST_NVOD_REFERENCE_SERVICE) {
		current_is_nvod = true;
		return true;
	}

	failed = !ParsePatPmt(current_channel);

	if (failed && fenetwork::retryTune(live_fe->isNetwork(), live_fe->tuned, retry)) {
		int rand_us = (rand() * 1000000LL / RAND_MAX);
		printf("[zapit] %s:2 SCR retry tuning %d after %dms\n", __func__, retry, rand_us / 1000);
		usleep(rand_us);
		tuneAgain(live_fe);
		retry--;
		goto again;
	}

	if ((!failed) && (current_channel->getAudioPid() == 0) && (current_channel->getVideoPid() == 0)) {
		printf("[zapit] neither audio nor video pid found\n");
		failed = true;
	}

	/* start sdt scan even if the service was not found in pat or pmt
	 * if the frontend did not tune, we don't get here, so this is fine */
	if (transponder_change)
		SdtMonitor.Wakeup();

	if (failed) {
		picture_fe = NULL;
		/* On the transponder of the zap before it was not tuned again, and
		   the signal may be gone since. */
		noteNetworkFailure(channel_id, live_fe->getStatus() ? NetworkFailure::NoChannel : NetworkFailure::NoSignal, live_fe);
		return false;
	}
	picture_in = true;

	//current_channel->getCaPmt()->ca_pmt_list_management = transponder_change ? 0x03 : 0x04;

	RestoreChannelPids(current_channel);

	if (startplayback /* && !we_playing*/)
		StartPlayBack(current_channel);

	//printf("[zapit] sending capmt....\n");

	SendPMT(forupdate);
	//play:
	int caid = 1;
	SendEvent(CZapitClient::EVT_ZAP_CA_ID, &caid, sizeof(int));

	if (update_pmt)
		pmt_set_update_filter(current_channel, &pmt_update_fd);

#if ENABLE_AITSCAN
	ait->setDemux(current_channel->getRecordDemux());
	ait->Parse(current_channel);
#endif

	return true;
}

#if ENABLE_PIP
#if HAVE_CST_HARDWARE
bool CZapit::OpenPip(int, int)
{
	// unused dummy for CST hardware
	return true;
}
#else
bool CZapit::OpenPip(int pip, int dnum)
{
	if (!g_info.hw_caps->can_pip)
		return false;

	if (dnum == -1)
		dnum = pip + 1;

	if (!pipVideoDecoder[pip])
	{
		pipVideoDecoder[pip] = new cVideo(0, NULL, NULL, dnum);
		pipVideoDecoder[pip]->ShowPig(0);
	}
	if (!pipVideoDemux[pip])
	{
		pipVideoDemux[pip] = new cDemux(dnum);
		pipVideoDemux[pip]->Open(DMX_VIDEO_CHANNEL);
	}
	if (!pipAudioDecoder[pip])
	{
		pipAudioDecoder[pip] = new cAudio(0, NULL, NULL, dnum);
	}
	if (!pipAudioDemux[pip])
	{
		pipAudioDemux[pip] = new cDemux(dnum);
		pipAudioDemux[pip]->Open(DMX_AUDIO_CHANNEL);
	}
	return true;
}
#endif

bool CZapit::StopPip(int pip)
{
	if (!g_info.hw_caps->can_pip)
		return false;

#if HAVE_CST_HARDWARE
	if (pip_channel_id[pip]) {
		INFO("[pip %d] stop %llx", pip, pip_channel_id[pip]);
		CCamManager::getInstance()->Stop(pip_channel_id[pip], CCamManager::PIP);
		pipVideoDemux[pip]->Stop();
		pipVideoDecoder[pip]->Stop();
		CFEManager::getInstance()->Lock();
		pip_fe[pip] = NULL;
		pip_channel_id[pip] = 0;
		CFEManager::getInstance()->Unlock();
		return true;
	}
	return false;
#else
	if (CNeutrinoApp::getInstance()->avinput_pip) {
		CNeutrinoApp::getInstance()->StopAVInputPiP();
	}

	if (pip_channel_id[pip]) {
		INFO("[pip %d] stop %llx", pip, pip_channel_id[pip]);
		CCamManager::getInstance()->Stop(pip_channel_id[pip], CCamManager::PIP);
	}

	if (pipVideoDemux[pip])
	{
		pipVideoDemux[pip]->Stop();
		delete pipVideoDemux[pip];
		pipVideoDemux[pip] = NULL;
	}
	if (pipVideoDecoder[pip])
	{
		pipVideoDecoder[pip]->ShowPig(0);
		pipVideoDecoder[pip]->Stop();
		pipVideoDecoder[pip]->closeDevice();
		delete pipVideoDecoder[pip];
		pipVideoDecoder[pip] = NULL;
	}
	if (pipAudioDemux[pip])
	{
		pipAudioDemux[pip]->Stop();
		delete pipAudioDemux[pip];
		pipAudioDemux[pip] = NULL;
	}
	if (pipAudioDecoder[pip])
	{
		pipAudioDecoder[pip]->Stop();
		pipAudioDecoder[pip]->closeDevice();
		delete pipAudioDecoder[pip];
		pipAudioDecoder[pip] = NULL;
	}
	/* The slot is said to be free only now that nothing reads its demux,
	   and under the lock a stream admission reads it in: one that sees
	   it free never binds under a PiP still running. The GUI calls this
	   as well as zapit's thread. */
	CFEManager::getInstance()->Lock();
	pip_fe[pip] = NULL;
	pip_channel_id[pip] = 0;
	CFEManager::getInstance()->Unlock();
	return true;
#endif
}

bool CZapit::StartPip(const t_channel_id channel_id, int pip)
{
	if (!g_info.hw_caps->can_pip)
		return false;

	struct Starting
	{
		std::atomic<int> &n;
		explicit Starting(std::atomic<int> &_n) : n(_n) { ++n; }
		~Starting() { --n; }
	} starting(pip_starts);

#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	if (CNeutrinoApp::getInstance()->avinput_pip) {
		StopPip(0);
	}
#endif

	CZapitChannel* newchannel;
	bool transponder_change;
	/* do lock if live is running, or in record mode -
	   this is for the case temporary timeshift is running, it do not lock its frontend */
	bool need_lock = !playbackStopForced || (currentMode & RECORD_MODE);

	if((newchannel = CServiceManager::getInstance()->FindChannel(channel_id)) == NULL) {
		INFO("channel_id " PRINTF_CHANNEL_ID_TYPE " not found", channel_id);
		return false;
	}
	INFO("[pip %d] zap to %s (%llx tp %llx)", pip, newchannel->getName().c_str(), newchannel->getChannelID(), newchannel->getTransponderId());

	CFrontend * frontend = TunerForPip(newchannel, need_lock);
	if(frontend == NULL) {
		ERROR("Cannot get frontend\n");
		return false;
	}

	StopPip(pip);

	/* The tuner may be taken from the live channel here: the id tells the unlock
	   to zap again. A web channel has no tuner that could be taken. */
	if (!need_lock && !IS_WEBCHAN(live_channel_id) && !SAME_TRANSPONDER(newchannel->getChannelID(), live_channel_id))
		SetCurrentChannelID(newchannel->getChannelID());

	if(!TuneChannel(frontend, newchannel, transponder_change))
		return false;

	/* a radio channel has no picture for PiP */
	if(!ParsePatPmt(newchannel) || !newchannel->getVideoPid())
		return false;

	CFEManager::getInstance()->Lock();
	pip_fe[pip] = frontend;
	CFEManager::getInstance()->Unlock();

#if HAVE_CST_HARDWARE
	INFO("[pip] vpid %X apid %X pcr %X", newchannel->getVideoPid(), newchannel->getAudioPid(), newchannel->getPcrPid());
	/* FIXME until proper demux management */
	int dnum = newchannel->getPipDemux();
	if (pipVideoDemux[0] && (pipVideoDemux[0]->getUnit() != dnum)) {
		pipVideoDecoder[0]->SetDemux(NULL);
		delete pipVideoDemux[0];
		pipVideoDemux[0] = NULL;
	}
	if (!pipVideoDemux[0]) {
		pipVideoDemux[0] = new cDemux(dnum);
		pipVideoDemux[0]->Open(DMX_PIP_CHANNEL);
		pipVideoDecoder[0]->SetDemux(pipVideoDemux[0]);
	}
	if (CFEManager::getInstance()->getFrontendCount() > 1)
		cDemux::SetSource(dnum, pip_fe[pip]->getNumber());

	pipVideoDecoder[pip]->SetStreamType((VIDEO_FORMAT) newchannel->type);
	pipVideoDemux[pip]->pesFilter(newchannel->getVideoPid());

	CNeutrinoApp::getInstance()->placePip(CNeutrinoApp::getInstance()->getMode(), pip);
	pipVideoDecoder[pip]->Start(0, newchannel->getPcrPid(), newchannel->getVideoPid());
	pipVideoDemux[pip]->Start();
	pip_channel_id[pip] = channel_id;
#else
#ifdef DYNAMIC_DEMUX
	int dnum = CFEManager::getInstance()->getDemux(newchannel->getTransponderId(), pip_fe[pip]->getNumber());
	INFO("[pip %d] dyn demux: %d", pip, dnum);
#else
	/* FIXME until proper demux management */
	int dnum = pip + 1;
	INFO("[pip %d] demux: %d", pip, dnum);
#endif

	INFO("[pip %d] vpid %X apid %X pcr %X", pip, newchannel->getVideoPid(), newchannel->getAudioPid(), newchannel->getPcrPid());
	OpenPip(pip, dnum);

	pipVideoDemux[pip]->SetSource(dnum, pip_fe[pip]->getNumber());
	newchannel->setPipDemux(dnum);
	newchannel->setRecordDemux(pip_fe[pip]->getNumber());

	pipVideoDecoder[pip]->SetStreamType((VIDEO_FORMAT) newchannel->type);
	pipVideoDemux[pip]->pesFilter(newchannel->getVideoPid());
	pipVideoDemux[pip]->Start();
	pipVideoDecoder[pip]->Start(0, newchannel->getPcrPid(), newchannel->getVideoPid());
	pip_channel_id[pip] = newchannel->getChannelID();

	CNeutrinoApp::getInstance()->placePip(CNeutrinoApp::getInstance()->getMode(), pip);
	pipVideoDecoder[pip]->ShowPig(1);

	if (newchannel->getAudioChannel())
		pipAudioDecoder[pip]->SetStreamType(newchannel->getAudioChannel()->audioChannelType);
	pipAudioDemux[pip]->pesFilter(newchannel->getAudioPid());

	pipVideoDecoder[pip]->SetSyncMode((AVSYNC_TYPE) g_settings.avsync);
	pipAudioDecoder[pip]->SetSyncMode((AVSYNC_TYPE) g_settings.avsync);
#endif

	CCamManager::getInstance()->Start(newchannel->getChannelID(), CCamManager::PIP);
	return true;
}
#endif

bool CZapit::ZapForRecord(const t_channel_id channel_id, fenetwork::Among among)
{
	CZapitChannel* newchannel;
	bool transponder_change;

	if((newchannel = CServiceManager::getInstance()->FindChannel(channel_id)) == NULL) {
		INFO("channel_id " PRINTF_CHANNEL_ID_TYPE " not found", channel_id);
		return false;
	}
	INFO("%s: %s (%" PRIx64 ")", __FUNCTION__, newchannel->getName().c_str(), channel_id);

	CFrontend * frontend = CFEManager::getInstance()->allocateFE(newchannel, false, among);
	if(frontend == NULL) {
		ERROR("Cannot get frontend\n");
		return false;
	}
	/* Retry on the tuner the recording gets, at least twice when that one
	 * is on unicable. The live tuner is another one as soon as a second
	 * recording runs: marking that one untuned took the transponder away
	 * from the recording on it, and left this one tuned, so the retry tuned
	 * nothing. */
	int retry = std::max(config.feRetries, (frontend->getDiseqcType() == DISEQC_UNICABLE) * 2);
 again:
	if(!TuneChannel(frontend, newchannel, transponder_change))
	{
		if (!fenetwork::retryTune(frontend->isNetwork(), frontend->tuned, retry))
			return false;
		printf("[zapit] %s:1 unicable retry tuning %d\n", __func__, retry);
		tuneAgain(frontend);
		retry--;
		goto again;
	}

#if ENABLE_PIP
	if (transponder_change && (frontend == pip_fe[0]))
		StopPip();
#endif
	if(!ParsePatPmt(newchannel))
	{
		if (!fenetwork::retryTune(frontend->isNetwork(), frontend->tuned, retry))
			return false;
		printf("[zapit] %s:2 unicable retry tuning %d\n", __func__, retry);
		tuneAgain(frontend);
		retry--;
		goto again;
	}

	return true;
}

/* On these boxes a stream locks its frontend, so a recording sees it as busy
   and does not retune it; elsewhere the stream's hold is the register's
   alone. */
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
static const bool kHoldLocksFrontend = true;
#else
static const bool kHoldLocksFrontend = false;
#endif

/* What the register calls for a hold that ended. */
static void releaseStreamFrontend(void *fe)
{
	if (kHoldLocksFrontend && fe)
		CFEManager::getInstance()->unlockFrontend(static_cast<CFrontend *>(fe));
}

static void collectStreamHolds()
{
	streamhold::collect(streamhold::nowMs(), &releaseStreamFrontend);
}

/* The frontend of every stream hold in the register, once per hold.
   lends_only: of those that lend it to another box. For any thread. */
static void streamHoldFrontends(std::vector<CFrontend *> &out, bool lends_only = false)
{
	void *fes[16];
	const size_t n = streamhold::held(fes, sizeof(fes) / sizeof(fes[0]), lends_only);
	for (size_t i = 0; i < n; ++i)
		if (fes[i])
			out.push_back(static_cast<CFrontend *>(fes[i]));
}

/* Whether a CI module is in a slot and ready: without one nothing reaches a
   module, and no service holds one. */
static bool ciModuleReady()
{
	cCA *slots = cCA::GetInstance();
	if (slots == NULL)
		return false;
	for (unsigned int i = 0; i < slots->GetNumberCISlots(); i++)
		if (slots->ModulePresent(CA_SLOT_TYPE_CI, i))
			return true;
	return false;
}

/* Whether the CA manager has the CI module descramble a channel's service
   from frontend source, as CCamManager::SetMode decides for one it serves: a
   module is ready, the channel is scrambled, with the channel filter on it is
   marked for the module, and with the module bound to a tuner it comes from
   that one. source -1: not known yet, counted as that tuner. A channel
   scrambled or not is known from the scan before it is tuned, and from its
   PMT after. */
static bool ciDescrambles(const CZapitChannel *c, int source, bool module)
{
	if (!module || c == NULL || !c->scrambled)
		return false;
	CCamManager *cam = CCamManager::getInstance();
	if (cam->getChannelFilter() && !c->bUseCI)
		return false;
	const int tuner = cam->GetCITuner();
	return tuner < 0 || source < 0 || source == tuner;
}

void CZapit::StreamFacts(streamadmission::Facts &f)
{
#if ENABLE_QUADPIP
	f.variant = streamadmission::QuadPip;
#elif defined(DYNAMIC_DEMUX)
	f.variant = streamadmission::DynamicDemux;
#elif HAVE_CST_HARDWARE
	f.variant = streamadmission::Cst;
#else
	f.variant = streamadmission::Plain;
#endif
	f.standby = standby;
	f.box_standby = box_standby;
	f.live_channel = live_channel_id;
	f.live_dvb = live_channel_id != 0 && !IS_WEBCHAN(live_channel_id);
	f.live_tuned = live_fe != NULL && live_fe->tuned;
	f.live_fe = live_fe ? live_fe->getNumber() : -1;
	f.live_tp = live_fe ? live_fe->getTsidOnid() : 0;
	f.no_same_fe = config.noSameFE;
	f.scanning = current_channel == NULL || CServiceScan::getInstance()->Scanning();
	const bool scan_runs = CServiceScan::getInstance()->Active();
	if (test_fe || scan_runs) {
		for (size_t i = 0; i < scan_fes.size(); ++i)
			f.scanned.push_back(scan_fes[i]->getNumber());
	}
	/* A fast scan begins on the GUI's thread, and zapit takes nothing for it
	   beforehand: what is live for the frontend manager counts as well. */
	if (scan_runs) {
		const std::vector<CFrontend *> now = CFEManager::getInstance()->scanTakes(CFEManager::getInstance()->getLiveFE());
		for (size_t i = 0; i < now.size(); ++i)
			f.scanned.push_back(now[i]->getNumber());
	}
	const bool module = ciModuleReady();
	f.live_ci = current_channel != NULL && current_channel->getChannelID() == live_channel_id &&
		    ciDescrambles(current_channel, live_fe ? live_fe->getNumber() : -1, module);
	f.ci_mode = CCamManager::getInstance()->GetCIMode();
	f.ci_tuner = CCamManager::getInstance()->GetCITuner();
	/* What the module descrambles, off the CA manager's list, and what a
	   stream's hold promises it before the stream has asked the CA manager
	   (streamhold::ciServices): an admission made earlier on this thread
	   counts from the moment it was granted. The CA manager's lock is taken
	   inside the frontend manager's, and it takes neither that one nor any
	   of zapit's inside its own. The channels are read on zapit's thread,
	   the one that reloads them. */
	std::vector<CCamManager::Served> served;
	CCamManager::getInstance()->GetServices(served);
	f.ci_count = 0;
	f.ci_more = false;
	for (size_t i = 0; i < served.size(); ++i) {
		CZapitChannel *c = CServiceManager::getInstance()->FindChannel(served[i].channel);
		if (ciDescrambles(c, served[i].source, module))
			streamadmission::addCiService(f, served[i].channel, c->getTransponderId(), false);
	}
	/* Reserved by a hold for the frontend it holds, which ciService() went
	   by; without a module nothing holds one. */
	uint64_t promised[streamadmission::kMaxCi];
	const size_t n = module ? streamhold::ciServices(promised, streamadmission::kMaxCi) : 0;
	for (size_t i = 0; i < n; ++i) {
		CZapitChannel *c = CServiceManager::getInstance()->FindChannel(promised[i]);
		streamadmission::addCiService(f, promised[i], c ? c->getTransponderId() : 0, true);
	}
	f.recording_starting = CFEManager::getInstance()->recordingStarting();
#if ENABLE_PIP
	int slots = g_info.hw_caps->pip_devs;
	if (slots > streamadmission::kMaxSlots)
		slots = streamadmission::kMaxSlots;
	f.slots = slots < 0 ? 0 : slots;
	for (int i = 0; i < f.slots; ++i) {
		f.slot[i].active = pip_fe[i] != NULL;
		f.slot[i].channel = pip_channel_id[i];
		f.slot[i].fe = pip_fe[i] ? pip_fe[i]->getNumber() : -1;
	}
#if !HAVE_CST_HARDWARE && !HAVE_GENERIC_HARDWARE
	f.avinput_pip = CNeutrinoApp::getInstance()->avinput_pip;
#endif
#endif
}

class CZapit::StreamHoldOps : public streamholdcmd::Ops
{
	public:
		/* uses_ca: the box descrambles the stream, which it does not for an
		   e2 stream with streaming_decryptmode off (commandStreamHold::no_ca).
		   needs_pids: the stream is of the channel, so the hold stands only
		   with the channel's PAT and PMT read; without, the frontend on the
		   channel's transponder is all of it (commandStreamHold::no_pids),
		   and such a stream has no service to descramble. It is a lend:
		   the transponder goes to another box as it is. */
		StreamHoldOps(CZapit &z, int fd, bool uses_ca = true, bool needs_pids = true)
			: zapit(z), connfd(fd), channel_obj(NULL), ca(uses_ca && needs_pids), pids(needs_pids),
			  lend(!needs_pids) {}

		void collect() { collectStreamHolds(); }
		bool serving() { return zapit.started && !zapit.stopping; }
		int64_t nowMs() { return CZapitMessages::streamHoldClockMs(); }

		streamholdcmd::Kind channel(uint64_t id)
		{
			channel_obj = CServiceManager::getInstance()->FindChannel(id);
			if (channel_obj == NULL)
				return streamholdcmd::NoChannel;
			if (IS_WEBCHAN(id))
				return streamholdcmd::WebChannel;
			return streamholdcmd::Broadcast;
		}

		bool roomForHold() { return streamhold::canOffer(); }

		void lockFrontends() { CFEManager::getInstance()->Lock(); }
		void unlockFrontends() { CFEManager::getInstance()->Unlock(); }

		void facts(streamadmission::Facts &f)
		{
			zapit.StreamFacts(f);
			scanned = f.scanned;
			f.channel_tp = channel_obj ? channel_obj->getTransponderId() : 0;
			f.lend = lend;
			/* The live tuner beside it: after a channel scan it can be a
			   network one that is tuned and still carries the number of a
			   transponder it no longer receives. */
			f.on_network = channel_obj != NULL &&
				       (CFEManager::getInstance()->networkReceives(channel_obj) ||
					(f.live_tuned && zapit.live_fe->isNetwork() && f.live_tp == f.channel_tp));
			// As from the tuner the module is bound to; decide() weighs it per way.
			f.channel_ci = ciService(-1) != 0;
		}

		void heldByStreams(std::vector<int> &out)
		{
			std::vector<CFrontend *> fes;
			streamHoldFrontends(fes);
			for (size_t i = 0; i < fes.size(); ++i)
				out.push_back(fes[i]->getNumber());
		}

		void *holdLive(bool lock)
		{
			CFEManager::getInstance()->holdLiveForStream(zapit.live_fe, channel_obj, lock);
			return zapit.live_fe;
		}

		void openFrontends() { CFEManager::getInstance()->Open(); }

		void *pickIdle(const std::vector<int> &held, bool bind, bool lock)
		{
			return CFEManager::getInstance()->pickIdleForStream(channel_obj, held, scanned, bind, lock,
									     zapit.config.noSameFE, lend);
		}

		int zapFrontend(std::vector<void *> &keep, bool &turns_dish)
		{
			std::vector<CFrontend *> fes;
			zapit.StreamKeep(fes);
			keep.assign(fes.begin(), fes.end());
			CFrontend *fe = CFEManager::getInstance()->zapFrontendFor(channel_obj, fes);
			turns_dish = fe != NULL && CFEManager::getInstance()->mayTurnDish(fe, channel_obj);
			return fe ? fe->getNumber() : -1;
		}

		int number(void *fe) { return static_cast<CFrontend *>(fe)->getNumber(); }

		/* As a recording tunes, with the retries a Unicable line needs, but
		   on the frontend that was chosen and without an event: the picture
		   did not change. */
		bool tune(void *p)
		{
			CFrontend *fe = static_cast<CFrontend *>(p);
#ifdef ENABLE_TESTING
			/* Widens the window between the binding and the tuning, so a
			   test on a box can start a recording or a zap in it; in
			   slices, so a stop ends it. */
			const char *delay = getenv("STREAMHOLD_TEST_TUNE_DELAY_MS");
			if (delay && *delay) {
				const int64_t total = (int64_t) strtoul(delay, NULL, 10);
				const int64_t start = nowMs();
				for (;;) {
					const int slice = waitslice::nextSliceMs(total, nowMs() - start, waitslice::kSliceMs);
					if (slice <= 0 || !serving())
						break;
					usleep((useconds_t) slice * 1000);
				}
			}
#endif
			int retry = std::max(zapit.config.feRetries, (fe->getDiseqcType() == DISEQC_UNICABLE) * 2);
			bool transponder_change;
			for (;;) {
				if (!serving())
					return false;
				/* The tables are the proof that the frontend delivers the
				   channel. A stream that needs none of them is held on
				   the frontend's own word that it locked on the channel's
				   transponder. */
				if (zapit.TuneChannel(fe, channel_obj, transponder_change, false) &&
				    (pids ? zapit.ParsePatPmt(channel_obj, &zapit.stopping) : onTransponder(fe)))
					return true;
				if (!fenetwork::retryTune(fe->isNetwork(), fe->tuned, retry))
					return false;
				printf("[zapit] %s: unicable retry tuning %d\n", __func__, retry);
				fe->tuned = false;
				retry--;
			}
		}

		/* The live frontend keeps its transponder: the channel's PAT and PMT
		   are read through the demux the hold bound, and nothing is tuned.
		   A frontend on another transponder than the channel's is not read.
		   A stream that needs no PIDs of the channel has all it needs with
		   the frontend on that transponder. */
		bool readPids(void *p)
		{
			CFrontend *fe = static_cast<CFrontend *>(p);
			if (!serving() || !onTransponder(fe))
				return false;
			return !pids || zapit.ParsePatPmt(channel_obj, &zapit.stopping);
		}

		void unlockFrontend(void *fe)
		{
			CFEManager::getInstance()->unlockFrontend(static_cast<CFrontend *>(fe));
		}

		// The stream's CI service is promised to it with the hold.
		uint32_t offer(void *fe)
		{
			return streamhold::offer(fe, streamhold::nowMs(), ciService(number(fe)), lend);
		}
		void drop(uint32_t id) { streamhold::drop(id); }

		bool answer(const streamholdcmd::Reply &r)
		{
			CZapitClient::responseStreamHold msg = streamholdcmd::toWire<CZapitClient::responseStreamHold>(r);
			return CBasicServer::send_data(connfd, &msg, sizeof(msg));
		}

	private:
		CZapit &zapit;
		int connfd;
		CZapitChannel *channel_obj;
		bool ca;
		bool pids;
		bool lend;
		// The frontends a scan or the signal test tunes, as facts() read them last.
		std::vector<int> scanned;

		bool onTransponder(CFrontend *fe)
		{
			return fe->tuned && fe->getTsidOnid() == channel_obj->getTransponderId();
		}

		/* The service the CI module would descramble for this stream from
		   frontend source (-1: not known yet), or 0. */
		uint64_t ciService(int source)
		{
			return ca && ciDescrambles(channel_obj, source, ciModuleReady()) ? channel_obj->getChannelID() : 0;
		}
};

void CZapit::StreamKeep(std::vector<CFrontend *> &keep)
{
	keep.clear();
	streamHoldFrontends(keep);
#if ENABLE_PIP
	for (int i = 0; i < streamadmission::kMaxSlots; ++i)
		if (pip_fe[i] && std::find(keep.begin(), keep.end(), pip_fe[i]) == keep.end())
			keep.push_back(pip_fe[i]);
#endif
}

/* The body is read before any lock is taken: a client that is slow to send it
   must not keep the frontends locked. */
void CZapit::HoldForStream(int connfd, bool probe)
{
	CZapitMessages::commandStreamHold msg;
	if (!CBasicServer::receive_data(connfd, &msg, sizeof(msg)))
		return;

	StreamHoldOps ops(*this, connfd, msg.no_ca == 0, msg.no_pids == 0);
	const streamholdcmd::Reply r = streamholdcmd::run(ops, msg.channel_id, msg.deadline_ms,
							  probe, kHoldLocksFrontend, msg.ask_switch != 0);
	INFO("stream %s %" PRIx64 ": verdict %d hold %u fe %d%s", probe ? "probe" : "hold",
	     msg.channel_id, r.verdict, r.hold_id, r.fenumber, r.switch_frees ? ", a switch frees one" : "");
}

/* The hold's steps, and the switch over this zapit: the PiP slots that show
   the channel stop, each by itself, and the zap is the one a channel list
   sends, with the frontends of stream holds and PiPs counted busy for its
   length, so it takes the frontend the prediction found and stops no PiP to
   find another. */
class CZapit::StreamSwitchOps : public streamholdcmd::SwitchOps
{
	public:
		StreamSwitchOps(CZapit &z, int fd) : hold(z, fd), zapit(z), connfd(fd) {}

		void collect() { hold.collect(); }
		bool serving() { return hold.serving(); }
		int64_t nowMs() { return hold.nowMs(); }
		streamholdcmd::Kind channel(uint64_t id) { return hold.channel(id); }
		bool roomForHold() { return hold.roomForHold(); }
		void lockFrontends() { hold.lockFrontends(); }
		void unlockFrontends() { hold.unlockFrontends(); }
		void facts(streamadmission::Facts &f) { hold.facts(f); }
		void heldByStreams(std::vector<int> &out) { hold.heldByStreams(out); }
		void *holdLive(bool lock) { return hold.holdLive(lock); }
		void openFrontends() { hold.openFrontends(); }
		void *pickIdle(const std::vector<int> &held, bool bind, bool lock) { return hold.pickIdle(held, bind, lock); }
		int zapFrontend(std::vector<void *> &keep, bool &turns_dish) { return hold.zapFrontend(keep, turns_dish); }
		int number(void *fe) { return hold.number(fe); }
		bool tune(void *fe) { return hold.tune(fe); }
		bool readPids(void *fe) { return hold.readPids(fe); }
		void unlockFrontend(void *fe) { hold.unlockFrontend(fe); }
		uint32_t offer(void *fe) { return hold.offer(fe); }
		void drop(uint32_t id) { hold.drop(id); }
		bool answer(const streamholdcmd::Reply &r) { return hold.answer(r); }

		void stopPipsShowing(uint64_t id)
		{
#if ENABLE_PIP
			for (int i = 0; i < streamadmission::kMaxSlots; ++i)
				if (zapit.pip_channel_id[i] == id)
					zapit.StopPip(i);
#else
			(void) id;
#endif
		}

		bool zapKept(uint64_t id, const std::vector<void *> &kept)
		{
			std::vector<CFrontend *> keep;
			for (size_t i = 0; i < kept.size(); ++i)
				keep.push_back(static_cast<CFrontend *>(kept[i]));
			CFEManager::getInstance()->keepForZap(keep);
			zapit.zap_keeps_pip = true;
			const bool zapped = (zapit.ZapTo(id, false) & CZapitClient::ZAP_OK) != 0;
			zapit.zap_keeps_pip = false;
			CFEManager::getInstance()->releaseKept(keep);
			return zapped;
		}

		bool answerSwitch(int32_t switched)
		{
			CZapitClient::responseStreamSwitch msg;
			msg.switched = switched;
			return CBasicServer::send_data(connfd, &msg, sizeof(msg));
		}

	private:
		StreamHoldOps hold;
		CZapit &zapit;
		int connfd;
};

void CZapit::SwitchForStream(int connfd)
{
	CZapitMessages::commandStreamHold msg;
	if (!CBasicServer::receive_data(connfd, &msg, sizeof(msg)))
		return;

	StreamSwitchOps ops(*this, connfd);
	const int32_t outcome = streamholdcmd::runSwitch(ops, msg.channel_id);
	INFO("stream switch %" PRIx64 ": %s", msg.channel_id,
	     outcome == 1 ? "switched" : (outcome == 2 ? "not needed" : "not switched"));
}

/* A frontend number is a bit of the answer's mask. */
static_assert(MAX_FE <= 32, "a frontend number must fit the yield's mask");

class CZapit::StreamYieldOps : public streamyield::Ops
{
	public:
		StreamYieldOps(CZapit &z, int fd, bool own) : zapit(z), connfd(fd), own_only(own) {}

		void collect() { collectStreamHolds(); }
		bool serving() { return zapit.started && !zapit.stopping; }
		int64_t nowMs() { return CZapitMessages::streamHoldClockMs(); }

		void lockFrontends() { CFEManager::getInstance()->Lock(); }
		void unlockFrontends() { CFEManager::getInstance()->Unlock(); }

		/* The facts as a stream's admission reads them, with the stream
		   holds and the PiPs' frontends beside them; the picture is kept
		   only while it runs. */
		int search(uint64_t id, std::vector<int> &end)
		{
			CZapitChannel *channel = CServiceManager::getInstance()->FindChannel(id);
			if (channel == NULL || IS_WEBCHAN(id))
				return 0;
			streamadmission::Facts f;
			zapit.StreamFacts(f);
			std::vector<CFrontend *> streams;
			streamHoldFrontends(streams);
			std::vector<CFrontend *> pips;
#if ENABLE_PIP
			for (int i = 0; i < f.slots; ++i)
				if (f.slot[i].active)
					pips.push_back(zapit.pip_fe[i]);
#endif
			CFrontend *live = streamadmission::liveRuns(f) ? zapit.live_fe : NULL;
			const fesearch::StreamsToEnd r = CFEManager::getInstance()->streamsToEndFor(channel, streams,
									live, pips, kHoldLocksFrontend, zapit.config.noSameFE, own_only);
			end = r.end;
			return r.stage;
		}

		void revoke(int fenumber)
		{
			std::vector<CFrontend *> fes;
			streamHoldFrontends(fes);
			for (size_t i = 0; i < fes.size(); ++i) {
				if (fes[i]->getNumber() == fenumber) {
					streamhold::revoke(fes[i], &releaseStreamFrontend);
					return;
				}
			}
		}

		bool answer(const streamyield::Reply &r)
		{
			CZapitClient::responseStreamYield msg;
			msg.stage = r.stage;
			msg.fe_mask = r.fe_mask;
			return CBasicServer::send_data(connfd, &msg, sizeof(msg));
		}

	private:
		CZapit &zapit;
		int connfd;
		bool own_only;
};

/* As a hold, the body is read before any lock is taken. */
void CZapit::YieldStreams(int connfd)
{
	CZapitMessages::commandStreamHold msg;
	if (!CBasicServer::receive_data(connfd, &msg, sizeof(msg)))
		return;

	StreamYieldOps ops(*this, connfd, msg.own_only != 0);
	const streamyield::Reply r = streamyield::run(ops, msg.channel_id, msg.deadline_ms, kHoldLocksFrontend);
	INFO("stream yield %" PRIx64 ": stage %d mask 0x%x", msg.channel_id, r.stage, r.fe_mask);
}

/* A zap to the live channel that found no frontend leaves the live channel
   and live_fe as they were, while a stream holds that frontend on its own
   transponder. Both are set on zapit's thread and read here without a lock:
   a reader that meets a zap in the middle sees the channel already set and
   the frontend not yet tuned to it, and takes the zap for displaced. The
   channel itself is read under the channel lock, since a reload frees the
   channels under it. */
bool CZapit::LiveDisplaced()
{
	const t_channel_id chid = live_channel_id;
	CFrontend *fe = live_fe;
	if (!chid)
		return false;
	transponder_id_t channel_tp;
	{
		CServiceManager::ChannelGuard guard;
		CZapitChannel *channel = CServiceManager::getInstance()->FindChannel(chid);
		if (!channel)
			return false;
		channel_tp = channel->getTransponderId();
	}
	return livetp::displaced(IS_WEBCHAN(chid), fe != NULL, fe && fe->tuned,
				 fe ? fe->getTsidOnid() : 0, channel_tp, current_is_nvod);
}

bool CZapit::GetEpgScanTune(t_channel_id channel_id, CFrontend * &fe, unsigned &count)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(epg_tune_mutex);
	if (!epg_tune_fe || epg_tune_channel != channel_id)
		return false;
	fe = epg_tune_fe;
	count = epg_tune_count;
	return true;
}

void CZapit::noteNetworkFailure(t_channel_id channel_id, NetworkFailure::Why why, CFrontend * fe)
{
	NetworkFailure failure;
	if (fe && fe->isNetwork()) {
		/* From a box that is gone, a tune gets no signal and a channel no
		   tables; that it does not answer is what is worth telling. The
		   same goes for a frontend that is gone from this box, which a
		   tune may be the first to meet. */
		fe->checkDevice();
		failure.why = fe->deviceGone() ? NetworkFailure::NoDevice :
			      fe->reachable() ? why : NetworkFailure::Unreachable;
		failure.box = CFEManager::getInstance()->networkLabel(fe);
	}
	if (why == NetworkFailure::None)
		zap_again.begins(channel_id);
	/* A zap that finds no tuner leaves the picture before it on, unless that
	   one came from a box that is gone as well. */
	CFrontend * shown = picture_fe;
	if (failure.noTuner() && (!shown || !shown->reachable()))
		zap_again.failed();

	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(net_failure_mutex);
	net_failure_channel = channel_id;
	net_failure = failure;
}

void CZapit::pictureLost(CFrontend * fe)
{
	picture_fe = NULL;
	/* A later zap may have failed for another reason and left the picture on.
	   That one is made again then, not the one that had brought it. */
	if (!net_failure.noTuner())
		noteNetworkFailure(net_failure_channel, NetworkFailure::NoSignal, fe);
	zap_again.lost();
}

NetworkFailure CZapit::GetNetworkFailure(t_channel_id channel_id)
{
	/* The handler of the shutdown signals waits for zapit's thread, which may
	   wait for this lock. */
	SignalHold hold;
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(net_failure_mutex);
	return channel_id == net_failure_channel ? net_failure : NetworkFailure();
}

/* Waits on where the zap would be lost: in standby, which the box leaves with a
   zap anyway, while a channel scan or the signal test has the tuners, and while
   a file is played. Any tuner the zap would find will do: the one of another
   box, or one of this box that is free by now. */
void CZapit::tellTunerBack()
{
	if (!zap_again.waits() || standby || box_standby || decoders_lent || test_fe ||
	    CServiceScan::getInstance()->Active())
		return;
	const int64_t now_ms = CZapitMessages::streamHoldClockMs();
	if (now_ms - tuner_asked_ms < 500)
		return;
	tuner_asked_ms = now_ms;

	CFEManager * fem = CFEManager::getInstance();
	bool there = false;
	fem->Lock();
	{
		/* The program may take the channel out of the list meanwhile. The
		   lock of the frontends goes first, as in CEpgScan::Next(). That of
		   the channels is not waited for: a program that is told to end
		   while it has it waits for this thread. */
		CServiceManager::ChannelGuard guard(CServiceManager::NoWait);
		CZapitChannel * channel = guard.held() ? CServiceManager::getInstance()->FindChannel(net_failure_channel) : NULL;
		CFrontend * fe = channel ? fem->zapFrontendFor(channel, std::vector<CFrontend *>(), false) : NULL;
		there = fe && fe->reachable();
	}
	fem->Unlock();
	if (!there)
		return;
	zap_again.answered();
	SendEvent(CZapitClient::EVT_TUNER_BACK);
}

bool CZapit::ZapAnew(t_channel_id channel_id)
{
	return zap_refused || GetNetworkFailure(channel_id).why != NetworkFailure::None || LiveDisplaced();
}

bool CZapit::ZapForEpg(const t_channel_id channel_id, bool instandby)
{
	CZapitChannel* newchannel;
	bool transponder_change;

	/* Taken back first: a zap that fails leaves nothing for the scan to
	   compare its read with. */
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(epg_tune_mutex);
		epg_tune_channel = 0;
		epg_tune_fe = NULL;
	}

	if((newchannel = CServiceManager::getInstance()->FindChannel(channel_id)) == NULL) {
		INFO("channel_id " PRINTF_CHANNEL_ID_TYPE " not found", channel_id);
		return false;
	}
	INFO("%s: %s (%" PRIx64 ")", __FUNCTION__, newchannel->getName().c_str(), channel_id);

	/* executed async in zapit thread, race possible with record lock/allocate */
	CFEManager::getInstance()->Lock();

	/* no need to lock fe in standby mode,
	   epg scan should care to not call this if recording running */
	if (!instandby) {
		if (!IS_WEBCHAN(live_channel_id))
			CFEManager::getInstance()->lockFrontend(live_fe);
#if ENABLE_PIP
		if (pip_fe[0] /* && pip_fe[0] != live_fe */)
			CFEManager::getInstance()->lockFrontend(pip_fe[0]);
#endif
	}
	/* The guide is read off the box's own tuners: a scan would keep the
	   tuner of another box busy for as long as it runs. */
	CFrontend * frontend = CFEManager::getInstance()->allocateFE(newchannel, false, fenetwork::OwnUnlessReceived);

	if (!instandby) {
		if (!IS_WEBCHAN(live_channel_id))
			CFEManager::getInstance()->unlockFrontend(live_fe);
#if ENABLE_PIP
		if (pip_fe[0] /* && pip_fe[0] != live_fe */)
			CFEManager::getInstance()->unlockFrontend(pip_fe[0]);
#endif
	}
	CFEManager::getInstance()->Unlock();

	if(frontend == NULL) {
		ERROR("Cannot get frontend\n");
		return false;
	}
	/* sort of hack. epg scan in standby can use any frontend,
	   and break check in record code ie */
	if (instandby) {
		OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(live_lent_mutex);
		if (live_lent)
			live_channel_id = newchannel->getChannelID();
	}

	if(!TuneChannel(frontend, newchannel, transponder_change, false))
		return false;
	/* Recorded here, on zapit's thread before the scan hears of the zap:
	   any later tune of this frontend, before sectionsd reports the read,
	   moves the count past this one. */
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(epg_tune_mutex);
		epg_tune_channel = channel_id;
		epg_tune_fe = frontend;
		epg_tune_count = frontend->getTuneCount();
	}
#if 0
	if(!ParsePatPmt(newchannel))
		return false;
#endif
	ParsePatPmt(newchannel);
	return true;
}

/* set channel/pid volume percent, using current channel_id and pid, if those params is 0 */
void CZapit::SetPidVolume(t_channel_id channel_id, int pid, int percent)
{
	if (!channel_id)
		channel_id = live_channel_id;

	if (!pid && (channel_id == live_channel_id) && current_channel)
		pid = current_channel->getAudioPid();
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(vol_map_mutex);
INFO("############################### channel %" PRIx64 " pid %x map size %d percent %d", channel_id, pid, (int)vol_map.size(), percent);
	volume_map_range_t pids = vol_map.equal_range(channel_id);
	for (volume_map_iterator_t it = pids.first; it != pids.second; ++it) {
		if (it->second.first == pid) {
			it->second.second = percent;
			return;
		}
	}
	vol_map.insert(volume_pair_t(channel_id, pid_pair_t(pid, percent)));
}

/* return channel/pid volume percent, using current channel_id and pid, if those params is 0 */
int CZapit::GetPidVolume(t_channel_id channel_id, int pid, bool ac3)
{
	int percent = -1;

	if (!channel_id)
		channel_id = live_channel_id;

	if (!pid && (channel_id == live_channel_id) && current_channel)
		pid = current_channel->getAudioPid();

	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(vol_map_mutex);
	volume_map_range_t pids = vol_map.equal_range(channel_id);
	for (volume_map_iterator_t it = pids.first; it != pids.second; ++it) {
		if (it->second.first == pid) {
			percent = it->second.second;
			break;
		}
	}
	if (percent < 0) {
		percent = ac3 ? volume_percent_ac3 : volume_percent_pcm;
		if ((channel_id == live_channel_id) && current_channel) {
			for (int i = 0; i < current_channel->getAudioChannelCount(); i++) {
				if (pid == current_channel->getAudioPid(i)) {
					percent = (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::AC3
						|| current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::EAC3) ?
						volume_percent_ac3 : volume_percent_pcm;
					break;
				}
			}
		}
	}
	DBG("channel %" PRIx64 " pid %x map size %d percent %d", channel_id, pid, (int)vol_map.size(), percent);
	return percent;
}

void CZapit::SetVolume(int vol)
{
	current_volume = vol;
	if (current_volume < 0)
		current_volume = 0;
	if (current_volume > 100)
		current_volume = 100;

	int value = (current_volume * volume_percent) / 100;
	DBG("volume %d percent %d -> %d", current_volume, volume_percent, value);
	audioDecoder->setVolume(value, value);
	//volume_left = volume_right = current_volume;
}

int CZapit::SetVolumePercent(int percent)
{
	int ret = volume_percent;

	if (volume_percent != percent) {
		volume_percent = percent;
		if (!audioDecoder->getMuteStatus())
			SetVolume(current_volume);
	}
	return ret;
}

void CZapit::SetVolumePercent(int default_ac3, int default_pcm)
{
	volume_percent_ac3 = default_ac3;
	volume_percent_pcm = default_pcm;
}

void CZapit::SetAudioStreamType(CZapitAudioChannel::ZapitAudioChannelType audioChannelType)
{
	const char *audioStr = "UNKNOWN";

#if HAVE_CST_HARDWARE
	//TODO: align libcoolstream audioDecoder->SetStreamType()

	switch (audioChannelType) {
		case CZapitAudioChannel::AC3:
			audioStr = "AC3";
			audioDecoder->SetStreamType(AUDIO_FMT_DOLBY_DIGITAL);
			break;
		case CZapitAudioChannel::MPEG:
			audioStr = "MPEG2";
			audioDecoder->SetStreamType(AUDIO_FMT_MPEG);
			break;
		case CZapitAudioChannel::AAC:
			audioStr = "AAC";
			audioDecoder->SetStreamType(AUDIO_FMT_AAC);
			break;
		case CZapitAudioChannel::AACPLUS:
			audioStr = "AAC-HE";
			audioDecoder->SetStreamType(AUDIO_FMT_AAC_PLUS);
			break;
		case CZapitAudioChannel::DTS:
			audioStr = "DTS";
			audioDecoder->SetStreamType(AUDIO_FMT_DTS);
			break;
		case CZapitAudioChannel::EAC3:
			audioStr = "EAC3";
			audioDecoder->SetStreamType(AUDIO_FMT_DD_PLUS);
			break;
		default:
			printf("[zapit] unknown audio channel type 0x%x\n", audioChannelType);
			break;
	}
#else
	switch (audioChannelType) {
		case CZapitAudioChannel::AC3:
			audioStr = "AC3";
			break;
		case CZapitAudioChannel::MPEG:
			audioStr = "MPEG2";
			break;
		case CZapitAudioChannel::AAC:
			audioStr = "AAC";
			break;
		case CZapitAudioChannel::AACPLUS:
			audioStr = "AAC-HE";
			break;
		case CZapitAudioChannel::DTS:
			audioStr = "DTS";
			break;
		case CZapitAudioChannel::DTSHD:
			audioStr = "DTSHD";
			break;
		case CZapitAudioChannel::EAC3:
			audioStr = "EAC3";
			break;
		case CZapitAudioChannel::LPCM:
			audioStr = "LPCM";
			break;
		default:
			printf("[zapit] unknown audio channel type 0x%x\n", audioChannelType);
			break;
	}

	audioDecoder->SetStreamType(audioChannelType);
#endif

	/* FIXME: bigger percent for AC3 only, what about AAC etc ? */
	int newpercent = GetPidVolume(0, 0, audioChannelType == CZapitAudioChannel::AC3 || audioChannelType == CZapitAudioChannel::EAC3);
	SetVolumePercent(newpercent);

	DBG("[zapit] starting %s audio\n", audioStr);
}

bool CZapit::ChangeAudioPid(uint8_t index)
{
	// not one the EPG scan has zapit on: the track was chosen for another channel
	const t_channel_id home = HomeChannelID();
	CZapitChannel *channel = home ? CServiceManager::getInstance()->FindChannel(home) : NULL;
	if (!channel)
		return false;

	current_channel = channel;

	/* Restarting the decoder while playback is stopped desynchronizes
	 * zapit state. Keep the selected audio state for the next playback
	 * start and leave stopped decoder/demux devices untouched. */
	if (!playing) {
		channel->setAudioChannel(index);
		CZapitAudioChannel *newAudioChannel = channel->getAudioChannel();
		if (newAudioChannel)
			SetAudioStreamType(newAudioChannel->audioChannelType);
		printf("[zapit] change apid to 0x%x (not playing - state-only)\n",
			channel->getAudioPid());
		return true;
	}

	/* stop demux filter */
	if (audioDemux->Stop() == false)
		return false;

	/* stop audio playback */
	if (audioDecoder->Stop() < 0)
		return false;

	/* update current channel */
	channel->setAudioChannel(index);

	/* set bypass mode */
	CZapitAudioChannel *currentAudioChannel = channel->getAudioChannel();

	if (!currentAudioChannel) {
		WARN("No current audio channel");
		return false;
	}

	printf("[zapit] change apid to 0x%x\n", channel->getAudioPid());
	SetAudioStreamType(currentAudioChannel->audioChannelType);

	/* set demux filter */
	if (audioDemux->pesFilter(channel->getAudioPid()) == false)
		return false;

	/* start demux filter */
	if (audioDemux->Start() == false)
		return false;

	/* start audio playback */
	if (audioDecoder->Start() < 0)
		return false;

	return true;
}

void CZapit::SetRadioMode(void)
{
	currentMode |= RADIO_MODE;
	currentMode &= ~TV_MODE;
}

void CZapit::SetTVMode(void)
{
	currentMode |= TV_MODE;
	currentMode &= ~RADIO_MODE;
}

int CZapit::getMode(void)
{
	if (currentMode & TV_MODE)
		return CZapitClient::MODE_TV;
	if (currentMode & RADIO_MODE)
		return CZapitClient::MODE_RADIO;
	return 0;
}

void CZapit::SetRecordMode(bool enable)
{
	unsigned int event;
	bool mode = currentMode & RECORD_MODE;

	if(mode == enable)
		return;

	if(enable) {
		currentMode |= RECORD_MODE;
		event = CZapitClient::EVT_RECORDMODE_ACTIVATED;
	} else {
		currentMode &= ~RECORD_MODE;
		event = CZapitClient::EVT_RECORDMODE_DEACTIVATED;
	}
	SendEvent(event);
}

/* Handed to the full reload below, which calls it under the channel lock
   before it destroys a channel: the bouquets and every list of the
   application borrow pointers into the channel map. */
static void forgetBorrowedChannels()
{
	if (g_bouquetManager)
		g_bouquetManager->forgetChannelsLocked();
	CNeutrinoApp::getInstance()->invalidateChannelLists(true);
}

bool CZapit::PrepareChannels()
{
	current_channel = 0;

	CBouquetManager::Rebuild rebuild(g_bouquetManager);
	if (!CServiceManager::getInstance()->LoadServices(false, &forgetBorrowedChannels))
		return false;
	INFO("LoadServices: success");

	/* LoadServices above has destroyed every CZapitChannel, and emptied the
	   lists that borrow from them before it did. The application builds its
	   lists anew in channelsInit(), which its main loop runs for a services
	   or a bouquets event; not every caller of this sends one. This empties
	   them once more, as a snapshot: it clears what they hold at this
	   moment and does not keep them empty. A channelsInit() on the main
	   loop reads under the channel lock, which LoadServices held while it
	   emptied the lists and freed the channels, so it cannot have put a
	   freed channel into them; but it may publish new lists before
	   loadBouquets() below, and their bouquets then borrow the ones
	   loadBouquets() frees. */
	CNeutrinoApp::getInstance()->invalidateChannelLists();

	g_bouquetManager->loadBouquets();
	rebuild.end();
	/* save if services changed (update from sdt, etc) */
	CServiceManager::getInstance()->SaveServices(true, true);
	return true;
}

void CZapit::PrepareScan()
{
	StopPlayBack(true);
	picture_fe = NULL;
	pmt_stop_update_filter(&pmt_update_fd);
	current_channel = 0;
}

class CZapit::StreamRecallOps : public streamrecall::Ops
{
	public:
		StreamRecallOps(CZapit &z) : zapit(z) {}

		int64_t nowMs() { return CZapitMessages::streamHoldClockMs(); }
		bool serving() { return zapit.started && !zapit.stopping; }
		size_t recall(void *fe) { return streamhold::recall(fe, &releaseStreamFrontend); }
		void pause(unsigned ms) { usleep(ms * 1000); }

	private:
		CZapit &zapit;
};

/* A scan that runs keeps what it took: a test tune beside it only adds to
   that. False: zapit stops, and nothing is to be tuned any more. */
bool CZapit::TakeForScan(const std::vector<CFrontend *> &fes)
{
	if (!CServiceScan::getInstance()->Active())
		scan_fes.clear();
	for (size_t i = 0; i < fes.size(); ++i) {
		const std::vector<CFrontend *> taken = CFEManager::getInstance()->scanTakes(fes[i]);
		for (size_t k = 0; k < taken.size(); ++k)
			if (std::find(scan_fes.begin(), scan_fes.end(), taken[k]) == scan_fes.end())
				scan_fes.push_back(taken[k]);
	}

	StreamRecallOps ops(*this);
	const std::vector<void *> all(scan_fes.begin(), scan_fes.end());
	if (!streamrecall::run(ops, all, streamrecall::kBudgetMs))
		WARN("a stream still reads a frontend that is tuned to something else now");
	return ops.serving();
}

/* Not where a hold does not lock its frontend: a zap takes that one as it is.
   Nor in a build with Quad PiP, which admits no stream. */
bool CZapit::StreamsKeepTuner()
{
#if ENABLE_QUADPIP
	return false;
#else
	return kHoldLocksFrontend;
#endif
}

// Which streams end where the viewer's picture needs their frontend.
static picturetuner::Ends viewerEnds()
{
	return CZapit::StreamsKeepTuner() ? picturetuner::endsBy(g_settings.streaming_tv_priority) : picturetuner::Nothing;
}

bool CZapit::PictureOutranksStreams()
{
	return viewerEnds() == picturetuner::Streams;
}

bool CZapit::StreamsMaySwitchPicture()
{
	return g_settings.streaming_switch_picture != 0 && !PictureOutranksStreams();
}

/* The streams that have to end before a frontend for channel is found, out of
   those that may: the lends, or all of them. streams becomes the frontends
   these have, once per hold. A frontend that something else has locked as
   well is not given up. For any thread. */
static fesearch::StreamsToEnd streamsInTheWay(CZapitChannel *channel, picturetuner::Ends ends,
					      bool no_same_fe, std::vector<CFrontend *> &streams)
{
	streamHoldFrontends(streams, ends == picturetuner::Lends);
	return CFEManager::getInstance()->streamsToEndFor(channel, streams, NULL, std::vector<CFrontend *>(),
							  kHoldLocksFrontend, no_same_fe, false);
}

class CZapit::PictureTunerOps : public picturetuner::Ops
{
	public:
		/* k: where the frontend stands that is to keep what it receives, the
		   open PiP's or the picture's; NULL for none. The GUI closes a PiP
		   on its own thread, so it is read under the frontend manager's
		   lock. */
		PictureTunerOps(CZapit &z, CZapitChannel *c, CFrontend * const *k, fenetwork::Among a, picturetuner::Ends e)
			: left_out(NULL), zapit(z), channel(c), keep(k), among(a), ends(e) {}

		CFrontend *left_out; // as CFEManager::getFrontend tells, else NULL

		void *choose() { return search(); }

		void *closePipAndChoose()
		{
			CFEManager::getInstance()->Lock();
#if ENABLE_PIP
			zapit.StopPip();
#endif
			CFrontend *fe = search();
			CFEManager::getInstance()->Unlock();
			return fe;
		}

		/* A stream that has let go keeps its frontend locked until its hold
		   is collected. */
		bool inTheWay(std::vector<void *> &fes)
		{
			collectStreamHolds();
			std::vector<CFrontend *> streams;
			const Guard guard(keep);
			const fesearch::StreamsToEnd r = streamsInTheWay(channel, ends, zapit.config.noSameFE, streams);
			const std::vector<CFrontend *> end = fesearch::withNumbers(streams, r.end);
			fes.assign(end.begin(), end.end());
			return r.stage == 1 || r.stage == 2;
		}

		bool endStreams(const std::vector<void *> &fes)
		{
			for (size_t i = 0; i < fes.size(); ++i)
				INFO("the streams on fe%d end for %s", static_cast<CFrontend *>(fes[i])->getNumber(),
				     channel->getName().c_str());
			StreamRecallOps ops(zapit);
			const bool ended = streamrecall::run(ops, fes, streamrecall::kBudgetMs);
			if (!ended)
				WARN("a stream still reads a frontend the picture needs");
			return ended;
		}

	private:
		CZapit &zapit;
		CZapitChannel *channel;
		CFrontend * const *keep;
		fenetwork::Among among;
		picturetuner::Ends ends;

		/* The frontend manager's lock, since a recording may start meanwhile,
		   and in it the frontend that stays, locked once more: neither a PiP
		   nor the picture holds a lock on its own, so it would count as
		   free. */
		class Guard
		{
			public:
				explicit Guard(CFrontend * const *keep)
				{
					CFEManager::getInstance()->Lock();
					stays = keep ? *keep : NULL;
					if (stays)
						CFEManager::getInstance()->lockFrontend(stays);
				}

				~Guard()
				{
					if (stays)
						CFEManager::getInstance()->unlockFrontend(stays);
					CFEManager::getInstance()->Unlock();
				}

			private:
				CFrontend *stays;
		};

		CFrontend *search()
		{
			const Guard guard(keep);
			return CFEManager::getInstance()->allocateFE(channel, false, among, &left_out);
		}
};

/* Streams end only for a zap of the viewer. That is none a stream makes, for
   which no PiP closes either, none after new tables of the channel shown,
   none in standby, and none that searches only part of the tuners, as the
   second try of a recording and the scan of the guide do. */
CFrontend * CZapit::TunerForZap(CZapitChannel * channel, bool forupdate, fenetwork::Among among, CFrontend * &left_out)
{
	const bool viewer = !forupdate && !zap_keeps_pip && !standby && !box_standby && among == fenetwork::AllTuners;
	const picturetuner::Ends ends = viewer ? viewerEnds() : picturetuner::Nothing;
#if ENABLE_PIP
	PictureTunerOps ops(*this, channel, &pip_fe[0], among, ends);
	const bool may_close_pip = !zap_keeps_pip;
#else
	PictureTunerOps ops(*this, channel, NULL, among, ends);
	const bool may_close_pip = false;
#endif
	void *fe = picturetuner::choose(ops, may_close_pip, ends != picturetuner::Nothing);
	left_out = ops.left_out;
	return static_cast<CFrontend *>(fe);
}

#if ENABLE_PIP
CFrontend * CZapit::TunerForPip(CZapitChannel * channel, bool keep_live)
{
	const picturetuner::Ends ends = viewerEnds();
	PictureTunerOps ops(*this, channel, keep_live ? &live_fe : NULL, fenetwork::AllTuners, ends);
	return static_cast<CFrontend *>(picturetuner::choose(ops, false, ends != picturetuner::Nothing));
}
#endif

// An open PiP does not count: a zap closes it where that helps.
bool CZapit::StreamsGiveWay(CZapitChannel * channel)
{
	const picturetuner::Ends ends = viewerEnds();
	if (ends == picturetuner::Nothing)
		return false;
	std::vector<CFrontend *> streams;
	return streamsInTheWay(channel, ends, NoSameFE(), streams).stage != 0;
}

/* The scan's thread chooses the frontend of each satellite when it gets
   there, among those taken here. One scan at a time: nothing ends for one
   that would not start. */
bool CZapit::StartScan(int scan_mode)
{
	if (CServiceScan::getInstance()->Started())
		return false;
	PrepareScan();

	std::vector<CFrontend *> fes;
	for (scan_list_iterator_t it = scanProviders.begin(); it != scanProviders.end(); ++it)
		fes.push_back(CFEManager::getInstance()->getScanFrontend(it->first));
	if (!TakeForScan(fes))
		return false;

	return CServiceScan::getInstance()->Start(CServiceScan::SCAN_PROVIDER, &scan_mode, &fes);
}

bool CZapit::StartScanTP(TP_params * TPparams)
{
	if (CServiceScan::getInstance()->Started())
		return false;
	PrepareScan();

	std::vector<CFrontend *> fes;
	if (!scanProviders.empty())
		fes.push_back(CFEManager::getInstance()->getScanFrontend(scanProviders.begin()->first));
	if (!TakeForScan(fes))
		return false;

	return CServiceScan::getInstance()->Start(CServiceScan::SCAN_TRANSPONDER, (void *) TPparams, &fes);
}

bool CZapit::StartFastScan(int scan_mode, int opid)
{
	scant.type = scan_mode;
	scant.op = (fs_operator_t) opid;

	PrepareScan();

	CServiceScan::getInstance()->Start(CServiceScan::SCAN_FAST, (void *) &scant);
	return true;
}

void CZapit::SendCmdReady(int connfd)
{
	CZapitMessages::responseCmd response;
	VALGRIND_PARANOIA(response);
	response.cmd = CZapitMessages::CMD_READY;
	CBasicServer::send_data(connfd, &response, sizeof(response));
}

/* Notes for whom the playback was stopped, and the channel it comes back
   with. That stays the one from the first stop, for a picture held back or for
   a player: PiP may have taken its tuner since and changed the live one. */
void CZapit::NoteLock(const bool sendpmt)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex);
	playbackStopForced = true;
	if (!picture_held && !decoders_lent)
		lock_channel_id = live_channel_id;
	// The lock of a channel sends no PMT.
	if (sendpmt)
		decoders_lent = true;
	else
		picture_held = true;
}

void CZapit::lockPlayBack(const bool sendpmt)
{
	/* hack. if standby true, dont blank video */
	standby = true;
	StopPlayBack(sendpmt);
	standby = false;
	NoteLock(sendpmt);
}

void CZapit::unlockPlayBack(const bool sendpmt)
{
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex);
		playbackStopForced = picture_held.load();
		decoders_lent = false;
	}
	if (lock_channel_id == live_channel_id) {
		StartPlayBack(current_channel);
		if (sendpmt)
			SendPMT();
	} else {
		live_fe->setTsidOnid(0);
		if (!ZapIt(lock_channel_id))
			SendEvent(CZapitClient::EVT_ZAP_FAILED, &lock_channel_id, sizeof(lock_channel_id));
	}
}

/* The picture held back for the PIN may be shown, or its channel is left.
   Where a player or standby has the decoders, their end starts the playback. */
void CZapit::LetGoPicture()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex);
	picture_held = false;
	if (!decoders_lent && !box_standby)
		playbackStopForced = false;
}

/* The program names the channel it shows. After a zap that found no tuner
   zapit still has the one before, whose picture stays held back. The lock
   has the right one also where PiP took its tuner and changed the live one. */
void CZapit::ShowPicture(const t_channel_id channel_id, const t_channel_id sub_channel_id)
{
	if (!picture_held || (lock_channel_id != channel_id && lock_channel_id != sub_channel_id))
		return;
	LetGoPicture();
	if (!playbackStopForced)
		unlockPlayBack();
}

OpenThreads::Mutex &CZapit::webListsMutex()
{
	static OpenThreads::Mutex m;
	return m;
}

void CZapit::Rezap(void)
{
	if (currentMode & RECORD_MODE)
		return;
	if (CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_ts)
		return;
	if(config.rezapTimeout > 0)
		sleep(config.rezapTimeout);
	if(current_channel)
		ZapIt(current_channel->getChannelID());
}

bool CZapit::ParseCommand(CBasicMessage::Header &rmsg, int connfd)
{
	DBG("cmd %d (version %d) received\n", rmsg.cmd, rmsg.version);

	if ((standby) && ((rmsg.cmd != CZapitMessages::CMD_SET_VOLUME)
		&& (rmsg.cmd != CZapitMessages::CMD_MUTE)
		&& (rmsg.cmd != CZapitMessages::CMD_REGISTEREVENTS)
		&& (rmsg.cmd != CZapitMessages::CMD_IS_TV_CHANNEL)
		&& (rmsg.cmd != CZapitMessages::CMD_SET_STANDBY))) {
		WARN("cmd %d in standby mode", rmsg.cmd);
		//return true;
	}

	switch (rmsg.cmd) {
	case CZapitMessages::CMD_SHUTDOWN:
		return false;

	case CZapitMessages::CMD_ZAPTO:
	{
		CZapitMessages::commandZapto msgZapto;
		CBasicServer::receive_data(connfd, &msgZapto, sizeof(msgZapto)); // bouquet & channel number are already starting at 0!
		ZapTo(msgZapto.bouquet, msgZapto.channel);
		break;
	}

	case CZapitMessages::CMD_ZAPTO_CHANNELNR: {
		CZapitMessages::commandZaptoChannelNr msgZaptoChannelNr;
		CBasicServer::receive_data(connfd, &msgZaptoChannelNr, sizeof(msgZaptoChannelNr)); // bouquet & channel number are already starting at 0!
		ZapTo(msgZaptoChannelNr.channel);
		break;
	}

	case CZapitMessages::CMD_ZAPTO_SERVICEID:
	case CZapitMessages::CMD_ZAPTO_SUBSERVICEID: {
		CZapitMessages::commandZaptoServiceID msgZaptoServiceID;
		CZapitMessages::responseZapComplete msgResponseZapComplete;
		VALGRIND_PARANOIA(msgResponseZapComplete);
		CBasicServer::receive_data(connfd, &msgZaptoServiceID, sizeof(msgZaptoServiceID));
		const fenetwork::Among among = msgZaptoServiceID.own_only ? fenetwork::OwnTuners : fenetwork::AllTuners;
		if(msgZaptoServiceID.record)
			msgResponseZapComplete.zapStatus = ZapForRecord(msgZaptoServiceID.channel_id, among);
#if ENABLE_PIP
		else if(msgZaptoServiceID.pip)
			msgResponseZapComplete.zapStatus = StartPip(msgZaptoServiceID.channel_id, msgZaptoServiceID.pip_dev);
#endif
		else
			msgResponseZapComplete.zapStatus = ZapTo(msgZaptoServiceID.channel_id, (rmsg.cmd == CZapitMessages::CMD_ZAPTO_SUBSERVICEID), among);

		CBasicServer::send_data(connfd, &msgResponseZapComplete, sizeof(msgResponseZapComplete));
		break;
	}

	case CZapitMessages::CMD_ZAPTO_EPG:
	{
		CZapitMessages::responseZapComplete msgResponseZapComplete;
		CZapitMessages::commandZaptoEpg msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		msgResponseZapComplete.zapStatus = 0;
		CBasicServer::send_data(connfd, &msgResponseZapComplete, sizeof(msgResponseZapComplete));
		bool ret = ZapForEpg(msg.channel_id, msg.standby);
		if (!ret)
			msg.channel_id = 0;
		SendEvent(CZapitClient::EVT_BACK_ZAP_COMPLETE, &msg.channel_id, sizeof(t_channel_id));
		break;
	}
	case CZapitMessages::CMD_STREAM_HOLD:
	case CZapitMessages::CMD_STREAM_PROBE:
		HoldForStream(connfd, rmsg.cmd == CZapitMessages::CMD_STREAM_PROBE);
		break;
	case CZapitMessages::CMD_STREAM_YIELD:
		YieldStreams(connfd);
		break;
	case CZapitMessages::CMD_STREAM_SWITCH:
		SwitchForStream(connfd);
		break;

	case CZapitMessages::CMD_ZAPTO_SERVICEID_NOWAIT:
	case CZapitMessages::CMD_ZAPTO_SUBSERVICEID_NOWAIT: {
		CZapitMessages::commandZaptoServiceID msgZaptoServiceID;
		CBasicServer::receive_data(connfd, &msgZaptoServiceID, sizeof(msgZaptoServiceID));
		ZapTo(msgZaptoServiceID.channel_id, (rmsg.cmd == CZapitMessages::CMD_ZAPTO_SUBSERVICEID_NOWAIT), fenetwork::AllTuners, msgZaptoServiceID.show);
		break;
	}

#if 0
	case CZapitMessages::CMD_GET_LAST_CHANNEL: {
		CZapitClient::responseGetLastChannel lastchannel;
		lastchannel.channel_id = (currentMode & RADIO_MODE) ? lastChannelRadio : lastChannelTV;
		lastchannel.mode = getMode();
		CBasicServer::send_data(connfd, &lastchannel, sizeof(lastchannel)); // bouquet & channel number are already starting at 0!
		ERROR("CZapitMessages::CMD_GET_LAST_CHANNEL: depreciated command\n");
		break;
	}
#endif
#if 0
	case CZapitMessages::CMD_GET_CURRENT_SATELLITE_POSITION: {
		int32_t currentSatellitePosition = current_channel ? current_channel->getSatellitePosition() : (live_fe ? live_fe->getCurrentSatellitePosition() : 0);
		CBasicServer::send_data(connfd, &currentSatellitePosition, sizeof(currentSatellitePosition));
		break;
	}
#endif
	case CZapitMessages::CMD_SET_AUDIOCHAN: {
		CZapitMessages::commandSetAudioChannel msgSetAudioChannel;
		CBasicServer::receive_data(connfd, &msgSetAudioChannel, sizeof(msgSetAudioChannel));
		ChangeAudioPid(msgSetAudioChannel.channel);
		break;
	}

	case CZapitMessages::CMD_SET_MODE: {
		CZapitMessages::commandSetMode msgSetMode;
		CBasicServer::receive_data(connfd, &msgSetMode, sizeof(msgSetMode));
		if (msgSetMode.mode == CZapitClient::MODE_TV)
			SetTVMode();
		else if (msgSetMode.mode == CZapitClient::MODE_RADIO)
			SetRadioMode();
		break;
	}

	case CZapitMessages::CMD_GET_MODE: {
		CZapitMessages::responseGetMode msgGetMode;
		VALGRIND_PARANOIA(msgGetMode);
		msgGetMode.mode = (CZapitClient::channelsMode) getMode();
		CBasicServer::send_data(connfd, &msgGetMode, sizeof(msgGetMode));
		break;
	}

	case CZapitMessages::CMD_GET_CURRENT_SERVICEID: {
		CZapitMessages::responseGetCurrentServiceID msgCurrentSID;
		VALGRIND_PARANOIA(msgCurrentSID);
		msgCurrentSID.channel_id = (current_channel != 0) ? current_channel->getChannelID() : 0;
		CBasicServer::send_data(connfd, &msgCurrentSID, sizeof(msgCurrentSID));
		break;
	}

	case CZapitMessages::CMD_GET_CURRENT_SERVICEINFO: {
		CZapitClient::CCurrentServiceInfo msgCurrentServiceInfo;
		VALGRIND_PARANOIA(msgCurrentServiceInfo);
		memset(&msgCurrentServiceInfo, 0, sizeof(CZapitClient::CCurrentServiceInfo));
		if(current_channel) {
			msgCurrentServiceInfo.onid = current_channel->getOriginalNetworkId();
			msgCurrentServiceInfo.sid = current_channel->getServiceId();
			msgCurrentServiceInfo.tsid = current_channel->getTransportStreamId();
			msgCurrentServiceInfo.vpid = current_channel->getVideoPid();
			msgCurrentServiceInfo.apid = current_channel->getAudioPid();
			msgCurrentServiceInfo.vtxtpid = current_channel->getTeletextPid();
			msgCurrentServiceInfo.pmtpid = current_channel->getPmtPid();
			//msgCurrentServiceInfo.pmt_version = (current_channel->getCaPmt() != NULL) ? current_channel->getCaPmt()->version_number : 0xff;
			msgCurrentServiceInfo.pmt_version = current_channel->getPmtVersion();
			msgCurrentServiceInfo.pcrpid = current_channel->getPcrPid();
			/* Without a live frontend there is no transponder to report,
			 * and the struct was memset above, so the transponder fields
			 * stay at zero; only the fallbacks below fill in the code rate
			 * and the polarisation. This tree does not start the daemon
			 * without a frontend, so here this only guards. */
			if (live_fe) {
				msgCurrentServiceInfo.tsfrequency = live_fe->getFrequency();
				msgCurrentServiceInfo.rate = live_fe->getRate();
				msgCurrentServiceInfo.fec = live_fe->getCFEC();
			}
			msgCurrentServiceInfo.vtype = current_channel->type;
			//msgCurrentServiceInfo.diseqc = current_channel->getDiSEqC();
		}
		if(!msgCurrentServiceInfo.fec)
			msgCurrentServiceInfo.fec = (fe_code_rate)3;
		if (live_fe && CFrontend::isSat(live_fe->getCurrentDeliverySystem()))
			msgCurrentServiceInfo.polarisation = live_fe->getPolarization();
		else
			msgCurrentServiceInfo.polarisation = 2;
		CBasicServer::send_data(connfd, &msgCurrentServiceInfo, sizeof(msgCurrentServiceInfo));
		break;
	}

	case CZapitMessages::CMD_GET_DELIVERY_SYSTEM: {
		CZapitMessages::responseDeliverySystem response;
		VALGRIND_PARANOIA(response);
		response.system = live_fe ? live_fe->getCurrentDeliverySystem() : UNKNOWN_DS;
		CBasicServer::send_data(connfd, &response, sizeof(response));
		break;
	}

	case CZapitMessages::CMD_GET_BOUQUETS: {
		CZapitMessages::commandGetBouquets msgGetBouquets;
		CBasicServer::receive_data(connfd, &msgGetBouquets, sizeof(msgGetBouquets));
		sendBouquets(connfd, msgGetBouquets.emptyBouquetsToo, msgGetBouquets.mode); // bouquet & channel number are already starting at 0!
		break;
	}

	case CZapitMessages::CMD_GET_BOUQUET_CHANNELS: {
		CZapitMessages::commandGetBouquetChannels msgGetBouquetChannels;
		CBasicServer::receive_data(connfd, &msgGetBouquetChannels, sizeof(msgGetBouquetChannels));
		sendBouquetChannels(connfd, msgGetBouquetChannels.bouquet, msgGetBouquetChannels.mode, false); // bouquet & channel number are already starting at 0!
		break;
	}
#if 0
	case CZapitMessages::CMD_GET_BOUQUET_NCHANNELS: {
		CZapitMessages::commandGetBouquetChannels msgGetBouquetChannels;
		CBasicServer::receive_data(connfd, &msgGetBouquetChannels, sizeof(msgGetBouquetChannels));
		sendBouquetChannels(connfd, msgGetBouquetChannels.bouquet, msgGetBouquetChannels.mode, true); // bouquet & channel number are already starting at 0!
		break;
	}
#endif
	case CZapitMessages::CMD_GET_CHANNELS: {
		CZapitMessages::commandGetChannels msgGetChannels;
		CBasicServer::receive_data(connfd, &msgGetChannels, sizeof(msgGetChannels));
		sendChannels(connfd, msgGetChannels.mode, msgGetChannels.order); // bouquet & channel number are already starting at 0!
		break;
	}

	case CZapitMessages::CMD_GET_CHANNEL_NAME: {
		t_channel_id requested_channel_id;
		CZapitMessages::responseGetChannelName response;
		VALGRIND_PARANOIA(response);
		CBasicServer::receive_data(connfd, &requested_channel_id, sizeof(requested_channel_id));
		response.name[0] = 0;
		CZapitChannel * channel = (requested_channel_id == 0) ? current_channel :
			CServiceManager::getInstance()->FindChannel(requested_channel_id);
		if(channel) {
			strncpy(response.name, channel->getName().c_str(), CHANNEL_NAME_SIZE-1);
			response.name[CHANNEL_NAME_SIZE-1] = 0;
		}
		CBasicServer::send_data(connfd, &response, sizeof(response));
		break;
	}
#if 0
	case CZapitMessages::CMD_IS_TV_CHANNEL: {
		t_channel_id requested_channel_id;
		CZapitMessages::responseGeneralTrueFalse response;
		CBasicServer::receive_data(connfd, &requested_channel_id, sizeof(requested_channel_id));

		/* if in doubt (i.e. unknown channel) answer yes */
		response.status = true;
		CZapitChannel * channel = CServiceManager::getInstance()->FindChannel(requested_channel_id);
		if(channel)
			/* FIXME: the following check is no even remotely accurate */
			response.status = (channel->getServiceType() != ST_DIGITAL_RADIO_SOUND_SERVICE);

		CBasicServer::send_data(connfd, &response, sizeof(response));
		break;
	}
#endif
	case CZapitMessages::CMD_BQ_RESTORE: {
		//2004.08.02 g_bouquetManager->restoreBouquets();
		if(list_changed) {
			PrepareChannels();
			list_changed = 0;
		} else {
			CBouquetManager::Rebuild rebuild(g_bouquetManager);
			g_bouquetManager->clearAll();
			g_bouquetManager->loadBouquets();
		}
		SendCmdReady(connfd);
		break;
	}

	case CZapitMessages::CMD_REINIT_CHANNELS: {
		// Houdini: save actual channel to restore it later, old version's channel was set to scans.conf initial channel
		t_channel_id cid = HomeChannelID();
		if (!cid && current_channel)
			cid = current_channel->getChannelID();
		PrepareChannels();

		current_channel = CServiceManager::getInstance()->FindChannel(cid);
		if (current_channel)
			ParsePatPmt(current_channel);//reinit pids
		else
			WARN("current channel " PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS " not found after service reinit", cid);

		SendCmdReady(connfd);
		SendEvent(CZapitClient::EVT_SERVICES_CHANGED);
		break;
	}

	case CZapitMessages::CMD_RELOAD_CURRENTSERVICES: {
#if 0
		SendCmdReady(connfd);
#endif
		DBG("[zapit] sending EVT_SERVICES_CHANGED\n");
		SendEvent(CZapitClient::EVT_SERVICES_CHANGED);
		live_fe->setTsidOnid(0);
		//ZapIt(live_channel_id, current_is_nvod);
		//SendEvent(CZapitClient::EVT_BOUQUETS_CHANGED);
		break;
	}
	case CZapitMessages::CMD_SCANSTART: {
		int scan_mode;
		CBasicServer::receive_data(connfd, &scan_mode, sizeof(scan_mode));

		// Who waits for the end of a scan that runs would take this for it.
		if (!StartScan(scan_mode) && !CServiceScan::getInstance()->Active())
			SendEvent(CZapitClient::EVT_SCAN_FAILED);
		break;
	}
	case CZapitMessages::CMD_SCANSTOP:
		CServiceScan::getInstance()->Abort();
		CServiceScan::getInstance()->Stop();
		test_fe = NULL;
		break;
#if 0
	case CZapitMessages::CMD_SETCONFIG:
		Zapit_config Cfg;
		CBasicServer::receive_data(connfd, &Cfg, sizeof(Cfg));
		SetConfig(&Cfg);
		break;
	case CZapitMessages::CMD_GETCONFIG:
		SendConfig(connfd);
		break;
#endif
	case CZapitMessages::CMD_REZAP:
#if 0
		if (currentMode & RECORD_MODE)
			break;
		if(config.rezapTimeout > 0)
			sleep(config.rezapTimeout);
		if(current_channel)
			ZapIt(current_channel->getChannelID());
#endif
		Rezap();
		break;
	case CZapitMessages::CMD_TUNE_TP: {
			CBasicServer::receive_data(connfd, &TP, sizeof(TP));
			if (!CFrontend::isSat(TP.feparams.delsys) && !CFrontend::isCable(TP.feparams.delsys) &&
			    !CFrontend::isTerr(TP.feparams.delsys)) {
				WARN("Unknown type %d", TP.feparams.delsys);
				break;
			}
			test_fe = live_fe;
			if (!TakeForScan(std::vector<CFrontend *>(1, live_fe)))
				break;
			sig_delay = 0;
			TP.feparams.inversion = INVERSION_AUTO;
			const char *name = scanProviders.empty() ? "unknown" : scanProviders.begin()->second.c_str();

			if (CFrontend::isSat(TP.feparams.delsys)) {
				//FIXME check scanProviders.size() !
				t_satellite_position satellitePosition = scanProviders.begin()->first;
				printf("[zapit] tune to sat %s freq %d rate %d fec %d pol %d\n", name, TP.feparams.frequency, TP.feparams.symbol_rate, TP.feparams.fec_inner, TP.feparams.polarization);
				live_fe->setInput(satellitePosition, TP.feparams.frequency, TP.feparams.polarization);
				if (TP.feparams.delsys == DVB_S)
						TP.feparams.rolloff = ROLLOFF_35;
				if (TP.feparams.delsys == DVB_S2)
						TP.feparams.rolloff = ROLLOFF_AUTO;
				live_fe->driveToSatellitePosition(satellitePosition);
			} else if (CFrontend::isCable(TP.feparams.delsys)) {
				printf("[zapit] tune to cable %s freq %d rate %d fec %d\n", name, TP.feparams.frequency, TP.feparams.symbol_rate, TP.feparams.fec_inner);
			} else {
				printf("[zapit] tune to terr %s freq %d bw %d fec %d\n", name, TP.feparams.frequency, TP.feparams.bandwidth, TP.feparams.modulation);
			}

			live_fe->tuneFrequency(&TP.feparams, true);
		}
		break;
        case CZapitMessages::CMD_SCAN_TP: {
                CBasicServer::receive_data(connfd, &TP, sizeof(TP));
		if (!StartScanTP(&TP) && !CServiceScan::getInstance()->Active())
			SendEvent(CZapitClient::EVT_SCAN_FAILED);
                break;
        }

	case CZapitMessages::CMD_SCANREADY: {
		CZapitMessages::responseIsScanReady msgResponseIsScanReady;
		VALGRIND_PARANOIA(msgResponseIsScanReady);
#if 0 //FIXME used only when scanning done using pzapit client, is it really needed ?
		msgResponseIsScanReady.satellite = curr_sat;
		msgResponseIsScanReady.transponder = found_transponders;
		msgResponseIsScanReady.processed_transponder = processed_transponders;
		msgResponseIsScanReady.services = found_channels;
		msgResponseIsScanReady.scanReady = !CServiceScan::getInstance()->Scanning();
#endif
		CBasicServer::send_data(connfd, &msgResponseIsScanReady, sizeof(msgResponseIsScanReady));
		break;
	}

	case CZapitMessages::CMD_SCANGETSATLIST: {
		uint32_t  satlength;
		CZapitClient::responseGetSatelliteList sat;
		VALGRIND_PARANOIA(sat);
		satlength = sizeof(sat);

		satellite_map_t satmap = CServiceManager::getInstance()->SatelliteList();
		for(sat_iterator_t sit = satmap.begin(); sit != satmap.end(); sit++) {
			strncpy(sat.satName, sit->second.name.c_str(), 49);
			sat.satName[49] = 0;
			sat.satPosition = sit->first;
			sat.motorPosition = sit->second.motor_position;
			CBasicServer::send_data(connfd, &satlength, sizeof(satlength));
			CBasicServer::send_data(connfd, (char *)&sat, satlength);
		}
		satlength = SATNAMES_END_MARKER;
		CBasicServer::send_data(connfd, &satlength, sizeof(satlength));
		break;
	}

	case CZapitMessages::CMD_SCANSETSCANSATLIST: {
		bool setfe = true;
		CZapitClient::commandSetScanSatelliteList sat;
		scanProviders.clear();
		while (CBasicServer::receive_data(connfd, &sat, sizeof(sat))) {
			printf("[zapit] adding to scan %s (position %d)\n", sat.satName, sat.position);
			scanProviders[sat.position] = sat.satName;
			if(setfe) {
				/* for test signal; without a tuner for the satellite the
				   scan still holds the one of the scan before */
				if (CServiceScan::getInstance()->SetFrontend(sat.position, true)) {
					live_fe = CServiceScan::getInstance()->GetFrontend();
					picture_fe = NULL;
				}
				setfe = false;
			}
		}
		break;
	}
#if 0
	case CZapitMessages::CMD_SCANSETSCANMOTORPOSLIST: {
		// absolute
		ERROR("CZapitMessages::CMD_SCANSETSCANMOTORPOSLIST: depreciated command\n");
		break;
	}
#endif
	case CZapitMessages::CMD_SCANSETDISEQCTYPE: {
		//FIXME diseqcType is global
#if 0
		CBasicServer::receive_data(connfd, &diseqcType, sizeof(diseqcType));
		live_fe->setDiseqcType(diseqcType);
#endif
		ERROR("CZapitMessages::CMD_SCANSETDISEQCTYPE: depreciated command\n");
		break;
	}

	case CZapitMessages::CMD_SCANSETDISEQCREPEAT: {
#if 0
		uint32_t  repeats;
		CBasicServer::receive_data(connfd, &repeats, sizeof(repeats));
		live_fe->setDiseqcRepeats(repeats);
#endif
		ERROR("CZapitMessages::CMD_SCANSETDISEQCREPEAT: depreciated command\n");
		break;
	}

	case CZapitMessages::CMD_SCANSETBOUQUETMODE:
		CBasicServer::receive_data(connfd, &bouquetMode, sizeof(bouquetMode));
		break;
#if 0
        case CZapitMessages::CMD_SCANSETTYPE:
                //CBasicServer::receive_data(connfd, &scanType, sizeof(scanType));
		ERROR("CZapitMessages::CMD_SCANSETTYPE: depreciated command\n");
                break;
#endif
	case CZapitMessages::CMD_SET_EVENT_MODE: {
		CZapitMessages::commandSetRecordMode msgSetRecordMode;
		CBasicServer::receive_data(connfd, &msgSetRecordMode, sizeof(msgSetRecordMode));
		//printf("[zapit] event mode: %d\n", msgSetRecordMode.activate);fflush(stdout);
		event_mode = msgSetRecordMode.activate;
                break;
	}
	case CZapitMessages::CMD_SET_RECORD_MODE: {
		CZapitMessages::commandSetRecordMode msgSetRecordMode;
		CBasicServer::receive_data(connfd, &msgSetRecordMode, sizeof(msgSetRecordMode));
		printf("[zapit] recording mode: %d\n", msgSetRecordMode.activate);fflush(stdout);
		SetRecordMode(msgSetRecordMode.activate);
		break;
	}

	case CZapitMessages::CMD_GET_RECORD_MODE: {
		CZapitMessages::responseGetRecordModeState msgGetRecordModeState;
		VALGRIND_PARANOIA(msgGetRecordModeState);
		msgGetRecordModeState.activated = (currentMode & RECORD_MODE);
		CBasicServer::send_data(connfd, &msgGetRecordModeState, sizeof(msgGetRecordModeState));
		break;
	}

	case CZapitMessages::CMD_SB_GET_PLAYBACK_ACTIVE: {
		/* FIXME check if needed */
		CZapitMessages::responseGetPlaybackState msgGetPlaybackState;
		VALGRIND_PARANOIA(msgGetPlaybackState);
                msgGetPlaybackState.activated = playing;
		msgGetPlaybackState.activated = videoDecoder->getPlayState();
		CBasicServer::send_data(connfd, &msgGetPlaybackState, sizeof(msgGetPlaybackState));
		break;
	}

	case CZapitMessages::CMD_BQ_ADD_BOUQUET: {
		char * name = CBasicServer::receive_string(connfd);
		g_bouquetManager->addBouquet(name, true);
		CBasicServer::delete_string(name);
		break;
	}

	case CZapitMessages::CMD_BQ_DELETE_BOUQUET: {
		CZapitMessages::commandDeleteBouquet msgDeleteBouquet;
		CBasicServer::receive_data(connfd, &msgDeleteBouquet, sizeof(msgDeleteBouquet)); // bouquet & channel number are already starting at 0!
		g_bouquetManager->deleteBouquet(msgDeleteBouquet.bouquet);
		break;
	}

	case CZapitMessages::CMD_BQ_RENAME_BOUQUET: {
		CZapitMessages::commandRenameBouquet msgRenameBouquet;
		CBasicServer::receive_data(connfd, &msgRenameBouquet, sizeof(msgRenameBouquet)); // bouquet & channel number are already starting at 0!
		char * name = CBasicServer::receive_string(connfd);
		{
			/* Under the channel lock, which threads other than this one walk
			   the bouquets under and read both names under: setName assigns
			   the two strings, and an assignment that needs a longer buffer
			   frees the old one under a reader copying it. The index check is
			   in the same hold, so a reload on another thread cannot free the
			   bouquet between the check and the write. Taken after the socket
			   is read, so a client that is slow to send holds up nobody. A
			   name the client did not send in full comes back as NULL, and
			   that is no name. */
			CServiceManager::ChannelGuard guard;
			if (name && msgRenameBouquet.bouquet < g_bouquetManager->Bouquets.size()) {
				CBouquetManager::forgetNamesLocked(BouquetList(1, g_bouquetManager->Bouquets[msgRenameBouquet.bouquet]));
				g_bouquetManager->Bouquets[msgRenameBouquet.bouquet]->setName(name);
				g_bouquetManager->Bouquets[msgRenameBouquet.bouquet]->bUser = true;
			}
		}
		CBasicServer::delete_string(name);
		break;
	}

	case CZapitMessages::CMD_BQ_EXISTS_BOUQUET: {
		CZapitMessages::responseGeneralInteger responseInteger;
		VALGRIND_PARANOIA(responseInteger);

		char * name = CBasicServer::receive_string(connfd);
		responseInteger.number = g_bouquetManager->existsBouquet(name);
		CBasicServer::delete_string(name);
		CBasicServer::send_data(connfd, &responseInteger, sizeof(responseInteger)); // bouquet & channel number are already starting at 0!
		break;
	}
#if 0
	case CZapitMessages::CMD_BQ_EXISTS_CHANNEL_IN_BOUQUET: {
		CZapitMessages::commandExistsChannelInBouquet msgExistsChInBq;
		CZapitMessages::responseGeneralTrueFalse responseBool;
		CBasicServer::receive_data(connfd, &msgExistsChInBq, sizeof(msgExistsChInBq)); // bouquet & channel number are already starting at 0!
		responseBool.status = g_bouquetManager->existsChannelInBouquet(msgExistsChInBq.bouquet, msgExistsChInBq.channel_id);
		CBasicServer::send_data(connfd, &responseBool, sizeof(responseBool));
		break;
	}
#endif
	case CZapitMessages::CMD_BQ_MOVE_BOUQUET: {
		CZapitMessages::commandMoveBouquet msgMoveBouquet;
		CBasicServer::receive_data(connfd, &msgMoveBouquet, sizeof(msgMoveBouquet)); // bouquet & channel number are already starting at 0!
		g_bouquetManager->moveBouquet(msgMoveBouquet.bouquet, msgMoveBouquet.newPos);
		break;
	}

	case CZapitMessages::CMD_BQ_ADD_CHANNEL_TO_BOUQUET: {
		CZapitMessages::commandAddChannelToBouquet msgAddChannelToBouquet;
		CBasicServer::receive_data(connfd, &msgAddChannelToBouquet, sizeof(msgAddChannelToBouquet)); // bouquet & channel number are already starting at 0!
		addChannelToBouquet(msgAddChannelToBouquet.bouquet, msgAddChannelToBouquet.channel_id);
		break;
	}

	case CZapitMessages::CMD_BQ_REMOVE_CHANNEL_FROM_BOUQUET: {
		/* removeChannelFromBouquet, still used in webif */
		CZapitMessages::commandRemoveChannelFromBouquet msgRemoveChannelFromBouquet;
		CBasicServer::receive_data(connfd, &msgRemoveChannelFromBouquet, sizeof(msgRemoveChannelFromBouquet)); // bouquet & channel number are already starting at 0!
		if (msgRemoveChannelFromBouquet.bouquet < g_bouquetManager->Bouquets.size())
			g_bouquetManager->Bouquets[msgRemoveChannelFromBouquet.bouquet]->removeService(msgRemoveChannelFromBouquet.channel_id);
#if 1 // REAL_REMOVE
		bool status = 0;
		for (unsigned int i = 0; i < g_bouquetManager->Bouquets.size(); i++) {
			status = g_bouquetManager->existsChannelInBouquet(i, msgRemoveChannelFromBouquet.channel_id);
			if(status)
				break;
		}
		if(!status) {
			CServiceManager::getInstance()->RemoveChannel(msgRemoveChannelFromBouquet.channel_id);
			current_channel = 0;
			list_changed = 1;
		}
#endif
		break;
	}
#if 0
	case CZapitMessages::CMD_BQ_MOVE_CHANNEL: {
		CZapitMessages::commandMoveChannel msgMoveChannel;
		CBasicServer::receive_data(connfd, &msgMoveChannel, sizeof(msgMoveChannel)); // bouquet & channel number are already starting at 0!
		if (msgMoveChannel.bouquet < g_bouquetManager->Bouquets.size())
			g_bouquetManager->Bouquets[msgMoveChannel.bouquet]->moveService(msgMoveChannel.oldPos, msgMoveChannel.newPos,
					(((currentMode & RADIO_MODE) && msgMoveChannel.mode == CZapitClient::MODE_CURRENT)
					 || (msgMoveChannel.mode==CZapitClient::MODE_RADIO)) ? 2 : 1);
		break;
	}
#endif
	case CZapitMessages::CMD_BQ_SET_LOCKSTATE: {
		CZapitMessages::commandBouquetState msgBouquetLockState;
		CBasicServer::receive_data(connfd, &msgBouquetLockState, sizeof(msgBouquetLockState)); // bouquet & channel number are already starting at 0!
		g_bouquetManager->setBouquetLock(msgBouquetLockState.bouquet, msgBouquetLockState.state);
		break;
	}

	case CZapitMessages::CMD_BQ_SET_HIDDENSTATE: {
		CZapitMessages::commandBouquetState msgBouquetHiddenState;
		CBasicServer::receive_data(connfd, &msgBouquetHiddenState, sizeof(msgBouquetHiddenState)); // bouquet & channel number are already starting at 0!
		// The same lock and the same hold as the rename above.
		CServiceManager::ChannelGuard guard;
		if (msgBouquetHiddenState.bouquet < g_bouquetManager->Bouquets.size())
			g_bouquetManager->Bouquets[msgBouquetHiddenState.bouquet]->bHidden = msgBouquetHiddenState.state;
		break;
	}

	case CZapitMessages::CMD_BQ_RENUM_CHANNELLIST:
		g_bouquetManager->renumServices();
		// 2004.08.02 g_bouquetManager->storeBouquets();
		break;

	case CZapitMessages::CMD_BQ_SAVE_BOUQUETS: {
		CZapitMessages::commandBoolean msgBoolean;
		CBasicServer::receive_data(connfd, &msgBoolean, sizeof(msgBoolean));

#if 0
		//if (msgBoolean.truefalse)
		if(list_changed) {
			SendEvent(CZapitClient::EVT_SERVICES_CHANGED);
		} else
			SendEvent(CZapitClient::EVT_BOUQUETS_CHANGED);
#endif
		/* Both files every time and not the first one only: the caller asked
		   for the lists it has to be saved, and stopping after a failure would
		   leave the other one older than the list it belongs to. */
		CZapitMessages::responseGeneralTrueFalse responseSaved;
		responseSaved.status = g_bouquetManager->saveBouquets();
		if (!g_bouquetManager->saveUBouquets())
			responseSaved.status = false;

		/* Answered here rather than before the writing, because a reply sent
		   first can say no more than that the command arrived, and whether it
		   arrived was never the question. Everything below stays behind the
		   reply in the order it always ran in. */
		CBasicServer::send_data(connfd, &responseSaved, sizeof(responseSaved));

		g_bouquetManager->renumServices();
		//SendEvent(CZapitClient::EVT_SERVICES_CHANGED);
		SendEvent(CZapitClient::EVT_BOUQUETS_CHANGED);
		if(list_changed) {
			CServiceManager::getInstance()->SaveServices(true);
			list_changed = 0;
		}
		break;
	}
        case CZapitMessages::CMD_SET_VIDEO_SYSTEM: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		/* the switch makes the OSD and the fonts anew: the GUI's work */
		CNeutrinoApp::postToScreens(NeutrinoMessages::EVT_SET_VIDEO_SYSTEM, (neutrino_msg_data_t) msg.val);
                break;
        }
#if 0
        case CZapitMessages::CMD_SET_NTSC: {
		videoDecoder->SetVideoSystem(8);
                break;
        }
#endif
	case CZapitMessages::CMD_SB_START_PLAYBACK:
	{
		CZapitMessages::commandBoolean msgBool;
		CBasicServer::receive_data(connfd, &msgBool, sizeof(msgBool));
		//playbackStopForced = false;
		StartPlayBack(current_channel);
		if (msgBool.truefalse)
			SendPMT();
		break;
	}

	case CZapitMessages::CMD_SB_STOP_PLAYBACK:
	{
		CZapitMessages::commandBoolean msgBool;
		CBasicServer::receive_data(connfd, &msgBool, sizeof(msgBool));
		StopPlayBack(msgBool.truefalse);
		SendCmdReady(connfd);
		break;
	}

#if ENABLE_PIP
	case CZapitMessages::CMD_STOP_PIP:
	{
		CZapitMessages::commandZaptoServiceID msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		for (int i = 0; i < g_info.hw_caps->pip_devs; i++)
		{
			if (msg.pip_dev < 0 || msg.pip_dev == i)
				StopPip(i);
		}
		SendCmdReady(connfd);
		break;
	}
#endif

	case CZapitMessages::CMD_SB_LOCK_PLAYBACK:
	{
		CZapitMessages::commandBoolean msgBool;
		CBasicServer::receive_data(connfd, &msgBool, sizeof(msgBool));
		StopPlayBack(msgBool.truefalse, false);
		NoteLock(msgBool.truefalse);
		//lockPlayBack();
		SendCmdReady(connfd);
		break;
	}
	case CZapitMessages::CMD_SB_UNLOCK_PLAYBACK:
	{
		CZapitMessages::commandBoolean msgBool;
		CBasicServer::receive_data(connfd, &msgBool, sizeof(msgBool));
		unlockPlayBack(msgBool.truefalse);
		SendCmdReady(connfd);
		break;
	}
	case CZapitMessages::CMD_SB_SHOW_PICTURE:
	{
		CZapitMessages::commandShowPicture msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		ShowPicture(msg.channel_id, msg.sub_channel_id);
		break;
	}
#if 0
	case CZapitMessages::CMD_SET_DISPLAY_FORMAT: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		videoDecoder->setCroppingMode((video_displayformat_t) msg.val);
		break;
	}
#endif
	case CZapitMessages::CMD_SET_AUDIO_MODE: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		audioDecoder->setChannel((int) msg.val);
		audio_mode = msg.val;
		break;
	}
#if 0
	case CZapitMessages::CMD_GET_AUDIO_MODE: {
		CZapitMessages::commandInt msg;
		msg.val = (int) audio_mode;
		CBasicServer::send_data(connfd, &msg, sizeof(msg));
		break;
	}
#endif

	case CZapitMessages::CMD_SET_OSD_RES: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		mosd=(int) msg.val;
		/* the switch makes the OSD and the fonts anew: the GUI's work */
		CNeutrinoApp::postToScreens(NeutrinoMessages::EVT_SET_OSD_RES, (neutrino_msg_data_t) mosd);
		break;
	}

	case CZapitMessages::CMD_GET_OSD_RES: {
		CZapitMessages::commandInt msg;
		mosd = COsdHelpers::getInstance()->getOsdResolution();
		msg.val = mosd;
		CBasicServer::send_data(connfd, &msg, sizeof(msg));
		break;
	}

	case CZapitMessages::CMD_SET_ASPECTRATIO: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		aspectratio=(int) msg.val;
		videoDecoder->setAspectRatio(aspectratio, -1);
		break;
	}

	case CZapitMessages::CMD_GET_ASPECTRATIO: {
		CZapitMessages::commandInt msg;
		VALGRIND_PARANOIA(msg);
		aspectratio=videoDecoder->getAspectRatio();
		msg.val = aspectratio;
		CBasicServer::send_data(connfd, &msg, sizeof(msg));
		break;
	}

	case CZapitMessages::CMD_SET_MODE43: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
		mode43=(int) msg.val;
		videoDecoder->setAspectRatio(-1, mode43);
		break;
	}

	case CZapitMessages::CMD_GET_MODE43: {
		CZapitMessages::commandInt msg;
		msg.val = mode43;
		CBasicServer::send_data(connfd, &msg, sizeof(msg));
		break;
	}

	case CZapitMessages::CMD_GET_VIDEO_FORMAT: {
		CZapitMessages::commandInt msg;
		msg.val = CNeutrinoApp::getInstance()->getVideoFormat();
		CBasicServer::send_data(connfd, &msg, sizeof(msg));
		break;
	}

	case CZapitMessages::CMD_GETPIDS: {
		if (current_channel) {
			CZapitClient::responseGetOtherPIDs responseGetOtherPIDs;
			VALGRIND_PARANOIA(responseGetOtherPIDs);
			responseGetOtherPIDs.vpid = current_channel->getVideoPid();
			responseGetOtherPIDs.ecmpid = 0; // TODO: remove
			responseGetOtherPIDs.vtxtpid = current_channel->getTeletextPid();
			responseGetOtherPIDs.pmtpid = current_channel->getPmtPid();
			responseGetOtherPIDs.pcrpid = current_channel->getPcrPid();
			responseGetOtherPIDs.selected_apid = current_channel->getAudioChannelIndex();
			/*responseGetOtherPIDs.privatepid = current_channel->getPrivatePid();*/
			CBasicServer::send_data(connfd, &responseGetOtherPIDs, sizeof(responseGetOtherPIDs));
			sendAPIDs(connfd);
		}
		break;
	}
#if 0
	case CZapitMessages::CMD_GET_FE_SIGNAL: {
		CZapitClient::responseFESignal response_FEsig;
		response_FEsig.sig = live_fe->getSignalStrength();
		response_FEsig.snr = live_fe->getSignalNoiseRatio();
		response_FEsig.ber = live_fe->getBitErrorRate();
		CBasicServer::send_data(connfd, &response_FEsig, sizeof(CZapitClient::responseFESignal));
		ERROR("CZapitMessages::CMD_GET_FE_SIGNAL: depreciated command\n");
		break;
	}
#endif
	case CZapitMessages::CMD_SETSUBSERVICES: {
		CZapitClient::commandAddSubServices msgAddSubService;

		t_satellite_position satellitePosition = current_channel ? current_channel->getSatellitePosition() : 0;
		while (CBasicServer::receive_data(connfd, &msgAddSubService, sizeof(msgAddSubService))) {
#if 0
			t_original_network_id original_network_id = msgAddSubService.original_network_id;
			t_service_id          service_id          = msgAddSubService.service_id;
			t_channel_id sub_channel_id =
				((uint64_t) ( satellitePosition >= 0 ? satellitePosition : (uint64_t)(0xF000+ abs(satellitePosition))) << 48) |
				(uint64_t) CREATE_CHANNEL_ID(msgAddSubService.service_id, msgAddSubService.original_network_id, msgAddSubService.transport_stream_id);
			DBG("NVOD insert %llx\n", sub_channel_id);
			nvodchannels.insert (
					std::pair <t_channel_id, CZapitChannel> (
						sub_channel_id,
						CZapitChannel (
							"NVOD",
							service_id,
							msgAddSubService.transport_stream_id,
							original_network_id,
							1,
							satellitePosition,
							0
							)
						)
					);
#endif
			CZapitChannel * channel = new CZapitChannel (
					"NVOD",
					msgAddSubService.service_id,
					msgAddSubService.transport_stream_id,
					msgAddSubService.original_network_id,
					ST_DIGITAL_TELEVISION_SERVICE,
					satellitePosition,
					0
					);

			channel->delsys = live_fe->getCurrentDeliverySystem();
			CServiceManager::getInstance()->AddNVODChannel(channel);
		}

		current_is_nvod = true;
		break;
	}

	case CZapitMessages::CMD_REGISTEREVENTS:
		eventServer->registerEvent(connfd);
		break;

	case CZapitMessages::CMD_UNREGISTEREVENTS:
		eventServer->unRegisterEvent(connfd);
		break;

	case CZapitMessages::CMD_MUTE: {
		CZapitMessages::commandBoolean msgBoolean;
		CBasicServer::receive_data(connfd, &msgBoolean, sizeof(msgBoolean));
		//printf("[zapit] mute %d\n", msgBoolean.truefalse);
		if (msgBoolean.truefalse)
			audioDecoder->mute();
		else
			audioDecoder->unmute();
		break;
	}

	case CZapitMessages::CMD_LOCKRC: {
		CZapitMessages::commandBoolean msgBoolean;
		CBasicServer::receive_data(connfd, &msgBoolean, sizeof(msgBoolean));
		extern CRCInput *g_RCInput;
		if (msgBoolean.truefalse)
			g_RCInput->stopInput(true);
		else
			g_RCInput->restartInput(true);
		break;
	}

	case CZapitMessages::CMD_SET_VOLUME: {
		CZapitMessages::commandVolume msgVolume;
		CBasicServer::receive_data(connfd, &msgVolume, sizeof(msgVolume));
#if 0
		audioDecoder->setVolume(msgVolume.left, msgVolume.right);
                volume_left = msgVolume.left;
                volume_right = msgVolume.right;
#endif
		SetVolume(msgVolume.left);
		break;
	}
        case CZapitMessages::CMD_GET_VOLUME: {
                CZapitMessages::commandVolume msgVolume;
		VALGRIND_PARANOIA(msgVolume);
#if 0
                msgVolume.left = volume_left;
                msgVolume.right = volume_right;
#endif
		msgVolume.left = msgVolume.right = current_volume;
                CBasicServer::send_data(connfd, &msgVolume, sizeof(msgVolume));
                break;
        }
	case CZapitMessages::CMD_GET_MUTE_STATUS: {
		CZapitMessages::commandBoolean msgBoolean;
		VALGRIND_PARANOIA(msgBoolean);
		msgBoolean.truefalse = audioDecoder->getMuteStatus();
		CBasicServer::send_data(connfd, &msgBoolean, sizeof(msgBoolean));
		break;
	}
	case CZapitMessages::CMD_SET_STANDBY: {
		CZapitMessages::commandBoolean msgBoolean;
		CBasicServer::receive_data(connfd, &msgBoolean, sizeof(msgBoolean));
		if (msgBoolean.truefalse) {
			// if(currentMode & RECORD_MODE) videoDecoder->freeze();
			enterStandby();
		} else
			leaveStandby();
		SendCmdReady(connfd);
		break;
	}
#if 0
	case CZapitMessages::CMD_NVOD_SUBSERVICE_NUM: {
		CZapitMessages::commandInt msg;
		CBasicServer::receive_data(connfd, &msg, sizeof(msg));
	}
#endif
	case CZapitMessages::CMD_SEND_MOTOR_COMMAND: {
		CZapitMessages::commandMotor msgMotor;
		CBasicServer::receive_data(connfd, &msgMotor, sizeof(msgMotor));
		printf("[zapit] received motor command: %x %x %x %x %x %x\n", msgMotor.cmdtype, msgMotor.address, msgMotor.cmd, msgMotor.num_parameters, msgMotor.param1, msgMotor.param2);
		if(msgMotor.cmdtype > 0x20)
		live_fe->sendMotorCommand(msgMotor.cmdtype, msgMotor.address, msgMotor.cmd, msgMotor.num_parameters, msgMotor.param1, msgMotor.param2);
		// TODO !!
		//else if(current_channel)
		//  live_fe->satFind(msgMotor.cmdtype, current_channel);
		break;
	}

	default:
		WARN("unknown command %d (version %d)", rmsg.cmd, CZapitMessages::ACTVERSION);
		break;
	}

	DBG("cmd %d processed\n", rmsg.cmd);

	return true;
}

void CZapit::addChannelToBouquet(const unsigned int bouquet, const t_channel_id channel_id)
{
	//DBG("addChannelToBouquet(%d, %d)\n", bouquet, channel_id);

	CZapitChannel* chan = CServiceManager::getInstance()->FindChannel(channel_id);

	if (chan != NULL)
		if (bouquet < g_bouquetManager->Bouquets.size())
			g_bouquetManager->Bouquets[bouquet]->addService(chan);
		else
			WARN("bouquet not found");
	else
		WARN("channel_id not found in channellist");
}

bool CZapit::send_data_count(int connfd, int data_count)
{
	CZapitMessages::responseGeneralInteger responseInteger;
	VALGRIND_PARANOIA(responseInteger);
	responseInteger.number = data_count;
	if (CBasicServer::send_data(connfd, &responseInteger, sizeof(responseInteger)) == false) {
		ERROR("could not send any return");
		return false;
	}
	return true;
}

void CZapit::sendAPIDs(int connfd)
{
	if (!send_data_count(connfd, current_channel->getAudioChannelCount()))
		return;
	for (uint32_t  i = 0; i < current_channel->getAudioChannelCount(); i++) {
		CZapitClient::responseGetAPIDs response;
		VALGRIND_PARANOIA(response);
		response.pid = current_channel->getAudioPid(i);
		strncpy(response.desc, current_channel->getAudioChannel(i)->description.c_str(), DESC_MAX_LEN-1);
		response.is_ac3 = response.is_aac = response.is_aache = response.is_eac3 = response.is_dts = response.is_dtshd = response.is_lpcm = 0;
		if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::AC3) {
			response.is_ac3 = 1;
		} else if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::AAC) {
			response.is_aac = 1;
		} else if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::AACPLUS) {
			response.is_aache = 1;
		} else if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::EAC3) {
			response.is_eac3 = 1;
		} else if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::DTS) {
			response.is_dts = 1;
		} else if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::DTSHD) {
			response.is_dtshd = 1;
		} else if (current_channel->getAudioChannel(i)->audioChannelType == CZapitAudioChannel::LPCM) {
			response.is_lpcm = 1;
		}
		response.component_tag = current_channel->getAudioChannel(i)->componentTag;

		if (CBasicServer::send_data(connfd, &response, sizeof(response)) == false) {
			ERROR("could not send any return");
			return;
		}
	}
}

void CZapit::internalSendChannels(int connfd, ZapitChannelList* channels, const unsigned int first_channel_nr, bool nonames)
{
	int data_count = channels->size();
	if (!send_data_count(connfd, data_count))
		return;

	for (uint32_t  i = 0; i < channels->size();i++) {
		if(nonames) {
			CZapitClient::responseGetBouquetNChannels response;
			VALGRIND_PARANOIA(response);
			response.nr = first_channel_nr + i;

			if (CBasicServer::send_data(connfd, &response, sizeof(response)) == false) {
				ERROR("could not send any return");
				if (CBasicServer::send_data(connfd, &response, sizeof(response)) == false) {
					ERROR("could not send any return, stop");
					return;
				}
			}
		} else {
			CZapitClient::responseGetBouquetChannels response;
			VALGRIND_PARANOIA(response);
			strncpy(response.name, ((*channels)[i]->getName()).c_str(), CHANNEL_NAME_SIZE-1);
			response.name[CHANNEL_NAME_SIZE-1] = 0;
			//printf("internalSendChannels: name %s\n", response.name);
			response.satellitePosition = (*channels)[i]->getSatellitePosition();
			response.channel_id = (*channels)[i]->getChannelID();
			response.nr = first_channel_nr + i;

			if (CBasicServer::send_data(connfd, &response, sizeof(response)) == false) {
				ERROR("could not send any return");
				DBG("current: %d name %s total %d\n", i, response.name, data_count);
				if (CBasicServer::send_data(connfd, &response, sizeof(response)) == false) {
					ERROR("could not send any return, stop");
					return;
				}
			}
		}
	}
}

void CZapit::sendBouquets(int connfd, const bool emptyBouquetsToo, CZapitClient::channelsMode mode)
{
	CZapitClient::responseGetBouquets msgBouquet;
	VALGRIND_PARANOIA(msgBouquet);
        int curMode;
        switch(mode) {
                case CZapitClient::MODE_TV:
                        curMode = TV_MODE;
                        break;
                case CZapitClient::MODE_RADIO:
                        curMode = RADIO_MODE;
                        break;
                case CZapitClient::MODE_CURRENT:
                default:
                        curMode = currentMode;
                        break;
        }

        for (uint32_t i = 0; i < g_bouquetManager->Bouquets.size(); i++) {
                if (emptyBouquetsToo || (!g_bouquetManager->Bouquets[i]->bHidden && g_bouquetManager->Bouquets[i]->bUser)
                    || ((!g_bouquetManager->Bouquets[i]->bHidden)
                     && (((curMode & RADIO_MODE) && !g_bouquetManager->Bouquets[i]->radioChannels.empty()) ||
                      ((curMode & TV_MODE) && !g_bouquetManager->Bouquets[i]->tvChannels.empty()))))
		{
			msgBouquet.bouquet_nr = i;
			strncpy(msgBouquet.name, g_bouquetManager->Bouquets[i]->Name.c_str(), 29);
			msgBouquet.name[29] = 0;
			msgBouquet.locked     = g_bouquetManager->Bouquets[i]->bLocked;
			msgBouquet.hidden     = g_bouquetManager->Bouquets[i]->bHidden;
			if (CBasicServer::send_data(connfd, &msgBouquet, sizeof(msgBouquet)) == false) {
				ERROR("could not send any return");
				return;
			}
		}
	}
	msgBouquet.bouquet_nr = RESPONSE_GET_BOUQUETS_END_MARKER;
	if (CBasicServer::send_data(connfd, &msgBouquet, sizeof(msgBouquet)) == false) {
		ERROR("could not send end marker");
		return;
	}
}

void CZapit::sendBouquetChannels(int connfd, const unsigned int bouquet, const CZapitClient::channelsMode mode, bool nonames)
{
	if (bouquet >= g_bouquetManager->Bouquets.size()) {
		WARN("invalid bouquet number: %d", bouquet);
		return;
	}

	if (((currentMode & RADIO_MODE) && (mode == CZapitClient::MODE_CURRENT)) || (mode == CZapitClient::MODE_RADIO))
		internalSendChannels(connfd, &(g_bouquetManager->Bouquets[bouquet]->radioChannels), g_bouquetManager->radioChannelsBegin().getNrofFirstChannelofBouquet(bouquet), nonames);
	else
		internalSendChannels(connfd, &(g_bouquetManager->Bouquets[bouquet]->tvChannels), g_bouquetManager->tvChannelsBegin().getNrofFirstChannelofBouquet(bouquet), nonames);
}

void CZapit::sendChannels(int connfd, const CZapitClient::channelsMode mode, const CZapitClient::channelsOrder order)
{
	ZapitChannelList channels;

	if (order == CZapitClient::SORT_BOUQUET) {
		CBouquetManager::ChannelIterator cit = (((currentMode & RADIO_MODE) && (mode == CZapitClient::MODE_CURRENT)) || (mode==CZapitClient::MODE_RADIO)) ? g_bouquetManager->radioChannelsBegin() : g_bouquetManager->tvChannelsBegin();
		for (; !(cit.EndOfChannels()); cit++)
			channels.push_back(*cit);
	}
	else if (order == CZapitClient::SORT_ALPHA)
	{
		// ATTENTION: in this case response.nr does not return the actual number of the channel for zapping!
		if (((currentMode & RADIO_MODE) && (mode == CZapitClient::MODE_CURRENT)) || (mode == CZapitClient::MODE_RADIO)) {
			CServiceManager::getInstance()->GetAllRadioChannels(channels);
		} else {
			CServiceManager::getInstance()->GetAllTvChannels(channels);
		}
		sort(channels.begin(), channels.end(), CmpChannelByChName());
	}

	internalSendChannels(connfd, &channels, 0, false);
}

/* Lookup via id — allchans.erase() paths (RemoveChannel, ReadServices
 * updates-xml, RemoveAllChannels) can dangle a cached pointer. */
CZapitChannel * CZapit::GetCurrentChannel()
{
	if (live_channel_id == 0)
		return NULL;
	return CServiceManager::getInstance()->FindChannel(live_channel_id);
}

bool CZapit::StartPlayBack(CZapitChannel *thisChannel)
{
	INFO("standby %d playing %d forced %d", standby, playing, (int) playbackStopForced);
	if(!thisChannel)
		thisChannel = current_channel;

	if (playbackStopForced || !thisChannel || playing)
		return false;

	if(standby) {
		CFEManager::getInstance()->Open();
		return true;
	}
#if 0
	if (IS_WEBCHAN(thisChannel->getChannelID())) {
		INFO("WEBTV channel\n");
		SendEvent(CZapitClient::EVT_WEBTV_ZAP_COMPLETE, &live_channel_id, sizeof(t_channel_id));
		return true;
	}
#endif
	unsigned short pcr_pid = thisChannel->getPcrPid();
	unsigned short audio_pid = thisChannel->getAudioPid();
	unsigned short video_pid = (currentMode & TV_MODE) ? thisChannel->getVideoPid() : 0;
	unsigned short teletext_pid = thisChannel->getTeletextPid();
	printf("[zapit] vpid %X apid %X pcr %X\n", video_pid, audio_pid, pcr_pid);

	if (!audio_pid && !video_pid && !teletext_pid)
		return false;
#if 1
	if(video_pid && (pcr_pid == 0x1FFF)) { //FIXME
		/* Readers that copy a channel's pids under the channel lock must
		   not read the PCR pid while it is written. Taken only around the
		   write: nothing below needs it. */
		CServiceManager::ChannelGuard guard;
		thisChannel->setPcrPid(video_pid);
		pcr_pid = video_pid;
	}
#endif
	/* set demux filters */
	videoDecoder->SetStreamType((VIDEO_FORMAT)thisChannel->type);
//	videoDecoder->SetSync(VIDEO_PLAY_MOTION);

	if (pcr_pid)
		pcrDemux->pesFilter(pcr_pid);
	if (audio_pid)
		audioDemux->pesFilter(audio_pid);
	if (video_pid)
		videoDemux->pesFilter(video_pid);
//	audioDecoder->SetSyncMode(AVSYNC_ENABLED);

#if 0 //FIXME hack ?
	if(thisChannel->getServiceType() == ST_DIGITAL_RADIO_SOUND_SERVICE) {
		audioDecoder->SetSyncMode(AVSYNC_AUDIO_IS_MASTER);
		pcr_pid = false;
	}
#endif
	if (pcr_pid) {
		//printf("[zapit] starting PCR 0x%X\n", thisChannel->getPcrPid());
		pcrDemux->Start();
	}

	/* select audio output and start audio */
	if (audio_pid) {
		SetAudioStreamType(thisChannel->getAudioChannel()->audioChannelType);
		audioDemux->Start();
		audioDecoder->Start();
	}

	/* start video */
	if (video_pid) {
	#if HAVE_CST_HARDWARE
		videoDecoder->Start(0, pcr_pid, video_pid);
		videoDemux->Start();
	#else
		videoDemux->Start();
		videoDecoder->Start(0, pcr_pid, video_pid);
	#endif
	}

#ifdef USE_VBI
	if(teletext_pid)
		videoDecoder->StartVBI(teletext_pid);
#endif
	playing = true;

	return true;
}

bool CZapit::StopPlayBack(bool send_pmt, bool blank)
{
	INFO("standby %d playing %d forced %d send_pmt %d", standby, playing, (int) playbackStopForced, send_pmt);
	if(send_pmt)
		CCamManager::getInstance()->Stop(live_channel_id, CCamManager::PLAY);

#if 0
	if (current_channel && IS_WEBCHAN(current_channel->getChannelID())) {
		playing = false;
		return true;
	}
#endif

	if (!playing)
		return true;

	if (playbackStopForced)
		return false;

	videoDemux->Stop();
	audioDemux->Stop();
	pcrDemux->Stop();
	audioDecoder->Stop();

	/* hack. if standby, dont blank video -> for paused timeshift */
	videoDecoder->Stop(standby ? false : blank);

#if ENABLE_AITSCAN
	ait->Stop();
#endif
#ifdef USE_VBI
	videoDecoder->StopVBI();
#endif
	playing = false;

	tuxtx_stop_subtitle();
	if(standby)
		dvbsub_pause();
	else
		dvbsub_stop();

	/* reset volume percent to 100% i.e. for media playback, should be safe
	 * because StartPlayBack will use defaults or saved value */
	SetVolumePercent(100);
	return true;
}

void CZapit::enterStandby(void)
{
	INFO("standby %d recording %d", standby, (currentMode & RECORD_MODE));
	if (standby) {
		/* A stream's hold opens the frontends in standby and leaves the
		   mode as it is. Asked for standby again, once the streams have
		   ended, their holds are given back and the frontends closed;
		   a hold that is still in use keeps them all open, and so
		   does a channel scan, which tunes without a hold, from its
		   start, before its thread runs, until it is stopped. */
		collectStreamHolds();
		void *fe;
		if (!streamhold::held(&fe, 1) && !(currentMode & RECORD_MODE) &&
		    !CServiceScan::getInstance()->Started() && !CServiceScan::getInstance()->Scanning())
			CFEManager::getInstance()->Close();
		return;
	}

	standby = true;
	picture_fe = NULL;
	test_fe = NULL;

	SaveSettings(true);
	SaveAudioMap();
	SaveVolumeMap();
	StopPlayBack(true);
#if ENABLE_PIP
	for (unsigned i=0; i < (unsigned int) g_info.hw_caps->pip_devs; i++)
	{
		StopPip(i);
	}
#endif

	if(!(currentMode & RECORD_MODE)) {
		pmt_stop_update_filter(&pmt_update_fd);
		CFEManager::getInstance()->Close();
	}
}

void CZapit::leaveStandby(void)
{
	INFO("standby %d recording %d", standby, (currentMode & RECORD_MODE));
	if(!standby)
		return;

	if(!(currentMode & RECORD_MODE)) {
		CFEManager::getInstance()->Open();
	}
	standby = false;
	if (current_channel) {
		/* tune channel, with stopped playback to not bypass the parental PIN
		   check. The box wakes for its picture, or, still in standby, for the
		   scan of the guide or a timer: nobody watches then, and the tuner of
		   another box is left alone. It goes to the channel from before the
		   scan, also where that one ended without giving the live one back. */
		ZapIt(HomeChannelID(), false, false, box_standby ? fenetwork::OwnUnlessReceived : fenetwork::AllTuners);
		if (IS_WEBCHAN(live_channel_id)) {
			CZapitChannel* newchannel = CServiceManager::getInstance()->FindChannel(last_channel_id);
			CFrontend * fe = newchannel ? CFEManager::getInstance()->allocateFE(newchannel, false, fenetwork::OwnUnlessReceived) : NULL;
			bool transponder_change;
			if (fe)
				TuneChannel(fe, newchannel, transponder_change, false);
		}
	}
}

unsigned CZapit::ZapTo(const unsigned int bouquet, const unsigned int pchannel)
{
	if (bouquet >= g_bouquetManager->Bouquets.size()) {
		WARN("Invalid bouquet %d", bouquet);
		return CZapitClient::ZAP_INVALID_PARAM;
	}

	ZapitChannelList *channels;

	if (currentMode & RADIO_MODE)
		channels = &(g_bouquetManager->Bouquets[bouquet]->radioChannels);
	else
		channels = &(g_bouquetManager->Bouquets[bouquet]->tvChannels);

	if (pchannel >= channels->size()) {
		WARN("Invalid channel %d in bouquet %d", pchannel, bouquet);
		return CZapitClient::ZAP_INVALID_PARAM;
	}

	return ZapTo((*channels)[pchannel]->getChannelID(), false);
}

unsigned int CZapit::ZapTo(t_channel_id channel_id, bool isSubService, fenetwork::Among among, bool show)
{
	unsigned int result = 0;

	/* The program hears of this zap and takes its channel as the one
	   shown. It hears of no other, so that one for a new PMT, say, leaves
	   the note. */
	zap_refused = false;
	if (!ZapIt(channel_id, false, true, among, show)) {
		DBG("[zapit] zapit failed, chid %" PRIx64 "\n", channel_id);
		SendEvent((isSubService ? CZapitClient::EVT_ZAP_SUB_FAILED : CZapitClient::EVT_ZAP_FAILED), &channel_id, sizeof(channel_id));
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
		//zapit failed, but we have to continue the CA pollthread
		if (!ca->getZapitReady())
			ca->setZapitReady();
#endif
		return result;
	}

	result |= CZapitClient::ZAP_OK;

	DBG("[zapit] zapit OK, chid %" PRIx64 "\n", channel_id);
	if (isSubService) {
		DBG("[zapit] isSubService chid %" PRIx64 "\n", channel_id);
		SendEvent(CZapitClient::EVT_ZAP_SUB_COMPLETE, &channel_id, sizeof(channel_id));
	}
	else if (current_is_nvod) {
		DBG("[zapit] NVOD chid %" PRIx64 "\n", channel_id);
		SendEvent(CZapitClient::EVT_ZAP_COMPLETE_IS_NVOD, &channel_id, sizeof(channel_id));
		result |= CZapitClient::ZAP_IS_NVOD;
	}
	else
		SendEvent(CZapitClient::EVT_ZAP_COMPLETE, &channel_id, sizeof(channel_id));

	return result;
}

unsigned CZapit::ZapTo(const unsigned int pchannel)
{
	CBouquetManager::ChannelIterator cit = ((currentMode & RADIO_MODE) ? g_bouquetManager->radioChannelsBegin() : g_bouquetManager->tvChannelsBegin()).FindChannelNr(pchannel);
	if (!(cit.EndOfChannels()))
		return ZapTo((*cit)->getChannelID(), false);
	return 0;
}

bool CZapit::Start(Z_start_arg *ZapStart_arg)
{
	if(started)
		return false;

	CFEManager::getInstance()->Init();
	live_fe = CFEManager::getInstance()->getFE(0);

	/* load configuration or set defaults if no configuration file exists */
	video_mode = ZapStart_arg->video_mode;
	current_volume = ZapStart_arg->volume;

	webtv_xml = ZapStart_arg->webtv_xml;
	webradio_xml = ZapStart_arg->webradio_xml;

	videoDemux = new cDemux();
	videoDemux->Open(DMX_VIDEO_CHANNEL);

	pcrDemux = new cDemux();
	pcrDemux->Open(DMX_PCR_ONLY_CHANNEL, videoDemux->getBuffer());

	audioDemux = new cDemux();
	audioDemux->Open(DMX_AUDIO_CHANNEL);

#if defined ENABLE_PIP && defined HAVE_CST_HARDWARE
	int dnum = 1; // FIXME?
#endif
#ifdef BOXMODEL_CST_HD2
	videoDecoder = cVideo::GetDecoder(0);
	audioDecoder = cAudio::GetDecoder(0);

	videoDecoder->SetDemux(videoDemux);
	COsdHelpers::getInstance()->setVideoSystem(video_mode);
	uint32_t osd_resolution = ZapStart_arg->osd_resolution;
	COsdHelpers::getInstance()->changeOsdResolution(osd_resolution);
	videoDecoder->Standby(false);

	audioDecoder->SetDemux(audioDemux);
	audioDecoder->SetVideo(videoDecoder);

#if ENABLE_PIP
	if (g_info.hw_caps->can_pip)
	{
		pipVideoDemux[0] = new cDemux(dnum);
		pipVideoDemux[0]->Open(DMX_PIP_CHANNEL);
		pipVideoDecoder[0] = cVideo::GetDecoder(1);
		pipVideoDecoder[0]->SetDemux(pipVideoDemux[0]);
	}
#endif
#else
#if HAVE_CST_HARDWARE
	/* work around broken drivers: when starting up with 720p50 image is pink on hd1 */
	videoDecoder = new cVideo(VIDEO_STD_1080I50, videoDemux->getChannel(), videoDemux->getBuffer());
	videoDecoder->SetVideoSystem(video_mode);
#else
	videoDecoder = new cVideo(video_mode, videoDemux->getChannel(), videoDemux->getBuffer());
#endif
	videoDecoder->Standby(false);
	audioDecoder = new cAudio(audioDemux->getBuffer(), videoDecoder->GetTVEnc(), NULL /*videoDecoder->GetTVEncSD()*/);

#if defined ENABLE_PIP && defined HAVE_CST_HARDWARE
	if (g_info.hw_caps->can_pip)
	{
		pipVideoDemux[0] = new cDemux(dnum);
		pipVideoDemux[0]->Open(DMX_PIP_CHANNEL);
		pipVideoDecoder[0] = new cVideo(video_mode, pipVideoDemux[0]->getChannel(), pipVideoDemux[0]->getBuffer(), 1);
	}
#endif
#endif

	videoDecoder->SetAudioHandle(audioDecoder->GetHandle());

	volume_percent_ac3 = 100;
	volume_percent_pcm = 100;
	SetVolumePercent(100);
#ifdef USE_VBI
	videoDecoder->OpenVBI(1);
#endif
	ca = cCA::GetInstance();

	if (live_fe == NULL) /* no frontend found? */
		return false;
	//LoadSettings();
	//LoadAudioMap();

	/* create bouquet manager */
	g_bouquetManager = new CBouquetManager();
	if (!PrepareChannels())
		WARN("error parsing services");
	else
		INFO("channels have been loaded succesfully");

	/* FIXME to transit from old satconfig.conf to new frontend.conf,
	 * ConfigFrontend called after PrepareChannels, as it copy satellitePositions to every fe */
	LoadSettings();
	ConfigFrontend();

	if(!CFEManager::getInstance()->configExist())
		CFEManager::getInstance()->saveSettings(true);

	if (configfile.getInt32("lastChannelMode", 0))
		SetRadioMode();
	else
		SetTVMode();

	if(ZapStart_arg->uselastchannel == 0){
		live_channel_id = (currentMode & RADIO_MODE) ? ZapStart_arg->startchannelradio_id : ZapStart_arg->startchanneltv_id ;
		lastChannelRadio = ZapStart_arg->startchannelradio_id;
		lastChannelTV = ZapStart_arg->startchanneltv_id;
	}

	/* CA_INIT_CI or CA_INIT_SC or CA_INIT_BOTH */
	switch(config.cam_ci)
	{
		case 2:
			ca->SetInitMask(CA_INIT_BOTH);
			break;
		case 1:
			ca->SetInitMask(CA_INIT_CI);
			break;
		case 0:
			ca->SetInitMask(CA_INIT_SC);
			break;
		default:
			ca->SetInitMask(CA_INIT_BOTH);
			break;
	}

	// set ci clock to ZapStart_arg->ci_clock
	for (unsigned int i = 0; i < ca->GetNumberCISlots(); i++) {
#if HAVE_CST_HARDWARE
		ca->SetTSClock(ZapStart_arg->ci_clock[i] * 1000000);
#else
		ca->SetTSClock(ZapStart_arg->ci_clock[i] * 1000000, i);
#endif
	}

#if BOXMODEL_VUPLUS_ALL
	// dvb wait delay for ci response
	ca->SetCIDelay(ZapStart_arg->ci_delay);

	// relevant pids routing
	for (unsigned int i = 0; i < ca->GetNumberCISlots(); i++) {
		ca->SetCIRelevantPidsRouting(ZapStart_arg->ci_rpr[i], i);
	}
#endif

#if !HAVE_CST_HARDWARE
	// ci operator mode
	for (unsigned int i = 0; i < ca->GetNumberCISlots(); i++) {
		ca->SetCIOperator(ZapStart_arg->ci_op[i], i);
	}
#endif

	ca->Start();

	eventServer = new CEventServer;
	if (!zapit_server.prepare(ZAPIT_UDS_NAME)) {
		perror(ZAPIT_UDS_NAME);
		return false;
	}

	current_channel = CServiceManager::getInstance()->FindChannel(live_channel_id);

	// some older? hw needs this sleep. e.g. my hd-1c.
	// if sleep is not set -> blackscreen after boot.
	// sleep(1) is ok here. (striper)
#if 0
	sleep(1);
	leaveStandby();
#endif
	started = true;
	int ret = start();
	return (ret == 0);
}

void CZapit::RequestStop()
{
	stopping = true;
	CFrontend::abortWaits = true;
}

bool CZapit::Stop()
{
	if(!started)
		return false;
	RequestStop();
	// asked here, as the answer on zapit's own thread is always yes
	beside_gui = stopsignal::beside();
	pmt_stop_update_filter(&pmt_update_fd);
	started = false;
	int ret = join();
	return (ret == 0);
}

static bool zapit_parse_command(CBasicMessage::Header &rmsg, int connfd)
{
	return CZapit::getInstance()->ParseCommand(rmsg, connfd);
}

bool CZapit::getUseChannelFilter()
{
	return CCamManager::getInstance()->getChannelFilter();
}

void CZapit::setMoviePlayer(bool enable)
{
	CCamManager::getInstance()->enableMoviePlayer(enable);
}

void CZapit::giveNetworkBack()
{
	const int64_t now_ms = CZapitMessages::streamHoldClockMs();
	if (now_ms - network_checked_ms < 1000)
		return;
	network_checked_ms = now_ms;

	CFEManager *fem = CFEManager::getInstance();
	if (fem->getOwnFrontendCount() == fem->getFrontendCount())
		return;

	FrontendUsers users;
	users.testing = test_fe;
	users.scanning = CServiceScan::getInstance()->Active();
	streamHoldFrontends(users.streams);

	/* A PiP that starts counts before it asks for a frontend, which takes
	   this lock, and one that ends gives its frontend up under it. */
	fem->Lock();
	users.starting = pip_starts > 0;
	if (!standby && !box_standby)
		users.picture = picture_fe;
#if ENABLE_PIP
	for (int i = 0; i < streamadmission::kMaxSlots; ++i)
		if (pip_fe[i])
			users.pips.push_back(pip_fe[i]);
#endif
	std::vector<CFrontend *> went;
	fem->followNetworkDevices(!standby, users, went);
#if ENABLE_PIP
	std::vector<int> stuck; // the PiPs that came in over one that is gone
	for (int i = 0; i < streamadmission::kMaxSlots; ++i)
		if (std::find(went.begin(), went.end(), pip_fe[i]) != went.end())
			stuck.push_back(i);
#endif
	fem->releaseIdleNetwork(users, now_ms);
	fem->Unlock();

#if ENABLE_PIP
	for (size_t i = 0; i < stuck.size(); ++i)
		StopPip(stuck[i]);
#endif
	if (std::find(went.begin(), went.end(), users.picture) != went.end())
		pictureLost(users.picture);
}

void CZapit::run()
{
	set_threadname("zap:main");
	printf("[zapit] starting... tid %ld\n", syscall(__NR_gettid));

	abort_zapit = 0;
#if 0
	CBasicServer zapit_server;

	if (!zapit_server.prepare(ZAPIT_UDS_NAME)) {
		perror(ZAPIT_UDS_NAME);
		return;
	}
#endif
	SdtMonitor.Start();
	while (started && zapit_server.run(zapit_parse_command, CZapitMessages::ACTVERSION, true))
	{
		/* Streams that ended since the last command give their frontends
		   back here, between two commands. */
		collectStreamHolds();
		giveNetworkBack();
		tellTunerBack();
		if (pmt_update_fd != -1) {
			unsigned char buf[4096];
			int ret = pmtDemux->Read(buf, 4095, 10);
			if (ret > 0) {
				pmt_stop_update_filter(&pmt_update_fd);
				printf("[zapit] pmt updated, sid 0x%x new version 0x%x\n", (buf[3] << 8) + buf[4], (buf[5] >> 1) & 0x1F);
				if(current_channel) {
					t_channel_id channel_id = current_channel->getChannelID();
					int vpid = current_channel->getVideoPid();
					int apid = current_channel->getAudioPid();
					CPmt pmt;
					pmt.Parse(current_channel);
					bool apid_found = false;
					/* check if selected audio pid still present */
					for (int i = 0; i <  current_channel->getAudioChannelCount(); i++) {
						if (current_channel->getAudioChannel(i)->pid == apid) {
							apid_found = true;
							break;
						}
					}

					if(!apid_found || vpid != current_channel->getVideoPid()) {
						ZapIt(current_channel->getChannelID(), true);
					} else {
						SendPMT(true);
						pmt_set_update_filter(current_channel, &pmt_update_fd);
					}
					SendEvent(CZapitClient::EVT_PMT_CHANGED, &channel_id, sizeof(channel_id));
				}
			}
//if HAVE_SPARK_HARDWARE
#if 0
			/* hack: stop videodecoder if the tuner looses lock
			 * at least the h264 decoder seems unhappy if he runs out of data...
			 * ...until we fix the driver, let's work around it here.
			 * theoretically, a "retune()" function could also be implemented here
			 * for the case that the driver cannot re-lock the tuner (DiSEqC problem,
			 * unicable collision, .... */
			if (live_fe->tuned)
			{
				if (!live_fe->getStatus() && !v_stopped)
				{
					fprintf(stderr, "[zapit] LOST LOCK! stopping video...\n");
					videoDecoder->Stop(false);
					v_stopped = true;
				}
				else if (live_fe->getStatus())
				{
					if (v_stopped)
					{
						fprintf(stderr, "[zapit] reacquired LOCK! starting video...\n");
						videoDecoder->Start();
					}
					v_stopped = false;
				}
			}
#endif
		}
		/* yuck, don't waste that much cpu time :) */
		usleep(0);
	}

	/* Every hold still entered gives its frontend back before the frontend
	   manager goes; a stream that drops its number later finds nothing. */
	streamhold::shutdown(&releaseStreamFrontend);

	SaveChannelPids(current_channel);
	SaveSettings(true);
	SaveAudioMap();
	SaveVolumeMap();
	StopPlayBack(true);
	CFEManager::getInstance()->saveSettings(true);

	//CServiceManager::getInstance()->SaveMotorPositions();
	CServiceManager::getInstance()->SaveServices(true, true);

	SdtMonitor.Stop();
	INFO("shutdown started");
#ifdef USE_VBI
	videoDecoder->CloseVBI();
#endif
	if (beside_gui)
	{
		/* The tuners, the decoders and the services stay to the end of the
		   process: that thread may be reading a signal, or end a play, which
		   opens the audio decoder again. The tuners are closed, and so
		   switched off as by their destructor. */
#if ENABLE_PIP
		for (unsigned i = 0; i < (unsigned int) g_info.hw_caps->pip_devs; i++)
			StopPip(i);
#endif
		CFEManager *fem = CFEManager::getInstance();
		for (int i = 0; i < fem->getFrontendCount(); i++)
			fem->Close(i);
		INFO("frontend(s) closed");
		if (ca)
			ca->Stop();
		INFO("shutdown complete");
		return;
	}
	delete pcrDemux;
	delete pmtDemux;
	/* The audio player writes to the decoder on a thread of its own, which runs
	   on when the program ends without leaving the player first, as on SIGTERM.
	   That thread ends here, ahead of the decoder. If it does not end in time,
	   as its stream stalls or the output blocks, the decoder stays: a write to
	   it may be under way, and the program is about to end. */
	const bool player_done = CAudioPlayer::getInstance()->shutdown(1000);
	/* Cleared as well as freed, so that a reader which checks it after the
	   teardown finds it gone. None does here yet: nothing stops the web
	   server at the teardown - the REST layer stops it only to put a
	   changed web server configuration in effect (reloadAndRestart in
	   httpd/webconfig.cpp) and starts it again at once - and its audio info
	   reads the decoder without a check. The pointers around it are global in
	   the same way and are left as they are, because none of them has a
	   reader that outlives this. */
	if (player_done)
	{
		delete audioDecoder;
		audioDecoder = NULL;
	}
	delete audioDemux;
#if ENABLE_PIP
	for (unsigned i=0; i < (unsigned int) g_info.hw_caps->pip_devs; i++)
	{
		StopPip(i);
		if (pipVideoDecoder[i])
		{
			delete pipVideoDecoder[i];
			pipVideoDecoder[i] = NULL;
		}
		if (pipVideoDemux[i])
		{
			delete pipVideoDemux[i];
			pipVideoDemux[i] = NULL;
		}
#if !HAVE_CST_HARDWARE
		if (pipAudioDecoder[i])
		{
			delete pipAudioDecoder[i];
			pipAudioDecoder[i] = NULL;
		}
		if (pipAudioDemux[i])
		{
			delete pipAudioDemux[i];
			pipAudioDemux[i] = NULL;
		}
#endif
	}
#endif

	INFO("demuxes/decoders deleted");

#ifdef EXIT_CLEANUP
	INFO("cleanup...");
	delete eventServer;
	delete g_bouquetManager;
	delete CServiceManager::getInstance();
	delete CServiceScan::getInstance();
#endif
	delete CFEManager::getInstance();
	INFO("frontend(s) deleted");
	if (ca) {
		INFO("stopping CA");
		ca->Stop();
		delete ca;
	}
	INFO("shutdown complete");
	return;
}

void CZapit::SetConfig(Zapit_config * Cfg)
{
	printf("[zapit] %s...\n", __FUNCTION__);

	config = *Cfg;
	/* the GUI binds menu items straight into a copy of this struct -- same
	 * gate as LoadSettings (the socket path for it is compiled out) */
	SanitiseConfig();
	/* hand the healed values back, or the caller keeps showing the bad ones */
	*Cfg = config;

	SaveSettings(true);
	ConfigFrontend();
}
#if 0
//never used
void CZapit::SendConfig(int connfd)
{
	printf("[zapit] %s...\n", __FUNCTION__);
	CBasicServer::send_data(connfd, &config, sizeof(config));
}
#endif
void CZapit::GetConfig(Zapit_config &Cfg)
{
	printf("[zapit] %s...\n", __FUNCTION__);
	Cfg = config;
}

CZapitSdtMonitor::CZapitSdtMonitor()
{
	sdt_wakeup = false;
	started = false;
}

CZapitSdtMonitor::~CZapitSdtMonitor()
{
	Stop();
}

void CZapitSdtMonitor::Wakeup()
{
	sdt_wakeup = true;
}

bool CZapitSdtMonitor::Start()
{
	started = true;
	int ret = start();
	return (ret == 0);
}

bool CZapitSdtMonitor::Stop()
{
	if (!started)
		return false;
	started = false;
	int ret = join();
	return (ret == 0);
}

void CZapitSdtMonitor::run()
{
	time_t /*tstart,*/ tcur = 0, wtime = 0;
	t_transport_stream_id transport_stream_id = 0;
	t_original_network_id original_network_id = 0;
	t_satellite_position satellitePosition = 0;
	freq_id_t freq = 0;
	transponder_id_t tpid = 0;
	set_threadname("zap:sdtmonitor");

	//tstart = time(0);
	sdt_tp.clear();
	printf("[zapit] sdt monitor started\n");
	while(started) {
		/* a second, in slices, for Stop() waits until this thread ends */
		for (int ms = 0; ms < 1000 && started; ms += waitslice::kSliceMs)
			usleep(waitslice::kSliceMs * 1000);
		if(sdt_wakeup) {
			sdt_wakeup = 0;
			CZapitChannel * channel = CZapit::getInstance()->GetCurrentChannel();
			if(channel) {
				wtime = time(0);
				transport_stream_id = channel->getTransportStreamId();
				original_network_id = channel->getOriginalNetworkId();
				satellitePosition = channel->getSatellitePosition();
				freq = channel->getFreqId();
				tpid = channel->getTransponderId();
			}
		}
		if(!CZapit::getInstance()->GetScanSDT())
			continue;

		tcur = time(0);
		if(wtime && ((tcur - wtime) > 2) && !sdt_wakeup) {
			printf("[sdt monitor] wakeup...\n");
			wtime = 0;

			if(CServiceScan::getInstance()->Scanning() || CZapit::getInstance()->Recording())
				continue;

			transponder_list_t::iterator tI = transponders.find(tpid);
			if(tI == transponders.end()) {
				printf("[sdt monitor] tp not found ?!\n");
				continue;
			}
			sdt_tp_map_t::iterator stI = sdt_tp.find(tpid);

			if ((stI != sdt_tp.end()) && ((time_monotonic() - stI->second) < 3600)) {
				printf("[sdt monitor] TP already updated less than an hour ago.\n");
				continue;
			}

			CServiceManager::getInstance()->RemoveCurrentChannels();

#if 0
			int ret = parse_current_sdt(transport_stream_id, original_network_id, satellitePosition, freq);
			if(ret) {
				if(ret == -1)
					printf("[sdt monitor] scanSDT broken ?\n");
				continue;
			}
#endif
			CSdt sdt(satellitePosition, freq, true);
			if(!sdt.Parse(transport_stream_id, original_network_id)) {
				continue;
			}
			sdt_tp.insert(std::pair <transponder_id_t, time_t> (tpid, time_monotonic()));

			bool updated = CServiceManager::getInstance()->SaveCurrentServices(tpid);
			/* A service that was marked as removed and is back under
			   its name is not in the list of changes; the copy finds
			   it. What else the copy reports is not a change: it
			   compares the name the user gave a channel. */
			bool restored = false;
			CServiceManager::getInstance()->CopyCurrentServices(tpid, &restored);
			if (restored)
				updated = true;

			if(updated && (CZapit::getInstance()->GetScanSDT()))
				CZapit::getInstance()->SendEvent(CZapitClient::EVT_SDT_CHANGED);
			if(!updated)
				printf("[sdt monitor] no changes.\n");
			else
				printf("[sdt monitor] found changes.\n");
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
			//now it's time to continue the CA pollthread
			if (!ca->getZapitReady())
				ca->setZapitReady();
#endif
		}
	}
	return;
}
