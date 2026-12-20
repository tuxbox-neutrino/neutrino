/*
 * satiprtsp.h - RTSP requests of a SAT>IP client, and the answers
 *
 * Copyright (C) 2026 Tuxbox-Project (SAT>IP server, RTSP)
 *
 * License: GPL-2.0-or-later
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
 * Reads one request from the start of a buffer and writes a response.
 * Plain code over bytes: no I/O, no global state.
 */

#ifndef __SATIPRTSP_H__
#define __SATIPRTSP_H__

#include <stddef.h>

#include <string>
#include <utility>
#include <vector>

namespace satip
{

/* HttpGet: a GET of HTTP 1.0 or 1.1, the one request of that protocol that
   is read. Other: a method of RTSP the server does not serve. */
enum Method { Options, Describe, Setup, Play, Teardown, HttpGet, Other };

/* Udp: RTP/AVP;unicast;client_port=a-b with b == a + 1. Tcp: RTP/AVP/TCP.
   BadTransport: a Transport header that is neither. */
enum TransportKind { NoTransport, Udp, Tcp, BadTransport };

struct Request
{
	Method        method;
	/* HttpGet: the path. */
	std::string   uri;
	/* HttpGet: 0, as such a request has none. */
	int           cseq;
	/* The value of the Session header up to its first ';', without the
	   blanks around it. has_session: the header was there, also with an
	   empty value. */
	std::string   session;
	bool          has_session;
	/* A Connection header names the token close, in any case: the client
	   wants the connection closed after the answer. */
	bool          close;
	TransportKind transport;
	int           port_rtp;
	int           port_rtcp;
	/* The values of the Accept headers, joined with ", ". */
	std::string   accept;
	/* The value of the first User-Agent header without the blanks and
	   tabs around it, cut to kMaxAgent bytes, with '?' for each tab and
	   each byte past ASCII left in it. A request whose head holds another
	   control character is no request. */
	std::string   agent;
};

/* NeedMore: the request is not complete yet. Bad: not a request. TooLong:
   past kMaxRequest without an end. Skip: used bytes that are no request (a
   frame of interleaved data, empty lines) and are passed over. Got: out is
   a request of used bytes. */
enum Read { NeedMore, Bad, TooLong, Skip, Got };

const size_t kMaxRequest = 4096;
const int kMaxHeaders = 32;
const size_t kMaxAgent = 64;

Read readRequest(const char *buf, size_t len, Request &out, size_t &used);

/* Whether the first line of what has come is that of an HTTP request: its
   last word begins with "HTTP/". */
bool httpRequestLine(const char *buf, size_t len);

typedef std::vector<std::pair<std::string, std::string> > Headers;

/* body: what follows the head. Its length is named when it is not empty. */
std::string response(int status, int cseq, const Headers &headers, const std::string &body = std::string());

/* rtsp://<address>/, with the port behind the address when it is not 554. */
std::string rtspBase(const std::string &address, int port);

}

#endif
