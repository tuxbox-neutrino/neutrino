installdir = $(LUACLIENTSCRIPTDIR)

install_SCRIPTS = \
	nlab.lua

install-data-hook:
	ln -sf $(LUACLIENTSCRIPTDIR)/nlab.lua $(DESTDIR)$(bindir)/nlab

uninstall-hook:
	rm -f $(DESTDIR)$(bindir)/nlab
