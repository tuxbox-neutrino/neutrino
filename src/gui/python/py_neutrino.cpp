/*
 * python neutrino window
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

#include "py_neutrino.h"
#include "py_video.h"

#include <config.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include <global.h>
#include <system/debug.h>
#include <system/settings.h>
#include <system/helpers.h>
#include <gui/color_custom.h>
#include <gui/components/cc.h>
#include <gui/movieplayer.h>
#include <driver/fontrenderer.h>
#include <driver/neutrinofonts.h>
#include <driver/pictureviewer/pictureviewer.h>
#include <driver/rcinput.h>
#include <neutrino.h>

#include "pyinstance.h"

/* a colour a script names as one of the box own */
#include "../scriptapi/script_color.h"

extern CPictureViewer *g_PicViewer;

typedef struct
{
	PyObject_HEAD
	CPyWindowData *d;
} PyWindowObject;

static PyTypeObject *window_type = NULL;

CPythonInstNeutrino *CPythonInstNeutrino::getInstance()
{
	static CPythonInstNeutrino *PythonInstNeutrino = NULL;

	if (!PythonInstNeutrino)
		PythonInstNeutrino = new CPythonInstNeutrino();
	return PythonInstNeutrino;
}

static CPyWindowData *windowOf(PyObject *self)
{
	PyWindowObject *o = (PyWindowObject *)self;
	return o->d;
}

/* The font a call names: a number into the box's own fonts, or one of this
 * window's dynamic fonts where the call said so. found is false where there
 * is no such font, and where the font is no number, with the error set. */
Font *CPythonInstNeutrino::fontFromArgs(PyObject *self, PyObject *args, Py_ssize_t index,
		bool isDynFont, bool &found)
{
	found = true;
	CPyWindowData *W = windowOf(self);
	if (W == NULL || args == NULL || PyTuple_GET_SIZE(args) <= index)
	{
		found = false;
		return NULL;
	}

	PyObject *item = PyTuple_GET_ITEM(args, index);
	long value = PyLong_AsLong(item);
	if (value == -1 && PyErr_Occurred())
	{
		/* not a number: the error stays for the caller to hand on */
		found = false;
		return NULL;
	}

	return ScriptNeutrino::FontOf(W->fontmap, value, isDynFont, found);
}

/* neutrino.new(x=SCREEN["OFF_X"], y=SCREEN["OFF_Y"],
 *	w=SCREEN["END_X"] - x, h=SCREEN["END_Y"] - y) */
PyObject *CPythonInstNeutrino::WindowNew(PyTypeObject *type, PyObject *args, PyObject *kwds)
{
	long x = g_settings.screen_StartX;
	long y = g_settings.screen_StartY;
	long w = g_settings.screen_EndX - x;
	long h = g_settings.screen_EndY - y;
	Py_ssize_t count = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;

	if (count > 0 && !pyArgLong(PyTuple_GET_ITEM(args, 0), x))
		return NULL;
	if (count > 1 && !pyArgLong(PyTuple_GET_ITEM(args, 1), y))
		return NULL;
	if (count > 2 && !pyArgLong(PyTuple_GET_ITEM(args, 2), w))
		return NULL;
	if (count > 3 && !pyArgLong(PyTuple_GET_ITEM(args, 3), h))
		return NULL;

	pyLookupInt(kwds, "x", x);
	pyLookupInt(kwds, "y", y);
	pyLookupInt(kwds, "w", w);
	pyLookupInt(kwds, "h", h);

	PyWindowObject *self = (PyWindowObject *)type->tp_alloc(type, 0);
	if (self == NULL)
	{
		return NULL;
	}

	self->d = new CPyWindowData();
	self->d->fbwin = new CFBWindow((int)x, (int)y, (int)w, (int)h);
	self->d->rcinput = g_RCInput;
	return (PyObject *)self;
}

PyObject *CPythonInstNeutrino::WindowNewModule(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (window_type == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "neutrino.window is not registered");
		return NULL;
	}
	return WindowNew(window_type, args, kwds);
}

/* What the Lua binding does when its window goes: the screens it saved and
 * the fonts it made are let go of, and a movie that was left playing behind
 * the script is taken up again. */
void CPythonInstNeutrino::WindowDelete(PyObject *self)
{
	PyWindowObject *o = (PyWindowObject *)self;
	CPyWindowData *W = o->d;

	if (W != NULL)
	{
		/* The Lua binding also rezaps the channel where no movie was taken
		 * up again and the video is blank. This binding does not, so the
		 * answer of WindowDrop() goes unused: a script that blanks the
		 * video shows it again itself, with video.setBlank(False) or
		 * video.channelRezap(). */
		/* while a play of a script runs, as where a thread drops a window
		 * during the play's info function, the box is not restored under
		 * it: the end of the script does that, or the end of the play
		 * where no script runs by then */
		ScriptNeutrino::WindowDrop(W->fbwin, W->rcinput, W->screenmap, W->fontmap,
				!CPythonInstVideo::playerInUse());
		delete W;
	}
	o->d = NULL;
	Py_TYPE(self)->tp_free(self);
}

/* w.GetInput(timeout=0): the key and its data. Both are the unsigned
 * numbers Neutrino hands on, so a key equals its RC constant, and a wait
 * that ran out equals RC["timeout"]. */
PyObject *CPythonInstNeutrino::GetInput(PyObject *self, PyObject *args, PyObject *kwds)
{
	CPyWindowData *W = windowOf(self);
	long timeout = 0;
	neutrino_msg_t msg;
	neutrino_msg_data_t data;

	if (W == NULL || W->fbwin == NULL || W->rcinput == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (args != NULL && PyTuple_GET_SIZE(args) > 0)
	{
		if (!pyArgLong(PyTuple_GET_ITEM(args, 0), timeout))
			return NULL;
	}
	pyLookupInt(kwds, "timeout", timeout);

	msg = CRCInput::RC_timeout;
	data = 0;
	{
		/* One thread at a time reads the remote. A wait of 0 only looks
		 * for a key, so it does not wait for the remote either. */
		CPyRemote remote(timeout != 0);
		if (remote.held())
		{
			/* the other threads of the script run on while this one waits */
			Py_BEGIN_ALLOW_THREADS
			ScriptNeutrino::WaitInput(W->rcinput, (int)timeout, msg, data);
			Py_END_ALLOW_THREADS
			/* what the box does with a bigger message may draw, as the
			 * other threads may, so it is done with the interpreter held */
			ScriptNeutrino::PassInput(msg, data);
		}
	}

	return Py_BuildValue("(kk)", (unsigned long)msg, (unsigned long)data);
}

/* w.Blit(): the Lua binding answers nothing here, and neither does this. */
PyObject *CPythonInstNeutrino::Blit(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("Blit", args, kwds))
		return NULL;

	Py_RETURN_NONE;
}

PyObject *CPythonInstNeutrino::GetLanguage(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("GetLanguage", args, kwds))
		return NULL;

	// copied under the lock: a script can run on a thread of its own
	const std::string lang = settingsText(g_settings.language);
	return PyUnicode_FromStringAndSize(lang.c_str(), (Py_ssize_t)lang.length());
}

/* w.PaintBox(x, y, w, h, color, radius=0, corner=...): corner is a sum of
 * CORNER["TOP_LEFT"], ["TOP_RIGHT"], ["BOTTOM_LEFT"] and ["BOTTOM_RIGHT"],
 * all four where it is left out. */
PyObject *CPythonInstNeutrino::PaintBox(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "x", "y", "w", "h", "color", "radius", "corner", NULL };
	CPyWindowData *W = windowOf(self);
	int x = 0, y = 0, w = 0, h = 0, radius = 0, corner = CORNER_ALL;
	unsigned long c = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiik|ii", (char **)kwlist, &x, &y, &w, &h, &c, &radius, &corner))
		return NULL;

	ScriptNeutrino::PaintBox(W->fbwin, x, y, w, h, c, radius, corner);

	Py_RETURN_NONE;
}

/* w.paintHLineRel(x, dx, y, color) */
PyObject *CPythonInstNeutrino::PaintHLineRel(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "x", "dx", "y", "color", NULL };
	CPyWindowData *W = windowOf(self);
	int x = 0, dx = 0, y = 0;
	unsigned long c = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiik", (char **)kwlist, &x, &dx, &y, &c))
		return NULL;

	ScriptNeutrino::PaintHLineRel(W->fbwin, x, dx, y, c);

	Py_RETURN_NONE;
}

/* w.paintVLineRel(x, y, dy, color) */
PyObject *CPythonInstNeutrino::PaintVLineRel(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "x", "y", "dy", "color", NULL };
	CPyWindowData *W = windowOf(self);
	int x = 0, y = 0, dy = 0;
	unsigned long c = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiik", (char **)kwlist, &x, &y, &dy, &c))
		return NULL;

	ScriptNeutrino::PaintVLineRel(W->fbwin, x, y, dy, c);

	Py_RETURN_NONE;
}


/* w.RenderString(font, text, x, y[, color, w, boxh, center]), and with a
 * True in front of the font number where it names a dynamic font of this
 * window. Answers the width the text takes, as the Lua binding answers. */
PyObject *CPythonInstNeutrino::RenderString(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoKeywords("RenderString", kwds))
		return NULL;

	CPyWindowData *W = windowOf(self);
	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}

	Py_ssize_t numargs = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	Py_ssize_t step = 0;
	bool isDynFont = false;

	if (numargs > 0 && PyBool_Check(PyTuple_GET_ITEM(args, 0)))
	{
		isDynFont = (PyTuple_GET_ITEM(args, 0) == Py_True);
		step = 1;
	}
	/* True or False in front of the font is one argument more */
	if (numargs < 4 + step)
	{
		PyErr_SetString(PyExc_TypeError, "RenderString() takes a font, a text, an x and a y");
		return NULL;
	}

	bool found = true;
	Font *font = fontFromArgs(self, args, step, isDynFont, found);
	if (!found)
	{
		if (PyErr_Occurred())
			return NULL;
		return PyLong_FromLong(0); /* no font found */
	}

	std::string text = "";
	long x = 0, y = 0, w = 0, boxh = 0, center = 0;
	unsigned long c = COL_MENUCONTENT_TEXT;

	/* The Lua binding counts from its own first argument, which is the
	 * window; the window is the method here, so every index it names after
	 * the font is one further along than the argument tuple goes. */
	if (!pyArgString(PyTuple_GET_ITEM(args, 1 + step), text) ||
	    !pyArgLong(PyTuple_GET_ITEM(args, 2 + step), x) ||
	    !pyArgLong(PyTuple_GET_ITEM(args, 3 + step), y))
	{
		PyErr_SetString(PyExc_TypeError, "RenderString() takes a text, an x and a y");
		return NULL;
	}
	bool sized = false;
	if (numargs > 4 + step && !pyArgUnsigned(PyTuple_GET_ITEM(args, 4 + step), c))
		return NULL;
	if (numargs > 5 + step)
	{
		if (!pyArgLong(PyTuple_GET_ITEM(args, 5 + step), w))
			return NULL;
		sized = true;
	}
	if (numargs > 6 + step && !pyArgLong(PyTuple_GET_ITEM(args, 6 + step), boxh))
		return NULL;
	if (numargs > 7 + step && !pyArgLong(PyTuple_GET_ITEM(args, 7 + step), center))
		return NULL;

	ScriptNeutrino::RenderText params;
	params.x = (int)x;
	params.y = (int)y;
	params.w = (int)w;
	params.boxh = (int)boxh;
	params.center = (int)center;
	params.color = c;
	params.sized = sized;

	return PyLong_FromLong(ScriptNeutrino::RenderString(W->fbwin, font, text, params));
}

/* w.getRenderWidth(font, text), with the same True in front of a dynamic
 * font number. */
PyObject *CPythonInstNeutrino::GetRenderWidth(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoKeywords("getRenderWidth", kwds))
		return NULL;

	CPyWindowData *W = windowOf(self);
	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}

	Py_ssize_t numargs = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	Py_ssize_t step = 0;
	bool isDynFont = false;

	if (numargs > 0 && PyBool_Check(PyTuple_GET_ITEM(args, 0)))
	{
		isDynFont = (PyTuple_GET_ITEM(args, 0) == Py_True);
		step = 1;
	}
	/* True or False in front of the font is one argument more */
	if (numargs < 2 + step)
	{
		PyErr_SetString(PyExc_TypeError, "getRenderWidth() takes a font and a text");
		return NULL;
	}

	bool found = true;
	Font *font = fontFromArgs(self, args, step, isDynFont, found);
	if (!found)
	{
		if (PyErr_Occurred())
			return NULL;
		return PyLong_FromLong(0); /* no font found */
	}

	std::string text = "";
	if (!pyArgString(PyTuple_GET_ITEM(args, 1 + step), text))
	{
		PyErr_SetString(PyExc_TypeError, "getRenderWidth() takes a text");
		return NULL;
	}

	return PyLong_FromLong((long)font->getRenderWidth(text));
}

/* w.FontHeight(font), with the same True in front of a dynamic font. */
PyObject *CPythonInstNeutrino::FontHeight(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoKeywords("FontHeight", kwds))
		return NULL;

	CPyWindowData *W = windowOf(self);
	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}

	Py_ssize_t numargs = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	Py_ssize_t step = 0;
	bool isDynFont = false;

	if (numargs < 1)
	{
		PyErr_SetString(PyExc_TypeError, "FontHeight() takes a font");
		return NULL;
	}
	if (PyBool_Check(PyTuple_GET_ITEM(args, 0)))
	{
		isDynFont = (PyTuple_GET_ITEM(args, 0) == Py_True);
		step = 1;
	}

	bool found = true;
	Font *font = fontFromArgs(self, args, step, isDynFont, found);
	if (!found)
	{
		if (PyErr_Occurred())
			return NULL;
		return PyLong_FromLong(0); /* no font found */
	}

	return PyLong_FromLong((long)font->getHeight());
}

/* w.getDynFont(dx, dy[, text, style]): the number of a font this window
 * makes, and whether it could be made, as the Lua binding answers two
 * values. */
PyObject *CPythonInstNeutrino::GetDynFont(PyObject *self, PyObject *args, PyObject *kwds)
{
	if (!pyNoKeywords("getDynFont", kwds))
		return NULL;

	CPyWindowData *W = windowOf(self);
	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}

	Py_ssize_t numargs = (args != NULL) ? PyTuple_GET_SIZE(args) : 0;
	if (numargs < 2)
	{
		printf("CPythonInstNeutrino::%s: not enough arguments (%d, expected 2)\n", __func__, (int)numargs);
		PyErr_SetString(PyExc_TypeError, "getDynFont() takes a width and a height");
		return NULL;
	}

	long dx = 0, dy = 0, style = CNeutrinoFonts::FONT_STYLE_REGULAR;
	std::string text = "";

	if (!pyArgLong(PyTuple_GET_ITEM(args, 0), dx))
	{
		PyErr_SetString(PyExc_TypeError, "getDynFont() takes a width");
		return NULL;
	}
	if (!pyArgLong(PyTuple_GET_ITEM(args, 1), dy))
	{
		PyErr_SetString(PyExc_TypeError, "getDynFont() takes a height");
		return NULL;
	}
	if (numargs > 2 && !pyArgString(PyTuple_GET_ITEM(args, 2), text))
		return NULL;
	if (numargs > 3 && !pyArgLong(PyTuple_GET_ITEM(args, 3), style))
		return NULL;

	ScriptNeutrino::DynFontStatus status = ScriptNeutrino::DynFontOk;
	Font *f = ScriptNeutrino::GetDynFont((int)dx, (int)dy, (int)W->fontmap.size(),
			text, (int)style, status);
	if (f == NULL)
		return Py_BuildValue("(Oi)", Py_None, (int)status);

	long id = (long)W->fontmap.size() + 1;
	W->fontmap.insert(pyfontmap_pair_t(id, f));

	return Py_BuildValue("(ii)", (int)id, (int)ScriptNeutrino::DynFontOk);
}

/* w.PaintIcon(fname, x, y, h, o) */
PyObject *CPythonInstNeutrino::PaintIcon(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "fname", "x", "y", "h", "o", NULL };
	CPyWindowData *W = windowOf(self);
	const char *fname = "";
	int x = 0, y = 0, h = 0, o = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "siiii", (char **)kwlist, &fname, &x, &y, &h, &o))
		return NULL;

	W->fbwin->paintIcon(fname, x, y, h, (unsigned int)o);
	Py_RETURN_NONE;
}

/* w.DisplayImage(fname, x, y, w, h, trans=0) */
PyObject *CPythonInstNeutrino::DisplayImage(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "fname", "x", "y", "w", "h", "trans", NULL };
	CPyWindowData *W = windowOf(self);
	const char *fname = "";
	int x = 0, y = 0, w = 0, h = 0, trans = 0;

	if (W == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "siiii|i", (char **)kwlist, &fname, &x, &y, &w, &h, &trans))
		return NULL;

	g_PicViewer->DisplayImage(fname, x, y, w, h, trans);
	Py_RETURN_NONE;
}

/* w.GetSize(fname): the width and the height of the picture, as the Lua
 * binding answers two values. */
PyObject *CPythonInstNeutrino::GetSize(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "fname", NULL };
	CPyWindowData *W = windowOf(self);
	const char *fname = "";
	int w = 0, h = 0;

	if (W == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "s", (char **)kwlist, &fname))
		return NULL;

	g_PicViewer->getSize(fname, &w, &h);
	return Py_BuildValue("(ii)", w, h);
}

/* w.saveScreen(x, y, w, h): the number the screen is kept under. */
PyObject *CPythonInstNeutrino::SaveScreen(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "x", "y", "w", "h", NULL };
	CPyWindowData *W = windowOf(self);
	int x = 0, y = 0, w = 0, h = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiii", (char **)kwlist, &x, &y, &w, &h))
		return NULL;

	long id = ScriptNeutrino::ScreenSave(W->fbwin, W->screenmap, x, y, w, h);

	return PyLong_FromLong(id);
}

/* w.restoreScreen(x, y, w, h, id, del), where del can be written delete=
 * as well: del is a keyword of Python, which a call can give only by
 * position or as **{"del": ...}. */
PyObject *CPythonInstNeutrino::RestoreScreen(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "x", "y", "w", "h", "id", "del", NULL };
	CPyWindowData *W = windowOf(self);
	int x = 0, y = 0, w = 0, h = 0;
	long id = 0;
	int del = 0;
	fb_pixel_t *buf = NULL;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	PyObject *renamed = NULL;
	PyObject *delete_arg = pyHaveKeywords(kwds) ? PyDict_GetItemString(kwds, "delete") : NULL;
	if (delete_arg != NULL)
	{
		if (PyDict_GetItemString(kwds, "del") != NULL)
		{
			PyErr_SetString(PyExc_TypeError, "restoreScreen() takes del or delete, not both");
			return NULL;
		}
		renamed = PyDict_Copy(kwds);
		if (renamed == NULL)
			return NULL;
		if (PyDict_SetItemString(renamed, "del", delete_arg) < 0 ||
		    PyDict_DelItemString(renamed, "delete") < 0)
		{
			Py_DECREF(renamed);
			return NULL;
		}
		kwds = renamed;
	}
	int parsed = PyArg_ParseTupleAndKeywords(args, kwds, "iiiilp", (char **)kwlist, &x, &y, &w, &h, &id, &del);
	Py_XDECREF(renamed);
	if (!parsed)
		return NULL;

	buf = ScriptNeutrino::ScreenTake(W->screenmap, id, del ? true : false);
	if (buf != NULL)
		W->fbwin->restoreScreen(x, y, w, h, buf, del ? true : false);

	Py_RETURN_NONE;
}

/* w.deleteSavedScreen(id) */
PyObject *CPythonInstNeutrino::DeleteSavedScreen(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "id", NULL };
	CPyWindowData *W = windowOf(self);
	long id = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "l", (char **)kwlist, &id))
		return NULL;

	ScriptNeutrino::ScreenDrop(W->screenmap, id);

	Py_RETURN_NONE;
}

/* w.scale2Res(value) */
PyObject *CPythonInstNeutrino::Scale2Res(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "value", NULL };
	CPyWindowData *W = windowOf(self);
	int value = 0;

	if (W == NULL || W->fbwin == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "window is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "i", (char **)kwlist, &value))
		return NULL;

	return PyLong_FromLong(CFrameBuffer::getInstance()->scale2Res(value));
}


/* The class goes on the module a script imports itself, under the name
 * 'window', with a function 'new' beside it, so that both
 *
 *	from neutrino import window, new
 *	w = window()
 *	w = new()
 *
 * answer, the second being the shape the Lua binding has. */
bool CPythonInstNeutrino::NeutrinoRegister(PyObject *module)
{
	static PyMethodDef window_methods[] =
	{
		PY_METHODDEF("GetInput",           CPythonInstNeutrino::GetInput),
		PY_METHODDEF("Blit",               CPythonInstNeutrino::Blit),
		PY_METHODDEF("GetLanguage",        CPythonInstNeutrino::GetLanguage),
		PY_METHODDEF("PaintBox",           CPythonInstNeutrino::PaintBox),
		PY_METHODDEF("paintHLineRel",      CPythonInstNeutrino::PaintHLineRel),
		PY_METHODDEF("paintVLineRel",      CPythonInstNeutrino::PaintVLineRel),
		PY_METHODDEF("RenderString",       CPythonInstNeutrino::RenderString),
		PY_METHODDEF("getRenderWidth",     CPythonInstNeutrino::GetRenderWidth),
		PY_METHODDEF("FontHeight",         CPythonInstNeutrino::FontHeight),
		PY_METHODDEF("getDynFont",         CPythonInstNeutrino::GetDynFont),
		PY_METHODDEF("PaintIcon",          CPythonInstNeutrino::PaintIcon),
		PY_METHODDEF("DisplayImage",       CPythonInstNeutrino::DisplayImage),
		PY_METHODDEF("GetSize",            CPythonInstNeutrino::GetSize),
		PY_METHODDEF("saveScreen",         CPythonInstNeutrino::SaveScreen),
		PY_METHODDEF("restoreScreen",      CPythonInstNeutrino::RestoreScreen),
		PY_METHODDEF("deleteSavedScreen",  CPythonInstNeutrino::DeleteSavedScreen),
		PY_METHODDEF("scale2Res",          CPythonInstNeutrino::Scale2Res),
		{ NULL, NULL, 0, NULL }
	};

	static PyMethodDef new_def =
	{
		"new",
		(PyCFunction)(void (*)(void))CPythonInstNeutrino::WindowNewModule,
		METH_VARARGS | METH_KEYWORDS,
		"a window of the API, drawn into and read from"
	};

	static PyType_Slot window_slots[] =
	{
		{ Py_tp_new, (void *)CPythonInstNeutrino::WindowNew },
		{ Py_tp_dealloc, (void *)CPythonInstNeutrino::WindowDelete },
		{ Py_tp_methods, (void *)window_methods },
		{ Py_tp_alloc, (void *)PyType_GenericAlloc },
		{ Py_tp_free, (void *)PyObject_Free },
		{ Py_tp_doc, (void *)"a window of the API, drawn into and read from" },
		{ 0, NULL }
	};

	static PyType_Spec window_spec =
	{
		"neutrino.window",
		sizeof(PyWindowObject),
		0,
		Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
		window_slots
	};

	if (module == NULL)
		return false;

	window_type = (PyTypeObject *)PyType_FromSpec(&window_spec);
	if (window_type == NULL)
	{
		PyErr_Clear();
		return false;
	}
	if (PyModule_AddObject(module, "window", (PyObject *)window_type) < 0)
	{
		PyErr_Clear();
		Py_DECREF((PyObject *)window_type);
		window_type = NULL;
		return false;
	}

	PyObject *new_function = PyCFunction_New(&new_def, NULL);
	if (new_function == NULL)
	{
		PyErr_Clear();
		return false;
	}
	if (PyModule_AddObject(module, "new", new_function) < 0)
	{
		PyErr_Clear();
		Py_DECREF(new_function);
		return false;
	}

	return true;
}

