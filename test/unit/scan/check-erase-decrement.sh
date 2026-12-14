#!/bin/sh
# erase(it--) hands erase the element an iterator points at and steps the
# iterator back before that element goes, so that the ++ of the loop lands on
# the element that moved up into its place. On the first element the step
# goes before begin(), which no container allows: the iterator of a vector
# then points before its array, and a build with _GLIBCXX_DEBUG aborts there.
# A loop that drops elements takes the iterator erase returns instead, and
# steps on only past an element it keeps. So no argument of a call of erase
# in src or lib ends in a step back, x--, also not within parentheses around
# all of the argument. The scan reads the text, not the types: it refuses the
# form for an index too, so s.erase(i--, 1) on a string is written without
# the step back as well. It reads a call as far as it stands on the line of
# its name. A rule for the whole tree, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src" ] && [ -d "$SRC/lib" ] || {
	echo "usage: check-erase-decrement.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
[ -r "$STRIP" ] || { echo "check-erase-decrement.sh: cannot read $STRIP" >&2; exit 1; }
MARK='@@file@@'

# Below these the scan is not reading the sources any more. When this was
# written src and lib held 1235 source files and 230 lines that call erase.
FLOOR_FILES=1000
FLOOR_CALLS=180

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
find "$SRC/src" "$SRC/lib" -type f \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) |
	sort > "$tmp/files"
files=`wc -l < "$tmp/files"`
if [ "$files" -lt "$FLOOR_FILES" ]; then
	echo "check-erase-decrement.sh: $files source files in src and lib is below the floor of $FLOOR_FILES" >&2
	exit 1
fi

xargs awk -v keepstrings=0 -v mark="$MARK" -f "$STRIP" < "$tmp/files" > "$tmp/code"
awk -v mark="$MARK" -v top="$SRC/" -v count="$tmp/calls" '
	# 1 when t is one expression in parentheses: its first parenthesis
	# closes at its last character
	function wrapped(t,    i, n, c, depth) {
		n = length(t)
		if (substr(t, 1, 1) != "(" || substr(t, n, 1) != ")")
			return 0
		depth = 0
		for (i = 1; i < n; i++) {
			c = substr(t, i, 1)
			if (c == "(")
				depth++
			else if (c == ")") {
				depth--
				if (depth == 0)
					return 0
			}
		}
		return depth == 1
	}
	# 1 when the argument t ends in --, once the blanks around it and the
	# parentheses around all of it are taken off
	function stepsback(t) {
		for (;;) {
			sub(/^[[:blank:]]+/, "", t)
			sub(/[[:blank:]]+$/, "", t)
			if (!wrapped(t))
				break
			t = substr(t, 2, length(t) - 2)
		}
		return t ~ /--$/
	}
	# 1 when an argument of a call of erase on the line steps back. The
	# arguments are split at the commas outside any other bracket; an
	# argument the line ends in is read as it stands.
	function erasestepsback(t,    rest, i, n, c, depth, arg) {
		rest = t
		while (match(rest, /(^|[^A-Za-z0-9_])erase[[:blank:]]*\(/)) {
			rest = substr(rest, RSTART + RLENGTH)
			n = length(rest)
			depth = 1
			arg = ""
			for (i = 1; i <= n && depth > 0; i++) {
				c = substr(rest, i, 1)
				if (c == "(" || c == "[" || c == "{")
					depth++
				else if (c == ")" || c == "]" || c == "}")
					depth--
				if (depth == 0 || (depth == 1 && c == ",")) {
					if (stepsback(arg))
						return 1
					arg = ""
				} else
					arg = arg c
			}
			if (depth > 0 && stepsback(arg))
				return 1
		}
		return 0
	}
	index($0, mark) == 1 {
		file = substr($0, length(mark) + 1)
		if (index(file, top) == 1)
			file = substr(file, length(top) + 1)
		n = 0
		next
	}
	{ n++ }
	/(^|[^A-Za-z0-9_])erase[[:blank:]]*\(/ {
		calls++
		if (erasestepsback($0)) {
			line = $0
			sub(/^[[:blank:]]+/, "", line)
			print file ":" n ": " line
		}
	}
	END { print calls + 0 > count }
' "$tmp/code" > "$tmp/found"

calls=`cat "$tmp/calls"`
if [ "$calls" -lt "$FLOOR_CALLS" ]; then
	echo "check-erase-decrement.sh: $calls lines that call erase is below the floor of $FLOOR_CALLS, the scan has stopped matching" >&2
	exit 1
fi
if [ -s "$tmp/found" ]; then
	echo "an argument of erase steps back in the call (x--); for an iterator on the first element that step goes before begin():" >&2
	sed 's/^/  /' "$tmp/found" >&2
	exit 1
fi
echo "check-erase-decrement.sh: no argument of erase steps back in the call"
