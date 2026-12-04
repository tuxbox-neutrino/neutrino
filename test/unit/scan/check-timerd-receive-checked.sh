#!/bin/sh
# The timer daemon reads each request from a socket, and it may act only on what
# arrived: a request cut short leaves the rest of its buffer unset, old stack
# contents that can name another timer or another time. In timerd_parse_command:
#  1. each mention of receive_data is a read, however it is qualified or
#     spaced, and a line reads at most one request;
#  2. every read is the whole condition of an if that refuses: the line is
#     if (!CBasicServer::receive_data(...)) and nothing else;
#  3. the next line that is not blank is break; and nothing else;
#  4. no switch and no loop opens between the label of the command and the
#     read, so that break ends the command, without acting and without an
#     answer. Only where a timer is added may a read stand in one switch, the
#     one over the kind of timer: break ends that switch, and the answer 0,
#     "not made", follows. No other switch and no loop opens there;
#  5. each command reads as often as it has parts to read, and no other command
#     reads here: a read that went missing holds nothing;
#  6. no read stands under #if, #ifdef or #ifndef, which a build can leave out;
#  7. each case label ends on the line it starts on, and each command label
#     stands directly in the switch over rmsg.cmd, not in a block inside it.
# Rule 4 reads ahead only: once a switch or a loop has opened in a command, it
# holds for every later read of that command. Rule 7 counts braces, so a loop
# without braces whose body is a command label goes unseen. The test binary
# does not link the daemon's command parser, so make check in test/unit reads
# it as text, with and without MCP. Registering for events and dropping such a
# registration are read by the event server, which this does not check.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-timerd-receive-checked.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/timerd/timerd.cpp
for f in "$SRC/$F" "$HERE/strip-comments.awk" "$HERE/blank-if0.awk"; do
	[ -r "$f" ] || { echo "check-timerd-receive-checked.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" > "$tmp/timerd"

# The reads each command makes: the header of a new timer and one part for
# each kind of timer that has one, the header of a change and the directory of
# a recording, and one request for each of the others.
READS="CMD_ADDTIMER=7 CMD_MODIFYTIMER=2 CMD_GETTIMER=1 CMD_RESCHEDULETIMER=1 \
	CMD_REMOVETIMER=1 CMD_STOPTIMER=1 CMD_SETAPID=1 CMD_SETRECSAFETY=1"

awk -v want="$READS" '
	# how often re matches in t; a character that ends one match may start
	# the next, as the bounds of a word do
	function count(t, re,    k) {
		k = 0
		while (match(t, re)) {
			k++
			t = substr(t, RSTART + RLENGTH - 1)
		}
		return k
	}
	BEGIN {
		n = split(want, w, /[ \t\n]+/)
		cmds = 0
		for (i = 1; i <= n; i++)
			if (split(w[i], kv, "=") == 2) {
				order[++cmds] = kv[1]
				expect[kv[1]] = kv[2]
				seen[kv[1]] = 0
			}
		READ = "(^|[^[:alnum:]_])receive_data([^[:alnum:]_]|$)"
		SWITCH = "(^|[^[:alnum:]_])switch([^[:alnum:]_]|$)"
		KIND = "(^|[^[:alnum:]_])switch[[:blank:]]*[(][[:blank:]]*msgAddTimer[.]eventType[[:blank:]]*[)]"
		LOOP = "(^|[^[:alnum:]_])(for|while|do)([^[:alnum:]_]|$)"
		CASE = "(^|[^[:alnum:]_])case([^[:alnum:]_]|$)"
		LABEL = "(^|[^[:alnum:]_])case[[:blank:]]+[[:alnum:]_]+(::[[:alnum:]_]+)*[[:blank:]]*:([^:]|$)"
	}
	/^bool[[:blank:]]+timerd_parse_command[[:blank:]]*[(]/ { body = 1 }
	body { line[NR] = $0; last = NR }
	body && /^}/ { exit }
	END {
		if (!body) {
			print "  no timerd_parse_command"
			exit 1
		}
		bad = 0
		cmd = ""
		depth = 0
		d0 = ""
		cond = 0
		for (i = 1; i <= last; i++) {
			s = line[i]
			gsub(/[[:blank:]]*::[[:blank:]]*/, "::", s)
			line[i] = s
			if (s ~ /^[[:blank:]]*#[[:blank:]]*if/)
				cond++
			else if (s ~ /^[[:blank:]]*#[[:blank:]]*endif/)
				cond--
			if (count(s, CASE) > count(s, LABEL)) {
				printf "  %d: %s\n    a case label that does not end on this line\n", i, s
				bad++
			}
			if (match(s, /case[[:blank:]]+CTimerdMsg::CMD_[A-Z_]+/)) {
				cmd = substr(s, RSTART, RLENGTH)
				# the depth where the label stands, braces before it counted
				t = substr(s, 1, RSTART - 1)
				dl = depth + gsub(/[{]/, "", t)
				t = substr(s, 1, RSTART - 1)
				dl -= gsub(/[}]/, "", t)
				sub(/^case[[:blank:]]+CTimerdMsg::/, "", cmd)
				inswitch = 0
				kindswitch = 0
				inloop = 0
				if (dl != d0) {
					printf "  %d: %s\n    the label of %s stands in a block, not in the switch over rmsg.cmd\n", i, s, cmd
					bad++
				}
			}
			if (d0 == "" && s ~ /(^|[^[:alnum:]_])switch[[:blank:]]*[(][[:blank:]]*rmsg[.]cmd[[:blank:]]*[)]/)
				d0 = depth + 1
			else if (cmd != "") {
				inswitch += count(s, SWITCH)
				if (cmd == "CMD_ADDTIMER")
					kindswitch += count(s, KIND)
				inloop += count(s, LOOP)
			}
			k = count(s, READ)
			if (k > 0) {
				if (!(cmd in expect)) {
					printf "  %d: %s\n    reads in %s, which reads nothing\n", i, s, (cmd == "" ? "no command" : cmd)
					bad++
				} else {
					seen[cmd] += k
					if (k > 1) {
						printf "  %d: %s\n    reads twice on one line\n", i, s
						bad++
					} else
						checkread(i, s)
				}
			}
			t = s
			depth += gsub(/[{]/, "", t)
			t = s
			depth -= gsub(/[}]/, "", t)
			if (d0 != "" && depth < d0)
				cmd = ""
		}
		for (i = 1; i <= cmds; i++)
			if (seen[order[i]] != expect[order[i]]) {
				printf "    %s reads %d times, expected %d\n", order[i], seen[order[i]], expect[order[i]]
				bad++
			}
		exit (bad > 0)
	}
	function checkread(i, s,    r, ok, d, j, c) {
		# the whole line: if (! call ( arguments ) ) and blank space
		r = s
		ok = sub(/^[[:blank:]]*if[[:blank:]]*[(][[:blank:]]*![[:blank:]]*CBasicServer::receive_data[[:blank:]]*[(]/, "", r)
		if (ok) {
			d = 1
			for (j = 1; j <= length(r) && d > 0; j++) {
				c = substr(r, j, 1)
				if (c == "(")
					d++
				else if (c == ")")
					d--
			}
			ok = d == 0 && substr(r, j) ~ /^[[:blank:]]*[)][[:blank:]]*$/
		}
		if (!ok) {
			printf "  %d: %s\n    reads a request without refusing it in an if of its own\n", i, s
			bad++
			return
		}
		for (j = i + 1; j <= last && line[j] ~ /^[[:blank:]]*$/; j++)
			;
		if (line[j] !~ /^[[:blank:]]*break;[[:blank:]]*$/) {
			printf "  %d: %s\n    a read that failed is not followed by break;\n", i, s
			bad++
			return
		}
		if (cond > 0) {
			printf "  %d: %s\n    reads under #if, #ifdef or #ifndef, which a build can leave out\n", i, s
			bad++
			return
		}
		if (inloop)
			printf "  %d: %s\n    the break behind this read ends a loop, not %s\n", i, s, cmd
		else if (cmd == "CMD_ADDTIMER" && (inswitch != kindswitch || kindswitch > 1))
			printf "  %d: %s\n    the break behind this read ends a switch other than the one over the kind of timer\n", i, s
		else if (cmd != "CMD_ADDTIMER" && inswitch > 0)
			printf "  %d: %s\n    the break behind this read ends a switch, not %s\n", i, s, cmd
		else
			return
		bad++
	}
' "$tmp/timerd" > "$tmp/findings" || {
	echo "$F: a request is acted on without reading whether it arrived in full:" >&2
	cat "$tmp/findings" >&2
	exit 1
}
echo "check-timerd-receive-checked.sh: timerd_parse_command acts only on requests received in full"
