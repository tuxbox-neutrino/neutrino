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

[ $fail = 0 ] || exit 1
echo "check-script-screenshot.sh: ScriptVideo::screenshot asks screenshotNameOk before it builds its path in /tmp"
