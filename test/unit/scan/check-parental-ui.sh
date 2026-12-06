#!/bin/sh
# What the screens say about the parental lock: hints, key labels, the lock
# icon and the two questions asked before a change.
#
# 1. The parental setup gives each of its four choices a hint: a setHint in
#    showParentalSetup names the hint of the prompt, of the lock age, of the
#    bouquet default and of the zap time. The window that asks the PIN ahead
#    of the menu is given a hint, and CPINProtection::check assigns none to
#    the member it shows first.
# 2. Each text this needs is a key of deutsch.locale and of english.locale.
# 3. The bouquet editor labels its lock and hide keys by the state of the
#    row: the paintFoot of the bouquet view names the texts for locking and
#    unlocking a bouquet and for hiding and showing one, that of the channel
#    view and the button bar of the channel list those for locking and
#    unlocking a channel, and each of the three names the default the lock
#    flag is read against.
# 4. The channel list puts the lock on a channel through asksPin, which names
#    the prompt, the lock in effect, the default and the age in a name; no
#    lock icon hangs on the channel's own flag alone.
# 5. The default of the bouquet locks is not handed to a chooser: the setup
#    takes its address nowhere, and changeNotify asks with ShowMsg before it
#    writes the setting.
# 6. The bouquet editor asks the PIN itself: its exec names the prompt
#    setting, names a paint and calls askParentalPin on a line above the
#    first of them, and the service menu builds no locked forwarder for it.
#    A line of that call names the sentence for the PIN window
#    (LOCALE_PARENTALLOCK_BEDIT_PIN_HINT), the definition of askParentalPin
#    starts with a locale name as its parameter, and a line of it that
#    names CPINInput names that parameter.
# 7. The edit mode of the channel list asks the same way: doChannelMenu
#    names the prompt setting and calls askParentalPin on a line above its
#    first editMode(true), a line of that call names the sentence
#    (LOCALE_PARENTALLOCK_LISTEDIT_PIN_HINT), and doChannelMenu names no
#    last_unlocked_time.
#
# Read as text after comments are taken out. Only the names above and their
# order are looked for, not the sense of a condition or the wording of a
# text: a comparison turned around, a label swapped for its opposite, a hint
# on the wrong row, a macro or a helper of another file would go unseen.
# That the texts fit the screen is left to the eye.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-parental-ui.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
ME=check-parental-ui.sh
FILES="src/gui/parentallock_setup.cpp src/gui/parentallock_setup.h src/gui/widget/menue.cpp
	src/gui/bedit/bouqueteditor_bouquets.cpp src/gui/bedit/bouqueteditor_channels.cpp
	src/gui/channellist.cpp src/neutrino_menue.cpp
	data/locale/deutsch.locale data/locale/english.locale"
for f in $FILES; do
	[ -r "$SRC/$f" ] || { echo "$ME: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "$ME: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
finding() {
	echo "$1" >&2
	fail=1
}
# one output line per input line, so the line numbers stay those of the file
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$1" > "$tmp/$2"
}
# the definition that starts with $1 at the start of a line, up to the first
# line that starts with a closing brace, each line behind its number
body() {
	awk -v start="$1" 'index($0, start) == 1 { f = 1 } f { print NR ": " $0 } f && /^}/ { exit }' "$tmp/$2" > "$tmp/$3"
	[ -s "$tmp/$3" ] && return 0
	finding "$4: no definition of ${1%(*}"
	return 1
}
# whether a body, or a stripped file, names the fixed string
names() {
	grep -q -F -- "$2" "$tmp/$1"
}
# the number of the first line of a body that names the fixed string, or 0
line_of() {
	n=`grep -n -F -- "$2" "$tmp/$1" | head -n 1 | cut -d: -f1`
	echo "${n:-0}"
}

strip src/gui/parentallock_setup.cpp setup
strip src/gui/parentallock_setup.h setup_h
strip src/gui/widget/menue.cpp menue
strip src/gui/bedit/bouqueteditor_bouquets.cpp bouquets
strip src/gui/bedit/bouqueteditor_channels.cpp channels
strip src/gui/channellist.cpp list
strip src/neutrino_menue.cpp menu

# 1. hints of the setup and of its PIN window
f=src/gui/parentallock_setup.cpp
if body 'int CParentalSetup::showParentalSetup(' setup show "$f"; then
	for h in PROMPT LOCKAGE BOUQUETMODE ZAPTIME; do
		grep -F 'setHint(' "$tmp/show" | grep -q -F "LOCALE_MENU_HINT_PARENTALLOCK_$h" ||
			finding "$f: showParentalSetup sets no hint LOCALE_MENU_HINT_PARENTALLOCK_$h"
	done
fi
cat "$tmp/setup" "$tmp/setup_h" > "$tmp/setup_all"
names setup_all 'LOCALE_PARENTALLOCK_MENU_PIN_HINT' ||
	finding "$f: the PIN window ahead of the menu is given no hint (LOCALE_PARENTALLOCK_MENU_PIN_HINT)"
f=src/gui/widget/menue.cpp
if body 'bool CPINProtection::check(' menue pincheck "$f"; then
	grep -E '(^|[^A-Za-z0-9_])hint[[:blank:]]*=[^=]' "$tmp/pincheck" | sed "s|^\([0-9]*\):.*|$f:\1: CPINProtection::check assigns to the hint it is to show|" > "$tmp/out"
	[ -s "$tmp/out" ] && { cat "$tmp/out" >&2; fail=1; }
fi

# 2. the texts
for k in menu.hint_parentallock_prompt menu.hint_parentallock_lockage menu.hint_parentallock_bouquetmode \
	menu.hint_parentallock_zaptime parentallock.menu_pin_hint parentallock.bouquetmode_confirm \
	parentallock.bedit_pin_hint parentallock.listedit_pin_hint \
	bouqueteditor.lock_bouquet bouqueteditor.unlock_bouquet bouqueteditor.lock_channel \
	bouqueteditor.unlock_channel bouqueteditor.show bouqueteditor.hide; do
	for l in deutsch english; do
		awk -v k="$k" '$1 == k && NF > 1 { f = 1 } END { exit !f }' "$SRC/data/locale/$l.locale" ||
			finding "data/locale/$l.locale: no text for $k"
	done
done

# 3. key labels by state
f=src/gui/bedit/bouqueteditor_bouquets.cpp
if body 'void CBEBouquetWidget::paintFoot(' bouquets bfoot "$f"; then
	for n in LOCALE_BOUQUETEDITOR_LOCK_BOUQUET LOCALE_BOUQUETEDITOR_UNLOCK_BOUQUET LOCALE_BOUQUETEDITOR_HIDE \
		LOCALE_BOUQUETEDITOR_SHOW parentallock_defaultlocked; do
		names bfoot "$n" || finding "$f: CBEBouquetWidget::paintFoot does not name $n"
	done
fi
f=src/gui/bedit/bouqueteditor_channels.cpp
if body 'void CBEChannelWidget::paintFoot(' channels cfoot "$f"; then
	for n in LOCALE_BOUQUETEDITOR_LOCK_CHANNEL LOCALE_BOUQUETEDITOR_UNLOCK_CHANNEL parentallock_defaultlocked; do
		names cfoot "$n" || finding "$f: CBEChannelWidget::paintFoot does not name $n"
	done
fi
f=src/gui/channellist.cpp
if body 'void CChannelList::paintButtonBar(' list bar "$f"; then
	for n in LOCALE_BOUQUETEDITOR_LOCK_CHANNEL LOCALE_BOUQUETEDITOR_UNLOCK_CHANNEL parentallock_defaultlocked; do
		names bar "$n" || finding "$f: CChannelList::paintButtonBar does not name $n"
	done
fi

# 4. the lock of the channel list
if body 'static bool asksPin(' list asks "$f"; then
	for n in parentallock_prompt 'Locked()' parentallock_defaultlocked nameAge; do
		names asks "$n" || finding "$f: asksPin does not name $n"
	done
fi
grep -n -E 'if[[:blank:]]*\([[:blank:]]*chan->bLocked[[:blank:]]*\)' "$tmp/list" | cut -d: -f1 |
	sed "s|^\(.*\)$|$f:\1: a condition on the channel's own lock flag alone|" > "$tmp/out"
[ -s "$tmp/out" ] && { cat "$tmp/out" >&2; fail=1; }
awk '/lock_icon[ \t]*=[ \t]*NEUTRINO_ICON_MARKER_LOCK/ { if (prev !~ /asksPin\(/) print NR } { if ($0 !~ /^[ \t]*$/) prev = $0 }' "$tmp/list" |
	sed "s|^\(.*\)$|$f:\1: the lock icon is not set under asksPin|" > "$tmp/out"
[ -s "$tmp/out" ] && { cat "$tmp/out" >&2; fail=1; }
grep -q -E 'lock_icon[[:blank:]]*=[[:blank:]]*NEUTRINO_ICON_MARKER_LOCK' "$tmp/list" ||
	finding "$f: no lock icon is set for a channel"

# 5. the question before the default is switched
f=src/gui/parentallock_setup.cpp
grep -n -E '(^|[^&])&[[:blank:]]*g_settings\.parentallock_defaultlocked' "$tmp/setup" | cut -d: -f1 |
	sed "s|^\(.*\)$|$f:\1: the address of the default of the bouquet locks is taken, a chooser on it writes unasked|" > "$tmp/out"
if [ -s "$tmp/out" ]; then
	cat "$tmp/out" >&2
	fail=1
elif tr '\n' ' ' < "$tmp/setup" | grep -q -E '(^|[^&])&[[:blank:]]*g_settings\.parentallock_defaultlocked'; then
	# the same over a line break
	finding "$f: the address of the default of the bouquet locks is taken, a chooser on it writes unasked"
fi
if body 'bool CParentalSetup::changeNotify(' setup notify "$f"; then
	a=`line_of notify 'ShowMsg('`
	w=`grep -n -E 'g_settings\.parentallock_defaultlocked[[:blank:]]*=[^=]' "$tmp/notify" | head -n 1 | cut -d: -f1`
	[ "$a" -gt 0 ] || finding "$f: changeNotify does not ask with ShowMsg"
	[ -n "$w" ] || finding "$f: changeNotify does not write the default"
	[ "$a" -gt 0 ] && [ -n "$w" ] && [ "$w" -le "$a" ] && finding "$f: changeNotify writes the default ahead of its question"
fi

# 6. the PIN ahead of the bouquet editor
f=src/gui/bedit/bouqueteditor_bouquets.cpp
if body 'int CBEBouquetWidget::exec(' bouquets bexec "$f"; then
	a=`line_of bexec 'parentallock_prompt'`
	q=`line_of bexec 'askParentalPin('`
	p=`line_of bexec 'paint'`
	[ "$a" -gt 0 ] || finding "$f: CBEBouquetWidget::exec does not read the PIN prompt"
	[ "$q" -gt 0 ] || finding "$f: CBEBouquetWidget::exec does not call askParentalPin"
	[ "$p" -gt 0 ] || finding "$f: CBEBouquetWidget::exec names no paint the PIN could be held ahead of"
	[ "$q" -gt 0 ] && [ "$p" -gt 0 ] && [ "$p" -le "$q" ] && finding "$f: CBEBouquetWidget::exec does not call askParentalPin on a line above its first paint"
	grep -F 'askParentalPin(' "$tmp/bexec" | grep -q -F 'LOCALE_PARENTALLOCK_BEDIT_PIN_HINT' ||
		finding "$f: CBEBouquetWidget::exec names no sentence for its PIN window (LOCALE_PARENTALLOCK_BEDIT_PIN_HINT)"
fi
f=src/gui/widget/menue.cpp
if body 'int askParentalPin(' menue askpin "$f"; then
	# the name of the sentence, from the head of the definition
	p=`sed -n '1s/.*neutrino_locale_t[[:blank:]]\{1,\}\([A-Za-z_][A-Za-z0-9_]*\).*/\1/p' "$tmp/askpin"`
	if [ -z "$p" ]; then
		finding "$f: askParentalPin takes no sentence for its PIN window"
	else
		grep -F 'CPINInput' "$tmp/askpin" | grep -q -E "(^|[^A-Za-z0-9_])$p([^A-Za-z0-9_]|\$)" ||
			finding "$f: askParentalPin does not hand its sentence to the PIN window"
	fi
fi
grep -n -F 'CLockedMenuForwarder(LOCALE_BOUQUETEDITOR_NAME' "$tmp/menu" | cut -d: -f1 |
	sed "s|^\(.*\)$|src/neutrino_menue.cpp:\1: a locked forwarder for the bouquet editor, which the personalized menu replaces|" > "$tmp/out"
[ -s "$tmp/out" ] && { cat "$tmp/out" >&2; fail=1; }

# 7. the PIN ahead of the edit mode of the channel list
f=src/gui/channellist.cpp
if body 'int CChannelList::doChannelMenu(' list chmenu "$f"; then
	a=`line_of chmenu 'parentallock_prompt'`
	q=`line_of chmenu 'askParentalPin('`
	e=`line_of chmenu 'editMode(true)'`
	[ "$a" -gt 0 ] || finding "$f: doChannelMenu does not read the PIN prompt"
	[ "$q" -gt 0 ] || finding "$f: doChannelMenu does not call askParentalPin"
	[ "$e" -gt 0 ] || finding "$f: doChannelMenu names no editMode(true) the PIN could be held ahead of"
	[ "$q" -gt 0 ] && [ "$e" -gt 0 ] && [ "$e" -le "$q" ] && finding "$f: doChannelMenu does not call askParentalPin on a line above its first editMode(true)"
	grep -F 'askParentalPin(' "$tmp/chmenu" | grep -q -F 'LOCALE_PARENTALLOCK_LISTEDIT_PIN_HINT' ||
		finding "$f: doChannelMenu names no sentence for its PIN window (LOCALE_PARENTALLOCK_LISTEDIT_PIN_HINT)"
	names chmenu 'last_unlocked_time' &&
		finding "$f: doChannelMenu reads when a channel was last unlocked, which spares the PIN of the edit mode"
fi

[ $fail -eq 0 ] || { echo "$ME: FAILED" >&2; exit 1; }
exit 0
