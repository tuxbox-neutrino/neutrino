#!/bin/sh
# The channel lists of the GUI belong to the main loop. channelsInit() deletes
# TVchannelList, RADIOchannelList and the bouquet lists and creates them anew
# without a lock, and channelList and bouquetList stay aliases of the deleted
# objects until SetChannelMode() points them at the new ones. A reader on any
# other thread that reaches one of them in that window reads freed memory.
#
# The web servers and the API layer answer on threads of their own, so none of
# their code may name one of these lists, and the application's functions that
# answer the API on those threads may not either. What those threads read of the
# application's state instead is declared std::atomic<int>.
#
# Three rules:
#   R1  no source file under src/nhttpd, src/httpd or src/coreapi names a list
#       channelsInit() deletes, channelList or bouquetList;
#   R2  no body of a coreapi::application... function in src/neutrino.cpp and
#       none of CNeutrinoApp::zapPossible names one of them, and coreapi is
#       neither opened there as a namespace block nor given an alias, which
#       would hold such a function where R2 does not read it;
#   R3  the class CNeutrinoApp in src/neutrino.h declares mode, lastMode,
#       recordingstatus and activeList each once as std::atomic<int> and none
#       of them as a plain int, one declaration per line.
#
# The names are banned as words, not only as the application's members: a local
# variable called channelList in web code is a finding as well, and so is a
# parameter of that name in a function R2 reads, whose signature counts as part
# of it. That is on purpose, so that no reader of the lists can hide behind a
# name of its own.
#
# The set of lists is read out of channelsInit's own deletes, also where one
# names its list through this-> or (this)->, so a list added there and named
# like the others, TV, RADIO or All in front and List at the end, is covered
# here without an edit; one deleted through another expression is not.
# A carriage return at the end of a line is dropped, as the compiler takes CR LF
# for a line end. Comments, string literals and #if 0 blocks are then blanked,
# so the scan reads what the compiler reads, line for line; a block comment
# leaves a blank, so the tokens on either side of it stay apart. A name counts
# as a whole word only, so the API layer's own types ChannelList and
# BouquetList, and longer names that contain one, are no hit.
# What it cannot see: a reader that reaches the lists through a helper outside
# these files and bodies, a wrong value stored into activeList, braces that
# balance only across the branches of an #if inside one of the R2 bodies, a
# declaration spread over two lines, a member written in a form R3 does not
# read (listed there), and what strip-comments.awk does not know: a raw
# string literal, a digit separator, or a backslash at the end of a line, also
# with blanks after it, inside a // comment or a literal can hide code after
# it, and the text of a raw string, or of a line that such a backslash
# continues, can count as code.
#
#   check-web-channel-lists.sh <top source directory>
# AWK selects the awk to run (default awk). Exit 0 clean; 1 on a finding, when
# the scan no longer finds what it reads, or when a tool it runs fails; 2 on a
# wrong call.
set -e
LC_ALL=C
export LC_ALL

ME=check-web-channel-lists.sh
SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: $ME <top source directory>" >&2
	exit 2
}
# one spelling of each path, so the required files are found and the
# messages read the same however the directory was given
while [ "$SRC" != / ] && [ "${SRC%/}" != "$SRC" ]; do
	SRC=${SRC%/}
done
AWK=${AWK:-awk}

HERE=`dirname "$0"`
NEUTRINO="$SRC/src/neutrino.cpp"
HEADER="$SRC/src/neutrino.h"
STRIP="$HERE/strip-comments.awk"
BLANK="$HERE/blank-if0.awk"
for f in "$NEUTRINO" "$HEADER" "$STRIP" "$BLANK"; do
	[ -r "$f" ] || { echo "$ME: cannot read $f" >&2; exit 1; }
done

fail() {
	echo "$ME: $*" >&2
	exit 1
}

# The lines of the file $2 that grep matches with the options and the pattern
# after it, into n; $1 says what the file holds. grep answers 1 for no line at
# all and 2 for a failure, and only the second stops the scan. The shell has no
# local variables, so the names here are its own and touch no caller's.
count() {
	count_what=$1
	count_file=$2
	shift 2
	count_rc=0
	n=`grep -c "$@" "$count_file"` || count_rc=$?
	[ "$count_rc" -le 1 ] || fail "cannot read $count_what"
}

# Below this the scan is not reading what it was written for any more: the
# lists channelsInit deleted when this was written.
LIST_FLOOR=13
# Files each scanned directory must still hold, and the definitions R2 must
# still find, each exactly once.
REQUIRED_FILES="src/nhttpd/tuxboxapi/controlapi.cpp src/httpd/http.cpp src/httpd/mcp/channelname.cpp src/coreapi/channels.cpp src/coreapi/box/channelsource_real.cpp"
REQUIRED_DEFS="applicationMode applicationReturnMode applicationActiveList applicationCanZap applicationStreamCarried applicationChannelRecorded zapPossible"

tmp=`mktemp -d` || exit 1
trap 'rm -rf "$tmp"' EXIT

# Same line count as the source: a carriage return at the end of a line
# dropped, comments and literals blanked in place.
prepare() {
	$AWK '{ sub(/\r$/, ""); print }' "$1" > "$tmp/lf" || return 1
	$AWK -v keepstrings=0 -v blockspace=1 -f "$STRIP" "$tmp/lf" > "$tmp/strip" || return 1
	$AWK -f "$BLANK" "$tmp/strip"
}

# The body of the one function whose signature the pattern matches, brace
# balanced from that signature; exit 3 when it does not close.
body_of() {
	$AWK -v pat="$2" '
		found == 0 && $0 ~ pat { found = 1 }
		found == 1 {
			print
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") { depth++; opened = 1 }
				else if (c == "}") { depth--; if (opened && depth == 0) { closed = 1; exit } }
			}
		}
		END { if (found && !closed) exit 3 }
	' "$1"
}

prepare "$NEUTRINO" > "$tmp/neutrino" || fail "cannot prepare $NEUTRINO"
prepare "$HEADER" > "$tmp/header" || fail "cannot prepare $HEADER"
[ "`wc -l < "$tmp/neutrino"`" -eq "`wc -l < "$NEUTRINO"`" ] || fail "preparing $NEUTRINO changed its line count"

body_of "$tmp/neutrino" '^void CNeutrinoApp::channelsInit[(]' > "$tmp/channelsinit" ||
	fail "cannot read the body of channelsInit, the scan has stopped matching"
[ -s "$tmp/channelsinit" ] || fail "no CNeutrinoApp::channelsInit definition in $NEUTRINO, the scan has stopped matching"

# Every name a delete in channelsInit names, read from the body joined onto one
# line, so that a delete split over two lines or written as delete (x), as
# delete[] x, as delete this->x or as delete (this)->x reads the same as one on
# a single line. At
# least one blank, a parenthesis or the brackets of delete[] follow the keyword
# (a comment there has left a blank), so that an identifier such as
# deleteTVfooList names no list.
tr '\n' ' ' < "$tmp/channelsinit" > "$tmp/flat" || fail "cannot join the body of channelsInit"
$AWK '
	{
		line = $0
		while (match(line, /(^|[^A-Za-z0-9_])delete([ \t]*[[][ \t]*[]][ \t(]*|[ \t(]+)(this[ \t]*([)][ \t]*)?->[ \t]*)?(TV|RADIO|All)[A-Za-z0-9_]*List([^A-Za-z0-9_]|$)/)) {
			name = substr(line, RSTART, RLENGTH)
			sub(/^.*delete([ \t]*[[][ \t]*[]][ \t(]*|[ \t(]+)(this[ \t]*([)][ \t]*)?->[ \t]*)?/, "", name)
			sub(/[^A-Za-z0-9_]$/, "", name)
			print name
			line = substr(line, RSTART + RLENGTH)
		}
	}
' "$tmp/flat" > "$tmp/deletes" || fail "cannot read the deletes of channelsInit"
sort -u "$tmp/deletes" > "$tmp/lists" || fail "cannot sort the deletes of channelsInit"
lists=`$AWK 'END { print NR }' "$tmp/lists"` || fail "cannot count the deletes of channelsInit"
[ "$lists" -ge "$LIST_FLOOR" ] || fail "$lists lists read out of channelsInit, the scan has stopped matching"
names=`$AWK '{ printf "%s%s", (NR > 1 ? "|" : ""), $0 }' "$tmp/lists"` || fail "cannot read the deletes of channelsInit"

# channelList, a member of the application, and bouquetList, a global of
# neutrino.cpp, are aliases of two of these lists.
WORDS='(^|[^A-Za-z0-9_])('"$names"'|channelList|bouquetList)([^A-Za-z0-9_]|$)'

bad=0

# R1
: > "$tmp/files"
for d in nhttpd httpd coreapi; do
	[ -d "$SRC/src/$d" ] || fail "no directory $SRC/src/$d"
	find "$SRC/src/$d" -type f \( -name '*.cpp' -o -name '*.h' -o -name '*.hpp' -o -name '*.c' \) \
		> "$tmp/found" || fail "cannot list $SRC/src/$d"
	cat "$tmp/found" >> "$tmp/files" || fail "cannot list $SRC/src/$d"
done
sort "$tmp/files" > "$tmp/files.sorted" || fail "cannot sort the scanned files"
for f in $REQUIRED_FILES; do
	count "the scanned files" "$tmp/files.sorted" -xF "$SRC/$f"
	[ "$n" -ge 1 ] || fail "$f is not among the scanned files, the scan has stopped matching"
done
while IFS= read -r f; do
	prepare "$f" > "$tmp/p" || fail "cannot prepare $f"
	rc=0
	grep -nE "$WORDS" "$tmp/p" > "$tmp/hits" || rc=$?
	[ "$rc" -le 1 ] || fail "cannot scan $f"
	if [ -s "$tmp/hits" ]; then
		bad=1
		rel=${f#"$SRC"/}
		while IFS= read -r h; do
			echo "$ME: R1 $rel:${h%%:*}: web code reaches a GUI channel list" >&2
		done < "$tmp/hits"
	fi
done < "$tmp/files.sorted"

# R2: "#def\t<function>" for every definition the pattern opens, "<function>\t
# <line>" for each hit in its brace balanced body, and "#open\t<function>" for
# a signature still open at the end. A signature starts in the first column,
# with a letter, an underscore or the "::" of a type named from the global
# namespace, and the type ends in a blank, "*" or "&" right before the name; the
# name may be qualified from the global namespace as well, with blanks around
# the "::" and before the parenthesis. The function's name is the first of
# these in front of the first "{" or ";" outside parentheses that no
# parenthesis holds but one of the declarator, which opens with "*" or "&"
# without decltype, sizeof, alignof, noexcept or typeid in front, as in
# int (*f(int))(int) for a function that returns a pointer to a function. So
# a name in a decltype or an argument in front of it is not taken for it, and
# a line that has one only inside other parentheses, as a call in a default
# argument, or only after that "{" or ";", as a call in a body that opens on
# the line, opens no definition. Until the body opens only the parentheses
# count: a "{" inside them is part of an argument, and a ";" outside them
# before any "{" ends a declaration or a call, which opens nothing and is
# forgotten.
# Every line of a definition is read from its signature on, the lines of the
# parameter list as well, up to the end of the definition: on the line where
# its body closes, what follows the brace is no part of it. The hits on the
# lines before the body opens are kept until it opens and forgotten with a
# declaration.
$AWK -v re="$WORDS" '
	depth == 0 && !infn && ($0 ~ /^((::[ 	]*)?[A-Za-z_].*[ 	*&])?(::[ 	]*)?coreapi[ 	]*::[ 	]*application[A-Za-z0-9_]*[ 	]*[(]/ ||
				$0 ~ /^((::[ 	]*)?[A-Za-z_].*[ 	*&])?(::[ 	]*)?CNeutrinoApp[ 	]*::[ 	]*zapPossible[ 	]*[(]/) {
		# s: the open parentheses, "p" for one that counts, "d" for one of
		# the declarator
		name = ""; s = ""
		n = length($0)
		for (i = 1; i <= n && name == ""; i++) {
			c = substr($0, i, 1)
			if (c == "(") {
				pre = substr($0, 1, i - 1)
				if (substr($0, i + 1) ~ /^[ 	]*[*&]/ &&
				    pre !~ /(^|[^A-Za-z0-9_])(decltype|sizeof|alignof|noexcept|typeid)[ 	]*$/) {
					s = s "d"
					continue
				}
				if (s !~ /p/ && (match(pre, /(^|[^A-Za-z0-9_])coreapi[ 	]*::[ 	]*application[A-Za-z0-9_]*[ 	]*$/) ||
				                 match(pre, /(^|[^A-Za-z0-9_])CNeutrinoApp[ 	]*::[ 	]*zapPossible[ 	]*$/)))
					name = substr(pre, RSTART, RLENGTH)
				s = s "p"
			} else if (c == ")") {
				if (s != "") s = substr(s, 1, length(s) - 1)
			} else if ((c == "{" || c == ";") && s == "")
				break
		}
		if (name == "")
			next
		sub(/[ 	]*$/, "", name)
		sub(/^.*::[ 	]*/, "", name)
		infn = 1; opened = 0; pdepth = 0; pend = ""
	}
	infn == 1 {
		n = length($0)
		stop = n
		for (i = 1; i <= n; i++) {
			c = substr($0, i, 1)
			if (!opened) {
				if (c == "(") pdepth++
				else if (c == ")") pdepth--
				else if (c == "{" && pdepth == 0) { print "#def\t" name; depth = 1; opened = 1 }
				else if (c == ";" && pdepth == 0) { infn = 0; stop = i; break }
				continue
			}
			if (c == "{") depth++
			else if (c == "}") { depth--; if (depth == 0) { infn = 0; stop = i; break } }
		}
		if (substr($0, 1, stop) ~ re) pend = pend name "\t" NR "\n"
		if (opened) { printf "%s", pend; pend = "" }
		else if (!infn) pend = ""
	}
	END { if (infn) print "#open\t" name }
' "$tmp/neutrino" > "$tmp/r2" || fail "cannot scan $NEUTRINO"
open=`$AWK -F '	' '$1 == "#open" { print $2 }' "$tmp/r2"` || fail "cannot read what R2 found"
[ -z "$open" ] || fail "the definition of $open in $NEUTRINO does not close, the scan has stopped matching"
for fn in $REQUIRED_DEFS; do
	count "what R2 found" "$tmp/r2" -xF "#def	$fn"
	[ "$n" -eq 1 ] || fail "$n definitions of $fn in $NEUTRINO, the scan has stopped matching"
done
while IFS='	' read -r fn line; do
	[ "$fn" = "#def" ] && continue
	bad=1
	echo "$ME: R2 src/neutrino.cpp:$line: $fn reaches a GUI channel list" >&2
done < "$tmp/r2"
# R2 reads the functions whose definitions spell out coreapi. A namespace block
# of coreapi, also a nested one, and an alias of it hold or name such functions
# without that, so neither may stand in this file. The file is read as a stream
# of words and signs, across its lines, so a namespace whose name, brace or
# alias follows on a later line is read as well; a hit names the line of the
# keyword. A backslash at the end of a line, also with blanks after it, only
# joins the line to the next one and is no sign; a word it splits is read as
# two. A using directive, also one of a namespace inside coreapi, defines
# nothing there and is no hit, nor is a namespace of another name or one
# without a name. A preprocessor directive, with the lines it continues, is
# read as a stream of its own: one between the words of a namespace does not
# part them, and a namespace coreapi in a macro is a hit, also at the end of
# the directive and where the file ends inside it. st is what was read last:
# "u" using, "n" namespace, "c" namespace coreapi, "a" namespace and another
# name, "=" the "=" of an alias; st[0] and at[0] belong to the code, st[1] and
# at[1] to the directive.
$AWK '
	{
		k = (cont || $0 ~ /^[ 	]*#/) ? 1 : 0
		if (k && !cont)
			st[1] = ""
		cont = k && $0 ~ /\\[ 	]*$/
		line = $0
		sub(/\\[ 	]*$/, "", line)
		while (match(line, /[A-Za-z_][A-Za-z0-9_]*|::|[^ 	]/)) {
			t = substr(line, RSTART, RLENGTH)
			line = substr(line, RSTART + RLENGTH)
			if (st[k] == "u") {
				st[k] = ""
				if (t == "namespace")
					continue
			}
			if (st[k] == "n") {
				if (t == "coreapi") st[k] = "c"
				else if (t ~ /^[A-Za-z_]/) st[k] = "a"
				else st[k] = ""
			} else if (st[k] == "c") {
				if (t != "=") print at[k]
				st[k] = ""
			} else if (st[k] == "a")
				st[k] = (t == "=") ? "=" : ""
			else if (st[k] == "=") {
				if (t == "coreapi") { print at[k]; st[k] = "" }
				else if (t != "::") st[k] = ""
			} else if (t == "using")
				st[k] = "u"
			else if (t == "namespace") {
				st[k] = "n"; at[k] = NR
			}
		}
		if (k && !cont && st[1] == "c") {
			print at[1]
			st[1] = ""
		}
	}
	END {
		if (st[1] == "c")
			print at[1]
	}
' "$tmp/neutrino" > "$tmp/ns" || fail "cannot scan $NEUTRINO"
while IFS= read -r h; do
	bad=1
	echo "$ME: R2 src/neutrino.cpp:$h: coreapi as a namespace block or alias, whose functions R2 does not read" >&2
done < "$tmp/ns"

# R3: the members of class CNeutrinoApp, the lines that start in its body at
# depth one. Deeper lines are inline code, where a local of the same name is no
# member. A line that starts inside parentheses is a parameter on a line of its
# own and is blanked. On the lines kept, what parentheses and braces hold is
# read as empty, so a name in a parameter list, an argument or a braced
# initializer is no declaration of it, and a comma in there does not part two
# declarations. A function declared on one line is no hit either: the patterns
# below want the member's name right after the type, or after the declarators
# before it on the line with their initializers, and then "=", "{", "," or ";",
# where the name of a function is followed by a parenthesis. An initializer in
# parentheses, as in int mode = (0);, is read with its declaration, and so is
# one in front of the name, as in int a = f(1, 2), mode;. A comma that no
# parentheses or braces hold parts two declarators, also one between template
# arguments: in int a = b<c, mode, d>::e; the name mode counts as declared.
# A member counts as std::atomic<int> only on a line that starts with
# std::atomic<int> and its name, and as a plain int only on a line that starts
# with int, after nothing but static, volatile, mutable, signed or unsigned. A
# "*" or "&" in front of a name, as in int* p, mode; or int *mode;, is part of
# its declarator, so a pointer or a reference to int counts as an int too.
# Other forms are read as neither: alignas or an attribute in front, blanks
# around the "::" of std::atomic, std::atomic_int, the name in parentheses as
# in int (mode);, or several members in one atomic declaration. An atomic
# written so fails R3, and a plain int written so passes it. The awk ends with 3
# when the parentheses of the header do not balance and with 4 when it found no
# closed class body.
rc=0
$AWK '
	{
		startp = pdepth; startb = bdepth; startin = inclass
		if (!inclass && !done && $0 ~ /^[ \t]*class[ \t]+CNeutrinoApp([^A-Za-z0-9_]|$)/)
			head = 1
		n = length($0)
		for (i = 1; i <= n; i++) {
			c = substr($0, i, 1)
			if (c == "(") pdepth++
			else if (c == ")") { if (pdepth == 0) bad = 1; else pdepth-- }
			else if (c == "{") {
				if (inclass) bdepth++
				else if (head) { inclass = 1; bdepth = 1; head = 0 }
			} else if (c == "}") {
				if (inclass) { bdepth--; if (bdepth == 0) { inclass = 0; done = 1 } }
			} else if (c == ";" && head && pdepth == 0)
				head = 0
		}
		if (startin && startb == 1 && startp == 0) {
			l = $0
			do {
				k = gsub(/[(][^(){}]*[)]/, "@p", l)
				k += gsub(/[{][^(){}]*[}]/, "@b", l)
			} while (k)
			gsub(/@p/, "()", l)
			gsub(/@b/, "{}", l)
			print l
		} else
			print ""
	}
	END {
		if (bad || pdepth != 0) exit 3
		if (!done) exit 4
	}
' "$tmp/header" > "$tmp/members" || rc=$?
case $rc in
	0) ;;
	3) fail "the parentheses in $HEADER do not balance, the scan has stopped matching" ;;
	4) fail "no closed body of class CNeutrinoApp in $HEADER, the scan has stopped matching" ;;
	*) fail "cannot scan $HEADER" ;;
esac
for v in mode lastMode recordingstatus activeList; do
	count "the members of CNeutrinoApp" "$tmp/members" -E '^[ 	]*std::atomic[ 	]*<[ 	]*int[ 	]*>[ 	]+'"$v"'[ 	]*[;={]'
	atomic=$n
	count "the members of CNeutrinoApp" "$tmp/members" -E '^[ 	]*((static|volatile|mutable|signed|unsigned)[ 	]+)*int([ 	]+|[ 	]*[*&][ 	*&]*)([*&]*[ 	]*[A-Za-z0-9_]+[ 	]*([[][^]]*[]][ 	]*)*(=[^;]*|[{][}])?[ 	]*,[ 	*&]*)*'"$v"'[ 	]*[;,={]'
	plain=$n
	if [ "$atomic" -ne 1 ] || [ "$plain" -ne 0 ]; then
		bad=1
		echo "$ME: R3 src/neutrino.h: $v is declared $atomic times as std::atomic<int>" >&2
		echo "  and $plain times as int; other threads read it" >&2
	fi
done

exit $bad
