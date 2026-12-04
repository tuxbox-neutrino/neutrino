#!/bin/sh
# The order in which the calls of AI clients end, in a build with --enable-mcp:
#  1. ExitRun() drains them right after it has taken up a waiting setting and
#     before the first thing it takes down (OnShutDown): a tool still running
#     reaches what is taken down after it;
#  2. so do the other ways the program ends, each before the first thing it
#     takes down: the handler of SIGTERM and SIGINT before OnShutDown, with a
#     bound that takes no lock (defaultLimits and never limits, which locks:
#     the handler runs on whichever thread the signal interrupted), the flash
#     as the first thing stopDaemonsForFlash does, and the restart once it is
#     sure to happen (a recording refuses it) and before it stops anything;
#  3. a stop of the web server (CApiBridge::stopStreams) unwires /mcp and
#     closes its calls before it stops the carried answers and the event
#     streams, and waits for all of them together last;
#  4. all of it stands under ENABLE_MCP, so a build without the endpoint
#     carries none of it;
#  5. on each of the four ways the program ends, the gate of the bouquet
#     writers closes ahead of the drain and under no preprocessor condition:
#     it only sets a flag, takes nothing down, and lets a writer that waits
#     for the channel daemon stop waiting, in every build.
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
# Whether the first line carrying the text stands inside #ifdef ENABLE_MCP,
# up to its #else or #elif, with that arm the one condition open around it
# in the file: under a further condition, inside the arm or around it, a
# build with the MCP server can leave the line out.
guarded() {
	awk -v text="$2" '
		/^[[:blank:]]*#[[:blank:]]*ifdef[[:blank:]]+ENABLE_MCP([[:blank:]]|$)/ { s[++d] = 1; next }
		/^[[:blank:]]*#[[:blank:]]*if/ { s[++d] = 0; next }
		/^[[:blank:]]*#[[:blank:]]*el(se|if)/ { if (d > 0 && s[d] == 1) s[d] = 0; next }
		/^[[:blank:]]*#[[:blank:]]*endif/ { if (d > 0) d--; next }
		index($0, text) > 0 {
			print ((d == 1 && s[1] == 1) ? "yes" : "no")
			found = 1
			exit
		}
		END { if (!found) print "no" }
	' "$1"
}
# Whether the first line carrying the text stands outside every preprocessor condition.
unconditional() {
	awk -v text="$2" '
		/^[[:blank:]]*#[[:blank:]]*if/ { d++; next }
		/^[[:blank:]]*#[[:blank:]]*endif/ { if (d > 0) d--; next }
		index($0, text) > 0 { print d == 0 ? "yes" : "no"; found = 1; exit }
		END { if (!found) print "no" }
	' "$1"
}
# The lines strictly between the first carrying one text and the first carrying another
# that are more than blank, a brace or a preprocessor line.
between() {
	a=`first "$1" "$2"`
	b=`first "$1" "$3"`
	sed -n "$((a + 1)),$((b - 1))p" "$1" | grep -v -E '^[[:blank:]]*([#{].*)?$' || true
}

# 1. ExitRun: taken up, drained, then taken down.
drain='httpd::mcp::drain(httpd::mcp::limits().call_timeout_ms)'
close='coreapi::editgate::closing();'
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
[ "`guarded "$tmp/exitrun" "$drain"`" = yes ] ||
	{ echo "$F: ExitRun drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }

# 2a. The handler of SIGTERM and SIGINT: drained once the teardown is its own, before OnShutDown,
# with a bound that takes no lock.
sigdrain='httpd::mcp::drain(httpd::mcp::defaultLimits().call_timeout_ms)'
body "$tmp/neutrino" 'void sighandler (' > "$tmp/signal"
inOrder "$tmp/signal" 'shutdown_in_progress = 1;' "$sigdrain" 'OnShutDown();' ||
	{ echo "$F: sighandler does not drain the calls of AI clients, with defaultLimits(), before OnShutDown()" >&2; fail=1; }
[ "`guarded "$tmp/signal" "$sigdrain"`" = yes ] ||
	{ echo "$F: sighandler drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }
if grep -q -F 'httpd::mcp::limits()' "$tmp/signal"; then
	echo "$F: sighandler reads httpd::mcp::limits(), which takes a lock the interrupted thread may hold" >&2
	fail=1
fi

# 2b. The flash: drained as the first thing stopDaemonsForFlash does.
body "$tmp/neutrino" 'void CNeutrinoApp::stopDaemonsForFlash(' > "$tmp/flash"
if ! inOrder "$tmp/flash" 'stopDaemonsForFlash(' "$drain" 'stop_daemons(false, true);'; then
	echo "$F: stopDaemonsForFlash does not drain the calls of AI clients before stop_daemons()" >&2
	fail=1
else
	ahead=`between "$tmp/flash" 'stopDaemonsForFlash(' "$drain" | grep -v -F "$close" || true`
	if [ -n "$ahead" ]; then
		echo "$F: stopDaemonsForFlash runs something before the drain of the calls:" >&2
		printf '%s\n' "$ahead" | sed 's/^/  /' >&2
		fail=1
	fi
fi
[ "`guarded "$tmp/flash" "$drain"`" = yes ] ||
	{ echo "$F: stopDaemonsForFlash drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }

# 2c. The restart: drained once no recording refuses it and before it stops
# anything, the slots of OnBeforeRestart first, the hint once they have stopped
# painting; the recording check stands in every build. The branch is found by
# its action name, which only a copy that keeps the literals reads, line for
# line the same, and read up to its execvp, ahead of the head of the next
# branch.
awk -v keepstrings=1 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" > "$tmp/literal"
head='actionKey[[:blank:]]*==[[:blank:]]*"restart"'
n=`grep -c -E "$head" "$tmp/literal" || true`
h=`grep -n -E "$head" "$tmp/literal" | cut -d: -f1`
if [ "$n" != 1 ]; then
	echo "$F: $n branches for the action \"restart\", expected one" >&2
	fail=1
	: > "$tmp/restart"
elif ! awk -v h="$h" '
	NR < h { next }
	NR > h && /actionKey[[:blank:]]*==/ { exit }
	{ print }
	/execvp[[:blank:]]*[(][[:blank:]]*global_argv/ { found = 1; exit }
	END { if (!found) exit 1 }
' "$tmp/neutrino" > "$tmp/restart"; then
	echo "$F: the restart has no execvp() of its own program in its branch" >&2
	fail=1
else
	inOrder "$tmp/restart" 'if (recordingstatus)' "$close" "$drain" 'OnBeforeRestart();' \
		'CProgressBarCache::pbcClear();' 'hint->paint();' 'StopLCD4l();' 'StopSubtitles();' 'stopPlayBack();' \
		'carryWaitingSettings();' 'stop_daemons(true);' ||
		{ echo "$F: the restart does not drain the calls of AI clients after the recording check and before OnBeforeRestart(), the hint and all it stops" >&2; fail=1; }
	[ "`guarded "$tmp/restart" "$drain"`" = yes ] ||
		{ echo "$F: the restart drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }
	[ "`unconditional "$tmp/restart" 'if (recordingstatus)'`" = yes ] ||
		{ echo "$F: the restart checks for a recording under a preprocessor condition" >&2; fail=1; }
fi

# 3. stopStreams: unwired and closed, then stopped, then waited for.
body "$tmp/bridge" 'void CApiBridge::stopStreams(' > "$tmp/stop"
inOrder "$tmp/stop" 'httpd::mcp::uninstall();' 'httpd::mcp::closeCalls(true);' \
	'httpd::carry::beginStop();' 'httpd::events::stop();' \
	'httpd::carry::waitIdle(httpd::carry::stopBoundMs());' ||
	{ echo "$B: stopStreams does not unwire /mcp and close its calls before it stops the rest and waits" >&2; fail=1; }
[ "`guarded "$tmp/stop" 'httpd::mcp::uninstall();'`" = yes ] ||
	{ echo "$B: stopStreams unwires /mcp outside ENABLE_MCP or under a further condition" >&2; fail=1; }
[ "`guarded "$tmp/stop" 'httpd::mcp::closeCalls(true);'`" = yes ] ||
	{ echo "$B: stopStreams closes the calls of /mcp outside ENABLE_MCP or under a further condition" >&2; fail=1; }

# 5. The gate of the bouquet writers, closed ahead of each drain and in every build.
closesFirst() {
	inOrder "$1" "$2" "$close" "$3" ||
		{ echo "$F: $4 does not close the gate of the bouquet writers between $2 and $3" >&2; fail=1; }
	[ "`unconditional "$1" "$close"`" = yes ] ||
		{ echo "$F: $4 closes the gate of the bouquet writers under a preprocessor condition" >&2; fail=1; }
}
closesFirst "$tmp/exitrun" 'shutdown_in_progress = 1;' 'carryWaitingSettings();' ExitRun
closesFirst "$tmp/signal" 'shutdown_in_progress = 1;' "$sigdrain" sighandler
closesFirst "$tmp/flash" 'stopDaemonsForFlash(' "$drain" stopDaemonsForFlash
closesFirst "$tmp/restart" 'if (recordingstatus)' "$drain" 'the restart'

[ $fail -eq 0 ] && echo "check-mcp-stop-order.sh: the calls of AI clients are closed first at a stop and drained before the first teardown on every way the program ends"
exit $fail
