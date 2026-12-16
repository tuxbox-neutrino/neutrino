/*
 * python threads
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

#include "py_threads.h"

#include <config.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <errno.h>
#include <time.h>

#include <global.h>
#include <system/debug.h>
#include <system/set_threadname.h>
#include <gui/widget/msgbox.h>
#include <neutrino.h>

#include "pyinstance.h"

typedef struct
{
	PyObject_HEAD
	CPyThread *d;
} PyThreadObject;

static PyTypeObject *thread_type = NULL;

/* The state of the thread that runs on this one, from its start until its
 * thread state is gone, since finalizers can run Python on it to the end. */
static thread_local CPyThread *running_here = NULL;

CPythonInstThreads *CPythonInstThreads::getInstance()
{
	static CPythonInstThreads *PythonInstThreads = NULL;

	if (!PythonInstThreads)
		PythonInstThreads = new CPythonInstThreads();
	return PythonInstThreads;
}

CPyThread::CPyThread()
{
	code = NULL;
	source = NULL;
	args = NULL;
	logger = NULL;
	result = NULL;
	starting = false;
	started = false;
	detached = false;
	joinable = false;
	alive = false;
	finished = false;
	orphaned = false;
	cancel_pending = false;
	thread_ident = 0;
	ended = false;
	holders = 1;	/* the object that makes it */
	pthread_mutex_init(&mutex, NULL);
	/* the end is waited for on a clock that a change of the box's time does
	   not move */
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&cond, &attr);
	pthread_condattr_destroy(&attr);
}

/* The Python objects are gone by now: whoever used them last let go of them
 * with the interpreter held, which the last holder of the state need not. */
CPyThread::~CPyThread()
{
	pthread_cond_destroy(&cond);
	pthread_mutex_destroy(&mutex);
}

void CPyThread::clearObjects()
{
	Py_CLEAR(code);
	Py_CLEAR(source);
	Py_CLEAR(args);
	Py_CLEAR(logger);
	Py_CLEAR(result);
}

void CPyThread::hold()
{
	pthread_mutex_lock(&mutex);
	holders++;
	pthread_mutex_unlock(&mutex);
}

void CPyThread::letGo(CPyThread *T)
{
	pthread_mutex_lock(&T->mutex);
	bool last = (--T->holders == 0);
	pthread_mutex_unlock(&T->mutex);
	if (last)
		delete T;
}

void CPyThread::markEnded()
{
	pthread_mutex_lock(&mutex);
	ended = true;
	pthread_cond_broadcast(&cond);
	pthread_mutex_unlock(&mutex);
}

void CPyThread::waitEnded(int timeout)
{
	struct timespec until;
	if (timeout >= 0)
	{
		clock_gettime(CLOCK_MONOTONIC, &until);
		until.tv_sec += timeout / 1000;
		until.tv_nsec += (long)(timeout % 1000) * 1000000L;
		if (until.tv_nsec >= 1000000000L)
		{
			until.tv_sec++;
			until.tv_nsec -= 1000000000L;
		}
	}
	pthread_mutex_lock(&mutex);
	while (!ended)
	{
		if (timeout < 0)
			pthread_cond_wait(&cond, &mutex);
		else if (pthread_cond_timedwait(&cond, &mutex, &until) != 0)
			break;	/* the time is up */
	}
	pthread_mutex_unlock(&mutex);
}

/* What the thread says, told to the script's logger where it left one, and
 * to the log where it did not. */
void CPyThread::log(const char *hdr, const std::string &msg)
{
	fprintf(stderr, "[%s] %s\n", hdr, msg.c_str());

	if (logger == NULL || logger == Py_None)
		return;

	PyGILState_STATE gstate = PyGILState_Ensure();
	PyObject *res = PyObject_CallFunction(logger, "ss", hdr, msg.c_str());
	if (res == NULL)
		PyErr_Clear();
	else
		Py_DECREF(res);
	PyGILState_Release(gstate);
}

static CPyThread *threadOf(PyObject *self)
{
	PyThreadObject *o = (PyThreadObject *)self;
	return o->d;
}

/* threads.new(code, *args, logger=None) */
PyObject *CPythonInstThreads::ThreadNew(PyTypeObject *type, PyObject *args, PyObject *kwds)
{
	Py_ssize_t numargs = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	if (numargs < 1)
	{
		PyErr_SetString(PyExc_TypeError, "threads.new() takes the code the thread runs");
		return NULL;
	}

	std::string source = "";
	if (!pyArgString(PyTuple_GET_ITEM(args, 0), source))
	{
		PyErr_SetString(PyExc_TypeError, "threads.new() takes the code as text");
		return NULL;
	}

	/* the rest of the arguments are the thread's own */
	PyObject *thread_args = PyTuple_GetSlice(args, 1, numargs);
	if (thread_args == NULL)
	{
		PyErr_Clear();
		return NULL;
	}

	PyThreadObject *self = (PyThreadObject *)type->tp_alloc(type, 0);
	if (self == NULL)
	{
		PyErr_Clear();
		Py_DECREF(thread_args);
		return NULL;
	}

	self->d = new CPyThread();
	self->d->source = PyUnicode_FromStringAndSize(source.c_str(), (Py_ssize_t)source.length());
	self->d->args = thread_args;

	PyObject *logger = NULL;
	if (pyLookupObject(kwds, "logger", &logger))
	{
		Py_INCREF(logger);
		self->d->logger = logger;
	}

	return (PyObject *)self;
}

PyObject *CPythonInstThreads::ThreadNewModule(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (thread_type == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "threads is not registered");
		return NULL;
	}
	return ThreadNew(thread_type, args, kwds);
}

void CPythonInstThreads::ThreadDelete(PyObject *self)
{
	PyThreadObject *o = (PyThreadObject *)self;
	CPyThread *T = o->d;
	o->d = NULL;
	if (T != NULL)
	{
		/* a thread that is not detached is waited for until it is done
		   with the interpreter, and the wait lets the interpreter go, since
		   the thread needs it in order to finish; a thread that drops its
		   own object, also while its thread state is taken down, cannot
		   wait for itself and runs on */
		bool own = (T == running_here);
		if (T->started && !T->detached && !own)
		{
			Py_BEGIN_ALLOW_THREADS
			int remote = CPyRemote::suspend();
			T->waitEnded(-1);
			CPyRemote::resume(remote);
			Py_END_ALLOW_THREADS
		}
		/* a thread whose code still runs reads its arguments and writes its
		   result to the end, so it lets go of them itself */
		if (T->started && !T->finished)
			T->orphaned = true;
		else
			T->clearObjects();
		CPyThread::letGo(T);
	}
	Py_TYPE(self)->tp_free(self);
}

/* The code has run; called with the interpreter held. */
static void threadEnds(CPyThread *T)
{
	T->alive = false;
	T->finished = true;
	if (T->orphaned)
		T->clearObjects();
}

/* What runs on the thread: the code in a namespace of its own, with the
 * arguments in 'argv' and what it leaves in 'result' kept for a reader. */
void *CPythonInstThreads::runThread(void *arg)
{
	CPyThread *T = (CPyThread *)arg;

	set_threadname("python thread");
	running_here = T;

	PyGILState_STATE gstate = PyGILState_Ensure();

	T->thread_ident = PyThread_get_thread_ident();
	T->alive = true;

	/* a cancel() that came before the thread ran leaves its code unrun */
	const char *text = NULL;
	if (!T->cancel_pending && T->source != NULL)
	{
		text = PyUnicode_AsUTF8(T->source);
		if (text == NULL)
			PyErr_Clear();
	}

	/* a namespace of its own, as a child Lua state is one of its own */
	PyObject *globals = (text != NULL) ? PyDict_New() : NULL;
	if (globals != NULL)
	{
		PyObject *name = PyUnicode_FromString("__thread__");
		if (name != NULL)
		{
			if (PyDict_SetItemString(globals, "__name__", name) < 0)
				PyErr_Clear();
			Py_DECREF(name);
		}
		if (T->args != NULL)
		{
			if (PyDict_SetItemString(globals, "argv", T->args) < 0)
				PyErr_Clear();
		}
		if (PyDict_SetItemString(globals, "__builtins__", PyEval_GetBuiltins()) < 0)
			PyErr_Clear();

		PyObject *res = (T->code != NULL)
				? PyEval_EvalCode(T->code, globals, globals)
				: PyRun_StringFlags(text, Py_file_input, globals, globals, NULL);
		if (res == NULL)
		{
			PyObject *type = NULL, *val = NULL, *tb = NULL;
			PyErr_Fetch(&type, &val, &tb);
			PyErr_NormalizeException(&type, &val, &tb);

			std::string what = "NULL";
			if (val != NULL)
			{
				PyObject *str = PyObject_Str(val);
				if (str != NULL)
				{
					const char *s = PyUnicode_AsUTF8(str);
					if (s != NULL)
						what = s;
					else
						PyErr_Clear();
					Py_DECREF(str);
				}
				else
					PyErr_Clear();
			}
			T->log("python thread", what);
			Py_XDECREF(type);
			Py_XDECREF(val);
			Py_XDECREF(tb);
		}
		else
		{
			Py_DECREF(res);
			PyObject *result = PyDict_GetItemString(globals, "result");	/* borrowed */
			if (result != NULL && result != Py_None)
			{
				Py_INCREF(result);
				Py_XDECREF(T->result);
				T->result = result;
			}
		}

		Py_DECREF(globals);
	}
	else
		PyErr_Clear();

	threadEnds(T);
	PyGILState_Release(gstate);
	/* what a join waits for: the thread is done with the interpreter, and
	   its thread state is gone */
	running_here = NULL;
	T->markEnded();
	CPyThread::letGo(T);
	return NULL;
}

/* t.start(detached=False, joinable=True) */
PyObject *CPythonInstThreads::ThreadStart(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *const names[] = { "detached", "joinable", NULL };
	CPyCallArgs call("threads.start", args, kwds, names);
	if (!call.ok())
		return NULL;
	kwds = call.kw();

	CPyThread *T = threadOf(self);
	if (T == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "thread is gone");
		return NULL;
	}
	if (T->started || T->starting)
	{
		PyErr_SetString(PyExc_RuntimeError, "thread is already started");
		return NULL;
	}
	/* a warning about the code below may run Python and let another thread
	   of the script in, so the start is claimed first */
	T->starting = true;

	bool start_detached = false, joinable = true;
	pyLookupBoolCompat(kwds, "detached", start_detached);
	pyLookupBoolCompat(kwds, "joinable", joinable);

	/* the code is compiled before the thread is made, so that a mistake in
	   it is answered where the script can read it */
	if (T->source != NULL)
	{
		const char *text = PyUnicode_AsUTF8(T->source);
		if (text != NULL)
		{
			Py_CLEAR(T->code);
			T->code = Py_CompileString(text, "<thread>", Py_file_input);
			if (T->code == NULL)
			{
				T->starting = false;
				PyErr_Clear();
				PyErr_SetString(PyExc_SyntaxError, "the code of the thread does not compile");
				return NULL;
			}
		}
		else
			PyErr_Clear();
	}

	T->detached = start_detached;
	T->joinable = joinable;

	/* The thread holds the state as the object does. It is made detached:
	 * it marks its end in the state, and whoever waits for it waits there,
	 * so its handle is never joined, however many wait. The interpreter
	 * stays held while the thread is made, so that no other thread of the
	 * script sees it half started; the thread takes the interpreter once
	 * this one lets it go. */
	T->hold();
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_t thread;
	int created = pthread_create(&thread, &attr, CPythonInstThreads::runThread, (void *)T);
	pthread_attr_destroy(&attr);
	T->starting = false;
	if (created != 0)
	{
		CPyThread::letGo(T);
		PyErr_SetString(PyExc_RuntimeError, "the thread could not be started");
		return NULL;
	}
	T->started = true;

	return PyBool_FromLong(1);
}

/* t.join(timeout=-1): waits for it, and answers nothing, as the Lua binding
 * does; a bounded wait leaves a thread that is still running alone. */
PyObject *CPythonInstThreads::ThreadJoin(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "timeout", NULL };
	CPyThread *T = threadOf(self);
	int timeout = -1;	/* what the "i" below writes */

	if (T == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "thread is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "|i", (char **)kwlist, &timeout))
		return NULL;

	if (!T->started || T->detached)
		Py_RETURN_NONE;
	if (T == running_here)
	{
		PyErr_SetString(PyExc_RuntimeError, "a thread cannot join itself");
		return NULL;
	}
	/* join() answers nothing, so one that may not wait has nothing to do,
	   and it keeps the interpreter rather than wait to get it back */
	if (timeout == 0)
		Py_RETURN_NONE;

	/* The thread runs Python and needs the interpreter to do it, so the
	 * wait lets the interpreter go. It waits for the end that the thread
	 * marks once it is done with the interpreter, also where the thread has
	 * not begun to run yet, and any number of threads can wait at once.
	 * Without a limit it lets go of the remote as well, since the thread
	 * may wait for a key; a bounded wait ends in any case. */
	Py_BEGIN_ALLOW_THREADS
	if (timeout < 0)
	{
		int remote = CPyRemote::suspend();
		T->waitEnded(-1);
		CPyRemote::resume(remote);
	}
	else
		T->waitEnded(timeout);
	Py_END_ALLOW_THREADS
	Py_RETURN_NONE;
}

/* t.cancel(): the thread is asked to stop, the way abortScript asks a script
 * to stop: something is raised in it rather than the thread torn down. */
PyObject *CPythonInstThreads::ThreadCancel(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.cancel", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "thread is gone");
		return NULL;
	}
	/* the number of a thread that has ended may be another thread's by now */
	if (!T->started || T->finished)
		Py_RETURN_NONE;
	/* a thread that has not begun to run does not run its code */
	if (!T->alive)
	{
		T->cancel_pending = true;
		Py_RETURN_NONE;
	}

	if (PyThreadState_SetAsyncExc(T->thread_ident, PyExc_SystemExit) == 0)
		printf("[CPythonInstThreads::%s] no thread to cancel\n", __func__);
	Py_RETURN_NONE;
}

PyObject *CPythonInstThreads::ThreadDetach(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.detach", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "thread is gone");
		return NULL;
	}
	/* the thread runs detached from the start; this is what join() and the
	   end of the object go by */
	if (T->started)
		T->detached = true;
	Py_RETURN_NONE;
}

PyObject *CPythonInstThreads::ThreadAlive(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.alive", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL)
		Py_RETURN_NONE;

	return PyBool_FromLong(T->alive ? 1 : 0);
}

PyObject *CPythonInstThreads::ThreadStarted(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.started", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL)
		Py_RETURN_NONE;

	return PyBool_FromLong(T->started ? 1 : 0);
}

PyObject *CPythonInstThreads::ThreadDetached(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.detached", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL)
		Py_RETURN_NONE;

	return PyBool_FromLong(T->detached ? 1 : 0);
}

PyObject *CPythonInstThreads::ThreadJoinable(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.joinable", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL)
		Py_RETURN_NONE;

	return PyBool_FromLong(T->joinable ? 1 : 0);
}

/* t.setLogger(func) */
PyObject *CPythonInstThreads::ThreadSetLogger(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "logger", NULL };
	PyObject *logger = NULL;
	CPyThread *T = threadOf(self);

	if (T == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "thread is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "O", (char **)kwlist, &logger))
		return NULL;

	Py_XINCREF(logger);
	Py_XDECREF(T->logger);
	T->logger = logger;
	Py_RETURN_NONE;
}

/* t.result(): what the code left in 'result' */
PyObject *CPythonInstThreads::ThreadResult(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("threads.result", args, kwds))
		return NULL;

	CPyThread *T = threadOf(self);
	if (T == NULL || T->result == NULL)
		Py_RETURN_NONE;

	Py_INCREF(T->result);
	return T->result;
}

bool CPythonInstThreads::ThreadsRegister(PyObject *module)
{
	static PyMethodDef thread_methods[] =
	{
		PY_METHODDEF("start",     CPythonInstThreads::ThreadStart),
		PY_METHODDEF("join",      CPythonInstThreads::ThreadJoin),
		PY_METHODDEF("cancel",    CPythonInstThreads::ThreadCancel),
		PY_METHODDEF("detach",    CPythonInstThreads::ThreadDetach),
		PY_METHODDEF("alive",     CPythonInstThreads::ThreadAlive),
		PY_METHODDEF("started",   CPythonInstThreads::ThreadStarted),
		PY_METHODDEF("detached",  CPythonInstThreads::ThreadDetached),
		PY_METHODDEF("joinable",  CPythonInstThreads::ThreadJoinable),
		PY_METHODDEF("setLogger", CPythonInstThreads::ThreadSetLogger),
		/* the spelling llthreads uses, so that a script carried over from it
		   is left as it is */
		PY_METHODDEF("set_logger", CPythonInstThreads::ThreadSetLogger),
		PY_METHODDEF("result",    CPythonInstThreads::ThreadResult),
		{ NULL, NULL, 0, NULL }
	};

	static PyMethodDef module_methods[] =
	{
		PY_METHODDEF("new", CPythonInstThreads::ThreadNewModule),
		{ NULL, NULL, 0, NULL }
	};

	static PyType_Slot thread_slots[] =
	{
		{ Py_tp_new, (void *)CPythonInstThreads::ThreadNew },
		{ Py_tp_dealloc, (void *)CPythonInstThreads::ThreadDelete },
		{ Py_tp_methods, (void *)thread_methods },
		{ Py_tp_alloc, (void *)PyType_GenericAlloc },
		{ Py_tp_free, (void *)PyObject_Free },
		{ Py_tp_doc, (void *)"a thread that runs a piece of code" },
		{ 0, NULL }
	};

	static PyType_Spec thread_spec =
	{
		"neutrino.threads.threads",
		sizeof(PyThreadObject),
		0,
		Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
		thread_slots
	};

	static PyModuleDef module_def =
	{
		PyModuleDef_HEAD_INIT,
		"neutrino.threads",
		"threads",
		-1,
		module_methods,
		NULL, NULL, NULL, NULL
	};

	PyObject *sub = PyModule_Create(&module_def);
	if (sub == NULL)
	{
		PyErr_Clear();
		return false;
	}

	thread_type = (PyTypeObject *)PyType_FromSpec(&thread_spec);
	if (thread_type == NULL)
	{
		PyErr_Clear();
		Py_DECREF(sub);
		return false;
	}
	if (PyModule_AddObject(sub, "threads", (PyObject *)thread_type) < 0)
	{
		PyErr_Clear();
		Py_DECREF((PyObject *)thread_type);
		thread_type = NULL;
		Py_DECREF(sub);
		return false;
	}

	return PythonInstAddSubmodule(module, "threads", sub);
}


