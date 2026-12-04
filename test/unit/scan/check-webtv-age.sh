#!/bin/sh
# A web channel's name is read for an age through the one rule the API layer keeps.
#
# Before a web channel plays, the movie player looks in its name for 18+, 16+,
# 12+, 6+ or 0+, at the start of the name or after a character that is not a
# digit. A search of its own that rejected a find right after a digit, as in
# "Radio 50+", stayed on that find and looked at it again without end, and the
# box hung as the channel started. The rule is coreapi::channels::nameAge, which
# also answers whether a channel asks for the PIN, so the player asks it and
# keeps no search of its own.
#
# Checked as text because the movie player stands in no LDADD of the unit
# tests: a case that could run it would have to bring the whole box up.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-webtv-age.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
GUI="$SRC/src/gui/movieplayer.cpp"
STRIP="$HERE/strip-comments.awk"
BLANK="$HERE/blank-if0.awk"
for f in "$GUI" "$STRIP" "$BLANK"; do
	[ -r "$f" ] || { echo "check-webtv-age.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT

awk -v keepstrings=0 -f "$STRIP" "$GUI" | awk -f "$BLANK" > "$tmp/gui"
awk -v keepstrings=1 -f "$STRIP" "$GUI" | awk -f "$BLANK" > "$tmp/gui-strings"
[ -s "$tmp/gui" ] && [ -s "$tmp/gui-strings" ] || {
	echo "check-webtv-age.sh: nothing left of $GUI after stripping" >&2
	exit 1
}

# The lines of the function, found in the copy without strings so a brace in a
# literal cannot end it early, from the line that opens it to the line that
# closes it, brace balanced so a nested block cannot end it early. The name is
# matched without the return type and with any spacing before its parenthesis.
range() {
	awk -v pat='CMoviePlayerGui::PlayBackgroundStart[ \t]*[(]' '
		found == 0 && $0 ~ pat { found = 1; first = NR }
		found == 1 {
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") { depth++; seen = 1 }
				else if (c == "}") { depth--; if (seen && depth == 0) { print first, NR; exit } }
			}
		}
	' "$tmp/gui"
}

LINES=`range`
[ -n "$LINES" ] || {
	echo "check-webtv-age.sh: no PlayBackgroundStart in $GUI" >&2
	exit 1
}
FIRST=${LINES% *}
LAST=${LINES#* }
# Flattened, so no spelling of the spacing decides the outcome.
START=`sed -n "${FIRST},${LAST}p" "$tmp/gui" | tr -d '[:space:]'`
MARKS=`sed -n "${FIRST},${LAST}p" "$tmp/gui-strings" | tr -d '[:space:]'`

# The age the PIN is asked for is the one the rule read: the variable comes from
# nameAge, is what the lock age is compared with and what the PIN dialog gets.
case "$START" in
	*"intage=coreapi::channels::nameAge(name);"*"CZapProtection(g_settings.parentallock_pincode,age)"*) ;;
	*)
		echo "check-webtv-age.sh: PlayBackgroundStart does not ask for the PIN with the age" >&2
		echo "  coreapi::channels::nameAge reads, where the rule for an age in a web" >&2
		echo "  channel's name is kept once." >&2
		exit 1
		;;
esac
# age as a whole name, not the end of another one
printf '%s\n' "$START" | grep -q -E '(^|[^A-Za-z0-9_])age>=g_settings[.]parentallock_lockage' || {
	echo "check-webtv-age.sh: PlayBackgroundStart does not compare the lock age with the age" >&2
	echo "  coreapi::channels::nameAge reads." >&2
	exit 1
}

# No search of its own: none of the marks the rule looks for is spelled out here.
for mark in '"18+"' '"16+"' '"12+"' '"6+"' '"0+"'; do
	case "$MARKS" in
		*"$mark"*)
			echo "check-webtv-age.sh: PlayBackgroundStart names the age mark $mark itself." >&2
			echo "  A search of its own that stayed on a find it had rejected never" >&2
			echo "  ended." >&2
			exit 1
			;;
	esac
done

echo "check-webtv-age.sh: a web channel's name is read for an age through coreapi::channels::nameAge"
