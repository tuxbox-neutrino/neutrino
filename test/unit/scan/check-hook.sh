#!/bin/sh
# The publish hook lives in an object that cannot be linked into the test
# binary, so no case can reach it. Its position is checked as text instead:
# every branch below it returns early or frees the payload, so a later edit
# that moves the call down would drop events with nothing failing.
set -e
FILE="$1"

HERE=`dirname "$0"`
BLANK="$HERE/blank-if0.awk"
[ -r "$BLANK" ] || { echo "check-hook.sh: cannot read $BLANK" >&2; exit 1; }

WANT="coreapi::publishFromMessage(_msg, data);"

# Read once, here, and every check below reads what this leaves rather than the
# file itself: comments blanked (one scan rather than a pass per form, because
# whichever of a comment opener and a quote comes first swallows the other, and
# two passes get that backwards), then #if 0 blanked behind them, both keeping
# one output line per input line so the numbers still match.
uncommented() {
	awk '
		BEGIN { sq = sprintf("%c", 39) }
		{
			line = $0; out = ""; n = length(line); i = 1
			while (i <= n) {
				c = substr(line, i, 1)
				d = substr(line, i, 2)
				if (inblock) {
					if (d == "*/") { inblock = 0; i += 2 } else { i++ }
					continue
				}
				if (instr) {
					if (c == "\\") { i += 2; continue }
					if (c == q) instr = 0
					i++
					continue
				}
				if (d == "//") break
				if (d == "/*") { inblock = 1; i += 2; continue }
				if (c == "\"" || c == sq) { instr = 1; q = c; i++; continue }
				out = out c
				i++
			}
			# a literal does not span lines, a block comment does
			instr = 0
			print out
		}
	' "$1"
}

CODE=$(uncommented "$FILE" | awk -f "$HERE/blank-if0.awk")

# The call has to run on every message that is not kept for later, so it stands
# in the body of handleMsg itself, not inside a branch of anything, and nothing
# in front of it may leave the function or free the payload: a return or a
# delete above it is a message that never reaches the bus. Statements that do
# neither may stand in front of it.
#
# One early return is let through, the one under
# "if (held_msgs.hold(_msg, data))": a held message is not dropped, it comes
# back through handleMsg once the hold is let go, and is published then.
# Publishing it on the first pass would announce a change of mode that has not
# run yet, which is why that check comes first.
HOLD="if (held_msgs.hold(_msg, data))"

VERDICT=$(printf '%s\n' "$CODE" | awk -v want="$WANT" -v hold="$HOLD" '
	function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t]+$/, "", s); return s }
	# read to the end rather than leaving early, so printf on the other side
	# of the pipe never writes into a closed one
	done { next }
	/^int CNeutrinoApp::handleMsg\(.*\)[ \t]*$/ { sig = 1; next }
	!sig { next }
	{
		line = trim($0)
		if (!open) {
			if (line == "") next
			if (line != "{") { res = "nobody"; done = 1; next }
			open = 1; depth = 1; prev = "{"; next
		}
		at = depth
		n = gsub(/\{/, "{", line); m = gsub(/\}/, "}", line)
		depth += n - m
		if (depth <= 0) { res = "missing"; done = 1; next }
		if (line == "") next
		before = prev; prev = line

		if (line == want) {
			# at the depth of the body itself, and not the one statement of an if,
			# else, for or while written without braces: the line before it
			# has to end a statement or a block
			res = (at == 1 && before ~ /[;{}]$/) ? "ok" : "nested\t" NR "\t" line
			done = 1
			next
		}

		# the statement the hold check governs, one line or one block
		if (inhold) {
			if (holddepth == 0 && at == 1 && line == "{") { holddepth = 1; next }
			if (holddepth) { if (depth <= 1) inhold = holddepth = 0; next }
			inhold = 0
			next
		}
		if (at == 1 && line == hold) { inhold = 1; next }
		if (at == 1 && line == hold " {") { inhold = 1; holddepth = 1; next }

		if (line ~ /(^|[^A-Za-z0-9_])(return|delete|goto)([^A-Za-z0-9_]|$)/) {
			res = "early\t" NR "\t" line
			done = 1
			next
		}
	}
	END { print sig ? (res == "" ? "missing" : res) : "nosig" }
')

case "$VERDICT" in
ok) ;;
nosig|nobody)
	echo "no CNeutrinoApp::handleMsg definition on a line of its own in $FILE" >&2
	exit 1 ;;
missing)
	echo "CNeutrinoApp::handleMsg does not call the publish hook:" >&2
	echo "  want: $WANT" >&2
	exit 1 ;;
nested*)
	echo "the publish hook in CNeutrinoApp::handleMsg stands inside a branch, so not every message reaches it:" >&2
	printf '%s\n' "$VERDICT" | awk -F'\t' -v f="$FILE" '{ print "  " f ":" $2 ": " $3 }' >&2
	exit 1 ;;
early*)
	echo "CNeutrinoApp::handleMsg can leave or free the payload before the publish hook:" >&2
	printf '%s\n' "$VERDICT" | awk -F'\t' -v f="$FILE" '{ print "  " f ":" $2 ": " $3 }' >&2
	echo "  want: $WANT ahead of every return, delete and goto but the one under $HOLD" >&2
	exit 1 ;;
*)
	echo "check-hook.sh: unexpected verdict: $VERDICT" >&2
	exit 1 ;;
esac

# The install calls and the registration below them cannot be linked either, and they
# have to run before the threads below them, so their order is checked as text.
#
# The registration is here and not left to a case because nothing at run time can miss
# it: a section with no applier is a setting nothing has to be told about, so a
# forgotten registration and a section that has nothing to apply are the same silence.
#
# Presence and line order alone used to be all that was checked, which a dead wrapper
# around any of these calls satisfies word for word. What is checked below is not a
# line number but a position inside the one function each call belongs to
# (CNeutrinoApp::run, brace balanced off its own signature the
# same way check-legacy-bodygate.sh isolates serve()): nothing may stand between that
# function's own opening brace and a call except a bare, always-run block. A for, a
# while, a switch with no matching case, a do, a catch, a lambda body nothing calls or
# a block behind a label all read, to a scan that only looks for the call's own text,
# exactly like a bare statement, and all are refused. Scoping the scan to one function
# this way also catches a call moved into a function CNeutrinoApp::run does not reach.
#
# Because none of the calls below are ever meant to sit inside a branch of anything,
# not even an if is let through here the way check-legacy-bodygate.sh lets one through
# around its own gate, which is why "if (0)" around a call here is caught. What this
# still cannot see is a call folded into an operand a boolean short-circuit never
# evaluates, or a ternary whose condition never takes the arm naming the call: neither
# needs an enclosing construct this is built on. Catching that would need a case that
# runs CNeutrinoApp::run for real, and it cannot be linked into this test binary,
# which is the reason this file exists at all.
#
# Nor may a call stand inside an #if, #ifdef or #ifndef. A build that leaves that
# block out compiles CNeutrinoApp::run without the call and starts the web server all
# the same, and nothing in the builds that keep the block goes red.
#
# Every install call is named here by hand, in the order CNeutrinoApp::run makes
# them, so a seam added there with nothing in this list is a wiring this scan walks
# straight past.
WIRING="
	coreapi::installRealChannelSource
	coreapi::installRealEpgSource
	coreapi::installRealTimerSource
	coreapi::installRealCommandSink
	coreapi::installRealSystemSource
	coreapi::installRealTunerSource
	coreapi::installRealPictureSource
	coreapi::installRealInputDevice
	coreapi::installRealScreenshotSource
	coreapi::installRealKeySource
	coreapi::installRealLogoSource
	coreapi::installRealPluginSource
	coreapi::installRealRecordingSource
	coreapi::installRealEventSink
	coreapi::installRealSettingsSource
	coreapi::websources::installRealSource
	coreapi::shares::installRealSource
	coreapi::installRealLocaleSource
	coreapi::installRealRecordingSafetySource
	registerSettingsAppliers
	installVideoSettingChoices
	installOsdResolutionSource
	httpd::installNhttpdServerControl
	httpd::installNhttpdConfigReload
"
# The web server is started from the same object and is out of reach of a case for the
# same reason. What a case cannot see at all is a start that was deleted: the program
# would come up with no web server and nothing anywhere would be red, because every
# case here drives the layer directly. So its presence is checked as text, and its
# position with it: every seam above has to be installed in front of it, since a
# request the server takes reads them.
#
# The server is nhttpd on a thread of its own, named here by the function that thread
# runs. It is not stopped on the way out: CNeutrinoApp::ExitRun ends the program with
# it running, so there is no stop call to look for there.
WEB_START="nhttpd_main_thread,"

# The call that leaves the box with a configuration is the same kind of thing
# and has the same hole: it carries an upgraded box's credential over and
# writes a first password where there is nothing to carry, and a deleted call
# would leave every box with no file answering nothing that needs a password,
# with no case anywhere going red. It has to stand in front of the read, since
# on the start where it writes, the file being read is the one it wrote.
WEB_MIGRATE="httpd::ensureConfigFile("
WEB_LOAD="httpd::load("

# The body of the one function named by the pattern given, brace balanced on
# $CODE (comments and #if 0 already gone, one line kept per input line), the
# same way check-legacy-bodygate.sh isolates serve() and
# check-server-credentials.sh isolates credentialsOf().
body_of() {
	printf '%s\n' "$CODE" | awk -v pat="$1" '
		found == 0 && $0 ~ pat { found = 1 }
		found == 1 {
			print
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") depth++
				else if (c == "}") { depth--; if (depth == 0) exit }
			}
		}
	'
}

RUNBODY=$(body_of '^int CNeutrinoApp::run[(].*[)][ \t]*$')
[ -n "$RUNBODY" ] || { echo "no CNeutrinoApp::run definition found in $FILE" >&2; exit 1; }

# Runs of whitespace collapsed to one space and each body joined onto one
# line, so a call split across lines, or reflowed onto a different one, reads
# the same as one written on a single line. The preprocessor lines a body
# carries (#ifdef ENABLE_GRAPHLCD and the like) survive this as words. They
# hold no brace and only balanced parentheses, so they cannot move a balance;
# the scan below skips a directive's own word, so "#if (A)" is no if
# statement to it, and counts the directives to tell whether a call stands
# inside one.
flatten() { tr '\n' ' ' | tr -s '[:space:]' ' '; }

RUNFLAT=$(printf '%s\n' "$RUNBODY" | flatten)

# For one function body and one name inside it, one line: the position of the name's
# first occurrence (0 if it is not there at all), a tab, what stands between that
# function's own opening brace and the name that is not a bare, always-run block, a
# tab, and how many #if, #ifdef and #ifndef stand open at the name. Empty after the
# first tab and 0 after the second, with a nonzero position, is the only reading this
# accepts.
#
# A conditional counts whatever its condition: telling "#if 1" from
# "#ifdef ENABLE_GRAPHLCD" would take the preprocessor and the configuration of a
# build, and none of these calls is meant to depend on either.
#
# The construct scan is the one check-legacy-bodygate.sh already runs against serve(),
# with one difference: there the assignment is meant to sit inside an if or its else,
# so those two are let through. None of the calls this file asks about are meant to sit
# inside anything at all, so an if counts here exactly like a for.
reachable() {
	flat="$1"; anchor="$2"
	printf '%s' "$flat" | awk -v anchor="$anchor" '
		function skipspace(i) { while (substr(s, i, 1) == " ") i++; return i }
		function backspace(i) { while (i >= 1 && substr(s, i, 1) == " ") i--; return i }

		# the identifier ending at i, empty where there is none
		function wordat(i,    j) {
			if (i < 1 || substr(s, i, 1) !~ /[A-Za-z0-9_]/) return ""
			j = i
			while (j >= 1 && substr(s, j, 1) ~ /[A-Za-z0-9_]/) j--
			return substr(s, j + 1, i - j)
		}

		function closeparen(i,    d, c) {
			d = 0
			while (i <= n) {
				c = substr(s, i, 1)
				if (c == "(") d++
				else if (c == ")") { d--; if (d == 0) return i }
				i++
			}
			return 0
		}

		function openparen(i,    d, c) {
			d = 0
			while (i >= 1) {
				c = substr(s, i, 1)
				if (c == ")") d++
				else if (c == "(") { d--; if (d == 0) return i }
				i--
			}
			return 0
		}

		function closebrace(i,    d, c) {
			d = 0
			while (i <= n) {
				c = substr(s, i, 1)
				if (c == "{") d++
				else if (c == "}") { d--; if (d == 0) return i }
				i++
			}
			return 0
		}

		# the end of the statement or block starting at i, one past its last
		# character
		function branchend(i,    e) {
			i = skipspace(i)
			if (substr(s, i, 1) == "{") { e = closebrace(i); return e ? e + 1 : n + 1 }
			while (i <= n && substr(s, i, 1) != ";") i++
			return i + 1
		}

		function add(kind, from, to) {
			count++
			ckind[count] = kind
			cstart[count] = from
			cend[count] = to
		}

		{
			s = $0; n = length(s)

			pos = index(s, anchor)
			if (pos == 0) { print "0\t\t0"; exit }

			# The conditionals standing open at the name: each directive is
			# a "#", maybe spaces, and its word.
			open = 0
			for (i = 1; i < pos; i++) {
				if (substr(s, i, 1) != "#") continue
				j = skipspace(i + 1)
				k = j
				while (k <= n && substr(s, k, 1) ~ /[a-z]/) k++
				w = substr(s, j, k - j)
				if (w == "if" || w == "ifdef" || w == "ifndef") open++
				else if (w == "endif") open--
			}

			count = 0

			# Every keyword that heads a controlled part of its own.
			for (i = 1; i <= n; i++) {
				if (substr(s, i, 1) !~ /[A-Za-z_]/) continue
				# a word, not the tail of an identifier
				if (i > 1 && substr(s, i - 1, 1) ~ /[A-Za-z0-9_]/) continue
				# the word of a directive: "#if (A)" heads no statement
				if (i > 1 && substr(s, backspace(i - 1), 1) == "#") continue
				j = i
				while (j <= n && substr(s, j, 1) ~ /[A-Za-z0-9_]/) j++
				w = substr(s, i, j - i)

				if (w == "do") { add("do", j, branchend(j)); continue }
				if (w != "if" && w != "for" && w != "while" && w != "switch" && w != "catch")
					continue

				k = skipspace(j)
				if (substr(s, k, 1) != "(") continue

				c = closeparen(k)
				if (c == 0) continue

				e = branchend(c + 1)
				if (w == "if") {
					f = skipspace(e)
					if (substr(s, f, 4) == "else" && substr(s, f + 4, 1) !~ /[A-Za-z0-9_]/)
						e = branchend(f + 4)
				}
				add(w, c + 1, e)
			}

			# Blocks the pass above did not account for: a lambda body, a
			# block handed to something as an argument, a braced initializer,
			# a block behind a label. A bare compound statement is left
			# alone, because it cannot decide whether what is inside it runs.
			first = index(s, "{")
			for (i = 1; i <= n; i++) {
				if (substr(s, i, 1) != "{") continue
				if (i == first) continue
				k = backspace(i - 1)
				if (k < 1) continue
				c = substr(s, k, 1)
				if (c == ")") {
					p = openparen(k)
					w = (p > 1) ? wordat(backspace(p - 1)) : ""
					if (w == "if" || w == "for" || w == "while" || w == "switch" || w == "catch")
						continue
				} else {
					w = wordat(k)
					if (w == "else" || w == "do" || w == "try") continue
					if (w == "" && (c == ";" || c == "{" || c == "}")) continue
				}
				e = closebrace(i)
				add("block", i, e ? e + 1 : n + 1)
			}

			bad = ""
			for (m = 1; m <= count; m++) {
				if (pos < cstart[m] || pos >= cend[m]) continue
				bad = bad (bad == "" ? "" : ",") ckind[m]
			}
			print pos "\t" bad "\t" open
		}
	'
}

result=$(reachable "$RUNFLAT" "$WEB_START")
wline=$(printf '%s\n' "$result" | cut -f1)
wbad=$(printf '%s\n' "$result" | cut -f2)
wif=$(printf '%s\n' "$result" | cut -f3)
[ "$wline" -ne 0 ] || { echo "nothing starts the web server in $FILE" >&2; exit 1; }
[ -z "$wbad" ] || {
	echo "the web server's start in $FILE is enclosed by a $wbad the source never enters: it is never started" >&2
	exit 1
}
[ "$wif" -eq 0 ] || {
	echo "the web server's start in $FILE stands inside an #if, #ifdef or #ifndef: a build that leaves that block out never starts it" >&2
	exit 1
}

for name in $WIRING; do
	result=$(reachable "$RUNFLAT" "$name(")
	iline=$(printf '%s\n' "$result" | cut -f1)
	ibad=$(printf '%s\n' "$result" | cut -f2)
	iif=$(printf '%s\n' "$result" | cut -f3)

	[ "$iline" -ne 0 ] || { echo "no $name(...); reachable in CNeutrinoApp::run in $FILE" >&2; exit 1; }
	[ -z "$ibad" ] || {
		echo "$name(...); in CNeutrinoApp::run in $FILE is enclosed by a $ibad the source never enters: the call stays in the file and never runs" >&2
		exit 1
	}
	[ "$iif" -eq 0 ] || {
		echo "$name(...); in CNeutrinoApp::run in $FILE stands inside an #if, #ifdef or #ifndef: a build that leaves that block out starts the web server without it" >&2
		exit 1
	}

	[ "$iline" -lt "$wline" ] || {
		echo "$name(...); is reachable after the web server's start in $FILE, not before it" >&2
		exit 1
	}
done

result=$(reachable "$RUNFLAT" "$WEB_MIGRATE")
mline=$(printf '%s\n' "$result" | cut -f1)
mbad=$(printf '%s\n' "$result" | cut -f2)
mif=$(printf '%s\n' "$result" | cut -f3)
[ "$mline" -ne 0 ] || { echo "nothing migrates the old server's configuration in $FILE" >&2; exit 1; }
[ -z "$mbad" ] || {
	echo "the migration in $FILE is enclosed by a $mbad the source never enters: it never runs" >&2
	exit 1
}
[ "$mif" -eq 0 ] || {
	echo "the migration in $FILE stands inside an #if, #ifdef or #ifndef: a build that leaves that block out never runs it" >&2
	exit 1
}

result=$(reachable "$RUNFLAT" "$WEB_LOAD")
lline=$(printf '%s\n' "$result" | cut -f1)
lbad=$(printf '%s\n' "$result" | cut -f2)
lif=$(printf '%s\n' "$result" | cut -f3)
[ "$lline" -ne 0 ] || { echo "nothing reads the new web server's configuration in $FILE" >&2; exit 1; }
[ -z "$lbad" ] || {
	echo "the read of the new web server's configuration in $FILE is enclosed by a $lbad the source never enters: it never runs" >&2
	exit 1
}
[ "$lif" -eq 0 ] || {
	echo "the read of the new web server's configuration in $FILE stands inside an #if, #ifdef or #ifndef: a build that leaves that block out never reads it" >&2
	exit 1
}

[ "$mline" -lt "$lline" ] || {
	echo "the migration is reachable after the read in $FILE, not before it" >&2
	exit 1
}

exit 0
