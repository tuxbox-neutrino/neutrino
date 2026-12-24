SUBDIRS = client

AM_CPPFLAGS = -fno-rtti -fno-exceptions -D__STDC_FORMAT_MACROS

AM_CPPFLAGS += \
	-I$(top_builddir) \
	-I$(top_srcdir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/connection \
	-I$(top_srcdir)/lib/libconfigfile \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/lib/xmltree \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/include \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@SIGC_CFLAGS@

noinst_LIBRARIES = libzapit.a

libzapit_a_SOURCES = \
	bouquets.cpp \
	capmt.cpp \
	channel.cpp \
	fbc.cpp \
	femanager.cpp \
	fenetwork.cpp \
	fesearch.cpp \
	frontend.cpp \
	getservices.cpp \
	livetp.cpp \
	netdevice.cpp \
	pat.cpp \
	picturetuner.cpp \
	scanbat.cpp \
	scan.cpp \
	scannit.cpp \
	scanpmt.cpp \
	scansdt.cpp \
	streamadmission.cpp \
	streamhold.cpp \
	streamholdcmd.cpp \
	streamrecall.cpp \
	streamyield.cpp \
	transponder.cpp \
	waitslice.cpp \
	zapit.cpp

if ENABLE_FASTSCAN
libzapit_a_SOURCES += \
	fastscan.cpp
endif

if ENABLE_AITSCAN
libzapit_a_SOURCES += \
	scanait.cpp
endif

bin_PROGRAMS = pzapit

pzapit_SOURCES = \
	pzapit.cpp

pzapit_LDADD = \
	$(top_builddir)/src/zapit/client/libzapitclient.a \
	$(top_builddir)/lib/connection/libconnection.a \
	-lOpenThreads \
	-lpthread
