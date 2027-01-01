#!/bin/sh
# Who may borrow a tuner from the SAT>IP server is kept by the code between
# the server and the GUI, which cannot be linked into the test binary, so it
# is checked as text. The functions named here are short and every step in
# them counts, so each is compared as a whole, without its comments, blanks
# and line ends: a change to one of them is entered here with it. Of a long
# function, only the branches that count here are compared.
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
#
# The question is drawn only while the screen is free and no input waits to
# be read, and it takes keys only where none came in while it was written
# down and drawn: a key from before it showed would count as its answer.
# A message box that is open neither draws itself anew for a note of the
# server nor moves its time for it. The question ends where a standby
# begins under it, before anything of it is drawn on the cleared screen.
#
# An entry is deleted only after a yes to a question that has "No" chosen
# beforehand and that a standby ends without one. That the server did not
# start with the box is told once, as soon as the screen is free.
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
MENU=src/gui/satip/satip_devices.cpp
INPUT=src/driver/rcinput.cpp
BOX=src/gui/widget/msgbox.cpp
for f in $GLUE $MENU $INPUT $BOX src/neutrino.cpp; do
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
		echo "$1: $2...) has a branch this check knows $n times as it knows it; once" >&2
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
#    up where the lock is held, gives the lock back, and writes no line.
#    What puts the message into its pipe writes none either: it counts a
#    key and does nothing else besides. The main loop takes the note into
#    the list and does nothing else for it.
whole $GLUE 'class SeenPost' \
	'classSeenPost:publicWatcher{public:voiddeviceSeen(){CNeutrinoApp::offerToScreens(NeutrinoMessages::EVT_SATIP_ACCESS,0);}};'
whole src/neutrino.cpp 'bool CNeutrinoApp::offerToScreens(' \
	'boolCNeutrinoApp::offerToScreens(neutrino_msg_tmsg,neutrino_msg_data_tdata){if(inputPostLock().trylock()!=0)returnfalse;constboolposted=g_RCInput&&g_RCInput->offerMsg(msg,data);inputPostLock().unlock();returnposted;}'
whole $INPUT 'bool CRCInput::offerMsg(' \
	'boolCRCInput::offerMsg(constneutrino_msg_tmsg,constneutrino_msg_data_tdata,constboolPriority){structeventbuf;buf.msg=msg;buf.data=data;constintfd=Priority?fd_pipe_high_priority[1]:fd_pipe_low_priority[1];constboolkey=msg<RC_Events;if(key){++posting_keys;++posted_keys;}constbooltaken=write(fd,&buf,sizeof(buf))==(ssize_t)sizeof(buf);constintrefused=errno;if(key)--posting_keys;if(taken)returntrue;if(msg>=RC_WithData&&msg<RC_WithDataEnd)delete[](unsignedchar*)data;errno=refused;returnfalse;}'
branch src/neutrino.cpp 'int CNeutrinoApp::handleMsg(' \
	'elseif(msg==NeutrinoMessages::EVT_SATIP_ACCESS){satip::accessTake();returnmessages_return::handled;}'

# 4. The question: the mark of the keys, the look at the screen, the note
#    of the preparation, the drawing, the look at the keys since the mark,
#    and only then the keys of the box. A key is counted before its pipe
#    has it and told as on its way until then.
whole $MENU 'bool screenFree(' \
	'boolscreenFree(CNeutrinoApp*app){returnliveMode(app->getMode())&&!CScreenSaver::getInstance()->isActive()&&!g_RCInput->inputPending();}'
whole $MENU 'void CSatipDevices::askIfDue(' \
	'voidCSatipDevices::askIfDue(){satip::AccessEntrye;if(!satip::accessQuestion(e))return;CNeutrinoApp*app=CNeutrinoApp::getInstance();constunsignedintkeys=g_RCInput->keyMark();if(!screenFree(app))return;if(!satip::accessAsking(e.key))return;standby_began=false;chartext[512];snprintf(text,sizeof(text),g_Locale->getText(LOCALE_SATIP_ASK_TEXT),nameOf(e).c_str(),e.addr.c_str());CMsgBoxbox(text,g_Locale->getText(LOCALE_SATIP_ASK_HEAD),NULL,NULL,MSGBOX_MIN_WIDTH,MSGBOX_MIN_HEIGHT,CMsgBox::mbYes|CMsgBox::mbNo|CMsgBox::mbCancel,CMsgBox::mbrCancel);box.setTimeOut(kAskTimeoutS);box.closeOnStandby();box.paint();if(!satip::accessShowing(e.key,g_RCInput->keysSince(keys))){box.hide();return;}box.exec();constintanswer=box.getResult();box.hide();if(answer!=CMsgBox::mbrYes&&answer!=CMsgBox::mbrNo)return;if(standby_began||!liveMode(app->getMode())){printf(0,e.addr.c_str());return;}satip::accessDecide(e.key,answer==CMsgBox::mbrYes?satip::Allowed:satip::Blocked);}'
whole $INPUT 'bool CRCInput::inputPending(' \
	'boolCRCInput::inputPending(void){returnposting_keys!=0||firstPending()||postedPending()||eventPending()||keyboardPending()||nodePending();}'
whole $INPUT 'unsigned int CRCInput::keyMark(' \
	'unsignedintCRCInput::keyMark(void)const{returnposted_keys;}'
whole $INPUT 'bool CRCInput::keysSince(' \
	'boolCRCInput::keysSince(unsignedintmark){returnposted_keys!=mark||firstPending()||keyboardPending()||nodePending();}'
whole $INPUT 'bool CRCInput::keyboardPending(' \
	'boolCRCInput::keyboardPending(void){#ifdefKEYBOARD_INSTEAD_OF_REMOTE_CONTROLintwaiting=0;returnioctl(fd_keyb,FIONREAD,&waiting)==0&&waiting>0;#elsereturnfalse;#endif}'
whole $INPUT 'bool CRCInput::eventPending(' \
	'boolCRCInput::eventPending(void){structpollfdp;p.fd=fd_event;p.events=POLLIN;p.revents=0;returnpoll(&p,1,0)>0&&(p.revents&POLLIN);}'
whole $INPUT 'bool CRCInput::nodePending(' \
	'boolCRCInput::nodePending(void){boolcut=false;returnkeyAhead(&cut)||cut;}'

# 5. A message box hands a note of the server on as it hands a timer tick
#    on: without drawing itself anew and without moving its time. A box that
#    is to end with a standby ends where one began with the message, in
#    that branch and, before it draws itself anew, in the one for the other
#    messages. The two are compared as one text: the branch for the other
#    messages would take the note too, so the one for the note stands
#    right before it.
STANDBY='elseif(close_on_standby&&awake&&CNeutrinoApp::getInstance()->getMode()==NeutrinoModes::mode_standby){result=getBackResult();loop=false;}'
AWAKE='constboolawake=CNeutrinoApp::getInstance()->getMode()!=NeutrinoModes::mode_standby;'
branch $BOX 'int CMsgBox::exec(' \
	"elseif(msg==NeutrinoMessages::EVT_TIMER||msg==NeutrinoMessages::EVT_SATIP_ACCESS){${AWAKE}if(CNeutrinoApp::getInstance()->handleMsg(msg,data)&messages_return::cancel_all){result=getBackResult();res=menu_return::RETURN_EXIT_ALL;loop=false;}$STANDBY}elseif(msg>CRCInput::RC_MaxRC){uint64_tt_app=time_monotonic_us();clearTimeOutBar();${AWAKE}inthandled=CNeutrinoApp::getInstance()->handleMsg(msg,data);if(handled&messages_return::cancel_all){dprintf(DEBUG_INFO,0,__func__,__LINE__);result=getBackResult();res=menu_return::RETURN_EXIT_ALL;loop=false;}${STANDBY}else{hide();paint(SaveBg());"

# 6. The page of a device deletes its entry after a yes only.
branch $MENU 'int CSatipDevices::exec(' \
	'if(actionKey==0){CMsgBoxbox(g_Locale->getText(LOCALE_SATIP_DEVICE_REMOVE_ASK),g_Locale->getText(LOCALE_SATIP_DEVICE_REMOVE),NULL,NULL,MSGBOX_MIN_WIDTH,MSGBOX_MIN_HEIGHT,CMsgBox::mbYes|CMsgBox::mbNo,CMsgBox::mbrNo);box.closeOnStandby();box.paint();constintres=box.exec();constintanswer=box.getResult();box.hide();if(res==menu_return::RETURN_EXIT_ALL||CNeutrinoApp::getInstance()->getMode()==NeutrinoModes::mode_standby)returnmenu_return::RETURN_EXIT_ALL;if(answer!=CMsgBox::mbrYes)returnmenu_return::RETURN_REPAINT;satip::accessRemove(key);'

# 7. The main loop tells of a server that did not start with the box.
whole $MENU 'void CSatipDevices::tellIfDown(' \
	'voidCSatipDevices::tellIfDown(){#ifndefDYNAMIC_DEMUXstaticboollooked=false;if(looked)return;constbooldown=g_settings.satip_server&&!satip::serverRunning()&&CFEManager::getInstance()->haveOwnSat();if(down&&!screenFree(CNeutrinoApp::getInstance()))return;looked=true;if(down)ShowHint(LOCALE_MESSAGEBOX_INFO,LOCALE_SATIP_SERVER_DOWN,0,DEFAULT_TIMEOUT);#endif}'
branch src/neutrino.cpp 'void CNeutrinoApp::RealRun(' \
	'CSatipDevices::askIfDue();CSatipDevices::tellIfDown();'

exit $fail
