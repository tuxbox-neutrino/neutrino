AM_CPPFLAGS = \
	-I$(top_builddir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/include \
	@HWLIB_CFLAGS@

#AM_CPPFLAGS =
AM_CPPFLAGS += -fno-rtti -fno-exceptions -D__STDC_FORMAT_MACROS

noinst_LIBRARIES = libsectionsd.a
libsectionsd_a_SOURCES = \
	debug.cpp \
	dmx.cpp \
	edvbstring.cpp \
	sectionsd.cpp \
	SIevents.cpp \
	SIlanguage.cpp \
	SIsections.cpp \
	SIutils.cpp \
	xmltvtime.cpp \
	xmlutil.cpp
