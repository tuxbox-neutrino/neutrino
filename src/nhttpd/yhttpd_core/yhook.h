//=============================================================================
// YHTTPD
// Hook and HookHandler
//-----------------------------------------------------------------------------
// Extentions for the Webserver can be implemented with Hooks.
// A "Hook"-Class must be inherited from Cyhook and can override the virtual
// functions from Cyhook.
// There are three types of Hooks.
// 1) Server based Hooks (exactly one Instance of Cyhttpd)
// 2) Webserver based Hooks (for each Instance of CWebserver, actually one; not now)
// 3) Connection based Hooks (for each Instance of CWebserverConnection)
//-----------------------------------------------------------------------------
// The CyhookHandler-Class itselfs calls the "attached" hooks.
// Hook-Classes must be attached/de-attached in Cyhttpd-Class attach()/detach().
// Hook-Class instances should be initialized in yhttpd.cpp.
//-----------------------------------------------------------------------------
// "Hook_SendResponse"
//-----------------------------------------------------------------------------
// "Hook_SendResponse": this is the most important Hook.
// The CyhookHandler implements an abstraction for Request and Response data.
// Every Hook which has implemented Hook_SendResponse could be called in order
// of the "attach" to HookHandler. The control flow, which Hook will be called
// depends on the return value "THandleStatus" from the hook called before.
// For example HANDLED_NONE indicates that the Hook has not handled by the call.
// For example HANDLED_READY indicates that the call is handled and HookHandler
// should finish the Hook-Loop. HANDLED_NOT_IMPLEMENTED indicated that the Hook
// should handle the call, but has not any function to do that.
// Several Hooks can work together (HANDLED_CONTINUE or HANDLED_REWRITE); so the
// next called Hook can work with the output (in yresult) from the before called
// Hook or controls the workflow of following Hooks.
// For example the CmAuth-Hook validates HTTP-Authentication and returns
// HANDLED_CONTINUE if the authentication fits.
// Each Hook_SendResponse is encapsulated from the webserver and should not work
// on Socket-Connections. The Response is written to yresult. There are many
// helper-function for Output and Status-Handling.
// The Input is encapsulated too: ParamList, HeaderList, UrlData, ...
// Look at Response.SendResponse()
//-----------------------------------------------------------------------------
// Other Hooks
//-----------------------------------------------------------------------------
// - Hook_ReadConfig: Every Hook can read OWN Variables from the yhttpd-Configfile
// - Hook_EndConnection: After Response is sent and before Connection Instance
//   is deleted
//=============================================================================
#ifndef __yhttpd_yhook_h__
#define __yhttpd_yhook_h__
#include <unistd.h>
// C++
#include <string>
#include <vector>
#include <utility>
#include <list>
// yhttpd
#include <yconfig.h>
#include "ytypes_globals.h"
#include "ylogging.h"

class CySocket; //forward: the stream pass hands the socket to the hook
// tuxbox
#include <configfile.h>

//-----------------------------------------------------------------------------
// forward declarations
//-----------------------------------------------------------------------------
class CyhookHandler;
class Cyhook;

//-----------------------------------------------------------------------------
// Type definitions for Hooks
//-----------------------------------------------------------------------------
typedef enum
{
	HANDLED_NONE	= 0,	// Init
	HANDLED_READY,			// Handled
	HANDLED_ABORT,			// Abort Connection Fatal
	HANDLED_ERROR,			// Have Error like missing Parameter
	HANDLED_NOT_IMPLEMENTED,// URL should be handled but not implemented
	HANDLED_REDIRECTION,	// Set new URL and send HTTPD Object Moved
	HANDLED_SENDFILE,		// Set new URL and Send File
	HANDLED_REWRITE,		// Set new URL and call Hooks again
	HANDLED_CONTINUE,		// handled but go on
	HANDLED_SENDFD,			// Send the hook's descriptor (api_mode)
	HANDLED_STREAM,			// The hook streams on the socket itself (api_mode)

} THandleStatus;
typedef std::list<Cyhook *> THookList;

//-----------------------------------------------------------------------------
// The admission of an exact API target, asked before a byte of its body
//-----------------------------------------------------------------------------
/* What an exact API target registered with rules of its own
   (CyhookHandler::registerApiTarget with a limit and an admission) has asked
   of every request to it, once the request's head is read and checked and
   before a byte of its body is read. No other target is asked anything of
   the kind, and the request reader treats it as before.

   For such a target the request reader (CWebserverRequest::HandleApiRequest)
   1. refuses a request whose Host names another box, with the answer of the
      request boundary (CAuthorityGate::refuse), and one whose body it will
      not frame (two lengths, a length that is no number, any
      Transfer-Encoding, a body on a method that takes none), with 400;
   2. asks the admission, where the target has one, with hh filled as
      session_init fills it (ParamList, UrlData, HeaderList, Method and the
      configuration), peer the address of the connection's far end as the
      server noted it when it took the connection (UrlData["clientaddr"],
      never a header), and over_limit whether the length the request
      declares for its body is above the target's limit;
   3. refuses a body above the limit with 413 where the admission did not
      refuse the request first;
   4. reads the body, never more than the limit, after a 100 Continue where
      the caller asked for one, and hands the request to the hooks.
   Every refusal of 1 to 3 is sent while the body is still unread on the
   socket, without a 100 Continue before it, and the connection then closes
   by lingering (linger_on_close): what the caller still sends is dropped,
   for at most 2 seconds, so the answer is not lost to the reset a close
   with unread bytes provokes.

   The admission answers with
   - HANDLED_CONTINUE: the request goes on. It wrote nothing of an answer
     into hh then; what it wants a hook to have of its decision it leaves in
     the slot, CyhookHandler::Admitted, and nowhere else.
   - HANDLED_ERROR: refused, and hh holds the finished answer, as a hook
     leaves one (httpStatus, ResponseMimeType, ResponseHeaders, yresult,
     api_mode), which the reader sends as it is, its head alone to a HEAD.
   - anything else: refused, with nothing to send; the connection closes.
   A target that refuses a body above its limit in words of its own does so
   in its admission, at the point of its own checks where that refusal
   belongs; the reader's own 413 is nhttpd's plain error page.

   It runs on the connection's thread, which without connection threads
   (webserver.threading=false) is the one thread that accepts every
   connection: the whole server waits for it. It decides from what it is
   handed and from state it can read at once, it never touches the socket,
   and it lets no exception out, as the reader is built without them. */
typedef THandleStatus (*TApiAdmission)(CyhookHandler *hh, const std::string &peer, bool over_limit);

//-----------------------------------------------------------------------------
// Output Tyoe.
//-----------------------------------------------------------------------------
typedef enum
{
	plain	= 0,
	html,
	xml,
	json
} TOutType;

//-----------------------------------------------------------------------------
// An abstract Hook-Class. Custom Hook must be inherited.
//-----------------------------------------------------------------------------
class Cyhook
{
protected:
public:
	Cyhook(){};
	virtual ~Cyhook(){};
	// Informations & Control
	virtual std::string 	getHookVersion(void) {return std::string("0.0.0");}
	virtual std::string 	getHookName(void) {return std::string("Abstract Hook Class");}
	// CWebserverConnection based hooks
	virtual THandleStatus 	Hook_PrepareResponse(CyhookHandler *){return HANDLED_NONE;};
	virtual THandleStatus 	Hook_SendResponse(CyhookHandler *){return HANDLED_NONE;};
	// The stream pass: called only after a send hook answered HANDLED_STREAM.
	// The hook owns the exchange from here - it writes the header and every
	// frame on the socket itself, and only two returns exist: HANDLED_READY
	// when it refused before writing a byte (the normal writer then answers
	// out of the handler), HANDLED_STREAM when the stream ran and the
	// connection is spent.
	virtual THandleStatus	Hook_SendStream(CyhookHandler *, CySocket *){return HANDLED_NONE;};
	virtual THandleStatus	Hook_EndConnection(CyhookHandler *){return HANDLED_NONE;}
	// Cyhttpd based hooks
	virtual THandleStatus 	Hook_ReadConfig(CConfigFile *, CStringList &){return HANDLED_NONE;};
};

//-----------------------------------------------------------------------------
// Hook Handling and Input & Output abstraction
//-----------------------------------------------------------------------------
class CyhookHandler
{
protected:
	static THookList HookList;
	static std::vector<std::string> ApiPrefixes;
	// an exact target, and what it asks of a request before its body
	struct TApiTarget
	{
		std::string	path;
		bool		ruled;		// registered with a limit of its own
		size_t		body_limit;
		TApiAdmission	admission;	// NULL for none
	};
	static std::vector<TApiTarget> ApiTargets;
	static void putApiTarget(const TApiTarget &target);
public:
	CyhookHandler();
	~CyhookHandler();

	// Output
	std::string 	yresult;		// content for response output
	THandleStatus 	status; 		// status of Hook handling
	HttpResponseType httpStatus;		// http-status code for response
	std::string 	ResponseMimeType;	// mime-type for response
	std::string 	NewURL;			// new URL for Redirection
	off_t		ContentLength;		// Length of Response Body
	off_t		RangeStart;		// Start of range, used for sendfile only
	off_t		RangeEnd;		// End of range, used for sendfile only
	// A file the answer is (HANDLED_SENDFD): the transport writes the header
	// with SendFdLength as the length, sends that many bytes from SendFdOffset
	// out of SendFd unless the method is HEAD, and closes the descriptor.
	// Owned here from the moment a hook writes it; session_init closes a
	// leftover one, so an aborted exchange leaks nothing.
	int		SendFd;			// answer body from this descriptor, -1 = none
	off_t		SendFdOffset;		// first byte to send
	off_t		SendFdLength;		// how many bytes to send
	// A file mod_auth opened and checked because the request may go out
	// without a login (ystatic::openPublic); mod_sendfile answers from it
	// instead of looking the name up again. -1 = none.
	int		PublicFd;
	// A HANDLED_SENDFILE answer from a file a hook already opened
	// (SendOpenedFile): the transport sends from this descriptor and never
	// opens NewURL again. -1 = open NewURL as before. Both descriptors are
	// owned here; session_init and the destructor close what is left.
	int		SendFileFd;
	// The answer a GET would carry has no length, a stream that runs until
	// the connection closes: the header of a HEAD for it states none either.
	bool		LengthUnknown;
	// The configuration this server is to be put on once the answer's bytes
	// have gone out, and empty for every answer that asks for nothing of the
	// kind. A path and not a flag, for the reason the API layer's own
	// Response carries it that way (httpd/endpoint.h): what is to be read is
	// the file the server was told to read. The transport acts on it after
	// SendResponse, never a hook.
	std::string	ReloadAfter;
	// An answer a hook carries on a connection of its own: an object of the
	// hook's, parked here with HANDLED_STREAM and taken back by the same
	// hook in its stream pass, which sets both members to NULL as it takes
	// it. Until then the handler owns it: session_init and the destructor
	// hand it to CarriedRelease, so an exchange that ends before the stream
	// pass releases it exactly once. Opaque here. NULL = none.
	void		*Carried;
	void		(*CarriedRelease)(void *);
	// What the admission of an exact API target (TApiAdmission) leaves for
	// the hooks of a request it let in: an object of the target's, opaque
	// here, NULL = none. Only the admission writes it. From then on the
	// handler owns it and hands it to AdmittedRelease exactly once, at
	// whichever end the request comes to: a refusal in the reader once the
	// admission was asked (its own, a body above the limit, a body that did
	// not arrive), the end of the connection
	// (CWebserverConnection::EndConnection, behind the end-of-connection
	// hooks, whether the answer went out, failed or never began), or the
	// handler's destructor. session_init leaves it alone, because
	// the reader fills it before the answer's session_init runs. A hook
	// that takes it sets both members to NULL and owns it from then on,
	// wherever it hands it, a thread of its own included. Written, read and
	// released on the connection's thread.
	void		*Admitted;
	void		(*AdmittedRelease)(void *);
	// The length the header of a HANDLED_STREAM answer states, -1 for none:
	// such an answer runs until the connection closes unless its hook knows
	// how many bytes it is.
	off_t		StreamLength;
	time_t 		LastModified;		// Last Modified Time of Item to send / -1 dynamic content
	std::string	Sendfile;		// Path & Name (local os style) of file to send
	bool		keep_alive;
	// API answer mode. Set by a hook that answers a registered API prefix:
	// BuildHeader then writes the hook's own ResponseHeaders and the true
	// body length and skips every legacy heuristic (file-extension gzip,
	// the no-cache default, the redirect page). Off, the header is what it
	// always was, byte for byte, but for the two lines Sandboxed adds.
	bool		api_mode;
	// Set for an answer that carries a channel's picture file: BuildHeader
	// then states the policy of coreapi/base/picturepolicy.h and that the
	// type is the one named, so a browser that opens the file as a page of
	// its own runs no script in it. It stays set while the answer lasts,
	// the header of one answer being built more than once. Without effect
	// in api_mode, where the hook states its own lines.
	bool		Sandboxed;
	std::vector<std::pair<std::string, std::string> > ResponseHeaders;
	bool		cached;			// cached by mod_cache
	bool		nonPair;

	// Input
	CStringList 	ParamList;		// local copy of ParamList (Request)
	CStringList 	UrlData;		// local copy of UrlData (Request)
	CStringList 	HeaderList;		// local copy of HeaderList (Request)
	CStringList 	WebserverConfigList;	// Reference (writable) to ConfigList
	CStringList 	HookVarList;		// Variables in Hook-Handling passing to other Hooks
	THttp_Method 	Method;			// HTTP Method (requested)
	// Raw request body of an API target (see registerApiPrefix); empty for
	// everything else. RawBodyTooLarge says the body was refused unread.
	std::string	RawBody;
	bool		RawBodyTooLarge;

	// The API namespace. Targets under a registered prefix get the methods
	// beyond GET/POST/HEAD, a bounded raw body and api_mode answers; every
	// other target takes the unchanged legacy path. A prefix matches the
	// target exactly or as a directory (prefix followed by '/'); the query
	// is not part of the match.
	static void	registerApiPrefix(const std::string &prefix);
	static void	registerApiTarget(const std::string &target);
	// An exact target with rules of its own (TApiAdmission): at most
	// body_limit bytes of body, and never more than the API's own limit of
	// 1 MiB, and an admission, NULL for none. A target registered again keeps
	// its one entry and takes the rules of the latest registration, which
	// for the plain form above are none. Prefixes and targets are registered
	// before the server takes a connection (Cyhttpd::hooks_attach) and read
	// by every connection thread from then on.
	static void	registerApiTarget(const std::string &target, size_t body_limit, TApiAdmission admission);
	static void	clearApiPrefixes();
	static bool	isApiTarget(const std::string &raw_target);
	// Whether the decoded url, the query not part of it, is an exact target
	// registered with rules of its own; its limit and admission then.
	static bool	apiTargetRules(const std::string &raw_target, size_t &body_limit, TApiAdmission &admission);

	// hook slot handler
	static void 	attach(Cyhook *yh)	// attach a Hook-Class to HookHandler
		{HookList.push_back(yh);};
	static void 	detach(Cyhook *yh)	// detach a Hook-Class to HookHandler
		{HookList.remove(yh);};

	// session handling
	void 		session_init(CStringList _ParamList, CStringList _UrlData, CStringList _HeaderList,
					CStringList& _ConfigList, THttp_Method _Method, bool _keep_alive);

	// Cyhttpd based hooks
	static THandleStatus	Hooks_ReadConfig(CConfigFile *Config, CStringList &ConfigList);
	// CWebserverConnection based hooks
	THandleStatus 		Hooks_PrepareResponse();// Hook for Response.SendResonse Dispatching
	THandleStatus 		Hooks_SendResponse();	// Hook for Response.SendResonse Dispatching
	THandleStatus		Hooks_SendStream(CySocket *sock); // Stream pass, after HANDLED_STREAM
	THandleStatus 		Hooks_EndConnection();

	// status handling
	void SetHeader(HttpResponseType _httpStatus, std::string _ResponseMimeType)
		{httpStatus = _httpStatus; ResponseMimeType = _ResponseMimeType;}
	void SetHeader(HttpResponseType _httpStatus, std::string _ResponseMimeType, THandleStatus _status)
		{httpStatus = _httpStatus; ResponseMimeType = _ResponseMimeType; status = _status;}
	void SetError(HttpResponseType responseType)
		{SetHeader(responseType, "text/html");}
	void SetError(HttpResponseType responseType, THandleStatus _status)
		{SetError(responseType); status = _status;}
	// others
	off_t GetContentLength()
		{return (status==HANDLED_SENDFILE)?ContentLength : (off_t)yresult.length();}
	// output methods
	std::string BuildHeader(bool cache = false);
	std::string BuildApiHeader();
	void addResult(const std::string& result) 	{yresult += result;}
	void addResult(const std::string& result, THandleStatus _status)
						{yresult += result; status = _status;}
	void printf(const char *fmt, ...);
	void Write(const std::string& text)			{addResult(text);}
	void WriteLn(const std::string& text)		{addResult(text+"\r\n");}
	void Write(char const *text)				{Write(std::string(text));}
	void WriteLn(char const *text)				{WriteLn(std::string(text));}
	void SendHTMLHeader(const std::string& Titel);
	void SendHTMLFooter(void);
	void SendOk(void);
	void SendError(std::string error = "");
	void SendResult(std::string _content);
	void SendFile(const std::string& url)		{dropSendFileFd(); NewURL = url; status = HANDLED_SENDFILE;}
	// Answers with a file this hook opened: fd is sent, url only names it.
	void SendOpenedFile(int fd, const std::string& url)	{dropSendFileFd(); SendFileFd = fd; NewURL = url; status = HANDLED_SENDFILE;}
	// The same for a channel's picture file: it goes out under Sandboxed.
	void SendOpenedPicture(int fd, const std::string& url)	{Sandboxed = true; SendOpenedFile(fd, url);}
	void dropSendFileFd()				{if (SendFileFd >= 0) close(SendFileFd); SendFileFd = -1;}
	void dropPublicFd()				{if (PublicFd >= 0) close(PublicFd); PublicFd = -1;}
	// Releases a carried answer the stream pass did not take.
	void dropCarried();
	// Releases what an admission left that no hook took (Admitted).
	void dropAdmitted();
	void SendRedirect(const std::string& url)	{httpStatus=HTTP_MOVED_TEMPORARILY; NewURL = url; status = HANDLED_REDIRECTION;}
	void SendRewrite(const std::string& url)	{NewURL = url; status = HANDLED_REWRITE;}

	bool ParamList_exist(std::string keyword);

	int _outIndent;
	TOutType outType;			// Outputtpe = plain (default)|xml|json
	bool outTypeForced;			// outType preset by dispatcher (api v4), getOutType() keeps it
	TOutType outStart(bool single = false);
	TOutType getOutType();
	std::string outIndent();
	std::string outSingle(std::string _content);
	std::string outPair(std::string _key, std::string _content, bool _next);
	std::string outArray(std::string _key, std::string _content, bool _next = false);
	std::string outArrayItem(std::string _key, std::string _content, bool _next);
	std::string outObject(std::string _key,std::string  _content, bool _next = false);
	std::string outValue(std::string _content, bool _xml_cdata = true);
	std::string outNext();
};

#endif /*__yhttpd_yhook_h__*/
