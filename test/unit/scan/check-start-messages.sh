#!/bin/sh
# While Neutrino starts, the web server and the timers answer before InitZapper
# has built the channel lists and set the mode. A window open by then reads
# their messages and hands them to handleMsg: a standby that ran there left a
# box that counted as running with its screen off, and a change of mode zapped
# in lists that did not exist.
#  1. CNeutrinoApp::run opens no window before the plugins, the volume and the
#     mute icon are there, which handleMsg uses without asking for them: the
#     box about a missing tuner comes behind them;
#  2. the hint about new settings opens in a block of its own that holds a
#     SystemMsgHold and that call, nothing else, so the hold ends with the hint;
#  3. between the start wizard and InitZapper no other window reads messages;
#  4. stillStarting asks for the mode and for the lists;
#  5. refusedWhileStarting refuses a standby and a change of mode while it says
#     so, and handleMsg turns away what it refuses before it announces it, but
#     only behind what is held;
#  6. a zap from outside changes the mode only behind that question, and a
#     shutdown that a recording puts off goes into standby only behind it;
#  7. CNeutrinoApp::RealRun does not go into standby a second time;
#  8. the event that starts a web channel is asked for behind the setStandby
#     that makes zapit zap to the last channel by itself, and ahead of
#     InitZapper, which zaps to it again: asked for earlier, both zaps start
#     the channel and run its script;
#  9. channelRezap, which makes that second zap, zaps to the last channel
#     itself when the list does not have it, as a pick from the favourites
#     does: with 8 no other zap of the start would start it.
# The program cannot be linked into the test binary, so it is checked as text,
# without comments, literals and blank space. A window is known by the name of
# the call that opens it, see window below, and the conditions are compared
# word by word: one written in another way has to be entered here.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-start-messages.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/neutrino.cpp
H=src/neutrino.h
for a in $F $H; do
	[ -r "$SRC/$a" ] || { echo "check-start-messages.sh: cannot read $SRC/$a" >&2; exit 1; }
done
for a in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$a" ] || { echo "check-start-messages.sh: cannot read $HERE/$a" >&2; exit 1; }
done

for a in $H $F; do
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$a" | awk -f "$HERE/blank-if0.awk"
	echo "@"
done | awk -v file="$F" -v header="$H" '
	function fail(text, where) { print (where ? where : file) ": " text > "/dev/stderr"; bad = 1 }
	# where b stands in s from the place a on, 0 if it does not
	function behind(s, a, b,   i) { i = index(substr(s, a), b); return i ? a + i - 1 : 0 }
	# the block whose brace opens at the end of the head that starts at a
	function block(s, a, head,   i, d, c, o) {
		o = a + length(head)
		d = 1
		for (i = o; i <= length(s) && d; i++) {
			c = substr(s, i, 1)
			d += (c == "{") - (c == "}")
		}
		return substr(s, o, i - o - 1)
	}
	function count(s, re) { return gsub(re, "", s) }
	# a statement of its own, inside as many blocks as level says: 1 is the
	# outermost level of a function, 0 that of what block returns
	function statement(s, a, level,   t) {
		t = substr(s, 1, a - 1)
		return a && t ~ /(^|[;{}]|#endif)$/ && count(t, "[{]") - count(t, "[}]") == level
	}
	# s ends with the statement t, which no if or else without braces governs
	function ends(s, t,   n) {
		n = length(s) - length(t)
		return n >= 0 && substr(s, n + 1) == t && substr(s, 1, n) ~ /(^|[;{}])$/
	}
	BEGIN {
		window = "ShowHint|ShowMsg|DisplayErrorMessage|DisplayInfoMessage|showFirstPassword|([.]|->)exec[(]|handleMsg[(]|getMsg"
		away = "returnmessages_return::handled;"
	}
	$0 == "@" { files++; f = ""; next }
	!files { t = $0; gsub(/[[:blank:]]/, "", t); h = h t; next }
	index($0, "int CNeutrinoApp::run(") == 1 { f = "run" }
	index($0, "int CNeutrinoApp::handleMsg(") == 1 { f = "msg" }
	index($0, "bool CNeutrinoApp::refusedWhileStarting(") == 1 { f = "refuse" }
	index($0, "void CNeutrinoApp::RealRun(") == 1 { f = "real" }
	index($0, "void CNeutrinoApp::InitZapitClient(") == 1 { f = "events" }
	index($0, "void CNeutrinoApp::channelRezap(") == 1 { f = "rezap" }
	f { t = $0; gsub(/[[:blank:]]/, "", t); s[f] = s[f] t }
	/^}/ { f = "" }
	END {
		r = s["run"]; m = s["msg"]; l = s["real"]
		if (r == "" || m == "" || l == "") {
			fail("no CNeutrinoApp::run, no CNeutrinoApp::handleMsg or no CNeutrinoApp::RealRun")
			exit 1
		}

		n = split("g_Plugins=newCPlugins; g_volume=CVolume::getInstance(); g_audioMute=CAudioMute::getInstance();", need, " ")
		last = 0
		for (i = 1; i <= n; i++) {
			a = index(r, need[i])
			if (!a)
				fail("CNeutrinoApp::run does not set " need[i])
			if (a > last)
				last = a
		}
		if (substr(r, 1, last) ~ window)
			fail("a window reads messages before the plugins, the volume and the mute icon are there")
		if (behind(r, last + 1, "if(!zapit_init){") == 0)
			fail("the box about a missing tuner does not come behind the plugins, the volume and the mute icon")

		start = "startwizard.exec("
		w = index(r, start)
		z = w ? behind(r, w, "InitZapper();") : 0
		if (!z)
			fail("CNeutrinoApp::run has no InitZapper behind the start wizard")
		else {
			part = substr(r, w + length(start), z - w - length(start))
			if (!match(part, /[{]SystemMsgHold[[:alnum:]_]+;ShowHint[(]/))
				fail("the hint about new settings does not open in a block that starts with a SystemMsgHold")
			else {
				a = RSTART
				# the end of the call, and the brace behind it
				d = 1
				for (i = a + RLENGTH; i <= length(part) && d; i++) {
					c = substr(part, i, 1)
					d += (c == "(") - (c == ")")
				}
				if (substr(part, i, 2) != ";}")
					fail("the hold over the hint about new settings does not end with the hint")
				part = substr(part, 1, a - 1) substr(part, i)
			}
			if (part ~ window)
				fail("a window beside the hint about new settings reads messages ahead of InitZapper")
		}

		if (!index(h, "boolstillStarting()const{returnmode==NeutrinoModes::mode_unknown||!channelList;}"))
			fail("no stillStarting that asks for the mode and for the lists", header)

		q = s["refuse"]
		sub(/^[^{]*/, "", q)
		if (index(q, "{if(!stillStarting())returnfalse;if(msg!=NeutrinoMessages::STANDBY_ON&&msg!=NeutrinoMessages::STANDBY_TOGGLE&&msg!=NeutrinoMessages::CHANGEMODE)returnfalse;") != 1 ||
		    !ends(q, "returntrue;}") || count(q, "return") != 3)
			fail("refusedWhileStarting lets a standby or a change of mode through before the start has set the mode and built the lists")
		k = index(m, "if(held_msgs.hold(_msg,data))")
		g = match(m, /if[(]refusedWhileStarting[(]_msg[)][)][{]?returnmessages_return::handled;/)
		p = index(m, "coreapi::publishFromMessage(_msg,data);")
		if (!statement(m, g, 1))
			fail("handleMsg does not turn away what refusedWhileStarting refuses")
		else {
			if (!k || k > g)
				fail("handleMsg turns away a standby during the start before it is held")
			if (!p || p < g)
				fail("handleMsg announces a standby or a change of mode before it turns it away")
		}

		head = "if(msg==NeutrinoMessages::ZAPTO){"
		a = index(m, head)
		zap = a ? block(m, a, head) : ""
		head = "if(!stillStarting()&&zapPossible(channel_id)){"
		a = index(zap, head)
		all = "(tv|radio)Mode[(]"
		if (!a || !count(zap, all) || count(block(zap, a, head), all) != count(zap, all))
			fail("a zap from outside changes the mode without asking whether the box still starts")

		head = "g_settings.shutdown_block_while_recording&&hasPendingRecording()){"
		a = index(m, head)
		put = a ? block(m, a, head) : ""
		head = "if(stillStarting()){"
		a = index(put, head)
		early = a ? block(put, a, head) : ""
		late = substr(put, a + length(head) + length(early))
		off = "standbyMode[(]|deferred_deepstandby="
		if (!statement(put, a, 0) || !ends(early, away) || substr(put, 1, a) ~ off || early ~ off || late !~ /standbyMode[(]true/)
			fail("a shutdown that a recording puts off goes into standby while the box still starts")

		head = "if(mode!=NeutrinoModes::mode_standby)"
		a = index(l, head "{")
		if (count(l, "standbyMode[(]true") != 1 ||
		    (!index(l, head "standbyMode(true,true);") && !(a && index(block(l, a, head "{"), "standbyMode(true,true);"))))
			fail("CNeutrinoApp::RealRun goes into standby without asking whether the box is in standby")

		web = "EVT_WEBTV_ZAP_COMPLETE"
		a = index(r, "InitZapitClient();")
		w = a ? behind(r, a, "g_Zapit->setStandby(false);") : 0
		a = w ? behind(r, w, "g_Zapit->registerEvent(CZapitClient::" web ",") : 0
		if (s["events"] == "" || index(s["events"], web) || count(r, web) != 1 || !w || !statement(r, a, 1) || a > z)
			fail("the start of a web channel is not asked for between the zap of zapit and InitZapper")

		q = s["rezap"]
		head = "if(!channelList->zapTo_ChannelID(last_chid,true))"
		a = index(q, head)
		if (!index(q, "channel=CServiceManager::getInstance()->FindChannel(last_chid);") ||
		    !a || substr(q, a + length(head)) !~ /^[{]?channelList->zapToChannel[(]channel,true[)];/)
			fail("channelRezap does not zap to a last channel that the list does not have")
		exit bad
	}
' || exit 1
echo "check-start-messages.sh: what is asked for during the start meets a mode and channel lists"
