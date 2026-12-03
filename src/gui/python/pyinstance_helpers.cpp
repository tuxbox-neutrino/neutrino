/*
 * python instance helper functions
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

#include "pyinstance_helpers.h"
#include "pyinstance.h"

#include <config.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <pthread.h>

#include <global.h>
#include <system/debug.h>
#include <gui/components/cc.h>
#include <gui/widget/msgbox.h>
#include <neutrino.h>
#include <scriptapi/script_color.h>
#include <scriptapi/script_deprecated.h>

bool pyHaveKeywords(PyObject *kw)
{
	return (kw != NULL) && PyDict_Check(kw);
}

/* Borrowed, as the Lua bindings read a field: the item is looked at and
 * used before the call that was handed it returns. */
static PyObject *pyLookupKey(PyObject *kw, const char *what)
{
	if (!pyHaveKeywords(kw))
		return NULL;
	return PyDict_GetItemString(kw, what);
}

static bool pyToLong(PyObject *item, long &value)
{
	PyObject *num = PyNumber_Long(item);
	if (num == NULL) {
		PyErr_Clear();
		return false;
	}
	long v = PyLong_AsLong(num);
	Py_DECREF(num);
	if ((v == -1) && PyErr_Occurred()) {
		PyErr_Clear();
		return false;
	}
	value = v;
	return true;
}


bool pyLookupString(PyObject *kw, const char *what, std::string &value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;

	if (PyUnicode_Check(item)) {
		Py_ssize_t len = 0;
		const char *s = PyUnicode_AsUTF8AndSize(item, &len);
		if (s == NULL) {
			PyErr_Clear();
			return false;
		}
		value.assign(s, (size_t)len);
		return true;
	}

	if (PyBytes_Check(item)) {
		char *s = NULL;
		Py_ssize_t len = 0;
		if (PyBytes_AsStringAndSize(item, &s, &len) < 0) {
			PyErr_Clear();
			return false;
		}
		value.assign(s, (size_t)len);
		return true;
	}

	/* A number or a boolean written where a text is read is the text of
	 * itself, the way a Lua script may put one in a field a binding reads
	 * as a string. */
	if (PyLong_Check(item) || PyFloat_Check(item) || PyBool_Check(item)) {
		PyObject *str = PyObject_Str(item);
		if (str == NULL) {
			PyErr_Clear();
			return false;
		}
		const char *s = PyUnicode_AsUTF8(str);
		if (s == NULL) {
			PyErr_Clear();
			Py_DECREF(str);
			return false;
		}
		value = s;
		Py_DECREF(str);
		return true;
	}

	return false;
}

bool pyLookupInt(PyObject *kw, const char *what, long &value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	return pyToLong(item, value);
}

bool pyArgLong(PyObject *item, long &value)
{
	if (item == NULL)
		return false;
	return pyToLong(item, value);
}

/* A colour, a mask and the like are unsigned where a coordinate is not, so a
 * value above LONG_MAX is one of those rather than an error: the Lua
 * bindings read them with luaL_checkunsigned. */
bool pyArgUnsigned(PyObject *item, unsigned long &value)
{
	if (item == NULL)
		return false;
	unsigned long v = PyLong_AsUnsignedLong(item);
	if (v == (unsigned long)-1 && PyErr_Occurred()) {
		PyErr_Clear();
		return false;
	}
	value = v;
	return true;
}

bool pyArgString(PyObject *item, std::string &value)
{
	if (item == NULL)
		return false;
	if (!PyUnicode_Check(item))
		return false;
	Py_ssize_t len = 0;
	const char *s = PyUnicode_AsUTF8AndSize(item, &len);
	if (s == NULL) {
		PyErr_Clear();
		return false;
	}
	value.assign(s, (size_t)len);
	return true;
}

bool pyLookupUnsigned(PyObject *kw, const char *what, unsigned long &value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	return pyArgUnsigned(item, value);
}

/* Only a boolean, as the Lua bindings read a field they are told is one.
 * A script that wrote the old strings is answered by pyLookupBoolCompat. */
bool pyLookupBool(PyObject *kw, const char *what, bool &value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	if (!PyBool_Check(item))
		return false;
	value = (item == Py_True);
	return true;
}

bool pyLookupObject(PyObject *kw, const char *what, PyObject **value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	if (item == Py_None)
		return false;
	*value = item;
	return true;
}

bool pyLookupList(PyObject *kw, const char *what, PyObject **value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	if (!PyList_Check(item) && !PyTuple_Check(item))
		return false;
	*value = item;
	return true;
}

bool pyLookupBoolCompat(PyObject *kw, const char *what, bool &value)
{
	if (pyLookupBool(kw, what, value))
		return true;

	std::string tmp;
	if (pyLookupString(kw, what, tmp)) {
		pyParamBoolDeprecated(tmp.c_str());
		value = (tmp == "true" || tmp == "1" || tmp == "yes");
		return true;
	}
	return false;
}

/* Where the running script stands, as the Lua bindings name it in a
 * notice: the file of the frame that is calling, and the line in it. */
std::string pyScriptWhere(void)
{
	PyFrameObject *frame = PyEval_GetFrame();	/* borrowed */
	if (frame == NULL)
		return "";

	int line = PyFrame_GetLineNumber(frame);

	PyCodeObject *code = PyFrame_GetCode(frame);	/* new reference */
	if (code == NULL) {
		PyErr_Clear();
		char buf[32];
		snprintf(buf, sizeof(buf), "?:%d", line);
		return buf;
	}

	std::string file = "?";
	PyObject *name = PyObject_GetAttrString((PyObject *)code, "co_filename");
	if (name != NULL) {
		const char *s = PyUnicode_AsUTF8(name);
		if (s != NULL)
			file = s;
		else
			PyErr_Clear();
		Py_DECREF(name);
	} else
		PyErr_Clear();
	Py_DECREF(code);

	char buf[32];
	snprintf(buf, sizeof(buf), ":%d", line);
	return file + buf;
}


/* The form and its owner come out of one capsule, read once: the object kw
 * names may have been handed the capsule by the owner, and a second read
 * of its attribute could give the capsule of another one. A capsule that
 * holds no owner gives no form. */
CComponentsForm *pyLookupParentForm(PyObject *kw, const char *what, PyObject **owner)
{
	*owner = NULL;

	PyObject *item = NULL;
	if (!pyLookupObject(kw, what, &item))
		return NULL;

	PyObject *capsule = PyObject_GetAttrString(item, PY_FORM_ATTRIBUTE);
	if (capsule == NULL)
	{
		PyErr_Clear();
		return NULL;
	}

	CComponentsForm *form = NULL;
	PyObject *holder = NULL;
	if (PyCapsule_CheckExact(capsule))
	{
		form = (CComponentsForm *)PyCapsule_GetPointer(capsule, PY_FORM_CAPSULE);
		if (form != NULL)
			holder = (PyObject *)PyCapsule_GetContext(capsule);
	}
	if (form == NULL || holder == NULL)
	{
		PyErr_Clear();
		Py_DECREF(capsule);
		return NULL;
	}

	Py_INCREF(holder);
	Py_DECREF(capsule);
	*owner = holder;
	return form;
}



/* The notices below say what the Lua bindings say, out of the same locale
 * strings: a script being carried over from one language to the other is
 * told the same things about what to write instead. The sentences stand in
 * the script API, scriptapi/script_deprecated.h. */
void pyParamBoolDeprecated(const char *val)
{
	ScriptDeprecated::paramBool("Python", pyScriptWhere(), val, "True");
}

void pyParamDeprecated(const char *oldParam, const char *newParam)
{
	ScriptDeprecated::param("Python", pyScriptWhere(), oldParam, newParam);
}

void pyFunctionDeprecated(const char *oldFunc, const char *newFunc)
{
	ScriptDeprecated::function("Python", pyScriptWhere(), oldFunc, newFunc);
}

void pyObsoleteHideParameter(void)
{
	ScriptDeprecated::hideParameter("Python", pyScriptWhere());
}

/* The remote. A thread asks for it with a ticket and gets it when its
 * ticket is served, so it is handed on in the order it was asked for. Only
 * the thread that holds it can take it again, and only that one lets go of
 * it. */
static pthread_mutex_t remote_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t remote_cond = PTHREAD_COND_INITIALIZER;
static unsigned long remote_next = 0;		/* the next ticket handed out */
static unsigned long remote_serving = 0;	/* the ticket whose turn it is */
static bool remote_held = false;
static pthread_t remote_owner;
static int remote_depth = 0;

/* Takes the remote without waiting: where this thread holds it already, or
 * where nobody holds it and nobody waits for it. */
static bool remoteTryLock(void)
{
	bool got = false;
	pthread_mutex_lock(&remote_mutex);
	if (remote_held && pthread_equal(remote_owner, pthread_self()))
	{
		remote_depth++;
		got = true;
	}
	else if (!remote_held && remote_next == remote_serving)
	{
		remote_next++;
		remote_held = true;
		remote_owner = pthread_self();
		remote_depth = 1;
		got = true;
	}
	pthread_mutex_unlock(&remote_mutex);
	return got;
}

/* Waits for the remote and takes it depth times. */
static void remoteLock(int depth)
{
	pthread_mutex_lock(&remote_mutex);
	if (remote_held && pthread_equal(remote_owner, pthread_self()))
	{
		remote_depth += depth;
		pthread_mutex_unlock(&remote_mutex);
		return;
	}
	unsigned long ticket = remote_next++;
	while (remote_held || ticket != remote_serving)
		pthread_cond_wait(&remote_cond, &remote_mutex);
	remote_held = true;
	remote_owner = pthread_self();
	remote_depth = depth;
	pthread_mutex_unlock(&remote_mutex);
}

/* Lets go of the remote once, or altogether, and answers how often it was
 * let go of: 0 where this thread does not hold it. */
static int remoteUnlock(bool altogether)
{
	int depth = 0;
	pthread_mutex_lock(&remote_mutex);
	if (remote_held && pthread_equal(remote_owner, pthread_self()))
	{
		depth = altogether ? remote_depth : 1;
		remote_depth -= depth;
		if (remote_depth == 0)
		{
			remote_held = false;
			remote_serving++;
			pthread_cond_broadcast(&remote_cond);
		}
	}
	pthread_mutex_unlock(&remote_mutex);
	return depth;
}

/* Waits for the remote; where the thread holds the interpreter, it lets the
 * interpreter go meanwhile, since the thread that holds the remote may need
 * the interpreter before it can let go of the remote. */
static void remoteLockLettingGo(int depth)
{
	if (PyGILState_Check())
	{
		Py_BEGIN_ALLOW_THREADS
		remoteLock(depth);
		Py_END_ALLOW_THREADS
	}
	else
		remoteLock(depth);
}

CPyRemote::CPyRemote(bool wait) : is_held(false)
{
	if (remoteTryLock())
		is_held = true;
	else if (wait)
	{
		remoteLockLettingGo(1);
		is_held = true;
	}
}

CPyRemote::~CPyRemote()
{
	if (is_held)
		remoteUnlock(false);
}

int CPyRemote::suspend(void)
{
	return remoteUnlock(true);
}

void CPyRemote::resume(int depth)
{
	if (depth > 0)
		remoteLock(depth);
}

CPyRemoteLetGo::CPyRemoteLetGo() : depth(remoteUnlock(true))
{
}

CPyRemoteLetGo::~CPyRemoteLetGo()
{
	if (depth > 0)
		remoteLockLettingGo(depth);
}

void pyShowError(const char *msg, const char *title)
{
	/* the remote first, then the interpreter, as for every dialog of a
	   script: a caller without the interpreter, such as a script whose file
	   cannot be read, takes it here, so that no thread of a script draws
	   beside the message */
	CPyRemote remote;
	/* only a caller without it takes the interpreter: taken and let go of
	   again by a caller that holds it, on a thread whose thread state is
	   being taken down, it would take that state down a second time */
	bool take = PythonInstReady() && !PyGILState_Check();
	PyGILState_STATE gstate = PyGILState_UNLOCKED;
	if (take)
		gstate = PyGILState_Ensure();
	if (title != NULL)
		DisplayErrorMessage(msg, std::string(title));
	else
		DisplayErrorMessage(msg);
	if (take)
		PyGILState_Release(gstate);
}
