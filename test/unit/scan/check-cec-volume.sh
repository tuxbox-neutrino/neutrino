#!/bin/sh
# Volume and mute go over the HDMI CEC link only while CEC is on. The CEC menu
# names where they go (hdmi_cec_volume: off, the audio system or the
# television), and that choice stays in the settings when CEC is switched off,
# its menu item only greyed out. A key handed to the link then reaches no
# device: the box changes neither its own volume nor its mute, and the volume
# bar does not show. The same holds for a link that libstb-hal could not open.
# A setting that has not reached libstb-hal yet moves neither: volume and mute
# keep the route, and the link the destination, they took when the settings
# last reached it.
#
# Checked here, as text in src:
# - CVolume::viaCec() is defined once in src/driver/volume.cpp, and each of
#   its return statements returns false or asks both
#   hdmi_cec_mode != VIDEO_HDMI_CEC_MODE_OFF and hdmi_cec_volume, joined by &&.
# - Elsewhere hdmi_cec_volume is only declared (src/system/settings.h), loaded
#   or saved (the configfile lines of src/neutrino.cpp), bound by its address
#   (&g_settings.hdmi_cec_volume right after an opening parenthesis, a comma
#   or an equals sign) or as a settings field (a COREAPI_..._FIELD macro), or
#   read on a line that hands it to libstb-hal (SetAudioDestination), which
#   keeps it and sends nothing while the link is closed.
# - viaCec() is called only by CVolume::followCecRoute, for the route.
# - CVolume::cecRoute, the route volume and mute take, starts as false and is
#   set only by a statement of its own, cecRoute = cecLink && viaCec();, in
#   CVolume::followCecRoute. CVolume::cecLink, whether libstb-hal opened the
#   link, starts as false, and CVolume::followCecLink(bool open) does nothing
#   but cecLink = open; followCecRoute();. Any other assignment, compound
#   assignment, store, exchange or fetch of either, or its address taken
#   (& or std::addressof), fails.
# - CVolume::toCec() is defined once in src/driver/volume.cpp, and its one
#   return statement returns cecRoute.
# - Every call of SetCECMode hands its answer on in the statement
#   CVolume::followCecLink(videoDecoder->SetCECMode((VIDEO_HDMI_CEC_MODE)
#   g_settings.hdmi_cec_mode));, nothing else in it, once in each of
#   CCECSetup::setCECSettings and CCECSetup::changeNotify
#   (src/gui/cec_setup.cpp) and CMiscMenue::changeNotify
#   (src/gui/miscsettings_menu.cpp). The one exception closes the link on the
#   way down, SetCECMode((VIDEO_HDMI_CEC_MODE)0) or
#   SetCECMode(VIDEO_HDMI_CEC_MODE_OFF) in stop_daemons (src/neutrino.cpp) and
#   CFlashUpdate::exec (src/gui/update.cpp), where the box does not come back
#   to volume or mute.
# - SetAudioDestination is called only in those three functions, and
#   followCecRoute() only by CVolume::followCecLink and once by
#   CCECSetup::changeNotify, for the CEC volume control.
# - The box's volume is set to 100 only in CCECSetup::setCECSettings, which
#   the start calls, and there right after its followCecLink statement as
#   if (CVolume::toCec())
#   { g_settings.current_volume = 100; CZapit::getInstance()->SetVolume(100); }:
#   only once the link is open and volume and mute took it. Setting it to 100
#   is a statement, also one written over several lines, that assigns 100 to
#   g_settings.current_volume or hands 100 as the first argument to
#   SetVolume, setVolume or setVolumeExt.
# - When volume and mute go on to the device, CVolume::followCecRoute first
#   unmutes the box with g_Zapit->muteAudio(false), without asking: a mute key
#   pressed just before may not have reached the box yet, and zapit carries
#   its commands out in turn. It reads the box's mute only from audioDecoder,
#   as the zapit socket answers a failed request with a value it cannot tell
#   from a real one.
#
# Not seen: the setting or the route read or set through another name, such
# as a reference or a pointer; a place that decides on volume or mute by other
# means than CVolume::toCec(), such as the CEC mode alone; the volume set to
# 100 through a variable or a named constant, or by another function; which
# branch of CCECSetup::changeNotify calls followCecRoute(); and whether these
# calls run on every path through their function.
# A function is read from its head in column 0 to the next } in column 0, and
# the head names it up to the parenthesis of its parameters; on the head line a
# call counts only after its first {.
# Checked as text because these functions are the application and cannot be
# linked into the test binary.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src" ] || {
	echo "usage: check-cec-volume.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
[ -r "$STRIP" ] || { echo "check-cec-volume.sh: cannot read $STRIP" >&2; exit 1; }
MARK='@@file@@'

# Below these the scan is not reading the sources any more. When this was
# written src held 1141 source files, and the reads allowed above were 10.
FLOOR_FILES=1000
FLOOR_ALLOWED=6

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
find "$SRC/src" -type f \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) |
	sort > "$tmp/files"
files=`wc -l < "$tmp/files"`
if [ "$files" -lt "$FLOOR_FILES" ]; then
	echo "check-cec-volume.sh: $files source files in src is below the floor of $FLOOR_FILES" >&2
	exit 1
fi

xargs awk -v keepstrings=0 -v mark="$MARK" -f "$STRIP" < "$tmp/files" > "$tmp/code"
awk -v mark="$MARK" -v top="$SRC/" -v state="$tmp/state" -v returns="$tmp/returns" \
    -v sets="$tmp/sets" -v askers="$tmp/askers" -v follows="$tmp/follows" -v setters="$tmp/setters" \
    -v levels="$tmp/levels" '
	# Each of these first looks for the name as a plain string: a regular
	# expression built from a string is compiled again whenever the string
	# differs from the last one, which costs a minute over the whole tree.
	function reads(t, name) {
		return index(t, name) && t ~ ("(^|[^A-Za-z0-9_])" name "([^A-Za-z0-9_]|$)")
	}
	function calls(t, name) {
		return index(t, name) && t ~ ("(^|[^A-Za-z0-9_])" name "[[:blank:]]*[(]")
	}
	# an assignment, a compound one, a member function of the atomic that
	# writes it, or its address taken, with & or std::addressof, which a free
	# function such as std::atomic_store writes through
	function writes(t, name) {
		if (!index(t, name))
			return 0
		return t ~ ("(^|[^A-Za-z0-9_])" name "[[:blank:]]*([-+*/%|&^]|<<|>>)?=([^=]|$)") ||
		    t ~ ("(^|[^A-Za-z0-9_])" name "[[:blank:]]*([.]|->)[[:blank:]]*(store|exchange|compare_exchange_weak|compare_exchange_strong|fetch_[a-z_]+)[[:blank:]]*[(]") ||
		    t ~ ("(^|[^&])&[[:blank:]]*(CVolume[[:blank:]]*::[[:blank:]]*)?" name "([^A-Za-z0-9_]|$)") ||
		    t ~ ("(^|[^A-Za-z0-9_])addressof[[:blank:]]*[(][[:blank:]]*(CVolume[[:blank:]]*::[[:blank:]]*)?" name "([^A-Za-z0-9_]|$)")
	}
	# a statement that sets the volume of the box to 100: 100 assigned to
	# g_settings.current_volume, or 100 as the first argument of SetVolume,
	# setVolume or setVolumeExt. The statement is flat, with a blank where one
	# of its lines ended.
	function fullvolume(s) {
		if (!index(s, "100"))
			return 0
		return (index(s, "current_volume") && s ~ /(^|[^A-Za-z0-9_])g_settings *[.] *current_volume *= *100([^0-9]|$)/) ||
		    (index(s, "olume") && s ~ /(^|[^A-Za-z0-9_])(SetVolume|setVolume|setVolumeExt) *[(] *100 *[,)]/)
	}
	# the line, where it stands, into the list to, or to the output
	function report(to,    t) {
		t = line
		sub(/^[[:blank:]]+/, "", t)
		if (to == "")
			print file ":" n ": " t
		else
			print file ":" n ": " t > to
	}
	# a statement, by the line it starts on, into the list to: the line, or
	# the joined statement when it runs over several lines
	function reportat(to, at, t) {
		sub(/^[[:blank:]]+/, "", t)
		print file ":" at ": " t > to
	}
	index($0, mark) == 1 {
		file = substr($0, length(mark) + 1)
		if (index(file, top) == 1)
			file = substr(file, length(top) + 1)
		n = 0
		fn = ""
		stmt = ""
		next
	}
	{
		n++
		line = $0
		flat = line
		gsub(/[[:blank:]]/, "", flat)
		head = 0
	}
	# the head of a function: in column 0, not a declaration, named up to the
	# parenthesis of its parameters
	fn == "" && line ~ /^[A-Za-z_]/ && line !~ /;[[:blank:]]*$/ && match(line, /[A-Za-z0-9_~:]+[[:blank:]]*[(]/) {
		fn = substr(line, RSTART, RLENGTH - 1)
		sub(/[[:blank:]]+$/, "", fn)
		defined[file ":" fn]++
		named[fn]++
		head = 1
	}
	{
		key = file ":" fn
		# on the head line a call stands only in the body after its first {,
		# not in the name and parameters of the function
		calltext = line
		if (head)
			calltext = index(line, "{") ? substr(line, index(line, "{") + 1) : ""
		# the bodies read below, all short
		if (fn != "" && (file == "src/driver/volume.cpp" || key == "src/gui/cec_setup.cpp:CCECSetup::setCECSettings"))
			body[key] = body[key] flat
		# the volume set to 100, by statement: one may run over several
		# lines, joined here with a blank between them
		if (stmt == "")
			stmtn = n
		else
			stmt = stmt " "
		stmt = stmt flat
		while (match(stmt, /[;{}]/)) {
			piece = substr(stmt, 1, RSTART - 1)
			stmt = substr(stmt, RSTART + 1)
			if (fullvolume(piece)) {
				if (key == "src/gui/cec_setup.cpp:CCECSetup::setCECSettings")
					fulllevel++
				else
					reportat(levels, stmtn, stmtn == n ? line : piece ";")
			}
			stmtn = n
		}
		# a long run without the end of a statement is data, not code
		if (length(stmt) > 4096)
			stmt = ""
		if (reads(line, "hdmi_cec_volume")) {
			if (key == "src/driver/volume.cpp:CVolume::viaCec")
				allowed++
			else if (file == "src/system/settings.h" && line ~ /^[[:blank:]]*int[[:blank:]]+hdmi_cec_volume[[:blank:]]*;/)
				allowed++
			else if (file == "src/neutrino.cpp" && index(line, "configfile") > 0)
				allowed++
			else if (line ~ /[(,=][[:blank:]]*&[[:blank:]]*g_settings[[:blank:]]*\.[[:blank:]]*hdmi_cec_volume([^A-Za-z0-9_]|$)/)
				allowed++
			else if (line ~ /COREAPI_[A-Z_]*FIELD[A-Z_]*[[:blank:]]*\([[:blank:]]*hdmi_cec_volume[[:blank:]]*[,)]/)
				allowed++
			else if (line ~ /(^|[^A-Za-z0-9_])SetAudioDestination[[:blank:]]*\(/)
				allowed++
			else
				report("")
		}
		if (file == "src/driver/volume.cpp" && fn == "") {
			if (flat == "std::atomic<bool>CVolume::cecRoute(false);")
				routeinit++
			if (flat == "boolCVolume::cecLink(false);")
				linkinit++
		}
		if (writes(line, "cecRoute")) {
			if (key == "src/driver/volume.cpp:CVolume::followCecRoute" &&
			    (flat == "cecRoute=cecLink&&viaCec();" || flat == "cecRoute=viaCec()&&cecLink;"))
				routeset++
			else
				report(sets)
		}
		if (writes(line, "cecLink")) {
			if (key != "src/driver/volume.cpp:CVolume::followCecLink" || flat != "cecLink=open;")
				report(sets)
		}
	}
	calls(calltext, "viaCec") && !(file == "src/driver/volume.h" && flat == "staticboolviaCec();") {
		if (key == "src/driver/volume.cpp:CVolume::followCecRoute")
			asked[key]++
		else
			report(askers)
	}
	calls(calltext, "followCecRoute") && !(file == "src/driver/volume.h" && flat == "staticvoidfollowCecRoute();") {
		if (key == "src/driver/volume.cpp:CVolume::followCecLink" || key == "src/gui/cec_setup.cpp:CCECSetup::changeNotify")
			routed[key]++
		else
			report(follows)
	}
	calls(calltext, "followCecLink") && !(file == "src/driver/volume.h" && flat == "staticvoidfollowCecLink(boolopen);") {
		if ((key == "src/gui/cec_setup.cpp:CCECSetup::setCECSettings" ||
		     key == "src/gui/cec_setup.cpp:CCECSetup::changeNotify" ||
		     key == "src/gui/miscsettings_menu.cpp:CMiscMenue::changeNotify") &&
		    flat == "CVolume::followCecLink(videoDecoder->SetCECMode((VIDEO_HDMI_CEC_MODE)g_settings.hdmi_cec_mode));")
			linked[key]++
		else
			report(follows)
	}
	calls(calltext, "SetCECMode") && !calls(calltext, "followCecLink") {
		if (!((key == "src/neutrino.cpp:stop_daemons" || key == "src/gui/update.cpp:CFlashUpdate::exec") &&
		      (flat == "videoDecoder->SetCECMode((VIDEO_HDMI_CEC_MODE)0);" || flat == "videoDecoder->SetCECMode(VIDEO_HDMI_CEC_MODE_OFF);")))
			report(setters)
	}
	calls(calltext, "SetAudioDestination") {
		if (key != "src/gui/cec_setup.cpp:CCECSetup::setCECSettings" &&
		    key != "src/gui/cec_setup.cpp:CCECSetup::changeNotify" &&
		    key != "src/gui/miscsettings_menu.cpp:CMiscMenue::changeNotify")
			report(setters)
	}
	# the end of a function: a } in column 0, or the head line when it holds
	# the whole definition
	fn != "" && (line ~ /^}/ || (head && line ~ /[{]/ && gsub(/[{]/, "{", line) == gsub(/[}]/, "}", line))) {
		fn = ""
	}
	END {
		V = "src/driver/volume.cpp:CVolume::"
		b = body[V "viaCec"]
		both = 0
		while (match(b, /return[^;]*;/)) {
			r = substr(b, RSTART, RLENGTH)
			b = substr(b, RSTART + RLENGTH)
			if (r == "returnfalse;")
				continue
			if (r == "returng_settings.hdmi_cec_mode!=VIDEO_HDMI_CEC_MODE_OFF&&g_settings.hdmi_cec_volume;" ||
			    r == "returng_settings.hdmi_cec_volume&&g_settings.hdmi_cec_mode!=VIDEO_HDMI_CEC_MODE_OFF;")
				both++
			else
				print r > returns
		}
		split("viaCec toCec followCecLink followCecRoute", keys, " ")
		for (i = 1; i in keys; i++)
			print keys[i] " " (defined[V keys[i]] == 1 && named["CVolume::" keys[i]] == 1) > state
		split("src/gui/cec_setup.cpp:CCECSetup::setCECSettings src/gui/cec_setup.cpp:CCECSetup::changeNotify src/gui/miscsettings_menu.cpp:CMiscMenue::changeNotify", keys, " ")
		for (i = 1; i in keys; i++) {
			print "defined " keys[i] " " (defined[keys[i]] == 1) > state
			print "linked " keys[i] " " linked[keys[i]] + 0 > state
		}
		b = body[V "toCec"]
		rets = gsub(/return[^;]*;/, "&", b)
		print "toCec_returns_route " (rets == 1 && index(body[V "toCec"], "returncecRoute;") > 0) > state
		print "link_body " (body[V "followCecLink"] == "voidCVolume::followCecLink(boolopen){cecLink=open;followCecRoute();}") > state
		b = body[V "followCecRoute"]
		mutes = gsub(/getMuteStatus[(]/, "&", b)
		b = body[V "followCecRoute"]
		print "mute_from_decoder " (mutes == gsub(/audioDecoder->getMuteStatus[(][)]/, "&", b)) > state
		print "unmute_first " (index(body[V "followCecRoute"], "if(cecRoute){g_Zapit->muteAudio(false);") > 0) > state
		print "start_level " (index(body["src/gui/cec_setup.cpp:CCECSetup::setCECSettings"], "CVolume::followCecLink(videoDecoder->SetCECMode((VIDEO_HDMI_CEC_MODE)g_settings.hdmi_cec_mode));if(CVolume::toCec()){g_settings.current_volume=100;CZapit::getInstance()->SetVolume(100);}") > 0) > state
		print "full_levels " fulllevel + 0 > state
		print "both " both > state
		print "allowed " allowed + 0 > state
		print "route_init " routeinit + 0 > state
		print "link_init " linkinit + 0 > state
		print "route_sets " routeset + 0 > state
		print "notify_routes " routed["src/gui/cec_setup.cpp:CCECSetup::changeNotify"] + 0 > state
	}
' "$tmp/code" > "$tmp/found"

value() {
	awk -v key="$1" '$1 == key { print $2 }' "$tmp/state"
}
value2() {
	awk -v kind="$1" -v key="$2" '$1 == kind && $2 == key { print $3 }' "$tmp/state"
}
list() {
	if [ -s "$tmp/$1" ]; then
		echo "  $2" >&2
		sed 's/^/    /' "$tmp/$1" >&2
		bad=1
	fi
}

bad=0
for f in viaCec toCec followCecLink followCecRoute; do
	if [ "`value $f`" != 1 ]; then
		echo "  CVolume::$f is not defined once in src/driver/volume.cpp" >&2
		bad=1
	fi
done
if [ "`value viaCec`" = 1 ]; then
	list returns "these returns of CVolume::viaCec neither return false nor ask both hdmi_cec_mode != VIDEO_HDMI_CEC_MODE_OFF && hdmi_cec_volume:"
	if [ "`value both`" -lt 1 ]; then
		echo "  no return of CVolume::viaCec asks both hdmi_cec_mode != VIDEO_HDMI_CEC_MODE_OFF && hdmi_cec_volume" >&2
		bad=1
	fi
fi
if [ "`value toCec`" = 1 ] && [ "`value toCec_returns_route`" != 1 ]; then
	echo "  CVolume::toCec does not return cecRoute alone" >&2
	bad=1
fi
if [ "`value followCecLink`" = 1 ] && [ "`value link_body`" != 1 ]; then
	echo "  CVolume::followCecLink(bool open) does more or less than cecLink = open; followCecRoute();" >&2
	bad=1
fi
if [ "`value followCecRoute`" = 1 ]; then
	if [ "`value route_sets`" -lt 1 ]; then
		echo "  CVolume::followCecRoute does not take up the route with a statement cecRoute = cecLink && viaCec();" >&2
		bad=1
	fi
	if [ "`value mute_from_decoder`" != 1 ]; then
		echo "  CVolume::followCecRoute reads the mute other than from audioDecoder" >&2
		bad=1
	fi
	if [ "`value unmute_first`" != 1 ]; then
		echo "  CVolume::followCecRoute does not first unmute the box when volume and mute go on to the device: if (cecRoute) { g_Zapit->muteAudio(false); ..." >&2
		bad=1
	fi
fi
if [ "`value2 defined src/gui/cec_setup.cpp:CCECSetup::setCECSettings`" = 1 ] &&
   { [ "`value start_level`" != 1 ] || [ "`value full_levels`" != 2 ]; }; then
	echo "  CCECSetup::setCECSettings does not set the box to 100 once, right after its followCecLink statement and only as if (CVolume::toCec()) { g_settings.current_volume = 100; CZapit::getInstance()->SetVolume(100); }" >&2
	bad=1
fi
if [ "`value route_init`" != 1 ]; then
	echo "  src/driver/volume.cpp does not start CVolume::cecRoute as false: std::atomic<bool> CVolume::cecRoute(false);" >&2
	bad=1
fi
if [ "`value link_init`" != 1 ]; then
	echo "  src/driver/volume.cpp does not start CVolume::cecLink as false: bool CVolume::cecLink(false);" >&2
	bad=1
fi
list sets "these set CVolume::cecRoute or CVolume::cecLink other than as followCecRoute and followCecLink do, or take the address of one:"
list askers "these ask CVolume::viaCec outside CVolume::followCecRoute; a decision asks CVolume::toCec:"
list follows "these call followCecLink or followCecRoute outside the places that hand the CEC settings to libstb-hal, or hand followCecLink anything but the answer of SetCECMode for the mode in the settings:"
list levels "these set the box's volume to 100 outside CCECSetup::setCECSettings, before volume and mute are known to go over an open CEC link:"
list setters "these hand the CEC mode or the CEC volume control to libstb-hal where the route does not follow it:"
for f in src/gui/cec_setup.cpp:CCECSetup::setCECSettings src/gui/cec_setup.cpp:CCECSetup::changeNotify src/gui/miscsettings_menu.cpp:CMiscMenue::changeNotify; do
	name="${f#*:} in ${f%%:*}"
	if [ "`value2 defined $f`" != 1 ]; then
		echo "  $name is not defined once; the scan has stopped matching" >&2
		bad=1
	elif [ "`value2 linked $f`" != 1 ]; then
		echo "  $name does not hand the answer of SetCECMode to CVolume::followCecLink once" >&2
		bad=1
	fi
done
if [ "`value notify_routes`" != 1 ]; then
	echo "  CCECSetup::changeNotify in src/gui/cec_setup.cpp does not call followCecRoute() once, for the CEC volume control" >&2
	bad=1
fi
allowed=`value allowed`
if [ "$allowed" -lt "$FLOOR_ALLOWED" ]; then
	echo "  the allowed reads of hdmi_cec_volume are $allowed, below the floor of $FLOOR_ALLOWED; the scan has stopped matching" >&2
	bad=1
fi
list found "these read hdmi_cec_volume themselves rather than ask CVolume::viaCec, which also asks whether CEC is on:"

[ "$bad" -eq 0 ] || {
	echo "check-cec-volume.sh: volume and mute can go to a CEC link that is off or closed, or stay on a route the CEC link has left" >&2
	exit 1
}
echo "check-cec-volume.sh: volume and mute take the route CVolume::viaCec gave when the CEC settings last reached libstb-hal, over a link libstb-hal opened, and viaCec asks whether CEC is on"
