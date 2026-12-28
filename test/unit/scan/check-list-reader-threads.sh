#!/bin/sh
# Threads beside the main loop that read the GUI's channel lists, and GUI work
# that belongs to the thread that reads the GUI's input.
#
# 1. AdZap's thread keeps the time, the monitor and the data file and leaves
#    the GUI alone: CAdZapMenu::Run() names none of ShowHint, ShowMsg,
#    CHintBox, zapTo, numericZap, ->channelList, getActiveChannel and
#    g_RCInput, reads the running channel through copyActiveChannel and posts
#    EVT_ADZAP through postToScreens. The branch of CNeutrinoApp::handleMsg
#    for EVT_ADZAP calls CAdZapMenu::handleMsg, which calls TakeDue, where
#    ShowHint and zapTo_ChannelID are. The thread is not detached:
#    CAdZapMenu::Stop sets stopping in the block its ScopedLock sits in,
#    posts the semaphore after that and joins the thread last, once that
#    block has closed. ExitRun calls CAdZapMenu::Stop() ahead of its
#    first SDT_ReloadChannels and its Cleanup; CNeutrinoApp::exec calls it
#    between OnBeforeRestart and the stop_daemons that follows, and
#    stopDaemonsForFlash ahead of its stop_daemons.
# 2. zapit leaves the OSD resolution to the GUI: its case CMD_SET_VIDEO_SYSTEM
#    posts EVT_SET_VIDEO_SYSTEM and its case CMD_SET_OSD_RES posts
#    EVT_SET_OSD_RES through postToScreens, neither names COsdHelpers, and in
#    CNeutrinoApp::handleMsg the branch of EVT_SET_VIDEO_SYSTEM calls
#    setVideoSystem and that of EVT_SET_OSD_RES changeOsdResolution. In
#    src/neutrino.cpp every assignment to g_RCInput and every delete of it
#    has inputPostLock() above it before the nearest brace. Both events are
#    numbered from RC_Events in neutrinoMessages.h, and in the movie player
#    the block of its first line with file_ended and CHeldMessages::toHold
#    hands every message from RC_Events up back with putMsgBack(msg, data),
#    but RC_timeout and RC_nokey.
# 3. standbyMode reloads the SDT changes only while no list view is open:
#    the block around each SDT_ReloadChannels call in it opens with an if,
#    not with its else, whose condition names list_views_open, it calls no
#    channelsInit, and the first statement of CChannelList::show, numericZap,
#    virtual_zap_mode, zapTo, zapToChannel and checkLockStatus, of
#    CBouquetList::show and of EpgPlus::exec is a CNeutrinoApp::ListViewOpen.
# 4. A list change ends numericZap and virtual_zap_mode: each has a branch on
#    EVT_SERVICESCHANGED and EVT_BOUQUETSCHANGED ahead of its handleMsg whose
#    block calls postMsg and breaks. CHintBox::exec has such a branch ahead
#    of its handleMsg whose condition names list_views_open and whose block
#    calls postMsg and names cancel_all. One that comes in under any other
#    window over a view waits for the view: in the branches of both messages
#    in CNeutrinoApp::handleMsg an if that names keepListChange stands ahead
#    of channelsInit. The branch of LOCK_RC asks list_views_open and returns
#    cancel_all ahead of the lock, whose loop would keep the change until the
#    remote is unlocked.
#    The loops of CChannelList::show, numericZap,
#    virtual_zap_mode, CBouquetList::show and EpgPlus::exec name
#    listViewsEnd ahead of their first getMsg. The EPG views that open
#    over a list close with it: the while of the loop in CEventList::exec and
#    in CEpgData::show names listViewsEnd, and behind the loop an if that
#    names it sets RETURN_EXIT_ALL. listViewsEnd names list_change and
#    rc_lock_waits. keepListChange stores the message in list_change, and
#    ~ListViewOpen posts list_change and behind it LOCK_RC, both with
#    postMsgFirst, which hands them out in this order.
# 5. The GraphLCD and LCD4Linux threads name none of ->channelList,
#    getActiveChannel, GetCurrentChannel( and FindChannel(; both call
#    copyActiveChannel and LCD4Linux calls GetEpgId, whose first statements
#    take the channel lock; a copyActiveChannel with a fourth argument, the
#    name, sits in a block that opens with an if whose condition compares
#    with != and names channel_id.
# 6. The EPG painter of a channel list: in paint_events(int), the
#    pthread_join comes after a sem_post that comes after the last unlock of
#    paint_events_mutex, with no lock in between; the thread reads
#    paint_events_index and paint_events_epgid only with the mutex held and
#    names none of chanlist, getChannelFromIndex and getActiveChannel;
#    ~CChannelList stops it, and so does stopEventPainter, which the list
#    hangs on OnBeforeSetupFonts, as SetupFonts frees the fonts the painter
#    uses.
# 7. The EPG views keep no channel while a window is open over them:
#    CEventList::exec takes the name of its channel by value, class
#    ChannelEntry in epgplus.h has no member that is a pointer to a
#    CZapitChannel, and CEpgData::show names a channel pointer from ahead of
#    its loop only there.
#
# Read as text after comments and #if 0 blocks are taken out. Only the names
# above and their order are looked for, not the sense of a condition: a
# comparison turned around, an || written as &&, a thread started through a
# helper of another file, an alias of a list pointer, a macro, or a condition
# split in a way other than the one this file reads would go unseen. That
# nothing under the new locks takes the channel lock again is left to
# check-channel-lock-reentry.sh, as far as it reads the file. Neither the
# program nor zapit can be linked into the test binary.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-list-reader-threads.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
FILES="src/gui/adzap.cpp src/neutrino.cpp src/gui/movieplayer.cpp src/gui/widget/hintbox.cpp
	src/zapit/zapit.cpp src/gui/channellist.cpp src/gui/bouquetlist.cpp src/gui/epgplus.cpp
	src/gui/eventlist.cpp src/gui/epgview.cpp
	src/driver/glcd/glcd.cpp src/driver/lcd4l.cpp src/zapit/getservices.cpp
	src/include/neutrinoMessages.h src/neutrino.h src/gui/eventlist.h src/gui/epgplus.h"
for f in $FILES; do
	[ -r "$SRC/$f" ] || { echo "check-list-reader-threads.sh: cannot read $SRC/$f" >&2; exit 1; }
done
for f in strip-comments.awk blank-if0.awk block.awk; do
	[ -r "$HERE/$f" ] || { echo "check-list-reader-threads.sh: cannot read $HERE/$f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
finding() {
	echo "$1" >&2
	fail=1
}
# one output line per input line, so the line numbers stay those of the file
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$1" | awk -f "$HERE/blank-if0.awk"
}
# the definition that starts with $1 at the start of a line, up to the first
# line that starts with a closing brace, each line behind its number
body() {
	awk -v start="$1" 'index($0, start) == 1 { f = 1 } f { print NR ": " $0 } f && /^}/ { exit }' "$2"
}
# like body(), or a stop when the definition is missing
need_body() {
	body "$1" "$tmp/$2" > "$tmp/$3"
	[ -s "$tmp/$3" ] || { echo "check-list-reader-threads.sh: no ${1%(*} in $4" >&2; exit 1; }
}
# like body(), or a finding and status 1 when the definition is missing
want_body() {
	body "$1" "$tmp/$2" > "$tmp/$3"
	[ -s "$tmp/$3" ] && return 0
	finding "$4: no ${1#* })"
	return 1
}
# the first statement of a body printed by body(): the first line behind the
# opening brace that holds more than blanks
first_statement() {
	awk 'f && $0 !~ /^[0-9]+:[ \t]*$/ { print; exit } /^[0-9]+:[ \t]*\{/ { f = 1 }' "$1"
}
# file:line of each line of a stripped file that matches the extended regex
hits() {
	grep -n -E -- "$2" "$tmp/$1" | cut -d: -f1 | sed "s|^|$3:|"
}
# the number of the first line of a body printed by body() that matches the
# extended regex, or nothing
line_of() {
	grep -E -- "$2" "$1" | head -1 | cut -d: -f1
}
# the block of a stripped file that opens at or after line $2
block() {
	awk -v from="$2" -f "$HERE/block.awk" "$tmp/$1"
}
# For each line of a stripped file that matches the regex $2: the text from
# the line that opens the innermost block around the match, back to the
# nearest line above it that holds an if, ending ahead of that brace. One
# line per match: "<line>\t<text>", or "<line>\t" when no if opens the
# block: an else ahead of the brace, or a semicolon or a brace between the
# if and the brace. The regex goes to awk as a string: [(] for a parenthesis.
enclosing_if() {
	awk -v re="$2" '
		{ line[NR] = $0 }
		$0 ~ re {
			d = 0; at = 0
			for (i = NR; i >= 1 && !at; i--) {
				s = line[i]
				# on the line of the match, only the text ahead of it counts
				if (i == NR) { match(s, re); s = substr(s, 1, RSTART - 1) }
				for (k = length(s); k >= 1; k--) {
					c = substr(s, k, 1)
					if (c == "}") d++
					else if (c == "{") { if (d == 0) { at = i; col = k; break } d-- }
				}
			}
			t = ""
			if (at) {
				head = substr(line[at], 1, col - 1)
				if (head ~ /(^|[^A-Za-z0-9_])else[ \t]*$/) at = 0
			}
			if (at) {
				found = 0
				for (j = at; j >= 1 && j > at - 4; j--) {
					u = (j == at) ? head : line[j]
					t = u " " t
					if (u ~ /(^|[^A-Za-z0-9_])if[ \t]*\(/) { found = 1; break }
					if (u ~ /[;{}]/) break
				}
				if (!found) t = ""
			}
			gsub(/\t/, " ", t)
			print NR "\t" t
		}
	' "$tmp/$1"
}

for f in $FILES; do
	strip "$f" > "$tmp/`basename $f`"
done

# 1. AdZap
need_body 'void CAdZapMenu::Run()' adzap.cpp run src/gui/adzap.cpp
awk '/(^|[^A-Za-z0-9_])(ShowHint|ShowMsg|CHintBox|zapTo|numericZap|getActiveChannel|g_RCInput)|->[ \t]*channelList([^A-Za-z0-9_]|$)/ {
	n = $0; sub(/:.*/, "", n); print "src/gui/adzap.cpp:" n ": AdZap'"'"'s thread does GUI work or reads the channel list" }' "$tmp/run" > "$tmp/run-hits"
while read -r line; do finding "$line"; done < "$tmp/run-hits"
grep -q -E 'copyActiveChannel[ \t]*\(' "$tmp/run" ||
	finding "src/gui/adzap.cpp: AdZap's thread does not read the running channel through copyActiveChannel"
grep -q -E 'postToScreens[ \t]*\([ \t]*NeutrinoMessages::EVT_ADZAP[ \t]*,' "$tmp/run" ||
	finding "src/gui/adzap.cpp: AdZap's thread does not post EVT_ADZAP through postToScreens"
for at in `hits adzap.cpp 'pthread_detach[ \t]*\(' src/gui/adzap.cpp`; do
	finding "$at: AdZap's thread is detached and cannot be stopped"
done
if want_body 'int CAdZapMenu::handleMsg(' adzap.cpp take src/gui/adzap.cpp; then
	grep -q -E 'TakeDue[ \t]*\(' "$tmp/take" ||
		finding "src/gui/adzap.cpp: CAdZapMenu::handleMsg does not take the posted action"
fi
if want_body 'void CAdZapMenu::TakeDue(' adzap.cpp due src/gui/adzap.cpp; then
	for c in ShowHint zapTo_ChannelID; do
		grep -q -E "$c[ \\t]*\\(" "$tmp/due" ||
			finding "src/gui/adzap.cpp: CAdZapMenu::TakeDue does not call $c"
	done
fi
if want_body 'void CAdZapMenu::Stop(' adzap.cpp stop src/gui/adzap.cpp; then
	l=`line_of "$tmp/stop" 'ScopedLock<OpenThreads::Mutex>'`
	s=`line_of "$tmp/stop" 'stopping[ \t]*=[ \t]*true'`
	p=`line_of "$tmp/stop" 'sem_post[ \t]*\('`
	j=`line_of "$tmp/stop" 'pthread_join[ \t]*\('`
	[ -n "$l" ] && [ -n "$s" ] && [ -n "$p" ] && [ -n "$j" ] && [ "$l" -lt "$s" ] && [ "$s" -lt "$p" ] && [ "$p" -lt "$j" ] ||
		finding "src/gui/adzap.cpp: CAdZapMenu::Stop does not set stopping under the lock, wake the thread and join it, in that order"
	# depth of the block the lock sits in: stopping is set before it closes,
	# the join comes after
	awk '{ s = $0; sub(/^[0-9]+: /, "", s)
		if (!lock && s ~ /ScopedLock<OpenThreads::Mutex>/) { lock = 1; ld = d }
		if (lock && !closed && s ~ /stopping[ \t]*=[ \t]*true/) set = 1
		if (lock && !closed && s ~ /pthread_join[ \t]*\(/) held = 1
		n = length(s)
		for (k = 1; k <= n; k++) {
			c = substr(s, k, 1)
			if (c == "{") d++
			else if (c == "}") { d--; if (lock && d < ld) closed = 1 }
		} }
		END {
			if (!set) print "src/gui/adzap.cpp: CAdZapMenu::Stop does not set stopping inside the block of its lock"
			if (!(lock && closed && !held)) print "src/gui/adzap.cpp: CAdZapMenu::Stop joins the thread with its lock still held"
		}' "$tmp/stop" > "$tmp/azstop-hits"
	while read -r line; do finding "$line"; done < "$tmp/azstop-hits"
fi
need_body 'int CNeutrinoApp::handleMsg(' neutrino.cpp handlemsg src/neutrino.cpp
at=`line_of "$tmp/handlemsg" 'msg[ \t]*==[ \t]*NeutrinoMessages::EVT_ADZAP([^A-Za-z0-9_]|$)'`
if [ -z "$at" ]; then
	finding "src/neutrino.cpp: CNeutrinoApp::handleMsg does not handle EVT_ADZAP"
else
	block neutrino.cpp "$at" | grep -q -E 'CAdZapMenu::handleMsg[ \t]*\(' ||
		finding "src/neutrino.cpp:$at: the branch of EVT_ADZAP does not call CAdZapMenu::handleMsg"
fi
need_body 'void CNeutrinoApp::ExitRun(' neutrino.cpp exitrun src/neutrino.cpp
a=`line_of "$tmp/exitrun" 'CAdZapMenu::Stop[ \t]*\('`
r=`line_of "$tmp/exitrun" 'SDT_ReloadChannels[ \t]*\('`
c=`line_of "$tmp/exitrun" '(^|[^A-Za-z0-9_:])Cleanup[ \t]*\('`
[ -n "$a" ] && [ -n "$c" ] && [ "$a" -lt "$c" ] && { [ -z "$r" ] || [ "$a" -lt "$r" ]; } ||
	finding "src/neutrino.cpp: ExitRun does not stop AdZap's thread ahead of the reload and the Cleanup of the lists"
need_body 'int CNeutrinoApp::exec(' neutrino.cpp appexec src/neutrino.cpp
awk '!o && /OnBeforeRestart[ \t]*\(/ { o = NR }
	o && !a && /CAdZapMenu::Stop[ \t]*\(/ { a = NR }
	o && !d && /stop_daemons[ \t]*\(/ { d = NR }
	END { exit !(o && a && d && a < d) }' "$tmp/appexec" ||
	finding "src/neutrino.cpp: the restart does not stop AdZap's thread ahead of stop_daemons"
need_body 'void CNeutrinoApp::stopDaemonsForFlash(' neutrino.cpp flash src/neutrino.cpp
a=`line_of "$tmp/flash" 'CAdZapMenu::Stop[ \t]*\('`
d=`line_of "$tmp/flash" 'stop_daemons[ \t]*\('`
[ -n "$a" ] && [ -n "$d" ] && [ "$a" -lt "$d" ] ||
	finding "src/neutrino.cpp: stopDaemonsForFlash does not stop AdZap's thread ahead of stop_daemons"

# 2. zapit's OSD commands
for p in CMD_SET_VIDEO_SYSTEM:EVT_SET_VIDEO_SYSTEM:setVideoSystem CMD_SET_OSD_RES:EVT_SET_OSD_RES:changeOsdResolution; do
	c=${p%%:*}; rest=${p#*:}; e=${rest%%:*}; fn=${rest#*:}
	at=`grep -n -E "case[ \t]+CZapitMessages::${c}[ \t]*:" "$tmp/zapit.cpp" | head -1 | cut -d: -f1`
	if [ -z "$at" ]; then
		finding "src/zapit/zapit.cpp: no case $c in the command loop"
	elif ! block zapit.cpp "$at" > "$tmp/case"; then
		finding "src/zapit/zapit.cpp:$at: the block of case $c does not close"
	else
		grep -q -F 'COsdHelpers' "$tmp/case" &&
			finding "src/zapit/zapit.cpp:$at: case $c calls COsdHelpers on zapit's thread"
		grep -q -E "postToScreens[ \\t]*\\([ \\t]*NeutrinoMessages::${e}[ \\t]*," "$tmp/case" ||
			finding "src/zapit/zapit.cpp:$at: case $c does not post $e through postToScreens"
	fi
	at=`line_of "$tmp/handlemsg" "msg[ \\t]*==[ \\t]*NeutrinoMessages::${e}([^A-Za-z0-9_]|\$)"`
	if [ -z "$at" ]; then
		finding "src/neutrino.cpp: CNeutrinoApp::handleMsg does not handle $e"
	else
		block neutrino.cpp "$at" | grep -q -E "${fn}[ \\t]*\\(" ||
			finding "src/neutrino.cpp:$at: the branch of $e does not call $fn"
	fi
done
# from each assignment and delete upwards: inputPostLock() before the nearest brace
awk '
	{ line[NR] = $0 }
	/(^|[^A-Za-z0-9_])g_RCInput[ \t]*=[^=]|delete[ \t]+g_RCInput([^A-Za-z0-9_]|$)/ {
		ok = 0
		for (i = NR; i >= 1; i--) {
			if (line[i] ~ /inputPostLock[ \t]*\(/) { ok = 1; break }
			if (line[i] ~ /[{}]/) break
		}
		if (!ok)
			print "src/neutrino.cpp:" NR ": g_RCInput is set or deleted without inputPostLock()"
	}
' "$tmp/neutrino.cpp" > "$tmp/input-hits"
while read -r line; do finding "$line"; done < "$tmp/input-hits"
for e in EVT_SET_VIDEO_SYSTEM EVT_SET_OSD_RES; do
	grep -q -E "^[[:blank:]]*$e[[:blank:]]*=[[:blank:]]*CRCInput::RC_Events[[:blank:]]*\+" "$tmp/neutrinoMessages.h" ||
		finding "src/include/neutrinoMessages.h: $e is not numbered from RC_Events, which the movie player hands back when a file ends"
done
h=`grep -n -E 'file_ended.*CHeldMessages::toHold[ \t]*\(' "$tmp/movieplayer.cpp" | head -1 | cut -d: -f1`
if [ -z "$h" ] || ! block movieplayer.cpp "$h" | tr -d '[:space:]' |
	grep -q -F 'if(msg>=CRCInput::RC_Events&&msg!=CRCInput::RC_timeout&&msg!=CRCInput::RC_nokey)g_RCInput->putMsgBack(msg,data);'; then
	finding "src/gui/movieplayer.cpp: the pass in which a file ends does not put pzapit's switches back into the queue"
fi

# 3. the SDT reload of standbyMode
need_body 'void CNeutrinoApp::standbyMode(' neutrino.cpp standby src/neutrino.cpp
from=`head -1 "$tmp/standby" | cut -d: -f1`
to=`tail -1 "$tmp/standby" | cut -d: -f1`
enclosing_if neutrino.cpp 'SDT_ReloadChannels[ \t]*[(]' |
	awk -F '\t' -v from="$from" -v to="$to" '$1 >= from && $1 <= to && $2 !~ /list_views_open/ {
		print "src/neutrino.cpp:" $1 ": standbyMode reloads the SDT changes outside a block that asks whether a list view is open" }' > "$tmp/standby-hits"
while read -r line; do finding "$line"; done < "$tmp/standby-hits"
grep -q -E 'SDT_ReloadChannels[ \t]*\(' "$tmp/standby" ||
	finding "src/neutrino.cpp: standbyMode no longer reloads the SDT changes"
for at in `grep -E 'channelsInit[ \t]*\(' "$tmp/standby" | cut -d: -f1`; do
	finding "src/neutrino.cpp:$at: standbyMode calls channelsInit"
done
for def in 'int CChannelList::show(' 'int CChannelList::numericZap(' 'void CChannelList::virtual_zap_mode(' \
	   'void CChannelList::zapTo(' 'void CChannelList::zapToChannel(' \
	   'bool CChannelList::checkLockStatus(' \
	   'int CBouquetList::show(' 'int EpgPlus::exec('; do
	case "$def" in
	*CChannelList*) f=channellist.cpp ;;
	*CBouquetList*) f=bouquetlist.cpp ;;
	*) f=epgplus.cpp ;;
	esac
	need_body "$def" $f view src/gui/$f
	first_statement "$tmp/view" | grep -q -E '^[0-9]+:[[:blank:]]*CNeutrinoApp::ListViewOpen[[:blank:]]+[A-Za-z_][A-Za-z0-9_]*[[:blank:]]*;' ||
		finding "src/gui/$f: the first statement of ${def#* }) is not a ListViewOpen"
	# rule 4, for the views with a loop of their own
	g=`line_of "$tmp/view" 'getMsg[A-Za-z_]*[ \t]*\('`
	[ -z "$g" ] && continue
	w=`line_of "$tmp/view" '(^|[^A-Za-z0-9_])while[ \t]*\('`
	at=`line_of "$tmp/view" 'listViewsEnd[ \t]*\('`
	[ -n "$w" ] && [ -n "$at" ] && [ "$w" -lt "$at" ] && [ "$at" -lt "$g" ] ||
		finding "src/gui/$f:$g: the loop of ${def#* }) goes on with its list without asking whether the views are to close"
done

# 4. a list change in the zaps and in a hint
for def in 'int CChannelList::numericZap(' 'void CChannelList::virtual_zap_mode('; do
	need_body "$def" channellist.cpp zap src/gui/channellist.cpp
	h=`line_of "$tmp/zap" 'handleMsg[ \t]*\('`
	at=`line_of "$tmp/zap" 'EVT_SERVICESCHANGED.*EVT_BOUQUETSCHANGED|EVT_BOUQUETSCHANGED.*EVT_SERVICESCHANGED'`
	if [ -z "$at" ] || [ -z "$h" ] || [ "$at" -gt "$h" ]; then
		finding "src/gui/channellist.cpp: ${def#* }) hands a list change on to handleMsg"
	else
		block channellist.cpp "$at" > "$tmp/branch"
		grep -q -E 'postMsg[ \t]*\(' "$tmp/branch" && grep -q -E '(^|[^A-Za-z0-9_])break[ \t]*;' "$tmp/branch" ||
			finding "src/gui/channellist.cpp:$at: the list change in ${def#* }) does not go back to the queue and end the loop"
	fi
done
for e in EVT_SERVICESCHANGED EVT_BOUQUETSCHANGED; do
	at=`line_of "$tmp/handlemsg" "msg[ \\t]*==[ \\t]*NeutrinoMessages::${e}([^A-Za-z0-9_]|\$)"`
	if [ -z "$at" ]; then
		finding "src/neutrino.cpp: CNeutrinoApp::handleMsg does not handle $e"
	else
		block neutrino.cpp "$at" | awk '
			/(^|[^A-Za-z0-9_])if[ \t]*\([ \t]*keepListChange[ \t]*\(/ { kept = 1 }
			/(^|[^A-Za-z0-9_])channelsInit[ \t]*\(/ { if (kept) ok = 1; exit }
			END { exit !ok }' ||
			finding "src/neutrino.cpp:$at: the branch of $e builds the lists anew without asking whether a view of them is open"
	fi
done
at=`line_of "$tmp/handlemsg" 'msg[ \t]*==[ \t]*NeutrinoMessages::LOCK_RC([^A-Za-z0-9_]|$)'`
if [ -z "$at" ]; then
	finding "src/neutrino.cpp: CNeutrinoApp::handleMsg does not handle LOCK_RC"
else
	block neutrino.cpp "$at" | awk '
		/(^|[^A-Za-z0-9_])if[ \t]*\(.*list_views_open/ { open = 1 }
		/return .*cancel_all/ && open { closed = 1 }
		/CRCLock/ { if (closed) ok = 1; exit }
		END { exit !ok }' ||
		finding "src/neutrino.cpp:$at: the remote is locked over an open view of the lists, which keeps a change of them until it is unlocked"
fi
for def in 'int CEventList::exec(' 'int CEpgData::show('; do
	case "$def" in
	*CEventList*) f=eventlist.cpp ;;
	*) f=epgview.cpp ;;
	esac
	need_body "$def" $f over src/gui/$f
	w=`line_of "$tmp/over" '(^|[^A-Za-z0-9_])while[ \t]*\(.*listViewsEnd[ \t]*\('`
	g=`line_of "$tmp/over" 'getMsg[A-Za-z_]*[ \t]*\('`
	[ -n "$w" ] && [ -n "$g" ] && [ "$w" -lt "$g" ] ||
		finding "src/gui/$f: the loop of ${def#* }) goes on over a list without asking whether the views are to close"
	awk '/handleMsg[ \t]*\(/ { h = NR }
		/(^|[^A-Za-z0-9_])if[ \t]*\(.*listViewsEnd[ \t]*\(/ { l = NR }
		/RETURN_EXIT_ALL/ && l && NR == l + 1 { r = l }
		END { exit !(h && r > h) }' "$tmp/over" ||
		finding "src/gui/$f: ${def#* }) does not tell the list below it to close when the views are to"
done
if want_body 'bool CNeutrinoApp::keepListChange(' neutrino.cpp keep src/neutrino.cpp; then
	grep -q -E 'list_change[ \t]*=[ \t]*msg[ \t]*;' "$tmp/keep" ||
		finding "src/neutrino.cpp: keepListChange does not keep the message"
fi
if want_body 'CNeutrinoApp::ListViewOpen::~ListViewOpen(' neutrino.cpp last src/neutrino.cpp; then
	grep -q -E 'postMsgFirst[ \t]*\(.*list_change' "$tmp/last" ||
		finding "src/neutrino.cpp: the last list view to close does not send the change that was kept"
	grep -q -E 'postMsgFirst[ \t]*\(.*LOCK_RC' "$tmp/last" ||
		finding "src/neutrino.cpp: the last list view to close does not lock the remote that was to be locked"
	awk '/postMsgFirst[ \t]*\(.*list_change/ { change = 1 }
		/postMsgFirst[ \t]*\(.*LOCK_RC/ && !change { early = 1 }
		END { exit early }' "$tmp/last" ||
		finding "src/neutrino.cpp: the last list view to close locks the remote ahead of the change of the lists"
fi
grep -E '(^|[^A-Za-z0-9_])listViewsEnd[ \t]*\(' "$tmp/neutrino.h" | grep 'list_change' | grep -q 'rc_lock_waits' ||
	finding "src/neutrino.h: listViewsEnd does not ask for a change of the lists and for a lock of the remote"
need_body 'int CHintBox::exec(' hintbox.cpp hint src/gui/widget/hintbox.cpp
h=`line_of "$tmp/hint" 'handleMsg[ \t]*\('`
at=`line_of "$tmp/hint" 'EVT_SERVICESCHANGED.*EVT_BOUQUETSCHANGED|EVT_BOUQUETSCHANGED.*EVT_SERVICESCHANGED'`
if [ -z "$at" ] || [ -z "$h" ] || [ "$at" -gt "$h" ]; then
	finding "src/gui/widget/hintbox.cpp: CHintBox::exec hands a list change on to handleMsg"
else
	# the condition may go on to the next line, up to the opening brace
	awk -v a="$at" 'NR >= a { print; if (index($0, "{")) exit }' "$tmp/hintbox.cpp" | grep -q 'list_views_open' ||
		finding "src/gui/widget/hintbox.cpp:$at: the hint closes on a list change without asking whether a list view is open"
	block hintbox.cpp "$at" > "$tmp/branch"
	grep -q -E 'postMsg[ \t]*\(' "$tmp/branch" && grep -q -E 'cancel_all' "$tmp/branch" ||
		finding "src/gui/widget/hintbox.cpp:$at: the hint does not put the list change back into the queue and close"
fi

# 5. the display threads
for f in glcd/glcd.cpp lcd4l.cpp; do
	b=`basename $f`
	for at in `hits $b '(->[ \t]*channelList([^A-Za-z0-9_]|$)|getActiveChannel|GetCurrentChannel[ \t]*\(|FindChannel[ \t]*\()' src/driver/$f`; do
		finding "$at: the display thread reads the channel list or a channel without the channel lock"
	done
	grep -q -E 'copyActiveChannel[ \t]*\(' "$tmp/$b" ||
		finding "src/driver/$f: the display thread does not read the running channel through copyActiveChannel"
	enclosing_if $b 'copyActiveChannel[ \t]*[(][^,()]*,[^,()]*,[^,()]*,' |
		awk -F '\t' -v f="$f" '!($2 ~ /!=/ && $2 ~ /channel_id/) {
			print "src/driver/" f ":" $1 ": the name of the running channel is read on every pass, not only for a new channel" }' > "$tmp/name-hits"
	while read -r line; do finding "$line"; done < "$tmp/name-hits"
done
grep -q -E 'GetEpgId[ \t]*\(' "$tmp/lcd4l.cpp" ||
	finding "src/driver/lcd4l.cpp: LCD4Linux does not read the EPG id through GetEpgId"
for d in 'bool CNeutrinoApp::copyActiveChannel(|src/neutrino.cpp' \
	 'bool CServiceManager::GetEpgId(|src/zapit/getservices.cpp'; do
	def=${d%%|*}; path=${d#*|}
	body "$def" "$tmp/`basename $path`" > "$tmp/acc"
	if [ ! -s "$tmp/acc" ]; then
		finding "$path: no ${def#bool })"
		continue
	fi
	first_statement "$tmp/acc" | grep -q -E '(ChannelGuard[ \t]+[A-Za-z_]|ScopedLock<OpenThreads::Mutex>[ \t]+[A-Za-z_]+[ \t]*\([ \t]*channels_mutex[ \t]*\))' ||
		finding "$path: the first statement of ${def#bool }) does not take the channel lock"
done

# 6. the EPG painter
need_body 'void CChannelList::paint_events(int' channellist.cpp stop src/gui/channellist.cpp
awk '
	{ n = $0; sub(/:.*/, "", n) }
	/pthread_mutex_lock[ \t]*\([ \t]*&[ \t]*paint_events_mutex/ { locked = n; held = 1 }
	/pthread_mutex_unlock[ \t]*\([ \t]*&[ \t]*paint_events_mutex/ { unlocked = n; held = 0; posted = 0 }
	/sem_post[ \t]*\([ \t]*&[ \t]*paint_events_sem/ { if (unlocked && !held) posted = n }
	/pthread_join[ \t]*\(/ {
		joins++
		if (held || !unlocked || !posted)
			print "src/gui/channellist.cpp:" n ": the painter is not joined after its mutex is released and it is woken"
	}
	END { if (!joins) print "src/gui/channellist.cpp: paint_events(int) does not join the painter" }
' "$tmp/stop" > "$tmp/stop-hits"
while read -r line; do finding "$line"; done < "$tmp/stop-hits"
need_body 'void CChannelList::paint_events()' channellist.cpp worker src/gui/channellist.cpp
awk '
	{ n = $0; sub(/:.*/, "", n) }
	/pthread_mutex_lock[ \t]*\([ \t]*&[ \t]*paint_events_mutex/ { held = 1 }
	/paint_events_(index|epgid)/ && !held { print "src/gui/channellist.cpp:" n ": the painter reads its request without paint_events_mutex" }
	/(^|[^A-Za-z0-9_])(chanlist|getChannelFromIndex|getActiveChannel)([^A-Za-z0-9_]|$)/ { print "src/gui/channellist.cpp:" n ": the painter reads the list itself" }
	/pthread_mutex_unlock[ \t]*\([ \t]*&[ \t]*paint_events_mutex/ { held = 0 }
' "$tmp/worker" > "$tmp/worker-hits"
while read -r line; do finding "$line"; done < "$tmp/worker-hits"
body 'CChannelList::~CChannelList()' "$tmp/channellist.cpp" > "$tmp/dtor"
grep -q -E 'paint_events[ \t]*\([ \t]*-2[ \t]*\)' "$tmp/dtor" ||
	finding "src/gui/channellist.cpp: ~CChannelList does not stop the EPG painter"
grep -q -E 'OnBeforeSetupFonts[ \t]*\.[ \t]*connect[ \t]*\([ \t]*sigc::mem_fun[ \t]*\([ \t]*this[ \t]*,[ \t]*&[ \t]*CChannelList::stopEventPainter[ \t]*\)' "$tmp/channellist.cpp" ||
	finding "src/gui/channellist.cpp: the list does not stop its EPG painter before the fonts are set up"
body 'void CChannelList::stopEventPainter(' "$tmp/channellist.cpp" > "$tmp/fontstop"
grep -q -E 'paint_events[ \t]*\([ \t]*-2[ \t]*\)' "$tmp/fontstop" ||
	finding "src/gui/channellist.cpp: no CChannelList::stopEventPainter that stops the EPG painter"

# 7. the EPG views
grep -q -E '(^|[[:blank:]])int[[:blank:]]+exec[[:blank:]]*\([[:blank:]]*const[[:blank:]]+t_channel_id[[:blank:]]+[a-z_]+,[[:blank:]]*const[[:blank:]]+std::string[[:blank:]]+[a-z_]+[[:blank:]]*,' "$tmp/eventlist.h" ||
	finding "src/gui/eventlist.h: CEventList::exec does not copy the name of its channel"
at=`grep -n -E '^[[:blank:]]*class[[:blank:]]+ChannelEntry([^A-Za-z0-9_;]|$)' "$tmp/epgplus.h" | head -1 | cut -d: -f1`
if [ -z "$at" ]; then
	finding "src/gui/epgplus.h: no class ChannelEntry"
elif block epgplus.h "$at" | grep -q -E 'CZapitChannel[[:blank:]]*\*[[:blank:]]*(const[[:blank:]]+)?[A-Za-z_][A-Za-z0-9_]*[[:blank:]]*;'; then
	finding "src/gui/epgplus.h:$at: an entry of EPG+ holds a pointer to its channel"
fi
need_body 'int CEpgData::show(' epgview.cpp view src/gui/epgview.cpp
awk '{ n = $0; sub(/:.*/, "", n); sub(/^[0-9]+: /, "") }
	/(^|[^A-Za-z0-9_])while[ \t]*\(.*listViewsEnd/ { l = 1 }
	!l { s = $0
		while (match(s, /CZapitChannel([ \t]+const)?[ \t]*\*[ \t]*(const[ \t]+)?[A-Za-z_][A-Za-z0-9_]*/)) {
			q = substr(s, RSTART, RLENGTH); s = substr(s, RSTART + RLENGTH)
			sub(/.*[* \t]/, "", q); p = p (p == "" ? "" : "|") q }
		next }
	p != "" && $0 ~ ("(^|[^A-Za-z0-9_>.])(" p ")([^A-Za-z0-9_]|$)") {
		print "src/gui/epgview.cpp:" n ": the loop of CEpgData::show uses a channel from before a window" }
' "$tmp/view" > "$tmp/view-hits"
while read -r line; do finding "$line"; done < "$tmp/view-hits"

exit $fail
