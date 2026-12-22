#!/bin/sh
# The record manager is stopped at the end of the program, never deleted:
# the web server's, the stream server's and the front displays' threads ask
# it until the process exits. Every end - ExitRun(), the flash path in
# stop_daemons() and the two teardowns after SIGTERM and SIGINT - calls
# CRecordManager::Shutdown(), which stops the recordings under the
# manager's lock and only tries that lock for a while: the thread that ends
# the program may hold it already. So:
#  1. nothing deletes the manager, and its destructor is private;
#  2. the ends call Shutdown(), the teardown after a signal before it stops
#     the daemons and the one beside the message loop before it stops zapit;
#  3. Shutdown() tries the lock with a limit, never waits for it, and gives
#     it back;
#  4. beside the message loop it leaves alone what that thread may be using
#     without the lock, and no recording starts after it.
# The program cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-record-shutdown.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/neutrino.cpp
R=src/driver/record.cpp
H=src/driver/record.h
for f in $F $R $H; do
	[ -r "$SRC/$f" ] || { echo "check-record-shutdown.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-record-shutdown.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" > "$tmp/src"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$R" > "$tmp/record"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$H" > "$tmp/header"
body() {
	awk -v start="$2" 'index($0, start) == 1 && $0 !~ /;[[:blank:]]*$/ { f = 1 } f { print } f && /^}/ { exit }' "$1"
}
first() {
	grep -n -E -- "$2" "$1" | head -1 | cut -d: -f1
}

# 1. Nothing deletes the manager; the destructor is private.
if grep -r -n -E 'delete[[:blank:]]+CRecordManager::getInstance\(\)' "$SRC/src" > "$tmp/hits"; then
	echo "the record manager is deleted, under threads that ask it until the process exits:" >&2
	sed "s|^$SRC/||; s/^/  /" "$tmp/hits" >&2
	fail=1
fi
awk '/^class CRecordManager/ { f = 1 } f && /^[[:blank:]]*public:/ { exit } f { print }' "$tmp/header" |
	grep -q -E '^[[:blank:]]*~CRecordManager\(\);' ||
	{ echo "$H: the record manager's destructor is not private" >&2; fail=1; }

# 2. The ends stop it.
call='CRecordManager::getInstance\(\)->Shutdown\(\);'
body "$tmp/src" 'void CNeutrinoApp::ExitRun(' | grep -q -E "$call" ||
	{ echo "$F: ExitRun does not stop the record manager" >&2; fail=1; }
body "$tmp/src" 'void stop_daemons(' | awk '/if[[:blank:]]*\([[:blank:]]*for_flash[[:blank:]]*\)[[:blank:]]*\{/ { f = 1 } f { print } f && /^\t}/ { exit }' |
	grep -q -E "$call" || { echo "$F: the flash path does not stop the record manager" >&2; fail=1; }
endsBefore() {
	body "$tmp/src" "static void $1(" > "$tmp/end"
	s=`first "$tmp/end" "${4:-$call}"`
	d=`first "$tmp/end" "$2"`
	[ -n "$s" ] && [ -n "$d" ] && [ "$s" -lt "$d" ] ||
		{ echo "$F: $1 does not stop the record manager before $3" >&2; fail=1; }
}
endsBefore endOnSignal 'stop_daemons[[:blank:]]*\(' 'the daemons'
# beside the GUI's thread: nothing painted
endsBefore endBesideGui 'CZapit::getInstance\(\)->Stop\(\)' 'zapit, without painting' \
	'CRecordManager::getInstance\(\)->Shutdown\(true\);'

# 3. The lock is tried with a limit, never waited for, and given back.
body "$tmp/record" 'bool CRecordManager::Shutdown(' > "$tmp/shutdown"
grep -q -E 'for[[:blank:]]*\([[:blank:]]*int i = 0; i < \(quiet \? [0-9]+ : [0-9]+\) && !locked; i\+\+\)' "$tmp/shutdown" &&
	grep -q -E 'locked = mutex\.trylock\(\) == 0;' "$tmp/shutdown" &&
	grep -q -E 'return false;' "$tmp/shutdown" &&
	! grep -q -E 'mutex\.lock\(\)' "$tmp/shutdown" &&
	[ `grep -c -E 'mutex\.unlock\(\)' "$tmp/shutdown"` -eq 1 ] ||
	{ echo "$R: CRecordManager::Shutdown waits for the lock or does not give it back" >&2; fail=1; }

# 4. The recordings that wait stay beside the GUI, and none starts any more.
awk '/^\tif[[:blank:]]*\(!quiet\)[[:blank:]]*\{/ { f = 1 } !f && /nextmap|durations/ { bad = 1 }
      f && /nextmap\.clear/ { ok = 1 } f && /^\t\}/ { f = 0 } END { exit bad || !ok }' "$tmp/shutdown" ||
	{ echo "$R: CRecordManager::Shutdown frees beside the GUI what its thread may be using" >&2; fail=1; }
body "$tmp/record" 'bool CRecordManager::Record(const CTimerd::RecordingInfo' > "$tmp/start"
awk '/mutex\.unlock\(\)/ { exit } /^\tshut_down = true;/ { ok = 1 } END { exit !ok }' "$tmp/shutdown" &&
	awk '/mutex\.lock\(\)/ { getline; ok = /if[[:blank:]]*\(shut_down\)/; exit } END { exit !ok }' "$tmp/start" ||
	{ echo "$R: a recording can start after CRecordManager::Shutdown" >&2; fail=1; }

[ $fail -eq 0 ] && echo "check-record-shutdown.sh: every end stops the record manager, trying its lock with a limit, and nothing deletes it"
exit $fail
