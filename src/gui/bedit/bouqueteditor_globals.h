/*
	neutrino bouquet editor - globals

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

#ifndef __bouqueteditor_globals__
#define __bouqueteditor_globals__

#include <driver/fontrenderer.h>
#include <gui/components/cc.h>


class CBEGlobals
{
	protected:
		CComponentsDetailsLine *dline;
		CComponentsInfoBox *ibox;
		CComponentsHeader *header;
		CComponentsFooter *footer;

		CFrameBuffer *frameBuffer;

		int x;
		int y;
		int width;
		int height;

		int header_height;
		int body_height;
		int item_height;
		int footer_height;
		int info_height;

		Font *item_font;
		Font *info_font;

		int action_icon_width;
		int status_icon_width;

		unsigned int items_count;
		int* timeout_ptr;

		void init();

		void paintHead(const std::string& Caption, const char* Icon);
		void paintBody();
		void paintFoot(const size_t& label_count, const struct button_label * const content);

		virtual std::string getInfoText(int index) = 0;
		void paintDetails(int pos, int current);
		void killDetails();

		/* The editor closes at once, with every window over it: one it
		   opened was closed for everything, or handleMsg answered
		   cancel_all. */
		bool leave_all;
		/* Sets leave_all too while a message is held for the editors
		   (CNeutrinoApp::systemMsgWaiting), and answers it. */
		bool mustLeave();
		/* An error box as DisplayErrorMessage shows it; true when it was
		   closed for everything. */
		bool showError(const char * const text);

	public:
		CBEGlobals();
		virtual ~CBEGlobals();

		void hide();
		void ResetModules();
};

#endif
