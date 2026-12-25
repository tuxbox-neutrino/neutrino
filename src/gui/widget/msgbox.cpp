/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean

	Initial implementation as an interface of the CMsgBox class
	Copyright (C) 2005 Günther
	Günther@tuxbox.berlios.org

	Implementation of CComponent Window class.
	Copyright (C) 2014-2017, 2023 Thilo Graf 'dbt'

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

#include "msgbox.h"
#include <system/debug.h>
#include <driver/abstime.h>
#include <system/settings.h>

#define MAX_WINDOW_WIDTH  (g_settings.screen_EndX - g_settings.screen_StartX )
#define MAX_WINDOW_HEIGHT (g_settings.screen_EndY - g_settings.screen_StartY - 40)

#define MIN_WINDOW_WIDTH  (MAX_WINDOW_WIDTH>>1)
#define MIN_WINDOW_HEIGHT 40

using namespace std; /* TODO: remove all std:: prefixes in this file */

CMsgBox::CMsgBox(	const char* Text,
			const char* Title,
			const char* Icon,
			const char* Picon,
			const int& Width,
			const int& Height,
			const int& ShowButtons,
			const msg_result_t& Default_result,
			const int& Text_mode,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width) : CHintBox(	Title,
								Text,
								Width,
								Icon,
								Picon,
								0,
								Text_mode,
								W_FRAME,
								color_frame,
								color_body,
								color_shadow,
								frame_width)
{
	init(Height, ShowButtons, Default_result);
}

CMsgBox::CMsgBox(	const char* Text,
			const neutrino_locale_t locale_Title,
			const char* Icon,
			const char* Picon,
			const int& Width,
			const int& Height,
			const int& ShowButtons,
			const msg_result_t& Default_result,
			const int& Text_mode,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width) : CHintBox(	locale_Title,
								Text,
								Width,
								Icon,
								Picon,
								0,
								Text_mode,
								W_FRAME,
								color_frame,
								color_body,
								color_shadow,
								frame_width)
{
	init(Height, ShowButtons, Default_result);
}

void CMsgBox::init(	const int& Height,
			const int& ShowButtons,
			const msg_result_t& Default_result)
{
	cc_item_type.name = "msgbox";

	initTimeOut();
	close_on_standby = false;
	stand_alone = false;

	//enable footer and add its height
	showFooter(true);
#if 0
	ccw_h_footer = ccw_footer->getHeight()+OFFSET_INNER_MID;
	ccw_footer->setHeight(ccw_h_footer);
#endif
	btn_enable_bg = true;
	ccw_col_footer = ccw_body->getColorBody();
	ccw_footer->doPaintBg(false);
	int h_current = height;
	h_current += ccw_footer->getHeight();
	height = max(max(MSGBOX_MIN_HEIGHT, Height), h_current);
	ccw_footer->ButtonsOnTop(true);

	//ensure matching height for screen
	height = min(MAX_WINDOW_HEIGHT, height);
	width = min(MAX_WINDOW_WIDTH, width);

	shadow = CC_SHADOW_ON;

	//set result
	result = default_result = Default_result;

	//add and initialize footer buttons with required buttons and basic properties
	if (ShowButtons > -1)
		mb_show_button = ShowButtons;
	initButtons();
}

void CMsgBox::initTimeOut()
{
	timeout		= NO_TIMEOUT;
	enable_timeout_result = false;
}

void CMsgBox::initButtons()
{
	button_label_cc btn;
	vector<button_label_cc> v_buttons;

	//evaluate combinations
	if (mb_show_button & mbAll)
		mb_show_button = (mbOk|mbYes|mbNo|mbCancel|mbBack); //stupid! only demo
	if (mb_show_button & mbOKCancel)
		mb_show_button = (mbOk|mbCancel);
	if (mb_show_button & mbYesNoCancel)
		mb_show_button = (mbYes|mbNo|mbCancel);
	if (mb_show_button & mbYesNo)
		mb_show_button = (mbYes|mbNo);

	//assign button text, result values, direct keys and alternate keys
	if (mb_show_button & mbOk){
		btn.button = NEUTRINO_ICON_BUTTON_OKAY;
		btn.text = BTN_TEXT(mbOk);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_ok);
		btn.btn_result = mbrOk;
		btn.btn_alias = mbOk;
		v_buttons.push_back(btn);
	}
	if (mb_show_button & mbNo){
		btn.button = NEUTRINO_ICON_BUTTON_RED;
		btn.text = BTN_TEXT(mbNo);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_red);
		btn.directKeys.push_back(CRCInput::RC_back);
		btn.directKeys.push_back(CRCInput::RC_home);
		btn.btn_result = mbrNo;
		btn.btn_alias = mbNo;
		v_buttons.push_back(btn);
	}
	if (mb_show_button & mbYes){
		btn.button = NEUTRINO_ICON_BUTTON_GREEN;
		btn.text = BTN_TEXT(mbYes);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_green);
		btn.directKeys.push_back(CRCInput::RC_ok);
		btn.btn_result = mbrYes;
		btn.btn_alias = mbYes;
		v_buttons.push_back(btn);
	}
	if (mb_show_button & mbCancel){
		btn.button = NEUTRINO_ICON_BUTTON_HOME;
		btn.text = BTN_TEXT(mbCancel);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_back);
		btn.directKeys.push_back(CRCInput::RC_home);
		btn.directKeys.push_back(CRCInput::RC_setup);
		btn.btn_result = mbrCancel;
		btn.btn_alias = mbCancel;
		v_buttons.push_back(btn);
	}
	if (mb_show_button & mbBack){
		btn.button = NEUTRINO_ICON_BUTTON_HOME;
		btn.text = BTN_TEXT(mbBack);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_back);
		btn.directKeys.push_back(CRCInput::RC_home);
		btn.btn_result = mbrBack;
		btn.btn_alias = mbBack;
		v_buttons.push_back(btn);
	}
	if (mb_show_button & mbNoYes){
		btn.button = NEUTRINO_ICON_BUTTON_RED;
		btn.text = BTN_TEXT(mbYes);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_red);
		btn.directKeys.push_back(CRCInput::RC_ok);
		btn.btn_result = mbrYes;
		btn.btn_alias = mbYes;
		v_buttons.push_back(btn);

		btn.button = NEUTRINO_ICON_BUTTON_GREEN;
		btn.text = BTN_TEXT(mbNo);
		btn.directKeys.clear();
		btn.directKeys.push_back(CRCInput::RC_green);
		btn.directKeys.push_back(CRCInput::RC_back);
		btn.directKeys.push_back(CRCInput::RC_home);
		btn.btn_result = mbrNo;
		btn.btn_alias = mbNo;
		v_buttons.push_back(btn);
	}

	// the button font grows with the OSD resolution, so the width has to as well
	ccw_footer->setButtonLabels(v_buttons, 0, frameBuffer->scale2Res(125));

	//show buttons with background and shadow
	ccw_footer->enableButtonBg(btn_enable_bg);
	ccw_footer->enableButtonShadow(CC_SHADOW_ON, OFFSET_SHADOW/2, true);

	//set position of meassage window and refresh window properties
	setCenterPos(CC_ALONG_X);
	y = frameBuffer->getScreenY() + ((frameBuffer->getScreenHeight() - height) >> 2),
	Refresh();

	//set the 1st button as default selected button
	ccw_footer->SetSelectedButton(0);

	//define default selected button from default_result
	if (v_buttons.size() > 1){
		for (size_t i = 0; i< v_buttons.size(); i++){
			if (v_buttons[i].btn_result == default_result){
				ccw_footer->SetSelectedButton(i);
				break;
			}
		}
	}
}



void CMsgBox::enableDefaultResultOnTimeOut(bool enable)
{
	enable_timeout_result = enable;
}

CComponentsButton* CMsgBox::getButtonByDirectKey(const neutrino_msg_t& msg)
{
	if (!ccw_footer || !ccw_footer->getButtonChainObject())
		return NULL;

	CComponentsButton *found = NULL;
	for (size_t i = 0; i < ccw_footer->getButtonChainObject()->size(); i++)
	{
		CComponentsButton *btn_action = ccw_footer->getButtonLabel(i);
		if (btn_action && btn_action->hasButtonDirectKey(msg))
			found = btn_action;
	}
	return found;
}

CMsgBox::msg_result_t CMsgBox::getBackResult()
{
	CComponentsButton *btn_back = getButtonByDirectKey(CRCInput::RC_back);
	return btn_back ? (msg_result_t)btn_back->getButtonResult() : mbrCancel;
}

int CMsgBox::exec()
{
	neutrino_msg_t      msg;
	neutrino_msg_data_t data;
	int res = menu_return::RETURN_REPAINT;

	CComponentsButton *btn = ccw_footer->getSelectedButtonObject();
	if (btn)
		btn->setButtonAlias(mb_show_button);

	int selected = ccw_footer->getSelectedButton();
	if (timeout == NO_TIMEOUT)
		timeout = 0;
	if (timeout == DEFAULT_TIMEOUT)
		timeout = g_settings.timing[SNeutrinoSettings::TIMING_STATIC_MESSAGES];

	uint64_t timeoutEnd = CRCInput::calcTimeoutEnd(timeout);

	if (timeout > 0)
		initTimeOutBar();

	bool loop = true;
	while (loop)
	{
		// a message held for the bouquet editors below closes the box
		if (CNeutrinoApp::getInstance()->systemMsgWaiting())
		{
			result = getBackResult();
			res = menu_return::RETURN_EXIT_ALL;
			break;
		}
		g_RCInput->getMsgAbsoluteTimeout( &msg, &data, &timeoutEnd );

		//***timeout result***
		if (msg == CRCInput::RC_timeout)
		{
			if (timeout > 0)
			{
				result = enable_timeout_result ? default_result : mbrTimeout;
				loop = false;
			}
		}
		//***no key: nothing to do, but it must not reach the application either***
		else if (msg == CRCInput::RC_nokey)
		{
		}
		//***nobody there to hand it to or to go back to: only a payload is left to free***
		else if (stand_alone && (msg > CRCInput::RC_MaxRC || CNeutrinoApp::getInstance()->backKey(msg)))
		{
			if (msg >= CRCInput::RC_WithData && msg < CRCInput::RC_WithDataEnd)
				delete[] (unsigned char *) data;
		}
		/* A timer tick belongs to whoever armed the timer and says nothing
		   about the screen: the infobar's second timer, for one, fires every
		   second for as long as the infobar stands under this box. Hand it
		   on the way CMenuWidget does, but neither repaint nor restart the
		   deadline for it -- doing so made the box flicker once a second
		   and kept it from ever timing out. A note of the SAT>IP server is
		   of that kind: the application takes it into its list of devices
		   and draws nothing, and a device that keeps asking brings one
		   after the other. */
		else if (msg == NeutrinoMessages::EVT_TIMER || msg == NeutrinoMessages::EVT_SATIP_ACCESS)
		{
			const bool awake = CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby;
			if (CNeutrinoApp::getInstance()->handleMsg(msg, data) & messages_return::cancel_all)
			{
				result = getBackResult();
				res  = menu_return::RETURN_EXIT_ALL;
				loop = false;
			}
			else if (close_on_standby && awake && CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
			{
				result = getBackResult();
				loop = false;
			}
		}
		/* Everything else above the key range belongs to the application:
		   events and the messages other components send. The box has nothing to
		   do with them and must not swallow them -- CNeutrinoApp::handleMsg is
		   also the only place that frees the payload a message carries. Both
		   sentinels above are numerically greater than RC_MaxRC, which is why
		   they are taken out of the way first. */
		else if (msg > CRCInput::RC_MaxRC)
		{
			/* The bar is a timer that paints every 100ms, and handleMsg may
			   paint, may block and may end the process (SHUTDOWN reaches
			   ExitRun, which clears the progress bar cache and repaints the
			   framebuffer before it exits). Stop it for the duration. */
			uint64_t t_app = time_monotonic_us();
			clearTimeOutBar();

			const bool awake = CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_standby;
			int handled = CNeutrinoApp::getInstance()->handleMsg(msg, data);

			if (handled & messages_return::cancel_all)
			{
				dprintf(DEBUG_INFO, "\033[32m[CMsgBox]   [%s - %d]  messages_return::cancel_all\033[0m\n", __func__, __LINE__);
				result = getBackResult();
				res  = menu_return::RETURN_EXIT_ALL;
				loop = false;
			}
			/* A standby that began with this message has cleared the screen
			   and frozen it. A box that is to end with it ends here: drawn
			   anew, its bar and its button icons stayed on that screen, and
			   nobody is there to answer it. */
			else if (close_on_standby && awake && CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
			{
				result = getBackResult();
				loop = false;
			}
			else
			{
				/* handleMsg opens dialogs of its own for several messages and
				   still returns unhandled for some of them, so its return value
				   does not say whether the screen was touched. A CMenuWidget
				   does not save its background by default and erases its area
				   when it hides, so repaint unconditionally. A plain paint()
				   would only refresh the foreground; hide() resets the paint
				   state so the following paint draws the box in full. */
				hide();
				paint(SaveBg());

				/* The deadline is the caller's, not the application's. The
				   application is credited with the time it spent here, no more.
				   Restarting the deadline instead kept a box from ever timing
				   out in live TV: the infoviewer keeps a repeating 60 s LCD
				   timer armed, the inactivity shutdown box runs 60 s as well,
				   and a repeating timer is re-armed from the moment it fired --
				   always a few milliseconds ahead of a deadline restarted after
				   handleMsg. The tick won that race every round, the bar
				   started over just before it ran out, and the machine never
				   went to standby. */
				timeoutEnd += time_monotonic_us() - t_app;

				/* The bar comes back where it was, on the ticks' own scale of
				   10 per second. Signed 64-bit on purpose: timeout * 1000000
				   overflows int from 2148 s on, and the remaining time can be
				   negative, since a message already queued is still delivered
				   after the deadline has passed. */
				if (timeout > 0)
				{
					int64_t remaining = (int64_t)timeoutEnd - (int64_t)time_monotonic_us();
					int64_t ticks = ((int64_t)timeout * 1000000 - remaining) / 100000;
					if (ticks < 0)
						ticks = 0;
					if (ticks > 10 * (int64_t)timeout)
						ticks = 10 * (int64_t)timeout;
					initTimeOutBar(true, (int)ticks);
				}
			}
		}
		/* A remote-control key. It belongs to this dialog: what the box knows it
		   consumes, the rest it drops. Handing a key on would open the channel
		   list or a menu on top of the box, and would let a key nobody meant for
		   this dialog answer it. */
		else
		{
			/* Last match wins, as it always has. Note that the similar helper
			   in cc_input_dialog.cpp takes the FIRST match; the two must not be
			   unified. In the package dialog a button labelled "uninstall"
			   carries RC_back as well, and first-match would make Back
			   uninstall. */
			CComponentsButton *btn_direct = getButtonByDirectKey(msg);

			//***navi buttons for scroll***
			if (msg == CRCInput::RC_up )
			{
				scroll_up();
			}
			else if (msg == CRCInput::RC_down)
			{
				scroll_down();
			}
			//***navi buttons for button selection***
			else if(msg == CRCInput::RC_right || msg == CRCInput::RC_left)
			{
				if (msg == CRCInput::RC_right)
					ccw_footer->SetSelectedButton(selected+1);
				else
					ccw_footer->SetSelectedButton(selected-1);

				if (ccw_footer->getSelectedButtonObject())
				{
					mb_show_button = ccw_footer->getSelectedButtonObject()->getButtonAlias();
					selected = ccw_footer->getSelectedButton();

					//***refresh buttons only if we have more than one button, this avoids unnecessary repaints with possible flicker effects***
					if (ccw_footer->getButtonChainObject()->size()>1)
						refreshFoot();

					//***refresh timeout on any pressed navi key! This resets current timeout end to initial value***
					if (timeout > 0)
					{
						if(timeout_pb)
							timeout_pb->setValues(0, timeout);
						timeoutEnd = CRCInput::calcTimeoutEnd(timeout);
					}
					dprintf(DEBUG_INFO, "\033[32m[CMsgBox]   [%s - %d] result = %d, mb_show_button = %d\033[0m\n", __func__, __LINE__, result, mb_show_button);
				}
			}
			/* 'ok' takes the selected button, and falls back to a button that
			   carries it as a direct key when nothing is selected -- all buttons
			   can be disabled. It is never handed on: handleMsg opens the channel
			   list on RC_ok, on top of this box. */
			else if (msg == CRCInput::RC_ok)
			{
				CComponentsButton *btn_ok = ccw_footer->getSelectedButtonObject();
				if (!btn_ok || btn_ok->getButtonAlias() != mb_show_button)
					btn_ok = btn_direct;
				if (btn_ok)
				{
					result = (msg_result_t)btn_ok->getButtonResult();
					dprintf(DEBUG_INFO, "\033[32m[CMsgBox]   [%s - %d] result = %d, mb_show_button = %d\033[0m\n", __func__, __LINE__, result, mb_show_button);
					loop = false;
				}
			}
			//***action buttons without preselection***
			else if (btn_direct)
			{
				result = (msg_result_t)btn_direct->getButtonResult();
				dprintf(DEBUG_INFO, "\033[32m[CMsgBox]   [%s - %d] result = %d, mb_show_button = %d\033[0m\n", __func__, __LINE__, result, mb_show_button);
				loop = false;
			}
			//***action button 'home' or 'back' with general cancel result***
			else if (CNeutrinoApp::getInstance()->backKey(msg))
			{
				result = mbrCancel;
				loop = false;
			}
			/* Switching the box off, or waking it up, must not be blocked by a
			   dialog -- a box left standing in standby used to eat the wake-up
			   key too. Reposted rather than handled here, the way CMenuWidget
			   does it: rcinput sends a release for the standby key as a message
			   of its own, and handling the press inside the box would leave that
			   release for the caller, which reposts it as a fresh press and
			   leaves standby again. data != 0 is that release. */
			else if (msg == CRCInput::RC_standby
				|| msg == CRCInput::RC_power_off
				|| msg == CRCInput::RC_standby_on
				|| msg == CRCInput::RC_standby_off
				|| msg == (neutrino_msg_t) g_settings.key_power_off)
			{
				if (data == 0 && !stand_alone)
				{
					g_RCInput->postMsg(msg, data);
					result = getBackResult();
					res  = menu_return::RETURN_EXIT_ALL;
					loop = false;
				}
			}
			/* Any other key: dropped. This also covers the list-mode keys the
			   old chain named explicitly and then ignored. */
		}
	}

	clearTimeOutBar();
	return res;
}


void CMsgBox::refreshFoot(void)
{
	ccw_footer->getButtonChainObject()->paint();
}


void CMsgBox::setButtonText(const int& showed_button, const std::string& text)
{
	switch (showed_button)
	{
		case mbYes:
			btn_text_yes = text;
			break;
		case mbNo:
			btn_text_no = text;
			break;
		case mbCancel:
			btn_text_cancel = text;
			break;
		case mbBack:
			btn_text_back = text;
			break;
		case mbOk:
			btn_text_ok = text;
			break;
		default:
			return;
			break;
	}
	initButtons();
}

void CMsgBox::setButtonText(const int &showed_button, const neutrino_locale_t &Locale)
{
	setButtonText(showed_button, g_Locale->getText(Locale));
}

inline std::string CMsgBox::BTN_TEXT(const int& showed_button)
{
	string ret = "";

	switch (showed_button)
	{
		case mbYes:
			ret = btn_text_yes.empty() ? g_Locale->getText(LOCALE_MESSAGEBOX_YES) : btn_text_yes;
			break;
		case mbNo:
			ret = btn_text_no.empty() ? g_Locale->getText(LOCALE_MESSAGEBOX_NO) : btn_text_no;
			break;
		case mbCancel:
			ret = btn_text_cancel.empty() ? g_Locale->getText(LOCALE_MESSAGEBOX_CANCEL) : btn_text_cancel;
			break;
		case mbBack:
			ret = btn_text_back.empty() ? g_Locale->getText(LOCALE_MESSAGEBOX_BACK) : btn_text_back;
			break;
		case mbOk:
			ret = btn_text_ok.empty() ? g_Locale->getText(LOCALE_MESSAGEBOX_OK) : btn_text_ok;
			break;
		default:
			break;
	}

	return ret;
}


int ShowMsg2UTF(	const char * const Title,
			const char * const Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	CMsgBox msgBox (Text,
			Title,
			Icon,
			NULL,
			Width,
			MSGBOX_MIN_HEIGHT,
			ShowButtons,
			Default,
			Text_mode,
			color_frame,
			COL_MENUCONTENT_PLUS_0,
			COL_SHADOW_PLUS_0
		       );

	msgBox.enableDefaultResultOnTimeOut(returnDefaultOnTimeout);
	msgBox.setTimeOut(Timeout);

	msgBox.paint();
	msgBox.exec();
	int  res = msgBox.getResult();
	msgBox.hide();
	return res;
}

int ShowMsg2UTF(	const neutrino_locale_t Title,
			const char * const Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(g_Locale->getText(Title), Text, Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

//for compatibility
int ShowMsg(	const neutrino_locale_t Title,
			const char * const Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(Title, Text, Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

int ShowMsg(	const char * const Title,
			const char * const Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(Title, Text, Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

int ShowMsg(	const neutrino_locale_t Title,
			const std::string & Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(Title, Text.c_str(), Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

int ShowMsg(	const neutrino_locale_t Title,
			const neutrino_locale_t Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(g_Locale->getText(Title), g_Locale->getText(Text), Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

int ShowMsg(	const std::string & Title,
			const std::string & Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(Title.c_str(), Text.c_str(), Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

int ShowMsg(	const std::string & Title,
			const neutrino_locale_t Text,
			const CMsgBox::msg_result_t Default,
			const uint32_t ShowButtons,
			const char * const Icon,
			const int Width,
			const int Timeout,
			bool returnDefaultOnTimeout,
			const int& Text_mode,
			fb_pixel_t color_frame)
{
	int result = ShowMsg2UTF(Title.c_str(), g_Locale->getText(Text), Default, ShowButtons, Icon, Width, Timeout, returnDefaultOnTimeout, Text_mode, color_frame);

	return (result);
}

void DisplayErrorMessage(const char * const ErrorMsg, const neutrino_locale_t& caption, const int &Timeout , const int& Text_mode)
{
	ShowMsg(caption, ErrorMsg, CMsgBox::mbrCancel, CMsgBox::mbBack, NEUTRINO_ICON_ERROR, 500, Timeout, false, Text_mode, COL_RED);
}

void DisplayErrorMessage(const char * const ErrorMsg, const std::string& caption, const int &Timeout , const int& Text_mode)
{
	ShowMsg(caption, ErrorMsg, CMsgBox::mbrCancel, CMsgBox::mbBack, NEUTRINO_ICON_ERROR, 500, Timeout, false, Text_mode, COL_RED);
}

void DisplayErrorMessage(const char * const ErrorMsg, const int &Timeout, const int& Text_mode)
{
	DisplayErrorMessage(ErrorMsg, LOCALE_MESSAGEBOX_ERROR, Timeout, Text_mode);
}

void DisplayInfoMessage(const char * const InfoMsg, const neutrino_locale_t& caption, const int& Timeout, const int& Text_mode, fb_pixel_t color_frame)
{
	ShowMsg(caption, InfoMsg, CMsgBox::mbrBack, CMsgBox::mbOk, NEUTRINO_ICON_INFO, 500, Timeout, false, Text_mode, color_frame);
}

void DisplayInfoMessage(const char * const InfoMsg, const std::string& caption, const int& Timeout, const int& Text_mode, fb_pixel_t color_frame)
{
	ShowMsg(caption, InfoMsg, CMsgBox::mbrBack, CMsgBox::mbOk, NEUTRINO_ICON_INFO, 500, Timeout, false, Text_mode, color_frame);
}

void DisplayInfoMessage(const char * const InfoMsg, const int& Timeout, const int& Text_mode, fb_pixel_t color_frame)
{
	DisplayInfoMessage(InfoMsg, LOCALE_MESSAGEBOX_INFO, Timeout, Text_mode, color_frame);
}
