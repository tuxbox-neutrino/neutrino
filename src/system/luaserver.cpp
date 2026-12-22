/*
	(C)2014 by martii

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

#if 0
For testing try:

cat <<EOT > /usr/share/tuxbox/neutrino/client-scripts/luaclient/test.lua
#!/usr/bin/luaclient

for i,v in ipairs(arg) do
	print(tostring(i) .. "\t" .. tostring(v))
end
return "ok"
EOT

chmod +x /usr/share/tuxbox/neutrino/client-scripts/luaclient/test.lua

/usr/share/tuxbox/neutrino/client-scripts/luaclient/test.lua a b c d
#endif

#include <config.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include <unistd.h>
#include <poll.h>

#include <global.h>
#include <neutrino.h>
#include <system/helpers.h>
#include <system/set_threadname.h>
#include <system/stopsignal.h>
#include <luaclient/luaclient.h>
#include <gui/lua/luainstance.h>

#include "luaserver.h"

static CLuaServer *instance = NULL;
static pthread_mutex_t mutex;

/* The answer to a client: its size, then the result code, the result
   text and the error text, each with its terminating zero. Sent piece by
   piece from the strings that hold it: a script may hand back more than
   a thread's stack holds, and a copy of it in one buffer would take as
   much memory again, in code that cannot catch a failed allocation. */
static void sendAnswer(int fd, const std::string &code, const std::string &text, const std::string &error)
{
	const size_t size = code.size() + 1 + text.size() + 1 + error.size() + 1;
	if (CBasicServer::send_data(fd, &size, sizeof(size)) &&
	    CBasicServer::send_data(fd, code.c_str(), code.size() + 1) &&
	    CBasicServer::send_data(fd, text.c_str(), text.size() + 1))
		CBasicServer::send_data(fd, error.c_str(), error.size() + 1);
}

/* A request holds the script and the arguments of the client's command
   line, which carries at most 2 MiB under the default stack limit of
   8 MiB; a larger size is no request. */
static const size_t kMaxRequest = 4 * 1024 * 1024;

CLuaServer *CLuaServer::getInstance()
{
	if (!instance)
		instance = new CLuaServer();
	return instance;
}

void CLuaServer::destroyInstance()
{
	Lock();
	if (instance) {
		delete instance;
		instance = NULL;
	}
	UnLock();
}

CLuaServer::CLuaServer()
{
	count = 0;
	did_run = false;

	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK_NP);
	pthread_mutex_init(&mutex, &attr);
	pthread_mutexattr_destroy(&attr);

	sem_init(&may_run, 0, 0);

	pthread_create (&thr, NULL, luaserver_main_thread, (void *) NULL);
}

CLuaServer::~CLuaServer()
{
	pthread_cancel(thr);
	pthread_join(thr, NULL);
	sem_destroy(&may_run);
	pthread_mutex_destroy(&mutex);
	instance = NULL;
}

void CLuaServer::UnBlock()
{
	sem_post(&may_run);
}

bool CLuaServer::Block(const neutrino_msg_t msg, const neutrino_msg_data_t data)
{
	/* held by a client script as long as it runs: a stop has to get through */
	stopsignal::waitFor(&may_run);
	if (did_run) {
		/* read before the script's run ended: ahead of what came meanwhile */
		if (msg != CRCInput::RC_timeout)
			g_RCInput->putMsgBack(msg, data);
		did_run = false;
		return true;
	}
	return false;
}

class luaserver_data
{
	public:
		CLuaInstance *lua;
		bool died;
		int fd;

		std::vector<std::string> argv;
		std::string script;

		luaserver_data(int _fd, std::string &_script) {
			lua = NULL;
			fd = dup(_fd);
			fcntl(fd, F_SETFD, FD_CLOEXEC);
			script = _script;
			died = false;
		}
		~luaserver_data(void) {
			close(fd);
		}
};

void CLuaServer::Lock(void)
{
	pthread_mutex_lock(&mutex);
}

void CLuaServer::UnLock(void)
{
	pthread_mutex_unlock(&mutex);
}

void *CLuaServer::luaclient_watchdog(void *arg) {
	set_threadname(__func__);
	pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);

	luaserver_data *lsd = (class luaserver_data *)arg;

	struct pollfd pfd;
	pfd.fd = lsd->fd;
	pfd.events = pfd.revents = 0;
	poll(&pfd, 1, -1);
	lsd->lua->abortScript();
	lsd->died = true;
	return NULL;
}

void *CLuaServer::luaserver_thread(void *arg) {
	set_threadname(__func__);
	// the script uses what a stop on the main loop would free
	stopsignal::Guest guest;
	Lock();
	if (instance) {
		instance->count++;
		instance->did_run = true;
	}
	UnLock();

	luaserver_data *lsd = (class luaserver_data *)arg;

	/* The watchdog aborts this instance as soon as the client is gone, which
	   may already be the case when a request had to wait for may_run. */
	CLuaInstance *lua = new CLuaInstance();
	lsd->lua = lua;

	pthread_t wdthr;
	pthread_create (&wdthr, NULL, luaclient_watchdog, (void *) lsd);

	std::string result_code;
	std::string result_string;
	std::string error_string;
	lua->runScript(lsd->script.c_str(), &lsd->argv, &result_code, &result_string, &error_string);
	pthread_cancel(wdthr);
	pthread_join(wdthr, NULL);
	if (!lsd->died)
		sendAnswer(lsd->fd, result_code, result_string, error_string);
	delete lua;
	delete lsd;

	Lock();
	if (instance) {
		instance->count--;
		if (!instance->count)
			sem_post(&instance->may_run);
	}
	UnLock();
	return NULL;
}

bool CLuaServer::luaserver_parse_command(CBasicMessage::Header &rmsg __attribute__((unused)), int connfd)
{
	size_t size;

	if (!CBasicServer::receive_data(connfd, &size, sizeof(size))) {
		fprintf(stderr, "%s %s %d: receive_data failed\n", __file__, __func__, __LINE__);
		return true;
	}
	if (size == 0) {
		fprintf(stderr, "%s %s %d: empty request\n", __file__, __func__, __LINE__);
		return true;
	}
	if (size > kMaxRequest) {
		fprintf(stderr, "%s %s %d: request of %zu bytes refused\n", __file__, __func__, __LINE__, size);
		return true;
	}
	/* This file is built without exceptions: an allocation that fails
	   is answered here instead of ending the program. */
	std::unique_ptr<char[]> request(new (std::nothrow) char[size]);
	if (!request) {
		fprintf(stderr, "%s %s %d: no memory for a request of %zu bytes\n", __file__, __func__, __LINE__, size);
		return true;
	}
	char *data = request.get();
	if (!CBasicServer::receive_data(connfd, data, size)) {
		fprintf(stderr, "%s %s %d: receive_data failed\n", __file__, __func__, __LINE__);
		return true;
	}
	if (data[size - 1]) {
		fprintf(stderr, "%s %s %d: unterminated string\n", __file__, __func__, __LINE__);
		return true;
	}
	std::string luascript;
	if (data[0] == '/')
		luascript = data;
	/* then the default directories of the older option names, which
	   configure defines only for a build that sets neither option: a
	   script put there earlier still runs by its name */
	const char * path[] = {
		LUACLIENTSCRIPTDIR_VAR, LUACLIENTSCRIPTDIR,
#ifdef LUACLIENTSCRIPTDIR_VAR_OLD
		LUACLIENTSCRIPTDIR_VAR_OLD,
#endif
#ifdef LUACLIENTSCRIPTDIR_OLD
		LUACLIENTSCRIPTDIR_OLD,
#endif
	};
	for (unsigned int i = 0; i < sizeof(path) / sizeof(path[0]); i++)
	{
		std::string filename = path[i];
		filename += "/";
		filename += data;
		filename += ".lua";
		if (access(filename, R_OK) == 0)
		{
			luascript = filename;
			break;
		}
	}
	if (access(luascript, R_OK) != 0)
	{
		fprintf(stderr, "%s %s %d: %s not found\n", __file__, __func__, __LINE__, data);
		sendAnswer(connfd, "-1", "", std::string(data) + " not found\n");
		return true;
	}
	luaserver_data *lsd = new luaserver_data(connfd, luascript);
	char *datap = data;
	while (size > 0) {
		lsd->argv.push_back(std::string(datap));
		size_t len = strlen(datap) + 1;
		datap += len;
		size -= len;
	}

	Lock();
	if (!instance->count)
		sem_wait(&instance->may_run);
	UnLock();

	pthread_t thr;
	pthread_create (&thr, NULL, luaserver_thread, (void *) lsd);
	pthread_detach(thr);

	return true;
}

void *CLuaServer::luaserver_main_thread(void *) {
	set_threadname(__func__);
	pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);

	CBasicServer server;
	if (!server.prepare(LUACLIENT_UDS_NAME)) {
		fprintf(stderr, "%s %s %d: prepare failed\n", __file__, __func__, __LINE__);
		return NULL;
	}

	server.run(luaserver_parse_command, LUACLIENT_VERSION);
	return NULL;
}
