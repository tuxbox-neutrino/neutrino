#!/bin/sh
# No std::atomic holds a value of 64 bits: where the processor cannot read and
# write one at once, as a MIPS of 32 bits, the compiler calls libatomic for it,
# and nothing here links that. Such a value is kept under a lock.
#
# So is the transponder a frontend receives. The program's thread tunes one
# for a PiP, zapit closes it when the program ends, and the handler of the
# shutdown signals waits for zapit on the thread it interrupts: that lock is
# taken with the signals held back.
#
# The machine the cases run on can, so this is checked as text: by the types of
# 64 bits, and by every name a header of the program gives one of them.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src" ] && [ -d "$SRC/lib" ] || {
	echo "usage: check-atomic-width.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
[ -r "$HERE/strip-comments.awk" ] || { echo "check-atomic-width.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0

wide='(u_?)?int64_t|((un)?signed )?long long( (un)?signed)?( int)?|double'
find "$SRC/src" "$SRC/lib" -name '*.h' -exec sed -n -E "s/^[ 	]*typedef[ 	]+($wide)[ 	]+//p" {} + |
	sed -n -E 's/^([A-Za-z_0-9]+)[ 	]*;.*/\1/p' | sort -u > "$tmp/names"
# Both are of 64 bits; a list without them was read wrong.
for n in t_channel_id transponder_id_t; do
	grep -q -x "$n" "$tmp/names" || { echo "check-atomic-width.sh: $n is not among the names of 64 bits" >&2; exit 1; }
done
names=`tr '\n' '|' < "$tmp/names" | sed 's/|$//'`
bad="atomic[ 	]*<[ 	]*(std::)?($wide|$names)[ 	]*>|atomic_(u?int64_t|u?llong)"

find "$SRC/src" "$SRC/lib" '(' -name '*.h' -o -name '*.cpp' ')' -exec grep -l -E "$bad" {} + > "$tmp/files" || true
while read -r f; do
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$f" | grep -n -E "$bad" > "$tmp/hits" || continue
	echo "${f#$SRC/}: an atomic of 64 bits, which needs libatomic on some boxes:" >&2
	sed 's/^/  /' "$tmp/hits" >&2
	fail=1
done < "$tmp/files"

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/frontend_c.h" "$SRC/src/zapit/frontend.cpp" | awk '
	/SignalHold[ 	]/ { hold = NR }
	/ScopedLock/ && /received_mutex/ { n++; if (hold && NR == hold + 1) ok++ }
	END { exit !(n == 2 && ok == 2) }
' || {
	echo "src/zapit/frontend.cpp: the lock on received_tp is taken without holding the signals back first" >&2
	fail=1
}

exit $fail
