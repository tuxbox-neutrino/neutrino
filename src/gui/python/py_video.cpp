/*
 * python video functions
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

#include "py_video.h"

#include <config.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include <global.h>
#include <system/debug.h>
#include <system/helpers.h>
#include <gui/movieplayer.h>
#include <gui/widget/msgbox.h>
#include <driver/framebuffer.h>
#include <video_hal.h>
#include <neutrino.h>

#include <scriptapi/script_video.h>

#include "pyinstance.h"

extern cVideo *videoDecoder;

typedef struct
{
	PyObject_HEAD
	CPyVideo *d;
} PyVideoObject;

static PyTypeObject *video_type = NULL;

CPythonInstVideo *CPythonInstVideo::getInstance()
{
	static CPythonInstVideo *PythonInstVideo = NULL;

	if (!PythonInstVideo)
		PythonInstVideo = new CPythonInstVideo();
	return PythonInstVideo;
}

static CPyVideo *videoOf(PyObject *self)
{
	PyVideoObject *o = (PyVideoObject *)self;
	return o->d;
}

PyObject *CPythonInstVideo::VideoNew(PyTypeObject *type, PyObject *args, PyObject *kwds)
{
	if ((args != NULL && PyTuple_GET_SIZE(args) > 0) || (kwds != NULL && PyDict_Size(kwds) > 0))
	{
		PyErr_SetString(PyExc_TypeError, "video.new() takes no arguments");
		return NULL;
	}

	PyVideoObject *self = (PyVideoObject *)type->tp_alloc(type, 0);
	if (self == NULL)
	{
		return NULL;
	}
	self->d = new CPyVideo();
	return (PyObject *)self;
}

PyObject *CPythonInstVideo::VideoNewModule(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (video_type == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "video is not registered");
		return NULL;
	}
	return VideoNew(video_type, args, kwds);
}

void CPythonInstVideo::VideoDelete(PyObject *self)
{
	PyVideoObject *o = (PyVideoObject *)self;
	delete o->d;
	o->d = NULL;
	Py_TYPE(self)->tp_free(self);
}

/* v.setBlank(enable=True) */
PyObject *CPythonInstVideo::SetBlank(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "enable", NULL };
	int enable = 1;

	if (!PyArg_ParseTupleAndKeywords(args, kwds, "|p", (char **)kwlist, &enable))
		return NULL;

	videoDecoder->setBlank(enable ? true : false);
	Py_RETURN_NONE;
}

/* v.ShowPicture(fname) */
PyObject *CPythonInstVideo::ShowPicture(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "fname", NULL };
	const char *fname = "";

	if (!PyArg_ParseTupleAndKeywords(args, kwds, "s", (char **)kwlist, &fname))
		return NULL;

	CFrameBuffer::getInstance()->showFrame(fname);
	Py_RETURN_NONE;
}

PyObject *CPythonInstVideo::StopPicture(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("video.StopPicture", args, kwds))
		return NULL;

	CFrameBuffer::getInstance()->stopFrame();
	Py_RETURN_NONE;
}

/* v.setInfoFunc(func): the callable the player reports the picture to. */
PyObject *CPythonInstVideo::SetInfoFunc(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "func", NULL };
	PyObject *func = NULL;
	CPyVideo *D = videoOf(self);

	if (D == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "video is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "O", (char **)kwlist, &func))
		return NULL;

	Py_XINCREF(func);
	Py_XDECREF(D->infoFunc);
	D->infoFunc = func;
	Py_RETURN_NONE;
}

/* The player calls this while a script's play runs. */
bool CPythonInstVideo::execPythonInfoFunc(PyObject *video, int xres, int yres, int aspectRatio, int framerate)
{
	if (video == NULL)
		return false;

	/* the function is read with the interpreter held and held on to while
	   it runs, since another thread of the script may set another one
	   meanwhile */
	PyGILState_STATE gstate = PyGILState_Ensure();
	PyVideoObject *o = (PyVideoObject *)video;
	PyObject *func = (o->d != NULL) ? o->d->infoFunc : NULL;
	if (func == NULL || func == Py_None)
	{
		PyGILState_Release(gstate);
		return false;
	}
	Py_INCREF(func);

	CPyRemoteLetGo letgo;
	bool ok = true;
	PyObject *res = PyObject_CallFunction(func, "iiii", xres, yres, aspectRatio, framerate);
	if (res == NULL)
	{
		PyObject *type = NULL, *value = NULL, *traceback = NULL;
		PyErr_Fetch(&type, &value, &traceback);
		PyErr_NormalizeException(&type, &value, &traceback);
		char msg[1024];
		std::string what = "NULL";
		if (value != NULL)
		{
			PyObject *str = PyObject_Str(value);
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
		snprintf(msg, sizeof(msg) - 1, "[CPythonInstVideo::%s] error running the info function: %s", __func__, what.c_str());
		fprintf(stderr, "%s\n", msg);
		pyShowError(msg);
		Py_XDECREF(type);
		Py_XDECREF(value);
		Py_XDECREF(traceback);
		ok = false;
	}
	else
		Py_DECREF(res);

	Py_DECREF(func);
	PyGILState_Release(gstate);
	return ok;
}

/* Whether a play of a script runs, and how many scripts run; read and set
 * with the interpreter held. */
static bool player_in_use = false;
static int scripts_running = 0;

bool CPythonInstVideo::playerInUse(void)
{
	return player_in_use;
}

void CPythonInstVideo::scriptBegins(void)
{
	scripts_running++;
}

/* The box is not restored under a play that still runs, as where the
 * script ends during the info function of a play of one of its threads:
 * the end of another script does it then, or the play itself where no
 * script runs by the time it ends. */
void CPythonInstVideo::scriptEnds(void)
{
	scripts_running--;
	if (!player_in_use)
		ScriptVideo::restoreAfterScript();
}

/* The info function of a script is a python object, so the player is told
 * here; the play itself stands in the script API. */
class CPyPlayHook : public ScriptVideo::PlayHook
{
	public:
		PyObject *video;
		bool haveFunc;
		CPyPlayHook(PyObject *_video, bool _haveFunc) : video(_video), haveFunc(_haveFunc) {}
		void infoFunc(bool on)
		{
			if (on)
			{
				if (haveFunc)
					CMoviePlayerGui::getInstance().setPythonInfoFunc(video, true);
			}
			else
				CMoviePlayerGui::getInstance().setPythonInfoFunc(NULL, false);
		}
};

/* v.PlayFile(title, file, info1="", info2="", file2=""), answering the key
 * the play ended on, as the Lua binding answers. */
PyObject *CPythonInstVideo::PlayFile(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "title", "file", "info1", "info2", "file2", NULL };
	const char *p_title = "", *p_file = "", *p_info1 = "", *p_info2 = "", *p_file2 = "";
	std::string title, file, info1, info2, file2;
	CPyVideo *D = videoOf(self);

	if (D == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "video is gone");
		return NULL;
	}
	/* "s" hands back a const char * into the argument, so it is taken as one
	 * and the strings are made from it: parsed straight into a std::string,
	 * the pointer lands where the string keeps its own data and the string's
	 * destructor then frees the argument's buffer. */
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "ss|sss", (char **)kwlist, &p_title, &p_file, &p_info1, &p_info2, &p_file2))
		return NULL;
	title = p_title, file = p_file, info1 = p_info1, info2 = p_info2, file2 = p_file2;

	printf("CPythonInstVideo::%s: title %s file %s\n", __func__, title.c_str(), file.c_str());

	int ret = 0;
	{
		/* The player reads the keys and keeps the interpreter. Whether
		 * there is an info function is read once the remote is held: a
		 * thread that waits for it lets the interpreter go meanwhile. */
		CPyRemote remote;
		/* The box has one player. The info function of a play lets go of
		 * the remote and may let go of the interpreter, so another thread
		 * of the script, or the function itself, could start a second play
		 * on the player the first one still runs on; that is refused. */
		if (player_in_use)
		{
			PyErr_SetString(PyExc_RuntimeError, "the player is in use");
			return NULL;
		}
		player_in_use = true;
		bool haveFunc = (D->infoFunc != NULL && D->infoFunc != Py_None);
		CPyPlayHook hook((PyObject *)self, haveFunc);
		ret = ScriptVideo::playFile(D->singlePlay, title, file, info1, info2, file2, &hook, D->live, D->programmes);
		player_in_use = false;
		/* a play that outlasts the scripts, as one of a thread whose
		   script has ended, does what the end of the script did not */
		if (scripts_running == 0)
			ScriptVideo::restoreAfterScript();
	}
	if (D->infoFunc != NULL && D->infoFunc != Py_None)
		Py_CLEAR(D->infoFunc);

	return PyLong_FromLong(ret);
}

/* v.zapitStopPlayBack(stop=True) */
PyObject *CPythonInstVideo::ZapitStopPlayBack(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "stop", NULL };
	int stop = 1;

	if (!PyArg_ParseTupleAndKeywords(args, kwds, "|p", (char **)kwlist, &stop))
		return NULL;

	ScriptVideo::stopPlayBack(stop ? true : false);
	Py_RETURN_NONE;
}

PyObject *CPythonInstVideo::ChannelRezap(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("video.channelRezap", args, kwds))
		return NULL;

	ScriptVideo::channelRezap();
	Py_RETURN_NONE;
}

/* v.createChannelIDfromUrl(url): the channel id of the url, as the text the
 * Lua binding answers. */
PyObject *CPythonInstVideo::CreateChannelIDfromUrl(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "url", NULL };
	const char *url = "";

	if (!PyArg_ParseTupleAndKeywords(args, kwds, "s", (char **)kwlist, &url))
		return NULL;
	if (!*url)
		Py_RETURN_NONE;

	return PyUnicode_FromString(ScriptVideo::channelIdOfUrl(url).c_str());
}

PyObject *CPythonInstVideo::GetNeutrinoMode(PyObject * /*self*/, PyObject *args, PyObject *kwds)
{
	if (!pyNoArgs("video.getNeutrinoMode", args, kwds))
		return NULL;

	return PyLong_FromLong((long)CNeutrinoApp::getInstance()->getMode());
}

/* v.setSinglePlay(mode=True) */
PyObject *CPythonInstVideo::SetSinglePlay(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "mode", NULL };
	int mode = 1;
	CPyVideo *D = videoOf(self);

	if (D == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "video is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "|p", (char **)kwlist, &mode))
		return NULL;

	D->singlePlay = (mode != 0);
	Py_RETURN_NONE;
}

/* v.setLive(mode=True, start=0, end=0, programmes=None): the plays that
   follow are of a live stream, with the times of its programme or a
   schedule [(start, end, title), ...]; see ScriptVideo in
   scriptapi/script_video.h for all of it */
PyObject *CPythonInstVideo::SetLive(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *kwlist[] = { "mode", "start", "end", "programmes", NULL };
	int mode = 1;
	long long start = 0, end = 0;
	PyObject *programmes = NULL;
	CPyVideo *D = videoOf(self);

	if (D == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "video is gone");
		return NULL;
	}
	if (!PyArg_ParseTupleAndKeywords(args, kwds, "|pLLO", (char **)kwlist, &mode, &start, &end, &programmes))
		return NULL;

	std::vector<ScriptVideo::Programme> schedule;
	if (mode && programmes != NULL && programmes != Py_None)
	{
		PyObject *seq = PySequence_Fast(programmes, "programmes must be a list of (start, end, title)");
		if (seq == NULL)
			return NULL;
		Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
		for (Py_ssize_t i = 0; i < n; i++)
		{
			PyObject *item = PySequence_Tuple(PySequence_Fast_GET_ITEM(seq, i));
			if (item == NULL)
			{
				Py_DECREF(seq);
				return NULL;
			}
			long long s = 0, e = 0;
			const char *title = NULL;
			/* title points into a string the tuple may hold alone */
			int ok = PyArg_ParseTuple(item, "LL|z", &s, &e, &title);
			if (!ok)
			{
				Py_DECREF(item);
				Py_DECREF(seq);
				return NULL;
			}
			ScriptVideo::Programme p;
			p.start = (time_t)s;
			p.end = (time_t)e;
			if (title)
				p.title = title;
			Py_DECREF(item);
			schedule.push_back(p);
		}
		Py_DECREF(seq);
	}
	else if (mode && start > 0 && end > start)
	{
		ScriptVideo::Programme p;
		p.start = (time_t)start;
		p.end = (time_t)end;
		schedule.push_back(p);
	}

	D->live = (mode != 0);
	D->programmes = schedule;
	Py_RETURN_NONE;
}

/* v.Screenshot(name="screenshot", osd=True, video=True): a picture of the
 * screen in /tmp/<name>.png, as the Lua binding takes it, and whether it
 * was written. The name is a name and not a path: the script API refuses
 * one that is empty or holds a '/' or a control byte, and the names of the
 * box's own pictures (screenshotNameOk()). The interpreter is
 * let go while the picture is taken, which waits for the frame buffer and
 * the encoder. */
PyObject *CPythonInstVideo::Screenshot(PyObject *self, PyObject *args, PyObject *kwds)
{
	static const char *const names[] = { "name", "osd", "video", NULL };
	CPyCallArgs call("video.Screenshot", args, kwds, names);
	if (!call.ok())
		return NULL;
	kwds = call.kw();

	CPyVideo *D = videoOf(self);
	if (D == NULL)
	{
		PyErr_SetString(PyExc_RuntimeError, "video is gone");
		return NULL;
	}

	std::string name = "screenshot";
	bool osd = true;
	bool video = true;
	pyLookupString(kwds, "name", name);
	pyLookupBool(kwds, "osd", osd);
	pyLookupBool(kwds, "video", video);

	bool written = false;
	Py_BEGIN_ALLOW_THREADS
	written = ScriptVideo::screenshot(name, osd, video);
	Py_END_ALLOW_THREADS
	if (!written)
		printf("CPythonInstVideo::%s: Error\n", __func__);
	return PyBool_FromLong(written ? 1 : 0);
}

bool CPythonInstVideo::VideoRegister(PyObject *module)
{
	static PyMethodDef video_methods[] =
	{
		PY_METHODDEF("setBlank",               CPythonInstVideo::SetBlank),
		PY_METHODDEF("ShowPicture",            CPythonInstVideo::ShowPicture),
		PY_METHODDEF("StopPicture",            CPythonInstVideo::StopPicture),
		PY_METHODDEF("PlayFile",               CPythonInstVideo::PlayFile),
		PY_METHODDEF("setInfoFunc",            CPythonInstVideo::SetInfoFunc),
		PY_METHODDEF("zapitStopPlayBack",      CPythonInstVideo::ZapitStopPlayBack),
		PY_METHODDEF("channelRezap",           CPythonInstVideo::ChannelRezap),
		PY_METHODDEF("createChannelIDfromUrl", CPythonInstVideo::CreateChannelIDfromUrl),
		PY_METHODDEF("getNeutrinoMode",        CPythonInstVideo::GetNeutrinoMode),
		PY_METHODDEF("setSinglePlay",          CPythonInstVideo::SetSinglePlay),
		PY_METHODDEF("setLive",                CPythonInstVideo::SetLive),
#ifdef SCREENSHOT
		PY_METHODDEF("Screenshot",             CPythonInstVideo::Screenshot),
#endif
		{ NULL, NULL, 0, NULL }
	};

	static PyMethodDef module_methods[] =
	{
		PY_METHODDEF("new", CPythonInstVideo::VideoNewModule),
		{ NULL, NULL, 0, NULL }
	};

	static PyType_Slot video_slots[] =
	{
		{ Py_tp_new, (void *)CPythonInstVideo::VideoNew },
		{ Py_tp_dealloc, (void *)CPythonInstVideo::VideoDelete },
		{ Py_tp_methods, (void *)video_methods },
		{ Py_tp_alloc, (void *)PyType_GenericAlloc },
		{ Py_tp_free, (void *)PyObject_Free },
		{ Py_tp_doc, (void *)"video functions" },
		{ 0, NULL }
	};

	static PyType_Spec video_spec =
	{
		"neutrino.video.video",
		sizeof(PyVideoObject),
		0,
		Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
		video_slots
	};

	static PyModuleDef module_def =
	{
		PyModuleDef_HEAD_INIT,
		"neutrino.video",
		"video functions",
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

	video_type = (PyTypeObject *)PyType_FromSpec(&video_spec);
	if (video_type == NULL)
	{
		PyErr_Clear();
		Py_DECREF(sub);
		return false;
	}
	if (PyModule_AddObject(sub, "video", (PyObject *)video_type) < 0)
	{
		PyErr_Clear();
		Py_DECREF((PyObject *)video_type);
		video_type = NULL;
		Py_DECREF(sub);
		return false;
	}

	return PythonInstAddSubmodule(module, "video", sub);
}

