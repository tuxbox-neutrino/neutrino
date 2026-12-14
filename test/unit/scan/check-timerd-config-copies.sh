#!/bin/sh
# The timer daemon reads its timers back from timerd.conf when it starts, and
# the text of a reminder and the name of a plugin timer go into fields of a
# fixed size. The file can hold a longer value - edited by hand or written by
# another tool - and strcpy writes such a value past the end of its field; the
# value has to be cut to its field instead, as the constructors that take a
# timer from a request do. The scan holds src/timerd to the first half: no
# value read with getString is copied with strcpy. It reads such a copy where
# strcpy and getString stand on one line; a value kept in a variable first is
# not followed, and how a value is cut is not checked. The daemon cannot be
# linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src/timerd" ] || {
	echo "usage: check-timerd-config-copies.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
[ -r "$STRIP" ] || { echo "check-timerd-config-copies.sh: cannot read $STRIP" >&2; exit 1; }
MARK='@@file@@'

# Below this the scan is not reading the daemon any more. When this was
# written src/timerd read four values with getString.
FLOOR_READS=3

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
find "$SRC/src/timerd" -type f \( -name '*.cpp' -o -name '*.h' \) | sort > "$tmp/files"

xargs awk -v keepstrings=0 -v mark="$MARK" -f "$STRIP" < "$tmp/files" > "$tmp/code"
awk -v mark="$MARK" -v top="$SRC/" -v count="$tmp/reads" '
	index($0, mark) == 1 {
		file = substr($0, length(mark) + 1)
		if (index(file, top) == 1)
			file = substr(file, length(top) + 1)
		n = 0
		next
	}
	{ n++ }
	/(^|[^A-Za-z0-9_])getString[[:blank:]]*\(/ { reads++ }
	/(^|[^A-Za-z0-9_])strcpy[[:blank:]]*\(.*(^|[^A-Za-z0-9_])getString[[:blank:]]*\(/ {
		print file ":" n ": strcpy of a value read with getString"
	}
	END { print reads + 0 > count }
' "$tmp/code" > "$tmp/found"

reads=`cat "$tmp/reads"`
if [ "$reads" -lt "$FLOOR_READS" ]; then
	echo "check-timerd-config-copies.sh: $reads reads with getString in src/timerd is below the floor of $FLOOR_READS, the scan has stopped matching" >&2
	exit 1
fi
if [ -s "$tmp/found" ]; then
	echo "a value from timerd.conf is copied into a fixed field without a bound:" >&2
	sed 's/^/  /' "$tmp/found" >&2
	exit 1
fi
echo "check-timerd-config-copies.sh: no value read with getString is copied with strcpy"
