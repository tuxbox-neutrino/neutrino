/*
 * main.cpp - test runner entry point
 *
 * Copyright (C) 2026 NI-Team
 * Copyright (C) 2026 Tuxbox-Project (additions)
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

#include <config.h>

#define CATCH_CONFIG_RUNNER
#include "catch.hpp"

#include "answers.h"
#include "counts.h"

#include "coreapi/settings/choicesources.h"
#include "httpd/carry.h"
#include "httpd/livestream.h"

#include <cstdio>
#include <stdlib.h>
#include <unistd.h>

/* support/counts.txt, with counts-mcp.txt for --enable-mcp, holds what a generic
   build with configure's defaults measures. A build for another box type links
   settings rows of its own, and so does a build with any switch below, so such a
   build measures something else and compares neither its counts nor its answers. */
#if !defined(HAVE_GENERIC_HARDWARE) || \
    defined(ENABLE_GRAPHLCD) || defined(ENABLE_LCD4LINUX) || defined(ENABLE_LCD) || \
    defined(ENABLE_PIP) || defined(ENABLE_PKG_MANAGEMENT) || defined(ENABLE_WEATHER_KEY_MANAGE)
static const bool kCountsDescribeThisBuild = false;
#else
static const bool kCountsDescribeThisBuild = true;
#endif

/* Whether a run picked cases or sections out rather than running the suite, so
   that its counts are not the suite's. A run given exclusions alone picks nothing
   out where the caller says so (--compare-after-exclusions). What it was given
   must then be one filter, since a comma starts another that lets cases in beside
   the first, and that filter must let through two names with no character in
   common and no tag: a tag the caller asks for lets neither through, and a name
   the caller asks for at most one, unless it is nothing but "*", which picks
   nothing out. */
static bool pickedOut(Catch::Session &session, bool only_exclusions)
{
	const Catch::ConfigData &data = session.configData();
	if (!data.sectionsToRun.empty())
		return true;
	if (data.testsOrTags.empty())
		return false;
	if (!only_exclusions)
		return true;
	Catch::Config &config = session.config();
	const Catch::TestSpec &spec = config.testSpec();
	if (spec.matchesByFilter(std::vector<Catch::TestCase>(), config).size() != 1)
		return true;
	const char *const unnamed[] = { "no case of the suite is called this", "0" };
	for (const char *name : unnamed)
	{
		const Catch::TestCaseInfo probe(name, "", "", std::vector<std::string>(),
		                                CATCH_INTERNAL_LINEINFO);
		if (!spec.matches(probe))
			return true;
	}
	return false;
}

/* The runner is written out rather than taken from the header, because what
   each case compared is only whole once every case has run and Catch promises
   nothing about which case runs last. */
int main(int argc, char *argv[])
{
	Catch::Session session;

	/* support/run-tests.sh names the cases this build cannot pass and nothing else,
	   so what runs is the suite as far as this build can run it, and its counts and
	   answers are compared as a whole run's are. A run that picks cases out stays a
	   selection, with this option or without it (pickedOut). */
	bool compare_after_exclusions = false;
	session.cli(session.cli() |
	            Catch::clara::Opt(compare_after_exclusions)["--compare-after-exclusions"]
	            ("compare the coverage counts and the answers although cases are named, "
	             "for a run that only leaves cases out"));

	const int bad = session.applyCommandLine(argc, argv);
	if (bad != 0)
		return bad;

	/* What a text setting offers is read from the box's places, and the suite
	   answers the same whatever the host it runs on has installed there: every
	   case reads them from an empty directory, and a case that wants a list
	   makes its own. */
	char empty[] = "/tmp/coreapi-unit-XXXXXX";
	if (mkdtemp(empty) == NULL)
	{
		std::perror("no empty directory for the lists of the box");
		return 1;
	}
	coreapi::internal::setChoicePlaceForTest(empty);

	/* A browser stream runs the box's converter against the box's own
	   streaming port on this machine, and the machine running the suite may
	   be running a box of its own there, with a tuner. Every case runs a
	   program that is not there, so nothing a case asks for can reach that
	   port; a case that wants a program to run names its own and puts this
	   back. */
	httpd::livestream::setConverterForTest("/nonexistent/converter-not-run-by-the-suite");

	watchAnswers();
	const int failed = session.run();
	rmdir(empty);
	/* A carried answer runs on a thread of its own and notes what it answers
	   from there; every one has ended before the notes are read, and before
	   the process tears down what they use. */
	httpd::carry::drainForTest();

	// A run given a name, a tag or a section to pick out is not the whole suite,
	// so the counts of it are not the suite's counts and nothing is compared.
	if (pickedOut(session, compare_after_exclusions))
	{
		std::fprintf(stderr, "coverage counts not compared: this run was a selection\n");
		return failed;
	}
	if (!kCountsDescribeThisBuild)
	{
		std::fprintf(stderr, "coverage counts not compared: this build links settings rows "
		             "that support/counts.txt does not describe\n");
		return failed;
	}

	/* After a failure the comparison still says which numbers moved, because a
	   case that stopped comparing is often what a failure did, but it does not
	   decide the answer: the run has already failed for a reason somebody is
	   about to read and a count a case never reached is unknown and not fallen. */
	const bool answered = answersAgree(COREAPI_ANSWERS_ACTUAL);
#ifdef COREAPI_COUNTS_OVERLAY
	const char *overlay = COREAPI_COUNTS_OVERLAY;
#else
	const char *overlay = NULL;
#endif
	const bool agree = coverageCountsAgree(COREAPI_COUNTS_FILE, overlay, COREAPI_COUNTS_ACTUAL, failed == 0);
	if (failed != 0)
		return failed;
	return (agree && answered) ? 0 : 1;
}
