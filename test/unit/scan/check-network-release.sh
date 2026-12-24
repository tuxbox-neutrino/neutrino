#!/bin/sh
# A tuner of another box goes back to it when nothing here has used it for a
# while. Only one place switches it off, between two commands of zapit's
# thread and under the frontend manager's lock: no zap, stream or recording
# can be about to use the tuner there. The picture counts as a user through a
# pointer of its own, as zapit's live frontend stays what it was when the
# picture ends. It is set where a zap takes a frontend over, and cleared
# wherever the picture is gone without another one: at both ends a zap can
# fail at after that, for a web channel, in standby, and where a channel scan,
# the signal test or the motor setup takes the frontend. A PiP is started on
# the program's thread as well: it counts from before it looks for a frontend,
# and the count is read under the lock that search takes, as the frontend is
# written that it then shows from. A channel scan counts for as long as its
# thread runs, not until somebody asks for its end: one started from a shell
# is never asked. The signal test counts through the frontend it tuned.
#
# Whether the picture has come in over that frontend is known at the end of the
# zap alone: the lock of a tuner of another box does not say so. A recording
# asks for it.
#
# The unit cases drive the rule with the users as given; this holds zapit to
# giving them. zapit cannot be linked into the test binary, so it is checked
# as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-release.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in src/zapit/zapit.cpp src/zapit/zapit.h src/zapit/femanager.cpp src/zapit/scan.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-network-release.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-network-release.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1"
}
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

strip "$SRC/src/zapit/zapit.cpp" > "$tmp/zapit"
strip "$SRC/src/zapit/zapit.h" > "$tmp/zapit_h"
strip "$SRC/src/zapit/femanager.cpp" > "$tmp/femanager"
strip "$SRC/src/zapit/scan.cpp" > "$tmp/scan"

# 1. One place switches a tuner off, under the manager's lock, and only
#    zapit's loop gets there.
body 'void CFEManager::releaseIdleNetwork(' < "$tmp/femanager" > "$tmp/release"
[ -s "$tmp/release" ] || bad "src/zapit/femanager.cpp has no releaseIdleNetwork"
[ "`count "$tmp/release" '->release\(\)'`" = 1 ] && [ "`count "$tmp/femanager" '->release\(\)'`" = 1 ] ||
	bad "CFrontend::release() is to be called once, in CFEManager::releaseIdleNetwork"
awk '/ScopedLock/ { l = 1 } /->release\(\)/ { ok = l } END { exit !ok }' "$tmp/release" ||
	bad "CFEManager::releaseIdleNetwork does not hold the manager's lock"
[ "`count "$tmp/release" 'recording_starts'`" != 0 ] && [ "`count "$tmp/release" 'Locked\(\)'`" != 0 ] ||
	bad "CFEManager::releaseIdleNetwork does not ask for the recordings under the lock"

body 'void CZapit::giveNetworkBack(' < "$tmp/zapit" > "$tmp/give"
body 'void CZapit::run(' < "$tmp/zapit" > "$tmp/run"
[ "`count "$tmp/give" 'releaseIdleNetwork\('`" = 1 ] && [ "`count "$tmp/zapit" 'releaseIdleNetwork\('`" = 1 ] ||
	bad "CFEManager::releaseIdleNetwork is to be called once, in CZapit::giveNetworkBack"
[ "`count "$tmp/run" 'giveNetworkBack\('`" = 1 ] && [ "`count "$tmp/zapit" 'giveNetworkBack\('`" = 2 ] ||
	bad "CZapit::giveNetworkBack is to be called once, in CZapit::run"

body 'bool CZapit::StartPip(' < "$tmp/zapit" > "$tmp/pip"
awk '/starting\(pip_starts\)/ { l = 1 } /TunerForPip\(/ { ok = l } END { exit !ok }' "$tmp/pip" ||
	bad "CZapit::StartPip looks for a frontend before pip_starts counts it"
awk '/->Lock\(\)/ { l = 1 } /->Unlock\(\)/ { l = 0 } /pip_fe\[pip\][ \t]*=[ \t]*frontend;/ { n++; ok = l }
     END { exit !(n == 1 && ok) }' "$tmp/pip" ||
	bad "CZapit::StartPip does not name the PiP's frontend under the manager's lock"
awk '/->Lock\(\)/ { l = 1 } /->Unlock\(\)/ { l = 0 } /pip_starts/ { p = l } /pip_fe\[/ { q = l }
     /releaseIdleNetwork\(/ { r = l } END { exit !(p && q && r) }' "$tmp/give" ||
	bad "CZapit::giveNetworkBack does not read the PiPs and give back in one hold of the manager's lock"

# 2. A zap sets the picture's frontend right where it takes it over, and
#    nothing else sets it.
body 'bool CZapit::ZapIt(' < "$tmp/zapit" > "$tmp/zap"
[ "`count "$tmp/zapit" 'picture_fe[ \t]*=[ \t]*live_fe'`" = 1 ] &&
awk '/setLiveFE\(live_fe\)/ { l = NR; next } /^[ \t]*$/ { next }
     l && !d { d = 1; ok = /picture_fe[ \t]*=[ \t]*live_fe/ } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt does not set picture_fe where it takes its frontend over"
if grep -E 'picture_fe[ \t]*=[^=]' "$tmp/zapit" "$tmp/zapit_h" | grep -v -E 'picture_fe[ \t]*=[ \t]*(NULL|live_fe)[ \t]*;' >&2; then
	bad "picture_fe is set to something else"
fi

# 3. After that, every way out of the zap with a failure clears it.
awk '/setLiveFE\(live_fe\)/ { on = 1; next }
     on && /picture_fe[ \t]*=[ \t]*NULL/ { c = 1 }
     on && /return false/ { n++; if (!c) miss = 1; c = 0 }
     END { exit !(n >= 2 && !miss) }' "$tmp/zap" ||
	bad "CZapit::ZapIt fails after it took its frontend over and leaves picture_fe set"

#    That the picture came in is said once, after the last of them, and taken
#    back, whichever frontend it is, before the pointer names the one of the
#    next zap.
[ "`count "$tmp/zapit" 'picture_in[ \t]*=[ \t]*true'`" = 1 ] &&
awk '/^\tpicture_in = false;/ { off = before ~ /;[ \t]*$/ } /[^ \t]/ { before = $0 }
     /picture_fe[ \t]*=[ \t]*live_fe/ { on = off }
     on && /return false/ { last = NR } /picture_in = true;/ { t = NR } END { exit !(last && t > last) }' "$tmp/zap" ||
	bad "CZapit::ZapIt says that the picture came in before the zap is through"
grep -q -E 'bool PictureOver\(CFrontend \* fe\) \{ return fe && picture_fe == fe && picture_in; }' "$tmp/zapit_h" ||
	bad "CZapit::PictureOver does not ask for the zap that came through over the frontend"

# 4. So does everything that ends the picture or takes its frontend.
awk '/IS_WEBCHAN\(newchannel->getChannelID\(\)\)/ { on = 1 } on && /picture_fe[ \t]*=[ \t]*NULL/ { ok = 1 }
     on && /return true/ { exit } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt to a web channel leaves picture_fe set"
for f in 'void CZapit::enterStandby(' 'void CZapit::PrepareScan('; do
	body "$f" < "$tmp/zapit" > "$tmp/f"
	[ "`count "$tmp/f" 'picture_fe[ \t]*=[ \t]*NULL'`" != 0 ] || bad "$f...) leaves picture_fe set"
done
awk '/case CZapitMessages::CMD_SCANSETSCANSATLIST/ { on = 1; next } on && /case CZapitMessages::/ { exit }
     on && /picture_fe[ \t]*=[ \t]*NULL/ { ok = 1 } END { exit !ok }' "$tmp/zapit" ||
	bad "CMD_SCANSETSCANSATLIST takes another live frontend and leaves picture_fe set"
for f in 'void SetBoxStandby(' 'void SetLiveFrontend('; do
	awk -v f="$f" 'index($0, f) { on = 1 } on { print } on && /}[ \t]*$/ { exit }' "$tmp/zapit_h" > "$tmp/f"
	[ "`count "$tmp/f" 'picture_fe[ \t]*=[ \t]*NULL'`" != 0 ] || bad "$f...) in src/zapit/zapit.h leaves picture_fe set"
done

# 5. A scan counts from before its thread is there to the end of that thread.
[ "`count "$tmp/give" 'users\.scanning[ \t]*=[ \t]*CServiceScan::getInstance\(\)->Active\(\);'`" = 1 ] ||
	bad "CZapit::giveNetworkBack does not ask whether the scan's thread runs"
body 'bool CServiceScan::Start(' < "$tmp/scan" > "$tmp/f"
awk '/active = true;/ { a = 1 } /ret = start\(\);/ { s = a } s && /if \(ret != 0\)[ \t]*$/ { c = NR }
     /active = false;/ { n++; if (c && NR == c + 1) ok = 1 } END { exit !(ok && n == 1) }' "$tmp/f" ||
	bad "CServiceScan::Start does not count the scan before it starts the thread, or keeps one that did not start"
body 'void CServiceScan::run(' < "$tmp/scan" > "$tmp/f"
[ "`count "$tmp/f" 'return'`" = 0 ] &&
awk '/[^ \t}]/ { last = $0 } END { exit !(last ~ /active = false;/) }' "$tmp/f" ||
	bad "CServiceScan::run does not end with the scan counted out"

# 6. The signal test names the frontend it tunes.
awk '/case CZapitMessages::CMD_TUNE_TP:/ { on = 1; next } on && /case CZapitMessages::/ { exit }
     on && /test_fe[ \t]*=[ \t]*live_fe;/ { t = 1 } on && /->tuneFrequency\(/ { ok = t } END { exit !ok }' "$tmp/zapit" ||
	bad "CMD_TUNE_TP tunes a frontend without naming it in test_fe"

exit $fail
