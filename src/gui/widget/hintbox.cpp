/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean

	Hintbox based up initial code by
	Copyright (C) 2003 Ralf Gandy 'thegoodguy'
	Copyright (C) 2004 Sven Traenkle 'zwen'
	Copyright (C) 2008-2009, 2011, 2013 Stefan Seyfried

	Implementation of CComponent Window class.
	Copyright (C) 2014-2019 Thilo Graf 'dbt'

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
#include "hintbox.h"
#include <gui/components/cc_timer.h>
#include <driver/abstime.h>
#include <driver/fontrenderer.h>
#include <system/debug.h>
#include <system/settings.h>
#include <gui/widget/hourglass.h>

#define MSG_FONT g_Font[SNeutrinoSettings::FONT_TYPE_MESSAGE_TEXT]

/**
        x                             width                                ccw_head [relevant for CHintBox, CMsgBox. not enabled in CHint class]
    + y +---------------------------------------------------------------+/
        |[icon]|        caption                       |[context buttons]|
        +===============================================================+ timeout_pb
        | + W_FRAME (w_indentation)-----------------------------------+ |
        | |                                                           | |
 height | |  [picon]  [text]                                          | |  ccw_body > container for info box object
        | |           i n f o b o x  (added with addHintItem()        | |/
        | |                                                           | |
        | +-----------------------------------------------------------+ |  ccw_footer with buttons [relevant for CMsgBox, not enabled in CHintBox and CHint classes]
    +   +---------------------------------------------------------------+/
        |               <ok> <yes> <no> <cancel> <back> ...             |
    +   +---------------------------------------------------------------+

*/

using namespace std;


CHintBox::CHintBox(	const neutrino_locale_t Caption,
			const char * const Text,
			const int Width,
			const char * const Icon,
			const char * const Picon,
			const int& header_buttons,
			const int& text_mode,
			const int& indent,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width): CComponentsWindow(	0, 0, Width,
									HINTBOX_MIN_HEIGHT,
									Caption,
									string(Icon == NULL ? "" : Icon),
									NULL,
									CC_SHADOW_ON)
{
	init(Text, Width, string(Picon == NULL ? "" : Picon), header_buttons, text_mode, indent, color_frame, color_body, color_shadow, frame_width);
}

CHintBox::CHintBox(	const char * const Caption,
			const char * const Text,
			const int Width,
			const char * const Icon,
			const char * const Picon,
			const int& header_buttons,
			const int& text_mode,
			const int& indent,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width):CComponentsWindow(	0, 0, Width,
									HINTBOX_MIN_HEIGHT,
									Caption,
									string(Icon == NULL ? "" : Icon),
									NULL,
									CC_SHADOW_ON)
{
	init(string(Text), Width, string(Picon == NULL ? "" : Picon), header_buttons, text_mode, indent, color_frame, color_body, color_shadow, frame_width);
}

CHintBox::CHintBox(	const neutrino_locale_t  Caption,
			const neutrino_locale_t  Text,
			const int Width,
			const char * const Icon,
			const char * const Picon,
			const int& header_buttons,
			const int& text_mode,
			const int& indent,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width):CComponentsWindow(	0, 0, Width,
									HINTBOX_MIN_HEIGHT,
									Caption,
									string(Icon == NULL ? "" : Icon),
									NULL,
									CC_SHADOW_ON)
{
	init(g_Locale->getText(Text), Width, string(Picon == NULL ? "" : Picon), header_buttons, text_mode, indent, color_frame, color_body, color_shadow, frame_width);
}

CHintBox::CHintBox(	const char * const Caption,
			const neutrino_locale_t  Text,
			const int Width,
			const char * const Icon,
			const char * const Picon,
			const int& header_buttons,
			const int& text_mode,
			const int& indent,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width):CComponentsWindow(	0, 0, Width,
									HINTBOX_MIN_HEIGHT,
									Caption,
									string(Icon == NULL ? "" : Icon),
									NULL,
									CC_SHADOW_ON)
{
	init(g_Locale->getText(Text), Width, string(Picon == NULL ? "" : Picon), header_buttons, text_mode, indent, color_frame, color_body, color_shadow, frame_width);
}


void CHintBox::init(	const std::string& Text,
			const int& Width,
			const std::string& Picon,
			const int& header_buttons,
			const int& text_mode,
			const int& indent,
			const fb_pixel_t& color_frame,
			const fb_pixel_t& color_body,
			const fb_pixel_t& color_shadow,
			const int& frame_width)
{
	cc_item_type.name = "wg.hintbox";
	int _Width	= frameBuffer->scale2Res(Width);
	timeout		= HINTBOX_DEFAULT_TIMEOUT;
	w_indentation	= indent;

	col_frame	= color_frame;
	col_body_std	= color_body;
	col_shadow	= color_shadow;
	// a colour of its own asks for a frame, whatever the theme says
	fr_thickness	= g_settings.theme.message_frame_enable || col_frame != HINTBOX_DEFAULT_FRAME_COLOR ? frame_width : 0;

	hb_font		= MSG_FONT;

	enable_txt_scroll = false;

	//enable shadow
	shadow = CC_SHADOW_ON;

	//disable disable header if no title has been defined
	if (ccw_caption.empty())
		showHeader(false);

	//set required window width and basic height, consider existent header instance and its caption width
	width 		= getMaxWidth(Text, ccw_caption, hb_font, _Width);
	height 		= max(HINTBOX_MIN_HEIGHT, min(HINTBOX_MAX_HEIGHT, height));

	ccw_buttons = header_buttons;

	//disable footer for default
	showFooter(false);

	y_hint_obj 	= CC_CENTERED;

	//initialize timeout bar and its timer
	enable_timeout_bar = false;
	timeout_pb 	= NULL;
	timeout_pb_timer= NULL;

	if (!Text.empty())
		addHintItem(Text, text_mode, Picon, COL_MENUCONTENT_TEXT, hb_font);
	else
		ReSize();
}

CHintBox::~CHintBox()
{
	clearTimeOutBar();
}

void CHintBox::initTimeOutBar(bool do_init, int start_ticks)
{
	if (!do_init)
	{
		if(timeout_pb_timer){
			delete timeout_pb_timer; timeout_pb_timer = NULL;
		}

		if(timeout_pb){
			timeout_pb->setValues(100, 100);
			timeout_pb->paint0();
			timeout_pb->kill();
			delete timeout_pb; timeout_pb = NULL;
		}
	}
	else
	{
		if(timeout_pb){
			timeout_pb->setValues(timeout_pb->getValue()+1, 10*timeout);
			timeout_pb->paint0();
		}else{
			if (!timeout_pb){
				timeout_pb = new CProgressBar();
				timeout_pb->setItemName("timeout_bar");
				timeout_pb->setType(CProgressBar::PB_TIMESCALE);
			}
			timeout_pb->setDimensionsAll(ccw_body->getRealXPos(), ccw_body->getRealYPos(), ccw_body->getWidth(), TIMEOUT_BAR_HEIGHT);
			/* The scale is the one the ticks use, 10 per second, so a resumed
			   position is shown right from the first tick -- which fires the
			   moment the timer starts, not after its first interval. */
			timeout_pb->setValues(start_ticks < 0 ? timeout/10 : start_ticks, 10*timeout);
			if (!timeout_pb_timer) {
				timeout_pb_timer = new CComponentsTimer(100);
				const string tn = cc_item_type.name + ":" + timeout_pb->getItemName() + ":";
				timeout_pb_timer->setThreadName(tn);
			}
			sl_tbar_on_timer.disconnect();
			sl_tbar_on_timer = sigc::mem_fun0(this, &CHintBox::showTimeOutBar);
			timeout_pb_timer->OnTimer.connect(sl_tbar_on_timer);
			timeout_pb_timer->startTimer();
		}
	}
}

void CHintBox::holdTimeOutBar()
{
	if (timeout_pb_timer)
		timeout_pb_timer->stopTimer();
}

void CHintBox::resumeTimeOutBar(const uint64_t& timeout_end)
{
	if (!timeout_pb_timer || !timeout_pb)
		return;

	const int64_t remaining = (int64_t)timeout_end - (int64_t)time_monotonic_us();
	if (remaining <= 0)
		return;

	/* Only whole ticks count here: the timer adds one as soon as it starts. */
	timeout_pb->setValue(10*timeout - (int)((remaining + 99999)/100000));
	timeout_pb_timer->startTimer();
}

int CHintBox::exec()
{
	neutrino_msg_t msg;
	neutrino_msg_data_t data;
	int res = messages_return::none;
	if (timeout == NO_TIMEOUT || timeout == DEFAULT_TIMEOUT)
		timeout = HINTBOX_DEFAULT_TIMEOUT;

	uint64_t timeoutEnd = CRCInput::calcTimeoutEnd(timeout);

	initTimeOutBar(enable_timeout_bar && timeout > 0);

	while ( ! ( res & ( messages_return::cancel_info | messages_return::cancel_all ) ) )
	{
		// a message held for the bouquet editors below or for the start closes the hint
		if (CNeutrinoApp::getInstance()->systemMsgWaiting())
		{
			res = messages_return::cancel_all;
			break;
		}
		g_RCInput->getMsgAbsoluteTimeout( &msg, &data, &timeoutEnd );

		if ((msg == CRCInput::RC_timeout) || (msg == CRCInput::RC_ok))
		{
			res = messages_return::cancel_info;
		}
		else if (CNeutrinoApp::getInstance()->backKey(msg))
		{
			res = messages_return::cancel_all;
		}
		else if (enable_txt_scroll && (msg == CRCInput::RC_up || msg == CRCInput::RC_down))
		{
			/* if ! enable_txt_scroll, fall through to last else branch instead */
			if (msg == CRCInput::RC_up)
				this->scroll_up();
			else
				this->scroll_down();
		}
		else if (CNeutrinoApp::getInstance()->listModeKey(msg)){
			// do nothing //TODO: if passed rc messages are ignored rc messaages: has no effect here too!!
                }
		else if(msg == CRCInput::RC_mode) {
			res = messages_return::handled;
			break;
		}
		else if ((msg == (neutrino_msg_t) g_settings.key_next43mode) || (msg == (neutrino_msg_t) g_settings.key_switchformat)) {
			res = messages_return::cancel_all;
			g_RCInput->postMsg(msg, data);
		}
		else if ((msg == NeutrinoMessages::EVT_SERVICESCHANGED || msg == NeutrinoMessages::EVT_BOUQUETSCHANGED)
			 && CNeutrinoApp::getInstance()->list_views_open > 0)
		{
			/* channelsInit would delete the list of a view or a zap below:
			   the message goes back to the queue for it, and the hint
			   closes */
			g_RCInput->postMsg(msg, data);
			res = messages_return::cancel_all;
		}
		else
		{
			holdTimeOutBar();
			res = CNeutrinoApp::getInstance()->handleMsg(msg, data);
			if (res & messages_return::unhandled)
			{
				// leave here and handle above...
				g_RCInput->postMsg(msg, data);
				res = messages_return::cancel_all;
			}
			else if (!(res & (messages_return::cancel_info | messages_return::cancel_all)))
				resumeTimeOutBar(timeoutEnd);
		}
	}

	clearTimeOutBar();
	return res;
}

void CHintBox::addHintItem(const std::string& Text, const int& text_mode, const std::string& Picon, const fb_pixel_t& color_text, Font* font_text)
{
	/* set required font and line height */
	Font* item_font = !font_text ? hb_font : font_text;

	/* set picon */
	string picon = Picon;

	/* get current maximal width and refresh window items */
	width = getMaxWidth(Text, ccw_caption, item_font, width);

	/* The infobox breaks a line that is wider than the space it has for the
	   text, so the box can need more lines than the text has. The space a
	   picture beside the text takes is not considered. */
	const CBox text_pos(0, 0, width - 2*fr_thickness - 2*OFFSET_INNER_MID, item_font->getHeight());
	CTextBox text_box(NULL, item_font, text_mode, &text_pos);
	text_box.setTextBorderWidth(0, 0);
	text_box.setText(&Text, text_pos.iWidth);

	/* pre define required info height depends of lines and minimal needed height*/
	int line_breaks = text_box.getLines();
	int h_font = item_font->getHeight();
	int h_lines = h_font;
	h_lines += h_font * line_breaks;

	/* get required height depends of possible lines and max height */
	h_hint_obj = min(HINTBOX_MAX_HEIGHT - (ccw_head ? ccw_head->getHeight() : 0), h_lines + 2*w_indentation);

	int txt_mode = text_mode;
	/* remove CENTER mode if picon defined */
	if (!picon.empty() && (txt_mode & CTextBox::CENTER)){
		txt_mode &= ~CTextBox::CENTER;
	}

	/* add scroll mode if needed */
	if (h_lines > h_hint_obj){
		txt_mode = text_mode | CTextBox::SCROLL;
		ccw_buttons = ccw_buttons | CComponentsHeader::CC_BTN_UP | CComponentsHeader::CC_BTN_DOWN;
		enable_txt_scroll = true;
	}

	/* define y start position of infobox inside body */
	if(!ccw_body->empty()){
		ccw_body->front()->setYPos(w_indentation);
		y_hint_obj += ccw_body->back()->getYPos()+ ccw_body->back()->getHeight();
	}

	/* calcoulation of maximal hintbox height include possible header*/
	height = min(HINTBOX_MAX_HEIGHT, (ccw_head ? ccw_head->getHeight() : 0)+ h_hint_obj);
	height = max(height, HINTBOX_MIN_HEIGHT);

	/* initialize infobox as container for text and possible picon*/
	CComponentsInfoBox *info_box =  new CComponentsInfoBox(	0,
								y_hint_obj,
								width, // FIXME: not critical here but ccw_body->getWidth() != width, this should be the same value!
								h_hint_obj,
								Text,
								txt_mode,
								item_font,
								ccw_body,
								CC_SHADOW_OFF,
								color_text);

	/* define picon and disable bg */
	info_box->setPicture(picon);
	info_box->doPaintBg(false);

	/* recalculate new hintbox dimensions and position*/
	ReSize();
}

void CHintBox::setMsgText(const std::string& Text, const uint& hint_id, const int& mode, Font* font_text, const fb_pixel_t& color_text, const int& style)
{
	uint id = hint_id;
	if (hint_id+1 > ccw_body->size()){
		id = 0;
		dprintf(DEBUG_NORMAL, "[CHintBox]   [%s - %d] mismatching hint_id [%u]...\n", __func__, __LINE__, id);
	}

	CComponentsInfoBox	*obj_text = static_cast<CComponentsInfoBox*>(ccw_body->getCCItem(id));

	//set required font and line size
	Font* font = font_text == NULL ? MSG_FONT : font_text;
	if (obj_text)
		obj_text->setText(Text, mode, font, color_text, style);
}

void CHintBox::setMsgText(const neutrino_locale_t& locale, const uint& hint_id, const int& mode, Font* font_text, const fb_pixel_t& color_text, const int& style)
{
	setMsgText(g_Locale->getText(locale), hint_id, mode, font_text, color_text, style);
}

void CHintBox::ReSize()
{
	int h = (ccw_head ? ccw_head->getHeight() : 0);
	for (size_t i= 0; i< ccw_body->size(); i++){
		CComponentsItem *item = ccw_body->getCCItem(i);
		h += item->getHeight();
	}
	height = min(HINTBOX_MAX_HEIGHT, max(HINTBOX_MIN_HEIGHT, max(height,h)));

	/* set hint box position general to center and refresh window */
	setCenterPos(CC_ALONG_X);
	y = frameBuffer->getScreenY() + ((frameBuffer->getScreenHeight() - height) >> 2),
	Refresh();
}


void CHintBox::Scroll(bool down, const uint& hint_id)
{
	uint id = hint_id;
	if (hint_id+1 > ccw_body->size()){
		id = 0;
		dprintf(DEBUG_NORMAL, "[CHintBox]   [%s - %d] mismatching hint_id [%u]...\n", __func__, __LINE__, id);
	}

	CComponentsInfoBox	*obj_text = static_cast<CComponentsInfoBox*>(ccw_body->getCCItem(id));

	if (obj_text) {
		dprintf(DEBUG_DEBUG, "[CHintBox]   [%s - %d] try to scroll %s hint_id [%u]...Text= %s\n", __func__, __LINE__, down ? "down" : "up", id, obj_text->getText().c_str());
		CTextBox* textbox = obj_text->cctext->getCTextBoxObject();
		if (textbox) {
			textbox->enableBackgroundPaint(true);
			if (down)
				textbox->scrollPageDown(1);
			else
				textbox->scrollPageUp(1);
			textbox->enableBackgroundPaint(false);
		}
	}
}

void CHintBox::scroll_up(const uint& hint_id)
{
	Scroll(false, hint_id);
}

void CHintBox::scroll_down(const uint& hint_id)
{
	Scroll(true, hint_id);
}

int CHintBox::getMaxWidth(const string& Text, const string& Title, Font *font, const int& minWidth)
{
	int res = max(HINTBOX_MIN_WIDTH, max(minWidth+2*w_indentation, min(CTextBox::getMaxLineWidth(Text, font)+2*w_indentation, (int)frameBuffer->getScreenWidth() - shadow_w)));
	if (ccw_show_header){
		initHeader();
		int max_title_width = max(res, ccw_head->getCaptionFont()->getRenderWidth(Title) + 2*w_indentation);
		return min(max_title_width, (int)frameBuffer->getScreenWidth() - shadow_w);
	}

	return res;
}

int ShowHint(const char * const Caption, const char * const Text, const int Width, int timeout, const char * const Icon, const char * const Picon, const int& header_buttons)
{
	int res = messages_return::none;

	CHintBox hintBox(Caption, Text, Width, Icon, Picon, header_buttons);
	hintBox.setTimeOut(timeout, true);
	hintBox.paint();
	res = hintBox.exec();
	hintBox.hide();

	return res;
}

int ShowHint(const neutrino_locale_t Caption, const char * const Text, const int Width, int timeout, const char * const Icon, const char * const Picon, const int& header_buttons)
{
	const char * caption = g_Locale->getText(Caption);
	return ShowHint(caption, Text, Width, timeout, Icon, Picon, header_buttons);
}

int ShowHint(const neutrino_locale_t Caption, const neutrino_locale_t Text, const int Width, int timeout, const char * const Icon, const char * const Picon, const int& header_buttons)
{
	return ShowHint(Caption, g_Locale->getText(Text),Width,timeout,Icon, Picon, header_buttons);
}

int ShowHint(const char * const Caption, const neutrino_locale_t Text, const int Width, int timeout, const char * const Icon, const char * const Picon, const int& header_buttons)
{
	return ShowHint(Caption, g_Locale->getText(Text),Width,timeout, Icon, Picon, header_buttons);
}


CHint::CHint(const char * const Text, bool show_background, const char * const Picon) : CHintBox("" , Text, HINTBOX_MIN_WIDTH, NULL, Picon)
{
	initHint(show_background);
}

CHint::CHint(const neutrino_locale_t Text, bool show_background, const char * const Picon) : CHintBox("" , g_Locale->getText(Text), HINTBOX_MIN_WIDTH, NULL, Picon)
{
	initHint(show_background);
}

CLoaderHint::CLoaderHint(const char * const Text, bool show_background, const char * const Picon, bool enable_header) : CHintBox(LOCALE_MESSAGEBOX_INFO, Text, HINTBOX_MIN_WIDTH, NEUTRINO_ICON_INFO, Picon)
{
	initHint(show_background, enable_header);
}

CLoaderHint::CLoaderHint(const neutrino_locale_t Text, bool show_background, const char * const Picon, bool enable_header) : CHintBox(LOCALE_MESSAGEBOX_INFO, g_Locale->getText(Text), HINTBOX_MIN_WIDTH, NEUTRINO_ICON_INFO, Picon)
{
	initHint(show_background, enable_header);
}

int ShowHintS(const char * const Text, int timeout, bool show_background, const char * const Picon)
{
	int res = messages_return::none;
	CHint hint(Text, show_background, Picon);
	hint.setTimeOut(timeout, false);

	hint.paint();
	res = hint.exec();
	hint.hide();

	return res;
}

int ShowHintS(const char * const Text, const sigc::slot<void> &Slot, int timeout, bool show_background, const char * const Picon)
{
	int res = messages_return::none;

	sigc::signal<void> OnCall;
	OnCall.connect(Slot);

	CHint hint(Text, show_background, Picon);
	hint.setTimeOut(timeout, false);

	hint.paint();
	OnCall();
	res = hint.exec();
	hint.hide();

	return res;
}

int ShowHintS(const neutrino_locale_t Text, int timeout, bool show_background, const char * const Picon)
{
	return ShowHintS(g_Locale->getText(Text), timeout, show_background, Picon);
}

int ShowHintS(const std::string& Text, int timeout, bool show_background, const char * const Picon)
{
	return ShowHintS(Text.c_str(), timeout, show_background, Picon);
}

int ShowHintS(const neutrino_locale_t Text, const sigc::slot<void> &Slot, int timeout, bool show_background, const char * const Picon)
{
	return ShowHintS(g_Locale->getText(Text), Slot, timeout, show_background, Picon);
}

int ShowHintS(const std::string& Text, const sigc::slot<void> &Slot, int timeout, bool show_background, const char * const Picon)
{
	return ShowHintS(Text.c_str(), Slot, timeout, show_background, Picon);
}

int ShowHintS(const hint_message_data_t &hint_data)
{
	std::string text = !hint_data.text.empty() ? hint_data.text : g_Locale->getText(hint_data.text_locale);
	return ShowHintS(text, hint_data.slot, hint_data.timeout, hint_data.show_background, hint_data.Picon);
}

int ShowHintS(const std::vector<hint_message_data_t> &v_hint_data)
{
	int ret = messages_return::none;
	for(size_t i=0; i<v_hint_data.size(); i++)
	{
		std::string txt = !v_hint_data.at(i).text.empty() ? v_hint_data.at(i).text : g_Locale->getText(v_hint_data.at(i).text_locale);
		ret = ShowHintS(txt,
			  v_hint_data.at(i).slot,
			  v_hint_data.at(i).timeout,
			  v_hint_data.at(i).show_background,
			  v_hint_data.at(i).Picon);
	}

	return ret;
}
