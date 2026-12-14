#!/bin/sh
# check-locale-work.sh - create-locale-work carries every value as the locale
# file has it
#
# Copyright (C) 2026 Tuxbox-Project (tests)
#
# License: GPL-2.0-or-later
#
# data/locale/helpers/create-locale-work merges a locale file with the master
# file deutsch.locale next to it into <file>-work. Neutrino reads a locale
# line as its key up to the first space and the rest of the line as the value
# (CLocaleManager::loadLocale in src/system/localize.cpp), so a value can
# start with a space, as date.Apr does in the locale files, can be "0" and can
# be empty after the space. The work file has to carry such values unchanged.
#
# The helper runs on two small files in a folder of this check's own: a value
# with a leading space, one that is "0", an empty one, one with two spaces
# inside, and a key the locale file lacks, which keeps the work file (the
# helper removes it when no key is missing). Only the separator is checked:
# lines the helper reads otherwise than Neutrino, an indented one, a key with
# no space after it or a line that ends in CR, are not part of it.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-locale-work.sh <top source directory>" >&2
	exit 2
}
HELPER="$SRC/data/locale/helpers/create-locale-work"
[ -r "$HELPER" ] || {
	echo "check-locale-work.sh: $HELPER not found" >&2
	exit 1
}

if ! command -v perl >/dev/null 2>&1; then
	echo "check-locale-work.sh: no perl here, create-locale-work not checked"
	exit 0
fi

DIR=`mktemp -d "${TMPDIR:-/tmp}/check-locale-work.XXXXXX"`
trap 'rm -rf "$DIR"' EXIT

printf '%s\n' \
	'date.Apr  Apr' \
	'menu.count 0' \
	'menu.empty ' \
	'menu.title Zwei  Leerzeichen' \
	'menu.missing Fehlt' > "$DIR/deutsch.locale"
printf '%s\n' \
	'date.Apr  Apr' \
	'menu.count 0' \
	'menu.empty ' \
	'menu.title Two  spaces' > "$DIR/xx.locale"
printf '%s\n' \
	'date.Apr  Apr' \
	'menu.count 0' \
	'menu.empty ' \
	'menu.missing (((T))) Fehlt' \
	'menu.title Two  spaces' > "$DIR/expected"

perl "$HELPER" "$DIR/xx.locale" > "$DIR/out" 2>&1 || {
	cat "$DIR/out" >&2
	echo "check-locale-work.sh: create-locale-work failed" >&2
	exit 1
}

if ! cmp -s "$DIR/expected" "$DIR/xx.locale-work"; then
	echo "check-locale-work.sh: create-locale-work changed values (expected, then written):" >&2
	diff "$DIR/expected" "$DIR/xx.locale-work" >&2 || true
	exit 1
fi
echo "check-locale-work.sh: create-locale-work keeps leading spaces and a value of 0"
