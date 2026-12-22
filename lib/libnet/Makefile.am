AM_CPPFLAGS = \
	-I$(top_builddir) \
	-I$(top_srcdir)/src \
	@CURL_CFLAGS@

noinst_LIBRARIES = libnet.a

AM_CXXFLAGS = -fno-rtti -fno-exceptions

libnet_a_SOURCES = libnet.cpp network_interfaces.cpp

