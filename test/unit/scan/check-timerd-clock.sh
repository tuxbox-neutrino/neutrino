#!/bin/sh
# From when on the timer daemon goes by the box's clock. Its thread reads the
# saved timers once the clock is known to be right, and only then does one
# fire. It asks timerclock at every turn with what decides it: whether the
# time of a broadcast has come, how long it waits already, on a clock that no
# setting of the time moves, and what the kernel says of its clock.
# The timer daemon cannot be linked into the test binary, so this is checked
# as text; what timerclock answers is a unit test.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-timerd-clock.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/timerd/timermanager.cpp
[ -r "$SRC/$F" ] || { echo "check-timerd-clock.sh: cannot read $SRC/$F" >&2; exit 1; }
[ -r "$HERE/strip-comments.awk" ] || { echo "check-timerd-clock.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
bad() {
	echo "$F: $1" >&2
	fail=1
}
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" > "$tmp/src"
body() {
	awk -v h="$1" 'index($0, h) == 1 { f = 1 } f { print } f && /^}/ { exit }' "$tmp/src"
}

body 'void* CTimerManager::timerThread(' > "$tmp/thread"
[ -s "$tmp/thread" ] || { echo "$F: no CTimerManager::timerThread" >&2; exit 1; }
awk '/const time_t began = time_monotonic\(\);/ { b = NR }
     /while[ \t]*\(1\)/ { w = NR }
     /if[ \t]*\(!timerManager->m_isTimeSet\)/ { n = NR }
     /if \(timerclock::known\(timeset, time_monotonic\(\) - began, timerclock::kernelState\(\)\)\)/ { k = NR }
     /timerManager->m_isTimeSet[ \t]*=[ \t]*true;/ { s = NR; sets++ }
     /timerManager->loadEventsFromConfig\(\);/ { l = NR; loads++ }
     /else/ && !e && k { e = NR }
     END { exit !(b && b < w && w < n && n < k && k < s && s < l && l < e && sets == 1 && loads == 1) }' "$tmp/thread" ||
	bad "the timer thread does not read the saved timers once timerclock knows the clock to be right, waited for on a monotonic clock"
# A clock set back while it waits must not make that wait longer.
awk '/if \(timerclock::known\(/ { k = 1 } k && /^\t\t\telse$/ { e = 1 } e && /^\t\t\t}/ { exit } e { print }' "$tmp/thread" > "$tmp/wait"
grep -q -E '^[[:space:]]*sleep\([1-9][0-9]*\);' "$tmp/wait" && ! grep -q -E 'time\(|timedwait' "$tmp/wait" ||
	bad "the timer thread waits for the clock by the clock it waits for"

[ $fail -eq 0 ] && echo "check-timerd-clock.sh: the timers wait for a clock that is right, whoever keeps it"
exit $fail
