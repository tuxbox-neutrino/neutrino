/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	Modern input field
	Copyright (C) 2026

	License: GPL
*/

#ifndef __CC_INPUT_FIELD_H__
#define __CC_INPUT_FIELD_H__

#include "cc_item.h"

#include <string>

class CCInputBuffer;
class CComponentsShapeSquare;
class Font;

class CCInputField : public CComponentsItem
{
	private:
		CCInputBuffer *if_buffer;
		CComponentsShapeSquare *if_caret;
		Font *if_font;
		std::string if_placeholder;
		int if_viewport_start;
		int if_padding_x;
		int if_padding_y;
		int if_caret_width;
		bool if_password_mode;
		bool if_focused;
		bool if_caret_unfocused;
		bool if_cell_caret;
		bool if_cell_caret_plain_minus;
		bool if_cap_centering;
		bool if_error_state;
		fb_pixel_t if_col_text;
		fb_pixel_t if_col_placeholder;
		fb_pixel_t if_col_error;
		fb_pixel_t if_col_frame;
		fb_pixel_t if_col_body;
		fb_pixel_t if_col_body_focus;

		void initCaret(const int &x_pos, const int &caret_h,
			const std::string &cell_glyph, const int &cell_w,
			const int &text_y);
		void syncFieldColors();
		int getContentWidth() const;
		int getContentX() const;
		int getTextY(bool cap_band) const;
		int getCaretY(const int &caret_h) const;
		std::string getDisplayGlyph(size_t index) const;
		std::string getDisplayRange(size_t first, size_t last) const;

	public:
		CCInputField(const int &x_pos = 0,
			const int &y_pos = 0,
			const int &w = 0,
			const int &h = 0,
			Font *font_text = NULL,
			CComponentsForm *parent = NULL,
			const int &shadow_mode = CC_SHADOW_OFF,
			const fb_pixel_t &color_text = COL_MENUCONTENT_TEXT,
			const fb_pixel_t &color_frame = COL_FRAME_PLUS_0,
			const fb_pixel_t &color_body = COL_MENUCONTENT_PLUS_2,
			const fb_pixel_t &color_body_focus = COL_MENUCONTENTSELECTED_PLUS_0,
			const fb_pixel_t &color_shadow = COL_SHADOW_PLUS_0);
		virtual ~CCInputField();

		void setBuffer(CCInputBuffer *buffer);
		void setPlaceholder(const std::string &text);
		void setPasswordMode(bool enabled = true);
		void setFieldFocus(bool focused = true);
		void setErrorState(bool enabled = true);
		///true while the error frame is set - paint() reads this
		bool getErrorState() const {return if_error_state;}
		void setFont(Font *font);
		void setColors(const fb_pixel_t &color_text,
			const fb_pixel_t &color_frame,
			const fb_pixel_t &color_body,
			const fb_pixel_t &color_body_focus);
		/**
		 * Colour of the placeholder, i.e. the hint shown while the
		 * buffer is empty.
		 *
		 * Defaults to COL_MENUCONTENTINACTIVE_TEXT, the OSD's colour
		 * for "not active here" - the same one a disabled menu entry
		 * uses. It is a value each theme sets in its own right, which
		 * is the point: reach for a *_TEXT_PLUS_n neighbour of the text
		 * colour instead and the hint is tied to the text at a fixed
		 * distance that no theme can widen. setPalette() derives those
		 * slots from one base with fixed brightness offsets - for the
		 * dark family -52 and -60, so those two neighbours sit at most
		 * 8 of 255 steps apart and collapse onto the same value on a
		 * dark base. That is how this field once ended up with a
		 * placeholder nobody could tell from the typed text.
		 */
		void setPlaceholderColor(const fb_pixel_t &color);
		void setCaretWidth(const int &caret_width);

		/**
		 * Stops the caret's blink timer. The owner calls this before a
		 * modal prompt paints over the field: the timer thread would
		 * keep flipping the caret and restoring its stale snapshot
		 * right through the box. The next paint() arms it again.
		 */
		void cancelCaretBlink(bool keep_on_screen = false);

		/**
		 * Keeps the caret on screen while the field has no key focus.
		 *
		 * For a field that stays the editing target when another item
		 * takes the keys - the single-field dialog hands them to its
		 * on-screen keyboard, yet green and the typed glyphs still
		 * land at the cursor. The caret then paints once, without the
		 * blink timer: blinking says "type here", a standing caret
		 * says "this is where edits land". The old code hid the caret
		 * wholesale on focus loss because a timer-driven one could
		 * not simply be left running - it keeps flipping pixels over
		 * whatever paints on top.
		 *
		 * Off by default: in a multi-field form an unfocused row is
		 * inactive, and a caret in every row would say six things at
		 * once.
		 */
		void enableUnfocusedCaret(bool enable = true);

		/**
		 * Marks the glyph under the cursor instead of the gap before it.
		 *
		 * For fields of fixed cells, where a typed glyph replaces the
		 * one under the cursor: a bar at the cell's left edge reads as
		 * "inserts here", and the next digit then lands one place
		 * further right than the user expects. The cell blinks as a
		 * block in the text colour with its glyph cut out of it. At the
		 * end of the buffer, with no cell under the cursor, the bar
		 * stays. Off by default - text fields insert.
		 *
		 * The inverted glyph is drawn within the cell only as far as
		 * its ink stays inside it: what reaches out to the left or
		 * below is not restored when the block blinks off. Fine for
		 * digits, hex and the like; not for text.
		 *
		 * plain_on_minus keeps the bar on a minus: for a signed number,
		 * whose minus is no place the keys count. A field of cells
		 * where a minus is a value of its own, such as a day not
		 * chosen, leaves it off.
		 */
		void enableCellCaret(bool enable = true, bool plain_on_minus = false);

		/**
		 * Centres the cap height in the field instead of the band from
		 * the ascender down to the descender. For content that never
		 * reaches below the baseline - digits and hex: centred with
		 * room for a descender they would sit high. The placeholder
		 * stays centred as text.
		 */
		void enableCapCentering(bool enable = true);
		void setPadding(const int &x_pad, const int &y_pad);
		void ensureCursorVisible();

		virtual void paint(const bool &do_save_bg = CC_SAVE_SCREEN_YES);
		virtual void hide();
};

#endif
