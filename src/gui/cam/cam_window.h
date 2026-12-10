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
 *
 * One window for the menus and lists of a module and the word that it is
 * to answer. The text stands above the entries, the module's footer line
 * below them, and what does not fit scrolls. The notices about a slot and
 * a text the module puts up by itself go into a hint box, as the
 * application shows its messages. Neither runs a loop of its own or knows
 * a module: the dialog that owns them reads the keys, says what to show
 * and moves the selection.
 */

#ifndef __cam_window_h__
#define __cam_window_h__

#include <stdint.h>
#include <string>
#include <vector>

#include <gui/components/cc.h>
#include <gui/widget/hintbox.h>

class CCamContent;
class CProgressBar;
class Font;

class CCamWindow : public CComponentsWindow
{
	public:
		/* the keys the footer names */
		enum Keys
		{
			KeysNone,    // no footer
			KeysMenu,    // choose, back, close
			KeysList,    // on, back
			KeysCancel   // cancel
		};

		struct Content
		{
			std::string title;
			std::string icon;
			std::vector<std::string> text;    // above the entries
			std::vector<std::string> items;
			std::vector<std::string> bottom;  // below them
			bool choice;     // an entry can be chosen
			int selected;    // the entry the selection starts on, counted from 1
			bool text_new;   // the text was not there when that entry was chosen
			bool compact;    // as wide as the text, not as the input windows
			Keys keys;

			Content() : choice(false), selected(1), text_new(false), compact(false), keys(KeysNone) {}
		};

		/* full_width: of the window in its full form */
		explicit CCamWindow(int full_width);

		/* Shows the content. A window that keeps its size is painted over in
		   place; one that changes it goes and comes back in one step. */
		void show(const Content &content);
		void hide();
		/* Paints the window anew as it stands, after something else was
		   painted over it. */
		void repaint();

		/* The entry the selection is on, counted from 1; 0: nothing to choose. */
		int selected() const;
		void select(int entry);
		/* A text longer than the window pushes the first entry out of
		   view. Brings the selection back into view; false: it was there. */
		bool showSelection();
		/* Moves the selection. The text moves where there is nothing to
		   choose, while the selection is out of view, on the way up from
		   the first entry as long as text is cut off above it, and through
		   an entry taller than the window before the selection leaves it. */
		void move(int lines);
		void movePage(int pages);
		/* Lines the content has in all, for the log of a test. */
		int lines() const;

		/* The footer says with hint that the module is to answer, and names
		   the key that gives up. */
		void setWaiting(bool on, const std::string &hint = std::string());
		bool waiting() const { return waiting_; }

		/* The bar for the time the window stays. whole_ms 0 takes it away. */
		void setTimeBar(int64_t left_ms, int64_t whole_ms);

		/* Breaks lines at spaces so that none is wider than width. */
		static std::vector<std::string> wrap(const std::vector<std::string> &lines, Font *font, int width);

	private:
		void applyStyle();
		void setFooter(Keys keys, bool waiting);

		int full_width_;
		CCamContent *content_;
		CProgressBar *bar_;
		bool bar_on_;
		bool waiting_;
		std::string waiting_hint_;
		std::string title_;   // as given, before it was cut to the header
		bool foot_scrolls_;   // the footer names the key that scrolls
		Keys keys_;
};

/* The hint box. Its time bar is moved by the loop of the dialog, as the one
   of the window is: no timer of its own paints while that loop paints. */
class CCamHint : public CHintBox
{
	public:
		/* exit_key: the header shows the key that closes the box */
		CCamHint(const std::string &title, const std::string &text, bool exit_key);

		/* Pages through a text longer than the box. */
		void scroll(int pages);
		/* The bar for the time the box stays. whole_ms 0 takes it away. */
		void setTimeBar(int64_t left_ms, int64_t whole_ms);
		/* Lines of the text, for the log of a test. */
		int lines() const { return lines_; }

	private:
		CProgressBar *bar_;
		bool bar_on_;
		int lines_;
};

#endif
