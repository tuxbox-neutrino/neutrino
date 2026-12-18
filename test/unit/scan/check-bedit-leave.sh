#!/bin/sh
# Standby, shutdown, a reboot or restart, the power menu, a lock of the remote
# control, a recording played or a plugin started over the network must not run
# over the bouquet editors: they would act on lists the editors still hold,
# unsaved, under an editor that stays open. While the bouquet management is
# open, handleMsg holds such a message back. Every window over the editors
# closes before its next read, the editors end a move, save what changed and
# close, and the held messages run after them, ahead of anything that came in
# meanwhile.
#
# Which messages are held and how they come back are cases in the suite. That
# the places which make the hold work have the form they need is checked here
# as text:
#  - CNeutrinoApp::handleMsg holds right after top_level_msg = false;, both at
#    the top level of the function, answers cancel_all | handled, and does so
#    before publishFromMessage; each place in it that opens the channel list
#    or the sleep timer stands in a block that first returns while the hold
#    is active;
#  - each pass of the loop of the three editors starts with
#    if (mustLeave()) { leaveNow(); break; }, in the channel selection with
#    if (mustLeave()) break;, and after the loop, at the top level of the
#    function, res becomes RETURN_EXIT_ALL when the editor has to leave;
#    nothing between the loop and that returns or jumps, and nothing after it
#    sets res, returns or jumps before the return res; that ends the function;
#  - CBEGlobals::mustLeave sets leave_all once a message is held and answers
#    it, and no other class of the editors has a mustLeave or showError;
#  - each editor file reads messages at one place, in that loop, hands a
#    message on at one place and leaves when the answer is cancel_all, and
#    leaves as well when a window it opens with exec(this, "") returns
#    RETURN_EXIT_ALL;
#  - CBEBouquetWidget::exec returns before it hides its parent while the hold
#    is active, and holds from right after its edit gate, before the first
#    box; both are statements at the top level of the function;
#  - leaveNow of both editors does no more than end a move and, in the bouquet
#    editor, save what changed, without a box when that fails;
#  - the error boxes of the bouquet editor go through CBEGlobals::showError,
#    which reports a box closed for everything and restores the screen;
#  - CMsgBox, CHintBox, CCTextInputDialog, CMenuWidget,
#    CHDDMenuHandler::showHint and CVolume::setVolume close right before their
#    read once a message is held, with a check that is a statement of its own;
#  - a menu that closes everything does not fade out, which would read on;
#  - a zap failure while the hold is active shows the hint only, without the
#    question that opens the tuner setup, with a check at the top level of
#    CInfoViewer::showFailure;
#  - the play loop of the movie player, which can run below the editors, reads
#    at one place in its loop; in the pass in which the file ends it handles
#    the message it has read only if the editors hold such a message, drops a
#    key and puts any other message from RC_Events up back at the front of the
#    queue with its payload, after it hands over a timer's zap, a leave-all
#    and a sleep timer without data as the handling does, with a check at the
#    top level of the loop, and right after the handling ends the play list,
#    repeat and the loop; no other way leads out of a pass between the read
#    and that end.
#
# Comments, literals and #if 0 blocks are taken out first; a literal reads as
# the digit 0, so exec(this, "") reads exec(this, 0). Blank space counts only
# between two names. A rule on a function reads it from its head in column 0 to
# the next } in column 0; that line names the function with its class up to the
# parenthesis of its parameters, and a head split before it is not found: the
# function counts as missing. A break stays inside a pass only within the braces
# of a loop or switch of its own, a continue only within those of a loop. The
# forms are fixed: a form that would be just as safe, such as a result kept in
# a variable first, makes this red as well. What
# text cannot show is behaviour: whether a held message reaches the loop that
# runs it, in which order, and what is saved.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-bedit-leave.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
FILES="src/neutrino.cpp src/gui/bedit/bouqueteditor_bouquets.cpp src/gui/bedit/bouqueteditor_channels.cpp
	src/gui/bedit/bouqueteditor_chanselect.cpp src/gui/bedit/bouqueteditor_globals.cpp src/gui/widget/msgbox.cpp
	src/gui/widget/hintbox.cpp src/gui/components/cc_input_dialog.cpp src/gui/widget/menue.cpp src/gui/hdd_menu.cpp
	src/driver/volume.cpp src/gui/infoviewer.cpp src/gui/movieplayer.cpp"
for f in $FILES; do
	[ -r "$SRC/$f" ] || { echo "check-bedit-leave.sh: cannot read $SRC/$f" >&2; exit 1; }
done
for f in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$f" ] || { echo "check-bedit-leave.sh: cannot read $HERE/$f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
n=0
for f in $FILES; do
	n=`expr $n + 1`
	{
		echo "@@file $f"
		awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$f" | awk -f "$HERE/blank-if0.awk"
	} > "$tmp/$n"
done

cat "$tmp"/[0-9]* | awk '
	# blank space dropped except between two names
	function norm(s,    out, i, n, c, q) {
		gsub(/[[:blank:]\r]+/, " ", s)
		out = ""
		n = length(s)
		for (i = 1; i <= n; i++) {
			c = substr(s, i, 1)
			if (c != " ") {
				out = out c
				continue
			}
			q = substr(s, i + 1, 1)
			if (substr(out, length(out), 1) ~ /[[:alnum:]_]/ && q ~ /[[:alnum:]_]/)
				out = out " "
		}
		return out
	}
	function join(a, b) {
		if (substr(a, length(a), 1) ~ /[[:alnum:]_]/ && substr(b, 1, 1) ~ /[[:alnum:]_]/)
			return a " " b
		return a b
	}
	function countOf(s, t,    k, p) {
		k = 0
		while ((p = index(s, t)) > 0) {
			k++
			s = substr(s, p + length(t))
		}
		return k
	}
	function countRe(s, re,    k) {
		k = 0
		while (match(s, re)) {
			k++
			s = substr(s, RSTART + RLENGTH)
		}
		return k
	}
	function lastOf(s, t,    p, base, at) {
		base = 0
		at = 0
		while ((p = index(s, t)) > 0) {
			at = base + p
			base += p + length(t) - 1
			s = substr(s, p + length(t))
		}
		return at
	}
	# the position of the bracket that closes the one at p
	function closeOf(s, p,    o, c, d, i, n, x) {
		o = substr(s, p, 1)
		c = (o == "{") ? "}" : ")"
		d = 0
		n = length(s)
		for (i = p; i <= n; i++) {
			x = substr(s, i, 1)
			if (x == o)
				d++
			else if (x == c && --d == 0)
				return i
		}
		return 0
	}
	# the brace that opens the innermost block around p
	function openOf(s, p,    d, i, x) {
		d = 0
		for (i = p - 1; i >= 1; i--) {
			x = substr(s, i, 1)
			if (x == "}")
				d++
			else if (x == "{") {
				if (d == 0)
					return i
				d--
			}
		}
		return 0
	}
	function depthAt(s, p,    t, o, c) {
		t = substr(s, 1, p - 1)
		o = gsub(/[{]/, "", t)
		t = substr(s, 1, p - 1)
		c = gsub(/[}]/, "", t)
		return o - c
	}
	# the keyword of the statement whose block opens at o: for, while, do,
	# switch, if and the like, or "" when no keyword stands right before it
	function headOf(s, o,    t, n, i, d, x) {
		t = substr(s, 1, o - 1)
		n = length(t)
		if (substr(t, n - 1) == "do" && (n == 2 || substr(t, n - 2, 1) !~ /[[:alnum:]_]/))
			return "do"
		if (substr(t, n, 1) != ")")
			return ""
		d = 0
		for (i = n; i >= 1; i--) {
			x = substr(t, i, 1)
			if (x == ")")
				d++
			else if (x == "(" && --d == 0)
				break
		}
		if (i < 1 || !match(substr(t, 1, i - 1), /[[:alnum:]_]+$/))
			return ""
		return substr(t, RSTART, RLENGTH)
	}
	# whether the break or continue at p leaves the block that opens at b:
	# no loop, and for a break no switch, opens a block between them
	function leaves(s, p, b, kind,    o, h) {
		for (o = openOf(s, p); o > b; o = openOf(s, o)) {
			h = headOf(s, o)
			if (h == "for" || h == "while" || h == "do" || (kind == "break" && h == "switch"))
				return 0
		}
		return 1
	}
	function bad(where, what) {
		printf "  %s: %s\n", where, what
		nbad++
	}
	function need(fn) {
		if (fn in F)
			return 1
		bad(fn, "no such function")
		return 0
	}

	/^@@file / {
		file = $2
		FT[file] = ""
		infn = ""
		next
	}
	/^[[:blank:]]*#/ { next }
	{
		line = norm($0)
		FT[file] = join(FT[file], line)
		if (infn == "" && $0 ~ /^[[:alpha:]_]/ && line !~ /;$/ &&
		    match(line, /[[:alnum:]_~]+::[[:alnum:]_~]+[(]/)) {
			infn = substr(line, RSTART, RLENGTH - 1)
			if (infn in F)
				infn = "@dup " infn
			F[infn] = ""
			FF[infn] = file
		}
		if (infn != "") {
			F[infn] = join(F[infn], line)
			# a definition on one line ends there
			if ($0 ~ /^}/ || (F[infn] == line && line ~ /[{]/ && gsub(/[{]/, "{", line) == gsub(/[}]/, "}", line)))
				infn = ""
		}
	}

	END {
		nbad = 0
		BQ = "src/gui/bedit/bouqueteditor_bouquets.cpp"
		CH = "src/gui/bedit/bouqueteditor_channels.cpp"
		CS = "src/gui/bedit/bouqueteditor_chanselect.cpp"
		ED[1] = "CBEBouquetWidget::exec"; EF[1] = BQ; NWIN[1] = 2
		ED[2] = "CBEChannelWidget::exec"; EF[2] = CH; NWIN[2] = 2
		ED[3] = "CBEChannelSelectWidget::exec"; EF[3] = CS; NWIN[3] = 0
		WAITING = "if(CNeutrinoApp::getInstance()->systemMsgWaiting())"

		fn = "CNeutrinoApp::handleMsg"
		if (need(fn)) {
			s = F[fn]
			t = "top_level_msg=false;"
			want = "if(held_msgs.hold(_msg,data))return messages_return::cancel_all|messages_return::handled;"
			p = index(s, t)
			pp = index(s, "coreapi::publishFromMessage(")
			if (p == 0 || substr(s, p + length(t), length(want)) != want)
				bad(fn, "the statement after top_level_msg = false; is not the hold")
			else if (substr(s, p - 1, 1) !~ /[;{}]/ || depthAt(s, p) != 1)
				bad(fn, "top_level_msg = false; and the hold are not statements at the top level")
			else if (pp == 0)
				bad(fn, "no coreapi::publishFromMessage(")
			else if (pp < p)
				bad(fn, "publishFromMessage runs before the hold")
		}

		for (e = 1; e <= 3; e++) {
			fn = ED[e]
			if (!need(fn))
				continue
			s = F[fn]
			want = (e == 3) ? "if(mustLeave())break;" : "if(mustLeave()){leaveNow();break;}"
			k = 0
			r = s
			while ((p = index(r, "while(loop){")) > 0) {
				k++
				r = substr(r, p + length("while(loop){"))
				if (substr(r, 1, length(want)) != want)
					bad(fn, "a pass of while (loop) does not start with " want)
			}
			if (k == 0)
				bad(fn, "no while (loop)")

			# after the last loop, before the last return res;
			q = lastOf(s, "while(loop){")
			if (q > 0) {
				o = q + length("while(loop)")
				c = closeOf(s, o)
				r = lastOf(s, "return res;")
				ra = "if(mustLeave())res=menu_return::RETURN_EXIT_ALL;"
				a = (c > 0 && r > c) ? index(substr(s, c + 1, r - c - 1), ra) : 0
				if (a > 0)
					a += c
				if (a == 0 || substr(s, a - 1, 1) !~ /[;}]/ || depthAt(s, a) != 1)
					bad(fn, "no if (mustLeave()) res = menu_return::RETURN_EXIT_ALL; at the top level between the loop and return res;")
				else if (countRe(";" substr(s, c + 1, a - c - 1) ";", "[^[:alnum:]_](return|goto)[^[:alnum:]_]") > 0)
					bad(fn, "returns or jumps between the loop and if (mustLeave()) res = menu_return::RETURN_EXIT_ALL;")
				else {
					# res keeps that value up to the return that ends the function
					x = ";" substr(s, a + length(ra), r - a - length(ra)) ";"
					if (r + length("return res;") != length(s) || countRe(x, "[^[:alnum:]_.>]res[-+*/%|&^]?=([^=]|$)") > 0 ||
					    countRe(x, "[^[:alnum:]_](return|goto)[^[:alnum:]_]") > 0)
						bad(fn, "sets res, returns or jumps after res = menu_return::RETURN_EXIT_ALL; other than with the return res; that ends it")
				}
				# the one read stands in that loop
				rd = index(s, "getMsg")
				if (rd == 0 || rd < o || rd > c)
					bad(fn, "reads outside its loop")
			}

			f = EF[e]
			n = countOf(FT[f], "handleMsg(")
			m = countOf(FT[f], "if(CNeutrinoApp::getInstance()->handleMsg(msg,data)&messages_return::cancel_all)leave_all=true;")
			if (n != 1 || m != 1)
				bad(f, n " calls of handleMsg, " m " of them in the form that leaves on cancel_all; expected 1 and 1")

			n = countRe(FT[f], "(->|[.])exec[(]")
			m = countRe(FT[f], "if[(][[:alnum:]_]+(->|[.])exec[(]this,0[)]==menu_return::RETURN_EXIT_ALL[)]leave_all=true;")
			if (n != NWIN[e] || m != NWIN[e])
				bad(f, n " windows opened, " m " of them in the form that leaves on RETURN_EXIT_ALL; expected " NWIN[e] " and " NWIN[e])

			n = countRe(FT[f], "getMsg[[:alnum:]_]*[(]")
			if (n != 1)
				bad(f, n " reads of messages, expected 1")
		}

		fn = "CBEBouquetWidget::exec"
		if (fn in F) {
			s = F[fn]
			c = index(s, "if(CNeutrinoApp::getInstance()->holdingSystemMsgs())return res;")
			h = index(s, "parent->hide();")
			if (c == 0 || h == 0 || c > h || substr(s, c - 1, 1) !~ /[;{}]/ || depthAt(s, c) != 1)
				bad(fn, "no return on holdingSystemMsgs() at the top level before parent->hide()")
			t = "if(!CNeutrinoApp::getInstance()->takeBouquetEdit(edit))return res;"
			tp = index(s, t)
			g = index(s, "if(g_bouquetManager)")
			gp = index(s, "CNeutrinoApp::SystemMsgHold hold;state=beDefault;leave_all=false;")
			if (tp == 0 || g == 0 || gp < tp + length(t) || gp > g || substr(s, gp - 1, 1) !~ /[;{}]/ || depthAt(s, gp) != 1)
				bad(fn, "the hold, state = beDefault; and leave_all = false; do not stand between the edit gate and if (g_bouquetManager) at the top level")
		}

		LN[1] = "CBEBouquetWidget::leaveNow"; LW[1] = "{if(state==beMoving)finishMoveBouquet();if(bouquetsChanged)saveChanges(false);}"
		LN[2] = "CBEChannelWidget::leaveNow"; LW[2] = "{if(state==beMoving)finishMoveChannel();}"
		for (e = 1; e <= 2; e++) {
			fn = LN[e]
			if (need(fn) && substr(F[fn], index(F[fn], "{")) != LW[e])
				bad(fn, "is not " LW[e])
		}

		RD[1] = "CMsgBox::exec";            RW[1] = WAITING "{result=getBackResult();res=menu_return::RETURN_EXIT_ALL;break;}"
		RD[2] = "CHintBox::exec";           RW[2] = WAITING "{res=messages_return::cancel_all;break;}"
		RD[3] = "CCTextInputDialog::exec";  RW[3] = WAITING "{res=menu_return::RETURN_EXIT_ALL;break;}"
		RD[4] = "CMenuWidget::exec";        RW[4] = WAITING "{retval=menu_return::RETURN_EXIT_ALL;break;}"
		RD[5] = "CHDDMenuHandler::showHint"; RW[5] = WAITING "break;"
		RD[6] = "CVolume::setVolume";       RW[6] = WAITING "break;"
		for (e = 1; e <= 6; e++) {
			fn = RD[e]
			if (!need(fn))
				continue
			s = F[fn]
			t = (e == 6) ? "g_RCInput->getMsgAbsoluteTimeout(" : "g_RCInput->getMsg"
			n = countOf(s, t)
			p = index(s, t)
			if (n != 1)
				bad(fn, n " reads where one was expected")
			else if (p <= length(RW[e]) + 1 || substr(s, p - length(RW[e]), length(RW[e])) != RW[e] ||
			    substr(s, p - length(RW[e]) - 1, 1) !~ /[;{}]/)
				bad(fn, "the read is not right behind " RW[e] " as a statement of its own")
		}

		fn = "CNeutrinoApp::handleMsg"
		if (fn in F) {
			s = F[fn]
			want = "if(held_msgs.active())return messages_return::handled;"
			split("showChannelList( CSleepTimerWidget", what, " ")
			for (e = 1; e <= 2; e++) {
				n = 0
				x = 0
				r = s
				split("", blk_seen)
				while ((p = index(r, what[e])) > 0) {
					n++
					o = openOf(s, x + p)
					if (!(o in blk_seen) && (o == 0 || substr(s, o + 1, length(want)) != want))
						bad(fn, "a block around " what[e] " does not start with " want)
					blk_seen[o] = 1
					x += p + length(what[e]) - 1
					r = substr(r, p + length(what[e]))
				}
				if (n == 0)
					bad(fn, "no " what[e])
			}
		}

		fn = "CMenuWidget::exec"
		if (fn in F) {
			s = F[fn]
			want = "if(fade&&retval!=menu_return::RETURN_EXIT_ALL&&fader.StartFadeOut()){"
			if (countOf(s, "StartFadeOut(") != 1 || countOf(s, want) != 1)
				bad(fn, "fades out other than in " want)
		}

		s = FT[BQ]
		if (countOf(s, "DisplayErrorMessage(") > 0)
			bad(BQ, "calls DisplayErrorMessage")
		if (countRe(s, "ShowMsg[(][^;]*NEUTRINO_ICON_ERROR") > 0)
			bad(BQ, "shows an error box with ShowMsg")
		n = countOf(s, "showError(")
		m = countRe(s, "if[(]([[:alnum:]_]+&&)?showError[(][^;]*[)][)]leave_all=true;")
		if (n != 2 || m != 2)
			bad(BQ, n " calls of showError, " m " of them in an if that sets leave_all; expected 2 and 2")
		fn = "CBEGlobals::mustLeave"
		if (need(fn)) {
			s = F[fn]
			want = "{if(CNeutrinoApp::getInstance()->systemMsgWaiting())leave_all=true;return leave_all;}"
			if (substr(s, index(s, "{")) != want)
				bad(fn, "is not " want)
		}
		for (k in F) {
			x = k
			sub(/^@dup /, "", x)
			if (FF[k] ~ /^src\/gui\/bedit\// && x ~ /::(mustLeave|showError)$/ && x !~ /^CBEGlobals::/)
				bad(x, "an editor has one of its own")
		}
		fn = "CBEGlobals::showError"
		if (need(fn)) {
			s = F[fn]
			want = "const bool leave=msgBox.exec()==menu_return::RETURN_EXIT_ALL;msgBox.hide();return leave;}"
			if (countRe(s, "exec[(]") != 1 || substr(s, length(s) - length(want) + 1) != want)
				bad(fn, "does not end in " want)
			if (index(s, "ShowMsg(") || index(s, "DisplayErrorMessage("))
				bad(fn, "shows a box of its own")
		}

		fn = "CInfoViewer::showFailure"
		if (need(fn)) {
			s = F[fn]
			t = "if(!configuration_fault||CNeutrinoApp::getInstance()->holdingSystemMsgs()){"
			p = index(s, t)
			c = (p > 0) ? closeOf(s, p + length(t) - 1) : 0
			b = (c > 0) ? substr(s, p + length(t), c - p - length(t) + 1) : ""
			x = index(s, "exec(")
			if (countOf(s, "configuration_fault") != 2 || countOf(s, t) != 1 || c == 0 ||
			    substr(s, p - 1, 1) !~ /[;{}]/ || depthAt(s, p) != 1 ||
			    index(b, "ShowHint(") == 0 || substr(b, length(b) - 7) != "return;}" || x < p)
				bad(fn, "the first use of configuration_fault, before the box, is not " t " at the top level with a block that shows the hint and ends in return;")
		}

		fn = "CMoviePlayerGui::PlayFileLoop"
		if (need(fn)) {
			s = F[fn]
			w = "while(playstate>=CMoviePlayerGui::PLAY){"
			t = "g_RCInput->getMsg(&msg,&data,10);bool file_ended=false;"
			k = "if(file_ended&&!CHeldMessages::toHold(msg,data)){" \
				"if(msg==NeutrinoMessages::ZAPTO||msg==NeutrinoMessages::LEAVE_ALL||(msg==NeutrinoMessages::SLEEPTIMER&&!data)){" \
				"if(msg!=NeutrinoMessages::ZAPTO)menu_ret=menu_return::RETURN_EXIT_ALL;playstate=CMoviePlayerGui::STOPPED;" \
				"keyPressed=CMoviePlayerGui::PLUGIN_PLAYSTATE_LEAVE_ALL;handing_over=true;ClearQueue();}" \
				"if(msg>=CRCInput::RC_Events&&msg!=CRCInput::RC_timeout&&msg!=CRCInput::RC_nokey)g_RCInput->putMsgBack(msg,data);" \
				"break;}showSubtitle(0);"
			z = "if(file_ended){ClearQueue();break;}"
			# the last branch of the handling; the end of the pass follows its block
			h = "else{if(CNeutrinoApp::getInstance()->handleMsg(msg,data)&messages_return::cancel_all){"
			wo = index(s, w)
			wc = (wo > 0) ? closeOf(s, wo + length(w) - 1) : 0
			p = index(s, t)
			q = (p > 0) ? index(substr(s, p), k) : 0
			q = (q > 0) ? p + q - 1 : 0
			e = (q > 0) ? index(substr(s, q + length(k)), z) : 0
			e = (e > 0) ? q + length(k) + e - 1 : 0
			if (countRe(s, "getMsg[[:alnum:]_]*[(]") != 1 || wo == 0 || wc == 0 || p < wo || p > wc ||
			    depthAt(s, p) != depthAt(s, wo) + 1)
				bad(fn, "not one read in the body of " w ", at its top level, followed by bool file_ended = false;")
			else if (q == 0)
				bad(fn, "the read is not followed by " k)
			else if (substr(s, q - 1, 1) !~ /[;}]/ || depthAt(s, q) != depthAt(s, wo) + 1)
				bad(fn, k " does not stand at the top level of the loop")
			else if (e == 0 || e > wc || countOf(s, z) != 1 || substr(s, e - 1, 1) !~ /[;}]/ ||
			    depthAt(s, e) != depthAt(s, wo) + 1)
				bad(fn, "no single " z " at the top level of the loop after the message is handled")
			else if (countOf(s, h) != 1 || (x = index(s, h)) < q || x > e || depthAt(s, x) != depthAt(s, wo) + 1 ||
			    closeOf(s, x + 4) + 1 != e)
				bad(fn, z " does not follow right after the block of the last branch of the handling, " h)
			else {
				# from the read to the handling of the message
				r = substr(s, p + length(t), q - p - length(t))
				if (countRe(";" r ";", "[^[:alnum:]_](break|continue|return|goto)[^[:alnum:]_]") > 0)
					bad(fn, "leaves the pass between the read and showSubtitle(0); other than for a message dropped once the file has ended")
				n = countOf(r, "at_eof=true;")
				m = countOf(r, "at_eof=true;file_ended=true;")
				x = countOf(r, "if(playstate==CMoviePlayerGui::STOPPED)at_eof=true;")
				if (m == 0 || n - x != m || countOf(s, "file_ended=") != m + 1)
					bad(fn, (n - x) " times at_eof = true; for the end of the file between the read and showSubtitle(0);, " m " of them right before file_ended = true;, " (countOf(s, "file_ended=") - 1) " times file_ended set; expected the same number, at least 1")
				# from the handling of the message to the end of the pass, where
				# only the continue of the screen saver for a key leaves the pass
				x = q + length(k)
				r = substr(s, x, e - x)
				n = 0
				for (i = x; i < e; i++) {
					c = (substr(s, i, 6) == "break;") ? "break" : ((substr(s, i, 9) == "continue;") ? "continue" : "")
					if (c != "" && substr(s, i - 1, 1) !~ /[[:alnum:]_]/ && leaves(s, i, wo + length(w) - 1, c))
						n++
				}
				if (countRe(";" r ";", "[^[:alnum:]_](return|goto)[^[:alnum:]_]") > 0 ||
				    n != countOf(r, "if(msg<=CRCInput::RC_MaxRC){g_RCInput->clearRCMsg();callInfoViewer();continue;}"))
					bad(fn, "leaves the pass between showSubtitle(0); and " z " other than after a key")
			}
		}

		nn = split("CNeutrinoApp::handleMsg CBEBouquetWidget::exec CBEChannelWidget::exec " \
			"CBEChannelSelectWidget::exec CBEBouquetWidget::leaveNow CBEChannelWidget::leaveNow " \
			"CBEGlobals::mustLeave CBEGlobals::showError CMsgBox::exec CHintBox::exec CCTextInputDialog::exec " \
			"CMenuWidget::exec CHDDMenuHandler::showHint CVolume::setVolume CInfoViewer::showFailure " \
			"CMoviePlayerGui::PlayFileLoop", NAMED, " ")
		for (i = 1; i <= nn; i++)
			if (("@dup " NAMED[i]) in F)
				bad(NAMED[i], "defined twice in the files read")
		exit (nbad > 0)
	}
' > "$tmp/findings" || {
	echo "the bouquet editors do not hold standby, shutdown and restart as they must:" >&2
	cat "$tmp/findings" >&2
	exit 1
}
echo "check-bedit-leave.sh: the bouquet editors close before standby, shutdown and restart"
