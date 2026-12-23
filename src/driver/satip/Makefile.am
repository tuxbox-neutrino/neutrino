AM_CXXFLAGS = -fno-rtti -fno-exceptions -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS
AM_CPPFLAGS = -D_FILE_OFFSET_BITS=64

AM_CPPFLAGS += \
	-I$(top_builddir) \
	-I$(top_srcdir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/connection \
	-I$(top_srcdir)/lib/libconfigfile \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/include \
	@AVFORMAT_CFLAGS@ \
	@AVUTIL_CFLAGS@ \
	@FREETYPE_CFLAGS@ \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@SIGC_CFLAGS@

noinst_LIBRARIES = libneutrino_driver_satip.a

libneutrino_driver_satip_a_SOURCES = \
	satipaccess.cpp \
	satipask.cpp \
	satipbackend.cpp \
	satipconf.cpp \
	satipdesc.cpp \
	satipfiles.cpp \
	satipfind.cpp \
	satiplist.cpp \
	satipmatch.cpp \
	satipnet.cpp \
	satipquery.cpp \
	satiprtp.cpp \
	satiprtsp.cpp \
	satipserver.cpp \
	satipsession.cpp \
	satipsignal.cpp \
	satipsource.cpp \
	satipssdp.cpp \
	satipstream.cpp \
	satipuse.cpp \
	satipuse_real.cpp \
	satipwatch.cpp
