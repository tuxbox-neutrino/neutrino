/*
	neutrino bouquet editor - bouquets editor

	Copyright (C) 2001 Steffen Hehn 'McClean'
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

#ifndef __bouqueteditor_bouquets__
#define __bouqueteditor_bouquets__

#include <string>

#include <gui/components/cc.h>
#include <gui/widget/listhelpers.h>
#include <gui/widget/menue.h>
#include <zapit/bouquets.h>
#include <zapit/channel.h>
#include <zapit/client/zapitclient.h>

#include "bouqueteditor_globals.h"

/* class for handling when bouquets changed.                  */
/* This class should be a temporarily work around             */
/* and should be replaced by standard neutrino event handlers */
/* (libevent) */
class CBouquetEditorEvents
{
public:
	virtual void onBouquetsChanged() {};
};

class CBEBouquetWidget : public CBEGlobals, public CMenuTarget, public CListHelpers
{
	private:
		enum
		{
			beDefault,
			beMoving
		} state;

		unsigned int selected;
		unsigned int origPosition;
		unsigned int newPosition;

		unsigned int liststart;

		/* what the hide and the lock key read on the screen, and whether
		   the rename key is there */
		neutrino_locale_t foot_hide;
		neutrino_locale_t foot_lock;
		bool foot_rename;

		int iconoffset;

		bool bouquetsChanged;
		/* The daemon did not confirm the save or discard: the hold is kept past
		   exec, and this says what is said once it has confirmed
		   (CNeutrinoApp::SETTLED_PUBLISH, SETTLED_REBUILD); zero when it has. */
		unsigned unsettled;

		void paintHead();

		void paintItem(int pos);
		void paintItems();
		/* changed_only: painted only when the hide or the lock key reads
		   differently than on the screen, or the rename key comes or goes */
		void paintFoot(bool changed_only = false);

		void updateSelection(unsigned int newpos);

		void deleteBouquet();
		void addBouquet();
		void beginMoveBouquet();
		void finishMoveBouquet();
		void cancelMoveBouquet();
		void internalMoveBouquet(unsigned int fromPosition, unsigned int toPosition);
		void renameBouquet();
		void switchHideBouquet();
		void switchLockBouquet();

		/* show_error false: a failure goes to the log only, for an editor
		   closing for a held message */
		void saveChanges(bool show_error = true);
		void discardChanges();
		/* Ends a move and saves what changed, for an editor that closes at
		   once (mustLeave). */
		void leaveNow();

		std::string inputName(const char* const defaultName, const neutrino_locale_t caption);
		std::string getInfoText(int /*index*/) { return ""; };

	public:
		CBEBouquetWidget();

		//CZapitClient::BouquetList Bouquets;
		BouquetList * Bouquets;
		int exec(CMenuTarget* parent, const std::string & actionKey);
		void hide(){CBEGlobals::hide();}
};

#endif
