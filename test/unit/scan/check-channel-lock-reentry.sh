#!/bin/sh
# The channel lock is not one a thread may take twice: a hold of it that calls
# a function which takes it again stops that thread for good. The renumbering
# holds it for a whole walk and runs at every bouquet load, start-up included,
# so such a call there would stop the box from starting.
#
# What this holds the tree to: no hold of the channel lock takes it again, by a
# second guard, a LockChannels() or a lock of its mutex (also on the line that
# starts the hold) or by calling a function that takes the lock itself, and no
# hold waits on another thread - no call to the channel daemon's client, no join
# of a thread, no exchange over a socket: should that thread wait on this lock
# meanwhile, both stand still until a wait between them gives up, and for good
# where none does. The client is called through g_Zapit, through the web
# server's Zapit, or through an object of its class that the file or its header
# declares, every name such a declaration gives on its line; a name it gives on
# a later line is not seen, nor a client that a template such as a smart
# pointer holds. Nor does a hold ask the recorder, or the zap rule that asks
# it: a recording that starts holds the recorder's lock while zapit tunes for
# it and reads the new PMT under this lock.
#
# The line that starts a hold is read as a whole: each guard it declares, each
# LockChannels() and each lock of the mutex on it counts, and what it releases
# does not, so a line that takes the lock, releases it and takes it again reads
# as taking it twice. A lock of the mutex is one by ScopedLock or by its
# lock(), also with blanks before the parenthesis.
#
# A function whose name ends in Locked counts as one whose caller holds the
# lock: its body is read as a hold, and it is called only from a hold, or from
# one of the two functions named below whose callers hold it. That goes by the
# name alone. In the files of OTHER_LOCKED, which have functions so named for
# other locks, such a name counts for nothing. In neutrino.cpp,
# coreapi::remoteControlLocked() belongs to the remote control lock; its body
# is read as a hold, and it calls nothing these rules know.
#
# The functions that take the lock are read out of the files that define them,
# members and free functions alike, so one that starts taking it is held to
# this without being written down here; their Locked forms, for a caller
# holding the lock already, do not count. A function there that calls one of
# them takes the lock as well, and so on, so a hold calling it is found too.
# Calls through another file than those, or through a pointer, are not seen.
#
# The bouquet lists of the GUI have an addBouquet of their own, which takes no
# lock, beside the bouquet manager's, which takes it, and the names alone do
# not tell the two apart. In src/neutrino.cpp the addBouquet of a call
# X->addBouquet( or ::X->addBouquet( is therefore not counted when X is one of
# the lists channelsInit() replaces (read from its assignments, as
# check-channellist-invalidation.sh reads them) and is declared at file level
# as CBouquetList *. Only that token is exempt, not the line: another call on
# it, in the arguments too, is checked as before. Before X or ::X there is,
# blanks aside, the start of the line, =, (, ,, ;, {, ! or the word return; at
# the start of a line, the last line before it that is not blank does not end
# in ., -> or ::, and before ::X not in a name or >. No local variable and no
# parameter in that file may carry the name of such a list.
#
# None of this can be linked into the test binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-channel-lock-reentry.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
for f in "$HERE/strip-comments.awk" "$HERE/blank-if0.awk" "$HERE/channel-holds.awk" "$HERE/assigned-lists.awk"; do
	[ -r "$f" ] || { echo "check-channel-lock-reentry.sh: cannot read $f" >&2; exit 1; }
done

# Where the lock-taking functions are defined, and where the lock is held.
DEFINERS="src/zapit/getservices.cpp src/zapit/bouquets.cpp src/zapit/zapit.cpp \
	src/zapit/scanpmt.cpp src/driver/pictureviewer/pictureviewer.cpp"
HOLDERS="src/zapit/getservices.cpp src/zapit/bouquets.cpp src/zapit/zapit.cpp \
	src/zapit/scanpmt.cpp src/zapit/scan.cpp src/zapit/scansdt.cpp src/zapit/fastscan.cpp \
	src/driver/scanepg.cpp src/driver/pictureviewer/pictureviewer.cpp \
	src/gui/channellist.cpp src/gui/bedit/bouqueteditor_bouquets.cpp \
	src/gui/bedit/bouqueteditor_channels.cpp src/coreapi/box/channelsource_real.cpp \
	src/neutrino.cpp src/driver/record.cpp"
# Files that hold the lock as well but have functions ending in Locked that
# belong to other locks: their holds are checked, those names count for nothing.
OTHER_LOCKED="src/nhttpd/tuxboxapi/controlapi.cpp src/driver/streamts.cpp"

# Functions that call a Locked form outside a hold of their own, because every
# way to them holds the lock: ParseChannels is reached only from the service
# load's hold, through FindTransponder and ParseTransponders, and
# forgetBorrowedChannels is handed to that load, which calls it in its hold.
CONTEXT_HELD="src/zapit/getservices.cpp:ParseChannels src/zapit/zapit.cpp:forgetBorrowedChannels"
for f in $DEFINERS $HOLDERS $OTHER_LOCKED; do
	[ -r "$SRC/$f" ] || { echo "check-channel-lock-reentry.sh: cannot read $SRC/$f" >&2; exit 1; }
done

fail() {
	echo "check-channel-lock-reentry.sh: $*" >&2
	exit 1
}

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
holds() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1" | awk -f "$HERE/blank-if0.awk" | \
		awk -v otherlocked="${2:-0}" -f "$HERE/channel-holds.awk"
}

# Every function whose body takes the lock, by the name it is called under, and
# every one that calls such a function, until nothing more is added.
for f in $DEFINERS; do
	holds "$SRC/$f"
done | awk -F '\t' '
	$4 != "" {
		fn = $4
		text = $0
		sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
		if (fn !~ /Locked$/ &&
		    (index(text, "CServiceManager::ChannelGuard") > 0 || text ~ /(^|[^A-Za-z_0-9])LockChannels[ \t]*\(/ ||
		     (index(text, "channels_mutex") > 0 && (index(text, "ScopedLock") > 0 || text ~ /\.[ \t]*lock[ \t]*\(/))))
			taking[fn] = 1
		if (text ~ /^[A-Za-z_~]/ && text !~ /;[ \t]*$/)
			next
		rest = text
		while (match(rest, /[A-Za-z_][A-Za-z_0-9]*[ \t]*\(/)) {
			name = substr(rest, RSTART, RLENGTH)
			before = (RSTART > 1) ? substr(rest, RSTART - 1, 1) : ""
			rest = substr(rest, RSTART + RLENGTH)
			sub(/[ \t]*\($/, "", name)
			if (before !~ /[A-Za-z_0-9]/ && name != fn)
				calls[fn, name] = 1
		}
	}
	END {
		do {
			added = 0
			for (pair in calls) {
				split(pair, p, SUBSEP)
				if ((p[2] in taking) && !(p[1] in taking) && p[1] !~ /Locked$/) {
					taking[p[1]] = 1
					added = 1
				}
			}
		} while (added)
		for (fn in taking)
			print fn
	}
' | sort -u > "$tmp/taking"

# The tree held more than twenty of them when this was written; fewer means the
# reading has stopped matching.
n=`awk 'END { print NR }' "$tmp/taking"`
if [ "$n" -lt 20 ]; then
	echo "check-channel-lock-reentry.sh: only $n functions that take the channel lock" >&2
	echo "  were read out of the source, so the scan has stopped matching" >&2
	exit 1
fi
for want in addService removeService addBouquet deleteBouquet ResetChannelNumbers setBouquetLock \
		toggleBouquetLock renumServices; do
	grep -qx "$want" "$tmp/taking" || {
		echo "check-channel-lock-reentry.sh: $want is not among the functions read as taking" >&2
		echo "  the channel lock, so the scan has stopped matching" >&2
		exit 1
	}
done

# The bouquet lists whose addBouquet is exempt (see the top): replaced by
# channelsInit and declared at file level of src/neutrino.cpp as
# CBouquetList *, one declaration per line.
awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/src/neutrino.cpp" | awk -f "$HERE/blank-if0.awk" > "$tmp/neutrino" ||
	fail "cannot read src/neutrino.cpp"
awk '
	found == 0 && /^void CNeutrinoApp::channelsInit[ \t]*\(/ { found = 1 }
	found == 1 {
		print
		n = length($0)
		for (i = 1; i <= n; i++) {
			c = substr($0, i, 1)
			if (c == "{") { depth++; opened = 1 }
			else if (c == "}") { depth--; if (opened && depth == 0) exit }
		}
	}
' "$tmp/neutrino" > "$tmp/channelsinit" || fail "cannot read the body of channelsInit"
awk -f "$HERE/assigned-lists.awk" "$tmp/channelsinit" > "$tmp/replaced.all" || fail "cannot read the lists channelsInit replaces"
sort -u "$tmp/replaced.all" > "$tmp/replaced" || fail "cannot read the lists channelsInit replaces"
awk '
	depth == 0 && match($0, /^CBouquetList[ \t]*\*[ \t]*[A-Za-z_][A-Za-z_0-9]*[ \t]*;/) {
		s = substr($0, RSTART, RLENGTH)
		sub(/^CBouquetList[ \t]*\*[ \t]*/, "", s)
		sub(/[ \t]*;$/, "", s)
		print s
	}
	{
		n = length($0)
		for (i = 1; i <= n; i++) {
			c = substr($0, i, 1)
			if (c == "{") depth++
			else if (c == "}") depth--
		}
	}
' "$tmp/neutrino" > "$tmp/declared.all" || fail "cannot read the bouquet lists of src/neutrino.cpp"
sort -u "$tmp/declared.all" > "$tmp/declared" || fail "cannot read the bouquet lists of src/neutrino.cpp"
bouquetlists=`comm -12 "$tmp/replaced" "$tmp/declared" | tr '\n' ' '`

# The receiver of an exempt call has to be the list itself, so no local
# variable and no parameter in src/neutrino.cpp carries the name of one: a
# name inside braces or parentheses whose token before it is a type (a name
# other than a keyword, or a > that closes a template argument list), also
# behind * or &, or the comma of a declaration whose type and first name
# start the line, after its last ;, { or } and after a for, if, while or
# switch with its parenthesis. The token before a name at the start of a line,
# or behind nothing but * and & there, is the end of the last line before it
# that is not blank.
awk -v names="$bouquetlists" '
	function isid(c) {
		return c ~ /[A-Za-z0-9_]/
	}
	# whether the text before a name ends in a type, or in the comma of a
	# declaration that starts on the line; prev is the last line before it
	# that is not blank, read when nothing but * and & stand before the name
	function typed(t, prev,    w, d) {
		sub(/[ \t]*$/, "", t)
		if (t ~ /(->|\.|::)$/)
			return 0
		while (t ~ /[*&]$/ || t ~ /(^|[^A-Za-z0-9_])const$/) {
			if (t ~ /[*&]$/)
				t = substr(t, 1, length(t) - 1)
			else
				t = substr(t, 1, length(t) - 5)
			sub(/[ \t]*$/, "", t)
			if (t ~ /(->|\.|::)$/)
				return 0
		}
		if (t ~ /^[ \t]*$/)
			return (prev == "") ? 0 : typed(prev, "")
		if (t ~ /,$/) {
			d = t
			sub(/^.*[;{}]/, "", d)
			sub(/^[ \t]*(for|if|while|switch)[ \t]*\(/, "", d)
			if (!match(d, /^[ \t]*((const|static|volatile|unsigned|signed|struct|class|register)[ \t]+)*(::[ \t]*)?[A-Za-z_][A-Za-z0-9_]*([ \t]*::[ \t]*[A-Za-z_][A-Za-z0-9_]*)*([ \t]*<[^;]*>)?[ \t*&]+(const[ \t]+)?[A-Za-z_][A-Za-z0-9_]*/))
				return 0
			match(d, /[A-Za-z_][A-Za-z0-9_]*/)
			return !(substr(d, RSTART, RLENGTH) in keyword)
		}
		if (t ~ />$/)
			return t !~ /->$/
		if (!match(t, /[A-Za-z_][A-Za-z0-9_]*$/))
			return 0
		w = substr(t, RSTART)
		return !(w in keyword)
	}
	BEGIN {
		n = split(names, a, " ")
		for (i = 1; i <= n; i++)
			list[a[i]] = 1
		n = split("return delete case else do throw sizeof new goto", a, " ")
		for (i = 1; i <= n; i++)
			keyword[a[i]] = 1
	}
	$0 !~ /^[ \t]*#/ {
		line = $0
		rest = line
		off = 0
		while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
			w = substr(rest, RSTART, RLENGTH)
			pos = off + RSTART
			off += RSTART + RLENGTH - 1
			rest = substr(rest, RSTART + RLENGTH)
			if (!(w in list))
				continue
			head = substr(line, 1, pos - 1)
			b = braces; q = parens
			n = length(head)
			for (i = 1; i <= n; i++) {
				c = substr(head, i, 1)
				if (c == "{") b++
				else if (c == "}") b--
				else if (c == "(") q++
				else if (c == ")") q--
			}
			if (b <= 0 && q <= 0)
				continue
			if (typed(head, lastnb))
				print "  src/neutrino.cpp:" NR ": declares " w " inside a function or a parameter list, the name of a bouquet list whose addBouquet is exempt: " line
		}
	}
	{
		n = length($0)
		for (i = 1; i <= n; i++) {
			c = substr($0, i, 1)
			if (c == "{") braces++
			else if (c == "}") braces--
			else if (c == "(") parens++
			else if (c == ")") parens--
		}
		if ($0 ~ /[^ \t]/)
			lastnb = $0
	}
' "$tmp/neutrino" > "$tmp/findings" || fail "cannot read the declarations of src/neutrino.cpp"

bad=0
for f in $HOLDERS $OTHER_LOCKED; do
	case " $OTHER_LOCKED " in
	*" $f "*) ownlocked=0 ;;
	*) ownlocked=1 ;;
	esac
	holds "$SRC/$f" $((1 - ownlocked)) > "$tmp/marked"
	# the objects of the client class this file declares, in it or in its
	# header, read with comments, strings and #if 0 blocks blanked: every name
	# a declaration of that class gives on its line, the class also written
	# with a leading ::, the name also after a "*" or "&", a const or a
	# volatile; a tool that fails here stops the check
	: > "$tmp/clients.src"
	for x in "$SRC/$f" "$SRC/${f%.cpp}.h"; do
		[ -r "$x" ] || continue
		{ awk -v keepstrings=0 -v blockspace=1 -f "$HERE/strip-comments.awk" "$x" > "$tmp/clients.strip" &&
			awk -f "$HERE/blank-if0.awk" "$tmp/clients.strip" >> "$tmp/clients.src"; } ||
			fail "cannot read the client objects of ${x#"$SRC"/}"
	done
	clients=`awk '
		{
			s = $0
			while (match(s, /(^|[^A-Za-z_0-9:])(::)?CZapitClient[ \t*&]+((const|volatile)[ \t*&]+)*[A-Za-z_][A-Za-z_0-9]*/)) {
				m = substr(s, RSTART, RLENGTH)
				s = substr(s, RSTART + RLENGTH)
				sub(/^.*CZapitClient[ \t*&]+((const|volatile)[ \t*&]+)*/, "", m)
				seen[m] = 1
				# the further names of the declaration, up to its end
				depth = 0
				n = length(s)
				for (i = 1; i <= n; i++) {
					c = substr(s, i, 1)
					if (c == "(" || c == "{" || c == "[")
						depth++
					else if (c == ")" || c == "}" || c == "]") {
						if (depth == 0)
							break
						depth--
					} else if (c == ";" && depth == 0)
						break
					else if (c == "," && depth == 0) {
						if (!match(substr(s, i + 1), /^[ \t*&]*((const|volatile)[ \t*&]+)*[A-Za-z_][A-Za-z_0-9]*[ \t]*([,;={(]|$)/))
							break
						m = substr(s, i + 1, RLENGTH)
						sub(/^[ \t*&]*((const|volatile)[ \t*&]+)*/, "", m)
						sub(/[ \t]*[,;={(]?$/, "", m)
						seen[m] = 1
					}
				}
				s = substr(s, i)
			}
		}
		END { for (m in seen) printf "%s ", m }
	' "$tmp/clients.src"` || fail "cannot read the client objects of $f"
	awk -F '\t' -v file="$f" -v takers="$tmp/taking" -v context="$CONTEXT_HELD" -v ownlocked="$ownlocked" \
			-v clientnames="$clients" -v bouquetlists="$bouquetlists" '
		# whether the text before an addBouquet in src/neutrino.cpp ends in
		# X-> or ::X-> with X a bouquet list whose addBouquet is exempt, and
		# X or ::X stands where a whole expression starts (see the top)
		function listcall(head,    h, x, scoped, c) {
			if (file != "src/neutrino.cpp")
				return 0
			h = head
			sub(/[ \t]*$/, "", h)
			if (h !~ /->$/)
				return 0
			h = substr(h, 1, length(h) - 2)
			sub(/[ \t]*$/, "", h)
			if (!match(h, /[A-Za-z_][A-Za-z_0-9]*$/))
				return 0
			x = substr(h, RSTART)
			if (!(x in exempt))
				return 0
			h = substr(h, 1, RSTART - 1)
			sub(/[ \t]*$/, "", h)
			scoped = 0
			if (h ~ /::$/) {
				scoped = 1
				h = substr(h, 1, length(h) - 2)
				sub(/[ \t]*$/, "", h)
			}
			if (h == "") {
				h = lastnb
				sub(/[ \t]*$/, "", h)
				if (h ~ /(\.|->|::)$/)
					return 0
				if (scoped && h ~ /[A-Za-z_0-9>]$/)
					return 0
				return 1
			}
			c = substr(h, length(h), 1)
			if (index("=(,;{!", c) > 0)
				return 1
			return h ~ /(^|[^A-Za-z_0-9])return$/
		}
		BEGIN {
			while ((getline name < takers) > 0) taking[name] = 1
			n = split(context, c, " ")
			for (i = 1; i <= n; i++) held_by_caller[c[i]] = 1
			n = split(clientnames, c, " ")
			for (i = 1; i <= n; i++) client[c[i]] = 1
			n = split(bouquetlists, c, " ")
			for (i = 1; i <= n; i++) exempt[c[i]] = 1
		}
		# the last line before this one that is not blank, for listcall
		{
			lastnb = nb
			t = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", t)
			if (t ~ /[^ \t]/)
				nb = t
		}
		$3 == 1 && (index($0, "CServiceManager::ChannelGuard") > 0 || $0 ~ /(^|[^A-Za-z_0-9])LockChannels[ \t]*\(/ ||
		            (index($0, "channels_mutex") > 0 && (index($0, "ScopedLock") > 0 || $0 ~ /\.[ \t]*lock[ \t]*\(/))) {
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			print "  " file ":" $1 ": takes the lock again inside a hold of it: " text
		}
		# The line that starts a hold takes the lock once: a guard declaration
		# counts once, or twice when it declares a second guard after the
		# first (a pointer or a reference after the comma is none), and each
		# LockChannels() and each lock of channels_mutex, by ScopedLock or
		# lock(), counts once; a release on the line counts for nothing.
		$3 == 0 && $2 == 1 {
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			takes = 0
			rest = text
			while ((k = index(rest, "CServiceManager::ChannelGuard")) > 0) {
				rest = substr(rest, k + 29)
				takes++
				if (rest ~ /^[ \t]+[A-Za-z_][A-Za-z_0-9]*[ \t]*([({][^)}]*[)}])?[ \t]*,[ \t]*[A-Za-z_]/)
					takes++
			}
			rest = text
			while (match(rest, /(^|[^A-Za-z_0-9])LockChannels[ \t]*\(/)) {
				rest = substr(rest, RSTART + RLENGTH)
				takes++
			}
			if (index(text, "ScopedLock") > 0 || text ~ /\.[ \t]*lock[ \t]*\(/) {
				rest = text
				while (match(rest, /channels_mutex[ \t]*([)}]|\.[ \t]*lock[ \t]*\()/)) {
					rest = substr(rest, RSTART + RLENGTH)
					takes++
				}
			}
			if (takes > 1)
				print "  " file ":" $1 ": takes the lock again inside a hold of it: " text
		}
		# A Locked form called on a line no hold covers, outside the functions
		# whose callers hold the lock. A definition line names, it does not call.
		ownlocked && $2 == 0 && !((file ":" $4) in held_by_caller) {
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			if (text ~ /^[A-Za-z_~]/ && text !~ /;[ \t]*$/)
				next
			rest = text
			while (match(rest, /[A-Za-z_][A-Za-z_0-9]*Locked[ \t]*\(/)) {
				name = substr(rest, RSTART, RLENGTH)
				before = (RSTART > 1) ? substr(rest, RSTART - 1, 1) : ""
				rest = substr(rest, RSTART + RLENGTH)
				sub(/[ \t]*\($/, "", name)
				if (before !~ /[A-Za-z_0-9]/)
					print "  " file ":" $1 ": calls " name " outside a hold of the lock: " text
			}
		}
		$2 == 1 {
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			# A definition line names the function, it does not call it.
			if (text ~ /^[A-Za-z_~]/ && text !~ /;[ \t]*$/)
				next
			rest = text
			off = 0
			while (match(rest, /[A-Za-z_][A-Za-z_0-9]*[ \t]*\(/)) {
				name = substr(rest, RSTART, RLENGTH)
				before = (RSTART > 1) ? substr(rest, RSTART - 1, 1) : ""
				head = substr(text, 1, off + RSTART - 1)
				off += RSTART + RLENGTH - 1
				rest = substr(rest, RSTART + RLENGTH)
				sub(/[ \t]*\($/, "", name)
				if (before ~ /[A-Za-z_0-9]/)
					continue
				if (name == "addBouquet" && listcall(head))
					continue
				if (name in taking)
					print "  " file ":" $1 ": calls " name " under the lock: " text
			}
			waits = (text ~ /g_Zapit->|Zapit->|(^|[^A-Za-z_0-9]|pthread_)join[ \t]*\(|LogoStop[ \t]*\(|send_data[ \t]*\(|receive_[a-z]+[ \t]*\(/)
			rest = text
			while (!waits && match(rest, /[A-Za-z_][A-Za-z_0-9]*[ \t]*(->|\.)[ \t]*[A-Za-z_][A-Za-z_0-9]*[ \t]*\(/)) {
				obj = substr(rest, RSTART, RLENGTH)
				before = (RSTART > 1) ? substr(rest, RSTART - 1, 1) : ""
				rest = substr(rest, RSTART + RLENGTH)
				sub(/[ \t]*(->|\.).*$/, "", obj)
				if (before !~ /[A-Za-z_0-9]/ && (obj in client))
					waits = 1
			}
			if (waits)
				print "  " file ":" $1 ": waits on another thread under the lock: " text
			if (text ~ /CRecordManager::|(^|[^A-Za-z_0-9])(applicationCanZap|zapPossible|SameTP|SameTPWhileRecording)[ \t]*\(/)
				print "  " file ":" $1 ": asks the recorder under the lock: " text
		}
	' "$tmp/marked" >> "$tmp/findings"
done

if [ -s "$tmp/findings" ]; then
	echo "check-channel-lock-reentry.sh: a hold of the channel lock calls what takes it again" >&2
	echo "  or waits on another thread, or a Locked form is called outside a hold:" >&2
	cat "$tmp/findings" >&2
	bad=1
fi

exit $bad
