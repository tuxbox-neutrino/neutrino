#!/bin/sh
# zapit tunes a frontend to something else only once no stream reads it any
# more. A channel scan and the signal test tune whatever has the satellite,
# also a frontend a stream has, so zapit asks the streams for it first and
# waits until they have let go: before the scan's thread starts, for every
# satellite it goes through, and before the first step of a test tune, once
# it is certain that the test tunes at all. The frontends that share the
# input lose what they receive as well, and are asked for with it. The
# scan's thread chooses among those alone, and nothing ends for a scan that
# does not start. While a scan or the test runs, no stream is given one of
# them, nor an FBC link on the input of one.
#
# The wait belongs to zapit's thread, as the register of the holds does. A
# fast scan is started by the GUI's thread, so nothing is asked for there.
# The wait holds no lock and ends when zapit stops.
#
# On the other side are the two threads that read a stream's frontend. Each
# looks at every round whether its hold still stands; once it does not, it
# ends the descrambling, the demux and the readings of the signal, whatever
# of them it has, and drops the hold last.
#
# The unit cases drive the register and the wait over models; this holds the
# program's code to that order. None of it can be linked into the test
# binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-stream-recall.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in src/zapit/zapit.cpp src/zapit/scan.cpp src/zapit/femanager.cpp src/driver/streamts.cpp src/driver/streamts.h src/driver/satip/satipstream.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-stream-recall.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-stream-recall.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
bad() {
	echo "check-stream-recall.sh: $1" >&2
	fail=1
}
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1"
}
# A function or a class at the top level, up to the line that closes it.
body() {
	awk -v start="$2" 'index($0, start) == 1 && $0 !~ /;[[:blank:]]*$/ { f = 1 } f { print } f && /^};?[[:blank:]]*$/ { exit }' "$1" > "$tmp/fn"
	[ -s "$tmp/fn" ] || { echo "check-stream-recall.sh: no $2 in $3" >&2; exit 1; }
}
# The number of the first line of the function that matches, 0 for none.
at() {
	awk -v re="$1" '$0 ~ re { n = NR; exit } END { print n + 0 }' "$tmp/fn"
}
count() {
	awk -v re="$1" '$0 ~ re { n++ } END { print n + 0 }' "$tmp/fn"
}
# The lines named by their numbers stand there, in this order.
inorder() {
	last=0
	for n in "$@"; do
		[ "$n" -gt "$last" ] || return 1
		last=$n
	done
}

strip "$SRC/src/zapit/zapit.cpp" > "$tmp/zapit"

# 1. A scan: the streams go after the playback has stopped and before the
#    scan's thread starts. A scan of the providers asks for the frontend of
#    each, a scan of one transponder for that of the first, which it uses.
body "$tmp/zapit" 'bool CZapit::StartScan(' src/zapit/zapit.cpp
started='^	if [(]CServiceScan::getInstance[(][)]->Started[(][)][)]$'
takes='^	if [(]!TakeForScan[(]fes[)][)]$'
starts='^	return CServiceScan::getInstance[(][)]->Start[(].*, &fes[)];$'
inorder `at "$started"` `at '^	PrepareScan[(][)];'` `at 'scanProviders[.]begin[(][)]'` `at 'getScanFrontend[(][[:alnum:]_]+->first[)]'` \
	`at "$takes"` `at "$starts"` &&
[ "`count 'for [(].*scanProviders[.]begin[(][)].*!= scanProviders[.]end[(][)]'`" = 1 ] ||
	bad "CZapit::StartScan does not take the frontends of all its satellites from the streams between PrepareScan and the start of the scan"
body "$tmp/zapit" 'bool CZapit::StartScanTP(' src/zapit/zapit.cpp
inorder `at "$started"` `at '^	PrepareScan[(][)];'` `at 'if [(]!scanProviders[.]empty[(][)][)]'` `at 'getScanFrontend[(]scanProviders[.]begin[(][)]->first[)]'` \
	`at "$takes"` `at "$starts"` ||
	bad "CZapit::StartScanTP does not take the frontend of its satellite from the streams between PrepareScan and the start of the scan"

# 2. The signal test: a type of transponder it does not know ends it before
#    a stream does, and nothing of the tune comes before the streams ended.
awk '/case CZapitMessages::CMD_TUNE_TP:/ { f = 1; print; next } f && /case CZapitMessages::/ { exit } f { print }' "$tmp/zapit" > "$tmp/fn"
[ -s "$tmp/fn" ] || { echo "check-stream-recall.sh: no CMD_TUNE_TP in src/zapit/zapit.cpp" >&2; exit 1; }
take=`at '^[ 	]*if [(]!TakeForScan[(]std::vector<CFrontend [*]>[(]1, live_fe[)][)][)]$'`
tune=`at 'live_fe->tuneFrequency[(]'`
inorder `at '^[ 	]*break;'` "$take" "`at 'live_fe->(setInput|driveToSatellitePosition|tuneFrequency)[(]'`" &&
[ "`count 'TakeForScan[(]'`" = 1 ] && [ "`count 'live_fe->tuneFrequency[(]'`" = 1 ] &&
inorder `at '^[ 	]*test_fe = live_fe;'` "$tune" ||
	bad "CMD_TUNE_TP does not take the frontend from the streams before the first step of its tune, behind the check of the type"
# The one way out is that of a zapit that stops, right behind the call.
awk -v a="$take" -v b="$tune" 'NR > a + 1 && NR < b && /(^|[^[:alnum:]_])(break|return|goto|continue)([^[:alnum:]_]|$)/ { print "  " $0; n++ } END { exit !n }' "$tmp/fn" > "$tmp/hits" && {
	bad "CMD_TUNE_TP ends streams for a test that then does not tune:"
	cat "$tmp/hits" >&2
}

# 3. What all three do: the frontends with those on the same input, kept for
#    as long as a scan that runs has them, and one wait for all of them, under
#    no lock. Nothing else in the program asks a stream for its frontend.
body "$tmp/zapit" 'bool CZapit::TakeForScan(' src/zapit/zapit.cpp
inorder `at '^	if [(]!CServiceScan::getInstance[(][)]->Active[(][)][)]$'` `at '^		scan_fes[.]clear[(][)];'` `at 'scanTakes[(]'` \
	`at 'streamrecall::run[(][[:alnum:]_]+, [[:alnum:]_]+, streamrecall::kBudgetMs[)]'` `at '^	return ops[.]serving[(][)];$'` &&
[ "`count 'scan_fes[.]clear[(]'`" = 1 ] && [ "`count 'streamrecall::run[(]'`" = 1 ] ||
	bad "CZapit::TakeForScan does not collect the frontends and those on their inputs, and wait once for the streams on all of them"
if grep -n -E 'ScopedLock|[Ll]ock(Frontends)?\(' "$tmp/fn" > "$tmp/hits"; then
	bad "CZapit::TakeForScan holds a lock, and a stream that ends may need it:"
	sed 's/^/  /' "$tmp/hits" >&2
fi
body "$tmp/zapit" 'class CZapit::StreamRecallOps' src/zapit/zapit.cpp
[ "`count 'bool serving[(][)] [{] return zapit[.]started && !zapit[.]stopping; [}]'`" = 1 ] ||
	bad "CZapit::StreamRecallOps does not end the wait once zapit stops"
[ "`count 'size_t recall[(]void [*]fe[)] [{] return streamhold::recall[(]fe, &releaseStreamFrontend[)]; [}]'`" = 1 ] ||
	bad "CZapit::StreamRecallOps does not ask the register, which gives each frontend back"
n=`awk '/(^|[^[:alnum:]_:])TakeForScan[(]/ { n++ } END { print n + 0 }' "$tmp/zapit"`
[ "$n" = 3 ] || bad "CZapit::TakeForScan is called in $n places; three, the two scans and the signal test"
for f in 'void CZapit::PrepareScan(' 'bool CZapit::StartFastScan('; do
	body "$tmp/zapit" "$f" src/zapit/zapit.cpp
	[ "`count '(TakeForScan|streamrecall|streamhold|scan_fes)([^[:alnum:]_]|$)'`" = 0 ] ||
		bad "$f...) touches the holds of the streams; it runs on the GUI's thread as well"
done
( cd "$SRC" && grep -r -l -E '(^|[^[:alnum:]_])streamrecall::run[[:space:]]*\(' src --include='*.cpp' --include='*.h' ) | sort > "$tmp/callers" || true
[ "`cat "$tmp/callers"`" = src/zapit/zapit.cpp ] || {
	bad "streamrecall::run belongs to zapit's thread; called from:"
	sed 's/^/  /' "$tmp/callers" >&2
}

#    The scan's thread keeps to what was taken: a frontend it finds beside
#    that may have a stream on it. The signal test chooses among all, before
#    anything is taken for it. A stream counts as a use of its frontend in
#    every build, so that a free one goes first.
strip "$SRC/src/zapit/scan.cpp" > "$tmp/scan"
body "$tmp/scan" 'bool CServiceScan::SetFrontend(' src/zapit/scan.cpp
[ "`count 'getScanFrontend[(]'`" = 1 ] && [ "`count '^[ 	]*for_test [|][|] !choose_among [?] NULL : &scan_among[)];$'`" = 1 ] ||
	bad "CServiceScan::SetFrontend chooses a frontend zapit did not take from the streams"
body "$tmp/scan" 'bool CServiceScan::Start(' src/zapit/scan.cpp
inorder `at '^	choose_among = reserved != NULL;$'` `at '^		scan_among = [*]reserved;$'` `at '[^[:alnum:]_]start[(][)];'` ||
	bad "CServiceScan::Start does not hand the frontends that were taken to the scan before its thread runs"
strip "$SRC/src/zapit/femanager.cpp" > "$tmp/femanager"
body "$tmp/femanager" 'CFrontend * CFEManager::getScanFrontend(' src/zapit/femanager.cpp
inorder `at 'streamhold::held[(]streams,'` `at '[(]!among [|][|] std::find[(]among->begin[(][)], among->end[(][)], fes[[]n[]][)] != among->end[(][)][)];$'` \
	`at 'std::find[(]streams, streams [+] held, [(]void [*][)] fes[[]n[]][)] != streams [+] held[)]$'` `at '^			views[[]n[]][.]locked = true;$'` \
	`at 'fesearch::pickScan[(]views[)]'` ||
	bad "CFEManager::getScanFrontend does not keep to the frontends it is given, or takes one a stream reads for free"

# 4. While one of them runs a stream's admission knows its frontends: those
#    zapit took for it, and the one a scan is at now.
body "$tmp/zapit" 'void CZapit::StreamFacts(' src/zapit/zapit.cpp
inorder `at 'scan_runs = CServiceScan::getInstance[(][)]->Active[(][)];'` `at '^	if [(]test_fe [|][|] scan_runs[)]'` `at 'f[.]scanned[.]push_back[(]scan_fes[[][[:alnum:]_]+[]]->getNumber[(][)][)];'` &&
inorder `at '^	if [(]scan_runs[)]'` `at 'scanTakes[(].*getLiveFE[(][)][)]'` `at 'f[.]scanned[.]push_back[(]now[[]'` ||
	bad "CZapit::StreamFacts does not name the frontends a scan or the signal test tunes"

#    An FBC link tunes from the input of its root, and is tied to none that a
#    scan tunes: not for the choice, nor when it is tied.
body "$tmp/zapit" 'class CZapit::StreamHoldOps' src/zapit/zapit.cpp
inorder `at 'zapit[.]StreamFacts[(]f[)];'` `at '^			scanned = f[.]scanned;$'` `at 'pickIdleForStream[(]channel_obj, held, scanned, bind, lock,$'` ||
	bad "CZapit::StreamHoldOps does not tell the choice of an idle frontend what a scan tunes"
body "$tmp/femanager" 'CFrontend * CFEManager::pickIdleForStream(' src/zapit/femanager.cpp
inorder `at 'streamViews[(]channel, fes, views, scanned[)];'` `at 'fbcTie[(]frontend, channel, scanned[)];'` ||
	bad "CFEManager::pickIdleForStream ties an FBC link without a look at what a scan tunes"
body "$tmp/femanager" 'void CFEManager::streamViews(' src/zapit/femanager.cpp
[ "`count 'findFBCRoot[(]fe, channel, scanned[)]'`" = 1 ] ||
	bad "CFEManager::streamViews finds an FBC link a root that a scan tunes"
body "$tmp/femanager" 'void CFEManager::fbcTie(' src/zapit/femanager.cpp
[ "`count 'findFBCRoot[(]fe, channel, scanned[)]'`" = 1 ] ||
	bad "CFEManager::fbcTie ties an FBC link to a root that a scan tunes"
body "$tmp/femanager" 'CFrontend * CFEManager::findFBCRoot(' src/zapit/femanager.cpp
skip=`at 'std::find[(]scanned[.]begin[(][)], scanned[.]end[(][)], root->fenumber[)] != scanned[.]end[(][)][)]$'`
inorder "$skip" `at 'root->sameTsidOnid[(]'` && [ "`sed -n "$((skip + 1))p" "$tmp/fn" | tr -d ' 	'`" = 'continue;' ] ||
	bad "CFEManager::findFBCRoot answers with a root that a scan tunes"

# 5. The stream server's thread: it reads only while the hold stands, and
#    ends the descrambling and the demux before it gives the frontend back,
#    whether or not a client of the stream is left.
strip "$SRC/src/driver/streamts.cpp" > "$tmp/streamts"
strip "$SRC/src/driver/streamts.h" > "$tmp/streamts_h"
body "$tmp/streamts" 'void CStreamInstance::run(' src/driver/streamts.cpp
loop=`at '^	while [(]'`
[ "`at '^	while [(]running && streamhold::stands[(]hold_id[)][)] [{]$'`" = "$loop" ] &&
[ "`count 'dmx->Read[(]'`" = 1 ] &&
inorder "$loop" `at 'dmx->Read[(]'` `at 'CCamManager::getInstance[(][)]->Stop[(]channel_id, CCamManager::STREAM[)];'` \
	`at '^	delete dmx;'` `at '^	if [(]running[)]$'` `at '^		GiveBack[(][)];'` ||
	bad "CStreamInstance::run does not read only while its hold stands, or gives the frontend back before the descrambling and the demux have ended"
body "$tmp/streamts" 'void CStreamInstance::GiveBack(' src/driver/streamts.cpp
inorder `at '^	streamhold::drop[(]hold_id[)];'` `at '^	while [(]running[)]'` ||
	bad "CStreamInstance::GiveBack does not drop the hold before it waits for the end of the stream"
#    From the moment zapit asks for the frontend until the manager removes
#    the stream it takes no client, which would be answered and hung up. The
#    port and the web API's answer go by one function for that.
body "$tmp/streamts" 'bool CStreamInstance::Ends(' src/driver/streamts.cpp
[ "`count '^	return hold_id != 0 && !streamhold::stands[(]hold_id[)];$'`" = 1 ] ||
	bad "CStreamInstance::Ends does not go by the hold of the stream"
grep -q '^		bool TakesClients[(][)] const [{] return !IsLend[(][)] && !Ends[(][)]; [}]$' "$tmp/streamts_h" ||
	bad "CStreamInstance::TakesClients does not leave out a lend, or a stream whose frontend zapit has asked for"
grep -q '^			return sm[.]streams[[]channel[]]->TakesClients[(][)];$' "$tmp/streamts" ||
	bad "a client joins a stream that takes none"
body "$tmp/streamts" 'bool CStreamManager::Carries(' src/driver/streamts.cpp
[ "`count 'takes_clients = it != streams[.]end[(][)] && it->second->TakesClients[(][)];$'`" = 1 ] &&
[ "`count '^	return it != streams[.]end[(][)];$'`" = 1 ] ||
	bad "CStreamManager::Carries names a stream as open to clients that takes none"

# 6. A lend's thread: it looks before it touches the filter in a round, and
#    drops the hold behind its demux and the readings of the signal.
strip "$SRC/src/driver/satip/satipstream.cpp" > "$tmp/lend"
body "$tmp/lend" 'void CSatipStream::run(' src/driver/satip/satipstream.cpp
inorder `at 'while [(]running[)]'` `at 'if [(]alive && !streamhold::stands[(]hold_id[)][)]'` `at 'alive = false;'` `at 'alive = Sourced[(][)];'` ||
	bad "CSatipStream::run does not look at every round, first of all, whether zapit leaves it the frontend"
inorder `at '^		if [(]!alive[)] [{]$'` `at '^			delete dmx;'` `at '^			gauge[.]reset[(][)];'` `at '^			streamhold::drop[(]hold_id[)];'` \
	`at 'dmx->Read[(]'` && [ "`count 'streamhold::drop[(]'`" = 1 ] ||
	bad "CSatipStream::run gives the frontend back while its demux or the readings of the signal are still open on it"

exit $fail
