/*
 * systemsource_real.cpp - system facts read from the running box
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions)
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

#include <config.h>

#include "coreapi/base/bootmode.h"
#include "coreapi/base/deps.h"
#include "coreapi/box/proc_internal.h"

#include <stdio.h>
#include <string.h>

#include <set>
#include <string>
#include <vector>

#include <sys/statfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <configfile.h>
#include <cs_api.h>
#include <driver/rcinput.h>
#include <global.h>
#include <hardware/ca.h>
#include <hardware_caps.h>
#include <system/helpers.h>
#include <system/supportinfo.h>
#include <system/sysload.h>
#include <zapit/capmt.h>
#include <zapit/femanager.h>
#include <zapit/zapit.h>

namespace coreapi
{

namespace
{

/* Read once and kept. The image cannot be replaced under a running process:
   writing this file is part of an update and an update restarts the box. A file
   edited by hand is picked up at the next start. */
std::string readImageVersion()
{
	CConfigFile version('\t');
	if (!version.loadConfig(IMAGE_VERSION_FILE))
		return std::string();
	return version.getString("imageversion", "");
}

const std::string &imageVersion()
{
	static const std::string held = readImageVersion();
	return held;
}

// Read once: the system under a running program does not change.
const std::string &osName()
{
	static const std::string held = system::internal::readOsName();
	return held;
}

// Its own translation unit, so that the hardware library and the channel stack
// are only pulled in by a binary that installs this.
/* Read once and kept: the line cannot change after the box has started. */
bool pipBootModeOk()
{
	static const bool held = []()
	{
#if BOXMODEL_HD51 || BOXMODEL_BRE2ZE4K || BOXMODEL_H7
		const bool has_modes = true;
#else
		const bool has_modes = false;
#endif
		char line[4096] = "";
		bool readable = false;
		if (has_modes)
		{
			FILE *f = fopen("/proc/cmdline", "r");
			if (f != NULL)
			{
				readable = fgets(line, sizeof(line), f) != NULL;
				fclose(f);
			}
		}
		return bootModeAllowsPip(has_modes, readable, line);
	}();
	return held;
}

/* How busy the processors were over the five seconds the program last
   measured in the background, the reading its own information screen draws:
   answering a request is not part of that time and waits for nothing. Before
   the first such reading, shortly after the start, the load over the moment
   of asking. */
int loadPercent()
{
	const int per_mille = cSysLoad::lastLoad();
	if (per_mille < 0)
		return system::internal::cpuLoadPercent();
	const int percent = (per_mille + 5) / 10;
	return percent > 100 ? 100 : percent;
}

class RealSystemSource : public SystemSource
{
	public:
		Status boxInfo(BoxInfo &out) const
		{
			hw_caps_t *caps = get_hwcaps();
			if (!caps)
				return Status::Internal;

			/* The vendor of one family is reported under the abbreviation
			   rather than the name it was sold under. Kept here rather than at
			   the answer, so every reader of the box name gets the same one;
			   the web pages match on the short form. */
			out.vendor = caps->boxvendor;
			if (out.vendor == "Coolstream")
				out.vendor = "CST";

			out.model = caps->boxname;
			// One model was sold in a single and a twin tuner version under one
			// name, and only the number of tuners tells them apart. Counted per
			// call rather than once, because the count is a map size and the
			// tuners are found after this layer is installed.
			if (out.model == "Neo" &&
			    CFEManager::getInstance()->getFrontendCount() > 1)
				out.model = "Neo Twin";

			out.chipset = caps->boxarch;
			out.image_version = imageVersion();

			// The three below are one system call each. Uptime has to be read
			// every time by what it means, and a box can be renamed while it
			// runs, so neither of those is worth keeping.
			struct utsname sys;
			if (uname(&sys) == 0)
			{
				out.kernel = sys.release;
				out.machine = sys.machine;
			}

			// The name is truncated rather than terminated when it does not
			// fit, so the end is put there rather than trusted.
			char host[256];
			if (gethostname(host, sizeof(host)) == 0)
			{
				host[sizeof(host) - 1] = 0;
				out.hostname = host;
			}

			struct sysinfo si;
			if (::sysinfo(&si) == 0)
				out.uptime = (time_t) si.uptime;

			/* Read through the program's own reader rather than through a
			   second one written here. Free memory there counts what the
			   buffers and the cache are holding, which is memory a program
			   asking for some would get. The reader's unit is kilobytes,
			   multiplied out into bytes here. */
			unsigned long ram_total = 0;
			unsigned long ram_free = 0;
			if (get_mem_usage(ram_total, ram_free))
			{
				out.memory_total = (unsigned long long) ram_total * 1024;
				out.memory_free = (unsigned long long) ram_free * 1024;
			}

			/* The root filesystem, which on the smallest box is the whole of
			   what an image has to fit in and is the first thing an image runs
			   out of. Free is the blocks the filesystem reports as available
			   rather than all it has unallocated, which is how the mount list
			   counts (coreapi/storage.cpp), so the two count one filesystem
			   the same way. */
			struct statfs root;
			if (::statfs("/", &root) == 0 && root.f_blocks > 0 && root.f_bsize > 0)
			{
				out.root_total = (unsigned long long) root.f_blocks * (unsigned long long) root.f_bsize;
				out.root_free = (unsigned long long) root.f_bavail * (unsigned long long) root.f_bsize;
			}

			// the readers of the process list's module, which a case can point at a tree
			system::internal::readCpu(out.cpu_model, out.cpu_cores);
			out.cpu_load_percent = loadPercent();
			system::internal::readLoad(out.load_average, out.processes_running, out.processes_total);
			out.temperature_known = system::internal::readTemperature(out.temperature);
			out.os_name = osName();

			// what the box's own information screen shows
			CSupportInfo &support = CSupportInfo::getInstance();
			out.homepage = support.getHomepage();
			out.docs = support.getDocs();
			out.forum = support.getForum();
			out.copyright = support.getCopyright();

			return Status::Ok;
		}

		/* Read in process, as the channel source beside this one does, and not
		   over the channel daemon's socket. It is the same value the daemon
		   answers a request with, read out of the same place, so the socket
		   would only add a round trip that has to be given a ceiling and an
		   answer that cannot say whether it failed. */
		Status volume(int &out) const
		{
			CZapit *zapit = CZapit::getInstance();
			if (!zapit)
				return Status::Internal;
			out = zapit->GetVolume();
			return Status::Ok;
		}

		/* The flag the mute command leaves behind, and not the decoder's. The
		   two part on a box muting over the television link and on a build
		   whose decoder has no flag to write, and there the decoder answers
		   sound that is on while the box draws the mute icon. */
		Status muted(bool &out) const
		{
			out = audioMuted();
			return Status::Ok;
		}

		/* The three below cannot fail. Both of the things they ask answer out
		   of memory they already hold, with no device opened and nothing
		   waited on, which is what lets a display that redraws every second
		   ask for them. They still report, because a seam whose answer is a
		   bare value leaves an implementation that cannot read with nothing to
		   say but a plausible number. */
		Status ciSlotCount(unsigned &out) const
		{
			out = (unsigned) cCA::GetInstance()->GetNumberCISlots();
			return Status::Ok;
		}

		/* Asked of the module's own ready flag, which the layer holding the
		   slot keeps up to date. A slot number the box does not have finds no
		   slot and answers no module. */
		Status ciModulePresent(unsigned slot, bool &out) const
		{
			out = cCA::GetInstance()->ModulePresent(CA_SLOT_TYPE_CI, slot);
			return Status::Ok;
		}

		/* What the channel stack decided when it last tuned, and not a setting:
		   the box may be set to use a module and still be descrambling some
		   other way on a channel the module carries nothing for. */
		Status ciInUse(bool &out) const
		{
			out = CCamManager::getInstance()->getUseCI();
			return Status::Ok;
		}
		Status capabilities(BoxCapabilities &out) const
		{
			hw_caps_t *caps = get_hwcaps();
			if (!caps)
				return Status::Internal;
			out.can_ar_14_9 = caps->can_ar_14_9;
			out.can_cec = caps->can_cec;
			out.can_cpufreq = caps->can_cpufreq;
			out.can_pip = caps->can_pip;
			out.can_ps_14_9 = caps->can_ps_14_9;
			out.can_shutdown = caps->can_shutdown;
			out.display_can_deepstandby = caps->display_can_deepstandby;
			out.display_can_set_brightness = caps->display_can_set_brightness;
			out.display_has_statusline = caps->display_has_statusline;
			out.display_type = caps->display_type;
			out.display_xres = caps->display_xres;
			out.has_button_timer = caps->has_button_timer;
			out.display_has_colon = caps->display_has_colon;
			out.has_button_vformat = caps->has_button_vformat;
			out.has_fan = caps->has_fan;
			out.has_HDMI = caps->has_HDMI;
			out.has_HDMI_input = caps->has_HDMI_input;
			out.has_SCART = caps->has_SCART;
			out.has_SCART_input = caps->has_SCART_input;
			out.pip_devs = caps->pip_devs;
			out.display_scroll_repeats = file_exists("/proc/stb/lcd/scroll_repeats");
			out.video_zapmode = file_exists("/proc/stb/video/zapmode");
#if BOXMODEL_VUPLUS_ARM
			out.video_hdmi_colorimetry = file_exists("/proc/stb/video/hdmi_colorspace");
#else
			out.video_hdmi_colorimetry = file_exists("/proc/stb/video/hdmi_colorimetry");
#endif
			out.board_revision = cs_get_revision();
			out.pip_boot_mode_ok = pipBootModeOk();
#if BOXMODEL_VUPLUS_ALL
			out.ci_extended = 1;
#else
			out.ci_extended = 0;
#endif
#ifdef IOC_IR_SET_PRI_PROTOCOL
			out.rc_hw_select = 1;
#else
			out.rc_hw_select = 0;
#endif
#if BOXMODEL_CST_HD1
			out.has_scart_osd_fix = 1;
#else
			out.has_scart_osd_fix = 0;
#endif
			out.frontend_count = CFEManager::getInstance()->getFrontendCount();
			return Status::Ok;
		}

		// The test the program's own start applies.
		Status parentalLocked(bool &out) const
		{
			out = access(NEUTRINO_PARENTALLOCKED_FILE, R_OK) == 0;
			return Status::Ok;
		}

		/* Same test the disk menu applies: the kernel lists the file system
		   and a mkfs for it is on the path. */
		Status formatTools(std::vector<std::string> &out) const
		{
			static const char *const tools[][2] = {
				{ "ext4",  "mkfs.ext4" },
				{ "ext3",  "mkfs.ext3" },
				{ "ext2",  "mkfs.ext2" },
				{ "f2fs",  "mkfs.f2fs" },
				{ "vfat",  "mkfs.vfat" },
				{ "exfat", "mkfs.exfat" },
				{ "xfs",   "mkfs.xfs" }
			};

			FILE *f = fopen("/proc/filesystems", "r");
			if (!f)
				return Status::Internal;
			std::set<std::string> kernel;
			char line[128]; // lines are shorter
			while (fgets(line, sizeof(line), f))
			{
				size_t l = strlen(line);
				if (l > 0)
					line[l - 1] = 0;
				// "nodev" lines carry a tab before the name, the others start with one
				char *tab = strchr(line, '\t');
				if (tab)
					kernel.insert(std::string(tab + 1));
			}
			fclose(f);

			out.clear();
			for (size_t i = 0; i < sizeof(tools) / sizeof(tools[0]); i++)
			{
				if (kernel.find(tools[i][0]) == kernel.end())
					continue;
				if (!find_executable(tools[i][1]).empty())
					out.push_back(tools[i][0]);
			}
			return Status::Ok;
		}
};

RealSystemSource g_real_system;

} // anonymous namespace

void installRealSystemSource() { setSystemSource(&g_real_system); }

} // namespace coreapi
