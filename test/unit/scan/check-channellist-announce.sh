#!/bin/sh
# A page over the network holds the bouquet list and learns that it changed
# from bouquets-changed on the event stream. The core API's own writes say it,
# and so must every screen that changes the bouquets past those writes:
#
# - the channel list, whose edit mode and bouquet list change the bouquets in
#   place and write them out through the bouquet manager, past the channel
#   daemon, in saveMarkedListEdits, where the outermost list closes and at the
#   top of the main loop; it says it after the last write and the rebuild, and
#   without waiting, nothing of the daemon's being involved;
# - the bouquet editor, which saves through the daemon or throws its changes
#   away by having the daemon read the files back; it says it after either,
#   at once where the daemon confirms, and otherwise the hold it keeps until
#   the daemon has confirmed says it then (SETTLED_PUBLISH);
# - the favourites, which add a channel and save through the daemon, the same;
# - the thread that keeps such a hold says what it holds back before it gives
#   the hold back, and posts the rebuild only under the lock that the input it
#   posts to is deleted under.
#
# Checked as text: none of these screens can be linked into the test binary.
set -e
LC_ALL=C
export LC_ALL

SRC="$1"
[ -n "$SRC" ] && [ -d "$SRC" ] || {
	echo "usage: check-channellist-announce.sh <top source directory>" >&2
	exit 2
}

HERE=`dirname "$0"`
APP="$SRC/src/neutrino.cpp"
EDITOR="$SRC/src/gui/bedit/bouqueteditor_bouquets.cpp"
FAV="$SRC/src/gui/favorites.cpp"
for f in "$APP" "$EDITOR" "$FAV" "$HERE/strip-comments.awk" "$HERE/blank-if0.awk"; do
	[ -r "$f" ] || { echo "check-channellist-announce.sh: cannot read $f" >&2; exit 1; }
done

tmp=`mktemp -d`
trap 'rm -rf "$tmp"' EXIT
prepare() {
	awk -v keepstrings=0 -f "$HERE/strip-comments.awk" "$1" | awk -f "$HERE/blank-if0.awk"
}
prepare "$APP" > "$tmp/app"
prepare "$EDITOR" > "$tmp/editor"
prepare "$FAV" > "$tmp/fav"

# The block that opens on the first line naming $2 in $1, braces counted,
# without white space.
block() {
	awk -v want="$2" '
		found == 0 && index($0, want) > 0 { found = 1 }
		found == 1 {
			print
			n = length($0)
			for (i = 1; i <= n; i++) {
				c = substr($0, i, 1)
				if (c == "{") { depth++; seen = 1 }
				else if (c == "}") { depth--; if (seen && depth == 0) exit }
			}
		}
	' "$1" | tr -d '[:space:]'
}

bad=0

# The channel list's save, in saveMarkedListEdits, and showChannelList calling it.
save=`block "$tmp/app" 'bool CNeutrinoApp::saveMarkedListEdits('`
case "$save" in
	"")
		echo "check-channellist-announce.sh: no saveMarkedListEdits" >&2
		bad=1
		;;
	*"g_bouquetManager->saveBouquets()"*"channelsInit("*"}coreapi::channels::publishBouquetsChanged();"*) ;;
	*)
		echo "check-channellist-announce.sh: saveMarkedListEdits writes the bouquets out and" >&2
		echo "  does not say so on the event bus after the last write and the rebuild" >&2
		bad=1
		;;
esac
case "`block "$tmp/app" 'int CNeutrinoApp::showChannelList('`" in
	*"saveMarkedListEdits()"*) ;;
	*)
		echo "check-channellist-announce.sh: showChannelList does not save what its lists marked" >&2
		bad=1
		;;
esac

# The bouquet editor, after a save and after throwing its changes away: said at
# once where the daemon confirms, else kept for the hold to say; the hold kept
# past exec with it.
for spec in 'void CBEBouquetWidget::saveChanges(|g_Zapit->saveBouquets()|coreapi::channels::announceBouquetsChanged().ok())unsettled|=CNeutrinoApp::SETTLED_PUBLISH;' \
		'void CBEBouquetWidget::discardChanges(|g_Zapit->restoreBouquets();|if(coreapi::channels::announceBouquetsChanged().ok())g_RCInput->postMsg(NeutrinoMessages::EVT_BOUQUETSCHANGED,0);elseunsettled|=CNeutrinoApp::SETTLED_PUBLISH|CNeutrinoApp::SETTLED_REBUILD;'; do
	want=`echo "$spec" | cut -d'|' -f1`
	after=`echo "$spec" | cut -d'|' -f2`
	said=`echo "$spec" | cut -d'|' -f3-`
	b=`block "$tmp/editor" "$want"`
	case "$b" in
		*"$after"*"$said"*) ;;
		*)
			echo "check-channellist-announce.sh: $want changes the bouquets through the" >&2
			echo "  channel daemon and does not say so afterwards, at once or once it has confirmed" >&2
			bad=1
			;;
	esac
done
case "`block "$tmp/editor" 'int CBEBouquetWidget::exec('`" in
	*"if(unsettled)CNeutrinoApp::getInstance()->keepUntilSettled(edit,unsettled);"*) ;;
	*)
		echo "check-channellist-announce.sh: CBEBouquetWidget::exec does not keep an unconfirmed hold" >&2
		echo "  with what it has to say" >&2
		bad=1
		;;
esac

# The thread that keeps a hold until the daemon confirms: what it holds back is
# said once the daemon has confirmed and the program is not closing, before the
# hold is given back.
case "`block "$tmp/app" 'void *settleInBackground('`" in
	*"settleCommands()==coreapi::Status::Ok&&!coreapi::editgate::isClosing()"*"SETTLED_PUBLISH)coreapi::channels::publishBouquetsChanged();"*"SETTLED_REBUILD)postRebuild();"*"deletejob->edit;"*"coreapi::editgate::endSettling();"*) ;;
	*)
		echo "check-channellist-announce.sh: the thread that keeps a bouquet hold does not say what" >&2
		echo "  it holds back, once the daemon has confirmed, before it gives the hold back" >&2
		bad=1
		;;
esac
case "`block "$tmp/app" 'void postRebuild('`" in
	*"hold(inputPostLock());if(coreapi::editgate::isClosing()||!g_RCInput)return;if(g_RCInput->postMsg(NeutrinoMessages::EVT_BOUQUETSCHANGED,0))return;"*) ;;
	*)
		echo "check-channellist-announce.sh: postRebuild does not post under the input's lock" >&2
		bad=1
		;;
esac
# Every delete of the input under that lock, the line before it taking it.
unguarded=`awk '
	/^[[:blank:]]*$/ { next }
	index($0, "delete g_RCInput;") > 0 && index(prev, "hold(inputPostLock());") == 0 { print NR }
	{ prev = $0 }
' "$tmp/app"`
if [ -n "$unguarded" ]; then
	echo "check-channellist-announce.sh: g_RCInput is deleted without the lock postRebuild posts under" >&2
	bad=1
fi

# The favourites, after the save.
b=`block "$tmp/fav" 'int CFavorites::addChannelToFavorites('`
case "$b" in
	*"g_Zapit->saveBouquets()"*"if(!coreapi::channels::announceBouquetsChanged().ok())CNeutrinoApp::getInstance()->keepUntilSettled(edit,CNeutrinoApp::SETTLED_PUBLISH);"*) ;;
	*)
		echo "check-channellist-announce.sh: CFavorites::addChannelToFavorites saves the" >&2
		echo "  bouquets and does not say so afterwards, at once or once the daemon has confirmed" >&2
		bad=1
		;;
esac

exit $bad
