if BOXMODEL_CST_HD2
SUBDIRS = mtdutils
endif

AM_CXXFLAGS = -fno-rtti -fno-exceptions -D__STDC_FORMAT_MACROS

AM_CPPFLAGS = \
	-I$(top_builddir) \
	-I$(top_srcdir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/jsoncpp \
	-I$(top_srcdir)/lib/libconfigfile \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/lib/libmd5sum \
	-I$(top_srcdir)/lib/libnet \
	-I$(top_srcdir)/lib/xmltree \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/include \
	@AVFORMAT_CFLAGS@ \
	@FREETYPE_CFLAGS@ \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@PYTHON_CFLAGS@ \
	@SIGC_CFLAGS@

noinst_LIBRARIES = libneutrino_system.a

libneutrino_system_a_SOURCES = \
	configure_network.cpp \
	debug.cpp \
	flashtool.cpp \
	fsmounter.cpp \
	hddstat.cpp \
	httptool.cpp \
	lastchannel.cpp \
	luaserver.cpp \
	pyserver.cpp \
	localize.cpp \
	zap_failure_analyzer.cpp \
	helpers.cpp \
	m3u.cpp \
	mdb-tools.cpp \
	mtdimage.cpp \
	ping.cpp \
	proc_tools.cpp \
	recordname.cpp \
	rootdisk.cpp \
	settings.cpp \
	stacktrace.cpp \
	stopsignal.cpp \
	supportinfo.cpp \
	sysload.cpp \
	setting_helpers.cpp \
	wlan_client.cpp
#	safe_system.c

if HAVE_UCLIBC
libneutrino_system_a_SOURCES += \
	tzif-display.cpp
endif

if NETWORK_BACKEND_NETWORKD
libneutrino_system_a_SOURCES += \
	configure_network_networkd.cpp
else
libneutrino_system_a_SOURCES += \
	configure_network_ifupdown.cpp
endif

if USE_DBUS
libneutrino_system_a_SOURCES += \
	dbus_objects.cpp
AM_CPPFLAGS += @DBUS_CFLAGS@
endif

if ENABLE_IWD
libneutrino_system_a_SOURCES += \
	iwd_client.cpp
else
libneutrino_system_a_SOURCES += \
	wpa_client.cpp
endif

if ENABLE_BLUETOOTH
libneutrino_system_a_SOURCES += \
	bluez_client.cpp
endif
