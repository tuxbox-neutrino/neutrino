/*
 * test_picturetuner.cpp - the frontend a zap or a PiP of the viewer gets
 *
 * Copyright (C) 2026 Tuxbox-Project (picture tuner, tests)
 *
 * License: GPL-2.0-or-later
 *
 * The box is a model: a few frontends without a common input, a channel that
 * none of them receives yet, and what uses each frontend. Every step of a
 * choice is written down in the order it is asked for.
 */

#include "support/catch.hpp"

#include <zapit/picturetuner.h>

#include <string>
#include <vector>

namespace
{

struct Fe
{
	bool recorded;
	bool pip;
	int lends;
	int others;     // streams of the box's own stream server
	bool sticks;    // a stream on it does not let go

	Fe() : recorded(false), pip(false), lends(0), others(0), sticks(false) {}
};

Fe lent(int n = 1)
{
	Fe fe;
	fe.lends = n;
	return fe;
}

Fe streamed()
{
	Fe fe;
	fe.others = 1;
	return fe;
}

Fe recorded()
{
	Fe fe;
	fe.recorded = true;
	return fe;
}

Fe shownInPip()
{
	Fe fe;
	fe.pip = true;
	return fe;
}

struct Box : public picturetuner::Ops
{
	std::vector<Fe> fes;
	bool all_streams;     // the setting lets every stream end, not the lends only
	bool pip_open;
	int recording_gets;   // what a recording takes as soon as its streams have ended
	int comes_free;       // what its last user has left since the first choice
	std::string steps;

	Box() : all_streams(false), pip_open(true), recording_gets(-1), comes_free(-1) {}

	bool pipOn(const Fe &fe) const { return fe.pip && pip_open; }

	void *firstFree()
	{
		for (size_t i = 0; i < fes.size(); ++i)
			if (!fes[i].recorded && !pipOn(fes[i]) && fes[i].lends + fes[i].others == 0)
				return &fes[i];
		return 0;
	}
	void *choose()
	{
		steps += " choose";
		return firstFree();
	}
	void *closePipAndChoose()
	{
		steps += " close";
		pip_open = false;
		return firstFree();
	}
	bool inTheWay(std::vector<void *> &out)
	{
		steps += " ask";
		out.clear();
		if (comes_free >= 0)
			fes[comes_free] = Fe();
		if (firstFree())
			return true;
		for (size_t i = 0; i < fes.size(); ++i) {
			if (fes[i].recorded || pipOn(fes[i]) || (fes[i].others && !all_streams))
				continue;
			out.push_back(&fes[i]);
			return true;
		}
		return false;
	}
	bool endStreams(const std::vector<void *> &on)
	{
		for (size_t i = 0; i < on.size(); ++i) {
			Fe &fe = *static_cast<Fe *>(on[i]);
			steps += " end" + std::to_string(&fe - &fes[0]);
			if (fe.sticks)
				return false;
			fe.lends = fe.others = 0;
			if (&fe - &fes[0] == recording_gets)
				fe.recorded = true;
		}
		return true;
	}

	int number(void *fe) const { return fe ? (int) (static_cast<Fe *>(fe) - &fes[0]) : -1; }
	int zap(bool may_end_streams) { return number(picturetuner::choose(*this, true, may_end_streams)); }
};

} // namespace

TEST_CASE("a free frontend costs no stream and no PiP", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(lent());
	box.fes.push_back(shownInPip());
	box.fes.push_back(Fe());
	CHECK(box.zap(true) == 2);
	CHECK(box.steps == " choose");
	CHECK(box.pip_open);
	CHECK(box.fes[0].lends == 1);
}

TEST_CASE("a lent tuner comes back for the picture", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(lent(2));
	CHECK(box.zap(true) == 0);
	CHECK(box.steps == " choose ask end0 choose");

	// Not where the setting keeps the lends: as before, only a PiP goes.
	Box kept;
	kept.fes.push_back(lent());
	CHECK(kept.zap(false) == -1);
	CHECK(kept.steps == " choose close");
	CHECK(kept.fes[0].lends == 1);
}

TEST_CASE("a PiP stays where a lent tuner is enough", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(shownInPip());
	box.fes.push_back(lent());
	CHECK(box.zap(true) == 1);
	CHECK(box.pip_open);
	CHECK(box.steps == " choose ask end1 choose");
}

TEST_CASE("a PiP goes where no stream may end", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(shownInPip());
	box.fes.push_back(streamed());
	CHECK(box.zap(true) == 0);
	CHECK_FALSE(box.pip_open);
	CHECK(box.fes[1].others == 1);
	CHECK(box.steps == " choose ask close");

	Box all;
	all.all_streams = true;
	all.fes.push_back(shownInPip());
	all.fes.push_back(streamed());
	CHECK(all.zap(true) == 1);
	CHECK(all.pip_open);
}

TEST_CASE("streams on the frontend of the PiP end after it", "[zapit][picturetuner]")
{
	Box box;
	Fe both = shownInPip();
	both.lends = 1;
	box.fes.push_back(recorded());
	box.fes.push_back(both);
	CHECK(box.zap(true) == 1);
	CHECK_FALSE(box.pip_open);
	CHECK(box.steps == " choose ask close ask end1 choose");

	// The PiP that stays keeps its frontend, and the stream on it as well.
	Box beside;
	beside.fes.push_back(both);
	CHECK(picturetuner::choose(beside, false, true) == 0);
	CHECK(beside.pip_open);
	CHECK(beside.fes[0].lends == 1);
	CHECK(beside.steps == " choose ask");
}

TEST_CASE("nothing ends where it would not help", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(recorded());
	CHECK(box.zap(true) == -1);
	CHECK(box.steps == " choose ask close ask");
}

TEST_CASE("a frontend that has come free ends no stream", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(lent());
	box.fes.push_back(lent());
	box.comes_free = 1;
	CHECK(box.zap(true) == 1);
	CHECK(box.fes[0].lends == 1);
	CHECK(box.steps == " choose ask choose");
}

TEST_CASE("a stream that does not let go is waited for once", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(lent());
	box.fes[0].sticks = true;
	CHECK(box.zap(true) == -1);
	CHECK(box.steps == " choose ask end0 close");

	// The PiP's frontend is still to be had.
	Box pip;
	pip.fes.push_back(lent());
	pip.fes[0].sticks = true;
	pip.fes.push_back(shownInPip());
	CHECK(pip.zap(true) == 1);
	CHECK(pip.steps == " choose ask end0 close");
}

TEST_CASE("a recording may get the frontend first", "[zapit][picturetuner]")
{
	Box box;
	box.fes.push_back(lent());
	box.recording_gets = 0;
	CHECK(box.zap(true) == -1);
	CHECK(box.steps == " choose ask end0 choose close ask");
}

TEST_CASE("the setting says which streams give way", "[zapit][picturetuner]")
{
	using namespace picturetuner;
	CHECK(endsBy(0) == Nothing);
	CHECK(endsBy(1) == Lends);
	CHECK(endsBy(2) == Streams);
	CHECK(endsBy(3) == Nothing);
	CHECK(endsBy(-1) == Nothing);
}
