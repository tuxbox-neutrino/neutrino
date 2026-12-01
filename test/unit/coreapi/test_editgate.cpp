/*
 * test_editgate.cpp - the bouquets changed by one side at a time
 *
 * Copyright (C) 2026 Tuxbox-Project (bouquet edit gate, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The gate keeps the box's own changes to the bouquets and the writers of the
 * network interfaces apart. These cases drive it directly: who is let in
 * while the other side holds it, and that a holder gives back its own hold
 * and nobody else's. Every case leaves the gate as it found it, idle.
 */

#include "support/catch.hpp"

#include "coreapi/base/editgate.h"

using coreapi::editgate::BoxEdit;
using coreapi::editgate::InterfaceWrite;
using coreapi::editgate::boxEditOpen;

TEST_CASE("a box edit keeps interface writes out", "[editgate]")
{
	REQUIRE_FALSE(boxEditOpen());
	{
		BoxEdit e;
		REQUIRE_FALSE(e.held());
		REQUIRE(e.take());
		REQUIRE(e.held());
		REQUIRE(boxEditOpen());
		{
			InterfaceWrite w;
			CHECK_FALSE(w.admitted());
		}
		e.giveBack();
		CHECK_FALSE(e.held());
	}
	InterfaceWrite w;
	CHECK(w.admitted());
	CHECK_FALSE(boxEditOpen());
}

TEST_CASE("an interface write keeps box edits out", "[editgate]")
{
	BoxEdit e;
	{
		InterfaceWrite w;
		REQUIRE(w.admitted());
		CHECK_FALSE(e.take());
		CHECK_FALSE(e.held());
		CHECK_FALSE(boxEditOpen());
	}
	CHECK(e.take());
}

TEST_CASE("a refused interface write is no writer", "[editgate]")
{
	BoxEdit e;
	REQUIRE(e.take());
	{
		InterfaceWrite w;
		REQUIRE_FALSE(w.admitted());
	}
	e.giveBack();
	// Had the refused write been counted, the box would stay out now.
	CHECK(e.take());
}

TEST_CASE("a box edit gives back only what it holds", "[editgate]")
{
	BoxEdit a, b;
	REQUIRE(a.take());
	REQUIRE(b.take());
	a.giveBack();
	a.giveBack();
	CHECK_FALSE(a.held());
	CHECK(b.held());
	CHECK(boxEditOpen());
	{
		InterfaceWrite w;
		CHECK_FALSE(w.admitted());
	}
	b.giveBack();
	InterfaceWrite w;
	CHECK(w.admitted());
}

TEST_CASE("taking a held box edit again keeps one hold", "[editgate]")
{
	BoxEdit e;
	REQUIRE(e.take());
	REQUIRE(e.take());
	e.giveBack();
	CHECK_FALSE(boxEditOpen());
}

TEST_CASE("a box edit gives back on the way out", "[editgate]")
{
	{
		BoxEdit e;
		REQUIRE(e.take());
	}
	CHECK_FALSE(boxEditOpen());
	InterfaceWrite w;
	CHECK(w.admitted());
}

TEST_CASE("nested interface writes keep the box out until the last ends", "[editgate]")
{
	BoxEdit e;
	{
		InterfaceWrite outer;
		REQUIRE(outer.admitted());
		{
			InterfaceWrite inner;
			REQUIRE(inner.admitted());
		}
		CHECK_FALSE(e.take());
	}
	CHECK(e.take());
}

TEST_CASE("a box hold waiting for the daemon keeps new box edits out, not held ones", "[editgate]")
{
	BoxEdit held;
	REQUIRE(held.take());
	coreapi::editgate::beginSettling();
	CHECK(coreapi::editgate::settlingOpen());
	BoxEdit fresh;
	CHECK_FALSE(fresh.take());
	CHECK(held.take());
	coreapi::editgate::endSettling();
	CHECK_FALSE(coreapi::editgate::settlingOpen());
	CHECK(fresh.take());
}

TEST_CASE("a hold handed over keeps the gate held in between", "[editgate]")
{
	BoxEdit screen;
	REQUIRE(screen.take());
	BoxEdit *kept = new BoxEdit();
	screen.handOver(*kept);
	CHECK_FALSE(screen.held());
	CHECK(kept->held());
	{
		InterfaceWrite w;
		CHECK_FALSE(w.admitted());
	}
	// The screen's own object gives back nothing: the hold is the other one's.
	screen.giveBack();
	CHECK(boxEditOpen());
	delete kept;
	CHECK_FALSE(boxEditOpen());
	InterfaceWrite w;
	CHECK(w.admitted());
}

TEST_CASE("a wait for the daemon asks again until it is answered", "[editgate]")
{
	using coreapi::editgate::Attempt;
	int asked = 0, paused = 0;
	const bool settled = coreapi::editgate::settleWith(
		[&asked]() { return ++asked < 3 ? Attempt::NoAnswer : Attempt::Answered; },
		[&paused]() { paused++; });
	CHECK(settled);
	CHECK(asked == 3);
	CHECK(paused == 2);
}

TEST_CASE("a daemon nobody listens for any more holds nothing to wait for", "[editgate]")
{
	using coreapi::editgate::Attempt;
	int asked = 0;
	CHECK(coreapi::editgate::settleWith([&asked]() { asked++; return Attempt::Gone; }, []() {}));
	CHECK(asked == 1);
}

TEST_CASE("a wait for the daemon stops at the next question once the program closes", "[editgate]")
{
	using coreapi::editgate::Attempt;
	int asked = 0;
	const bool settled = coreapi::editgate::settleWith(
		[&asked]() {
			if (++asked == 2)
				coreapi::editgate::closing();
			return Attempt::NoAnswer;
		},
		[]() {});
	coreapi::editgate::internal::reopenForTests();
	CHECK_FALSE(settled);
	CHECK(asked == 2);
}

TEST_CASE("a closing program lets nobody in and stops waiting", "[editgate]")
{
	using coreapi::editgate::Attempt;
	coreapi::editgate::closing();
	{
		InterfaceWrite w;
		CHECK_FALSE(w.admitted());
		BoxEdit e;
		CHECK_FALSE(e.take());
		int asked = 0;
		CHECK_FALSE(coreapi::editgate::settleWith([&asked]() { asked++; return Attempt::NoAnswer; }, []() {}));
		CHECK(asked == 0);
	}
	coreapi::editgate::internal::reopenForTests();
	InterfaceWrite w;
	CHECK(w.admitted());
}
