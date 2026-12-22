#!/bin/sh
# A tune on the tuner of another box that gets no lock has waited for an
# answer that was no: the three places that try a failed tune again, the zap,
# the recording's and the stream's, ask fenetwork::retryTune whether they
# may, each time they would. The one function all three tune through has the
# box asked whether it is there before it waits for anything, on a transponder
# it need not tune as well: the answer is in before the wait ends, and the
# next search leaves out the tuners of a box that is gone.
#
# zapit cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-network-tune.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
[ -r "$SRC/src/zapit/zapit.cpp" ] || { echo "check-network-tune.sh: cannot read $SRC/src/zapit/zapit.cpp" >&2; exit 1; }
[ -r "$HERE/strip-comments.awk" ] || { echo "check-network-tune.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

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

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/zapit/zapit.cpp" > "$tmp/zapit"

# 1. Every retry is allowed by the rule: as many questions as places that
#    count one down, with the frontend's own state.
body 'bool CZapit::ZapIt(' < "$tmp/zapit" > "$tmp/zap"
body 'bool CZapit::ZapForRecord(' < "$tmp/zapit" > "$tmp/record"
awk '/^[ \t]*bool tune\(void \*/ { f = 1 } f { print } f && /^\t\t}/ { exit }' "$tmp/zapit" > "$tmp/stream"
for w in 'zap 2 live_fe' 'record 2 frontend' 'stream 1 fe'; do
	set -- $w
	n=`count "$tmp/$1" 'retry--;'`
	a=`count "$tmp/$1" "retryTune\\($3->isNetwork\\(\\), $3->tuned, retry\\)"`
	[ "$n" = "$2" ] && [ "$a" = "$2" ] ||
		bad "zapit.cpp, the $1's tune: $n retries, $a of $2 asked fenetwork::retryTune for $3"
done
[ "`count "$tmp/zapit" 'retry--;'`" = 5 ] || bad "zapit.cpp tries a tune again at a place this does not know"
if grep -n -E 'retry[ \t]*(<|>)' "$tmp/zapit" >&2; then
	bad "zapit.cpp counts retries itself instead of asking fenetwork::retryTune"
fi

# 2. Every tune asks for the box first, in the function all of them use.
body 'bool CZapit::TuneChannel(' < "$tmp/zapit" > "$tmp/tune"
awk '/^\tfrontend->askReachable\(\);/ { a = NR } /setInput\(|driveToSatellitePosition\(|tuneChannel\(/ { t = NR; if (!a) bad = 1 }
     END { exit !(a && t && !bad) }' "$tmp/tune" ||
	bad "CZapit::TuneChannel does not have the box of a network tuner asked before it tunes"

exit $fail
