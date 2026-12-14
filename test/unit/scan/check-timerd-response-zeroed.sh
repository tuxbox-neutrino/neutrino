#!/bin/sh
# The timer daemon answers CMD_GETTIMER and CMD_GETTIMERLIST with a
# CTimerd::responseGetTimer that it sends as it lies in memory: the text
# fields to their full size, whatever stands behind the end of a name, and
# the padding between the fields. It fills only what the timer's type uses,
# and for a timer it does not know it fills nothing at all. A response that
# is not zeroed first sends the client what the daemon's stack held. So in
# src/timerd/timerd.cpp every CTimerd::responseGetTimer whose address is
# passed to send_data in its block is zeroed right away: the first line after
# its declaration that is not empty or only a comment is
# memset(&name, 0, sizeof(...)) over the whole of it. As the next statement,
# that memset stands in the block of the declaration, under no condition, and
# ahead of anything that touches the response. A preprocessor line counts as
# such a line, so a memset that an #ifdef guards does not count. The fill is
# the number 0, written 0 or 0x0...: the scan reads every string or character
# literal as one token that is not 0, so a character literal does not count,
# '\0' included, although it zeroes as well; the scan asks for one spelling.
# Nor does an initializer such as {}: it sets the fields, and C++ does not
# promise that it clears the padding between them. A response that is only
# filled to be passed on, as the one CMD_MODIFYTIMER fills, is not sent and
# not checked.
# A declaration names one response on a line of its own, and its block is
# found by counting braces. A call to memset or send_data may run over
# several lines when its name and the parenthesis that opens it share a line
# and it is the first such call on that line.
# The daemon cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-timerd-response-zeroed.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/timerd/timerd.cpp
for f in "$SRC/$F" "$HERE/strip-comments.awk" "$HERE/blank-if0.awk"; do
	[ -r "$f" ] || { echo "check-timerd-response-zeroed.sh: cannot read $f" >&2; exit 1; }
done

# Below this the scan is not reading the responses any more. When this was
# written two responses were sent, one for each command.
FLOOR_SENT=2

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
awk -v keepstrings=1 -f "$HERE/strip-comments.awk" "$SRC/$F" > "$tmp/stripped"
awk -f "$HERE/blank-if0.awk" "$tmp/stripped" > "$tmp/live"

# Each string or character literal as one token that is not 0, and the first
# call to memset or send_data on a line joined onto that line, its parentheses
# counted from where the call opens; the lines it took are left blank, so the
# numbers still match the file.
awk -v sq="'" '
	function tokens(s,    out, i, n, c, q) {
		out = ""
		n = length(s)
		i = 1
		while (i <= n) {
			c = substr(s, i, 1)
			i++
			if (c != "\"" && c != sq) {
				out = out c
				continue
			}
			q = c
			while (i <= n) {
				c = substr(s, i, 1)
				i += (c == "\\") ? 2 : 1
				if (c == q)
					break
			}
			out = out "1"
		}
		return out
	}
	function opens(s,    t) {
		t = s
		return gsub(/\(/, "", t) - gsub(/\)/, "", t)
	}
	function flush() {
		print call
		for (; held > 0; held--)
			print ""
		joining = 0
	}
	{
		line = tokens($0)
		if (joining) {
			call = call " " line
			held++
			open += opens(line)
			if (open <= 0)
				flush()
			next
		}
		if (match(line, /(^|[^A-Za-z0-9_])(memset|send_data)[[:blank:]]*\(/)) {
			from = substr(line, RSTART)
			sub(/^[^A-Za-z_]/, "", from)
			if (opens(from) > 0) {
				joining = 1
				call = line
				open = opens(from)
				held = 0
				next
			}
		}
		print line
	}
	END {
		if (joining)
			flush()
	}
' "$tmp/live" > "$tmp/timerd"

awk -v file="$F" -v count="$tmp/sent" '
	# whether a call to send_data on this line passes the address of name
	# among its own arguments
	function sends(s, name,    args, k, c, open) {
		while (match(s, /(^|[^A-Za-z0-9_])send_data[[:blank:]]*\(/)) {
			s = substr(s, RSTART + RLENGTH)
			args = ""
			open = 1
			for (k = 1; k <= length(s); k++) {
				c = substr(s, k, 1)
				if (c == "(")
					open++
				else if (c == ")" && --open == 0)
					break
				args = args c
			}
			if (args ~ "(^|[^&])&[[:blank:]]*" name "([^A-Za-z0-9_]|$)")
				return 1
		}
		return 0
	}
	# a response whose block has closed: report it if it was sent unzeroed
	function settle(name) {
		if (sent[name]) {
			nsent++
			if (!zeroed[name])
				printf "%s:%d: %s is sent, and the first line after its declaration is not memset(&%s, 0, sizeof(...)) as this scan spells it\n", file, decl[name], name, name
		}
		delete decl[name]; delete level[name]; delete waiting[name]; delete zeroed[name]; delete sent[name]
	}
	{
		code = ($0 ~ /[^[:blank:]]/)
		for (name in decl) {
			if (code && waiting[name]) {
				zeroed[name] = ($0 ~ "^[[:blank:]]*((std)?::)?memset[[:blank:]]*\\([[:blank:]]*&[[:blank:]]*" name "[[:blank:]]*,[[:blank:]]*(0|0[xX]0+)[[:blank:]]*,[[:blank:]]*sizeof[[:blank:]]*\\([[:blank:]]*(" name "|(CTimerd::)?responseGetTimer)[[:blank:]]*\\)[[:blank:]]*\\)[[:blank:]]*;")
				waiting[name] = 0
			}
			if (sends($0, name))
				sent[name] = 1
		}
		if (match($0, /(^|[^A-Za-z0-9_:])(CTimerd::)?responseGetTimer[[:blank:]]+[A-Za-z_][A-Za-z0-9_]*/)) {
			name = substr($0, RSTART, RLENGTH)
			sub(/.*responseGetTimer[[:blank:]]+/, "", name)
			if (name in decl)
				settle(name)
			decl[name] = NR
			level[name] = depth
			waiting[name] = 1
			zeroed[name] = 0
		}
		t = $0
		depth += gsub(/\{/, "", t) - gsub(/\}/, "", t)
		# collect first: settle() deletes from decl
		n = 0
		for (name in decl)
			if (depth < level[name])
				closed[++n] = name
		for (i = 1; i <= n; i++)
			settle(closed[i])
	}
	END {
		n = 0
		for (name in decl)
			closed[++n] = name
		for (i = 1; i <= n; i++)
			settle(closed[i])
		print nsent + 0 > count
	}
' "$tmp/timerd" > "$tmp/found"

nsent=`cat "$tmp/sent"`
if [ "$nsent" -lt "$FLOOR_SENT" ]; then
	echo "check-timerd-response-zeroed.sh: $nsent sent declarations of CTimerd::responseGetTimer in $F is below the floor of $FLOOR_SENT, the scan has stopped matching" >&2
	exit 1
fi
if [ -s "$tmp/found" ]; then
	echo "a timer response that is sent lacks the memset this scan asks for on the first line after its declaration:" >&2
	sed 's/^/  /' "$tmp/found" >&2
	exit 1
fi
echo "check-timerd-response-zeroed.sh: every timer response that is sent is zeroed before it is filled"
