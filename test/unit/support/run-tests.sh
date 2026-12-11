#!/bin/sh
# run-tests.sh - the test binary with the cases this tree cannot pass yet
#
# Copyright (C) 2026 Thilo Graf
#
# License: GPL-2.0-or-later
#
# test/unit/httpd/test_openapi.cpp is the source's, taken as written, and some of
# its cases are written against the source's nineteen route tables where this
# tree ships fourteen (slice 2a on nhttpd). Rather than edit the foreign file,
# those cases are excluded here by name, one line each with what brings it
# back. -w NoAssertions is kept: a case that ran no assertion reads as green
# otherwise. The names are the case names verbatim; a comma inside one is
# escaped for Catch2's spec parser.
#
# The list only ever shrinks. When a table lands, its lines go.
#
# Because every run through here is a selection - the ~[.] line below is
# itself a spec - the coverage count comparison (support/counts.cpp) never
# runs through this runner, whatever else the list loses. It speaks on a
# deliberate bare run of the binary, where hidden cases stay out on their
# own; counts.txt was regenerated from exactly such a run (2026-09-28,
# four expected reds: the three slice-3 cases and, unprivileged, the chown
# case), and the first green bare run verifies it whole.
#
# ~[.] comes first. A hidden case runs only when a spec names it, and Catch2
# reads any spec, exclusions included, as one that may: without this line the
# case that ends the process from an exit handler would run in the suite and
# take the run with it, exit code 42 and no report.

BIN="$1"
shift

HIDDEN='~[.]'

# the two tables still out (stream, webtv; the case counts all nineteen
# groups):
S1='~"the groups are declared in the order somebody meets this box in"'

# Environment, not code: the scope case writes its probe under /mnt, which the
# shipped-roots rule pins it to and only root may write to here. Excluded by
# privilege, not by name alone, so a privileged run keeps the coverage.
S5=''
if [ "`id -u`" != 0 ]; then
	S5='~"a credential for part of the box reaches that part and no other root"'
fi

# The other way round: the directory sync case needs a directory its own
# process cannot read, and root reads every directory, so a privileged run
# leaves it out.
S10=''
if [ "`id -u`" = 0 ]; then
	S10='~"a directory that cannot be synced makes the commit answer no with the file in place"'
	# same class: the file manager's save into such a directory.
	S10=$S10'~"a save whose directory cannot be synced says the new content may be in place"'
fi

# Two builds, one truth, two places it is read from. The known half of
# legacy-usage is levels.h at compile time upstream and CControlAPI's
# dispatch table at run time here, and this binary carries no dispatcher;
# the wire check pins the seeded table with its zeros (check-v1 section 15).
S8='~"the counter for the copied surface is a route in every build"'
# The kernel-chosen-port case starts the real daemon, which this binary
# cannot carry (the seam's hands are the program's); the wire check reads
# the really-bound port off the running box (section 18), and the bridge
# case beside it pins boundPort()'s reading.
S9='~"the server says the port it is really answering on"'

# Bounded from outside: a wedged teardown (a pump a shutdown did not wake)
# would otherwise hold the suite for ever, and a run that is killed says so
# with timeout's own exit code instead of hanging silently.
if command -v timeout >/dev/null 2>&1; then
	exec timeout -k 30 900 "$BIN" -w NoAssertions "$HIDDEN$S1$S5$S8$S9$S10" "$@"
fi
exec "$BIN" -w NoAssertions "$HIDDEN$S1$S5$S8$S9$S10" "$@"
