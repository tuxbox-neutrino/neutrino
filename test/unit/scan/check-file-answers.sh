#!/bin/sh
# check-file-answers.sh - a file nhttpd's own handlers send by a name somebody
# else can steer goes out of a descriptor that was checked
#
# Copyright (C) 2026 Thilo Graf
#
# License: GPL-2.0-or-later
#
# A handler can answer with a file by name (hh->SendFile), and the transport
# then opens that name itself; or it can open the file, check what it opened
# and hand the descriptor on (hh->SendOpenedFile). None of the files that hold
# who may reach the box may go out either way, whatever the name is: a fixed
# name can be a link or a second name of one of them. The transport and the
# control API's handlers need the whole program and cannot all be linked into
# the test binary, so the rule is held here, read as text with comments and
# #if 0 blocks out, and with literals out wherever a rule does not read one:
#
#  - the transport opens a file a hook named through ystatic::openToSend,
#    before the answer's header, and sends that descriptor; it opens no file
#    by name anywhere else;
#  - LogoCGI, whose file a channel list names, opens it through
#    ystatic::openToSend and sends that descriptor with SendOpenedPicture,
#    and in between asks once whether the file begins as a picture
#    (picturestart::beginsAsPicture). This part sees that the call is there
#    and where, not what is done with its answer;
#  - the server reads each of its three web folders through
#    ystatic::rootRefused before it serves anything from them;
#  - the image's version file, one line of which can hold a key, is never
#    answered with by name, as a macro or as a literal: VersionCGI and
#    InfoCGI go through sendVersionInfo, which opens the file through
#    ystatic::openToSend and passes what it read through
#    withoutSecretLines. This part reads the names of calls; it does not
#    follow the bytes from the file to the answer.
#
# usage: check-file-answers.sh <top_srcdir>
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC/src/nhttpd" ] || {
	echo "usage: check-file-answers.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
STRIP="$HERE/strip-comments.awk"
IF0="$HERE/blank-if0.awk"
CONTROL="$SRC/src/nhttpd/tuxboxapi/controlapi.cpp"
for f in "$STRIP" "$IF0" "$CONTROL"; do
	[ -r "$f" ] || { echo "check-file-answers.sh: cannot read $f" >&2; exit 1; }
done

RESPONSE="$SRC/src/nhttpd/yhttpd_core/yresponse.cpp"
[ -r "$RESPONSE" ] || { echo "check-file-answers.sh: cannot read $RESPONSE" >&2; exit 1; }
fail=0
# The transport's answer from a file: from the test of HANDLED_SENDFILE that
# sends it to the end of that block.
awk -v keepstrings=0 -f "$STRIP" "$RESPONSE" | awk -f "$IF0" | awk '
	!inside && !done && prev ~ /status[ \t]*==[ \t]*HANDLED_SENDFILE/ && /RequestCanceled/ { inside = 1 }
	inside {
		if ($0 ~ /ystatic::openToSend[ \t]*\(/ && !header) opens++
		if ($0 ~ /BuildHeader[ \t]*\(/) header = 1
		if ($0 ~ /SendFile[ \t]*\(/ && $0 ~ /SendFileFd|filed/) sends++
		o = gsub(/\{/, "{")
		c = gsub(/\}/, "}")
		depth += o - c
		if (o > 0) body = 1
		if (body && depth == 0) { inside = 0; done = 1 }
	}
	# no file opened by its name anywhere else in the transport
	!inside && /(^|[^A-Za-z0-9_:.>])(open|fopen)[ \t]*\(/ { byname++ }
	/CWebserverResponse::Sendfile[ \t]*\(/ { byname++ }
	{ prev = $0 }
	END {
		if (!done) { print "check-file-answers.sh: the transport'"'"'s answer from a file was not found, so the scan has stopped matching" > "/dev/stderr"; exit 1 }
		if (opens != 1) { print "check-file-answers.sh: the transport does not open a file a hook named through ystatic::openToSend before its header" > "/dev/stderr"; exit 1 }
		if (sends < 1) { print "check-file-answers.sh: the transport does not send the descriptor it opened" > "/dev/stderr"; exit 1 }
		if (byname) { print "check-file-answers.sh: the transport opens a file by its name past ystatic::openToSend" > "/dev/stderr"; exit 1 }
	}
' || fail=1

# The server reads its web folders through ystatic::rootRefused, all three of
# them, before anything is served from them.
YHTTPD="$SRC/src/nhttpd/yhttpd.cpp"
[ -r "$YHTTPD" ] || { echo "check-file-answers.sh: cannot read $YHTTPD" >&2; exit 1; }
awk -v keepstrings=1 -f "$STRIP" "$YHTTPD" | awk -f "$IF0" > "${TMPDIR:-/tmp}/check-file-answers.$$"
for key in WebsiteMain.directory WebsiteMain.override_directory WebsiteMain.hosted_directory; do
	grep -q -F "{ \"$key\"," "${TMPDIR:-/tmp}/check-file-answers.$$" || {
		echo "check-file-answers.sh: yhttpd.cpp does not hold $key to ystatic::rootRefused" >&2
		fail=1
	}
done
grep -q -E 'ystatic::rootRefused[[:blank:]]*\([[:blank:]]*ConfigList\[roots\[i\]\[0\]\]' "${TMPDIR:-/tmp}/check-file-answers.$$" || {
	echo "check-file-answers.sh: yhttpd.cpp reads its web folders without ystatic::rootRefused" >&2
	fail=1
}
rm -f "${TMPDIR:-/tmp}/check-file-answers.$$"

# LogoCGI, from its opening line to the end of its body
awk -v keepstrings=0 -f "$STRIP" "$CONTROL" | awk -f "$IF0" | awk '
	!inside && !done && /^void[ \t]+CControlAPI::LogoCGI[ \t]*\(/ { inside = 1 }
	inside {
		if ($0 ~ /ystatic::openToSend[ \t]*\(/) { opens++; opened = NR }
		line = $0
		n = gsub(/picturestart::beginsAsPicture[ \t]*\(/, "", line)
		if (n > 0) { asks += n; asked = NR }
		if ($0 ~ /->SendOpenedPicture[ \t]*\(/) { sends++; sent = NR }
		if ($0 ~ /(^|[^A-Za-z0-9_:])(open|fopen|stat)[ \t]*\(/) byname++
		o = gsub(/\{/, "{")
		c = gsub(/\}/, "}")
		depth += o - c
		if (o > 0) body = 1
		if (body && depth == 0) { inside = 0; done = 1 }
	}
	END {
		if (!done) { print "check-file-answers.sh: LogoCGI was not found, so the scan has stopped matching" > "/dev/stderr"; exit 1 }
		if (opens != 1) { print "check-file-answers.sh: LogoCGI does not open its file through ystatic::openToSend" > "/dev/stderr"; exit 1 }
		if (sends != 1) { print "check-file-answers.sh: LogoCGI does not send the descriptor it opened (SendOpenedPicture)" > "/dev/stderr"; exit 1 }
		if (byname) { print "check-file-answers.sh: LogoCGI looks at or opens its file by name besides ystatic::openToSend" > "/dev/stderr"; exit 1 }
		if (asks != 1 || asked <= opened || asked >= sent) { print "check-file-answers.sh: LogoCGI does not ask once, between opening its file and sending it, whether it begins as a picture" > "/dev/stderr"; exit 1 }
	}
' || fail=1

# The image's version file: no SendFile names it, both handlers that answer
# with it call sendVersionInfo, and that function opens it once, checked, and
# filters what it read.
awk -v keepstrings=0 -f "$STRIP" "$CONTROL" | awk -f "$IF0" | awk '
	/SendFile[ \t]*\(/ && /getVersionInfoPath|IMAGE_VERSION_FILE|IMAGE_METADATA_FILE/ { byfile++ }
	!inside && /^static[ \t]+void[ \t]+sendVersionInfo[ \t]*\(/ { inside = 1; which = "send" }
	!inside && /^void[ \t]+CControlAPI::VersionCGI[ \t]*\(/ { inside = 1; which = "version" }
	!inside && /^void[ \t]+CControlAPI::InfoCGI[ \t]*\(/ { inside = 1; which = "info" }
	inside {
		if (which == "send") {
			if ($0 ~ /ystatic::openToSend[ \t]*\(/) opens++
			if ($0 ~ /(^|[^A-Za-z0-9_])withoutSecretLines[ \t]*\(/) filters++
			if ($0 ~ /(^|[^A-Za-z0-9_])(open|openat|fopen|stat|lstat|access)[ \t]*\(/ || $0 ~ /fstream/) byname++
		} else if ($0 ~ /(^|[^A-Za-z0-9_])sendVersionInfo[ \t]*\(/)
			calls[which]++
		o = gsub(/\{/, "{")
		c = gsub(/\}/, "}")
		depth += o - c
		if (o > 0) body = 1
		if (body && depth == 0) { inside = 0; body = 0; found[which] = 1 }
	}
	END {
		if (byfile) { print "check-file-answers.sh: the version file is answered with by name (SendFile), with every line it holds" > "/dev/stderr"; exit 1 }
		if (!found["version"] || !found["info"]) { print "check-file-answers.sh: VersionCGI or InfoCGI was not found, so the scan has stopped matching" > "/dev/stderr"; exit 1 }
		if (!found["send"]) { print "check-file-answers.sh: there is no sendVersionInfo for the version file to go out through" > "/dev/stderr"; exit 1 }
		if (calls["version"] != 1 || calls["info"] != 1) { print "check-file-answers.sh: VersionCGI and InfoCGI do not each call sendVersionInfo once" > "/dev/stderr"; exit 1 }
		if (opens != 1) { print "check-file-answers.sh: sendVersionInfo does not open the version file through ystatic::openToSend" > "/dev/stderr"; exit 1 }
		if (filters != 1) { print "check-file-answers.sh: sendVersionInfo does not pass the file through withoutSecretLines" > "/dev/stderr"; exit 1 }
		if (byname) { print "check-file-answers.sh: sendVersionInfo looks at or opens the version file by name besides ystatic::openToSend" > "/dev/stderr"; exit 1 }
	}
' || fail=1

# The same with the literals left in: no SendFile is given one of the two
# names as text either.
awk -v keepstrings=1 -f "$STRIP" "$CONTROL" | awk -f "$IF0" | awk '
	/SendFile[ \t]*\(/ && /image-version|\/\.version/ { literal++ }
	END {
		if (literal) { print "check-file-answers.sh: the version file is answered with by its literal name (SendFile)" > "/dev/stderr"; exit 1 }
	}
' || fail=1

exit $fail
