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
# The load lock (service_load_mutex) comes before the channel lock, never
# under it: the service load and the GUI's channelsInit() take it first. So no
# hold names it or LoadGuard, and none calls a function that takes it.
#
# The line that starts a hold is read as a whole: each guard it declares, each
# LockChannels() and each lock of the mutex on it counts, and what it releases
# does not, so a line that takes the lock, releases it and takes it again reads
# as taking it twice. A lock of the mutex is one by ScopedLock or by its
# lock(), also with blanks before the parenthesis.
#
# A function whose name ends in Locked counts as one whose caller holds the
# lock: its body is read as a hold, and it is called only from a hold, or from
# one of the functions of CONTEXT_HELD below, whose callers hold it. That goes by the
# name alone. In the files of OTHER_LOCKED, which have functions so named for
# other locks, such a name counts for nothing. In neutrino.cpp,
# coreapi::remoteControlLocked() belongs to the remote control lock; its body
# is read as a hold, and it calls nothing these rules know.
#
# The functions named in CONTEXT_HELD are reached only from holds. Their
# bodies are read as holds as well, under every rule here, and their findings
# say "inherited".
#
# The functions that take the lock are read out of the files that define them,
# members and free functions alike, so one that starts taking it is held to
# this without being written down here; their Locked forms, for a caller
# holding the lock already, do not count, and invalidateChannelLists(true),
# for a caller that holds it, does not count as taking it by its own lock; a
# function it calls that takes the lock counts, and so does all else it does.
# A function there that calls one of them takes the lock as well, and
# so on, so a hold calling it is found too. The functions that take the load
# lock, those that wait on another thread and those that ask the recorder are
# read the same way, by the patterns above, the client only through g_Zapit
# and Zapit: an object of its class is seen in a hold of the channel lock
# alone, not in these functions and not under the load lock alone.
# Calls through another file than those, or through a pointer, are not seen,
# nor a helper in a header; the spelling rule below keeps the locks out of
# headers.
#
# The service load holds the load lock for its whole run and the channel lock
# from where it reads the channel map: in CServiceManager::LoadServices both
# are named ScopedLock objects that stand straight in the function body,
# outside every preprocessor condition that opens in it, the load lock as its
# first statement, a preprocessor line before it counting as one.
# What runs between the two holds the load lock alone, and channelsInit()
# waits for it there: it calls nothing that takes the load lock, waits on
# another thread or asks the recorder. Taking the channel lock is allowed
# there, as that is the order. The same holds between the LoadGuard and the
# ChannelGuard of channelsInit().
#
# Spelling: as a helper in a header is not read, the locks are named only
# where this check reads them, comments aside:
# - service_load_mutex in src/zapit/getservices.h (its declaration and the
#   class LoadGuard) and in CServiceManager::LoadServices;
# - LoadGuard in getservices.h (the class) and once in channelsInit();
# - channels_mutex, LockChannels, UnlockChannels and ChannelGuard in no header
#   but getservices.h, and there only at the declaration, at LockChannels,
#   TryLockChannels and UnlockChannels and in the class ChannelGuard;
# - TryLockChannels in getservices.h only, at its definition and in the class
#   ChannelGuard: a guard that does not wait is read as any other;
# - the same names in no source file under src/ and lib/ but those of HOLDERS
#   and OTHER_LOCKED, whose holds this reads;
# - channels_mutex in no source file but src/zapit/getservices.cpp, and there
#   only as OpenThreads::ScopedLock<OpenThreads::Mutex> lock(channels_mutex);.
# ChannelGuard counts as a whole word, written with CServiceManager:: or
# without it.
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
	src/zapit/scanpmt.cpp src/zapit/pat.cpp src/driver/pictureviewer/pictureviewer.cpp \
	src/neutrino.cpp src/driver/scanepg.cpp src/zapit/channel.cpp src/eitd/xmlutil.cpp \
	src/driver/satip/satipsource.cpp src/zapit/frontend.cpp"
HOLDERS="src/zapit/getservices.cpp src/zapit/bouquets.cpp src/zapit/zapit.cpp \
	src/zapit/scanpmt.cpp src/zapit/pat.cpp src/zapit/scan.cpp src/zapit/scansdt.cpp src/zapit/fastscan.cpp \
	src/zapit/frontend.cpp \
	src/driver/scanepg.cpp src/driver/pictureviewer/pictureviewer.cpp \
	src/gui/channellist.cpp src/gui/epgplus.cpp src/gui/epgview.cpp \
	src/gui/bedit/bouqueteditor_bouquets.cpp \
	src/gui/bedit/bouqueteditor_channels.cpp src/coreapi/box/channelsource_real.cpp \
	src/neutrino.cpp src/driver/record.cpp src/eitd/xmlutil.cpp \
	src/driver/satip/satipsource.cpp"
# Files that hold the lock as well but have functions ending in Locked that
# belong to other locks: their holds are checked, those names count for nothing.
OTHER_LOCKED="src/nhttpd/tuxboxapi/controlapi.cpp src/driver/streamts.cpp"

# Functions whose every caller holds the lock, read as holds: ParseChannels is
# reached only from the service load's hold, through FindTransponder and
# ParseTransponders, and forgetBorrowedChannels is handed to that load, which
# calls it in its hold.
CONTEXT_HELD="src/zapit/getservices.cpp:ParseChannels src/zapit/getservices.cpp:FindTransponder \
	src/zapit/getservices.cpp:ParseTransponders src/zapit/zapit.cpp:forgetBorrowedChannels"
for f in $DEFINERS $HOLDERS $OTHER_LOCKED; do
	[ -r "$SRC/$f" ] || { echo "check-channel-lock-reentry.sh: cannot read $SRC/$f" >&2; exit 1; }
done

fail() {
	echo "check-channel-lock-reentry.sh: $*" >&2
	exit 1
}

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
# each stage reads the file the one before wrote, so that a stage that fails
# fails holds() and its caller
holds() {
	awk -v keepstrings=0 -v blockspace=1 -f "$HERE/strip-comments.awk" "$1" > "$tmp/holds.strip" &&
		awk -f "$HERE/blank-if0.awk" "$tmp/holds.strip" > "$tmp/holds.src" &&
		awk -v otherlocked="${2:-0}" -f "$HERE/channel-holds.awk" "$tmp/holds.src"
}

# Every function whose body takes the channel lock, by the name it is called
# under, and every one that calls such a function, until nothing more is
# added (T); the same for the load lock (L), for a wait on another thread (W)
# and for a question to the recorder (R); and every function that takes the
# channel lock through one it calls (TC), which is what counts for a caller
# of invalidateChannelLists(true). One line per function and set.
for f in $DEFINERS; do
	holds "$SRC/$f" || fail "cannot read $f"
done > "$tmp/defined" || fail "cannot read the functions of DEFINERS"
awk -F '\t' '
	$4 != "" {
		fn = $4
		text = $0
		sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
		if (fn !~ /Locked$/ &&
		    (text ~ /(^|[^A-Za-z_0-9])ChannelGuard([^A-Za-z_0-9]|$)/ || text ~ /(^|[^A-Za-z_0-9])LockChannels[ \t]*\(/ ||
		     (index(text, "channels_mutex") > 0 && (index(text, "ScopedLock") > 0 || text ~ /\.[ \t]*lock[ \t]*\(/))))
			set["T", fn] = 1
		if (text ~ /(^|[^A-Za-z_0-9])(LoadGuard|service_load_mutex)([^A-Za-z_0-9]|$)/)
			set["L", fn] = 1
		if (text ~ /g_Zapit->|Zapit->|(^|[^A-Za-z_0-9]|pthread_)join[ \t]*\(|LogoStop[ \t]*\(|send_data[ \t]*\(|receive_[a-z]+[ \t]*\(/)
			set["W", fn] = 1
		if (text ~ /CRecordManager::|(^|[^A-Za-z_0-9])(applicationCanZap|zapPossible|SameTP|SameTPWhileRecording)[ \t]*\(/)
			set["R", fn] = 1
		if (text ~ /^[A-Za-z_~]/ && text !~ /;[ \t]*$/)
			next
		rest = text
		while (match(rest, /[A-Za-z_][A-Za-z_0-9]*[ \t]*\(/)) {
			name = substr(rest, RSTART, RLENGTH)
			before = (RSTART > 1) ? substr(rest, RSTART - 1, 1) : ""
			rest = substr(rest, RSTART + RLENGTH)
			sub(/[ \t]*\($/, "", name)
			if (before ~ /[A-Za-z_0-9]/ || name == fn)
				continue
			# for a caller that holds the lock already: its own lock does not
			# count, see TC below
			if (name == "invalidateChannelLists" && rest ~ /^[ \t]*true[ \t]*\)/) {
				if (!((fn, name) in calls))
					calls[fn, name] = 2
			} else
				calls[fn, name] = 1
		}
	}
	END {
		split("T L W R", kinds, " ")
		do {
			added = 0
			for (pair in calls) {
				split(pair, p, SUBSEP)
				# TC: takes the channel lock through a function it calls, which
				# counts for a caller of invalidateChannelLists(true) as well
				if (!(("TC", p[1]) in set) && p[1] !~ /Locked$/ &&
				    ((calls[pair] == 1 && (("T", p[2]) in set)) || (calls[pair] == 2 && (("TC", p[2]) in set)))) {
					set["TC", p[1]] = 1
					added = 1
				}
				for (k = 1; k <= 4; k++) {
					s = kinds[k]
					if (s == "T" && calls[pair] == 2 && !(("TC", p[2]) in set))
						continue
					if (((s, p[2]) in set) && !((s, p[1]) in set) && (s != "T" || p[1] !~ /Locked$/)) {
						set[s, p[1]] = 1
						added = 1
					}
				}
			}
		} while (added)
		for (pair in set) {
			split(pair, p, SUBSEP)
			print p[1] "\t" p[2]
		}
	}
' "$tmp/defined" > "$tmp/sets" || fail "cannot read the functions of DEFINERS"
for s in T L W R TC; do
	awk -F '\t' -v s=$s '$1 == s { print $2 }' "$tmp/sets" | sort -u > "$tmp/set.$s" ||
		fail "cannot sort the functions of DEFINERS"
done
cp "$tmp/set.T" "$tmp/taking"

# The tree held more than twenty of them when this was written; fewer means the
# reading has stopped matching.
n=`awk 'END { print NR }' "$tmp/taking"`
if [ "$n" -lt 20 ]; then
	echo "check-channel-lock-reentry.sh: only $n functions that take the channel lock" >&2
	echo "  were read out of the source, so the scan has stopped matching" >&2
	exit 1
fi
for want in addService removeService addBouquet deleteBouquet ResetChannelNumbers setBouquetLock \
		toggleBouquetLock renumServices getepgid; do
	grep -qx "$want" "$tmp/taking" || {
		echo "check-channel-lock-reentry.sh: $want is not among the functions read as taking" >&2
		echo "  the channel lock, so the scan has stopped matching" >&2
		exit 1
	}
done
# The same for the other sets, each with functions that are in it by their own
# body and with the floor of what the tree held when this was written.
for want in L:10:LoadServices W:20:Resume R:20:Next; do
	s=${want%%:*}
	rest=${want#*:}
	floor=${rest%%:*}
	names=${rest#*:}
	n=`awk 'END { print NR }' "$tmp/set.$s"`
	if [ "$n" -lt "$floor" ]; then
		echo "check-channel-lock-reentry.sh: only $n functions of the set $s were read out of" >&2
		echo "  the source, so the scan has stopped matching" >&2
		exit 1
	fi
	for name in `echo "$names" | tr ',' ' '`; do
		grep -qx "$name" "$tmp/set.$s" || {
			echo "check-channel-lock-reentry.sh: $name is not among the functions read into the" >&2
			echo "  set $s, so the scan has stopped matching" >&2
			exit 1
		}
	done
done

# The bouquet lists whose addBouquet is exempt (see the top): replaced by
# channelsInit and declared at file level of src/neutrino.cpp as
# CBouquetList *, one declaration per line.
awk -v keepstrings=0 -v blockspace=1 -f "$HERE/strip-comments.awk" "$SRC/src/neutrino.cpp" > "$tmp/neutrino.strip" &&
	awk -f "$HERE/blank-if0.awk" "$tmp/neutrino.strip" > "$tmp/neutrino" ||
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

# Spelling of the locks (see the top). The files are found by their raw text,
# the names counted in their prepared text; only C and C++ files are read.
rc=0
grep -rlE 'service_load_mutex|LoadGuard|channels_mutex|LockChannels|UnlockChannels|ChannelGuard' \
	"$SRC/src" "$SRC/lib" > "$tmp/spelled.files" || rc=$?
[ $rc -le 1 ] || fail "cannot search src and lib for the names of the locks"
while IFS= read -r x; do
	f=${x#"$SRC"/}
	case $f in
	*.h|*.hh|*.hpp|*.hxx) header=1 ;;
	*.c|*.cc|*.cpp|*.cxx) header=0 ;;
	*) continue ;;
	esac
	holds "$x" > "$tmp/spelled" || fail "cannot read $f"
	awk -F '\t' -v file="$f" -v header=$header -v readers=" $HOLDERS $OTHER_LOCKED " '
		BEGIN {
			gsub(/[ \t]+/, " ", readers)
			cls = ""; depth = 0; cdepth = 0; copened = 0
			nnames = split("service_load_mutex LoadGuard channels_mutex LockChannels TryLockChannels UnlockChannels ChannelGuard", names, " ")
			blank = "[ \t]*"
			scoped = "^" blank "OpenThreads::ScopedLock" blank "<" blank "OpenThreads::Mutex" blank ">[ \t]+[A-Za-z_][A-Za-z_0-9]*" blank "\\(" blank "channels_mutex" blank "\\)" blank ";" blank "$"
			lockdef = "^" blank "void[ \t]+LockChannels" blank "\\(" blank "\\)" blank "\\{" blank "channels_mutex" blank "\\." blank "lock" blank "\\(" blank "\\)" blank ";" blank "\\}" blank "$"
			trylockdef = "^" blank "bool[ \t]+TryLockChannels" blank "\\(" blank "\\)" blank "\\{" blank "return[ \t]+channels_mutex" blank "\\." blank "trylock" blank "\\(" blank "\\)" blank "==" blank "0" blank ";" blank "\\}" blank "$"
			unlockdef = "^" blank "void[ \t]+UnlockChannels" blank "\\(" blank "\\)" blank "\\{" blank "channels_mutex" blank "\\." blank "unlock" blank "\\(" blank "\\)" blank ";" blank "\\}" blank "$"
		}
		{
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			# the class LoadGuard or ChannelGuard of getservices.h this line
			# belongs to, from the line that names the class to its end
			if (file == "src/zapit/getservices.h" && cls == "" && text !~ /;[ \t]*$/ &&
			    match(text, /(^|[^A-Za-z_0-9])class[ \t]+(LoadGuard|ChannelGuard)([^A-Za-z_0-9]|$)/)) {
				cls = (index(substr(text, RSTART, RLENGTH), "LoadGuard") > 0) ? "LoadGuard" : "ChannelGuard"
				cdepth = depth
				copened = 0
			}
			incls = cls
			n = length(text)
			for (i = 1; i <= n; i++) {
				c = substr(text, i, 1)
				if (c == "{") { depth++; if (cls != "") copened = 1 }
				else if (c == "}") depth--
			}
			if (cls != "" && copened && depth <= cdepth)
				cls = ""
			for (k = 1; k <= nnames; k++) {
				w = names[k]
				if (!match(text, "(^|[^A-Za-z_0-9])" w "([^A-Za-z_0-9]|$)"))
					continue
				if (file == "src/zapit/getservices.h") {
					if (w == "service_load_mutex")
						ok = (incls == "LoadGuard" || text ~ ("^" blank "OpenThreads::Mutex[ \t]+service_load_mutex" blank ";" blank "$"))
					else if (w == "LoadGuard")
						ok = (incls == "LoadGuard")
					else if (w == "channels_mutex")
						ok = (text ~ ("^" blank "OpenThreads::Mutex[ \t]+channels_mutex" blank ";" blank "$") || text ~ lockdef || text ~ trylockdef || text ~ unlockdef)
					else if (w == "LockChannels")
						ok = (text ~ lockdef || incls == "ChannelGuard")
					else if (w == "TryLockChannels")
						ok = (text ~ trylockdef || incls == "ChannelGuard")
					else if (w == "UnlockChannels")
						ok = (text ~ unlockdef || incls == "ChannelGuard")
					else
						ok = (incls == "ChannelGuard")
				} else if (header || w == "TryLockChannels")
					ok = 0
				else if (w == "service_load_mutex")
					ok = (file == "src/zapit/getservices.cpp" && $4 == "LoadServices")
				else if (w == "LoadGuard")
					ok = (file == "src/neutrino.cpp" && $4 == "channelsInit")
				else if (w == "channels_mutex")
					ok = (file == "src/zapit/getservices.cpp" && text ~ scoped)
				else
					ok = (index(readers, " " file " ") > 0)
				if (!ok)
					print "  " file ":" $1 ": names " w " where the spelling rule does not allow it: " text
			}
		}
	' "$tmp/spelled" >> "$tmp/findings" || fail "cannot read the names of the locks in $f"
done < "$tmp/spelled.files"
loadguards=`awk '
	{
		s = $0
		while (match(s, /(^|[^A-Za-z_0-9])LoadGuard([^A-Za-z_0-9]|$)/)) {
			n++
			s = substr(s, RSTART + RLENGTH)
		}
	}
	END { print n + 0 }
' "$tmp/channelsinit"` || fail "cannot count LoadGuard in channelsInit"
[ "$loadguards" -eq 1 ] ||
	echo "  src/neutrino.cpp: channelsInit names LoadGuard $loadguards times, not once (spelling rule)" >> "$tmp/findings"

# The lifetime of both locks in CServiceManager::LoadServices, and what runs
# under the load lock alone there and in channelsInit() (see the top).
holds "$SRC/src/zapit/getservices.cpp" > "$tmp/getservices.marked" || fail "cannot read src/zapit/getservices.cpp"
holds "$SRC/src/neutrino.cpp" > "$tmp/neutrino.marked" || fail "cannot read src/neutrino.cpp"
awk -F '\t' '
	function word(s, w) {
		return match(s, "(^|[^A-Za-z_0-9])" w "([^A-Za-z_0-9]|$)")
	}
	# the depth of the braces before the name w on the line
	function depth_at(s, w,    k, i, d) {
		word(s, w)
		k = (substr(s, RSTART, length(w)) == w) ? RSTART : RSTART + 1
		d = depth
		for (i = 1; i < k; i++) {
			if (substr(s, i, 1) == "{") d++
			else if (substr(s, i, 1) == "}") d--
		}
		return d
	}
	BEGIN {
		blank = "[ \t]*"
		named = "^" blank "OpenThreads::ScopedLock" blank "<" blank "OpenThreads::Mutex" blank ">[ \t]+[A-Za-z_][A-Za-z_0-9]*" blank "\\(" blank
		found = 0; opened = 0; first = 0; depth = 0; pp = 0; loads = 0; chans = 0
	}
	$4 == "LoadServices" {
		found = 1
		text = $0
		sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
		if (opened && first == 0 && text ~ /[^ \t]/)
			first = $1 + 0
		if (word(text, "service_load_mutex")) {
			loads++
			load = $1 + 0
			loadtext = text
			loaddepth = depth_at(text, "service_load_mutex")
			loadpp = pp
		}
		if (word(text, "channels_mutex")) {
			chans++
			chan = $1 + 0
			chantext = text
			chandepth = depth_at(text, "channels_mutex")
			chanpp = pp
		}
		if (text ~ /^[ \t]*#[ \t]*if/)
			pp++
		else if (text ~ /^[ \t]*#[ \t]*endif/)
			pp--
		n = length(text)
		for (i = 1; i <= n; i++) {
			c = substr(text, i, 1)
			if (c == "{") {
				depth++
				if (!opened) {
					opened = 1
					if (substr(text, i + 1) ~ /[^ \t]/)
						first = $1 + 0
				}
			} else if (c == "}")
				depth--
		}
	}
	END {
		f = "  src/zapit/getservices.cpp:"
		if (!found) {
			print f " CServiceManager::LoadServices is not found (lifetime rule)"
			exit
		}
		if (loads != 1)
			print f " LoadServices names service_load_mutex " loads + 0 " times, not once (lifetime rule)"
		if (chans != 1)
			print f " LoadServices names channels_mutex " chans + 0 " times, not once (lifetime rule)"
		if (loads == 1) {
			if (load != first)
				print f load ": the load lock is not the first statement of LoadServices (lifetime rule): " loadtext
			if (loadtext !~ (named "service_load_mutex" blank "\\)" blank ";" blank "$"))
				print f load ": the load lock is not a named ScopedLock on a line of its own (lifetime rule): " loadtext
			if (loaddepth != 1)
				print f load ": the load lock is not taken straight in the body of LoadServices (lifetime rule): " loadtext
			if (loadpp != 0)
				print f load ": the load lock is taken under a preprocessor condition (lifetime rule): " loadtext
		}
		if (chans == 1) {
			if (chantext !~ (named "channels_mutex" blank "\\)" blank ";" blank "$"))
				print f chan ": the channel lock is not a named ScopedLock on a line of its own (lifetime rule): " chantext
			if (chandepth != 1)
				print f chan ": the channel lock is not taken straight in the body of LoadServices (lifetime rule): " chantext
			if (chanpp != 0)
				print f chan ": the channel lock is taken under a preprocessor condition (lifetime rule): " chantext
			if (loads == 1 && chan <= load)
				print f chan ": the channel lock is taken before the load lock (lifetime rule): " chantext
		}
	}
' "$tmp/getservices.marked" >> "$tmp/findings" || fail "cannot read CServiceManager::LoadServices"
# section: from the line after the one that names start to the line that
# names stop, or to the end of the block start stands in
section() {
	awk -F '\t' -v file="$1" -v fn="$2" -v start="$3" -v stop="$4" \
			-v loadf="$tmp/set.L" -v waitf="$tmp/set.W" -v recf="$tmp/set.R" '
		function word(s, w) {
			return match(s, "(^|[^A-Za-z_0-9])" w "([^A-Za-z_0-9]|$)")
		}
		BEGIN {
			while ((getline name < loadf) > 0) loadt[name] = 1
			while ((getline name < waitf) > 0) waitt[name] = 1
			while ((getline name < recf) > 0) rect[name] = 1
			state = 0; depth = 0; sdepth = 0
		}
		$4 == fn {
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			if (state == 0 && word(text, start)) {
				state = 1
				sdepth = depth
				k = (substr(text, RSTART, length(start)) == start) ? RSTART : RSTART + 1
				for (i = 1; i < k; i++) {
					if (substr(text, i, 1) == "{") sdepth++
					else if (substr(text, i, 1) == "}") sdepth--
				}
			} else if (state == 1 && word(text, stop))
				state = 2
			else if (state == 1) {
				rest = text
				while (match(rest, /[A-Za-z_][A-Za-z_0-9]*[ \t]*\(/)) {
					name = substr(rest, RSTART, RLENGTH)
					before = (RSTART > 1) ? substr(rest, RSTART - 1, 1) : ""
					rest = substr(rest, RSTART + RLENGTH)
					sub(/[ \t]*\($/, "", name)
					if (before ~ /[A-Za-z_0-9]/)
						continue
					if (name in loadt)
						print "  " file ":" $1 ": calls " name " (load lock) under the load lock alone: " text
					if (name in waitt)
						print "  " file ":" $1 ": calls " name " (waits) under the load lock alone: " text
					if (name in rect)
						print "  " file ":" $1 ": calls " name " (recorder) under the load lock alone: " text
				}
				if (text ~ /g_Zapit->|Zapit->|(^|[^A-Za-z_0-9]|pthread_)join[ \t]*\(|LogoStop[ \t]*\(|send_data[ \t]*\(|receive_[a-z]+[ \t]*\(/)
					print "  " file ":" $1 ": waits on another thread under the load lock alone: " text
				if (text ~ /CRecordManager::|(^|[^A-Za-z_0-9])(applicationCanZap|zapPossible|SameTP|SameTPWhileRecording)[ \t]*\(/)
					print "  " file ":" $1 ": asks the recorder under the load lock alone: " text
			}
			n = length(text)
			for (i = 1; i <= n; i++) {
				c = substr(text, i, 1)
				if (c == "{") depth++
				else if (c == "}") depth--
			}
			if (state == 1 && depth < sdepth)
				state = 2
		}
	' "$5"
}
section src/zapit/getservices.cpp LoadServices service_load_mutex channels_mutex "$tmp/getservices.marked" >> "$tmp/findings" ||
	fail "cannot read the section of LoadServices under the load lock alone"
section src/neutrino.cpp channelsInit LoadGuard ChannelGuard "$tmp/neutrino.marked" >> "$tmp/findings" ||
	fail "cannot read the section of channelsInit under the load lock alone"

bad=0
for f in $HOLDERS $OTHER_LOCKED; do
	case " $OTHER_LOCKED " in
	*" $f "*) ownlocked=0 ;;
	*) ownlocked=1 ;;
	esac
	holds "$SRC/$f" $((1 - ownlocked)) > "$tmp/marked" || fail "cannot read $f"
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
	awk -F '\t' -v file="$f" -v takers="$tmp/taking" -v takersc="$tmp/set.TC" -v context="$CONTEXT_HELD" -v ownlocked="$ownlocked" \
			-v clientnames="$clients" -v bouquetlists="$bouquetlists" \
			-v loadf="$tmp/set.L" -v waitf="$tmp/set.W" -v recf="$tmp/set.R" '
		# how often the text takes the channel lock: each guard it declares,
		# twice for a second guard after the first (a pointer or a reference
		# after the comma is none), each LockChannels() and each lock of
		# channels_mutex, by ScopedLock or lock(); a release counts for nothing
		function takes_of(text,    rest, takes, k) {
			takes = 0
			rest = text
			while (match(rest, /(^|[^A-Za-z_0-9])ChannelGuard([^A-Za-z_0-9]|$)/)) {
				k = (substr(rest, RSTART, 12) == "ChannelGuard") ? RSTART : RSTART + 1
				rest = substr(rest, k + 12)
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
			return takes
		}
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
			while ((getline name < takersc) > 0) takingc[name] = 1
			while ((getline name < loadf) > 0) loadt[name] = 1
			while ((getline name < waitf) > 0) waitt[name] = 1
			while ((getline name < recf) > 0) rect[name] = 1
			n = split(context, c, " ")
			for (i = 1; i <= n; i++) held_by_caller[c[i]] = 1
			n = split(clientnames, c, " ")
			for (i = 1; i <= n; i++) client[c[i]] = 1
			n = split(bouquetlists, c, " ")
			for (i = 1; i <= n; i++) exempt[c[i]] = 1
		}
		# the line without its marks, the last line before it that is not
		# blank (for listcall), and whether the line lies in a function of
		# CONTEXT_HELD, whose body is a hold by its callers
		{
			lastnb = nb
			text = $0
			sub(/^[^\t]*\t[^\t]*\t[^\t]*\t[^\t]*\t/, "", text)
			if (text ~ /[^ \t]/)
				nb = text
			inherited = ($4 != "" && ((file ":" $4) in held_by_caller))
		}
		$3 == 1 && takes_of(text) > 0 {
			print "  " file ":" $1 ": takes the lock again inside a hold of it: " text
		}
		# The line that starts a hold takes the lock once; in a function of
		# CONTEXT_HELD, outside a hold of its own, the lock is held already.
		$3 == 0 && ($2 == 1 || inherited) && takes_of(text) > ($2 == 1 && !inherited ? 1 : 0) {
			print "  " file ":" $1 ": takes the lock again inside a hold of it" (inherited ? " (inherited)" : "") ": " text
		}
		# A Locked form called on a line no hold covers, outside the functions
		# whose callers hold the lock. A definition line names, it does not call.
		ownlocked && $2 == 0 && !inherited {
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
		$2 == 1 || inherited {
			# A definition line names the function, it does not call it.
			if (text ~ /^[A-Za-z_~]/ && text !~ /;[ \t]*$/)
				next
			kind = ($2 == 1) ? "" : " (inherited)"
			if (text ~ /(^|[^A-Za-z_0-9])(LoadGuard|service_load_mutex)([^A-Za-z_0-9]|$)/)
				print "  " file ":" $1 ": takes the load lock under the lock" kind ": " text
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
				# for a caller that holds the lock already: its own lock does
				# not count, a function it calls that takes the lock does, and
				# all else it does counts
				if ((name in taking) && (!(name == "invalidateChannelLists" && rest ~ /^[ \t]*true[ \t]*\)/) || (name in takingc)))
					print "  " file ":" $1 ": calls " name " under the lock" kind ": " text
				if (name in loadt)
					print "  " file ":" $1 ": calls " name " (load lock) under the lock" kind ": " text
				if (name in waitt)
					print "  " file ":" $1 ": calls " name " (waits) under the lock" kind ": " text
				if (name in rect)
					print "  " file ":" $1 ": calls " name " (recorder) under the lock" kind ": " text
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
				print "  " file ":" $1 ": waits on another thread under the lock" kind ": " text
			if (text ~ /CRecordManager::|(^|[^A-Za-z_0-9])(applicationCanZap|zapPossible|SameTP|SameTPWhileRecording)[ \t]*\(/)
				print "  " file ":" $1 ": asks the recorder under the lock" kind ": " text
		}
	' "$tmp/marked" >> "$tmp/findings"
done

if [ -s "$tmp/findings" ]; then
	echo "check-channel-lock-reentry.sh: a hold of the channel lock takes it or the load lock," >&2
	echo "  waits on another thread or asks the recorder, the load lock is held other than" >&2
	echo "  described at the top, a Locked form is called outside a hold, or a lock is named" >&2
	echo "  where this check does not read it:" >&2
	cat "$tmp/findings" >&2
	bad=1
fi

exit $bad
