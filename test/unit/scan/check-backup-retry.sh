#!/bin/sh
# check-backup-retry.sh - a backup during which a file changed is packed again
#
# Copyright (C) 2027 Thilo Graf
#
# License: GPL-2.0-or-later
#
# GNU tar ends with 1 when a file changed while it was read. The archive can
# hold that file cut short, so backup.sh may not pass it off as a backup; and
# a save of the settings at that moment is no reason to give up. The script is
# run here with a tar that ends the way each case says.
#
# usage: check-backup-retry.sh <top_srcdir>

SRC=$1
SCRIPT=$SRC/data/scripts/backup.sh.in
[ -f "$SCRIPT" ] || { echo "check-backup-retry.sh: $SCRIPT missing" >&2; exit 1; }

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin" "$tmp/config" "$tmp/out"
echo setting > "$tmp/config/neutrino.conf"
sed "s|@CONFIGDIR@|$tmp/config|g" "$SCRIPT" > "$tmp/backup.sh"

# ends with the next number of $tmp/ends, and with 99 when it is called once
# more than the case allows or without the list of what to pack
cat > "$tmp/bin/tar" <<END
#!/bin/sh
echo call >> "$tmp/calls"
while [ \$# -gt 0 ]; do
	[ "\$1" = -T ] && list=\$2
	shift
done
[ -s "\$list" ] || exit 99
read -r now rest < "$tmp/ends"
echo "\$rest" > "$tmp/ends"
exit \${now:-99}
END
printf '#!/bin/sh\nexit 0\n' > "$tmp/bin/sleep"
chmod +x "$tmp/bin/tar" "$tmp/bin/sleep"

fail=0
# name, what tar ends with call by call, what the script has to end with, calls
run()
{
	: > "$tmp/calls"
	echo "$2" > "$tmp/ends"
	PATH="$tmp/bin:$PATH" sh "$tmp/backup.sh" "$tmp/out" test > /dev/null 2>&1
	rc=$?
	calls=`grep -c call "$tmp/calls"`
	[ "$rc" = "$3" ] && [ "$calls" = "$4" ] && return
	echo "check-backup-retry.sh: $1: ends with $rc after $calls calls of tar, expected $3 after $4" >&2
	fail=1
}
run "nothing changed" "0" 0 1
run "a file changed once" "1 0" 0 2
run "a file changed every time" "1 1 1 0" 1 3
run "tar failed" "2 0" 2 1
run "tar failed the second time" "1 2 0" 2 2

[ $fail -eq 0 ] && echo "check-backup-retry.sh: a backup is packed again when a file changed, and a failure stays one"
exit $fail
