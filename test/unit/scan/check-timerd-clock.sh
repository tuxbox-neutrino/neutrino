#!/bin/sh
# From when on the timer daemon goes by the box's clock. Its thread reads the
# saved timers once the clock is known to be right, and only then does one
# fire. It asks timerclock at every turn with what decides it: whether the
# time of a broadcast has come, how long it waits already, on a clock that no
# setting of the time moves, and what the kernel says of its clock.
# Where the program ends before, the saved timers are still in the file only:
# they are read then, once the thread is gone, so that a changed list is
# written with them and not in their place, and where the clock is right, so
# that the box wakes up for them.
# A round sleeps until the next one by the time it checked the timers against:
# asked again, the clock could be past a round that has not been checked, and
# every timer of that one would be late.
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

awk '/time_t now = time\(NULL\);/ { n = NR }
     /time\(NULL\)/ { asks++ }
     /wait\.tv_sec[ \t]*=/ { w = NR; ok = /\(now \/ sleeptime\)/ }
     /pthread_cond_timedwait\(/ { c = NR }
     END { exit !(n && asks == 1 && n < w && ok && w < c) }' "$tmp/thread" ||
	bad "the timer thread does not work out its next round from the time it checked the timers against"

body 'bool CTimerManager::shutdown(' > "$tmp/shutdown"
[ -s "$tmp/shutdown" ] || { echo "$F: no CTimerManager::shutdown" >&2; exit 1; }
awk '/pthread_join\(thrTimer/ { j = NR }
     /const bool clock_right = m_isTimeSet \|\| timerclock::known\(timeset, timerclock::kBroadcastOnlyS, timerclock::kernelState\(\)\);/ { r = NR }
     /if \(!m_isTimeSet && \(m_saveEvents \|\| clock_right\)\)/ { i = r ? NR : 0 }
     i && NR == i + 1 && /^[ \t]*loadEventsFromConfig\(clock_right\);/ { l = NR }
     /if[ \t]*\([ \t]*m_saveEvents[ \t]*\)/ { s = NR }
     /wake\.add\(/ { w = NR }
     END { exit !(j && j < i && l && l < s && s < w) }' "$tmp/shutdown" ||
	bad "CTimerManager::shutdown does not read the saved timers of a program that ended before the clock was known, before it writes the list and looks for the wakeup"
# By a clock that may be wrong no timer is dropped, and none that looks past
# has the box wake up.
body 'void CTimerManager::loadEventsFromConfig(bool clock_right)' > "$tmp/load"
awk '/time_t now = clock_right \? time\(NULL\) : 0;/ { n = 1 } /time\(/ { t++ } />= now\)/ { c = n } END { exit !(c && t == 1) }' "$tmp/load" ||
	bad "CTimerManager::loadEventsFromConfig drops timers by a clock that is not known to be right"
# A repeated timer whose last turn is over gets its next one from the thread
# alone, and here that has ended.
awk '/^\tfor/ { f = NR }
     f && /if \(event->eventState == CTimerd::TIMERSTATE_HASFINISHED &&/ { h = NR }
     h && NR == h + 1 && /event->eventRepeat != CTimerd::TIMERREPEAT_ONCE && event->repeatCount != 1\)/ { o = NR }
     o && NR == o + 1 && /event->Reschedule\(\);/ { r = 1 }
     r && /event->eventState < CTimerd::TIMERSTATE_ISRUNNING && \(clock_right \|\| event->alarmTime >= now\)\)/ { c = 1 }
     /wake\.add\(/ { ok = c } END { exit !ok }' "$tmp/shutdown" ||
	bad "CTimerManager::shutdown looks for the wakeup without the next turn of the repeated timers, or among those that look past to a clock that may be wrong"

[ $fail -eq 0 ] && echo "check-timerd-clock.sh: the timers wait for a clock that is right, whoever keeps it, and are kept until then"
exit $fail
