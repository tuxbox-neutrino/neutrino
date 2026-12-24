#!/bin/sh
# Where no tuner is free for what the viewer zaps to, or for a PiP, zapit ends
# the streams that keep one busy, as far as the setting streaming_tv_priority
# goes: by it the lends to other boxes give way, or every stream, or none.
#
# That is for the viewer's own zaps. A stream that switches the picture ends
# no other stream and closes no PiP for it, and neither do new tables of the
# channel shown, a zap in standby, where nobody watches, or one that searches
# only part of the tuners, as a recording's second try and the scan of the
# guide do. The rule stands in one place, and so does what the setting means:
# nothing ends where a hold does not lock its frontend, as a zap takes it
# anyway, nor in a build that starts its PiPs on a thread of their own.
#
# Every search runs under the frontend manager's lock, with the frontend that
# has to stay counted as busy: the open PiP's for a zap, the picture's for a
# PiP. So does the look for the streams in the way, or the frontend of an open
# PiP, which holds no lock on it, would count as free and no stream as one that
# has to end. The PiP is closed and the next search made in one hold of the
# lock. No lock is held while zapit waits for a stream to end, since that may
# need it.
#
# Only zapit's thread may ask for a hold back, so nobody else calls what gets
# there; the program zaps by a command to zapit. The setup of the quad PiP does
# start its PiPs itself, in the build in which nothing ends.
#
# While a recording runs the channel list and the web API offer only what a
# zap would find a tuner for. They ask by the same rule, so what a zap would
# end a stream for is offered as well.
#
# The order of the steps is held by the unit cases of picturetuner over a
# model. None of the code here can be linked into the test binary, so it is
# checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-picture-tuner.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in "$SRC/src/zapit/zapit.cpp" "$SRC/src/gui/channellist.cpp" "$SRC/src/neutrino.cpp" \
	 "$SRC/src/coreapi/box/tunersource_real.cpp" \
	 "$SRC/src/gui/miscsettings_menu.cpp" "$SRC/src/gui/satip_setup.cpp" \
	 "$HERE/strip-comments.awk" "$HERE/blank-if0.awk"; do
	[ -r "$f" ] || { echo "check-picture-tuner.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
bad() {
	echo "check-picture-tuner.sh: $1" >&2
	fail=1
}
strip() {
	awk -v keepstrings="${2:-0}" -f "$HERE/strip-comments.awk" "$1"
}
# A function or a class at the top level, up to the line that closes it, with
# every run of blanks made one: a statement may go over several lines.
body() {
	awk -v start="$2" 'index($0, start) == 1 && $0 !~ /;[[:blank:]]*$/ { f = 1 } f { print } f && /^};?[[:blank:]]*$/ { exit }' "$1" > "$tmp/fn"
	[ -s "$tmp/fn" ] || bad "no $2 in $3"
	tr -s ' \t\n' ' ' < "$tmp/fn" > "$tmp/flat"
}
has() {
	grep -q -F -- "$1" "$tmp/flat"
}
count() {
	awk -v re="$1" '{ while (match($0, re)) { n++; $0 = substr($0, RSTART + RLENGTH) } } END { print n + 0 }' "$2"
}
# The number of the first line of the function that matches, 0 for none.
at() {
	awk -v re="$1" '$0 ~ re { n = NR; exit } END { print n + 0 }' "$tmp/fn"
}
inorder() {
	last=0
	for n in "$@"; do
		[ "$n" -gt "$last" ] || return 1
		last=$n
	done
}

strip "$SRC/src/zapit/zapit.cpp" > "$tmp/zapit"

# 1. What the setting means, in one place, and where it means anything.
body "$tmp/zapit" 'bool CZapit::StreamsKeepTuner(' src/zapit/zapit.cpp
has '{ #if ENABLE_QUADPIP return false; #else return kHoldLocksFrontend; #endif }' ||
	bad "CZapit::StreamsKeepTuner() does not say yes where a hold locks its frontend, and no elsewhere"
body "$tmp/zapit" 'static picturetuner::Ends viewerEnds(' src/zapit/zapit.cpp
has '{ return CZapit::StreamsKeepTuner() ? picturetuner::endsBy(g_settings.streaming_tv_priority) : picturetuner::Nothing; }' ||
	bad "viewerEnds() does not go by the setting where a stream keeps a zap from its tuner, and by nothing elsewhere"
[ "`count 'endsBy[(]' "$tmp/zapit"`" = 1 ] && [ "`count 'streaming_tv_priority' "$tmp/zapit"`" = 1 ] ||
	bad "zapit.cpp reads the setting streaming_tv_priority outside of viewerEnds()"
# ... and no stream switches a picture that takes the tuner of every stream:
# the two would take the channel from each other. One rule for the stream
# server and the GUI.
body "$tmp/zapit" 'bool CZapit::PictureOutranksStreams(' src/zapit/zapit.cpp
has '{ return viewerEnds() == picturetuner::Streams; }' ||
	bad "CZapit::PictureOutranksStreams() does not say yes exactly where the picture ends every stream"
body "$tmp/zapit" 'bool CZapit::StreamsMaySwitchPicture(' src/zapit/zapit.cpp
has '{ return g_settings.streaming_switch_picture != 0 && !PictureOutranksStreams(); }' ||
	bad "CZapit::StreamsMaySwitchPicture() does not go by streaming_switch_picture, and by the picture that outranks the streams before it"

# 2. Whose zaps end streams.
body "$tmp/zapit" 'CFrontend * CZapit::TunerForZap(' src/zapit/zapit.cpp
rule=`sed -n 's/.* const bool viewer = \([^;]*\); .*/\1/p' "$tmp/flat"`
[ "`printf '%s\n' "$rule" | sed 's/ && /\n/g' | sort | tr '\n' ' '`" = "!box_standby !forupdate !standby !zap_keeps_pip among == fenetwork::AllTuners " ] ||
	bad "CZapit::TunerForZap takes this for a zap of the viewer: $rule"
has 'ends = viewer ? viewerEnds() : picturetuner::Nothing;' ||
	bad "CZapit::TunerForZap ends streams for another zap than the viewer's"
has 'may_close_pip = !zap_keeps_pip;' && has '&pip_fe[0], among, ends);' &&
has 'picturetuner::choose(ops, may_close_pip, ends != picturetuner::Nothing)' ||
	bad "CZapit::TunerForZap does not leave the open PiP its frontend first, or closes it for a stream's switch"
has 'left_out = ops.left_out;' ||
	bad "CZapit::TunerForZap does not tell which network tuner its search left out"
body "$tmp/zapit" 'CFrontend * CZapit::TunerForPip(' src/zapit/zapit.cpp
has 'keep_live ? &live_fe : NULL, fenetwork::AllTuners, ends);' && has 'ends = viewerEnds();' &&
has 'picturetuner::choose(ops, false, ends != picturetuner::Nothing)' ||
	bad "CZapit::TunerForPip does not leave the picture its frontend"
[ "`count 'picturetuner::choose[(]' "$tmp/zapit"`" = 2 ] ||
	bad "zapit.cpp chooses a tuner for the picture in another place than TunerForZap and TunerForPip"
chooses() {
	body "$tmp/zapit" "$1" src/zapit/zapit.cpp
	has "= $2;" && [ "`count 'allocateFE[(]|TunerFor[A-Z][a-z]*[(]' "$tmp/fn"`" = 1 ] ||
		bad "$1...) does not get its frontend by $2 alone"
	if awk '/TunerFor[A-Z]/ { exit } { print }' "$tmp/fn" | grep -n -E 'ScopedLock|[Ll]ock(Frontends?)?\(' > "$tmp/hits"; then
		bad "$1...) holds a lock while a stream may have to end for it:"
		sed 's/^/  /' "$tmp/hits" >&2
	fi
}
chooses 'bool CZapit::ZapIt(' 'TunerForZap(newchannel, forupdate, among, left_out)'
chooses 'bool CZapit::StartPip(' 'TunerForPip(newchannel, need_lock)'

# 3. The steps: each search and each look for the streams in the way under the
#    lock, with the frontend that stays counted once more, the PiP closed in
#    the same hold as the search after it, and no lock around the wait.
body "$tmp/zapit" 'class CZapit::PictureTunerOps' src/zapit/zapit.cpp
part() {
	awk -v start="$1" '!f && index($0, start) { f = 1 } f { print } f && /^		};?[[:blank:]]*$/ { exit }' "$tmp/ops" > "$tmp/fn"
	[ -s "$tmp/fn" ] || bad "no $1 in CZapit::PictureTunerOps"
	tr -s ' \t\n' ' ' < "$tmp/fn" > "$tmp/flat"
}
cp "$tmp/fn" "$tmp/ops"
[ "`count 'allocateFE[(]' "$tmp/ops"`" = 1 ] && [ "`count 'StopPip[(]' "$tmp/ops"`" = 1 ] && [ "`count 'streamrecall::run[(]' "$tmp/ops"`" = 1 ] ||
	bad "CZapit::PictureTunerOps searches, closes the PiP or waits in more than one place, or in none"
part 'class Guard'
inorder `at '->Lock[(][)];'` `at 'stays = keep [?] [*]keep : NULL;'` `at '->lockFrontend[(]stays[)];'` `at '~Guard[(][)]'` \
	`at '->unlockFrontend[(]stays[)];'` `at '->Unlock[(][)];'` ||
	bad "CZapit::PictureTunerOps has no guard that holds the manager's lock with the frontend that stays locked in it"
part 'CFrontend *search('
inorder `at 'const Guard guard[(]keep[)];'` `at 'return .*->allocateFE[(]channel, false, among, &left_out[)];'` ||
	bad "CZapit::PictureTunerOps does not search under the manager's lock, with the frontend that stays locked meanwhile"
part 'void *closePipAndChoose('
inorder `at '->Lock[(][)];'` `at 'zapit[.]StopPip[(][)];'` `at 'fe = search[(][)];'` `at '->Unlock[(][)];'` ||
	bad "CZapit::PictureTunerOps does not close the PiP and search again in one hold of the manager's lock"
part 'bool inTheWay('
inorder `at 'collectStreamHolds[(][)];'` `at '= streamsInTheWay[(]'` ||
	bad "CZapit::PictureTunerOps does not give the holds back that were dropped before it looks for the streams in the way"
inorder `at 'const Guard guard[(]keep[)];'` `at '= streamsInTheWay[(]channel, ends, zapit.config.noSameFE, streams[)];'` &&
has '= fesearch::withNumbers(streams, r.end);' && has 'return r.stage == 1 || r.stage == 2;' ||
	bad "CZapit::PictureTunerOps does not take the streams in the way from streamsInTheWay(), with the frontend that stays locked meanwhile"
part 'bool endStreams('
has 'streamrecall::run(ops, fes, streamrecall::kBudgetMs)' ||
	bad "CZapit::PictureTunerOps does not wait for the streams it asks"
if grep -n -E 'ScopedLock|[Ll]ock(Frontends?)?\(' "$tmp/fn" > "$tmp/hits"; then
	bad "CZapit::PictureTunerOps holds a lock while it waits for a stream to end:"
	sed 's/^/  /' "$tmp/hits" >&2
fi

# 4. Which streams are in the way is found by one function: by the setting's
#    first step only the lends count, and what is on a frontend beside them
#    keeps it. The list and the web API get their answer from it as well.
body "$tmp/zapit" 'static fesearch::StreamsToEnd streamsInTheWay(' src/zapit/zapit.cpp
has 'streamHoldFrontends(streams, ends == picturetuner::Lends);' &&
has '->streamsToEndFor(channel, streams, NULL, std::vector<CFrontend *>(), kHoldLocksFrontend, no_same_fe, false);' ||
	bad "streamsInTheWay() does not weigh the lends alone where only they give way, without a picture to keep"
body "$tmp/zapit" 'bool CZapit::StreamsGiveWay(' src/zapit/zapit.cpp
has 'ends = viewerEnds();' && has 'streamsInTheWay(channel, ends, NoSameFE(), streams).stage != 0' ||
	bad "CZapit::StreamsGiveWay does not answer by the rule of the zap"
if grep -n -E 'collectStreamHolds|streamrecall|streamhold::(offer|collect|shutdown|revoke|recall|ciServices)' "$tmp/fn" > "$tmp/hits"; then
	bad "CZapit::StreamsGiveWay, which the GUI's thread asks, touches the register of zapit's thread:"
	sed 's/^/  /' "$tmp/hits" >&2
fi
strip "$SRC/src/gui/channellist.cpp" > "$tmp/list"
body "$tmp/list" 'bool CChannelList::SameTPWhileRecording(CZapitChannel * channel)' src/gui/channellist.cpp
has 'return CFEManager::getInstance()->canTune(channel) || CZapit::getInstance()->StreamsGiveWay(channel); }' ||
	bad "CChannelList::SameTPWhileRecording refuses a channel a zap would end a stream for"

# 5. Zaps and PiPs run on zapit's thread. What calls them on another one does
#    it on the object, past the commands.
( cd "$SRC" && grep -r -l -E 'CZapit[[:space:]]*::' src --include='*.cpp' --include='*.h' ) | sort | while read -r f; do
	case "$f" in
	src/zapit/zapit.cpp|src/zapit/zapit.h) continue ;;
	esac
	strip "$SRC/$f" | awk -f "$HERE/blank-if0.awk" |
	awk -v f="$f" '/CZapit::getInstance[(][)][[:blank:]]*->[[:blank:]]*(ZapIt|ZapTo|ZapForRecord|Rezap|unlockPlayBack|leaveStandby|StartPip)[[:blank:]]*[(]/ {
		sub(/^[[:blank:]]+/, ""); print f ": " $0 }'
done > "$tmp/direct"
grep -v '^src/gui/quadpip_setup[.]cpp: CZapit::getInstance()->StartPip(' "$tmp/direct" > "$tmp/hits" || true
if [ -s "$tmp/hits" ]; then
	bad "these run a zap or a PiP on their own thread, not on zapit's:"
	sed 's/^/  /' "$tmp/hits" >&2
fi

# 6. The setting is stored, and as shipped the lends give way. Where it means
#    nothing no menu offers it, so a file of another box does not set it there
#    either. The web API asks zapit which box that is.
strip "$SRC/src/neutrino.cpp" 1 | tr -s ' \t\n' ' ' > "$tmp/flat"
has 'g_settings.streaming_tv_priority = configfile.getInt32("streaming_tv_priority", 1); if (!CZapit::StreamsKeepTuner()) g_settings.streaming_tv_priority = 1;' &&
has 'configfile.setInt32("streaming_tv_priority", g_settings.streaming_tv_priority);' ||
	bad "src/neutrino.cpp does not load streaming_tv_priority with 1 as its default, takes it where it means nothing, or does not store it"
strip "$SRC/src/coreapi/box/tunersource_real.cpp" | tr -s ' \t\n' ' ' > "$tmp/flat"
has 'bool streamsKeepTuner() const { return CZapit::StreamsKeepTuner(); }' ||
	bad "src/coreapi/box/tunersource_real.cpp does not ask zapit whether a stream keeps a zap from its tuner"

# 7. The rows in the menus: only where the setting means something, all of
#    them with the choices of one table. Where streams may switch the picture
#    is a choice only while the picture does not outrank them, from the start
#    and after a change; the row of the lent tuners goes with the server's.
strip "$SRC/src/gui/miscsettings_menu.cpp" > "$tmp/misc"
body "$tmp/misc" 'int CMiscMenue::showMiscSettingsMenuStreaming(' src/gui/miscsettings_menu.cpp
has 'switch_picture = new CMenuOptionChooser(LOCALE_STREAMING_SWITCH_PICTURE, &g_settings.streaming_switch_picture, OPTIONS_OFF0_ON1_OPTIONS, OPTIONS_OFF0_ON1_OPTION_COUNT, !CZapit::PictureOutranksStreams());' ||
	bad "the streaming menu offers whether streams switch the picture while the picture outranks them"
has 'if (CZapit::StreamsKeepTuner()) { CMenuOptionChooser *mc = new CMenuOptionChooser(LOCALE_STREAMING_TV_PRIORITY, &g_settings.streaming_tv_priority, STREAMING_TV_PRIORITY_OPTIONS, STREAMING_TV_PRIORITY_OPTION_COUNT, true, this);' ||
	bad "the streaming menu does not offer the priority of the picture exactly where a stream keeps a zap from its tuner"
body "$tmp/misc" 'bool CMiscMenue::changeNotify(' src/gui/miscsettings_menu.cpp
has 'LOCALE_STREAMING_TV_PRIORITY)) { switch_picture->setActive(!CZapit::PictureOutranksStreams()); }' ||
	bad "a change of the priority of the picture does not tell the row of the streams that switch it"
strip "$SRC/src/gui/satip_setup.cpp" > "$tmp/satip"
body "$tmp/satip" 'int CSatipSetup::exec(' src/gui/satip_setup.cpp
has 'if (CZapit::StreamsKeepTuner()) { priority_row = new CMenuOptionChooser(LOCALE_STREAMING_TV_PRIORITY, &g_settings.streaming_tv_priority, STREAMING_TV_PRIORITY_OPTIONS, STREAMING_TV_PRIORITY_OPTION_COUNT, g_settings.satip_server != 0);' &&
has 'priority_row = NULL;' ||
	bad "the page of the lent tuners does not offer the priority of the picture exactly where a stream keeps a zap from its tuner and tuners are lent"
body "$tmp/satip" 'bool CSatipSetup::changeNotify(' src/gui/satip_setup.cpp
has 'if (priority_row) priority_row->setActive(g_settings.satip_server != 0);' ||
	bad "the priority of the picture on the page of the lent tuners does not follow the server's switch"
#    The two settings are read by their rules alone, beside their rows and
#    the file: whoever read one of them itself would not know of the other.
grep -rnE 'g_settings\.streaming_(tv_priority|switch_picture)' "$SRC/src" --include='*.cpp' --include='*.h' |
	sed "s|^$SRC/||" |
	grep -v -E '^src/(zapit/zapit|gui/miscsettings_menu|gui/satip_setup)\.cpp:|^src/neutrino\.cpp:[0-9]+:[[:space:]]*(g_settings\.[a-z_]* = |configfile\.setInt32\()' > "$tmp/hits" || true
if [ -s "$tmp/hits" ]; then
	bad "the settings of the picture's tuner are read past CZapit's rules:"
	sed 's/^/  /' "$tmp/hits" >&2
fi

[ $fail -eq 0 ] && echo "check-picture-tuner.sh: streams end for the viewer's own zaps and PiPs only, by the setting, and the channel list answers alike"
exit $fail
