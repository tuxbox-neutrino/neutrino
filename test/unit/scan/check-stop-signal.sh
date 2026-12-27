#!/bin/sh
# What happens on SIGTERM and SIGINT, as far as the unit cases of stopsignal
# cannot see it:
#  1. the handler notes the signal and calls nothing that takes a lock,
#     allocates or waits;
#  2. nothing else in the program (src/tools are programs of their own) takes
#     one of the two signals over (a child gives them back their default
#     action ahead of exec), and main() installs the handler before it makes
#     the application;
#  3. the message loop comes to a checkpoint in every pass and waits on the
#     descriptor of the signal, and the main loop waits for a client script
#     with checkpoints and knows of it as long as it runs;
#  4. every teardown without a signal says that it begins, a flash is erased
#     and written in a stopsignal::Critical, made right after the daemons were
#     stopped and kept up to the restart of the box if all is written, and the
#     restart of the program gives the signals back before execvp();
#  5. in standby the EPG scan has zapit's live channel on loan: it says so
#     before each zap, a zap takes the channel only while the loan lasts, and
#     every other channel that becomes the live one ends it. What zapit stores
#     as the last channel, wakes to, and has as the current one after the
#     services were read again or an audio track was set, is the one from
#     before the loan, and the track stored for it stays when its own cannot
#     be read.
# The program cannot be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-stop-signal.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
N=src/neutrino.cpp
S=src/system/stopsignal.cpp
R=src/driver/rcinput.cpp
L=src/system/luaserver.cpp
P=src/system/pyserver.cpp
Z=src/zapit/zapit.cpp
E=src/driver/scanepg.cpp
F=src/system/flashtool.cpp
for f in $N $S $R $L $P $Z $E $F; do
	[ -r "$SRC/$f" ] || { echo "check-stop-signal.sh: cannot read $SRC/$f" >&2; exit 1; }
done
for a in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$a" ] || { echo "check-stop-signal.sh: cannot read $HERE/$a" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
strip() {
	awk -v keepstrings="${2:-0}" -f "$HERE/strip-comments.awk" "$SRC/$1" | awk -f "$HERE/blank-if0.awk"
}
body() {
	awk -v start="$2" 'index($0, start) == 1 && $0 !~ /;[[:blank:]]*$/ { f = 1 } f { print } f && /^}/ { exit }' "$1"
}
first() {
	grep -n -F -- "$2" "$1" | head -1 | cut -d: -f1
}
# Both texts found, the first one on an earlier line.
ahead() {
	a=`first "$1" "$2"`
	b=`first "$1" "$3"`
	[ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ]
}
bad() {
	echo "$1" >&2
	fail=1
}
strip $N > "$tmp/neutrino"
strip $S > "$tmp/module"
strip $R > "$tmp/input"

# 1. The handler: every name called in it is one of these.
body "$tmp/module" 'void onSignal(' > "$tmp/handler"
[ -s "$tmp/handler" ] || bad "$S: no handler onSignal"
sed 1d "$tmp/handler" | grep -o -E '[A-Za-z_][A-Za-z_0-9]*[[:blank:]]*[(]' | tr -d ' \t(' | sort -u |
	grep -v -x -E 'if|getpid|setAction|kill|exchange|sem_post|load|write' > "$tmp/other" || true
[ ! -s "$tmp/other" ] || bad "$S: the signal handler calls more than what a handler may: `tr '\n' ' ' < "$tmp/other"`"
body "$tmp/module" 'void setAction(' > "$tmp/action"
sed 1d "$tmp/action" | grep -o -E '[A-Za-z_][A-Za-z_0-9]*[[:blank:]]*[(]' | tr -d ' \t(' | sort -u |
	grep -v -x -E 'sigemptyset|sigaddset|sigaction' > "$tmp/other" || true
[ -s "$tmp/action" ] && [ ! -s "$tmp/other" ] ||
	bad "$S: setAction, which the signal handler calls, does more than sigaction(): `tr '\n' ' ' < "$tmp/other"`"

# 2. One handler, installed first.
( cd "$SRC" && grep -r -n -E --include='*.cpp' --include='*.c' --include='*.h' \
	'(^|[^_[:alnum:]])(signal|sigaction|sigset|bsd_signal|sigwait|signalfd)[[:blank:]]*[(][[:blank:]]*SIG(TERM|INT)[[:blank:]]*,' src lib | grep -v -E '^src/tools/|, &dfl, NULL[)]' ) > "$tmp/hits" || true
[ ! -s "$tmp/hits" ] || {
	bad "SIGTERM or SIGINT is taken from stopsignal:"
	sed 's/^/  /' "$tmp/hits" >&2
}
body "$tmp/neutrino" 'int main(' > "$tmp/main"
ahead "$tmp/main" 'stopsignal::install(' 'CNeutrinoApp::getInstance()' ||
	bad "$N: main() does not install the signal handler before it makes the application"

# 3. The waits.
body "$tmp/input" 'void CRCInput::waitMsg_us(' > "$tmp/getmsg"
awk '/^\twhile[[:blank:]]*[(]1[)][[:blank:]]*[{]/ { getline; while ($0 ~ /^[[:blank:]]*$/) getline; print; exit }' "$tmp/getmsg" |
	grep -q -E '^[[:blank:]]*stopsignal::checkpoint[(][)];' ||
	bad "$R: waitMsg_us() does not begin every pass with a checkpoint"
ahead "$tmp/getmsg" 'stopsignal::wakeFd()' 'select(' ||
	bad "$R: waitMsg_us() does not wait on the descriptor of the signal"
for f in $L $P; do
	strip $f > "$tmp/server"
	awk '/^bool C[A-Za-z]*Server::Block[(]/ { f = 1 } f { print } f && /^}/ { exit }' "$tmp/server" > "$tmp/block"
	grep -q -F 'stopsignal::waitFor(&may_run);' "$tmp/block" && ! grep -q -F 'sem_wait(' "$tmp/block" ||
		bad "$f: the main loop waits for a client script without checkpoints"
	awk '/^void [*]C[A-Za-z]*Server::[a-z]*server_thread[(]/ { f = 1 } f { print } f && /^}/ { exit }' "$tmp/server" > "$tmp/thread"
	ahead "$tmp/thread" 'stopsignal::Guest ' 'runScript(' ||
		bad "$f: a client script runs without a word that it does"
done

# 4. The teardowns without a signal.
body "$tmp/neutrino" 'void CNeutrinoApp::ExitRun(' > "$tmp/end"
ahead "$tmp/end" 'stopsignal::begin();' 'stop_daemons(' ||
	bad "$N: ExitRun does not say that a teardown begins before it takes anything down"
body "$tmp/neutrino" 'void CNeutrinoApp::stopDaemonsForFlash(' > "$tmp/end"
ahead "$tmp/end" 'stopsignal::begin();' 'stop_daemons(' ||
	bad "$N: stopDaemonsForFlash does not say that a teardown begins before it takes anything down"
strip $F > "$tmp/flash"
body "$tmp/flash" 'bool CFlashTool::program(' > "$tmp/program"
awk '/^[[:blank:]]*$/ { next }
	last ~ /^\tstopDaemons[(][)];/ { made = /^\tstd::unique_ptr<stopsignal::Critical> writing[(]new stopsignal::Critical[)];/ }
	/erase[(]/ { erased = made }
	{ last = $0 }
	END { exit !erased }' "$tmp/program" ||
	bad "$F: a signal can cut the write of a flash short, or a flash can begin after one"
awk '/^[[:blank:]]*$/ { next }
	/writing/ { used++ }
	/^\treturn true;/ { kept = last ~ /^\twriting[.]release[(][)];/ }
	{ last = $0 }
	END { exit !(kept && used == 2) }' "$tmp/program" ||
	bad "$F: a signal can end the program between a whole flash and the restart of the box, or after a failed one never"
body "$tmp/neutrino" 'int CNeutrinoApp::exec(' > "$tmp/exec"
ahead "$tmp/exec" 'stopsignal::begin();' 'stop_daemons(' ||
	bad "$N: the restart does not say that a teardown begins before it takes anything down"
awk '/execvp[[:blank:]]*[(][[:blank:]]*global_argv/ { print last; exit } /stopsignal::release[(][)]/ { last = "asked"; next } /stopsignal::/ { last = "" }' "$tmp/exec" |
	grep -q -x asked || bad "$N: the restart replaces the process image without asking for a signal that came before"

# 5. The loan of the live channel.
strip $Z > "$tmp/zapit"
strip $E > "$tmp/scan"
awk '/zapTo_epg[(]/ { print before; exit } !/^[[:blank:]]*$/ { before = last " " $0; last = $0 }' "$tmp/scan" |
	grep -q -E 'if [(]standby[)].*LendLiveChannel[(]live_channel_id[)];' ||
	bad "$E: a zap of the scan in standby does not say that it takes the live channel on loan"
body "$tmp/zapit" 'bool CZapit::ZapForEpg(' |
	awk '/ScopedLock.*live_lent_mutex/ { held = NR } /live_channel_id = / { n++; if (held == NR - 2 && last ~ /if [(]live_lent[)]/) ok++ } { last = $0 } END { exit !(n == 1 && ok == 1) }' ||
	bad "$Z: a zap of the EPG scan takes the live channel without a loan"
body "$tmp/zapit" 'void CZapit::SetCurrentChannelID(' > "$tmp/end"
grep -q 'live_lent_mutex' "$tmp/end" && grep -q 'live_channel_id = channel_id;' "$tmp/end" && grep -q 'live_lent = false;' "$tmp/end" ||
	bad "$Z: a channel set as the live one does not end the loan"
for f in 'bool CZapit::ZapIt(' 'bool CZapit::StartPip('; do
	! body "$tmp/zapit" "$f" | grep -q -E 'live_channel_id = ' ||
		bad "$Z: ${f%(} sets the live channel without ending the loan"
done
body "$tmp/zapit" 't_channel_id CZapit::HomeChannelID(' | grep -q -F 'return live_lent ? live_home : live_channel_id;' ||
	bad "$Z: HomeChannelID() is not the channel from before the loan"
strip $Z 1 | grep -F 'setInt64("lastChannel",' > "$tmp/stored" || true
[ -s "$tmp/stored" ] && ! grep -v -q -F 'HomeChannelID()' "$tmp/stored" ||
	bad "$Z: the channel stored as the last one may be one of the EPG scan"
awk '/case CZapitMessages::CMD_REINIT_CHANNELS:/ { f = 1 } f { print } f && /FindChannel[(]cid[)]/ { exit }' "$tmp/zapit" |
	grep -q -F 't_channel_id cid = HomeChannelID();' ||
	bad "$Z: services read again in standby make a channel of the EPG scan the current one"
body "$tmp/zapit" 'bool CZapit::ChangeAudioPid(' > "$tmp/track"
grep -q -F 'home = HomeChannelID();' "$tmp/track" && grep -q -F 'channel = home ? CServiceManager::getInstance()->FindChannel(home) : NULL;' "$tmp/track" &&
	[ "`grep -E 'current_channel[[:blank:]]*=[^=]' "$tmp/track" | tr -d ' \t'`" = 'current_channel=channel;' ] ||
	bad "$Z: an audio track set in standby makes a channel of the EPG scan the current one"
body "$tmp/zapit" 'void CZapit::leaveStandby(' > "$tmp/wake"
[ "`grep -c -F 'ZapIt(' "$tmp/wake"`" = 1 ] && grep -q -F 'ZapIt(HomeChannelID(),' "$tmp/wake" ||
	bad "$Z: zapit can wake to a channel of the EPG scan"
body "$tmp/zapit" 'void CZapit::SaveChannelPids(' |
	awk '/[.]apid[[:blank:]]*=[^=]/ { n++; if (last ~ /if [(]channel->getAudioChannelCount[(][)] > 0[)]/) ok++ } { last = $0 } END { exit !(n == 1 && ok == 1) }' ||
	bad "$Z: a channel read again in standby loses the audio track stored for it"

[ $fail -eq 0 ] && echo "check-stop-signal.sh: the handler of SIGTERM and SIGINT only notes the signal, every wait of the message loops gives way to it, and one teardown runs"
exit $fail
