/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2011 CoolStream International Ltd
	Copyright (C) 2012-2016 Stefan Seyfried

	License: GPLv2

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation;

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

#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <math.h>
#include <string.h>
#include <ctype.h>
#include <algorithm>
#include <set>

#include "debug.h"
#include "channel.h"
#include "getservices.h"
#include "zapit.h"
#include "client/zapittools.h"
#include "femanager.h"
#include "fbc.h"
#include "fesearch.h"
#include "streamhold.h"
#include "capmt.h"
#include <dmx_hal.h>
#include <OpenThreads/ScopedLock>
#include <coreapi/base/settingswrites.h>

static int fedebug = 0;
static int unused_demux;
static int noSameFE = 0;
extern Zapit_config zapitCfg;

#define FEDEBUG(fmt, args...)					\
        do {							\
                if (fedebug)					\
			INFO(fmt, ##args);			\
        } while (0)

static bool simulate_fe_enabled()
{
	const char *simulate_fe = getenv("SIMULATE_FE");

	return simulate_fe && simulate_fe[0] != '\0' && strcmp(simulate_fe, "0") != 0;
}

static bool simulate_network_fe()
{
	const char *simulate_fe = getenv("SIMULATE_FE");

	return simulate_fe && strcmp(simulate_fe, "net") == 0;
}

// The dummy frontends are on adapter -1, which no key of the file can name.
static int get_config_adapter(const CFrontend *fe)
{
	return fe->getAdapter() < 0 ? 0 : fe->getAdapter();
}

static bool get_frontend_key_id(const std::string &key, int &frontend_id)
{
	if (key.size() < 4 || key[0] != 'f' || key[1] != 'e')
		return false;

	char *end = NULL;
	long parsed_id = strtol(key.c_str() + 2, &end, 10);
	if (end == NULL || *end != '_' || parsed_id < 0)
		return false;

	frontend_id = parsed_id;
	return true;
}

static unsigned short get_frontend_runtime_key(const CFrontend *fe)
{
	return MAKE_FE_KEY(get_config_adapter(fe), fe->getNumber());
}

static std::string get_frontend_config_key(const int adapter, const int number,
					    const char *name)
{
	char cfg_key[81];
	snprintf(cfg_key, sizeof(cfg_key), "fe%d_%d_%s", adapter, number, name);
	return cfg_key;
}

static std::string get_frontend_legacy_config_key(const int number,
						   const char *name)
{
	char cfg_key[81];
	snprintf(cfg_key, sizeof(cfg_key), "fe%d_%s", number, name);
	return cfg_key;
}

static std::string get_frontend_satellites_key(const int adapter,
						 const int number)
{
	char cfg_key[81];
	snprintf(cfg_key, sizeof(cfg_key), "fe%d_%d_satellites", adapter, number);
	return cfg_key;
}

static std::string get_frontend_legacy_satellites_key(const int number)
{
	char cfg_key[81];
	snprintf(cfg_key, sizeof(cfg_key), "fe%d_satellites", number);
	return cfg_key;
}

static std::string get_frontend_position_key(const int adapter,
					      const int number,
					      const t_satellite_position position)
{
	char cfg_key[81];
	snprintf(cfg_key, sizeof(cfg_key), "fe%d_%d_position_%d",
		 adapter, number, position);
	return cfg_key;
}

static std::string get_frontend_legacy_position_key(const int number,
						     const t_satellite_position position)
{
	char cfg_key[81];
	snprintf(cfg_key, sizeof(cfg_key), "fe%d_position_%d", number, position);
	return cfg_key;
}

static bool get_frontend_runtime_key_from_config_key(const std::string &key,
						       unsigned short &frontend_key)
{
	if (key.size() < 6 || key[0] != 'f' || key[1] != 'e')
		return false;

	char *adapter_end = NULL;
	long adapter = strtol(key.c_str() + 2, &adapter_end, 10);
	if (adapter_end == NULL || *adapter_end != '_' || adapter < 0)
		return false;

	const char *number_start = adapter_end + 1;
	if (!isdigit((unsigned char) *number_start))
		return false;

	char *number_end = NULL;
	long number = strtol(number_start, &number_end, 10);
	if (number_end == NULL || *number_end != '_' || number < 0)
		return false;

	frontend_key = MAKE_FE_KEY((int) adapter, (int) number);
	return true;
}

static bool has_config_key(CConfigFile &configfile, const std::string &key)
{
	static const std::string missing_key_marker("\x1d__missing__\x1d");

	return configfile.getString(key, missing_key_marker) !=
	       missing_key_marker;
}

static bool has_suffix(const std::string &value, const char *suffix)
{
	const size_t suffix_len = strlen(suffix);

	return value.size() >= suffix_len &&
	       value.compare(value.size() - suffix_len, suffix_len, suffix) == 0;
}

static void restore_config_snapshot(CConfigFile &configfile,
				    const ConfigDataMap &snapshot,
				    const bool modified)
{
	configfile.clear();
	for (ConfigDataMap::const_iterator it = snapshot.begin();
	     it != snapshot.end(); ++it) {
		configfile.setString(it->first, it->second);
	}
	configfile.setModifiedFlag(modified);
}

static void preserve_frontend_config(CConfigFile &configfile,
				     const ConfigDataMap &snapshot,
				     const std::set<unsigned short> &frontend_keys,
				     const std::set<int> &legacy_frontend_ids,
				     bool &has_configured_satellite)
{
	if (frontend_keys.empty() && legacy_frontend_ids.empty())
		return;

	for (ConfigDataMap::const_iterator it = snapshot.begin();
	     it != snapshot.end(); ++it) {
		bool keep_key = false;
		unsigned short frontend_key = 0;
		int frontend_id = -1;

		if (get_frontend_runtime_key_from_config_key(it->first, frontend_key))
			keep_key = frontend_keys.find(frontend_key) !=
				   frontend_keys.end();
		else if (get_frontend_key_id(it->first, frontend_id))
			keep_key = legacy_frontend_ids.find(frontend_id) !=
				   legacy_frontend_ids.end();

		if (!keep_key)
			continue;

		configfile.setString(it->first, it->second);
		if (has_suffix(it->first, "_satellites") && !it->second.empty())
			has_configured_satellite = true;
	}
}

static size_t count_preserved_frontends(const std::set<unsigned short> &frontend_keys,
					 const std::set<int> &legacy_frontend_ids)
{
	size_t count = frontend_keys.size();

	for (std::set<int>::const_iterator it = legacy_frontend_ids.begin();
	     it != legacy_frontend_ids.end(); ++it) {
		bool already_represented = false;

		for (std::set<unsigned short>::const_iterator fit =
		     frontend_keys.begin();
		     fit != frontend_keys.end(); ++fit) {
			if (((*fit) & 0xFF) == *it) {
				already_represented = true;
				break;
			}
		}

		if (!already_represented)
			++count;
	}

	return count;
}

/* Recordings, streams and PiP of a frontend read from the demux whose number
 * is the frontend's plus one. A HAL that keeps the sources in a table may have
 * room in it for the tuners of the box only. The dummy has no demux to ask for. */
static bool has_fixed_demux(const CFrontend *fe)
{
#ifdef DYNAMIC_DEMUX
	(void) fe;
	return false;
#else
	const int unit = fe->getNumber() + 1;

	if (fe->getAdapter() < 0)
		return true;
	return unit < (int) MAX_DMX_UNITS &&
	       cDemux::SetSource(unit, fe->getNumber()) &&
	       cDemux::GetSource(unit) == fe->getNumber();
#endif
}

static sat_config_t default_sat_config(const t_satellite_position position)
{
	sat_config_t satconfig;
	/* defaults, to replace CServiceManager::InitSatPosition/LoadMotorPositions
	 * in the future */
	satconfig.position = position;
	satconfig.diseqc = -1;
	satconfig.commited = -1;
	satconfig.uncommited = -1;
	satconfig.motor_position = 0;
	satconfig.diseqc_order = 0;
	satconfig.lnbOffsetLow = 9750;
	satconfig.lnbOffsetHigh = 10600;
	satconfig.lnbSwitch = 11700;
	satconfig.use_in_scan = 0;
	satconfig.use_usals = 0;
	satconfig.input = 0;
	satconfig.configured = 0;
	satconfig.delsys = UNKNOWN_DS;
	return satconfig;
}

CFeDmx::CFeDmx(int i)
{
	num = i;
	tpid = 0;
	usecount = 0;
}

void CFeDmx::Lock(transponder_id_t id)
{
	tpid = id;
	usecount++;
	INFO("[dmx%d] lock, usecount %d tp %" PRIx64, num, usecount, tpid);
}

void CFeDmx::Unlock()
{
	if(usecount > 0)
		usecount--;
	else
		tpid = 0;
	INFO("[dmx%d] unlock, usecount %d tp %" PRIx64, num, usecount, tpid);
}

CFEManager * CFEManager::manager = NULL;

CFEManager::CFEManager() : configfile(',', true)
{
	livefe = NULL;
	recording_starts = 0;
	mode = FE_MODE_SINGLE;
	config_exist = false;
	have_locked = false;
	enabled_count = 0;
	own_enabled_count = 0;
}

bool CFEManager::Init()
{
	CFrontend * fe;
	unsigned short fekey;
	unsigned int busy_count = 0;
	unsigned int unusable_count = 0;

	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	have_sat = have_cable = have_terr = false;
	fe_open_state.clear();
	for(int i = 0; i < MAX_ADAPTERS; i++) {
		for(int j = 0; j < MAX_FE; j++) {
			fe = new CFrontend(j, i);
			fekey = MAKE_FE_KEY(i, j);
			CFrontend::fe_open_result_t open_state = fe->Open();
			fe_open_state[fekey] = open_state;
			if(open_state == CFrontend::FE_OPEN_OK) {
				femap.insert(std::pair <unsigned short, CFrontend*> (fekey, fe));
				INFO("add fe %d%s", fe->fenumber, fe->isNetwork() ? " (network)" : "");
				if (fe->isNetwork() && !has_fixed_demux(fe)) {
					WARN("network fe%d/%d has no demux of its own, not used", i, j);
					network_no_demux.insert(fe);
				}
				if(livefe == NULL)
					livefe = fe;
				if (fe->hasSat())
					have_sat = true;
				if (fe->hasCable())
					have_cable = true;
				if (fe->hasTerr())
					have_terr = true;
			} else {
				if (open_state == CFrontend::FE_OPEN_BUSY)
					busy_count++;
				else if (open_state == CFrontend::FE_OPEN_UNUSABLE)
					unusable_count++;
				delete fe;
			}
		}
	}
	for (unsigned i = 0; i < MAX_DMX_UNITS; i++)
		dmap.push_back(CFeDmx(i));

	INFO("found %d frontends, %d demuxes (%u busy, %u unusable)",
	     (int)femap.size(), (int)dmap.size(), busy_count, unusable_count);
	/* for testing without a frontend, export SIMULATE_FE=1; SIMULATE_FE=net
	 * adds a network tuner to it */
	if (femap.empty() && simulate_fe_enabled()) {
		INFO("SIMULATE_FE is set, adding dummy frontend for testing");
		fe = new CFrontend(0, -1);
		fekey = MAKE_FE_KEY(0, 0);
		femap.insert(std::pair <unsigned short, CFrontend*> (fekey, fe));
		fe_open_state[fekey] = CFrontend::FE_OPEN_OK;
		fe->Open();
		livefe = fe;
		have_sat = true;
		if (simulate_network_fe()) {
			fe = new CFrontend(1, -1);
			fekey = MAKE_FE_KEY(0, 1);
			femap.insert(std::pair <unsigned short, CFrontend*> (fekey, fe));
			fe_open_state[fekey] = CFrontend::FE_OPEN_OK;
			fe->Open();
		}
	}
	if (femap.empty())
		return false;

	return true;
}

CFEManager::~CFEManager()
{
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++)
		delete it->second;
	dmap.clear();
}

CFEManager * CFEManager::getInstance()
{
	if(manager == NULL)
		manager = new CFEManager();
	return manager;
}

uint32_t CFEManager::getConfigValue(CFrontend * fe, const char * name, uint32_t defval)
{
	const std::string cfg_key = get_frontend_config_key(get_config_adapter(fe),
							    fe->getNumber(),
							    name);
	if (has_config_key(configfile, cfg_key))
		return configfile.getInt32(cfg_key, defval);

	return configfile.getInt32(get_frontend_legacy_config_key(fe->getNumber(),
								  name),
				   defval);
}

void CFEManager::setConfigValue(CFrontend * fe, const char * name, uint32_t val)
{
	configfile.setInt32(get_frontend_config_key(get_config_adapter(fe),
						    fe->getNumber(), name),
			    val);
	configfile.setInt32(get_frontend_legacy_config_key(fe->getNumber(), name),
			    val);
}

#define SATCONFIG_SIZE 12
void CFEManager::setSatelliteConfig(CFrontend * fe, sat_config_t &satconfig)
{
	std::vector<int> satConfig;

	satConfig.push_back(satconfig.position);
	satConfig.push_back(satconfig.diseqc);
	satConfig.push_back(satconfig.commited);
	satConfig.push_back(satconfig.uncommited);
	satConfig.push_back(satconfig.motor_position);
	satConfig.push_back(satconfig.diseqc_order);
	satConfig.push_back(satconfig.lnbOffsetLow);
	satConfig.push_back(satconfig.lnbOffsetHigh);
	satConfig.push_back(satconfig.lnbSwitch);
	satConfig.push_back(satconfig.use_in_scan);
	satConfig.push_back(satconfig.use_usals);
	satConfig.push_back(satconfig.configured);

	configfile.setInt32Vector(get_frontend_position_key(get_config_adapter(fe),
							    fe->getNumber(),
							    satconfig.position),
				  satConfig);
	configfile.setInt32Vector(get_frontend_legacy_position_key(fe->getNumber(),
								     satconfig.position),
				  satConfig);
}

bool CFEManager::getSatelliteConfig(CFrontend * fe, sat_config_t &satconfig)
{
	int i = 1;

	const std::string cfg_key = get_frontend_position_key(get_config_adapter(fe),
							      fe->getNumber(),
							      satconfig.position);
	std::vector<int> satConfig;
	if (has_config_key(configfile, cfg_key))
		satConfig = configfile.getInt32Vector(cfg_key);
	else
		satConfig = configfile.getInt32Vector(
			get_frontend_legacy_position_key(fe->getNumber(),
							 satconfig.position));
	//INFO("get %s: size %d", cfg_key, satConfig.size());
	if(satConfig.size() >= SATCONFIG_SIZE) {
		satconfig.diseqc		= satConfig[i++];
		satconfig.commited		= satConfig[i++];
		satconfig.uncommited		= satConfig[i++];
		satconfig.motor_position	= satConfig[i++];
		satconfig.diseqc_order		= satConfig[i++];
		satconfig.lnbOffsetLow		= satConfig[i++];
		satconfig.lnbOffsetHigh		= satConfig[i++];
		satconfig.lnbSwitch		= satConfig[i++];
		satconfig.use_in_scan		= satConfig[i++];
		satconfig.use_usals		= satConfig[i++];
		satconfig.configured		= satConfig[i++];
		return true;
	}
	return false;
}

int CFEManager::getOwnFrontendCount()
{
	int count = 0;
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++)
		if (!it->second->isNetwork())
			count++;
	return count;
}

CFrontend * CFEManager::getOwnSat(bool with_input)
{
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (fe->isNetwork() || !fe->hasSat())
			continue;
		if (with_input && (fe->getMode() == CFrontend::FE_MODE_UNUSED || CFrontend::linked(fe->getMode()) ||
				   (fbc->IsFBCTuner(fe->fenumber) && !fbc->IsRoot(fe->fenumber))))
			continue;
		return fe;
	}
	return NULL;
}

void CFEManager::setNetworkEntries(const std::vector<fenetwork::Entry> &entries)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	network_entries = entries;
}

int CFEManager::networkEntry(CFrontend * fe)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	std::map<CFrontend *, int>::const_iterator it = network_entry.find(fe);
	return it == network_entry.end() ? -1 : it->second;
}

std::string CFEManager::networkLabel(CFrontend * fe)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	const int e = networkEntry(fe);
	return e < 0 ? "" : network_entries[e].label;
}

/* A network tuner is set up by its entry and by nothing in frontend.conf: the
 * dish is at the other end, the client sends the DiSEqC input as the source of
 * its request, and it takes the frequency for that of a universal LNB. Without
 * an entry that names a satellite the tuner stays unused. */
void CFEManager::loadNetworkSettings(CFrontend * fe, const fenetwork::Entry * entry)
{
	frontend_config_t & fe_config = fe->getConfig();
	fe_config.diseqcType		= NO_DISEQC;
	fe_config.diseqcRepeats		= 0;
	fe_config.motorRotationSpeed	= 0;
	fe_config.highVoltage		= 0;
	fe_config.uni_scr		= 0;
	fe_config.uni_freq		= 0;
	fe_config.uni_pin		= 0;
	fe_config.diseqc_order		= UNCOMMITED_FIRST;
	fe_config.use_usals		= 0;
	fe_config.rotor_swap		= 0;
	fe_config.force_mode		= 0;
	fe_config.powered		= 0;
	fe->setRotorSatellitePosition(0);
	fe->setMaster(0);

	const bool usable = entry && fenetwork::receives(*entry) && fe->hasSat() &&
			    network_no_demux.find(fe) == network_no_demux.end();
	bool configured = false;
	satellite_map_t & satmap = fe->getSatellites();
	satmap.clear();

	satellite_map_t &satlist = CServiceManager::getInstance()->SatelliteList();
	for (sat_iterator_t sit = satlist.begin(); usable && sit != satlist.end(); ++sit) {
		if (!fe->supportsDelivery(sit->second.delsys))
			continue;

		sat_config_t satconfig = default_sat_config(sit->first);
		for (int i = 0; i < fenetwork::kInputs && !satconfig.configured; i++) {
			if (entry->sats[i] != fenetwork::kNoSat && entry->sats[i] == sit->first) {
				satconfig.diseqc = i;
				satconfig.configured = 1;
				configured = true;
			}
		}
		satmap.insert(satellite_pair_t(sit->first, satconfig));
	}
	if (configured)
		fe_config.diseqcType = DISEQC_1_0;
	fe->setMode(configured ? CFrontend::FE_MODE_INDEPENDENT : CFrontend::FE_MODE_UNUSED);
	INFO("network fe%d/%d: %s", fe->getAdapter(), fe->fenumber,
	     configured ? "set up from its entry" : "not used");
}

// Sets up every network tuner, each from the entry it belongs to.
void CFEManager::loadNetworkFrontends()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	std::vector<CFrontend *> fes;
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++)
		if (it->second->isNetwork())
			fes.push_back(it->second);

	network_entry.clear();
	const fenetwork::Assigned assigned = fenetwork::assign(network_entries, fes.size());
	if (!assigned.known)
		WARN("%zu network tuners for %zu entries, which belongs to which is not known",
		     fes.size(), network_entries.size());
	for (size_t i = 0; i < fes.size(); i++) {
		const int e = assigned.entry[i];
		if (assigned.known)
			network_entry[fes[i]] = e;
		loadNetworkSettings(fes[i], e < 0 ? NULL : &network_entries[e]);
	}
}

bool CFEManager::loadSettings()
{
	config_exist = true;
	configfile.clear();
	if (!configfile.loadConfig(FECONFIGFILE)) {
		WARN("%s not found", FECONFIGFILE);
		config_exist = false;
	}

	loadNetworkFrontends();
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (fe->isNetwork())
			continue;

		frontend_config_t & fe_config = fe->getConfig();
		INFO("load config for fe%d/%d", fe->getAdapter(), fe->fenumber);

		if (fe->hasSat())
			fe_config.diseqcType	= (diseqc_t) getConfigValue(fe, "diseqcType", NO_DISEQC);
		else
			fe_config.diseqcType	= NO_DISEQC;
		fe_config.diseqcRepeats		= getConfigValue(fe, "diseqcRepeats", 0);
		fe_config.motorRotationSpeed	= getConfigValue(fe, "motorRotationSpeed", 18);
		fe_config.highVoltage		= getConfigValue(fe, "highVoltage", 0);
		fe_config.uni_scr		= getConfigValue(fe, "uni_scr", 0);
		fe_config.uni_freq		= getConfigValue(fe, "uni_freq", 0);
		fe_config.uni_pin		= getConfigValue(fe, "uni_pin", 0);
		fe_config.diseqc_order		= getConfigValue(fe, "diseqc_order", UNCOMMITED_FIRST);
		fe_config.use_usals		= getConfigValue(fe, "use_usals", 0);
		fe_config.rotor_swap		= getConfigValue(fe, "rotor_swap", 0);
		fe_config.force_mode		= getConfigValue(fe, "force_mode", 0);
		fe_config.powered		= getConfigValue(fe, "powered", 0);

		fe->setRotorSatellitePosition(getConfigValue(fe, "lastSatellitePosition", 0));

		if (fe->isHybrid())
			fe->forceDelSys(fe_config.force_mode);

		fe->setMode(getConfigValue(fe, "mode", CFrontend::FE_MODE_INDEPENDENT));
		fe->setMaster(getConfigValue(fe, "master", 0));

		satellite_map_t & satmap = fe->getSatellites();
		satmap.clear();

		satellite_map_t &satlist = CServiceManager::getInstance()->SatelliteList();
		for(sat_iterator_t sit = satlist.begin(); sit != satlist.end(); ++sit)
		{
			if (!fe->supportsDelivery(sit->second.delsys))
				continue;

			t_satellite_position position = sit->first;
			sat_config_t satconfig = default_sat_config(position);

			satmap.insert(satellite_pair_t(position, satconfig));

			if(getSatelliteConfig(fe, satconfig))
				satmap[position] = satconfig; // overwrite if exist
			if (satconfig.use_in_scan)
				sit->second.use_in_scan = satconfig.use_in_scan;

		}
	}
	linkFrontends();
	return true;
}

void CFEManager::saveSettings(bool write)
{
	// settings put back from an archive wait for the restart that reads them
	coreapi::SettingsWrite may;
	if (write && !may.allowed())
	{
		printf("[femanager] settings are being put back, %s left alone\n", FECONFIGFILE);
		return;
	}
	if (femap.empty()) {
		WARN("frontend map is empty, skipping save of %s", FECONFIGFILE);
		return;
	}
	if (getOwnFrontendCount() == 0) {
		INFO("only network tuners, nothing to save in %s", FECONFIGFILE);
		return;
	}

	const bool have_existing_config =
		config_exist || access(FECONFIGFILE, F_OK) == 0;
	const ConfigDataMap existing_config = configfile.getConfigDataMap();
	const bool existing_modified = configfile.getModifiedFlag();
	std::set<unsigned short> current_frontend_keys;
	std::set<unsigned short> saved_frontend_keys;
	std::set<unsigned short> busy_frontend_keys;
	std::set<unsigned short> preserved_busy_frontend_keys;
	std::set<int> current_frontend_ids;
	std::set<int> saved_frontend_ids;
	std::set<int> busy_frontend_ids;
	std::set<int> preserved_busy_frontend_ids;
	bool has_configured_satellite = false;
	bool saved_has_configured_satellite = false;
	bool missing_saved_frontend = false;

	for (ConfigDataMap::const_iterator it = existing_config.begin();
	     it != existing_config.end(); ++it) {
		unsigned short frontend_key = 0;
		int frontend_id = -1;
		if (get_frontend_runtime_key_from_config_key(it->first, frontend_key))
			saved_frontend_keys.insert(frontend_key);
		else if (get_frontend_key_id(it->first, frontend_id))
			saved_frontend_ids.insert(frontend_id);
		else
			continue;

		if (has_suffix(it->first, "_satellites") &&
		    !it->second.empty()) {
			saved_has_configured_satellite = true;
		}
	}

	for (fe_open_state_iterator_t it = fe_open_state.begin();
	     it != fe_open_state.end(); ++it) {
		if (it->second != CFrontend::FE_OPEN_BUSY)
			continue;

		const unsigned short frontend_key = it->first;
		const int frontend_id = frontend_key & 0xFF;
		busy_frontend_keys.insert(frontend_key);
		busy_frontend_ids.insert(frontend_id);
	}

	configfile.clear();
	satellite_map_t &satlist = CServiceManager::getInstance()->SatelliteList();
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (fe->isNetwork()) {
			/* Nothing of it goes into the file. What stands there under its
			 * number is of a tuner of the box that is away, or was made by
			 * hand, and is kept like the setup of a busy one. */
			busy_frontend_keys.insert(get_frontend_runtime_key(fe));
			busy_frontend_ids.insert(fe->fenumber);
			continue;
		}
		frontend_config_t & fe_config = fe->getConfig();
		current_frontend_keys.insert(get_frontend_runtime_key(fe));
		current_frontend_ids.insert(fe->fenumber);

		INFO("fe%d/%d", fe->getAdapter(), fe->fenumber);

		setConfigValue(fe, "diseqcType", fe_config.diseqcType);
		setConfigValue(fe, "diseqcRepeats", fe_config.diseqcRepeats);
		setConfigValue(fe, "motorRotationSpeed", fe_config.motorRotationSpeed);
		setConfigValue(fe, "highVoltage", fe_config.highVoltage);
		setConfigValue(fe, "uni_scr", fe_config.uni_scr);
		setConfigValue(fe, "uni_freq", fe_config.uni_freq);
		setConfigValue(fe, "uni_pin", fe_config.uni_pin);
		setConfigValue(fe, "diseqc_order", fe_config.diseqc_order);
		setConfigValue(fe, "use_usals", fe_config.use_usals);
		setConfigValue(fe, "rotor_swap", fe_config.rotor_swap);
		setConfigValue(fe, "lastSatellitePosition", fe->getRotorSatellitePosition());
		setConfigValue(fe, "mode", fe->getMode());
		setConfigValue(fe, "master", fe->getMaster());
		setConfigValue(fe, "force_mode", fe_config.force_mode);
		setConfigValue(fe, "powered", fe_config.powered);

		std::vector<int> satList;
		satellite_map_t satellites = fe->getSatellites();
		for(sat_iterator_t sit = satellites.begin(); sit != satellites.end(); ++sit) {
			if (sit->second.configured) {
				has_configured_satellite = true;
				sat_iterator_t tit = satlist.find(sit->first);
				if (tit != satlist.end())
					sit->second.use_in_scan = tit->second.use_in_scan;
				satList.push_back(sit->first);
				setSatelliteConfig(fe, sit->second);
			}
		}
		configfile.setInt32Vector(get_frontend_satellites_key(get_config_adapter(fe),
								     fe->getNumber()),
					  satList);
		configfile.setInt32Vector(
			get_frontend_legacy_satellites_key(fe->getNumber()),
			satList);
	}

	for (std::set<unsigned short>::const_iterator it = saved_frontend_keys.begin();
	     it != saved_frontend_keys.end(); ++it) {
		if (current_frontend_keys.find(*it) != current_frontend_keys.end())
			continue;

		if (busy_frontend_keys.find(*it) != busy_frontend_keys.end()) {
			preserved_busy_frontend_keys.insert(*it);
			continue;
		}

		missing_saved_frontend = true;
		break;
	}

	for (std::set<int>::const_iterator it = saved_frontend_ids.begin();
	     !missing_saved_frontend && it != saved_frontend_ids.end(); ++it) {
		if (current_frontend_ids.find(*it) != current_frontend_ids.end())
			continue;

		if (busy_frontend_ids.find(*it) != busy_frontend_ids.end()) {
			preserved_busy_frontend_ids.insert(*it);
			continue;
		}

		missing_saved_frontend = true;
	}

	if (!preserved_busy_frontend_keys.empty() ||
	    !preserved_busy_frontend_ids.empty()) {
		INFO("preserving config for %zu busy or network frontends",
		     count_preserved_frontends(preserved_busy_frontend_keys,
						 preserved_busy_frontend_ids));
		preserve_frontend_config(configfile, existing_config,
					 preserved_busy_frontend_keys,
					 preserved_busy_frontend_ids,
					 has_configured_satellite);
	}

	if (write && configfile.getModifiedFlag()) {
		if (have_existing_config && missing_saved_frontend) {
			WARN("frontend set is incomplete, keeping existing %s",
			     FECONFIGFILE);
			restore_config_snapshot(configfile, existing_config,
					       existing_modified);
			return;
		}
		if (have_existing_config && saved_has_configured_satellite &&
		    !has_configured_satellite) {
			WARN("no configured satellites, keeping existing %s", FECONFIGFILE);
			restore_config_snapshot(configfile, existing_config,
					       existing_modified);
			return;
		}
		/* A save that did not land leaves the file as it was: whether there is
		   one is still what it was before. */
		if (configfile.saveConfig(FECONFIGFILE))
			config_exist = true;
		//configfile.setModifiedFlag(false);
	}
}

void CFEManager::copySettings(CFrontend * from, CFrontend * to)
{
	INFO("Copy settings fe %d -> fe %d", from->fenumber, to->fenumber);
	if ((to->config.diseqcType != DISEQC_UNICABLE &&
	     to->config.diseqcType != DISEQC_UNICABLE2) ||
	     to->getMode() == CFrontend::FE_MODE_LINK_LOOP)
		to->config.diseqcType = from->config.diseqcType;

	to->config.diseqcRepeats = from->config.diseqcRepeats;
	to->config.motorRotationSpeed = from->config.motorRotationSpeed;
	to->config.highVoltage = from->config.highVoltage;
	to->setSatellites(from->getSatellites());
}

void CFEManager::copySettings(CFrontend * fe)
{
	if (CFrontend::linked(fe->getMode())) {
		for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
			// a network tuner may have the number of a master that is away
			if (!it->second->isNetwork() && it->second->fenumber == fe->getMaster()) {
				copySettings(it->second, fe);
				break;
			}
		}
	} else if (fe->getMode() == CFrontend::FE_MODE_MASTER) {
		for (unsigned int i = 1; i < fe->linkmap.size(); i++) {
			CFrontend * lfe = fe->linkmap[i];
			copySettings(fe, lfe);
		}
	}
}

void CFEManager::linkFrontends(bool init)
{
	INFO("linking..");
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	enabled_count = 0;
	own_enabled_count = 0;
	unused_demux = 0;
	int demuxes[MAX_DMX_UNITS];
	for(unsigned i = 0; i < MAX_DMX_UNITS; i++)
		demuxes[i] = 0;
	demuxes[0] = 1;
	/* What the box says about its FBC tuners, before anything is tied to
	 * anything. A slot the box names a set for is one of them, and a box
	 * without them answers nothing here, so nothing below is done. */
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	if (init) {
		/* Every slot, unused ones too, and from an empty map: the position
		 * of a slot is counted by the slots of its set met before it, so a
		 * slot left out moves the roots, and a slot met twice is no root. */
		fbc->Clear();
		for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
			CFrontend * fe = it->second;
			fbc->Init(fe->fenumber, fe->hasSat() && !fe->isNetwork());
		}
	}
	/* before a loop link is made a slave below, and on every round, not
	 * only the first: a link whose setup changed has to move as well */
	routeFBC();
	fbc->PrintLinks();
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		int femode = fe->getMode();
		fe->slave = false;
		fe->have_loop = false;
		fe->have_rotor = false;
		fe->linkmap.clear();
		if (femode == CFrontend::FE_MODE_MASTER) {
			fe->linkmap.push_back(fe);
			/* fe is master, find all linked */
			for(fe_map_iterator_t it2 = femap.begin(); it2 != femap.end(); it2++) {
				CFrontend * fe2 = it2->second;
				if (!CFrontend::linked(fe2->getMode()))
					continue;
				if (fe2->getType() != fe->getType() || (fe2->getMaster() != fe->fenumber))
					continue;

				fe->linkmap.push_back(fe2);
				if (fe2->getMode() == CFrontend::FE_MODE_LINK_LOOP) {
					INFO("Frontend #%d: link to master %d as LOOP", fe2->fenumber, fe->fenumber);
					fe->have_loop = true;
				} else {
					INFO("Frontend #%d: link to master %d as TWIN", fe2->fenumber, fe->fenumber);
				}
			}
			frontend_config_t & fe_config = fe->getConfig();
			satellite_map_t &satellites = fe->getSatellites();
			for(sat_iterator_t sit = satellites.begin(); sit != satellites.end(); ++sit) {
				if (fe_config.use_usals || (sit->second.configured && (sit->second.motor_position || sit->second.use_usals))) {
					fe->have_rotor = true;
					break;
				}
			}
			INFO("Frontend #%d: is master, with loop: %s, with rotor: %s", fe->fenumber,
					fe->have_loop ? "yes" : "no", fe->have_rotor ? "yes" : "no");
		} else if (femode == CFrontend::FE_MODE_LINK_LOOP) {
			INFO("Frontend #%d: is LOOP, master %d", fe->fenumber, fe->getMaster());
			if (init)
				fe->setMasterSlave(true);
			//fe->slave = true;
		} else if (femode == CFrontend::FE_MODE_LINK_TWIN) {
			INFO("Frontend #%d: is TWIN, master %d", fe->fenumber, fe->getMaster());
		} else if (femode == CFrontend::FE_MODE_INDEPENDENT) {
			INFO("Frontend #%d: is independent", fe->fenumber);
		}
		/* An automatic FBC link only ever tunes from the input of a root
		 * that is already tuned to the band and polarisation it needs, so
		 * it leaves voltage, tone and DiSEqC to that root, as a loop link
		 * does. Set without setMasterSlave(), which would switch the
		 * voltage off on whatever input the link sees now. */
		if (isFBCAuto(fe))
			fe->slave = true;
		if (init && femode != CFrontend::FE_MODE_UNUSED)
			fe->Init();
		if (femode != CFrontend::FE_MODE_UNUSED)
		{
			enabled_count++;
			if (!fe->isNetwork())
				own_enabled_count++;
			if ((fe->fenumber + 1) < (int) MAX_DMX_UNITS)
				demuxes[fe->fenumber + 1] = 1;
		}
		else {	/* unused -> no need to keep open */
			fe->Close();
		}
	}
	for (unsigned i = 0; i < MAX_DMX_UNITS; i++) {
		if (demuxes[i] == 0) {
			unused_demux = i;
			INFO("pip demux: %d", unused_demux);
			break;
		}
	}
}

void CFEManager::Open()
{
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (!fe->Locked() && fe->getMode() != CFrontend::FE_MODE_UNUSED)
			fe->Open(true);
	}
}

void CFEManager::Open(int _fe)
{
	CFrontend * fe = getFE(_fe);
	if (!fe->Locked() && fe->getMode() != CFrontend::FE_MODE_UNUSED)
		fe->Open(true);
}

void CFEManager::Close()
{
	if (have_locked)
		return;

	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if(!fe->Locked())
			fe->Close();
		else
			if (unlockFrontend(fe, true))
				fe->Close();
	}
}

void CFEManager::Close(int _fe)
{
	CFrontend * fe = getFE(_fe);
	if (!fe->Locked())
		fe->Close();
	else
		if (unlockFrontend(fe, true))
			fe->Close();
}

CFrontend * CFEManager::getFE(int index)
{
	int i = 0;
	/* the naive approach of just returning "femap[index]" does not work, since
	 * the first frontend (index = 0) does not necessary live on adapter0/frontend0 */
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++)
	{
		if (index == i)
			return it->second;
		i++;
	}
	INFO("Frontend #%d not found", index);
	return NULL;
}

CFrontend::fe_open_result_t CFEManager::getFrontendOpenState(int adapter,
							      int number) const
{
	const unsigned short key = MAKE_FE_KEY(adapter, number);
	fe_open_state_iterator_t it = fe_open_state.find(key);
	if (it == fe_open_state.end())
		return CFrontend::FE_OPEN_ABSENT;

	return it->second;
}

bool CFEManager::feIsUnicable(CFrontend * fe)
{
	frontend_config_t & fe_config = fe->getConfig();
	return (fe_config.diseqcType == DISEQC_UNICABLE) ||
		(fe_config.diseqcType == DISEQC_UNICABLE2);
}

/* An FBC link that is tied to a root when it is allocated: one set up as
 * independent. A link set up as loop or twin is tied to its master by
 * routeFBC(), and a unicable link tunes for itself on the first input. */
bool CFEManager::isFBCAuto(CFrontend * fe)
{
	return CFBCTunerManager::getInstance()->IsFBCLink(fe->fenumber) &&
		fe->getMode() == CFrontend::FE_MODE_INDEPENDENT && !feIsUnicable(fe);
}

/* Whether a link is busy with something: locked by a recording or a stream,
 * tuned as the live tuner, or shown from by a PiP. A search for another
 * frontend locks these last two, but only while it runs. */
bool CFEManager::fbcInUse(CFrontend * fe)
{
#if ENABLE_PIP
	if (CZapit::getInstance()->PipShowsFrom(fe))
		return true;
#endif
	return fe->Locked() || (fe == livefe && fe->tuned);
}

/* The root a link is tied to and linked with, NULL where there is none. */
CFrontend * CFEManager::fbcRootOf(CFrontend * link)
{
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		if (fbc->IsLinkedTo(link->fenumber, it->second->fenumber))
			return it->second;
	}
	return NULL;
}

/* Whether a root may tune to a channel without taking the input away from a
 * link that is locked on it: what the root tunes decides the band and the
 * polarisation the whole input carries. A loop link of a master is checked
 * by getFrontend() itself; this is the same check for whatever is linked.
 * Live TV on a link does not hold the root, as it does not hold a master:
 * a zap that would move the root is one that moves live TV off the link. */
bool CFEManager::fbcLinksCanTune(CFrontend * root, CZapitChannel * channel)
{
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	if (!fbc->IsRoot(root->fenumber))
		return true;
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (fe == root || !fbc->IsLinkedTo(fe->fenumber, root->fenumber))
			continue;
		if (fe->Locked() && !loopCanTune(fe, channel)) {
			FEDEBUG("FBC: root %d is busy for link %d", root->fenumber, fe->fenumber);
			return false;
		}
	}
	return true;
}

/* Tie every FBC slot to where its setup says. A root keeps its own input; a
 * loop or twin link goes to its master where that is a root of its set, as
 * loop with the LNB left to the master, as twin with its own control; any
 * other link goes back to the first input, unlinked. An automatic link that is
 * busy keeps the root allocateFE() tied it to. */
void CFEManager::routeFBC()
{
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		int slot = fe->fenumber;
		if (!fbc->IsFBCTuner(slot))
			continue;
		if (fbc->IsRoot(slot)) {
			fbc->Connect(slot, slot);
			continue;
		}
		if (isFBCAuto(fe) && fbcInUse(fe) && fbcRootOf(fe))
			continue;
		int femode = fe->getMode();
		int master = fe->getMaster();
		if (CFrontend::linked(femode) && fbc->IsRoot(master) && fbc->IsSameSet(slot, master))
			fbc->Connect(slot, master, femode == CFrontend::FE_MODE_LINK_LOOP);
		else
			fbc->Disconnect(slot);
	}
}

/* Tie an automatic link to a root that carries the channel, before zapit
 * tunes it: a link tied only when it is locked has tuned on the wrong input
 * by then, and the live tuner is never locked at all. A link still tied to a
 * root that carries the channel stays where it is. */
void CFEManager::fbcTie(CFrontend * fe, CZapitChannel * channel, const std::vector<int> &scanned)
{
	if (!isFBCAuto(fe) || fe->Locked())
		return;

	CFrontend * cur = fbcRootOf(fe);
	if (cur && cur->tuned && !feIsUnicable(cur) &&
	    (cur->sameTsidOnid(channel->getTransponderId()) || loopCanTune(cur, channel)))
		return;

	CFrontend * root = findFBCRoot(fe, channel, scanned);
	if (root) {
		CFBCTunerManager::getInstance()->Connect(fe->fenumber, root->fenumber, true);
	} else {
		WARN("FBC: no root carries the channel for link %d", fe->fenumber);
	}
}

/* Untie an automatic link nobody uses any more, back to the first input. */
void CFEManager::fbcUntie(CFrontend * fe)
{
	if (!isFBCAuto(fe) || fbcInUse(fe))
		return;
	if (CFBCTunerManager::getInstance()->Disconnect(fe->fenumber))
		fe->tuned = false;
}

/* The root an FBC link tunes from for a channel. Only a root that is already
 * tuning is worth tying a link to: a root that is free will be tuned for
 * itself, and a link on it would take the input away from it rather than
 * share it. What the root is tuned to has to be something the link can
 * share, which is the same transponder, or a transponder the same input
 * carries - the same satellite, polarisation and band. */
CFrontend * CFEManager::findFBCRoot(CFrontend * link, CZapitChannel * channel, const std::vector<int> &scanned)
{
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	CFrontend * best = NULL;

	if (channel == NULL || !fbc->IsFBCLink(link->fenumber))
		return NULL;

	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * root = it->second;

		if (!fbc->IsRoot(root->fenumber))
			continue;
		if (!fbc->IsSameSet(root->fenumber, link->fenumber))
			continue;
		/* a root with its input to itself has nothing to share yet */
		if (!root->tuned)
			continue;
		if (std::find(scanned.begin(), scanned.end(), root->fenumber) != scanned.end())
			continue;
		/* a unicable root serves each tuner at an address of its own, and
		 * has nothing to share either */
		if (feIsUnicable(root))
			continue;
		if (root->sameTsidOnid(channel->getTransponderId())) {
			FEDEBUG("FBC: slot %d can share the transponder of root %d",
					link->fenumber, root->fenumber);
			return root;
		}
		/* the input carries this transponder as well as its own */
		if (loopCanTune(root, channel)) {
			FEDEBUG("FBC: root %d carries the transponder for slot %d",
					root->fenumber, link->fenumber);
			if (!best)
				best = root;
		}
	}
	return best;
}

/* compare polarization and band with fe values */
bool CFEManager::loopCanTune(CFrontend * fe, CZapitChannel * channel)
{
	if(!fe->hasSat())
		return true;

	if(fe->tuned && (fe->getCurrentSatellitePosition() != channel->getSatellitePosition()))
		return false;

	bool tp_band = ((int)channel->getFreqId()*1000 >= fe->lnbSwitch);
	uint8_t tp_pol = channel->polarization & 1;
	uint8_t fe_pol = fe->getPolarization() & 1;

	DBG("Check fe%d: locked %d pol:band %d:%d vs %d:%d (%d:%d)", fe->fenumber, fe->Locked(), fe_pol, fe->getHighBand(), tp_pol, tp_band, fe->getFrequency(), channel->getFreqId()*1000);
	if(!fe->tuned || (fe_pol == tp_pol && fe->getHighBand() == tp_band))
		return true;
	return false;
}

// Whether fe is in use by its setup and receives what the channel is sent by.
bool CFEManager::setUpFor(CFrontend * fe, CZapitChannel * channel)
{
	// frontend activ
	if (fe->getMode() == CFrontend::FE_MODE_UNUSED || CFrontend::linked(fe->getMode()))
	{
		FEDEBUG("frontend %d not activ, skipping...", fe->fenumber);
		return false;
	}

	// frontend can requested delivery system
	if (!fe->supportsDelivery(channel->delsys))
	{
		FEDEBUG("frontend %d not support delsys, skipping...", fe->fenumber);
		return false;
	}

	// frontend is hybrid, check if delivery system is forced by user
	if (fe->isHybrid() && fe->forcedDelivery(channel->delsys))
	{
		FEDEBUG("frontend %d not support delsys by user, skipping...", fe->fenumber);
		return false;
	}

	// frontend is sat, and requested position can be serviced
	const t_satellite_position satellitePosition = channel->getSatellitePosition();
	if (fe->hasSat() && !SAT_POSITION_CABLE(satellitePosition) && !SAT_POSITION_TERR(satellitePosition)) {
		satellite_map_t & satmap = fe->getSatellites();
		sat_iterator_t sit = satmap.find(satellitePosition);
		if ((sit == satmap.end()) || !sit->second.configured)
		{
			FEDEBUG("frontend %d not support requested satpos, skipping...", fe->fenumber);
			return false;
		}
	}
	return true;
}

/* pickIdleForStream and streamsToEndFor walk the frontends the same way,
   through fesearch::pickIdle and fesearch::streamsToEnd; a change to this
   walk has to be made in both too. */
CFrontend * CFEManager::getFrontend(CZapitChannel * channel, fenetwork::Among among, CFrontend ** left_out)
{
	CFrontend * retfe = NULL;
	std::vector<CFrontend *> silent;
	const std::vector<CFrontend *> fes = searchOrder(channel, among, silent);

	if (livefe && std::find(fes.begin(), fes.end(), livefe) != fes.end() && onTransponder(livefe, channel)) {
		if (!noSameFE) {
			FEDEBUG("live fe %d on the same TP", livefe->fenumber);
			return livefe;
		} else if (livefe->getChannelID() == channel->getChannelID()) {
			FEDEBUG("live fe %d on the same TP-SID", livefe->fenumber);
			return livefe;
		}
	}

	t_satellite_position satellitePosition = channel->getSatellitePosition();
	for (size_t n = 0; n < fes.size(); n++) {
		CFrontend * mfe = fes[n];

		if (!setUpFor(mfe, channel))
			continue;

		if (mfe->getMode() == CFrontend::FE_MODE_MASTER) {
			bool have_loop = mfe->have_loop;
			CFrontend * free_frontend = NULL;
			CFrontend * free_twin = NULL;
			bool loop_busy = false;
			for (unsigned int i = 0; i < mfe->linkmap.size(); i++) {
				CFrontend * fe = mfe->linkmap[i];
				FEDEBUG("Check fe%d: mode %d locked %d freq %d TP %" PRIx64 " - channel freq %d TP %" PRIx64, fe->fenumber, fe->getMode(),
						fe->Locked(), fe->getFrequency(), fe->getTsidOnid(), channel->getFreqId(), channel->getTransponderId());

				if(fe->Locked()) {
					if (mfe->have_rotor && (fe->getCurrentSatellitePosition() != satellitePosition)) {
						free_frontend = NULL;
						free_twin = NULL;
						break;
					}
					if (fe->tuned && fe->sameTsidOnid(channel->getTransponderId())) {
						if (!noSameFE) {
							FEDEBUG("fe %d on the same TP", fe->fenumber);
							return fe;
						} else if (fe->getChannelID() == channel->getChannelID()) {
							FEDEBUG("fe %d on the same TP-SID", fe->fenumber);
							return fe;
						}
					}
					if (!loop_busy && fe->getMode() != CFrontend::FE_MODE_LINK_TWIN) {
						if (have_loop && !loopCanTune(fe, channel)) {
							free_frontend = NULL;
							loop_busy = true;
						}
					}
				} else {
					if (fe->getMode() == CFrontend::FE_MODE_LINK_TWIN) {
						if (!free_twin)
							free_twin = fe;
					} else if(!loop_busy && !free_frontend) {
						free_frontend = fe;
					}
				}
			}
			/* the master tunes the input; links busy on it come first */
			if (free_frontend == mfe && !fbcLinksCanTune(mfe, channel))
				free_frontend = NULL;
			if (!free_frontend)
				free_frontend = free_twin;
			if (free_frontend && !retfe)
				retfe = free_frontend;
		}
		if (mfe->getMode() == CFrontend::FE_MODE_INDEPENDENT) {
			FEDEBUG("Check fe%d: mode %d locked %d freq %d TP %" PRIx64 " - channel freq %d TP %" PRIx64, mfe->fenumber, mfe->getMode(),
					mfe->Locked(), mfe->getFrequency(), mfe->getTsidOnid(), channel->getFreqId(), channel->getTransponderId());
			if(mfe->Locked()) {
				if (onTransponder(mfe, channel)) {
					if (!noSameFE) {
						FEDEBUG("fe %d on the same TP", mfe->fenumber);
						return mfe;
					} else if (mfe->getChannelID() == channel->getChannelID()) {
						FEDEBUG("fe %d on the same TP-SID", mfe->fenumber);
						return mfe;
					}
				}
			} else if(!retfe) {
				/* an FBC link is only worth taking where a root of its set
				 * can carry this transponder: without one its input is a
				 * root busy with something else, and tying it there would
				 * take that input away from what is already on it */
				if (isFBCAuto(mfe) && !findFBCRoot(mfe, channel)) {
					FEDEBUG("frontend %d: no FBC root to share, skipping...", mfe->fenumber);
					continue;
				}
				/* a root tunes its input for the links busy on it as well */
				if (!fbcLinksCanTune(mfe, channel)) {
					FEDEBUG("frontend %d: FBC links busy on its input, skipping...", mfe->fenumber);
					continue;
				}
				retfe = mfe;
			}
		}
	}
	FEDEBUG("Selected fe: %d", retfe ? retfe->fenumber : -1);
	for (size_t n = 0; n < silent.size() && !retfe && left_out; n++) {
		if (setUpFor(silent[n], channel)) {
			*left_out = silent[n];
			break;
		}
	}
	if (noSameFE && retfe)
		retfe->setChannelID(channel->getChannelID());
	return retfe;
}

#ifdef DYNAMIC_DEMUX
int CFEManager::getDemux(transponder_id_t id, int feNum)
{
	for (unsigned int i = feNum +1; i < dmap.size(); i++) {
		if((dmap[i].usecount == 0) || dmap[i].tpid == id)
			return i;
	}
	return 0;
}

bool CFEManager::lockDemux(int i, transponder_id_t id)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	if ((unsigned int) i < dmap.size()) {
		if ((dmap[i].usecount == 0) || (dmap[i].tpid == id)) {
			dmap[i].Lock(id);
			return true;
		}
		INFO("faled to lock demux %d (on tp %llx, new %llx)", i, dmap[i].tpid, id);
	}
	return false;
}

void CFEManager::unlockDemux(int i)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	if ((unsigned int) i < dmap.size())
		dmap[i].Unlock();
}

bool CFEManager::haveFreeDemux()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	for (unsigned int i = 1; i < dmap.size(); i++) {
		if (dmap[i].usecount == 0)
			return true;
	}
	return false;
}
#endif // DYNAMIC_DEMUX

CFrontend * CFEManager::allocateFE(CZapitChannel * channel, bool forrecord, fenetwork::Among among, CFrontend ** left_out)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	CZapit::getInstance()->GetConfig(zapitCfg);
	noSameFE = zapitCfg.noSameFE;

	if (forrecord)
		fedebug = 1;
	CFrontend * frontend = getFrontend(channel, among, left_out);
	if (frontend) {
		fbcTie(frontend, channel);
#ifdef DYNAMIC_DEMUX
		int dnum = getDemux(channel->getTransponderId(), frontend->getNumber());
		INFO("record dyn demux: %d", dnum);
		channel->setRecordDemux(dnum);
#ifdef ENABLE_PIP
		INFO("pip dyn demux: %d", dnum);
		channel->setPipDemux(dnum);
#endif
		INFO("stream dyn demux: %d", dnum);
		channel->setStreamDemux(dnum);
		if (forrecord && !dnum) {
			frontend = NULL;
		} else {
			cDemux::SetSource(dnum, frontend->fenumber);
		}
#else
		channel->setRecordDemux(frontend->fenumber+1);
#ifdef ENABLE_PIP
		channel->setPipDemux(frontend->fenumber+1);
#endif
		channel->setStreamDemux(frontend->fenumber+1);
#if HAVE_CST_HARDWARE
		/* I don't know if this check is necessary on cs, but it hurts on other hardware */
		if(femap.size() > 1)
#endif
			cDemux::SetSource(frontend->fenumber+1, frontend->fenumber);
#if ENABLE_PIP
		/* FIXME until proper demux management */
		if (unused_demux)
			channel->setPipDemux(unused_demux);
		INFO("pip demux: %d", channel->getPipDemux());
#endif
#endif

	}
	return frontend;
}

/* One view per frontend, in the order of frontends(), so the walk visits them
   as getFrontend does; a master lists the views of its links. A view is locked
   when the frontend's use count is above zero. For an FBC root the links tied
   to it with the link flag are in its view as well. */
void CFEManager::linkViews(std::vector<CFrontend *> &fes, std::vector<fesearch::FeView> &views)
{
	fes = frontends();
	std::map<CFrontend *, int> index;
	for (size_t i = 0; i < fes.size(); i++)
		index[fes[i]] = (int) i;

	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	views.assign(fes.size(), fesearch::FeView());
	for (size_t i = 0; i < fes.size(); i++) {
		CFrontend * fe = fes[i];
		fesearch::FeView &v = views[i];
		const int femode = fe->getMode();

		v.number = fe->fenumber;
		if (femode == CFrontend::FE_MODE_MASTER)
			v.mode = fesearch::FeView::Master;
		else if (femode == CFrontend::FE_MODE_INDEPENDENT)
			v.mode = fesearch::FeView::Independent;
		else
			v.mode = fesearch::FeView::Other;

		v.tunable = fe->reachable();
		v.locked = fe->Locked();
		v.is_twin = femode == CFrontend::FE_MODE_LINK_TWIN;
		v.have_loop = fe->have_loop;
		v.have_rotor = fe->have_rotor;
		if (v.mode == fesearch::FeView::Master) {
			for (unsigned int k = 0; k < fe->linkmap.size(); k++) {
				std::map<CFrontend *, int>::const_iterator li = index.find(fe->linkmap[k]);
				if (li != index.end())
					v.links.push_back(li->second);
			}
		}
		if (fbc->IsRoot(fe->fenumber)) {
			for (size_t j = 0; j < fes.size(); j++)
				if (j != i && fbc->IsLinkedTo(fes[j]->fenumber, fe->fenumber))
					v.fbc_links.push_back((int) j);
		}
	}
}

/* The same views with what the channel adds to them. What getFrontend asks
   the FBC tuner manager is in them as well: whether a root carries the input
   of an automatic link; the band of the links tied to a root fesearch weighs
   as fbcLinksCanTune does. */
void CFEManager::streamViews(CZapitChannel * channel, std::vector<CFrontend *> &fes,
			     std::vector<fesearch::FeView> &views, const std::vector<int> &scanned)
{
	linkViews(fes, views);

	const t_satellite_position pos = channel->getSatellitePosition();
	for (size_t i = 0; i < fes.size(); i++) {
		CFrontend * fe = fes[i];
		fesearch::FeView &v = views[i];

		v.usable = v.mode != fesearch::FeView::Other &&
			   fe->supportsDelivery(channel->delsys) &&
			   !(fe->isHybrid() && fe->forcedDelivery(channel->delsys));
		if (v.usable && fe->hasSat() && !SAT_POSITION_CABLE(pos) && !SAT_POSITION_TERR(pos)) {
			satellite_map_t & satmap = fe->getSatellites();
			sat_iterator_t sit = satmap.find(pos);
			v.usable = (sit != satmap.end()) && sit->second.configured;
		}

		v.same_pos = fe->getCurrentSatellitePosition() == pos;
		v.loop_can_tune = loopCanTune(fe, channel);
		if (v.mode != fesearch::FeView::Other)
			v.root_carries = !(isFBCAuto(fe) && !findFBCRoot(fe, channel, scanned));
	}
}

CFrontend * CFEManager::pickIdleForStream(CZapitChannel * channel, const std::vector<int> &held,
					  const std::vector<int> &scanned,
					  bool bind, bool lock, bool no_same_fe, bool own_only)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	std::vector<CFrontend *> fes;
	std::vector<fesearch::FeView> views;
	streamViews(channel, fes, views, scanned);
	for (size_t i = 0; i < fes.size(); i++) {
		if (std::find(held.begin(), held.end(), fes[i]->fenumber) != held.end())
			views[i].locked = true;
		if (own_only && fes[i]->isNetwork())
			views[i].usable = false;
	}

	const int got = fesearch::pickIdle(views);
	if (got < 0)
		return NULL;
	CFrontend * frontend = fes[got];
	if (!bind)
		return frontend;

	const fesearch::Binding b = fesearch::binding(frontend->fenumber);
	channel->setRecordDemux(b.demux);
	channel->setStreamDemux(b.demux);
#if HAVE_CST_HARDWARE
	if(femap.size() > 1)
#endif
		cDemux::SetSource(b.demux, b.source);
	if (no_same_fe)
		frontend->setChannelID(channel->getChannelID());
	/* TODO: an automatic FBC link is tied only where a stream hold locks its
	   frontend (kHoldLocksFrontend in zapit.cpp); with bind and no lock it
	   tunes untied, from the first root's input, and that root may retune
	   under it. */
	if (lock) {
		/* Tied before zapit tunes, as allocateFE ties it: a locked
		   frontend is never tied, and the last unlock unties it. */
		fbcTie(frontend, channel, scanned);
		lockFrontend(frontend);
	}
	return frontend;
}

bool CFEManager::networkReceives(CZapitChannel * channel)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++)
		if (it->second->isNetwork() && it->second->receives(channel->getTransponderId()))
			return true;
	return false;
}

void CFEManager::releaseIdleNetwork(const FrontendUsers &users, int64_t now_ms)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (!fe->isNetwork())
			continue;
		fenetwork::NetUse use;
		use.picture = fe == users.picture;
		use.testing = fe == users.testing;
		use.pip = std::find(users.pips.begin(), users.pips.end(), fe) != users.pips.end();
		use.streamed = std::find(users.streams.begin(), users.streams.end(), fe) != users.streams.end();
		use.scanning = users.scanning;
		use.locked = fe->Locked();
		use.starting = users.starting || recording_starts > 0;
		use.tunes = fe->getTuneCount();

		fenetwork::NetIdle &idle = network_idle[fe];
		if (idle.due(use, now_ms) && fe->release()) {
			INFO("network fe%d/%d is not used any more, given back", fe->getAdapter(), fe->fenumber);
			idle.released();
		}
	}
}

void CFEManager::followNetworkDevices(bool awake, const FrontendUsers &users, std::vector<CFrontend *> &went)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	if (users.scanning || users.starting || recording_starts > 0)
		return;
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if (!fe->deviceGone())
			continue;
		if (!fe->standby) {
			INFO("network fe%d/%d is gone, its client has ended", fe->getAdapter(), fe->fenumber);
			fe->Close();
			went.push_back(fe);
		} else if (awake && fe->getMode() != CFrontend::FE_MODE_UNUSED && fe->Open(true) == CFrontend::FE_OPEN_OK)
			INFO("network fe%d/%d is there again", fe->getAdapter(), fe->fenumber);
	}
}

fesearch::StreamsToEnd CFEManager::streamsToEndFor(CZapitChannel * channel,
						 const std::vector<CFrontend *> &stream_fes,
						 CFrontend * live, const std::vector<CFrontend *> &pip_fes,
						 bool holds_lock, bool no_same_fe, bool own_only)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	std::vector<CFrontend *> fes;
	std::vector<fesearch::FeView> views;
	streamViews(channel, fes, views, std::vector<int>());

	std::vector<fesearch::Use> use(fes.size());
	for (size_t i = 0; i < fes.size(); i++) {
		CFrontend * fe = fes[i];
		const bool left_out = own_only && fe->isNetwork();
		if (left_out)
			views[i].usable = false;
		fesearch::Use &u = use[i];
		u.streams = (int) std::count(stream_fes.begin(), stream_fes.end(), fe);
		u.kept = std::find(pip_fes.begin(), pip_fes.end(), fe) != pip_fes.end() ||
			 fesearch::keptBy(fe->usecount, u.streams, holds_lock);
		u.live = fe == live && !left_out; // the live one is shared even where it is not usable
		const transponder_id_t tpid = channel->getTransponderId();
		u.on_tp = fe->tuned && (fe->isNetwork() ? fe->receives(tpid) : fe->getTsidOnid() == tpid);
		u.same_service = fe->getChannelID() == channel->getChannelID();
	}
	return fesearch::streamsToEnd(views, use, live != NULL, no_same_fe);
}

std::vector<int *> CFEManager::useCounts(const std::vector<CFrontend *> &fes)
{
	std::vector<int *> counts;
	for (size_t i = 0; i < fes.size(); i++)
		counts.push_back(&fes[i]->usecount);
	return counts;
}

std::vector<CFrontend *> CFEManager::frontends()
{
	std::vector<CFrontend *> fes, network;
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++)
		(it->second->isNetwork() ? network : fes).push_back(it->second);
	fes.insert(fes.end(), network.begin(), network.end());
	return fes;
}

std::vector<CFrontend *> CFEManager::searchOrder(CZapitChannel * channel, fenetwork::Among among, std::vector<CFrontend *> &silent)
{
	std::vector<CFrontend *> by_number, fes;
	std::vector<fenetwork::Tuner> tuners;
	for (fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		fenetwork::Tuner t;
		t.network = fe->isNetwork();
		t.reachable = fe->reachable();
		t.locked = fe->Locked();
		t.on_tp = fe->receives(channel->getTransponderId());
		if (t.network && among == fenetwork::AllTuners && !t.reachable && !t.locked)
			silent.push_back(fe);
		tuners.push_back(t);
		by_number.push_back(fe);
	}
	const std::vector<int> order = fenetwork::order(tuners, among);
	for (size_t i = 0; i < order.size(); i++)
		fes.push_back(by_number[order[i]]);
	return fes;
}

bool CFEManager::onTransponder(CFrontend * fe, CZapitChannel * channel)
{
	const transponder_id_t tpid = channel->getTransponderId();
	return fe->tuned && (fe->isNetwork() ? fe->receives(tpid) : fe->sameTsidOnid(tpid));
}

CFrontend * CFEManager::zapFrontendFor(CZapitChannel * channel, const std::vector<CFrontend *> &keep, bool settings)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	if (settings)
		CZapit::getInstance()->GetConfig(zapitCfg);
	noSameFE = CZapit::getInstance()->NoSameFE();
	fedebug = 0;

	// getFrontend as allocateFE runs it, under the lock taken above.
	struct Walk
	{
		CFEManager *fem;
		CZapitChannel *channel;
		CFrontend *operator()() { return fem->getFrontend(channel); }
	} walk = { this, channel };
	return fesearch::pickKept(frontends(), useCounts(keep), walk);
}

CFrontend * CFEManager::recordFrontend(CZapitChannel * channel, CFrontend * chosen)
{
#ifdef DYNAMIC_DEMUX
	(void) channel;
	return chosen;
#else
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	return fesearch::boundTo(channel->getRecordDemux(), chosen, frontends());
#endif
}

bool CFEManager::mayTurnDish(CFrontend * fe, CZapitChannel * channel)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	CFrontend * dish = fesearch::dishOf(fe, frontends(), CFrontend::linked(fe->getMode()));
	satellite_map_t & satmap = dish->getSatellites();
	sat_iterator_t sit = satmap.find(channel->getSatellitePosition());
	const bool listed = sit != satmap.end();
	return fesearch::turnsDish(dish->have_rotor, dish->getConfig().use_usals, listed,
				   listed ? sit->second.motor_position : 0, listed && sit->second.use_usals);
}

void CFEManager::keepForZap(const std::vector<CFrontend *> &keep)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	if (fesearch::raiseKept(useCounts(keep)))
		have_locked = true;
}

void CFEManager::releaseKept(const std::vector<CFrontend *> &keep)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	const std::vector<int *> all = useCounts(frontends());
	have_locked = fesearch::releaseKept(useCounts(keep), std::vector<const int *>(all.begin(), all.end()));
}

void CFEManager::holdLiveForStream(CFrontend * live, CZapitChannel * channel, bool lock)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
#ifndef DYNAMIC_DEMUX
	/* For the live channel these are the demuxes its zap set already; for
	   another channel on the live transponder the record demux is the one
	   its PAT and PMT are read through. */
	const fesearch::Binding b = fesearch::binding(live->fenumber);
	channel->setRecordDemux(b.demux);
	channel->setStreamDemux(b.demux);
#if HAVE_CST_HARDWARE
	if(femap.size() > 1)
#endif
		cDemux::SetSource(b.demux, b.source);
#else
	(void) channel;
#endif
	if (lock)
		lockFrontend(live);
}

void CFEManager::setLiveFE(CFrontend * fe)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	CFrontend * oldfe = livefe;
	livefe = fe; 
	/* an automatic FBC link that live TV leaves, and nothing else holds */
	if (oldfe && oldfe != fe)
		fbcUntie(oldfe);
#if HAVE_CST_HARDWARE
	if(femap.size() > 1)
#endif
		cDemux::SetSource(0, livefe->fenumber);
}

bool CFEManager::canTune(CZapitChannel * channel, fenetwork::Among among)
{
	fedebug = 0;
	CFrontend * fe = getFrontend(channel, among);
	return (fe != NULL);
}

bool CFEManager::scans(CFrontend * fe, t_satellite_position satellitePosition)
{
	delivery_system_t delsys = UNKNOWN_DS;
	if (SAT_POSITION_CABLE(satellitePosition))
		delsys = ALL_CABLE;
	if (SAT_POSITION_TERR(satellitePosition))
		delsys = ALL_TERR;

	if ((fe->hasCable() && SAT_POSITION_CABLE(satellitePosition) && !fe->forcedDelivery(delsys)) ||
	    (fe->hasTerr() && SAT_POSITION_TERR(satellitePosition) && !fe->forcedDelivery(delsys)))
		return fe->getMode() != CFrontend::FE_MODE_UNUSED;
	if (!fe->hasSat() || fe->getMode() == CFrontend::FE_MODE_UNUSED || CFrontend::linked(fe->getMode()))
		return false;
	/* a scan tunes for itself, and nothing is tuned to share from
	 * yet: only a root has an input of its own to scan with */
	CFBCTunerManager *fbc = CFBCTunerManager::getInstance();
	if (fbc->IsFBCTuner(fe->fenumber) && !fbc->IsRoot(fe->fenumber)) {
		INFO("frontend %d: FBC link, no input of its own to scan with", fe->fenumber);
		return false;
	}
	satellite_map_t & satmap = fe->getSatellites();
	sat_iterator_t sit = satmap.find(satellitePosition);
	return (sit != satmap.end()) && sit->second.configured;
}

CFrontend * CFEManager::getScanFrontend(t_satellite_position satellitePosition, CFrontend ** left_out,
					const std::vector<CFrontend *> * among)
{
	/* Not every build counts a stream's hold as a use of its frontend
	   (kHoldLocksFrontend in zapit.cpp). */
	void *streams[16];
	const size_t held = streamhold::held(streams, sizeof(streams) / sizeof(streams[0]));

	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	std::vector<CFrontend *> fes;
	std::vector<fesearch::FeView> views;
	linkViews(fes, views);
	CFrontend * silent = NULL;
	for (size_t n = 0; n < fes.size(); n++) {
		views[n].usable = scans(fes[n], satellitePosition) &&
				  (!among || std::find(among->begin(), among->end(), fes[n]) != among->end());
		if (std::find(streams, streams + held, (void *) fes[n]) != streams + held)
			views[n].locked = true;
		// where nobody answers for a network tuner, every tune would run into its timeout
		if (views[n].usable && !views[n].tunable && !silent)
			silent = fes[n];
	}
	const int got = fesearch::pickScan(views);
	CFrontend * frontend = got < 0 ? NULL : fes[got];
	INFO("Selected fe: %d", frontend ? frontend->fenumber : -1);
	if (!frontend && silent && left_out)
		*left_out = silent;
	return frontend;
}

std::vector<CFrontend *> CFEManager::scanTakes(CFrontend * fe)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);

	std::vector<CFrontend *> fes, taken;
	std::vector<fesearch::FeView> views;
	linkViews(fes, views);
	const std::vector<int> on = fesearch::sharedInput(views, std::find(fes.begin(), fes.end(), fe) - fes.begin());
	for (size_t i = 0; i < on.size(); i++)
		taken.push_back(fes[on[i]]);
	return taken;
}

void CFEManager::beginRecordingStart()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	recording_starts++;
}

void CFEManager::endRecordingStart()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	if (recording_starts > 0)
		recording_starts--;
}

bool CFEManager::recordingStarting()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	return recording_starts > 0;
}

bool CFEManager::lockFrontend(CFrontend * frontend, CZapitChannel * channel)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	frontend->Lock();
	have_locked = true;

	if (channel) {
#ifdef DYNAMIC_DEMUX
		int di = channel->getRecordDemux();
		if ((unsigned int) di < dmap.size())
			dmap[di].Lock(channel->getTransponderId());
#endif
	}
	return true;
}

bool CFEManager::unlockFrontend(CFrontend * frontend, bool unlock_demux)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	have_locked = false;
	frontend->Unlock();
	/* the one that lets go of an automatic FBC link last unties it, unless
	 * it is still the live tuner; a link set up as loop or twin stays */
	fbcUntie(frontend);
	if (unlock_demux) {
#ifdef DYNAMIC_DEMUX
		for (unsigned int i = 1; i < dmap.size(); i++) {
			if(dmap[i].tpid == frontend->getTsidOnid()) {
				dmap[i].Unlock();
				break;
			}
		}
#endif
	}
	for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
		CFrontend * fe = it->second;
		if(fe->Locked()) {
			have_locked = true;
			break;
		}
	}
	return true;
}

// FIXME
bool CFEManager::haveFreeFrontend()
{
	if(have_locked) {
		CFrontend * fe = getFE(0);
		if((mode == FE_MODE_TWIN) || (fe->getInfo()->type != FE_QPSK)) {
			for(fe_map_iterator_t it = femap.begin(); it != femap.end(); it++) {
				fe = it->second;
				INFO("check %d: locked %d", fe->fenumber, fe->Locked());
				if(!fe->Locked())
					return true;
			}
		}
		return false;
	}
	return true;
}

int CFEManager::getEnabledCount()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	return enabled_count;
}

int CFEManager::getOwnEnabledCount()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex);
	return own_enabled_count;
}
