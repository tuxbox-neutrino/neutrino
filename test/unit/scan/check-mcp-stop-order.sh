#!/bin/sh
# The order in which the calls of AI clients end, in a build with --enable-mcp:
#  1. ExitRun() drains them right after it has taken up a waiting setting and
#     before the first thing it takes down (OnShutDown): a tool still running
#     reaches what is taken down after it;
#  2. a stop of the web server (CApiBridge::stopStreams) unwires /mcp and
#     closes its calls before it stops the carried answers and the event
#     streams, and waits for all of them together last;
#  3. both stand under ENABLE_MCP, so a build without the endpoint carries
#     none of it.
# The program cannot be linked into the test binary, so it is checked as text,
# in every build.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-mcp-stop-order.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/neutrino.cpp
B=src/httpd/nhttpd_bridge.cpp
for f in $F $B; do
	[ -r "$SRC/$f" ] || { echo "check-mcp-stop-order.sh: cannot read $SRC/$f" >&2; exit 1; }
done
for a in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$a" ] || { echo "check-mcp-stop-order.sh: cannot read $HERE/$a" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" > "$tmp/neutrino"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$B" | awk -f "$HERE/blank-if0.awk" > "$tmp/bridge"

body() {
	awk -v start="$2" 'index($0, start) == 1 && $0 !~ /;[[:blank:]]*$/ { f = 1 } f { print } f && /^}/ { exit }' "$1"
}
first() {
	grep -n -F -- "$2" "$1" | head -1 | cut -d: -f1
}
# Every text found, each on a later line than the one before it.
inOrder() {
	file=$1
	shift
	last=0
	for text in "$@"; do
		n=`first "$file" "$text"`
		[ -n "$n" ] && [ "$n" -gt "$last" ] || return 1
		last=$n
	done
	return 0
}
# Whether the first line carrying the text stands inside #ifdef ENABLE_MCP.
guarded() {
	awk -v text="$2" '
		/^[[:blank:]]*#[[:blank:]]*ifdef[[:blank:]]+ENABLE_MCP([[:blank:]]|$)/ { s[++d] = 1; next }
		/^[[:blank:]]*#[[:blank:]]*if/ { s[++d] = 0; next }
		/^[[:blank:]]*#[[:blank:]]*else/ { if (d > 0 && s[d] == 1) s[d] = 0; next }
		/^[[:blank:]]*#[[:blank:]]*endif/ { if (d > 0) d--; next }
		index($0, text) > 0 {
			inside = 0
			for (i = 1; i <= d; i++)
				if (s[i] == 1)
					inside = 1
			print inside ? "yes" : "no"
			found = 1
			exit
		}
		END { if (!found) print "no" }
	' "$1"
}

# 1. ExitRun: taken up, drained, then taken down.
drain='httpd::mcp::drain(httpd::mcp::limits().call_timeout_ms)'
body "$tmp/neutrino" 'void CNeutrinoApp::ExitRun(' > "$tmp/exitrun"
if ! inOrder "$tmp/exitrun" 'carryWaitingSettings();' "$drain" 'OnShutDown();'; then
	echo "$F: ExitRun does not drain the calls of AI clients between carryWaitingSettings() and OnShutDown()" >&2
	fail=1
else
	# directly after: nothing but blank and preprocessor lines between the two
	c=`first "$tmp/exitrun" 'carryWaitingSettings();'`
	d=`first "$tmp/exitrun" "$drain"`
	between=`sed -n "$((c + 1)),$((d - 1))p" "$tmp/exitrun" | grep -v -E '^[[:blank:]]*(#.*)?$' || true`
	if [ -n "$between" ]; then
		echo "$F: ExitRun runs something between carryWaitingSettings() and the drain of the calls:" >&2
		printf '%s\n' "$between" | sed 's/^/  /' >&2
		fail=1
	fi
fi
[ "`guarded "$tmp/neutrino" "$drain"`" = yes ] ||
	{ echo "$F: the drain of the calls of AI clients does not stand under ENABLE_MCP" >&2; fail=1; }

# 2. stopStreams: unwired and closed, then stopped, then waited for.
body "$tmp/bridge" 'void CApiBridge::stopStreams(' > "$tmp/stop"
inOrder "$tmp/stop" 'httpd::mcp::uninstall();' 'httpd::mcp::closeCalls(true);' \
	'httpd::carry::beginStop();' 'httpd::events::stop();' \
	'httpd::carry::waitIdle(httpd::carry::stopBoundMs());' ||
	{ echo "$B: stopStreams does not unwire /mcp and close its calls before it stops the rest and waits" >&2; fail=1; }
[ "`guarded "$tmp/stop" 'httpd::mcp::uninstall();'`" = yes ] ||
	{ echo "$B: stopStreams unwires /mcp outside ENABLE_MCP" >&2; fail=1; }

[ $fail -eq 0 ] && echo "check-mcp-stop-order.sh: the calls of AI clients are closed first at a stop and drained before the first teardown at the end"
exit $fail
