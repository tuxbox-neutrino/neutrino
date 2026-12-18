#!/bin/sh
# nhttpd is built without exceptions, the API layer under src/httpd with them.
# An exception that leaves the layer into an nhttpd frame ends the process, so
# every function nhttpd calls in the layer directly catches everything before
# it returns. Allocation is the case that matters: a failed new throws, and the
# layer allocates on nearly every path.
#
# Two properties:
#
#  - nhttpd calls into the layer through the names listed below and no others.
#    A new direct call fails here until its target is written with a barrier
#    and added to the list.
#  - a type of the layer nhttpd builds is a call as well, its constructor and
#    destructor running in an nhttpd frame. Only the types listed below may be
#    built there, each one whose constructor and destructor cannot throw.
#  - the hooks are reached through the Cyhook interface and carry their own
#    barriers, held to the same rule below. The one thing a hook may do ahead
#    of its try is ask claims() whether the request is its own: a lookup in
#    a map by a three-letter key, short enough never to allocate, and a call
#    into nhttpd. Hook_PrepareResponse does nothing else and has no barrier.
#  - each listed function that can allocate opens with try and has a
#    catch (...). setBoundPortFromBridge and boundPort only store and read
#    an int and registerPrefixes only calls back into nhttpd, so none of
#    them needs one. Of login_bridge, needsOwnPage only compares the path
#    with constant strings and heldBackText returns a literal.
#  - login_bridge::Transaction is built by nhttpd and its members called
#    through the object, which the scan for calls cannot see. Every member
#    login_bridge.cpp defines is listed: with a barrier, or below with the
#    reason it needs none.
#
# Read as text: the layer's entry points and nhttpd link into different
# objects, and the question is where the braces are, not what runs.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src/nhttpd" ] && [ -d "$SRC/src/httpd" ] || {
	echo "usage: check-exception-boundary.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
BLANK="$HERE/blank-if0.awk"
for f in "$STRIP" "$BLANK"; do
	[ -r "$f" ] || { echo "check-exception-boundary.sh: cannot read $f" >&2; exit 1; }
done

ALLOWED='login_bridge::basicAdmits login_bridge::basicHeldBack login_bridge::changesAccount login_bridge::closeSessionOf login_bridge::forgetSessionCookie login_bridge::heldBackText login_bridge::mayChange login_bridge::needsOwnPage login_bridge::passwordOwed login_bridge::passwordSet login_bridge::peerIsThisBox login_bridge::proxied login_bridge::sessionAdmits login_bridge::sessionCookie login_bridge::sessionHeldBack login_bridge::user httpd::compat::knowName httpd::compat::record httpd::setBoundPortFromBridge httpd::boundPort httpd::scheduleReloadAndRestart httpd::saveServerFile httpd::workingFile httpd::hostHeaderAccepted httpd::asksBeforeRunning httpd::askingPage httpd::askingPagePolicy httpd::confirmedRun httpd::askRefusedText CApiBridge::routesOk CApiBridge::registerPrefixes CApiBridge::startStreams CApiBridge::stopStreams CAuthorityGate::refuse'

# name, file that defines it; each of these opens with try
GUARDED='knowName src/httpd/stubs/legacy_usage.cpp
record src/httpd/stubs/legacy_usage.cpp
scheduleReloadAndRestart src/httpd/stubs/server_nhttpd.cpp
reloadRunner src/httpd/stubs/server_nhttpd.cpp
saveServerFile src/httpd/webconfig.cpp
workingFile src/httpd/webconfig.cpp
hostHeaderAccepted src/httpd/authority.cpp
asksBeforeRunning src/httpd/control_ask.cpp
askingPage src/httpd/control_ask.cpp
askingPagePolicy src/httpd/control_ask.cpp
confirmedRun src/httpd/control_ask.cpp
askRefusedText src/httpd/control_ask.cpp
CApiBridge::routesOk src/httpd/nhttpd_bridge.cpp
CApiBridge::startStreams src/httpd/nhttpd_bridge.cpp
CApiBridge::stopStreams src/httpd/nhttpd_bridge.cpp
CApiBridge::Hook_SendResponse src/httpd/nhttpd_bridge.cpp
CApiBridge::Hook_SendStream src/httpd/nhttpd_bridge.cpp
CAuthorityGate::Hook_PrepareResponse src/httpd/nhttpd_bridge.cpp
CAuthorityGate::refuse src/httpd/nhttpd_bridge.cpp
basicAdmits src/httpd/login_bridge.cpp
basicHeldBack src/httpd/login_bridge.cpp
changesAccount src/httpd/login_bridge.cpp
closeSessionOf src/httpd/login_bridge.cpp
forgetSessionCookie src/httpd/login_bridge.cpp
mayChange src/httpd/login_bridge.cpp
passwordOwed src/httpd/login_bridge.cpp
passwordSet src/httpd/login_bridge.cpp
peerIsThisBox src/httpd/login_bridge.cpp
proxied src/httpd/login_bridge.cpp
sessionAdmits src/httpd/login_bridge.cpp
sessionCookie src/httpd/login_bridge.cpp
sessionHeldBack src/httpd/login_bridge.cpp
user src/httpd/login_bridge.cpp
Transaction::Transaction src/httpd/login_bridge.cpp
Transaction::admits src/httpd/login_bridge.cpp
Transaction::change src/httpd/login_bridge.cpp'

# The members of login_bridge::Transaction without a barrier: the destructor
# wipes the string it holds and deletes the account lock, which gives a mutex
# back; session() and sessionEnded() return a member.
UNGUARDED_MEMBERS='~Transaction session sessionEnded'

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT

prepare() {
	awk -v keepstrings=0 -f "$STRIP" "$1" | awk -f "$BLANK"
}

# ------------------------------------------------ the calls out of nhttpd
: > "$tmp/calls"
find "$SRC/src/nhttpd" \( -name '*.cpp' -o -name '*.h' \) | sort | while read -r f; do
	# a name of its own, not the tail of one: Cyhttpd:: is nhttpd's
	prepare "$f" | grep -o -E '(^|[^A-Za-z_0-9:])(httpd::[A-Za-z_:]*[A-Za-z_]|CApiBridge::[A-Za-z_]+|CAuthorityGate::[A-Za-z_]+|login_bridge::[A-Za-z_]+)[ \t]*\(' \
		| sed -E 's/^[^A-Za-z_]//; s/[ \t]*\($//' >> "$tmp/calls" || true
done
sort -u "$tmp/calls" > "$tmp/called"

# httpd::ServerFileLock locks and unlocks a mutex that load() builds on the
# program's way up, before nhttpd runs, so nothing in it allocates.
# login_bridge::Ask and login_bridge::Admitted are strings and flags with
# constructors defined in the header: nhttpd builds them with its own code.
# login_bridge::Transaction's constructor opens with try, and its destructor
# is held below with the members.
TYPES='httpd::ServerFileLock login_bridge::Ask login_bridge::Admitted login_bridge::Transaction'
: > "$tmp/types"
find "$SRC/src/nhttpd" \( -name '*.cpp' -o -name '*.h' \) | sort | while read -r f; do
	prepare "$f" | grep -o -E '(^|[^A-Za-z_0-9:])(httpd|login_bridge)::[A-Z][A-Za-z_0-9]*' \
		| sed -E 's/^[^A-Za-z_]//' >> "$tmp/types" || true
done
sort -u "$tmp/types" | while read -r name; do
	case " $TYPES " in
	*" $name "*) ;;
	*)
		echo "check-exception-boundary.sh: nhttpd builds $name, which is not a listed" >&2
		echo "  type whose constructor and destructor cannot throw" >&2
		exit 1
		;;
	esac
done || exit 1
if [ ! -s "$tmp/called" ]; then
	echo "check-exception-boundary.sh: no call from nhttpd into the layer found," >&2
	echo "  the scan has stopped matching" >&2
	exit 1
fi
bad=0
while read -r name; do
	case " $ALLOWED " in
	*" $name "*) ;;
	*)
		echo "check-exception-boundary.sh: nhttpd calls $name directly, which is" >&2
		echo "  not a listed entry with an exception barrier" >&2
		bad=1
		;;
	esac
done < "$tmp/called"
[ "$bad" -eq 0 ] || exit 1

# ------------------------------------------------ the barriers
printf '%s\n' "$GUARDED" | while read -r name file; do
	[ -r "$SRC/$file" ] || { echo "check-exception-boundary.sh: cannot read $SRC/$file" >&2; exit 1; }
	prepare "$SRC/$file" | awk -v name="$name" -v file="$file" '
		BEGIN { pat = name; gsub(/:/, "[:]", pat) }
		# a definition starts in the first column; a call inside a body does not
		!found && /^[A-Za-z_]/ && $0 ~ ("(^|[^A-Za-z_:])" pat "[ \t]*\\(") && $0 !~ /;[ \t]*$/ { found = 1 }
		found && !body {
			if (index($0, "{")) { body = 1; depth = 0 }
		}
		found && body {
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") depth++
				else if (c == "}") depth--
			}
			text = text " " $0
			if (depth == 0) {
				t = text
				sub(/^[^{]*\{[ \t]*/, "", t)
				sub(/^if[ \t]*\([ \t]*![ \t]*claims[ \t]*\([ \t]*hh[ \t]*\)[ \t]*\)[ \t]*return[ \t]+HANDLED_NONE[ \t]*;[ \t]*/, "", t)
				if (t !~ /^try[ \t]*\{/) {
					printf "check-exception-boundary.sh: %s in %s does not open with try\n", name, file > "/dev/stderr"
					exit 1
				}
				if (text !~ /catch[ \t]*\([ \t]*\.\.\.[ \t]*\)/) {
					printf "check-exception-boundary.sh: %s in %s has no catch (...)\n", name, file > "/dev/stderr"
					exit 1
				}
				exit 0
			}
		}
		END {
			if (!found) {
				printf "check-exception-boundary.sh: no definition of %s in %s\n", name, file > "/dev/stderr"
				exit 1
			}
		}
	' || exit 1
done

# ------------------------------------------------ Transaction's members
prepare "$SRC/src/httpd/login_bridge.cpp" \
	| sed -n -E 's/^([A-Za-z_].*[^A-Za-z_0-9:])?(login_bridge::)?Transaction::(~?[A-Za-z_]+)[ \t]*\(.*/\3/p' \
	| sort -u > "$tmp/members"
if [ ! -s "$tmp/members" ]; then
	echo "check-exception-boundary.sh: no member of login_bridge::Transaction found," >&2
	echo "  the scan has stopped matching" >&2
	exit 1
fi
bad=0
while read -r member; do
	case " $UNGUARDED_MEMBERS " in
	*" $member "*) continue ;;
	esac
	if ! printf '%s\n' "$GUARDED" | grep -q -x -F "Transaction::$member src/httpd/login_bridge.cpp"; then
		echo "check-exception-boundary.sh: login_bridge::Transaction::$member is neither" >&2
		echo "  listed with a barrier nor as a member that needs none" >&2
		bad=1
	fi
done < "$tmp/members"
[ "$bad" -eq 0 ] || exit 1

exit 0
