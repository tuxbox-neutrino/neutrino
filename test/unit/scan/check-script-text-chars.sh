#!/bin/sh
# The sources of the script bindings and of the script API are plain ASCII,
# and a menu row of type stringinput takes the characters of the text input
# where a script names none.
#
# The Lua binding carried the default valid_chars of such a row with the
# paragraph sign encoded twice, as the bytes of "A-tilde, low quote, A-circumflex,
# paragraph sign". The input dialogs read the set as UTF-8 characters, so a row
# took three signs nobody meant. A character beyond ASCII stands in these
# files as its UTF-8 bytes in escapes, where an editor that reads the file in
# another encoding cannot change it.
#
# Fails when
#  1. a .cpp or .h under src/gui/lua, src/gui/python or src/scriptapi holds
#     a byte above 127;
#  2. SCRIPT_STRINGINPUT_CHARS is defined anywhere but once, in
#     src/scriptapi/script_stringinput.h;
#  3. lua_menue.cpp or py_menue.cpp, read with its header statement by
#     statement, does not hand a row its valid_chars in one form, with
#     nothing between these three statements:
#       std::string valid_chars = SCRIPT_STRINGINPUT_CHARS;
#       tableLookup(L, "valid_chars", valid_chars);  (pyLookupString(kwds, ...))
#       pars.valid_chars = valid_chars;
#     or the target the row opens does not copy its member into the
#     parameters of the dialog once, as pars.valid_chars = valid_chars; in a
#     function ...::exec. Any other statement that names valid_chars, other
#     than the declaration of the member, std::string valid_chars;, and its
#     setting valid_chars = _valid_chars;, fails, and so does any other write
#     to a member valid_chars, a set written out among them, and any other
#     statement that names a member valid_chars. The one exception is the
#     new of a row's target, CLuaMenuStringinput or CPyMenuStringinput,
#     which takes it as a copy: pars.valid_chars has to be one of its
#     arguments as it stands, not part of one, and the statement names
#     valid_chars once.
#
# Checked as text: the bindings stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-script-text-chars.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
[ -r "$STRIP" ] || { echo "check-script-text-chars.sh: cannot read $STRIP" >&2; exit 1; }
fail=0
files=0
for d in src/gui/lua src/gui/python src/scriptapi; do
	[ -d "$SRC/$d" ] || { echo "check-script-text-chars.sh: no directory $d" >&2; exit 1; }
	for f in "$SRC/$d"/*.cpp "$SRC/$d"/*.h; do
		[ -r "$f" ] || continue
		files=`expr $files + 1`
		if grep -n "`printf '[\200-\377]'`" "$f" >/dev/null; then
			grep -n "`printf '[\200-\377]'`" "$f" | cut -d: -f1 | while read -r n; do
				echo "check-script-text-chars.sh: ${f#$SRC/}:$n: a byte beyond ASCII" >&2
			done
			fail=1
		fi
	done
done
if [ "$files" -lt 100 ]; then
	echo "check-script-text-chars.sh: $files files read, fewer than the 100 there are at least" >&2
	exit 1
fi

defs=`grep -rn '^[ 	]*#[ 	]*define[ 	][ 	]*SCRIPT_STRINGINPUT_CHARS[ 	]' "$SRC/src" --include='*.h' --include='*.cpp' | sed "s|^$SRC/||"`
if [ "`echo "$defs" | grep -c .`" -ne 1 ] || ! echo "$defs" | grep -q '^src/scriptapi/script_stringinput.h:'; then
	echo "check-script-text-chars.sh: SCRIPT_STRINGINPUT_CHARS is not defined once, in src/scriptapi/script_stringinput.h:" >&2
	echo "$defs" >&2
	fail=1
fi

for f in src/gui/lua/lua_menue src/gui/python/py_menue; do
	for e in cpp h; do
		[ -r "$SRC/$f.$e" ] || { echo "check-script-text-chars.sh: cannot read $f.$e" >&2; exit 1; }
	done
	if ! awk -v keepstrings=1 -v mark='@@FILE ' -f "$STRIP" "$SRC/$f.cpp" "$SRC/$f.h" | awk -v b="$f" '
		BEGIN { sq = sprintf("%c", 39) }
		function squeeze(s) { gsub(/[ \t]+/, " ", s); sub(/^ /, "", s); sub(/ $/, "", s); return s }
		function no(where, why) { print "check-script-text-chars.sh: " where ": " why > "/dev/stderr"; bad = 1 }
		# whether t hands pars.valid_chars, as one of its arguments, to the
		# new of a row target and names valid_chars nowhere else
		function rowtarget(t,    s, c, d, i, a, n, k, parts, hits) {
			s = t
			if (gsub(/valid_chars/, "&", s) != 1) return 0
			gsub(/"([^"\\]|\\.)*"/, "\"\"", s)
			if (!match(s, /(^|[^A-Za-z0-9_])new (CLuaMenuStringinput|CPyMenuStringinput) ?[(]/)) return 0
			d = 1; a = ""
			for (i = RSTART + RLENGTH; i <= length(s); i++) {
				c = substr(s, i, 1)
				if (c == "(") { d++; continue }
				if (c == ")") { d--; if (d == 0) break; continue }
				if (d == 1) a = a c
			}
			if (d != 0) return 0
			n = split(a, parts, ",")
			hits = 0
			for (k = 1; k <= n; k++) {
				gsub(/ /, "", parts[k])
				if (parts[k] == "pars.valid_chars") hits++
			}
			return hits == 1
		}
		function stmt(s, where,    t, isa, isb, isc) {
			t = squeeze(s)
			if (t == "") return
			isa = (t == "std::string valid_chars = SCRIPT_STRINGINPUT_CHARS")
			isb = (t ~ /^(tableLookup|pyLookupString) ?[(][^,]*, ?"valid_chars" ?, ?valid_chars ?[)]$/)
			isc = (t == "pars.valid_chars = valid_chars")
			if ((step == 1 && !isb) || (step == 2 && !isc)) {
				no(where, "not the next statement of std::string valid_chars = SCRIPT_STRINGINPUT_CHARS;, its lookup and pars.valid_chars = valid_chars;")
				step = 0
			}
			if (isa && step == 0) { step = 1; rows++; return }
			if (isb && step == 1) { step = 2; return }
			if (isc && step == 2) { step = 0; return }
			if (isc && fn ~ /::exec$/) { execs++; return }
			if (t ~ /(^|[^A-Za-z0-9_.>])valid_chars([^A-Za-z0-9_]|$)/ && t != "std::string valid_chars" && t != "valid_chars = _valid_chars")
				no(where, "valid_chars named other than in the row, the copy in the exec of its target, the member and its setting")
			else if (t ~ /(\.|->) ?valid_chars ?(=[^=]|\+=|\[|\. ?(assign|append|insert|replace|erase|clear|push_back|pop_back|swap|resize) ?[(])/)
				no(where, "a member valid_chars written other than as pars.valid_chars = valid_chars;")
			else if (t ~ /(\.|->) ?valid_chars([^A-Za-z0-9_]|$)/ && !rowtarget(t))
				no(where, "a member valid_chars used other than in pars.valid_chars = valid_chars; or as an argument of its own of the new of a row target")
		}
		function brace(c, where) {
			if (step != 0) { no(where, "the row ends before pars.valid_chars = valid_chars;"); step = 0 }
			if (c == "{") {
				if (depth == 0) { fn = squeeze(pend); sub(/ ?[(].*/, "", fn); sub(/.* /, "", fn) }
				depth++
			} else if (depth > 0)
				depth--
		}
		/^@@FILE / { file = substr($0, 8); sub(/.*\/src\//, "src/", file); ln = 0; depth = 0; pend = ""; fn = ""; next }
		{ ln++ }
		/^[ \t]*#/ { next }
		{
			line = $0; inq = 0
			for (i = 1; i <= length(line); i++) {
				c = substr(line, i, 1)
				if (inq) {
					if (c == "\\") { pend = pend c substr(line, i + 1, 1); i++; continue }
					if (c == q) inq = 0
					pend = pend c
					continue
				}
				if (c == "\"" || c == sq) { inq = 1; q = c; pend = pend c; continue }
				if (c == ";" || c == "{" || c == "}") {
					stmt(pend, at)
					if (c != ";") brace(c, file ":" ln)
					pend = ""
					continue
				}
				if (pend ~ /^[ \t]*$/ && c !~ /[ \t]/) at = file ":" ln
				pend = pend c
			}
			pend = pend " "
		}
		END {
			if (step != 0) no(at, "the row ends before pars.valid_chars = valid_chars;")
			if (rows != 1) no(b, rows + 0 " rows start valid_chars at SCRIPT_STRINGINPUT_CHARS, not one")
			if (execs != 1) no(b, execs + 0 " targets copy pars.valid_chars = valid_chars; in an exec, not one")
			exit bad
		}'; then
		fail=1
	fi
done

[ $fail -eq 0 ] || exit 1
echo "check-script-text-chars.sh: $files files of the script bindings and the script API are ASCII; both menus hand a row SCRIPT_STRINGINPUT_CHARS or the set the script names"
