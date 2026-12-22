#!/bin/sh
# The kernel gives a network tuner the lowest number that is free, which may be
# that of a tuner that is away. What the setup of the tuners looks up by number
# must not take the network tuner for it: its settings come from the file of
# satipclient, and a tuner of the box that took them over would be saved with
# them.
#
# Nor has a network tuner a dish to set up. What belongs to one asks for a
# satellite tuner of the box itself: the motor, and the inputs the fast scan
# tries. That one tunes, so its tuner is one that is switched on.
#
# zapit cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-setup.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in src/zapit/femanager.cpp src/zapit/fastscan.cpp src/gui/scan_setup.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-network-setup.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-network-setup.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
body() {
	awk -v start="$1" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }'
}
count() {
	grep -c -E -- "$2" "$1" || true
}
bad() {
	echo "$1" >&2
	fail=1
}

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/femanager.cpp" > "$tmp/femanager"

# 1. A linked tuner takes the settings of its master, which it knows by number.
body 'void CFEManager::copySettings(CFrontend * fe)' < "$tmp/femanager" > "$tmp/copy"
awk '/getMaster\(\)/ { n++; if (/!it->second->isNetwork\(\) &&/) ok++ } END { exit !(n == 1 && ok == 1) }' "$tmp/copy" ||
	bad "CFEManager::copySettings may take a network tuner for the master of a linked one"

# 2. The page of the tuners reads the place of the dish before it opens and
#    writes it back when it closes, both under the same condition: a place
#    that was not read is empty, and would be written back as zero.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/gui/scan_setup.cpp" > "$tmp/scan_setup"
body 'int CScanSetup::showScanMenuFrontendSetup()' < "$tmp/scan_setup" > "$tmp/page"
[ "`count "$tmp/page" 'haveSat\(\)'`" = 0 ] && [ "`count "$tmp/page" 'haveOwnSat\(\)'`" = 2 ] ||
	bad "the page of the tuners sets up the motor of a dish without a satellite tuner of the box"

# 3. The fast scan sets up the tuner it takes and tunes that one, and its page
#    shows it. A search by satellite would pass over a tuner that is off, and
#    find a network tuner.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/fastscan.cpp" > "$tmp/fastscan"
body 'int CScanSetup::showFastscanDiseqcSetup()' < "$tmp/scan_setup" > "$tmp/fastpage"
for f in fastscan fastpage; do
	[ "`count "$tmp/$f" 'getFE\('`" = 0 ] && [ "`count "$tmp/$f" 'getOwnSat\(true\)'`" = 1 ] &&
	[ "`count "$tmp/$f" 'getOwnSat\('`" = 1 ] ||
		bad "the fast scan takes a tuner for its DiSEqC inputs that may be a network tuner, or off ($f)"
done
body 'bool CServiceScan::InitFastscanLnb(int id)' < "$tmp/fastscan" > "$tmp/fastlnb"
[ "`count "$tmp/fastlnb" 'SetFrontend\('`" = 0 ] && [ "`count "$tmp/fastlnb" 'setLiveFE\(frontend\)'`" = 1 ] ||
	bad "the fast scan tests the DiSEqC inputs on a tuner it searches for, not on the one it set up"
body 'void CScanSetup::addScanMenuFastScan(' < "$tmp/scan_setup" > "$tmp/fastmenu"
grep -q -E 'LOCALE_SATSETUP_FASTSCAN_AUTO_DISEQC, allow_start && CFEManager::getInstance\(\)->haveOwnSat\(true\),' "$tmp/fastmenu" ||
	bad "the fast scan offers to test DiSEqC inputs without a satellite tuner of the box"

exit $fail
