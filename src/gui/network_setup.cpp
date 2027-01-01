/*
	$port: network_setup.cpp,v 1.14 2010/07/01 11:44:19 tuxbox-cvs Exp $

	network setup implementation - Neutrino-GUI

	Copyright (C) 2001 Steffen Hehn 'McClean'
	and some other guys
	Homepage: http://dbox.cyberphoria.org/

	Copyright (C) 2009, 2026 T. Graf 'dbt'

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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <dirent.h>
#include <vector>

#include "network_setup.h"
#include <gui/proxyserver_setup.h>
#include <gui/nhttpd_setup.h>
#include <gui/nfs.h>

#include <gui/widget/icons.h>
#include <gui/widget/buttons.h>
#include <gui/widget/menue_options.h>
#include <gui/widget/stringinput.h>
#include <gui/widget/stringinput_ext.h>
#include <gui/widget/keyboard_input.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/msgbox.h>

#include <gui/network_service.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include <global.h>
#include <neutrino.h>
#include <neutrino_menue.h>
#include <plugin.h>

#include <driver/screen_max.h>

#include <system/debug.h>
#include <system/helpers.h>

#include <libnet.h>
#ifdef ENABLE_BLUETOOTH
#include <gui/bluetooth_setup.h>
#endif
#include <gui/wlan_setup.h>
#include <libconfigfile/configfile.h>
#include <nhttpd/yconfig.h>

extern int pinghost(const std::string &hostname, std::string *ip = NULL);

CNetworkSetup::CNetworkSetup(int wizard_mode)
{
	networkConfig = CNetworkConfig::getInstance();

	sectionsdConfigNotifier = NULL;

	is_wizard = wizard_mode;
	settings_written = true;
	wlan_item = NULL;
	broadcast_item = NULL;

	width = 40;

	//readNetworkSettings();
}

CNetworkSetup::~CNetworkSetup()
{
	//delete networkConfig;
}

CNetworkSetup *CNetworkSetup::getInstance()
{
	static CNetworkSetup *me = NULL;

	if (!me)
	{
		me = new CNetworkSetup();
		dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d],  Instance created\n", __func__, __LINE__);
	}
	return me;
}

static bool inStandby()
{
	return CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby;
}

/* asks with yes and no. Returns false when the question ended without an
   answer: the power key, which the box puts back for the main loop, a message
   that closes all windows, or a standby that began under it. Left open in
   standby, the box would take OK for the preselected answer. */
static bool askUser(const neutrino_locale_t question, const CMsgBox::msg_result_t preselected, const int width, int &answer)
{
	CMsgBox msgBox(g_Locale->getText(question), g_Locale->getText(LOCALE_MAINSETTINGS_NETWORK), NEUTRINO_ICON_QUESTION, NULL,
			width, MSGBOX_MIN_HEIGHT, CMsgBox::mbYes | CMsgBox::mbNo, preselected);
	msgBox.setTimeOut(NO_TIMEOUT);
	msgBox.closeOnStandby();
	msgBox.paint();
	const bool answered = msgBox.exec() != menu_return::RETURN_EXIT_ALL && !inStandby();
	msgBox.hide();

	answer = msgBox.getResult();
	return answered;
}

int CNetworkSetup::exec(CMenuTarget *parent, const std::string &actionKey)
{
	int   res = menu_return::RETURN_REPAINT;

	if (parent)
		parent->hide();

	if (actionKey == "networkapply")
	{
		/* what was refused stays in the menu to be corrected */
		if (!applyNetworkSettings())
			return res;
		readNetworkSettings();
		/* what was not written may still have to be restored */
		if (settings_written)
			backupNetworkSettings();
		updateWlan();
		return res;
	}
	else if (actionKey == "networktest")
	{
		testNetworkSettings();
		return res;
	}
	else if (actionKey == "networkshow")
	{
		showCurrentNetworkSettings();
		return res;
	}
	else if (actionKey == "wlan")
	{
		CWlanSetup wlan;
		res = wlan.exec(parent, "");
		refreshNetworkSettings();
		updateWlan();
		return res;
	}
#ifdef ENABLE_BLUETOOTH
	else if (actionKey == "bluetooth")
	{
		CBluetoothSetup bluetooth;
		return bluetooth.exec(parent, "");
	}
#endif
	else if (actionKey == "select_if")
	{
		res = showInterfaceSelectMenu();
		updateWlan();
		return res;
	}
#ifdef ENABLE_GUI_MOUNT
	else if (actionKey == "networkmounts")
	{
		return showNetworkNFSMounts();
	}
#endif
	else if (actionKey == "leave")
	{
		/* With another key set for switching off, this one only closes the
		   menus, and the question comes as for any other key. */
		const bool changed = settingsChanged();
		if (changed && g_settings.key_power_off != (int) CRCInput::RC_standby)
			return menu_return::RETURN_EXIT_ALL;
		/* It goes before what was entered here, so nothing is asked, and
		   back ahead of keys pressed after it. */
		if (changed)
			dropChanges();
		g_RCInput->putMsgBack(CRCInput::RC_standby, 0);
		return menu_return::RETURN_EXIT_ALL;
	}
	else if (actionKey == "restore")
	{
		int result = CMsgBox::mbrNo;
		if (!askUser(LOCALE_NETWORKMENU_RESET_SETTINGS_NOW, CMsgBox::mbrNo, width, result))
			return menu_return::RETURN_EXIT_ALL;

		if (result ==  CMsgBox::mbrYes)
		{
			restoreNetworkSettings();
			updateWlan();
		}
		return res;
	}

	dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d], init network setup...\n", __func__, __LINE__);
	res = showNetworkSetup();

	return res;
}

void CNetworkSetup::readNetworkSettings()
{
	network_automatic_start = networkConfig->automatic_start;
	network_dhcp 		= networkConfig->inet_static ? NETWORK_DHCP_OFF : NETWORK_DHCP_ON;

	readNetworkAddresses();
	network_hostname	= networkConfig->hostname;
	mac_addr		= networkConfig->mac_addr;
}

void CNetworkSetup::readNetworkAddresses()
{
	network_address		= networkConfig->address;
	network_netmask		= networkConfig->netmask;
	network_broadcast	= networkConfig->broadcast;
	network_nameserver	= networkConfig->nameserver;
	network_gateway		= networkConfig->gateway;
	updateBroadcast();
}

void CNetworkSetup::backupNetworkSettings()
{
	old_network_automatic_start 	= networkConfig->automatic_start;
	old_network_dhcp 		= networkConfig->inet_static ? NETWORK_DHCP_OFF : NETWORK_DHCP_ON;

	old_network_address		= networkConfig->address;
	old_network_netmask		= networkConfig->netmask;
	old_network_broadcast		= networkConfig->broadcast;
	old_network_nameserver		= networkConfig->nameserver;
	old_network_gateway		= networkConfig->gateway;
	old_network_hostname		= networkConfig->hostname;
	old_ifname 			= g_settings.ifname;
	old_mac_addr			= mac_addr;
}

/* Reads the interface again after the wireless menu: another network may have
   another address, and with iwd a setup of its own. What was entered here and
   is not applied yet stays. */
void CNetworkSetup::refreshNetworkSettings()
{
	/* the broadcast is no entry, it follows the address and the netmask */
	const bool entered = networkConfig->canConfigure() &&
		(networkConfig->modified_from_orig() ||
		 network_automatic_start != networkConfig->automatic_start ||
		 network_address != networkConfig->address ||
		 network_netmask != networkConfig->netmask ||
		 network_gateway != networkConfig->gateway ||
		 network_nameserver != networkConfig->nameserver ||
		 network_hostname != networkConfig->hostname);

	networkConfig->readConfig(g_settings.ifname);
	/* an interface that was only chosen is still to be applied */
	if (old_ifname == g_settings.ifname)
		backupNetworkSettings();
	/* with DHCP the addresses are no entries either */
	if (!entered)
		readNetworkSettings();
	else if (network_dhcp == NETWORK_DHCP_ON)
		readNetworkAddresses();

	configEnable.Activate(networkConfig->canConfigure());
	changeNotify(LOCALE_NETWORKMENU_DHCP, NULL);
}

#define OPTIONS_NTPENABLE_OPTION_COUNT 2
const CMenuOptionChooser::keyval OPTIONS_NTPENABLE_OPTIONS[OPTIONS_NTPENABLE_OPTION_COUNT] =
{
	{ CNetworkSetup::NETWORK_NTP_OFF, LOCALE_OPTIONS_NTP_OFF },
	{ CNetworkSetup::NETWORK_NTP_ON, LOCALE_OPTIONS_NTP_ON }
};

/* with Bluetooth, the 1 opens its menu and the help key tests the network */
#ifdef ENABLE_BLUETOOTH
#define NETWORKTEST_KEY		CRCInput::RC_help
#define NETWORKTEST_ICON	NEUTRINO_ICON_BUTTON_HELP
#else
#define NETWORKTEST_KEY		CRCInput::RC_1
#define NETWORKTEST_ICON	NEUTRINO_ICON_BUTTON_1
#endif

static const struct button_label CNetworkSetupFooterButtons[] =
{
	{ NETWORKTEST_ICON,		LOCALE_NETWORKMENU_TEST },
	{ NEUTRINO_ICON_BUTTON_INFO,	LOCALE_NETWORKMENU_SHOW }
};
#define CNetworkSetupFooterButtonCount (sizeof(CNetworkSetupFooterButtons)/sizeof(CNetworkSetupFooterButtons[0]))

static int my_filter(const struct dirent *dent)
{
	if (dent->d_name[0] == 'l' && dent->d_name[1] == 'o')
		return 0;
	if (dent->d_name[0] == '.')
		return 0;
	return 1;
}

void CNetworkSetup::setBroadcast(void)
{
	struct in_addr na, nm;
	if (inet_pton(AF_INET, network_address.c_str(), &na) != 1 || inet_pton(AF_INET, network_netmask.c_str(), &nm) != 1)
	{
		network_broadcast = networkConfig->broadcast;
		updateBroadcast();
		return;
	}
	struct in_addr in;
	in.s_addr = na.s_addr | ~nm.s_addr;
	char tmp[40];
	network_broadcast = (inet_ntop(AF_INET, &in, tmp, sizeof(tmp))) ? std::string(tmp) : "0.0.0.0";
	updateBroadcast();
}

/* the rows of the other addresses ask the entry behind them, this one has none
 * and keeps an empty text it was made with */
void CNetworkSetup::updateBroadcast()
{
	broadcast_of = network_address + "/" + network_netmask;
	if (broadcast_item)
		broadcast_item->setOption(network_broadcast);
}

int CNetworkSetup::showNetworkSetup()
{
	struct dirent **namelist;

	//if select

	int ifcount = scandir("/sys/class/net", &namelist, my_filter, alphasort);

	bool found = false;

	for (int i = 0; i < ifcount; i++)
	{
		if (strcmp(g_settings.ifname.c_str(), namelist[i]->d_name) == 0)
			found = true;
		free(namelist[i]);
	}

	if (ifcount >= 0)
		free(namelist);

	const bool managed = CNetworkConfig::systemManaged();

	if (found)
	{
		/* the interface of the settings has no address, show the one that is in use */
		std::string ip, mask, broadcast;
		netGetIP(g_settings.ifname, ip, mask, broadcast);
		std::string route_if;
		if (ip.empty() && getDefaultNetworkInterface(route_if, true) && route_if != g_settings.ifname)
			setSettingsText(g_settings.ifname, route_if);
	}
	else
	{
		/* A copy, published under the lock, as settings.h asks of every
		   write of a text setting. */
		std::string ifname = g_settings.ifname;
		/* nothing to choose on a managed system, show the interface that is in use */
		bool have_default = getDefaultNetworkInterface(ifname, managed);
		setSettingsText(g_settings.ifname, ifname);
		if (!have_default && !managed)
		{
			int sel_res = showInterfaceSelectMenu();
			if (g_settings.ifname.empty())
				return sel_res;
		}
	}

	networkConfig->readConfig(g_settings.ifname);
	readNetworkSettings();
	backupNetworkSettings();

	if (managed)
		return showManagedNetworkSetup();

	CMenuForwarder *ifSelect = new CMenuForwarder(LOCALE_NETWORKMENU_SELECT_IF, ifcount > 1, g_settings.ifname, this, "select_if");
	ifSelect->setHint("", LOCALE_MENU_HINT_NET_IF);

	/* with something else in charge of the interface the menu only shows
	   what is set */
	const bool can_configure = networkConfig->canConfigure();

	//menue init
	CMenuWidget *networkSettings = new CMenuWidget(LOCALE_MAINSETTINGS_HEAD, NEUTRINO_ICON_NETWORK, width, MN_WIDGET_ID_NETWORKSETUP);
	networkSettings->setWizardMode(is_wizard);

	CMenuWidget ntp(LOCALE_MAINSETTINGS_NETWORK, NEUTRINO_ICON_NETWORK, width, MN_WIDGET_ID_NETWORKSETUP_NTP);

	CProxySetup proxy(LOCALE_MAINSETTINGS_NETWORK);
	CNhttpdSetup httpd;
	//CNetworkServiceSetup services;
	CMenuForwarder *mf = NULL;

	//apply button
	CMenuForwarder *m0 = new CMenuForwarder(LOCALE_NETWORKMENU_SETUPNOW, can_configure, NULL, this, "networkapply", CRCInput::RC_red);
	m0->setHint("", LOCALE_MENU_HINT_NET_SETUPNOW);

	//eth id
	CMenuForwarder *mac = new CMenuForwarder("MAC", false, mac_addr);

	//prepare input entries
	CIPInput networkSettings_NetworkIP(LOCALE_NETWORKMENU_IPADDRESS, &network_address, LOCALE_IPSETUP_HINT_1, LOCALE_IPSETUP_HINT_2, this);
	CIPInput networkSettings_NetMask(LOCALE_NETWORKMENU_NETMASK, &network_netmask, LOCALE_IPSETUP_HINT_1, LOCALE_IPSETUP_HINT_2, this);
	CIPInput networkSettings_Gateway(LOCALE_NETWORKMENU_GATEWAY, &network_gateway, LOCALE_IPSETUP_HINT_1, LOCALE_IPSETUP_HINT_2);
	CIPInput networkSettings_NameServer(LOCALE_NETWORKMENU_NAMESERVER, &network_nameserver, LOCALE_IPSETUP_HINT_1, LOCALE_IPSETUP_HINT_2);

	//hostname
	CKeyboardInput networkSettings_Hostname(LOCALE_NETWORKMENU_HOSTNAME, &network_hostname, 0, NULL, NULL, LOCALE_NETWORKMENU_HOSTNAME_HINT1, LOCALE_NETWORKMENU_HOSTNAME_HINT2);

	//auto start
	CMenuOptionChooser *o1 = NULL;
	if (networkConfig->hasAutomaticStart())
	{
		o1 = new CMenuOptionChooser(LOCALE_NETWORKMENU_SETUPONSTARTUP, &network_automatic_start, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, can_configure);
		o1->setHint("", LOCALE_MENU_HINT_NET_SETUPONSTARTUP);
	}

	//dhcp
	network_dhcp 	= networkConfig->inet_static ? NETWORK_DHCP_OFF : NETWORK_DHCP_ON;

	const bool static_active = can_configure && networkConfig->inet_static;
	CMenuForwarder *m1 = new CMenuForwarder(LOCALE_NETWORKMENU_IPADDRESS, static_active, network_address, &networkSettings_NetworkIP);
	CMenuForwarder *m2 = new CMenuForwarder(LOCALE_NETWORKMENU_NETMASK, static_active, network_netmask, &networkSettings_NetMask);
	CMenuForwarder *m3 = new CMenuForwarder(LOCALE_NETWORKMENU_BROADCAST, false,                      network_broadcast);
	broadcast_item = m3;
	CMenuForwarder *m4 = new CMenuForwarder(LOCALE_NETWORKMENU_GATEWAY, static_active, network_gateway, &networkSettings_Gateway);
	CMenuForwarder *m5 = new CMenuForwarder(LOCALE_NETWORKMENU_NAMESERVER, static_active, network_nameserver, &networkSettings_NameServer);
	CMenuForwarder *m8 = new CMenuForwarder(LOCALE_NETWORKMENU_HOSTNAME, can_configure, network_hostname, &networkSettings_Hostname);

	m1->setHint("", LOCALE_MENU_HINT_NET_IPADDRESS);
	m2->setHint("", LOCALE_MENU_HINT_NET_NETMASK);
	m3->setHint("", LOCALE_MENU_HINT_NET_BROADCAST);
	m4->setHint("", LOCALE_MENU_HINT_NET_GATEWAY);
	m5->setHint("", LOCALE_MENU_HINT_NET_NAMESERVER);
	m8->setHint("", LOCALE_MENU_HINT_NET_HOSTNAME);

	dhcpDisable.Add(m1);
	dhcpDisable.Add(m2);
	dhcpDisable.Add(m4);
	dhcpDisable.Add(m5);

	CMenuOptionChooser *o2 = new CMenuOptionChooser(LOCALE_NETWORKMENU_DHCP, &network_dhcp, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, can_configure, this);
	o2->setHint("", LOCALE_MENU_HINT_NET_DHCP);

	configEnable.Add(m0);
	if (o1)
		configEnable.Add(o1);
	configEnable.Add(o2);
	configEnable.Add(m8);

	//paint menu items
	networkSettings->addIntroItems(LOCALE_MAINSETTINGS_NETWORK); //intros
	//-------------------------------------------------
	networkSettings->addItem(m0);   //apply

	//web interface (nhttpd) submenu
	mf = new CMenuForwarder(LOCALE_NETWORKMENU_HTTPD, true, NULL, &httpd, NULL, CRCInput::RC_green);
	mf->setHint("", LOCALE_MENU_HINT_NET_HTTPD);
	networkSettings->addItem(mf);

	//ntp submenu
	sectionsdConfigNotifier = new CSectionsdConfigNotifier;
	mf = new CMenuForwarder(LOCALE_NETWORKMENU_NTPTITLE, true, NULL, &ntp, NULL, CRCInput::RC_yellow);
	mf->setHint("", LOCALE_MENU_HINT_NET_NTP);
	networkSettings->addItem(mf);

	showNetworkNTPSetup(&ntp);

#ifdef ENABLE_GUI_MOUNT
	//nfs mount submenu, built when it is entered
	mf = new CMenuForwarder(LOCALE_NETWORKMENU_MOUNT, true, NULL, this, "networkmounts", CRCInput::RC_blue);
	mf->setHint("", LOCALE_MENU_HINT_NET_MOUNT);
	networkSettings->addItem(mf);
#endif

	networkSettings->addItem(GenericMenuSeparatorLine);
	//------------------------------------------------
	if (ifcount)
		networkSettings->addItem(ifSelect);	//if select
	else
		delete ifSelect;

	if (o1)
		networkSettings->addItem(o1);	//set on start
	networkSettings->addItem(GenericMenuSeparatorLine);
	//------------------------------------------------
	{
		//wireless networks are the business of iwd or wpa_supplicant, reached through their own menu
		wlan_item = new CMenuForwarder(LOCALE_NETWORKMENU_WLAN, false, NULL, this, "wlan");
		wlan_item->setHint("", LOCALE_MENU_HINT_NET_WLAN);
		networkSettings->addItem(wlan_item);
		updateWlan();
		networkSettings->addItem(GenericMenuSeparatorLine);
	}
	//------------------------------------------------
	networkSettings->addItem(mac);	//eth id
	networkSettings->addItem(GenericMenuSeparatorLine);
	//-------------------------------------------------
	networkSettings->addItem(o2);	//dhcp on/off
	networkSettings->addItem(m8);	//hostname
	networkSettings->addItem(GenericMenuSeparatorLine);
	//-------------------------------------------------
	networkSettings->addItem(m1);	//adress
	networkSettings->addItem(m2);	//mask
	networkSettings->addItem(m3);	//broadcast
	networkSettings->addItem(GenericMenuSeparatorLine);
	//------------------------------------------------
	networkSettings->addItem(m4);	//gateway
	networkSettings->addItem(m5);	//nameserver
	networkSettings->addItem(GenericMenuSeparatorLine);
	//------------------------------------------------
	//proxyserver submenu
	mf = new CMenuForwarder(LOCALE_FLASHUPDATE_PROXYSERVER_SEP, true, NULL, &proxy, NULL, CRCInput::RC_0);
	mf->setHint("", LOCALE_MENU_HINT_NET_PROXY);
	networkSettings->addItem(mf);
#ifdef ENABLE_BLUETOOTH
	addBluetoothItem(networkSettings);
#endif

#if 0
	//services
	mf = new CMenuForwarder(LOCALE_NETWORKMENU_SERVICES, true, NULL, &services, NULL, CRCInput::RC_1);
	mf->setHint("", LOCALE_MENU_HINT_NET_SERVICES);
	networkSettings->addItem(mf);
#endif

	//plugins registered with PLUGIN_INTEGRATION_NETWORK
	networkSettings->integratePlugins(PLUGIN_INTEGRATION_NETWORK);

	int ret = 0;
	networkSettings->setFooter(CNetworkSetupFooterButtons, CNetworkSetupFooterButtonCount);
	networkSettings->addKey(NETWORKTEST_KEY, this, "networktest");
	networkSettings->addKey(CRCInput::RC_info, this, "networkshow");
	networkSettings->addKey(CRCInput::RC_standby, this, "leave");
	networkSettings->closeOnStandby();
	/* its rows take effect at once, without a question */
	ntp.addKey(CRCInput::RC_standby, this, "leave");
	ntp.closeOnStandby();
	while (true)
	{
		ret = networkSettings->exec(NULL, "");
		if (!settingsChanged())
			break;

		/* A standby goes before what was entered here as well, and so does
		   the power key pressed in the question or in a menu below. That key
		   waits in the queue for the main loop: shown again, this menu would
		   read it and put it back once more, without end. */
		if (inStandby() || saveChangesDialog() == menu_return::RETURN_EXIT_ALL)
		{
			dropChanges();
			ret = menu_return::RETURN_EXIT_ALL;
			break;
		}
	}

	dhcpDisable.Clear();
	configEnable.Clear();
	wlan_item = NULL;
	broadcast_item = NULL;
	delete networkSettings;
	delete sectionsdConfigNotifier;
	return ret;
}

/* the wireless daemon answers only while it has an interface: applying the
 * settings may start it, and a network may be connected in its own menu */
void CNetworkSetup::updateWlan()
{
	if (!wlan_item)
		return;

	const bool have_wlan = CWlanSetup::available();
	wlan_item->setOption(have_wlan ? CWlanSetup::connectedNetwork(g_settings.ifname) : "");
	wlan_item->setActive(have_wlan);
}

#ifdef ENABLE_BLUETOOTH
void CNetworkSetup::addBluetoothItem(CMenuWidget *menu)
{
	CMenuForwarder *mf = new CMenuForwarder(LOCALE_NETWORKMENU_BLUETOOTH, true, NULL, this, "bluetooth", CRCInput::RC_1);
	mf->setHint("", LOCALE_MENU_HINT_NET_BLUETOOTH);
	menu->addItem(mf);
}
#endif

/*
	The network of a desktop is set up by that desktop. What is left here
	are neutrino's own network services and a look at the active settings.
*/
int CNetworkSetup::showManagedNetworkSetup()
{
	CMenuWidget networkSettings(LOCALE_MAINSETTINGS_HEAD, NEUTRINO_ICON_NETWORK, width, MN_WIDGET_ID_NETWORKSETUP);
	networkSettings.setWizardMode(is_wizard);

	CProxySetup proxy(LOCALE_MAINSETTINGS_NETWORK);
	CNhttpdSetup httpd;

	networkSettings.addIntroItems(LOCALE_MAINSETTINGS_NETWORK);

	CMenuForwarder *mf = new CMenuForwarder(LOCALE_NETWORKMENU_HTTPD, true, NULL, &httpd, NULL, CRCInput::RC_green);
	mf->setHint("", LOCALE_MENU_HINT_NET_HTTPD);
	networkSettings.addItem(mf);

	mf = new CMenuForwarder(LOCALE_FLASHUPDATE_PROXYSERVER_SEP, true, NULL, &proxy, NULL, CRCInput::RC_0);
	mf->setHint("", LOCALE_MENU_HINT_NET_PROXY);
	networkSettings.addItem(mf);
#ifdef ENABLE_BLUETOOTH
	//Bluetooth is the desktop's as well, unless we are told otherwise
	if (getenv("NEUTRINO_BLUETOOTH"))
		addBluetoothItem(&networkSettings);
#endif

	networkSettings.addItem(new CMenuSeparator(CMenuSeparator::LINE | CMenuSeparator::STRING, LOCALE_NETWORKMENU_MANAGED_BY_SYSTEM));
	mf = new CMenuForwarder(LOCALE_NETWORKMENU_SELECT_IF, false, g_settings.ifname);
	networkSettings.addItem(mf);
	mf = new CMenuForwarder(LOCALE_NETWORKMENU_IPADDRESS, false, network_address);
	networkSettings.addItem(mf);

	networkSettings.integratePlugins(PLUGIN_INTEGRATION_NETWORK);

	networkSettings.setFooter(CNetworkSetupFooterButtons, CNetworkSetupFooterButtonCount);
	networkSettings.addKey(NETWORKTEST_KEY, this, "networktest");
	networkSettings.addKey(CRCInput::RC_info, this, "networkshow");

	return networkSettings.exec(NULL, "");
}

/* why an interface has no address: a wireless one is not connected to a
   network, a wired one may have no cable in it */
static neutrino_locale_t interfaceState(const std::string &ifname)
{
	std::string sys = "/sys/class/net/" + ifname;
	if (access((sys + "/wireless").c_str(), F_OK) == 0)
		return LOCALE_NETWORKMENU_STATE_NOT_CONNECTED;

	FILE *f = fopen((sys + "/carrier").c_str(), "r");
	int carrier = 0;
	if (f)
	{
		if (fscanf(f, "%d", &carrier) != 1)
			carrier = 0;
		fclose(f);
	}
	return carrier ? LOCALE_NETWORKMENU_STATE_NO_ADDRESS : LOCALE_NETWORKMENU_STATE_NO_CABLE;
}

int CNetworkSetup::showInterfaceSelectMenu()
{
	int res = menu_return::RETURN_REPAINT;
	struct dirent **namelist;

	int ifcount = scandir("/sys/class/net", &namelist, my_filter, alphasort);
	if (ifcount <= 0)
	{
		if (ifcount >= 0)
			free(namelist);
		ShowMsg(LOCALE_MESSAGEBOX_ERROR, g_Locale->getText(LOCALE_NETWORKMENU_NO_INTERFACE), CMsgBox::mbrBack, CMsgBox::mbBack);
		return res;
	}

	CMenuWidget menu(LOCALE_MAINSETTINGS_NETWORK, NEUTRINO_ICON_NETWORK, width);
	menu.addIntroItems(LOCALE_NETWORKMENU_SELECT_IF);

	int select = -1;
	CMenuSelectorTarget *selector = new CMenuSelectorTarget(&select);
	std::vector<std::string> ifnames;
	ifnames.reserve(ifcount);

	for (int i = 0; i < ifcount; i++)
	{
		ifnames.push_back(namelist[i]->d_name);
		free(namelist[i]);
	}
	free(namelist);

	for (size_t i = 0; i < ifnames.size(); ++i)
	{
		std::string ip;
		std::string mask;
		std::string broadcast;
		struct in_addr addr;

		netGetIP(ifnames[i], ip, mask, broadcast);
		if (ip.empty() || ip == "0.0.0.0" || inet_pton(AF_INET, ip.c_str(), &addr) != 1)
			ip = g_Locale->getText(interfaceState(ifnames[i]));

		char cnt[12];
		sprintf(cnt, "%d", (int)i);

		CMenuForwarder *item = new CMenuForwarder(ifnames[i], true, ip.c_str(), selector, cnt);
		item->setItemButton(NEUTRINO_ICON_BUTTON_OKAY, true);
		menu.addItem(item, ifnames[i] == g_settings.ifname);
	}

	res = menu.exec(NULL, "");
	delete selector;

	if (select >= 0 && select < (int)ifnames.size())
	{
		setSettingsText(g_settings.ifname, ifnames[select]);
		changeNotify(LOCALE_NETWORKMENU_SELECT_IF, NULL);
	}

	return res;
}

void CNetworkSetup::showNetworkNTPSetup(CMenuWidget *menu_ntp)
{
	//prepare ntp input
	CKeyboardInput *networkSettings_NtpServer = new CKeyboardInput(LOCALE_NETWORKMENU_NTPSERVER, &g_settings.network_ntpserver, 0, sectionsdConfigNotifier, NULL, LOCALE_NETWORKMENU_NTPSERVER_HINT1, LOCALE_NETWORKMENU_NTPSERVER_HINT2);

	CStringInput *networkSettings_NtpRefresh = new CStringInput(LOCALE_NETWORKMENU_NTPREFRESH, &g_settings.network_ntprefresh, 3, LOCALE_NETWORKMENU_NTPREFRESH_HINT1, LOCALE_NETWORKMENU_NTPREFRESH_HINT2, "0123456789 ", sectionsdConfigNotifier);

	CMenuOptionChooser *ntp1 = new CMenuOptionChooser(LOCALE_NETWORKMENU_NTPENABLE, &g_settings.network_ntpenable, OPTIONS_NTPENABLE_OPTIONS, OPTIONS_NTPENABLE_OPTION_COUNT, true, sectionsdConfigNotifier);
	CMenuForwarder *ntp2 = new CMenuDForwarder(LOCALE_NETWORKMENU_NTPSERVER, true, g_settings.network_ntpserver, networkSettings_NtpServer);
	CMenuForwarder *ntp3 = new CMenuDForwarder(LOCALE_NETWORKMENU_NTPREFRESH, true, g_settings.network_ntprefresh, networkSettings_NtpRefresh);

	ntp1->setHint("", LOCALE_MENU_HINT_NET_NTPENABLE);
	ntp2->setHint("", LOCALE_MENU_HINT_NET_NTPSERVER);
	ntp3->setHint("", LOCALE_MENU_HINT_NET_NTPREFRESH);

	menu_ntp->addIntroItems(LOCALE_NETWORKMENU_NTPTITLE);
	menu_ntp->addItem(ntp1);
	menu_ntp->addItem(ntp2);
	menu_ntp->addItem(ntp3);
}

#ifdef ENABLE_GUI_MOUNT
/*
	Built on entering, not once with the network menu around it. The list of
	active shares below is a snapshot of /proc/mounts, and a snapshot taken
	when the network menu opened would already be stale by the time the user
	arrives here.
*/
int CNetworkSetup::showNetworkNFSMounts()
{
	CMenuWidget menu_nfs(LOCALE_MAINSETTINGS_NETWORK, NEUTRINO_ICON_NETWORK, width, MN_WIDGET_ID_NETWORKSETUP_MOUNTS);
	menu_nfs.addIntroItems(LOCALE_NETWORKMENU_MOUNT);
	CMenuForwarder *mf = new CMenuDForwarder(LOCALE_NFS_MOUNT, true, NULL, new CNFSMountGui(), NULL, CRCInput::RC_red);
	mf->setHint("", LOCALE_MENU_HINT_NET_NFS_MOUNT);
	menu_nfs.addItem(mf);
	mf = new CMenuDForwarder(LOCALE_NFS_UMOUNT, true, NULL, new CNFSUmountGui(), NULL, CRCInput::RC_green);
	mf->setHint("", LOCALE_MENU_HINT_NET_NFS_UMOUNT);
	menu_nfs.addItem(mf);

	showActiveNetworkShares(&menu_nfs);

	return menu_nfs.exec(NULL, "");
}
#endif

typedef struct n_isettings_t
{
	int old_network_setting;
	int network_setting;
} n_isettings_struct_t;

//checks settings changes for int settings, returns true on changes
bool CNetworkSetup::checkIntSettings()
{
	n_isettings_t n_isettings[]	=
	{
		{old_network_automatic_start, 	network_automatic_start},
		{old_network_dhcp, 		network_dhcp		}
	};
	for (uint i = 0; i < (sizeof(n_isettings) / sizeof(n_isettings[0])); i++)
		if (n_isettings[i].old_network_setting != n_isettings[i].network_setting)
		{
			dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d],  %d %d -> %d\n", __func__, __LINE__, i, n_isettings[i].old_network_setting, n_isettings[i].network_setting);
			return true;
		}

	return false;
}

typedef struct n_ssettings_t
{
	std::string old_network_setting;
	std::string network_setting;
} n_ssettings_struct_t;

//checks settings changes for int settings, returns true on changes
bool CNetworkSetup::checkStringSettings()
{
	n_ssettings_t n_ssettings[]	=
	{
		{old_network_address,	 	network_address		},
		{old_network_netmask, 		network_netmask		},
		{old_network_broadcast, 	network_broadcast	},
		{old_network_gateway, 		network_gateway		},
		{old_network_nameserver, 	network_nameserver	},
		{old_network_hostname, 		network_hostname	},
		{old_ifname, 			g_settings.ifname	}
	};
	for (uint i = 0; i < (sizeof(n_ssettings) / sizeof(n_ssettings[0])); i++)
		if (n_ssettings[i].old_network_setting != n_ssettings[i].network_setting)
		{
			dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d],  %d: %s -> %s\n", __func__, __LINE__, i, n_ssettings[i].old_network_setting.c_str(), n_ssettings[i].network_setting.c_str());
			return true;
		}
	return false;
}

//returns true, if any settings were changed
bool CNetworkSetup::settingsChanged()
{
	if (!networkConfig->canConfigure())
		return false;

	if (networkConfig->modified_from_orig() || checkStringSettings() || checkIntSettings())
		return true;

	return false;
}

//prepares internal settings before commit
void CNetworkSetup::prepareSettings()
{
	networkConfig->automatic_start 	= (network_automatic_start == 1);
	networkConfig->inet_static 	= (network_dhcp ? false : true);
	networkConfig->address 		= network_address;
	networkConfig->netmask 		= network_netmask;
	networkConfig->broadcast 	= network_broadcast;
	networkConfig->gateway 		= network_gateway;
	networkConfig->nameserver 	= network_nameserver;
	networkConfig->hostname 	= network_hostname;

	readNetworkSettings();
}

typedef struct n_settings_t
{
	neutrino_locale_t addr_name;
	std::string network_settings;
} n_settings_struct_t;

//check for addresses, if dhcp disabled, returns false if any address no definied and shows a message
bool CNetworkSetup::checkForIP()
{
	if (!CNetworkConfig::validHostname(network_hostname))
	{
		ShowMsg(LOCALE_MAINSETTINGS_NETWORK, g_Locale->getText(LOCALE_NETWORKMENU_ERROR_HOSTNAME), CMsgBox::mbrOk, CMsgBox::mbOk, NEUTRINO_ICON_ERROR, width);
		return false;
	}

	n_settings_t n_settings[]	=
	{
		{LOCALE_NETWORKMENU_IPADDRESS, 	network_address		},
		{LOCALE_NETWORKMENU_NETMASK, 	network_netmask		},
		{LOCALE_NETWORKMENU_BROADCAST, 	network_broadcast	},
		{LOCALE_NETWORKMENU_GATEWAY, 	network_gateway		},
		{LOCALE_NETWORKMENU_NAMESERVER, network_nameserver	}
	};

	if (!network_dhcp)
	{
		for (uint i = 0; i < (sizeof(n_settings) / sizeof(n_settings[0])); i++)
		{
			if (n_settings[i].network_settings.empty()) //no definied setting
			{
				dprintf(DEBUG_NORMAL, "\033[33m\[CNetworkSetup]\t[%s - %d], empty address %s\033[0m\n", __func__, __LINE__, g_Locale->getText(n_settings[i].addr_name));
				char msg[64];
				snprintf(msg, 64, g_Locale->getText(LOCALE_NETWORKMENU_ERROR_NO_ADDRESS), g_Locale->getText(n_settings[i].addr_name));
				ShowMsg(LOCALE_MAINSETTINGS_NETWORK, msg, CMsgBox::mbrOk, CMsgBox::mbOk, NEUTRINO_ICON_ERROR, width);
				return false;
			}
		}
	}

	// The backend drops what these refuse without a word, so the user is told here.
	neutrino_locale_t invalid = NONEXISTANT_LOCALE;
	if (!network_dhcp && !CNetworkConfig::validAddress(network_address))
		invalid = LOCALE_NETWORKMENU_IPADDRESS;
	else if (!network_dhcp && !CNetworkConfig::validAddress(network_netmask))
		invalid = LOCALE_NETWORKMENU_NETMASK;
	else if (!network_dhcp && !network_gateway.empty() && !CNetworkConfig::validAddress(network_gateway))
		invalid = LOCALE_NETWORKMENU_GATEWAY;
	else if (!network_nameserver.empty() && !CNetworkConfig::validAddress(network_nameserver))
		invalid = LOCALE_NETWORKMENU_NAMESERVER;
	if (invalid != NONEXISTANT_LOCALE)
	{
		std::string msg = g_Locale->getText(LOCALE_NETWORKMENU_ERROR_INVALID_ENTRY);
		str_replace("%s", g_Locale->getText(invalid), msg);
		ShowMsg(LOCALE_MAINSETTINGS_NETWORK, msg, CMsgBox::mbrOk, CMsgBox::mbOk, NEUTRINO_ICON_ERROR, width);
		return false;
	}

	return true;
}

//saves settings without apply, reboot is required
void CNetworkSetup::saveNetworkSettings()
{
	dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d], saving current network settings...\n", __func__, __LINE__);

	prepareSettings();
	settings_written = networkConfig->commitConfig(true);
	if (settings_written)
		backupNetworkSettings();
}

//saves settings and apply, returns false when the settings were refused and nothing was done
bool CNetworkSetup::applyNetworkSettings()
{
	dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d], apply network settings...\n", __func__, __LINE__);
	if (!networkConfig->canConfigure())
		return false;

	ShowHintS(LOCALE_NETWORKMENU_APPLY_SETTINGS, 1, true, NEUTRINO_ICON_LOADER);

	if (!checkForIP())
		return false;

	ShowHintS(LOCALE_NETWORKMENU_STOPPING, (sigc::mem_fun(networkConfig, &CNetworkConfig::stopNetwork)), 1, true, NEUTRINO_ICON_LOADER);
	ShowHintS(LOCALE_NETWORKMENU_SAVING, (sigc::mem_fun(*this, &CNetworkSetup::saveNetworkSettings)), 1, true, NEUTRINO_ICON_LOADER);
	/* said before the network comes up again, which takes a while with DHCP */
	if (!settings_written)
		ShowMsg(LOCALE_MAINSETTINGS_NETWORK, LOCALE_NETWORKMENU_ERROR_NOT_WRITTEN, CMsgBox::mbrOk, CMsgBox::mbOk, NEUTRINO_ICON_ERROR, width);
	ShowHintS(LOCALE_NETWORKMENU_STARTING, (sigc::mem_fun(networkConfig, &CNetworkConfig::startNetwork)), 0, true, NEUTRINO_ICON_LOADER);
	return true;
}

//open a message dialog with buttons,
//yes:		applies networksettings and exit network setup
//no:		ask to restore networksettings, and return to menu
//returns RETURN_EXIT_ALL when a question ended without an answer, see askUser()
int  CNetworkSetup::saveChangesDialog()
{
	// Save the settings after changes, if user wants to!
	int result = CMsgBox::mbrNo;
	if (!askUser(LOCALE_NETWORKMENU_APPLY_SETTINGS_NOW, CMsgBox::mbrYes, width, result))
		return menu_return::RETURN_EXIT_ALL;

	switch (result)
	{
		case CMsgBox::mbrYes:
			if (!checkForIP())
				return menu_return::RETURN_REPAINT;
			return exec(NULL, "networkapply");
			break;

		case CMsgBox::mbrNo: //no
			return exec(NULL, "restore");
			break;
	}
	return menu_return::RETURN_REPAINT;
}

//forgets what was entered and not applied, without writing anything
void CNetworkSetup::dropChanges()
{
	setSettingsText(g_settings.ifname, old_ifname);
	networkConfig->readConfig(g_settings.ifname);
	readNetworkSettings();
	/* nothing is left to ask about, also when an address is another one by now */
	backupNetworkSettings();
}

//restores settings
void CNetworkSetup::restoreNetworkSettings()
{
	setSettingsText(g_settings.ifname, old_ifname);
	networkConfig->readConfig(g_settings.ifname);//FIXME ?

	mac_addr			= networkConfig->mac_addr;

	network_automatic_start		= old_network_automatic_start;
	network_dhcp			= old_network_dhcp;
	network_address			= old_network_address;
	network_netmask			= old_network_netmask;
	network_broadcast		= old_network_broadcast;
	updateBroadcast();
	network_nameserver		= old_network_nameserver;
	network_gateway			= old_network_gateway;
	network_hostname		= old_network_hostname;

	networkConfig->automatic_start 	= network_automatic_start;
	networkConfig->inet_static 	= (network_dhcp ? false : true);
	networkConfig->address 		= network_address;
	networkConfig->netmask 		= network_netmask;
	networkConfig->broadcast 	= network_broadcast;
	networkConfig->gateway 		= network_gateway;
	networkConfig->nameserver 	= network_nameserver;
	networkConfig->hostname 	= network_hostname;

	networkConfig->commitConfig();
	changeNotify(LOCALE_NETWORKMENU_SELECT_IF, NULL);
	/* nothing is left to restore, also when an address is another one by now */
	backupNetworkSettings();
}

bool CNetworkSetup::changeNotify(const neutrino_locale_t locale, void * /*Data*/)
{
	if (locale == LOCALE_NETWORKMENU_IPADDRESS || locale == LOCALE_NETWORKMENU_NETMASK)
	{
		/* the editor reports an OK without a change as well */
		if (broadcast_of != network_address + "/" + network_netmask)
			setBroadcast();
	}
	else if (locale == LOCALE_NETWORKMENU_SELECT_IF)
	{
		networkConfig->readConfig(g_settings.ifname);
		readNetworkSettings();
		dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d], using %s, static %d\n", __func__, __LINE__, g_settings.ifname.c_str(), CNetworkConfig::getInstance()->inet_static);

		configEnable.Activate(CNetworkConfig::getInstance()->canConfigure());
		changeNotify(LOCALE_NETWORKMENU_DHCP, &CNetworkConfig::getInstance()->inet_static);
	}
	else if (locale == LOCALE_NETWORKMENU_DHCP)
	{
		const bool inet_static = (network_dhcp == NETWORK_DHCP_OFF);
		/* A DHCP server may give out any broadcast address, a static setup
		 * starts with the usual one */
		if (inet_static && !networkConfig->inet_static)
			setBroadcast();
		else if (!inet_static && networkConfig->inet_static)
		{
			network_broadcast = networkConfig->broadcast;
			updateBroadcast();
		}
		CNetworkConfig::getInstance()->inet_static = inet_static;
		dhcpDisable.Activate(CNetworkConfig::getInstance()->inet_static && CNetworkConfig::getInstance()->canConfigure());
	}
	return false;
}

void CNetworkSetup::showCurrentNetworkSettings()
{
	dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d], show current network settings...\n", __func__, __LINE__);
	std::string ip, mask, broadcast, router, nameserver, text;
	CConfigFile config(',');
	config.loadConfig(HTTPD_CONFIGFILE);
	std::string httpd_host = config.getString("WebsiteMain.host", HTTPD_DEFAULT_HOST);
	int httpd_port = config.getInt32("WebsiteMain.port", HTTPD_STANDARD_PORT);

	netGetIP(g_settings.ifname, ip, mask, broadcast);
	if (ip[0] == 0)
	{
		text = g_Locale->getText(LOCALE_NETWORKMENU_INACTIVE_NETWORK);
	}
	else
	{
		netGetNameserver(nameserver);
		netGetDefaultRoute(router);
#if 0 // i think we can use current networkConfig instance for that
		CNetworkConfig  _networkConfig;
		std::string dhcp = _networkConfig.inet_static ? g_Locale->getText(LOCALE_OPTIONS_OFF) : g_Locale->getText(LOCALE_OPTIONS_ON);
#endif
		std::string dhcp = networkConfig->inet_static ? g_Locale->getText(LOCALE_OPTIONS_OFF) : g_Locale->getText(LOCALE_OPTIONS_ON);

		text = (std::string)g_Locale->getText(LOCALE_NETWORKMENU_DHCP) + ": " + dhcp + '\n'
			+ g_Locale->getText(LOCALE_NETWORKMENU_IPADDRESS) + ": " + ip + '\n'
			+ g_Locale->getText(LOCALE_NETWORKMENU_NETMASK) + ": " + mask + '\n'
			+ g_Locale->getText(LOCALE_NETWORKMENU_BROADCAST) + ": " + broadcast + '\n'
			+ g_Locale->getText(LOCALE_NETWORKMENU_NAMESERVER) + ": " + nameserver + '\n'
			+ g_Locale->getText(LOCALE_NETWORKMENU_GATEWAY) + ": " + router;
	}
	text += '\n';
	text += "nhttpd-";
	text += g_Locale->getText(LOCALE_NETWORKMENU_HTTPD_PORT);
	text += ": ";
	text += to_string(httpd_port);
	text += '\n';
	text += "nhttpd-";
	text += g_Locale->getText(LOCALE_NETWORKMENU_HTTPD_HOST);
	text += ": ";
	text += httpd_host;
	text += "\n\n" + getTimeSyncSettingsText("", false);
	ShowMsg(LOCALE_NETWORKMENU_SHOW, text, CMsgBox::mbrBack, CMsgBox::mbBack); // UTF-8
}

const char *CNetworkSetup::mypinghost(std::string &host)
{
	int retvalue = pinghost(host);
	switch (retvalue)
	{
		case 1: return (g_Locale->getText(LOCALE_PING_OK));
		case 0: return (g_Locale->getText(LOCALE_PING_UNREACHABLE));
		case -1: return (g_Locale->getText(LOCALE_PING_PROTOCOL));
		case -2: return (g_Locale->getText(LOCALE_PING_SOCKET));
	}
	return "";
}

std::string CNetworkSetup::getTimeSyncSettingsText(const std::string &offset,
						   const bool test_server)
{
	const neutrino_locale_t mode = g_settings.network_ntpenable ?
		LOCALE_OPTIONS_NTP_ON : LOCALE_OPTIONS_NTP_OFF;
	const std::string server = g_settings.network_ntpserver.empty() ?
		"-" : g_settings.network_ntpserver;
	std::string text = std::string(g_Locale->getText(LOCALE_NETWORKMENU_NTPTITLE)) +
		":\n";

	text += offset + g_Locale->getText(LOCALE_NETWORKMENU_NTPENABLE) + ": " +
		g_Locale->getText(mode) + "\n";
	text += offset + g_Locale->getText(LOCALE_NETWORKMENU_NTPSERVER) + ": " + server;
	if (test_server && g_settings.network_ntpenable && !g_settings.network_ntpserver.empty()) {
		std::string ping_server = g_settings.network_ntpserver;
		text += " " + std::string(mypinghost(ping_server));
	}
	text += "\n";
	text += offset + g_Locale->getText(LOCALE_NETWORKMENU_NTPREFRESH) + ": " + g_settings.network_ntprefresh;

	return text;
}

void CNetworkSetup::testNetworkSettings()
{
	dprintf(DEBUG_NORMAL, "[CNetworkSetup]\t[%s - %d], doing network test...\n", __func__, __LINE__);
	ShowHintS(LOCALE_NETWORKMENU_TEST, 1, true, NEUTRINO_ICON_LOADER);

	std::string our_ip, our_mask, our_broadcast, our_gateway, our_nameserver;

	std::string text, testsite, offset = "    ";

	//set default testdomain
	std::string defaultsite = "www.google.de";

	//set test-URL and test-IP
	std::string test_URL = "tuxbox-neutrino.org";
	std::string test_IP = "89.31.143.1";

	// get testsite from image metadata, fallback to legacy /.version
	CConfigFile config('\t');
	if (!config.loadConfig(IMAGE_METADATA_FILE))
		config.loadConfig(IMAGE_VERSION_FILE);
	testsite = config.getString("homepage", defaultsite);
	testsite.replace(0, testsite.find("www", 0), "");

	//use default testdomain if testsite missing
	if (testsite.length() == 0)
		testsite = defaultsite;

	if (networkConfig->inet_static)
	{
		our_ip = networkConfig->address;
		our_mask = networkConfig->netmask;
		our_broadcast = networkConfig->broadcast;
		our_gateway = networkConfig->gateway;
		our_nameserver = networkConfig->nameserver;
	}
	else
	{
		// FIXME test with current, not changed ifname ?
		netGetIP(old_ifname, our_ip, our_mask, our_broadcast);
		netGetDefaultRoute(our_gateway);
		netGetNameserver(our_nameserver);
	}

	printf("testNw IP: %s\n", our_ip.c_str());
	printf("testNw MAC-address: %s\n", old_mac_addr.c_str());
	printf("testNw Netmask: %s\n", our_mask.c_str());
	printf("testNw Broadcast: %s\n", our_broadcast.c_str());
	printf("testNw Gateway: %s\n", our_gateway.c_str());
	printf("testNw Nameserver: %s\n", our_nameserver.c_str());
	printf("testNw Testsite: %s\n", testsite.c_str());

	if (our_ip.empty())
	{
		text = g_Locale->getText(LOCALE_NETWORKMENU_INACTIVE_NETWORK);
		text += "\n\n" + getTimeSyncSettingsText(offset, true);
	}
	else
	{
		//Box
		text = "Box (" + old_mac_addr + "):\n";
		text += offset + our_ip + " " + mypinghost(our_ip) + "\n";
		//Gateway
		text += (std::string)g_Locale->getText(LOCALE_NETWORKMENU_GATEWAY) + " (Router):\n";
		text += offset + our_gateway + " " + mypinghost(our_gateway) + "\n";
		//Nameserver
		text += (std::string)g_Locale->getText(LOCALE_NETWORKMENU_NAMESERVER) + ":\n";
		text += offset + our_nameserver + " " + mypinghost(our_nameserver) + "\n";
		//Time sync
		text += "\n" + getTimeSyncSettingsText(offset, true) + "\n";
		//Test-URL
		text += test_URL + ":\n";
		text += offset + "via IP (" + test_IP + "): " + mypinghost(test_IP) + "\n";
		if (pinghost(our_nameserver) == 1)
		{
			text += offset + "via DNS: " + mypinghost(test_URL) + "\n";
			//testsite (or defaultsite)
			text += testsite + ":\n";
			text += offset + "via DNS: " + mypinghost(testsite) + "\n";
		}
	}

	ShowMsg(LOCALE_NETWORKMENU_TEST, text, CMsgBox::mbrBack, CMsgBox::mbBack, NEUTRINO_ICON_NETWORK, MSGBOX_MIN_WIDTH, NO_TIMEOUT, false, CMsgBox::AUTO_WIDTH | CMsgBox::AUTO_HIGH);
}

