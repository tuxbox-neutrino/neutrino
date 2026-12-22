#!/bin/sh
# A tune on the tuner of another box that gets no lock has waited for an
# answer that was no: the three places that try a failed tune again, the zap,
# the recording's and the stream's, ask fenetwork::retryTune whether they
# may, each time they would. The one function all three tune through has the
# box asked whether it is there before it waits for anything, on a transponder
# it need not tune as well: the answer is in before the wait ends, and the
# next search leaves out the tuners of a box that is gone.
#
# Why a zap over the network failed is known where it fails: asked for later
# the box may answer again. A zap forgets what the one before left first, and
# notes the reason before the event that says it failed: that a network tuner
# was left out for a box that does not answer, which comes out of the same
# search that found no other, that its tune got no signal, or that the channel
# did not come in. The program's thread reads the reason with the shutdown
# signals held back, as their handler waits for zapit's thread.
#
# zapit sorts and sets up its tuners once, when it starts, so what satipclient
# was started with is read before. The thread that asks the boxes begins with
# the tuners zapit found, and ends before zapit does.
#
# zapit cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-tune.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in src/zapit/zapit.cpp src/zapit/femanager.cpp src/zapit/frontend.cpp src/zapit/scan.cpp src/zapit/fastscan.cpp src/neutrino.cpp src/gui/scan.cpp \
	src/system/zap_failure_analyzer.cpp src/gui/zap_failure_message.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-network-tune.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-network-tune.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
body() {
	awk -v start="$1" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }'
}
count() {
	grep -c -E -- "$2" "$1" || true
}
bad() {
	echo "$1" >&2
	fail=1
}

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/zapit.cpp" > "$tmp/zapit"

# 1. Every retry is allowed by the rule: as many questions as places that
#    count one down, with the frontend's own state.
body 'bool CZapit::ZapIt(' < "$tmp/zapit" > "$tmp/zap"
body 'bool CZapit::ZapForRecord(' < "$tmp/zapit" > "$tmp/record"
awk '/^[ \t]*bool tune\(void \*/ { f = 1 } f { print } f && /^\t\t}/ { exit }' "$tmp/zapit" > "$tmp/stream"
for w in 'zap 2 live_fe' 'record 2 frontend' 'stream 1 fe'; do
	set -- $w
	n=`count "$tmp/$1" 'retry--;'`
	a=`count "$tmp/$1" "retryTune\\($3->isNetwork\\(\\), $3->tuned, retry\\)"`
	[ "$n" = "$2" ] && [ "$a" = "$2" ] ||
		bad "zapit.cpp, the $1's tune: $n retries, $a of $2 asked fenetwork::retryTune for $3"
done
[ "`count "$tmp/zapit" 'retry--;'`" = 5 ] || bad "zapit.cpp tries a tune again at a place this does not know"
if grep -n -E 'retry[ \t]*(<|>)' "$tmp/zapit" >&2; then
	bad "zapit.cpp counts retries itself instead of asking fenetwork::retryTune"
fi

# 2. Every tune asks for the box first, in the function all of them use.
body 'bool CZapit::TuneChannel(' < "$tmp/zapit" > "$tmp/tune"
awk '/^\tfrontend->askReachable\(\);/ { a = NR } /setInput\(|driveToSatellitePosition\(|tuneChannel\(/ { t = NR; if (!a) bad = 1 }
     END { exit !(a && t && !bad) }' "$tmp/tune" ||
	bad "CZapit::TuneChannel does not have the box of a network tuner asked before it tunes"
#    What it tuned to is read before it, under the lock that keeps a reload
#    from emptying the list of the transponders, and which it may not hold
#    while it waits. The signals are held back, as this may be the program's
#    thread, which tunes for a PiP. The same goes for the input it switches to
#    before.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/frontend.cpp" > "$tmp/frontend"
body 'bool CFrontend::setInput(CZapitChannel ' < "$tmp/frontend" > "$tmp/setinput"
awk '/SignalHold / { h = NR } /CServiceManager::ChannelGuard guard;/ { g = h && h < NR ? NR : 0 }
     /transponders\./ { if (!g || e) bad = 1; f = NR } g && /^\t}/ { e = NR }
     /tpI->/ { if (!f || e) bad = 1 } NR > 1 && /setInput\(/ { s = NR; if (!e) bad = 1 }
     END { exit !(f && s && !bad) }' "$tmp/setinput" ||
	bad "CFrontend::setInput reads the list of the transponders without its lock, or switches with it held"
body 'bool CFrontend::tuneChannel(' < "$tmp/frontend" > "$tmp/tunechannel"
awk '/SignalHold / { h = NR } /CServiceManager::ChannelGuard guard;/ { g = h && h < NR ? NR : 0 }
     /transponders\.find\(/ { if (!g) bad = 1; f = NR } g && /^\t}/ { e = NR }
     /transponder->/ { if (!f || e) bad = 1 } /tuneFrequency\(/ { t = NR; if (!e) bad = 1 }
     t && /setReceivedTp\(/ { r = 1 } END { exit !(f && t && r && !bad) }' "$tmp/tunechannel" ||
	bad "CFrontend::tuneChannel reads the list of the transponders after its tune, or without its lock"
#    A scan, which runs on a thread of its own, changes the list under that
#    lock: up to the end of the block that begins with it. That thread may get
#    the signals, whose handler waits for zapit's, which takes the lock to end.
for w in 'scan 2' 'fastscan 1'; do
	set -- $w
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/$1.cpp" | awk -v want="$2" '
		/SignalHold hold;/ { h = 1 } /^\t*}/ { h = 0 }
		/CServiceManager::ChannelGuard guard;/ { match($0, /^\t*/); end = substr($0, 2, RLENGTH - 1) "}"; on = h }
		on && index($0, end) == 1 { on = 0 }
		/[^A-Za-z_]transponders\.(insert|erase|clear)\(/ || /ttI->second\.feparams = / { if (on) n++; else bad = 1 }
		END { exit !(n == want && !bad) }' ||
		bad "$1.cpp changes the list of the transponders without the lock a tune reads it with, or takes it with the signals let in"
done

# 3. A zap notes the reason: none before it does anything, no signal before
#    its event, a box that does not answer from its own search, a channel that
#    did not come in on its last way out. No other search asks for that box,
#    which would tell of a tuner nobody zapped to.
awk '/abort_zapit = 0/ { on = 1 } on && /noteNetworkFailure\(channel_id, NetworkFailure::None/ { ok = 1 }
     /FindChannel\(/ { exit } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt does not begin by forgetting why the last zap failed"
awk '/noteNetworkFailure\(channel_id, NetworkFailure::NoSignal, live_fe\)/ { n = NR }
     /SendEvent\(CZapitClient::EVT_TUNE_COMPLETE, &chid/ { ok = n && n < NR; exit } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt sends its event before it notes that a network tuner got no signal"
awk '/fe == NULL\) \{/ { on = 1 } on && /noteNetworkFailure\(channel_id, NetworkFailure::Unreachable, left_out\)/ { ok = 1 }
     on && /return false/ { exit } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt does not note that its search left a network tuner out"
#    That there was a signal it says of the lock as it is then: the zap may not
#    have tuned, where the one before was on the same transponder.
awk '/^\tif \(failed\) \{/ { on = 1 }
     on && /noteNetworkFailure\(channel_id, live_fe->getStatus\(\) \? NetworkFailure::NoChannel : NetworkFailure::NoSignal, live_fe\)/ { ok = 1 }
     on && /return false/ { exit } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt does not note that the channel did not come in over a network tuner, or that its signal is gone"
for f in system/zap_failure_analyzer gui/zap_failure_message; do
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/$f.cpp" > "$tmp/`basename $f`"
done
for w in 'Unreachable UNREACHABLE' 'NoSignal NO_SIGNAL' 'NoChannel NO_CHANNEL'; do
	set -- $w
	awk -v why="case NetworkFailure::$1:" -v reason="info.reason = CZapFailureInfo::REASON_NETWORK_$2;" '
		index($0, why) { c = NR } c && NR == c + 1 && index($0, reason) { r = NR }
		r && NR == r + 1 && /^[ \t]*break;/ { ok = 1 } END { exit !ok }' "$tmp/zap_failure_analyzer" &&
	awk -v reason="case CZapFailureInfo::REASON_NETWORK_$2:" -v text="return g_Locale->getText(LOCALE_INFOVIEWER_NOTAVAILABLE_REASON_NETWORK_$2)" '
		index($0, reason) { c = NR } c && NR == c + 1 && index($0, text) { ok = 1 } END { exit !ok }' "$tmp/zap_failure_message" ||
		bad "a zap that failed for NetworkFailure::$1 is not told as such"
done
all=`count "$tmp/zapit" 'allocateFE\([^;]*&left_out\)'`
own=`count "$tmp/zap" 'allocateFE\([^;]*&left_out\)'`
every=`count "$tmp/zap" 'allocateFE\('`
[ "$own" = 3 ] && [ "$every" = 3 ] && [ "$all" = 3 ] ||
	bad "zapit.cpp asks $all searches for the tuner they left out, $own of the $every in CZapit::ZapIt"
#    A box that does not answer goes before what the tune or the tables tell:
#    where it went off since the last question, they only say no signal.
body 'void CZapit::noteNetworkFailure(' < "$tmp/zapit" > "$tmp/note"
grep -q -E '^[[:space:]]*failure\.why = fe->reachable\(\) \? why : NetworkFailure::Unreachable;' "$tmp/note" ||
	bad "CZapit::noteNetworkFailure does not take a box that does not answer for the reason before any other"
body 'NetworkFailure CZapit::GetNetworkFailure(' < "$tmp/zapit" > "$tmp/get"
awk '/SignalHold/ { h = NR } /ScopedLock/ { ok = h && h < NR } END { exit !ok }' "$tmp/get" ||
	bad "CZapit::GetNetworkFailure takes its lock without holding the signals back first"

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/femanager.cpp" > "$tmp/femanager"
body 'CFrontend * CFEManager::getFrontend(' < "$tmp/femanager" > "$tmp/search"
[ "`count "$tmp/search" 'searchOrder\('`" = 1 ] && [ "`count "$tmp/search" 'reachable\(\)'`" = 0 ] &&
[ "`count "$tmp/search" 'left_out'`" != 0 ] ||
	bad "CFEManager::getFrontend does not take the tuner it left out from its own search order"
# A scan and the signal test tune one no more than a zap does, and the test
# says why it has no tuner.
body 'CFrontend * CFEManager::getScanFrontend(' < "$tmp/femanager" > "$tmp/scanfe"
awk '/if \(!mfe->reachable\(\)\) \{/ { r = 1 } r && /silent = mfe;/ { s = 1 } s && /continue;/ { c = 1 }
     /frontend = mfe;/ { last = c } /\*left_out = silent;/ { out = 1 } END { exit !(last && out) }' "$tmp/scanfe" ||
	bad "CFEManager::getScanFrontend gives out a network tuner whose box does not answer, or does not say so"
# The box may fall silent between that question and the tune: the test then
# tunes the tuner it was offered, not the one zapit had before. A scan goes on
# with the next satellite.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/scan.cpp" > "$tmp/scan"
body 'bool CServiceScan::SetFrontend(' < "$tmp/scan" > "$tmp/setfe"
awk '/getScanFrontend\(satellitePosition, &left_out\)/ { l = 1 } l && /if \(fe == NULL && for_test\)/ { c = NR }
     c && NR == c + 1 && /fe = left_out;/ { ok = 1 } END { exit !ok }' "$tmp/setfe" &&
[ "`count "$tmp/zapit" 'SetFrontend\(sat\.position, true\)'`" = 1 ] && [ "`count "$tmp/zapit" 'SetFrontend\(sat'`" = 1 ] ||
	bad "the signal test tunes another tuner once the box of its network tuner does not answer any more"
body 'bool CServiceScan::ScanProviders(' < "$tmp/scan" > "$tmp/providers"
awk '/if\(!SetFrontend\(position\)\)/ { c = NR } c && NR == c + 1 && /continue;/ { ok = 1 } END { exit !ok }' "$tmp/providers" ||
	bad "CServiceScan::ScanProviders ends at a satellite without a tuner"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/gui/scan.cpp" > "$tmp/gscan"
awk '/getScanFrontend\(/ { on = 1 } on && /, &left_out\) == NULL/ { l = 1 }
     l && /left_out \? LOCALE_INFOVIEWER_NOTAVAILABLE_REASON_NETWORK_UNREACHABLE/ { ok = 1 }
     on && /return/ { exit } END { exit !ok }' "$tmp/gscan" ||
	bad "the signal test does not say that the box of its network tuner does not answer"

# 4. The order in which the program starts and ends what is behind them.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/neutrino.cpp" > "$tmp/neutrino"
for f in readTuners watchTuners stopWatch; do
	[ "`count "$tmp/neutrino" "satip::$f\(\)"`" = 1 ] || bad "neutrino.cpp does not call satip::$f() once"
done
for f in 'Start\(' 'Stop\(\)'; do
	[ "`count "$tmp/neutrino" "CZapit::getInstance\(\)->$f"`" = 1 ] ||
		bad "neutrino.cpp starts or ends zapit at more than the one place this looks at"
done
awk '/satip::readTuners\(\)/ { r = NR } /CZapit::getInstance\(\)->Start\(/ { z = NR; read = r }
     /satip::watchTuners\(\)/ { ok = read && z } END { exit !ok }' "$tmp/neutrino" ||
	bad "neutrino.cpp does not start zapit between satip::readTuners() and satip::watchTuners()"
body 'void stop_daemons(bool stopall, bool for_flash)' < "$tmp/neutrino" > "$tmp/stop"
awk '/satip::stopWatch\(\)/ { w = NR } /CZapit::getInstance\(\)->Stop\(\)/ { ok = w } END { exit !ok }' "$tmp/stop" ||
	bad "stop_daemons ends zapit before satip::stopWatch()"

exit $fail
