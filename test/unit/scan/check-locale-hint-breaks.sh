#!/bin/sh
# check-locale-hint-breaks.sh - a menu hint ends its sentence before a line
# break
#
# Copyright (C) 2026 Tuxbox-Project (tests)
#
# License: GPL-2.0-or-later
#
# The hint area of the menus draws a hint as one paragraph: CMenuWidget
# hands it to removeLineBreaks() (src/gui/components/cc_item_text.cpp),
# which turns every \n into a space. A \n in a menu.hint_* value therefore
# only keeps two sentences apart on screen when the text before it ends
# with punctuation.
#
# Named is every \n in a menu.hint_* value that has a space on either
# side, which the join doubles, or that follows neither . ! ? : nor , and
# is followed by a capital letter. A capital after the break starts a new
# sentence or list in English and Slovak; in German it may also be a noun
# in the middle of a sentence, which gains nothing from a break the menu
# joins anyway, so such a break is better written as a space. A lower-case
# word after the break is left alone: it may go on the same sentence.
#
# Usage: check-locale-hint-breaks.sh <top source directory> [locale file ...]
# Without files, the locale files that data/locale/Makefile.am installs
# are read: english.locale, deutsch.locale and slovak.locale.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-locale-hint-breaks.sh <top source directory> [locale file ...]" >&2
	exit 2
}
shift
[ $# -gt 0 ] || set -- "$SRC/data/locale/english.locale" "$SRC/data/locale/deutsch.locale" \
	"$SRC/data/locale/slovak.locale"
for f in "$@"; do
	[ -r "$f" ] || { echo "check-locale-hint-breaks.sh: cannot read $f" >&2; exit 1; }
done

# The capitals are matched as bytes: the C locale reads the German and
# Slovak capitals with a mark as two UTF-8 bytes each, so they are spelled
# out.
awk '
{
	sp = index($0, " ")
	if (sp == 0)
		next
	key = substr($0, 1, sp - 1)
	if (key !~ /^menu\.hint_/)
		next
	rest = substr($0, sp + 1)
	while ((i = index(rest, "\\n")) > 0) {
		before = (i > 1) ? substr(rest, i - 1, 1) : ""
		after = substr(rest, i + 2)
		if (before == " " || after ~ /^ /) {
			print FILENAME ":" FNR ": " key ": space next to \\n"
			bad = 1
		} else if (before !~ /[.!?:,]/ && after ~ /^([A-Z]|Á|Ä|Č|Ď|É|Í|Ĺ|Ľ|Ň|Ó|Ô|Ö|Ŕ|Š|Ť|Ú|Ü|Ý|Ž)/) {
			print FILENAME ":" FNR ": " key ": no sentence end before \\n"
			bad = 1
		}
		rest = after
	}
}
END { exit bad }
' "$@" || {
	printf '%s\n' '  The menu joins the lines of a hint: end the sentence before \n, or write a space instead; no space next to \n.' >&2
	exit 1
}
