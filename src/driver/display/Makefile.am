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
	@CURL_CFLAGS@ \
	@FREETYPE_CFLAGS@ \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@SIGC_CFLAGS@

noinst_LIBRARIES = libneutrino_driver_display.a

# one of the display drivers, chosen as src/driver/display.h chooses
# their headers
if BOXTYPE_CST
libneutrino_driver_display_a_SOURCES = \
	vfd.cpp
else
if ENABLE_LCD
libneutrino_driver_display_a_SOURCES = \
	lcdd.cpp
else
libneutrino_driver_display_a_SOURCES = \
	simple_display.cpp
endif
endif
