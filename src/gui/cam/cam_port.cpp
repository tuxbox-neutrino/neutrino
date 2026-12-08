/*
 * cam_port.cpp - the way to the CI modules and smartcard slots
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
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
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include "cam_port.h"

#include <string.h>

#include <mmi.h>
#include <ca_hal.h>

#include "cam_text.h"
#ifdef ENABLE_TESTING
#include "cam_sim.h"
#endif

namespace
{

CA_SLOT_TYPE typeOf(cammmi::SlotId slot)
{
	return slot.kind == cammmi::Smartcard ? CA_SLOT_TYPE_SMARTCARD : CA_SLOT_TYPE_CI;
}

/* The longest name a CA implementation writes: libstb-hal copies up to 512
   bytes without asking for the size of the target. */
const size_t kNameSize = 512;

} // namespace

CCamPort *CCamPort::getInstance()
{
	static CCamPort *port = NULL;
	if (!port)
	{
#ifdef ENABLE_TESTING
		port = createCamSim();
#endif
		if (!port)
			port = new CCamPort();
	}
	return port;
}

int CCamPort::slots(cammmi::SlotKind kind)
{
	cCA *ca = cCA::GetInstance();
	if (!ca)
		return 0;
	const int n = kind == cammmi::Smartcard ? ca->GetNumberSmartCardSlots() : ca->GetNumberCISlots();
	if (n < 0)
		return 0;
	return n > cammmi::kSlots ? cammmi::kSlots : n;
}

bool CCamPort::present(cammmi::SlotId slot)
{
	cCA *ca = cCA::GetInstance();
	if (!ca || slot.nr < 0 || slot.nr >= slots(slot.kind))
		return false;
	return ca->ModulePresent(typeOf(slot), slot.nr);
}

std::string CCamPort::name(cammmi::SlotId slot)
{
	cCA *ca = cCA::GetInstance();
	if (!ca || slot.nr < 0 || slot.nr >= slots(slot.kind))
		return std::string();

	char buf[kNameSize + 1];
	memset(buf, 0, sizeof(buf));
	ca->ModuleName(typeOf(slot), slot.nr, buf);
	buf[kNameSize] = 0;
	return camtext::joined(camtext::lines(buf, strlen(buf)), " ");
}

void CCamPort::reset(cammmi::SlotId slot)
{
	if (!present(slot))
		return;
	resetModule(slot);
	if (listener_)
		listener_->onModuleReset(slot);
}

void CCamPort::resetModule(cammmi::SlotId slot)
{
	cCA::GetInstance()->ModuleReset(typeOf(slot), slot.nr);
}

void CCamPort::enter(cammmi::SlotId slot)
{
	if (cCA *ca = cCA::GetInstance())
		ca->MenuEnter(typeOf(slot), slot.nr);
}

void CCamPort::answer(cammmi::SlotId slot, int entry)
{
	if (cCA *ca = cCA::GetInstance())
		ca->MenuAnswer(typeOf(slot), slot.nr, entry);
}

void CCamPort::input(cammmi::SlotId slot, const std::string &text)
{
	if (cCA *ca = cCA::GetInstance())
		ca->InputAnswer(typeOf(slot), slot.nr, (unsigned char *) text.c_str(), (int) text.length());
}

/* An answer of no length is what every cancelled enquiry has been
   answered with; a module reads it as no input. */
void CCamPort::inputCancel(cammmi::SlotId slot)
{
	unsigned char none[1] = { 0 };
	if (cCA *ca = cCA::GetInstance())
		ca->InputAnswer(typeOf(slot), slot.nr, none, 0);
}

void CCamPort::close(cammmi::SlotId slot)
{
	if (cCA *ca = cCA::GetInstance())
		ca->MenuClose(typeOf(slot), slot.nr);
}

void CCamPort::windowEvent(const char * /*what*/, const std::string & /*title*/, int /*lines*/)
{
}
