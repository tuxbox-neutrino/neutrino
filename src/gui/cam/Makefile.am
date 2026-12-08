AM_CPPFLAGS = -fno-rtti -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS -D_FILE_OFFSET_BITS=64

AM_CPPFLAGS += \
	-I$(top_builddir) \
	-I$(top_srcdir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/connection \
	-I$(top_srcdir)/lib/jsoncpp \
	-I$(top_srcdir)/lib/libconfigfile \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/lib/libnet \
	-I$(top_srcdir)/lib/libupnpclient \
	-I$(top_srcdir)/lib/xmltree \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/include \
	@AVFORMAT_CFLAGS@ \
	@AVUTIL_CFLAGS@ \
	@CURL_CFLAGS@ \
	@FREETYPE_CFLAGS@ \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@PYTHON_CFLAGS@ \
	@SIGC_CFLAGS@

noinst_LIBRARIES = libneutrino_gui_cam.a

libneutrino_gui_cam_a_SOURCES = \
	cam_dialog.cpp \
	cam_menu.cpp \
	cam_mmi.cpp \
	cam_port.cpp \
	cam_sim.cpp \
	cam_text.cpp \
	cam_window.cpp
