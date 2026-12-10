#!/bin/sh
# A screen offers a choice under a name a hardware library declares, and the
# table that declares the setting states the choice again. Where the hardware
# libraries number such a name differently, a table that writes the number holds
# for some boxes only, because each box stores the number its own library gives
# the name: VIDEO_HDMI_CEC_MODE_TUNER is 3 to libarmbox and libmipsbox and 1 to
# the others. extract-choices.sh resolves the names in the screens' tables
# through the coolstream headers alone, and test_settingschoices.cpp compares
# the settings tables with what it wrote to settings-choices.txt, so that
# comparison cannot see this. Nor does it meet the other numbers: the unit
# tests build only natively, and the boxes with libarmbox or libmipsbox are
# built on another machine.
#
# So a name the hardware libraries number differently, offered by a screen for a
# setting a table declares, has to appear by name in the file that declares the
# setting, where the compiler gives it the number of the box it builds for. A
# name one library numbers two ways under preprocessor arms of its own does not
# count as differing: the table follows those arms with arms of its own.
set -e
LC_ALL=C
export LC_ALL

TOP="$1"
INC="$2"
[ -n "$TOP" ] && [ -n "$INC" ] && [ -d "$INC" ] || {
	echo "usage: check-hal-numbering.sh <top source directory> <libstb-hal include directory>" >&2
	exit 2
}

# Below these the scans are not reading the sources any more. When this was
# written the libstb-hal tree held six hardware libraries, the smallest with 79
# enumerators; the screens held 768 entries in tables of choices, 202 call
# sites and 227 entries of a table a call site names.
FLOOR_LIBS=3
FLOOR_ENUMS=50
FLOOR_ENTRIES=600
FLOOR_SITES=190
FLOOR_JOINED=200

HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
MARK='@@file@@'

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT

# The enumerators of each library, one line each: library, name and value.
# libmipsbox links most of its headers from libarmbox, and reads them as its own.
libs=0
: > "$tmp/enums"
for lib in libarmbox libmipsbox libgeneric-pc libraspi libcoolstream/hd1 libcoolstream/hd2; do
	dir="$INC/../$lib"
	[ -d "$dir" ] || continue
	find "$dir" -name '*.h' | LC_ALL=C sort > "$tmp/files"
	[ -s "$tmp/files" ] || continue
	xargs awk -v keepstrings=0 -v mark="$MARK" -f "$STRIP" < "$tmp/files" \
		| awk -v mark="$MARK" -f "$HERE/enums.awk" | LC_ALL=C sort -u > "$tmp/lib"
	n=`wc -l < "$tmp/lib"`
	if [ "$n" -lt "$FLOOR_ENUMS" ]; then
		echo "check-hal-numbering.sh: $n enumerators in $lib is below the floor of $FLOOR_ENUMS, the scan has stopped matching" >&2
		exit 1
	fi
	sed "s|^|$lib	|" "$tmp/lib" >> "$tmp/enums"
	libs=`expr $libs + 1`
done
if [ "$libs" -lt "$FLOOR_LIBS" ]; then
	echo "check-hal-numbering.sh: $libs hardware libraries beside $INC is below the floor of $FLOOR_LIBS" >&2
	exit 1
fi

# The names whose values differ between two libraries, each library's values of
# a name taken together, with what each library gives them.
awk -F'	' '
	{
		k = $2 SUBSEP $1
		vals[k] = (k in vals) ? vals[k] "," $3 : $3
		if (!(k in seen)) { seen[k] = 1; libsof[$2] = libsof[$2] " " $1 }
	}
	END {
		for (name in libsof) {
			n = split(libsof[name], l, " ")
			text = ""; differ = 0
			for (i = 1; i <= n; i++) {
				v = vals[name SUBSEP l[i]]
				text = text (i > 1 ? ", " : "") l[i] " " v
				if (i == 1) first = v
				else if (v != first) differ = 1
			}
			if (differ) print name "\t" text
		}
	}' "$tmp/enums" | LC_ALL=C sort > "$tmp/differ"

# The screens' tables of choices and the call sites that bind each to a setting,
# read as extract-choices.sh reads them.
find "$TOP/src" -name '*.cpp' -o -name '*.h' | LC_ALL=C sort > "$tmp/files"
xargs awk -v keepstrings=0 -v mark="$MARK" -f "$STRIP" < "$tmp/files" > "$tmp/code"
xargs grep -l 'keyval' < "$tmp/files" > "$tmp/tablefiles" || :
xargs awk -v keepstrings=1 -v mark="$MARK" -f "$STRIP" < "$tmp/tablefiles" > "$tmp/text"
awk -v mark="$MARK" -f "$HERE/keyvals.awk" "$tmp/text" > "$tmp/entries"
awk -v mark="$MARK" -f "$HERE/choices.awk" "$tmp/code" > "$tmp/sites"

e=`wc -l < "$tmp/entries"`
s=`wc -l < "$tmp/sites"`
j=`awk -F'	' 'FILENAME == ARGV[1] { t[$3] = 1; next } ($1 in t)' "$tmp/sites" "$tmp/entries" | wc -l`
if [ "$e" -lt "$FLOOR_ENTRIES" ] || [ "$s" -lt "$FLOOR_SITES" ] || [ "$j" -lt "$FLOOR_JOINED" ]; then
	echo "check-hal-numbering.sh: $e entries, $s call sites and $j entries of a named table" >&2
	echo "  are below the floors of $FLOOR_ENTRIES, $FLOOR_SITES and $FLOOR_JOINED, the scan has stopped matching" >&2
	exit 1
fi

# Setting, name, where the screen's table stands and what the libraries give it,
# for every differing name a screen offers.
awk -F'	' '
	FILENAME == ARGV[1] { differ[$1] = $2; next }
	FILENAME == ARGV[2] {
		if ($2 in differ) {
			offered[$1] = offered[$1] " " $2
			where[$1 SUBSEP $2] = $5
		}
		next
	}
	($3 in offered) {
		n = split(offered[$3], names, " ")
		for (i = 1; i <= n; i++)
			print $1 "\t" names[i] "\t" where[$3 SUBSEP names[i]] "\t" differ[names[i]]
	}' "$tmp/differ" "$tmp/entries" "$tmp/sites" | LC_ALL=C sort -u > "$tmp/offered"

fail=0
while IFS='	' read -r field name where nums; do
	# The member the screen binds, found where a row of the tables binds it:
	# the row's own name may differ from it. settingsundeclared.cpp binds
	# members the API does not offer, so it has no row to state a name.
	files=`grep -lE "COREAPI_[A-Z_]*FIELD[A-Z_]*\([[:space:]]*${field}[[:space:]]*[,)]" "$TOP"/src/coreapi/settings/settingstable*.cpp || :`
	[ -n "$files" ] || continue
	for f in $files; do
		if awk -v keepstrings=0 -f "$STRIP" "$f" | grep -qw -- "$name"; then
			continue 2
		fi
	done
	echo "check-hal-numbering.sh: $where offers $name for $field, which the hardware" >&2
	echo "  libraries number differently ($nums): the table declaring $field has to state it by name" >&2
	fail=1
done < "$tmp/offered"
exit $fail
