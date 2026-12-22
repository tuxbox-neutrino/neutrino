//=============================================================================
// YHTTPD
// Webserver Class : Until now: exact one instance
//=============================================================================
// c++
#include <cerrno>
#include <csignal>
#include <string>

// system
#include <stdio.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#include <fcntl.h>
// tuxbox
#include <configfile.h>
#include <connection/acceptretry.h>

// yhttpd
#include <yhttpd.h>
#include <httpd/server_control.h>
#include "ywebserver.h"
#include "ylogging.h"
#include "helper.h"
#include "yconnection.h"
#include "yrequest.h"
#include <system/set_threadname.h>

//=============================================================================
// Initialization of static variables
//=============================================================================
bool CWebserver::is_threading = true;
pthread_mutex_t CWebserver::mutex = PTHREAD_MUTEX_INITIALIZER;
;

//=============================================================================
// Constructor & Destructor & Initialization
//=============================================================================
CWebserver::CWebserver() {
	terminate = false;
	for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
		Connection_Thread_List[i] = (pthread_t) NULL;
		Connection_Socket_List[i] = NULL;
		SocketList[i] = NULL;
	}
	FD_ZERO(&master); // initialize FD_SETs
	FD_ZERO(&read_fds);
	fdmax = 0;
	open_connections = 0;
#ifdef Y_CONFIG_FEATURE_THREADING
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
#endif
	port = HTTPD_STANDARD_PORT;

}
//-----------------------------------------------------------------------------
CWebserver::~CWebserver() {
	listenSocket.close();
}
//=============================================================================
// Start Webserver. Main-Loop.
//-----------------------------------------------------------------------------
// Wait for Connection and schedule ist to handle_connection()
// HTTP/1.1 should can handle "keep-alive" connections to reduce socket
// creation and handling. This is handled using FD_SET and select Socket
// mechanism.
// select wait for socket-activity. Cases:
//	1) get a new connection
//	2) re-use a socket
//	3) timeout: close unused sockets
//-----------------------------------------------------------------------------
//	from RFC 2616:
//	8 Connections
//	8.1 Persistent Connections
//	8.1.1 Purpose
//
//	   Prior to persistent connections, a separate TCP connection was
//	   established to fetch each URL, increasing the load on HTTP servers
//	   and causing congestion on the Internet. The use of inline images and
//	   other associated data often require a client to make multiple
//	   requests of the same server in a short amount of time. Analysis of
//	   these performance problems and results from a prototype
//	   implementation are available [26] [30]. Implementation experience and
//	   measurements of actual HTTP/1.1 (RFC 2068) implementations show good
//	   results [39]. Alternatives have also been explored, for example,
//	   T/TCP [27].
//
//	   Persistent HTTP connections have a number of advantages:
//
//	      - By opening and closing fewer TCP connections, CPU time is saved
//	        in routers and hosts (clients, servers, proxies, gateways,
//	        tunnels, or caches), and memory used for TCP protocol control
//	        blocks can be saved in hosts.
//
//	      - HTTP requests and responses can be pipelined on a connection.
//	        Pipelining allows a client to make multiple requests without
//	        waiting for each response, allowing a single TCP connection to
//	        be used much more efficiently, with much lower elapsed time.
//
//	      - Network congestion is reduced by reducing the number of packets
//	        caused by TCP opens, and by allowing TCP sufficient time to
//	        determine the congestion state of the network.
//
//	      - Latency on subsequent requests is reduced since there is no time
//	        spent in TCP's connection opening handshake.
//
//	      - HTTP can evolve more gracefully, since errors can be reported
//	        without the penalty of closing the TCP connection. Clients using
//	        future versions of HTTP might optimistically try a new feature,
//	        but if communicating with an older server, retry with old
//	        semantics after an error is reported.
//
//	   HTTP implementations SHOULD implement persistent connections.
//=============================================================================
#define MAX_TIMEOUTS_TO_CLOSE 10
#define MAX_TIMEOUTS_TO_TEST 100
bool CWebserver::run(void) {
	set_threadname("ywebsrv::run");
	if (!listenSocket.listen(port, HTTPD_MAX_CONNECTIONS, bindAddress)) {
		if (port != HTTPD_STANDARD_PORT) {
			// WebsiteMain.port in nhttpd.conf is changed by user
			fprintf(stderr, "[yhttpd] Socket cannot bind and listen on port %d. Abort.\n", port);
			return false;
		}
		fprintf(stderr, "[yhttpd] Socket cannot bind and listen on port %d. Retrying port %d.\n", HTTPD_STANDARD_PORT, HTTPD_FALLBACK_PORT);
		port = HTTPD_FALLBACK_PORT;
		if (!listenSocket.listen(port, HTTPD_MAX_CONNECTIONS, bindAddress)) {
			fprintf(stderr, "[yhttpd] Socket cannot bind and listen on port %d. Abort.\n", HTTPD_FALLBACK_PORT);
			return false;
		}
	}
	/* What the API layer's boundPort() answers with: said only once
	   something really listens, and with the port that really bound -
	   the fallback above included - never the one the file asked for. */
	httpd::setBoundPortFromBridge((int) port);
#ifdef Y_CONFIG_FEATURE_KEEP_ALIVE

	// initialize values for select
	int listener = listenSocket.get_socket();// Open Listener
	struct timeval tv; // timeout struct
	FD_SET(listener, &master); // add the listener to the master set
	fdmax = listener; // init max fd
	fcntl(listener, F_SETFD , O_NONBLOCK); // listener master socket non-blocking
	int timeout_counter = 0; // Counter for Connection Timeout checking
	int test_counter = 0; // Counter for Testing long running Connections

	// main Webserver Loop
	while(!terminate)
	{
		// select : init vars
		read_fds = master; // copy it
		tv.tv_usec = 10000; // microsec: Timeout for select ! for re-use / keep-alive socket
		tv.tv_sec = 0; // seconds
		int fd = -1;

		// select : wait for socket activity
		if(open_connections <= 0) // No open Connection. Wait in select.
		fd = select(fdmax+1,&read_fds, NULL, NULL, NULL);// wait for socket activity
		else
		fd = select(fdmax+1,&read_fds, NULL, NULL, &tv);// wait for socket activity or timeout

		// too much to do : sleep
		if(open_connections >= HTTPD_MAX_CONNECTIONS-1)
		sleep(1);

		// Socket Error?
		if(fd == -1 && errno != EINTR)
		{
			perror("select");
			return false;
		}

		// Socket Timeout?
		if(fd == 0)
		{
			// Testoutput for long living threads
			if(++test_counter >= MAX_TIMEOUTS_TO_TEST)
			{
				for(int j=0;j < HTTPD_MAX_CONNECTIONS;j++)
				if(SocketList[j] != NULL) // here is a socket
				log_level_printf(2,"FD-TEST sock:%d handle:%d open:%d\n",SocketList[j]->get_socket(),
						SocketList[j]->handling,SocketList[j]->isOpened);
				test_counter=0;
			}
			// some connection closing previous missed?
			if(++timeout_counter >= MAX_TIMEOUTS_TO_CLOSE)
			{
				CloseConnectionSocketsByTimeout();
				timeout_counter=0;
			}
			continue; // main loop again
		}
		//----------------------------------------------------------------------------------------
		// Check all observed descriptors & check new or re-use Connections
		//----------------------------------------------------------------------------------------
		for(int i = listener; i <= fdmax; i++)
		{
			int slot = -1;
			if(FD_ISSET(i, &read_fds)) // Socket observed?
			{ // we got one!!
				if (i == listener) // handle new connections
				slot = AcceptNewConnectionSocket();
				else // Connection on an existing open Socket = reuse (keep-alive)
				{
					slot = SL_GetExistingSocket(i);
					if(slot>=0)
					log_level_printf(2,"FD: reuse con fd:%d\n",SocketList[slot]->get_socket());
				}
				// prepare Connection handling
				if(slot>=0)
				if(SocketList[slot] != NULL && !SocketList[slot]->handling && SocketList[slot]->isValid)
				{
					log_level_printf(2,"FD: START CON HANDLING con fd:%d\n",SocketList[slot]->get_socket());
					FD_CLR(SocketList[slot]->get_socket(), &master); // remove from master set
					SocketList[slot]->handling = true; // prepares for thread-handling
					if(!handle_connection(SocketList[slot]))// handle this activity
					{
						/* handle_connection owns the socket on failure now:
						   it has answered 503, closed and deleted it. What is
						   left here is this list's own bookkeeping - touching
						   the object again would be a use after free. (This
						   branch is compiled out, see Y_CONFIG_FEATURE_KEEP_ALIVE
						   in yconfig.h; kept consistent for the day it is not.) */
						SocketList[slot] = NULL;
						open_connections--;
					}
				}
			}
		}// for
		CloseConnectionSocketsByTimeout(); // Check connections to close

	}//while
#else
	CAcceptRetry retry;
	while (!terminate) {
		CySocket *newConnectionSock;
		if (!(newConnectionSock = listenSocket.accept())) //Now: Blocking wait
		{
			const int cause = errno;
			if (terminate) // stop() shut the socket down
				break;
			pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
			pthread_testcancel();
			if (retry.failed(cause, "yhttpd"))
				usleep(CAcceptRetry::pause_ms * 1000);
			continue;
		}
		retry.taken();
		log_level_printf(3, "Socket connect from %s\n",
				(listenSocket.get_client_ip()).c_str());
#ifdef Y_CONFIG_USE_OPEN_SSL
		if (Cyhttpd::ConfigList["SSL"] == "true" && !newConnectionSock->initAsSSL()) // make it a SSL-socket
		{
			newConnectionSock->close();
			delete newConnectionSock;
			continue;
		}
#endif
		handle_connection(newConnectionSock);
	}
#endif
	httpd::setBoundPortFromBridge(0);
	return true;
}
//=============================================================================
// SocketList Handler
//=============================================================================
//-----------------------------------------------------------------------------
// Accept new Connection
//-----------------------------------------------------------------------------
int CWebserver::AcceptNewConnectionSocket() {
	int slot = -1;
	CySocket *connectionSock = NULL;

	if (!(connectionSock = listenSocket.accept())) // Blocking wait
	{
		yperror("Socket accept error. Continue.\n");
		delete connectionSock;
		return -1;
	}
#ifdef Y_CONFIG_USE_OPEN_SSL
	if (Cyhttpd::ConfigList["SSL"] == "true" && !connectionSock->initAsSSL()) // make it a SSL-socket
	{
		connectionSock->close();
		delete connectionSock;
		return -1;
	}
#endif
	log_level_printf(2, "FD: new con fd:%d on port:%d\n",
			connectionSock->get_socket(), connectionSock->get_accept_port());

	// Add Socket to List
	slot = SL_GetFreeSlot();
	if (slot < 0) {
		connectionSock->close();
		delete connectionSock;
		aprintf("No free Slot in SocketList found. Open:%d\n", open_connections);
	} else {
		SocketList[slot] = connectionSock; // put it to list
		fcntl(connectionSock->get_socket(), F_SETFD, O_NONBLOCK); // set non-blocking
		open_connections++; // count open connectins
		int newfd = connectionSock->get_socket();
		if (newfd > fdmax) // keep track of the maximum fd
			fdmax = newfd;
	}
	return slot;
}

//-----------------------------------------------------------------------------
// Get Index for Socket from SocketList
//-----------------------------------------------------------------------------
int CWebserver::SL_GetExistingSocket(SOCKET sock) {
	int slot = -1;
	for (int j = 0; j < HTTPD_MAX_CONNECTIONS; j++)
		if (SocketList[j] != NULL // here is a socket
				&& SocketList[j]->get_socket() == sock) // we know that socket
		{
			slot = j;
			break;
		}
	return slot;
}
//-----------------------------------------------------------------------------
// Get Index for free Slot in SocketList
//-----------------------------------------------------------------------------
int CWebserver::SL_GetFreeSlot() {
	int slot = -1;
	for (int j = 0; j < HTTPD_MAX_CONNECTIONS; j++)
		if (SocketList[j] == NULL) // here is a free slot
		{
			slot = j;
			break;
		}
	return slot;
}

//-----------------------------------------------------------------------------
// Look for Sockets to close
//-----------------------------------------------------------------------------
void CWebserver::CloseConnectionSocketsByTimeout() {
	CySocket *connectionSock = NULL;
	for (int j = 0; j < HTTPD_MAX_CONNECTIONS; j++)
		if (SocketList[j] != NULL // here is a socket
				&& !SocketList[j]->handling) // it is not handled
		{
			connectionSock = SocketList[j];
			SOCKET thisSocket = connectionSock->get_socket();
			bool shouldClose = true;

			if (!connectionSock->isValid) // If not valid -> close
				; // close
			else if (connectionSock->tv_start_waiting.tv_sec != 0
					|| SocketList[j]->tv_start_waiting.tv_usec != 0) { // calculate keep-alive timeout
				struct timeval tv_now;
				struct timezone tz_now;
				gettimeofday(&tv_now, &tz_now);
				int64_t tdiff = ((tv_now.tv_sec
						- connectionSock->tv_start_waiting.tv_sec) * 1000000
						+ (tv_now.tv_usec
								- connectionSock->tv_start_waiting.tv_usec));
				if (tdiff < HTTPD_KEEPALIVE_TIMEOUT || tdiff < 0)
					shouldClose = false;
			}
			if (shouldClose) {
				log_level_printf(2, "FD: close con Timeout fd:%d\n", thisSocket);
				SL_CloseSocketBySlot(j);
			}
		}
}
//-----------------------------------------------------------------------------
// Add Socket fd to FD_SET again (for select-handling)
// Add start-time for waiting for connection re-use / keep-alive
//-----------------------------------------------------------------------------
void CWebserver::addSocketToMasterSet(SOCKET fd) {
	int slot = SL_GetExistingSocket(fd); // get slot/index for fd
	if (slot < 0)
		return;
	log_level_printf(2, "FD: add to master fd:%d\n", fd);
	struct timeval tv_now;
	struct timezone tz_now;
	gettimeofday(&tv_now, &tz_now);
	SocketList[slot]->tv_start_waiting = tv_now; // add keep-alive wait time
	FD_SET(fd, &master); // add fd to select-master-set
}

//-----------------------------------------------------------------------------
// Close (FD_SET handled) Socket
// Clear it from SocketList
//-----------------------------------------------------------------------------
void CWebserver::SL_CloseSocketBySlot(int slot) {
	open_connections--; // count open connections
	if (SocketList[slot] == NULL)
		return;
	SocketList[slot]->handling = false; // no handling anymore
	FD_CLR(SocketList[slot]->get_socket(), &master);// remove from master set
	SocketList[slot]->close(); // close the socket
	delete SocketList[slot]; // destroy ySocket
	SocketList[slot] = NULL; // free in list
}

//=============================================================================
// Thread Handling
//=============================================================================
//-----------------------------------------------------------------------------
// Check if IP is allowed for keep-alive
//-----------------------------------------------------------------------------
bool CWebserver::CheckKeepAliveAllowedByIP(std::string client_ip) {
	pthread_mutex_lock(&mutex);
	bool do_keep_alive = true;
	CStringVector::const_iterator it = conf_no_keep_alive_ips.begin();
	while (it != conf_no_keep_alive_ips.end()) {
		if (trim(*it) == client_ip)
			do_keep_alive = false;
		++it;
	}
	pthread_mutex_unlock(&mutex);
	return do_keep_alive;
}
//-----------------------------------------------------------------------------
// Set Entry(number)to NULL in Threadlist
//-----------------------------------------------------------------------------
void CWebserver::clear_Thread_List_Number(int number) {
	pthread_mutex_lock(&mutex);
	if (number < HTTPD_MAX_CONNECTIONS) {
		Connection_Thread_List[number] = (pthread_t) NULL;
		Connection_Socket_List[number] = NULL;
	}
	CloseConnectionSocketsByTimeout();
	pthread_mutex_unlock(&mutex);
}

//-----------------------------------------------------------------------------
void CWebserver::forget_connection_socket(CySocket *sock) {
	pthread_mutex_lock(&mutex);
	for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++)
		if (Connection_Socket_List[i] == sock)
			Connection_Socket_List[i] = NULL;
	pthread_mutex_unlock(&mutex);
}

bool CWebserver::waitForConnections(int timeout_ms) {
	struct timespec t0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	// Wake every thread that still waits on its peer: a read on a socket
	// shut down here ends at once, and the thread finishes like one whose
	// caller went away. Under the lock the threads give their sockets up
	// under, so nothing shut down here was closed and handed out again.
	pthread_mutex_lock(&mutex);
	for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++)
		if (Connection_Socket_List[i] != NULL)
			Connection_Socket_List[i]->shutdown();
	pthread_mutex_unlock(&mutex);
	for (;;) {
		int busy = 0;
		pthread_mutex_lock(&mutex);
		for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++)
			if (Connection_Thread_List[i] != (pthread_t) NULL)
				busy++;
		pthread_mutex_unlock(&mutex);
		if (busy == 0)
			return true;
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if ((now.tv_sec - t0.tv_sec) * 1000 + (now.tv_nsec - t0.tv_nsec) / 1000000 >= timeout_ms)
			return false;
		usleep(10 * 1000);
	}
}

//-----------------------------------------------------------------------------
// A new Connection is established to newSock. Create a (threaded) Connection
// and handle the Request.
//-----------------------------------------------------------------------------
void CWebserver::refuse_connection(CySocket *sock) {
	static const char refusal[] =
		"HTTP/1.0 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
	/* Uncorked first: accept() put TCP_CORK on, and a corked answer followed
	   by a close that never read the request would race the reset that close
	   sends for the unread bytes. Flushed, the line is on its way before the
	   close; best effort either way, but the effort is made. */
	sock->set_stream_flush();
	sock->Send(refusal, sizeof(refusal) - 1);
	sock->close();
	delete sock;
}

bool CWebserver::handle_connection(CySocket *newSock) {
	void *WebThread(void *args); //forward declaration

	// create arguments
	TWebserverConnectionArgs *newConn = new TWebserverConnectionArgs;
	if (!newConn) {
		yperror("CWebserver TWebserverConnectionArgs error!\n");
		refuse_connection(newSock);
		return false;
	}
	newConn->ySock = newSock;
	newConn->ySock->handling = true;
	newConn->WebserverBackref = this;
	newConn->thread_number = -1; // no thread slot; set below when a thread takes the connection
#ifdef Y_CONFIG_FEATURE_THREADING
	newConn->is_treaded = is_threading;
#else
	newConn->is_treaded = false;
#endif
	int index = -1;
#ifdef Y_CONFIG_FEATURE_THREADING
	if(is_threading)
	{
		pthread_mutex_lock( &mutex );
		// look for free Thread slot
		for(int i=0;i<HTTPD_MAX_CONNECTIONS;i++)
		if(Connection_Thread_List[i] == (pthread_t)NULL)
		{
			index = i;
			break;
		}
		if(index == -1)
		{
			yperror("Maximum Connection-Threads reached\n");
			pthread_mutex_unlock( &mutex );
			// the caller gets nothing back to clean up: the socket and
			// the arguments end here, and the client sees a 503, not a
			// connection that hangs until its own timeout
			delete newConn;
			refuse_connection(newSock);
			return false;
		}
		newConn->thread_number = index; //remember Index of Thread slot (for clean up)
		// what a stop wakes, until the thread gives the socket up
		Connection_Socket_List[index] = newSock;

		// Create an orphan Thread. It is not joinable anymore.
		// The id is written into the slot while the mutex is held: a worker
		// that ends at once clears its slot under the same mutex, and a
		// clear that came before pthread_create wrote the id would leave
		// the slot taken for good.
		if(pthread_create(&Connection_Thread_List[index], &attr, WebThread, (void *)newConn) != 0)
		{
			yperror("Could not create Connection-Thread\n");
			Connection_Thread_List[index] = (pthread_t)NULL;
			Connection_Socket_List[index] = NULL;
			pthread_mutex_unlock( &mutex );
			delete newConn;
			refuse_connection(newSock);
			return false;
		}
		pthread_mutex_unlock( &mutex );
	}
	else // non threaded
#endif
	WebThread((void *) newConn);
	return true;
}
//-------------------------------------------------------------------------
// Webserver-Thread for each connection
//-------------------------------------------------------------------------
void *WebThread(void *args) {
	TWebserverConnectionArgs *newConn = (TWebserverConnectionArgs *) args;
	if (!newConn) {
		yperror("WebThread called without arguments!\n");
		return NULL;
	}

	bool is_threaded = newConn->is_treaded;
	if (is_threaded)
		log_level_printf(1, "++ Thread 0x%06lX gestartet\n", (unsigned long) pthread_self());

	// (1) create & init Connection
	CWebserver *ws = newConn->WebserverBackref;
	if (!ws) {
		yperror("WebThread CWebserver error!\n");
		return NULL;
	}

	CWebserverConnection *con = new CWebserverConnection(ws);
	if (!con) {
		yperror("WebThread CWebserverConnection error!\n");
		return NULL;
	}

	con->Request.UrlData["clientaddr"] = newConn->ySock->get_client_ip(); // TODO:here?
	con->Request.UrlData["localaddr"] = newConn->ySock->get_local_authority();
	con->sock = newConn->ySock; // give socket reference
	newConn->ySock->handling = true; // dont handle this socket now be webserver main loop

	// (2) handle the connection
	con->HandleConnection();

	// (3) end connection handling
#ifdef Y_CONFIG_FEATURE_KEEP_ALIVE
	if(!con->keep_alive)
		log_level_printf(2,"FD SHOULD CLOSE sock:%d!!!\n",con->sock->get_socket());
	else
		ws->addSocketToMasterSet(con->sock->get_socket()); // add to master set
#endif
	if (!con->keep_alive)
		con->sock->isValid = false;
	con->sock->handling = false; // socket can be handled by webserver main loop (select) again

#ifndef Y_CONFIG_FEATURE_KEEP_ALIVE
	delete newConn->ySock;
	newConn->ySock = NULL;
#endif

	/* A reload the answer asked for, carried out now that its bytes are gone
	   and its socket is closed. On a runner of its own: this thread belongs
	   to the webserver the reload stops, and a webserver cannot be stopped
	   from a thread it owns. */
	if (!con->HookHandler.ReloadAfter.empty())
		httpd::scheduleReloadAndRestart(con->HookHandler.ReloadAfter);

	// (4) end thread
	delete con;
	int thread_number = newConn->thread_number;
	delete newConn;
	if (is_threaded) {
		log_level_printf(1, "-- Thread 0x%06lX beendet\n", (unsigned long) pthread_self());
		ws->clear_Thread_List_Number(thread_number);
	}
	return NULL;
}
