#!/bin/sh
# A network tuner answers with the name satipclient gives every tuner, which
# does not tell two boxes apart. Where the screen names the tuner in use, it
# names the box that lends it, by the one text gui/frontend_label.h has for it.
#
# The infobar is painted before the channel is tuned, so the line above the
# channel number changes with the tune: only then is the tuner known. It names
# the box for the channel that plays, not for one merely looked at, nor for one
# whose zap failed. A bar can be gone or up without that line, and then there
# is nothing to change. Neither is there for a web channel: it has no tuner, and
# where it fails the program has left the mode its line was named by.
#
# The GUI cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-name.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
for f in streaminfo1 streaminfo2 dboxinfo infoviewer; do
	[ -r "$SRC/src/gui/$f.cpp" ] || { echo "check-network-name.sh: cannot read $SRC/src/gui/$f.cpp" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-network-name.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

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

# 1. The stream information and the information about the box.
for f in streaminfo1:1 streaminfo2:1 dboxinfo:2; do
	n=${f#*:}
	f=${f%:*}
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/gui/$f.cpp" > "$tmp/$f"
	[ "`count "$tmp/$f" '\+ (fe|frontend)->getName\(\)'`" = 0 ] && [ "`count "$tmp/$f" '\+ getFrontendName\((fe|frontend)\)'`" = "$n" ] ||
		bad "$f.cpp shows the name of satipclient for a network tuner"
done
# With such a name the list of the tuners can be wider than the screen. What
# is missing goes off that list, down to the width of the marker a recording
# has in the column of the file systems. That column keeps its width from one
# refresh to the next, so what was taken off it would be taken off it every
# five seconds. It is only held to the width of the list.
body 'void CDBoxInfoWidget::paint()' < "$tmp/dboxinfo" |
	awk '/(^|[^[:alnum:]_])nameWidth[[:space:]]*[-+]=/ { off = 1 }
	     /(^|[^[:alnum:]_])satWidth[[:space:]]*[-+]=/ { off = 1 }
	     /satWidth = std::max\(satWidth \+ diff, icon_w\);/ { cut = 1 }
	     cut && /nameWidth = std::min\(nameWidth, satWidth\);/ { ok = 1 }
	     END { exit !(ok && !off) }' ||
	bad "dboxinfo.cpp takes the width its screen lacks off the column of the file systems, or more than there is off the list of the tuners"

# 2. The line of the infobar.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/gui/infoviewer.cpp" > "$tmp/infoviewer"
body 'std::string CInfoViewer::receptionName() const' < "$tmp/infoviewer" > "$tmp/name"
grep -q -E 'GetCurrentChannelID\(\) == current_channel_id' "$tmp/name" ||
	bad "the infobar names the box of the picture for a channel that does not play"
grep -q -E 'getNetworkBoxName\(.*GetPictureFrontend\(\)\)' "$tmp/name" ||
	bad "the infobar names a box although its tuner has no picture, as after a zap that failed"
# A zap fails with the tune, or after it for want of a picture.
for m in EVT_TUNE_COMPLETE EVT_ZAP_FAILED EVT_ZAP_SUB_FAILED; do
	awk -v m="msg == NeutrinoMessages::$m)" '
	     index($0, m) { f = 1; next }
	     f && /return/ { ok = line && snr > line; exit }
	     f && /paintReception\(true\);/ { line = NR }
	     f && /showSNR ?\(\);/ { snr = NR }
	     END { exit !ok }' "$tmp/infoviewer" ||
		bad "the infobar does not look anew whether to name the box at $m, or paints over the frequency then"
done
body 'void CInfoViewer::paintBackground(int col_NumBox)' < "$tmp/infoviewer" | grep -q -E 'reception_bg\.clear\(\);' ||
	bad "a bar painted without the line keeps what was behind the line of the bar before"
body 'void CInfoViewer::paintReception(bool again)' < "$tmp/infoviewer" |
	awk '/again && .*!is_visible \|\| reception_bg\.size\(\) != / { held = 1 }
	     /RestoreScreen\(/ { ok = held; exit }
	     END { exit !ok }' ||
	bad "the infobar puts back what was behind its line without having it, or when it is gone"
body 'void CInfoViewer::paintReception(bool again)' < "$tmp/infoviewer" |
	awk '/again && .*IS_WEBCHAN\(current_channel_id\)/ { held = 1 }
	     /receptionName\(\)/ { ok = held; exit }
	     END { exit !ok }' ||
	bad "the infobar names a web channel anew that did not start"

exit $fail
