/*
 * The window a CI module shows its screens in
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

#include "cam_window.h"

#include <algorithm>

#include <global.h>
#include <neutrino.h>
#include <driver/fontrenderer.h>
#include <gui/color.h>
#include <gui/components/cc_frm_scrollbar.h>
#include <gui/components/cc_item_progressbar.h>
#include <gui/widget/hintbox.h>
#include <gui/widget/icons.h>
#include <system/helpers.h>
#include <system/settings.h>

/* The body of the window: the text, the entries with the selection, the
   line of the module below them. One item that paints all of it, because a
   move of the selection repaints two entries and nothing else, and what
   scrolls is cut by lines of pixels that a row of labels would not give. */
class CCamContent : public CComponentsItem
{
	public:
		CCamContent();

		/* Lays the content out for a width and at most max_h pixels of
		   height. Returns the height it takes. */
		int arrange(const CCamWindow::Content &content, int w, int max_h);
		/* The width the content takes where no line is broken. */
		static int naturalWidth(const CCamWindow::Content &content);

		void paint(const bool &do_save_bg = CC_SAVE_SCREEN_NO);

		int selected() const { return selected_; }
		/* on_screen: the window stands, so what changes is painted. The
		   item cannot tell by itself: a form that has painted its items
		   clears their mark of being painted. */
		void select(int entry, bool on_screen);
		void move(int lines, bool on_screen);
		void movePage(int pages, bool on_screen);
		/* Brings the selection into view. false: it was there. */
		bool showSelection(bool on_screen);
		int lineCount() const { return (int) (head_.size() + lines_.size() + foot_.size()); }
		/* More lines than the window shows at once. */
		bool scrolls() const { return (int) lines_.size() > visible_; }

	private:
		struct Line
		{
			enum Kind
			{
				Text,
				Entry,
				Rule
			};

			Kind kind;
			std::string text;
			int entry;   // counted from 1, 0: none
			bool head;   // the first line of its entry

			Line(Kind k, const std::string &t = std::string(), int e = 0, bool h = false) : kind(k), text(t), entry(e), head(h) {}
		};

		static int unitOf(Font *font) { return font->getHeight() + 2 * OFFSET_INNER_MIN; }
		static int inset() { return OFFSET_INNER_SMALL; }
		static int padX() { return inset() + OFFSET_INNER_MID; }
		static int padY() { return OFFSET_INNER_MID; }
		static int ruleHeight() { return 2 * OFFSET_INNER_SMALL + 1; }
		static int barReserve() { return SCROLLBAR_WIDTH + OFFSET_INNER_SMALL; }

		int lineOf(int entry) const;
		int lastLineOf(int entry) const;
		bool selectionInView() const;
		bool entryCutOff(int direction) const;
		bool textAbove() const;
		void reveal(int entry);
		void scrollTo(int first, bool on_screen);
		void paintAll();
		void paintRegion();
		void paintLines(int from, int to);
		void paintEntry(int entry);
		void paintRule(int x, int y, int w);

		Font *font_;
		Font *hint_;
		int unit_;
		int hint_unit_;
		int digit_w_;
		int region_y_;   // of the part that scrolls, from the top of the item
		bool choice_;
		int entries_;
		int selected_;
		int first_;      // the first line of the part that scrolls on screen
		int visible_;    // lines of it on screen
		std::vector<std::string> head_;   // text that stands above it
		std::vector<Line> lines_;         // the part that scrolls
		std::vector<std::string> foot_;   // the module's line below it
};

namespace
{

size_t charLength(unsigned char c)
{
	if (c < 0x80)
		return 1;
	if ((c & 0xE0) == 0xC0)
		return 2;
	if ((c & 0xF0) == 0xE0)
		return 3;
	if ((c & 0xF8) == 0xF0)
		return 4;
	return 1;
}

/* Breaks one line at its spaces. A word wider than a line is cut between
   characters. A line that fits stays as it is, spaces included. */
void wrapLine(const std::string &line, Font *font, int width, std::vector<std::string> &out)
{
	if (line.empty() || width <= 0 || font->getRenderWidth(line) <= width)
	{
		out.push_back(line);
		return;
	}

	const size_t before = out.size();
	std::string cur;
	size_t pos = 0;
	while (pos < line.length())
	{
		size_t end = line.find(' ', pos);
		if (end == std::string::npos)
			end = line.length();
		std::string word = line.substr(pos, end - pos);
		pos = end;
		while (pos < line.length() && line[pos] == ' ')
			pos++;
		if (word.empty())
			continue;

		const std::string longer = cur.empty() ? word : cur + " " + word;
		if (font->getRenderWidth(longer) <= width)
		{
			cur = longer;
			continue;
		}
		if (!cur.empty())
		{
			out.push_back(cur);
			cur.clear();
		}
		while (font->getRenderWidth(word) > width)
		{
			size_t cut = 0;
			size_t next = 0;
			while (next < word.length())
			{
				const size_t n = std::min(word.length(), next + charLength((unsigned char) word[next]));
				if (font->getRenderWidth(word.substr(0, n)) > width)
					break;
				cut = next = n;
			}
			/* at least one character, however narrow the line */
			if (!cut)
				cut = std::min(word.length(), charLength((unsigned char) word[0]));
			out.push_back(word.substr(0, cut));
			word.erase(0, cut);
		}
		cur = word;
	}
	if (!cur.empty() || out.size() == before)
		out.push_back(cur);
}

int widest(const std::vector<std::string> &lines, Font *font)
{
	int w = 0;
	for (size_t i = 0; i < lines.size(); i++)
		w = std::max(w, font->getRenderWidth(lines[i]));
	return w;
}

/* The y to hand RenderString for a line of text in a slot: it wants the
   lower edge of the line box. */
int textY(int slot_y, int slot_h, Font *font)
{
	const int fh = font->getHeight();
	return slot_y + (slot_h - fh) / 2 + fh;
}

/* A bar for the time a window stays, in ten steps a second, as the bar of
   the hint windows counts. whole_ms 0 takes it away; on: it shows. */
void moveTimeBar(CProgressBar *bar, bool &on, bool painted, int64_t left_ms, int64_t whole_ms)
{
	if (whole_ms <= 0)
	{
		if (!on)
			return;
		on = false;
		if (painted)
			bar->kill();
		bar->allowPaint(false);
		return;
	}

	const int whole = (int) std::max<int64_t>(1, whole_ms / 100);
	const int gone = (int) std::max<int64_t>(0, std::min<int64_t>(whole, (whole_ms - left_ms) / 100));

	if (!on)
	{
		on = true;
		bar->allowPaint(true);
	}
	bar->setValues(gone, whole);
	if (painted)
		bar->paint(CC_SAVE_SCREEN_NO);
}

} // namespace

std::vector<std::string> CCamWindow::wrap(const std::vector<std::string> &lines, Font *font, int width)
{
	std::vector<std::string> out;
	for (size_t i = 0; i < lines.size(); i++)
		wrapLine(lines[i], font, width, out);
	return out;
}

CCamContent::CCamContent()
	: CComponentsItem(NULL)
{
	cc_item_type.id = CC_ITEMTYPE_GENERIC;
	cc_item_type.name = "cam_content";

	x = x_old = 0;
	y = y_old = 0;
	width = width_old = 0;
	height = height_old = 0;
	shadow = CC_SHADOW_OFF;
	corner_rad = 0;

	font_ = hint_ = NULL;
	unit_ = hint_unit_ = 1;
	digit_w_ = 0;
	region_y_ = 0;
	choice_ = false;
	entries_ = 0;
	selected_ = 0;
	first_ = 0;
	visible_ = 0;

	doPaintBg(true);
	setColorBody(COL_MENUCONTENT_PLUS_1);
}

int CCamContent::naturalWidth(const CCamWindow::Content &content)
{
	Font *font = g_Font[SNeutrinoSettings::FONT_TYPE_MENU];
	Font *hint = g_Font[SNeutrinoSettings::FONT_TYPE_MENU_HINT];

	int w = std::max(widest(content.text, font), widest(content.bottom, hint));
	int entry_w = widest(content.items, font);
	if (content.choice && !content.items.empty())
		entry_w += font->getMaxDigitWidth() + OFFSET_INNER_MID;
	return std::max(w, entry_w) + 2 * padX();
}

int CCamContent::arrange(const CCamWindow::Content &content, int w, int max_h)
{
	font_ = g_Font[SNeutrinoSettings::FONT_TYPE_MENU];
	hint_ = g_Font[SNeutrinoSettings::FONT_TYPE_MENU_HINT];
	unit_ = unitOf(font_);
	hint_unit_ = hint_->getHeight() + OFFSET_INNER_MIN;
	choice_ = content.choice && !content.items.empty();
	entries_ = (int) content.items.size();
	digit_w_ = choice_ ? font_->getMaxDigitWidth() + OFFSET_INNER_MID : 0;
	selected_ = choice_ ? std::max(1, std::min(content.selected, entries_)) : 0;
	first_ = 0;

	const int inner = std::max(1, w - 2 * padX());
	const int room = std::max(unit_, max_h - 2 * padY());

	/* the module's own footer line never takes more than a third */
	foot_ = CCamWindow::wrap(content.bottom, hint_, inner);
	const size_t foot_max = (size_t) std::max(1, room / 3 / hint_unit_);
	if (foot_.size() > foot_max)
		foot_.resize(foot_max);
	const int foot_h = (int) foot_.size() * hint_unit_;

	/* Twice at most: a scroll bar takes width from the lines, so they are
	   broken again once it shows that one is needed. */
	for (int pass = 0; pass < 2; pass++)
	{
		const bool bar = pass == 1;
		const int line_w = std::max(1, inner - (bar ? barReserve() : 0));

		head_ = CCamWindow::wrap(content.text, font_, bar ? line_w : inner);
		lines_.clear();
		for (int i = 0; i < entries_; i++)
		{
			std::vector<std::string> parts;
			wrapLine(content.items[i], font_, std::max(1, line_w - digit_w_), parts);
			for (size_t k = 0; k < parts.size(); k++)
				lines_.push_back(Line(Line::Entry, parts[k], i + 1, k == 0));
		}

		const bool rule_above = !head_.empty() && !lines_.empty();
		const bool rule_below = !foot_.empty() && (!head_.empty() || !lines_.empty());
		const int fixed = (rule_below ? ruleHeight() : 0) + foot_h;
		const int head_h = (int) head_.size() * unit_;
		const int all = head_h + (rule_above ? ruleHeight() : 0) + (int) lines_.size() * unit_ + fixed;

		if (all <= room)
		{
			region_y_ = padY() + head_h + (rule_above ? ruleHeight() : 0);
			visible_ = (int) lines_.size();
			break;
		}
		if (!bar)
			continue;

		/* It does not fit. In a menu the entries scroll below a text that
		   stays, unless the text is long; where there is nothing to choose
		   text and entries scroll as one. */
		if (!choice_ || head_h > room / 3)
		{
			std::vector<Line> joined;
			for (size_t i = 0; i < head_.size(); i++)
				joined.push_back(Line(Line::Text, head_[i]));
			if (rule_above)
				joined.push_back(Line(Line::Rule));
			joined.insert(joined.end(), lines_.begin(), lines_.end());
			lines_.swap(joined);
			head_.clear();
			region_y_ = padY();
		}
		else
			region_y_ = padY() + head_h + (rule_above ? ruleHeight() : 0);

		visible_ = std::max(1, (max_h - region_y_ - fixed - padY()) / unit_);
		visible_ = std::min(visible_, (int) lines_.size());
	}

	if (selected_ > 1)
	{
		reveal(selected_);
		/* A text that was not there when the entry was chosen and that
		   fills the window, so that from its top no entry shows under it,
		   is read from its top first. The selection waits where it is. A
		   text that leaves room for an entry gives way to the selection. */
		if (content.text_new && first_ > 0 && lines_[0].kind == Line::Text && lineOf(1) >= visible_)
			first_ = 0;
	}

	const bool rule_below = !foot_.empty() && (!head_.empty() || !lines_.empty());
	int h = region_y_ + visible_ * unit_ + (rule_below ? ruleHeight() : 0) + foot_h + padY();
	/* a window without a word still is a window */
	if (head_.empty() && lines_.empty() && foot_.empty())
		h += unit_;
	return h;
}

int CCamContent::lineOf(int entry) const
{
	for (size_t i = 0; i < lines_.size(); i++)
		if (lines_[i].kind == Line::Entry && lines_[i].entry == entry)
			return (int) i;
	return 0;
}

int CCamContent::lastLineOf(int entry) const
{
	int b = lineOf(entry);
	while (b + 1 < (int) lines_.size() && lines_[b + 1].kind == Line::Entry && lines_[b + 1].entry == entry)
		b++;
	return b;
}

void CCamContent::reveal(int entry)
{
	const int a = lineOf(entry);
	const int b = lastLineOf(entry);

	/* The text above the first entry scrolls with the entries. It comes
	   back with that entry where both fit into view; a longer text
	   leaves the room to the entries below. */
	int top = a;
	while (top > 0 && lines_[top - 1].kind != Line::Entry)
		top--;
	if (b - top >= visible_)
		top = std::min(a, std::max(b - visible_ + 1, (int) lines_.size() - visible_));

	if (top < first_)
		first_ = top;
	else if (b >= first_ + visible_)
		first_ = std::min(a, b - visible_ + 1);
}

/* A text longer than the window can stand above the first entry. It is
   shown from its beginning, and the selection is then out of sight. An
   entry of several lines is in view with any of them. */
bool CCamContent::selectionInView() const
{
	if (!selected_)
		return true;
	return lastLineOf(selected_) >= first_ && lineOf(selected_) < first_ + visible_;
}

/* Lines of the selected entry lie outside the view in the direction the
   selection is to move: an entry taller than the window, or one that came
   into view line by line behind a text. */
bool CCamContent::entryCutOff(int direction) const
{
	if (direction > 0)
		return lastLineOf(selected_) >= first_ + visible_;
	return lineOf(selected_) < first_;
}

/* The selection is on the first entry and text above it is cut off. */
bool CCamContent::textAbove() const
{
	return selected_ == 1 && first_ > 0;
}

bool CCamContent::showSelection(bool on_screen)
{
	if (selectionInView())
		return false;
	/* the entries below it come into view with it, as far as they fit */
	scrollTo(std::min(lineOf(selected_), (int) lines_.size() - visible_), on_screen);
	return true;
}

void CCamContent::select(int entry, bool on_screen)
{
	if (!choice_ || entry < 1 || entry > entries_ || entry == selected_)
		return;

	const int old = selected_;
	const int old_first = first_;
	selected_ = entry;
	reveal(entry);

	if (!on_screen)
		return;
	if (first_ != old_first)
		paintRegion();
	else
	{
		paintEntry(old);
		paintEntry(entry);
	}
}

void CCamContent::scrollTo(int first, bool on_screen)
{
	first = std::max(0, std::min(first, (int) lines_.size() - visible_));
	if (first == first_)
		return;
	first_ = first;
	if (on_screen)
		paintRegion();
}

void CCamContent::move(int lines, bool on_screen)
{
	if (lines_.empty() || !lines)
		return;
	/* Without a choice the text scrolls. So it does while the selection
	   is out of sight, and on the way up from the first entry as long as
	   text is cut off above it: only then the selection goes round. An
	   entry is read to its end before the selection leaves it. */
	if (!selected_ || !selectionInView() || (lines < 0 && textAbove()) || entryCutOff(lines))
	{
		scrollTo(first_ + lines, on_screen);
		return;
	}

	int next = selected_ + lines;
	/* one step past an end goes round to the other */
	if (lines == 1 && next > entries_)
		next = 1;
	else if (lines == -1 && next < 1)
		next = entries_;
	select(std::max(1, std::min(next, entries_)), on_screen);
}

void CCamContent::movePage(int pages, bool on_screen)
{
	if (lines_.empty() || !pages || !visible_)
		return;
	if (!selected_ || !selectionInView() || (pages < 0 && textAbove()) || entryCutOff(pages))
	{
		scrollTo(first_ + pages * visible_, on_screen);
		return;
	}

	const int last = (int) lines_.size() - 1;
	int at = std::max(0, std::min(lineOf(selected_) + pages * visible_, last));
	const int step = pages > 0 ? 1 : -1;
	while (at >= 0 && at <= last && lines_[at].kind != Line::Entry)
		at += step;
	if (at < 0 || at > last)
		at = lineOf(pages > 0 ? entries_ : 1);
	int entry = lines_[at].entry;
	/* a page inside an entry taller than the window: on to the next */
	if (entry == selected_)
		entry = std::max(1, std::min(selected_ + (pages > 0 ? 1 : -1), entries_));
	select(entry, on_screen);
}

void CCamContent::paintRule(int rx, int ry, int rw)
{
	frameBuffer->paintBoxRel(rx, ry, rw, 1, COL_MENUCONTENT_PLUS_3);
}

void CCamContent::paintLines(int from, int to)
{
	from = std::max(from, first_);
	to = std::min(to, std::min(first_ + visible_, (int) lines_.size()) - 1);
	if (from > to)
		return;

	const int bar = scrolls() ? barReserve() : 0;
	const int x0 = getRealXPos() + inset();
	const int w0 = width - 2 * inset() - bar;
	const int y0 = getRealYPos() + region_y_ + (from - first_) * unit_;
	const int text_x = getRealXPos() + padX();
	const int text_w = std::max(1, width - 2 * padX() - bar);

	frameBuffer->paintBoxRel(x0, y0, w0, (to - from + 1) * unit_, COL_MENUCONTENT_PLUS_1);

	/* the bar behind the lines of the entry the selection is on */
	int sel_from = -1;
	int sel_to = -1;
	for (int i = from; i <= to; i++)
	{
		if (selected_ && lines_[i].kind == Line::Entry && lines_[i].entry == selected_)
		{
			if (sel_from < 0)
				sel_from = i;
			sel_to = i;
		}
	}
	if (sel_from >= 0)
		frameBuffer->paintBoxRel(x0, y0 + (sel_from - from) * unit_, w0, (sel_to - sel_from + 1) * unit_,
			COL_MENUCONTENTSELECTED_PLUS_0, RADIUS_LARGE);

	for (int i = from; i <= to; i++)
	{
		const Line &l = lines_[i];
		const int ly = y0 + (i - from) * unit_;

		if (l.kind == Line::Rule)
		{
			paintRule(text_x, ly + unit_ / 2, text_w);
			continue;
		}

		const bool sel = selected_ && l.kind == Line::Entry && l.entry == selected_;
		const fb_pixel_t color = sel ? COL_MENUCONTENTSELECTED_TEXT : COL_MENUCONTENT_TEXT;
		int lx = text_x;
		int lw = text_w;
		if (l.kind == Line::Entry && digit_w_)
		{
			/* the digits that choose directly: 1 to 9, then 0 for the tenth */
			if (l.head && l.entry <= 10)
				font_->RenderString(lx, textY(ly, unit_, font_), digit_w_, std::string(1, (char) ('0' + l.entry % 10)), color);
			lx += digit_w_;
			lw = std::max(1, lw - digit_w_);
		}
		if (!l.text.empty())
			font_->RenderString(lx, textY(ly, unit_, font_), lw, l.text, color);
	}
}

void CCamContent::paintEntry(int entry)
{
	const int a = lineOf(entry);
	int b = a;
	while (b + 1 < (int) lines_.size() && lines_[b + 1].kind == Line::Entry && lines_[b + 1].entry == entry)
		b++;
	paintLines(a, b);
}

void CCamContent::paintRegion()
{
	if (lines_.empty())
		return;

	paintLines(first_, first_ + visible_ - 1);

	if (scrolls())
	{
		const int pages = ((int) lines_.size() + visible_ - 1) / visible_;
		const int page = first_ + visible_ >= (int) lines_.size() ? pages - 1 : first_ / visible_;
		paintScrollBar(getRealXPos() + width - inset() - SCROLLBAR_WIDTH, getRealYPos() + region_y_,
			SCROLLBAR_WIDTH, visible_ * unit_, pages, page);
	}
}

void CCamContent::paintAll()
{
	const int text_x = getRealXPos() + padX();
	const int text_w = std::max(1, width - 2 * padX());
	int ty = getRealYPos() + padY();

	for (size_t i = 0; i < head_.size(); i++)
	{
		if (!head_[i].empty())
			font_->RenderString(text_x, textY(ty, unit_, font_), text_w, head_[i], COL_MENUCONTENT_TEXT);
		ty += unit_;
	}
	if (!head_.empty() && !lines_.empty())
		paintRule(text_x, ty + ruleHeight() / 2, text_w);

	paintRegion();

	ty = getRealYPos() + region_y_ + visible_ * unit_;
	if (!foot_.empty() && (!head_.empty() || !lines_.empty()))
	{
		paintRule(text_x, ty + ruleHeight() / 2, text_w);
		ty += ruleHeight();
	}
	for (size_t i = 0; i < foot_.size(); i++)
	{
		if (!foot_[i].empty())
			hint_->RenderString(text_x, textY(ty, hint_unit_, hint_), text_w, foot_[i], COL_MENUCONTENT_TEXT);
		ty += hint_unit_;
	}
}

void CCamContent::paint(const bool &do_save_bg)
{
	if (!font_)
		return;

	paintInit(do_save_bg);
	paintAll();
}

CCamWindow::CCamWindow(int full_width)
	: CComponentsWindow(CC_CENTERED, CC_CENTERED, full_width, CFrameBuffer::getInstance()->scale2Res(200), "", "", NULL,
		CC_SHADOW_ON, COL_FRAME_PLUS_0, COL_MENUCONTENT_PLUS_1, COL_SHADOW_PLUS_0, HINTBOX_DEFAULT_FRAME_WIDTH)
{
	cc_item_type.name = "cam_window";
	corner_rad = RADIUS_LARGE;

	full_width_ = full_width;
	bar_on_ = false;
	waiting_ = false;
	foot_scrolls_ = false;
	keys_ = KeysNone;

	content_ = new CCamContent();
	addWindowItem(content_);

	bar_ = new CProgressBar();
	bar_->setItemName("cam_window_time");
	bar_->setType(CProgressBar::PB_TIMESCALE);
	bar_->allowPaint(false);
	addWindowItem(bar_);

	enableShadow();
}

void CCamWindow::applyStyle()
{
	col_body_std = COL_MENUCONTENT_PLUS_1;

	if (getHeaderObject())
		getHeaderObject()->setColorBody(COL_MENUHEAD_PLUS_0);
	if (getBodyObject())
	{
		getBodyObject()->setColorBody(COL_MENUCONTENT_PLUS_1);
		getBodyObject()->doPaintBg(true);
	}
	if (getFooterObject())
	{
		getFooterObject()->setColorBody(COL_MENUFOOT_PLUS_0);
		getFooterObject()->doPaintBg(true);
		getFooterObject()->enableButtonBg(true);
		getFooterObject()->ButtonsOnTop(true);
	}
}

void CCamWindow::setFooter(Keys keys, bool is_waiting)
{
	if (!getFooterObject())
		return;

	std::vector<button_label_cc> buttons;
	button_label_cc b;

	if (is_waiting || keys == KeysCancel)
	{
		/* what is waited for stands in front of the key, in its row and type */
		if (is_waiting && !waiting_hint_.empty())
		{
			b.text = waiting_hint_;
			buttons.push_back(b);
		}
		b.button = NEUTRINO_ICON_BUTTON_HOME;
		b.text.clear();
		b.locale = LOCALE_MENU_CANCEL;
		buttons.push_back(b);
	}
	else
	{
		if (keys != KeysNone)
		{
			b.button = NEUTRINO_ICON_BUTTON_OKAY;
			b.locale = keys == KeysMenu ? LOCALE_CI_KEY_SELECT : LOCALE_MENU_NEXT;
			buttons.push_back(b);
		}
		if (keys == KeysMenu || keys == KeysList)
		{
			b.button = NEUTRINO_ICON_BUTTON_HOME;
			b.locale = LOCALE_MENU_BACK;
			buttons.push_back(b);
		}
		if (keys == KeysMenu)
		{
			b.button = NEUTRINO_ICON_BUTTON_MENU;
			b.locale = LOCALE_CI_KEY_CLOSE;
			buttons.push_back(b);
		}
		else if (content_->scrolls())
		{
			b.button = NEUTRINO_ICON_BUTTON_DOWN;
			b.locale = LOCALE_CI_KEY_SCROLL;
			buttons.push_back(b);
		}
	}

	foot_scrolls_ = content_->scrolls();
	getFooterObject()->setButtonLabels(buttons, CFrameBuffer::getInstance()->scale2Res(20), CFrameBuffer::getInstance()->scale2Res(220));
}

void CCamWindow::show(const Content &content)
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	const bool footer = content.keys != KeysNone;
	const int full = std::min(full_width_, (int) fb->getScreenWidth() - 2 * OFFSET_INNER_MID);
	const int head_h = getHeaderObject() ? getHeaderObject()->getHeight() : 0;
	/* the footer takes the height of the header */
	const int foot_h = footer ? head_h : 0;

	int w = full;
	if (content.compact)
	{
		/* icon and close button are no wider than the header is high */
		const int title_w = g_Font[SNeutrinoSettings::FONT_TYPE_MENU_TITLE]->getRenderWidth(content.title)
			+ 2 * head_h + 4 * OFFSET_INNER_MID;
		w = std::max(CCamContent::naturalWidth(content), title_w) + 2 * fr_thickness;
		w = std::max(w, fb->scale2Res(HINTBOX_MIN_WIDTH));
		w = std::min(w, full);
	}

	const int bar_h = std::max(1, TIMEOUT_BAR_HEIGHT);
	const int body_w = w - 2 * fr_thickness;
	const int body_max = (int) fb->getScreenHeight() * 80 / 100 - head_h - foot_h - 2 * fr_thickness - bar_h;
	const int content_h = content_->arrange(content, body_w, body_max);
	const int h = head_h + foot_h + 2 * fr_thickness + bar_h + content_h;

	const bool in_place = isPainted() && w == width && h == height && footer == ccw_show_footer;
	const bool same_head = in_place && content.title == title_ && content.icon == ccw_icon_name;
	/* a list names the key that scrolls only where there is something to scroll */
	const bool same_foot = in_place && content.keys == keys_ && !waiting_ && content_->scrolls() == foot_scrolls_;

	/* A window that changes its size gives its pixels back first. Nothing
	   is waited for in between, so nothing else gets to paint there. */
	if (isPainted() && !in_place)
		hide();

	keys_ = content.keys;
	waiting_ = false;
	title_ = content.title;

	if (!in_place)
	{
		width = w;
		height = h;
		setCenterPos(CC_ALONG_X | CC_ALONG_Y);
		ccw_show_footer = footer;
	}
	/* the header cuts a title that is too wide in the middle of a letter */
	ccw_caption = cutString(content.title, SNeutrinoSettings::FONT_TYPE_MENU_TITLE,
		std::max(1, width - 2 * fr_thickness - 2 * head_h - 4 * OFFSET_INNER_MID));
	ccw_icon_name = content.icon;
	ccw_buttons = footer ? CComponentsHeader::CC_BTN_EXIT : 0;

	if (!same_foot && in_place && getFooterObject())
		getFooterObject()->kill(COL_MENUFOOT_PLUS_0);
	if (!same_head && in_place && getHeaderObject())
		getHeaderObject()->kill(COL_MENUHEAD_PLUS_0);

	Refresh();
	applyStyle();
	if (footer && (!same_foot || !in_place))
		setFooter(keys_, false);

	content_->setDimensionsAll(0, bar_h, body_w, content_h);
	bar_->setDimensionsAll(0, 0, body_w, bar_h);

	if (!in_place)
	{
		/* The bar lays its place out only before its first paint, and
		   the window stands somewhere else now. */
		bar_->reset();
		paint(CC_SAVE_SCREEN_YES);
		return;
	}

	/* same place, same size: only what changed is painted over */
	if (!same_head && getHeaderObject())
		getHeaderObject()->paint(CC_SAVE_SCREEN_NO);
	if (!same_foot && getFooterObject())
		getFooterObject()->paint(CC_SAVE_SCREEN_NO);
	content_->kill();
	content_->paint(CC_SAVE_SCREEN_NO);
}

void CCamWindow::hide()
{
	bar_on_ = false;
	bar_->allowPaint(false);
	waiting_ = false;
	CComponentsWindow::hide();
}

void CCamWindow::repaint()
{
	if (!isPainted())
		return;

	/* Its pixels go back first, so the window saves what is behind it
	   afresh; state and layout stay as they are. */
	CComponentsWindow::hide();
	paint(CC_SAVE_SCREEN_YES);
}

int CCamWindow::selected() const
{
	return content_->selected();
}

void CCamWindow::select(int entry)
{
	content_->select(entry, isPainted());
}

bool CCamWindow::showSelection()
{
	return content_->showSelection(isPainted());
}

void CCamWindow::move(int by)
{
	content_->move(by, isPainted());
}

void CCamWindow::movePage(int pages)
{
	content_->movePage(pages, isPainted());
}

int CCamWindow::lines() const
{
	return content_->lineCount();
}

void CCamWindow::setWaiting(bool on, const std::string &hint)
{
	if (on == waiting_ || keys_ == KeysNone || !getFooterObject())
		return;
	waiting_ = on;
	waiting_hint_ = hint;

	if (isPainted())
		getFooterObject()->kill(COL_MENUFOOT_PLUS_0);
	setFooter(keys_, waiting_);
	if (isPainted())
		getFooterObject()->paint(CC_SAVE_SCREEN_NO);
}

void CCamWindow::setTimeBar(int64_t left_ms, int64_t whole_ms)
{
	moveTimeBar(bar_, bar_on_, isPainted(), left_ms, whole_ms);
}

CCamHint::CCamHint(const std::string &title, const std::string &text, bool exit_key)
	: CHintBox(title.c_str(), text.c_str(), HINTBOX_MIN_WIDTH, NEUTRINO_ICON_INFO, NULL,
		exit_key ? CComponentsHeader::CC_BTN_EXIT : 0)
{
	cc_item_type.name = "cam_hint";
	bar_on_ = false;
	lines_ = text.empty() ? 0 : (int) std::count(text.begin(), text.end(), '\n') + 1;

	/* Where the hint windows have their bar: on top of the body. A part
	   of the body, the bar takes the colour of the body when it goes. */
	bar_ = new CProgressBar();
	bar_->setItemName("cam_hint_time");
	bar_->setType(CProgressBar::PB_TIMESCALE);
	bar_->allowPaint(false);
	bar_->setDimensionsAll(0, 0, ccw_body->getWidth(), std::max(1, TIMEOUT_BAR_HEIGHT));
	addHintItem(bar_);
}

void CCamHint::scroll(int pages)
{
	if (!enable_txt_scroll || !pages)
		return;
	if (pages > 0)
		scroll_down();
	else
		scroll_up();
	/* the text paints its background over the bar where they meet */
	if (bar_on_ && isPainted())
	{
		bar_->kill();
		bar_->paint(CC_SAVE_SCREEN_NO);
	}
}

void CCamHint::setTimeBar(int64_t left_ms, int64_t whole_ms)
{
	moveTimeBar(bar_, bar_on_, isPainted(), left_ms, whole_ms);
}
