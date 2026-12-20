#!/bin/sh
# Who may borrow a tuner from the SAT>IP server is kept by the code between
# the server and the GUI, which cannot be linked into the test binary, so it
# is checked as text. The functions named here are short and every step in
# them counts, so each is compared as a whole, without its comments, blanks
# and line ends: a change to one of them is entered here with it. Of a long
# function that hands a note of the server on, only the branch for the note
# is compared.
#
# A decision is in force before it is written down: the server hears of
# every decision and of every removed entry before the list goes to its
# file, as that write waits for the disk.
#
# A question is written down as being prepared before anything of it shows
# and as put once it is on the screen. Whether it may show, and whether it
# is put, is told by the clock read then; what is not put is taken back.
#
# The server thread tells the main loop of a note and does nothing else
# there. It waits neither for the lock of the input nor for the console:
# the stop of the server waits for that thread, and it may run in a signal
# handler on a thread that holds that lock. The main loop takes the note
# into the list of devices and does nothing else for it.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-satip-access.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
GLUE=src/driver/satip/satipsource.cpp
INPUT=src/driver/rcinput.cpp
for f in $GLUE $INPUT src/neutrino.cpp; do
	[ -r "$SRC/$f" ] || { echo "check-satip-access.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-satip-access.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
# What starts with $2 at the start of a line of the file $1, as far as the
# first line that starts with a closing brace, without comments.
body() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$1" |
		awk -v start="$2" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }'
}
# The same without blanks and line ends, into $tmp/fn.
squeeze() {
	body "$1" "$2" | tr -d ' \t\r\n' > "$tmp/fn"
	[ -s "$tmp/fn" ] || { echo "check-satip-access.sh: no $2 in $1" >&2; exit 1; }
}
# $1 the file, $2 how the function starts, $3 all of it.
whole() {
	squeeze "$1" "$2"
	if [ "`cat "$tmp/fn"`" != "$3" ]; then
		echo "$1: $2...) is not as this check knows it; a change there is entered in the check too" >&2
		fail=1
	fi
}
# $1 the file, $2 how the function starts, $3 what has to stand in it once.
branch() {
	squeeze "$1" "$2"
	n=`awk -v want="$3" '
		{ text = text $0 }
		END {
			while ((i = index(text, want)) > 0) {
				n++
				text = substr(text, i + length(want))
			}
			print n + 0
		}' "$tmp/fn"`
	if [ "$n" != 1 ]; then
		echo "$1: $2...) has its branch for a note of the server $n times as this check knows it; once" >&2
		fail=1
	fi
}
LOCKED='SignalHoldhold;OpenThreads::ScopedLock<OpenThreads::Mutex>o_lock(owner);'

# 1. The server first, then the file, whatever the decision.
whole $GLUE 'bool accessDecide(' \
	'boolaccessDecide(conststd::string&key,Decisiond){'"$LOCKED"'if(!devices.decide(key,d))returnfalse;sendRules();storeDevices(false);returntrue;}'
whole $GLUE 'bool accessRemove(' \
	'boolaccessRemove(conststd::string&key){'"$LOCKED"'if(!devices.remove(key))returnfalse;sendRules();storeDevices(false);returntrue;}'

# 2. A question is written down while it is prepared, and the clock of then
#    tells whether it may still show. Once it is drawn, the clock of then
#    tells whether it is put, and that is written down too.
whole $GLUE 'bool accessAsking(' \
	'boolaccessAsking(conststd::string&key){'"$LOCKED"'devices.asking(key,monoS());storeDevices(false);if(devices.fresh(key,monoS()))returntrue;devices.unasked(key);returnfalse;}'
whole $GLUE 'bool accessShowing(' \
	'boolaccessShowing(conststd::string&key,boolkey_came){'"$LOCKED"'if(key_came||!devices.showing(key,monoS())){devices.unasked(key);returnfalse;}storeDevices(false);returntrue;}'

# 3. The watcher offers its message and does nothing else. The offer gives
#    up where the lock is held, gives the lock back, and writes no line,
#    nor does what puts the message into its pipe. The main loop takes the
#    note into the list and does nothing else for it.
whole $GLUE 'class SeenPost' \
	'classSeenPost:publicWatcher{public:voiddeviceSeen(){CNeutrinoApp::offerToScreens(NeutrinoMessages::EVT_SATIP_ACCESS,0);}};'
whole src/neutrino.cpp 'bool CNeutrinoApp::offerToScreens(' \
	'boolCNeutrinoApp::offerToScreens(neutrino_msg_tmsg,neutrino_msg_data_tdata){if(inputPostLock().trylock()!=0)returnfalse;constboolposted=g_RCInput&&g_RCInput->offerMsg(msg,data);inputPostLock().unlock();returnposted;}'
whole $INPUT 'bool CRCInput::offerMsg(' \
	'boolCRCInput::offerMsg(constneutrino_msg_tmsg,constneutrino_msg_data_tdata,constboolPriority){structeventbuf;buf.msg=msg;buf.data=data;constintfd=Priority?fd_pipe_high_priority[1]:fd_pipe_low_priority[1];if(write(fd,&buf,sizeof(buf))==(ssize_t)sizeof(buf))returntrue;constintrefused=errno;if(msg>=RC_WithData&&msg<RC_WithDataEnd)delete[](unsignedchar*)data;errno=refused;returnfalse;}'
branch src/neutrino.cpp 'int CNeutrinoApp::handleMsg(' \
	'elseif(msg==NeutrinoMessages::EVT_SATIP_ACCESS){satip::accessTake();returnmessages_return::handled;}'

exit $fail
