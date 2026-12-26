/*
 * Wireless networks through the control interface of wpa_supplicant
 *
 * wpa_supplicant keeps the networks and the credentials in its config file
 * and is started for the interface by ifupdown, as boxes without iwd do it.
 * Requests go over its control socket, so neither D-Bus nor libwpa_client
 * is needed. The address comes from the DHCP client ifupdown uses, which is
 * started anew once a network is connected.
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
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <unistd.h>

#include <lib/libnet/libnet.h>
#include <lib/libnet/network_interfaces.h>
#include <system/helpers.h>

#include "wpa_client.h"

/* wpa_supplicant gives up on a network after a few failed attempts long before this */
#define CONNECT_TIMEOUT_MS	30000
/* so many scans in a row without the network, and it is not there */
#define SCANS_WITHOUT_NETWORK	3
/* while connected, a scan goes back to the channel in use time and again */
#define SCAN_TIMEOUT_MS		30000
/* a service that does not answer the first question of an operation is given up
 * after this time; while it scans or connects it is asked this often whether it
 * is still there */
#define STATUS_TIMEOUT_MS	3000
/* In the middle of something it may be waiting for a slow driver. It gets this
 * long then, for all requests together, and this long for each one after that */
#define SILENCE_TIMEOUT_MS	10000
#define SILENT_REPLY_TIMEOUT_MS	200
#define REPLY_SIZE		65536
/* far more than the config file takes */
#define CONFIG_ROOM		(64 * 1024)
#define DHCP_RELEASE_TIMEOUT_MS	2000
#define DHCP_STOP_TIMEOUT_MS	3000

static const char *const ctrl_dirs[] = { "/var/run/wpa_supplicant", "/run/wpa_supplicant" };

static long long now_ms()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static std::vector<std::string> split_fields(const std::string &s, char sep)
{
	std::vector<std::string> parts;
	size_t start = 0, pos;
	while ((pos = s.find(sep, start)) != std::string::npos)
	{
		parts.push_back(s.substr(start, pos - start));
		start = pos + 1;
	}
	parts.push_back(s.substr(start));
	return parts;
}

/* SSIDs come escaped as printf_encode() of wpa_supplicant writes them */
static std::string decode_ssid(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.length(); i++)
	{
		if (s[i] != '\\' || i + 1 >= s.length())
		{
			out += s[i];
			continue;
		}
		char c = s[++i];
		if (c == 'x' && i + 2 < s.length())
		{
			out += (char)strtol(s.substr(i + 1, 2).c_str(), NULL, 16);
			i += 2;
		}
		else if (c == 'n')
			out += '\n';
		else if (c == 'r')
			out += '\r';
		else if (c == 't')
			out += '\t';
		else if (c == 'e')
			out += '\033';
		else
			out += c;
	}
	return out;
}

/* a hex SSID takes any byte without quoting */
static std::string hex(const std::string &s)
{
	static const char digits[] = "0123456789abcdef";
	std::string out;
	for (size_t i = 0; i < s.length(); i++)
	{
		out += digits[(unsigned char)s[i] >> 4];
		out += digits[(unsigned char)s[i] & 15];
	}
	return out;
}

/* whether a method is among the flags, "[WPA2-PSK+SAE-CCMP]". "[SAE-H2E]" is not
 * one but a property of the access point */
static bool offers(const std::string &flags, const std::string &method)
{
	for (size_t pos = flags.find(method); pos != std::string::npos; pos = flags.find(method, pos + 1))
		if (pos > 0 && flags[pos - 1] != '[')
			return true;
	return false;
}

/* from the flags of all access points of a network. An open one among protected
 * ones does not make the network open, whoever runs it. A wpa_supplicant that
 * was built without a method leaves its name out, "[WPA2--CCMP]" */
static std::string type_of(const std::string &flags)
{
	if (offers(flags, "PSK") || offers(flags, "SAE"))
		return "psk";
	if (offers(flags, "EAP"))
		return "8021x";
	if (flags.find("WEP") != std::string::npos)
		return "wep";
	if (flags.find("WPA") != std::string::npos || flags.find("RSN") != std::string::npos ||
	    flags.find("OSEN") != std::string::npos)
		return "other";
	return "open";
}

static pid_t dhcp_client(const std::string &ifname);
static bool has_address(const std::string &ifname);

CWpaClient *CWpaClient::getInstance()
{
	static CWpaClient *client = NULL;

	if (!client)
		client = new CWpaClient();
	return client;
}

/* the first socket in the control directory belongs to the wireless interface */
bool CWpaClient::findInterface()
{
	ifname.clear();
	ctrl_path.clear();
	for (size_t d = 0; d < sizeof(ctrl_dirs) / sizeof(ctrl_dirs[0]) && ifname.empty(); d++)
	{
		DIR *dir = opendir(ctrl_dirs[d]);
		if (!dir)
			continue;
		struct dirent *e;
		while ((e = readdir(dir)) != NULL)
		{
			std::string path = std::string(ctrl_dirs[d]) + "/" + e->d_name;
			struct stat st;
			if (e->d_name[0] == '.' || strncmp(e->d_name, "p2p-", 4) == 0)
				continue;
			if (stat(path.c_str(), &st) == 0 && S_ISSOCK(st.st_mode))
			{
				ifname = e->d_name;
				ctrl_path = path;
				break;
			}
		}
		closedir(dir);
	}
	return !ifname.empty();
}

int CWpaClient::open(bool attach)
{
	static int counter = 0;

	if (ctrl_path.empty() && !findInterface())
		return -1;

	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;

	/* wpa_supplicant answers to the address the request came from */
	struct sockaddr_un local;
	memset(&local, 0, sizeof(local));
	local.sun_family = AF_UNIX;
	snprintf(local.sun_path, sizeof(local.sun_path), "/tmp/neutrino-wpa-%d-%d", (int)getpid(), counter++);
	unlink(local.sun_path);
	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0)
	{
		::close(fd);
		return -1;
	}

	struct sockaddr_un dest;
	memset(&dest, 0, sizeof(dest));
	dest.sun_family = AF_UNIX;
	snprintf(dest.sun_path, sizeof(dest.sun_path), "%s", ctrl_path.c_str());
	if (::connect(fd, (struct sockaddr *)&dest, sizeof(dest)) < 0)
	{
		close(fd);
		ctrl_path.clear();
		return -1;
	}

	std::string reply;
	if (attach && (!request(fd, "ATTACH", reply) || reply.compare(0, 2, "OK") != 0))
	{
		close(fd);
		return -1;
	}
	return fd;
}

void CWpaClient::close(int fd)
{
	struct sockaddr_un local;
	socklen_t len = sizeof(local);
	if (getsockname(fd, (struct sockaddr *)&local, &len) == 0 && local.sun_path[0])
		unlink(local.sun_path);
	::close(fd);
}

/* closes a socket that gets the events */
void CWpaClient::detach(int fd)
{
	std::string reply;
	request(fd, "DETACH", reply, STATUS_TIMEOUT_MS);
	close(fd);
}

/* the reply to a request; event messages of an attached socket start with '<'.
 * Without a reply the request may still wait in the queue of the service, which
 * then does it as soon as it goes on. An attached socket takes that late reply
 * for the one to the next request */
bool CWpaClient::request(int fd, const std::string &cmd, std::string &reply, int timeout_ms)
{
	reply.clear();
	/* a service that hangs takes no more requests once its queue is full, and
	 * waiting for room there would never end */
	if (send(fd, cmd.data(), cmd.length(), MSG_DONTWAIT) < 0)
		return false;

	std::vector<char> buf(REPLY_SIZE);
	const long long start = now_ms();
	if (silent_since == 0)
		silent_since = start;
	const long long end = std::max(std::min(start + timeout_ms, silent_since + SILENCE_TIMEOUT_MS), start + SILENT_REPLY_TIMEOUT_MS);
	for (;;)
	{
		int left = (int)(end - now_ms());
		if (left <= 0)
			return false;
		struct pollfd pfd = { fd, POLLIN, 0 };
		if (poll(&pfd, 1, left) <= 0)
			return false;
		ssize_t n = recv(fd, &buf[0], buf.size() - 1, 0);
		if (n < 0)
			return false;
		if (n > 0 && buf[0] == '<')
			continue;
		silent_since = 0;
		reply.assign(&buf[0], n);
		return true;
	}
}

bool CWpaClient::request(const std::string &cmd, std::string &reply, int timeout_ms)
{
	int fd = open(false);
	if (fd < 0)
		return false;
	bool ok = request(fd, cmd, reply, timeout_ms);
	close(fd);
	return ok;
}

bool CWpaClient::requestOk(const std::string &cmd)
{
	std::string reply;
	return request(cmd, reply) && reply.compare(0, 2, "OK") == 0;
}

/* the first of the events that comes, "<3>CTRL-EVENT-..." without the level */
bool CWpaClient::waitEvent(int fd, const std::vector<std::string> &events, std::string &event, int timeout_ms)
{
	std::vector<char> buf(REPLY_SIZE);
	long long end = now_ms() + timeout_ms;
	for (;;)
	{
		int left = (int)(end - now_ms());
		if (left <= 0)
			return false;
		struct pollfd pfd = { fd, POLLIN, 0 };
		if (poll(&pfd, 1, left) <= 0)
			return false;
		ssize_t n = recv(fd, &buf[0], buf.size() - 1, 0);
		if (n <= 0)
			return false;
		std::string msg(&buf[0], n);
		size_t gt = msg.find('>');
		if (msg[0] != '<' || gt == std::string::npos)
			continue;
		msg = msg.substr(gt + 1);
		for (size_t i = 0; i < events.size(); i++)
		{
			if (msg.compare(0, events[i].length(), events[i]) == 0)
			{
				event = msg;
				return true;
			}
		}
	}
}

std::map<std::string, std::string> CWpaClient::status(int timeout_ms)
{
	std::map<std::string, std::string> values;
	std::string reply;
	if (!request("STATUS", reply, timeout_ms))
		return values;
	std::vector<std::string> lines = split_fields(reply, '\n');
	for (size_t i = 0; i < lines.size(); i++)
	{
		size_t eq = lines[i].find('=');
		if (eq != std::string::npos)
			values[lines[i].substr(0, eq)] = lines[i].substr(eq + 1);
	}
	return values;
}

/* no answer, or no wireless adapter any more: wpa_supplicant goes on answering
 * when it is pulled */
static bool is_gone(const std::string &ifname, std::map<std::string, std::string> &status)
{
	return status["wpa_state"].empty() || status["wpa_state"] == "INTERFACE_DISABLED" ||
	       if_nametoindex(ifname.c_str()) == 0;
}

/* every operation begins with this question, so a service that did not answer
 * the last time is waited for again */
bool CWpaClient::available()
{
	silent_since = 0;
	ctrl_path.clear();
	if (!findInterface())
		return false;
	std::map<std::string, std::string> s = status(STATUS_TIMEOUT_MS);
	return !is_gone(ifname, s);
}

std::string CWpaClient::deviceName()
{
	if (ifname.empty())
		findInterface();
	return ifname;
}

std::string CWpaClient::connectedNetwork()
{
	if (!available())
		return "";
	std::map<std::string, std::string> s = status();
	return s["wpa_state"] == "COMPLETED" ? decode_ssid(s["ssid"]) : "";
}

bool CWpaClient::scan(int timeout_ms)
{
	return scanFor("", timeout_ms);
}

/* a hidden network answers only when it is asked for by its name */
bool CWpaClient::scanFor(const std::string &ssid, int timeout_ms)
{
	if (!available())
		return false;

	int fd = open(true);
	if (fd < 0)
		return false;

	std::vector<std::string> events(1, "CTRL-EVENT-SCAN-RESULTS");
	events.push_back("CTRL-EVENT-SCAN-FAILED");
	events.push_back("CTRL-EVENT-TERMINATING");
	std::string reply, event;
	bool accepted = false, there;
	long long end = now_ms() + timeout_ms;
	for (;;)
	{
		/* nobody may be left who could report the end of a scan */
		std::map<std::string, std::string> s = status();
		there = !is_gone(ifname, s);
		if (there && !accepted)
		{
			/* after a usual scan wpa_supplicant joins the stored network it
			 * likes best, and leaves the one in use for it */
			std::string cmd = "SCAN";
			if (s["wpa_state"] == "COMPLETED")
				cmd += " TYPE=ONLY";
			if (!ssid.empty())
				cmd += " ssid " + hex(ssid);
			/* "FAIL-BUSY" means that it scans already, or that it is joining
			 * a network: then nothing but a new request brings a scan */
			there = request(fd, cmd, reply);
			accepted = reply.compare(0, 9, "FAIL-BUSY") != 0;
			if (accepted)
				end = now_ms() + timeout_ms;
		}
		const int left = (int)(end - now_ms());
		if (!there || left <= 0)
			break;
		if (!waitEvent(fd, events, event, std::min(left, STATUS_TIMEOUT_MS)))
			continue;
		there = event.compare(0, events[2].length(), events[2]) != 0;
		/* the scan that was running is just as good, unless it is a name that
		 * is looked for */
		if (!there || accepted || ssid.empty())
			break;
	}
	detach(fd);
	return there;
}

bool CWpaClient::getNetworks(std::vector<wireless_network> &networks)
{
	networks.clear();
	flags.clear();
	if (!available())
		return false;

	std::string reply;
	if (!request("SCAN_RESULTS", reply))
		return false;

	std::map<std::string, std::string> s = status();
	if (s["wpa_state"].empty())
		return false;
	const bool completed = s["wpa_state"] == "COMPLETED";
	const std::string current = decode_ssid(s["ssid"]);

	std::map<std::string, std::string> known;
	std::vector<stored_network> stored;
	if (!storedNetworks(stored))
		return false;
	for (size_t i = 0; i < stored.size(); i++)
		known[stored[i].name] = stored[i].id;
	/* a name may be stored more than once */
	if (completed)
		known[current] = s["id"];

	/* bssid, frequency, signal level, flags, ssid; one line per access point,
	 * of a network with several the strongest counts */
	std::map<std::string, size_t> index;
	std::vector<std::string> lines = split_fields(reply, '\n');
	for (size_t i = 1; i < lines.size(); i++)
	{
		std::vector<std::string> f = split_fields(lines[i], '\t');
		if (f.size() < 5)
			continue;
		std::string name = decode_ssid(f[4]);
		if (name.empty() || name.find_first_not_of('\0') == std::string::npos)
			continue;
		int signal = atoi(f[2].c_str()) * 100;
		flags[name] += f[3];

		std::map<std::string, size_t>::iterator it = index.find(name);
		if (it != index.end())
		{
			if (signal > networks[it->second].signal)
				networks[it->second].signal = signal;
			networks[it->second].type = type_of(flags[name]);
			continue;
		}

		wireless_network n;
		n.id = name;
		n.name = name;
		n.type = type_of(f[3]);
		n.known_id = known.count(name) ? known[name] : "";
		n.signal = signal;
		n.connected = completed && name == current;
		index[name] = networks.size();
		networks.push_back(n);
	}

	/* strongest first, as iwd orders them */
	for (size_t i = 1; i < networks.size(); i++)
		for (size_t j = i; j > 0 && networks[j].signal > networks[j - 1].signal; j--)
			std::swap(networks[j], networks[j - 1]);
	return true;
}

bool CWpaClient::storedNetworks(std::vector<stored_network> &stored)
{
	stored.clear();
	std::string list;
	if (!request("LIST_NETWORKS", list))
		return false;

	/* number, ssid, bssid, flags */
	std::vector<std::string> lines = split_fields(list, '\n');
	for (size_t i = 1; i < lines.size(); i++)
	{
		std::vector<std::string> f = split_fields(lines[i], '\t');
		if (f.size() < 3)
			continue;
		stored_network n;
		n.id = f[0];
		n.name = decode_ssid(f[1]);
		n.any = f[1].empty() && f[2] == "any";
		n.disabled = f.size() > 3 && f[3].find("[DISABLED]") != std::string::npos;
		stored.push_back(n);
	}
	return true;
}

/* a new network in the list of wpa_supplicant, its number or -1 */
int CWpaClient::addNetwork(const std::string &ssid, std::string &passphrase, const std::string &type, bool hidden)
{
	/* wpa_supplicant reads "FAIL" as the number 0, that of a stored network */
	std::string reply;
	if (!request("ADD_NETWORK", reply) || reply.empty() || !isdigit((unsigned char)reply[0]))
	{
		wipe(passphrase);
		return -1;
	}
	int id = atoi(reply.c_str());
	std::string n = reply.substr(0, reply.find_first_of("\r\n"));

	bool ok = requestOk("SET_NETWORK " + n + " ssid " + hex(ssid));
	if (ok && hidden)
		ok = requestOk("SET_NETWORK " + n + " scan_ssid 1");
	if (ok && type == "open")
		ok = requestOk("SET_NETWORK " + n + " key_mgmt NONE");
	else if (ok)
	{
		/* a network that offers SAE only needs it, with management frame protection */
		const std::string &f = flags[ssid];
		if (offers(f, "SAE") && !offers(f, "PSK"))
			ok = requestOk("SET_NETWORK " + n + " key_mgmt SAE") && requestOk("SET_NETWORK " + n + " ieee80211w 2");
		std::string cmd = "SET_NETWORK " + n + " psk \"" + passphrase + "\"";
		ok = ok && requestOk(cmd);
		wipe(cmd);
	}
	wipe(passphrase);

	if (!ok)
	{
		requestOk("REMOVE_NETWORK " + n);
		return -1;
	}
	return id;
}

/* selects a network and waits until it is connected, CONNECT_OK, turns out not
 * to work, CONNECT_FAILED, or nobody is left who could tell, CONNECT_UNAVAILABLE */
int CWpaClient::activate(int fd, const std::string &id)
{
	std::string reply;
	if (!request(fd, "SELECT_NETWORK " + id, reply))
		return CONNECT_UNAVAILABLE;
	if (reply.compare(0, 2, "OK") != 0)
		return CONNECT_FAILED;

	/* the network tried before may still be reported as given up */
	std::vector<std::string> events(1, "CTRL-EVENT-CONNECTED");
	events.push_back("CTRL-EVENT-SSID-TEMP-DISABLED id=" + id + " ");
	events.push_back("CTRL-EVENT-NETWORK-NOT-FOUND");
	events.push_back("CTRL-EVENT-TERMINATING");
	int not_found = 0;
	bool given_up = false;
	const long long end = now_ms() + CONNECT_TIMEOUT_MS;
	for (;;)
	{
		/* The events only say when to look. A connection may be lost again
		 * by then, for the network in use none comes at all, and neither a
		 * service that hangs nor a pulled adapter is sure to report itself:
		 * in the middle of the handshake it looks like a wrong passphrase */
		std::map<std::string, std::string> s = status();
		if (is_gone(ifname, s))
			return CONNECT_UNAVAILABLE;
		if (s["wpa_state"] == "COMPLETED" && s["id"] == id)
			return CONNECT_OK;

		const int left = (int)(end - now_ms());
		if (given_up || left <= 0)
			return CONNECT_FAILED;
		std::string event;
		if (!waitEvent(fd, events, event, std::min(left, STATUS_TIMEOUT_MS)))
			continue;
		if (event.compare(0, events[3].length(), events[3]) == 0)
			return CONNECT_UNAVAILABLE;
		if (event.compare(0, events[1].length(), events[1]) == 0)
			given_up = true;
		/* a scan may miss an access point, and a driver that scans for
		 * one SSID at a time looks for a hidden network only in every
		 * other scan; wpa_supplicant goes on scanning */
		if (event.compare(0, events[2].length(), events[2]) == 0 && ++not_found == SCANS_WITHOUT_NETWORK)
			given_up = true;
	}
}

/* connects to a network over an attached socket and keeps it when it works */
int CWpaClient::select(int fd, const std::string &id, const std::string &name, bool added)
{
	std::string reply;
	std::map<std::string, std::string> before = status();
	std::vector<stored_network> stored;
	/* there is a way back only to what is known */
	if (before["wpa_state"].empty() || !storedNetworks(stored))
	{
		if (added)
			request(fd, "REMOVE_NETWORK " + id, reply);
		return CONNECT_UNAVAILABLE;
	}
	const bool was_connected = before["wpa_state"] == "COMPLETED";

	/* When it fails everything is put back, also with a service that hangs:
	 * it finds the requests in its queue when it goes on */
	const int result = activate(fd, id);
	const bool connected = result == CONNECT_OK;
	if (!connected && added)
		request(fd, "REMOVE_NETWORK " + id, reply);
	/* what was entered anew replaces what was stored under that name */
	removeNetworks(connected && added ? name : "", id);

	/* Left to itself, wpa_supplicant now joins any stored network in reach,
	 * and nobody asks for an address there. So go back to the network that
	 * was in use, and stay disconnected when there was none. A box that was
	 * searching goes on with that: between two searches it is disconnected
	 * too, but its DHCP client still runs */
	if (!connected && was_connected && before["id"] != id)
		activate(fd, before["id"]);
	else if (!connected && dhcp_client(ifname) == 0 &&
		 (before["wpa_state"] == "DISCONNECTED" || before["wpa_state"] == "INACTIVE"))
		request(fd, "DISCONNECT", reply);

	/* while no other network is enabled yet that could be joined instead */
	if (connected)
		prefer(id);

	/* SELECT_NETWORK disables every other network, on the way back also the
	 * one that was tried, and enables the one it is for. They are to stay
	 * usable or unusable as they were, only a network that was chosen and
	 * works is enabled from now on */
	for (size_t i = 0; i < stored.size(); i++)
	{
		if (!stored[i].disabled)
			request(fd, "ENABLE_NETWORK " + stored[i].id, reply);
		else if (stored[i].id == id && !added && !connected)
			request(fd, "DISABLE_NETWORK " + id, reply);
	}

	const bool saved = connected && saveConfig();
	/* The former network may be out of reach by now. Then wpa_supplicant joins
	 * another stored one when it can, and the address of the former network is
	 * of no use there. Only an address that neither a DHCP client has asked
	 * for nor the entry of the interface is left alone: it was set by hand */
	const bool by_hand = dhcp_client(ifname) == 0 && has_address(ifname) && !hasDhcp(ifname);
	if (connected || (was_connected && result != CONNECT_UNAVAILABLE && !by_hand))
		startDhcp();
	if (!connected)
		return result;
	return saved ? CONNECT_OK : CONNECT_NOT_SAVED;
}

/* takes every stored network of this name out of the list but the one to keep,
 * and always those that name neither an SSID nor a BSSID: they stand for any
 * open network in reach. The config that comes with wpa_supplicant has one */
void CWpaClient::removeNetworks(const std::string &name, const std::string &keep)
{
	std::vector<stored_network> stored;
	storedNetworks(stored);
	for (size_t i = 0; i < stored.size(); i++)
		if (stored[i].id != keep && (stored[i].any || (!stored[i].name.empty() && stored[i].name == name)))
			requestOk("REMOVE_NETWORK " + stored[i].id);
}

/* Among networks of the same priority wpa_supplicant takes the one it likes
 * best, whenever it starts. The network that was chosen last is to come first,
 * the others keep their order and are joined when it is out of reach */
void CWpaClient::prefer(const std::string &id)
{
	std::vector<stored_network> stored;
	storedNetworks(stored);
	/* no priority reaches these two, so without an answer for this network
	 * or without another one the order stays as it is */
	long long own = LLONG_MAX, highest = LLONG_MIN;
	for (size_t i = 0; i < stored.size(); i++)
	{
		std::string reply;
		if (!request("GET_NETWORK " + stored[i].id + " priority", reply))
			return;
		char *end = NULL;
		const long long priority = strtoll(reply.c_str(), &end, 10);
		/* it was removed in between */
		if (end == reply.c_str())
			continue;
		if (stored[i].id == id)
			own = priority;
		else
			highest = std::max(highest, priority);
	}
	/* wpa_supplicant keeps it in an int */
	if (own <= highest && highest < INT_MAX)
		requestOk("SET_NETWORK " + id + " priority " + to_string(highest + 1));
}

/* stores the networks for the next start. wpa_supplicant refuses to write its
 * config file unless update_config is set, a line the file may lack. It writes
 * a second file that then takes the place of the first, and creates it with
 * the rights its umask leaves, while the passphrases in it are for root only.
 * One that is there already keeps its rights, so nothing is written without
 * it. On a full file system wpa_supplicant replaces the file with an empty or
 * cut one and still reports success */
bool CWpaClient::saveConfig()
{
	static const char tmp[] = WPA_CONFIG ".tmp";
	unlink(tmp);
	const int file = ::open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (file < 0)
	{
		perror(tmp);
		return false;
	}
	struct statvfs fs;
	const bool full = fstatvfs(file, &fs) == 0 &&
			  (unsigned long long)fs.f_bfree * fs.f_frsize < CONFIG_ROOM;
	::close(file);

	std::string reply;
	const bool asked = !full && requestOk("SET update_config 1");
	const bool answered = asked && request("SAVE_CONFIG", reply);
	const bool saved = answered && reply.compare(0, 2, "OK") == 0;
	/* It is still there when it was not written. A service that hangs may do
	 * that later, and has to find it then */
	if (!asked || answered)
		unlink(tmp);
	if (!saved)
	{
		printf("CWpaClient::saveConfig: the config of wpa_supplicant is not written%s\n", full ? ", no space left" : "");
		return false;
	}
	if (chmod(WPA_CONFIG, 0600) < 0)
		perror(WPA_CONFIG);
	return true;
}

/* ifupdown runs udhcpc with this pid file and ends it by it */
static std::string dhcp_pidfile(const std::string &ifname)
{
	return "/var/run/udhcpc." + ifname + ".pid";
}

/* the DHCP client of an interface, 0 when none runs. A pid file that was left
 * behind may name any process by now */
static pid_t dhcp_client(const std::string &ifname)
{
	int pid = 0;
	FILE *f = fopen(dhcp_pidfile(ifname).c_str(), "r");
	if (!f)
		return 0;
	if (fscanf(f, "%d", &pid) != 1 || pid < 0)
		pid = 0;
	fclose(f);

	char buf[256];
	snprintf(buf, sizeof(buf), "/proc/%d/cmdline", pid);
	f = fopen(buf, "r");
	if (!f)
		return 0;
	const size_t len = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	return std::string(buf, len).find("udhcpc." + ifname + ".pid") != std::string::npos ? pid : 0;
}

static bool has_address(const std::string &ifname)
{
	std::string interface = ifname, address, netmask, broadcast;
	netGetIP(interface, address, netmask, broadcast);
	return !address.empty();
}

/* The DHCP client of ifupdown gave up while there was no network, and one that
 * got an address in another network would go on asking for that one. It ends
 * along with the service of neutrino and is to leave the address alone then,
 * so only stopDhcp() has it given back */
void CWpaClient::startDhcp()
{
	bool automatic_start;
	std::string address, netmask, broadcast, gateway;
	if (getInetAttributes(ifname, automatic_start, address, netmask, broadcast, gateway))
		return;

	stopDhcp(ifname);

	std::string udhcpc = find_executable("udhcpc");
	if (udhcpc.empty())
	{
		printf("CWpaClient::startDhcp: udhcpc not found\n");
		return;
	}
	my_system(7, udhcpc.c_str(), "-b", "-p", dhcp_pidfile(ifname).c_str(), "-i", ifname.c_str(), "-S");
}

/* waits until the DHCP client has ended */
static bool dhcp_client_ends(const std::string &ifname, pid_t pid)
{
	const long long end = now_ms() + DHCP_STOP_TIMEOUT_MS;
	while (dhcp_client(ifname) == pid)
	{
		if (now_ms() >= end)
			return false;
		usleep(50 * 1000);
	}
	return true;
}

/* The client gives its address back and takes it off the interface along with
 * the routes, and then ends. Nothing may be set up before it is gone. Two
 * signals that wait for it at once may be handled in the reverse order, and
 * it would end without the rest. It does not listen while its script runs, so
 * one whose script hangs is ended the hard way, or two would be at work */
void CWpaClient::stopDhcp(const std::string &ifname)
{
	const pid_t pid = dhcp_client(ifname);
	if (pid == 0 || kill(pid, SIGUSR2) < 0)
		return;

	const long long end = now_ms() + DHCP_RELEASE_TIMEOUT_MS;
	do
		usleep(50 * 1000);
	while (has_address(ifname) && now_ms() < end);

	if (kill(pid, SIGTERM) < 0 || dhcp_client_ends(ifname, pid))
		return;
	/* in the background it leads a process group of its own, with the script in
	 * it: that one would go on later and take the next address away */
	kill(getpgid(pid) == pid ? -pid : pid, SIGKILL);
	dhcp_client_ends(ifname, pid);
	unlink(dhcp_pidfile(ifname).c_str());
	netClearIP(ifname);
}

/* adds a network and connects to it */
int CWpaClient::connectNew(int fd, const std::string &ssid, std::string &passphrase, const std::string &type, bool hidden)
{
	const int id = addNetwork(ssid, passphrase, type, hidden);
	if (id < 0)
	{
		/* it was refused, or nobody is there any more */
		std::map<std::string, std::string> s = status(STATUS_TIMEOUT_MS);
		return is_gone(ifname, s) ? CONNECT_UNAVAILABLE : CONNECT_FAILED;
	}
	char n[16];
	snprintf(n, sizeof(n), "%d", id);
	return select(fd, n, ssid, true);
}

int CWpaClient::connect(const wireless_network &network, std::string &passphrase)
{
	if (!available())
	{
		wipe(passphrase);
		return CONNECT_UNAVAILABLE;
	}
	/* a stored one may be of any kind, it was set up by hand then */
	if (network.known_id.empty() && network.type != "open" && network.type != "psk")
	{
		wipe(passphrase);
		return CONNECT_NOT_SUPPORTED;
	}

	int fd = open(true);
	if (fd < 0)
	{
		wipe(passphrase);
		return CONNECT_UNAVAILABLE;
	}

	int result;
	if (!network.known_id.empty())
	{
		wipe(passphrase);
		result = select(fd, network.known_id, network.name, false);
	}
	else
		result = connectNew(fd, network.name, passphrase, network.type, false);

	detach(fd);
	return result;
}

int CWpaClient::connectHidden(const std::string &ssid, std::string &passphrase)
{
	if (!available())
	{
		wipe(passphrase);
		return CONNECT_UNAVAILABLE;
	}

	/* the list of networks lacks the name, and with it whether SAE is needed */
	if (!flags.count(ssid))
	{
		std::vector<wireless_network> networks;
		if (!scanFor(ssid, SCAN_TIMEOUT_MS) || !getNetworks(networks))
		{
			wipe(passphrase);
			return CONNECT_UNAVAILABLE;
		}
	}
	const std::string type = flags.count(ssid) ? type_of(flags[ssid]) : "";
	if (!type.empty() && type != "open" && type != "psk")
	{
		wipe(passphrase);
		return CONNECT_NOT_SUPPORTED;
	}

	int fd = open(true);
	if (fd < 0)
	{
		wipe(passphrase);
		return CONNECT_UNAVAILABLE;
	}

	int result = connectNew(fd, ssid, passphrase, passphrase.empty() ? "open" : "psk", true);

	detach(fd);
	return result;
}

bool CWpaClient::disconnect()
{
	if (!available() || !requestOk("DISCONNECT"))
		return false;
	stopDhcp(ifname);
	/* a client that ended along with the service of neutrino has left it */
	if (has_address(ifname) && hasDhcp(ifname))
		netClearIP(ifname);
	return true;
}

bool CWpaClient::forget(const wireless_network &network)
{
	if (network.known_id.empty() || !available())
		return false;
	/* else wpa_supplicant goes on to another stored network by itself, and
	 * nobody asks for an address there */
	if (network.connected)
		disconnect();
	if (!requestOk("REMOVE_NETWORK " + network.known_id))
		return false;
	removeNetworks(network.name, "");
	return saveConfig();
}
