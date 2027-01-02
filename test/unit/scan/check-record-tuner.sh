#!/bin/sh
# A recording of the live channel takes the live frontend only when that
# frontend carries the channel's transponder, and it zaps the picture only
# when the live frontend does not carry it. Both are read off the frontend
# (recordtuner.h): the live channel id says nothing about where the live
# frontend stands, so CutBackNeutrino must not decide either by comparing
# it with the recorded channel's id.
#
# While a recording starts - from before it looks for its frontend until its
# start has locked that frontend - no stream is admitted, so none can take
# the frontend in between. Record counts itself as starting through a guard
# that is set up before CutBackNeutrino and ended right after the start.
#
# zapit looks for the frontend once more when it tunes, and may find another
# one than CutBackNeutrino did. The recording locks the frontend its demux
# reads from, so CutBackNeutrino asks for that one after either zap, a failed
# one too, while the live frontend is still locked.
#
# The tuner of another box that got no channel, as when that box has none
# free, is no reason to miss a recording: CutBackNeutrino tries once more with
# the tuners of the box, the live one too, and zapit ends the streams in the
# way of those and tunes for it on one of those. Such a tuner may hold its lock
# all the same, so the live channel is recorded off it as it is only with its
# picture there, and never at the second try.
#
# A zap that still tunes leaves the live frontend untuned, so CutBackNeutrino
# waits for zapit once before it reads any frontend for its choice.
#
# The program wakes zapit for the recording of a timer. The end of the record
# mode puts it back to sleep, and a recording that did not start has none, so
# the program sees to that itself once the start was tried. The end of a
# recording that waited for a tuner tries the next one that waits.
#
# When a recording ends, those that wait for a tuner are tried through the walk
# in recordtuner.h, which tries each once and holds none by an iterator while
# it starts: a start can file an entry anew, and its error box let one go. The
# manager keeps the count of the walks, so that one knows of a later one.
#
# The unit cases drive the decisions as plain functions; this holds the
# recording's code to using them. The recording manager cannot be linked
# into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-record-tuner.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
f=src/driver/record.cpp
m=src/zapit/femanager.cpp
z=src/zapit/zapit.cpp
n=src/neutrino.cpp
for i in $f $m $z $n; do
	[ -r "$SRC/$i" ] || { echo "check-record-tuner.sh: cannot read $SRC/$i" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-record-tuner.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0

# CutBackNeutrino and the steps it chooses the frontend through.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$f" | awk '
	/^class CRecordTunerOps/ { inside = 1 }
	/^bool CRecordManager::CutBackNeutrino\(/ { inside = 1 }
	inside { print }
	inside && /^};?$/ { inside = 0 }
' > "$tmp/cutback"
grep -q '^bool CRecordManager::CutBackNeutrino(' "$tmp/cutback" || { echo "check-record-tuner.sh: no CutBackNeutrino in $f" >&2; exit 1; }
grep -q '^class CRecordTunerOps' "$tmp/cutback" || { echo "check-record-tuner.sh: no CRecordTunerOps in $f" >&2; exit 1; }

# 1. No decision by the two channel ids' transponder bits.
if grep -n -E 'SAME_TRANSPONDER[ \t]*\([ \t]*live_channel_id' "$tmp/cutback" > "$tmp/hits"; then
	echo "$f: CutBackNeutrino compares the live channel id's transponder; read the live frontend instead:" >&2
	sed 's/^/  /' "$tmp/hits" >&2
	fail=1
fi

# 2. The live channel is recorded off the live frontend only when it serves,
#    and the full zap is decided by the frontend's state.
grep -q -F 'recordtuner::liveServes(' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino does not ask recordtuner::liveServes whether the live frontend carries the channel" >&2
	fail=1
}
grep -q -F 'recordtuner::choose(' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino does not choose the frontend through recordtuner::choose" >&2
	fail=1
}
# A zap while streams ended may have moved the picture: the live frontend
# the zap is decided by, and unlocked after it, is the one the choice read.
grep -q -E 'live_fe[ \t]*=[ \t]*static_cast<CFrontend \*>\(choice\.live\)' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino does not take the live frontend the choice last read" >&2
	fail=1
}
grep -q -E 'found[ \t]*=[ \t]*!recordtuner::fullZap\(' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino decides the full zap without recordtuner::fullZap" >&2
	fail=1
}
# Whether the live channel is recorded off the live frontend is asked of the
# frontend the choice read under the frontend manager's lock, not of the one
# zapit names when the question comes.
awk '
	/bool liveRecords\(void \*fe, fenetwork::Among among\)/ { f = 1 }
	f { print }
	f && /^\t\t}$/ { exit }
' "$tmp/cutback" > "$tmp/liverecords"
if [ ! -s "$tmp/liverecords" ]; then
	echo "$f: CRecordTunerOps has no liveRecords(void *fe, fenetwork::Among among)" >&2
	fail=1
else
	awk '
		/if \(live_channel_id != channel->getChannelID\(\) \|\| !live_serves\)/ { c = NR }
		c && NR == c + 1 && /return false;/ { ok = 1 }
		/return / && !ok { exit }
		END { exit !ok }
	' "$tmp/liverecords" || {
		echo "$f: CutBackNeutrino takes the live frontend for the live channel without asking whether it serves" >&2
		fail=1
	}
	tr -d ' \t\n' < "$tmp/liverecords" | grep -q -F 'returnfalse;return!live_fe->isNetwork()||(among!=fenetwork::OwnTuners&&live_fe->reachable()&&CZapit::getInstance()->PictureOver(live_fe));}' || {
		echo "$f: CRecordTunerOps::liveRecords takes the tuner of another box as it is without its picture, or at the second try" >&2
		fail=1
	}
	grep -q -E 'static_cast<CFrontend \*>\(fe\)' "$tmp/liverecords" || {
		echo "$f: CRecordTunerOps::liveRecords does not read the frontend it is given" >&2
		fail=1
	}
	if grep -n -E 'GetLiveFrontend|getLiveFE' "$tmp/liverecords" > "$tmp/hits"; then
		echo "$f: CRecordTunerOps::liveRecords reads the live frontend again instead of the one it is given:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
fi

# 3. Record counts itself as starting around the frontend search and its start.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$f" | awk '
	index($0, "bool CRecordManager::Record(const CTimerd::RecordingInfo") == 1 { inside = 1 }
	inside { print }
	inside && /^}/ { inside = 0 }
' > "$tmp/record"
[ -s "$tmp/record" ] || { echo "check-record-tuner.sh: no CRecordManager::Record in $f" >&2; exit 1; }
g=`grep -n -E 'CRecordStartGuard[ \t]+starting;' "$tmp/record" | head -1 | cut -d: -f1`
c=`grep -n -F 'CutBackNeutrino(' "$tmp/record" | head -1 | cut -d: -f1`
r=`awk -v c="${c:-0}" 'NR > c && index($0, "inst->Record()") { print NR; exit }' "$tmp/record"`
e=`grep -n -F 'starting.end()' "$tmp/record" | head -1 | cut -d: -f1`
if [ -z "$g" ] || [ -z "$c" ] || [ -z "$r" ] || [ -z "$e" ] || [ "$g" -gt "$c" ] || [ "$e" -lt "$r" ]; then
	echo "$f: Record has to count itself as starting before CutBackNeutrino and stop after the recording's start (guard ${g:-none}, search ${c:-none}, start ${r:-none}, end ${e:-none})" >&2
	fail=1
fi
grep -q -F 'beginRecordingStart()' "$SRC/$f" && grep -q -F 'endRecordingStart()' "$SRC/$f" || {
	echo "$f: the guard does not count with the frontend manager" >&2
	fail=1
}

# 4. The recording's frontend is the one its demux reads from, asked for
#    after either zap, whether it failed or not, and before the live frontend
#    is unlocked.
awk '
	/zapTo_record\(channel_id, own_only\)/ { r = NR }
	/zapTo_serviceID\(channel_id, own_only\)/ { s = NR }
	/^\t\tfrontend = CFEManager::getInstance\(\)->recordFrontend\(channel, frontend\)/ && prev !~ /if[ \t]*\(/ { f = NR }
	/unlockFrontend\(live_fe\)/ { u = NR }
	/[^ \t]/ { prev = $0 }
	END { exit !(r && s && f > r && f > s && u > f) }
' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino does not take the frontend zapit tuned for the recording" >&2
	fail=1
}
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$m" | awk '
	index($0, "CFrontend * CFEManager::recordFrontend(") == 1 { inside = 1 }
	inside && /ScopedLock/ { l = 1 }
	inside && /boundTo\(channel->getRecordDemux\(\)/ { ok = l }
	inside && /^}/ { exit }
	END { exit !ok }
' || {
	echo "$m: CFEManager::recordFrontend does not read the frontends under its lock" >&2
	fail=1
}

# 5. The second try comes once, after the live frontend was unlocked and
#    before anything a recording that has its frontend does. It wakes zapit
#    and changes the mode no more, and where it finds none the mode goes back.
awk '
	/^again:$/ { a = NR }
	/recordtuner::choose\(ops, standby, standby && recmap\.empty\(\) && !own_only, own_only\)/ { c = NR }
	/if \(choice\.way == recordtuner::NoFrontend\) \{/ { n = NR }
	n && NR == n + 1 && !/if \(!own_only\)/ { n = 0 }
	n && NR == n + 2 && !/return false;/ { n = 0 }
	n && NR == n + 3 && !/ret = false;/ { n = 0 }
	/if \(!mode_changed && mode != last_mode/ { m = NR }
	/unlockFrontend\(live_fe\)/ { u = NR }
	/if \(!ret && !own_only && frontend->isNetwork\(\)\)/ { i = NR }
	/own_only = true;/ { o = NR; os++ }
	/ret = true;/ { r = NR }
	/goto again;/ { g = NR; gs++ }
	/setRecordMode\( true \)/ { s = NR }
	END { exit !(a && c > a && n > c && m && u && i > u && o > i && r > i && g > o && g > r && s > g && os == 1 && gs == 1) }
' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino does not try once more with the tuners of the box when one of another box fails" >&2
	fail=1
}
grep -q -E 'yieldStreams\([^;]*, own_only\)' "$tmp/cutback" || {
	echo "$f: the second try does not have zapit end the streams on the tuners of the box" >&2
	fail=1
}
grep -q -F 'allocateFE(channel, true, among)' "$tmp/cutback" || {
	echo "$f: CRecordTunerOps::allocate does not search among the tuners it is told" >&2
	fail=1
}
#    zapit searches again for its zap, so it is told as well.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$z" > "$tmp/zapit"
body() {
	awk -v start="$1" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }' "$tmp/zapit"
}
grep -q -F 'among = msgZaptoServiceID.own_only ? fenetwork::OwnTuners : fenetwork::AllTuners;' "$tmp/zapit" &&
grep -q -F 'ZapForRecord(msgZaptoServiceID.channel_id, among)' "$tmp/zapit" &&
grep -q -F 'ZapTo(msgZaptoServiceID.channel_id, (rmsg.cmd == CZapitMessages::CMD_ZAPTO_SUBSERVICEID), among)' "$tmp/zapit" &&
body 'unsigned int CZapit::ZapTo(t_channel_id ' | grep -q -F 'ZapIt(channel_id, false, true, among, show)' || {
	echo "$z: the zap for the second try does not hand on that it takes a tuner of the box" >&2
	fail=1
}
body 'bool CZapit::ZapForRecord(' | awk '
	/allocateFE\(/ { n++ }
	/allocateFE\(newchannel, false, among[,)]/ { a++ }
	END { exit !(n && n == a) }
' || {
	echo "$z: CZapit::ZapForRecord does not search among the tuners it is told" >&2
	fail=1
}
#    The zap has its tuner found by steps that search in one place.
body 'class CZapit::PictureTunerOps' > "$tmp/ops"
body 'bool CZapit::ZapIt(' | grep -q -F '= TunerForZap(newchannel, forupdate, among, left_out);' &&
body 'CFrontend * CZapit::TunerForZap(' | grep -q -E 'PictureTunerOps ops\(\*this, channel, [^;]*, among, ends\);' &&
grep -q -F 'among(a)' "$tmp/ops" && awk '
	/allocateFE\(/ { n++ }
	/allocateFE\(channel, false, among, &left_out\)/ { a++ }
	END { exit !(n == 1 && a == 1) }
' "$tmp/ops" || {
	echo "$z: CZapit::ZapIt does not search among the tuners it is told" >&2
	fail=1
}
awk '
	/^void CZapit::YieldStreams\(/ { y = 1 }
	y && /StreamYieldOps ops\(\*this, connfd, msg\.own_only != 0\)/ { a = 1 }
	y && /^}/ { y = 0 }
	/streamsToEndFor\(channel, streams,/ { s = NR }
	s && NR <= s + 1 && /zapit\.config\.noSameFE, own_only\)/ { b = 1 }
	END { exit !(a && b) }
' "$tmp/zapit" || {
	echo "$z: a yield does not hand on that the recording takes a tuner of the box only" >&2
	fail=1
}
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$m" | awk '
	index($0, "fesearch::StreamsToEnd CFEManager::streamsToEndFor(") == 1 { inside = 1 }
	inside && /const bool left_out = own_only && fe->isNetwork\(\);/ { d = 1 }
	inside && d && /if \(left_out\)/ { o = NR }
	inside && o && NR == o + 1 && /views\[i\]\.usable = false;/ { u = 1 }
	inside && d && /u\.live = fe == live && !left_out;/ { l = 1 }
	inside && /^}/ { exit }
	END { exit !(u && l) }
' || {
	echo "$m: CFEManager::streamsToEndFor keeps a stream for a tuner of another box the recording does not take" >&2
	fail=1
}

# 6. Whichever way the start of a recording ends, zapit may sleep again. So it
#    may after the end of one, which starts those that wait. The call stands in
#    the block that returns, so that it hangs on nothing.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$n" > "$tmp/neutrino"
for w in 'START Record 2' 'STOP Stop 1'; do
	set -- $w
	awk -v msg="msg == NeutrinoMessages::RECORD_$1)" -v call="CRecordManager::getInstance()->$2(" -v ways="$3" '
		index($0, msg) { on = 1; next }
		on && /^\t}/ { exit }
		{ match($0, /^\t*/); depth = RLENGTH }
		on && index($0, call) { tried = 1; back = -1 }
		on && /^\t*standbyToStandby\(\);/ { back = tried && prev ~ /[;}]$/ ? depth : -1 }
		on && /return / { n++; if (back != depth) bad = 1; tried = 0; back = -1 }
		/[^ \t]/ { prev = $0 }
		END { exit !(n == ways && !bad) }
	' "$tmp/neutrino" || {
		echo "$n: a recording that did not start leaves zapit awake in standby (RECORD_$1)" >&2
		fail=1
	}
done
awk '
	/msg == NeutrinoMessages::RECORD_START\)/ { on = 1; next }
	on && /^\t}/ { exit }
	on && /wakeupFromStandby\(\);/ { woke = 1 }
	END { exit !woke }
' "$tmp/neutrino" || {
	echo "$n: a timer's recording does not wake zapit where this looks for it" >&2
	fail=1
}

# 7. Those that wait are tried through the walk the cases drive.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$f" | awk '
	/^void CRecordManager::StartNextRecording\(\)/ { on = 1 }
	on && /recordtuner::startWaiting\(nextmap, nextmap_starting, nextmap_walks,/ { walk = 1 }
	on && /nextmap_walks/ { counts++ }
	on && walk && /return .*canTune\(channel\) && Record\(eventinfo\);/ { start = 1 }
	on && /nextmap(\.|_)(begin|erase|iterator|pop|remove)/ { own = 1 }
	on && /^}/ { exit }
	END { exit !(start && !own && counts == 1) }
' || {
	echo "$f: StartNextRecording walks the recordings that wait by itself, not through recordtuner::startWaiting" >&2
	fail=1
}
#    One that is deleted meanwhile leaves both lists before: another may get
#    its address.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$f" | awk '
	/^bool CRecordManager::Stop\(const CTimerd::RecordingStopInfo \* recinfo\)/ { on = 1 }
	on && /nextmap_starting\.remove\(\*it\);/ { off = 1 }
	on && /delete \*it;/ { ok = off }
	on && /^}/ { exit }
	END { exit !ok }
' || {
	echo "$f: a recording that waits is deleted while its start may be under way, and still counts as started" >&2
	fail=1
}

# 8. The wait for a zap still tuning comes before the choice, and not again at
#    the second try. The one after zapit's wake is another, deeper in the text.
awk '
	/^bool CRecordManager::CutBackNeutrino\(/ { on = 1 }
	on && /^\tg_Zapit->(getMode|awaitCommands)\(\);[ \t]*$/ { w = NR; ws++ }
	on && /^again:$/ { a = NR }
	on && /recordtuner::choose\(/ { c = NR }
	END { exit !(ws == 1 && a > w && c > a) }
' "$tmp/cutback" || {
	echo "$f: CutBackNeutrino chooses a frontend while a zap may still be tuning the live one" >&2
	fail=1
}

exit $fail
