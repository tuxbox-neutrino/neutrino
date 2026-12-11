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
# carries (#ifdef ENABLE_GRAPHLCD and the like) survive this as words, each
# closed by an "@" of its own (markdirectives, continuation lines included),
# which no code holds once comments and literals are gone, so the scan below
# knows where each one ends. They hold no brace and only balanced
# parentheses, so they cannot move a balance; the scan below reads no
# keyword inside one, so "#if (A)" is no if statement to it, and counts the
# directives to tell whether a call stands inside one.
markdirectives() {
	awk '
		cont || /^[ \t]*#/ {
			cont = /\\[ \t]*$/
			if (!cont) $0 = $0 " @"
		}
		{ print }
	'
}
flatten() { tr '\n' ' ' | tr -s '[:space:]' ' '; }

RUNFLAT=$(printf '%s\n' "$RUNBODY" | markdirectives | flatten)

# For one function body and one name inside it, one line: the position of the name's
# first occurrence (0 if it is not there at all; a space before the parenthesis or
# comma that ends the name is let through, as this source writes some of its calls
# with one), a tab, what stands between that
# function's own opening brace and the name that is not a bare, always-run block, a
# tab, and how many #if, #ifdef and #ifndef stand open at the name. Empty after the
# first tab and 0 after the second, with a nonzero position, is the only reading this
# accepts.
#
# In that count a conditional counts whatever its condition, "#if 1" no less
# than "#ifdef ENABLE_GRAPHLCD": none of these calls is meant to depend on the
# preprocessor or on the configuration of a build.
#
# Inside the body, a branch that a condition of just 0 or just 1 rules out, any
# branch behind an #if 1 or an #elif 1 among them, is blanked before anything else
# reads it, the preprocessor lines inside it as well: no build compiles it.
# body_of() has cut the body out before that, from the text in which, of these
# branches, only those an #if 0 opens are blank already (blank-if0.awk): a brace
# that another of them alone holds, under an #elif 0 or behind an #if 1 or an
# #elif 1, still moves where the body ends.
#
# What a keyword governs is read through the conditionals between, in each reading
# of them: the statement an if, for, while, switch, catch or do governs, and an else
# that follows an if's statement. In a reading each conditional takes one of its
# branches, or none where it has no #else, and a condition that is just 0 or just 1
# is taken at its word. A keyword counts as far as its furthest reading reaches. The
# conditionals are read apart from each other, two on the same macro as well, so a
# reading no build compiles can have the scan refuse a call that does run.
#
# A statement ends with its block, with the statement a for, while or switch
# governs, with the statement an if governs or, in a reading in which an else
# follows that, with the statement of the else, and otherwise, a do aside, with
# the first semicolon that no parenthesis or brace holds, or before the
# parenthesis or brace that closes around it where that comes first. A do ends
# with the semicolon of its tail, a while with its head in parentheses and a
# semicolon right behind that, in each reading in which such a tail follows its
# body, and in no other. A while that anything else follows is not taken for a
# tail, and a while loop with an empty statement cannot be told from one: where
# it follows the body of a do, as in a reading no build compiles, the do is
# taken to end with it. Where the statement a keyword governs ends differently
# from one reading to another, each of these ends counts, and an else is looked
# for behind every one. Where it ends in some readings and not in others, an
# else in those others is not looked for, and a keyword whose statement ends in
# no reading, such as one whose statement is a do with its while hidden in a
# macro, is taken to govern all of the body behind it. Only where a statement
# starts, where an else may follow it and where the while of a do stands are
# read in readings.
# The end of a statement, the brace or parenthesis that closes another and the
# head of a keyword are read off the text as it stands, all branches of a
# conditional in one, so a construct whose braces, parentheses or semicolons
# differ from one branch to the next can be read as no build compiles it, and so
# can one in which two or more branches of a conditional each close, or each
# open, a brace or parenthesis whose partner stands outside them: with such
# branches in the head of a while, a tail can be missed and a while that is no
# tail taken for one. A keyword that a preprocessor line separates from its
# opening parenthesis is taken to govern all of the body behind it, so every
# call there is refused; a preprocessor line inside the parentheses is read as
# part of the head. A label is not told apart from the statement behind it: a
# statement with a label in front is taken to end as one that no keyword heads,
# whatever keyword heads it, so a keyword around it can be read to end before or
# after where it does, and an else to belong to an if other than its own.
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

		# one past the "@" that ends the preprocessor line whose "#" stands
		# at i
		function dirend(i) {
			while (i <= n && substr(s, i, 1) != "@") i++
			return i + 1
		}

		# the word of that line: if, ifdef, else, endif and the like
		function dirword(i,    j, k) {
			j = skipspace(i + 1)
			k = j
			while (k <= n && substr(s, k, 1) ~ /[a-z]/) k++
			return substr(s, j, k - j)
		}

		# what stands behind that word, without the spaces around it
		function dircond(i,    j) {
			j = skipspace(i + 1)
			while (j <= n && substr(s, j, 1) ~ /[a-z]/) j++
			j = skipspace(j)
			return substr(s, j, backspace(dirend(i) - 2) - j + 1)
		}

		# the "#" of the next #elif, #else or #endif of the conditional i
		# stands in
		function nextarm(i,    d, w) {
			d = 0
			for (; i <= n; i++) {
				if (substr(s, i, 1) != "#") continue
				w = dirword(i)
				if (d == 0 && (w == "elif" || w == "else" || w == "endif")) return i
				if (w == "if" || w == "ifdef" || w == "ifndef") d++
				else if (w == "endif") d--
				i = dirend(i) - 1
			}
			return n + 1
		}

		# one past the #endif that closes the conditional i stands in
		function pastendif(i) {
			i = nextarm(i)
			while (i <= n && dirword(i) != "endif") i = nextarm(dirend(i))
			return i <= n ? dirend(i) : n + 1
		}

		# Every branch that a condition of just 0 rules out, or one of
		# just 1 in front of it, turned into spaces, preprocessor lines
		# inside it included; the lines that open and end it stay.
		function blankdead(    i, a, w, c, one, b, e, t) {
			for (i = 1; i <= n; i++) {
				if (substr(s, i, 1) != "#") continue
				w = dirword(i)
				if (w == "if" || w == "ifdef" || w == "ifndef") {
					one = 0
					for (a = i; a <= n && dirword(a) != "endif"; a = nextarm(dirend(a))) {
						w = dirword(a)
						c = (w == "if" || w == "elif") ? dircond(a) : ""
						if (one || c == "0") {
							b = dirend(a)
							e = nextarm(b)
							t = substr(s, b, e - b)
							gsub(/[^ ]/, " ", t)
							s = substr(s, 1, b - 1) t substr(s, e)
						}
						if (c == "1") one = 1
					}
				}
				i = dirend(i) - 1
			}
		}

		# Where code goes on behind the preprocessor line at i, one place
		# for each reading, each behind a space. Behind an #else or #elif,
		# which a reading meets at the end of the branch in front of them,
		# past the #endif, since a build that took that branch leaves
		# theirs out. Behind a line that opens a conditional, into each of
		# its branches, and past its #endif where it has no #else: a branch
		# whose condition is just 0 is never taken, and one whose condition
		# is just 1 is taken whenever no branch in front of it is, so that
		# no reading goes on into a branch behind it or past the #endif.
		# Behind any other line, an #endif among them, right behind the
		# line.
		function conts(i,    w, a, c, out) {
			w = dirword(i)
			if (w == "else" || w == "elif") return " " pastendif(dirend(i))
			if (w != "if" && w != "ifdef" && w != "ifndef") return " " dirend(i)
			out = ""
			for (a = i; a <= n; a = nextarm(dirend(a))) {
				w = dirword(a)
				if (w == "else" || w == "endif") return out " " dirend(a)
				c = (w == "if" || w == "elif") ? dircond(a) : ""
				if (c != "0") out = out " " dirend(a)
				if (c == "1") return out
			}
			return out " " (n + 1)
		}

		# Into at[], every place where code can follow i: past the
		# preprocessor lines from i on, in each reading of them (conts).
		function reach(i,    work) {
			split("", seen)
			split("", at)
			work = " " i
			while (match(work, /[0-9]+/)) {
				i = skipspace(substr(work, RSTART, RLENGTH) + 0)
				work = substr(work, RSTART + RLENGTH)
				if (i in seen) continue
				seen[i] = 1
				if (substr(s, i, 1) == "#") work = work conts(i)
				else at[i] = 1
			}
		}

		function isword(p, w) {
			return substr(s, p, length(w)) == w && substr(s, p + length(w), 1) !~ /[A-Za-z0-9_]/
		}

		# One past the first semicolon from p on that no parenthesis or
		# brace opened from p on holds, read past preprocessor lines. Where
		# a parenthesis or brace that was open at p closes first, its
		# place; the end of the body where there is neither.
		function semi(p,    d, c) {
			d = 0
			for (; p <= n; p++) {
				c = substr(s, p, 1)
				if (c == "#") p = dirend(p) - 1
				else if (c == "(" || c == "{") d++
				else if (c == ")" || c == "}") { if (d == 0) return p; d-- }
				else if (c == ";" && d == 0) return p + 1
			}
			return n + 1
		}

		# one past the end of the statement or block that starts at p; 0
		# where none can start, at a "}", at an "else" or past the body
		function stmtat(p,    c, e) {
			c = substr(s, p, 1)
			if (c == "" || c == "}" || isword(p, "else")) return 0
			if (c == "{") { e = closebrace(p); return e ? e + 1 : n + 1 }
			return semi(p)
		}

		# Into ends[], every end the statement that follows i has in some
		# reading (reach); for one a keyword starts, every end the keyword
		# pass below has put into stmtlist[] for it. A reading in which it
		# would start where none can (stmtat) is no reading of a build that
		# compiles, and is left out.
		function stmtends(i,    p, q, k, c) {
			reach(i)
			split("", ends)
			for (p in at) {
				if (p in stmtlist) {
					c = split(stmtlist[p], parts, " ")
					for (k = 1; k <= c; k++) ends[parts[k] + 0] = 1
					continue
				}
				q = stmtat(p + 0)
				if (q) ends[q] = 1
			}
		}

		# list with the ends in ends[] put behind it, each behind a space;
		# the end of the body where there is none
		function addends(list,    p, k) {
			k = 0
			for (p in ends) { list = list " " p; k++ }
			return k ? list : list " " (n + 1)
		}

		# the furthest of the ends in a list
		function listmax(list,    c, k, e) {
			c = split(list, parts, " ")
			e = 0
			for (k = 1; k <= c; k++) if (parts[k] + 0 > e) e = parts[k] + 0
			return e
		}

		# For the word while at p: one past a semicolon that follows the
		# parenthesis closeparen() gives for the opening one behind the
		# word, with nothing but spaces between the word and the opening
		# one and between the one closeparen() gives and the semicolon; 0
		# otherwise. closeparen() counts the parentheses of all branches of
		# a conditional alike, so the one it gives need not be the one that
		# closes the head in a build.
		function tailend(p,    k, c) {
			k = skipspace(p + 5)
			if (substr(s, k, 1) != "(") return 0
			c = closeparen(k)
			if (c == 0) return 0
			k = skipspace(c + 1)
			return substr(s, k, 1) == ";" ? k + 1 : 0
		}

		# For each end in a list and each place where code can follow it
		# (reach): where the word while stands there, the end tailend()
		# gives for it, taken as the end of a do whose body ends there. A
		# place where anything else stands, or for which tailend() gives
		# 0, adds nothing; the header says what this means for a do.
		function semis(list,    c, k, q, e, out) {
			c = split(list, parts, " ")
			out = ""
			for (k = 1; k <= c; k++) {
				reach(parts[k] + 0)
				for (q in at) {
					if (!isword(q + 0, "while")) continue
					e = tailend(q + 0)
					if (e) out = out " " e
				}
			}
			return out
		}

		# Every end the statement of the if whose head ends at i has, as a
		# list: those of the statement it governs behind which a reading
		# goes on with something other than an else, and those of the
		# statement of every else that can follow one of them; the end of
		# the body where there is none
		function ifends(i,    p, q, list, alone) {
			stmtends(i)
			list = ""
			split("", elses)
			for (p in ends) {
				reach(p + 0)
				alone = 0
				for (q in at) {
					if (isword(q + 0, "else")) elses[q] = 1
					else alone = 1
				}
				if (alone) list = list " " p
			}
			for (q in elses) {
				stmtends(q + 4)
				list = addends(list)
			}
			return list != "" ? list : " " (n + 1)
		}

		function add(kind, from, to) {
			count++
			ckind[count] = kind
			cstart[count] = from
			cend[count] = to
		}

		# the first place the name stands, written with or without a space
		# before its last character; flatten leaves no more than one
		function find(a,    p, q) {
			p = index(s, a)
			q = index(s, substr(a, 1, length(a) - 1) " " substr(a, length(a)))
			return (p == 0 || (q != 0 && q < p)) ? q : p
		}

		{
			s = $0; n = length(s)
			blankdead()

			pos = find(anchor)
			if (pos == 0) { print "0\t\t0"; exit }

			# The conditionals standing open at the name: each directive is
			# a "#", maybe spaces, and its word.
			open = 0
			for (i = 1; i < pos; i++) {
				if (substr(s, i, 1) != "#") continue
				w = dirword(i)
				if (w == "if" || w == "ifdef" || w == "ifndef") open++
				else if (w == "endif") open--
			}

			count = 0

			# Every keyword that heads a controlled part of its own, first
			# collected, then read from the last to the first, so that every
			# end a statement an inner one starts can have is in stmtlist[]
			# before the keyword around it asks for it (stmtends).
			nk = 0
			for (i = 1; i <= n; i++) {
				# a preprocessor line is read whole: "#if (A)" heads no
				# statement
				if (substr(s, i, 1) == "#") { i = dirend(i) - 1; continue }
				if (substr(s, i, 1) !~ /[A-Za-z_]/) continue
				# a word, not the tail of an identifier
				if (i > 1 && substr(s, i - 1, 1) ~ /[A-Za-z0-9_]/) continue
				j = i
				while (j <= n && substr(s, j, 1) ~ /[A-Za-z0-9_]/) j++
				w = substr(s, i, j - i)

				if (w == "do") { nk++; kw[nk] = w; kat[nk] = i; khead[nk] = j; kend[nk] = 0; continue }
				if (w != "if" && w != "for" && w != "while" && w != "switch" && w != "catch")
					continue

				k = skipspace(j)
				# a preprocessor line in front of the parenthesis: the head
				# is not read, and the keyword governs all of the body
				# behind it
				if (substr(s, k, 1) == "#") { nk++; kw[nk] = w; kat[nk] = i; khead[nk] = j; kend[nk] = n + 1; continue }
				if (substr(s, k, 1) != "(") continue

				c = closeparen(k)
				if (c == 0) continue

				nk++; kw[nk] = w; kat[nk] = i; khead[nk] = c + 1; kend[nk] = 0
			}
			split("", stmtlist)
			for (m = nk; m >= 1; m--) {
				if (kend[m]) list = " " kend[m]
				else if (kw[m] == "if") list = ifends(khead[m])
				else { stmtends(khead[m]); list = addends("") }
				# the keyword governs as far as the furthest of them
				kend[m] = listmax(list)
				# a do statement ends at the ends semis() gives for the
				# ends of its body
				if (kw[m] == "do") list = semis(list)
				stmtlist[kat[m]] = list
			}
			for (m = 1; m <= nk; m++) add(kw[m], khead[m], kend[m])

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
					# behind a statement, a brace or a preprocessor line
					# the brace is taken to open a bare block. What a
					# keyword in front of that line governs, the pass
					# above has accounted for; any other head in front
					# of it, that of a lambda or an initializer among them,
					# is not told apart from the end of a statement
					if (w == "" && (c == ";" || c == "{" || c == "}" || c == "@")) continue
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
