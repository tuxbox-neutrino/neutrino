/***********************************************************************************
 *   UPNPSocket.cpp
 *
 *   Copyright (c) 2007 Jochen Friedrich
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
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 *
 ***********************************************************************************/

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <stdlib.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <time.h>
#include <stdio.h>
#include <set>
#include "upnpclient.h"

// SSDP runs over UDP, and one search packet that gets lost (WLAN, switch
// with IGMP snooping) meant a server missing from the list; send it a few
// times. Answers come within MX seconds of each search.
static const int kSearches = 3;
static const int kSearchGapMs = 100;
static const int kSearchMx = 3;

static long long now_ms()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

CUPnPSocket::CUPnPSocket()
{
	struct sockaddr_in sockudp;
	int opt=1;

	m_socket = socket(PF_INET, SOCK_DGRAM, 0);
	if (m_socket < 0)
		throw std::runtime_error(std::string("create UDP socket"));

	memset(&sockudp, 0, sizeof(struct sockaddr_in));
	sockudp.sin_family = AF_INET;
	sockudp.sin_addr.s_addr = INADDR_ANY;

	if (setsockopt(m_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)))
	{
		close(m_socket);
		throw std::runtime_error(std::string("socket option"));
	}

	if (bind(m_socket, (struct sockaddr*) &sockudp, sizeof(struct sockaddr_in)))
	{
		close(m_socket);
		throw std::runtime_error(std::string("bind"));
	}
}

CUPnPSocket::~CUPnPSocket()
{
	close(m_socket);
}

void CUPnPSocket::SetTTL(int ttl)
{
	int result;

	result = setsockopt(m_socket, IPPROTO_IP, IP_TTL, (char *)&ttl, sizeof(ttl));
	if (result)
		throw std::runtime_error(std::string("set ttl"));
}

std::vector<CUPnPDevice> CUPnPSocket::Discover(std::string service)
{
	return Discover(service, MULTICAST_IP, MULTICAST_PORT);
}

// the description URL from the LOCATION header of one SSDP answer
static std::string location_of(const std::string &answer)
{
	std::stringstream reply(answer);
	std::string line;

	while (getline(reply, line))
	{
		std::string::size_type pos = line.find("\r", 0);
		if (pos != std::string::npos)
			line.erase(pos);
		if (strncasecmp(line.c_str(), "location:", 9))
			continue;
		line.erase(0, 9);
		while ((!line.empty()) && ((line[0] == ' ') || (line[0] == '\t')))
			line.erase(0, 1);
		if (line.substr(0,7) == "http://")
			return line;
	}
	return "";
}

std::vector<CUPnPDevice> CUPnPSocket::Discover(std::string service, const std::string &ip, int port)
{
	struct sockaddr_in sockudp;
	std::stringstream command;
	std::string commandstr;
	std::vector<CUPnPDevice> devices;
	std::vector<std::string> locations;
	std::set<std::string> seen;
	int result, answers = 0;
	struct pollfd fds[1];
	char bufr[1536];

	memset(&sockudp, 0, sizeof(struct sockaddr_in));
	sockudp.sin_family = AF_INET;
	sockudp.sin_port = htons(port);
	sockudp.sin_addr.s_addr = inet_addr(ip.c_str());

	command << "M-SEARCH * HTTP/1.1\r\n" <<
	           "HOST: " << ip << ":" << port << "\r\n" <<
		   "ST: " << service << "\r\n" <<
		   "MAN: \"ssdp:discover\"\r\n" <<
		   "MX: " << kSearchMx << "\r\n" <<
		   "\r\n";

	commandstr = command.str();

	fds[0].fd = m_socket;
	fds[0].events = POLLIN;

	// gather the description URLs first and fetch them afterwards, so a slow
	// server does not keep the others' answers waiting
	const long long start = now_ms();
	const long long deadline = start + (kSearches - 1) * kSearchGapMs + (kSearchMx + 1) * 1000;
	int sent = 0;
	for (;;)
	{
		long long now = now_ms();
		if (sent < kSearches && now >= start + sent * kSearchGapMs)
		{
			result = sendto(m_socket, commandstr.c_str(), commandstr.size(), 0, (struct sockaddr*) &sockudp, sizeof(struct sockaddr_in));
			if (result < 0 && sent == 0)
				throw std::runtime_error(std::string(strerror(errno)));
			sent++;
			continue;
		}
		if (now >= deadline)
			break;

		long long until = deadline;
		if (sent < kSearches)
			until = start + sent * kSearchGapMs;
		result = poll(fds, 1, (int) (until - now));
		if (result < 0)
		{
			if (errno == EINTR)
				continue;
			throw std::runtime_error(std::string("poll"));
		}
		if (result == 0)
			continue;

		result = recv(m_socket, bufr, sizeof(bufr), 0);
		if (result < 0)
		{
			if (errno == EINTR)
				continue;
			throw std::runtime_error(std::string("recv"));
		}
		answers++;

		std::string location = location_of(std::string(bufr, result));
		if (!location.empty() && seen.insert(location).second)
			locations.push_back(location);
	}

	// a description that cannot be read is asked for once more before the
	// server is left out
	for (std::vector<std::string>::iterator i = locations.begin(); i != locations.end(); ++i)
	{
		for (int attempt = 1; attempt <= 2; attempt++)
		{
			try
			{
				devices.push_back(CUPnPDevice(*i));
				break;
			}
			catch (std::runtime_error& error)
			{
				printf("CUPnPSocket::Discover: %s (attempt %d): %s\n", i->c_str(), attempt, error.what());
			}
		}
	}

	printf("CUPnPSocket::Discover: %d searches, %d answers, %d servers, %d read\n",
		sent, answers, (int) locations.size(), (int) devices.size());
	return devices;
}
