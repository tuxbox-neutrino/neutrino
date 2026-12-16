#!/bin/sh
# Every variable a PyArg_Parse call of the Python binding writes has the
# type its format unit writes.
#
# The parse functions take the addresses through a variable argument list,
# so no compiler compares the format with the variables: "i" writes an
# int, and where long is wider than int, as on the PC build, an int
# written into a long fills half of it, the other half keeping what it
# held. PaintBox, paintHLineRel and paintVLineRel read their coordinates
# that way once.
#
# This reads src/gui/python/*.cpp without comments, statement by statement.
# For each call of PyArg_ParseTuple or PyArg_ParseTupleAndKeywords, each
# one where a statement holds several, it takes the format, the first
# string literal of the call, and the addresses after it, and looks up the
# declaration of each name in the function the call stands in. A unit this scan does not know, a name it finds no
# declaration for, or a type that is not the one of the unit, fails.
# Checked as text: the bindings stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-python-parse-types.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
DIR="$SRC/src/gui/python"
[ -r "$STRIP" ] || { echo "check-python-parse-types.sh: cannot read $STRIP" >&2; exit 1; }
set -- "$DIR"/*.cpp
[ -r "$1" ] || { echo "check-python-parse-types.sh: no sources in $DIR" >&2; exit 1; }

awk -v keepstrings=1 -v blockspace=1 -v mark='@@FILE ' -f "$STRIP" "$@" | awk '
BEGIN {
	# the C type each unit writes, as the declarations below spell it
	t["i"] = "int"; t["p"] = "int"; t["l"] = "long"; t["k"] = "unsigned long"
	t["I"] = "unsigned int"; t["L"] = "long long"; t["K"] = "unsigned long long"
	t["h"] = "short"; t["H"] = "unsigned short"; t["b"] = "unsigned char"; t["B"] = "unsigned char"
	t["d"] = "double"; t["f"] = "float"; t["n"] = "Py_ssize_t"; t["C"] = "int"; t["c"] = "char"
	t["s"] = "const char *"; t["z"] = "const char *"; t["y"] = "const char *"
	t["O"] = "PyObject *"; t["U"] = "PyObject *"; t["S"] = "PyObject *"; t["Y"] = "PyObject *"
}
function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t]+$/, "", s); return s }
function norm(s) { gsub(/[ \t]+/, " ", s); gsub(/ \*/, "*", s); gsub(/\*/, " *", s); return trim(s) }
# a declaration statement: a type of the list, then declarators split at
# the commas outside parentheses; a pointer star stays with its name
function declare(stmt,    rest, base, n, i, parts, d, depth, c, cur, star, name) {
	rest = stmt
	if (!match(rest, /^[ \t]*(static[ \t]+)?(const[ \t]+)?(unsigned[ \t]+long[ \t]+long|long[ \t]+long|unsigned[ \t]+long|unsigned[ \t]+int|unsigned[ \t]+short|unsigned[ \t]+char|unsigned|long|int|short|char|bool|double|float|Py_ssize_t|PyObject)[ \t*]/))
		return
	base = substr(rest, RSTART, RLENGTH - 1)
	rest = substr(rest, RSTART + RLENGTH - 1)
	sub(/^[ \t]*static[ \t]+/, "", base)
	base = norm(base)
	if (base == "unsigned") base = "unsigned int"
	n = 0; depth = 0; cur = ""
	for (i = 1; i <= length(rest); i++) {
		c = substr(rest, i, 1)
		if (c == "(" || c == "[" || c == "{") depth++
		else if (c == ")" || c == "]" || c == "}") depth--
		if (c == "," && depth == 0) { parts[++n] = cur; cur = ""; continue }
		cur = cur c
	}
	parts[++n] = cur
	for (i = 1; i <= n; i++) {
		d = parts[i]
		star = ""
		while (match(d, /^[ \t]*\*/)) { star = star "*"; d = substr(d, RSTART + RLENGTH) }
		d = trim(d)
		if (!match(d, /^[A-Za-z_][A-Za-z0-9_]*/)) continue
		name = substr(d, 1, RLENGTH)
		if (substr(d, RLENGTH + 1) ~ /^[ \t]*\(/) continue
		type[name] = norm(base (star != "" ? " " star : ""))
	}
}
function check(stmt, withkw,    fmt, rest, nargs, args, i, j, u, unit, units, want, k, name, depth, c, cur) {
	if (!match(stmt, /"[^"]*"/)) { print "FAIL: " where ": no format"; bad++; return }
	fmt = substr(stmt, RSTART + 1, RLENGTH - 2)
	rest = substr(stmt, RSTART + RLENGTH)
	# the arguments after the format
	nargs = 0; depth = 0; cur = ""
	for (i = 1; i <= length(rest); i++) {
		c = substr(rest, i, 1)
		if (c == "(") depth++
		else if (c == ")") { if (depth == 0) break; depth-- }
		if (c == "," && depth == 0) { if (trim(cur) != "") args[++nargs] = trim(cur); cur = ""; continue }
		cur = cur c
	}
	if (trim(cur) != "") args[++nargs] = trim(cur)
	# the keyword list, when there is one, comes right after the format
	k = withkw ? 2 : 1
	for (i = 1; i <= length(fmt); i++) {
		u = substr(fmt, i, 1)
		if (u == "|" || u == "$" || u == "(" || u == ")") continue
		if (u == ":" || u == ";") break
		if (!(u in t)) { print "FAIL: " where ": format unit " u " is not known to this scan"; bad++; return }
		want[1] = t[u]
		units = 1
		if (substr(fmt, i + 1, 1) == "!") { print "FAIL: " where ": format unit " u "! is not known to this scan"; bad++; return }
		unit = u
		if (substr(fmt, i + 1, 1) == "#") { want[2] = "Py_ssize_t"; units = 2; unit = u "#"; i++ }
		for (j = 1; j <= units; j++) {
			if (k > nargs) { print "FAIL: " where ": format " fmt " names more than the call gives"; bad++; return }
			name = args[k++]
			if (name !~ /^&[A-Za-z_][A-Za-z0-9_]*$/) { print "FAIL: " where ": " name " is no plain address"; bad++; continue }
			name = substr(name, 2)
			if (!(name in type)) { print "FAIL: " where ": no declaration of " name " before the call"; bad++; continue }
			if (type[name] != want[j]) { print "FAIL: " where ": " name " is " type[name] ", format " unit " writes " want[j]; bad++; continue }
			vars++
		}
	}
	if (k <= nargs) { print "FAIL: " where ": the call gives more than format " fmt " names"; bad++ }
	calls++
}
/^@@FILE / { file = substr($0, 8); sub(/.*\//, "", file); ln = 0; split("", type); stmt = ""; next }
{ ln++ }
/^\{/ { split("", type) }
{
	line = $0
	while (line != "") {
		i = index(line, ";")
		j = index(line, "{"); if (j && (!i || j < i)) i = j
		j = index(line, "}"); if (j && (!i || j < i)) i = j
		if (!i) { stmt = stmt " " line; line = ""; break }
		stmt = stmt " " substr(line, 1, i - 1)
		line = substr(line, i + 1)
		if (stmt ~ /PyArg_ParseTuple(AndKeywords)?[ \t]*\(/) {
			where = file ":" ln
			# each call of the statement; its arguments end at the
			# parenthesis that closes it
			s = stmt
			while (match(s, /PyArg_ParseTuple(AndKeywords)?[ \t]*\(/)) {
				kw = (substr(s, RSTART, RLENGTH) ~ /AndKeywords/)
				s = substr(s, RSTART + RLENGTH)
				check(s, kw)
			}
		} else
			declare(stmt)
		stmt = ""
	}
}
END {
	if (calls < 40) {
		print "FAIL: only " calls " parse calls of the Python binding read, expected at least 40"
		exit 1
	}
	if (bad) exit 1
	print "python parse types: " calls " calls, " vars " variables of the type their format writes"
}
'
