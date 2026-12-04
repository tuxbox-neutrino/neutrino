#!/bin/sh
# The restart from the menu, the action "restart" of CNeutrinoApp::exec. A
# running recording refuses it, and a refused restart leaves the box as it was:
#  1. the branch stands in every build, the brace behind its head opens it,
#     each arm of a preprocessor condition in it closes the braces it opens
#     and no others, so that every build reads the same blocks, and it runs
#     nothing ahead of the recording check, which stands in every build as
#     well;
#  2. the check has an else of its own with a block, in every build; the
#     refusal shows its own message, in every build, and does nothing else;
#     nothing follows that block in the branch;
#  3. the slots of OnBeforeRestart (they stop the threads of the component
#     timers and of the screen saver), then the clearing of the progress bar
#     cache the timers paint from, are statements of that block itself, ahead
#     of the new process image and in every build, whichever arms of the
#     preprocessor conditions ahead of them a build takes.
# When the new process image does not start, the process ends:
#  4. the branch calls exit() nowhere: worker threads still run there, and
#     exit() would run the static destructors next to them;
#  5. execvp is a statement of that block itself, in every build, and the
#     block ends with it, perror(), fflush(NULL) and
#     _exit(CNeutrinoApp::EXIT_REBOOT), with nothing between and nothing after.
# The program cannot be linked into the test binary, so it is checked as text,
# in every build. The branch is found by its action name, which only a copy
# that keeps the literals reads; the rules read a copy without them, line for
# line the same, so that no brace or parenthesis inside a literal counts. The
# rules read the layout as well: the statements they name stand on lines of
# their own, and the brace behind the head on its line or alone on the next
# one. Code laid out otherwise fails them.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-restart-order.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/neutrino.cpp
[ -r "$SRC/$F" ] || { echo "check-restart-order.sh: cannot read $SRC/$F" >&2; exit 1; }
for a in strip-comments.awk blank-if0.awk block.awk else-block.awk direct.awk; do
	[ -r "$HERE/$a" ] || { echo "check-restart-order.sh: cannot read $HERE/$a" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
awk -v keepstrings=1 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" > "$tmp/literal"
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" > "$tmp/neutrino"

head='actionKey[[:blank:]]*==[[:blank:]]*"restart"'
n=`grep -c -E "$head" "$tmp/literal" || true`
[ "$n" = 1 ] || { echo "$F: $n branches for the action \"restart\", expected one" >&2; exit 1; }
h=`grep -n -E "$head" "$tmp/literal" | cut -d: -f1`
# The head alone on its line up to the brace that opens the branch, or up to
# the end of the line and the brace alone on the next line that is not blank:
# any other brace found behind the head may open another statement, or one
# arm of a preprocessor condition.
own='^[[:blank:]]*([}][[:blank:]]*)?(else[[:blank:]]+)?if[[:blank:]]*[(][[:blank:]]*'"$head"'[[:blank:]]*[)][[:blank:]]*'
awk -v h="$h" -v own="$own" '
	NR < h { next }
	NR == h {
		ok = $0 ~ (own "[{][[:blank:]]*$")
		if (ok || $0 !~ (own "$"))
			exit
		next
	}
	/^[[:blank:]]*$/ { next }
	{ ok = $0 ~ /^[[:blank:]]*[{][[:blank:]]*$/; exit }
	END { exit (ok ? 0 : 1) }
' "$tmp/literal" ||
	{ echo "$F: the branch for the action \"restart\" does not open with the brace behind its head" >&2; exit 1; }
st=0
awk -v from="$h" -f "$HERE/block.awk" "$tmp/neutrino" > "$tmp/restart" || st=$?
if [ $st -eq 1 ]; then
	echo "$F: the branch for the action \"restart\" has no closing brace" >&2
	exit 1
elif [ $st -ne 0 ]; then
	echo "$F: an arm of a preprocessor condition in the branch for the action \"restart\" closes a brace it did not open, or leaves one open, so the builds may close its blocks at different braces" >&2
	exit 1
fi

# The first line of a file that matches an extended expression.
first() {
	grep -n -E -- "$2" "$1" | head -n 1 | cut -d: -f1
}
# Whether the whole line of a file is the statement the expression describes.
statement() {
	[ -n "$2" ] && sed -n "${2}p" "$1" | grep -q -E "^[[:blank:]]*$3[[:blank:]]*\$"
}
# Whether a line of a file stands outside every preprocessor condition opened
# in the file ahead of it.
outside() {
	[ -n "$2" ] && [ "`awk -v at="$2" '
		NR == at { print d == 0 ? "yes" : "no"; exit }
		/^[[:blank:]]*#[[:blank:]]*if/ { d++ }
		/^[[:blank:]]*#[[:blank:]]*endif/ { if (d > 0) d-- }
	' "$1"`" = yes ]
}
# Whether the line stands outside every preprocessor condition opened inside
# the branch.
unconditional() {
	outside "$tmp/restart" "$1"
}
# The lines read from standard input that are more than braces, blank space or
# a preprocessor line.
code() {
	grep -v -E '^[[:blank:]{}]*$|^[[:blank:]]*#' || true
}

check='(^|[^[:alnum:]_])if[[:blank:]]*[(][[:blank:]]*recordingstatus[[:blank:]]*[)]'
v=`first "$tmp/restart" "$check"`
[ -n "$v" ] || { echo "$F: the restart has no recording check" >&2; exit 1; }
lines=`awk -v v="$v" -v at="$check" -f "$HERE/else-block.awk" "$tmp/restart"`
if [ -n "$lines" ]; then
	el=`echo "$lines" | cut -d' ' -f1`
	ol=`echo "$lines" | cut -d' ' -f2`
	cl=`echo "$lines" | cut -d' ' -f3`
	for part in arm block after; do
		awk -v v="$v" -v at="$check" -v part=$part -f "$HERE/else-block.awk" "$tmp/restart" > "$tmp/$part"
	done
fi
# Whether the line is a statement of the block past the check itself, in
# every build: direct.awk.
direct() {
	[ -n "$lines" ] && [ -n "$1" ] && awk -v at="$1" -f "$HERE/direct.awk" "$tmp/block"
}

# 1. The branch in every build, opened by the brace behind its head and with
# the braces of each preprocessor arm in it even (both above); nothing behind
# that brace and nothing ahead of the recording check, not even on its line;
# the check in every build as well.
outside "$tmp/neutrino" "$h" ||
	{ echo "$F: the branch for the action \"restart\" stands under a preprocessor condition" >&2; fail=1; }
ahead=`awk -v v="$v" '
	NR < v { print; next }
	{ sub(/if[[:blank:]]*[(][[:blank:]]*recordingstatus.*$/, ""); print; exit }
' "$tmp/restart" | code`
if [ -n "$ahead" ]; then
	echo "$F: the restart runs something before a recording can refuse it:" >&2
	printf '%s\n' "$ahead" | sed 's/^[[:blank:]]*/  /' >&2
	fail=1
fi
unconditional "$v" ||
	{ echo "$F: the restart checks for a recording under a preprocessor condition" >&2; fail=1; }

# 2. The check's own else with a block, the refusal with its own message and
# nothing else, all in every build, and nothing behind that block.
if [ -z "$lines" ]; then
	echo "$F: the recording check has no else of its own with a block in braces right behind the refusal" >&2
	fail=1
else
	unconditional "$el" && unconditional "$ol" && unconditional "$cl" ||
		{ echo "$F: the way past the recording check stands under a preprocessor condition" >&2; fail=1; }
	msg=`first "$tmp/arm" 'DisplayErrorMessage[[:blank:]]*[(]'`
	unconditional "$msg" ||
		{ echo "$F: a refused restart does not show its message in every build" >&2; fail=1; }
	# the arm without blank space, braces and preprocessor lines: the call
	# with the text of this refusal and nothing else, not even inside it
	refused=`awk '
		/^[[:blank:]]*#/ { next }
		{ t = t $0 }
		END {
			gsub(/[[:blank:]{}]+/, "", t)
			print t
		}
	' "$tmp/arm"`
	[ "$refused" = 'DisplayErrorMessage(g_Locale->getText(LOCALE_SERVICEMENU_RESTART_REFUSED_RECORDING));' ] ||
		{ echo "$F: a refused restart does more than show its own message, or shows another: $refused" >&2; fail=1; }
	after=`code < "$tmp/after"`
	if [ -n "$after" ]; then
		echo "$F: the restart runs something after the recording check and its block, refused or not:" >&2
		printf '%s\n' "$after" | sed 's/^[[:blank:]]*/  /' >&2
		fail=1
	fi

	# 3. The slots, then the cache, as statements of that block itself,
	# ahead of execvp and in every build.
	e=`first "$tmp/block" '^[[:blank:]]*execvp[[:blank:]]*[(][[:blank:]]*global_argv[[:blank:]]*\[[[:blank:]]*0[[:blank:]]*\]'`
	slots=`first "$tmp/block" '(^|[^[:alnum:]_])OnBeforeRestart[[:blank:]]*[(]'`
	cache=`first "$tmp/block" 'CProgressBarCache::pbcClear[[:blank:]]*[(]'`
	statement "$tmp/block" "$slots" 'OnBeforeRestart[[:blank:]]*[(][[:blank:]]*[)][[:blank:]]*;' && direct "$slots" &&
		unconditional "$slots" && { [ -z "$e" ] || [ "$slots" -lt "$e" ]; } ||
		{ echo "$F: OnBeforeRestart() is no statement of the block past the recording check itself, in every build and ahead of execvp()" >&2; fail=1; }
	statement "$tmp/block" "$cache" 'CProgressBarCache::pbcClear[[:blank:]]*[(][[:blank:]]*[)][[:blank:]]*;' && direct "$cache" &&
		unconditional "$cache" && [ -n "$slots" ] && [ "$cache" -gt "$slots" ] && { [ -z "$e" ] || [ "$cache" -lt "$e" ]; } ||
		{ echo "$F: clearing the progress bar cache is no statement of the block past the recording check itself, after OnBeforeRestart(), in every build and ahead of execvp()" >&2; fail=1; }
fi

# 4. No exit() anywhere in the branch.
bare=`grep -E '(^|[^[:alnum:]_])exit[[:blank:]]*[(]' "$tmp/restart" || true`
if [ -n "$bare" ]; then
	echo "$F: the restart calls exit(), which runs the static destructors next to running threads:" >&2
	printf '%s\n' "$bare" | sed 's/^[[:blank:]]*/  /' >&2
	fail=1
fi

# 5. execvp as a statement of that block itself, in every build, and the block
# ending with it, perror(), fflush(NULL) and _exit(CNeutrinoApp::EXIT_REBOOT).
if [ -z "`first "$tmp/restart" 'execvp[[:blank:]]*[(]'`" ]; then
	echo "$F: the restart has no execvp() of its own program" >&2
	fail=1
elif [ -n "$lines" ]; then
	direct "$e" && unconditional "$e" ||
		{ echo "$F: execvp() of its own program is no statement of the block past the recording check itself, at the start of its line and in every build" >&2; fail=1; }
	if [ -n "$e" ]; then
		end=`awk -v e="$e" '
			NR < e { next }
			/^[[:blank:]]*#/ { t = t " #"; next }
			{ t = t " " $0 }
			END { print t }
		' "$tmp/block"`
		call='[[:blank:]]*[(][[:blank:]]*'
		printf '%s\n' "$end" | grep -q -E "^[[:blank:]]*execvp${call}global_argv[[:blank:]]*\[[[:blank:]]*0[[:blank:]]*\][[:blank:]]*,[[:blank:]]*global_argv[[:blank:]]*[)][[:blank:]]*;[[:blank:]]*perror${call}[^;()]*[)][[:blank:]]*;[[:blank:]]*fflush${call}NULL[[:blank:]]*[)][[:blank:]]*;[[:blank:]]*_exit${call}CNeutrinoApp::EXIT_REBOOT[[:blank:]]*[)][[:blank:]]*;[[:blank:]]*\$" ||
			{ echo "$F: the block past the recording check does not end with execvp(), perror(), fflush(NULL) and _exit(CNeutrinoApp::EXIT_REBOOT), nothing between and nothing after:" >&2
			  printf '%s\n' "$end" | sed 's/^[[:blank:]]*/  /' >&2
			  fail=1; }
	fi
fi

[ $fail -eq 0 ] && echo "check-restart-order.sh: a refused restart takes nothing down, and one whose new image does not start ends with _exit()"
exit $fail
