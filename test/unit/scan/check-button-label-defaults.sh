#!/bin/sh
# button_label_cc describes a button of a footer or a button bar, and callers
# fill only what they need: the Lua and Python bindings set the icon and the
# text of a script's footer buttons, and the footer copies btn_result and
# btn_alias of each into its button. So every member that does not construct
# itself - a pointer, a number, an enum, a colour, a flag - gets a default:
# where it is declared (= value, or {value}), or in the initializer list of
# the constructor without arguments (name(value), or name{value}). One that
# is left out holds whatever the memory held; an assignment in the body of
# the constructor does not count. Only a member of a std:: or sigc:: type
# that is no pointer or reference counts as constructing itself, and a static
# member needs no default.
# A member is read from a declaration of one name on a line of its own in
# the body of the struct, found by counting braces. The constructor takes its
# colours from the frame buffer, which the test binary does not have, so it
# is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-button-label-defaults.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/gui/components/cc_types.h
for f in "$SRC/$F" "$HERE/strip-comments.awk"; do
	[ -r "$f" ] || { echo "check-button-label-defaults.sh: cannot read $f" >&2; exit 1; }
done

# Below these the scan is not reading the struct any more. When this was
# written it declared 15 members, 8 of them without a constructor.
FLOOR_MEMBERS=10
FLOOR_PLAIN=6

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" > "$tmp/types"

awk -v file="$F" -v count="$tmp/count" '
	!seen && !/;/ && /^[[:blank:]]*(typedef[[:blank:]]+)?struct[[:blank:]]+button_label_cc([^A-Za-z0-9_]|$)/ {
		seen = 1
		inside = 1
	}
	!inside { next }
	{
		# d: the depth before this line, 1 is the body of the struct
		d = depth
		t = $0
		depth += gsub(/\{/, "", t) - gsub(/\}/, "", t)
		if (depth > 0)
			opened = 1
		else if (opened) {
			inside = 0
			next
		}
	}
	# the constructor without arguments, from its name on: its initializer
	# list runs up to the brace that opens its body, one that follows no name
	# and stands in no parentheses, or to the semicolon of "= default;"
	d == 1 && /(^|[^A-Za-z0-9_~])button_label_cc[[:blank:]]*\([[:blank:]]*\)/ {
		init = 1
	}
	init {
		list = list " " $0
		t = $0
		do {
			k = gsub(/\([^()]*\)/, "@", t)
		} while (k > 0)
		if (t ~ /(^|[^A-Za-z0-9_[:blank:]])[[:blank:]]*\{/ || t ~ /;/)
			init = 0
		next
	}
	# a member: a declaration on a line of its own in the body of the struct
	d == 1 && depth == 1 && /;[[:blank:]]*$/ && !/\(/ {
		t = $0
		sub(/[[:blank:]]*;[[:blank:]]*$/, "", t)
		given = (t ~ /(=[^=]|\{[^}]*\}$)/)
		sub(/[[:blank:]]*(=.*|\{[^}]*\})$/, "", t)
		do {
			k = sub(/[[:blank:]]*\[[^]]*\][[:blank:]]*$/, "", t)
		} while (k > 0)
		sub(/[[:blank:]]+$/, "", t)
		if (!match(t, /[A-Za-z_][A-Za-z0-9_]*$/))
			next
		name = substr(t, RSTART, RLENGTH)
		type = substr(t, 1, RSTART - 1)
		members++
		if (type ~ /(^|[^A-Za-z0-9_])static[[:blank:]]/)
			next
		# template arguments say nothing about the member itself
		do {
			k = gsub(/<[^<>]*>/, "", type)
		} while (k > 0)
		if (type ~ /(^|[^A-Za-z0-9_:])(std|sigc)::/ && type !~ /[*&]/)
			next
		plain++
		order[plain] = name
		line[name] = NR
		if (given)
			set[name] = 1
	}
	END {
		for (i = 1; i <= plain; i++) {
			name = order[i]
			if (set[name] || list ~ "(^|[^A-Za-z0-9_])" name "[[:blank:]]*[({]")
				continue
			printf "%s:%d: %s gets no default\n", file, line[name], name
		}
		print (members + 0) " " (plain + 0) > count
	}
' "$tmp/types" > "$tmp/found"

read -r members plain < "$tmp/count"
if [ "$members" -lt "$FLOOR_MEMBERS" ] || [ "$plain" -lt "$FLOOR_PLAIN" ]; then
	echo "check-button-label-defaults.sh: $members members, $plain of them without a constructor, in button_label_cc is below the floor of $FLOOR_MEMBERS and $FLOOR_PLAIN, the scan has stopped matching" >&2
	exit 1
fi
if [ -s "$tmp/found" ]; then
	echo "a member of button_label_cc holds whatever the memory held:" >&2
	sed 's/^/  /' "$tmp/found" >&2
	exit 1
fi
echo "check-button-label-defaults.sh: every member of button_label_cc gets a default"
