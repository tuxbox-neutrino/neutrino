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
# The page of a tuner of another box proposes the satellites at its inputs, by
# the server the tuner is at. While none was chosen by hand, another address or
# port has them proposed anew.
#
# Neither zapit nor a page can be linked into the test binary, so they are
# checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-setup.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in src/zapit/femanager.cpp src/zapit/fastscan.cpp src/gui/scan_setup.cpp src/gui/satip/satip_use.cpp; do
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
[ "`count "$tmp/page" 'haveSat\(\)'`" = 0 ] && [ "`count "$tmp/page" 'haveOwnSat\(\)'`" = 3 ] ||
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

# 4. The only tuner of the box can be switched off as soon as another box is
#    to lend one, which is there after the restart: until then its transponders
#    would stay with a tuner without a dish.
body 'int CScanSetup::showFrontendSetup(int number)' < "$tmp/scan_setup" > "$tmp/tuner"
grep -q -E 'if \(fecount == 1 && femode != CFrontend::FE_MODE_UNUSED && !satip::tunersNamed\(\)\)' "$tmp/tuner" ||
	bad "the only tuner of the box cannot be switched off for one of another box"

# 5. The page of a new tuner hears of its address and its port, and proposes
#    the satellites for them until one was chosen. It offers all it may
#    propose: a row shows the first of its choice for one it does not know.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/gui/satip/satip_use.cpp" > "$tmp/use"
grep -q -E 'CIPInput address_input\(LOCALE_SATIP_DEVICE_ADDRESS, &tuner\.address, NONEXISTANT_LOCALE, NONEXISTANT_LOCALE, this\);' "$tmp/use" &&
grep -q -E 'CIntInput port_input\(LOCALE_SATIP_SERVER_PORT, &tuner\.port, 5, NONEXISTANT_LOCALE, NONEXISTANT_LOCALE, this\);' "$tmp/use" ||
	bad "the page of a network tuner does not hear of another address or port"
body 'bool CSatipUse::changeNotify(' < "$tmp/use" > "$tmp/notify"
awk '/LOCALE_SATIP_DEVICE_ADDRESS/ && /LOCALE_SATIP_SERVER_PORT/ { on = 1 }
     on && /if \(propose && !inputs\.touched\)/ { p = 1 } p && /satip::proposeSats\(tuner, conf\.usable\(\)\);/ { s = 1 }
     s && /inputs = satip::InputSats\(tuner\);/ { i = 1 } i && /return / { on = 0; back = 1 }
     back && /return inputs\.chosen\(/ { ok = 1 } END { exit !ok }' "$tmp/notify" &&
body 'int CSatipUse::showTuner(' < "$tmp/use" | grep -q -E 'propose = is_new;' ||
	bad "the page of a network tuner keeps the satellites proposed for another server, or drops one that was chosen"
body 'int CSatipUse::editTuner(' < "$tmp/use" | awk '/named = conf\.usable\(\);/ { n = 1 } n && /named\.push_back\(tuner\);/ { t = 1 }
     t && /choice\.push_back\(s\);/ { ok = 1 } END { exit !ok }' ||
	bad "the page of a network tuner does not offer every satellite it may propose"

exit $fail
