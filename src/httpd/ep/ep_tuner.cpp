/*
 * ep_tuner.cpp - routes for signal and frontends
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

#include "httpd/endpoints.h"

#include "httpd/endpoint.h"
#include "httpd/http.h"
#include "httpd/json.h"
#include "httpd/schema.h"
#include "httpd/status.h"

#include "coreapi/base/errors.h"
#include "coreapi/base/result.h"
#include "coreapi/tuner.h"
#include "coreapi/base/types.h"

#include <cstddef>
#include <utility>

namespace httpd
{

namespace
{

// What a tuner measures, the same in the live reading and in each tuner of
// the list.
#define HTTPD_SIGNAL_READINGS \
	HTTPD_MEMBER("strength", FieldType::UInt, "how strong the signal is, a raw reading out of full_scale below"), \
	HTTPD_MEMBER("snr", FieldType::UInt, \
		"how far the signal stands above the noise, a raw reading out of full_scale below"), \
	HTTPD_MEMBER("full_scale", FieldType::UInt, \
		"what the 2 readings above are out of, currently 65535 (16 bits), so a reader wanting a percentage has both halves of the division"), \
	HTTPD_MEMBER("bit_error_rate", FieldType::UInt, \
		"how many bits arrived wrong, as a count the tuner keeps and not a reading out of a range, so nothing divides it"), \
	HTTPD_MEMBER("locked", FieldType::Bool, \
		"whether the tuner has a signal it can decode, which is what tells a weak signal from none at all")

const FieldDesc kSignalFields[] = {
	HTTPD_MEMBER("adapter", FieldType::Int, "which DVB adapter number the tuner that answered is on"),
	HTTPD_MEMBER("number", FieldType::Int,
		"which tuner of that adapter it is, the pair being what names one"),
	HTTPD_SIGNAL_READINGS,
};

const Schema kSignalSchema = { "signal", HTTPD_FIELDS(kSignalFields) };

const FieldDesc kReadingFields[] = { HTTPD_SIGNAL_READINGS };

const Schema kReadingSchema = { "signal-reading", HTTPD_FIELDS(kReadingFields) };

#undef HTTPD_SIGNAL_READINGS

const FieldDesc kFrontendFields[] = {
	HTTPD_MEMBER("adapter", FieldType::Int, "which DVB adapter number this tuner is on"),
	HTTPD_MEMBER("number", FieldType::Int,
		"which tuner of that adapter it is, the pair being what names one"),
	HTTPD_MEMBER("name", FieldType::String,
		"what the driver calls it, which is the only name a tuner has"),
	HTTPD_MEMBER("satellite", FieldType::Bool, "whether this tuner can receive from a satellite dish"),
	HTTPD_MEMBER("cable", FieldType::Bool, "whether this tuner can receive from a cable connection"),
	HTTPD_MEMBER("terrestrial", FieldType::Bool, "whether this tuner can receive from a terrestrial aerial"),
	HTTPD_MEMBER("in_use", FieldType::Bool,
		"whether something is holding it, which on a box with 2 tuners is what a recording looks like"),
	HTTPD_MEMBER("live", FieldType::Bool,
		"whether the live picture is coming from this one, which nothing does while a stream or a recording is what plays"),
	HTTPD_MEMBER("measured", FieldType::Bool,
		"whether `signal` was read, which it is for a tuner that is receiving: the one the live picture comes from (`live` true) and one in use, for example by a recording. An idle tuner is not asked, having nothing to measure"),
	HTTPD_OBJECT("signal", &kReadingSchema,
		"what this tuner measures, as `GET /api/v1/tuner/signal` answers it for the live one, and all zero while `measured` is false"),
};

const Schema kFrontendSchema = { "frontend", HTTPD_FIELDS(kFrontendFields) };

const FieldDesc kFrontendListFields[] = {
	HTTPD_LIST_OF("items", &kFrontendSchema,
		"every tuner this box has, in the order the box found them, and empty for a box with none"),
};

const Schema kFrontendListSchema = { "frontend-list", HTTPD_FIELDS(kFrontendListFields) };

// The readings of one tuner, the same in the live reading and in the list.
void appendReadings(Json &j, const coreapi::SignalInfo &sig)
{
	j.key("strength");
	j.value((unsigned long) sig.strength);
	j.key("snr");
	j.value((unsigned long) sig.snr);
	j.key("full_scale");
	j.value((unsigned long) sig.full_scale);
	j.key("bit_error_rate");
	j.value((unsigned long) sig.bit_error_rate);
	j.key("locked");
	j.value(sig.locked);
}

Response liveSignal(const Request &)
{
	coreapi::Result<coreapi::SignalInfo> got = coreapi::tuner::live();
	if (!got.ok())
		return problemFor(got.error());

	const coreapi::SignalInfo sig = std::move(got).value();

	Response out = okJson();
	Json j(out.body, 160);
	j.beginObject();
	j.key("adapter");
	j.value((long) sig.adapter);
	j.key("number");
	j.value((long) sig.number);
	/* The readings as the tuner reported them, and the scale beside them. The copied
	   control API turns the same two into a percentage before it sends them, which
	   loses the reading; a caller that wants that percentage has what it needs to work
	   it out. */
	appendReadings(j, sig);
	j.endObject();
	return out;
}

Response listFrontends(const Request &)
{
	coreapi::Result<coreapi::FrontendList> got = coreapi::tuner::frontends();
	if (!got.ok())
		return problemFor(got.error());

	const coreapi::FrontendList all = std::move(got).value();

	Response out = okJson();
	Json j(out.body, 32 + 320 * all.size());
	j.beginObject();
	j.key("items");
	j.beginArray();
	for (size_t i = 0; i < all.size(); ++i)
	{
		j.beginObject();
		// The pair the box names a tuner by and never where it sits in this
		// answer, for the reason every list here carries an identifier.
		j.key("adapter");
		j.value((long) all[i].adapter);
		j.key("number");
		j.value((long) all[i].number);
		j.key("name");
		j.value(all[i].name);
		j.key("satellite");
		j.value(all[i].satellite);
		j.key("cable");
		j.value(all[i].cable);
		j.key("terrestrial");
		j.value(all[i].terrestrial);
		j.key("in_use");
		j.value(all[i].in_use);
		j.key("live");
		j.value(all[i].live);
		j.key("measured");
		j.value(all[i].measured);
		j.key("signal");
		j.beginObject();
		appendReadings(j, all[i].signal);
		j.endObject();
		j.endObject();
	}
	j.endArray();
	j.endObject();
	return out;
}

/* The tuner stack down and up again, and the running channel tuned again after
   it. Nothing comes back but the code: the answer to what the reset came to is
   the reading beside it, and a document written here saying the box had been
   asked would be a second and staler statement of what that read answers.

   No content and not accepted, because this is not a message handed to a queue:
   the channel daemon is told and answers, and by the time this line is reached
   it has taken all three parts of it. */
Response resetTuner(const Request &)
{
	coreapi::Result<void> done = coreapi::tuner::reset();
	if (!done.ok())
		return problemFor(done.error());
	return noContent();
}

const RouteRefusal kLiveSignalRefusals[] = {
	HTTPD_REFUSES(NotSupported, NoTuner,
		"no tuner is carrying a picture"),
};

const RouteRefusal kListFrontendsRefusals[] = {
	HTTPD_REFUSES(Internal, FrontendListUnavailable,
		"the tuners of this box could not be read"),
};

const RouteRefusal kResetTunerRefusals[] = {
	HTTPD_REFUSES(Internal, TunerNotReset,
		"the box did not put its tuners through a reset"),
};

const Endpoint kTunerEndpoints[] = {
	{ Method::Get, "/api/v1/tuner/signal", AuthLevel::Read,
	  "what the tuner carrying the picture is measuring", "Reads the raw signal "
	  "strength, signal to noise ratio and bit error rate of the tuner that is "
	  "currently feeding the live picture, plus the full scale value the first 2 "
	  "readings are taken against and whether the tuner has a usable lock. The "
	  "values are not percentages: divide `strength` or `snr` by `full_scale` to "
	  "get one.\n\n"
	  "**Refusals:**\n"
	  "- `409 no-tuner`: no tuner is currently feeding the live picture, "
	  "because the box is in neither TV nor radio mode: it is in standby, plays "
	  "a stream or a recording, or uses another source such as the AV input.\n"
	  "- `501 no-tuner`: no tuner is assigned to the live picture, because the "
	  "box has no tuner it could open.",
	  NULL, 0, &kSignalSchema, &liveSignal, false,
	  Answers200, HTTPD_REFUSALS(kLiveSignalRefusals) },
	{ Method::Get, "/api/v1/tuner/frontends", AuthLevel::Read,
	  "every tuner this box has and what each of them is doing", "Lists every "
	  "tuner the box found while it started, with what it can receive, whether "
	  "something currently holds it (for example a recording) and whether it is "
	  "the one feeding the live picture, and for a tuner that is receiving, what "
	  "it measures, as raw readings like those of `GET /api/v1/tuner/signal`. A "
	  "box with no tuner at all answers with an empty list rather than with a "
	  "refusal. While the box plays a stream or a recording instead of a live "
	  "channel, every tuner answers `live: false`, even the one last tuned to.\n\n"
	  "**Related:** `GET /api/v1/tuner/signal`.",
	  NULL, 0, &kFrontendListSchema, &listFrontends, false,
	  Answers200, HTTPD_REFUSALS(kListFrontendsRefusals) },
	/* System, where the reload of the channel lists beside it is Write, and the
	   difference is what each of them touches. That one rewrites what the box
	   holds in memory and leaves the picture where it is; this one drives the
	   channel daemon's own standby, which is the mechanism
	   POST /api/v1/system/standby is System for, and every live viewer and
	   every stream this box is serving loses its picture while it runs. The
	   copied surface asked for the same thing through its command runner, which
	   is System there too.

	   What that is worth is a token: the one account this box has reaches
	   System by signing in either way, so the level is what keeps a token given
	   out for reading and writing from being able to take the picture off. */
	{ Method::Post, "/api/v1/tuner/reset", AuthLevel::System,
	  "puts the tuners down and up again and tunes the running channel afresh, for a picture that has gone while the box carried on",
	  "Puts the channel daemon into standby and immediately out of it again, "
	  "which closes and reopens every frontend unless one of them is held, by a "
	  "recording for example, then tunes the channel that was "
	  "last playing once more. `204` means the channel daemon accepted the "
	  "retune; it does not mean the picture is back, which is what "
	  "`GET /api/v1/tuner/signal` says.\n\n"
	  "**Preconditions:** none are checked. It is meant for a box that is on: in "
	  "standby it brings the channel daemon's tuners up while the box itself "
	  "stays in standby, so check `GET /api/v1/system/standby` first.\n\n"
	  "**Side effects:** every live viewer and every stream this box is serving "
	  "loses its picture while the frontends are closed, because this holds the "
	  "channel daemon's own standby and not only the tuner this client happens "
	  "to be watching.\n\n"
	  "**Refusals:**\n"
	  "- `500 tuner-not-reset`: the retune could not be sent to the channel daemon.\n\n"
	  "**Related:** `GET /api/v1/tuner/signal`.",
	  NULL, 0, NULL, &resetTuner, false,
	  Answers204, HTTPD_REFUSALS(kResetTunerRefusals) },
};

const ToolFlag kTunerTools[] = {
	HTTPD_TOOL_AS(Method::Get, "/api/v1/tuner/signal", "signal_quality",
		"What the tuner carrying the picture measures: signal strength, quality and error rate."),
	HTTPD_TOOL_AS(Method::Get, "/api/v1/tuner/frontends", "list_tuners",
		"The box's tuners: what kind each one is and what it is doing now."),
};

} // namespace

extern const RouteTable tunerTable = {
	HTTPD_TABLE_WITH_TOOLS("tuner", kTunerEndpoints, kTunerTools)
};

} // namespace httpd
