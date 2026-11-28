/***********************************************************************************
 *   upnpclient.h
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

#ifndef __UPNP_H
#define __UPNP_H

#include <utility>
#include <list>
#include <vector>
#include <string>

#define MULTICAST_PORT 1900
#define MULTICAST_IP   "239.255.255.250"

typedef std::pair<std::string, std::string> UPnPAttribute;

struct UPnPIcon
{
	std::string mimetype;
	std::string url;
	int         width;
	int         heigth;
	int         depth;
};

class CUPnPService;

/******************************************
 * Class: CUPnPDevice
 ******************************************/

class CUPnPDevice
{
  friend class CUPnPService;
  friend class CUPnPSocket;

private:
  std::string  descurl;
  std::list<CUPnPService> services;
  // static: the services keep a pointer to the device that built them, and
  // that device is a temporary that Discover copies into its result
  static std::string HTTP(std::string url,std::string post="", std::string action="");
  static bool check_response(std::string header, std::string& charset, std::string& rcode);
  std::list<UPnPIcon> icons;

public:
  std::string friendlyname;
  std::string devicetype;
  std::string manufacturer;
  std::string manufacturerurl;
  std::string modeldescription;
  std::string modelname;
  std::string modelnumber;
  std::string modelurl;
  std::string serialnumber;
  std::string udn;
  std::string upc;
  std::list<UPnPAttribute> SendSOAP(std::string service, std::string action, std::list<UPnPAttribute> attribs);
  std::list<std::string> GetServices(void);
  std::list<UPnPIcon> GetIcons() const { return icons; };

  CUPnPDevice(std::string url);
  ~CUPnPDevice();
};

/******************************************
 * Class: CUPnPService
 ******************************************/

class CUPnPService
{

public:
  std::string  controlurl;
  std::string  eventurl;
  std::string  servicename;
  CUPnPDevice *device;

  CUPnPService(CUPnPDevice *dev, std::string curl, std::string eurl, std::string service);
  ~CUPnPService();
  std::list<UPnPAttribute> SendSOAP(std::string action, std::list<UPnPAttribute> attribs);
};

/******************************************
 * Class: CUPnPSocket
 ******************************************/

class CUPnPSocket
{

public:
  CUPnPSocket();
  ~CUPnPSocket();

  void SetTTL(int ttl);
  std::vector<CUPnPDevice> Discover(std::string service);
  // the same, sent to another address than the SSDP multicast group (tests)
  std::vector<CUPnPDevice> Discover(std::string service, const std::string &ip, int port);

private:
  int m_socket;

};

/* A resource of a ContentDirectory answer with neither a size nor a duration
   is a live stream: xupnpd gives the channels of its playlists size="0" and
   no duration, while a file carries its size. size and duration are the
   attributes of <res> as read, "" or "0" when missing. */
inline bool upnpResourceIsLive(const std::string &size, const std::string &duration)
{
	return (size.empty() || size == "0") && duration.empty();
}

#endif
