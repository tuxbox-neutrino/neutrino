#!/bin/sh
# Whoever asks a frontend for its signal strength or its signal to noise ratio
# takes the answer as a part of 65535. A driver that tells the ratio in
# decibels tells it in thousandths of one, and snrscale::share makes the part
# of it, by the way the channel is sent: it gets the value as the driver gave
# it, and nothing else in frontend.cpp turns decibels into anything.
#
# Both readings end at 0 at once for a closed frontend. No driver is asked
# then, and errno is that of some other call. A driver that lacks the older
# calls is no error either, nor is one that has nothing tuned. So those calls
# are made without a line of their own, and one is written for any other
# error: is_fe_read_errno_ignored has a list of its own, as the one for the
# statistics leaves more out.
#
# CFrontend cannot be linked into the test binary, so this is checked as text;
# the scale itself is covered by the cases of snrscale.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-signal-share.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/zapit/frontend.cpp
[ -r "$SRC/$F" ] || { echo "check-signal-share.sh: cannot read $SRC/$F" >&2; exit 1; }
[ -r "$HERE/strip-comments.awk" ] || { echo "check-signal-share.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
bad() {
	echo "$F: $1" >&2
	fail=1
}

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" > "$tmp/src"

for of in getSignalStrength:DTV_STAT_SIGNAL_STRENGTH:FE_READ_SIGNAL_STRENGTH:strength \
	  getSignalNoiseRatio:DTV_STAT_CNR:FE_READ_SNR:snr; do
	fn=${of%%:*}; rest=${of#*:}; stat=${rest%%:*}; rest=${rest#*:}; old=${rest%%:*}; var=${rest#*:}
	# its lines without blanks, so that only the tokens count
	awk -v head="uint16_t CFrontend::$fn(" 'index($0, head) == 1 { f = 1 } f { print } f && /^}/ { exit }' "$tmp/src" |
		sed 's/[[:space:]]//g' | grep -v '^$' > "$tmp/fn" || { echo "$F: no CFrontend::$fn" >&2; exit 1; }
	# the brace, the value, and the way out before any call
	printf '%s\n' "uint16_tCFrontend::$fn(void)const" '{' "uint16_t$var=0;" 'if(fd<0)' 'return0;' > "$tmp/want"
	head -5 "$tmp/fn" | cmp -s - "$tmp/want" || bad "CFrontend::$fn does not end at 0 before anything else where the frontend is closed"
	if sed 's/quiet_fop(//g' "$tmp/fn" | grep -q 'fop('; then
		bad "CFrontend::$fn makes a call that puts a line into the log where the driver does not know it"
	fi
	printf '%s\n' "prop[0].cmd=$stat;" > "$tmp/want"
	grep -F '.cmd=' "$tmp/fn" | cmp -s - "$tmp/want" || bad "CFrontend::$fn does not ask the statistics for $stat"
	printf '%s\n' "if(!$var&&quiet_fop(ioctl,$old,&$var)<0&&!is_fe_read_errno_ignored(errno))" \
		'ERROR(0);' > "$tmp/want"
	grep -A 1 -F "$old,&$var)<0" "$tmp/fn" | cmp -s - "$tmp/want" ||
		bad "CFrontend::$fn does not ask by $old where the statistics have nothing, with a line for an error that is more than a missing value"
done

# What the older calls answer where there is nothing to read, and no more
awk 'index($0, "static inline bool is_fe_read_errno_ignored(int err)") == 1 { f = 1 } f { print } f && /^}/ { exit }' "$tmp/src" |
	sed 's/[[:space:]]//g' | grep -v '^$' > "$tmp/known" || :
printf '%s\n' 'staticinlineboolis_fe_read_errno_ignored(interr)' '{' 'switch(err){' \
	'caseENOTTY:' 'caseEOPNOTSUPP:' 'case524:' 'caseEAGAIN:' 'returntrue;' 'default:' 'returnfalse;' '}' '}' > "$tmp/want"
cmp -s "$tmp/known" "$tmp/want" ||
	bad "is_fe_read_errno_ignored leaves out other errors of the older calls than a call the driver lacks and nothing tuned"

# $tmp/fn is the ratio by now
printf '%s\n' 'if(prop[0].u.st.stat[i].scale==FE_SCALE_DECIBEL)' '{' \
	'snr=snrscale::share(prop[0].u.st.stat[i].svalue,currentTransponder.feparams.delsys);' '}' > "$tmp/want"
grep -A 3 'FE_SCALE_DECIBEL' "$tmp/fn" | cmp -s - "$tmp/want" ||
	bad "CFrontend::getSignalNoiseRatio does not hand a ratio in decibels to snrscale::share as the driver gave it"
[ "`grep -c 'FE_SCALE_DECIBEL' "$tmp/src"`" = 1 ] || bad "decibels are read at a place this does not know"

exit $fail
