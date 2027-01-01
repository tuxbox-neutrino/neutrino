SUBDIRS = tools zapit gui daemonc driver system eitd timerd coreapi httpd nhttpd scriptapi

AM_CXXFLAGS = -fno-rtti -fno-exceptions -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS

AM_CPPFLAGS = \
	-I$(srcdir) \
	-I$(top_builddir) \
	-I$(top_srcdir) \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/lib/connection \
	-I$(top_srcdir)/lib/jsoncpp \
	-I$(top_srcdir)/lib/libconfigfile \
	-I$(top_srcdir)/lib/libeventserver \
	-I$(top_srcdir)/src/include \
	@AVFORMAT_CFLAGS@ \
	@CURL_CFLAGS@ \
	@FREETYPE_CFLAGS@ \
	@HWLIB_CFLAGS@ \
	@LUA_CFLAGS@ \
	@SIGC_CFLAGS@

if USE_PUGIXML
PUGIXML_LIBS = -lpugixml
endif

if USE_TREMOR
VORBISLIBS = @VORBISIDEC_LIBS@
else
VORBISLIBS = -lvorbisfile -lvorbis -logg
endif

bin_PROGRAMS = neutrino

neutrino_SOURCES = neutrino_menue.cpp neutrino.cpp

if ENABLE_FLAC
FLACLIBS = -lFLAC
else
FLACLIBS =
endif

if ENABLE_FFMPEGDEC
ADEC_LIBS = @SWRESAMPLE_LIBS@
else
ADEC_LIBS = @MAD_LIBS@ \
	@ID3TAG_LIBS@ \
	@SWRESAMPLE_LIBS@ \
	$(FLACLIBS) \
	$(VORBISLIBS)
endif

AM_CPPFLAGS += -D_FILE_OFFSET_BITS=64

if BOXMODEL_CST_HD2
MTDUTILSLIBS = \
	system/mtdutils/libneutrino_system_mtdutils.a \
	system/mtdutils/lib/libneutrino_system_mtdutils_lib.a
endif

if ENABLE_LUA
LUALIBS = \
	gui/lua/libneutrino_gui_lua.a
endif

if ENABLE_PYTHON
PYTHONLIBS = \
	gui/python/libneutrino_gui_python.a
endif

# The script API stands behind the bindings, and not in the gui archive that
# they are read from: a binding asks for the window it makes after that archive
# has been passed, and an archive answers only what something on the line has
# asked for already. The gui widget, components and pictureviewer archives are
# named once more after the script API for the same reason: the coverflow card
# stands in them, and only the script API asks for it.
neutrino_LDADD = \
	daemonc/libneutrino_daemonc.a \
	gui/bedit/libneutrino_gui_bedit.a \
	gui/libtimerlist.a \
	gui/libneutrino_gui.a \
	gui/flash/libneutrino_gui_flash.a \
	gui/opkg/libneutrino_gui_opkg.a \
	gui/satip/libneutrino_gui_satip.a \
	gui/widget/libneutrino_gui_widget.a \
	gui/widget/libneutrino_gui_widget2.a \
	driver/pictureviewer/libneutrino_pictureviewer.a \
	$(MTDUTILSLIBS) \
	driver/movieinfo.o \
	gui/moviebrowser/mb.o \
	gui/moviebrowser/mb_constants.o \
	gui/moviebrowser/mb_delete.o \
	gui/moviebrowser/mb_exec.o \
	gui/moviebrowser/mb_exec_loop.o \
	gui/moviebrowser/mb_functions.o \
	gui/moviebrowser/mb_input.o \
	gui/moviebrowser/mb_layout.o \
	gui/moviebrowser/mb_menu.o \
	gui/moviebrowser/mb_settings.o \
	gui/moviebrowser/mb_selection.o \
	gui/moviebrowser/mb_storage.o \
	gui/moviebrowser/mb_ui.o \
	gui/cam/libneutrino_gui_cam.a \
	gui/libneutrino_gui2.a \
	gui/moviedb/libneutrino_gui_moviedb.a \
	gui/components/libneutrino_gui_components.a \
	$(LUALIBS) \
	$(PYTHONLIBS) \
	scriptapi/libneutrino_scriptapi.a \
	gui/widget/libneutrino_gui_widget.a \
	gui/components/libneutrino_gui_components.a \
	driver/pictureviewer/libneutrino_pictureviewer.a \
	eitd/libsectionsd.a \
	gui/volumebar.o \
	driver/display/libneutrino_driver_display.a \
	driver/libneutrino_driver.a \
	driver/satip/libneutrino_driver_satip.a \
	driver/audiodec/libneutrino_driver_audiodec.a \
	driver/libneutrino_driver_netfile.a \
	timerd/libtimerd.a \
	zapit/libzapit.a \
	nhttpd/libnhttpd.a \
	nhttpd/tuxboxapi/libnhttpd_tuxboxapi.a \
	nhttpd/yhttpd_mods/libyhttpdmods.a \
	nhttpd/yhttpd_core/libyhttpd.a \
	httpd/libhttpd.a \
	coreapi/libcoreapi.a \
	system/libneutrino_system.a \
	$(top_builddir)/lib/sectionsdclient/libsectionsdclient.a \
	$(top_builddir)/lib/timerdclient/libtimerdclient.a \
	$(top_builddir)/src/zapit/client/libzapitclient.a \
	$(top_builddir)/lib/libconfigfile/libconfigfile.a \
	$(top_builddir)/lib/connection/libconnection.a \
	$(top_builddir)/lib/libeventserver/libeventserver.a \
	$(top_builddir)/lib/xmltree/libxmltree.a \
	$(top_builddir)/lib/jsoncpp/libjsoncpp.a \
	$(top_builddir)/lib/libnet/libnet.a \
	$(top_builddir)/lib/libmd5sum/libmd5sum.a \
	$(top_builddir)/lib/libtuxtxt/libtuxtxt.a \
	$(top_builddir)/lib/libdvbsub/libdvbsub.a \
	$(top_builddir)/src/gui/widget/yaft/libneutrino_gui_terminal.a \
	@CURL_LIBS@ \
	@FREETYPE_LIBS@ \
	@PNG_LIBS@ \
	@BLURAY_LIBS@ \
	@AVFORMAT_LIBS@ \
	@AVUTIL_LIBS@ \
	@AVCODEC_LIBS@ \
	$(ADEC_LIBS) \
	@SIGC_LIBS@ \
	$(PUGIXML_LIBS) \
	-ldvbsi++ \
	-ljpeg \
	-lutil \
	-lOpenThreads \
	-lrt -lpthread \
	-lcrypto \
	-lz

# LCD display
if ENABLE_LCD
neutrino_LDADD += $(top_builddir)/lib/liblcddisplay/liblcddisplay.a
endif

if ENABLE_GRAPHLCD
neutrino_LDADD += \
	driver/glcd/libneutrino_driver_glcd.a \
	-lglcddrivers -lglcdgraphics -lusb-1.0
endif

if ENABLE_GIFLIB
neutrino_LDADD += -lgif
else
neutrino_LDADD += -lungif
endif

if ENABLE_FRIBIDI
neutrino_LDADD += -lfribidi
endif

if ENABLE_WEBP
neutrino_LDADD += @WEBP_LIBS@
endif

if ENABLE_LUA
neutrino_LDADD += @LUA_LIBS@
endif

if ENABLE_PYTHON
neutrino_LDADD += @PYTHON_LIBS@
endif

if USE_DBUS
neutrino_LDADD += @DBUS_LIBS@
endif

if ENABLE_UPNP
neutrino_LDADD += \
	$(top_builddir)/lib/libupnpclient/libupnpclient.a
endif

# Every box links libstb-hal; on a coolstream ahead of libcoolstream, whose
# functions its get_hwcaps() calls.
neutrino_LDADD += \
	-lstb-hal
neutrino_LDFLAGS = \
	$(STB_HAL_LIB)

if BOXTYPE_CST
if ENABLE_LIBCOOLSTREAM_STATIC
neutrino_LDADD += -lca-sc
neutrino_LDADD += @LIBCOOLSTREAM_STATIC_DIR@/libcoolstream.a
else
neutrino_LDADD += -lcoolstream -lca-sc
endif

if BOXMODEL_CST_HD2
neutrino_LDADD += -lca-ci -llnxtmvssUsr -llnxUKAL -llnxplatUsr -llnxtmasUsr -llnxdvbciUsr -llnxpvrUsr -llnxcssUsr -llnxnotifyqUsr -ltmpvrDataManager-cst -ltmpvrIndexStorage -llnxscsUsr
else
neutrino_LDADD += -lnxp
endif

if BOXMODEL_CST_HD2
neutrino_LDADD += -liconv
endif
endif

neutrino_LDADD += \
	@AVFORMAT_LIBS@ \
	@AVUTIL_LIBS@ \
	@AVCODEC_LIBS@

if BOXTYPE_MIPSBOX
neutrino_LDADD += -lass
endif

if BOXTYPE_ARMBOX
neutrino_LDADD += @SWSCALE_LIBS@
endif

if BOXMODEL_RASPI
neutrino_LDADD += \
	-L/opt/vc/lib/ -lbcm_host -lvcos -lvchiq_arm -lpthread -lrt
endif

# The archive too: an object in it is linked only once something asks for it.
if !ENABLE_MCP
check-mcp-absent: neutrino$(EXEEXT)
	@$(SHELL) $(srcdir)/check-mcp-absent.sh "$(NM)" neutrino$(EXEEXT) httpd/libhttpd.a

all-local: check-mcp-absent

.PHONY: check-mcp-absent
endif

EXTRA_DIST = check-mcp-absent.sh
