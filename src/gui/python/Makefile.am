AM_CPPFLAGS = -fno-rtti -D__STDC_FORMAT_MACROS

AM_CPPFLAGS += \
	-I$(top_builddir) \
	-I$(top_srcdir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/libconfigfile \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/include \
	@AVFORMAT_CFLAGS@ \
	@CURL_CFLAGS@ \
	@FREETYPE_CFLAGS@ \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@PYTHON_CFLAGS@ \
	@SIGC_CFLAGS@

noinst_LIBRARIES = libneutrino_gui_python.a

libneutrino_gui_python_a_SOURCES = \
	pyinstance.cpp \
	pyargs.cpp \
	pyinstance_helpers.cpp \
	py_cc_header.cpp \
	py_cc_picture.cpp \
	py_cc_signalbox.cpp \
	py_cc_text.cpp \
	py_cc_window.cpp \
	py_configfile.cpp \
	py_coverflow.cpp \
	py_curl.cpp \
	py_filehelpers.cpp \
	py_hint.cpp \
	py_hintbox.cpp \
	py_hourglass.cpp \
	py_messagebox.cpp \
	py_misc.cpp \
	py_menue.cpp \
	py_neutrino.cpp \
	py_progresswindow.cpp \
	py_stringinput.cpp \
	py_threads.cpp \
	py_video.cpp
