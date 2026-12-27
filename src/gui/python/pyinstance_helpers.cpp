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
#include "py_cc_window.h"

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
#include <scriptapi/script_ui.h>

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

/* has_shadow of a window or a text, as the Lua bindings read it there: a
 * number is the shadow mode itself, CC["SHADOW_ON"] or the sides and
 * corners of the shadow ORed together; a boolean switches the full shadow
 * on or off, and the old strings read as pyLookupBoolCompat reads them. */
bool pyLookupShadowMode(PyObject *kw, const char *what, int &mode)
{
	PyObject *item = NULL;
	if (pyLookupObject(kw, what, &item) && !PyBool_Check(item) &&
	    (PyLong_Check(item) || PyFloat_Check(item)))
	{
		long v = 0;
		if (!pyArgLong(item, v))
		{
			PyErr_Clear();
			return false;
		}
		mode = (int)v;
		return true;
	}

	bool on = false;
	if (!pyLookupBoolCompat(kw, what, on))
		return false;
	mode = on ? CC_SHADOW_ON : CC_SHADOW_OFF;
	return true;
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


/* A parent that is no cwindow raises TypeError, as the Lua bindings raise
 * an error for a parent that is not the userdata of one. The form and its
 * owner come out of the capsule the window hands on; a cwindow that has no
 * body hands on None, which gives no form. */
bool pyLookupParentForm(PyObject *kw, const char *what, CComponentsForm **form, PyObject **owner)
{
	*form = NULL;
	*owner = NULL;

	PyObject *item = NULL;
	if (!pyLookupObject(kw, what, &item))
		return true;

	if (!CPythonInstCCWindow::isWindow(item))
	{
		PyErr_Format(PyExc_TypeError, "%s: a cwindow expected, not %.100s",
			what, Py_TYPE(item)->tp_name);
		return false;
	}

	PyObject *capsule = PyObject_GetAttrString(item, PY_FORM_ATTRIBUTE);
	if (capsule == NULL)
		return false;
	if (capsule == Py_None)
	{
		Py_DECREF(capsule);
		return true;
	}

	CComponentsForm *body = NULL;
	PyObject *holder = NULL;
	if (PyCapsule_IsValid(capsule, PY_FORM_CAPSULE))
	{
		body = (CComponentsForm *)PyCapsule_GetPointer(capsule, PY_FORM_CAPSULE);
		holder = (PyObject *)PyCapsule_GetContext(capsule);
	}
	if (body == NULL || holder == NULL)
	{
		PyErr_Clear();
		Py_DECREF(capsule);
		PyErr_Format(PyExc_TypeError, "%s: a cwindow expected, not %.100s",
			what, Py_TYPE(item)->tp_name);
		return false;
	}

	Py_INCREF(holder);
	Py_DECREF(capsule);
	*form = body;
	*owner = holder;
	return true;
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
	ScriptUi::open();
	if (title != NULL)
		DisplayErrorMessage(msg, std::string(title));
	else
		DisplayErrorMessage(msg);
	ScriptUi::close();
	if (take)
		PyGILState_Release(gstate);
}
