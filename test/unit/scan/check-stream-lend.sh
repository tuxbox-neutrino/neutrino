#!/bin/sh
# A lend sets a stream up from a thread of its own, next to the stream
# server's accept loop. The four calls that add a stream or end one for its
# last user - a client's setup and hang-up, a lend's setup and end - each run
# whole under the manager's order lock, taken first, and announce to the GUI
# under it: a setup sees the streams as the one before left them, two never
# pick the same channel, and a start and a stop are queued in the order of
# the changes. Nothing else in the stream server announces a start. A lend
# waits for the order lock only as long as it has, by the time its setup
# began with; without it, it changes nothing and announces nothing. With it, its setup announces what it left
# behind whether it made a stream or not: it hands its outcome to the
# announcement, unconditionally, before anything returns. A lend's end waits
# for the order lock until it has it, but not once the server stops, whose
# stop ends every lend itself.
#
# Telling a lend its pids and asking how it is doing take neither the order
# lock nor the manager's: each calls the lend's own function for it and
# nothing else.
#
# A lend's setup does not read the channel list, whose lock the thread that
# the shutdown signal interrupted may hold: its demux is the one bound to
# the frontend zapit held for it. Only a build with dynamic demux reads it
# from the channel.
#
# A lend's setup asks for the recordings only for the time it has and not
# once the server stops, and the recordings' lock is tried for that, never
# waited for: the stop of the server that lends waits for the thread that
# runs the setup.
#
# A lend's thread reads its demux and sends; it does not touch a frontend,
# the frontend manager, the channel list or the GUI's queue. The signal it
# tells is read off the frontend by a thread of its own, which ends before
# the lend gives the frontend back, at the latest with the lend's, and asks
# the frontend for nothing else. A lend gives its session's
# turn to the server before it closes its demux, so that the server sends
# while the demux is gone. A change of its pids costs no packet of a pid that
# stays. What its socket tells of a packet goes into the session's count,
# where the server reads that the client has closed its port.
#
# In the SAT>IP server the table of sessions changes under the lock of the
# queue of asks, and the asks that wait are settled in the same hold of it:
# the lend thread takes none for tune data a client has replaced.
#
# zapit does not lend on what another box lends it: a hold without the
# channel's PIDs is a lend, the facts of its admission say whether a network
# tuner receives the transponder, and the frontend it may take instead is one
# of the box. The list of what the box lends counts only the satellites its
# own tuners receive.
#
# The SAT>IP server lends through the stream server: it starts after it and
# stops after it. The stream server's stop ends every lend and lets no new
# one in; the SAT>IP server's stop then waits for the one setup or the one
# end of a lend that may be under way and for no other.
#
# The stream server cannot be linked into the test binary, so it is checked
# as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-stream-lend.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
THREADS="src/driver/satip/satipstream.cpp src/driver/satip/satipserver.cpp src/driver/satip/satipbackend.cpp src/driver/satip/satipsignal.cpp"
for f in src/driver/streamts.cpp src/driver/record.cpp src/neutrino.cpp src/driver/satip/satipsource.cpp $THREADS; do
	[ -r "$SRC/$f" ] || { echo "check-stream-lend.sh: cannot read $SRC/$f" >&2; exit 1; }
done
[ -r "$HERE/strip-comments.awk" ] || { echo "check-stream-lend.sh: cannot read $HERE/strip-comments.awk" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
strip() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1"
}
body() {
	awk -v start="$1" 'index($0, start) == 1 && $0 !~ /;[[:blank:]]*$/ { f = 1 } f { print } f && /^}/ { exit }'
}

strip "$SRC/src/driver/streamts.cpp" > "$tmp/streamts"

# 1. The order lock is the first thing each of the four takes, and each
#    announces what it changed.
for f in 'streamsetup::Outcome CStreamManager::AddClient(' 'bool CStreamManager::RemoveClient(' \
	 'int CStreamManager::AddLend(' 'void CStreamManager::RemoveLend('; do
	body "$f" < "$tmp/streamts" > "$tmp/fn"
	[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no $f in src/driver/streamts.cpp" >&2; exit 1; }
	# A client waits for the order lock. A lend's setup waits for it until
	# the time it read from the clock first, with the time for a try left;
	# a lend's end has no time, and is the only one that waits without.
	case "$f" in
	'int CStreamManager::AddLend(')
		lock='LockWait[[:space:]]+[[:alnum:]_]+\([[:space:]]*serial[[:space:]]*,[[:space:]]*running[[:space:]]*,[[:space:]]*until[[:space:]]*,[[:space:]]*kLendTryMinMs[[:space:]]*\)'
		grep -q -E '^	const int64_t until = time_monotonic_ms\(\) \+ budget_ms;$' "$tmp/fn" || {
			echo "src/driver/streamts.cpp: $f...) does not read the time it may wait from the clock and its budget" >&2
			fail=1
		}
		;;
	'void CStreamManager::RemoveLend(')
		lock='LockWait[[:space:]]+[[:alnum:]_]+\([[:space:]]*serial[[:space:]]*,[[:space:]]*running[[:space:]]*,[[:space:]]*INT64_MAX[[:space:]]*,[[:space:]]*0[[:space:]]*\)'
		;;
	*)
		lock='OpenThreads::ScopedLock<OpenThreads::Mutex>[[:space:]]+[[:alnum:]_]+\([[:space:]]*serial[[:space:]]*\)'
		;;
	esac
	awk 'NR > 1 && !/^[ \t]*$/ && !/^\{[ \t]*$/ && !/^\tconst int64_t until = time_monotonic_ms\(\) \+ budget_ms;$/ { print; exit }' "$tmp/fn" |
	grep -q -E "^[[:space:]]*$lock;" || {
		echo "src/driver/streamts.cpp: $f...) does not take the order lock first, in the way that is its own" >&2
		fail=1
	}
	# And it is the only statement that takes it: a second one, in whatever
	# form, would wait apart from the time of the first.
	n=`grep -c -E '(LockWait|ScopedLock[[:space:]]*<[^>]*>)([[:space:]]+[[:alnum:]_]+)?[[:space:]]*[({][[:space:]]*serial([^[:alnum:]_]|$)' "$tmp/fn" || true`
	if [ "$n" -ne 1 ]; then
		echo "src/driver/streamts.cpp: $f...) takes the order lock in $n statements; one" >&2
		fail=1
	fi
	grep -q -E '(^|[^[:alnum:]_])Announce\(' "$tmp/fn" || {
		echo "src/driver/streamts.cpp: $f...) does not announce what it changed" >&2
		fail=1
	}
	if grep -n -E 'serial\.(un)?lock\(' "$tmp/fn" > "$tmp/hits"; then
		echo "src/driver/streamts.cpp: $f...) gives the order lock back before its end:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
done

# 1a. Once a lend's setup has run, it hands its outcome on before the next
#     return, in a statement of the function's own level, under no condition.
#     Before the setup the one way out is the one without the order lock.
body 'int CStreamManager::AddLend(' < "$tmp/streamts" > "$tmp/fn"
r=`grep -n -F 'streamsetup::run(' "$tmp/fn" | head -1 | cut -d: -f1`
a=`grep -n -E '^	Announce\(&o,' "$tmp/fn" | head -1 | cut -d: -f1`
b=`awk -v r="${r:-0}" 'NR > r && /(^|[^[:alnum:]_])return([^[:alnum:]_]|$)/ { print NR; exit }' "$tmp/fn"`
if [ -z "$r" ] || [ -z "$a" ] || [ -z "$b" ] || [ "$r" -ge "$a" ] || [ "$a" -ge "$b" ]; then
	echo "src/driver/streamts.cpp: CStreamManager::AddLend does not hand its outcome to Announce before the first return after its setup" >&2
	fail=1
fi
early=`awk -v r="${r:-0}" 'NR < r && /(^|[^[:alnum:]_])return([^[:alnum:]_]|$)/ { n++ } END { print n + 0 }' "$tmp/fn"`
held=`awk -v r="${r:-0}" 'NR < r && /^	if \(![[:alnum:]_]+\.Held\(\)\) \{$/ { n++ } END { print n + 0 }' "$tmp/fn"`
# The block for the lock not had ends with a return of its own level: under
# no further condition.
own=`awk -v r="${r:-0}" '
	NR >= r { exit }
	/^	if \(![[:alnum:]_]+\.Held\(\)\) \{$/ { inb = 1; last = ""; next }
	inb && /^	\}$/ { if (last ~ /^		return[ ;]/) n++; inb = 0; next }
	inb && !/^[ 	]*$/ { last = $0 }
	END { print n + 0 }' "$tmp/fn"`
if [ "$early" -ne 1 ] || [ "$held" -ne 1 ] || [ "$own" -ne 1 ]; then
	echo "src/driver/streamts.cpp: CStreamManager::AddLend has to leave before its setup on one way only, the one without the order lock, by a return of that block's own level" >&2
	fail=1
fi
if grep -n -E 'streamsetup::Outcome[[:space:]]+o[[:space:]]*=' "$tmp/fn" | grep -q -v -F 'streamsetup::run('; then
	echo "src/driver/streamts.cpp: CStreamManager::AddLend announces an outcome that is not the setup's" >&2
	fail=1
fi

# 1b. Updating a lend and asking for its state wait for neither lock: each
#     is one statement, the call of the lend's own function, which takes
#     the lock of the lends alone.
for pair in 'bool CStreamManager::UpdateLend(|return CSatipStream::Update(l.serial, pids, play);' \
	    'CStreamManager::LendState CStreamManager::LendStatus(|return CSatipStream::Status(l.serial);'; do
	f=${pair%%|*}
	want=${pair#*|}
	body "$f" < "$tmp/streamts" > "$tmp/fn"
	[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no $f in src/driver/streamts.cpp" >&2; exit 1; }
	got=`sed 1d "$tmp/fn" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//' | grep -v -E '^[{}]?$' || true`
	if [ "$got" != "$want" ]; then
		echo "src/driver/streamts.cpp: $f...) is more than the one statement \"$want\":" >&2
		printf '%s\n' "$got" | sed 's/^/  /' >&2
		fail=1
	fi
done

# 1c. A lend's setup does not wait for the recordings' lock.
for f in 'class CStreamManager::LendOps' 'int CStreamManager::AddLend(' 'void CStreamManager::RemoveLend('; do
	body "$f" < "$tmp/streamts" > "$tmp/fn"
	[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no $f in src/driver/streamts.cpp" >&2; exit 1; }
	if grep -n -E '(^|[^[:alnum:]_])RecordingStatus[[:space:]]*\(' "$tmp/fn" > "$tmp/hits"; then
		echo "src/driver/streamts.cpp: $f...) waits for the lock of the recordings:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
done
body 'class CStreamManager::LendOps' < "$tmp/streamts" > "$tmp/fn"
grep -q -E 'RecordingStatusUntil\([^;]*until_ms,[[:space:]]*sm\.running,' "$tmp/fn" || {
	echo "src/driver/streamts.cpp: a lend's setup does not ask for the recordings within its time and the server's run" >&2
	fail=1
}
# What it calls for that takes the recordings' lock once, by a wait that
# ends with the time and the flag it was given, leaves without the lock,
# and with it reads the table and calls nothing that could wait itself.
strip "$SRC/src/driver/record.cpp" | body 'bool CRecordManager::RecordingStatusUntil(' > "$tmp/fn"
[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no CRecordManager::RecordingStatusUntil in src/driver/record.cpp" >&2; exit 1; }
w=`sed -n 's/^[[:space:]]*LockWait[[:space:]]\{1,\}\([[:alnum:]_]\{1,\}\)([[:space:]]*mutex[[:space:]]*,[[:space:]]*go[[:space:]]*,[[:space:]]*until_ms[[:space:]]*,[^;]*);[[:space:]]*$/\1/p' "$tmp/fn"`
if [ `printf '%s\n' "$w" | grep -c .` -ne 1 ]; then
	echo "src/driver/record.cpp: CRecordManager::RecordingStatusUntil does not take its lock by one wait bound to its time and its flag" >&2
	fail=1
else
	# The statement after the wait leaves where the lock was not had.
	awk -v w="$w" '
		!/^[ \t]*$/ { line[++n] = $0 }
		END {
			for (i = 1; i <= n; i++)
				if (line[i] ~ ("^[ \t]*LockWait[ \t]+" w "\\("))
					break
			a = line[i + 1]; b = line[i + 2]
			gsub(/[ \t]/, "", a); gsub(/[ \t]/, "", b)
			exit !(a == "if(!" w ".Held())" && b == "returnfalse;")
		}' "$tmp/fn" || {
		echo "src/driver/record.cpp: CRecordManager::RecordingStatusUntil does not leave at once where its wait did not get the lock" >&2
		fail=1
	}
	sed 1d "$tmp/fn" | awk '{
		while (match($0, /[[:alnum:]_]+(::[[:alnum:]_]+)*[ \t]*\(/)) {
			name = substr($0, RSTART, RLENGTH - 1)
			sub(/[ \t]+$/, "", name)
			print NR + 1 ": " name
			$0 = substr($0, RSTART + RLENGTH)
		}
	}' > "$tmp/calls"
	if grep -v -E "^[0-9]+: (if|$w|Held|FindInstance|empty)\$" "$tmp/calls" > "$tmp/hits"; then
		echo "src/driver/record.cpp: CRecordManager::RecordingStatusUntil calls more than its wait and the table:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
	# No second round, and the time and the flag go to the wait as given.
	if sed 1d "$tmp/fn" | grep -v -E "^[[:space:]]*LockWait[[:space:]]+$w\(" |
	   grep -n -E '(^|[^[:alnum:]_])(for|while|do|goto|until_ms|go)([^[:alnum:]_]|$)' > "$tmp/hits"; then
		echo "src/driver/record.cpp: CRecordManager::RecordingStatusUntil waits again or changes its time or flag:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
fi

# 1d. A lend's setup reads the channel list only in a build with dynamic
#     demux; without, its demux is the held frontend's.
strip "$SRC/src/driver/streamts.cpp" | body 'class CStreamManager::LendOps' > "$tmp/fn"
if awk '
	/^#[ \t]*ifndef[ \t]+DYNAMIC_DEMUX[ \t]*$/ { state = 1; next }
	state == 1 && /^#[ \t]*else([ \t]|$)/ { state = 2; next }
	state && /^#[ \t]*endif([ \t]|$)/ { state = 0; next }
	state != 2 && /(^|[^[:alnum:]_])(CServiceManager|ChannelGuard|FindChannel|getStreamDemux)([^[:alnum:]_]|$)/ { print NR ": " $0; n++ }
	END { exit !n }' "$tmp/fn" > "$tmp/hits"; then
	echo "src/driver/streamts.cpp: a lend's setup reads the channel list outside a build with dynamic demux:" >&2
	sed 's/^/  /' "$tmp/hits" >&2
	fail=1
fi
# The calls around the setup read it in no build.
for f in 'int CStreamManager::AddLend(' 'void CStreamManager::RemoveLend('; do
	strip "$SRC/src/driver/streamts.cpp" | body "$f" > "$tmp/around"
	if grep -n -E '(^|[^[:alnum:]_])(CServiceManager|ChannelGuard|FindChannel|getStreamDemux)([^[:alnum:]_]|$)' "$tmp/around" > "$tmp/hits"; then
		echo "src/driver/streamts.cpp: $f...) reads the channel list:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
done
awk '
	/^#[ \t]*ifndef[ \t]+DYNAMIC_DEMUX[ \t]*$/ { state = 1; next }
	state == 1 && /^#[ \t]*else([ \t]|$)/ { state = 2; next }
	state && /^#[ \t]*endif([ \t]|$)/ { state = 0; next }
	state == 1' "$tmp/fn" | grep -q -F 'demux = fesearch::binding(fenumber).demux;' || {
	echo "src/driver/streamts.cpp: a lend's setup does not take its demux from the frontend zapit held" >&2
	fail=1
}
# The hold is of the transponder: not descrambled, no PIDs of the channel.
grep -q -F 'sm.zapit.holdForStream(channel, left_ms, reply, false, false, false)' "$tmp/fn" || {
	echo "src/driver/streamts.cpp: a lend's hold is not asked as one of the transponder, without the channel's PIDs" >&2
	fail=1
}
# The probes of its pick are asked as the hold is and within their time,
# the channel the pick chose is the one held, and the time of the pick is
# not taken for a wait of the hold, in either try.
# The deadline stands in the probe's own block, ahead of the call.
awk '
	index($0, "bool probe(uint64_t channel, unsigned left_ms, int &v)") { f = 1 }
	!f { next }
	{
		if (d == 1 && $0 ~ /^[ \t]*CBasicClient::Deadline deadline\(left_ms\);[ \t]*$/)
			dl = 1
		if (d == 1 && dl && index($0, "sm.zapit.probeStream(channel, reply, false, false, false)"))
			ok = 1
		line = $0
		o = gsub(/\{/, "", line)
		c = gsub(/\}/, "", line)
		d += o - c
		if (o)
			opened = 1
		if (opened && d <= 0)
			exit
	}
	END { exit !ok }' "$tmp/fn" || {
	echo "src/driver/streamts.cpp: a lend's probes are not asked as its hold is, within their time" >&2
	fail=1
}
grep -q -F 'chosen = free[p.index >= 0 ? p.index : p.fallback];' "$tmp/fn" &&
grep -q -F 't.channel = chosen;' "$tmp/fn" || {
	echo "src/driver/streamts.cpp: a lend's setup does not hold the channel its pick chose" >&2
	fail=1
}
grep -q -F 'pick_ms = p.spent_ms;' "$tmp/fn" &&
grep -q -F 'lendask::ask(z, until_ms, whole_ms - pick_ms)' "$tmp/fn" || {
	echo "src/driver/streamts.cpp: a lend's hold is not told the time of its pick" >&2
	fail=1
}
body 'int CStreamManager::AddLend(' < "$tmp/streamts" | grep -q -F 'budget_ms - first.pick_ms,' || {
	echo "src/driver/streamts.cpp: a lend's second try is not told the time of the first try's pick" >&2
	fail=1
}

# 2. A start is announced in one place, and nothing outside the four calls
#    asks for an announcement.
n=`grep -c -F 'EVT_STREAM_START' "$tmp/streamts" || true`
body 'void CStreamManager::Announce(' < "$tmp/streamts" > "$tmp/announce"
m=`grep -c -F 'EVT_STREAM_START' "$tmp/announce" || true`
if [ "$n" != 1 ] || [ "$m" != 1 ]; then
	echo "src/driver/streamts.cpp: a stream's start is announced in $n places, $m of them in CStreamManager::Announce; one, there" >&2
	fail=1
fi
n=`grep -c -E '(^|[^[:alnum:]_:])Announce\(' "$tmp/streamts" || true`
if [ "$n" != 4 ]; then
	echo "src/driver/streamts.cpp: CStreamManager::Announce is called in $n places; four, one in each call that holds the order lock" >&2
	fail=1
fi

# 3. What a lend's thread runs names nothing of the box but its demux.
for f in $THREADS; do
	strip "$SRC/$f" > "$tmp/thread"
	if grep -n -E '(^|[^[:alnum:]_])(CFEManager|CFrontend|CServiceManager|g_RCInput)([^[:alnum:]_]|$)' "$tmp/thread" > "$tmp/hits"; then
		echo "$f names a frontend, the frontend manager, the channel list or the GUI's queue:" >&2
		sed 's/^/  /' "$tmp/hits" >&2
		fail=1
	fi
done

# 3a. A lend's thread gives its session's turn to the server before it
#     closes its demux, where it cannot go on and where it ends: what is
#     found out about the demux closes nothing itself, and in the thread
#     each close of the demux is the statement right after the yield.
strip "$SRC/src/driver/satip/satipstream.cpp" > "$tmp/stream"
body 'void CSatipStream::Ended(' < "$tmp/stream" > "$tmp/fn"
[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no CSatipStream::Ended in src/driver/satip/satipstream.cpp" >&2; exit 1; }
if grep -n -E '(^|[^[:alnum:]_])delete([^[:alnum:]_]|$)' "$tmp/fn" > "$tmp/hits"; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::Ended closes the demux before the lend gave the turn up:" >&2
	sed 's/^/  /' "$tmp/hits" >&2
	fail=1
fi
body 'void CSatipStream::run(' < "$tmp/stream" > "$tmp/fn"
[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no CSatipStream::run in src/driver/satip/satipstream.cpp" >&2; exit 1; }
set -- `awk '
	!/^[ \t]*$/ { l[++k] = $0 }
	END {
		for (i = 1; i <= k; i++) {
			if (l[i] !~ /(^|[^[:alnum:]_])delete[ \t]+dmx([^[:alnum:]_]|$)/)
				continue
			n++
			if (i > 1 && l[i] ~ /^[ \t]*delete[ \t]+dmx[ \t]*;[ \t]*$/ &&
			    l[i - 1] ~ /^[ \t]*count[ \t]*->[ \t]*lendYield[ \t]*\([ \t]*\)[ \t]*;[ \t]*$/)
				ok++
		}
		print n + 0, ok + 0
	}' "$tmp/fn"`
if [ "$1" -lt 2 ] || [ "$2" != "$1" ]; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::run has $1 closes of its demux, $2 of them right after the yield of the turn; it needs at least two, each right after it" >&2
	fail=1
fi

# 3b. A lend sends every packet by the one function that tells a closed port
#     from any other failure, and hands on what it says.
for p in rtp rtcp; do
	body "satip::Datagrams::Sent CSatipStream::$p(" < "$tmp/stream" > "$tmp/fn"
	set -- `awk -v fd="${p}_fd" '
		{ n += gsub(/;/, ";"); gsub(/^[ \t]+|[ \t]+$/, "") }
		$0 == "return satip::sendPacket(" fd ", p, n);" { ok++ }
		END { print n + 0, ok + 0 }' "$tmp/fn"`
	if [ "$1" != 1 ] || [ "$2" != 1 ]; then
		echo "src/driver/satip/satipstream.cpp: CSatipStream::$p does not hand on what satip::sendPacket() says of the packet, and nothing else" >&2
		fail=1
	fi
done

# 3c. A change of the pids costs no packet of a pid that stays, and one that
#     went is not sent on: the filter is changed by its plan, right after the
#     yield of the turn, nothing that waits to be sent is dropped but where
#     the demux closes, and what was read goes out in one statement, picked
#     by the pids the filter passes and the client wants.
body 'void CSatipStream::run(' < "$tmp/stream" > "$tmp/fn"
set -- `awk '
	!/^[ \t]*$/ { l[++k] = $0; text = text " " $0 }
	END {
		for (i = 1; i <= k; i++) {
			if (l[i] ~ /(^|[^[:alnum:]_])Filter[ \t]*\(/) {
				filters++
				if (i > 1 && l[i] ~ /^[ \t]*alive = Filter\(plan\);[ \t]*$/ &&
				    l[i - 1] ~ /^[ \t]*count->lendYield\(\);[ \t]*$/)
					planned++
			}
			if (l[i] ~ /(^|[^[:alnum:]_])out[.]drop[ \t]*\(/) {
				drops++
				if (i + 2 <= k && l[i + 1] ~ /^[ \t]*count->lendYield\(\);[ \t]*$/ &&
				    l[i + 2] ~ /^[ \t]*delete dmx;[ \t]*$/)
					closing++
			}
			if (l[i] ~ /(^|[^[:alnum:]_])out[.]ts[ \t]*\(/) {
				sends++
				if (l[i] ~ /^[ \t]*out[.]ts\(buf, satip::pickPids\(buf, whole, gets\), now\);[ \t]*$/)
					picked++
			}
		}
		gsub(/[ \t]+/, "", text)
		both = index(text, "std::set<uint16_t>gets;std::set_intersection(installed.begin(),installed.end()," \
			"want.begin(),want.end(),std::inserter(gets,gets.end()));out.setPids(gets);") > 0
		print filters + 0, planned + 0, drops + 0, closing + 0, sends + 0, picked + 0, both
	}' "$tmp/fn"`
if [ "$1" != 1 ] || [ "$2" != 1 ]; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::run changes its filter in $1 places, $2 of them by the plan and right after the yield of the turn; one, so" >&2
	fail=1
fi
if [ "$3" != "$4" ]; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::run drops what waits to be sent in $3 places, $4 of them where the demux closes; only there" >&2
	fail=1
fi
if [ "$5" != 1 ] || [ "$6" != 1 ] || [ "$7" != 1 ]; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::run does not pick what it sends by the pids the filter passes and the client wants" >&2
	fail=1
fi

# 3d. The signal a lend tells comes from the gauge its thread has from
#     before its first round for as long as it reads, and is taken once a
#     round, with the pids. Beyond the gauge the thread uses neither the
#     frontend nor what reads it.
body 'void CSatipStream::run(' < "$tmp/stream" > "$tmp/fn"
set -- `awk '
	!/^[ \t]*$/ { l[++k] = $0 }
	END {
		for (i = 1; i <= k; i++) {
			if (l[i] ~ /(^|[^[:alnum:]_])(read|frontend)([^[:alnum:]_]|$)/)
				uses++
			if (l[i] ~ /^\tstd::unique_ptr<const satip::SignalGauge> gauge\(new satip::SignalGauge\(read, frontend\)\);[ \t]*$/ && !loop)
				gauges++
			if (l[i] ~ /(^|[^[:alnum:]_])while[ \t]*\(running\)/)
				loop = 1
			if (l[i] ~ /(^|[^[:alnum:]_])setSignal[ \t]*\(/) {
				told++
				if (i > 1 && l[i] ~ /^[ \t]*out[.]setSignal\(gauge->last\(\)\);[ \t]*$/ &&
				    l[i - 1] ~ /^[ \t]*out[.]setPids\(gets\);[ \t]*$/)
					last++
			}
		}
		print uses + 0, gauges + 0, told + 0, last + 0
	}' "$tmp/fn"`
if [ "$1" != 1 ] || [ "$2" != 1 ]; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::run uses its frontend or what reads it in $1 statements, $2 of them a gauge it has from before its loop on; one, so" >&2
	fail=1
fi
if [ "$3" != 1 ] || [ "$4" != 1 ]; then
	echo "src/driver/satip/satipstream.cpp: CSatipStream::run sets the signal it tells in $3 places, $4 of them to the last reading of the gauge, with the pids; one, so" >&2
	fail=1
fi
# What reads the frontend asks it for its signal alone, and gets to the lend.
strip "$SRC/src/driver/satip/satipsource.cpp" > "$tmp/source"
body 'Reading readFrontend(' < "$tmp/source" > "$tmp/fn"
[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no readFrontend in src/driver/satip/satipsource.cpp" >&2; exit 1; }
sed 1d "$tmp/fn" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//' | grep -v -E '^[{}]?$' > "$tmp/got" || true
cat > "$tmp/want" <<'WANT'
const CFrontend *fe = static_cast<const CFrontend *>(frontend);
return Reading(fe->getSignalStrength(), fe->getSignalNoiseRatio());
WANT
cmp -s "$tmp/got" "$tmp/want" || {
	echo "src/driver/satip/satipsource.cpp: readFrontend, which runs on a thread of a lend, does not ask the frontend for its strength and ratio and nothing else:" >&2
	sed 's/^/  /' "$tmp/got" >&2
	fail=1
}
strip "$SRC/src/driver/satip/satipbackend.cpp" > "$tmp/backend"
for pair in 'source|src/driver/satip/satipsource.cpp|backend = new ZapitBackend(readFrontend);' \
	    'backend|src/driver/satip/satipbackend.cpp|ZapitBackend::ZapitBackend(ReadFrontend _read) : read(_read)' \
	    'backend|src/driver/satip/satipbackend.cpp|la.read = read;' \
	    'streamts|src/driver/streamts.cpp|ask.ssrc, tuned, ask.count, ask.read);' \
	    'stream|src/driver/satip/satipstream.cpp|const std::shared_ptr<satip::SenderCount> &_count, satip::ReadFrontend _read)' \
	    'stream|src/driver/satip/satipstream.cpp|satip::kRtcpEveryMs)), read(_read),'; do
	t=${pair%%|*}
	pair=${pair#*|}
	n=`grep -c -F -- "${pair#*|}" "$tmp/$t" || true`
	[ "$n" -eq 1 ] || {
		echo "${pair%%|*}: \"${pair#*|}\" stands there $n times; once, or a lend tells no signal" >&2
		fail=1
	}
done

# 4. Each change of the table of sessions that can renew or end an ask is
#    made under the lock of the queue, and the queue is settled right after
#    it, before the lock is given back. The call is a statement on a line
#    of its own, however its blanks are set; one that runs over a line end
#    is counted and does not pass. Sessions that end in one hold end in
#    one call, the only statement between the two. The lock is taken by a
#    statement of its own behind the end of a statement or of a block, not
#    as what a condition or a loop before it runs. The calls are counted on
#    the table's own name, so the file holds no reference or pointer to the
#    table, by its type or by what it is bound to, through which a call
#    would go uncounted.
strip "$SRC/src/driver/satip/satipserver.cpp" > "$tmp/server"
if awk '
	{ text = text " " $0 }
	END {
		bad = text ~ /(^|[^[:alnum:]_])(satip[ \t]*::[ \t]*)?Sessions[ \t]*(const[ \t]*)?[&*]/
		while (match(text, /(^|[^[:alnum:]_.])sessions[ \t]*/)) {
			after = substr(text, RSTART + RLENGTH, 1)
			if (after != "." && after != "(")
				bad = 1
			text = substr(text, RSTART + RLENGTH)
		}
		exit !bad
	}' "$tmp/server"; then
	echo "src/driver/satip/satipserver.cpp: the table of sessions is reached through a reference or a pointer, which the count of its calls does not see" >&2
	fail=1
fi
for name in request tick endKeys endAll rekey; do
	call="sessions[ \t]*[.][ \t]*$name[ \t]*[(]"
	set -- `awk -v call="$call" '
		{ text = text " " $0 }
		!/^[ \t]*$/ { l[++k] = $0 }
		END {
			while (match(text, call)) {
				n++
				text = substr(text, RSTART + RLENGTH)
			}
			alone = "^[ \t]*" call "[^;]*[)];[ \t]*$"
			for (i = 2; i + 2 <= k; i++) {
				if (l[i] !~ alone)
					continue
				j = i - 1
				if (j > 1 && l[j - 1] ~ /[;{}][ \t]*$/ &&
				    l[j] ~ /^[ \t]*pthread_mutex_lock\(&lock\);[ \t]*$/ &&
				    l[i + 1] ~ /^[ \t]*settleAsksLocked\(\);[ \t]*$/ &&
				    l[i + 2] ~ /^[ \t]*pthread_mutex_unlock\(&lock\);[ \t]*$/)
					ok++
			}
			print n + 0, ok + 0
		}' "$tmp/server"`
	n="$1"
	ok="$2"
	if [ "$n" -lt 1 ] || [ "$ok" != "$n" ]; then
		echo "src/driver/satip/satipserver.cpp: sessions.$name(...) is called in $n places, $ok of them with the queue of asks settled under its lock; all of them, so" >&2
		fail=1
	fi
done

# 5. The SAT>IP server starts and stops after the stream server: started in
#    one place, stopped by the teardown and by the one beside a busy GUI.
strip "$SRC/src/neutrino.cpp" > "$tmp/neutrino"
order() {
	# $1 what, $2 the stream server's call, $3 the SAT>IP server's, $4 the text read, $5 its name
	a=`grep -n -F "$2" "$4" | cut -d: -f1`
	b=`grep -n -F "$3" "$4" | cut -d: -f1`
	case "$a:$b" in
	*[!0-9:]*|:*|*:)
		echo "src/neutrino.cpp: expected one $2 and one $3$5" >&2
		fail=1
		return
		;;
	esac
	[ "$a" -lt "$b" ] || {
		echo "src/neutrino.cpp: the SAT>IP server $1 before the stream server$5" >&2
		fail=1
	}
}
order starts 'CStreamManager::getInstance()->Start()' 'satip::startServer(' "$tmp/neutrino" ''
for f in 'void stop_daemons(' 'static void endBesideGui('; do
	body "$f" < "$tmp/neutrino" > "$tmp/fn"
	order stops 'CStreamManager::getInstance()->Stop()' 'satip::stopServer(' "$tmp/fn" " in ${f%(}"
done
n=`grep -c -F 'satip::stopServer(' "$tmp/neutrino" || true`
[ "$n" -eq 2 ] || {
	echo "src/neutrino.cpp: the SAT>IP server is stopped in $n places, expected the two teardowns" >&2
	fail=1
}

# 6. A lend takes a tuner of the box, and none of what a network tuner
#    receives. streamadmission decides on the facts; here they are filled.
strip "$SRC/src/zapit/zapit.cpp" | body 'class CZapit::StreamHoldOps' > "$tmp/fn"
[ -s "$tmp/fn" ] || { echo "check-stream-lend.sh: no class CZapit::StreamHoldOps in src/zapit/zapit.cpp" >&2; exit 1; }
for what in 'lend(!needs_pids)' 'f.lend = lend;' 'networkReceives(channel_obj)' 'zapit.config.noSameFE, lend);'; do
	grep -q -F -- "$what" "$tmp/fn" || {
		echo "src/zapit/zapit.cpp: StreamHoldOps does not hold $what: a lend could take or hand on a network tuner" >&2
		fail=1
	}
done
strip "$SRC/src/zapit/femanager.cpp" | body 'CFrontend * CFEManager::pickIdleForStream(' > "$tmp/fn"
tr -d ' \t\n' < "$tmp/fn" | grep -q -F 'if(own_only&&fes[i]->isNetwork())views[i].usable=false;' || {
	echo "src/zapit/femanager.cpp: pickIdleForStream offers a network tuner to a stream that asks for one of the box" >&2
	fail=1
}
strip "$SRC/src/driver/satip/satipsource.cpp" | body 'unsigned buildSats(' > "$tmp/fn"
grep -q -F 'fe->isNetwork()' "$tmp/fn" || {
	echo "src/driver/satip/satipsource.cpp: buildSats lists the satellites of network tuners as the box's own" >&2
	fail=1
}

exit $fail
