/*
 * nhttpd_bridge.h - nhttpd's hook into the REST layer
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * Two hooks. The first, attached ahead of every other, refuses a request
 * that names another box. The second, attached behind nhttpd's
 * authentication and before every hook that claims a URL by its file
 * extension, answers the API. It claims the API namespace in
 * the prepare pass, so no legacy hook sees the request, and answers in the
 * send pass by handing the request to httpd::dispatch() and the Response
 * back into the hook handler in api mode.
 *
 * This header is read from src/nhttpd, which is built without exceptions;
 * it names nothing of the layer beyond a forward declaration. The catch
 * for anything the layer throws is in the implementation, which is built
 * with them.
 */

#ifndef __httpd_nhttpd_bridge_h__
#define __httpd_nhttpd_bridge_h__

#include <string>

#include "yhook.h"

namespace httpd
{
struct Response;
}

namespace nhttpd_bridge
{
/* What the transport does with a whole-file answer of a known length once
   the request's Range header (raw value, empty for none) is read against
   it: the code to state, the stretch to send, and the Content-Range line
   where one belongs. Only a 200 takes ranges - everything else sends the
   whole file under its own code, which is what the source's server does. A 416
   sends no file at all; the caller answers with a problem document that
   carries content_range, so a caller that asked past the end can work out
   what to ask for without fetching anything. */
struct FdPlan
{
	int code;
	uint64_t offset;
	uint64_t length;
	std::string content_range;
};
FdPlan planFdAnswer(int code, uint64_t file_length, const std::string &range_header);

/* Whether the file a route answers with (fd) is held back: one of the files
   that hold who may reach the box, by inode (yprotect); one without a name,
   unless own_unnamed says it may go out without one (Response::fd_own_unnamed),
   which spares it that question alone; and one that lies in /proc, /sys or
   /dev, own_unnamed or not. The other files of the configuration directory
   go out of a route's answer, the storage file route's and the configuration
   documents included, unless the start closed that directory; and none at all
   while the start has closed every file (coreapi::accessfiles::closeEveryFile). */
bool heldBack(int fd, bool own_unnamed);

#ifdef ENABLE_MCP
/* What the head an admission of /mcp left on hh for the send pass still carries as its
   Authorization header, for a case: false where hh holds no such admission. */
bool admittedAuthorizationForTest(const CyhookHandler *hh, std::string *out);
#endif
}

#include "httpd/server_control.h"

/* The request boundary: whether the request names this box in its Host header
   (httpd/authority.h, hostHeaderAccepted), asked for every request before any
   other hook sees it, API and legacy alike. Attached first, ahead of the login.
   A hook sees a request once it has been read: the body of an API request, at
   most 1 MiB, is in memory by then. A POST outside the API, and every request
   to an exact API target with rules of its own (yhook.h, TApiAdmission), is
   asked the same by the request reader before a byte of its body is read, and
   refused there with the same answer (yrequest.cpp, HandlePost and
   HandleApiRequest).

   A request that names another box is answered 400: under the API addresses
   with the problem document no-authority, everywhere else with a short page in
   plain text that says how to reach the box by its address and where a name is
   added. A request carrying the header twice in two spellings is refused the
   same way, so every later reader of the header reads the one that was
   checked. */
class CAuthorityGate : public Cyhook
{
public:
	virtual std::string getHookName(void) { return "authority"; }
	virtual std::string getHookVersion(void) { return "1.0.0"; }
	virtual THandleStatus Hook_PrepareResponse(CyhookHandler *hh);
	/* The refusal into the handler, filled as session_init fills it: what
	   Hook_PrepareResponse answers such a request with, and what the request
	   reader sends for a request it refuses before the body. HANDLED_ERROR, or
	   HANDLED_ABORT where not even the fixed failure could be made. */
	static THandleStatus refuse(CyhookHandler *hh);
};

class CApiBridge : public Cyhook
{
public:
	CApiBridge();
	virtual ~CApiBridge();

	virtual std::string getHookName(void) { return "api bridge"; }
	virtual std::string getHookVersion(void) { return "1.0.0"; }
	virtual THandleStatus Hook_PrepareResponse(CyhookHandler *hh);
	virtual THandleStatus Hook_SendResponse(CyhookHandler *hh);
	// The stream pass: hands a carried answer - a program's output, a
	// relayed address, the event stream - to a thread of its own (carry.h)
	// and returns as soon as it runs there, or answers its refusal as an
	// ordinary answer.
	virtual THandleStatus Hook_SendStream(CyhookHandler *hh, CySocket *sock);

	// Whether the tables are ones this server can answer from. Asked once
	// before the hook is attached; a false answer keeps it off, with why.
	static bool routesOk(std::string *why);
	// The prefixes this hook answers, told to the core so the request reader
	// treats them as API targets. With --enable-mcp also /mcp, as an exact
	// target with a limit and an admission of its own (yhook.h, TApiAdmission).
	static void registerPrefixes();
	/* Everything this hook keeps running beside the requests - the event
	   streams and the carried answers - started with the server and ended
	   with it, each behind the exception barrier every entry from nhttpd
	   has. startStreams opens the door to carried answers again; a job an
	   earlier stop ended stays ended. stopStreams closes it, cancels every
	   carried answer, stops the event streams and waits for them as long as
	   it takes, and waits for the carried answers up to carry::stopBoundMs():
	   they run on threads of their own and touch no hook.

	   With --enable-mcp, startStreams also wires /mcp to the box's tools,
	   where their table is one it can answer from, and stopStreams unwires it
	   and closes its calls before anything else stops; a call still running
	   is waited for with the other carried answers. */
	static void startStreams();
	static void stopStreams();
	// Whether this request is one of ours, on the decoded url.
	static bool claims(const CyhookHandler *hh);
	// Response into the hook handler: status, headers, body; a file as its
	// descriptor; a carried answer (a program to run, an address to relay,
	// the event stream) handed to the stream pass, or refused with 501 where
	// nothing carries its kind.
	static void answerWith(CyhookHandler *hh, const httpd::Response &r);
};

#endif /* __httpd_nhttpd_bridge_h__ */
