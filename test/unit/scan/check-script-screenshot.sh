#!/bin/sh
# video:Screenshot writes its picture to "/tmp/" + name + ".png". The script
# API asks screenshotNameOk about the name first, the rule the unit cases
# [screenshotname] pin, and takes no picture for a name the rule refuses.
#
# This holds ScriptVideo::screenshot (src/scriptapi/script_video.cpp) to one
# form:
#  1. its body opens with its #ifdef SCREENSHOT arm, with nothing before
#     it, the first statement in that arm is
#     if (!screenshotNameOk(name)), and what that guards is return false;
#  2. no other preprocessor line stands between the start of the arm and the
#     construction of the CScreenShot, and the check and the construction
#     stand at the top level of the function, so one is compiled where the
#     other is;
#  3. the construction is CScreenShot shot("/tmp/" + name + ".png", with
#     blanks free only between the tokens and the two literals as written,
#     the arm holds no backslash (the comment stripper drops a backslash and
#     the character after it from a literal), the word name stands in the arm
#     twice, in the check and in the path, and the function's first
#     parameter is const std::string &name;
#  4. no .cpp under src/scriptapi names CScreenShot elsewhere, other than as
#     CScreenShot::.
# and the two bindings to taking their picture through it:
#  5. no .cpp under src/gui/lua or src/gui/python names CScreenShot at all,
#     lua_video.cpp and py_video.cpp each hold the literal "Screenshot" once,
#     as the name of an entry, read across lines, of the table that holds
#     the methods of a video object, above the entry that ends the table
#     (its first field NULL, nullptr or 0), and such an entry stands below
#     it: the luaL_Reg table that luaL_setfuncs(L, <table>, 0) puts into the
#     metatable luaL_newmetatable made right before it, of the class whose
#     metatable luaL_getmetatable fetches for lua_setmetatable(L, -2)
#     somewhere in the file (which function does that is not read), and the
#     PyMethodDef table that Py_tp_methods gives the type. The function that
#     entry names, defined in the same file, calls ScriptVideo::screenshot(.
# Another form that is as right, such as the check before the #ifdef, its
# answer kept in a variable or a backslash in a comment in the arm, fails it
# too and changes together with it.
#
# Checked as text: the script API stands in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-script-screenshot.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
VIDEO=src/scriptapi/script_video.cpp
STRIP="$HERE/strip-comments.awk"
for f in "$SRC/$VIDEO" "$STRIP"; do
	[ -r "$f" ] || { echo "check-script-screenshot.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0

# ctorat(s): the position of the first word CScreenShot in s that is not
# followed by ::, or 0. ctorcount(s): how many there are.
CTOR='
function ctorat(s,    p, off, b, a, rest) {
	off = 0
	while ((p = index(s, "CScreenShot")) > 0) {
		b = p > 1 ? substr(s, p - 1, 1) : ""
		rest = substr(s, p + 11)
		a = substr(rest, 1, 1)
		sub(/^[ \t]*/, "", rest)
		if (b !~ /[A-Za-z0-9_]/ && a !~ /[A-Za-z0-9_]/ && substr(rest, 1, 2) != "::")
			return off + p
		off += p + 10
		s = substr(s, p + 11)
	}
	return 0
}
function ctorcount(s,    c, p) {
	c = 0
	while ((p = ctorat(s)) > 0) {
		c++
		s = substr(s, p + 11)
	}
	return c
}
'

# The source three times, line for line: the code with each literal as a
# digit (for statements, braces and words), the code with its literals
# (for the path), and the text as written (for backslashes).
awk -v keepstrings=0 -f "$STRIP" "$SRC/$VIDEO" > "$tmp/code"
awk -v keepstrings=1 -f "$STRIP" "$SRC/$VIDEO" > "$tmp/text"
for f in "$tmp/code" "$tmp/text" "$SRC/$VIDEO"; do
	[ -s "$f" ] || { echo "check-script-screenshot.sh: $f is empty; the scan has stopped matching" >&2; exit 1; }
done

# 1. to 3. ScriptVideo::screenshot.
awk -v v="$VIDEO" "$CTOR"'
function squeeze(s) {
	gsub(/[ \t]+/, " ", s)
	sub(/^ /, "", s)
	sub(/ $/, "", s)
	return s
}
function words(s, w,    a, k, i, c) {
	gsub(/[^A-Za-z0-9_]+/, " ", s)
	k = split(s, a, " ")
	c = 0
	for (i = 1; i <= k; i++)
		if (a[i] == w)
			c++
	return c
}
function braces(s,    o) {
	o = gsub(/[{]/, "{", s)
	return o - gsub(/[}]/, "}", s)
}
FNR == 1 { file++ }
file == 1 { code[FNR] = $0; n = FNR; next }
file == 2 { text[FNR] = $0; next }
{ raw[FNR] = $0 }
END {
	fs = 0
	for (i = 1; i <= n && !fs; i++)
		if (index(code[i], "bool ScriptVideo::screenshot(") == 1)
			fs = i
	if (!fs) {
		print v ": no bool ScriptVideo::screenshot(; the scan has stopped matching" > "/dev/stderr"
		exit 1
	}
	fe = 0
	for (i = fs + 1; i <= n && !fe; i++)
		if (code[i] ~ /^}/)
			fe = i
	as = 0
	for (i = fs + 1; i < fe && !as; i++)
		if (code[i] ~ /^[ \t]*#[ \t]*ifdef[ \t]+SCREENSHOT[ \t]*$/)
			as = i
	if (!as) {
		print v ": ScriptVideo::screenshot has no #ifdef SCREENSHOT arm; the scan has stopped matching" > "/dev/stderr"
		exit 1
	}
	# the arm ends at its own #else, #elif or #endif
	ae = 0
	nest = 0
	for (i = as + 1; i < fe && !ae; i++) {
		if (code[i] ~ /^[ \t]*#[ \t]*if/) {
			nest++
		} else if (code[i] ~ /^[ \t]*#[ \t]*endif/) {
			if (nest) { nest-- } else { ae = i }
		} else if (!nest && code[i] ~ /^[ \t]*#[ \t]*el(se|if)/) {
			ae = i
		}
	}
	cl = 0
	for (i = as + 1; i < ae && !cl; i++)
		if (ctorat(code[i]))
			cl = i
	if (!ae || !cl) {
		print v ": no CScreenShot is built in the #ifdef SCREENSHOT arm of ScriptVideo::screenshot; the scan has stopped matching" > "/dev/stderr"
		exit 1
	}
	bad = 0

	# 1. the arm opens the body, and the first statement of the arm
	pre = ""
	for (i = fs; i < as; i++)
		pre = pre " " code[i]
	ob = index(pre, "{")
	if (!ob || squeeze(substr(pre, ob + 1)) != "") {
		print v ": something stands before the #ifdef SCREENSHOT arm in the body of ScriptVideo::screenshot" > "/dev/stderr"
		bad = 1
	}
	arm = ""
	for (i = as + 1; i < ae; i++) {
		s = squeeze(code[i])
		if (s != "")
			arm = arm (arm == "" ? "" : " ") s
	}
	if (arm !~ /^if ?[(] ?! ?screenshotNameOk ?[(] ?name ?[)] ?[)] ?(return false ?;|[{] ?return false ?; ?[}])/) {
		print v ": the first statement in the #ifdef SCREENSHOT arm of ScriptVideo::screenshot is not if (!screenshotNameOk(name)) guarding return false;" > "/dev/stderr"
		bad = 1
	}

	# 2. compiled together
	for (i = as + 1; i < cl; i++)
		if (code[i] ~ /^[ \t]*#/) {
			print v ": line " i ", a preprocessor line, stands between #ifdef SCREENSHOT and the construction of the CScreenShot" > "/dev/stderr"
			bad = 1
		}
	d = 0
	for (i = fs; i < as; i++)
		d += braces(code[i])
	top = d
	for (i = as; i < cl; i++)
		d += braces(code[i])
	d += braces(substr(code[cl], 1, ctorat(code[cl]) - 1))
	if (top != 1 || d != 1) {
		print v ": the check and the construction of the CScreenShot do not both stand at the top level of ScriptVideo::screenshot" > "/dev/stderr"
		bad = 1
	}

	# 3. the path is built from the name that was checked
	t = ""
	for (i = cl; i < ae; i++)
		t = t (i == cl ? "" : " ") text[i]
	if (substr(t, ctorat(t)) !~ /^CScreenShot[ \t]+shot[ \t]*[(][ \t]*"\/tmp\/"[ \t]*[+][ \t]*name[ \t]*[+][ \t]*"[.]png"[ \t]*,/) {
		print v ": the CScreenShot of ScriptVideo::screenshot is not built as shot(\"/tmp/\" + name + \".png\", ..." > "/dev/stderr"
		bad = 1
	}
	for (i = as; i <= ae; i++)
		if (index(raw[i], "\\")) {
			print v ": line " i " in the #ifdef SCREENSHOT arm holds a backslash, which the scan does not read past" > "/dev/stderr"
			bad = 1
		}
	c = 0
	for (i = as + 1; i < ae; i++)
		c += words(code[i], "name")
	if (c != 2) {
		print v ": the #ifdef SCREENSHOT arm of ScriptVideo::screenshot uses name " c " time" (c == 1 ? "" : "s") ", not twice (the check and the path)" > "/dev/stderr"
		bad = 1
	}
	if (code[fs] !~ /^bool ScriptVideo::screenshot[(][ \t]*const[ \t]+std::string[ \t]*&[ \t]*name[ \t]*,/) {
		print v ": the first parameter of ScriptVideo::screenshot is not const std::string &name" > "/dev/stderr"
		bad = 1
	}
	exit bad
}' "$tmp/code" "$tmp/text" "$SRC/$VIDEO" || fail=1

# 4. Every CScreenShot of the script API.
: > "$tmp/ctors"
for f in "$SRC"/src/scriptapi/*.cpp; do
	awk -v keepstrings=0 -f "$STRIP" "$f" > "$tmp/one"
	n=`awk "$CTOR"'{ c += ctorcount($0) } END { print c + 0 }' "$tmp/one"`
	[ "$n" = 0 ] || echo "${f#$SRC/} $n" >> "$tmp/ctors"
done
if [ "`cat "$tmp/ctors"`" != "$VIDEO 1" ]; then
	echo "src/scriptapi: CScreenShot is named other than in the one construction in $VIDEO:" >&2
	sed 's/^/  /' "$tmp/ctors" >&2
	fail=1
fi

# 5. The bindings.
for d in src/gui/lua src/gui/python; do
	for f in "$SRC/$d"/*.cpp; do
		[ -r "$f" ] || { echo "check-script-screenshot.sh: no .cpp in $d; the scan has stopped matching" >&2; exit 1; }
		if awk -v keepstrings=0 -f "$STRIP" "$f" | grep -q 'CScreenShot'; then
			echo "${f#$SRC/}: names CScreenShot; a binding takes its picture through ScriptVideo::screenshot" >&2
			fail=1
		fi
	done
done
for b in "src/gui/lua/lua_video.cpp" "src/gui/python/py_video.cpp"; do
	[ -r "$SRC/$b" ] || { echo "check-script-screenshot.sh: cannot read $SRC/$b" >&2; exit 1; }
	awk -v keepstrings=0 -f "$STRIP" "$SRC/$b" > "$tmp/code"
	# the file as one line, so that an entry reads the same whether its
	# handler stands on the line of its name or on the next
	awk -v keepstrings=1 -f "$STRIP" "$SRC/$b" | awk '{ printf "%s ", $0 } END { print "" }' > "$tmp/text"
	n=`awk '{ n += gsub(/"Screenshot"/, "") } END { print n + 0 }' "$tmp/text"`
	sed -n -e 's/.*{[ 	]*"Screenshot"[ 	]*,[ 	]*\([A-Za-z_][A-Za-z0-9_:]*\).*/\1/p' \
		-e 's/.*PY_METHODDEF[ 	]*([ 	]*"Screenshot"[ 	]*,[ 	]*\([A-Za-z_][A-Za-z0-9_:]*\).*/\1/p' \
		"$tmp/text" > "$tmp/handler"
	if [ "$n" -ne 1 ] || [ `wc -l < "$tmp/handler"` -ne 1 ]; then
		echo "$b: registers not one method \"Screenshot\" with a handler (the literal stands $n times)" >&2
		fail=1
		continue
	fi
	h=`cat "$tmp/handler"`
	# the table the entry stands in: the last one declared before it, and
	# not closed before it; with " end" where an entry that ends the table,
	# its first field NULL, nullptr or 0, stands before it, and with " open"
	# where none stands after it before the table closes. Other literals are
	# blanked first, so that a brace in one is no entry.
	t=`awk '{
		p = index($0, "\"Screenshot\"")
		if (p == 0) exit
		rest = substr($0, 1, p - 1); after = substr($0, p + 12); name = ""
		gsub(/"([^"\\\\]|\\\\.)*"/, "\"\"", rest); gsub(/"([^"\\\\]|\\\\.)*"/, "\"\"", after)
		while (match(rest, /(PyMethodDef|luaL_Reg)[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\[[ \t]*\]/)) {
			m = substr(rest, RSTART, RLENGTH); rest = substr(rest, RSTART + RLENGTH)
			sub(/[ \t]*\[.*/, "", m); sub(/.*[ \t]/, "", m); name = m
		}
		if (name == "" || rest ~ /}[ \t]*;/) exit
		end = "[{][ \t]*((NULL|nullptr|0)[ \t]*)?[,}]"
		if (match(after, /}[ \t]*;/)) after = substr(after, 1, RSTART - 1)
		if (rest ~ end) print name " end"
		else if (after !~ end) print name " open"
		else print name
	}' "$tmp/text"`
	# Lua: the table goes into the metatable of a class right after
	# luaL_newmetatable, and the new of a video object sets that metatable
	case $t in
	"")
		echo "$b: \"Screenshot\" is no entry of a table that holds the methods of a video object" >&2
		fail=1 ;;
	*" end")
		echo "$b: \"Screenshot\" stands below the entry that ends ${t% end}, where registration stops" >&2
		fail=1 ;;
	*" open")
		echo "$b: no entry ends ${t% open} after \"Screenshot\", so registration does not stop at the table's end" >&2
		fail=1 ;;
	*)
		case $b in
		*lua*)
			cls=`sed -n "s/.*luaL_newmetatable[ 	]*([ 	]*L[ 	]*,[ 	]*\([A-Za-z_][A-Za-z0-9_]*\)[ 	]*)[ 	]*;[ 	]*luaL_setfuncs[ 	]*([ 	]*L[ 	]*,[ 	]*$t[ 	]*,[ 	]*0[ 	]*).*/\1/p" "$tmp/text"`
			[ "`echo "$cls" | grep -c .`" -eq 1 ] || cls=
			reg="luaL_getmetatable[ 	]*([ 	]*L[ 	]*,[ 	]*$cls[ 	]*)[ 	]*;[ 	]*lua_setmetatable[ 	]*([ 	]*L[ 	]*,[ 	]*-2[ 	]*)" ;;
		*)
			cls=-
			reg="Py_tp_methods[ 	]*,[ 	]*\(([ 	]*void[ 	]*\*[ 	]*)[ 	]*\)\{0,1\}$t[ 	]*}" ;;
		esac
		if [ -z "$cls" ] || ! grep -q "$reg" "$tmp/text"; then
			echo "$b: \"Screenshot\" is no entry of the table that holds the methods of a video object (it stands in $t)" >&2
			fail=1
		fi ;;
	esac
	# the definition of the handler: at the start of a line, not a
	# declaration, its body up to the brace that closes it there
	if ! awk -v h="$h" '
		!inb && $0 ~ /^[A-Za-z]/ && $0 ~ ("(^|[^A-Za-z0-9_:])" h "[ \t]*[(]") && $0 !~ /;[ \t]*$/ { inb = 1; found++; next }
		inb && /^}/ { inb = 0; next }
		inb && /ScriptVideo[ \t]*::[ \t]*screenshot[ \t]*[(]/ { calls = 1 }
		END { exit !(found == 1 && calls) }' "$tmp/code"; then
		echo "$b: $h, the handler of \"Screenshot\", does not call ScriptVideo::screenshot" >&2
		fail=1
	fi
done

[ $fail = 0 ] || exit 1
echo "check-script-screenshot.sh: ScriptVideo::screenshot asks screenshotNameOk before it builds its path in /tmp, and both bindings take their picture through it"
