#!/bin/sh
# CNeutrinoApp::channelsInit() replaces the GUI's channel lists while zapit
# may be reloading the services on its own thread. The reload holds the load
# lock (service_load_mutex) for its whole run and empties these lists under
# the channel lock before it frees the channels they point at. So the rebuild
# reads the services, builds the new lists, publishes them and runs
# SetChannelMode() on them inside one hold of both locks, taken in the
# reload's order, and frees the old lists only after it: no reader that holds
# the channel lock and no reload can meet a list half built, and none is freed
# while zapit empties it.
#
# What this holds the tree to, read as text with comments (each read as a
# blank), literals and #if 0 blocks blanked:
# - channelsInit has exactly one hold: a block whose first two statements
#   declare a named CServiceManager::LoadGuard and then a named
#   CServiceManager::ChannelGuard, nothing between them, no parentheses after
#   either name and no static, extern, new, pointer or reference. A temporary
#   guard or a function declaration in its place releases at once or takes
#   nothing. No preprocessor condition is open at the LoadGuard line, and
#   inside the hold there is none but #if 0, so no build leaves a guard out.
# - Every list channelsInit assigns (by its name: TV..., RADIO... and All...
#   ending in List, written X, ::X, this->X or (this)->X) is assigned once,
#   in the hold, and first saved there by a push_back of the old pointer.
#   Saving after the assignment would keep the new list and lose the old one,
#   a second assignment would lose the first new list.
# - The reads of services, bouquets and the satellite map, the filling of the
#   lists (SetChannelList, addBouquet, addChannel and their Bouquets), the
#   reset of the remembered sort orders and the swap of the published channel
#   ids lie in the hold, before SetChannelMode. The swap is an inner block
#   whose first statement is a named ScopedLock on listChannelIdsMutex and
#   whose only other statements are the two swaps, so the order stays channel
#   lock before that mutex.
# - The last statement of the hold, straight in its block and under no if,
#   else, for, while or do, is SetChannelMode(lastChannelMode, &flag) with a
#   local bool that starts out false.
# - From the start of the hold to the end of channelsInit there is no return,
#   goto or throw, so the hold always ends in SetChannelMode and the saved
#   lists always reach their deletes.
# - No statement of the hold itself deletes, prints (also through INFO, WARN,
#   DBG or ERROR), flushes, reads the time other than through the clock
#   helper or drives the display; what SetChannelMode and the lists'
#   adjustToChannelID print still goes out in the hold. ensureFavoritesBouquet
#   (its addBouquet takes the channel lock) runs before the hold, and the
#   deletes of the saved lists, the one display update (cGLCD::MirrorOSD)
#   under the flag, ConfigureEIT and the web channel timer (addTimer) run
#   after it.
# - SetChannelMode calls cGLCD::MirrorOSD only in the else branch of
#   "if (mirror_deferred) *mirror_deferred = true;", braces allowed, and that
#   assignment lies outside every preprocessor condition, so a build without
#   the display still reports the deferred update. SetChannelMode hands
#   mirror_deferred on to adjustToChannelID, and adjustToChannelID to every
#   SetChannelMode it calls.
#
# What takes the locks again or waits under the hold is held by
# check-channel-lock-reentry.sh. None of this can be linked into the test
# binary, so it is checked as text.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-channelsinit-hold.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
NEUTRINO="$SRC/src/neutrino.cpp"
for f in "$HERE/strip-comments.awk" "$HERE/blank-if0.awk" "$NEUTRINO"; do
	[ -r "$f" ] || { echo "check-channelsinit-hold.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT

awk -v keepstrings=0 -v blockspace=1 -f "$HERE/strip-comments.awk" "$NEUTRINO" > "$tmp/strip" ||
	{ echo "check-channelsinit-hold.sh: cannot read $NEUTRINO" >&2; exit 1; }
awk -f "$HERE/blank-if0.awk" "$tmp/strip" > "$tmp/neutrino" ||
	{ echo "check-channelsinit-hold.sh: cannot read $NEUTRINO" >&2; exit 1; }

# The list names channelsInit replaces; fewer than this means the reading of
# its assignments has stopped matching.
LIST_FLOOR=13

awk -v floor="$LIST_FLOOR" '
function finding(msg) {
	print "  " msg
	bad = 1
}
# the line of offset o in the body string B
function lineof(o,    k) {
	for (k = nlines; k > 1; k--)
		if (LS[k] <= o)
			return bline[k]
	return bline[1]
}
function isid(c) {
	return c ~ /[A-Za-z0-9_]/
}
# offset of the next match of re in B at or after o, 0 when none; RLENGTH set
function find(re, o,    r) {
	r = match(substr(B, o), re)
	if (r == 0)
		return 0
	return o + r - 1
}
# offset of the innermost "{" before o whose block ends after o, 0 when none
function encl(o,    k) {
	for (k = nb; k >= 1; k--)
		if (bo[k] < o && bc[k] > o)
			return k
	return 0
}
# the statement text from offset o up to the next ";", without the ";"
function stmt(o,    e) {
	e = index(substr(B, o), ";")
	if (e == 0)
		return substr(B, o)
	return substr(B, o, e - 1)
}
# whether the list name at offset o (length len) is an assignment to the list
# itself, read as assigned-lists.awk reads it: X =, ::X =, this->X = or
# (this)->X =, not ==, not a member of another object (.X, ->X behind anything
# but this, K::X behind a name other than else, return, do, throw or case, or
# behind >), not behind * or & and not part of a longer name
function isassign(o, len,    a, p, c) {
	if (o > 1 && isid(substr(B, o - 1, 1)))
		return 0
	a = substr(B, o + len)
	if (a !~ /^[ \t\n]*=([^=]|$)/)
		return 0
	p = substr(B, 1, o - 1)
	sub(/[ \t\n]*$/, "", p)
	if (p ~ /::$/) {
		p = substr(p, 1, length(p) - 2)
		sub(/[ \t\n]*$/, "", p)
		c = substr(p, length(p), 1)
		if (c == ">")
			return 0
		if (isid(c)) {
			match(p, /[A-Za-z0-9_]+$/)
			if (!(substr(p, RSTART) in keyword))
				return 0
		}
	} else if (p ~ /->$/) {
		p = substr(p, 1, length(p) - 2)
		sub(/[ \t\n]*$/, "", p)
		if (p !~ /(^|[^A-Za-z0-9_])this$/ && p !~ /(^|[^A-Za-z0-9_])\([ \t\n]*this[ \t\n]*\)$/)
			return 0
		sub(/(\([ \t\n]*this[ \t\n]*\)|this)$/, "", p)
		sub(/[ \t\n]*$/, "", p)
	} else if (p ~ /\.$/)
		return 0
	return p !~ /[*&]$/
}
BEGIN {
	split("else return do throw case", kw, " ")
	for (i in kw)
		keyword[kw[i]] = 1
}
{ L[NR] = $0 }
END {
	N = NR
	# preprocessor depth at the start of every line, #if 0 included
	d = 0
	for (i = 1; i <= N; i++) {
		ppd[i] = d
		if (L[i] ~ /^[ \t]*#[ \t]*if/)
			d++
		else if (L[i] ~ /^[ \t]*#[ \t]*endif/ && d > 0)
			d--
	}

	cnt = 0
	for (i = 1; i <= N; i++)
		if (L[i] ~ /^void CNeutrinoApp::channelsInit[ \t]*\(/) {
			cnt++
			cstart = i
		}
	if (cnt != 1) {
		finding("src/neutrino.cpp: " cnt " definitions of CNeutrinoApp::channelsInit, the scan has stopped matching")
		exit 1
	}

	# the body of channelsInit as one string, preprocessor lines blanked
	B = ""
	nlines = 0
	depth = 0
	opened = 0
	for (i = cstart; i <= N; i++) {
		t = L[i]
		if (t ~ /^[ \t]*#/)
			t = ""
		nlines++
		LS[nlines] = length(B) + 1
		bline[nlines] = i
		B = B t "\n"
		n = length(t)
		for (j = 1; j <= n; j++) {
			c = substr(t, j, 1)
			if (c == "{") { depth++; opened = 1 }
			else if (c == "}") depth--
		}
		if (opened && depth == 0)
			break
	}
	cend = i
	# every block of the body by its braces
	nb = 0
	sp = 0
	n = length(B)
	for (j = 1; j <= n; j++) {
		c = substr(B, j, 1)
		if (c == "{") { stk[++sp] = ++nb; bo[nb] = j }
		else if (c == "}" && sp > 0) bc[stk[sp--]] = j
	}

	# the hold: the block whose first statement declares the LoadGuard
	lg = 0
	o = 1
	while ((k = find("LoadGuard", o)) > 0) {
		if (!isid(substr(B, k - 1, 1)) && !isid(substr(B, k + 9, 1))) {
			lg++
			lgpos = k
		}
		o = k + 9
	}
	# Without a hold every check below that asks for one finds what it looks
	# for outside of it, so each missing piece is reported.
	hb = 0; he = 0; hk = 0
	if (lg != 1)
		finding("src/neutrino.cpp:" cstart ": channelsInit names LoadGuard " lg " times; it has to hold the load and the channel lock in one block that starts with a LoadGuard")
	else {
		q = substr(B, 1, lgpos - 1)
		if (q !~ /CServiceManager[ \t\n]*::[ \t\n]*$/)
			finding("src/neutrino.cpp:" lineof(lgpos) ": the LoadGuard of channelsInit is not declared as CServiceManager::LoadGuard")
		else {
			sub(/CServiceManager[ \t\n]*::[ \t\n]*$/, "", q)
			g1 = length(q) + 1
			hk = encl(g1)
			if (hk == 0)
				finding("src/neutrino.cpp:" lineof(g1) ": the LoadGuard of channelsInit is not inside a block")
		}
	}
	if (hk > 0) {
		hb = bo[hk]; he = bc[hk]
		hl = lineof(g1)
		if (substr(B, hb + 1, g1 - hb - 1) !~ /^[ \t\n]*$/)
			finding("src/neutrino.cpp:" hl ": the LoadGuard is not the first statement of its block")
		s1 = stmt(g1)
		if (s1 !~ /^CServiceManager[ \t\n]*::[ \t\n]*LoadGuard[ \t\n]+[A-Za-z_][A-Za-z0-9_]*[ \t\n]*$/)
			finding("src/neutrino.cpp:" hl ": the LoadGuard is not declared as a named object: " s1)
		g2 = g1 + length(s1) + 1
		s2 = stmt(g2)
		if (s2 !~ /^[ \t\n]*CServiceManager[ \t\n]*::[ \t\n]*ChannelGuard[ \t\n]+[A-Za-z_][A-Za-z0-9_]*[ \t\n]*$/) {
			match(s2, /^[ \t\n]*/)
			finding("src/neutrino.cpp:" lineof(g2 + RLENGTH) ": the statement after the LoadGuard does not declare a named CServiceManager::ChannelGuard: " substr(s2, RLENGTH + 1))
		}
		if (ppd[hl] != 0)
			finding("src/neutrino.cpp:" hl ": a preprocessor condition is open at the LoadGuard")
		hl1 = lineof(hb); hl2 = lineof(he)
		sp = 0
		for (i = hl1; i <= hl2; i++) {
			if (L[i] !~ /^[ \t]*#/)
				continue
			if (L[i] ~ /^[ \t]*#[ \t]*if[ \t]+0[ \t]*$/)
				pst[++sp] = 0
			else if (L[i] ~ /^[ \t]*#[ \t]*if/) {
				pst[++sp] = 1
				finding("src/neutrino.cpp:" i ": a preprocessor condition inside the hold of channelsInit: " L[i])
			} else if (L[i] ~ /^[ \t]*#[ \t]*(else|elif)/)
				finding("src/neutrino.cpp:" i ": a preprocessor branch inside the hold of channelsInit: " L[i])
			else if (L[i] ~ /^[ \t]*#[ \t]*endif/) {
				if (sp > 0) sp--
				else finding("src/neutrino.cpp:" i ": the hold of channelsInit closes a preprocessor condition opened before it")
			}
		}
		if (sp > 0)
			finding("src/neutrino.cpp:" hl2 ": a preprocessor condition opened in the hold of channelsInit stays open after it")
	}

	# the lists: every assignment target and every push_back of one
	o = 1
	while ((k = find("(TV|RADIO|All)[A-Za-z0-9_]*List", o)) > 0) {
		len = RLENGTH
		name = substr(B, k, len)
		o = k + len
		if (isid(substr(B, k - 1, 1)) || isid(substr(B, k + len, 1)))
			continue
		if (isassign(k, len)) {
			if (!(name in lists)) order[++nlist] = name
			lists[name] = 1
			nasg[name]++
			if (!(name in asg)) asg[name] = k
			lastasg = (k > lastasg) ? k : lastasg
			if (k < hb || k > he)
				finding("src/neutrino.cpp:" lineof(k) ": " name " is assigned outside the hold of channelsInit")
			continue
		}
		q = substr(B, 1, k - 1)
		if (q ~ /push_back[ \t\n]*\([ \t\n]*((::|this[ \t\n]*->|\([ \t\n]*this[ \t\n]*\)[ \t\n]*->)[ \t\n]*)?$/ && substr(B, k + len) ~ /^[ \t\n]*\)/) {
			if (!(name in lists)) order[++nlist] = name
			lists[name] = 1
			nsave[name]++
			if (!(name in sav)) sav[name] = k
			if (k < hb || k > he)
				finding("src/neutrino.cpp:" lineof(k) ": the old " name " is saved outside the hold of channelsInit")
		}
	}
	nl = 0
	for (m = 1; m <= nlist; m++) {
		name = order[m]
		nl++
		if (!(name in asg))
			finding("src/neutrino.cpp: " name " is saved in channelsInit but never assigned there")
		else if (!(name in sav))
			finding("src/neutrino.cpp:" lineof(asg[name]) ": " name " is replaced without saving the old list first (push_back)")
		else if (sav[name] > asg[name])
			finding("src/neutrino.cpp:" lineof(sav[name]) ": " name " is saved after its assignment, so the new list would be freed and the old one kept")
		if (nsave[name] > 1)
			finding("src/neutrino.cpp: " name " is saved " nsave[name] " times in channelsInit")
		if (nasg[name] > 1)
			finding("src/neutrino.cpp: " name " is assigned " nasg[name] " times in channelsInit")
	}
	if (nl < floor)
		finding("src/neutrino.cpp:" cstart ": " nl " lists read out of channelsInit, the scan has stopped matching")

	# SetChannelMode: once, the last of the hold, with the address of a local bool
	nsc = 0
	o = 1
	while ((k = find("SetChannelMode[ \t\n]*\\(", o)) > 0) {
		o = k + RLENGTH
		if (isid(substr(B, k - 1, 1)))
			continue
		nsc++
		scpos = k
	}
	flag = ""
	if (nsc != 1)
		finding("src/neutrino.cpp:" cstart ": channelsInit calls SetChannelMode " nsc " times")
	else {
		s = stmt(scpos)
		if (match(s, /^SetChannelMode[ \t\n]*\([ \t\n]*lastChannelMode[ \t\n]*,[ \t\n]*&[ \t\n]*[A-Za-z_][A-Za-z0-9_]*[ \t\n]*\)[ \t\n]*$/)) {
			flag = s
			sub(/^.*&[ \t\n]*/, "", flag)
			sub(/[ \t\n]*\)[ \t\n]*$/, "", flag)
		} else
			finding("src/neutrino.cpp:" lineof(scpos) ": SetChannelMode in channelsInit does not get the address of a local bool: " s)
		if (scpos < hb || scpos > he)
			finding("src/neutrino.cpp:" lineof(scpos) ": SetChannelMode is called outside the hold of channelsInit")
		else {
			# straight in the block: the brace block of the hold, behind the
			# end of a statement or block and not behind an if, else, for,
			# while or do of its own
			q = substr(B, 1, scpos - 1)
			sub(/[ \t\n]*$/, "", q)
			if (encl(scpos) != hk || q !~ /[;{}]$/)
				finding("src/neutrino.cpp:" lineof(scpos) ": SetChannelMode is not called straight in the block of the hold")
			e = scpos + length(s)
			if (substr(B, e, 1) != ";" || substr(B, e + 1, he - e - 1) !~ /^[ \t\n]*$/)
				finding("src/neutrino.cpp:" lineof(scpos) ": SetChannelMode is not the last statement of the hold of channelsInit")
		}
		if (scpos < lastasg)
			finding("src/neutrino.cpp:" lineof(scpos) ": SetChannelMode is called before the last list is assigned")
	}
	if (flag != "") {
		q = substr(B, 1, hb)
		if (q !~ ("(^|[^A-Za-z0-9_])bool[ \t\n]+" flag "[ \t\n]*=[ \t\n]*false[ \t\n]*;"))
			finding("src/neutrino.cpp:" cstart ": the bool " flag " that SetChannelMode gets is not declared before the hold with false")
	}

	# the sort orders, reset in the hold before SetChannelMode
	split("tvsort radiosort", srt, " ")
	for (m = 1; m <= 2; m++) {
		k = find("memset[ \t\n]*\\([ \t\n]*" srt[m] "([^A-Za-z0-9_]|$)", 1)
		if (k == 0)
			finding("src/neutrino.cpp:" cstart ": channelsInit does not reset " srt[m])
		else if (k < hb || k > he || (nsc == 1 && k > scpos))
			finding("src/neutrino.cpp:" lineof(k) ": " srt[m] " is not reset in the hold before SetChannelMode")
	}

	# the reads of services, bouquets and the satellite map
	nsat = 0
	o = 1
	while ((k = find("(GetAll[A-Za-z]*Channels|SatelliteList|getTvChannels|getRadioChannels)[ \t\n]*\\(|g_bouquetManager[ \t\n]*->[ \t\n]*Bouquets", o)) > 0) {
		len = RLENGTH
		o = k + len
		if (isid(substr(B, k - 1, 1)))
			continue
		w = substr(B, k, len)
		if (w ~ /^SatelliteList/)
			nsat++
		if (k < hb || k > he) {
			sub(/[ \t\n]*\($/, "", w)
			finding("src/neutrino.cpp:" lineof(k) ": channelsInit reads " w " outside its hold")
		}
	}
	if (nsat == 0)
		finding("src/neutrino.cpp:" cstart ": channelsInit does not read SatelliteList(), the scan has stopped matching")

	# the filling of the lists: in the hold, before SetChannelMode
	o = 1
	while ((k = find("(SetChannelList|addBouquet|addChannel)[ \t\n]*\\(|->[ \t\n]*Bouquets([^A-Za-z0-9_]|$)", o)) > 0) {
		len = RLENGTH
		o = k + len
		w = substr(B, k, len)
		if (w ~ /^->/) {
			q = substr(B, 1, k - 1)
			sub(/[ \t\n]*$/, "", q)
			# the list of the bouquet manager is read, see above
			if (q ~ /(^|[^A-Za-z0-9_])g_bouquetManager$/)
				continue
			w = "->Bouquets"
		} else {
			if (isid(substr(B, k - 1, 1)))
				continue
			sub(/[ \t\n]*\($/, "", w)
		}
		if (k < hb || k > he)
			finding("src/neutrino.cpp:" lineof(k) ": channelsInit fills a list outside its hold: " w)
		else if (nsc == 1 && k > scpos)
			finding("src/neutrino.cpp:" lineof(k) ": channelsInit fills a list after SetChannelMode: " w)
	}

	# the swap of the published ids
	ni = 0
	o = 1
	while ((k = find("listChannelIdsMutex", o)) > 0) {
		o = k + 19
		if (isid(substr(B, k - 1, 1)) || isid(substr(B, k + 19, 1)))
			continue
		ni++
		ipos = k
	}
	if (ni != 1)
		finding("src/neutrino.cpp:" cstart ": channelsInit names listChannelIdsMutex " ni " times")
	else {
		ik = encl(ipos)
		if (ik == 0 || ik == hk || bo[ik] < hb || bc[ik] > he)
			finding("src/neutrino.cpp:" lineof(ipos) ": the ids of channelsInit are not swapped in an inner block of the hold")
		else {
			ib = bo[ik]; ie = bc[ik]
			body = substr(B, ib + 1, ie - ib - 1)
			if (index(body, "{") > 0 || index(body, "}") > 0)
				finding("src/neutrino.cpp:" lineof(ib) ": the block that swaps the ids holds a nested block")
			n = split(body, st, ";")
			if (st[1] !~ /^[ \t\n]*OpenThreads[ \t\n]*::[ \t\n]*ScopedLock[ \t\n]*<[ \t\n]*OpenThreads[ \t\n]*::[ \t\n]*Mutex[ \t\n]*>[ \t\n]+[A-Za-z_][A-Za-z0-9_]*[ \t\n]*\([ \t\n]*listChannelIdsMutex[ \t\n]*\)[ \t\n]*$/)
				finding("src/neutrino.cpp:" lineof(ib) ": the block that swaps the ids does not start with a named ScopedLock on listChannelIdsMutex")
			sw = 0
			for (m = 2; m <= n; m++) {
				if (st[m] ~ /^[ \t\n]*$/)
					continue
				if (st[m] ~ /^[ \t\n]*listChannelIds[ \t\n]*\[[ \t\n]*[01][ \t\n]*\][ \t\n]*\.[ \t\n]*swap[ \t\n]*\([^()]*\)[ \t\n]*$/)
					sw++
				else {
					t = st[m]
					sub(/^[ \t\n]*/, "", t)
					finding("src/neutrino.cpp:" lineof(ib) ": the block that swaps the ids holds more than the lock and the two swaps: " t)
				}
			}
			if (sw != 2)
				finding("src/neutrino.cpp:" lineof(ib) ": the block that swaps the ids holds " sw " swaps, not two")
			if (nsc == 1 && ie > scpos)
				finding("src/neutrino.cpp:" lineof(ie) ": the block that swaps the ids does not end before SetChannelMode")
		}
	}

	# no statement of the hold itself deletes, prints, flushes, reads the time
	# on its own or drives the display
	o = hb
	while (hk > 0 && (k = find("(delete|deleteBouquet|printf|fprintf|dprintf|puts|fputs|fwrite|putchar|perror|fflush|INFO|WARN|DBG|ERROR|TIMER_[A-Z_]*|time_monotonic_ms|gettimeofday|clock_gettime|MirrorOSD|ensureFavoritesBouquet|ConfigureEIT|addTimer)([^A-Za-z0-9_]|$)", o)) > 0 && k < he) {
		len = RLENGTH
		o = k + len
		if (isid(substr(B, k - 1, 1)))
			continue
		w = substr(B, k, len)
		sub(/[^A-Za-z0-9_]$/, "", w)
		finding("src/neutrino.cpp:" lineof(k) ": the hold of channelsInit calls " w)
	}

	# around the hold
	if (hk > 0) {
		# no way out from the start of the hold to the end of channelsInit
		o = hb
		while ((k = find("(return|goto|throw)([^A-Za-z0-9_]|$)", o)) > 0) {
			len = RLENGTH
			o = k + len
			if (isid(substr(B, k - 1, 1)))
				continue
			w = substr(B, k, len)
			sub(/[^A-Za-z0-9_]$/, "", w)
			finding("src/neutrino.cpp:" lineof(k) ": channelsInit leaves early after the start of its hold: " w)
		}
		k = find("ensureFavoritesBouquet[ \t\n]*\\(", 1)
		if (k == 0 || k > hb)
			finding("src/neutrino.cpp:" cstart ": ensureFavoritesBouquet is not called before the hold of channelsInit")
		k = find("ConfigureEIT[ \t\n]*\\(", 1)
		if (k == 0 || k < he)
			finding("src/neutrino.cpp:" cstart ": ConfigureEIT is not called after the hold of channelsInit")
		k = find("addTimer[ \t\n]*\\(", 1)
		if (k == 0 || k < he)
			finding("src/neutrino.cpp:" cstart ": the web channel timer (addTimer) is not set after the hold of channelsInit")
		nd = 0
		o = 1
		while ((k = find("delete([^A-Za-z0-9_]|$)", o)) > 0) {
			o = k + 6
			if (isid(substr(B, k - 1, 1)))
				continue
			if (k < hb)
				finding("src/neutrino.cpp:" lineof(k) ": channelsInit deletes before its hold")
			if (k > he)
				nd++
		}
		if (nd == 0)
			finding("src/neutrino.cpp:" cstart ": channelsInit deletes no saved list after its hold")
	}
	nm = 0
	o = 1
	while ((k = find("MirrorOSD[ \t\n]*\\(", o)) > 0) {
		o = k + RLENGTH
		nm++
		q = substr(B, 1, k - 1)
		sub(/[ \t\n]*(cGLCD[ \t\n]*::[ \t\n]*)?$/, "", q)
		sub(/[ \t\n]*\{?$/, "", q)
		if (flag == "" || q !~ ("(^|[^A-Za-z0-9_])if[ \t\n]*\\([ \t\n]*" flag "[ \t\n]*\\)$"))
			finding("src/neutrino.cpp:" lineof(k) ": channelsInit calls MirrorOSD other than under if (" flag ")")
		if (k < he)
			finding("src/neutrino.cpp:" lineof(k) ": channelsInit calls MirrorOSD before the end of its hold")
	}
	if (nm != 1)
		finding("src/neutrino.cpp:" cstart ": channelsInit calls MirrorOSD " nm " times, not once after its hold")

	# SetChannelMode and adjustToChannelID hand the flag on
	cnt = 0
	for (i = 1; i <= N; i++)
		if (L[i] ~ /^void CNeutrinoApp::SetChannelMode[ \t]*\(/) { cnt++; sstart = i }
	if (cnt != 1)
		finding("src/neutrino.cpp: " cnt " definitions of CNeutrinoApp::SetChannelMode")
	else {
		S = ""
		depth = 0; opened = 0
		for (i = sstart; i <= N; i++) {
			t = L[i]
			if (t ~ /^[ \t]*#/)
				t = ""
			S = S t "\n"
			n = length(t)
			for (j = 1; j <= n; j++) {
				c = substr(t, j, 1)
				if (c == "{") { depth++; opened = 1 }
				else if (c == "}") depth--
			}
			if (L[i] ~ /\*[ \t]*mirror_deferred[ \t]*=[ \t]*true/) {
				ndef++
				if (ppd[i] != 0)
					finding("src/neutrino.cpp:" i ": *mirror_deferred = true lies inside a preprocessor condition")
			}
			if (opened && depth == 0)
				break
		}
		if (ndef != 1)
			finding("src/neutrino.cpp:" sstart ": SetChannelMode sets *mirror_deferred = true " ndef + 0 " times")
		nm = gsub(/MirrorOSD[ \t\n]*\(/, "&", S)
		if (nm != 1)
			finding("src/neutrino.cpp:" sstart ": SetChannelMode calls MirrorOSD " nm " times")
		if (S !~ /if[ \t\n]*\([ \t\n]*mirror_deferred[ \t\n]*\)[ \t\n]*(\{[ \t\n]*)?\*[ \t\n]*mirror_deferred[ \t\n]*=[ \t\n]*true[ \t\n]*;[ \t\n]*(\}[ \t\n]*)?else[ \t\n]*(\{[ \t\n]*)?(cGLCD[ \t\n]*::[ \t\n]*)?MirrorOSD[ \t\n]*\(/)
			finding("src/neutrino.cpp:" sstart ": SetChannelMode does not call MirrorOSD only in the else branch of if (mirror_deferred) *mirror_deferred = true;")
		na = 0; nbad = 0
		rest = S
		while (match(rest, /adjustToChannelID[ \t\n]*\(/)) {
			rest = substr(rest, RSTART + RLENGTH)
			na++
			a = rest
			sub(/;.*$/, "", a)
			if (a !~ /,[ \t\n]*mirror_deferred[ \t\n]*\)[ \t\n]*$/)
				nbad++
		}
		if (na == 0 || nbad > 0)
			finding("src/neutrino.cpp:" sstart ": SetChannelMode does not hand mirror_deferred to every adjustToChannelID it calls")
	}
	cnt = 0
	for (i = 1; i <= N; i++)
		if (L[i] ~ /^bool CNeutrinoApp::adjustToChannelID[ \t]*\(/) { cnt++; astart = i }
	if (cnt != 1)
		finding("src/neutrino.cpp: " cnt " definitions of CNeutrinoApp::adjustToChannelID")
	else {
		S = ""
		depth = 0; opened = 0
		for (i = astart; i <= N; i++) {
			t = L[i]
			if (t ~ /^[ \t]*#/)
				t = ""
			S = S t "\n"
			n = length(t)
			for (j = 1; j <= n; j++) {
				c = substr(t, j, 1)
				if (c == "{") { depth++; opened = 1 }
				else if (c == "}") depth--
			}
			if (opened && depth == 0)
				break
		}
		na = 0; nbad = 0
		rest = S
		while (match(rest, /SetChannelMode[ \t\n]*\(/)) {
			rest = substr(rest, RSTART + RLENGTH)
			na++
			a = rest
			sub(/;.*$/, "", a)
			if (a !~ /,[ \t\n]*mirror_deferred[ \t\n]*\)[ \t\n]*$/)
				nbad++
		}
		if (na == 0 || nbad > 0)
			finding("src/neutrino.cpp:" astart ": CNeutrinoApp::adjustToChannelID does not hand mirror_deferred to every SetChannelMode it calls")
	}
	exit bad
}
' "$tmp/neutrino" > "$tmp/findings" && exit 0

echo "check-channelsinit-hold.sh: the hold of CNeutrinoApp::channelsInit:" >&2
cat "$tmp/findings" >&2
exit 1
