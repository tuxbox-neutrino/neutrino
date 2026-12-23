#ifndef __configure_network_h__
#define __configure_network_h__

/*
 * $port: configure_network.h,v 1.4 2009/11/20 22:44:19 tuxbox-cvs Exp $
 *
 * (C) 2003 by thegoodguy <thegoodguy@berlios.de>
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

#include <string>

class CNetworkConfig
{
 private:
	bool        orig_automatic_start;
	std::string orig_address;
	std::string orig_netmask;
	std::string orig_broadcast;
	std::string orig_gateway;
	std::string orig_nameserver;
	std::string orig_hostname;
	bool        orig_inet_static;
	std::string orig_ifname;

	void copy_to_orig(void);
	void init_vars(void);

	/* implemented once per backend, see configure_network_*.cpp */
	void backendRead(void);
	/* false when nothing is there yet to start the interface with */
	bool backendHasSetup(void);
	bool backendCommit(bool modified, bool nameserver_changed, bool start);
	void waitForAddress(void);

 public:
	bool        automatic_start;
	std::string address;
	std::string netmask;
	std::string broadcast;
	std::string gateway;
	std::string nameserver;
	std::string hostname;
	std::string mac_addr;
	std::string ifname;
	bool        inet_static;
	bool	    wireless;

	CNetworkConfig();
	~CNetworkConfig();

	static CNetworkConfig* getInstance();
	bool modified_from_orig(void);

	void readConfig(std::string iname);
	/* writes what has changed, and with start also what the interface needs
	 * to be started. false when the settings could not be written */
	bool commitConfig(bool start = false);

	void startNetwork(void);
	void stopNetwork(void);
	void setIfName(std::string name) { ifname = name;};

	/* without root neutrino is an application on somebody's desktop, the
	 * network belongs to that system and is not set up from here */
	static bool systemManaged(void);
	/* false when the settings of the interface are not ours to change:
	 * the system manages the network, no backend is running, a networkd
	 * file of the system comes before ours, or it is a wireless interface
	 * that iwd configures on its own and that is not connected to a
	 * network iwd knows */
	bool canConfigure(void);
	/* the backend knows an interface that is configured but not started at boot */
	bool hasAutomaticStart(void);

	static bool validHostname(const std::string &name);
	static bool validAddress(const std::string &address);
	static bool validInterface(const std::string &name);
};

class CNetAdapter
{
	private:
		long mac_addr_sys ( u_char *addr);	
	public:
		std::string getMacAddr(void);
};

#endif /* __configure_network_h__ */
