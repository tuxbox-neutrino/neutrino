#!/bin/sh
# The frontend of a network tuner goes when satipclient ends, and until its
# device is closed the driver may hold up the thread that would close it
# (src/zapit/netdevice.h). The unit cases drive the class that keeps the device
# and the thread that closes it; this holds zapit to using them.
#
# The frontend says which file it has opened, or that it found none, and
# leaves the closing to the class: closed by both, the number might belong to
# another file by then. Nothing is switched off on a frontend that is gone,
# but it counts as off, so that the next one is switched on. A wait for its
# lock ends at once: the number stands for /dev/null then, which never makes a
# poll wait. What a network tuner can do is asked at its first open only: the
# client that is back may not have told the driver all of it yet.
#
# zapit's loop closes what is left of it and opens the next one, between two
# commands and under the frontend manager's lock. It does so a pass later: the
# picture that came in over the tuner is waited for like one that a zap did not
# get, and that is noted only of a tuner that is not there. It leaves both to a
# later pass while another thread may tune the frontend, as that one waits on
# the number of the device: a channel scan, and a PiP or a recording that
# starts.
#
# A tune may be the first to find the frontend gone. Whoever notes that it
# failed has the device looked at before, or the zap would not be waited for.
#
# The driver has whoever asks it something wait while it answers another. When
# it takes the frontend away, it hands on to the first in line and forgets the
# rest: they wait for good, and the device stays open. So the threads of the
# program ask one at a time.
#
# zapit cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-device.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in src/zapit/frontend.cpp src/zapit/frontend_c.h src/zapit/debug.h src/zapit/femanager.cpp src/zapit/zapit.cpp src/zapit/zapit.h src/driver/satip/satipuse_real.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-network-device.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-network-device.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1"
}
body() {
	awk -v start="$1" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }'
}
# A function on one line, to find statements that follow each other.
flat() {
	tr -s ' \t\n' ' ' < "$1"
}
has() {
	flat "$1" | grep -q -F -- "$2"
}
count() {
	grep -c -E -- "$2" "$1" || true
}
bad() {
	echo "$1" >&2
	fail=1
}

strip "$SRC/src/zapit/frontend.cpp" > "$tmp/frontend"
strip "$SRC/src/zapit/frontend_c.h" > "$tmp/frontend_h"
strip "$SRC/src/zapit/femanager.cpp" > "$tmp/femanager"
strip "$SRC/src/zapit/zapit.cpp" > "$tmp/zapit"
strip "$SRC/src/driver/satip/satipuse_real.cpp" > "$tmp/use"

# 1. The class hears of every device: that there was none, before the frontend
#    says so, and which one it is, once the first look at it has shown that it
#    is a network tuner's.
body 'CFrontend::fe_open_result_t CFrontend::Open(' < "$tmp/frontend" > "$tmp/open"
awk '/\(fd = open\(/ { o = NR } o && /^\t\t\tif \(net\)$/ { a = NR } a && NR == a + 1 && /net->device\.opened\(-1\);/ { n = 1 }
     /return FE_OPEN_(BUSY|ABSENT|UNUSABLE);/ { if (!n) bad = 1; r = 1 }
     /^\t\t\tgetFEInfo\(\);/ { g = r && NR } g && /^\t\tif \(net\) \{$/ { b = NR } b && NR == b + 1 && /net->device\.opened\(fd\);/ { y = 1 }
     /mutex\.unlock\(\);/ { u = NR; last = y } END { exit !(n && y && last && !bad) }' "$tmp/open" ||
	bad "CFrontend::Open does not tell the device of a network tuner which file it has opened, or that it found none"
[ "`count "$tmp/frontend" 'device\.opened\('`" = 2 ] || bad "frontend.cpp names a device at a place this does not know"
#    The demux that reads from it is tied to the frontend that was opened, each
#    time: the client may have made another one since, in standby as well.
has "$tmp/open" 'if (net) { net->device.opened(fd); fenetwork::RenewSource<cDemux>::call(fenumber); }' ||
	bad "CFrontend::Open does not have the demux of a network tuner tied to the frontend it has opened"

# 2. The class closes it, and nothing else does.
body 'void CFrontend::Close(' < "$tmp/frontend" > "$tmp/close"
has "$tmp/close" 'if (net) net->device.close(); else close(fd); fd = -1;' &&
[ "`count "$tmp/frontend" '(^|[^A-Za-z_.])close[[:space:]]*\(fd\)'`" = 1 ] ||
	bad "CFrontend::Close does not leave the device of a network tuner to the class that keeps it"
awk '/^\tif \(deviceGone\(\)\) \{/ { g = 1; next } g == 1 && /^\t} else \{/ { g = 2; next } g == 2 && /^\t}/ { g = 3 }
     /currentToneMode = SEC_TONE_OFF;/ { t = g == 1 } /currentVoltage = SEC_VOLTAGE_OFF;/ { v = g == 1 }
     /sendDiseqcStandby\(|secSetTone\(|secSetVoltage\(/ { n++; if (g != 2) bad = 1 }
     END { exit !(t && v && n == 3 && !bad) }' "$tmp/close" ||
	bad "CFrontend::Close switches a frontend off that is gone, or does not take it for switched off"

# 3. A wait for its lock ends, before the next poll.
body 'struct dvb_frontend_event CFrontend::getEvent(' < "$tmp/frontend" > "$tmp/event"
awk '/^\twhile \(/ { w = 1 } w && /^\t\tif \(deviceGone\(\)\) \{/ { g = 1 } g == 1 && /^\t\t\tbreak;/ { g = 2 } g == 1 && /^\t\t}/ { g = 0 }
     /poll\(&pfd/ { ok = g == 2 } END { exit !ok }' "$tmp/event" ||
	bad "CFrontend::getEvent goes on waiting for a frontend that is gone"

# 4. A search leaves it out, and the one that is back is what it was.
has "$tmp/frontend_h" 'bool deviceGone() const { return net && net->device.gone(); }' &&
has "$tmp/frontend_h" 'bool reachable() const { return !net || net->usable(); }' ||
	bad "CFrontend::reachable does not ask whether the frontend of a network tuner is there"
has "$tmp/open" 'if (!network) getFEInfo(); if (net) { net->device.opened(fd);' && [ "`count "$tmp/frontend" '^[[:space:]]+getFEInfo\('`" = 1 ] ||
	bad "CFrontend::Open asks a network tuner that is back what it can do"

# 5. The frontend manager follows it under its lock, while no other thread may
#    be tuning it.
body 'void CFEManager::followNetworkDevices(' < "$tmp/femanager" > "$tmp/follow"
awk '/ScopedLock/ { l = 1 } /femap\.begin\(\)/ { ok = l } END { exit !ok }' "$tmp/follow" &&
has "$tmp/follow" 'if (users.scanning || users.starting || recording_starts > 0) return; for (' &&
has "$tmp/follow" 'if (!fe->deviceGone()) continue; if (!fe->standby) {' ||
	bad "CFEManager::followNetworkDevices does not look for frontends that are gone under the manager's lock, or does so while another thread may tune one"
awk '/^\t\tif \(!fe->standby\) \{/ { a = 1 } a == 1 && /fe->Close\(\);/ { c = 1 } a == 1 && /went\.push_back\(fe\);/ { p = 1 }
     a == 1 && /^\t\t} else if \(awake && fe->getMode\(\) != CFrontend::FE_MODE_UNUSED && fe->Open\(true\) == CFrontend::FE_OPEN_OK\)/ { a = 2 }
     /Open\(/ { n++ } END { exit !(a == 2 && c && p && n == 1) }' "$tmp/follow" ||
	bad "CFEManager::followNetworkDevices does not close one that is gone first and open the next one a pass later, where zapit is awake and uses it"

# 6. zapit's loop has it done before it gives tuners back, in the same hold of
#    the lock and with what may tune at that time, and then sees to what came in
#    over the tuner.
body 'void CZapit::giveNetworkBack(' < "$tmp/zapit" > "$tmp/give"
awk '/->Lock\(\)/ { l = 1 } /->Unlock\(\)/ { l = 0 } /users\.scanning = CServiceScan::getInstance\(\)->Active\(\);/ { c = 1 }
     l && /users\.starting = pip_starts > 0;/ { s = c } /followNetworkDevices\(!standby, users, went\);/ { f = l && s }
     /releaseIdleNetwork\(/ { ok = l && f } END { exit !ok }' "$tmp/give" && [ "`count "$tmp/zapit" 'followNetworkDevices\('`" = 1 ] ||
	bad "CZapit::giveNetworkBack does not follow the frontends of the network tuners under the manager's lock, with what may tune one of them"
#    The PiPs are found under the lock, and end with it given up, as each takes
#    it to free its slot.
awk '/->Lock\(\)/ { l = 1 } /->Unlock\(\)/ { l = 0 } /followNetworkDevices\(/ { f = l }
     f && l && /if \(std::find\(went\.begin\(\), went\.end\(\), pip_fe\[i\]\) != went\.end\(\)\)/ { i = NR }
     i && NR == i + 1 && /stuck\.push_back\(i\);/ { s = 1 } /StopPip\(/ { n++; ok = s && !l && /StopPip\(stuck\[i\]\);/ }
     END { exit !(ok && n == 1) }' "$tmp/give" ||
	bad "CZapit::giveNetworkBack does not end the PiPs that came in over a tuner that is gone"
has "$tmp/give" 'if (std::find(went.begin(), went.end(), users.picture) != went.end()) pictureLost(users.picture);' ||
	bad "CZapit::giveNetworkBack does not have a picture waited for whose tuner is gone"
#    What was asked for last comes back, whatever that zap failed for while the
#    picture before it was still on: it takes the tuner that is gone for its
#    reason now, or the program would not know what the zap waits for.
body 'void CZapit::pictureLost(' < "$tmp/zapit" > "$tmp/lost"
has "$tmp/lost" '{ picture_fe = NULL; if (!net_failure.noTuner()) noteNetworkFailure(net_failure_channel, NetworkFailure::NoSignal, fe); zap_again.lost(); }' ||
	bad "CZapit::pictureLost does not have the zap made again that was asked for last"
#    A failure looks at the device before it takes its reason, and both reasons
#    for which nothing could be tuned have the zap made again.
body 'void CZapit::noteNetworkFailure(' < "$tmp/zapit" > "$tmp/note"
has "$tmp/note" 'fe->checkDevice(); failure.why = fe->deviceGone() ? NetworkFailure::NoDevice :' &&
has "$tmp/frontend_h" 'void checkDevice() { if (net) net->device.closeIfGone(); }' ||
	bad "CZapit::noteNetworkFailure takes the reason of a frontend that is gone from the box behind it"
strip "$SRC/src/zapit/zapit.h" > "$tmp/zapit_h"
has "$tmp/zapit_h" 'bool noTuner() const { return why == NoDevice || why == Unreachable; }' ||
	bad "NetworkFailure::noTuner does not name both reasons for which nothing could be tuned"

# 7. The thread that closes the devices knows every network tuner, whether zapit
#    uses it, knows its entry or can have its box asked or not.
body 'void watchTuners(' < "$tmp/use" > "$tmp/watch"
has "$tmp/watch" 'if (fe && fe->isNetwork()) tuners.push_back(fe->networkState()); } startWatch(servers, tuners);' ||
	bad "satip::watchTuners does not hand every network tuner to the thread that closes its device"

# 8. Whoever asks the driver something about a network tuner waits for a turn:
#    each ioctl of the frontend goes through the two macros, which leave room
#    for that right before the call.
strip "$SRC/src/zapit/debug.h" | tr -d '\\' > "$tmp/debug"
[ "`flat "$tmp/debug" | grep -o -F 'if (fd >= 0) { FOP_GUARD; ' | grep -c .`" = 2 ] &&
has "$tmp/debug" '#define fop(cmd, args...) ({ int _r; if (fd >= 0) { FOP_GUARD; if ((_r = ::cmd(fd, args)) < 0)' &&
has "$tmp/debug" '#define quiet_fop(cmd, args...) ({ int _r; if (fd >= 0) { FOP_GUARD; _r = ::cmd(fd, args); }' ||
	bad "fop() or quiet_fop() makes its call without what the file that uses it puts before it"
has "$tmp/frontend" '#undef FOP_GUARD #define FOP_GUARD fenetwork::NetDevice::Turn turn(net ? &net->device : NULL)' &&
[ "`count "$tmp/frontend" 'FOP_GUARD'`" = 2 ] ||
	bad "frontend.cpp does not have its calls wait for their turn at a network tuner"
[ "`count "$tmp/frontend" '(^|[^A-Za-z0-9_])ioctl[[:space:]]*\('`" = 0 ] ||
	bad "frontend.cpp asks the driver without waiting for a turn"

exit $fail
