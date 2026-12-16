/*
 * test_pyargs.cpp - tests for reading the arguments of a call of the
 * Python binding
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * A call is built here the way the interpreter hands it to a method: a
 * tuple of what was given by position and a dict of the keywords, or NULL
 * for none. The interpreter runs without signal handlers of its own, so
 * that it does not take SIGINT from the suite.
 */

/* Python.h before every standard header, see pyinstance_helpers.h */
#include <gui/python/pyinstance_helpers.h>

#include "support/catch.hpp"

#include <string>

namespace
{

void interpreter()
{
	if (!Py_IsInitialized())
		Py_InitializeEx(0);
}

/* The message of the error the last call set, which is then cleared;
 * "" for none. */
std::string takeError(PyObject *type)
{
	if (!PyErr_Occurred())
		return "";
	if (!PyErr_ExceptionMatches(type))
	{
		PyErr_Clear();
		return "<other error>";
	}
	PyObject *t = NULL, *v = NULL, *tb = NULL;
	PyErr_Fetch(&t, &v, &tb);
	std::string msg = "<no message>";
	PyObject *s = (v != NULL) ? PyObject_Str(v) : NULL;
	if (s != NULL)
	{
		const char *c = PyUnicode_AsUTF8(s);
		if (c != NULL)
			msg = c;
		Py_DECREF(s);
	}
	PyErr_Clear();
	Py_XDECREF(t);
	Py_XDECREF(v);
	Py_XDECREF(tb);
	return msg;
}

const char *const kill_names[] = { "color_bg", "corner_radius", NULL };
const char *const text_names[] = { "text", "mode", "font_text", NULL };
const char *const no_names[] = { NULL };

} // namespace

TEST_CASE("a call without positional arguments reads its keywords as they are", "[python][pyargs]")
{
	interpreter();
	PyObject *args = PyTuple_New(0);
	PyObject *kw = Py_BuildValue("{s:i}", "corner_radius", 4);

	CPyCallArgs call("ctext.kill", args, kw, kill_names);
	REQUIRE(call.ok());
	CHECK(call.kw() == kw);

	CPyCallArgs none("ctext.kill", args, NULL, kill_names);
	REQUIRE(none.ok());
	CHECK(none.kw() == NULL);

	Py_DECREF(kw);
	Py_DECREF(args);
}

TEST_CASE("positional arguments are read under the names in their order", "[python][pyargs]")
{
	interpreter();
	PyObject *args = Py_BuildValue("(si)", "hello", 2);

	CPyCallArgs call("ctext.setText", args, NULL, text_names);
	REQUIRE(call.ok());
	std::string text;
	long mode = 0, font = -1;
	CHECK(pyLookupString(call.kw(), "text", text));
	CHECK(text == "hello");
	CHECK(pyLookupInt(call.kw(), "mode", mode));
	CHECK(mode == 2);
	CHECK_FALSE(pyLookupInt(call.kw(), "font_text", font));
	CHECK(font == -1);

	Py_DECREF(args);
}

TEST_CASE("positional arguments and keywords are read together", "[python][pyargs]")
{
	interpreter();
	PyObject *args = Py_BuildValue("(s)", "hello");
	PyObject *kw = Py_BuildValue("{s:i,s:i}", "font_text", 3, "unknown", 1);

	CPyCallArgs call("ctext.setText", args, kw, text_names);
	REQUIRE(call.ok());
	std::string text;
	long font = 0, unknown = 0;
	CHECK(pyLookupString(call.kw(), "text", text));
	CHECK(text == "hello");
	CHECK(pyLookupInt(call.kw(), "font_text", font));
	CHECK(font == 3);
	/* a keyword the call does not read stays, as a field of a Lua table */
	CHECK(pyLookupInt(call.kw(), "unknown", unknown));
	/* the dict the caller handed is not changed */
	CHECK(PyDict_Size(kw) == 2);
	CHECK(PyDict_GetItemString(kw, "text") == NULL);

	Py_DECREF(kw);
	Py_DECREF(args);
}

TEST_CASE("more positional arguments than names raise TypeError", "[python][pyargs]")
{
	interpreter();
	PyObject *args = Py_BuildValue("(iii)", 1, 2, 3);

	CPyCallArgs call("ctext.kill", args, NULL, kill_names);
	CHECK_FALSE(call.ok());
	CHECK(takeError(PyExc_TypeError) ==
		"ctext.kill() takes at most 2 positional arguments (3 given)");

	CPyCallArgs none("cwindow.paintHeader", args, NULL, no_names);
	CHECK_FALSE(none.ok());
	CHECK(takeError(PyExc_TypeError) == "cwindow.paintHeader() takes no positional arguments");

	Py_DECREF(args);
}

TEST_CASE("a name given by position and as a keyword raises TypeError", "[python][pyargs]")
{
	interpreter();
	PyObject *args = Py_BuildValue("(s)", "hello");
	PyObject *kw = Py_BuildValue("{s:s}", "text", "again");

	CPyCallArgs call("ctext.setText", args, kw, text_names);
	CHECK_FALSE(call.ok());
	CHECK(takeError(PyExc_TypeError) == "ctext.setText() got multiple values for argument 'text'");

	Py_DECREF(kw);
	Py_DECREF(args);
}

TEST_CASE("a call that takes no arguments refuses every one", "[python][pyargs]")
{
	interpreter();
	PyObject *empty = PyTuple_New(0);
	PyObject *one = Py_BuildValue("(i)", 1);
	PyObject *kw = Py_BuildValue("{s:i}", "x", 1);
	PyObject *nokw = PyDict_New();

	CHECK(pyNoArgs("menu.exec", empty, NULL));
	CHECK(pyNoArgs("menu.exec", empty, nokw));
	CHECK(takeError(PyExc_TypeError) == "");

	CHECK_FALSE(pyNoArgs("menu.exec", one, NULL));
	CHECK(takeError(PyExc_TypeError) == "menu.exec() takes no arguments (1 given)");

	CHECK_FALSE(pyNoArgs("menu.exec", empty, kw));
	CHECK(takeError(PyExc_TypeError) == "menu.exec() takes no keyword arguments");

	CHECK(pyNoKeywords("RenderString", NULL));
	CHECK(pyNoKeywords("RenderString", nokw));
	CHECK_FALSE(pyNoKeywords("RenderString", kw));
	CHECK(takeError(PyExc_TypeError) == "RenderString() takes no keyword arguments");

	Py_DECREF(nokw);
	Py_DECREF(kw);
	Py_DECREF(one);
	Py_DECREF(empty);
}

TEST_CASE("a flag counts an int as its truth value", "[python][pyargs]")
{
	interpreter();
	PyObject *kw = Py_BuildValue("{s:i,s:i,s:O,s:s,s:d}", "pin", 1, "off", 0, "on", Py_True,
		"text", "true", "real", 1.0);
	bool v = false;

	CHECK(pyLookupBool(kw, "pin", v));
	CHECK(v);
	v = true;
	CHECK(pyLookupBool(kw, "off", v));
	CHECK_FALSE(v);
	v = false;
	CHECK(pyLookupBool(kw, "on", v));
	CHECK(v);
	/* a text and a float are no flag; the text is pyLookupBoolCompat's */
	v = false;
	CHECK_FALSE(pyLookupBool(kw, "text", v));
	CHECK_FALSE(pyLookupBool(kw, "real", v));
	CHECK_FALSE(v);
	CHECK(takeError(PyExc_Exception) == "");

	Py_DECREF(kw);
}

TEST_CASE("an unsigned value takes a float with its integer part", "[python][pyargs]")
{
	interpreter();
	PyObject *kw = Py_BuildValue("{s:d,s:k,s:i,s:s,s:s,s:d}", "prog", 50.7, "color", 0xff112233UL,
		"negative", -1, "text", "x", "digits", "12", "small", -0.5);
	unsigned long v = 0;

	CHECK(pyLookupUnsigned(kw, "prog", v));
	CHECK(v == 50);
	CHECK(pyLookupUnsigned(kw, "color", v));
	CHECK(v == 0xff112233UL);
	/* int() of the value: a text of digits is its number, -0.5 is 0 */
	CHECK(pyLookupUnsigned(kw, "digits", v));
	CHECK(v == 12);
	CHECK(pyLookupUnsigned(kw, "small", v));
	CHECK(v == 0);
	v = 7;
	CHECK_FALSE(pyLookupUnsigned(kw, "negative", v));
	CHECK_FALSE(pyLookupUnsigned(kw, "text", v));
	CHECK(v == 7);
	CHECK(takeError(PyExc_Exception) == "");

	Py_DECREF(kw);
}
