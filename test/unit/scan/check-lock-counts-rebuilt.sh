#!/bin/sh
# Each channel counts the locked bouquets holding it, and three ways drop bouquets
# without giving those counts back: a reload of the bouquets alone, which empties
# them while the channels stay; the removal of a satellite's bouquets; and the
# bouquets a scan replaces. A count left too high keeps a channel locked once no
# bouquet locks it, and where every bouquet starts locked that is a channel that no
# longer asks for the PIN.
#
# So the manager the box runs on counts them again from its bouquets after each of
# those, under the channel lock, and the manager a scan builds its bouquets in never
# does: its channels are not the ones these counts belong to.
#
# Checked as text: neither file links into the test binary.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-lock-counts-rebuilt.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
BOUQUETS="$SRC/src/zapit/bouquets.cpp"
LIST="$SRC/src/gui/bouquetlist.cpp"
SCAN="$SRC/src/zapit/scan.cpp"
FASTSCAN="$SRC/src/zapit/fastscan.cpp"
for f in "$BOUQUETS" "$LIST" "$SCAN" "$FASTSCAN" "$HERE/strip-comments.awk" "$HERE/blank-if0.awk"; do
	[ -r "$f" ] || { echo "check-lock-counts-rebuilt.sh: cannot read $f" >&2; exit 1; }
done

prepare() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1" | awk -f "$HERE/blank-if0.awk"
}

# The body of a function defined in a file, braces counted, one line without blanks.
body() {
	prepare "$1" | awk -v want="$2" '
		!found && index($0, want "(") > 0 && $0 !~ /;[ \t]*$/ { found = 1 }
		found {
			print
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") { depth++; seen = 1 }
				else if (c == "}") { depth--; if (seen && depth == 0) exit }
			}
		}
	' | tr -d '[:space:]'
}

bad=0
recount=`body "$BOUQUETS" "void CBouquetManager::recountLocks"`
case "$recount" in
	*"CServiceManager::ChannelGuardguard;"*"ResetLockCountsLocked();"*"bLockCount=0;"*"bLockCount++;"*) ;;
	*)
		echo "check-lock-counts-rebuilt.sh: recountLocks does not count again from nought" >&2
		echo "  under the channel lock" >&2
		bad=1
		;;
esac

load=`body "$BOUQUETS" "void CBouquetManager::loadBouquets"`
case "$load" in
	*"renumServices();"*"if(this==g_bouquetManager)recountLocks();"*) ;;
	*)
		echo "check-lock-counts-rebuilt.sh: loadBouquets does not count the locks again" >&2
		echo "  for the manager the box runs on" >&2
		bad=1
		;;
esac

# After the whole of the if and its else, so both ways of dropping are counted again.
save=`body "$BOUQUETS" "void CBouquetManager::saveBouquets"`
case "$save" in
	*"cableOnly())g_bouquetManager->clearAll(false);elseg_bouquetManager->deletePosition(satellitePosition);g_bouquetManager->recountLocks();"*) ;;
	*)
		echo "check-lock-counts-rebuilt.sh: the bouquets a scan replaces are dropped" >&2
		echo "  without counting the locks again" >&2
		bad=1
		;;
esac

list=`prepare "$LIST" | tr -d '[:space:]'`
case "$list" in
	*"g_bouquetManager->deletePosition(Bouquets[selected]->satellitePosition);g_bouquetManager->recountLocks();"*) ;;
	*)
		echo "check-lock-counts-rebuilt.sh: removing a satellite drops its bouquets" >&2
		echo "  without counting the locks again" >&2
		bad=1
		;;
esac

for f in "$SCAN" "$FASTSCAN"; do
	if prepare "$f" | grep -q 'recountLocks'; then
		echo "check-lock-counts-rebuilt.sh: `basename $f` counts locks, which only the" >&2
		echo "  places checked above do" >&2
		bad=1
	fi
done

exit $bad
