#!/bin/sh
# Volume and mute go over the HDMI CEC link only while CEC is on. The CEC menu
# names where they go (hdmi_cec_volume: off, the audio system or the
# television), and that choice stays in the settings when CEC is switched off,
# its menu item only greyed out. A key handed to the link then reaches no
# device: the box changes neither its own volume nor its mute, and the volume
# bar does not show. The same holds for a link that libstb-hal could not open.
# A setting that has not reached libstb-hal yet moves neither: volume and mute
# keep the route, and the link the destination, they took when the settings
# last reached it. Over an open link they go to the device only while it
# answers, as libstb-hal hears it; the box plays at 100 while the device takes
# them and at its own level otherwise, and that own level is what is saved.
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
# - viaCec() is called only by CVolume::followCecRoute, which does nothing but
#   cecVia = viaCec(); followCecAnswer(true);.
# - CVolume::cecRoute, the route volume and mute take, starts as false and is
#   set only by a statement of its own, cecRoute = route;, in
#   CVolume::followCecAnswer, which takes the route as
#   const bool route = cecLink && cecVia && cecAnswers(wait);.
#   CVolume::cecVia, what viaCec() said, starts as false and is set only by
#   cecVia = viaCec(); in followCecRoute. CVolume::boxVolume, the box's own
#   level while the device takes volume and mute, is set only by
#   boxVolume = g_settings.current_volume; in followCecAnswer.
#   CVolume::cecLink, whether libstb-hal opened the link, starts as false, and
#   CVolume::followCecLink(bool open) does nothing but
#   cecLink = open; followCecRoute();. Any other assignment, compound
#   assignment, store, exchange or fetch of the four, or the address of one
#   taken (& or std::addressof), fails.
# - cecAnswers, a function of src/driver/volume.cpp defined once, returns
#   (wait ? cec->AwaitAudioState(500) : cec->GetAudioState())
#   == VIDEO_HDMI_CEC_AUDIO_ANSWERS at least once and false at most once,
#   and nothing else: a device not heard yet counts as silent, and no return
#   gives volume and mute to the device without asking libstb-hal.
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
# - CVolume::followCecAnswer begins with
#   const bool route = cecLink && cecVia && cecAnswers(wait);
#   if (route == cecRoute) return;
#   { std::lock_guard<std::mutex> lock(levelLock); if (route) { boxVolume =
#   g_settings.current_volume; g_settings.current_volume = 100; } else
#   g_settings.current_volume = boxVolume; cecRoute = route; }
#   CZapit::getInstance()->SetVolume(g_settings.current_volume);
#   if (!g_volume) return;: the level goes with the route, also at the start,
#   under the lock that CVolume::ownVolume() reads them by, a
#   static std::mutex levelLock; of src/driver/volume.cpp. The box's volume
#   is set to 100 there only. Setting it to 100 is a statement, also one
#   written over several lines, that assigns 100 to
#   g_settings.current_volume or hands 100 as the first argument to
#   SetVolume, setVolume or setVolumeExt.
# - CNeutrinoApp::saveSetup (src/neutrino.cpp) does not read
#   g_settings.current_volume and saves
#   configfile.setInt32(..., CVolume::ownVolume()) once, and
#   CVolume::ownVolume() does nothing but
#   std::lock_guard<std::mutex> lock(levelLock);
#   return toCec() ? boxVolume : g_settings.current_volume;.
# - CNeutrinoApp::upgradeSetup (src/neutrino.cpp) sets the box's level to
#   the default of loadSetup where a settings file written while
#   hdmi_cec_volume was set holds 0 or 100 for it, unless a start volume is
#   set: if (g_settings.version_pseudo < "<stamp>") { if
#   (configfile.getInt32("hdmi_cec_volume", 0) && g_settings.start_volume <
#   0 && (g_settings.current_volume == 0 || g_settings.current_volume ==
#   100)) g_settings.current_volume = <level>; }, once, with <level> the
#   default in g_settings.current_volume = configfile.getInt32(
#   "current_volume", <level>); of loadSetup and <stamp> not past
#   NEUTRINO_VERSION_PSEUDO of version_pseudo.h, below which upgradeSetup
#   runs.
# - cecRequest (src/neutrino.cpp) takes the device's answer up first, before
#   it asks whether CEC is on, as the link follows the mode that reached
#   libstb-hal and not the one in the settings, and outside standby:
#   if (event == VIDEO_HDMI_CEC_EVENT_AUDIO) { if (CNeutrinoApp::getInstance()
#   ->getMode() != NeutrinoModes::mode_standby)
#   CVolume::followCecAnswer(false); return messages_return::handled; }.
# - CVolume::setVolumeExt, the level a client of the box asks for, begins
#   with if (toCec()) { coreapi::osd::announceVolume(
#   CZapit::getInstance()->GetVolume()); return; }: the device takes the
#   volume, as it does for the scripts, and the client hears the level the
#   box plays at.
# - When volume and mute go on to the device, CVolume::followCecAnswer first
#   unmutes the box with g_Zapit->muteAudio(false), without asking: a mute key
#   pressed just before may not have reached the box yet, and zapit carries
#   its commands out in turn. It reads the box's mute only from audioDecoder,
#   as the zapit socket answers a failed request with a value it cannot tell
#   from a real one.
# - After a change of the route, CVolume::followCecAnswer hands the new level
#   to the display right after if (!g_volume) return;, as the start does:
#   if (g_info.hw_caps->display_has_statusline)
#   CVFD::getInstance()->showVolume(g_settings.current_volume, false); else
#   CVFD::getInstance()->setVolume(g_settings.current_volume);.
#
# Not seen: the setting or the route read or set through another name, such
# as a reference or a pointer; a place that decides on volume or mute by other
# means than CVolume::toCec(), such as the CEC mode alone; the volume set to
# 100 through a variable or a named constant, or by another function; which
# branch of CCECSetup::changeNotify calls followCecRoute(); who else calls
# followCecAnswer, such as the volume and mute keys; whether these calls run
# on every path through their function; what libstb-hal hears from the
# device, which it decides itself; and whether a later upgrade of the settings
# undoes the one above.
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
    -v levels="$tmp/levels" -v saves="$tmp/saves" -v odd="$tmp/odd" '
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
		if (fn != "" && (file == "src/driver/volume.cpp" || key == "src/neutrino.cpp:cecRequest"))
			body[key] = body[key] flat
		if (key == "src/neutrino.cpp:CNeutrinoApp::saveSetup") {
			if (flat == "configfile.setInt32(0,CVolume::ownVolume());")
				ownsaved++
			else if (reads(line, "current_volume"))
				report(saves)
		}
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
				if (key == "src/driver/volume.cpp:CVolume::followCecAnswer")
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
			if (flat == "boolCVolume::cecVia(false);")
				viainit++
			if (flat == "staticstd::mutexlevelLock;")
				lockinit++
		}
		if (writes(line, "cecRoute")) {
			if (key == "src/driver/volume.cpp:CVolume::followCecAnswer" && flat == "cecRoute=route;")
				routeset++
			else
				report(sets)
		}
		if (writes(line, "boxVolume")) {
			if (key == "src/driver/volume.cpp:CVolume::followCecAnswer" && flat == "boxVolume=g_settings.current_volume;")
				boxset++
			else
				report(sets)
		}
		if (writes(line, "cecVia")) {
			if (key == "src/driver/volume.cpp:CVolume::followCecRoute" && flat == "cecVia=viaCec();")
				viaset++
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
		A = "src/driver/volume.cpp:cecAnswers"
		b = body[A]
		heard = 0
		unheard = 0
		while (match(b, /return[^;]*;/)) {
			r = substr(b, RSTART, RLENGTH)
			b = substr(b, RSTART + RLENGTH)
			if (r == "returnfalse;")
				unheard++
			else if (r == "return(wait?cec->AwaitAudioState(500):cec->GetAudioState())==VIDEO_HDMI_CEC_AUDIO_ANSWERS;")
				heard++
			else
				print r > odd
		}
		print "answers " (defined[A] == 1 && named["cecAnswers"] == 1) > state
		print "heard " heard > state
		print "unheard " unheard > state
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
		split("viaCec toCec followCecLink followCecRoute followCecAnswer ownVolume", keys, " ")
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
		print "route_body " (body[V "followCecRoute"] == "voidCVolume::followCecRoute(){cecVia=viaCec();followCecAnswer(true);}") > state
		print "own_body " (body[V "ownVolume"] == "intCVolume::ownVolume(){std::lock_guard<std::mutex>lock(levelLock);returntoCec()?boxVolume:g_settings.current_volume;}") > state
		b = body[V "followCecAnswer"]
		mutes = gsub(/getMuteStatus[(]/, "&", b)
		b = body[V "followCecAnswer"]
		print "mute_from_decoder " (mutes == gsub(/audioDecoder->getMuteStatus[(][)]/, "&", b)) > state
		print "unmute_first " (index(body[V "followCecAnswer"], "if(cecRoute){g_Zapit->muteAudio(false);") > 0) > state
		print "answer_display " (index(body[V "followCecAnswer"], "if(!g_volume)return;if(g_info.hw_caps->display_has_statusline)CVFD::getInstance()->showVolume(g_settings.current_volume,false);elseCVFD::getInstance()->setVolume(g_settings.current_volume);") > 0) > state
		print "answer_level " (index(body[V "followCecAnswer"], "voidCVolume::followCecAnswer(boolwait){constboolroute=cecLink&&cecVia&&cecAnswers(wait);if(route==cecRoute)return;{std::lock_guard<std::mutex>lock(levelLock);if(route){boxVolume=g_settings.current_volume;g_settings.current_volume=100;}elseg_settings.current_volume=boxVolume;cecRoute=route;}CZapit::getInstance()->SetVolume(g_settings.current_volume);if(!g_volume)return;") == 1) > state
		print "ext_on_device " (index(body[V "setVolumeExt"], "voidCVolume::setVolumeExt(intvol){if(toCec()){coreapi::osd::announceVolume(CZapit::getInstance()->GetVolume());return;}") == 1) > state
		print "full_levels " fulllevel + 0 > state
		print "own_saved " ownsaved + 0 > state
		print "audio_event " (index(body["src/neutrino.cpp:cecRequest"], "staticintcecRequest(intevent){if(event==VIDEO_HDMI_CEC_EVENT_AUDIO){if(CNeutrinoApp::getInstance()->getMode()!=NeutrinoModes::mode_standby)CVolume::followCecAnswer(false);returnmessages_return::handled;}") == 1) > state
		print "both " both > state
		print "allowed " allowed + 0 > state
		print "route_init " routeinit + 0 > state
		print "link_init " linkinit + 0 > state
		print "via_init " viainit + 0 > state
		print "lock_init " lockinit + 0 > state
		print "route_sets " routeset + 0 > state
		print "box_sets " boxset + 0 > state
		print "via_sets " viaset + 0 > state
		print "notify_routes " routed["src/gui/cec_setup.cpp:CCECSetup::changeNotify"] + 0 > state
	}
' "$tmp/code" > "$tmp/found"

# The upgrade of a settings file, read with its literals: the key and the
# version are literals. A function is read as above.
awk -v keepstrings=1 -f "$STRIP" "$SRC/src/neutrino.cpp" > "$tmp/neutrino"
pseudo=`sed -n 's/^#define[[:blank:]]*NEUTRINO_VERSION_PSEUDO[[:blank:]]*"\([0-9]*\)".*/\1/p' "$SRC/version_pseudo.h" 2>/dev/null`
awk -v pseudo="$pseudo" '
	{
		line = $0
		flat = line
		gsub(/[[:blank:]]/, "", flat)
		head = 0
	}
	fn == "" && line ~ /^[A-Za-z_]/ && line !~ /;[[:blank:]]*$/ && match(line, /[A-Za-z0-9_~:]+[[:blank:]]*[(]/) {
		fn = substr(line, RSTART, RLENGTH - 1)
		sub(/[[:blank:]]+$/, "", fn)
		head = 1
	}
	fn == "CNeutrinoApp::upgradeSetup" {
		up = up flat
	}
	fn == "CNeutrinoApp::loadSetup" && index(flat, "g_settings.current_volume=configfile.getInt32(\"current_volume\",") == 1 {
		dflt = substr(flat, length("g_settings.current_volume=configfile.getInt32(\"current_volume\",") + 1)
		if (dflt ~ /^[0-9]+[)];$/) {
			sub(/[)];$/, "", dflt)
			dflts++
		}
	}
	fn != "" && (line ~ /^}/ || (head && line ~ /[{]/ && gsub(/[{]/, "{", line) == gsub(/[}]/, "}", line))) {
		fn = ""
	}
	END {
		open = "if(g_settings.version_pseudo<\""
		want = "\"){if(configfile.getInt32(\"hdmi_cec_volume\",0)&&g_settings.start_volume<0&&(g_settings.current_volume==0||g_settings.current_volume==100))g_settings.current_volume="
		s = up
		found = 0
		while ((i = index(s, open)) > 0) {
			s = substr(s, i + length(open))
			j = index(s, "\"")
			if (j < 2)
				continue
			stamp = substr(s, 1, j - 1)
			r = substr(s, j)
			if (index(r, want) != 1)
				continue
			r = substr(r, length(want) + 1)
			k = index(r, ";}")
			if (k < 2)
				continue
			level = substr(r, 1, k - 1)
			if (stamp !~ /^[0-9]+$/ || level !~ /^[0-9]+$/)
				continue
			found++
			at = stamp
			to = level
		}
		print "migrations " found
		print "migration_level " (found == 1 && dflts == 1 && (to "") == (dflt "")) + 0
		print "migration_runs " (found == 1 && pseudo ~ /^[0-9]+$/ && length(at) == length(pseudo) && (at "") <= (pseudo "")) + 0
	}
' "$tmp/neutrino" > "$tmp/upgrade"

value() {
	awk -v key="$1" '$1 == key { print $2 }' "$tmp/state"
}
upgrade() {
	awk -v key="$1" '$1 == key { print $2 }' "$tmp/upgrade"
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
for f in viaCec toCec followCecLink followCecRoute followCecAnswer ownVolume; do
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
if [ "`value followCecRoute`" = 1 ] && [ "`value route_body`" != 1 ]; then
	echo "  CVolume::followCecRoute() does more or less than cecVia = viaCec(); followCecAnswer(true);" >&2
	bad=1
fi
if [ "`value via_sets`" != 1 ]; then
	echo "  CVolume::followCecRoute does not take up viaCec() once with a statement cecVia = viaCec();" >&2
	bad=1
fi
if [ "`value answers`" != 1 ]; then
	echo "  cecAnswers is not defined once in src/driver/volume.cpp" >&2
	bad=1
else
	list odd "these returns of cecAnswers neither return false nor ask whether the device answers:"
	if [ "`value heard`" -lt 1 ]; then
		echo "  no return of cecAnswers asks (wait ? cec->AwaitAudioState(500) : cec->GetAudioState()) == VIDEO_HDMI_CEC_AUDIO_ANSWERS" >&2
		bad=1
	fi
	if [ "`value unheard`" -gt 1 ]; then
		echo "  cecAnswers returns false more than once" >&2
		bad=1
	fi
fi
if [ "`value followCecAnswer`" = 1 ]; then
	if [ "`value route_sets`" != 1 ] || [ "`value box_sets`" != 1 ]; then
		echo "  CVolume::followCecAnswer does not set the route once as cecRoute = route; and the box's own level once as boxVolume = g_settings.current_volume;" >&2
		bad=1
	fi
	if [ "`value mute_from_decoder`" != 1 ]; then
		echo "  CVolume::followCecAnswer reads the mute other than from audioDecoder" >&2
		bad=1
	fi
	if [ "`value unmute_first`" != 1 ]; then
		echo "  CVolume::followCecAnswer does not first unmute the box when volume and mute go on to the device: if (cecRoute) { g_Zapit->muteAudio(false); ..." >&2
		bad=1
	fi
	if [ "`value answer_display`" != 1 ]; then
		echo "  CVolume::followCecAnswer does not hand the new level to the display right after if (!g_volume) return;, as the start does: if (g_info.hw_caps->display_has_statusline) CVFD::getInstance()->showVolume(g_settings.current_volume, false); else CVFD::getInstance()->setVolume(g_settings.current_volume);" >&2
		bad=1
	fi
	if [ "`value answer_level`" != 1 ] || [ "`value full_levels`" != 1 ]; then
		echo "  CVolume::followCecAnswer does not begin with const bool route = cecLink && cecVia && cecAnswers(wait); if (route == cecRoute) return; { std::lock_guard<std::mutex> lock(levelLock); if (route) { boxVolume = g_settings.current_volume; g_settings.current_volume = 100; } else g_settings.current_volume = boxVolume; cecRoute = route; } CZapit::getInstance()->SetVolume(g_settings.current_volume); if (!g_volume) return;, or sets the box to 100 elsewhere in it" >&2
		bad=1
	fi
fi
if [ "`value ownVolume`" = 1 ] && [ "`value own_body`" != 1 ]; then
	echo "  CVolume::ownVolume() does more or less than std::lock_guard<std::mutex> lock(levelLock); return toCec() ? boxVolume : g_settings.current_volume;" >&2
	bad=1
fi
if [ "`value lock_init`" != 1 ]; then
	echo "  src/driver/volume.cpp does not define the lock of the route and the level once: static std::mutex levelLock;" >&2
	bad=1
fi
if [ "`upgrade migrations`" != 1 ]; then
	echo "  CNeutrinoApp::upgradeSetup in src/neutrino.cpp does not set the box's level of a file written with hdmi_cec_volume set once, as if (g_settings.version_pseudo < \"<stamp>\") { if (configfile.getInt32(\"hdmi_cec_volume\", 0) && g_settings.start_volume < 0 && (g_settings.current_volume == 0 || g_settings.current_volume == 100)) g_settings.current_volume = <level>; }" >&2
	bad=1
else
	if [ "`upgrade migration_level`" != 1 ]; then
		echo "  the level CNeutrinoApp::upgradeSetup sets is not the default of g_settings.current_volume = configfile.getInt32(\"current_volume\", <level>); in CNeutrinoApp::loadSetup" >&2
		bad=1
	fi
	if [ "`upgrade migration_runs`" != 1 ]; then
		echo "  the version of that upgrade is past NEUTRINO_VERSION_PSEUDO in version_pseudo.h, so it does not run" >&2
		bad=1
	fi
fi
if [ "`value ext_on_device`" != 1 ]; then
	echo "  CVolume::setVolumeExt does not begin with if (toCec()) { coreapi::osd::announceVolume(CZapit::getInstance()->GetVolume()); return; }" >&2
	bad=1
fi
if [ "`value own_saved`" != 1 ]; then
	echo "  CNeutrinoApp::saveSetup in src/neutrino.cpp does not save CVolume::ownVolume() once, as configfile.setInt32(\"current_volume\", CVolume::ownVolume());" >&2
	bad=1
fi
list saves "these read g_settings.current_volume in CNeutrinoApp::saveSetup, which saves the box's own level, CVolume::ownVolume():"
if [ "`value audio_event`" != 1 ]; then
	echo "  cecRequest in src/neutrino.cpp does not begin with taking the device's answer up outside standby: if (event == VIDEO_HDMI_CEC_EVENT_AUDIO) { if (CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby) CVolume::followCecAnswer(false); return messages_return::handled; }" >&2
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
if [ "`value via_init`" != 1 ]; then
	echo "  src/driver/volume.cpp does not start CVolume::cecVia as false: bool CVolume::cecVia(false);" >&2
	bad=1
fi
list sets "these set CVolume::cecRoute, CVolume::cecVia, CVolume::cecLink or CVolume::boxVolume other than as followCecAnswer, followCecRoute and followCecLink do, or take the address of one:"
list askers "these ask CVolume::viaCec outside CVolume::followCecRoute; a decision asks CVolume::toCec:"
list follows "these call followCecLink or followCecRoute outside the places that hand the CEC settings to libstb-hal, or hand followCecLink anything but the answer of SetCECMode for the mode in the settings:"
list levels "these set the box's volume to 100 outside CVolume::followCecAnswer, where volume and mute go on to an answering device:"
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
	echo "check-cec-volume.sh: volume and mute can go to a CEC link that is off or closed or to a device that does not answer, or stay on a route the CEC link has left" >&2
	exit 1
}
echo "check-cec-volume.sh: volume and mute take the route CVolume::viaCec gave when the CEC settings last reached libstb-hal, over a link libstb-hal opened and while the device answers, and viaCec asks whether CEC is on"
