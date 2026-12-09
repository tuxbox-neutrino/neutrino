#!/bin/sh
# check-api-version.sh - the sources name no version of the box's API but
# /api/v1
#
# The box answers one versioned interface, /api/v1. The commands of the old
# interface live under /control/; the JSON door to them under /api/v4/ is
# gone. A page, a client example or a text that names /api/v4/ again, or any
# other version, sends its reader to an address that answers 404, and its
# number makes it look newer than the interface the box has. A change taken
# over from elsewhere without a look is the likely way back in.
#
# So no text file under src, data, doc or lib names a path /api/vN with a
# number N other than 1, whatever follows it (/api/v20 and /api/v4.svg count
# as well), nor the names the v4 door had in the source: its page apiv4,
# ExecuteV4 and yCgiCallListV4. Comments count: a stale one misleads as
# well. A path relative to a page counts too: ./api/vN, ../api/vN and
# api/vN reach the box as /api/vN does. A path under another host, such as
# https://api.example.org/api/v2/, https://example.org./api/v2/ or
# https://[2001:db8::1]/api/v2/, belongs to another service and passes:
# there the path follows a host name, a port or the bracket that closes an
# address. A path counts as it is written; an encoded one such as
# /%61pi/v4/ is not looked for. Doxygen's output, which a local run leaves
# under doc/, is not read, and neither is test/.
#
# Files named after the top directory are read as well, for the self test.
#
# usage: check-api-version.sh <top_srcdir> [file ...]
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-api-version.sh <top source directory> [file ...]" >&2
	exit 2
}
shift

# a path /api/v<N>, N not 1: at the start of a line, after a character that
# ends no host name, no port and no bracketed address, or after one or two
# dots that follow such a character or a slash (./api/vN, ../api/vN; a dot
# right after a host name ends that name)
ABS='(^|[^]A-Za-z0-9_./-]|(^|[^]A-Za-z0-9_.-])\.\.?)/api/v([02-9]|1[0-9])'
# the same path relative to the page without the dots, after a character
# that belongs to no name and no path
REL='(^|[^]A-Za-z0-9_./-])api/v([02-9]|1[0-9])'
NAMES='apiv([02-9]|1[0-9])|ExecuteV4|yCgiCallListV4'

# a tree unpacked from a tarball need not carry all four
dirs=
for d in src data doc lib; do
	[ -d "$SRC/$d" ] && dirs="$dirs $d"
done
[ -n "$dirs" ] || { echo "check-api-version.sh: no src, data, doc or lib under $SRC" >&2; exit 2; }
for f in "$@"; do
	[ -r "$f" ] || { echo "check-api-version.sh: cannot read $f" >&2; exit 2; }
done

# grep ends with 0 on a hit, 1 without one and 2 on a file it cannot read
hits=`cd "$SRC" && grep -r -I -H -n -i -E --exclude-dir=doxygen -e "$ABS" -e "$REL" -e "$NAMES" $dirs`
[ $? -gt 1 ] && { echo "check-api-version.sh: grep failed under $SRC" >&2; exit 2; }
if [ $# -gt 0 ]; then
	more=`grep -H -n -i -E -e "$ABS" -e "$REL" -e "$NAMES" "$@"`
	[ $? -gt 1 ] && { echo "check-api-version.sh: grep failed on $*" >&2; exit 2; }
	[ -n "$more" ] && hits="$hits${hits:+
}$more"
fi
if [ -n "$hits" ]; then
	echo "check-api-version.sh: these name an API version the box does not answer; its interface is /api/v1:" >&2
	echo "$hits" | cut -c1-200 >&2
	exit 1
fi
exit 0
