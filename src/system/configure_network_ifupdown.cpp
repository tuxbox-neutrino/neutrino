/*
 * Network configuration through /etc/network/interfaces, ifup and ifdown
 *
 * (C) 2003 by thegoodguy <thegoodguy@berlios.de>
 * (C) 2011 Stefan Seyfried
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
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include <config.h>
#include <cstdio>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "configure_network.h"
#include <lib/libnet/libnet.h>             /* netSetNameserver */
#include <lib/libnet/network_interfaces.h> /* getInetAttributes, setInetAttributes */
#include <fstream>
#include <system/helpers.h>
#include "wpa_client.h"                    /* WPA_CONFIG */

#ifndef ENABLE_IWD
/* the networks are wpa_supplicant's, chosen in the wireless menu; its config
 * needs the control socket for that menu and has to let it store networks.
 * A network that names neither an SSID nor a BSSID, as in the config of the
 * wpa_supplicant package, stands for any open network in reach: left out, so
 * that the box connects to nothing but what was chosen */
static bool prepareWpaConfig()
{
	std::string s, old, conf, network;
	bool ctrl = false, update = false, named = false;
	std::ifstream in(WPA_CONFIG);
	while (in.is_open() && getline(in, s))
	{
		old += s + "\n";
		std::string untrimmed = s;
		const std::string line = trim(untrimmed);
		if (!network.empty() || line == "network={")
		{
			network += s + "\n";
			if (line.compare(0, 5, "ssid=") == 0 || line.compare(0, 6, "bssid=") == 0)
				named = true;
			if (line == "}")
			{
				if (named)
					conf += network;
				network.clear();
				named = false;
			}
			continue;
		}
		if (s.compare(0, 15, "ctrl_interface=") == 0)
			ctrl = true;
		else if (s.compare(0, 14, "update_config=") == 0)
		{
			update = true;
			s = "update_config=1";
		}
		conf += s + "\n";
	}
	in.close();
	conf += network;
	if (!update)
		conf = "update_config=1\n" + conf;
	if (!ctrl)
		conf = "ctrl_interface=/var/run/wpa_supplicant\n" + conf;
	/* the passphrases in the file are for root only */
	if (conf == old)
	{
		if (chmod(WPA_CONFIG, 0600) < 0)
			perror(WPA_CONFIG);
		return true;
	}

	CAtomicFileWriter out(WPA_CONFIG, 0600);
	if (!out.file())
		return false;
	fputs(conf.c_str(), out.file());
	return out.commit();
}
#endif

bool CNetworkConfig::canConfigure(void)
{
#ifdef ENABLE_IWD
	/* iwd brings its interfaces up and runs DHCP on them itself */
	if (wireless)
		return false;
#endif
	return !systemManaged();
}

bool CNetworkConfig::hasAutomaticStart(void)
{
	return true;
}

void CNetworkConfig::backendRead(void)
{
	inet_static = getInetAttributes(ifname, automatic_start, address, netmask, broadcast, gateway);
	/* without an entry yet: offer the automatic start, or the interface
	 * would stay down after the next start of the box */
	if (!hasInterface(ifname))
		automatic_start = true;
}

bool CNetworkConfig::backendHasSetup(void)
{
	return hasInterface(ifname);
}

bool CNetworkConfig::backendCommit(bool modified, bool nameserver_changed, bool start)
{
	bool ok = true;
	if (modified)
	{
		ok = addLoopbackDevice("lo", true);
		if (inet_static)
		{
			if (validAddress(address) && validAddress(netmask) && (gateway.empty() || validAddress(gateway)))
				ok = setStaticAttributes(ifname, automatic_start, address, netmask, broadcast, gateway, wireless) && ok;
			else
			{
				printf("CNetworkConfig::commitConfig: invalid address, %s not written\n", ifname.c_str());
				ok = false;
			}
		}
		else
			ok = setDhcpAttributes(ifname, automatic_start, wireless) && ok;
		if (!ok)
			printf("CNetworkConfig::commitConfig: /etc/network/interfaces not written\n");
	}
#ifndef ENABLE_IWD
	if (wireless && (modified || start))
		ok = prepareWpaConfig() && ok;
#else
	(void)start;
#endif
	if (nameserver_changed && (nameserver.empty() || validAddress(nameserver)))
		netSetNameserver(nameserver);
	return ok;
}

void CNetworkConfig::startNetwork(void)
{
	std::string ifup = find_executable("ifup");
	if (ifup.empty())
	{
		printf("CNetworkConfig::startNetwork: ifup not found\n");
		return;
	}
	if (!validInterface(ifname))
		return;

	my_system(2, ifup.c_str(), ifname.c_str());

	if (!inet_static)
		readAssigned();
}

void CNetworkConfig::stopNetwork(void)
{
	std::string ifdown = find_executable("ifdown");
	if (ifdown.empty())
	{
		printf("CNetworkConfig::stopNetwork: ifdown not found\n");
		return;
	}
	if (!validInterface(ifname))
		return;

#ifndef ENABLE_IWD
	/* ifdown asks the DHCP client to give the address back and to end at the
	 * same moment, and the client may end first. And it does nothing for an
	 * interface that ifup could not start. That is how a wireless one without
	 * a network ends up, and the wireless menu has started the client then */
	CWpaClient::stopDhcp(ifname);
#endif
	my_system(2, ifdown.c_str(), ifname.c_str());
}
