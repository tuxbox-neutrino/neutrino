#!/bin/sh
# The package manager builds its menu from what opkg reports. On a box whose
# feed cannot be read and whose only package is the image itself, which is
# hidden, there is no package to show at all. The menu used to be handed its
# items inside the loop over the packages, so with no package it got none, not
# even the back item, and every colour key then read the name of an item that
# was not there: the blue key and the yellow key took Neutrino down.
#
# The menu widget cannot be linked into the test binary, so the two halves of
# the fix are held here as text:
#
#  - in updateMenu the items are handed to the menu at the depth of the function
#    body, after the loop, so the intro items are there whatever opkg reported;
#  - nothing in the file reads through what getItem answers without looking at
#    it first, because getItem answers NULL for an index it does not hold.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-opkg-menu-items.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
FILE="$SRC/src/gui/opkg/opkg_manager.cpp"
STRIP="$HERE/strip-comments.awk"
BLANK="$HERE/blank-if0.awk"
for f in "$FILE" "$STRIP" "$BLANK"; do
	[ -r "$f" ] || { echo "check-opkg-menu-items.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT

awk -v keepstrings=0 -f "$STRIP" "$FILE" | awk -f "$BLANK" > "$tmp/src"
[ -s "$tmp/src" ] || {
	echo "check-opkg-menu-items.sh: nothing left of $FILE after stripping" >&2
	exit 1
}

awk '
	/^void COPKGManager::updateMenu\(/ { inside = 1; depth = 0; started = 0 }
	inside {
		if (index($0, "menu->getItems() =") > 0) {
			found++
			if (depth != 1) {
				printf "  %d: %s\n", NR, $0
				print "    the items are handed over at depth " depth ", inside a block of the function"
				bad++
			}
		}
		n = split($0, ch, "")
		for (i = 1; i <= n; i++) {
			if (ch[i] == "{") { depth++; started = 1 }
			else if (ch[i] == "}") depth--
		}
		if (started && depth == 0)
			inside = 0
	}
	END {
		if (found == 0) {
			print "    updateMenu never hands its items to the menu"
			bad++
		}
		exit bad > 0
	}
' "$tmp/src" > "$tmp/findings" || {
	echo "check-opkg-menu-items.sh: the menu can end up without its intro items" >&2
	cat "$tmp/findings" >&2
	exit 1
}

blind=`grep -nE 'getItem[[:blank:]]*[(][^)]*[)][[:blank:]]*->' "$tmp/src" || true`
if [ -n "$blind" ]; then
	echo "check-opkg-menu-items.sh: an item from getItem is read without checking it" >&2
	printf '%s\n' "$blind" | sed 's/^/  /' >&2
	exit 1
fi

exit 0
