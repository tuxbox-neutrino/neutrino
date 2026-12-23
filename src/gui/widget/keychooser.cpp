/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'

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

#include <gui/widget/keychooser.h>

#include <global.h>
#include <neutrino.h>

#include <gui/widget/hintbox.h>

CKeyChooser::CKeyChooser(unsigned int * const Key, const neutrino_locale_t title, const std::string & Icon) : CMenuWidget(title, Icon)
{
	key = Key;
	// the row of the current key below reads it whenever it is painted
	keyName = CRCInput::getKeyName(*key);
	keyItem = NULL;

	addIntroItems();
	addItem(new CMenuDForwarder(LOCALE_KEYCHOOSERMENU_SETNEW,  true, NULL, new CKeyChooserItem(key, LOCALE_KEYCHOOSER_HEAD)));
	addItem(new CMenuDForwarder(LOCALE_KEYCHOOSERMENU_SETNONE, true, NULL, new CKeyRemoverItem(key)));
	addItem(GenericMenuSeparatorLine);
	currentKeyItem = new CMenuForwarder(LOCALE_KEYCHOOSERMENU_CURRENTKEY, false, keyName);
	addItem(currentKeyItem);
	updateKey();
}

CKeyChooser::~CKeyChooser()
{
}

void CKeyChooser::updateKey()
{
	keyName = CRCInput::getKeyName(*key);
	const char *icon = getKeyIcon(*key);
	currentKeyItem->setInfoIconRight(icon);
	if (keyItem)
		keyItem->setInfoIconRight(icon);
}

void CKeyChooser::paint()
{
	updateKey();
	CMenuWidget::paint();
}

void CKeyChooser::reinitName()
{
	updateKey();
}

void CKeyChooser::setKeyItem(CMenuItem * const Item)
{
	keyItem = Item;
	updateKey();
}

const char * CKeyChooser::getKeyIcon(const unsigned int Key)
{
	switch (Key & ~CRCInput::RC_Repeat)
	{
		case CRCInput::RC_0:		return NEUTRINO_ICON_BUTTON_0;
		case CRCInput::RC_1:		return NEUTRINO_ICON_BUTTON_1;
		case CRCInput::RC_2:		return NEUTRINO_ICON_BUTTON_2;
		case CRCInput::RC_3:		return NEUTRINO_ICON_BUTTON_3;
		case CRCInput::RC_4:		return NEUTRINO_ICON_BUTTON_4;
		case CRCInput::RC_5:		return NEUTRINO_ICON_BUTTON_5;
		case CRCInput::RC_6:		return NEUTRINO_ICON_BUTTON_6;
		case CRCInput::RC_7:		return NEUTRINO_ICON_BUTTON_7;
		case CRCInput::RC_8:		return NEUTRINO_ICON_BUTTON_8;
		case CRCInput::RC_9:		return NEUTRINO_ICON_BUTTON_9;
		case CRCInput::RC_red:		return NEUTRINO_ICON_BUTTON_RED;
		case CRCInput::RC_green:	return NEUTRINO_ICON_BUTTON_GREEN;
		case CRCInput::RC_yellow:	return NEUTRINO_ICON_BUTTON_YELLOW;
		case CRCInput::RC_blue:		return NEUTRINO_ICON_BUTTON_BLUE;
		case CRCInput::RC_ok:		return NEUTRINO_ICON_BUTTON_OKAY;
		case CRCInput::RC_home:		return NEUTRINO_ICON_BUTTON_HOME;
		case CRCInput::RC_setup:	return NEUTRINO_ICON_BUTTON_MENU;
		case CRCInput::RC_info:		return NEUTRINO_ICON_BUTTON_INFO;
		case CRCInput::RC_epg:		return NEUTRINO_ICON_BUTTON_EPG;
		case CRCInput::RC_help:		return NEUTRINO_ICON_BUTTON_HELP;
		case CRCInput::RC_up:		return NEUTRINO_ICON_BUTTON_UP;
		case CRCInput::RC_down:		return NEUTRINO_ICON_BUTTON_DOWN;
		case CRCInput::RC_left:		return NEUTRINO_ICON_BUTTON_LEFT;
		case CRCInput::RC_right:	return NEUTRINO_ICON_BUTTON_RIGHT;
		case CRCInput::RC_spkr:		return NEUTRINO_ICON_BUTTON_MUTE;
		case CRCInput::RC_standby:	return NEUTRINO_ICON_BUTTON_POWER;
		case CRCInput::RC_play:		return NEUTRINO_ICON_BUTTON_PLAY;
		case CRCInput::RC_pause:	return NEUTRINO_ICON_BUTTON_PAUSE;
		case CRCInput::RC_stop:		return NEUTRINO_ICON_BUTTON_STOP;
		case CRCInput::RC_rewind:	return NEUTRINO_ICON_BUTTON_BACKWARD;
		case CRCInput::RC_forward:	return NEUTRINO_ICON_BUTTON_FORWARD;
		case CRCInput::RC_record:	return NEUTRINO_ICON_BUTTON_RECORD_ACTIVE;
		case CRCInput::RC_timer:	return NEUTRINO_ICON_BUTTON_TIMER;
		case CRCInput::RC_page_up:	return NEUTRINO_ICON_BUTTON_PAGE_UP;
		case CRCInput::RC_page_down:	return NEUTRINO_ICON_BUTTON_PAGE_DOWN;
		case CRCInput::RC_plus:		return NEUTRINO_ICON_BUTTON_VOLUME_UP;
		case CRCInput::RC_minus:	return NEUTRINO_ICON_BUTTON_VOLUME_DOWN;
		case CRCInput::RC_playpause:	return NEUTRINO_ICON_BUTTON_PLAYPAUSE;
		case CRCInput::RC_next:
		case CRCInput::RC_nextsong:	return NEUTRINO_ICON_BUTTON_NEXT;
		case CRCInput::RC_prev:
		case CRCInput::RC_previoussong:	return NEUTRINO_ICON_BUTTON_PREV;
		case CRCInput::RC_tv:		return NEUTRINO_ICON_BUTTON_TV;
		case CRCInput::RC_radio:	return NEUTRINO_ICON_BUTTON_RADIO;
		case CRCInput::RC_text:		return NEUTRINO_ICON_BUTTON_TEXT;
		case CRCInput::RC_audio:	return NEUTRINO_ICON_BUTTON_AUDIO;
		case CRCInput::RC_video:	return NEUTRINO_ICON_BUTTON_VIDEO;
		case CRCInput::RC_sub:		return NEUTRINO_ICON_BUTTON_SUBTITLE;
		case CRCInput::RC_mode:		return NEUTRINO_ICON_BUTTON_MODE;
		case CRCInput::RC_sat:		return NEUTRINO_ICON_BUTTON_SAT;
		case CRCInput::RC_pvr:		return NEUTRINO_ICON_BUTTON_PVR;
		case CRCInput::RC_favorites:	return NEUTRINO_ICON_BUTTON_FAVORITES;
		case CRCInput::RC_sleep:	return NEUTRINO_ICON_BUTTON_SLEEP;
		case CRCInput::RC_games:	return NEUTRINO_ICON_BUTTON_GAMES;
		case CRCInput::RC_recall:	return NEUTRINO_ICON_BUTTON_RECALL;
		case CRCInput::RC_back:		return NEUTRINO_ICON_BUTTON_BACK;
		case CRCInput::RC_bookmarks:	return NEUTRINO_ICON_BUTTON_BOOKMARKS;
		case CRCInput::RC_www:		return NEUTRINO_ICON_BUTTON_WWW;
		default:			return NULL;
	}
}

int CKeyChooserItem::exec(CMenuTarget* parent, const std::string &)
{
	neutrino_msg_t      msg;
	neutrino_msg_data_t data;

	uint64_t timeoutEnd;

	int res = menu_return::RETURN_REPAINT;

	if (parent)
		parent->hide();

	// 10 seconds to choose a new key
	int timeout = 10;

	CHintBox hintbox(name, LOCALE_KEYCHOOSER_TEXT, HINTBOX_MIN_WIDTH, NEUTRINO_ICON_SETTINGS, NEUTRINO_ICON_HINT_KEYS);
	hintbox.setTimeOut(timeout, true);
	hintbox.paint();

	g_RCInput->clearRCMsg();
	g_RCInput->setLongPressAny(true);

	timeoutEnd = CRCInput::calcTimeoutEnd(timeout);

	hintbox.initTimeOutBar();

	get_Message:
	g_RCInput->getMsgAbsoluteTimeout( &msg, &data, &timeoutEnd );

	if (msg != CRCInput::RC_timeout)
	{
		if ((msg >0 ) && (msg <= CRCInput::RC_MaxRC))
			*key = msg;
		else
		{
			hintbox.holdTimeOutBar();
			if (CNeutrinoApp::getInstance()->handleMsg(msg, data) & messages_return::cancel_all)
				res = menu_return::RETURN_EXIT_ALL;
			else
			{
				hintbox.resumeTimeOutBar(timeoutEnd);
				goto get_Message;
			}
		}
	}

	g_RCInput->setLongPressAny(false);
	hintbox.disableTimeOutBar();
	hintbox.hide();
	return res;
}

int CKeyRemoverItem::exec(CMenuTarget* parent, const std::string &)
{
	/* the chooser may get narrower without the key: clear its old area */
	if (parent)
		parent->hide();
	*key = (unsigned int)CRCInput::RC_nokey;
	return menu_return::RETURN_REPAINT;
}
