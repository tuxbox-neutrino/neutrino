#!/bin/sh
# Every way that starts PiP keeps the parental lock.
#
# The live picture asks for the PIN when a lock status comes for its channel.
# None comes for the channel of PiP, so each place that starts it looks for
# itself, and a new one that does not would show what the live picture holds
# back.
#
# 1. In CNeutrinoApp::RealRun the PiP key starts PiP for the live channel only
#    where CRemoteControl::shows says that its picture may be shown. The key
#    that swaps the pictures notes that ahead of its zap, and starts PiP
#    behind it only under the note.
# 2. closeLockedPip goes over all windows and stops one whose programme asks
#    for the PIN. A timer that CNeutrinoApp::handleMsg gets calls it, which
#    every screen hands its messages on to; watchPip starts that timer, and
#    both CNeutrinoApp::StartPip and quad PiP call watchPip.
# 3. StartRadioPip and the windows of quad PiP start PiP only behind
#    pipNeedsPin, the screen saver behind lockedProgramme.
# 4. CChannelList::checkLockStatus tells the PIN window whether it asks for
#    the live picture, and touches zapProtection, which takes the lock status
#    of the live channel, only under a condition on !pip.
# 5. Nothing else starts PiP, by StartPip or by zapTo_pip of the client: a
#    call in another file, or one more in a known one, is reported, to be
#    given a check here.
# 6. A lock status is not taken for the channel after a zap: the remote control
#    sends it in postLockStatus alone, and CChannelList::checkLockStatus keeps it
#    for later under the PIN window for PiP, both with zap_mark in its data,
#    zapTo_ChannelID and the branch of handleMsg for a zap from outside change
#    zap_mark, and CChannelList::handleMsg asks lockStatusOf for it. Any other
#    call that is handed the message by name is reported, whatever it is called;
#    the channel list has one more, for PiP.
#
# Read as text after comments, strings and the lines under an #if 0 are taken
# out. The form of the conditions is looked for, across line breaks and with
# or without braces around a single statement; a condition written another way
# is reported as a finding.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-pip-lock.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
ME=check-pip-lock.sh
for f in src/neutrino.cpp src/gui/channellist.cpp src/gui/screensaver.cpp src/gui/quadpip_setup.cpp src/daemonc/remotecontrol.cpp src/daemonc/remotecontrol.h; do
	[ -r "$SRC/$f" ] || { echo "$ME: cannot read $SRC/$f" >&2; exit 1; }
done
for f in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$f" ] || { echo "$ME: cannot read $HERE/$f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
finding() {
	echo "$ME: $1" >&2
	fail=1
}
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$1" | awk -f "$HERE/blank-if0.awk"
}
# the definition that starts with $2 at the start of a line of the file $1, up
# to the first line that starts with a closing brace, into $3 as one line
# without white space and without braces around a single statement
body() {
	strip "$1" | awk -v start="$2" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }' |
		tr -d ' \t\r\n' | sed 's/{\([^{};]*;\)}/\1/g' > "$tmp/$3"
	[ -s "$tmp/$3" ] && return 0
	finding "$1: no definition of ${2%(*}"
	return 1
}
# $3 is a finding if the body $1 does not hold the expression $2
holds() {
	grep -q -e "$2" "$tmp/$1" || finding "$3"
}
# $2 is a finding if the body $1 starts PiP outside the forms that follow,
# which are commands of sed that take the known ones out
guarded() {
	b=$1; what=$2
	shift 2
	cp "$tmp/$b" "$tmp/rest"
	for c in "$@"; do
		sed -e "$c" "$tmp/rest" > "$tmp/less"
		mv "$tmp/less" "$tmp/rest"
	done
	if grep -q -e 'StartPip(' -e 'zapTo_pip(' "$tmp/rest"; then finding "$what"; fi
}
N='\([A-Za-z_][A-Za-z0-9_]*\)'

# 1. the two keys
f=src/neutrino.cpp
if body $f 'void CNeutrinoApp::RealRun(' run; then
	guarded run "$f: the PiP key or the key that swaps the pictures shows the live channel small without having asked CRemoteControl::shows" \
		"s/if(g_RemoteControl->shows($N))StartPip(\\1);//" \
		"s/bool$N=g_RemoteControl->shows($N);\\([^{}]*zapTo_ChannelID([^;]*);\\)if(\\1)StartPip(\\2);/\\3/"
fi

# 2. a programme that begins while PiP is open
if body $f 'void CNeutrinoApp::closeLockedPip(' close; then
	holds close "for(int$N=0;\\1<g_info\\.hw_caps->pip_devs;\\1++){.*GetPipChannelID(\\1).*if($N&&CChannelList::lockedProgramme(\\2))g_Zapit->stopPip(\\1);" \
		"$f: closeLockedPip does not look at every window, or does not stop one whose programme asks for the PIN"
fi
if body $f 'int CNeutrinoApp::handleMsg(' msg; then
	holds msg 'if(pip_timer&&data==pip_timer){closeLockedPip();' "$f: handleMsg does not call closeLockedPip on the timer of watchPip"
fi
if body $f 'void CNeutrinoApp::watchPip(' watch; then
	holds watch 'if(!pip_timer)pip_timer=g_RCInput->addTimer([0-9*]*,false);' "$f: watchPip does not start a timer that repeats"
fi
if body $f 'bool CNeutrinoApp::StartPip(' start; then
	holds start 'watchPip();' "$f: StartPip does not call watchPip"
fi

# 3. radio, screen saver, quad PiP
if body $f 'void CNeutrinoApp::StartRadioPip(' radio; then
	guarded radio "$f: StartRadioPip starts PiP without having asked pipNeedsPin" \
		"s/if(!$N||CChannelList::pipNeedsPin(\\1))return;StartPip([^;]*;//"
fi
f=src/gui/screensaver.cpp
if body $f 'void CScreenSaver::Stop(' saver; then
	guarded saver "$f: CScreenSaver::Stop starts PiP without having asked lockedProgramme" \
		"s/if($N&&!CChannelList::lockedProgramme(\\1))CNeutrinoApp::getInstance()->StartPip([^;]*;//"
fi
f=src/gui/quadpip_setup.cpp
if body $f 'bool CQuadPiPSetupNotifier::changeNotify(' quad; then
	guarded quad "$f: a window of quad PiP starts without having asked pipNeedsPin" \
		"s/if($N&&!CChannelList::pipNeedsPin(\\1)){[^{}]*}//"
	holds quad 'watchPip();' "$f: quad PiP does not call watchPip"
fi

# 4. the PIN window of the channel list
f=src/gui/channellist.cpp
if body $f 'bool CChannelList::checkLockStatus(' lock; then
	holds lock 'if(pip){[^{}]*getCurrentNextServiceKey(channel->getEpgID(),' "$f: checkLockStatus does not look up the programme of the PiP channel"
	holds lock 'newCZapProtection([^;]*,data,!pip);' "$f: checkLockStatus does not tell the PIN window that it asks for PiP, which then closes with the live programme"
	sed -e 's/if(!pip)zapProtection=[A-Za-z0-9_]*;//g' -e 's/if(!pip&&zapProtection\(!=[A-Za-z0-9_]*\)*){zapProtection->fsk=//g' "$tmp/lock" |
		grep -q -e 'zapProtection=[^=]' -e 'zapProtection->fsk=[^=]' &&
		finding "$f: checkLockStatus uses zapProtection for PiP too, which then follows the live channel"
fi

# 5. who starts PiP; a header is counted with what it declares
find "$SRC/src" \( -name '*.cpp' -o -name '*.h' \) | sort | while read -r c; do
	grep -q -e 'StartPip' -e 'zapTo_pip' "$c" || continue
	c=${c#"$SRC"/}
	n=`strip "$c" | grep -v '^[A-Za-z].*::\(StartPip\|zapTo_pip\)[[:blank:]]*(' |
		awk '{ n += gsub(/(^|[^A-Za-z0-9_])(StartPip|zapTo_pip)[ \t]*\(/, "") } END { print n + 0 }'`
	case $c in
	src/neutrino.cpp) known=4 ;;
	src/gui/quadpip_setup.cpp) known=2 ;;
	src/gui/channellist.cpp | src/gui/screensaver.cpp | src/zapit/zapit.cpp) known=1 ;;
	src/neutrino.h | src/zapit/zapit.h | src/zapit/client/zapitclient.h) known=1 ;;
	*) known=0 ;;
	esac
	[ "$n" -le "$known" ] || echo "$c: PiP is started or declared $n times, $known are known to keep the lock"
done > "$tmp/calls"
while read -r l; do finding "$l"; done < "$tmp/calls"

# 6. a lock status and the zap it is from
f=src/daemonc/remotecontrol.cpp
if body $f 'void CRemoteControl::postLockStatus(' post; then
	holds post 'EVT_PROGRAMLOCKSTATUS,lockStatusData(status),false);' "$f: postLockStatus does not send the mark of the zap"
	holds post 'dropHeld(NeutrinoMessages::EVT_PROGRAMLOCKSTATUS);g_RCInput->postMsg(' "$f: a lock status leaves an older one in place that is kept under the prompt for PiP"
fi
strip src/daemonc/remotecontrol.h | tr -d ' \t\r\n' > "$tmp/mark"
holds mark 'lockStatusData(constintstatus)const{return((neutrino_msg_data_t)zap_mark<<16)|status;}' "src/daemonc/remotecontrol.h: lockStatusData leaves out the mark of the zap"
find "$SRC/src" \( -name '*.cpp' -o -name '*.h' \) | sort | while read -r c; do
	grep -q 'EVT_PROGRAMLOCKSTATUS' "$c" || continue
	c=${c#"$SRC"/}
	n=`strip "$c" | tr -d ' \t\r\n' | grep -o '[(,]\(NeutrinoMessages::\)*EVT_PROGRAMLOCKSTATUS,' | wc -l`
	case $c in
	$f) known=1 ;;
	src/gui/channellist.cpp) known=2 ;;
	*) known=0 ;;
	esac
	[ "$n" -eq $known ] || echo "$c: a lock status is sent $n times, $known are known to carry the mark of the zap"
done > "$tmp/calls"
while read -r l; do finding "$l"; done < "$tmp/calls"
if body $f 'void CRemoteControl::zapTo_ChannelID(' zap; then
	holds zap 'zap_mark++;' "$f: zapTo_ChannelID does not change the mark that a lock status carries"
fi
if body $f 'int CRemoteControl::handleMsg(' remote; then
	holds remote 'current_channel_id=new_id;current_sub_channel_id=0;zap_mark++;' "$f: a zap from outside does not change the mark that a lock status carries"
fi
f=src/gui/channellist.cpp
if body $f 'bool CChannelList::checkLockStatus(' keep; then
	holds keep 'holdBack(NeutrinoMessages::EVT_PROGRAMLOCKSTATUS,g_RemoteControl->lockStatusData(data))' "$f: checkLockStatus keeps a lock status without the mark of the zap, or opens a prompt over the one for PiP"
fi
if body $f 'int CChannelList::handleMsg(' status; then
	holds status 'constintstatus=pip?(int)data:g_RemoteControl->lockStatusOf(data);if(status>=0)checkLockStatus(status,pip);' "$f: handleMsg takes a lock status from before a zap"
fi

exit $fail
