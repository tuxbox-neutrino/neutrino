/*
 * nhttpd_bridge.cpp - nhttpd's hook into the REST layer
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#include <config.h>

#include "nhttpd_bridge.h"

#include "httpd/auth.h"
#include "httpd/authority.h"
#include "httpd/byterange.h"
#include "httpd/carry.h"
#include "httpd/endpoint.h"
#include "httpd/events.h"
#include "httpd/http.h"
#include "httpd/router.h"
#include "httpd/login_bridge.h"
#include "httpd/server.h"
#include "httpd/status.h"
#include "httpd/doc/openapi.h"
#include "coreapi/base/errors.h"
#include "coreapi/base/accessfiles.h"
#ifdef ENABLE_MCP
#include <openssl/crypto.h>

#include "httpd/webconfig.h"
#include "httpd/mcp/callrunner.h"
#include "httpd/mcp/contract.h"
#include "httpd/mcp/endpoint.h"
#include "httpd/mcp/homenet.h"
#include "httpd/mcp/routetools.h"
#include "httpd/mcp/tokens.h"
#include "httpd/mcp/wiring.h"
#endif

#include "helper.h"
#include "yprotect.h"
#include "ysocket.h"
#include <ylogging.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <string>

#include <strings.h>
#include <unistd.h>

namespace
{

const char kPrefixApi[] = "/api/v1";
const char kPrefixDoc[] = "/api/openapi.json";

httpd::Method methodOf(THttp_Method m)
{
	switch (m)
	{
		case M_GET:    return httpd::Get;
		case M_POST:   return httpd::Post;
		case M_PUT:    return httpd::Put;
		case M_DELETE: return httpd::Delete;
		case M_PATCH:  return httpd::Patch;
		case M_HEAD:   return httpd::Head;
		default:       return httpd::UnknownMethod;
	}
}

/* One value out of the raw query, decoded the way nhttpd decodes its own
   parameter list. Read here rather than off hh->ParamList so the bridge
   holds one reading of the request it was handed, target and all. */
std::string queryValue(const std::string &query, const char *name)
{
	const size_t nlen = strlen(name);
	size_t at = 0;
	while (at < query.size())
	{
		const size_t stop_at = query.find('&', at);
		const size_t stop = (stop_at == std::string::npos) ? query.size() : stop_at;
		const size_t eq = query.find('=', at);
		if (eq != std::string::npos && eq < stop && eq - at == nlen &&
		    query.compare(at, nlen, name) == 0)
			return decodeString(query.substr(eq + 1, stop - eq - 1));
		at = stop + 1;
	}
	return std::string();
}

/* The credentials off an nhttpd request: credentialsOf as compatible
   forks carry it in their server, with the MHD lookups replaced by
   nhttpd's own lists. The basic member is read whether or not the header carries the Bearer
   scheme, exactly as upstream does, and granted() never looks at it. */
httpd::Credentials credentialsOf(CyhookHandler *hh, const std::string &query)
{
	httpd::Credentials c;
	c.peer = hh->UrlData["clientaddr"];

	const std::string cookies = header_value(hh->HeaderList, "Cookie");
	if (!cookies.empty())
		c.cookie_token = httpd::cookieValue(cookies, httpd::sessionCookieName());

	const std::string authz = header_value(hh->HeaderList, "Authorization");
	if (!authz.empty())
	{
		c.bearer_token = httpd::bearerToken(authz);
		c.basic = httpd::basicCredential(authz);
	}

	c.csrf_header = header_value(hh->HeaderList, httpd::csrfHeaderName());
	c.query_token = queryValue(query, httpd::queryTokenName());
	c.start_ticket = queryValue(query, httpd::startTicketName());
	c.forwarded_for = header_value(hh->HeaderList, "X-Forwarded-For");
	return c;
}

// Where the request says it came from, against the Host the boundary accepted.
httpd::Provenance provenanceOf(CyhookHandler *hh)
{
	httpd::Provenance p;
	p.sec_fetch_site = header_value(hh->HeaderList, "Sec-Fetch-Site");
	p.origin = header_value(hh->HeaderList, "Origin");
	p.referer = header_value(hh->HeaderList, "Referer");
	p.host = header_value(hh->HeaderList, "Host");
	return p;
}

void takeProblem(CyhookHandler *hh, int code, coreapi::ErrorCode why, const char *detail)
{
	httpd::Response p = httpd::problemResponse(code, why, detail);
	httpd::addApiHeaders(p);
	hh->api_mode = true;
	hh->httpStatus = (HttpResponseType) p.code;
	hh->ResponseMimeType = p.content_type;
	hh->ResponseHeaders = p.headers;
	hh->yresult = p.body;
	hh->status = HANDLED_READY;
}

/* The answer as it leaves, for the suite's record of what each route
   answered, as upstream's server notes it after sending: the router notes
   what a route said, and this adds what only the door gives - the login
   gate's refusals, a body over the limit, and a code the range handling or
   the transport turned the route's answer into. Only for those, so the
   ordinary answer is not copied; one noted twice counts once. */
void noteSent(const CyhookHandler *hh, httpd::Method m, const std::string &path)
{
	httpd::Response sent;
	sent.code = (int) hh->httpStatus;
	sent.content_type = hh->ResponseMimeType;
	sent.body = hh->yresult;
	httpd::noteAnswer(m, path, sent);
}

// After a throw. The document is a literal, but a string assignment can
// still throw on a box out of memory, and a throw out of a handler is not
// caught by the block it sits in. So: try, and if even that fails, abort
// the answer without allocating -- the transport writes nothing and closes.
void takeFixedFailure(CyhookHandler *hh)
{
	try
	{
		hh->api_mode = true;
		hh->httpStatus = HTTP_INTERNAL_SERVER_ERROR;
		hh->ResponseHeaders.clear();
		hh->ResponseMimeType = httpd::problemContentType();
		hh->yresult = httpd::fixedProblem();
		hh->status = HANDLED_READY;
	}
	catch (...)
	{
		hh->status = HANDLED_ABORT;
	}
}

// The descriptor of a file answer is the bridge's from the moment the
// Response arrived; whatever path leaves answerWith(), including a throw
// out of a string assignment, closes it once.
struct HeldDescriptor
{
	int fd;
	explicit HeldDescriptor(int f) : fd(f) {}
	~HeldDescriptor()
	{
		if (fd >= 0)
			close(fd);
	}
	// hands the descriptor on; whoever took it closes it
	int take()
	{
		int taken = fd;
		fd = -1;
		return taken;
	}
private:
	HeldDescriptor(const HeldDescriptor &);
	HeldDescriptor &operator=(const HeldDescriptor &);
};

/* The two spellings a Content-Range has, written once so no two sites can
   disagree about the syntax, as compatible forks do in their server. Cast
   to the widest the format has: the values are sixty four bits wide. */
std::string sentRange(uint64_t first, uint64_t last, uint64_t length)
{
	char buf[96];
	std::snprintf(buf, sizeof(buf), "bytes %llu-%llu/%llu",
	              (unsigned long long) first, (unsigned long long) last,
	              (unsigned long long) length);
	return std::string(buf);
}

std::string noSuchRange(uint64_t length)
{
	char buf[64];
	std::snprintf(buf, sizeof(buf), "bytes */%llu", (unsigned long long) length);
	return std::string(buf);
}

} // namespace

namespace nhttpd_bridge
{

bool heldBack(int fd, bool own_unnamed)
{
	// one that may go out without a name as well, while the start has closed every file
	if (coreapi::accessfiles::everyFileClosed())
		return true;
	// own_unnamed spares the file the count of its names, and nothing else
	return yprotect::isProtected(fd, own_unnamed) || yprotect::inKeptPlace(fd, true);
}

FdPlan planFdAnswer(int code, uint64_t file_length, const std::string &range_header)
{
	FdPlan plan;
	plan.code = code;
	plan.offset = 0;
	plan.length = file_length;
	if (code != 200)
		return plan;

	uint64_t first = 0;
	uint64_t last = 0;
	const httpd::RangeAnswer asked = httpd::byteRangeOf(range_header, file_length, first, last);
	if (asked == httpd::RangeAnswer::Partial)
	{
		plan.code = 206;
		plan.offset = first;
		plan.length = last - first + 1;
		plan.content_range = sentRange(first, last, file_length);
	}
	else if (asked == httpd::RangeAnswer::Unsatisfiable)
	{
		plan.code = 416;
		plan.length = 0;
		plan.content_range = noSuchRange(file_length);
	}
	return plan;
}

} // namespace nhttpd_bridge

namespace
{

// A refusal of the boundary on the handler, through the API's header writer
// for both kinds, so the page in plain text carries nosniff and no-store too.
void refuseAtBoundary(CyhookHandler *hh, httpd::Response r)
{
	httpd::addApiHeaders(r);
	hh->api_mode = true;
	hh->httpStatus = (HttpResponseType) r.code;
	hh->ResponseMimeType = r.content_type;
	hh->ResponseHeaders = r.headers;
	hh->yresult = r.body;
}

} // namespace

#ifdef ENABLE_MCP
namespace
{

/* /mcp, the endpoint AI clients of the home network talk to: an exact API
   target with rules of its own (yhook.h, TApiAdmission), asked by the request
   reader before a byte of its body (admitMcp), answered in the send pass by
   the branch of Hook_SendResponse with what that admission decided
   (mcpAnswer), and carried on a thread of its own (carry.h, Call), because a
   tool may take seconds and without connection threads the thread that reads
   a request is the one that accepts every connection. */
const char kMcpTarget[] = "/mcp";

/* One call: what the admission decided, left on the handler from the reader to
   the send pass (CyhookHandler::Admitted), and with the body on its way to the
   job that answers it (Response::call). */
struct McpCall
{
	httpd::mcp::Head      head;
	httpd::mcp::Admission admission;
	std::string           body;
};

void releaseMcpCall(void *held)
{
	delete static_cast<McpCall *>(held);
}

/* The endpoint's own answer to a request it did not admit: 404, word for word
   the answer for a path nobody has. Reaches no tool and checks no token. */
httpd::Response notAdmitted()
{
	return httpd::mcp::answer(httpd::mcp::Head(), httpd::mcp::Admission(), std::string());
}

// How often a header was named, in any spelling, and the value it was first found with.
unsigned headerCount(const CStringList &headers, const char *name, std::string &first)
{
	unsigned count = 0;
	first.clear();
	for (CStringList::const_iterator it = headers.begin(); it != headers.end(); ++it)
	{
		if (strcasecmp(it->first.c_str(), name) != 0)
			continue;
		if (count == 0)
			first = it->second;
		++count;
	}
	return count;
}

/* The head as the endpoint reads it (mcp/endpoint.h). The reader refuses a
   request naming any of the counted headers twice, so each count is 0 or 1.
   From the home network, by the rule asked before this, so Origin::Lan.

   base is the address the request reached the box by, which the endpoint
   holds a page's Origin to: the scheme this server speaks and the Host the
   request boundary accepted, or the address and port the connection arrived
   on where the request names no Host. Empty where there is neither, which the
   endpoint answers with 503. */
httpd::mcp::Head mcpHeadOf(CyhookHandler *hh)
{
	httpd::mcp::Head h;
	h.method = methodOf(hh->Method);
	h.origin = httpd::Origin::Lan;

	const std::string scheme = (hh->WebserverConfigList["SSL"] == "true") ? "https://" : "http://";
	const std::string host = header_value(hh->HeaderList, "Host");
	const std::string local = hh->UrlData["localaddr"];
	if (!host.empty())
		h.base = scheme + host;
	else if (!local.empty())
		h.base = scheme + local;

	h.content_type = header_value(hh->HeaderList, "Content-Type");
	h.origin_header_count = headerCount(hh->HeaderList, "Origin", h.origin_header);
	h.authorization_count = headerCount(hh->HeaderList, "Authorization", h.authorization);
	h.protocol_version_count = headerCount(hh->HeaderList, "MCP-Protocol-Version", h.protocol_version);
	h.mcp_method_count = headerCount(hh->HeaderList, "Mcp-Method", h.mcp_method);
	h.mcp_name_count = headerCount(hh->HeaderList, "Mcp-Name", h.mcp_name);
	return h;
}

/* Whether the endpoint refused a bearer token the request presented as one it
   does not take (401 invalid_token). Not a request without a token, nor one
   with a session or with a token in the query, which the endpoint answers
   with 401 as well. */
bool refusedAsInvalidToken(const httpd::mcp::Head &h, const httpd::Response &refusal)
{
	if (refusal.code != httpd::StatusUnauthorized || h.authorization_count != 1 ||
	    httpd::bearerToken(h.authorization).empty())
		return false;
	for (size_t i = 0; i < refusal.headers.size(); ++i)
	{
		if (strcasecmp(refusal.headers[i].first.c_str(), "WWW-Authenticate") == 0 &&
		    refusal.headers[i].second.find("error=\"invalid_token\"") != std::string::npos)
			return true;
	}
	return false;
}

THandleStatus refuseMcp(CyhookHandler *hh, const httpd::Response &r)
{
	refuseAtBoundary(hh, r);
	return HANDLED_ERROR;
}

// Wiped and not merely emptied, so the bytes do not stay behind in the memory a string gave back.
void forgetSecret(std::string &secret)
{
	if (!secret.empty())
		OPENSSL_cleanse(&secret[0], secret.size());
	secret.clear();
}

/* The admission of /mcp, asked by the request reader once the head is read,
   its Host accepted and its body framed, and before a byte of the body. On the
   connection's thread, which without connection threads accepts every
   connection: everything here decides from memory and at once.

   Asked in this order, each refused with the body unread:
   1. the endpoint is wired (startStreams): otherwise 404 as for a path nobody
      has, so an endpoint that did not start says nothing else about itself;
   2. the home network rule (mcp/homenet.h): 403 not-permitted;
   3. the switches of the access (mcp/tokens.h, accessOn): 403 not-permitted;
   4. the lock on wrong tokens of this sender, read here and answered once
      the endpoint's admission (6) has decided;
   5. a body above the endpoint's limit (mcp::maxBodyBytes): 413
      body-too-large, whoever sends it, a sender held back as well;
   6. the endpoint's admission (mcp::admit), which holds the request to its
      Origin, to POST, to a valid token, to the rate of its client and to a
      JSON body, and answers in its own words. A sender held back (4) is let
      in by a token that counts and by nothing else: whatever else the
      endpoint refuses it is answered 429 too-many-attempts with Retry-After,
      so a client behind the same address as one presenting wrong tokens
      still gets in;
   7. a password the owner still owes (login_bridge::passwordOwed): 403
      password-change-required, as the router answers such a caller. Asked
      last, so only a caller whose token counts learns that the box still
      opens to a password it shipped with or set for itself.
   The refusals of 1 to 5 and of 7 are problem documents, as the endpoint's
   refusals of a credential are. A bearer token the endpoint refused as
   invalid counts against the sender, the address of the connection and never
   a header, and holds a sender held back for longer; one it took clears the
   sender's record, the password owed or not. What was decided stays on the
   handler for the send pass, which asks none of it again, and the head kept
   there no longer carries the bearer token. */
THandleStatus admitMcp(CyhookHandler *hh, const std::string &peer, bool over_limit)
{
	try
	{
		if (!httpd::mcp::installed(NULL))
			return refuseMcp(hh, notAdmitted());

		if (httpd::mcp::homeNetworkOf(peer, hh->HeaderList, httpd::config()) != httpd::mcp::HomeNetwork::Home)
			return refuseMcp(hh, httpd::mcp::homeNetworkRefusal());

		if (!httpd::mcp::accessOn())
			return refuseMcp(hh, httpd::problemResponse(httpd::StatusForbidden, coreapi::ErrorCode::NotPermitted,
			                                            "the access of AI clients is switched off at this box; its "
			                                            "owner switches it on with PUT /api/v1/ai/settings"));

		// held back or not, the request goes on to its token: one that counts lets it in
		unsigned retry_after = 0;
		const bool held = httpd::mcp::senderHeldBack(peer, &retry_after);

		if (over_limit)
		{
			char detail[96];
			std::snprintf(detail, sizeof(detail),
			              "the body is larger than this endpoint takes for one request, %lu bytes",
			              (unsigned long) httpd::mcp::maxBodyBytes());
			return refuseMcp(hh, httpd::problemResponse(httpd::StatusPayloadTooLarge,
			                                            coreapi::ErrorCode::BodyTooLarge, detail));
		}

		httpd::mcp::Head head = mcpHeadOf(hh);
		const httpd::mcp::Admission a = httpd::mcp::admit(head);
		const bool wrong = !a.admitted && refusedAsInvalidToken(head, a.refusal);
		/* admit() is the one reader of the bearer token, and it has decided: the head is
		   kept for the call without it, which lives as long as the call does */
		forgetSecret(head.authorization);
		if (!a.admitted)
		{
			if (wrong)
				httpd::mcp::noteWrongToken(peer);
			if (!held)
				return refuseMcp(hh, a.refusal);
			// the hold as a wrong token has just made it longer
			if (wrong)
				httpd::mcp::senderHeldBack(peer, &retry_after);
			return refuseMcp(hh, httpd::mcp::heldBackAnswer(retry_after));
		}
		httpd::mcp::noteRightToken(peer);

		if (login_bridge::passwordOwed())
			return refuseMcp(hh, httpd::problemResponse(httpd::StatusForbidden,
			                                            coreapi::ErrorCode::PasswordChangeRequired,
			                                            httpd::passwordChangeRequiredDetail()));

		std::unique_ptr<McpCall> kept(new McpCall);
		kept->head = head;
		kept->admission = a;
		hh->Admitted = kept.release();
		hh->AdmittedRelease = &releaseMcpCall;
		return HANDLED_CONTINUE;
	}
	catch (const std::exception &e)
	{
		log_level_printf(1, "mcp admission: %s\n", e.what());
	}
	catch (...)
	{
	}
	takeFixedFailure(hh);
	return (hh->status == HANDLED_ABORT) ? HANDLED_ABORT : HANDLED_ERROR;
}

// Whether the request is to /mcp: the predicate the reader asked the admission by.
bool forMcp(CyhookHandler *hh)
{
	size_t limit = 0;
	TApiAdmission admission = NULL;
	return CyhookHandler::apiTargetRules(hh->UrlData["url"], limit, admission) && admission == &admitMcp;
}

/* The answer to a request to /mcp, in the send pass: the call its admission
   let in, handed on to be carried, or a refusal. The admission is taken off the
   handler and not asked again, so a token is checked once per request; the
   home network rule is asked once more, of the request as the hooks have it.

   A request without an admission of this endpoint on the handler, which only a
   registration of the target without rules would let through, meets the
   endpoint's answer for a request it did not admit, 404 as for a path nobody
   has, and reaches no tool. */
httpd::Response mcpAnswer(CyhookHandler *hh)
{
	void *held = hh->Admitted;
	void (*release)(void *) = hh->AdmittedRelease;
	hh->Admitted = NULL;
	hh->AdmittedRelease = NULL;
	std::unique_ptr<McpCall> call;
	if (release == &releaseMcpCall)
		call.reset(static_cast<McpCall *>(held));
	else if (held != NULL && release != NULL)
		release(held);
	if (!call)
		return notAdmitted();

	if (httpd::mcp::homeNetworkOf(hh->UrlData["clientaddr"], hh->HeaderList, httpd::config()) !=
	    httpd::mcp::HomeNetwork::Home)
		return httpd::mcp::homeNetworkRefusal();

	call->body = hh->RawBody;
	httpd::Response r;
	r.code = httpd::StatusOk;
	r.content_type = "application/json";
	r.call = std::shared_ptr<McpCall>(std::move(call));
	return r;
}

/* A call on its job's thread (carry.h): the endpoint's answer, which takes as
   long as the tool does and no longer than the endpoint lets it
   (mcp/limits.h), and then, unless a stop came in between, that answer with
   its length. carried() sends nothing but a call here. */
void carryMcpCall(httpd::carry::Job &job)
{
	httpd::Response &carried = httpd::carry::answerOf(job);
	const McpCall *call = static_cast<const McpCall *>(carried.call.get());
	if (call == NULL)
		return;
	const httpd::Response out = httpd::mcp::answer(call->head, call->admission, call->body);
	if (httpd::carry::cancelled(job))
		return;
	carried.code = out.code;
	carried.content_type = out.content_type;
	carried.headers = out.headers;
	if (!httpd::carry::sendHead(job, (int64_t) out.body.size()))
		return;
	if (!out.body.empty())
		httpd::carry::sendBody(job, out.body.data(), out.body.size());
}

const httpd::carry::Carrier kMcpCallCarrier = { NULL, &carryMcpCall, NULL, NULL };

/* What a start of the server does for /mcp: the carrier of its calls, then
   the wiring, the box's tools and the verifier of the tokens of the home
   network, but only where the tool table is one the endpoint can answer from.
   A wiring is said on the standard error with how many tools it offers.
   Unwired, /mcp answers every request with 404. */
void startMcp()
{
	try
	{
		httpd::carry::setCarrier(httpd::carry::Call, &kMcpCallCarrier);
		const std::string &refused = httpd::mcp::boxToolsRefusal();
		if (!refused.empty())
		{
			std::fprintf(stderr, "httpd: /mcp stays shut, its tool table was refused: %s\n", refused.c_str());
			return;
		}
		const httpd::mcp::Wiring w = { &httpd::mcp::boxTools(), &httpd::mcp::verifyHomeToken };
		// once the program ends nothing is wired again, and nothing is said
		if (httpd::mcp::install(w))
			std::fprintf(stderr, "httpd: /mcp wired with %u tools\n",
			             (unsigned) httpd::mcp::boxTools().list().size());
	}
	catch (...)
	{
		std::fprintf(stderr, "httpd: /mcp did not start\n");
	}
}

} // namespace

bool nhttpd_bridge::admittedAuthorizationForTest(const CyhookHandler *hh, std::string *out)
{
	if (hh == NULL || hh->Admitted == NULL || hh->AdmittedRelease != &releaseMcpCall)
		return false;
	*out = static_cast<const McpCall *>(hh->Admitted)->head.authorization;
	return true;
}
#endif

THandleStatus CAuthorityGate::Hook_PrepareResponse(CyhookHandler *hh)
{
	try
	{
		if (httpd::hostHeaderAccepted(hh->HeaderList))
			return HANDLED_CONTINUE;
	}
	catch (...)
	{
		// refused below, like a name the box does not go by
	}
	return refuse(hh);
}

THandleStatus CAuthorityGate::refuse(CyhookHandler *hh)
{
	try
	{
		if (CyhookHandler::isApiTarget(hh->UrlData["url"]))
		{
			refuseAtBoundary(hh, httpd::problemResponse(httpd::StatusBadRequest,
			                                            coreapi::ErrorCode::NoAuthority,
			                                            httpd::unknownHostDetail()));
		}
		else
		{
			httpd::Response page;
			page.code = httpd::StatusBadRequest;
			page.content_type = "text/plain; charset=UTF-8";
			page.body = httpd::unknownHostPage(hh->UrlData["localaddr"], hh->UrlData["clientaddr"],
			                                   hh->WebserverConfigList["SSL"] == "true");
			refuseAtBoundary(hh, page);
		}
		return HANDLED_ERROR;
	}
	catch (const std::exception &e)
	{
		log_level_printf(1, "authority gate: %s\n", e.what());
	}
	catch (...)
	{
	}
	// a failure here lets nothing through
	takeFixedFailure(hh);
	return (hh->status == HANDLED_ABORT) ? HANDLED_ABORT : HANDLED_ERROR;
}

CApiBridge::CApiBridge()
{
}

CApiBridge::~CApiBridge()
{
}

bool CApiBridge::routesOk(std::string *why)
{
	try
	{
		return httpd::routesAreSane(why);
	}
	catch (...)
	{
		if (why)
			*why = "the route check threw";
		return false;
	}
}

void CApiBridge::startStreams()
{
	try
	{
		httpd::carry::endStop();
		httpd::events::start();
	}
	catch (...)
	{
		// the stream service stays down and refuses streams; the rest of
		// the layer serves as before
		std::fprintf(stderr, "httpd: the event stream did not start\n");
	}
#ifdef ENABLE_MCP
	// on its own: an endpoint that does not start takes nothing else with it
	startMcp();
#endif
}

void CApiBridge::stopStreams()
{
	try
	{
#ifdef ENABLE_MCP
		/* Before everything else: /mcp admits nothing more and starts no tool
		   while the rest stops. A call still running when the wait below is
		   over ends on its own, as one its client gave up on does. */
		httpd::mcp::uninstall();
		httpd::mcp::closeCalls(true);
#endif
		// first, so nothing new is admitted while the rest stops, and every
		// carried answer starts ending while the event streams are waited for
		httpd::carry::beginStop();
		try
		{
			httpd::events::stop();
		}
		catch (...)
		{
			std::fprintf(stderr, "httpd: the event stream did not stop cleanly\n");
		}
		// bounded, unlike the wait above: a carried answer holds no hook
		httpd::carry::waitIdle(httpd::carry::stopBoundMs());
	}
	catch (...)
	{
		std::fprintf(stderr, "httpd: the carried answers did not stop cleanly\n");
	}
}

void CApiBridge::registerPrefixes()
{
	CyhookHandler::registerApiPrefix(kPrefixApi);
	CyhookHandler::registerApiTarget(kPrefixDoc);
#ifdef ENABLE_MCP
	// asked before its body and held to the endpoint's own limit
	CyhookHandler::registerApiTarget(kMcpTarget, httpd::mcp::maxBodyBytes(), &admitMcp);
	// a picture tool hands out no file that a file answer holds back
	httpd::mcp::setFileHeldBack(&nhttpd_bridge::heldBack);
#endif
	// a caller signed in with a shipped or a first password sets its own before anything else
	httpd::setPasswordOwed(&login_bridge::passwordOwed);
}

bool CApiBridge::claims(const CyhookHandler *hh)
{
	// The one predicate the request reader used, on the one string it used
	// (the decoded url): what the core read as an API request is what this
	// hook answers, and nothing else reaches the legacy hooks.
	CStringList::const_iterator it = hh->UrlData.find("url");
	if (it == hh->UrlData.end())
		return false;
	return CyhookHandler::isApiTarget(it->second);
}

THandleStatus CApiBridge::Hook_PrepareResponse(CyhookHandler *hh)
{
	return claims(hh) ? HANDLED_READY : HANDLED_NONE;
}

THandleStatus CApiBridge::Hook_SendResponse(CyhookHandler *hh)
{
	if (!claims(hh))
		return HANDLED_NONE;

	try
	{
		// The target as written: the router decodes segment by segment and
		// an encoded slash must not become one before it looks.
		const std::string target = hh->UrlData["target"];
		const size_t q = target.find('?');
		const std::string path = target.substr(0, q);
		const std::string query = (q == std::string::npos) ? "" : target.substr(q + 1);
		const httpd::Method m = methodOf(hh->Method);

#ifdef ENABLE_MCP
		/* /mcp by its own branch, ahead of the route and the gate: it is no
		   route of the router, and what lets a request in there was decided
		   before its body was read. */
		if (forMcp(hh))
		{
			answerWith(hh, mcpAnswer(hh));
			return hh->status;
		}
#endif

		if (hh->RawBodyTooLarge)
		{
			takeProblem(hh, 413, coreapi::ErrorCode::BodyTooLarge,
			            httpd::tooLargeDetail());
			noteSent(hh, m, path);
			return hh->status;
		}

		/* The route first, then the caller, in upstream serve()'s order
		   (server.cpp): the route declares which credentials count, so the
		   request cannot be judged before it is known what it would reach.
		   nhttpd hands the request over whole, so the gate is asked once
		   where upstream's two-phase daemon asks it twice; the router asks
		   the level half again at dispatch, through the same sentence, so
		   the two refusals cannot be told apart. */
		httpd::AuthLevel need = httpd::AuthLevel::Public;
		bool query_token_ok = false;
		bool starts_on_get = false;
		const bool routed = httpd::routeLevelFor(m, path, &need, &query_token_ok, &starts_on_get);

		const httpd::Credentials cred = credentialsOf(hh, query);
		std::string scope;
		// the session that let the request in, which the handler holds it to
		std::string admitting;
		const httpd::AuthLevel have = httpd::granted(cred, query_token_ok, &scope, &admitting);

		if (routed)
		{
			httpd::Response refusal;
			if (!httpd::allowed(need, have, m, cred, &refusal))
			{
				httpd::addApiHeaders(refusal);
				answerWith(hh, refusal);
				noteSent(hh, m, path);
				return hh->status;
			}
			/* A GET that starts something, before the route runs and so before
			   anything is carried: a cookie alone is what a page of another site
			   makes a browser send. */
			if (starts_on_get && !httpd::mayStartWithGet(cred, provenanceOf(hh), path))
			{
				refusal = httpd::problemResponse(httpd::StatusForbidden, coreapi::ErrorCode::NotPermitted,
				                                 httpd::startRefusedDetail());
				httpd::addApiHeaders(refusal);
				answerWith(hh, refusal);
				noteSent(hh, m, path);
				return hh->status;
			}
		}

		httpd::Response r = httpd::dispatch(m, path, query, hh->RawBody,
		                                    cred.peer, have,
		                                    httpd::clientAddress(cred), cred.cookie_token,
		                                    header_value(hh->HeaderList, "Host"), scope,
		                                    hh->UrlData["localaddr"], &admitting);

		if ((m == httpd::Get || m == httpd::Head) && httpd::openapi::isDocument(r))
			r = httpd::openapi::withEncoding(r, header_value(hh->HeaderList, "Accept-Encoding"));

		answerWith(hh, r);
		// the router noted what the route said; this is what the door made of it
		if ((int) hh->httpStatus != r.code)
			noteSent(hh, m, path);
	}
	catch (const std::exception &e)
	{
		log_level_printf(1, "api bridge: %s\n", e.what());
		takeFixedFailure(hh);
	}
	catch (...)
	{
		takeFixedFailure(hh);
	}
	return hh->status;
}

namespace
{

/* The stream pass of a carried answer: the answer comes off the handler
   and goes to its job, which runs on a thread of its own on a copy of this
   socket, so this connection thread - the accept thread itself without
   connection threads - is free again at once. A refusal comes back while
   nothing has been written and becomes an ordinary answer out of the
   handler. A pass with no answer parked on the handler is refused the
   same way, by carry::start(). */
THandleStatus carryAnswer(CyhookHandler *hh, CySocket *sock)
{
	const httpd::Method m = methodOf(hh->Method);
	try
	{
		// Read while the handler still owns the answer: a throw here leaves
		// it to the handler's own release.
		const std::string target = hh->UrlData["target"];
		const std::string path = target.substr(0, target.find('?'));

		// Taken exactly once. From here start() owns it on every path,
		// a throw out of it included.
		void *held = hh->Carried;
		hh->Carried = NULL;
		hh->CarriedRelease = NULL;

		httpd::Response refusal;
		if (httpd::carry::start(held, (int) sock->get_socket(), m, path, refusal)
				== httpd::carry::Carrying)
			return HANDLED_STREAM;

		httpd::addApiHeaders(refusal);
		hh->api_mode = true;
		hh->httpStatus = (HttpResponseType) refusal.code;
		hh->ResponseMimeType = refusal.content_type;
		hh->ResponseHeaders = refusal.headers;
		hh->yresult = refusal.body;
		hh->LengthUnknown = false;
		hh->status = HANDLED_READY;
		noteSent(hh, m, path);
		return HANDLED_READY;
	}
	catch (const std::exception &e)
	{
		log_level_printf(1, "api bridge: %s\n", e.what());
	}
	catch (...)
	{
	}
	// nothing was written: the fixed document still fits, where it can be had
	takeFixedFailure(hh);
	return (hh->status == HANDLED_READY) ? HANDLED_READY : HANDLED_STREAM;
}

} // namespace

THandleStatus CApiBridge::Hook_SendStream(CyhookHandler *hh, CySocket *sock)
{
	if (!claims(hh))
		return HANDLED_NONE;
	try
	{
		// every answer this hook streams is a carried one, the event stream included
		return carryAnswer(hh, sock);
	}
	catch (...)
	{
	}
	/* The barrier every entry from nhttpd has; carryAnswer catches what it
	   throws itself. Whether a byte made it out cannot be known here, so the
	   connection is treated as spent rather than answered twice. */
	return HANDLED_STREAM;
}

void CApiBridge::answerWith(CyhookHandler *hh, const httpd::Response &r)
{
	/* The reload path rides on the handler for the transport: the restart
	   happens after the answer's bytes are gone (yresponse.cpp), never in
	   the handler's own frame. */
	hh->ReloadAfter = r.reload_after;

	HeldDescriptor held(r.fd);
	const int fd = held.fd;

	httpd::carry::Kind kind = httpd::carry::Fetch;
	if (httpd::carry::carried(r, &kind))
	{
		/* A program's output, a relayed address or the event stream: an
		   answer that runs as long as somebody listens, carried on a thread
		   of its own whatever the threading setting says (carry.h). A HEAD
		   reports what the GET would meet - a missing carrier, a server that
		   is stopping, seats that are taken, the carrier's own check - and
		   starts nothing. The event stream's HEAD is the stream's head and
		   nothing more: whether a GET finds a place is for the events module
		   to say when it opens one. The head it answers with states no
		   length: the GET's states none unless its carrier learns one on
		   the way. */
		if (hh->Method == M_HEAD)
		{
			httpd::Response refusal;
			if (kind != httpd::carry::Events && !httpd::carry::admissible(r, refusal))
			{
				httpd::addApiHeaders(refusal);
				hh->api_mode = true;
				hh->httpStatus = (HttpResponseType) refusal.code;
				hh->ResponseMimeType = refusal.content_type;
				hh->ResponseHeaders = refusal.headers;
				hh->yresult = refusal.body;
				hh->status = HANDLED_READY;
				return;
			}
			hh->api_mode = true;
			hh->httpStatus = (HttpResponseType) r.code;
			hh->ResponseMimeType = r.content_type;
			hh->ResponseHeaders = r.headers;
			hh->yresult.clear();
			hh->LengthUnknown = true;
			hh->status = HANDLED_READY;
			return;
		}
		if (!httpd::carry::hasCarrier(kind))
		{
			takeProblem(hh, 501, coreapi::ErrorCode::NoSuchMethod,
			            "this server does not carry an answer of this kind");
			return;
		}
		/* Parked on the handler for the stream pass, which hands it to its
		   job; the handler releases it if the exchange ends first. */
		hh->api_mode = true;
		hh->httpStatus = (HttpResponseType) r.code;
		hh->ResponseMimeType = r.content_type;
		hh->ResponseHeaders = r.headers;
		hh->yresult.clear();
		hh->dropCarried();
		hh->Carried = httpd::carry::hold(r);
		hh->CarriedRelease = &httpd::carry::release;
		hh->status = HANDLED_STREAM;
		return;
	}

	hh->api_mode = true;
	hh->httpStatus = (HttpResponseType) r.code;
	hh->ResponseMimeType = r.content_type;
	hh->ResponseHeaders = r.headers;
	hh->yresult.clear();

	if (fd >= 0)
	{
		/* None of the files that hold who may reach the box goes out as a
		   file answer, whichever route opened it and by whatever name: asked
		   of the descriptor, by inode (yprotect). Nor does a file without a
		   name, unless the answer says it may go out without one
		   (Response::fd_own_unnamed), nor one in /proc, /sys or /dev, said
		   or not. held closes it. */
		if (nhttpd_bridge::heldBack(fd, r.fd_own_unnamed))
		{
			takeProblem(hh, 404, coreapi::ErrorCode::NoSuchName, httpd::heldBackDetail());
			return;
		}
		/* The file is not read here: the descriptor, the first byte and the
		   count go to the transport (HANDLED_SENDFD), which writes the header
		   with the stretch's length and sends the bytes out of the file. One
		   stretch where the caller asked for one, and here rather than at a
		   handler, for the same reason compatible forks hold it at the door of
		   their server: a route that worked the arithmetic out itself would be
		   the one a caller cannot resume a download from. */
		const nhttpd_bridge::FdPlan plan = nhttpd_bridge::planFdAnswer(
				r.code, r.length, header_value(hh->HeaderList, "Range"));
		/* Said on every file answer: a media player that is never told
		   offers no seeking, even though a range it asked for would be
		   answered. */
		const std::pair<std::string, std::string> ranges("Accept-Ranges", "bytes");
		if (plan.code == 416)
		{
			// the problem document is the body; held closes the file
			takeProblem(hh, 416, coreapi::ErrorCode::RangeOutsideFile,
			            httpd::rangeRefusedDetail());
			hh->ResponseHeaders.push_back(std::make_pair(
					std::string("Content-Range"), plan.content_range));
			hh->ResponseHeaders.push_back(ranges);
			return;
		}
		hh->ResponseHeaders.push_back(ranges);
		if (!plan.content_range.empty())
			hh->ResponseHeaders.push_back(std::make_pair(
					std::string("Content-Range"), plan.content_range));
		hh->httpStatus = (HttpResponseType) plan.code;
		hh->SendFd = held.take();
		hh->SendFdOffset = (off_t) plan.offset;
		hh->SendFdLength = (off_t) plan.length;
		hh->status = HANDLED_SENDFD;
		return;
	}

	hh->yresult = r.body;
	hh->status = HANDLED_READY;
}
