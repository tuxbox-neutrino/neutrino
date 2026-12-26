/*
	wireless network setup through iwd or wpa_supplicant - Neutrino-GUI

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
	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef __wlan_setup__
#define __wlan_setup__

#include <gui/widget/menue.h>
#include <system/wlan_client.h>

#include <string>
#include <vector>

class CWlanSetup : public CMenuTarget
{
	private:
		CWlanClient *wlan;
		CMenuWidget *menu;
		std::vector<wireless_network> networks;
		std::vector<std::string> options;
		std::string select_id;
		int width;
		int first_network;
		bool reload;
		bool rescan;

		int show();
		neutrino_locale_t networkHint(const wireless_network &network);
		void connectTo(const wireless_network &network);
		void connectHidden();
		void forgetSelected();
		void disconnect();
		bool askPassphrase(std::string &passphrase);
		void showResult(int result, bool with_passphrase = false);

	public:
		CWlanSetup();

		int exec(CMenuTarget *parent, const std::string &actionKey);

		/* there is a wireless device and the backend lets us use it */
		static bool available();
		/* address of the wireless device, empty while it has none */
		static std::string address();
		/* name of the connected network for the menu entry, with its address
		 * unless the menu shows the addresses of this device anyway */
		static std::string connectedNetwork(const std::string &shown_ifname);
};

#endif
