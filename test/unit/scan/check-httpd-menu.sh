#!/bin/sh
# What was saved in the web server menu of the box, src/gui/nhttpd_setup.cpp,
# is in effect afterwards, or nothing of it is saved:
#  1. CNhttpdSetup::saveConfig asks httpd::canListenAt(port, host) where one of
#     the two changed, which showSetup tells it, and returns on a no before it
#     writes anything. A server that finds its new port taken goes back to the
#     old one, and nothing on the screen would say so;
#  2. it changes the login first and returns where that is refused, and writes
#     nhttpd.conf behind it, so that a password the box does not take leaves the
#     port where it is. An nhttpd.conf that is gone or cannot be written
#     (access) is found out ahead of the login, so that it leaves the login as
#     it is, and none is made anew (there);
#  3. the screen names the rules for a user name and a password
#     (LOCALE_NETWORKMENU_HTTPD_LOGIN_REFUSED) where one of the two breaks them
#     (httpd::usernameAcceptable, httpd::passwordAcceptable), and says of
#     everything else that the settings could not be saved;
#  4. it restarts the server (httpd::scheduleReloadAndRestart with the access
#     file) behind both, so that the start reads both, and only where
#     nhttpd.conf changed: the login is in effect without. The port is bound at
#     a start only, and this menu does not have the running server read the file
#     again beside its threads, so nothing here names yhttpd_reload_config;
#  5. showSetup overwrites the password typed as its last step, on every way out,
#     and resetPassword the one typed before the reset;
#  6. webAddress, which stands in the message with the first password, names
#     the port that is bound (httpd::boundPort) where there is one.
# nhttpd keeps its log across that restart:
#  7. Cyhttpd::ReadConfig (src/nhttpd/yhttpd.cpp) assigns the log level it read
#     once and under no condition, and switches the log on or off by it, so that
#     a lower one and "off" take effect as well.
# A box without an nhttpd.conf, as a factory reset leaves it, runs the server the
# way it came, and the menu shows what it runs on:
#  8. where nhttpd.conf names no webserver.threading, ReadConfig, the REST API
#     (httpd::ServerOptions, src/httpd/webconfig.cpp) and the menu all take the
#     one of the file a box is shipped with (src/nhttpd/nhttpd.conf.in).
#     ReadConfig starts the server with what it read, and sets the line itself
#     only out of the THREADS of a file from before version 1.
# The menu cannot be linked into the test binary, so it is checked as text,
# without comments, blanks and line breaks, and but for 8. without literals.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-httpd-menu.sh <top source directory>" >&2
	exit 2
}
HERE=`dirname "$0"`
M=src/gui/nhttpd_setup.cpp
Y=src/nhttpd/yhttpd.cpp
O=src/httpd/webconfig.cpp
C=src/nhttpd/nhttpd.conf.in
for f in $M $Y $O $C; do
	[ -r "$SRC/$f" ] || { echo "check-httpd-menu.sh: cannot read $SRC/$f" >&2; exit 1; }
done
for a in strip-comments.awk blank-if0.awk; do
	[ -r "$HERE/$a" ] || { echo "check-httpd-menu.sh: cannot read $HERE/$a" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
fail=0
finding() {
	echo "$1" >&2
	fail=1
}
prepare() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$SRC/$1" | awk -f "$HERE/blank-if0.awk" > "$tmp/$2"
}
# the definition that starts with $2 at the start of a line, on one line
body() {
	awk -v start="$2" 'index($0, start) == 1 { f = 1 } f { print } f && /^}/ { exit }' "$tmp/$1" |
		tr -d ' \t\r\n' > "$tmp/$3"
	[ -s "$tmp/$3" ] || { echo "check-httpd-menu.sh: no definition of $2)" >&2; exit 1; }
}
# a source on one line, with its literals
literal() {
	awk -v keepstrings=1 -f "$HERE/strip-comments.awk" "$SRC/$1" | awk -f "$HERE/blank-if0.awk" | tr -d ' \t\r\n'
}
# what a file reads webserver.threading as where nhttpd.conf names none: the
# second argument of each such call, one a line
fallbacks() {
	literal $1 | grep -oE 'get[A-Za-z0-9]*\("webserver\.threading",[^();]*\)' | sed 's/^[^,]*,//; s/)$//' | tr -d '"'
}
# where the fixed string $2 stands first in a body, 0 where it does not
at() {
	awk -v s="$2" '{ print index($0, s) }' "$tmp/$1"
}
prepare $M menu
prepare $Y server

body menu 'bool CNhttpdSetup::saveConfig(' save
body menu 'int CNhttpdSetup::showSetup(' show
ask=`at save '!httpd::canListenAt(port,host)'`
try=`at save 'if(access(HTTPD_CONFIGFILE,W_OK)!=0){'`
login=`at save 'login_bridge::change('`
write=`at save 'httpd::saveServerFile('`
start=`at save 'httpd::scheduleReloadAndRestart(HTTPD_ACCESS_FILE);'`
[ "$write" -gt 0 ] && [ "$login" -gt 0 ] ||
	finding "$M: saveConfig does not save nhttpd.conf and the login"
# 1.
[ "$ask" -gt 0 ] && [ "$ask" -lt "$write" ] && [ "$ask" -lt "$login" ] &&
	grep -q -E 'if\(moved&&!httpd::canListenAt\(port,host\)\)\{[^{}]*returnfalse;\}' "$tmp/save" ||
	finding "$M: saveConfig does not ask whether the server can listen there before it writes anything"
grep -q -F 'saveConfig(orig_port!=port||orig_host!=host);' "$tmp/show" ||
	finding "$M: showSetup does not tell saveConfig whether the port or the address changed"
# 2.
grep -q -E '!login_bridge::change\([^{}]*\{[^{}]*returnfalse;\}.*httpd::saveServerFile\(' "$tmp/save" ||
	finding "$M: saveConfig writes nhttpd.conf ahead of the login, or in spite of one that was refused"
[ "$try" -gt 0 ] && [ "$try" -lt "$login" ] &&
	grep -q -E 'if\(access\(HTTPD_CONFIGFILE,W_OK\)!=0\)\{[^{}]*returnfalse;\}' "$tmp/save" ||
	finding "$M: saveConfig changes the login where nhttpd.conf cannot be written"
grep -q -F 'boolthere=config.loadConfig(HTTPD_CONFIGFILE);' "$tmp/save" &&
	grep -q -F 'changed=config.getModifiedFlag();saved=there&&(!changed||httpd::saveServerFile(' "$tmp/save" &&
	grep -q -E 'if\(!saved\)\{[^{}]*returnfalse;\}' "$tmp/save" ||
	finding "$M: saveConfig does not write what changed into an nhttpd.conf that is there, or goes on where it could not"
# 3.
grep -q -F 'boolfits=(username.empty()||httpd::usernameAcceptable(username,&why))&&(password.empty()||httpd::passwordAcceptable(password,&why));if(!fits||!login_bridge::change(' "$tmp/save" &&
	grep -q -F '(fits?LOCALE_NETWORKMENU_HTTPD_SAVE_FAILED:LOCALE_NETWORKMENU_HTTPD_LOGIN_REFUSED)' "$tmp/save" ||
	finding "$M: saveConfig does not name the rules for name and password where they are the reason, and only there"
# 4.
[ "$start" -gt "$write" ] && [ "$start" -gt "$login" ] &&
	grep -q -F 'if(changed)httpd::scheduleReloadAndRestart(' "$tmp/save" ||
	finding "$M: saveConfig does not restart the server once both are saved and where nhttpd.conf changed"
grep -q -F 'yhttpd_reload_config' "$tmp/menu" &&
	finding "$M: reads nhttpd.conf again in the running server (yhttpd_reload_config)"
# 5. behind the blocks of the question, and nothing leaves the function ahead of it
grep -q -E '\}password\.assign\(password\.size\(\),0\);password\.clear\(\);return[a-z]*;\}$' "$tmp/show" &&
	awk '{ exit gsub(/[;{})]return/, "") != 1 }' "$tmp/show" ||
	finding "$M: showSetup leaves the password typed in memory"
body menu 'void CNhttpdSetup::resetPassword(' reset
grep -q -F ';password.assign(password.size(),0);password.clear();' "$tmp/reset" ||
	finding "$M: resetPassword leaves a password typed before it in memory"
# 6.
body menu 'static std::string webAddress(' address
grep -q -F 'bound=httpd::boundPort();' "$tmp/address" && grep -q -F 'port=bound>0?bound:' "$tmp/address" ||
	finding "$M: webAddress does not name the port the server is bound to"
# 7. in the block of the function itself, and as statements of their own
body server 'void Cyhttpd::ReadConfig(' read
awk '{
		while ((i = index(substr($0, o + 1), "LogLevel=")) > 0) {
			o += i
			if (substr($0, o + 9, 1) != "=") { n++; p = o }
		}
		for (i = 1; i < p; i++) {
			c = substr($0, i, 1)
			if (c == "{") d++
			else if (c == "}") d--
		}
		head = substr($0, 1, p - 1)
	}
	END { exit !(n == 1 && d == 1 && head ~ /[;{}]CLogging::getInstance\(\)->$/ &&
		substr($0, p + 9) ~ /^Config->getInt32\([^;]*\);CLogging::getInstance\(\)->setDebug\(CLogging::getInstance\(\)->LogLevel>0\);/) }' "$tmp/read" ||
	finding "$Y: ReadConfig does not take the log level it read once and under no condition"
# 8.
threads=`sed -n 's/^webserver\.threading=//p' "$SRC/$C"`
case "$threads" in
true | false) ;;
*) finding "$C: does not say once, with true or false, whether a connection gets a thread of its own" ;;
esac
for f in $Y $M; do
	[ "`fallbacks $f | sort -u`" = "$threads" ] ||
		finding "$f: does not take webserver.threading=$threads, as shipped, where nhttpd.conf names none"
done
sets=`literal $Y | grep -oE 'set[A-Za-z0-9]*\("webserver\.threading",[^;]*;' || true`
[ "$sets" = 'setBool("webserver.threading",OrgConfig.getBool("THREADS",true));' ] ||
	finding "$Y: does not set webserver.threading once, and only out of the THREADS of a file from before version 1"
starts=`grep -oE 'webserver->init\([^;]*;' "$tmp/read" || true`
[ "$starts" = 'webserver->init(web_port,use_threading,web_host);' ] &&
	literal $Y | grep -q -F 'constbooluse_threading=Config->getBool("webserver.threading",' ||
	finding "$Y: ReadConfig does not start the server with the webserver.threading it read"
prepare $O options
body options 'ServerOptions::ServerOptions(' defaults
grep -q -E "[:,]threading\($threads\)" "$tmp/defaults" ||
	finding "$O: ServerOptions does not start with webserver.threading=$threads, as shipped"

[ $fail -eq 0 ] || { echo "check-httpd-menu.sh: FAILED" >&2; exit 1; }
echo "check-httpd-menu.sh: what the web server menu saves is checked first and in effect afterwards"
