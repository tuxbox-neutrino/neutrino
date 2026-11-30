/*
 * test_bouquetedit.cpp - tests for editing one bouquet
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (fixes)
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

#include "support/catch.hpp"
#include "support/fakes.h"
#include "coreapi/channels.h"
#include "coreapi/base/errors.h"
#include "coreapi/base/eventbus.h"

#include <cstddef>
#include <string>
#include <vector>

using namespace coreapi;

namespace
{
// Ids as the box hands them out. The satellite position and the transport id
// live above bit 31, so a 32 bit lookup would name a different channel.
const ChannelId ERSTE  = 0xb9b0040200016dcbULL;
const ChannelId ZDF    = 0xbdf8040300017a01ULL;
const ChannelId DLF    = 0xb9b004020001780fULL;
// Shares its low half with ERSTE and differs only above bit 31.
const ChannelId ABSENT = 0x1e24040200016dcbULL;

ChannelInfo mk(ChannelId id, const char *name, ServiceKind kind)
{
	ChannelInfo c;
	c.id = id;
	c.name = name;
	c.kind = kind;
	return c;
}

BouquetInfo bq(uint32_t id, const char *name)
{
	BouquetInfo b;
	b.id = id;
	b.name = name;
	b.user_bouquet = true;
	return b;
}

/* Three bouquets and three channels, with the middle bouquet holding one of
   each kind, so that a call naming one half can be seen to leave the other
   alone. Put back from a destructor for the reason every fixture here has one:
   a check that fails unwinds past a last line, and the case after it would be
   reading a source that is gone. */
struct Edit
{
	FakeChannelSource      fake;
	InstalledChannelSource installed;

	Edit() : installed(&fake)
	{
		fake.channels.push_back(mk(ERSTE, "Das Erste HD", ServiceKind::Tv));
		fake.channels.push_back(mk(ZDF, "ZDF HD", ServiceKind::Tv));
		fake.channels.push_back(mk(DLF, "Deutschlandfunk", ServiceKind::Radio));

		fake.bouquets.push_back(bq(1, "Erstes Bouquet"));
		fake.bouquets.push_back(bq(2, "Favoriten"));
		fake.bouquets.push_back(bq(3, "Drittes Bouquet"));

		fake.bouquet_members[2].push_back(fake.channels[0]);
		fake.bouquet_members[2].push_back(fake.channels[2]);
	}

	private:
		Edit(const Edit &);
		Edit &operator=(const Edit &);
};

// Whether the list holds that channel, so a case says which channel it means
// rather than which position it happens to sit at.
bool holds(const ChannelList &all, ChannelId id)
{
	for (size_t i = 0; i < all.size(); i++)
		if (all[i].id == id)
			return true;
	return false;
}

ChannelIdList one(ChannelId id)
{
	ChannelIdList out;
	out.push_back(id);
	return out;
}

// The television members of a half, in the order the list carries them, so
// that a case about order compares one sequence against another rather than
// reading positions out of a list that also holds the radio members.
ChannelIdList televisionOf(const ChannelList &all)
{
	ChannelIdList out;
	for (size_t i = 0; i < all.size(); i++)
		if (all[i].kind == ServiceKind::Tv)
			out.push_back(all[i].id);
	return out;
}

// The one answer a call that changed nothing may not give, written once so
// that a case saying it about all seven says the same thing about each of them
// rather than about whichever one it got round to.
void notDone(const char *which, const Result<void> &r)
{
	INFO(which);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Internal);
	REQUIRE(r.error().code == ErrorCode::BouquetNotChanged);
}
}

TEST_CASE("adding a bouquet that exists is a conflict", "[bouquetedit]")
{
	Edit e;

	REQUIRE(channels::addBouquet("Viertes Bouquet").ok());
	const Result<void> again = channels::addBouquet("Viertes Bouquet");
	REQUIRE_FALSE(again.ok());
	REQUIRE(again.error().status == Status::Conflict);
	REQUIRE(again.error().code == ErrorCode::NameTaken);

	// The refusal is worth nothing if it is written after the fact: a second
	// bouquet under a name that is taken is what the name being a key means.
	REQUIRE(e.fake.bouquets.size() == 4);
}

TEST_CASE("every editing call writes and reloads", "[bouquetedit]")
{
	/* The fake counts them, because a caller must not be able to forget. This
	   is the one place that sees a call which changed the list and stopped
	   there, and that is the failure the interface this replaces left to every
	   client of it: the change is in memory, the file still says what it said,
	   and the next start throws the work away with nothing to say so. */
	Edit e;
	FakeChannelSource &f = e.fake;
	const unsigned before = f.saves;

	REQUIRE(channels::addBouquet("Neu").ok());
	REQUIRE(channels::renameBouquet("Neu", "Neuer").ok());
	REQUIRE(channels::moveBouquet("Neuer", channels::Direction::Up).ok());
	REQUIRE(channels::setBouquetHidden("Neuer", true).ok());
	REQUIRE(channels::setBouquetLock("Neuer", true).ok());
	REQUIRE(channels::setBouquetChannels("Neuer", one(ZDF), channels::Mode::Tv).ok());
	REQUIRE(channels::deleteBouquet("Neuer").ok());

	// All seven and not a sample of them, because the number is what says
	// which of the calls is the one that forgot.
	REQUIRE(f.saves == before + 7);
	REQUIRE(f.reloads == before + 7);
	// And each of them waited for the box afterwards, which is what makes the
	// reading back each of them does worth anything.
	REQUIRE(f.awaits == before + 7);
}

TEST_CASE("a write waits for the box after it writes the list out", "[bouquetedit]")
{
	/* Where the wait sits is the whole of what it is for. The box answers none
	   of the changes, so a call that sent one comes back before the box has
	   looked at it: a wait taken before the list was written out and read back
	   would be a wait for work nobody had asked for yet, and everything after
	   it would still be reading the list as it was. */
	Edit e;
	FakeChannelSource &f = e.fake;

	REQUIRE(channels::addBouquet("Neu").ok());

	REQUIRE(f.awaits == 1);
	REQUIRE(f.saves_at_await == 1);
	REQUIRE(f.reloads_at_await == 1);
}

TEST_CASE("a box that does not come back from the wait is not a change made",
          "[bouquetedit]")
{
	// The third of the three and answered like the other two: what a caller is
	// told is that the bouquet is not what it asked for, because a box that
	// cannot be waited on is one nothing can be read back from either.
	Edit e;
	e.fake.await_status = Status::Busy;

	const Result<void> r = channels::addBouquet("Viertes Bouquet");
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Busy);
	REQUIRE(r.error().code == ErrorCode::BouquetNotChanged);

	// It was reached, so the answer is the wait failing and not the list never
	// having been written out.
	REQUIRE(e.fake.saves == 1);
	REQUIRE(e.fake.reloads == 1);
	REQUIRE(e.fake.awaits == 1);
}

TEST_CASE("a name nobody has is not found", "[bouquetedit]")
{
	Edit e;
	const size_t before = e.fake.bouquets.size();

	const Result<void> gone = channels::deleteBouquet("gibtesnicht");
	REQUIRE_FALSE(gone.ok());
	REQUIRE(gone.error().status == Status::NotFound);
	REQUIRE(gone.error().code == ErrorCode::NoSuchBouquet);

	/* And nothing was taken away. A lookup that let an unknown name through
	   would land on whichever bouquet the list happened to begin with, so a
	   case reading only the answer would pass while a bouquet went missing. */
	REQUIRE(e.fake.bouquets.size() == before);
	REQUIRE(e.fake.saves == 0);
}

TEST_CASE("renaming moves the key", "[bouquetedit]")
{
	// Stated because a client holding the old name holds nothing after this.
	Edit e;

	REQUIRE(channels::addBouquet("Alt").ok());
	REQUIRE(channels::renameBouquet("Alt", "Neu").ok());

	// Asked apart rather than in one line, because reading the error of an
	// answer that succeeded ends the process, and a case that takes the run
	// down with it says less than one that fails.
	const Result<void> stale = channels::deleteBouquet("Alt");
	REQUIRE_FALSE(stale.ok());
	REQUIRE(stale.error().status == Status::NotFound);

	REQUIRE(channels::deleteBouquet("Neu").ok());
}

TEST_CASE("renaming to a name something else carries moves nothing", "[bouquetedit]")
{
	Edit e;

	const Result<void> taken = channels::renameBouquet("Favoriten", "Erstes Bouquet");
	REQUIRE_FALSE(taken.ok());
	REQUIRE(taken.error().status == Status::Conflict);
	REQUIRE(taken.error().code == ErrorCode::NameTaken);

	// Both of them as they were, which is the whole of what asking before the
	// rename rather than after it buys.
	REQUIRE(e.fake.bouquets[0].name == "Erstes Bouquet");
	REQUIRE(e.fake.bouquets[1].name == "Favoriten");
	REQUIRE(e.fake.saves == 0);
}

// What a call naming a shared name must not do, written once for all six.
void refusedAsShared(const char *which, const Result<void> &r)
{
	INFO(which);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Conflict);
	REQUIRE(r.error().code == ErrorCode::NameShared);
}

TEST_CASE("a name two bouquets carry is refused and not taken as the first", "[bouquetedit]")
{
	/* Provider lists hold the same name twice. A route naming a bouquet by its
	   name cannot tell which one is meant, and taking the first acted on a
	   bouquet the caller had not chosen: the second one's delete took the
	   first one away. */
	Edit e;
	e.fake.bouquets.push_back(bq(4, "Favoriten"));
	const size_t before = e.fake.bouquets.size();

	refusedAsShared("delete", channels::deleteBouquet("Favoriten"));
	refusedAsShared("rename", channels::renameBouquet("Favoriten", "Andere"));
	refusedAsShared("move", channels::moveBouquet("Favoriten", channels::Direction::Down));
	refusedAsShared("hide", channels::setBouquetHidden("Favoriten", true));
	refusedAsShared("lock", channels::setBouquetLock("Favoriten", true));
	refusedAsShared("fill", channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv));

	// Nothing changed and nothing was written.
	REQUIRE(e.fake.bouquets.size() == before);
	REQUIRE(e.fake.bouquets[1].name == "Favoriten");
	REQUIRE(e.fake.bouquets[3].name == "Favoriten");
	REQUIRE_FALSE(e.fake.bouquets[1].hidden);
	REQUIRE_FALSE(e.fake.bouquets[3].hidden);
	REQUIRE(e.fake.saves == 0);

	// Giving the name out again is refused as taken, by both ways in.
	const Result<void> made = channels::addBouquet("Favoriten");
	REQUIRE_FALSE(made.ok());
	REQUIRE(made.error().code == ErrorCode::NameTaken);
	const Result<void> renamed = channels::renameBouquet("Erstes Bouquet", "Favoriten");
	REQUIRE_FALSE(renamed.ok());
	REQUIRE(renamed.error().code == ErrorCode::NameTaken);

	// A name only one of them carries is still reached.
	REQUIRE(channels::setBouquetHidden("Drittes Bouquet", true).ok());
	REQUIRE(e.fake.bouquets[2].hidden);
}

// What a call naming a bouquet the box builds itself must not do, for all six.
void refusedAsBuiltByBox(const char *which, const Result<void> &r)
{
	INFO(which);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Conflict);
	REQUIRE(r.error().code == ErrorCode::BouquetNotEditable);
}

TEST_CASE("a bouquet the box builds itself is refused before anything is sent", "[bouquetedit]")
{
	/* The bouquet of the channels no other bouquet holds is made again at every
	   renumbering and the web channel ones at every reload, and the box writes
	   none of them to its files. A change to one would be gone again, so every
	   call is refused before the box is told anything. */
	Edit e;
	BouquetInfo other = bq(4, "Unbekannter Provider");
	other.user_bouquet = false;
	other.editable = false;
	e.fake.bouquets.push_back(other);
	// the name it carries inside the box, which a route resolves as well
	e.fake.internal_names[4] = "Other";
	const size_t before = e.fake.bouquets.size();

	const char *names[] = { "Unbekannter Provider", "Other" };
	for (size_t n = 0; n < 2; n++)
	{
		INFO(names[n]);
		refusedAsBuiltByBox("delete", channels::deleteBouquet(names[n]));
		refusedAsBuiltByBox("rename", channels::renameBouquet(names[n], "Andere"));
		refusedAsBuiltByBox("move", channels::moveBouquet(names[n], channels::Direction::Up));
		refusedAsBuiltByBox("hide", channels::setBouquetHidden(names[n], true));
		refusedAsBuiltByBox("lock", channels::setBouquetLock(names[n], true));
		refusedAsBuiltByBox("fill", channels::setBouquetChannels(names[n], one(ZDF), channels::Mode::Tv));
	}

	// Nothing changed and nothing was written.
	REQUIRE(e.fake.bouquets.size() == before);
	REQUIRE(e.fake.bouquets[3].name == "Unbekannter Provider");
	REQUIRE(e.fake.bouquets[3].id == 4u);
	REQUIRE_FALSE(e.fake.bouquets[3].hidden);
	REQUIRE_FALSE(e.fake.bouquets[3].locked);
	REQUIRE(e.fake.bouquet_members[4].empty());
	REQUIRE(e.fake.saves == 0);

	// The bouquets beside it are still reached.
	REQUIRE(channels::setBouquetHidden("Drittes Bouquet", true).ok());
	REQUIRE(e.fake.bouquets[2].hidden);
}

TEST_CASE("a bouquet that was made is in the list and one that was taken away is not",
          "[bouquetedit]")
{
	Edit e;

	REQUIRE(channels::addBouquet("Viertes Bouquet").ok());
	const Result<BouquetList> made = channels::bouquets();
	REQUIRE(made.ok());
	REQUIRE(made.value().size() == 4);
	REQUIRE(made.value()[3].name == "Viertes Bouquet");
	// At the end of the list and numbered from one, which is how every read
	// here names a bouquet.
	REQUIRE(made.value()[3].id == 4);

	REQUIRE(channels::deleteBouquet("Erstes Bouquet").ok());
	const Result<BouquetList> left = channels::bouquets();
	REQUIRE(left.ok());
	REQUIRE(left.value().size() == 3);
	REQUIRE(left.value()[0].name == "Favoriten");
	// Everything after the one that went is numbered again, which is why a
	// caller holding a number holds a different bouquet and a caller holding a
	// name holds the one it was given.
	REQUIRE(left.value()[0].id == 1);
}

TEST_CASE("a bouquet moves one place and is refused at either end", "[bouquetedit]")
{
	Edit e;

	REQUIRE(channels::moveBouquet("Favoriten", channels::Direction::Up).ok());
	REQUIRE(e.fake.bouquets[0].name == "Favoriten");
	REQUIRE(e.fake.bouquets[1].name == "Erstes Bouquet");

	const Result<void> top = channels::moveBouquet("Favoriten", channels::Direction::Up);
	REQUIRE_FALSE(top.ok());
	REQUIRE(top.error().status == Status::InvalidArgument);
	REQUIRE(top.error().code == ErrorCode::AlreadyAtTheEnd);
	// Refused rather than passed over: an answer of ok that shifted nothing is
	// the one a caller cannot tell from the one it asked for.
	REQUIRE(e.fake.bouquets[0].name == "Favoriten");

	const Result<void> bottom = channels::moveBouquet("Drittes Bouquet",
	                                                  channels::Direction::Down);
	REQUIRE_FALSE(bottom.ok());
	REQUIRE(bottom.error().code == ErrorCode::AlreadyAtTheEnd);
	REQUIRE(e.fake.bouquets[2].name == "Drittes Bouquet");
}

namespace
{

/* The user's own bouquets with two the box was sent between and after them, as moves
   through the REST route can leave the list the box runs: U1 P1 U2 U3 P2. */
struct OwnAndSent
{
	FakeChannelSource      fake;
	InstalledChannelSource installed;

	OwnAndSent() : installed(&fake)
	{
		const char *const names[] = { "U1", "P1", "U2", "U3", "P2" };
		for (uint32_t i = 0; i < 5; i++)
		{
			BouquetInfo b = bq(i + 1, names[i]);
			b.user_bouquet = (names[i][0] == 'U');
			fake.bouquets.push_back(b);
		}
	}

	private:
		OwnAndSent(const OwnAndSent &);
		OwnAndSent &operator=(const OwnAndSent &);
};

// The names in the order the list carries them, all of them or the user's own alone.
std::string order(const FakeChannelSource &f, bool own_only)
{
	std::string out;
	for (size_t i = 0; i < f.bouquets.size(); i++)
	{
		if (own_only && !f.bouquets[i].user_bouquet)
			continue;
		out += (out.empty() ? "" : " ") + f.bouquets[i].name;
	}
	return out;
}

std::string joined(const std::vector<std::string> &names)
{
	std::string out;
	for (size_t i = 0; i < names.size(); i++)
		out += (out.empty() ? "" : " ") + names[i];
	return out;
}

}

TEST_CASE("a bouquet of the user's own moves to a place among the user's own, whatever lies between", "[bouquetedit]")
{
	struct Case { const char *name; uint32_t place; const char *own; const char *all; };
	static const Case cases[] = {
		{ "U3", 1, "U3 U1 U2", "U3 U1 P1 U2 P2" },
		{ "U1", 3, "U2 U3 U1", "P1 U2 U3 U1 P2" },
		{ "U1", 2, "U2 U1 U3", "P1 U2 U1 U3 P2" },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		INFO(cases[i].name << " to " << cases[i].place);
		OwnAndSent fresh;
		const Result<channels::OwnPlace> moved = channels::moveOwnBouquet(cases[i].name, cases[i].place);
		REQUIRE(moved.ok());
		REQUIRE(moved.value().place == cases[i].place);
		REQUIRE(moved.value().of == 3u);
		REQUIRE(order(fresh.fake, true) == cases[i].own);
		REQUIRE(order(fresh.fake, false) == cases[i].all);
		REQUIRE(fresh.fake.saves == 1u);
		REQUIRE(joined(fresh.fake.saved_own) == cases[i].own);
		const Result<channels::OwnPlace> now = channels::ownBouquetPlace(cases[i].name);
		REQUIRE(now.ok());
		REQUIRE(now.value().place == cases[i].place);
		REQUIRE(now.value().of == 3u);
	}
}

TEST_CASE("the place a bouquet of the user's own holds is ok and writes nothing", "[bouquetedit]")
{
	OwnAndSent e;
	REQUIRE(channels::moveOwnBouquet("U2", 2).ok());
	REQUIRE(e.fake.bouquet_writes == 0u);
	REQUIRE(e.fake.saves == 0u);
	REQUIRE(order(e.fake, false) == "U1 P1 U2 U3 P2");
}

TEST_CASE("a place the user's own bouquets do not have is refused and nothing moves", "[bouquetedit]")
{
	OwnAndSent e;
	const uint32_t places[] = { 0, 4, 99 };
	for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++)
	{
		INFO(places[i]);
		const Result<channels::OwnPlace> r = channels::moveOwnBouquet("U1", places[i]);
		REQUIRE_FALSE(r.ok());
		REQUIRE(r.error().status == Status::InvalidArgument);
		REQUIRE(r.error().code == ErrorCode::OutOfRange);
		REQUIRE(r.error().message.find("1 to 3") != std::string::npos);
	}
	REQUIRE(e.fake.bouquet_writes == 0u);
	REQUIRE(e.fake.saves == 0u);
}

TEST_CASE("a bouquet the box was sent keeps no place of its own", "[bouquetedit]")
{
	OwnAndSent e;
	const Result<channels::OwnPlace> to = channels::moveOwnBouquet("P1", 1);
	REQUIRE_FALSE(to.ok());
	REQUIRE(to.error().code == ErrorCode::PlaceNotKept);
	const Result<channels::OwnPlace> by = channels::moveOwnBouquetBy("P2", channels::Direction::Up);
	REQUIRE_FALSE(by.ok());
	REQUIRE(by.error().code == ErrorCode::PlaceNotKept);
	const Result<channels::OwnPlace> where = channels::ownBouquetPlace("P1");
	REQUIRE_FALSE(where.ok());
	REQUIRE(where.error().code == ErrorCode::PlaceNotKept);
	REQUIRE(e.fake.bouquet_writes == 0u);
	REQUIRE(e.fake.saves == 0u);
	REQUIRE(channels::moveOwnBouquet("Nobody", 1).error().code == ErrorCode::NoSuchBouquet);
}

TEST_CASE("one place up or down among the user's own passes the bouquets the box was sent", "[bouquetedit]")
{
	OwnAndSent e;
	REQUIRE(channels::moveOwnBouquetBy("U3", channels::Direction::Up).ok());
	REQUIRE(order(e.fake, true) == "U1 U3 U2");
	REQUIRE(order(e.fake, false) == "U1 P1 U3 U2 P2");

	const Result<channels::OwnPlace> top = channels::moveOwnBouquetBy("U1", channels::Direction::Up);
	REQUIRE_FALSE(top.ok());
	REQUIRE(top.error().code == ErrorCode::AlreadyAtTheEnd);
	const Result<channels::OwnPlace> bottom = channels::moveOwnBouquetBy("U2", channels::Direction::Down);
	REQUIRE_FALSE(bottom.ok());
	REQUIRE(bottom.error().code == ErrorCode::AlreadyAtTheEnd);
	REQUIRE(order(e.fake, false) == "U1 P1 U3 U2 P2");
	REQUIRE(e.fake.saves == 1u);
}

TEST_CASE("after a save and a reload the user's own bouquets hold the places they were moved to", "[bouquetedit]")
{
	OwnAndSent e;
	REQUIRE(channels::moveOwnBouquet("U3", 1).ok());
	REQUIRE(joined(e.fake.saved_own) == "U3 U1 U2");

	// Read again as the box reads its lists: the user's own first in their saved order, then
	// the bouquets it was sent, sorted.
	std::vector<BouquetInfo> reloaded;
	for (size_t i = 0; i < e.fake.saved_own.size(); i++)
	{
		BouquetInfo b = bq((uint32_t) reloaded.size() + 1, e.fake.saved_own[i].c_str());
		b.user_bouquet = true;
		reloaded.push_back(b);
	}
	const char *const sent[] = { "P1", "P2" };
	for (size_t i = 0; i < 2; i++)
	{
		BouquetInfo b = bq((uint32_t) reloaded.size() + 1, sent[i]);
		b.user_bouquet = false;
		reloaded.push_back(b);
	}
	e.fake.bouquets = reloaded;

	const char *const own[] = { "U3", "U1", "U2" };
	for (uint32_t i = 0; i < 3; i++)
	{
		INFO(own[i]);
		const Result<channels::OwnPlace> at = channels::ownBouquetPlace(own[i]);
		REQUIRE(at.ok());
		REQUIRE(at.value().place == i + 1);
		REQUIRE(at.value().id == i + 1);
	}
}

TEST_CASE("a move of the user's own that the box drops or cannot save is not answered as made", "[bouquetedit]")
{
	{
		OwnAndSent e;
		e.fake.writes_dropped = true;
		const Result<channels::OwnPlace> to = channels::moveOwnBouquet("U3", 1);
		REQUIRE_FALSE(to.ok());
		REQUIRE(to.error().code == ErrorCode::BouquetNotChanged);
		const Result<channels::OwnPlace> by = channels::moveOwnBouquetBy("U3", channels::Direction::Up);
		REQUIRE_FALSE(by.ok());
		REQUIRE(by.error().code == ErrorCode::BouquetNotChanged);
	}
	// A save that failed on a move the list carries is said, and the move is in the list.
	{
		OwnAndSent e;
		e.fake.save_status = Status::Internal;
		const Result<channels::OwnPlace> to = channels::moveOwnBouquet("U3", 1);
		REQUIRE_FALSE(to.ok());
		REQUIRE(to.error().code == ErrorCode::BouquetNotSaved);
		REQUIRE(order(e.fake, true) == "U3 U1 U2");
	}
	{
		OwnAndSent e;
		e.fake.save_status = Status::Internal;
		const Result<channels::OwnPlace> by = channels::moveOwnBouquetBy("U3", channels::Direction::Up);
		REQUIRE_FALSE(by.ok());
		REQUIRE(by.error().code == ErrorCode::BouquetNotSaved);
		REQUIRE(order(e.fake, true) == "U1 U3 U2");
	}
}

TEST_CASE("hiding and locking reach the bouquet they name", "[bouquetedit]")
{
	Edit e;

	REQUIRE(channels::setBouquetHidden("Favoriten", true).ok());
	REQUIRE(channels::setBouquetLock("Favoriten", true).ok());
	REQUIRE(e.fake.bouquets[1].hidden);
	REQUIRE(e.fake.bouquets[1].locked);
	// And the bouquets on either side of it were not what was meant.
	REQUIRE_FALSE(e.fake.bouquets[0].hidden);
	REQUIRE_FALSE(e.fake.bouquets[2].locked);

	REQUIRE(channels::setBouquetHidden("Favoriten", false).ok());
	REQUIRE_FALSE(e.fake.bouquets[1].hidden);
	REQUIRE(e.fake.bouquets[1].locked);
}

TEST_CASE("setting one half of a bouquet leaves the other half alone", "[bouquetedit]")
{
	Edit e;

	/* ERSTE leaves its only bouquet here, which the call is told to do: this
	   case is about something else than the question asked before that. */
	REQUIRE(channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv, true).ok());

	/* Read out of the list and not out of the answer. An endpoint of this
	   branch once answered ok while emptying three lists, and a case that
	   compared the answer would have passed. */
	const ChannelList now = e.fake.bouquet_members[2];
	REQUIRE(now.size() == 2);
	REQUIRE(holds(now, ZDF));
	REQUIRE(holds(now, DLF));
	REQUIRE_FALSE(holds(now, ERSTE));
}

TEST_CASE("the order a list is written in is the order the bouquet holds", "[bouquetedit]")
{
	/* Membership was all this promised once, and a caller could not read back
	   what it had written: the box draws a bouquet in the order it holds it
	   and counts the channel numbers off that order, so a call that kept only
	   which channels are in it answered a request nobody made. */
	Edit e;

	ChannelIdList asked;
	asked.push_back(ZDF);
	asked.push_back(ERSTE);
	REQUIRE(channels::setBouquetChannels("Favoriten", asked, channels::Mode::Tv).ok());
	REQUIRE(televisionOf(e.fake.bouquet_members[2]) == asked);

	// And the other way round, because a list that happened to arrive in the
	// order the bouquet already held would say nothing.
	ChannelIdList back;
	back.push_back(ERSTE);
	back.push_back(ZDF);
	REQUIRE(channels::setBouquetChannels("Favoriten", back, channels::Mode::Tv).ok());
	REQUIRE(televisionOf(e.fake.bouquet_members[2]) == back);

	// The radio half is where it was, which is what naming a half means.
	REQUIRE(holds(e.fake.bouquet_members[2], DLF));
}

TEST_CASE("a channel a list names twice is held once, where the list names it first",
          "[bouquetedit]")
{
	/* The route keeps the first mention, but this layer is reached by more
	   than the route, and the box would put a channel named twice in twice:
	   it reads the half once, before anything is sent. */
	Edit e;

	ChannelIdList asked;
	asked.push_back(ZDF);
	asked.push_back(ERSTE);
	asked.push_back(ZDF);
	REQUIRE(channels::setBouquetChannels("Favoriten", asked, channels::Mode::Tv).ok());

	ChannelIdList once;
	once.push_back(ZDF);
	once.push_back(ERSTE);
	REQUIRE(televisionOf(e.fake.bouquet_members[2]) == once);
	REQUIRE(holds(e.fake.bouquet_members[2], DLF));
}

TEST_CASE("a list naming a channel the box does not have changes nothing", "[bouquetedit]")
{
	Edit e;

	ChannelIdList asked;
	asked.push_back(ZDF);
	asked.push_back(ABSENT);

	const Result<void> r = channels::setBouquetChannels("Favoriten", asked,
	                                                    channels::Mode::Tv);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::NotFound);
	REQUIRE(r.error().code == ErrorCode::NoSuchChannel);

	// The bouquet as it was, because every id is looked up before any of them
	// is applied: a list checked as it was applied would leave the bouquet
	// holding the good part of it while the caller is told it failed.
	const ChannelList now = e.fake.bouquet_members[2];
	REQUIRE(now.size() == 2);
	REQUIRE(holds(now, ERSTE));
	REQUIRE(holds(now, DLF));
	REQUIRE(e.fake.saves == 0);
}

TEST_CASE("a channel of the other kind is refused before anything is sent", "[bouquetedit]")
{
	/* The box files a channel by its own kind and not by the half it was named
	   for: television channels sent for the radio half would go into the
	   television half a second time while the radio half was emptied. A page
	   that switches between the halves and sends the list it showed a moment
	   ago would do just that. Refused both ways round, before the box is
	   asked anything. */
	Edit e;

	ChannelIdList asked;
	asked.push_back(ZDF);
	asked.push_back(DLF);
	const Result<void> tv = channels::setBouquetChannels("Favoriten", asked, channels::Mode::Tv);
	REQUIRE_FALSE(tv.ok());
	REQUIRE(tv.error().status == Status::InvalidArgument);
	REQUIRE(tv.error().code == ErrorCode::WrongKindOfChannel);

	const Result<void> radio = channels::setBouquetChannels("Favoriten", one(ERSTE),
	                                                        channels::Mode::Radio);
	REQUIRE_FALSE(radio.ok());
	REQUIRE(radio.error().status == Status::InvalidArgument);
	REQUIRE(radio.error().code == ErrorCode::WrongKindOfChannel);

	const ChannelList now = e.fake.bouquet_members[2];
	REQUIRE(now.size() == 2);
	REQUIRE(holds(now, ERSTE));
	REQUIRE(holds(now, DLF));
	REQUIRE(e.fake.saves == 0);

	// Each half still takes its own kind.
	REQUIRE(channels::setBouquetChannels("Favoriten", one(DLF), channels::Mode::Radio).ok());
}

TEST_CASE("a list that leaves out a channel no other bouquet holds is refused", "[bouquetedit]")
{
	/* The channel stack forgets a channel that leaves the last bouquet holding
	   it. Only this bouquet holds ERSTE, so a television list without it would
	   take ERSTE off the box. Refused with the bouquet as it was and nothing
	   sent, and the detail names the channel; said again with the removal
	   confirmed, it is done. */
	Edit e;

	const Result<void> r = channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Conflict);
	REQUIRE(r.error().code == ErrorCode::ChannelWouldBeRemoved);
	REQUIRE(r.error().message.find("no other bouquet holds b9b0040200016dcb") != std::string::npos);
	REQUIRE(holds(e.fake.bouquet_members[2], ERSTE));
	REQUIRE_FALSE(holds(e.fake.bouquet_members[2], ZDF));
	REQUIRE(e.fake.saves == 0);

	REQUIRE(channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv, true).ok());
	REQUIRE(holds(e.fake.bouquet_members[2], ZDF));
	REQUIRE_FALSE(holds(e.fake.bouquet_members[2], ERSTE));
}

TEST_CASE("a channel another bouquet holds leaves a list without a question", "[bouquetedit]")
{
	/* Held by another bouquet as well, it stays on the box, and only the half
	   the list is for is looked at: the radio member is not asked about by a
	   television list, nor taken out. */
	Edit e;
	e.fake.bouquet_members[3].push_back(e.fake.channels[0]);

	REQUIRE(channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv).ok());
	REQUIRE(holds(e.fake.bouquet_members[2], ZDF));
	REQUIRE_FALSE(holds(e.fake.bouquet_members[2], ERSTE));
	REQUIRE(holds(e.fake.bouquet_members[2], DLF));
}

TEST_CASE("a refusal names eight of the channels and says that there are more", "[bouquetedit]")
{
	/* Ten television channels only this bouquet holds would leave it: the
	   detail names the first eight and says there are more, rather than growing
	   with the bouquet. The file names ERSTE twice, the second time among the
	   first eight, and it is named once. */
	Edit e;
	e.fake.bouquet_members[2].insert(e.fake.bouquet_members[2].begin() + 1, e.fake.channels[0]);
	for (ChannelId id = 0x101; id <= 0x109; id++)
	{
		e.fake.channels.push_back(mk(id, "Kanal", ServiceKind::Tv));
		e.fake.bouquet_members[2].push_back(e.fake.channels.back());
	}

	const Result<void> r = channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().code == ErrorCode::ChannelWouldBeRemoved);
	const std::string &d = r.error().message;
	CHECK(d.find("holds b9b0040200016dcb, 101, 102, 103, 104, 105, 106, 107 and more, "
	             "so the box would forget them") != std::string::npos);
	CHECK(d.find("108") == std::string::npos);
	REQUIRE(e.fake.saves == 0);
}

TEST_CASE("the radio half of a bouquet is asked about on its own", "[bouquetedit]")
{
	/* DLF is the only radio member and no other bouquet holds it: a radio list
	   without it is refused and names it alone, while a television list leaves
	   it where it is. */
	Edit e;

	const Result<void> r = channels::setBouquetChannels("Favoriten", ChannelIdList(), channels::Mode::Radio);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().code == ErrorCode::ChannelWouldBeRemoved);
	CHECK(r.error().message.find("holds b9b004020001780f, so the box would forget it; ") != std::string::npos);
	CHECK(r.error().message.find("take it off the box") != std::string::npos);
	REQUIRE(holds(e.fake.bouquet_members[2], DLF));
	REQUIRE(e.fake.saves == 0);
}

TEST_CASE("a bouquet that cannot be read while a list is checked refuses the list", "[bouquetedit]")
{
	/* The question cannot be answered without every other bouquet, so one that
	   cannot be read refuses the list as the bouquet list does, rather than
	   counting as a bouquet that holds nothing. */
	Edit e;
	e.fake.member_status[3] = Status::Busy;

	const Result<void> r = channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(holds(e.fake.bouquet_members[2], ERSTE));
	REQUIRE(e.fake.saves == 0);
}

TEST_CASE("a change the box turned down is not written out", "[bouquetedit]")
{
	Edit e;
	e.fake.write_status = Status::Denied;

	const Result<void> r = channels::deleteBouquet("Favoriten");
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Denied);
	REQUIRE(r.error().code == ErrorCode::BouquetNotChanged);

	REQUIRE(e.fake.bouquets.size() == 3);
	REQUIRE(e.fake.saves == 0);
	REQUIRE(e.fake.reloads == 0);
}

TEST_CASE("a change whose save failed is answered as not saved and not as not made",
          "[bouquetedit]")
{
	/* The box carries a change out before it is asked to save it, so a save
	   that fails leaves the change in the list the box runs. Told that the
	   change did not happen, a caller makes it again, and a second add finds
	   its name taken. */
	Edit e;
	e.fake.save_status = Status::Busy;

	const Result<void> unwritten = channels::addBouquet("Viertes Bouquet");
	REQUIRE_FALSE(unwritten.ok());
	REQUIRE(unwritten.error().status == Status::Busy);
	REQUIRE(unwritten.error().code == ErrorCode::BouquetNotSaved);
	REQUIRE(e.fake.bouquets.size() == 4);
	// The numbering is not asked for once the save failed, and the box is
	// waited for before the change is said, as after a save that worked.
	REQUIRE(e.fake.saves == 1);
	REQUIRE(e.fake.reloads == 0);
	REQUIRE(e.fake.awaits == 1);
}

TEST_CASE("a change the box could not number again is reported as one that did not happen",
          "[bouquetedit]")
{
	Edit e;
	e.fake.reload_status = Status::Internal;
	const Result<void> unread = channels::addBouquet("Fuenftes Bouquet");
	REQUIRE_FALSE(unread.ok());
	REQUIRE(unread.error().status == Status::Internal);
	REQUIRE(unread.error().code == ErrorCode::BouquetNotChanged);
	REQUIRE(e.fake.reloads == 1);
}

TEST_CASE("a bouquet list that cannot be read is not a bouquet that is missing",
          "[bouquetedit]")
{
	/* The two answers have to stay apart: a box whose bouquet list cannot be
	   read at all would otherwise report every name as one nothing carries,
	   and a caller acting on that would make a second bouquet under a name
	   that is already there. */
	Edit e;
	e.fake.bouquets_status = Status::Busy;

	const Result<void> r = channels::deleteBouquet("Favoriten");
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Busy);
	REQUIRE(r.error().code == ErrorCode::BouquetListUnavailable);

	const Result<void> made = channels::addBouquet("Viertes Bouquet");
	REQUIRE_FALSE(made.ok());
	REQUIRE(made.error().status == Status::Busy);
	REQUIRE(made.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(e.fake.bouquets.size() == 3);
}

TEST_CASE("a change the box took and did not make is not answered as done", "[bouquetedit]")
{
	/* The failure none of the answers underneath can carry, and the one every
	   one of these seven used to report as done: the box takes a command off a
	   socket and acts on it afterwards, so a command that arrived and did
	   nothing looks from below exactly like one that worked. Nothing but
	   reading the list back afterwards tells them apart. */
	Edit e;
	e.fake.writes_dropped = true;

	// Each with the read that fits it, so this is seven cases and not one: the
	// same list satisfies a rename and fails a move.
	notDone("adding", channels::addBouquet("Viertes Bouquet"));
	notDone("renaming", channels::renameBouquet("Favoriten", "Anders"));
	notDone("moving", channels::moveBouquet("Favoriten", channels::Direction::Up));
	notDone("hiding", channels::setBouquetHidden("Favoriten", true));
	notDone("locking", channels::setBouquetLock("Favoriten", true));
	/* ERSTE leaves its only bouquet here, which the call is told to do: this
	   case is about something else than the question asked before that. */
	notDone("filling", channels::setBouquetChannels("Favoriten", one(ZDF),
	                                                channels::Mode::Tv, true));
	notDone("deleting", channels::deleteBouquet("Favoriten"));

	// And the list is where it was, which is what the answers alone cannot
	// say: a refusal that had changed something would read the same.
	REQUIRE(e.fake.bouquets.size() == 3);
	REQUIRE(e.fake.bouquets[1].name == "Favoriten");
}

TEST_CASE("a change the box did not make and could not save is not answered as saved",
          "[bouquetedit]")
{
	/* Not saved says the list carries the change and only the files may not,
	   which a caller takes as the change made. So a failed save is read back
	   like one that went through, and a change the list does not carry is
	   answered as not made, whatever the save answered. */
	Edit e;
	e.fake.writes_dropped = true;
	e.fake.save_status = Status::Internal;

	notDone("adding", channels::addBouquet("Viertes Bouquet"));
	notDone("renaming", channels::renameBouquet("Favoriten", "Anders"));
	notDone("moving", channels::moveBouquet("Favoriten", channels::Direction::Up));
	notDone("hiding", channels::setBouquetHidden("Favoriten", true));
	notDone("locking", channels::setBouquetLock("Favoriten", true));
	/* ERSTE leaves its only bouquet here, which the call is told to do: this
	   case is about something else than the question asked before that. */
	notDone("filling", channels::setBouquetChannels("Favoriten", one(ZDF),
	                                                channels::Mode::Tv, true));
	notDone("deleting", channels::deleteBouquet("Favoriten"));

	REQUIRE(e.fake.bouquets.size() == 3);
	REQUIRE(e.fake.bouquets[1].name == "Favoriten");
}

TEST_CASE("a rename that landed on another bouquet is not a rename", "[bouquetedit]")
{
	/* Half of what a rename promises, and the half a read looking only for the
	   new name passes: the name asked for is in the list, on a bouquet nobody
	   named, and the bouquet that was to be renamed still carries the old one.
	   A caller told this had worked would hold a name that answers to two
	   bouquets. */
	Edit e;
	e.fake.rename_lands_beside = true;

	notDone("renaming", channels::renameBouquet("Favoriten", "Anders"));

	// Stated, because it is what makes this case about the old name and not
	// about the new one: the new name did arrive.
	REQUIRE(e.fake.bouquets[2].name == "Anders");
	REQUIRE(e.fake.bouquets[1].name == "Favoriten");
}

TEST_CASE("a rename whose name arrived cut short is not a rename", "[bouquetedit]")
{
	/* And the other half, which a read looking only for the old name being
	   gone passes: the bouquet was renamed and to something nobody asked for.
	   A field of fixed width in the command does this on its own, and the
	   caller is then holding a name the box does not have. */
	Edit e;
	e.fake.rename_cuts_name = true;

	notDone("renaming", channels::renameBouquet("Favoriten", "Anders"));

	// The old name is gone, so nothing but looking for the new one catches it.
	REQUIRE(e.fake.bouquets[1].name == "Ander");
}

TEST_CASE("a half filled in the wrong order is not the list that was asked for",
          "[bouquetedit]")
{
	/* The order is half of what this call carries: the box counts the numbers
	   it draws beside a channel off it, so a caller that wrote a list cannot
	   read its own request back from a half that holds those channels in some
	   other sequence. A read comparing which channels are in the half would
	   answer ok to this. */
	Edit e;
	e.fake.order_ignored = true;

	ChannelIdList asked;
	asked.push_back(ZDF);
	asked.push_back(ERSTE);
	notDone("filling", channels::setBouquetChannels("Favoriten", asked,
	                                                channels::Mode::Tv));

	// Every channel that was asked for is in the half, which is what makes
	// this a case about the order and nothing else.
	ChannelIdList turned;
	turned.push_back(ERSTE);
	turned.push_back(ZDF);
	REQUIRE(televisionOf(e.fake.bouquet_members[2]) == turned);
}

TEST_CASE("a half the bouquet file named a channel twice in reads back as the list",
          "[bouquetedit]")
{
	/* The bouquet file named ERSTE twice. The box keeps the second one behind
	   the list, and the listing answers ERSTE once, so the half reads back as
	   the list that was sent. A reading back held to every entry answered that
	   nothing had changed, for every list sent to such a bouquet. */
	Edit e;
	e.fake.repeats_kept = true;
	e.fake.bouquet_members[2].push_back(e.fake.channels[0]);

	ChannelIdList asked;
	asked.push_back(ZDF);
	asked.push_back(ERSTE);
	REQUIRE(channels::setBouquetChannels("Favoriten", asked, channels::Mode::Tv).ok());

	// The box as it is: the repeat behind the list, the list in its order.
	ChannelIdList held;
	held.push_back(ZDF);
	held.push_back(ERSTE);
	held.push_back(ERSTE);
	REQUIRE(televisionOf(e.fake.bouquet_members[2]) == held);
}

TEST_CASE("a list that cannot be read back is not a change that did not happen",
          "[bouquetedit]")
{
	/* The two answers have to stay apart, and the read after a write is where they come
	   closest. A list that stopped being readable between the two says nothing about
	   what the box did with the change, and a caller told the bouquet was not changed
	   would make the change again or undo one that had been made. The box rebuilds this
	   list from a thread of its own, so the window is not a contrivance. All four of
	   the reads, because the rule is the same for every one of them. */
	Edit e;
	e.fake.reads_fail_after_write = true;

	const Result<void> made = channels::addBouquet("Viertes Bouquet");
	REQUIRE_FALSE(made.ok());
	REQUIRE(made.error().status == Status::Busy);
	REQUIRE(made.error().code == ErrorCode::BouquetListUnavailable);
	// And it had been made, which is exactly what the answer must not deny.
	REQUIRE(e.fake.bouquets.size() == 4);

	// Put back before each of the rest, or the lookup every one of these makes
	// before it writes would fail first and the case would be about that.
	e.fake.bouquets_status = Status::Ok;
	const Result<void> hid = channels::setBouquetHidden("Favoriten", true);
	REQUIRE_FALSE(hid.ok());
	REQUIRE(hid.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(e.fake.bouquets[1].hidden);

	e.fake.bouquets_status = Status::Ok;
	const Result<void> moved = channels::moveBouquet("Favoriten",
	                                                 channels::Direction::Up);
	REQUIRE_FALSE(moved.ok());
	REQUIRE(moved.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(e.fake.bouquets[0].name == "Favoriten");

	e.fake.bouquets_status = Status::Ok;
	/* ERSTE leaves its only bouquet here, which the call is told to do: this
	   case is about something else than the question asked before that. */
	const Result<void> filled = channels::setBouquetChannels("Favoriten", one(ZDF),
	                                                         channels::Mode::Tv, true);
	REQUIRE_FALSE(filled.ok());
	REQUIRE(filled.error().code == ErrorCode::BouquetListUnavailable);
	REQUIRE(holds(e.fake.bouquet_members[1], ZDF));
}

TEST_CASE("every change is refused while the box rebuilds its lists, and nothing is sent", "[bouquetedit]")
{
	/* The box rebuilds its lists on threads of its own, without the lock this layer
	   holds: a reload of the services empties the bouquets before it reads them in
	   again, and a reading of the bouquet files builds the list in steps. Every
	   change finds its bouquet by name first, and the lookup refuses while a rebuild
	   runs, so none of them acts on a list that is half built, nor on a position
	   that names another bouquet once the rebuild is through. */
	Edit e;
	e.fake.rebuilding = true;

	std::vector<Result<void> > refused;
	refused.push_back(channels::addBouquet("Viertes Bouquet"));
	refused.push_back(channels::renameBouquet("Favoriten", "Andere"));
	refused.push_back(channels::moveBouquet("Favoriten", channels::Direction::Up));
	refused.push_back(channels::setBouquetHidden("Favoriten", true));
	refused.push_back(channels::setBouquetLock("Favoriten", true));
	refused.push_back(channels::setBouquetChannels("Favoriten", one(ZDF), channels::Mode::Tv));
	refused.push_back(channels::deleteBouquet("Drittes Bouquet"));
	for (size_t i = 0; i < refused.size(); i++)
	{
		INFO("change " << i);
		REQUIRE_FALSE(refused[i].ok());
		REQUIRE(refused[i].error().code == ErrorCode::BouquetListUnavailable);
	}
	REQUIRE(e.fake.bouquets.size() == 3);
	REQUIRE(e.fake.bouquets[1].name == "Favoriten");
	REQUIRE_FALSE(e.fake.bouquets[1].hidden);
	REQUIRE_FALSE(e.fake.bouquets[1].locked);
	REQUIRE(e.fake.bouquet_members[2].size() == 2u);
	REQUIRE_FALSE(holds(e.fake.bouquet_members[2], ZDF));
	REQUIRE(e.fake.saves == 0u);

	// Once it is through, the same change goes through.
	e.fake.rebuilding = false;
	REQUIRE(channels::setBouquetHidden("Favoriten", true).ok());
	REQUIRE(e.fake.bouquets[1].hidden);
}

/* Nothing the message loop gets after a save is passed on to the bus, so a page
   holding a list learns that the screen or a second page changed one only from
   the calls below, and shows a list that is no longer there until somebody
   reloads it if they say nothing. */

namespace
{
/* What the bus delivered, and what the box had done by the time each of them
   arrived. The second half is the point: the announcement is only worth
   anything on the far side of the wait, so what a case reads is the state the
   subscriber was handed rather than the state at the end of the call. */
struct Watcher : public Subscriber
{
	const FakeChannelSource *fake;
	std::vector<Event>       seen;
	std::vector<unsigned>    awaits_at_event;

	explicit Watcher(const FakeChannelSource *f) : fake(f)
	{
		EventBus::instance().subscribe(this);
	}

	void onEvent(const Event &e)
	{
		seen.push_back(e);
		awaits_at_event.push_back(fake->awaits);
	}

	size_t countOf(EventType t) const
	{
		size_t n = 0;
		for (size_t i = 0; i < seen.size(); i++)
		{
			if (seen[i].type == t)
				n++;
		}
		return n;
	}

	private:
		Watcher(const Watcher &);
		Watcher &operator=(const Watcher &);
};

/* A call that did not change anything, whatever stopped it. The status is not
   pinned here as it is above, because these cases put the refusal at a
   different step each time and the status is the one the step answered with;
   what they are about is that nothing was said on the bus. */
void turnedDown(const char *which, const Result<void> &r)
{
	INFO(which);
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().code == ErrorCode::BouquetNotChanged);
}
}

TEST_CASE("every editing call announces that the bouquets changed",
          "[bouquetedit]")
{
	// All seven and not a sample of them, for the reason the count of writes
	// is all seven: the number is what says which of the calls is the one that
	// went out without saying so.
	Edit e;
	Watcher watch(&e.fake);

	REQUIRE(channels::addBouquet("Neu").ok());
	REQUIRE(channels::renameBouquet("Neu", "Neuer").ok());
	REQUIRE(channels::moveBouquet("Neuer", channels::Direction::Up).ok());
	REQUIRE(channels::setBouquetHidden("Neuer", true).ok());
	REQUIRE(channels::setBouquetLock("Neuer", true).ok());
	REQUIRE(channels::setBouquetChannels("Neuer", one(ZDF), channels::Mode::Tv).ok());
	REQUIRE(channels::deleteBouquet("Neuer").ok());

	REQUIRE(watch.countOf(EventType::BouquetsChanged) == 7);
	REQUIRE(watch.seen.size() == 7);
}

TEST_CASE("the announcement is made after the box has been waited for",
          "[bouquetedit]")
{
	/* The box answers none of these changes, so a subscriber told before the
	   wait would go and read the list and be handed the one it already had,
	   which is the whole of what such a reader is listening for. */
	Edit e;
	Watcher watch(&e.fake);

	REQUIRE(channels::addBouquet("Neu").ok());

	REQUIRE(watch.awaits_at_event.size() == 1);
	REQUIRE(watch.awaits_at_event[0] == 1);
}

TEST_CASE("a change the box turned down is not announced", "[bouquetedit]")
{
	Edit e;
	e.fake.write_status = Status::Busy;
	Watcher watch(&e.fake);

	turnedDown("add", channels::addBouquet("Neu"));
	turnedDown("rename", channels::renameBouquet("Favoriten", "Neuer"));
	turnedDown("move", channels::moveBouquet("Favoriten", channels::Direction::Up));
	turnedDown("hide", channels::setBouquetHidden("Favoriten", true));
	turnedDown("lock", channels::setBouquetLock("Favoriten", true));
	/* ERSTE leaves its only bouquet here, which the call is told to do: this
	   case is about something else than the question asked before that. */
	turnedDown("fill", channels::setBouquetChannels("Favoriten", one(ZDF),
	                                                channels::Mode::Tv, true));
	turnedDown("delete", channels::deleteBouquet("Favoriten"));

	REQUIRE(watch.seen.empty());
}

TEST_CASE("a change that never reached the box is not announced",
          "[bouquetedit]")
{
	/* The two steps after the save, because the announcement stands behind
	   both and a subscriber told after either failed would be told about a
	   change the box may not have carried out. A save that failed is said all
	   the same, in the case below. */
	Edit e;
	Watcher watch(&e.fake);

	e.fake.reload_status = Status::Internal;
	turnedDown("reload", channels::addBouquet("Neuer"));

	e.fake.reload_status = Status::Ok;
	e.fake.await_status = Status::Busy;
	turnedDown("wait", channels::addBouquet("Noch einer"));

	REQUIRE(watch.seen.empty());
}

TEST_CASE("a failed save the box cannot be waited for after is not answered as saved",
          "[bouquetedit]")
{
	/* Not saved says the change is carried out and only the files may not
	   hold it, which nobody knows of a box that could not be waited on. So
	   that is answered as for a good save the box could not be waited on
	   after, and nothing is said on the bus. */
	Edit e;
	Watcher watch(&e.fake);
	e.fake.save_status = Status::Internal;
	e.fake.await_status = Status::Busy;

	const Result<void> r = channels::addBouquet("Neu");
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().status == Status::Busy);
	REQUIRE(r.error().code == ErrorCode::BouquetNotChanged);
	REQUIRE(watch.seen.empty());
}

TEST_CASE("a change whose save failed is announced all the same", "[bouquetedit]")
{
	/* The box carries the change out before the save and numbers its lists
	   again after it whether or not the files came out, so a page holding
	   the bouquet list holds one that is gone. The editors on the screen say
	   it after a failed save as well. */
	Edit e;
	Watcher watch(&e.fake);
	e.fake.save_status = Status::Internal;

	const Result<void> r = channels::addBouquet("Neu");
	REQUIRE_FALSE(r.ok());
	REQUIRE(r.error().code == ErrorCode::BouquetNotSaved);

	REQUIRE(watch.countOf(EventType::BouquetsChanged) == 1);
	REQUIRE(watch.seen.size() == 1);
	// And after the wait, as every announcement is.
	REQUIRE(watch.awaits_at_event.size() == 1);
	REQUIRE(watch.awaits_at_event[0] == 1);
}

/* The screen's own bouquet editors write the lists out through the channel
   stack and never reach the calls above, so a page holding a list learns
   nothing about what a viewer did at the television. They say it themselves,
   with the one call below, and what it is worth is the wait it makes first. */

TEST_CASE("the announcement made on its own reaches the bus", "[bouquetedit]")
{
	Edit e;
	Watcher watch(&e.fake);

	REQUIRE(channels::announceBouquetsChanged().ok());

	REQUIRE(watch.countOf(EventType::BouquetsChanged) == 1);
	REQUIRE(watch.seen.size() == 1);
}

TEST_CASE("the announcement made on its own is made after the wait",
          "[bouquetedit]")
{
	/* The box answers a write of the lists as soon as the files are out and
	   numbers the lists again afterwards, so the editor that called this is
	   back on its feet while the box is still working. A reader woken before
	   the wait reads the list in the middle of that numbering. */
	Edit e;
	Watcher watch(&e.fake);

	REQUIRE(channels::announceBouquetsChanged().ok());

	REQUIRE(watch.awaits_at_event.size() == 1);
	REQUIRE(watch.awaits_at_event[0] == 1);
}

TEST_CASE("the saying without the wait reaches the bus and waits for nothing",
          "[bouquetedit]")
{
	/* For the channel list, which wrote the lists out itself on the main loop:
	   nothing of the box's is left to wait for, and a wait there would put the
	   main loop behind the zap the list has just asked for. */
	Edit e;
	Watcher watch(&e.fake);

	channels::publishBouquetsChanged();

	REQUIRE(watch.countOf(EventType::BouquetsChanged) == 1);
	REQUIRE(watch.seen.size() == 1);
	REQUIRE(e.fake.awaits == 0);
	REQUIRE(e.fake.saves == 0);
}

TEST_CASE("the announcement writes nothing of its own", "[bouquetedit]")
{
	/* The caller is a screen that has already written the lists out its own
	   way, and this saying so again would be a second write of two files after
	   every change made at the television. */
	Edit e;
	Watcher watch(&e.fake);

	REQUIRE(channels::announceBouquetsChanged().ok());

	REQUIRE(e.fake.saves == 0);
	REQUIRE(e.fake.reloads == 0);
	REQUIRE(watch.seen.size() == 1);
}

TEST_CASE("a box that cannot be waited for is not announced", "[bouquetedit]")
{
	/* What is left when the wait fails is a box there is nothing to be said
	   about: the change is the caller's and was made, and whether the box is
	   through with it is the one thing this could have found out. */
	Edit e;
	e.fake.await_status = Status::Busy;
	Watcher watch(&e.fake);

	const Result<void> said = channels::announceBouquetsChanged();

	REQUIRE_FALSE(said.ok());
	REQUIRE(said.error().code == ErrorCode::BouquetNotChanged);
	REQUIRE(watch.seen.empty());
}
