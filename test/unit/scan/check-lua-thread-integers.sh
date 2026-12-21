#!/bin/sh
# A number that goes from one Lua state into another keeps its kind.
#
# Since Lua 5.3 a number is an integer or a float, and the two read
# differently: 5 as a float is "5.0". llthread_copy_value() hands a script's
# values to its thread and back; copied with lua_pushnumber() alone, a channel
# id or a count would come out as a float and break an address or a file name
# made of it.
#
# This reads src/gui/lua/lua_threads_copy.cpp without comments: the case of
# LUA_TNUMBER has to ask lua_isinteger() and hand on with lua_pushinteger()
# before it comes to lua_pushnumber().
#
# Checked as text: the bindings stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-lua-thread-integers.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
FILE="$SRC/src/gui/lua/lua_threads_copy.cpp"
[ -r "$STRIP" ] || { echo "check-lua-thread-integers.sh: cannot read $STRIP" >&2; exit 1; }
[ -r "$FILE" ] || { echo "check-lua-thread-integers.sh: cannot read $FILE" >&2; exit 1; }

awk -v keepstrings=0 -v mark='@@FILE ' -f "$STRIP" "$FILE" | awk '
/case[ \t]+LUA_TNUMBER[ \t]*:/ { inside = 1; seen = 1; next }
/case[ \t]+LUA_T[A-Z]+[ \t]*:/ { inside = 0 }
inside && /lua_isinteger[ \t]*\(/ { asked = 1 }
inside && asked && /lua_pushinteger[ \t]*\(/ { kept = 1 }
inside && /lua_pushnumber[ \t]*\(/ { pushed = 1; if (!kept) bad = 1 }
END {
	if (!seen || !pushed) {
		print "check-lua-thread-integers.sh: no case LUA_TNUMBER with a lua_pushnumber() read; the scan has stopped matching" > "/dev/stderr"
		exit 1
	}
	if (bad) {
		print "check-lua-thread-integers.sh: src/gui/lua/lua_threads_copy.cpp: an integer is copied as a float" > "/dev/stderr"
		exit 1
	}
	print "check-lua-thread-integers.sh: an integer copied into a thread stays one"
}
'
