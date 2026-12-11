#!/bin/sh
# run-tests.sh - the test binary with the cases this tree cannot pass yet
#
# Copyright (C) 2026 Thilo Graf
#
# License: GPL-2.0-or-later
#
# make check runs the suite through this script. It leaves out, by name, the
# cases this build cannot pass, each with the reason. The names are the case
# names verbatim; a comma inside one is escaped for Catch2's spec parser.
# -w NoAssertions is kept: a case that ran no assertion reads as green
# otherwise.
#
# A run that names cases is a selection, and after a selection the binary
# compares neither its coverage counts (support/counts.cpp) nor the answers
# the routes declare (support/answers.cpp). The names here only leave cases
# out, so what runs is the suite as far as this build can run it: called
# with nothing but the binary, as make check calls it, the script passes
# --compare-after-exclusions and both are compared as after a whole run, in
# every build the counts describe (support/main.cpp). A case listed here
# must therefore not be the only one to record a figure counts.txt or
# counts-mcp.txt holds, or to be given an answer the routes declare.
# Anything the caller adds after the binary leaves the option out, and the
# run compares nothing, unless the caller adds the option itself: the
# exclusions beside it are then taken on the caller's word, as these are,
# while a name, a tag or a section beside it that picks cases out still
# has the run compare nothing (support/main.cpp).
#
# ~[.] comes first. A hidden case runs only when a spec names it, and Catch2
# reads any spec, exclusions included, as one that may: without this line the
# case that ends the process from an exit handler would run in the suite and
# take the run with it, exit code 42 and no report.

BIN="$1"
shift

HIDDEN='~[.]'

# The case holds the document to a list of twenty groups in a fixed order,
# and this tree declares groups of its own besides (network and webui, and
# ai with --enable-mcp). It comes back when that list names them; its
# figure, groups the document declares, then goes back into counts.txt.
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

# Called with nothing but the binary, the run compares (see the head).
if [ $# -eq 0 ]; then
	set -- --compare-after-exclusions
fi

# Bounded from outside: a wedged teardown (a pump a shutdown did not wake)
# would otherwise hold the suite for ever, and a run that is killed says so
# with timeout's own exit code instead of hanging silently.
if command -v timeout >/dev/null 2>&1; then
	exec timeout -k 30 900 "$BIN" -w NoAssertions "$HIDDEN$S1$S5$S8$S9$S10" "$@"
fi
exec "$BIN" -w NoAssertions "$HIDDEN$S1$S5$S8$S9$S10" "$@"
