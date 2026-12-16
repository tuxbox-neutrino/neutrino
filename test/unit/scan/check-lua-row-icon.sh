#!/bin/sh
# A row of a Lua menu hands the dialog it opens a text for its icon, also
# where the script named none.
#
# ScriptMenu keeps the icon a script wrote with keepName(), which answers
# NULL for an empty text, and hands that pointer to the binding that builds
# the row's target; the Lua targets keep it as a const char *. The script
# API's dialog parameters keep the icon as a std::string, which cannot be
# assigned a null pointer: a stringinput row without icon= assigned it there,
# and Neutrino crashed when the row was opened.
#
# This reads each src/gui/lua/*.cpp after its own header, without comments,
# statement by statement. A name ending in icon that a declaration there
# makes a char pointer, a member, a parameter or a variable, must not be
# assigned to a field (a.b = icon;, a->b = icon;) nor go into a std::string
# (std::string s = icon, std::string(icon), .assign(icon), s = icon; or
# s += icon; where a declaration there makes s a std::string) without the
# statement testing it, as pars.icon = icon ? icon : NEUTRINO_ICON_EDIT; does.
# Such a test, icon ? icon : or icon != NULL ? icon :, has to test the pointer
# it hands on and give a text where it is NULL: a literal or a name, but not
# NULL, nullptr, 0 or another such pointer. A name is read through . and ->:
# this->icon counts as icon, a member of another object, pars.icon say, as a
# text, whatever its type, which the scan does not know. The scan fails as
# well when it reads no such tested statement, so that a scan that stops
# matching does not pass.
#
# Checked as text: the bindings stand in no LDADD of the unit tests.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-lua-row-icon.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
DIR="$SRC/src/gui/lua"
[ -r "$STRIP" ] || { echo "check-lua-row-icon.sh: cannot read $STRIP" >&2; exit 1; }
set -- "$DIR"/*.cpp
[ -r "$1" ] || { echo "check-lua-row-icon.sh: no sources in $DIR" >&2; exit 1; }
# each .cpp after its header, where the header has the same name
for f in "$@"; do
	h="${f%.cpp}.h"
	[ -r "$h" ] && set -- "$@" "$h"
	set -- "$@" "$f"
	shift
done

awk -v keepstrings=1 -v mark='@@FILE ' -f "$STRIP" "$@" | awk '
BEGIN { sq = sprintf("%c", 39) }
function squeeze(s) { gsub(/[ \t]+/, " ", s); sub(/^ /, "", s); sub(/ $/, "", s); return s }
# the last name in s
function lastname(s) { sub(/[^A-Za-z0-9_]+$/, "", s); sub(/.*[^A-Za-z0-9_]/, "", s); return s }
# the names ending in icon that a declaration in s makes char pointers
function pointers(s,    rest, m) {
	rest = s
	while (match(rest, /(^|[^A-Za-z0-9_])char ?[*] ?(const ?)?[A-Za-z0-9_]*icon([^A-Za-z0-9_]|$)/)) {
		m = substr(rest, RSTART, RLENGTH)
		ptr[lastname(m)] = 1
		rest = substr(rest, RSTART + RLENGTH)
	}
	rest = s
	while (match(rest, /std::string ?&? ?[A-Za-z_][A-Za-z0-9_]*/)) {
		strs[lastname(substr(rest, RSTART, RLENGTH))] = 1
		rest = substr(rest, RSTART + RLENGTH)
	}
}
function stmt(s, where,    t, m, lhs, cnd, fb) {
	t = squeeze(s)
	if (t == "") return
	pointers(t)
	if (match(t, /[A-Za-z0-9_]*icon( ?!= ?(NULL|nullptr|0))? ?[?] ?[A-Za-z0-9_]*icon ?:/)) {
		m = substr(t, RSTART, RLENGTH)
		cnd = m; sub(/[^A-Za-z0-9_].*/, "", cnd)
		sub(/ ?:$/, "", m); m = lastname(m)
		# what stands after the colon, past a cast: a literal, or a name,
		# read through . and -> to the last one; a member of this counts
		# as the name, one of another object as a text
		fb = substr(t, RSTART + RLENGTH); sub(/^ /, "", fb)
		while (fb ~ /^[(][^()"]*[)]/) sub(/^[(][^()"]*[)] ?/, "", fb)
		other = 0
		if (fb ~ /^"/) fb = "\"\""
		else {
			match(fb, /^[A-Za-z0-9_:]*( ?(\.|->) ?[A-Za-z0-9_:]+)*/)
			fb = substr(fb, 1, RLENGTH)
			other = (fb ~ /(\.|->)/ && fb !~ /^this ?-> ?[A-Za-z0-9_:]+$/)
			fb = lastname(fb)
		}
		if (m in ptr) {
			if (cnd != m || fb == "" || fb ~ /^(NULL|nullptr|0|0L)$/ || (!other && (fb in ptr))) {
				print "check-lua-row-icon.sh: " where ": the char pointer " m ", NULL where the script named no icon, is tested without a text for NULL" > "/dev/stderr"
				bad = 1
			} else
				tested++
		}
		return
	}
	if (match(t, /(\.|->) ?[A-Za-z_][A-Za-z0-9_]* ?= ?[A-Za-z0-9_]*icon$/) ||
	    match(t, /std::string [A-Za-z_][A-Za-z0-9_]* ?(= ?[A-Za-z0-9_]*icon$|[({] ?[A-Za-z0-9_]*icon ?[)}]$)/) ||
	    match(t, /std::string ?[({] ?[A-Za-z0-9_]*icon ?[)}]/) ||
	    match(t, /[.] ?assign ?[(] ?[A-Za-z0-9_]*icon ?[)]/)) {
		m = lastname(substr(t, RSTART, RLENGTH))
		if (m in ptr) {
			print "check-lua-row-icon.sh: " where ": the char pointer " m ", NULL where the script named no icon, goes into a text without a test" > "/dev/stderr"
			bad = 1
		}
	} else if (match(t, /^[A-Za-z_][A-Za-z0-9_]* ?[+]?= ?[A-Za-z0-9_]*icon$/)) {
		m = lastname(t)
		lhs = t; sub(/[ +=].*/, "", lhs)
		if ((m in ptr) && (lhs in strs)) {
			print "check-lua-row-icon.sh: " where ": the char pointer " m ", NULL where the script named no icon, goes into the text " lhs " without a test" > "/dev/stderr"
			bad = 1
		}
	}
}
/^@@FILE / {
	name = substr($0, 8); sub(/.*\/src\//, "src/", name)
	# a header starts the names anew, and so does a .cpp without one
	if (name ~ /[.]h$/ || name != base ".cpp") { split("", ptr); split("", strs) }
	base = name; sub(/[.][^.]*$/, "", base)
	file = name; ln = 0; pend = ""; next
}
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
		if (c == ";" || c == "{" || c == "}") { stmt(pend, at); pend = ""; continue }
		if (pend ~ /^[ \t]*$/ && c !~ /[ \t]/) at = file ":" ln
		pend = pend c
	}
	pend = pend " "
}
END {
	if (tested < 1) {
		print "check-lua-row-icon.sh: no char pointer of an icon is tested before it goes into a text; the scan has stopped matching" > "/dev/stderr"
		exit 1
	}
	if (bad) exit 1
	print "check-lua-row-icon.sh: the char pointers of the Lua rows icons are tested before they go into a text (" tested " statements)"
}
'
