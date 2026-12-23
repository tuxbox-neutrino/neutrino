#!/bin/sh
# What the screens say about the parental lock: hints, key labels, the lock
# icon and the two questions asked before a change.
#
# 1. The parental setup gives each of its four choices a hint: a setHint in
#    showParentalSetup names the hint of the prompt, of the lock age, of the
#    bouquet default and of the zap time. The window that asks the PIN ahead
#    of the menu is given a hint, and CPINProtection::check assigns none to
#    the member it shows first.
# 2. Each text this needs is a key of deutsch.locale and of english.locale,
#    among them the title of the windows that ask the box's PIN
#    (parentallock.head), the sentence of the one ahead of the parental menu
#    of the movie browser (parentallock.moviebrowser_pin_hint), the name of
#    the personalization PIN (personalize.pincode) and the hint where the
#    box's PIN is set (menu.hint_parentallock_changepin).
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
#    setting, compares it with != PARENTALLOCK_PROMPT_NEVER and names no
#    PARENTALLOCK_PROMPT_CHANGETOLOCKED, so it asks in every mode but never;
#    it names a paint and calls askParentalPin on a line above the first of
#    them, and the service menu builds no locked forwarder for it.
#    That call names the sentence for the PIN window
#    (LOCALE_PARENTALLOCK_BEDIT_PIN_HINT), the definition of askParentalPin
#    starts with a locale name as its parameter, and its call of CPINInput
#    names that parameter.
# 7. The edit mode of the channel list asks the same way: doChannelMenu
#    names the prompt setting, compares it with == PARENTALLOCK_PROMPT_NEVER
#    (only then the edit mode opens unasked) and names no
#    PARENTALLOCK_PROMPT_CHANGETOLOCKED; it calls askParentalPin on a line
#    above its first editMode(true), that call names the sentence
#    (LOCALE_PARENTALLOCK_LISTEDIT_PIN_HINT), and doChannelMenu names no
#    last_unlocked_time.
# 8. The PIN windows name their PIN. Those that ask the box's parental PIN
#    are titled LOCALE_PARENTALLOCK_HEAD: the classes CParentalSetup and
#    CZapProtection assign it to title or hand it to setTitle, and
#    askParentalPin hands it to CPINInput as its first argument. mb_menu.cpp
#    names setTitle(LOCALE_PARENTALLOCK_HEAD) and
#    CPINProtection::setHint(LOCALE_PARENTALLOCK_MOVIEBROWSER_PIN_HINT) for
#    the window ahead of the parental menu of the movie browser, and
#    personalize.cpp names setTitle(LOCALE_PERSONALIZE_PINCODE) at least
#    twice, for the window ahead of the menu and for its locked entries.
# 9. The menu that resets the settings, loads and restores them asks the way
#    the bouquet editor does, as each of the three can take the lock off:
#    CSettingsManager::exec names the prompt setting, compares it with
#    != PARENTALLOCK_PROMPT_NEVER and names no
#    PARENTALLOCK_PROMPT_CHANGETOLOCKED; it calls askParentalPin on a line
#    above its first showMenu(), and that call names the sentence
#    (LOCALE_PARENTALLOCK_SETTINGS_PIN_HINT). The setup wizard is asked as
#    well, since it opens on a box set up long ago too, one whose language file
#    is gone: that comparison is the whole condition.
#
# Read as text after comments and the lines under an #if 0 that has nothing
# else on its line (up to its #else, #elif or #endif) are taken out; code
# under any other condition of the preprocessor, #if 0 || X among them,
# counts as written. Only the names above, their order and, in 6, 7 and 9,
# the operator and constant of the comparison with the PIN prompt are looked
# for. The address in 5, the comparisons in 6, 7 and 9, the names in 8 and
# the arguments of the calls in 6, 7 and 9, each read up to the parenthesis
# that closes its call, are found across line breaks; the rest is read one
# line at a time. What follows from a
# comparison and the wording of a text are not looked for: a branch turned
# around, a label swapped for its opposite, a hint on the wrong row, a title
# given to another object than the one that asks or assigned again later, a
# macro or a helper of another file would go unseen. A comparison written
# another way is reported as a finding. That the texts fit the screen is
# left to the eye.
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
	src/gui/widget/menue.h src/gui/bedit/bouqueteditor_bouquets.cpp src/gui/bedit/bouqueteditor_channels.cpp
	src/gui/channellist.cpp src/neutrino_menue.cpp src/gui/moviebrowser/mb_menu.cpp
	src/gui/personalize.cpp src/gui/settings_manager.cpp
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
# one output line per input line, so the line numbers stay those of the file;
# a line under an #if 0 that has nothing else on its line is left empty, up
# to the #else, #elif or #endif of that #if, with the conditions nested in it
# counted. The lines handed on have each literal replaced by a digit, so the
# lines of the preprocessor are read from a second pass that keeps the
# literals: #if 'A' is not #if 0.
strip() {
	awk -v keepstrings=1 -f "$HERE/strip-comments.awk" "$SRC/$1" > "$tmp/$2.lit"
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$1" | awk -v lit="$tmp/$2.lit" '
		{ if ((getline l < lit) <= 0) l = "" }
		off && l ~ /^[ \t]*#[ \t]*if/ { depth++; print ""; next }
		off && l ~ /^[ \t]*#[ \t]*endif/ { if (--depth == 0) off = 0; print ""; next }
		off && depth == 1 && l ~ /^[ \t]*#[ \t]*(else|elif)/ { off = 0; print; next }
		off { print ""; next }
		l ~ /^[ \t]*#[ \t]*if[ \t]+0[ \t\r]*$/ { off = 1; depth = 1; print ""; next }
		{ print }' > "$tmp/$2"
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
# a body or a stripped file as one line without white space and without the
# numbers body puts in front, so a call or a comparison is found across line
# breaks
flat() {
	sed 's/^[0-9][0-9]*: //' "$tmp/$1" | tr -d ' \t\r\n' > "$tmp/$2"
}
# the arguments of each call in a flat body whose head, up to and with its
# opening parenthesis, matches the extended regular expression $2, one call
# a line, each read up to the parenthesis that closes it
args() {
	awk -v head="$2" '{
		s = $0
		while (match(s, head)) {
			s = substr(s, RSTART + RLENGTH)
			d = 1
			for (i = 1; i <= length(s); i++) {
				c = substr(s, i, 1)
				if (c == "(")
					d++
				else if (c == ")" && --d == 0)
					break
			}
			print substr(s, 1, i - 1)
		}
	}' "$tmp/$1" > "$tmp/$3"
}
# a class from its head to the first line that starts with "};", a
# declaration of the name alone not counted as its head
klass() {
	awk -v name="$1" '$0 ~ ("class[ \t]+" name "([^A-Za-z0-9_]|$)") && $0 !~ /;[ \t]*$/ { f = 1 }
		f { print } f && /^};/ { exit }' "$tmp/$2" > "$tmp/$3"
	[ -s "$tmp/$3" ] && return 0
	finding "$4: no class $1"
	return 1
}

strip src/gui/parentallock_setup.cpp setup
strip src/gui/parentallock_setup.h setup_h
strip src/gui/widget/menue.cpp menue
strip src/gui/widget/menue.h menue_h
strip src/gui/bedit/bouqueteditor_bouquets.cpp bouquets
strip src/gui/bedit/bouqueteditor_channels.cpp channels
strip src/gui/channellist.cpp list
strip src/neutrino_menue.cpp menu
strip src/gui/moviebrowser/mb_menu.cpp mb
strip src/gui/personalize.cpp pers
strip src/gui/settings_manager.cpp manager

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
	parentallock.bedit_pin_hint parentallock.listedit_pin_hint parentallock.settings_pin_hint \
	bouqueteditor.lock_bouquet bouqueteditor.unlock_bouquet bouqueteditor.lock_channel \
	bouqueteditor.unlock_channel bouqueteditor.show bouqueteditor.hide \
	parentallock.head parentallock.moviebrowser_pin_hint personalize.pincode \
	menu.hint_parentallock_changepin; do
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
	flat bexec bexec_flat
	args bexec_flat 'askParentalPin[(]' bexec_args
	grep -q -E '(^|[^A-Za-z0-9_])LOCALE_PARENTALLOCK_BEDIT_PIN_HINT([^A-Za-z0-9_]|$)' "$tmp/bexec_args" ||
		finding "$f: CBEBouquetWidget::exec names no sentence for its PIN window (LOCALE_PARENTALLOCK_BEDIT_PIN_HINT)"
	grep -q -E 'parentallock_prompt!=PARENTALLOCK_PROMPT_NEVER([^A-Za-z0-9_]|$)' "$tmp/bexec_flat" ||
		finding "$f: CBEBouquetWidget::exec does not ask in every mode but never (parentallock_prompt != PARENTALLOCK_PROMPT_NEVER)"
	names bexec 'PARENTALLOCK_PROMPT_CHANGETOLOCKED' &&
		finding "$f: CBEBouquetWidget::exec asks only for locked channels and bouquets"
fi
f=src/gui/widget/menue.cpp
if body 'int askParentalPin(' menue askpin "$f"; then
	# the name of the sentence, from the head of the definition
	p=`sed -n '1s/.*neutrino_locale_t[[:blank:]]\{1,\}\([A-Za-z_][A-Za-z0-9_]*\).*/\1/p' "$tmp/askpin"`
	if [ -z "$p" ]; then
		finding "$f: askParentalPin takes no sentence for its PIN window"
	else
		flat askpin askpin_flat
		args askpin_flat 'CPINInput[A-Za-z0-9_]*[(]' askpin_args
		grep -q -E "(^|[^A-Za-z0-9_])$p([^A-Za-z0-9_]|\$)" "$tmp/askpin_args" ||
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
	flat chmenu chmenu_flat
	args chmenu_flat 'askParentalPin[(]' chmenu_args
	grep -q -E '(^|[^A-Za-z0-9_])LOCALE_PARENTALLOCK_LISTEDIT_PIN_HINT([^A-Za-z0-9_]|$)' "$tmp/chmenu_args" ||
		finding "$f: doChannelMenu names no sentence for its PIN window (LOCALE_PARENTALLOCK_LISTEDIT_PIN_HINT)"
	names chmenu 'last_unlocked_time' &&
		finding "$f: doChannelMenu reads when a channel was last unlocked, which spares the PIN of the edit mode"
	grep -q -E 'parentallock_prompt==PARENTALLOCK_PROMPT_NEVER([^A-Za-z0-9_]|$)' "$tmp/chmenu_flat" ||
		finding "$f: doChannelMenu does not open the edit mode without the PIN only when PINs are never asked (parentallock_prompt == PARENTALLOCK_PROMPT_NEVER)"
	names chmenu 'PARENTALLOCK_PROMPT_CHANGETOLOCKED' &&
		finding "$f: doChannelMenu asks only for locked channels and bouquets"
fi

# 8. the PIN windows name their PIN
# the title of the box's parental PIN, assigned or handed to setTitle
titled='(^|[^A-Za-z0-9_])(title=LOCALE_PARENTALLOCK_HEAD;|setTitle\(LOCALE_PARENTALLOCK_HEAD\))'
f=src/gui/parentallock_setup.h
if klass CParentalSetup setup_h psclass "$f"; then
	flat psclass psclass_flat
	grep -q -E "$titled" "$tmp/psclass_flat" ||
		finding "$f: the PIN window of the parental setup is not titled LOCALE_PARENTALLOCK_HEAD"
fi
f=src/gui/widget/menue.h
if klass CZapProtection menue_h zpclass "$f"; then
	flat zpclass zpclass_flat
	grep -q -E "$titled" "$tmp/zpclass_flat" ||
		finding "$f: the PIN window of CZapProtection is not titled LOCALE_PARENTALLOCK_HEAD"
fi
f=src/gui/widget/menue.cpp
if [ -s "$tmp/askpin" ]; then
	flat askpin askpin_flat
	grep -q -E 'CPINInput[A-Za-z0-9_]*\(LOCALE_PARENTALLOCK_HEAD[,)]' "$tmp/askpin_flat" ||
		finding "$f: the PIN window of askParentalPin is not titled LOCALE_PARENTALLOCK_HEAD"
fi
f=src/gui/moviebrowser/mb_menu.cpp
flat mb mb_flat
for n in 'setTitle(LOCALE_PARENTALLOCK_HEAD)' 'CPINProtection::setHint(LOCALE_PARENTALLOCK_MOVIEBROWSER_PIN_HINT)'; do
	names mb_flat "$n" || finding "$f: the PIN window ahead of the parental menu of the movie browser is not given $n"
done
f=src/gui/personalize.cpp
flat pers pers_flat
n=`grep -o -F 'setTitle(LOCALE_PERSONALIZE_PINCODE)' "$tmp/pers_flat" | wc -l`
n=`echo $n`
[ "$n" -ge 2 ] || finding "$f: names setTitle(LOCALE_PERSONALIZE_PINCODE) $n times, fewer than its two PIN windows"

# 9. the PIN ahead of the menu that resets, loads and restores the settings
f=src/gui/settings_manager.cpp
if body 'int CSettingsManager::exec(' manager mexec "$f"; then
	a=`line_of mexec 'parentallock_prompt'`
	q=`line_of mexec 'askParentalPin('`
	m=`line_of mexec 'showMenu()'`
	[ "$a" -gt 0 ] || finding "$f: CSettingsManager::exec does not read the PIN prompt"
	[ "$q" -gt 0 ] || finding "$f: CSettingsManager::exec does not call askParentalPin"
	[ "$m" -gt 0 ] || finding "$f: CSettingsManager::exec names no showMenu() the PIN could be held ahead of"
	[ "$q" -gt 0 ] && [ "$m" -gt 0 ] && [ "$m" -le "$q" ] && finding "$f: CSettingsManager::exec does not call askParentalPin on a line above its first showMenu()"
	flat mexec mexec_flat
	args mexec_flat 'askParentalPin[(]' mexec_args
	grep -q -E '(^|[^A-Za-z0-9_])LOCALE_PARENTALLOCK_SETTINGS_PIN_HINT([^A-Za-z0-9_]|$)' "$tmp/mexec_args" ||
		finding "$f: CSettingsManager::exec names no sentence for its PIN window (LOCALE_PARENTALLOCK_SETTINGS_PIN_HINT)"
	grep -q -F 'if(g_settings.parentallock_prompt!=PARENTALLOCK_PROMPT_NEVER)' "$tmp/mexec_flat" ||
		finding "$f: CSettingsManager::exec does not ask in every mode but never (parentallock_prompt != PARENTALLOCK_PROMPT_NEVER), the wizard included"
	names mexec 'PARENTALLOCK_PROMPT_CHANGETOLOCKED' &&
		finding "$f: CSettingsManager::exec asks only for locked channels and bouquets"
fi

[ $fail -eq 0 ] || { echo "$ME: FAILED" >&2; exit 1; }
exit 0
