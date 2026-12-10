/*
 * The dialog with the CI modules: entry, message loop and PIN window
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

#include "cam_dialog.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include <global.h>
#include <neutrino.h>
#include <mmi.h>
#include <ca_hal.h>
#include <driver/abstime.h>
#include <driver/fontrenderer.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/icons.h>
#include <gui/widget/stringinput.h>
#include <system/debug.h>
#include <system/settings.h>
#include <zapit/capmt.h>
#include <zapit/zapit.h>

#include "cam_text.h"

namespace
{

/* How long the module may take before the window says that it is waited
   for: a module that answers at once never shows the word. */
const cammmi::msec_t kWaitHintTime = 400;
/* How long a notice about a slot stands. */
const cammmi::msec_t kNoteTime = 3000;
/* The steps of the time bar. */
const cammmi::msec_t kBarStep = 100;
/* The read comes back at least this often where nothing is due. */
const cammmi::msec_t kIdleTime = 60000;
/* Digits the PIN window takes where the module names no length. */
const size_t kPinMax = 32;
/* Lines of an enquiry the PIN window shows above its field. */
const size_t kPinHintLines = 6;

cammmi::msec_t nowMs()
{
	return (cammmi::msec_t) time_monotonic_ms();
}

bool inStandby()
{
	return CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby;
}

bool standbyKey(neutrino_msg_t key)
{
	return key == CRCInput::RC_standby
		|| key == CRCInput::RC_power_off
		|| key == CRCInput::RC_standby_on
		|| key == CRCInput::RC_standby_off
		|| key == (neutrino_msg_t) g_settings.key_power_off;
}

/* A change of the channel lists while a view of them is open: handled
   here, it would delete the lists that view still uses. */
bool listChange(neutrino_msg_t msg)
{
	return (msg == NeutrinoMessages::EVT_SERVICESCHANGED || msg == NeutrinoMessages::EVT_BOUQUETSCHANGED)
		&& CNeutrinoApp::getInstance()->list_views_open > 0;
}

int indexOf(cammmi::SlotId slot)
{
	return (slot.kind == cammmi::Smartcard ? cammmi::kSlots : 0) + slot.nr;
}

const char *kindName(cammmi::SlotId slot)
{
	return slot.kind == cammmi::Smartcard ? "card" : "ci";
}

/* Puts the values into a text of the language file: %s is the name, %d
   the number of the slot. The text is not used as a format, so a wrong
   one costs a value and nothing else. */
std::string filled(const char *text, const std::string &name, int nr)
{
	std::string out;
	for (const char *p = text; *p; p++)
	{
		if (*p == '%' && p[1] == 's')
		{
			out += name;
			p++;
		}
		else if (*p == '%' && p[1] == 'd')
		{
			char buf[16];
			snprintf(buf, sizeof(buf), "%d", nr);
			out += buf;
			p++;
		}
		else
			out += *p;
	}
	return out;
}

std::vector<std::string> split(const std::string &text)
{
	std::vector<std::string> out;
	size_t pos = 0;
	while (pos <= text.length())
	{
		size_t end = text.find('\n', pos);
		if (end == std::string::npos)
			end = text.length();
		out.push_back(text.substr(pos, end - pos));
		pos = end + 1;
	}
	return out;
}

bool sameScreen(const cammmi::Screen &a, const cammmi::Screen &b)
{
	return a.kind == b.kind && a.title == b.title && a.text == b.text && a.bottom == b.bottom && a.items == b.items;
}

/* What tells one screen from another when the entry chosen on it is kept. */
std::string screenKey(const cammmi::Screen &s)
{
	std::string key = s.title;
	for (size_t i = 0; i < s.items.size(); i++)
		key += "\n" + s.items[i];
	return key;
}

void releaseEnvelope(CA_MESSAGE *msg)
{
#if HAVE_CST_HARDWARE
	delete msg;
#else
	/* libstb-hal allocates the message with malloc() */
	free(msg);
#endif
}

/* The data block of a message belongs to who took the message, whatever
   becomes of it. */
struct Block
{
	void *data;

	explicit Block(void *d) : data(d) {}
	~Block() { free(data); }

	private:
		Block(const Block &);
		Block &operator=(const Block &);
};

cammmi::Screen screenOf(const MMI_MENU_LIST_INFO *info, bool menu)
{
	cammmi::Screen s;
	s.kind = menu ? cammmi::Screen::Menu : cammmi::Screen::List;
	s.title = camtext::joined(camtext::fieldLines(info->title, sizeof(info->title)), " ");
	s.text = camtext::fieldLines(info->subtitle, sizeof(info->subtitle));
	s.bottom = camtext::fieldLines(info->bottom, sizeof(info->bottom));

	const int n = std::max(0, std::min(info->choice_nb, (int) MAX_MMI_ITEMS));
	for (int i = 0; i < n; i++)
		s.items.push_back(camtext::joined(camtext::fieldLines(info->choice_item[i], sizeof(info->choice_item[i])), " "));
	return s;
}

cammmi::Enquiry enquiryOf(const MMI_ENQUIRY_INFO *info)
{
	cammmi::Enquiry e;
	e.text = camtext::joined(camtext::fieldLines(info->enquiryText, sizeof(info->enquiryText)), "\n");
	e.blind = info->blind != 0;
	e.length = info->answerlen;
	return e;
}

} // namespace

/* The window an enquiry of a module is answered in. It stands where the
   window of the module stood, which is hidden meanwhile, and keeps to the
   rules of the loop it runs in: no key and no message reaches the
   application from the loop it inherits. */
class CCamPinWindow : public CEnquiryInput
{
	public:
		enum Leave
		{
			LeaveNone,
			LeaveSystem,   // the application wants the screen
			LeaveForKey    // a key was put back to act below
		};

		CCamPinWindow(CCamDialog *owner, const cammmi::View &v, const std::string &title, std::string *value);

		Leave leave() const { return leave_; }

		/* The width the input windows have. */
		static int width() { return getInputDialogWidth(); }

	protected:
		int onDialogMsg(neutrino_msg_t msg, neutrino_msg_data_t data);

	private:
		static int sizeOf(const cammmi::Enquiry &e);
		static std::string hintOf(const cammmi::Enquiry &e);
		bool ownKey(neutrino_msg_t msg);
		bool superseded() const;
		int close(Leave why);

		CCamDialog *owner_;
		unsigned id_;
		Leave leave_;
};

int CCamPinWindow::sizeOf(const cammmi::Enquiry &e)
{
	return (e.length > 0 && e.length < cammmi::kLengthUnknown) ? e.length : 0;
}

/* The text of the enquiry in lines that fit above the field. The window
   counts the lines to find its height, so they are broken here. */
std::string CCamPinWindow::hintOf(const cammmi::Enquiry &e)
{
	const int w = getInputDialogWidth() - 2 * getInputDialogPad() - 2 * HINTBOX_DEFAULT_FRAME_WIDTH - 2 * OFFSET_INNER_MID;
	std::vector<std::string> lines = CCamWindow::wrap(split(e.text), g_Font[SNeutrinoSettings::FONT_TYPE_MENU_INFO], w);
	if (lines.size() > kPinHintLines)
		lines.resize(kPinHintLines);
	return camtext::joined(lines, "\n");
}

CCamPinWindow::CCamPinWindow(CCamDialog *owner, const cammmi::View &v, const std::string &title, std::string *value)
	: CEnquiryInput(title, value, sizeOf(v.enquiry), v.enquiry.blind)
{
	owner_ = owner;
	id_ = v.enquiry_id;
	leave_ = LeaveNone;

	if (!sizeOf(v.enquiry))
		setMaxChars(kPinMax);
	setHintText(hintOf(v.enquiry));
	/* nothing below is to move while the enquiry stands */
	setLeaveOnUpDown(false);
	/* what closes the enquiry is decided here, not by the application */
	setCloseOnCancelInfo(false);
}

bool CCamPinWindow::ownKey(neutrino_msg_t msg)
{
	return msg == CRCInput::RC_left
		|| msg == CRCInput::RC_right
		|| msg == CRCInput::RC_page_up
		|| msg == CRCInput::RC_page_down
		|| msg == CRCInput::RC_backspace
		|| msg == CRCInput::RC_rewind
		|| CRCInput::isNumeric(msg)
		|| sendButtonKey(msg) >= 0;
}

/* The enquiry is no longer the one to answer, or nothing is to be shown
   until the list of the slots is built anew. */
bool CCamPinWindow::superseded() const
{
	return owner_->rebuildDue() || !owner_->logic_.enquiryValid(id_);
}

int CCamPinWindow::close(Leave why)
{
	leave_ = why;
	setExitResult(menu_return::RETURN_EXIT);
	return HOOK_EXIT;
}

int CCamPinWindow::onDialogMsg(neutrino_msg_t msg, neutrino_msg_data_t data)
{
	if (msg == CRCInput::RC_timeout || msg == CRCInput::RC_nokey)
		return HOOK_PASS;

	if (msg <= CRCInput::RC_MaxRC)
	{
		if (standbyKey(msg & ~(CRCInput::RC_Repeat | CRCInput::RC_Release)))
		{
			/* The press goes back to act below; its release comes as a
			   message of its own and ends here. */
			if (data != 0 || (msg & (CRCInput::RC_Repeat | CRCInput::RC_Release)))
				return HOOK_DONE;
			g_RCInput->postMsgFirst(msg, data);
			return close(LeaveForKey);
		}

		const int hook = CEnquiryInput::onDialogMsg(msg, data);
		if (hook != HOOK_PASS)
			return hook;
		/* A key the window has no use for ends here: the loop it inherits
		   would hand it to the application. */
		return ownKey(msg) ? HOOK_PASS : HOOK_DONE;
	}

	if (msg == NeutrinoMessages::EVT_CA_MESSAGE)
	{
		if (data)
			owner_->take(data);
		return superseded() ? close(LeaveNone) : HOOK_DONE;
	}

	if (listChange(msg))
	{
		g_RCInput->postMsgFirst(msg, data);
		return close(LeaveSystem);
	}

	/* The caret holds still while the application has the message: it may
	   put up a window of its own. */
	if (getField())
		getField()->cancelCaretBlink(true);

	const int flags = CNeutrinoApp::getInstance()->handleMsg(msg, data);

	if ((flags & messages_return::cancel_all) || inStandby())
		return close(LeaveSystem);
	/* a window the application put up may have read a message of the module */
	if (superseded())
		return close(LeaveNone);

	if (isPainted() && getField())
		getField()->paint(false);
	return HOOK_DONE;
}

/* A screen without a choice as one text: the text of the module, its
   entries and its footer line, with an empty line between them. Broken
   into lines here, as the hint box counts lines to find its height. */
std::string CCamDialog::screenText(const cammmi::Screen &s)
{
	const std::vector<std::string> *parts[] = { &s.text, &s.items, &s.bottom };
	std::vector<std::string> lines;
	for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
	{
		if (parts[i]->empty())
			continue;
		if (!lines.empty())
			lines.push_back(std::string());
		lines.insert(lines.end(), parts[i]->begin(), parts[i]->end());
	}
	const int w = CCamPinWindow::width() - 2 * W_FRAME - 2 * HINTBOX_DEFAULT_FRAME_WIDTH;
	return camtext::joined(CCamWindow::wrap(lines, g_Font[SNeutrinoSettings::FONT_TYPE_MESSAGE_TEXT], w), "\n");
}

bool CCamDialog::Settings::ignoreMessages(int nr) const
{
	return nr >= 0 && nr < cammmi::kSlots && g_settings.ci_ignore_messages[nr];
}

bool CCamDialog::Settings::savePin(int nr) const
{
	return nr >= 0 && nr < cammmi::kSlots && g_settings.ci_save_pincode[nr];
}

std::string CCamDialog::Settings::pin(int nr) const
{
	return (nr >= 0 && nr < cammmi::kSlots) ? g_settings.ci_pincode[nr] : std::string();
}

void CCamDialog::Settings::setPin(int nr, const std::string &pin)
{
	if (nr < 0 || nr >= cammmi::kSlots)
		return;
	if (pin.empty())
		clearSettingsText(g_settings.ci_pincode[nr]);
	else
		setSettingsText(g_settings.ci_pincode[nr], pin);
}

CCamDialog *CCamDialog::getInstance()
{
	static CCamDialog *dialog = NULL;
	if (!dialog)
		dialog = new CCamDialog();
	return dialog;
}

CCamDialog::CCamDialog()
	: logic_(settings_)
{
	port_ = CCamPort::getInstance();
	port_->setResetListener(this);
	window_ = NULL;
	in_loop_ = false;
	menu_open_ = false;
	rebuild_ = false;

	seen_ = false;
	seen_generation_ = 0;
	seen_kind_ = cammmi::View::Nothing;

	shown_ = ShownNothing;
	redraw_ = false;
	shown_by_user_ = false;
	hint_ = NULL;
	hinted_ = HintedNothing;
	touched_ = false;
	wait_since_ = 0;
	display_end_ = 0;
	display_whole_ = 0;
}

void CCamDialog::discard(neutrino_msg_data_t data)
{
	CA_MESSAGE *msg = (CA_MESSAGE *) data;
	if (!msg)
		return;
	if (msg->Flags & CA_MESSAGE_HAS_PARAM1_DATA)
		free(msg->Msg.Data[0]);
	releaseEnvelope(msg);
}

int CCamDialog::handleMsg(const neutrino_msg_t msg, neutrino_msg_data_t data)
{
	if (msg != NeutrinoMessages::EVT_CA_MESSAGE)
		return messages_return::unhandled;

	if (data)
		take(data);

	/* With a loop on the call stack another window reads above it: the
	   state is up to date, and the screen follows when the loop is back
	   in turn. */
	if (!in_loop_ && !rebuildDue())
		run();

	/* the menu that lists the slots closes to be built anew */
	return rebuildDue() ? messages_return::cancel_all : messages_return::handled;
}

/* Checks a message of a module, takes its content over, releases it and
   tells the logic. Nothing is painted here. */
void CCamDialog::take(neutrino_msg_data_t data)
{
	CA_MESSAGE *in = (CA_MESSAGE *) data;
	const CA_MESSAGE msg = *in;
	releaseEnvelope(in);

	const Block block((msg.Flags & CA_MESSAGE_HAS_PARAM1_DATA) ? (void *) msg.Msg.Data[0] : NULL);

	if (msg.SlotType != CA_SLOT_TYPE_CI && msg.SlotType != CA_SLOT_TYPE_SMARTCARD)
	{
		dprintf(DEBUG_NORMAL, "[cam-dialog] message 0x%x dropped: slot type %d\n", (unsigned) msg.MsgId, (int) msg.SlotType);
		return;
	}
	/* the slot indexes the settings kept for it */
	if (msg.Slot < 0 || msg.Slot >= cammmi::kSlots)
	{
		dprintf(DEBUG_NORMAL, "[cam-dialog] message 0x%x dropped: slot %d\n", (unsigned) msg.MsgId, msg.Slot);
		return;
	}

	const cammmi::SlotId slot(msg.SlotType == CA_SLOT_TYPE_SMARTCARD ? cammmi::Smartcard : cammmi::CI, msg.Slot);
	const char *kind = kindName(slot);
	const cammmi::msec_t t = nowMs();
	bool plugged = false;

	syncStandby();

	switch (msg.MsgId)
	{
		case CA_MESSAGE_MSG_INSERTED:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: inserted\n", kind, slot.nr);
			logic_.onNotice(slot, cammmi::Inserted, port_->name(slot), t);
			plugged = true;
			break;

		case CA_MESSAGE_MSG_REMOVED:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: removed\n", kind, slot.nr);
			logic_.onNotice(slot, cammmi::Removed, std::string(), t);
			plugged = true;
			break;

		case CA_MESSAGE_MSG_INIT_OK:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: ready\n", kind, slot.nr);
			CCamManager::getInstance()->Start(CZapit::getInstance()->GetCurrentChannelID(), CCamManager::PLAY, true);
			logic_.onNotice(slot, cammmi::Ready, port_->name(slot), t);
			break;

		case CA_MESSAGE_MSG_INIT_FAILED:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: setup failed\n", kind, slot.nr);
			logic_.onNotice(slot, cammmi::Failed, port_->name(slot), t);
			break;

		case CA_MESSAGE_MSG_MMI_MENU:
		case CA_MESSAGE_MSG_MMI_LIST:
		{
			if (!block.data)
			{
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: screen without data dropped\n", kind, slot.nr);
				break;
			}
			const bool menu = msg.MsgId == CA_MESSAGE_MSG_MMI_MENU;
			const cammmi::Screen screen = screenOf((const MMI_MENU_LIST_INFO *) block.data, menu);
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: %s, %d entries, %d and %d lines of text\n", kind, slot.nr,
				menu ? "menu" : "list", (int) screen.items.size(), (int) screen.text.size(), (int) screen.bottom.size());
			/* the texts of a module can name a card: only where all is logged */
			dprintf(DEBUG_DEBUG, "[cam-dialog] %s slot %d: title [%s]\n", kind, slot.nr, screen.title.c_str());
			logic_.onScreen(slot, screen, t);
			break;
		}

		case CA_MESSAGE_MSG_MMI_REQ_INPUT:
		{
			if (!block.data)
			{
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: enquiry without data dropped\n", kind, slot.nr);
				break;
			}
			const cammmi::Enquiry enquiry = enquiryOf((const MMI_ENQUIRY_INFO *) block.data);
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: enquiry, answer of %d, %s\n", kind, slot.nr,
				enquiry.length, enquiry.blind ? "hidden" : "shown");
			logic_.onEnquiry(slot, enquiry, t);
			break;
		}

		case CA_MESSAGE_MSG_MMI_CLOSE:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: close\n", kind, slot.nr);
			logic_.onClose(slot, t);
			break;

		case CA_MESSAGE_MSG_MMI_TEXT:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: text message, not shown\n", kind, slot.nr);
			break;

		case CA_MESSAGE_MSG_CHANNEL_CHANGE:
		{
			if (!(msg.Flags & CA_MESSAGE_HAS_PARAM1_LONG))
			{
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: channel change without channel dropped\n", kind, slot.nr);
				break;
			}
			if (settings_.ignoreMessages(slot.nr))
				break;
			const t_channel_id id = msg.Msg.ParamLong[0];
			CZapitChannel *channel = CServiceManager::getInstance()->FindChannel48(id);
			if (!channel)
			{
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: channel %" PRIx64 " not found\n", kind, slot.nr, (uint64_t) id);
				break;
			}
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: channel change to %" PRIx64 "\n", kind, slot.nr, (uint64_t) id);
			CNeutrinoApp::getInstance()->zapTo(channel->getChannelID());
			break;
		}

		default:
			dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: message 0x%x dropped\n", kind, slot.nr, (unsigned) msg.MsgId);
			break;
	}

	/* A module gets its name without a message of its own: every message
	   is a reason to look whether the list still shows the right ones. */
	if (menu_open_ && !plugged && namesChanged())
		plugged = true;

	dispatch();

	if (plugged && menu_open_ && !rebuild_)
	{
		rebuild_ = true;
		/* A window above the menu may take the request to close for
		   itself. The menu then hears it when it reads again. */
		wakeLater();
	}
}

/* What the logic has for the modules goes out at once. */
void CCamDialog::dispatch()
{
	const std::vector<cammmi::Order> orders = logic_.takeOrders();

	for (size_t i = 0; i < orders.size(); i++)
	{
		const cammmi::Order &o = orders[i];
		const char *kind = kindName(o.slot);

		switch (o.kind)
		{
			case cammmi::Order::Enter:
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d <- enter\n", kind, o.slot.nr);
				port_->enter(o.slot);
				break;
			case cammmi::Order::Answer:
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d <- answer %d\n", kind, o.slot.nr, o.entry);
				port_->answer(o.slot, o.entry);
				break;
			case cammmi::Order::Input:
				/* what was typed is never logged */
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d <- input of %d\n", kind, o.slot.nr, (int) o.text.length());
				port_->input(o.slot, o.text);
				break;
			case cammmi::Order::InputCancel:
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d <- no input\n", kind, o.slot.nr);
				port_->inputCancel(o.slot);
				break;
			case cammmi::Order::Close:
				dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d <- close\n", kind, o.slot.nr);
				port_->close(o.slot);
				break;
		}
	}
}

void CCamDialog::syncStandby()
{
	logic_.setStandby(inStandby(), nowMs());
}

bool CCamDialog::open(cammmi::SlotId slot)
{
	if (in_loop_)
	{
		/* reached through a menu the application opened above the loop */
		dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: not opened, a dialog is on screen\n", kindName(slot), slot.nr);
		return false;
	}

	/* the list the row was chosen from is out of date: it is built first */
	if (rebuild_)
		return true;

	syncStandby();
	if (!logic_.open(slot, nowMs()))
		dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: not opened\n", kindName(slot), slot.nr);
	dispatch();

	run();

	if (logic_.takeEnd() == cammmi::EndedAllMenus)
	{
		/* the menus close, the one that lists the slots among them */
		rebuild_ = false;
		if (logic_.view().kind != cammmi::View::Nothing)
			wakeLater();
		return true;
	}
	return rebuild_;
}

bool CCamDialog::present(cammmi::SlotId slot)
{
	return logic_.present(slot, port_->present(slot));
}

/* The name a row of the list has to show: none without a module. */
std::string CCamDialog::listedName(cammmi::SlotId slot)
{
	return present(slot) ? port_->name(slot) : std::string();
}

void CCamDialog::setMenuOpen(bool is_open)
{
	menu_open_ = is_open;
	if (!is_open)
		return;

	/* the names the menu shows: one that changes builds the menu anew */
	for (int k = 0; k < 2; k++)
	{
		for (int nr = 0; nr < cammmi::kSlots; nr++)
		{
			const cammmi::SlotId slot(k ? cammmi::Smartcard : cammmi::CI, nr);
			menu_names_[indexOf(slot)] = listedName(slot);
		}
	}
}

std::string CCamDialog::menuName(cammmi::SlotId slot) const
{
	const int i = indexOf(slot);
	return i < 0 ? std::string() : menu_names_[i];
}

bool CCamDialog::namesChanged()
{
	for (int k = 0; k < 2; k++)
	{
		for (int nr = 0; nr < cammmi::kSlots; nr++)
		{
			const cammmi::SlotId slot(k ? cammmi::Smartcard : cammmi::CI, nr);
			if (listedName(slot) != menu_names_[indexOf(slot)])
				return true;
		}
	}
	return false;
}

/* The list of the slots is to be built anew, and nothing new is shown
   until it is. A dialog the user opened goes on first: its menu is out of
   sight under it and is built when the dialog has ended. */
bool CCamDialog::rebuildDue() const
{
	if (!rebuild_)
		return false;
	const cammmi::View v = logic_.view();
	return !(v.by_user && v.kind != cammmi::View::Nothing && v.kind != cammmi::View::Note);
}

bool CCamDialog::takeRebuild()
{
	const bool wanted = rebuild_;
	rebuild_ = false;
	/* what waited for the menu to be built comes when the queue is read again */
	if (wanted && logic_.view().kind != cammmi::View::Nothing)
		wakeLater();
	return wanted;
}

void CCamDialog::onModuleReset(cammmi::SlotId slot)
{
	dprintf(DEBUG_NORMAL, "[cam-dialog] %s slot %d: reset\n", kindName(slot), slot.nr);
	logic_.onReset(slot, nowMs());
	dispatch();
}

/* The call of the dialog to itself. It takes the lane that is read last:
   behind everything that waits, and behind what a key put back or a
   message handed on posts in turn. A standby key posts the change to
   standby that way, and what waited for the window then meets a box in
   standby instead of a window that goes at once. */
void CCamDialog::wakeLater()
{
	/* a lane that is full: ahead of everything is better than not at all */
	if (!g_RCInput->postMsg(NeutrinoMessages::EVT_CA_MESSAGE, 0, false))
		g_RCInput->postMsgFirst(NeutrinoMessages::EVT_CA_MESSAGE, 0);
}

std::string CCamDialog::moduleName(cammmi::SlotId slot)
{
	const std::string name = port_->name(slot);
	if (!name.empty())
		return name;
	return g_Locale->getText(slot.kind == cammmi::Smartcard ? LOCALE_SC_MODULE : LOCALE_CI_MODULE);
}

std::string CCamDialog::noticeText(const cammmi::View &v)
{
	const bool card = v.slot.kind == cammmi::Smartcard;
	const int nr = v.slot.nr + 1;
	const std::string name = v.name.empty() ? std::string(g_Locale->getText(card ? LOCALE_SC_MODULE : LOCALE_CI_MODULE)) : v.name;

	switch (v.notice)
	{
		case cammmi::Inserted:
			return filled(g_Locale->getText(card ? LOCALE_SC_NOTE_INSERTED : LOCALE_CI_NOTE_INSERTED), name, nr);
		case cammmi::Ready:
			return filled(g_Locale->getText(LOCALE_CI_NOTE_READY), name, nr);
		case cammmi::Failed:
			return filled(g_Locale->getText(card ? LOCALE_SC_NOTE_FAILED : LOCALE_CI_NOTE_FAILED), name, nr);
		case cammmi::Removed:
			return filled(g_Locale->getText(card ? LOCALE_SC_NOTE_REMOVED : LOCALE_CI_NOTE_REMOVED), name, nr);
		case cammmi::NoAnswer:
			return filled(g_Locale->getText(card ? LOCALE_SC_NOTE_NO_ANSWER : LOCALE_CI_NOTE_NO_ANSWER), name, nr);
	}
	return std::string();
}

void CCamDialog::hideWindow()
{
	/* the hint box first: what it gives back is the window */
	hideHint();
	if (window_ && shown_ != ShownNothing)
	{
		window_->hide();
		port_->windowEvent("hide");
	}
	shown_ = ShownNothing;
	redraw_ = false;
}

void CCamDialog::hideHint()
{
	if (hint_)
	{
		hint_->hide();
		port_->windowEvent("hint-hide");
		delete hint_;
		hint_ = NULL;
	}
	hinted_ = HintedNothing;
	hint_title_.clear();
	hint_text_.clear();
}

/* A hint box that shows the same stays as it stands. */
void CCamDialog::showHint(Hinted what, const std::string &title, const std::string &text)
{
	if (hint_ && what == hinted_ && title == hint_title_ && text == hint_text_)
		return;
	hideHint();

	/* a notice goes by itself, as the messages of the application do */
	hint_ = new CCamHint(title, text, what != HintedNote);
	hint_->paint(CC_SAVE_SCREEN_YES);
	port_->windowEvent("hint-show", title, hint_->lines());
	hinted_ = what;
	hint_title_ = title;
	hint_text_ = text;
}

/* over: something was painted over the window since it was shown. */
void CCamDialog::put(const CCamWindow::Content &content, Shown what, bool over)
{
	const bool replace = shown_ != ShownNothing;

	/* its pixels go back first; the new content is then painted whole */
	if (replace && over)
		window_->hide();
	window_->show(content);
	port_->windowEvent(replace ? "replace" : "show", content.title, window_->lines());
	shown_ = what;
}

void CCamDialog::showScreen(const cammmi::View &v, bool over)
{
	if (shown_ == ShownScreen && shown_slot_ == v.slot && shown_by_user_ == v.by_user && sameScreen(screen_, v.screen))
	{
		if (over)
			window_->repaint();
		return;
	}

	CCamWindow::Content content;
	/* a module may send a screen without a title */
	content.title = v.screen.title.empty() ? moduleName(v.slot) : v.screen.title;
	content.icon = NEUTRINO_ICON_SETTINGS;
	content.text = v.screen.text;
	content.items = v.screen.items;
	content.bottom = v.screen.bottom;
	content.choice = v.screen.hasChoice();

	if (content.choice)
	{
		const std::map<std::string, Chosen>::const_iterator it = chosen_.find(screenKey(v.screen));
		if (it != chosen_.end())
		{
			content.selected = it->second.entry;
			/* the screen comes back with another text above its entries */
			content.text_new = it->second.text != v.screen.text;
		}
		content.keys = CCamWindow::KeysMenu;
	}
	else
		/* one the module put up by itself stands in the hint box */
		content.keys = CCamWindow::KeysList;

	put(content, ShownScreen, over);
	shown_slot_ = v.slot;
	shown_by_user_ = v.by_user;
	screen_ = v.screen;
}

/* The time the window stays without a key. It rests while the module is
   to answer and while its screen lingers. */
void CCamDialog::startDisplayTime(const cammmi::View &v, cammmi::msec_t t)
{
	cammmi::msec_t ms = 0;
	bool bar = false;

	if (v.kind == cammmi::View::Note)
	{
		ms = kNoteTime;
		bar = true;
	}
	else if (v.kind == cammmi::View::Show && !v.closing)
	{
		/* a text the module put up by itself stands as long as a message
		   of the application, and a key starts that time anew */
		const bool text = !v.by_user && !v.screen.hasChoice();
		int sec;
		if ((v.by_user || touched_) && !text)
			sec = g_settings.timing[SNeutrinoSettings::TIMING_MENU];
		else
		{
			sec = g_settings.timing[text ? SNeutrinoSettings::TIMING_POPUP_MESSAGES : SNeutrinoSettings::TIMING_STATIC_MESSAGES];
			bar = true;
		}
		/* 0: the window stays until a key */
		if (sec > 0)
			ms = (cammmi::msec_t) sec * 1000;
	}

	display_end_ = ms ? t + ms : 0;
	display_whole_ = (ms && bar) ? ms : 0;
}

/* Brings the window to what the logic has to show. Called again and again,
   it paints only what differs from what stands. */
void CCamDialog::showView(const cammmi::View &v, cammmi::msec_t t)
{
	const unsigned generation = logic_.generation();
	const bool fresh = !seen_ || generation != seen_generation_;
	const bool over = redraw_;
	redraw_ = false;

	if (fresh)
	{
		const bool other = !seen_ || !(v.slot == seen_slot_)
			|| v.kind == cammmi::View::Note || seen_kind_ == cammmi::View::Note;
		if (other)
		{
			touched_ = false;
			chosen_.clear();
		}
		if (v.kind == cammmi::View::Wait && (other || seen_kind_ != cammmi::View::Wait))
			wait_since_ = t;
		startDisplayTime(v, t);

		seen_ = true;
		seen_generation_ = generation;
		seen_kind_ = v.kind;
		seen_slot_ = v.slot;
	}

	const bool card = v.slot.kind == cammmi::Smartcard;
	const bool waited = v.kind == cammmi::View::Wait && t >= wait_since_ + kWaitHintTime;

	/* What is to stand: a screen of the module in the window; a notice, or
	   a text the module put up by itself without a choice, in the hint box
	   where the application shows its messages. */
	Shown want = ShownNothing;
	Hinted hint = HintedNothing;
	std::string title;
	std::string text;

	if (v.kind == cammmi::View::Note)
	{
		hint = HintedNote;
		title = v.notice == cammmi::NoAnswer ? moduleName(v.slot) : std::string(g_Locale->getText(LOCALE_MESSAGEBOX_INFO));
		text = noticeText(v);
	}
	else if (v.kind == cammmi::View::Show || (v.kind == cammmi::View::Wait && v.has_screen))
	{
		if (!v.by_user && !v.screen.hasChoice())
		{
			hint = HintedText;
			title = v.screen.title.empty() ? moduleName(v.slot) : v.screen.title;
			text = screenText(v.screen);
		}
		else
			want = ShownScreen;
	}
	else if (waited)
		want = ShownWait;

	/* The hint box gives its pixels back before the window changes. One
	   that was painted over goes and comes back as it stands. */
	const bool keep = hint_ && hint == hinted_ && title == hint_title_ && text == hint_text_;
	if (hint_ && !keep)
		hideHint();
	else if (keep && over)
		hint_->hide();

	switch (want)
	{
		case ShownScreen:
			showScreen(v, over);
			/* the footer says what is waited for */
			window_->setWaiting(waited, g_Locale->getText(card ? LOCALE_SC_NOTE_WAITING : LOCALE_CI_NOTE_WAITING));
			break;

		case ShownWait:
			if (shown_ != ShownWait)
			{
				CCamWindow::Content content;
				content.title = moduleName(v.slot);
				content.icon = NEUTRINO_ICON_SETTINGS;
				content.text.push_back(g_Locale->getText(card ? LOCALE_SC_NOTE_WAITING : LOCALE_CI_NOTE_WAITING));
				content.compact = true;
				content.keys = CCamWindow::KeysCancel;
				put(content, ShownWait, over);
			}
			else if (over)
				window_->repaint();
			break;

		default:
			if (shown_ != ShownNothing)
			{
				window_->hide();
				port_->windowEvent("hide");
				shown_ = ShownNothing;
			}
			break;
	}

	/* the bar for the time the view stays, in the box that shows it */
	const int64_t whole = (int64_t) display_whole_;
	const int64_t left = whole ? (int64_t) display_end_ - (int64_t) t : 0;
	if (shown_ != ShownNothing)
		window_->setTimeBar(hint != HintedNothing ? 0 : left, hint != HintedNothing ? 0 : whole);

	if (keep && over)
		hint_->paint(CC_SAVE_SCREEN_YES);
	else if (hint != HintedNothing)
		showHint(hint, title, text);
	if (hint_)
		hint_->setTimeBar(left, whole);
}

/* What is due at t: the deadlines of the logic and the display time. */
void CCamDialog::serviceTime(cammmi::msec_t t)
{
	const cammmi::msec_t due = logic_.deadline();
	if (due && t >= due)
		logic_.onTime(t);

	if (display_end_ && t >= display_end_)
	{
		display_end_ = 0;
		display_whole_ = 0;
		/* only for what stands: a view that came since has a time of its own */
		if (seen_ && seen_generation_ == logic_.generation())
			logic_.displayTimeout(t);
	}

	dispatch();
}

cammmi::msec_t CCamDialog::nextDue(const cammmi::View &v, cammmi::msec_t t) const
{
	cammmi::msec_t due = t + kIdleTime;

	const cammmi::msec_t logic = logic_.deadline();
	if (logic)
		due = std::min(due, logic);
	if (display_end_)
		due = std::min(due, display_end_);
	if (display_whole_)
		due = std::min(due, t + kBarStep);
	/* the word that the module is waited for, where it does not stand yet */
	if (v.kind == cammmi::View::Wait && t < wait_since_ + kWaitHintTime)
		due = std::min(due, wait_since_ + kWaitHintTime);

	return due;
}

/* The window goes at once, for something else that takes the screen. */
void CCamDialog::abortLoop(Abort why)
{
	const cammmi::msec_t t = nowMs();

	syncStandby();
	logic_.abort(t);
	if (why == AbortHeld)
	{
		/* Nothing may be shown until the held message has run, and
		   nothing calls this loop for a rest: a call for it would be
		   answered by leaving again, without end. So every dialog that
		   waited for the window gives way as well. */
		for (int i = 0; i < 2 * cammmi::kSlots && logic_.view().kind != cammmi::View::Nothing; i++)
			logic_.abort(t);
	}
	dispatch();
	hideWindow();

	if (why != AbortHeld && logic_.view().kind != cammmi::View::Nothing)
		wakeLater();
}

/* A key that closed the window acts as if the window had not stood there:
   it is read before everything that waits, so it never lands in another
   screen of a module. What is left to show comes behind it. */
void CCamDialog::putBack(neutrino_msg_t msg, neutrino_msg_data_t data)
{
	g_RCInput->postMsgFirst(msg, data);
	hideWindow();
	if (logic_.view().kind != cammmi::View::Nothing)
		wakeLater();
}

/* The window for an enquiry. false: the loop leaves. */
bool CCamDialog::ask(const cammmi::View &v)
{
	hideWindow();

	const std::string title = moduleName(v.slot);
	std::string value;
	int res;
	bool saved;
	CCamPinWindow::Leave leave;
	{
		CCamPinWindow pin(this, v, title, &value);
		port_->windowEvent("pin-open", title);
		res = pin.exec(NULL, "");
		port_->windowEvent("pin-close");
		saved = pin.wasSaved();
		leave = pin.leave();
	}

	if (leave == CCamPinWindow::LeaveSystem)
	{
		abortLoop(AbortSystem);
		return false;
	}
	if (leave == CCamPinWindow::LeaveForKey)
	{
		abortLoop(AbortForKey);
		return false;
	}
	/* the window left by itself with all menus to close: a message is held back */
	if (res == menu_return::RETURN_EXIT_ALL)
	{
		abortLoop(AbortHeld);
		return false;
	}

	/* An enquiry that is not the one to answer any more gets nothing sent
	   and nothing saved; the logic sees to that. One of the module that
	   waits for the menu to be built anew stays open and is asked again. */
	if (!rebuild_ || v.by_user)
		logic_.answer(v.enquiry_id, value, saved, nowMs());
	dispatch();
	return true;
}

/* A key belongs to the window and the hint box. Three kinds go back into
   the queue to act below, and the dialog gives way to them: a standby key,
   a key that closes a notice, and one that takes a text of the module
   away. false: the loop leaves. */
bool CCamDialog::onKey(neutrino_msg_t msg, neutrino_msg_data_t data, const cammmi::View &v, cammmi::msec_t t)
{
	const neutrino_msg_t flags = msg & (CRCInput::RC_Repeat | CRCInput::RC_Release);
	const neutrino_msg_t key = msg & ~(CRCInput::RC_Repeat | CRCInput::RC_Release);

	if (standbyKey(key))
	{
		/* The press goes back to act below; its release comes as a
		   message of its own and ends here. */
		if (data != 0 || flags)
			return true;
		g_RCInput->postMsgFirst(msg, data);
		abortLoop(AbortForKey);
		return false;
	}
	if (flags & CRCInput::RC_Release)
		return true;

	const bool repeat = flags & CRCInput::RC_Repeat;
	const bool back = CNeutrinoApp::getInstance()->backKey(key) || key == CRCInput::RC_left;

	if (v.kind == cammmi::View::Note)
	{
		if (repeat)
			return true;
		logic_.displayTimeout(t);
		dispatch();
		if (key == CRCInput::RC_ok || back)
			return true;
		/* any other key closes the notice and then acts */
		putBack(msg, data);
		return false;
	}

	/* while a screen the module closed lingers, only the menu key acts */
	if (v.closing)
	{
		if (!repeat && key == CRCInput::RC_setup)
		{
			logic_.quit(true, t);
			dispatch();
		}
		return true;
	}

	if (v.kind == cammmi::View::Wait)
	{
		if (repeat)
			return true;
		if (back)
			logic_.quit(false, t);
		else if (key == CRCInput::RC_setup)
			logic_.quit(true, t);
		dispatch();
		return true;
	}

	if (v.kind != cammmi::View::Show)
		return true;

	if (hinted_ == HintedText)
	{
		/* the hint box pages through a long text and goes on OK and back */
		if (key == CRCInput::RC_up || key == CRCInput::RC_page_up)
			hint_->scroll(-1);
		else if (key == CRCInput::RC_down || key == CRCInput::RC_page_down)
			hint_->scroll(1);
		else if (repeat)
			return true;
		else if (key == CRCInput::RC_ok || back)
			logic_.back(t);
		else if (key == CRCInput::RC_setup)
			logic_.quit(true, t);
		else if (logic_.otherKey(t))
		{
			/* any other key takes it away and acts */
			dispatch();
			putBack(msg, data);
			return false;
		}
		touched_ = true;
		startDisplayTime(v, t);
		dispatch();
		return true;
	}

	if (shown_ != ShownScreen)
		return true;

	const bool choice = v.screen.hasChoice();

	if (key == CRCInput::RC_up)
		window_->move(-1);
	else if (key == CRCInput::RC_down)
		window_->move(1);
	else if (key == CRCInput::RC_page_up)
		window_->movePage(-1);
	else if (key == CRCInput::RC_page_down)
		window_->movePage(1);
	else if (repeat)
		return true;
	else if (key == CRCInput::RC_ok && !choice)
		logic_.back(t);
	else if (key == CRCInput::RC_ok && window_->showSelection())
	{
		/* the selection stood out of sight below a long text: the key
		   brings it up and chooses nothing */
	}
	else if (key == CRCInput::RC_ok || (choice && CRCInput::isNumeric(key)))
	{
		int entry = window_->selected();
		if (key != CRCInput::RC_ok)
		{
			/* 1 to 9, and 0 for the tenth */
			const int digit = CRCInput::getNumericValue(key);
			entry = digit ? digit : 10;
		}
		if (entry >= 1 && entry <= (int) v.screen.items.size())
		{
			window_->select(entry);
			Chosen &kept = chosen_[screenKey(v.screen)];
			kept.entry = entry;
			kept.text = v.screen.text;
			logic_.choose(entry, t);
		}
	}
	else if (back)
		logic_.back(t);
	else if (key == CRCInput::RC_setup)
		logic_.quit(true, t);

	/* every key starts the time of the window anew */
	touched_ = true;
	startDisplayTime(v, t);
	dispatch();
	return true;
}

/* A message that is not a key and not of a module goes to the
   application. false: the loop leaves. */
bool CCamDialog::forward(neutrino_msg_t msg, neutrino_msg_data_t data)
{
	const unsigned before = logic_.generation();
	const cammmi::msec_t t0 = nowMs();

	const int flags = CNeutrinoApp::getInstance()->handleMsg(msg, data);

	if ((flags & messages_return::cancel_all) || inStandby())
	{
		abortLoop(AbortSystem);
		return false;
	}

	/* A timer that only ticks is no reason to paint: one that runs every
	   second would make the window flicker. Where it brought a window
	   under which a module message came in, the state says so. */
	if (msg == NeutrinoMessages::EVT_TIMER && logic_.generation() == before)
		return true;

	/* The application may have put up a window of its own: this one is
	   painted anew, and the time it stays counts on from here. */
	redraw_ = true;
	if (display_end_)
		display_end_ += nowMs() - t0;
	return true;
}

/* Shows what the logic has to show until there is nothing left. Never more
   than one of these is on the call stack. */
void CCamDialog::run()
{
	if (in_loop_)
		return;
	in_loop_ = true;

	window_ = new CCamWindow(CCamPinWindow::width());
	seen_ = false;
	shown_ = ShownNothing;
	hint_ = NULL;
	hinted_ = HintedNothing;
	redraw_ = false;
	touched_ = false;
	display_end_ = 0;
	display_whole_ = 0;
	chosen_.clear();
	/* how a dialog ended before this loop says nothing about it */
	logic_.takeEnd();

	for (;;)
	{
		cammmi::msec_t t = nowMs();

		syncStandby();
		serviceTime(t);

		if (rebuildDue())
			break;

		/* The dialog the user opened from the menu ended with the menus
		   to close. What else waits for the window is shown when they
		   are gone, not above them. */
		if (logic_.ended() == cammmi::EndedAllMenus)
			break;

		const cammmi::View v = logic_.view();
		if (v.kind == cammmi::View::Nothing)
			break;

		/* a message is held back until the windows are gone */
		if (CNeutrinoApp::getInstance()->systemMsgWaiting())
		{
			abortLoop(AbortHeld);
			break;
		}

		if (v.kind == cammmi::View::Ask)
		{
			if (!ask(v))
				break;
			continue;
		}

		showView(v, t);

		neutrino_msg_t msg;
		neutrino_msg_data_t data;
		uint64_t end = (uint64_t) nextDue(v, t) * 1000;
		g_RCInput->getMsgAbsoluteTimeout(&msg, &data, &end);
		t = nowMs();

		if (msg == CRCInput::RC_timeout || msg == CRCInput::RC_nokey)
			continue;

		if (msg == NeutrinoMessages::EVT_CA_MESSAGE)
		{
			/* taken here, not by the application; the call of the dialog
			   to itself has nothing to say to a loop that runs */
			if (data)
				take(data);
			continue;
		}

		if (msg <= CRCInput::RC_MaxRC)
		{
			if (!onKey(msg, data, v, t))
				break;
			continue;
		}

		if (listChange(msg))
		{
			g_RCInput->postMsgFirst(msg, data);
			abortLoop(AbortSystem);
			break;
		}

		if (!forward(msg, data))
			break;
	}

	hideWindow();
	delete window_;
	window_ = NULL;
	in_loop_ = false;
}
