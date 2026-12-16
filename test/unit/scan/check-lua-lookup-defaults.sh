#!/bin/sh
# Every variable a Lua binding reads a table key into, without testing
# whether the key was there, starts with a value of its own.
#
# tableLookup() leaves its variable as it was when the table has no such key.
# A statement that calls it and drops the answer hands on what the variable
# held before; a variable declared without a value held whatever its memory
# held. setCenterPos{3}, written without the key along_mode, centred a widget
# along the axes that memory happened to name, and a menu call without item
# could reach an existing row.
#
# This reads src/gui/lua/*.cpp, without comments, statement by statement and
# function by function; a statement that a line ends inside a parenthesis or
# after a comma goes on in the next line. A statement that is nothing but a call of tableLookup
# fails when its last argument is a plain name that a declaration earlier in
# the same function introduced without a value and no plain assignment gave
# one since. A declaration is a statement that opens with one of the scalar
# types the bindings read into. A lookup whose answer is tested, as in
# if (tableLookup(...)), is no such statement and is not read.
#
# Checked as text: the bindings stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-lua-lookup-defaults.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
DIR="$SRC/src/gui/lua"
[ -r "$STRIP" ] || { echo "check-lua-lookup-defaults.sh: cannot read $STRIP" >&2; exit 1; }
set -- "$DIR"/*.cpp
[ -r "$1" ] || { echo "check-lua-lookup-defaults.sh: no sources in $DIR" >&2; exit 1; }

awk -v keepstrings=0 -v mark='@@FILE ' -f "$STRIP" "$@" | awk '
function reset() { split("", unset) }
function open(t,    o, c) {
	o = gsub(/\(/, "(", t)
	c = gsub(/\)/, ")", t)
	return o - c
}
function declare(stmt,    rest, n, i, parts, d, depth, c, cur, name) {
	rest = stmt
	sub(/^[ \t]*(const[ \t]+)?(lua_Integer|lua_Unsigned|lua_Number|bool|int|long|unsigned[ \t]+int|unsigned[ \t]+long|unsigned|double|float)[ \t]+/, "", rest)
	# the declarators, split at the commas outside parentheses
	n = 0; depth = 0; cur = ""
	for (i = 1; i <= length(rest); i++) {
		c = substr(rest, i, 1)
		if (c == "(") depth++
		else if (c == ")") depth--
		if (c == "," && depth == 0) { parts[++n] = cur; cur = ""; continue }
		cur = cur c
	}
	parts[++n] = cur
	for (i = 1; i <= n; i++) {
		d = parts[i]
		sub(/^[ \t*&]*/, "", d)
		if (!match(d, /^[A-Za-z_][A-Za-z0-9_]*/)) continue
		name = substr(d, 1, RLENGTH)
		d = substr(d, RLENGTH + 1)
		if (d ~ /^[ \t]*$/) unset[name] = 1
		else delete unset[name]
	}
}
function statement(stmt,    v) {
	if (stmt ~ /^[ \t]*(const[ \t]+)?(lua_Integer|lua_Unsigned|lua_Number|bool|int|long|unsigned|double|float)[ \t]+[*&]*[A-Za-z_]/) {
		declare(stmt)
		return
	}
	if (match(stmt, /^[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*=[^=]/)) {
		v = stmt
		sub(/^[ \t]*/, "", v)
		sub(/[ \t]*=.*/, "", v)
		delete unset[v]
		return
	}
	if (stmt ~ /^[ \t]*(\(void\)[ \t]*)?tableLookup[ \t]*\(/) {
		v = stmt
		if (v !~ /\)[ \t]*$/ || v ~ /\|\||&&/) return
		sub(/\)[ \t]*$/, "", v)
		sub(/.*,[ \t]*/, "", v)
		sub(/[ \t]+$/, "", v)
		sub(/^&[ \t]*/, "", v)
		if (v !~ /^[A-Za-z_][A-Za-z0-9_]*$/) return
		lookups++
		if (v in unset) {
			print "check-lua-lookup-defaults.sh: " file ":" FNR_of_file ": the key goes into " v ", which has no value of its own" > "/dev/stderr"
			bad = 1
		}
	}
}
/^@@FILE / { file = substr($0, 8); sub(/.*\/src\//, "src/", file); FNR_of_file = 0; depth = 0; pend = ""; reset(); next }
{
	FNR_of_file++
	line = $0
	if (line ~ /^[ \t]*#/) next
	n = split(line, st, ";")
	for (k = 1; k <= n; k++) {
		s = st[k]
		# a brace closes or opens a block: what stands behind the last
		# brace of the piece is the statement
		while (match(s, /[{}]/)) {
			c = substr(s, RSTART, 1)
			if (c == "{") depth++
			else { depth--; if (depth == 0) reset() }
			s = substr(s, RSTART + 1)
			pend = ""
		}
		s = pend s
		pend = ""
		if (k < n) {
			if (depth > 0) statement(s)
		} else if (open(s) > 0 || s ~ /,[ \t]*$/)
			pend = s " "
	}
}
END {
	if (lookups < 100) {
		print "check-lua-lookup-defaults.sh: " lookups + 0 " lookups read, fewer than the 100 there are at least; the scan has stopped matching" > "/dev/stderr"
		exit 1
	}
	if (bad) exit 1
	print "check-lua-lookup-defaults.sh: " lookups " lookups whose answer is not tested, each into a variable with a value of its own"
}
'
