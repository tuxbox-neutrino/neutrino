/*
 * channels.h - channels, bouquets and zapping, above the zapit client
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions, fixes)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#ifndef __coreapi_channels_h__
#define __coreapi_channels_h__

#include "coreapi/base/editgate.h"
#include "coreapi/base/result.h"
#include "coreapi/base/types.h"

#include <stddef.h>

#include <string>

namespace coreapi
{
namespace channels
{

// tv is the channel stack's own split, radio against everything else, so it
// picks two kinds at once: true is Tv with WebTv, false is Radio with WebRadio.
// Channels the stack marks absent are left out.
Result<ChannelList> list(bool tv);

Result<ChannelInfo> get(ChannelId id);

/* The channel a number names, the way the remote reads one: in the radio list while
   the box plays radio or web radio, in the television list while it plays television
   or a web channel, on the av input in television, which leaving it ends in, and in
   standby, a player or with no mode to read in the list of the mode it hands back to;
   a player handing back to another player, or one whose mode to hand back to cannot be
   read, goes by the list underneath it, the one the remote's number keys use.
   Television where none of that can be read. Two channels
   of one number go to the first in the list's order. NotFound with no-such-channel
   below 1, where channels the box holds no place for carry nought, and for a number
   the list does not hold. */
Result<ChannelInfo> byNumber(int32_t number);

// An idle box is an answer, not a fault, so this is NotFound and never a null
// channel handed to the caller.
Result<ChannelInfo> current();

// current(), but NotFound in standby and while a recording or a file plays, where
// the channel stack still names one.
Result<ChannelInfo> playing();

/* How that channel's streams are laid out, as far as the box holds it.

   Apart from the channel, because a channel is answered by the thousand and this
   is read off the one channel it is asked about: a listing that carried it would
   read the track list of every channel on the box to answer a page of a hundred.

   NotFound for a channel the box does not have. A channel it has and has never
   switched to answers Ok with nothing known: the box reads a channel's stream
   layout when it plays it, and what a scan writes down beforehand carries no
   sound tracks at all. */
Result<ChannelStreams> streams(ChannelId id);

Result<BouquetList> bouquets();

/* One bouquet read whole in one reading, by either of its names. For an answer that
   says what a change it just made reaches: the serial tells that bouquet from one made
   in its place meanwhile. Fails for no bouquet of the name, for more than one, and
   while the box rebuilds its list. */
Result<BouquetSnapshot> bouquetSnapshot(const std::string &name);

// Bouquets are numbered from one.
Result<ChannelList> bouquetChannels(uint32_t bouquet_id);

enum class Mode { Tv, Radio };

// The two calls below are commands, posted and forgotten: an ok says the queue
// took the message and nothing about what the box did with it.

// The channel is looked up before the message goes out, because a posted command
// reports nothing back and a zap to an id nobody has would otherwise be
// unobservable. NotFound then, and nothing is posted. Conflict while a plugin the
// box started has not returned, for a channel zapit does not mark as present,
// the mark the loop builds the lists it zaps through from, while a recording
// holds the tuner the channel needs, while the movie player plays a file unless
// stop_playback is set, while the box starts, and in standby unless wake is set,
// in that order.
//
// A plugin counts as started once the loop runs it, not when start is posted: a
// zap sent right after a start can still pass and wait behind the plugin.
Result<void> zap(ChannelId id, bool wake, bool stop_playback);

// Conflict while a plugin the box started has not returned (as for zap), while
// the movie player plays, while the box starts, and in standby unless wake is set,
// in that order.
Result<void> setMode(Mode m, bool wake);

// Whether the box shows this channel now: awake on a channel or a web channel (not in
// standby, not playing a file) and the channel it is on has this id. Anything that cannot
// be read counts as not shown. A zap to the channel shown is still worth posting: the
// loop tunes it anew where a stream has taken its tuner meanwhile.
bool shows(ChannelId id);

/* The age a web channel's name carries, as the box reads it before it plays one: the
   first of 18+, 16+, 12+, 6+ and 0+, in that order, at the start of the name or after
   a character that is not a digit. -1 for none. */
int nameAge(const std::string &name);

// The standby rule of the two above, for any other command the loop wakes the box for.
Result<void> standbyAllows(bool wake);

// A read, and wider than the enum above: standby and the players are modes as
// well. A NeutrinoModes value, src/include/neutrinoMessages.h, and never
// carrying the rezap flag above mode_mask, so a caller compares it whole.
// NotFound while the box has not settled on a mode, which it passes at startup.
Result<int> mode();

/* A path on the box's own filesystem and never the picture itself: nothing here
   opens the file. NotFound for a channel that has no picture. A channel the list
   does not hold is not refused here, because the box names a picture file after
   the channel's identifier as well as after its name, so one can be there for a
   channel the list has since lost. */
Result<std::string> logo(ChannelId id);

/* files says whether the filesystem is asked at all, and it is the caller's to
   say: asking is a walk of the picture directories once per channel, and a box
   carrying a full satellite list has thousands of them. A channel with no
   picture stays in the list with both of its path members empty. */
Result<LogoList> logos(bool tv, bool files);

/* Each as the identifier the stream carries and the name this program has for it
   where it has one. An empty list is a channel nothing is scrambling, NotFound a
   box with nothing playing, as playing() reads it: two answers, because a caller
   comes back for the second and not for the first. */
Result<CaidList> currentCaids();

/* hard says the services the box is holding are not written out first, so what
   is on the disc wins over what is in memory. A caller that has just changed
   something through this server means the other one, which is why that is what
   an unset flag asks for. */
Result<void> reloadChannels(bool hard);

/* The four files in the box's zapit directory it reads its channels from: the
   services a scan found (services.xml) and those added by hand
   (myservices.xml), the bouquets of the providers (bouquets.xml) and the
   user's own (ubouquets.xml). */
enum ChannelFile
{
	ServicesFile,
	MyServicesFile,
	BouquetsFile,
	UserBouquetsFile
};

// More than the channel files of any box come to; a larger one is refused.
const size_t kMaxChannelFileBytes = 16u * 1024u * 1024u;

/* Puts a channel file the caller uploaded to the temporary directory in place
   of the box's own file of that kind, and has the box read its channel lists
   again the hard way, so the file wins over what the box holds in memory: a
   reading that wrote the services out first would write them over it.

   upload is a plain name in the temporary directory, of letters, digits, dots,
   dashes and underscores, ending in .xml: InvalidArgument BadName for any
   other, NotFound NoSuchName for a name with no regular file behind it.

   The upload is first copied into a directory of this program's own under a
   name it chose, and the upload goes, so what is checked is what is put in
   place. The copy holds no more than kMaxChannelFileBytes, the box's own
   reader takes it, and its root element is zapit, holding only sat, cable and
   terrestrial elements in a services file, each with the name the box looks
   it up by, and only Bouquet elements in a bouquet
   file; InvalidArgument ChannelFileRefused naming why otherwise, which also
   keeps a file sent as the wrong one of the four out.

   It then goes beside the box's file under a hidden name, reaches the disc,
   and is renamed over it, so a reader finds the old file or the new one and
   never part of either; a link in the file's place is replaced, not followed.
   Internal ChannelFileRefused where that fails, the box's file as it was.
   The hard reading follows; ChannelListUnavailable where the box did not say
   it had read the lists, the file in place by then. Internal
   ChannelFileRefused as well for a file in place and read whose rename the
   disc did not confirm.

   No save of the lists the box holds that this layer asks for comes between
   the two: reloadChannels and the bouquet writes above take the same lock,
   the writes up to the wait that says the box is through with them, and the
   file is put in place only once the box has answered such a wait itself;
   Internal ChannelFileRefused, nothing put in place, where it did not. */
Result<void> putChannelFile(ChannelFile which, const std::string &upload);

/* Editing bouquets. Every call below names a bouquet by its name and never by
   its position in the list: a position is what the box renumbers the moment
   anything before it is taken away or moved, while a name stays with the bouquet
   it was given to. Names are unique, and these calls are what keeps them so.

   Every one of them writes the list out, waits for the box to have carried the
   change out, and looks for that change in the list. So an ok is the list
   carrying what was asked for and not a command having been written to a
   socket, and it covers the files the list is saved to as well. A save that
   failed is answered as bouquet-not-saved when the list carries the change,
   and said on the event bus like an ok: the box carries a change out before it
   is asked to save it, so the list it runs has the change and only the files
   may not. The next write that saves puts it in the files too, every save
   writing the whole list.

   The cost is paid per call, five changes being five writes and five reads. */

// Conflict for a name a bouquet already carries.
Result<void> addBouquet(const std::string &name);

/* The key moves with the name, so a caller holding the old one holds nothing
   after this. NotFound for a name nothing carries and Conflict for one something
   else already does. */
Result<void> renameBouquet(const std::string &from, const std::string &to);

// Up is towards the front of the list, which is where the box starts drawing
// it.
enum class Direction { Up, Down };

// One place at a time, and refused at either end of the list rather than
// answered ok having moved nothing.
Result<void> moveBouquet(const std::string &name, Direction d);

/* Where one of the user's own bouquets stands: its id in the whole list, as
   GET /api/v1/bouquets numbers it, its place among the user's own bouquets from 1,
   and how many those are. */
struct OwnPlace
{
	uint32_t id;
	uint32_t place;
	uint32_t of;
};

/* The user's own bouquets are the ones whose order the box keeps: it writes that
   order to their file and puts them before every other bouquet when it reads its
   lists again, while the bouquets it is sent are sorted afresh and the web ones are
   built anew. These move one of the user's own to a place among those alone,
   whatever else the list the box runs holds between them, and look for it there
   afterwards. Both refuse a bouquet the box was sent with place-not-kept, and one the
   box builds itself, such as a web channel list, with bouquet-not-editable.

   To a place: out-of-range for a place the user's own bouquets do not have, and ok
   without writing anything for the place it already holds. By one place:
   already-at-the-end at either end of the user's own bouquets. Ok answers where the
   bouquet stands, as read back under the same hold of the lock. */
Result<OwnPlace> moveOwnBouquet(const std::string &name, uint32_t place);
Result<OwnPlace> moveOwnBouquetBy(const std::string &name, Direction d);

/* Where a bouquet of the user's own stands now; place-not-kept for a bouquet the box was
   sent, bouquet-not-editable for one it builds itself. */
Result<OwnPlace> ownBouquetPlace(const std::string &name);

Result<void> deleteBouquet(const std::string &name);

/* One change of the bouquets, or one reading of the channel lists, made for an interface
   over the network. Let in unless the box edits its bouquets on a screen of its own or
   runs a reload it put off (editgate); a caller not admitted changes nothing and answers
   editedAtBox(). The outermost one of a thread holds the box out until the channel daemon
   has confirmed what was sent for it: when it goes, it waits for that where no wait since
   the last command has (settleCommands). A function declares it before it takes the lock
   below, so the wait comes after the lock is given back. */
class BouquetWrite
{
	public:
		BouquetWrite();
		~BouquetWrite();
		bool admitted() const;
		/* Said where a command goes to the daemon, and where a wait saw the daemon
		   through with every command sent so far. Both go to the outermost write of
		   the calling thread and do nothing without one. */
		static void markSent();
		static void markSettled();

	private:
		editgate::InterfaceWrite gate_;
		bool outermost_;
		bool unsettled_;

		BouquetWrite(const BouquetWrite &);
		BouquetWrite &operator=(const BouquetWrite &);
};

/* Busy with bouquets-edited-at-box: what a change answers that was not admitted. */
Result<void> editedAtBox();

/* The lock every bouquet change of this layer runs under, held for as long as this lives
   where take is true. For a caller that asks about a bouquet and then has it changed,
   so that no other change comes between the answer and the change, which takes the lock
   again on the same thread. With take it is a BouquetWrite as well, asked for before the
   lock; admitted() false means the lock was not taken and the caller asks nothing. */
class BouquetsHeld
{
	public:
		explicit BouquetsHeld(bool take = true);
		~BouquetsHeld();
		bool admitted() const;

	private:
		bool taken_;
		BouquetWrite *write_;

		BouquetsHeld(const BouquetsHeld &);
		BouquetsHeld &operator=(const BouquetsHeld &);
};

/* Conflict with bouquet-locked where the bouquet has the parental lock on. A name nothing
   or more than one bouquet carries passes, the change refusing it; a list that cannot be
   read refuses. */
Result<void> bouquetUnlocked(const std::string &name);

/* Ok where the box does not lock every bouquet by default, both as the program runs and
   as a write still waiting for its loop leaves it. Denied with parental-default-locked
   where either says it does: the box asks for the PIN where a channel's lock differs from
   that default, so there a bouquet's lock flag takes the PIN away. Internal with
   setting-unreadable for a value that is missing, not 0 or 1, or cannot be read. */
Result<void> bouquetsStartUnlocked();

/* True only where the box asks for no parental PIN at all: its prompt is set to never both as
   the program runs and as a write still waiting for its loop leaves it. False for any other
   value and for one that cannot be read. */
bool pinPromptNever();

/* Conflict with channel-would-be-removed, naming them, where deleting the bouquet would
   take channels off the box: those the box knows only from bouquet files that no other
   user bouquet names. A name nothing or more than one bouquet carries passes, the delete
   refusing it; a list that cannot be read refuses. */
Result<void> deleteKeepsChannels(const std::string &name);

/* Conflict with channel-lock-would-be-lost, naming them, where deleting the bouquet would
   leave channels that carry a parental lock of their own in no other bouquet of the user's
   file. The box keeps such a lock in its bouquet files alone and sets it again, on every
   reading of its lists, from the user's file always but from a provider bouquet only for a
   channel it has by then; its bouquet of the remaining channels and the web lists are not
   written at all. So another bouquet of the user's file is what keeps the lock past the
   next restart. A name nothing or more than one bouquet carries passes, the delete refusing
   it, and so does a bouquet that cannot be changed; a list that cannot be read refuses. */
Result<void> deleteKeepsOwnLocks(const std::string &name);

/* The same for replacing one half of the bouquet with ids: every channel of that half the
   list leaves out. */
Result<void> listKeepsOwnLocks(const std::string &name, const ChannelIdList &ids, Mode kind);

Result<void> setBouquetHidden(const std::string &name, bool hidden);
Result<void> setBouquetLock(const std::string &name, bool locked);

/* What one half of the bouquet holds afterwards. The half is named because a
   bouquet keeps its television and its radio members apart, and a call taking
   both would make a caller meaning one hand the other back. Membership and order
   both: the numbers the box draws beside a channel are counted off that order.
   Every channel named is looked up before anything is changed, so a list naming
   one the box does not have is refused with the bouquet as it was.

   The box forgets a channel that leaves the last bouquet holding it. A list that
   leaves such a channel out is refused as channel-would-be-removed, with the
   bouquet as it was, unless remove_from_box says to take it off the box. */
Result<void> setBouquetChannels(const std::string &name, const ChannelIdList &ids, Mode kind,
                                bool remove_from_box = false);

/* Says on the event bus that the bouquets are not what a reader was last handed,
   and waits for the box before saying it. Every call above ends with this, and
   so does every screen that writes the bouquets out through the channel daemon
   past these calls: the bouquet editor when it saves or throws its changes away,
   and the favourites. A reload of the channel lists is said by the message
   bridge, off the box's own message, whoever asked for it. What the legacy
   control API and the command line client change command by command, and save,
   goes unsaid.

   The waiting cannot be left out. The box answers a write of the lists as soon as
   the files are out and numbers the lists again after answering, so a reader
   woken before that reads the change with the numbering and the bouquet of
   everything no other bouquet holds from before it. */
Result<void> announceBouquetsChanged();

/* The saying without the waiting, for a screen that wrote the bouquets out
   itself on the main loop, past the channel daemon: the channel list once its
   edit mode or the bouquet list changed something. There is nothing of the
   box's to wait for, and waiting would put the main loop behind whatever the
   daemon is doing, a zap the list itself asked for among it. */
void publishBouquetsChanged();

namespace internal
{
// Where uploads are and where the box keeps its channel files; a case points
// them at directories of its own.
extern const char *upload_dir;
extern const char *zapit_dir;
// Whether the lock putChannelFile shares with the saves of the lists is held
// right now, for a case that checks what holds it.
bool filesLockTaken();
// Whether the lock every bouquet change runs under is held right now, asked from a
// thread other than the one that changes.
bool bouquetsLockTaken();
} // namespace internal

} // namespace channels
} // namespace coreapi

#endif
