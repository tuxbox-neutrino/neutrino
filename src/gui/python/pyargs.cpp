/*
 * python binding: reading the arguments of a call, the text of a message, and
 * the end a script asked for with sys.exit()
 *
 * What is here uses nothing but the interpreter, so that it can be linked
 * on its own.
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

/* A value read as a number. A key of a call that holds no number counts as
 * not given, as a field of a Lua table that holds none, so a lookup clears
 * the error; a positional argument is the call's own, and its error stays
 * for the caller to hand on. */
static bool pyToLong(PyObject *item, long &value, bool keep_error)
{
	PyObject *num = PyNumber_Long(item);
	if (num == NULL) {
		if (!keep_error)
			PyErr_Clear();
		return false;
	}
	long v = PyLong_AsLong(num);
	Py_DECREF(num);
	if ((v == -1) && PyErr_Occurred()) {
		if (!keep_error)
			PyErr_Clear();
		return false;
	}
	value = v;
	return true;
}

static bool pyToUnsigned(PyObject *item, unsigned long &value, bool keep_error)
{
	PyObject *num = PyNumber_Long(item);
	if (num == NULL) {
		if (!keep_error)
			PyErr_Clear();
		return false;
	}
	unsigned long v = PyLong_AsUnsignedLong(num);
	Py_DECREF(num);
	if (v == (unsigned long)-1 && PyErr_Occurred()) {
		if (!keep_error)
			PyErr_Clear();
		return false;
	}
	value = v;
	return true;
}

/* An argument a call is short of: the caller counted wrong. */
static bool pyArgMissing(void)
{
	PyErr_SetString(PyExc_TypeError, "an argument is missing");
	return false;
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

	/* A number or a boolean written where a text is read is taken as its
	 * text, what str() gives. A Lua binding takes a number there as well,
	 * a boolean not. */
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
	return pyToLong(item, value, false);
}

bool pyArgLong(PyObject *item, long &value)
{
	if (item == NULL)
		return pyArgMissing();
	return pyToLong(item, value, true);
}

/* A colour, a mask and the like are unsigned where a coordinate is not, so a
 * value above LONG_MAX is one of those rather than an error: the Lua
 * bindings read them with luaL_checkunsigned. A float is read as its
 * integer part. */
bool pyArgUnsigned(PyObject *item, unsigned long &value)
{
	if (item == NULL)
		return pyArgMissing();
	return pyToUnsigned(item, value, true);
}

bool pyArgString(PyObject *item, std::string &value)
{
	if (item == NULL)
		return pyArgMissing();
	if (!PyUnicode_Check(item)) {
		PyErr_Format(PyExc_TypeError, "expected str, got %.100s", Py_TYPE(item)->tp_name);
		return false;
	}
	Py_ssize_t len = 0;
	const char *s = PyUnicode_AsUTF8AndSize(item, &len);
	if (s == NULL)
		return false;
	value.assign(s, (size_t)len);
	return true;
}

bool pyLookupUnsigned(PyObject *kw, const char *what, unsigned long &value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	return pyToUnsigned(item, value, false);
}

/* A boolean, or an int read as its truth value, so that a flag written
 * pin=1 as in a Lua table counts. A script that wrote the old strings is
 * answered by pyLookupBoolCompat. */
bool pyLookupBool(PyObject *kw, const char *what, bool &value)
{
	PyObject *item = pyLookupKey(kw, what);
	if (item == NULL)
		return false;
	if (!PyLong_Check(item))
		return false;
	int truth = PyObject_IsTrue(item);
	if (truth < 0) {
		PyErr_Clear();
		return false;
	}
	value = (truth == 1);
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

CPyCallArgs::CPyCallArgs(const char *func, PyObject *args, PyObject *kw, const char *const names[])
	: dict(NULL), own(false), is_ok(false)
{
	Py_ssize_t given = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	Py_ssize_t known = 0;
	while (names[known] != NULL)
		known++;

	if (given == 0)
	{
		dict = pyHaveKeywords(kw) ? kw : NULL;
		is_ok = true;
		return;
	}
	if (given > known)
	{
		if (known == 0)
			PyErr_Format(PyExc_TypeError, "%s() takes no positional arguments", func);
		else
			PyErr_Format(PyExc_TypeError, "%s() takes at most %zd positional arguments (%zd given)",
				func, known, given);
		return;
	}

	dict = pyHaveKeywords(kw) ? PyDict_Copy(kw) : PyDict_New();
	if (dict == NULL)
		return;
	own = true;

	for (Py_ssize_t i = 0; i < given; i++)
	{
		if (PyDict_GetItemString(dict, names[i]) != NULL)
		{
			PyErr_Format(PyExc_TypeError, "%s() got multiple values for argument '%s'",
				func, names[i]);
			return;
		}
		if (PyDict_SetItemString(dict, names[i], PyTuple_GET_ITEM(args, i)) < 0)
			return;
	}
	is_ok = true;
}

CPyCallArgs::~CPyCallArgs()
{
	if (own)
		Py_XDECREF(dict);
}

bool pyNoArgs(const char *func, PyObject *args, PyObject *kw)
{
	Py_ssize_t given = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	if (given > 0)
	{
		PyErr_Format(PyExc_TypeError, "%s() takes no arguments (%zd given)", func, given);
		return false;
	}
	return pyNoKeywords(func, kw);
}

bool pyNoKeywords(const char *func, PyObject *kw)
{
	if (pyHaveKeywords(kw) && PyDict_Size(kw) > 0)
	{
		PyErr_Format(PyExc_TypeError, "%s() takes no keyword arguments", func);
		return false;
	}
	return true;
}

PyObject *pyMessage(const std::string &text)
{
	return PyUnicode_DecodeUTF8(text.data(), (Py_ssize_t)text.size(), "backslashreplace");
}

int pyScriptExit(PyObject *exc, std::string &message)
{
	message.clear();
	PyObject *code = PyObject_GetAttrString(exc, "code");
	if (code == NULL) {
		PyErr_Clear();
		return PY_EXIT_OK;
	}

	if (code == Py_None) {
		Py_DECREF(code);
		return PY_EXIT_OK;
	}

	int end = PY_EXIT_MESSAGE;
	PyObject *text = NULL;
	if (PyLong_Check(code)) {
		/* The number the int holds, read past any __int__ of a subclass
		 * as Python reads it: True is 1. */
		PyObject *number = PyNumber_Index(code);
		long status = (number != NULL) ? PyLong_AsLong(number) : -1;
		if (status == -1 && PyErr_Occurred()) {
			/* past the range of a long: no 0 either */
			PyErr_Clear();
			status = 1;
		}
		end = (status == 0) ? PY_EXIT_OK : PY_EXIT_FAILED;
		if (number != NULL) {
			/* Python refuses the decimal text of an int past its limit
			 * on digits; the hexadecimal one has no such limit. */
			text = PyObject_Str(number);
			if (text == NULL) {
				PyErr_Clear();
				text = PyNumber_ToBase(number, 16);
			}
			Py_DECREF(number);
		}
	} else
		text = PyObject_Str(code);

	if (text != NULL) {
		/* A character UTF-8 cannot carry, a lone surrogate, is written as
		 * its escape, as Python writes the code to stderr. A NUL is
		 * written as \x00: the message goes on as a C string, and over
		 * the client socket, where a NUL ends a field. */
		PyObject *bytes = PyUnicode_AsEncodedString(text, "utf-8", "backslashreplace");
		if (bytes != NULL) {
			const char *b = PyBytes_AS_STRING(bytes);
			Py_ssize_t n = PyBytes_GET_SIZE(bytes);
			for (Py_ssize_t i = 0; i < n; i++) {
				if (b[i] == '\0')
					message += "\\x00";
				else
					message += b[i];
			}
			Py_DECREF(bytes);
		}
		Py_DECREF(text);
	}
	PyErr_Clear();
	Py_DECREF(code);
	return end;
}
