/*
 * python instance helper functions
 *
 * The bindings in this directory answer a Python script where the ones in
 * src/gui/lua answer a Lua script, and they are read the same way: what the
 * Lua bindings look up in the table a call was handed, these look up in the
 * keyword arguments of the call, so a key left out and a keyword left out
 * read the same. The notices a script gets for writing something obsolete
 * are the ones the Lua bindings print, out of the same locale strings.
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

#ifndef _PYINSTANCEHELPERS_H
#define _PYINSTANCEHELPERS_H

/* Python.h has to be read before the standard headers: it sets the feature
 * macros those are then read under. PY_SSIZE_T_CLEAN makes the length of a
 * '#' format a Py_ssize_t; Python 3.10 to 3.12 raise SystemError for such a
 * format without it. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <string>

#define PY_DEBUG printf

/* The name a script sees its own module under, the counterpart of the
 * LUA_CLASSNAME the Lua bindings register under. */
#define PY_CLASSNAME        "neutrino"
#define PY_VIDEO_CLASSNAME  "video"
#define PY_MISC_CLASSNAME   "misc"
#define PY_CURL_CLASSNAME   "curl"
#define PY_HEADER_CLASSNAME "header"
#define PY_FILEHELPER_CLASSNAME "filehelpers"

#define PY_WIKI "https://wiki.tuxbox-neutrino.org/wiki"

/* the magic color that tells us we are using one of the palette colors */
/* The colour a script names as one of the box's own is resolved in the script
 * API, where the constant it carries is: see script_color.h. */

/* The statuses the curl binding answers with, the ones the Lua binding
 * answers with: they are the codes of the download in the script API, which
 * is scriptapi/script_curl.h - ScriptCurl::OK and the four that follow it. */
#define PY_CURL_OK              ScriptCurl::OK
#define PY_CURL_ERR_HANDLE      ScriptCurl::ERR_HANDLE
#define PY_CURL_ERR_NO_URL      ScriptCurl::ERR_NO_URL
#define PY_CURL_ERR_CREATE_FILE ScriptCurl::ERR_CREATE_FILE
#define PY_CURL_ERR_CURL        ScriptCurl::ERR_CURL

/* A method of a binding, taking the arguments of the call and its keywords
 * the way the Lua bindings take a table and a list of arguments. */
#define PY_METHODDEF(name, func) \
	{ name, (PyCFunction)(void (*)(void))(func), METH_VARARGS | METH_KEYWORDS, NULL }

/* The **kwargs of a call, as the Lua bindings see the table of a call. A
 * call that was given none is handed as NULL, which every lookup answers
 * with "not there". */
/* A binding object that stands for an OSD container hands its form on
 * through this attribute, so that another binding can take the object as
 * its parent, the way a Lua binding hands on its userdata. The capsule
 * holds that object as its context for as long as the capsule lives, so
 * the form cannot go while someone keeps the capsule. */
#define PY_FORM_ATTRIBUTE "_cc_form"
#define PY_FORM_CAPSULE   "neutrino.cc_form"

bool pyHaveKeywords(PyObject *kw);

bool pyLookupString(PyObject *kw, const char *what, std::string &value);
bool pyLookupInt(PyObject *kw, const char *what, long &value);
bool pyLookupUnsigned(PyObject *kw, const char *what, unsigned long &value);

/* Reads one value as a number, the way a positional argument of a call is
 * read, which is what the Lua bindings' luaL_checkint does. Where the
 * answer is false an exception is set, which the caller hands on by
 * returning NULL or clears where it goes on without the value. */
bool pyArgLong(PyObject *item, long &value);
bool pyArgUnsigned(PyObject *item, unsigned long &value);

/* The same for a text, which has to be a str. */
bool pyArgString(PyObject *item, std::string &value);
bool pyLookupBool(PyObject *kw, const char *what, bool &value);
bool pyLookupObject(PyObject *kw, const char *what, PyObject **value);
bool pyLookupList(PyObject *kw, const char *what, PyObject **value);

/* The same, for a key that used to be written as a string ("true", "1",
 * "yes"), which the Lua bindings still take and report. */
bool pyLookupBoolCompat(PyObject *kw, const char *what, bool &value);

/* has_shadow of a window or a text: a number is the shadow mode, a
 * boolean or an old string the full shadow or none. */
bool pyLookupShadowMode(PyObject *kw, const char *what, int &mode);

/* The arguments of a call that reads its parameters by name, as a Lua
 * binding reads the fields of a table: what the call was given by position
 * is put under the names, in the order names lists them, beside its
 * keywords. More positional arguments than names, or a name given both by
 * position and as a keyword, raise TypeError and leave ok() false. A
 * keyword the call does not read is kept as it is, as a field the Lua
 * binding does not read. kw() is valid while the object and the call's
 * own arguments live. */
class CPyCallArgs
{
	public:
		CPyCallArgs(const char *func, PyObject *args, PyObject *kw, const char *const names[]);
		~CPyCallArgs();
		bool ok() const { return is_ok; }
		PyObject *kw() const { return dict; }

	private:
		CPyCallArgs(const CPyCallArgs &);
		CPyCallArgs &operator=(const CPyCallArgs &);

		PyObject *dict;
		bool own;
		bool is_ok;
};

/* A message as a str for the script. It may name a file whose name is not
 * UTF-8; such a byte is written as its escape, \xe4 for one, so that the
 * script gets the message and no UnicodeDecodeError in its place. */
PyObject *pyMessage(const std::string &text);

/* How a script ended that raised SystemExit, read as Python reads the code
 * of sys.exit(): None or 0 is a normal end, another int a failure, and
 * anything else a failure with a message. message is set to the number an
 * int holds, True as 1, in decimal, or in hexadecimal past the digits
 * Python writes in decimal, to the text of any other code, a character
 * UTF-8 cannot carry written as its escape and a NUL as \x00, and left
 * empty for None. */
enum
{
	PY_EXIT_OK,
	PY_EXIT_FAILED,
	PY_EXIT_MESSAGE
};
int pyScriptExit(PyObject *exc, std::string &message);

/* A call that takes no arguments raises TypeError for any it is given,
 * keywords included, and answers false then. */
bool pyNoArgs(const char *func, PyObject *args, PyObject *kw);
/* A call that takes its arguments by position only, the same for keywords. */
bool pyNoKeywords(const char *func, PyObject *kw);

void pyParamBoolDeprecated(const char *val);
void pyParamDeprecated(const char *oldParam, const char *newParam);
void pyFunctionDeprecated(const char *oldFunc, const char *newFunc);
void pyObsoleteHideParameter(void);


class CComponentsForm;

/* The OSD form a binding object stands for, handed on so that another
 * binding can take the object as its parent, where a Lua binding hands on
 * its userdata. form is NULL where the key is missing or None, and where
 * the object is a cwindow without a body. With a form, owner is set to a
 * new reference to the object the form belongs to, the one its capsule
 * holds, and to NULL without one: the owner deletes the widgets in its
 * form when it goes, so a widget holds the owner until it is deleted
 * itself and drops the reference after that. Any other object raises
 * TypeError, and the answer is false then. */
bool pyLookupParentForm(PyObject *kw, const char *what, CComponentsForm **form, PyObject **owner);

/* Where the running script stands, "file:line", as the Lua bindings name
 * it for a notice. Answers "" when there is nothing to name. */
std::string pyScriptWhere(void);

/* The remote control, which one thread at a time reads. GetInput() holds it
 * while it waits for a key and lets the interpreter go meanwhile, so that
 * the other threads of a script run on. A dialog that reads the keys holds
 * it as well but keeps the interpreter, since a thread running beside the
 * dialog could draw into it.
 *
 * It is handed on in the order it was asked for, and the thread that holds
 * it can take it again. A thread never waits for it while it holds the
 * interpreter: the interpreter is let go first and taken again once the
 * remote is held. */
class CPyRemote
{
	public:
		/* Takes the remote for the calling thread. With wait false it is
		 * taken only where that needs no wait, and held() tells. */
		explicit CPyRemote(bool wait = true);
		~CPyRemote();
		bool held() const { return is_held; }

		/* A thread that waits for another one without the interpreter
		 * lets go of the remote meanwhile, since the other one may wait
		 * for it: suspend() lets go of it altogether and answers how
		 * often it was held, resume() takes it again as often. */
		static int suspend(void);
		static void resume(int depth);

	private:
		bool is_held;
};

/* Lives while Python code of the script runs from inside a dialog, such as
 * the callable of a menu row: the remote is let go of until the end of the
 * scope, so that the code can wait for another thread of the script that
 * reads the keys, and is taken again with the interpreter let go. */
class CPyRemoteLetGo
{
	public:
		CPyRemoteLetGo();
		~CPyRemoteLetGo();

	private:
		int depth;
};

/* An error message of a script, shown with the remote and the interpreter
 * held. Like any dialog of a script it takes away the hint its caller may
 * show. Without a title it bears the one the box gives an error. */
void pyShowError(const char *msg, const char *title = NULL);

#endif // _PYINSTANCEHELPERS_H
