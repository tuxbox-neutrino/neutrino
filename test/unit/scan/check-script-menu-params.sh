#!/bin/sh
# Every field of a script's menu item that is no string starts with a value.
#
# The Lua binding makes its ScriptMenuItemParams on the stack and reads into it
# only what the script's table holds. A field the script left out kept what the
# stack held there: "masked" in a keyboardinput the Mediathek's search title
# never sets showed the input as stars, as for a password, on some starts and
# not on others. The fields carry their values where they are declared, so a
# binding that reads nothing into one leaves it at that value.
#
# Checked as text because the bindings stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-script-menu-params.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
HDR="$SRC/src/scriptapi/script_menu.h"
STRIP="$HERE/strip-comments.awk"
for f in "$HDR" "$STRIP"; do
	[ -r "$f" ] || { echo "check-script-menu-params.sh: cannot read $f" >&2; exit 1; }
done

awk -v keepstrings=0 -f "$STRIP" "$HDR" | awk '
	/^struct[ \t]+ScriptMenuItemParams([ \t{]|$)/ { inside = 1; next }
	inside && /^[ \t]*\};/ { done = 1; exit }
	!inside { next }
	/;/ {
		line = $0
		gsub(/^[ \t]+|[ \t]*;[ \t]*$/, "", line)
		gsub(/[ \t]+/, " ", line)
		if (line ~ /^std::/ || line == "" || line == "{") next
		fields++
		if (line !~ /=/) { print "check-script-menu-params.sh: ScriptMenuItemParams::" line " has no value of its own" > "/dev/stderr"; bad = 1 }
	}
	END {
		if (!done) { print "check-script-menu-params.sh: struct ScriptMenuItemParams not found" > "/dev/stderr"; exit 1 }
		if (fields < 7) { print "check-script-menu-params.sh: " fields " fields read, fewer than the 7 there are; the scan has stopped matching" > "/dev/stderr"; exit 1 }
		exit bad
	}
'
echo "check-script-menu-params.sh: every field of ScriptMenuItemParams that is no string has a value of its own"
