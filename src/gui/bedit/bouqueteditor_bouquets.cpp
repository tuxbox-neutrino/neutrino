/*
	neutrino bouquet editor - bouquets editor

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Copyright (C) 2009,2011,2013,2016 Stefan Seyfried
	Copyright (C) 2017 Sven Hoefer

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>
#include <neutrino.h>

#include <coreapi/channels.h>
#include <driver/fontrenderer.h>
#include <driver/screen_max.h>
#include <gui/components/cc.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/keyboard_input.h>
#include <gui/widget/msgbox.h>
#include <gui/widget/stringinput.h>
#include <zapit/client/zapittools.h>
#include <zapit/getservices.h>

#include "bouqueteditor_bouquets.h"
#include "bouqueteditor_channels.h"

extern CBouquetManager *g_bouquetManager;

CBEBouquetWidget::CBEBouquetWidget()
{
	origPosition = 0;
	newPosition = 0;
	bouquetsChanged = 0;
	unsettled = 0;
	selected = 0;
	liststart = 0;
	state = beDefault;
	Bouquets = NULL;
	foot_hide = NONEXISTANT_LOCALE;
	foot_lock = NONEXISTANT_LOCALE;
	foot_rename = true;

	int iw, ih;
	action_icon_width = 0;
	frameBuffer->getIconSize(NEUTRINO_ICON_BUTTON_DUMMY_SMALL, &action_icon_width, &ih);

	status_icon_width = 0;
	frameBuffer->getIconSize(NEUTRINO_ICON_MARKER_HIDDEN, &iw, &ih);
	status_icon_width = std::max(status_icon_width, iw);
	frameBuffer->getIconSize(NEUTRINO_ICON_MARKER_LOCK, &iw, &ih);
	status_icon_width = std::max(status_icon_width, iw);
	frameBuffer->getIconSize(NEUTRINO_ICON_MARKER_RADIO, &iw, &ih);
	status_icon_width = std::max(status_icon_width, iw);
	frameBuffer->getIconSize(NEUTRINO_ICON_MARKER_TV, &iw, &ih);
	status_icon_width = std::max(status_icon_width, iw);
}

void CBEBouquetWidget::paintItem(int pos)
{
	int ypos = y + header_height + pos*item_height;
	unsigned int current = liststart + pos;

	bool i_selected	= current == selected;
	int i_radius	= RADIUS_NONE;

	fb_pixel_t color;
	fb_pixel_t bgcolor;

	getItemColors(color, bgcolor, i_selected);

	if (i_selected)
	{
		i_radius = RADIUS_LARGE;
	}
	else
	{
		bool has_channels = true;
		if (current < Bouquets->size())
			has_channels = (!(*Bouquets)[current]->tvChannels.empty()) || (!(*Bouquets)[current]->radioChannels.empty());

		if (!has_channels)
			color = COL_MENUCONTENTINACTIVE_TEXT;
	}

	if (i_radius)
		frameBuffer->paintBoxRel(x,ypos, width - SCROLLBAR_WIDTH, item_height, COL_MENUCONTENT_PLUS_0);
	frameBuffer->paintBoxRel(x,ypos, width - SCROLLBAR_WIDTH, item_height, bgcolor, i_radius);

	if (current < Bouquets->size())
	{
		if ((i_selected) && (state == beMoving))
			frameBuffer->paintIcon(NEUTRINO_ICON_BUTTON_YELLOW, x + OFFSET_INNER_MID, ypos, item_height);
		else
			frameBuffer->paintIcon(NEUTRINO_ICON_BUTTON_DUMMY_SMALL, x + OFFSET_INNER_MID, ypos, item_height);

		int text_offset = 2*OFFSET_INNER_MID + action_icon_width;
		item_font->RenderString(x + text_offset, ypos + item_height, width - text_offset - SCROLLBAR_WIDTH - 5*OFFSET_INNER_MID - 4*status_icon_width, (*Bouquets)[current]->bName, color);

		if ((*Bouquets)[current]->bHidden)
			frameBuffer->paintIcon(NEUTRINO_ICON_MARKER_HIDDEN, x + width - SCROLLBAR_WIDTH - OFFSET_INNER_MID - status_icon_width, ypos, item_height);

		if ((*Bouquets)[current]->bLocked != g_settings.parentallock_defaultlocked)
			frameBuffer->paintIcon(NEUTRINO_ICON_MARKER_LOCK, x + width - SCROLLBAR_WIDTH - 2*OFFSET_INNER_MID - 2*status_icon_width, ypos, item_height);

		if (!(*Bouquets)[current]->radioChannels.empty())
			frameBuffer->paintIcon(NEUTRINO_ICON_MARKER_RADIO, x + width - SCROLLBAR_WIDTH - 3*OFFSET_INNER_MID - 3*status_icon_width, ypos, item_height);

		if (!(*Bouquets)[current]->tvChannels.empty())
			frameBuffer->paintIcon(NEUTRINO_ICON_MARKER_TV, x + width - SCROLLBAR_WIDTH - 4*OFFSET_INNER_MID - 4*status_icon_width, ypos, item_height);
	}
}

void CBEBouquetWidget::paintItems()
{
	liststart = (selected/items_count)*items_count;

	for(unsigned int count = 0; count < items_count; count++)
		paintItem(count);

	int total_pages;
	int current_page;
	getScrollBarData(&total_pages, &current_page, Bouquets->size(), items_count, selected);
	paintScrollBar(x + width - SCROLLBAR_WIDTH, y + header_height, SCROLLBAR_WIDTH, body_height, total_pages, current_page);

	paintFoot(true);
}

void CBEBouquetWidget::paintHead()
{
	CBEGlobals::paintHead(g_Locale->getText(LOCALE_BOUQUETLIST_HEAD), NEUTRINO_ICON_EDIT);
}

void CBEBouquetWidget::paintFoot(bool changed_only)
{
	// The hide and the lock key say what they do to the bouquet under the
	// cursor. The lock is read against the default, as the icon of the row.
	// The bouquet of the favorites keeps its name, so no key offers a new one.
	neutrino_locale_t hide = LOCALE_BOUQUETEDITOR_HIDE;
	neutrino_locale_t lock = LOCALE_BOUQUETEDITOR_LOCK;
	bool rename = true;
	if (Bouquets && selected < Bouquets->size())
	{
		rename = !(*Bouquets)[selected]->bFav;
		if ((*Bouquets)[selected]->bHidden)
			hide = LOCALE_BOUQUETEDITOR_SHOW;
		if ((*Bouquets)[selected]->bLocked != g_settings.parentallock_defaultlocked)
			lock = LOCALE_BOUQUETEDITOR_UNLOCK_BOUQUET;
		else
			lock = LOCALE_BOUQUETEDITOR_LOCK_BOUQUET;
	}
	if (changed_only && hide == foot_hide && lock == foot_lock && rename == foot_rename)
		return;
	foot_hide = hide;
	foot_lock = lock;
	foot_rename = rename;

	std::vector<button_label> buttons;
	buttons.push_back({ NEUTRINO_ICON_BUTTON_RED,		LOCALE_BOUQUETEDITOR_DELETE });
	buttons.push_back({ NEUTRINO_ICON_BUTTON_GREEN,		LOCALE_BOUQUETEDITOR_ADD });
	buttons.push_back({ NEUTRINO_ICON_BUTTON_YELLOW,	LOCALE_BOUQUETEDITOR_MOVE });
	if (rename)
		buttons.push_back({ NEUTRINO_ICON_BUTTON_BLUE,	LOCALE_BOUQUETEDITOR_RENAME });
	buttons.push_back({ NEUTRINO_ICON_BUTTON_PAUSE,		hide });
	buttons.push_back({ NEUTRINO_ICON_BUTTON_STOP,		lock });

	CBEGlobals::paintFoot(buttons.size(), &buttons[0]);
}

void CBEBouquetWidget::updateSelection(unsigned int newpos)
{
	if (newpos == selected || newpos == (unsigned int)-1)
		return;

	unsigned int prev_selected = selected;
	selected = newpos;

	if (state == beDefault)
	{
		unsigned int oldliststart = liststart;
		liststart = (selected/items_count)*items_count;
		if (oldliststart != liststart)
		{
			paintItems();
		}
		else
		{
			paintItem(prev_selected - liststart);
			paintItem(selected - liststart);
			paintFoot(true);
		}
	}
	else
	{
		internalMoveBouquet(prev_selected, selected);
	}
}

int CBEBouquetWidget::exec(CMenuTarget* parent, const std::string & /*actionKey*/)
{
	neutrino_msg_t      msg;
	neutrino_msg_data_t data;

	int res = menu_return::RETURN_REPAINT;

	/* open already, below the window this was reached from: a second one
	   would hold and save the same lists */
	if (CNeutrinoApp::getInstance()->holdingSystemMsgs())
		return res;

	if (parent)
		parent->hide();

	/* The parental PIN first, unless PINs are never asked: the editor
	   sets and lifts the locks of channels and bouquets, which count in
	   every mode that asks. Asked on every opening, with nothing of the
	   editor held yet. */
	if (g_settings.parentallock_prompt != PARENTALLOCK_PROMPT_NEVER)
	{
		const int pin = askParentalPin(LOCALE_PARENTALLOCK_BEDIT_PIN_HINT);
		if (pin != menu_return::RETURN_NONE)
			return pin;
	}

	/* Held until this returns, past the save or the discard: until then the
	   bouquets carry changes of this editor that no file holds yet, and the
	   editor points into them. */
	coreapi::editgate::BoxEdit edit;
	if (!CNeutrinoApp::getInstance()->takeBouquetEdit(edit))
		return res;
	/* Standby, shutdown, a restart and the like wait from here on until the
	   editors are closed and their changes saved, and run after exec. */
	CNeutrinoApp::SystemMsgHold hold;
	state = beDefault;
	leave_all = false;
	unsettled = 0;

	bool loop = true;

	// Without check, it would crash if no channels are available (verified on generic pc without tuner)
#if 0
	// for tests, enable this block
	static CBouquetManager bm;
	g_bouquetManager = &bm;
	Bouquets = &g_bouquetManager->Bouquets;
#endif
	if (g_bouquetManager)
	{
		Bouquets = &g_bouquetManager->Bouquets;

		init();

		paintHead();
		paintBody();
		paintFoot();
		paintItems();
	}
	else
	{
		loop = false;
		if (showError("No channels available"))
			leave_all = true;
	}

	bouquetsChanged = false;

	uint64_t timeoutEnd = CRCInput::calcTimeoutEnd(*timeout_ptr);

	while (loop)
	{
		if (mustLeave())
		{
			leaveNow();
			break;
		}
		g_RCInput->getMsgAbsoluteTimeout(&msg, &data, &timeoutEnd);

		if (msg <= CRCInput::RC_MaxRC)
			timeoutEnd = CRCInput::calcTimeoutEnd(*timeout_ptr);

		if ((msg == CRCInput::RC_timeout) || (msg == (neutrino_msg_t)g_settings.key_channelList_cancel))
		{
			if (state == beDefault)
			{
				if (bouquetsChanged)
				{
					int result = ShowMsg(LOCALE_BOUQUETEDITOR_NAME, LOCALE_BOUQUETEDITOR_SAVECHANGES, CMsgBox::mbrYes, CMsgBox::mbYesNoCancel, NULL, 600);

					switch(result)
					{
						case CMsgBox::mbrYes:
						{
							loop=false;
							saveChanges();
							break;
						}
						case CMsgBox::mbrNo:
						{
							loop=false;
							discardChanges();
							break;
						}
						case CMsgBox::mbrCancel:
						{
							paintHead();
							paintBody();
							paintFoot();
							paintItems();
							break;
						}
					}
				}
				else
				{
					loop = false;
				}
			}
			else if (state == beMoving)
			{
				cancelMoveBouquet();
			}
		}
		else if (msg == CRCInput::RC_up || msg == (neutrino_msg_t)g_settings.key_pageup ||
			 msg == CRCInput::RC_down || msg == (neutrino_msg_t)g_settings.key_pagedown)
		{
			int new_selected = UpDownKey(*Bouquets, msg, items_count, selected);
			updateSelection(new_selected);
		}
		else if (msg == (neutrino_msg_t) g_settings.key_list_start || msg == (neutrino_msg_t) g_settings.key_list_end)
		{
			if (!(Bouquets->empty()))
			{
				int new_selected = msg == (neutrino_msg_t) g_settings.key_list_start ? 0 : Bouquets->size() - 1;
				updateSelection(new_selected);
			}
		}
		else if (msg == CRCInput::RC_red)
		{
			if (state == beDefault)
				deleteBouquet();
		}
		else if (msg == CRCInput::RC_green)
		{
			if (state == beDefault)
				addBouquet();
		}
		else if (msg == CRCInput::RC_yellow)
		{
			if (selected < Bouquets->size()) /* Bouquets->size() might be 0 */
			{
				liststart = (selected/items_count)*items_count;
				if (state == beDefault)
					beginMoveBouquet();
				else if (state == beMoving)
					finishMoveBouquet();
				paintItem(selected - liststart);
			}
		}
		else if (msg == CRCInput::RC_blue)
		{
			if (selected < Bouquets->size()) /* Bouquets->size() might be 0 */
			{
				if (state == beDefault)
					renameBouquet();
			}
		}
		else if (msg == CRCInput::RC_pause || msg == CRCInput::RC_playpause)
		{
			if (selected < Bouquets->size()) /* Bouquets->size() might be 0 */
			{
				if (state == beDefault)
					switchHideBouquet();
			}
		}
		else if (msg == CRCInput::RC_stop)
		{
			if (selected < Bouquets->size()) /* Bouquets->size() might be 0 */
			{
				if (state == beDefault)
					switchLockBouquet();
			}
		}
		else if (msg == CRCInput::RC_ok)
		{
			if (state == beDefault)
			{
				if (selected < Bouquets->size()) /* Bouquets->size() might be 0 */
				{
					std::string ChannelWidgetCaption = (*Bouquets)[selected]->bName;
#if 0
					if (!(*Bouquets)[selected]->tvChannels.empty())
					{
						ChannelWidgetCaption = ChannelWidgetCaption + " => TV";
						if (!(*Bouquets)[selected]->radioChannels.empty())
							ChannelWidgetCaption = ChannelWidgetCaption + " / Radio";
					}
					else if (!(*Bouquets)[selected]->radioChannels.empty())
					{
						ChannelWidgetCaption = ChannelWidgetCaption + " => Radio";
					}
#endif

					CBEChannelWidget* channelWidget = new CBEChannelWidget(ChannelWidgetCaption, selected);
					if (channelWidget->exec(this, "") == menu_return::RETURN_EXIT_ALL)
						leave_all = true;
					selected = channelWidget->getBouquet();
					if (channelWidget->hasChanged())
						bouquetsChanged = true;
					delete channelWidget;
					paintHead();
					paintBody();
					paintFoot();
					paintItems();

					timeoutEnd = CRCInput::calcTimeoutEnd(*timeout_ptr);
				}
			}
			else if (state == beMoving)
			{
				finishMoveBouquet();
			}
		}
		else if (CRCInput::isNumeric(msg))
		{
			if (state == beDefault)
			{
				//kein pushback - wenn man versehentlich wo draufkommt is die edit-arbeit umsonst
				//selected = oldselected;
				//g_RCInput->postMsg(msg, data);
				//loop=false;
			}
			else if (state == beMoving)
			{
				cancelMoveBouquet();
			}
		}
		else if (CNeutrinoApp::getInstance()->listModeKey(msg))
		{
			// do nothing
		}
		else
		{
			if (CNeutrinoApp::getInstance()->handleMsg(msg, data) & messages_return::cancel_all)
				leave_all = true;
		}
	}
	// also for a message held while the editor closed the ordinary way
	if (mustLeave())
		res = menu_return::RETURN_EXIT_ALL;
	hide();
	ResetModules();
	// A save or discard the daemon did not confirm keeps the gate until it does.
	if (unsettled)
		CNeutrinoApp::getInstance()->keepUntilSettled(edit, unsettled);
	return res;
}

void CBEBouquetWidget::deleteBouquet()
{
	if (selected >= Bouquets->size()) /* Bouquets->size() might be 0 */
		return;

	if (ShowMsg(LOCALE_FILEBROWSER_DELETE, (*Bouquets)[selected]->bName, CMsgBox::mbrNo, CMsgBox::mbYes|CMsgBox::mbNo)!=CMsgBox::mbrYes)
		return;

	g_bouquetManager->deleteBouquet(selected);
	Bouquets = &g_bouquetManager->Bouquets;
	if (selected >= Bouquets->size())
		selected = Bouquets->empty() ? 0 : (Bouquets->size() - 1);
	bouquetsChanged = true;
	paintItems();
}

void CBEBouquetWidget::addBouquet()
{
	std::string newName = inputName("", LOCALE_BOUQUETEDITOR_BOUQUETNAME);
	if (!newName.empty())
	{
		const CZapitBouquet *added = g_bouquetManager->addBouquet(newName, true);
		Bouquets = &g_bouquetManager->Bouquets;
		// it stands behind the user's other bouquets, before those of the providers
		selected = 0;
		for (unsigned int i = 0; i < Bouquets->size(); i++)
			if ((*Bouquets)[i] == added)
				selected = i;
		bouquetsChanged = true;
	}
	paintHead();
	paintBody();
	paintFoot();
	paintItems();
}

void CBEBouquetWidget::beginMoveBouquet()
{
	state = beMoving;
	origPosition = selected;
	newPosition = selected;
}

void CBEBouquetWidget::finishMoveBouquet()
{
	state = beDefault;
	if (newPosition != origPosition)
	{
		Bouquets = &g_bouquetManager->Bouquets;
		bouquetsChanged = bouquetsChanged | true;
	}
	paintItems();
}

void CBEBouquetWidget::cancelMoveBouquet()
{
	state = beDefault;
	internalMoveBouquet(newPosition, origPosition);
	bouquetsChanged = bouquetsChanged | false;
}

void CBEBouquetWidget::internalMoveBouquet(unsigned int fromPosition, unsigned int toPosition)
{
	if ((int) toPosition == -1)
		return;
	if (toPosition == Bouquets->size())
		return;

	g_bouquetManager->moveBouquet(fromPosition, toPosition);
	Bouquets = &g_bouquetManager->Bouquets;
	//bouquetsChanged = true;
	selected = toPosition;
	newPosition = toPosition;
	paintItems();
}

void CBEBouquetWidget::renameBouquet()
{
	if ((*Bouquets)[selected]->bFav)
		return;

	/* The bouquet's number and its name as the input opens, to know it again
	   after it: the input runs a message loop of its own, and a reload or a
	   change sent over the network may rebuild the list or move the bouquets
	   meanwhile. The number is never given to another bouquet; an address can
	   be, to one made since. */
	const unsigned int serial = (*Bouquets)[selected]->serial;
	const std::string oldName = (*Bouquets)[selected]->Name;
	std::string newName = inputName(oldName.c_str(), LOCALE_BOUQUETEDITOR_NEWBOUQUETNAME);
	{
		/* Under the channel lock, which threads other than this one read the
		   bouquet names under, and only around the write. Only the bouquet the
		   input was opened for is renamed: still at its position and still
		   under its old name. One that went or moved is left alone, and so is
		   whatever stands at the position now; a cancelled input hands the old
		   name back and renames nothing. Through setName, which moves both
		   names as the channel daemon's rename does. */
		CServiceManager::ChannelGuard guard;
		if (selected < g_bouquetManager->Bouquets.size())
		{
			CZapitBouquet *bouquet = g_bouquetManager->Bouquets[selected];
			if (bouquet->serial == serial && bouquet->Name == oldName && newName != oldName)
			{
				CBouquetManager::forgetNamesLocked(BouquetList(1, bouquet));
				bouquet->setName(newName);
				bouquet->bUser = true;
				bouquetsChanged = true;
			}
		}
	}
	paintHead();
	paintBody();
	paintFoot();
	paintItems();
}

void CBEBouquetWidget::switchHideBouquet()
{
	{
		// Under the channel lock, which other threads read the flag under,
		// and with the position checked in the same hold. A change only
		// when one was turned.
		CServiceManager::ChannelGuard guard;
		if (selected < Bouquets->size()) {
			(*Bouquets)[selected]->bHidden = !(*Bouquets)[selected]->bHidden;
			bouquetsChanged = true;
		}
	}
	paintItems();
}

void CBEBouquetWidget::switchLockBouquet()
{
	// Read and turned in one hold of the channel lock, as hiding above.
	if (g_bouquetManager->toggleBouquetLock(selected))
		bouquetsChanged = true;
	paintItems();
}

std::string CBEBouquetWidget::inputName(const char * const defaultName, const neutrino_locale_t caption)
{
	std::string Name = defaultName;

	CKeyboardInput * nameInput = new CKeyboardInput(caption, &Name);
	// closed unsaved, the input hands the old name back
	if (nameInput->exec(this, "") == menu_return::RETURN_EXIT_ALL)
		leave_all = true;
	delete nameInput;

	return std::string(Name);
}

void CBEBouquetWidget::saveChanges(bool show_error)
{
	CHintBox hintBox(LOCALE_BOUQUETEDITOR_NAME, g_Locale->getText(LOCALE_BOUQUETEDITOR_SAVINGCHANGES), 480); // UTF-8
	hintBox.paint();
	const bool saved = g_Zapit->saveBouquets();
	if (!saved)
		printf("[bouqueteditor] saving the bouquet files failed\n");

	/* Whoever is reading this box over the network holds the list this editor
	   has just changed, and nothing else on the way out of here would tell
	   them. Said whether or not the files came out, because what a reader is
	   holding is the list the box is running, and that one changed either way.

	   Still under the box that says it is saving, because it waits for the
	   channel stack to have finished numbering the lists again, and that is
	   part of the saving rather than something after it. */
	if (!coreapi::channels::announceBouquetsChanged().ok())
		unsettled |= CNeutrinoApp::SETTLED_PUBLISH;

	hintBox.hide();

	// The editor closes after this, so a viewer who is not told here is told
	// nowhere: what was moved or renamed is in the running list, and the files
	// may not hold it, or not safely.
	if (!saved)
	{
		if (show_error && showError(g_Locale->getText(LOCALE_BOUQUETEDITOR_SAVEFAILED)))
			leave_all = true;
	}
}

void CBEBouquetWidget::leaveNow()
{
	if (state == beMoving)
		finishMoveBouquet();
	if (bouquetsChanged)
		saveChanges(false);
}

void CBEBouquetWidget::discardChanges()
{
	CHintBox hintBox(LOCALE_BOUQUETEDITOR_NAME, g_Locale->getText(LOCALE_BOUQUETEDITOR_DISCARDINGCHANGES), 480); // UTF-8
	hintBox.paint();
	g_Zapit->restoreBouquets();
	/* The changes thrown away were in the running list while the editor was
	   open, so a reader over the network may hold them; and the daemon reads
	   the files back into new bouquets and says nothing to the screens, whose
	   lists still point at the old ones. Both are told once the daemon has
	   confirmed that it read the files back: readers under the box that says
	   it is discarding, the screens by the event they rebuild on, as after a
	   save. Without that answer the lists may still be in the middle of it,
	   and the thread that keeps the hold tells both once it has come. */
	if (coreapi::channels::announceBouquetsChanged().ok())
		g_RCInput->postMsg(NeutrinoMessages::EVT_BOUQUETSCHANGED, 0);
	else
		unsettled |= CNeutrinoApp::SETTLED_PUBLISH | CNeutrinoApp::SETTLED_REBUILD;
	hintBox.hide();
}
