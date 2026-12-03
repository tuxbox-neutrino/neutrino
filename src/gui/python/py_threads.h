/*
 * python threads
 *
 * The Lua binding in lua_threads.cpp, which is a port of llthreads: a
 * thread is made with a piece of code, started, joined, and its arguments
 * are handed to it. Read as
 *
 *	from neutrino import threads
 *
 *	t = threads.new("import time\n"
 *			"print('worker', argv[0])\n"
 *			"result = 42\n", "one")
 *	t.start()
 *	t.join()
 *
 * Where llthreads compiles the code into a child Lua state of its own, this
 * compiles it and runs it in a thread state of its own, with the arguments
 * in 'argv' and 'result' left for a reader that asks for it.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef _PYTHREADS_H_
#define _PYTHREADS_H_

#include "pyinstance_helpers.h"

#include <pthread.h>
#include <string>

#define PYTHREADS_NAME "threads"

/* One thread: the code it runs, the arguments it was handed, and the flags
 * llthreads keeps about it. The object of the script and the thread that
 * runs both hold it, and the last of them to let go of it frees it. The
 * flags are read and set with the interpreter held, the end and the
 * holders under the lock of their own. */
class CPyThread
{
	public:
		PyObject *code;		/* the compiled code, or NULL */
		PyObject *source;	/* the text it came from */
		PyObject *args;		/* the arguments, a tuple */
		PyObject *logger;	/* a callable told what the thread says */
		PyObject *result;	/* what the code left in 'result' */
		bool starting;		/* start() is making it */
		bool started;
		bool detached;
		bool joinable;
		bool alive;
		bool finished;		/* the code has run */
		bool orphaned;		/* the object is gone, the thread runs on */
		bool cancel_pending;	/* cancel() came before the code ran */
		unsigned long thread_ident;

		CPyThread();
		~CPyThread();

		void log(const char *hdr, const std::string &msg);
		/* Lets go of the Python objects; with the interpreter held. */
		void clearObjects();
		/* One holder more; letGo() is one less, and the last one frees
		 * the state. */
		void hold();
		static void letGo(CPyThread *T);
		/* Marks that the thread is done with the interpreter for good. */
		void markEnded();
		/* Waits for that, at most timeout ms unless it is negative; the
		 * caller lets go of the interpreter first. */
		void waitEnded(int timeout);

	private:
		pthread_mutex_t mutex;
		pthread_cond_t cond;
		bool ended;
		int holders;
};

class CPythonInstThreads
{
	public:
		CPythonInstThreads() {};
		~CPythonInstThreads() {};
		static CPythonInstThreads *getInstance();
		static bool ThreadsRegister(PyObject *module);
		/* Runs the code of a thread, on the thread it was started on. */
		static void *runThread(void *arg);

	private:
		static PyObject *ThreadNew(PyTypeObject *type, PyObject *args, PyObject *kwds);
		static PyObject *ThreadNewModule(PyObject *self, PyObject *args, PyObject *kwds);
		static void ThreadDelete(PyObject *self);

		static PyObject *ThreadStart(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadJoin(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadCancel(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadDetach(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadAlive(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadStarted(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadDetached(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadJoinable(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadSetLogger(PyObject *self, PyObject *args, PyObject *kwds);
		static PyObject *ThreadResult(PyObject *self, PyObject *args, PyObject *kwds);
};

#endif //_PYTHREADS_H_
