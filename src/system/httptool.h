/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

	Kommentar:

	Diese GUI wurde von Grund auf neu programmiert und sollte nun vom
	Aufbau und auch den Ausbaumoeglichkeiten gut aussehen. Neutrino basiert
	auf der Client-Server Idee, diese GUI ist also von der direkten DBox-
	Steuerung getrennt. Diese wird dann von Daemons uebernommen.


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


#ifndef __httptool__
#define __httptool__

#include <gui/widget/progresswindow.h>
#include <curl/curl.h>

#include <functional>
#include <string>

/* A User-Agent that names the program, where its makers are found and why it
   asks, for services that refuse a generic one. The reason is a string
   literal or a std::string, e.g. NEUTRINO_USER_AGENT("IMDb lookup").
   PACKAGE_NAME, PACKAGE_VERSION and PACKAGE_URL come from config.h, which the
   file using this has to include. */
#define NEUTRINO_USER_AGENT(reason) \
	(std::string(PACKAGE_NAME "/" PACKAGE_VERSION " (" PACKAGE_URL "; ") + (reason) + ")")

class CHTTPTool
{
	private:
		std::string userAgent;
		std::string extraHeader;
		int	iGlobalProgressEnd;
		int	iGlobalProgressBegin;
		long	lastHttpCode;
		bool	verifyTls;
		bool	lastTlsFailure;

		std::function<bool()>	abortCheck;
		CProgressWindow*	statusViewer;
#if !CURL_AT_LEAST_VERSION( 7,32,0 )
		static int show_progress_old(void *clientp, double dltotal, double dlnow, double ultotal, double ulnow);
#endif
		static int show_progress(void *clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow);
		static size_t CurlWriteToString(void *ptr, size_t size, size_t nmemb, void *data);

	public:
		CHTTPTool();
		void setStatusViewer( CProgressWindow* statusview );
		/* Set an extra HTTP header sent with the next download call, e.g.
		 * "X-Tuxbox-Service-Key: <value>". Pass an empty string to clear. */
		void setExtraHeader(const std::string& header);
		/* The User-Agent sent from the next call on. Some services refuse
		 * a generic one and want the program and a way to reach its makers. */
		void setUserAgent(const std::string& ua) { userAgent = ua; }
		/* Asked again and again while a request runs, on its thread, from
		 * the next call on. An answer of true ends the request as failed.
		 * An empty function asks nothing. */
		void setAbortCheck(const std::function<bool()> &check) { abortCheck = check; }
		/* HTTP response code of the last request (0 if none). */
		long getLastHttpCode() const { return lastHttpCode; }
		/* From the next call on: check certificate and host name of an
		 * https server, and follow a redirect only to https or, from
		 * plain http, within the same origin. Off by default. */
		void setVerifyTls(bool on) { verifyTls = on; }
		/* True when the last call failed in the TLS handshake or the
		 * certificate check, or on a redirect refused by setVerifyTls(). */
		bool lastFailureWasTls() const { return lastTlsFailure; }

		bool downloadFile( const std::string & URL, const char * const downloadTarget, int globalProgressEnd=-1, int connecttimeout=10000, int timeout=1800);
		std::string downloadString(const std::string & URL, int globalProgressEnd=-1, int connecttimeout=10000, int timeout=1800);

};


#endif
