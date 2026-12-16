#!/bin/sh
# No method of the Python binding returns NULL right after clearing the
# error.
#
# A function that answers Python with NULL has to leave an exception set;
# without one Python raises SystemError, "error return without exception
# set", which names no cause. Eighteen constructors cleared the MemoryError
# of a failed tp_alloc before returning NULL that way.
#
# This reads src/gui/python/*.cpp without comments, statement by statement
# through each function Python calls: those of a CPythonInst class that
# answer a PyObject pointer, and the static ones that take a type or an
# object and then the arguments of a call or the closure of an attribute.
# A statement ends at a semicolon outside parentheses or at a brace,
# wherever on a line it starts and over as many lines as it takes. A
# PyErr_Clear() is followed to the end of the block it stands in; a
# return NULL there fails, unless a call that sets an error came between,
# PyErr_SetString, PyErr_SetObject, PyErr_SetNone, PyErr_Format,
# PyErr_NoMemory or PyErr_Restore, in the block of the return or one
# around it. A call in a statement that starts with if, else, for or
# while counts for no block, as the head may pass it by, nor does one in
# a block that has closed again: the path past it may set nothing. Braces
# are taken in the order they stand, so that each branch of "} else {" is
# a block of its own.
# Checked as text: the methods stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-python-error-kept.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
DIR="$SRC/src/gui/python"
[ -r "$STRIP" ] || { echo "check-python-error-kept.sh: cannot read $STRIP" >&2; exit 1; }
set -- "$DIR"/*.cpp
[ -r "$1" ] || { echo "check-python-error-kept.sh: no sources in $DIR" >&2; exit 1; }

awk -v keepstrings=0 -v blockspace=1 -v mark='@@FILE ' -f "$STRIP" "$@" | awk '
# one statement, or what comes before a brace, at depth d; cnd: it stands
# under a control head without braces of its own
function stretch(s, d, cnd) {
	if (s ~ /PyErr_(SetString|SetObject|SetNone|Format|NoMemory|Restore)[ \t]*\(/ && !cnd)
		if (setd < 0 || d < setd) setd = d
	if (s ~ /PyErr_Clear[ \t]*\(/) { cleared = 1; cdepth = d; cline = ln; setd = -1; clears++ }
	if (cleared && s ~ /return[ \t]+NULL[ \t]*;/ && (setd < 0 || d < setd)) {
		print "FAIL: " file ":" ln ": returns NULL after the error was cleared on line " cline
		bad++
		cleared = 0
	}
}
/^@@FILE / { file = substr($0, 8); sub(/.*\//, "", file); ln = 0; infunc = 0; next }
{ ln++ }
/^PyObject[ \t]*\*[ \t]*CPythonInst[A-Za-z0-9_]*::[A-Za-z0-9_]+[ \t]*\(/ ||
/^static[ \t]+PyObject[ \t]*\*[ \t]*[A-Za-z0-9_]+[ \t]*\((PyTypeObject|PyObject)[ \t]*\*[^,]*,[ \t]*(PyObject|void)[ \t]*\*/ {
	infunc = 1; depth = 0; pd = 0; pend = ""; cleared = 0; setd = -1; funcs++
}
!infunc { next }
/^[ \t]*#/ { next }
{
	line = $0
	for (i = 1; i <= length(line); i++) {
		c = substr(line, i, 1)
		if (c == "(") pd++
		else if (c == ")") pd--
		else if (c == ";" && pd <= 0) {
			stretch(pend c, depth, pend ~ /^[ \t]*(else|if|for|while)([ \t(]|$)/)
			pend = ""
			# a declaration ends before a body
			if (depth == 0) { infunc = 0; break }
			continue
		} else if (c == "{" || c == "}") {
			stretch(pend, depth, pend ~ /^[ \t]*(else|if|for|while)([ \t(]|$)/)
			pend = ""
			if (c == "{") depth++
			else {
				depth--
				if (setd >= 0 && depth < setd) setd = -1
				if (cleared && depth < cdepth) cleared = 0
				if (depth <= 0) { infunc = 0; break }
			}
			continue
		}
		pend = pend c
	}
	pend = pend " "
}
END {
	if (funcs < 150 || clears < 10) {
		print "FAIL: only " funcs " functions and " clears " clears of the Python binding read, expected at least 150 and 10"
		exit 1
	}
	if (bad) exit 1
	print "python errors kept: " funcs " functions, " clears " clears, none before return NULL"
}
'
