#!/bin/sh
# Every method of the Python binding reads the arguments of its call, both
# those given by position and the keywords, or refuses them.
#
# A method is handed both whatever the script wrote, and one that never
# looks at one of them drops it without a word: t.start(True) started the
# thread attached, showStatus(50) showed 0 and setText("x") emptied the
# text, because those read keywords only; RenderString dropped keywords.
# A method reads its arguments, maps them with CPyCallArgs or refuses them
# with pyNoArgs or pyNoKeywords, and each of those names the parameter.
#
# This reads src/gui/python/*.cpp without comments. A method is a function
# of a CPythonInst class whose first three parameters are PyObject
# pointers, its parameter list read on as many lines as it takes; it fails when its second or third parameter has no name, or
# when the name is not used in its body. Checked as text: the methods
# stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-python-call-args.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
DIR="$SRC/src/gui/python"
[ -r "$STRIP" ] || { echo "check-python-call-args.sh: cannot read $STRIP" >&2; exit 1; }
set -- "$DIR"/*.cpp
[ -r "$1" ] || { echo "check-python-call-args.sh: no sources in $DIR" >&2; exit 1; }

awk -v keepstrings=0 -v blockspace=1 -v mark='@@FILE ' -f "$STRIP" "$@" | awk '
function param(p,    q) {
	q = p
	sub(/^[ \t]*PyObject[ \t]*\*[ \t]*/, "", q)
	sub(/[ \t]*$/, "", q)
	return (q ~ /^[A-Za-z_][A-Za-z0-9_]*$/) ? q : ""
}
function open(t,    o, c) {
	o = gsub(/\(/, "(", t)
	c = gsub(/\)/, ")", t)
	return o - c
}
function header(    inner, n, p) {
	fname = sig; sub(/^[^:]*::/, "", fname); sub(/[ \t]*\(.*/, "", fname)
	inner = sig; sub(/^[^(]*\(/, "", inner); sub(/\).*/, "", inner)
	n = split(inner, p, ",")
	if (n < 3 || p[1] !~ /PyObject[ \t]*\*/ || p[2] !~ /PyObject[ \t]*\*/ || p[3] !~ /PyObject[ \t]*\*/)
		return
	a_name = param(p[2]); k_name = param(p[3])
	body = ""; inbody = 1; opened = 0
}
function uses(body, name) {
	return (" " body " ") ~ ("[^A-Za-z0-9_]" name "[^A-Za-z0-9_]")
}
function finish(    a, k, where) {
	where = file ":" line " " fname
	if (a_name == "") { print "FAIL: " where ": the positional arguments have no name"; bad++ }
	else if (!uses(body, a_name)) { print "FAIL: " where ": " a_name " is not read"; bad++ }
	if (k_name == "") { print "FAIL: " where ": the keywords have no name"; bad++ }
	else if (!uses(body, k_name)) { print "FAIL: " where ": " k_name " is not read"; bad++ }
	methods++
}
/^@@FILE / { file = substr($0, 8); sub(/.*\//, "", file); inbody = 0; insig = 0; ln = 0; next }
{ ln++ }
insig {
	sig = sig " " $0
	if (open(sig) <= 0) { insig = 0; header() }
	next
}
!inbody && /^PyObject[ \t]*\*[ \t]*CPythonInst[A-Za-z0-9_]*::[A-Za-z0-9_]+[ \t]*\(/ {
	sig = $0; line = ln
	if (open(sig) > 0) insig = 1
	else header()
	next
}
inbody {
	if ($0 ~ /^\{/) { opened = 1; next }
	if (opened && $0 ~ /^\}/) { finish(); inbody = 0; next }
	body = body " " $0
}
END {
	if (methods < 150) {
		print "FAIL: only " methods " methods of the Python binding read, expected at least 150"
		exit 1
	}
	if (bad) exit 1
	print "python call arguments: " methods " methods read their arguments"
}
'
