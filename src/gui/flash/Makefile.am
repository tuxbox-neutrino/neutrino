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

noinst_LIBRARIES = libneutrino_gui_flash.a

# flash_file.cpp, flash_rules.cpp and flash_unpack.cpp are built in every
# configuration, as the file browser and the unit tests link them; the flash
# manager that uses them only where a box has one
libneutrino_gui_flash_a_SOURCES = \
	flash_file.cpp \
	flash_rules.cpp \
	flash_unpack.cpp

if !BOXTYPE_CST
libneutrino_gui_flash_a_SOURCES += \
	flash_manager.cpp \
	flash_progress.cpp

# The flash manager starts flashslots to read what the other slots hold. It
# stands here and not in src/tools, which is made before this directory: it
# needs the rules of the flash manager.
bin_PROGRAMS = flashslots
flashslots_SOURCES = flashslots.cpp flash_slots.cpp
flashslots_LDADD = flash_rules.o
endif
