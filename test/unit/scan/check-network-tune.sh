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
# A zap that such a box failed is made again once the box answers, where
# nothing is shown since: the box is asked at once, zapit's loop looks between
# two commands whether that zap would find a tuner now and tells the program,
# and the program zaps to the channel asked for last, unless another zap went
# out since. The wait holds on where that zap would be lost: in standby, under
# a channel scan or the signal test, and while a file is played.
#
# zapit sorts and sets up its tuners once, when it starts, so what satipclient
# was started with is read before. The thread that asks the boxes begins with
# the tuners zapit found, and ends after sectionsd and zapit do: a filter they
# stop at their end may wait for a device that this thread is to close.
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
for f in src/zapit/zapit.cpp src/zapit/zapit.h src/zapit/femanager.cpp src/zapit/frontend.cpp src/zapit/scan.cpp src/zapit/fastscan.cpp src/neutrino.cpp src/gui/scan.cpp \
	src/system/zap_failure_analyzer.cpp src/gui/zap_failure_message.cpp src/driver/rcinput.cpp; do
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
#    The zap and the recording leave a frontend tuned that is in use and has
#    its signal: a retry would cut a gap into what reads it. The stream's own is in use by its
#    hold and by nothing else.
body 'static void tuneAgain(' < "$tmp/zapit" > "$tmp/again"
awk '/^\tif \(!frontend->Locked\(\) \|\| !frontend->getStatus\(\)\)$/ { l = NR } l && NR == l + 1 && /^\t\tfrontend->tuned = false;$/ { ok = 1 } END { exit !ok }' "$tmp/again" &&
[ "`count "$tmp/zap" 'tuneAgain\(live_fe\);'`" = 2 ] && [ "`count "$tmp/record" 'tuneAgain\(frontend\);'`" = 2 ] &&
[ "`count "$tmp/zap" 'tuned = '`" = 0 ] && [ "`count "$tmp/record" 'tuned = '`" = 0 ] ||
	bad "zapit.cpp tunes a frontend again that a recording or a stream reads"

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
for w in 'NoDevice NO_DEVICE' 'Unreachable UNREACHABLE' 'NoSignal NO_SIGNAL' 'NoChannel NO_CHANNEL'; do
	set -- $w
	awk -v why="case NetworkFailure::$1:" -v reason="info.reason = CZapFailureInfo::REASON_NETWORK_$2;" '
		index($0, why) { c = NR } c && NR == c + 1 && index($0, reason) { r = NR }
		r && NR == r + 1 && /^[ \t]*break;/ { ok = 1 } END { exit !ok }' "$tmp/zap_failure_analyzer" &&
	awk -v reason="case CZapFailureInfo::REASON_NETWORK_$2:" -v text="return g_Locale->getText(LOCALE_INFOVIEWER_NOTAVAILABLE_REASON_NETWORK_$2)" '
		index($0, reason) { c = NR } c && NR == c + 1 && index($0, text) { ok = 1 } END { exit !ok }' "$tmp/zap_failure_message" ||
		bad "a zap that failed for NetworkFailure::$1 is not told as such"
done
body 'class CZapit::PictureTunerOps' < "$tmp/zapit" > "$tmp/picture"
body 'CFrontend * CZapit::TunerForZap(' < "$tmp/zapit" > "$tmp/forzap"
all=`count "$tmp/zapit" 'allocateFE\([^;]*&left_out\)'`
own=`count "$tmp/picture" 'allocateFE\([^;]*&left_out\)'`
every=`count "$tmp/picture" 'allocateFE\('`
[ "$own" = 1 ] && [ "$every" = 1 ] && [ "$all" = 1 ] ||
	bad "zapit.cpp asks $all searches for the tuner they left out, $own of the $every the picture's tuner is found by"
[ "`count "$tmp/zap" 'allocateFE\('`" = 0 ] && grep -q -F '= TunerForZap(newchannel, forupdate, among, left_out);' "$tmp/zap" &&
grep -q -F 'left_out = ops.left_out;' "$tmp/forzap" ||
	bad "CZapit::ZapIt does not get told which tuner the search for its own left out"
#    A frontend that is gone on this box goes before a box that does not answer,
#    and that before what the tune or the tables tell: where one of them went
#    since the last question, they only say no signal.
body 'void CZapit::noteNetworkFailure(' < "$tmp/zapit" > "$tmp/note"
tr -s ' \t\n' ' ' < "$tmp/note" | grep -q -F 'failure.why = fe->deviceGone() ? NetworkFailure::NoDevice : fe->reachable() ? why : NetworkFailure::Unreachable;' ||
	bad "CZapit::noteNetworkFailure does not take a frontend that is gone here, or a box that does not answer, for the reason before any other"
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
awk '/views\[n\]\.usable = scans\(fes\[n\], satellitePosition\) &&$/ { u = 1 }
     u && /if \(views\[n\]\.usable && !views\[n\]\.tunable && !silent\)/ { c = NR } c && NR == c + 1 && /silent = fes\[n\];/ { s = 1 }
     s && /fesearch::pickScan\(views\)/ { p = 1 }
     p && /if \(!frontend && silent && left_out\)/ { l = NR } l && NR == l + 1 && /\*left_out = silent;/ { out = 1 } END { exit !out }' "$tmp/scanfe" ||
	bad "CFEManager::getScanFrontend gives out a network tuner whose box does not answer, or does not say so"
# The box may fall silent between that question and the tune: the test then
# tunes the tuner it was offered, not the one zapit had before. A scan goes on
# with the next satellite.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/scan.cpp" > "$tmp/scan"
body 'bool CServiceScan::SetFrontend(' < "$tmp/scan" > "$tmp/setfe"
awk '/getScanFrontend\(satellitePosition, &left_out,$/ { l = 1 } l && /if \(fe == NULL && for_test\)/ { c = NR }
     c && NR == c + 1 && /fe = left_out;/ { ok = 1 } END { exit !ok }' "$tmp/setfe" &&
[ "`count "$tmp/zapit" 'SetFrontend\(sat\.position, true\)'`" = 1 ] && [ "`count "$tmp/zapit" 'SetFrontend\(sat'`" = 1 ] ||
	bad "the signal test tunes another tuner once the box of its network tuner does not answer any more"
body 'bool CServiceScan::ScanProviders(' < "$tmp/scan" > "$tmp/providers"
awk '/if\(!SetFrontend\(position\)\)/ { c = NR } c && NR == c + 1 && /continue;/ { ok = 1 } END { exit !ok }' "$tmp/providers" ||
	bad "CServiceScan::ScanProviders ends at a satellite without a tuner"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/gui/scan.cpp" > "$tmp/gscan"
awk '/getScanFrontend\(/ { on = 1 } on && /, &left_out\) == NULL/ { l = 1 }
     l && /!left_out \? LOCALE_INFOVIEWER_NOTAVAILABLE_REASON_NO_SOURCE_CONFIG :/ { n = NR }
     n && NR == n + 1 && /left_out->deviceGone\(\) \? LOCALE_INFOVIEWER_NOTAVAILABLE_REASON_NETWORK_NO_DEVICE :/ { g = NR }
     g && NR == g + 1 && /LOCALE_INFOVIEWER_NOTAVAILABLE_REASON_NETWORK_UNREACHABLE,/ { ok = 1 }
     on && /return/ { exit } END { exit !ok }' "$tmp/gscan" ||
	bad "the signal test does not say that the box of its network tuner does not answer, or that the tuner is gone here"

# 4. A zap that a silent box failed is made again. Every zap is told to
#    ZapAgain where it begins, and its failure where it leaves nothing to see:
#    no picture, or one from a box that is gone as well.
awk '/if \(why == NetworkFailure::None\)/ { b = NR } b && NR == b + 1 && /zap_again\.begins\(channel_id\);/ { n = 1 }
     /shown = picture_fe;/ { p = 1 }
     p && /if \(failure\.noTuner\(\) && \(!shown \|\| !shown->reachable\(\)\)\)/ { f = NR }
     f && NR == f + 1 && /zap_again\.failed\(\);/ { m = 1 } END { exit !(n && m) }' "$tmp/note" ||
	bad "CZapit::noteNetworkFailure does not have a zap without a picture made again"
for f in begins failed answered; do
	[ "`count "$tmp/zapit" "zap_again\.$f\("`" = 1 ] || bad "zapit.cpp does not call zap_again.$f() once"
done
awk '/fe == NULL\) \{/ { on = 1 } on && /if \(left_out\)/ { l = NR } l && NR == l + 1 && /left_out->askReachable\(\);/ { ok = 1 }
     on && /return false/ { exit } END { exit !ok }' "$tmp/zap" ||
	bad "CZapit::ZapIt does not have the box asked whose tuner it left out"
#    Which tuner it would get is asked of its own search, as another one may be
#    free by now, and one whose box is silent is found while it is in use.
body 'void CZapit::tellTunerBack(' < "$tmp/zapit" > "$tmp/tell"
has() {
	tr -s ' \t\n' ' ' < "$1" | grep -q -F -- "$2"
}
has "$tmp/tell" 'if (!zap_again.waits() || standby || box_standby || decoders_lent || test_fe || CServiceScan::getInstance()->Active()) return;' ||
	bad "CZapit::tellTunerBack tells of a tuner where the zap would be lost"
has "$tmp/tell" 'std::vector<CFrontend *>(), false) : NULL; there = fe && fe->reachable(); }' &&
has "$tmp/tell" 'if (!there) return; zap_again.answered(); SendEvent(CZapitClient::EVT_TUNER_BACK); }' ||
	bad "CZapit::tellTunerBack does not tell, once, that the zap would find a tuner now"
#    The program may take the channel out of the list meanwhile. The lock of the
#    frontends goes first, as in CEpgScan::Next(). That of the channels is not
#    waited for: who has it may be waiting for zapit, as the program's end does.
has "$tmp/tell" 'bool there = false; fem->Lock(); { CServiceManager::ChannelGuard guard(CServiceManager::NoWait); CZapitChannel * channel = guard.held() ? CServiceManager::getInstance()->FindChannel(net_failure_channel) : NULL;' &&
has "$tmp/tell" 'there = fe && fe->reachable(); } fem->Unlock();' ||
	bad "CZapit::tellTunerBack does not hold the lock of the frontends and then, where nobody has it, that of the channels while it reads the channel"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/getservices.h" > "$tmp/getservices_h"
has "$tmp/getservices_h" 'bool TryLockChannels() { return channels_mutex.trylock() == 0; }' &&
has "$tmp/getservices_h" 'explicit ChannelGuard(NoWait_t) : has(CServiceManager::getInstance()->TryLockChannels()) {} ~ChannelGuard() { if (has) CServiceManager::getInstance()->UnlockChannels(); } bool held() const { return has; }' ||
	bad "CServiceManager::ChannelGuard waits for the lock of the channels where it is asked not to, or gives back what it does not have"
#    It asks twice a second. zapitCfg is what the pages of the tuners work on:
#    read anew each time, it would take back what is being changed there. What
#    the search goes by is as zapit has it now all the same.
has "$tmp/tell" 'fem->zapFrontendFor(channel, std::vector<CFrontend *>(), false)' ||
	bad "CZapit::tellTunerBack has the settings read anew, which a page may be changing"
body 'CFrontend * CFEManager::zapFrontendFor(' < "$tmp/femanager" > "$tmp/search"
has "$tmp/search" 'bool settings) { OpenThreads::ScopedLock<OpenThreads::Mutex> m_lock(mutex); if (settings) CZapit::getInstance()->GetConfig(zapitCfg); noSameFE = CZapit::getInstance()->NoSameFE();' &&
[ "`count "$tmp/search" 'zapitCfg'`" = 1 ] ||
	bad "CFEManager::zapFrontendFor reads the settings anew for who asked it not to, or goes by an old one"
#    The lock of a channel stops the picture as a player does, and nothing ends
#    it but a zap with a signal. Only a player's asks for a PMT. The marks are
#    set on two threads, so they change together under a mutex.
awk '/case CZapitMessages::CMD_SB_LOCK_PLAYBACK:/ { on = 1 } on { print } on && /break;/ { exit }' "$tmp/zapit" > "$tmp/lock"
awk '/case CZapitMessages::CMD_SB_UNLOCK_PLAYBACK:/ { on = 1 } on { print } on && /break;/ { exit }' "$tmp/zapit" > "$tmp/unlock"
body 'void CZapit::unlockPlayBack(' < "$tmp/zapit" >> "$tmp/unlock"
body 'void CZapit::NoteLock(' < "$tmp/zapit" > "$tmp/note"
has "$tmp/lock" 'NoteLock(msgBool.truefalse);' &&
has "$tmp/note" '{ OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex); playbackStopForced = true;' &&
has "$tmp/note" 'if (sendpmt) decoders_lent = true; else picture_held = true;' &&
has "$tmp/unlock" 'unlockPlayBack(msgBool.truefalse);' &&
has "$tmp/unlock" '{ OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex); playbackStopForced = picture_held.load(); decoders_lent = false; }' ||
	bad "zapit.cpp takes the lock of a channel for a player, or goes on waiting for one that has ended"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/zapit.h" > "$tmp/zapit_h"
has "$tmp/zapit_h" 'void EnablePlayback(bool enable) { OpenThreads::ScopedLock<OpenThreads::Mutex> lock(hold_mutex); playbackStopForced = !enable || picture_held; decoders_lent = !enable; }' ||
	bad "CZapit::EnablePlayback does not say whether a player has the decoders"
body 'void CZapit::run(' < "$tmp/zapit" > "$tmp/run"
[ "`count "$tmp/run" 'tellTunerBack\(\);'`" = 1 ] && [ "`count "$tmp/zapit" 'tellTunerBack\('`" = 2 ] ||
	bad "CZapit::tellTunerBack is to be called once, in CZapit::run"
#    The event gets to the program, and the zap is the last one's again.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/driver/rcinput.cpp" > "$tmp/rcinput"
awk '/case CZapitClient::EVT_TUNER_BACK:/ { c = NR } c && NR == c + 1 && /\*msg[ \t]*= NeutrinoMessages::EVT_TUNER_BACK;/ { ok = 1 }
     END { exit !ok }' "$tmp/rcinput" || bad "rcinput.cpp does not pass EVT_TUNER_BACK on"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/neutrino.cpp" > "$tmp/neutrino"
body 'void CNeutrinoApp::InitZapitClient(' < "$tmp/neutrino" > "$tmp/client"
n=`sed -n 's/^#define ZAPIT_EVENT_COUNT[ \t]*\([0-9]*\).*/\1/p' "$tmp/client"`
a=`count "$tmp/client" '^[[:space:]]*CZapitClient::EVT_[A-Z_]+,'`
[ -n "$n" ] && [ "$n" = "$a" ] && [ "`count "$tmp/client" '^[[:space:]]*CZapitClient::EVT_TUNER_BACK,'`" = 1 ] ||
	bad "InitZapitClient registers $a events of ${n:-none}, or not EVT_TUNER_BACK"
awk '/msg == NeutrinoMessages::EVT_TUNER_BACK\)/ { c = NR } c && NR == c + 1 && /rezapOverNetwork\(mode, channelList\);/ { ok = 1 }
     END { exit !ok }' "$tmp/neutrino" || bad "the program does not zap again at EVT_TUNER_BACK"
body 'static void rezapOverNetwork(' < "$tmp/neutrino" > "$tmp/again"
awk '/mode != NeutrinoModes::mode_tv && mode != NeutrinoModes::mode_radio/ { m = 1 }
     /asked = g_RemoteControl->current_channel_id;/ { a = 1 }
     a && /GetNetworkFailure\(asked\)\.why == NetworkFailure::None/ { f = 1 }
     /return;/ { r = NR } /zapTo_ChannelID\(asked, true\)/ { ok = m && f && r } END { exit !ok }' "$tmp/again" ||
	bad "rezapOverNetwork does not zap to the channel asked for last, or not only while its last zap has failed"

# 5. The order in which the program starts and ends what is behind them. Two
#    functions end it: stop_daemons, and endBesideGui after a signal that finds
#    the program's thread held up.
for f in readTuners watchTuners; do
	[ "`count "$tmp/neutrino" "satip::$f\(\)"`" = 1 ] || bad "neutrino.cpp does not call satip::$f() once"
done
[ "`count "$tmp/neutrino" 'CZapit::getInstance\(\)->Start\('`" = 1 ] ||
	bad "neutrino.cpp starts zapit at more than the one place this looks at"
awk '/satip::readTuners\(\)/ { r = NR } /CZapit::getInstance\(\)->Start\(/ { z = NR; read = r }
     /satip::watchTuners\(\)/ { ok = read && z } END { exit !ok }' "$tmp/neutrino" ||
	bad "neutrino.cpp does not start zapit between satip::readTuners() and satip::watchTuners()"
for f in 'satip::stopWatch()' 'CZapit::getInstance()->Stop()'; do
	[ "`grep -c -F -- "$f" "$tmp/neutrino" || true`" = 2 ] ||
		bad "neutrino.cpp does not call $f at the two places this looks at, and only there"
done
body 'void stop_daemons(bool stopall, bool for_flash)' < "$tmp/neutrino" > "$tmp/stop"
awk '/CEitManager::getInstance\(\)->Stop\(\)/ { e = NR } /CZapit::getInstance\(\)->Stop\(\)/ { z = e }
     /^\tsatip::stopWatch\(\)/ { ok = z } END { exit !ok }' "$tmp/stop" ||
	bad "stop_daemons does not end sectionsd and zapit before satip::stopWatch()"
#    The other one leaves sectionsd as it is.
body 'static void endBesideGui()' < "$tmp/neutrino" > "$tmp/beside"
awk '/CZapit::getInstance\(\)->Stop\(\)/ { z = NR } /^\tsatip::stopWatch\(\)/ { ok = z } END { exit !ok }' "$tmp/beside" ||
	bad "endBesideGui does not end zapit before satip::stopWatch()"

exit $fail
