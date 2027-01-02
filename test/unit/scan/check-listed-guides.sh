#!/bin/sh
# A web channel list can name guide sources (xmltv_xml_auto). sectionsd fetches
# those under the rules of downloadListedUrl: http and https only, no address
# of this machine, no proxy, and never read as a path of the box. The box asks
# for them with a command of their own, readSIfromListedXMLTV; readSIfromXMLTV
# stays for the sources the user set up, which may be paths of the box and go
# through the proxy of the settings. This holds the tree to that:
#  1. readSIfromXMLTV is called from a fixed set of places, each for the
#     user's own sources: xmltv_xml_readepg in src/neutrino.h, the settings
#     menu, readOwnGuides in src/coreapi/box/websources_real.cpp and the
#     sectionsdcontrol tool, besides its declaration and its definition. A
#     call anywhere else, or one more in these places, has to be placed here
#     first. xmltv_xml_auto_readepg and readListedGuides call
#     readSIfromListedXMLTV, and readSIfromXMLTV once each, for a file of the
#     box that a list of the box named (addListedGuide in
#     src/zapit/bouquets.cpp lets no other list name one). Every line of
#     websources_real.cpp that passes xmltv_xml_auto on hands it to
#     readListedGuides.
#  2. Each of the two client calls sends its own command and no other.
#  3. sectionsd::commands indexes connectionCommands: both have as many
#     entries, no name in sectionsd::commands has a value of its own, not
#     even numberOfCommands at its end, readSIfromListedXMLTV directly
#     follows readSIfromXMLTV, and commandReadSIfromListedXMLTV directly
#     follows commandReadSIfromXMLTV at the same places. The two hand
#     readXMLTVCommand whether the source is listed,
#     commandReadSIfromListedXMLTV true and commandReadSIfromXMLTV false, and
#     readXMLTVCommand gives that to the reading thread with the source.
#  4. insertEventsfromXMLTV takes whether the source is listed from what it is
#     handed. Its one read of the source as a path comes right after an if,
#     with blank lines and a lone opening brace between them at most. That
#     if's condition opens with !listed &&, has no ||, ?: or comma outside
#     parentheses of its own and no or at all, and ends its line but for an
#     opening brace. Its one fetch picks downloadListedUrl for a listed
#     source, in one statement, and it calls downloadUrl and
#     downloadListedUrl nowhere else.
#  5. A channel list hands its guide sources on only through addListedGuide
#     in src/zapit/bouquets.cpp, the one caller of
#     g_settings_xmltv_xml_auto_pushback, which refuses a path of the box
#     named by a list that is not a path of the box itself: it returns
#     before the push when the guide starts with a slash and the list does
#     not.
#
# This reads the shape of the source, not where its values go. The guide
# reader links into no test binary, so it is read as text, with comments and
# #if 0 blocks blanked the way the compiler would. A call is seen as its name
# and an opening parenthesis, a command as sectionsd:: and its name, each on
# one line, the way the tree writes them; a call split after its name, or one
# made through a pointer or a macro that holds the name, is not. Then each
# rule is shown a copy of the source that breaks it and has to refuse it, so
# that a change of spelling that leaves a rule reading nothing shows.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src" ] || {
	echo "usage: check-listed-guides.sh <top source directory>" >&2
	exit 2
}
ME=check-listed-guides.sh
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
BLANK="$HERE/blank-if0.awk"
NEUTRINO=src/neutrino.h
MENU=src/gui/miscsettings_menu.cpp
SOURCES=src/coreapi/box/websources_real.cpp
CONTROL=lib/sectionsdclient/sectionsdcontrol.cpp
CLIENT=lib/sectionsdclient/sectionsdclient.cpp
CLIENTH=lib/sectionsdclient/sectionsdclient.h
MSG=lib/sectionsdclient/sectionsdMsg.h
DAEMON=src/eitd/sectionsd.cpp
READER=src/eitd/xmlutil.cpp
BOUQUETS=src/zapit/bouquets.cpp
FILES="$NEUTRINO $MENU $SOURCES $CONTROL $CLIENT $CLIENTH $MSG $DAEMON $READER $BOUQUETS"
for f in "$STRIP" "$BLANK"; do
	[ -r "$f" ] || { echo "$ME: cannot read $f" >&2; exit 1; }
done
for f in $FILES; do
	[ -r "$SRC/$f" ] || { echo "$ME: cannot read $SRC/$f" >&2; exit 1; }
done

# The places that may call readSIfromXMLTV: file, the function the call has
# to stand in ("-" for anywhere in the file) and how many calls.
PLACES="$CLIENTH|-|1 $CLIENT|CSectionsdClient::readSIfromXMLTV|1 $CONTROL|-|1 $MENU|-|1 \
$NEUTRINO|xmltv_xml_readepg|1 $NEUTRINO|xmltv_xml_auto_readepg|1 $SOURCES|readOwnGuides|1 \
$SOURCES|readListedGuides|1"

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT

# The text the compiler reads: comments gone, a block comment leaving a
# blank, each literal a digit, #if 0 blocks blank, one line for each line
# of the file.
strip() {
	awk -v keepstrings=0 -v blockspace=1 -f "$STRIP" "$1" | awk -f "$BLANK"
}

# How often the text in $2 calls $1, a call inside the parentheses of
# another one included.
calls() {
	awk -v name="$1" '
		BEGIN { re = "(^|[^[:alnum:]_])" name "[[:space:]]*[(]" }
		{
			s = $0
			while (match(s, re)) {
				n++
				s = substr(s, RSTART + RLENGTH)
			}
		}
		END { print n + 0 }' "$2"
}

# From the text on stdin, the function called $1: from the line that names it
# with an opening parenthesis and does not end in a semicolon, as a call or a
# declaration would, to the brace that closes its body. With $2 = lines, the
# numbers of its first and its last line instead.
body() {
	awk -v name="$1" -v mode="${2:-text}" '
		BEGIN { re = "(^|[^[:alnum:]_:])" name "[[:space:]]*[(]" }
		!on && $0 ~ re && $0 !~ /;[[:space:]]*$/ { on = 1; first = NR }
		on {
			if (mode == "text")
				print
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") {
					d++
					opened = 1
				} else if (c == "}")
					d--
			}
			if (opened && d <= 0) {
				if (mode == "lines")
					print first, NR
				exit
			}
		}'
}

# The findings for the tree under $1; status 1 with any.
judge() {
	T=$1
	bad=0

	# 1. Every call of readSIfromXMLTV, one line each, with file and line.
	(cd "$T" && grep -rl --include='*.cpp' --include='*.cc' --include='*.c' --include='*.h' \
		--include='*.hpp' 'readSIfromXMLTV' src lib 2>/dev/null || true) | sort > "$tmp/files"
	: > "$tmp/calls"
	while read -r f; do
		strip "$T/$f" | awk -v file="$f" '{
			s = $0
			while (match(s, /(^|[^[:alnum:]_])readSIfromXMLTV[[:space:]]*[(]/)) {
				print file "\t" NR "\t" $0
				s = substr(s, RSTART + RLENGTH)
			}
		}' >> "$tmp/calls"
	done < "$tmp/files"
	: > "$tmp/ranges"
	for p in $PLACES; do
		file=${p%%|*}
		rest=${p#*|}
		fn=${rest%%|*}
		[ "$fn" != - ] || continue
		lines=`strip "$T/$file" | body "$fn" lines`
		printf '%s\t%s\t%s\n' "$file" "$fn" "$lines" >> "$tmp/ranges"
	done
	# A file can have several places; a call counts for the one whose
	# function it stands in, or for the file's "-".
	awk -F '\t' -v places="$PLACES" -v ranges="$tmp/ranges" '
		BEGIN {
			n = split(places, P, " ")
			for (i = 1; i <= n; i++) {
				split(P[i], q, "|")
				key[i] = q[1] "|" q[2]
				file[i] = q[1]
				fn[i] = q[2]
				want[key[i]] = q[3]
				known[q[1]] = 1
			}
			while ((getline l < ranges) > 0) {
				split(l, q, "\t")
				split(q[3], r, " ")
				from[q[1] "|" q[2]] = r[1]
				to[q[1] "|" q[2]] = r[2]
			}
		}
		{
			t = $0
			sub(/^[^\t]*\t[^\t]*\t/, "", t)
			sub(/^[[:space:]]+/, "", t)
			if (!($1 in known)) {
				printf "  %s:%d: %s\n    readSIfromXMLTV, which reads paths of the box and takes the proxy, called outside the places for own sources\n", $1, $2, t
				bad = 1
				next
			}
			placed = ""
			names = ""
			for (i = 1; i <= n; i++) {
				if (file[i] != $1)
					continue
				k = key[i]
				if (fn[i] == "-" || (from[k] != "" && $2 + 0 >= from[k] + 0 && $2 + 0 <= to[k] + 0)) {
					placed = k
					break
				}
				names = names (names == "" ? "" : " or ") fn[i]
			}
			if (placed == "") {
				printf "  %s:%d: %s\n    readSIfromXMLTV called outside %s\n", $1, $2, t, names
				bad = 1
			} else
				got[placed]++
		}
		END {
			for (i = 1; i <= n; i++) {
				k = key[i]
				if (got[k] + 0 != want[k] + 0) {
					printf "  %s: readSIfromXMLTV called %d times%s, %d expected\n", file[i], got[k], (fn[i] == "-" ? "" : " in " fn[i]), want[k]
					bad = 1
				}
			}
			exit bad
		}' "$tmp/calls" || bad=1

	for spec in "$NEUTRINO|xmltv_xml_auto_readepg" "$SOURCES|readListedGuides"; do
		file=${spec%%|*}
		fn=${spec#*|}
		strip "$T/$file" | body "$fn" > "$tmp/body"
		if [ ! -s "$tmp/body" ]; then
			echo "  $file: no $fn"
			bad=1
		elif ! grep -q -E '(^|[^[:alnum:]_])readSIfromListedXMLTV[[:space:]]*[(]' "$tmp/body"; then
			echo "  $file: $fn does not ask for its sources with readSIfromListedXMLTV"
			bad=1
		fi
	done

	strip "$T/$SOURCES" | awk -v file="$SOURCES" '
		/(^|[^[:alnum:]_])xmltv_xml_auto([^[:alnum:]_]|$)/ {
			n++
			if ($0 !~ /(^|[^[:alnum:]_])readListedGuides[[:space:]]*[(]/) {
				t = $0
				sub(/^[[:space:]]+/, "", t)
				printf "  %s:%d: %s\n    xmltv_xml_auto passed on other than to readListedGuides\n", file, NR, t
				bad = 1
			}
		}
		END {
			if (!n) {
				printf "  %s: xmltv_xml_auto is passed on nowhere\n", file
				bad = 1
			}
			exit bad
		}' || bad=1

	# 2. Each client call sends its own command and no other.
	strip "$T/$CLIENT" > "$tmp/client"
	for cmd in readSIfromXMLTV readSIfromListedXMLTV; do
		body "CSectionsdClient::$cmd" < "$tmp/client" > "$tmp/body"
		named=`grep -o -E 'sectionsd[[:space:]]*::[[:space:]]*[[:alnum:]_]+' "$tmp/body" | wc -l`
		if [ ! -s "$tmp/body" ]; then
			echo "  $CLIENT: no CSectionsdClient::$cmd"
			bad=1
		elif ! grep -q -E "(^|[^[:alnum:]_])send[[:space:]]*[(][[:space:]]*sectionsd[[:space:]]*::[[:space:]]*${cmd}[[:space:]]*," "$tmp/body" ||
		     [ "$named" != 1 ]; then
			echo "  $CLIENT: CSectionsdClient::$cmd does not send sectionsd::$cmd alone"
			bad=1
		fi
	done

	# 3. The commands, the handlers at the same places, and the switch. The
	# enum is read up to its closing brace, so that a value on a line of its
	# own counts as well. The end marker counts no command; it shows only
	# when it has a value.
	strip "$T/$MSG" | awk '
		/(^|[^[:alnum:]_])enum[[:space:]]+commands([^[:alnum:]_]|$)/ { on = 1; next }
		on {
			end = index($0, "}")
			text = text " " (end ? substr($0, 1, end - 1) : $0)
			if (!end)
				next
			gsub(/[[:space:]{]/, "", text)
			n = split(text, w, ",")
			for (i = 1; i <= n; i++) {
				if (w[i] ~ /^numberOfCommands([^[:alnum:]_]|$)/) {
					if (w[i] ~ /^numberOfCommands=/)
						print "numberOfCommands="
					exit
				}
				if (w[i] != "")
					print w[i]
			}
			exit
		}' > "$tmp/commands"
	if grep -q '=' "$tmp/commands"; then
		echo "  $MSG: a name in sectionsd::commands has a value of its own, but connectionCommands is indexed by place and sized by numberOfCommands"
		bad=1
	fi
	strip "$T/$DAEMON" > "$tmp/daemon"
	awk '
		/(^|[^[:alnum:]_])connectionCommands[[:space:]]*[[].*=/ { on = 1; next }
		on && /^[[:space:]]*}[[:space:]]*;/ { exit }
		on && match($0, /^[[:space:]]*[{][[:space:]]*[[:alnum:]_]+/) {
			s = substr($0, RSTART, RLENGTH)
			gsub(/[[:space:]{]/, "", s)
			print s
		}' "$tmp/daemon" > "$tmp/table"
	awk -v msg="$MSG" -v daemon="$DAEMON" -v table="$tmp/table" '
		$0 == "numberOfCommands=" { next }
		{ c[++n] = $0 }
		END {
			while ((getline l < table) > 0)
				t[++m] = l
			if (n != m) {
				printf "  %s, %s: %d commands, %d handlers in connectionCommands\n", msg, daemon, n, m
				bad = 1
			}
			for (i = 1; i <= n; i++) {
				if (c[i] == "readSIfromXMLTV") a = i
				if (c[i] == "readSIfromListedXMLTV") b = i
			}
			for (i = 1; i <= m; i++) {
				if (t[i] == "commandReadSIfromXMLTV") x = i
				if (t[i] == "commandReadSIfromListedXMLTV") y = i
			}
			if (!a || b != a + 1) {
				printf "  %s: readSIfromListedXMLTV does not directly follow readSIfromXMLTV\n", msg
				bad = 1
			}
			if (!x || y != x + 1) {
				printf "  %s: commandReadSIfromListedXMLTV does not directly follow commandReadSIfromXMLTV in connectionCommands\n", daemon
				bad = 1
			}
			if (a != x || b != y) {
				printf "  %s, %s: the XMLTV commands stand at %d and %d, their handlers at %d and %d\n", msg, daemon, a, b, x, y
				bad = 1
			}
			exit bad
		}' "$tmp/commands" || bad=1
	for pair in "commandReadSIfromListedXMLTV|true" "commandReadSIfromXMLTV|false"; do
		fn=${pair%%|*}
		v=${pair#*|}
		body "$fn" < "$tmp/daemon" > "$tmp/body"
		if [ ! -s "$tmp/body" ]; then
			echo "  $DAEMON: no $fn"
			bad=1
		elif ! tr '\n' ' ' < "$tmp/body" |
		     grep -q -E "(^|[^[:alnum:]_])readXMLTVCommand[[:space:]]*[(][^;]*,[[:space:]]*${v}[[:space:]]*[)][[:space:]]*;"; then
			echo "  $DAEMON: $fn does not hand readXMLTVCommand $v"
			bad=1
		fi
	done
	body readXMLTVCommand < "$tmp/daemon" > "$tmp/body"
	grep -q -E -e '->[[:space:]]*listed[[:space:]]*=[[:space:]]*listed[[:space:]]*;' "$tmp/body" || {
		echo "  $DAEMON: readXMLTVCommand does not give the reading thread whether the source is listed"
		bad=1
	}

	# 4. The reading thread.
	strip "$T/$READER" | body insertEventsfromXMLTV > "$tmp/reader"
	if [ ! -s "$tmp/reader" ]; then
		echo "  $READER: no insertEventsfromXMLTV"
		bad=1
	else
		grep -q -E '(^|[^[:alnum:]_])listed[[:space:]]*=[[:space:]]*[[:alnum:]_]+[[:space:]]*->[[:space:]]*listed[[:space:]]*;' "$tmp/reader" || {
			echo "  $READER: insertEventsfromXMLTV does not take whether the source is listed from what it is handed"
			bad=1
		}
		# the condition a read of the source as a path stands under: the
		# line ahead of it that is neither blank nor an opening brace. guards
		# walks the if on that line: the parenthesis it opens has to close at
		# the end of the line, a brace aside, with no ||, ? or comma at its
		# own depth, and the line has no or.
		awk -v file="$READER" '
			function guards(s,   i, n, c, d) {
				if (s !~ /^[[:space:]]*if[[:space:]]*[(][[:space:]]*![[:space:]]*listed[[:space:]]*&&/)
					return 0
				if (s ~ /(^|[^[:alnum:]_])or([^[:alnum:]_]|$)/)
					return 0
				n = length(s)
				d = 0
				for (i = index(s, "("); i <= n; i++) {
					c = substr(s, i, 1)
					if (c == "(")
						d++
					else if (c == ")") {
						d--
						if (d == 0)
							break
					} else if (d == 1 && (c == "?" || c == "," || substr(s, i, 2) == "||"))
						return 0
				}
				return d == 0 && substr(s, i + 1) ~ /^[[:space:]]*[{]?[[:space:]]*$/
			}
			/^[[:space:]]*$/ { next }
			/(^|[^[:alnum:]_])readEventsFromXMLTV[[:space:]]*[(][[:space:]]*url[[:space:]]*,/ {
				reads++
				if (!guards(guard)) {
					t = $0
					sub(/^[[:space:]]+/, "", t)
					printf "  %s: insertEventsfromXMLTV reads a source as a path where it may be listed: %s\n", file, t
					bad = 1
				}
			}
			$0 !~ /^[[:space:]]*[{][[:space:]]*$/ { guard = $0 }
			END {
				if (reads != 1) {
					printf "  %s: insertEventsfromXMLTV reads a source as a path %d times, 1 expected\n", file, reads
					bad = 1
				}
				exit bad
			}' "$tmp/reader" || bad=1
		nplain=`calls downloadUrl "$tmp/reader"`
		nlisted=`calls downloadListedUrl "$tmp/reader"`
		if [ "$nplain" != 1 ] || [ "$nlisted" != 1 ] || ! tr '\n' ' ' < "$tmp/reader" |
		   grep -q -E '((^|[^=!<>])=|[(,])[[:space:]]*listed[[:space:]]*[?][[:space:]]*(::)?[[:space:]]*downloadListedUrl[[:space:]]*[(][^;]*[)][[:space:]]*:[[:space:]]*(::)?[[:space:]]*downloadUrl[[:space:]]*[(]'; then
			echo "  $READER: insertEventsfromXMLTV does not fetch a listed source with downloadListedUrl, chosen in one statement"
			bad=1
		fi
	fi

	# 5. The guides a channel list names go on through addListedGuide alone,
	# which keeps a foreign list from naming a path of the box.
	pushes=`cd "$T" && grep -rn --include='*.cpp' --include='*.h' 'g_settings_xmltv_xml_auto_pushback[[:space:]]*(' src lib 2>/dev/null |
		grep -v -E "^$NEUTRINO:[0-9]+:[[:space:]]*void[[:space:]]+g_settings_xmltv_xml_auto_pushback" | grep -v -E "^$BOUQUETS:" || true`
	if [ -n "$pushes" ]; then
		echo "$pushes" | while read -r l; do
			echo "  $l"
			echo "    g_settings_xmltv_xml_auto_pushback called outside addListedGuide"
		done
		bad=1
	fi
	strip "$T/$BOUQUETS" > "$tmp/bouquets"
	body addListedGuide < "$tmp/bouquets" > "$tmp/body"
	total=`calls g_settings_xmltv_xml_auto_pushback "$tmp/bouquets"`
	inside=`calls g_settings_xmltv_xml_auto_pushback "$tmp/body"`
	if [ ! -s "$tmp/body" ]; then
		echo "  $BOUQUETS: no addListedGuide"
		bad=1
	elif [ "$total" != 1 ] || [ "$inside" != 1 ]; then
		echo "  $BOUQUETS: g_settings_xmltv_xml_auto_pushback called $total times, $inside of them in addListedGuide; once there expected"
		bad=1
	elif ! tr -d ' \t\n' < "$tmp/body" |
	     grep -q -E 'if[(]guide[.]compare[(]0,1,[0-9]+[)]==0&&list[.]compare[(]0,1,[0-9]+[)]!=0[)][{][^{}]*return;[}]'; then
		echo "  $BOUQUETS: addListedGuide does not refuse a path of the box that a foreign list names before it passes the guide on"
		bad=1
	fi
	return $bad
}

judge "$SRC" > "$tmp/findings" || {
	echo "$ME: a guide source a channel list names can reach sectionsd other than as a listed one:" >&2
	cat "$tmp/findings" >&2
	exit 1
}

# In the copy, the first $2 in the file $1 reads $3. Fails when the file holds
# no $2, so that a probe whose spot the source no longer has shows.
spoil() {
	awk -v old="$2" -v new="$3" '
		!done && (i = index($0, old)) {
			$0 = substr($0, 1, i - 1) new substr($0, i + length(old))
			done = 1
		}
		{ print }
		END { exit !done }' "$tmp/copy/$1" > "$tmp/copy/$1.new" &&
	mv "$tmp/copy/$1.new" "$tmp/copy/$1"
}

# A copy of the files read here with what $1 says done to it by the changes
# that follow, file, text and its replacement each; the rules have to refuse it.
probes=0
probe() {
	what=$1
	shift
	rm -rf "$tmp/copy"
	for f in $FILES; do
		mkdir -p "$tmp/copy/`dirname "$f"`"
		cp "$SRC/$f" "$tmp/copy/$f"
	done
	while [ $# -ge 3 ]; do
		spoil "$1" "$2" "$3" || {
			echo "$ME: the probe where $what finds no '$2' in $1" >&2
			exit 1
		}
		shift 3
	done
	if judge "$tmp/copy" > "$tmp/probe"; then
		echo "$ME: the rules pass a copy where $what" >&2
		exit 1
	fi
	probes=`expr $probes + 1`
}

probe "xmltv_xml_auto_readepg asks with readSIfromXMLTV" \
	"$NEUTRINO" "readSIfromListedXMLTV(" "readSIfromXMLTV("
probe "the settings menu calls readSIfromXMLTV once more" \
	"$MENU" "g_Sectionsd->readSIfromXMLTV((*it).c_str());" "g_Sectionsd->readSIfromXMLTV((*it).c_str()); g_Sectionsd->readSIfromXMLTV(0);"
probe "readListedGuides asks with readSIfromXMLTV" \
	"$SOURCES" "readSIfromListedXMLTV(" "readSIfromXMLTV("
probe "xmltv_xml_auto goes to readOwnGuides" \
	"$SOURCES" "readListedGuides(settingsCopy(" "readOwnGuides(settingsCopy("
probe "readSIfromListedXMLTV sends readSIfromXMLTV" \
	"$CLIENT" "send(sectionsd::readSIfromListedXMLTV," "send(sectionsd::readSIfromXMLTV,"
probe "readSIfromListedXMLTV sends readSIfromXMLTV as well, on the same line" \
	"$CLIENT" "send(sectionsd::readSIfromListedXMLTV," \
	"send(sectionsd::readSIfromXMLTV, 0, 0); send(sectionsd::readSIfromListedXMLTV,"
probe "readSIfromListedXMLTV sends readSIfromXMLTV as well, spaced around ::" \
	"$CLIENT" "send(sectionsd::readSIfromListedXMLTV," \
	"send(sectionsd :: readSIfromXMLTV, 0, 0); send(sectionsd::readSIfromListedXMLTV,"
probe "the two XMLTV commands are swapped" \
	"$MSG" "readSIfromXMLTV," "@1@," "$MSG" "readSIfromListedXMLTV," "readSIfromXMLTV," "$MSG" "@1@," "readSIfromListedXMLTV,"
probe "readSIfromListedXMLTV has a value of its own" \
	"$MSG" "readSIfromListedXMLTV," "readSIfromListedXMLTV = 40,"
probe "the end marker of the commands has a value of its own" \
	"$MSG" "numberOfCommands" "numberOfCommands = readSIfromListedXMLTV + 2"
probe "the end marker of the commands has a value of its own, on the next line" \
	"$MSG" "numberOfCommands" "numberOfCommands\n= readSIfromListedXMLTV + 2"
probe "the two XMLTV handlers are swapped" \
	"$DAEMON" "commandReadSIfromXMLTV," "@1@," "$DAEMON" "commandReadSIfromListedXMLTV," "commandReadSIfromXMLTV," \
	"$DAEMON" "@1@," "commandReadSIfromListedXMLTV,"
probe "commandReadSIfromListedXMLTV hands readXMLTVCommand false" \
	"$DAEMON" "readXMLTVCommand(connfd, data, dataLength, true);" "readXMLTVCommand(connfd, data, dataLength, false);"
probe "readXMLTVCommand does not pass on whether the source is listed" \
	"$DAEMON" "source->listed = listed;" "source->listed = false;"
probe "the reading thread does not take whether the source is listed" \
	"$READER" "const bool listed = source->listed;" "const bool listed = false;"
probe "a listed source may be read as a path of the box" \
	"$READER" "!listed && url.compare(" "url.compare("
probe "the if before the read of a path ends with an empty block" \
	"$READER" '!listed && url.compare(0, 1, "/") == 0)' '!listed && url.compare(0, 1, "/") == 0) {}'
probe "the condition before the read of a path lets a listed source through with ||" \
	"$READER" '!listed && url.compare(0, 1, "/") == 0)' '!listed && url.compare(0, 1, "/") == 0 || listed)'
probe "the condition before the read of a path lets a listed source through with ?:" \
	"$READER" '!listed && url.compare(0, 1, "/") == 0)' '!listed && url.compare(0, 1, "/") == 0 ? true : listed)'
probe "the condition before the read of a path lets a listed source through with or" \
	"$READER" '!listed && url.compare(0, 1, "/") == 0)' '!listed && url.compare(0, 1, "/") == 0 or listed)'
probe "the condition before the read of a path lets a listed source through with or between comments" \
	"$READER" '!listed && url.compare(0, 1, "/") == 0)' '!listed && url.compare(0, 1, "/") == 0/**/or/**/listed)'
probe "the condition before the read of a path ends in a comma and listed" \
	"$READER" '!listed && url.compare(0, 1, "/") == 0)' '!listed && url.compare(0, 1, "/") == 0, listed)'
probe "a listed source is fetched with downloadUrl" \
	"$READER" "listed ? ::downloadListedUrl(" "false ? ::downloadListedUrl("
probe "the fetch picks downloadListedUrl for a source no list named" \
	"$READER" "listed ? ::downloadListedUrl(" "!listed ? ::downloadListedUrl("
probe "the reading thread calls downloadUrl once more, on the line of the fetch" \
	"$READER" ": ::downloadUrl(url, tmp_name, AGENT, 15 * 60, DOWNLOAD_LIMIT_GUIDE);" \
	": ::downloadUrl(url, tmp_name, AGENT, 15 * 60, DOWNLOAD_LIMIT_GUIDE); ::downloadUrl(url, tmp_name, AGENT, 15 * 60);"
probe "the reading thread calls downloadUrl once more, inside the parentheses of the fetch" \
	"$READER" ": ::downloadUrl(url, tmp_name, AGENT, 15 * 60, DOWNLOAD_LIMIT_GUIDE);" \
	": ::downloadUrl(downloadUrl(url, tmp_name, AGENT, 15 * 60) ? url : url, tmp_name, AGENT, 15 * 60, DOWNLOAD_LIMIT_GUIDE);"

probe "addListedGuide lets a foreign list name a path of the box" \
	"$BOUQUETS" "list.compare(0, 1, \"/\") != 0" "list.compare(0, 1, \"/\") == 0"
probe "addListedGuide passes a guide on before it looks at it" \
	"$BOUQUETS" "if (guide.compare(0, 1, \"/\") == 0" "CNeutrinoApp::getInstance()->g_settings_xmltv_xml_auto_pushback(guide); if (guide.compare(0, 1, \"/\") == 0"
probe "a channel list passes a guide on without addListedGuide" \
	"$BOUQUETS" "addListedGuide(filename, epg_url);" "CNeutrinoApp::getInstance()->g_settings_xmltv_xml_auto_pushback(epg_url);"

echo "$ME: the guide sources the channel lists name reach sectionsd only as listed ones, or as files of the box that a list of the box named; $probes copies that break a rule refused"
