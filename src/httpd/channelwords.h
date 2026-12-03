/*
 * channelwords.h - the words a channel answer gives the box's pre-lock rule
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * The channel list and the switch of a channel answer pin_on_switch and pin_reason in the
 * same words. The sets of those words are written out in each file that states them,
 * where the build's check of answer sets reads them.
 */

#ifndef HTTPD_CHANNELWORDS_H
#define HTTPD_CHANNELWORDS_H

#include "coreapi/base/types.h"

namespace httpd
{

// NULL where the rule is not known; the member is left out there and never written with it.
const char *pinOnSwitchName(coreapi::PinOnSwitch p);

// NULL where the rule is not known, as for pinOnSwitchName.
const char *pinReasonName(coreapi::PinReason r);

/* Whether a channel answer carries pin_on_switch, and pin_reason with it. Both or neither:
   the rule sets the two together. */
bool pinRuleAnswered(const coreapi::ChannelInfo &c);

} // namespace httpd

#endif
