/*
	(C)2026 TangoCash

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
	along with this program; if not, write to the
	Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/

/* What a Python script started from outside the box reaches, the way
 * luaserver.cpp serves a Lua one: a socket at /tmp/pyclient.sock, a client
 * that hands it a script and its arguments, and the box's own main loop
 * letting the script run. */

#include <config.h>

#ifdef ENABLE_PYTHON

/* Python.h before every standard header: it sets the feature macros those
   are read under (see pyinstance_helpers.h). */
#include <gui/python/pyinstance_helpers.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include <unistd.h>
#include <poll.h>
#include <fcntl.h>

#include <global.h>
#include <neutrino.h>
#include <system/helpers.h>
#include <system/set_threadname.h>
#include <system/stopsignal.h>
#include <pyclient/pyclient.h>
#include <gui/python/pyinstance.h>

#include "pyserver.h"

static CPythonServer *instance = NULL;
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

CPythonServer *CPythonServer::getInstance()
{
	if (!instance)
		instance = new CPythonServer();
	return instance;
}

void CPythonServer::destroyInstance()
{
	Lock();
	if (instance) {
		delete instance;
		instance = NULL;
	}
	UnLock();
}

CPythonServer::CPythonServer()
{
	count = 0;
	did_run = false;

	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK_NP);
	pthread_mutex_init(&mutex, &attr);
	pthread_mutexattr_destroy(&attr);

	sem_init(&may_run, 0, 0);

	pthread_create (&thr, NULL, pyserver_main_thread, (void *) NULL);
}

CPythonServer::~CPythonServer()
{
	pthread_cancel(thr);
	pthread_join(thr, NULL);
	sem_destroy(&may_run);
	pthread_mutex_destroy(&mutex);
	instance = NULL;
}

void CPythonServer::UnBlock()
{
	sem_post(&may_run);
}

bool CPythonServer::Block(const neutrino_msg_t msg, const neutrino_msg_data_t data)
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

void CPythonServer::Lock(void)
{
	pthread_mutex_lock(&mutex);
}

void CPythonServer::UnLock(void)
{
	pthread_mutex_unlock(&mutex);
}

class pyserver_data
{
	public:
		CPythonInstance *python;
		bool died;
		int fd;

		std::vector<std::string> argv;
		std::string script;

		pyserver_data(int _fd, std::string &_script) {
			fd = dup(_fd);
			fcntl(fd, F_SETFD, FD_CLOEXEC);
			script = _script;
			died = false;
			python = NULL;
		}
		~pyserver_data(void) {
			close(fd);
		}
};

/* The client that asked for the script is waited on: when it goes away the
 * script is asked to stop, the way the Lua one is. */
void *CPythonServer::pyclient_watchdog(void *arg) {
	set_threadname(__func__);
	pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);

	pyserver_data *psd = (class pyserver_data *)arg;

	struct pollfd pfd;
	pfd.fd = psd->fd;
	pfd.events = pfd.revents = 0;
	poll(&pfd, 1, -1);
	psd->python->abortScript();
	psd->died = true;
	return NULL;
}

void *CPythonServer::pyserver_thread(void *arg) {
	set_threadname(__func__);
	// the script uses what a stop on the main loop would free
	stopsignal::Guest guest;
	Lock();
	if (instance) {
		instance->count++;
		instance->did_run = true;
	}
	UnLock();

	pyserver_data *psd = (class pyserver_data *)arg;

	/* The watchdog aborts this instance as soon as the client is gone, which
	   may already be the case when a request had to wait for may_run. */
	CPythonInstance *python = new CPythonInstance();
	psd->python = python;

	pthread_t wdthr;
	pthread_create (&wdthr, NULL, pyclient_watchdog, (void *) psd);

	std::string result_code;
	std::string result_string;
	std::string error_string;
	python->runScript(psd->script.c_str(), &psd->argv, &result_code, &result_string, &error_string);
	pthread_cancel(wdthr);
	pthread_join(wdthr, NULL);
	if (!psd->died)
		sendAnswer(psd->fd, result_code, result_string, error_string);
	delete python;
	delete psd;

	Lock();
	if (instance) {
		instance->count--;
		if (!instance->count)
			sem_post(&instance->may_run);
	}
	UnLock();
	return NULL;
}

/* The name the client handed over is looked for as a file, and then in the
 * two directories a Python plugin stands in, with a .py added. */
bool CPythonServer::pyserver_parse_command(CBasicMessage::Header &rmsg __attribute__((unused)), int connfd)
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
	std::string pyscript;
	if (data[0] == '/')
		pyscript = data;
	const char * path[2] = { PYCLIENTSCRIPTDIR_VAR, PYCLIENTSCRIPTDIR };
	for (unsigned int i = 0; i < 2; i++)
	{
		std::string filename = path[i];
		filename += "/";
		filename += data;
		filename += ".py";
		if (access(filename, R_OK) == 0)
		{
			pyscript = filename;
			break;
		}
	}
	if (access(pyscript, R_OK) != 0)
	{
		fprintf(stderr, "%s %s %d: %s not found\n", __file__, __func__, __LINE__, data);
		sendAnswer(connfd, "-1", "", std::string(data) + " not found\n");
		return true;
	}
	pyserver_data *psd = new pyserver_data(connfd, pyscript);
	char *datap = data;
	while (size > 0) {
		psd->argv.push_back(std::string(datap));
		size_t len = strlen(datap) + 1;
		datap += len;
		size -= len;
	}

	Lock();
	if (!instance->count)
		sem_wait(&instance->may_run);
	UnLock();

	pthread_t thr;
	pthread_create (&thr, NULL, pyserver_thread, (void *) psd);
	pthread_detach(thr);

	return true;
}

void *CPythonServer::pyserver_main_thread(void *) {
	set_threadname(__func__);
	pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);

	CBasicServer server;
	if (!server.prepare(PYCLIENT_UDS_NAME)) {
		fprintf(stderr, "%s %s %d: prepare failed\n", __file__, __func__, __LINE__);
		return NULL;
	}

	server.run(pyserver_parse_command, PYCLIENT_VERSION);
	return NULL;
}

#endif /* ENABLE_PYTHON */