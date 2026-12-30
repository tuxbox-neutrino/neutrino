#!/bin/sh
# What a download writes to the log. The log of a box runs all the time and
# is handed on for support, so a download leaves one line there that tells
# which one it was, not the record of the transfer. So:
#  1. curl's own trace (CURLOPT_VERBOSE) is switched on nowhere in src and
#     lib. Off is 0 or 0L; the one other value is the one a script passes
#     for its own download (src/scriptapi/script_curl.cpp);
#  2. where Neutrino downloads (httptool.cpp, and getUrl and fetchToFile in
#     helpers.cpp), a call that writes a log line names an address or the
#     proxy only through urlForLog() and the extra header not at all;
#  3. these two files do not ask curl for its own error text
#     (CURLOPT_ERRORBUFFER), which can quote the proxy together with its login.
#     curl_easy_strerror() names the error without it.
# The second point goes by the names these are held under there, and by calls
# whose name and opening parenthesis share a line: a copy under another name
# passes.
# httptool.cpp is not linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src" ] || {
	echo "usage: check-download-log.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
IF0="$HERE/blank-if0.awk"
SCRIPT=src/scriptapi/script_curl.cpp
for f in "$STRIP" "$IF0" "$SRC/$SCRIPT"; do
	[ -r "$f" ] || { echo "check-download-log.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d "${TMPDIR:-/tmp}/check-download-log.XXXXXX"`
trap 'rm -rf "$tmp"' EXIT
fail=0

# The source as the compiler reads it, each literal as one digit.
code() {
	awk -v keepstrings=0 -f "$STRIP" "$1" > "$tmp/stripped"
	awk -f "$IF0" "$tmp/stripped"
}

# 1. The trace is off.
find "$SRC/src" "$SRC/lib" -type f \( -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) \
	-exec grep -l CURLOPT_VERBOSE {} + | sort > "$tmp/files" || true
grep -q -F "$SRC/$SCRIPT" "$tmp/files" || {
	echo "check-download-log.sh: $SCRIPT no longer names CURLOPT_VERBOSE, the scan has stopped matching" >&2
	exit 1
}
while read -r f; do
	name=${f#"$SRC/"}
	code "$f" | awk -v file="$name" -v script="$SCRIPT" '
		# Every place on its own, with what follows it up to the semicolon,
		# on whichever line that is.
		function judge(    s) {
			while (match(buf, /CURLOPT_VERBOSE/)) {
				s = substr(buf, RSTART)
				if (index(s, ";") == 0 && !last)
					return
				buf = substr(s, 16)
				if (s ~ /^CURLOPT_VERBOSE,0L?\)/)
					continue
				if (file == script && s ~ /^CURLOPT_VERBOSE,\(verbose\)\?1L:0L\)/)
					continue
				if (index(s, ";"))
					s = substr(s, 1, index(s, ";"))
				printf "%s:%d: %s\n", file, from, s
			}
			buf = ""
		}
		{
			s = $0
			gsub(/[[:blank:]]/, "", s)
			if (buf == "")
				from = FNR
			buf = buf s
			judge()
		}
		END { last = 1; judge() }
	'
done < "$tmp/files" > "$tmp/trace"
if [ -s "$tmp/trace" ]; then
	echo "curl's trace is switched on, and writes every header of a transfer to the log:" >&2
	sed 's/^/  /' "$tmp/trace" >&2
	fail=1
fi

# 2. An address stands in a log line as urlForLog() writes it.
for f in src/system/httptool.cpp src/system/helpers.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-download-log.sh: cannot read $SRC/$f" >&2; exit 1; }
	code "$SRC/$f" | awk -v file="$f" -v count="$tmp/shown" '
		function judge(s,    n) {
			n = gsub(/urlForLog[[:blank:]]*\([[:blank:]]*[A-Za-z_][A-Za-z0-9_]*[[:blank:]]*\)/, "", s)
			shown += n
			if (s ~ /(^|[^A-Za-z0-9_])(url|URL|currentUrl|nextUrl|redirectUrl|curlRedirectUrl|proxy|proxyuser|softupdate_proxy[a-z]*|extraHeader|currentExtraHeader)([^A-Za-z0-9_]|$)/)
				printf "%s:%d: %s\n", file, from, call
		}
		{
			line = $0
			while (line != "") {
				if (!open) {
					if (!match(line, /(^|[^A-Za-z0-9_])(v?[df]?printf|f?puts|perror|syslog)[[:blank:]]*\(/))
						break
					line = substr(line, RSTART + RLENGTH)
					open = 1
					from = FNR
					call = ""
				}
				n = length(line)
				for (i = 1; i <= n && open; i++) {
					c = substr(line, i, 1)
					if (c == "(")
						open++
					else if (c == ")")
						open--
				}
				call = call substr(line, 1, open ? n : i - 2) " "
				line = open ? "" : substr(line, i)
				if (!open)
					judge(call)
			}
		}
		END { print shown + 0 > count }
	' > "$tmp/found"
	if code "$SRC/$f" | grep -n CURLOPT_ERRORBUFFER > "$tmp/buffer"; then
		echo "$f asks curl for its own error text, which can quote the proxy with its login:" >&2
		sed 's/^/  /' "$tmp/buffer" >&2
		fail=1
	fi
	if [ -s "$tmp/found" ]; then
		echo "a log line of a download names what only urlForLog() may write there:" >&2
		sed 's/^/  /' "$tmp/found" >&2
		fail=1
	elif [ "`cat "$tmp/shown"`" -lt 2 ]; then
		echo "check-download-log.sh: $f writes hardly an address through urlForLog(), the scan has stopped matching" >&2
		exit 1
	fi
done

[ $fail -eq 0 ] && echo "check-download-log.sh: a download leaves its address in the log, without curl's trace"
exit $fail
