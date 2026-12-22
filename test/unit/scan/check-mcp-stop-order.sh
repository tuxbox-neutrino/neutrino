#!/bin/sh
# The order in which the calls of AI clients end, in a build with --enable-mcp:
#  1. ExitRun() drains them right after it has taken up a waiting setting and
#     before the first thing it takes down (OnShutDown): a tool still running
#     reaches what is taken down after it;
#  2. so do the other ways the program ends, each before the first thing it
#     takes down: the teardown after SIGTERM and SIGINT (endOnSignal) before
#     OnShutDown, the one beside a busy GUI (endBesideGui) before it stops the
#     recordings, the flash as the first thing stopDaemonsForFlash does, and
#     the restart once it is sure to happen (a recording refuses it) and before
#     it stops anything, with nothing ahead of it but the word that a teardown
#     begins (stopsignal::begin) and the gate below;
#  3. a stop of the web server (CApiBridge::stopStreams) unwires /mcp and
#     closes its calls before it stops the carried answers and the event
#     streams, and waits for all of them together last;
#  4. all of it stands under ENABLE_MCP, so a build without the endpoint
#     carries none of it;
#  5. on each of the five ways the program ends, the gate of the bouquet
#     writers closes ahead of the drain and under no preprocessor condition:
#     it only sets a flag, takes nothing down, and lets a writer that waits
#     for the channel daemon stop waiting, in every build.
# The program cannot be linked into the test binary, so it is checked as text,
# in every build. The rules read the layout as well: the statements they name
# stand on lines of their own. Code laid out otherwise fails them.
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
for a in strip-comments.awk blank-if0.awk block.awk else-block.awk direct.awk; do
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
# Whether a line of a file begins with the text, past its leading blank space.
begins() {
	[ -n "$2" ] && awk -v at="$2" -v text="$3" '
		NR == at { t = $0; sub(/^[[:blank:]]+/, "", t); ok = index(t, text) == 1; exit }
		END { exit (ok ? 0 : 1) }
	' "$1"
}
# Whether a line of a block printed line for line is a statement of that block
# itself, in every build: direct.awk.
direct() {
	[ -n "$2" ] && awk -v at="$2" -f "$HERE/direct.awk" "$1"
}

# 1. ExitRun: taken up, drained, then taken down.
drain='httpd::mcp::drain(httpd::mcp::limits().call_timeout_ms)'
close='coreapi::editgate::closing();'
begin='stopsignal::begin('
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

# 2a. The teardown after SIGTERM and SIGINT: drained before OnShutDown.
body "$tmp/neutrino" 'static void endOnSignal(' > "$tmp/signal"
inOrder "$tmp/signal" 'endOnSignal(' "$drain" 'OnShutDown();' ||
	{ echo "$F: endOnSignal does not drain the calls of AI clients before OnShutDown()" >&2; fail=1; }
[ "`guarded "$tmp/signal" "$drain"`" = yes ] ||
	{ echo "$F: endOnSignal drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }

# 2a'. The teardown beside a busy GUI: no new call from its start on, and a
# short wait for the running ones, before a recording is stopped.
brief='httpd::mcp::drain('
body "$tmp/neutrino" 'static void endBesideGui(' > "$tmp/beside"
inOrder "$tmp/beside" 'endBesideGui(' "$brief" 'CRecordManager::getInstance()->Shutdown(' ||
	{ echo "$F: endBesideGui does not drain the calls of AI clients before it stops the recordings" >&2; fail=1; }
[ "`guarded "$tmp/beside" "$brief"`" = yes ] ||
	{ echo "$F: endBesideGui drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }

# 2b. The flash: drained as the first thing stopDaemonsForFlash does.
body "$tmp/neutrino" 'void CNeutrinoApp::stopDaemonsForFlash(' > "$tmp/flash"
if ! inOrder "$tmp/flash" 'stopDaemonsForFlash(' "$drain" 'stop_daemons(false, true);'; then
	echo "$F: stopDaemonsForFlash does not drain the calls of AI clients before stop_daemons()" >&2
	fail=1
else
	ahead=`between "$tmp/flash" 'stopDaemonsForFlash(' "$drain" | grep -v -F -e "$close" -e "$begin" || true`
	if [ -n "$ahead" ]; then
		echo "$F: stopDaemonsForFlash runs something before the drain of the calls:" >&2
		printf '%s\n' "$ahead" | sed 's/^/  /' >&2
		fail=1
	fi
fi
[ "`guarded "$tmp/flash" "$drain"`" = yes ] ||
	{ echo "$F: stopDaemonsForFlash drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }

# 2c. The restart: drained once no recording refuses it, in the block past the
# check, and before it stops anything, the slots of OnBeforeRestart first, the
# hint once they have stopped painting; the gate and the drain are statements
# of that block itself, neither nested nor under a condition, and the only
# ones ahead of the slots, with the line the drain writes when it runs out;
# the recording check stands in every build. The branch is found by its action
# name, which only a copy that keeps the literals reads, line for line the
# same, and read from the brace behind its head to the brace that closes it,
# each arm of a preprocessor condition in it closing the braces it opens and
# no others, so that every build reads the same blocks; the block past the
# check is the one of the check's own else.
awk -v keepstrings=1 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" > "$tmp/literal"
head='actionKey[[:blank:]]*==[[:blank:]]*"restart"'
n=`grep -c -E "$head" "$tmp/literal" || true`
h=`grep -n -E "$head" "$tmp/literal" | cut -d: -f1`
own='^[[:blank:]]*([}][[:blank:]]*)?(else[[:blank:]]+)?if[[:blank:]]*[(][[:blank:]]*'"$head"'[[:blank:]]*[)][[:blank:]]*'
: > "$tmp/past"
# The branch read to the brace that closes it, and the exit status of
# block.awk.
branch() {
	bst=0
	awk -v from="$h" -f "$HERE/block.awk" "$tmp/neutrino" > "$tmp/restart" || bst=$?
	return $bst
}
if [ "$n" != 1 ]; then
	echo "$F: $n branches for the action \"restart\", expected one" >&2
	fail=1
	: > "$tmp/restart"
elif ! awk -v h="$h" -v own="$own" '
	NR < h { next }
	NR == h {
		ok = $0 ~ (own "[{][[:blank:]]*$")
		if (ok || $0 !~ (own "$"))
			exit
		next
	}
	/^[[:blank:]]*$/ { next }
	{ ok = $0 ~ /^[[:blank:]]*[{][[:blank:]]*$/; exit }
	END { exit (ok ? 0 : 1) }
' "$tmp/literal"; then
	echo "$F: the branch for the action \"restart\" does not open with the brace behind its head" >&2
	fail=1
	: > "$tmp/restart"
elif ! branch; then
	if [ $bst -eq 1 ]; then
		echo "$F: the branch for the action \"restart\" has no closing brace" >&2
	else
		echo "$F: an arm of a preprocessor condition in the branch for the action \"restart\" closes a brace it did not open, or leaves one open, so the builds may close its blocks at different braces" >&2
	fi
	fail=1
	: > "$tmp/restart"
elif [ -z "`grep -n -E 'execvp[[:blank:]]*[(][[:blank:]]*global_argv' "$tmp/restart" || true`" ]; then
	echo "$F: the restart has no execvp() of its own program in its branch" >&2
	fail=1
else
	v=`first "$tmp/restart" 'if (recordingstatus)'`
	check='(^|[^[:alnum:]_])if[[:blank:]]*[(][[:blank:]]*recordingstatus[[:blank:]]*[)]'
	lines=
	if [ -n "$v" ]; then
		lines=`awk -v v="$v" -v at="$check" -f "$HERE/else-block.awk" "$tmp/restart"`
		awk -v v="$v" -v at="$check" -v part=block -f "$HERE/else-block.awk" "$tmp/restart" > "$tmp/past" ||
			: > "$tmp/past"
	fi
	inOrder "$tmp/past" "$close" "$drain" 'OnBeforeRestart();' 'CProgressBarCache::pbcClear();' 'hint->paint();' \
		'StopLCD4l();' 'StopSubtitles();' 'stopPlayBack();' 'carryWaitingSettings();' 'stop_daemons(true);' ||
		{ echo "$F: the restart does not drain the calls of AI clients in the block past the recording check, before OnBeforeRestart(), the hint and all it stops" >&2; fail=1; }
	[ -z "`first "$tmp/past" "$drain"`" ] || [ "`guarded "$tmp/past" "$drain"`" = yes ] ||
		{ echo "$F: the restart drains the calls of AI clients outside ENABLE_MCP or under a further condition" >&2; fail=1; }
	gateline=`first "$tmp/past" "$close"`
	[ -z "$gateline" ] || { begins "$tmp/past" "$gateline" "$close" && direct "$tmp/past" "$gateline"; } ||
		{ echo "$F: the restart closes the gate of the bouquet writers nested or under a condition in the block past the recording check" >&2; fail=1; }
	drainline=`first "$tmp/past" "$drain"`
	[ -z "$drainline" ] || { begins "$tmp/past" "$drainline" "if (!$drain)" && direct "$tmp/past" "$drainline"; } ||
		{ echo "$F: the restart drains the calls of AI clients nested or under a condition in the block past the recording check" >&2; fail=1; }
	# ahead of the slots the gate, the drain and its line, each on a line of
	# its own, and nothing else in any build
	slotsline=`first "$tmp/past" 'OnBeforeRestart();'`
	if [ -n "$slotsline" ]; then
		ahead=`sed -n "1,$((slotsline - 1))p" "$tmp/past" | grep -v -E '^[[:blank:]]*(#.*)?$' |
			sed -e 's/^[[:blank:]]*//' -e 's/[[:blank:]]*$//' || true`
		want="stopsignal::begin();
$close
if (!$drain)
printf(0);"
		if [ "$ahead" != "$want" ]; then
			echo "$F: the restart runs more than stopsignal::begin(), the gate of the bouquet writers and the drain ahead of OnBeforeRestart():" >&2
			printf '%s\n' "$ahead" | sed 's/^/  /' >&2
			fail=1
		fi
	fi
	[ "`unconditional "$tmp/restart" 'if (recordingstatus)'`" = yes ] ||
		{ echo "$F: the restart checks for a recording under a preprocessor condition" >&2; fail=1; }
	# the else, its opening and its closing brace
	for at in $lines; do
		[ "`awk -v at="$at" '
			NR == at { print d == 0 ? "yes" : "no"; exit }
			/^[[:blank:]]*#[[:blank:]]*if/ { d++ }
			/^[[:blank:]]*#[[:blank:]]*endif/ { if (d > 0) d-- }
		' "$tmp/restart"`" = yes ] || {
			echo "$F: the way past the recording check stands under a preprocessor condition" >&2
			fail=1
			break
		}
	done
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
closesFirst "$tmp/exitrun" "$begin" 'carryWaitingSettings();' ExitRun
closesFirst "$tmp/signal" 'endOnSignal(' "$drain" endOnSignal
closesFirst "$tmp/beside" 'endBesideGui(' "$brief" endBesideGui
closesFirst "$tmp/flash" 'stopDaemonsForFlash(' "$drain" stopDaemonsForFlash
closesFirst "$tmp/restart" 'if (recordingstatus)' "$drain" 'the restart'

[ $fail -eq 0 ] && echo "check-mcp-stop-order.sh: the calls of AI clients are closed first at a stop and drained before the first teardown on every way the program ends"
exit $fail
