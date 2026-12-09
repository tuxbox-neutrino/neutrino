/*
 * cam_mmi.cpp - the dialog with a CI module, without the screen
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

#include "cam_mmi.h"

namespace cammmi
{

CCamMmi::Model::Model()
	: state(Idle), by_user(false), has_screen(false), enquiry_id(0), deadline(0), close_seen(false),
	  late_until(0), pin_since(0), pin_count(0), plugged(Unknown), arrival(0)
{
}

CCamMmi::CCamMmi(Settings &settings)
	: settings_(settings), owner_(-1), arrivals_(0), enquiries_(0), standby_(false), note_shown_(false),
	  note_(Inserted), note_index_(0), end_(NotEnded), generation_(0)
{
}

int CCamMmi::indexOf(SlotId slot)
{
	if (slot.nr < 0 || slot.nr >= kSlots)
		return -1;
	if (slot.kind != CI && slot.kind != Smartcard)
		return -1;
	return (slot.kind == Smartcard ? kSlots : 0) + slot.nr;
}

SlotId CCamMmi::slotOf(int index)
{
	return SlotId(index >= kSlots ? Smartcard : CI, index % kSlots);
}

bool CCamMmi::wantsWindow(const Model &m)
{
	return m.state != Idle && m.state != Hidden;
}

void CCamMmi::order(Order::Kind kind, int index, int entry, const std::string &text)
{
	orders_.push_back(Order(kind, slotOf(index), entry, text));
}

/* The window goes to who asks first. A notice gives way to a dialog. */
void CCamMmi::claim(int index)
{
	if (owner_ == index)
		return;
	if (owner_ < 0)
	{
		owner_ = index;
		note_shown_ = false;
		return;
	}
	if (!models_[index].arrival)
		models_[index].arrival = ++arrivals_;
}

void CCamMmi::release(int index, End how)
{
	models_[index].arrival = 0;
	if (owner_ != index)
		return;

	owner_ = -1;
	if (how > end_)
		end_ = how;

	int next = -1;
	for (int i = 0; i < 2 * kSlots; i++)
	{
		const Model &m = models_[i];
		if (wantsWindow(m) && m.arrival && (next < 0 || m.arrival < models_[next].arrival))
			next = i;
	}
	if (next >= 0)
	{
		owner_ = next;
		models_[next].arrival = 0;
		note_shown_ = false;
	}
}

/* The dialog is over. A mark for a late screen outlives it. */
void CCamMmi::finish(int index, End how)
{
	Model &m = models_[index];
	const bool shown = owner_ == index;
	m.state = Idle;
	m.by_user = false;
	m.has_screen = false;
	m.screen = Screen();
	m.deadline = 0;
	m.close_seen = false;
	release(index, how);
	if (shown)
		generation_++;
}

/* A dialog of the module leaves the screen and goes on at the module. */
void CCamMmi::hide(int index)
{
	Model &m = models_[index];
	const bool shown = owner_ == index;
	m.state = Hidden;
	m.has_screen = false;
	m.screen = Screen();
	m.deadline = 0;
	release(index, Ended);
	if (shown)
		generation_++;
}

/* The first screen or enquiry after a dialog that ended while the module
   still owed an answer belongs to that dialog. Whether it came in time or
   not, the mark is used up. */
bool CCamMmi::takeLate(Model &m, msec_t now)
{
	if (!m.late_until)
		return false;
	const bool late = now < m.late_until;
	m.late_until = 0;
	return late;
}

/* The option to save the PIN and the PIN saved belong to a CI slot. A
   smartcard has its own PIN: its enquiries never take the saved one and
   follow the other rules for enquiries. */
bool CCamMmi::keepsPin(SlotId slot) const
{
	return slot.kind == CI && settings_.savePin(slot.nr);
}

/* A module that asks again and again is not fed the saved PIN forever. */
bool CCamMmi::pinMayAnswer(Model &m, msec_t now)
{
	if (!m.pin_count || now - m.pin_since >= kPinRepeatTime)
	{
		m.pin_since = now;
		m.pin_count = 1;
		return true;
	}
	if (m.pin_count >= kPinRepeats)
	{
		m.pin_count = 0;
		return false;
	}
	m.pin_count++;
	return true;
}

void CCamMmi::note(Notice what, int index, const std::string &name)
{
	if (standby_ || owner_ >= 0)
		return;
	note_shown_ = true;
	note_ = what;
	note_index_ = index;
	note_name_ = name;
	generation_++;
}

void CCamMmi::onScreen(SlotId slot, const Screen &screen, msec_t now)
{
	const int i = indexOf(slot);
	if (i < 0)
		return;
	Model &m = models_[i];

	if (m.state == Idle && takeLate(m, now))
		return;

	if (m.state == Idle || m.state == Hidden)
		m.by_user = false;

	/* what the module shows by itself may be kept from the screen */
	if (!m.by_user && (standby_ || settings_.ignoreMessages(slot.nr)))
	{
		if (m.state == Idle || m.state == Hidden)
			m.state = Hidden;
		else
			hide(i);
		return;
	}

	m.screen = screen;
	m.has_screen = true;
	m.state = Showing;
	m.deadline = 0;
	m.close_seen = false;
	claim(i);
	if (owner_ == i)
		generation_++;
}

void CCamMmi::onEnquiry(SlotId slot, const Enquiry &enquiry, msec_t now)
{
	const int i = indexOf(slot);
	if (i < 0)
		return;
	Model &m = models_[i];

	if (m.state == Idle && takeLate(m, now))
		return;

	if (m.state == Idle)
		m.by_user = false;
	m.deadline = 0;
	m.close_seen = false;

	/* The saved PIN answers only what a module asks by itself. In a
	   dialog the user opened, the user is there to type it, and with
	   the switch on what is typed becomes the saved PIN. */
	if (!m.by_user && keepsPin(slot) && enquiry.blind && enquiry.length != kLengthUnknown)
	{
		const std::string pin = settings_.pin(slot.nr);
		if (!pin.empty() && (int) pin.length() == enquiry.length)
		{
			if (pinMayAnswer(m, now))
			{
				order(Order::Input, i, 0, pin);
				answered(i, true, now);
				return;
			}
			settings_.setPin(slot.nr, std::string());
		}
	}

	if (standby_)
	{
		order(Order::InputCancel, i);
		answered(i, false, now);
		return;
	}

	m.enquiry = enquiry;
	m.enquiry_id = ++enquiries_;
	m.state = Asking;
	claim(i);
	if (owner_ == i)
		generation_++;
}

/* After the answer to an enquiry a dialog of the module is over: the
   module goes on by itself. In a dialog of the user it is to show what
   comes next. */
void CCamMmi::answered(int index, bool sent, msec_t now)
{
	Model &m = models_[index];

	if (!m.by_user)
	{
		finish(index, Ended);
		return;
	}
	m.state = sent ? Waiting : WaitingQuiet;
	m.deadline = now + (sent ? kAnswerTime : kQuietTime);
	claim(index);
	generation_++;
}

void CCamMmi::onClose(SlotId slot, msec_t now)
{
	const int i = indexOf(slot);
	if (i < 0)
		return;
	Model &m = models_[i];

	switch (m.state)
	{
		case Idle:
		case Closing:
			break;
		case Hidden:
			m.state = Idle;
			break;
		case Entering:
			/* the menu may still follow, but not for long */
			m.close_seen = true;
			if (m.deadline > now + kCloseOnEnterTime)
				m.deadline = now + kCloseOnEnterTime;
			break;
		case Asking:
			/* no screen stands that could stay */
			finish(i, Ended);
			break;
		case Showing:
		case Waiting:
		case WaitingQuiet:
			if (owner_ != i)
			{
				/* it was never shown */
				finish(i, Ended);
				break;
			}
			m.state = Closing;
			m.deadline = now + kLingerTime;
			generation_++;
			break;
	}
}

void CCamMmi::onReset(SlotId slot, msec_t /*now*/)
{
	const int i = indexOf(slot);
	if (i < 0)
		return;
	Model &m = models_[i];

	m.late_until = 0;
	if (m.state != Idle)
		finish(i, Ended);
}

void CCamMmi::onNotice(SlotId slot, Notice what, const std::string &name, msec_t now)
{
	const int i = indexOf(slot);
	if (i < 0 || what == NoAnswer)
		return;
	Model &m = models_[i];

	if (what == Inserted)
		m.plugged = Present;
	else if (what == Removed)
		m.plugged = Empty;

	/* a module may show a screen before it reports ready */
	if (what != Ready)
		onReset(slot, now);

	if (what == Failed && settings_.ignoreMessages(slot.nr))
		return;
	note(what, i, name);
}

bool CCamMmi::open(SlotId slot, msec_t now)
{
	const int i = indexOf(slot);
	if (i < 0 || owner_ >= 0 || standby_)
		return false;
	Model &m = models_[i];

	if (m.state == Hidden)
		order(Order::Close, i);
	else if (m.state != Idle)
		return false;

	m.late_until = 0;
	m.by_user = true;
	m.has_screen = false;
	m.screen = Screen();
	m.close_seen = false;
	m.state = Entering;
	m.deadline = now + kAnswerTime;
	order(Order::Enter, i);
	claim(i);
	generation_++;
	return true;
}

void CCamMmi::choose(int entry, msec_t now)
{
	if (owner_ < 0)
		return;
	Model &m = models_[owner_];

	if (m.state != Showing || !m.screen.hasChoice() || entry < 1 || entry > (int) m.screen.items.size())
		return;

	order(Order::Answer, owner_, entry);
	/* a dialog of the module is not held to an answer */
	m.state = m.by_user ? Waiting : WaitingQuiet;
	m.deadline = now + (m.by_user ? kAnswerTime : kQuietTime);
	generation_++;
}

void CCamMmi::back(msec_t now)
{
	if (owner_ < 0)
		return;
	Model &m = models_[owner_];

	if (m.state != Showing)
		return;

	order(Order::Answer, owner_, 0);
	m.state = WaitingQuiet;
	m.deadline = now + kQuietTime;
	generation_++;
}

void CCamMmi::quit(bool all_menus, msec_t now)
{
	if (owner_ < 0)
		return;
	const int i = owner_;
	Model &m = models_[i];
	/* no menu was open for a dialog the module began */
	const End how = (all_menus && m.by_user) ? EndedAllMenus : Ended;

	switch (m.state)
	{
		case Showing:
			order(Order::Close, i);
			finish(i, how);
			break;
		case Entering:
		case Waiting:
		case WaitingQuiet:
			/* the module may still answer what was asked before */
			order(Order::Close, i);
			m.late_until = now + kLateTime;
			finish(i, how);
			break;
		case Closing:
			/* the module has closed already */
			finish(i, how);
			break;
		default:
			break;
	}
}

bool CCamMmi::otherKey(msec_t /*now*/)
{
	if (owner_ < 0)
		return false;
	const Model &m = models_[owner_];

	if (m.by_user || m.state != Showing || m.screen.hasChoice())
		return false;

	hide(owner_);
	return true;
}

void CCamMmi::displayTimeout(msec_t /*now*/)
{
	if (owner_ < 0)
	{
		if (note_shown_)
		{
			note_shown_ = false;
			generation_++;
		}
		return;
	}
	const int i = owner_;
	Model &m = models_[i];

	/* the time rests while the module is to answer */
	if (m.state != Showing)
		return;

	if (m.by_user)
	{
		order(Order::Close, i);
		finish(i, EndedAllMenus);
	}
	else
		hide(i);
}

void CCamMmi::abortModel(int index, msec_t now)
{
	Model &m = models_[index];

	switch (m.state)
	{
		case Closing:
			/* the module has closed already */
			finish(index, m.by_user ? EndedAllMenus : Ended);
			break;
		case Asking:
			order(Order::InputCancel, index);
			if (m.by_user)
			{
				order(Order::Close, index);
				m.late_until = now + kLateTime;
				finish(index, EndedAllMenus);
			}
			else
				finish(index, Ended);
			break;
		case Entering:
		case Showing:
		case Waiting:
		case WaitingQuiet:
			if (m.by_user)
			{
				order(Order::Close, index);
				if (m.state != Showing)
					m.late_until = now + kLateTime;
				finish(index, EndedAllMenus);
			}
			else
				hide(index);
			break;
		default:
			break;
	}
}

void CCamMmi::abort(msec_t now)
{
	if (note_shown_)
	{
		note_shown_ = false;
		generation_++;
	}
	if (owner_ >= 0)
		abortModel(owner_, now);
}

bool CCamMmi::enquiryValid(unsigned enquiry_id) const
{
	return owner_ >= 0 && models_[owner_].state == Asking && models_[owner_].enquiry_id == enquiry_id;
}

void CCamMmi::answer(unsigned enquiry_id, const std::string &text, bool confirmed, msec_t now)
{
	if (!enquiryValid(enquiry_id))
		return;
	const int i = owner_;
	Model &m = models_[i];
	const SlotId slot = slotOf(i);

	const bool fits = confirmed && (m.enquiry.length == kLengthUnknown
			? !text.empty() : (int) text.length() == m.enquiry.length);

	if (fits)
	{
		order(Order::Input, i, 0, text);
		if (keepsPin(slot) && m.enquiry.blind)
			settings_.setPin(slot.nr, text);
	}
	else
		order(Order::InputCancel, i);

	answered(i, fits, now);
}

void CCamMmi::setStandby(bool on, msec_t now)
{
	if (on == standby_)
		return;
	standby_ = on;
	if (!on)
		return;

	if (note_shown_)
	{
		note_shown_ = false;
		generation_++;
	}

	/* What waits for the window first, so that none of it takes the
	   window over: it is treated as if it came in now. */
	for (int i = 0; i < 2 * kSlots; i++)
	{
		Model &m = models_[i];
		if (i == owner_ || !wantsWindow(m))
			continue;
		if (m.state == Asking)
		{
			order(Order::InputCancel, i);
			finish(i, Ended);
		}
		else
			hide(i);
	}
	if (owner_ >= 0)
		abortModel(owner_, now);
}

msec_t CCamMmi::deadline() const
{
	msec_t next = 0;
	for (int i = 0; i < 2 * kSlots; i++)
	{
		const msec_t d = models_[i].deadline;
		if (d && (!next || d < next))
			next = d;
	}
	return next;
}

void CCamMmi::onTime(msec_t now)
{
	for (int i = 0; i < 2 * kSlots; i++)
	{
		Model &m = models_[i];
		if (!m.deadline || now < m.deadline)
			continue;
		m.deadline = 0;

		switch (m.state)
		{
			case Entering:
				if (m.close_seen)
				{
					/* the module closed and no menu followed */
					finish(i, Ended);
					break;
				}
			/* fall through */
			case Waiting:
				order(Order::Close, i);
				m.late_until = now + kLateTime;
				finish(i, Ended);
				note(NoAnswer, i, std::string());
				break;
			case WaitingQuiet:
				if (m.by_user)
				{
					order(Order::Close, i);
					m.late_until = now + kLateTime;
					finish(i, Ended);
				}
				else
					hide(i);
				break;
			case Closing:
				finish(i, Ended);
				break;
			default:
				break;
		}
	}
}

std::vector<Order> CCamMmi::takeOrders()
{
	std::vector<Order> out;
	out.swap(orders_);
	return out;
}

End CCamMmi::takeEnd()
{
	const End how = end_;
	end_ = NotEnded;
	return how;
}

View CCamMmi::view() const
{
	View v;

	if (owner_ < 0)
	{
		if (note_shown_)
		{
			v.kind = View::Note;
			v.slot = slotOf(note_index_);
			v.notice = note_;
			v.name = note_name_;
		}
		return v;
	}

	const Model &m = models_[owner_];
	v.slot = slotOf(owner_);
	v.by_user = m.by_user;
	v.has_screen = m.has_screen;
	if (m.has_screen)
		v.screen = m.screen;

	switch (m.state)
	{
		case Showing:
			v.kind = View::Show;
			break;
		case Closing:
			v.kind = m.has_screen ? View::Show : View::Wait;
			v.closing = true;
			break;
		case Asking:
			v.kind = View::Ask;
			v.enquiry = m.enquiry;
			v.enquiry_id = m.enquiry_id;
			break;
		default:
			v.kind = View::Wait;
			break;
	}
	return v;
}

bool CCamMmi::present(SlotId slot, bool reported) const
{
	const int i = indexOf(slot);
	if (i < 0)
		return false;
	if (models_[i].plugged == Unknown)
		return reported;
	return models_[i].plugged == Present;
}

} // namespace cammmi
