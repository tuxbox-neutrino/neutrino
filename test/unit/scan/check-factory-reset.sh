#!/bin/sh
# The factory reset, the action "all" of CDataResetNotifier::exec. Read in the
# order its statements stand:
#  1. a recording refuses it before a file goes: ExitRun() asks the user while
#     something is recorded, and after a No there the box would run on with its
#     settings gone. A timeshift alone does not, and is stopped behind that
#     (StopAutoRecord), so that a reset that is refused leaves it running;
#  2. the files of the web server go with the settings, so that no login, no
#     token and no port of the owner before is left: httpd::removeConfigFiles
#     is called once, with the names global.h gives the three, in a block under
#     if (delete_all), so that a reset of the settings alone keeps them;
#  3. coreapi::SettingsWrite::freeze() stands ahead of that call, so that no
#     writer puts one of them back before the reboot, and behind the last of
#     the program's own saves here (saveSetup, reinitChannels), which it would
#     refuse. Nothing here takes it back (thaw);
#  4. the reboot is posted once, behind that call and behind every message: a
#     message window takes what was posted before it opened, and would be gone
#     before anybody read it.
# The program cannot be linked into the test binary, so it is checked as text,
# without comments, literals, blanks and line breaks.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-factory-reset.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
F=src/system/setting_helpers.cpp
[ -r "$SRC/$F" ] || { echo "check-factory-reset.sh: cannot read $SRC/$F" >&2; exit 1; }
for a in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$a" ] || { echo "check-factory-reset.sh: cannot read $HERE/$a" >&2; exit 1; }
done

awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$F" | awk -f "$HERE/blank-if0.awk" |
	awk 'index($0, "int CDataResetNotifier::exec(") == 1 { f = 1 } f { print } f && /^}/ { exit }' |
	tr -d ' \t\r\n' | awk -v file="$F" '
	function fail(what) { print file ": " what > "/dev/stderr"; bad = 1 }
	function count(s,   n, t, i) {
		t = $0
		while ((i = index(t, s)) > 0) { n++; t = substr(t, i + length(s)) }
		return n + 0
	}
	# where s stands last, 0 where it does not
	function last(s,   p, o, i) {
		while ((i = index(substr($0, o + 1), s)) > 0) { o += i; p = o }
		return p + 0
	}
	# whether a block that holds position p opens behind if(delete_all)
	function under(p,   i, c, d, k) {
		for (i = 1; i < p; i++) {
			c = substr($0, i, 1)
			if (c == "{") {
				all[++d] = (i > 14 && substr($0, i - 14, 14) == "if(delete_all)")
			} else if (c == "}")
				d--
		}
		for (k = 1; k <= d; k++)
			if (all[k])
				return 1
		return 0
	}
	{
		seen = 1
		ask = index($0, "if(CRecordManager::getInstance()->RecordingStatus()&&!CRecordManager::getInstance()->TimeshiftOnly())")
		gone = 0
		n = split("my_system( unlink( remove( removeConfigFiles(", takes, " ")
		for (i = 1; i <= n; i++) {
			p = index($0, takes[i])
			if (p && (!gone || p < gone))
				gone = p
		}
		no = 0
		if (ask && match(substr($0, ask, gone - ask), /TimeshiftOnly\(\)\)\{[^{}]*return[^{};]*;\}/))
			no = ask + RSTART + RLENGTH - 2
		if (!no || !under(ask))
			fail("a recording other than a timeshift does not refuse the factory reset before a file is removed")
		halt = index($0, "StopAutoRecord(")
		if (!halt || halt < no || halt > gone)
			fail("a timeshift is not stopped between the refusal and the first removal")

		call = "httpd::removeConfigFiles(HTTPD_SERVER_FILE,HTTPD_ACCESS_FILE,HTTPD_ACCESS_FORMER_FILE)"
		files = index($0, call)
		if (count("removeConfigFiles(") != 1 || !files || !under(files)) {
			fail("the factory reset, and it alone, does not remove the files of the web server (" call ")")
			exit
		}

		hold = index($0, "coreapi::SettingsWrite::freeze();")
		if (!hold || hold > files)
			fail("a writer can put a file of the web server back before the reboot (coreapi::SettingsWrite::freeze)")
		else if (hold < last("saveSetup(") || hold < last("reinitChannels("))
			fail("the settings are frozen ahead of a save of the reset itself")
		if (count("thaw("))
			fail("the reset takes the freeze of the settings back (thaw)")

		boot = index($0, "NeutrinoMessages::REBOOT")
		if (count("NeutrinoMessages::REBOOT") != 1 || boot < files || boot < last("DisplayErrorMessage(") || boot < last("ShowMsg("))
			fail("the reboot is not posted once and last, behind the removal and its message")
	}
	END {
		if (!seen) {
			print file ": no definition of CDataResetNotifier::exec" > "/dev/stderr"
			bad = 1
		}
		exit bad
	}' || { echo "check-factory-reset.sh: FAILED" >&2; exit 1; }

echo "check-factory-reset.sh: the factory reset takes the files of the web server along, last and with no writer behind it"
