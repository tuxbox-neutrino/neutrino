/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	PIN input dialog
	Copyright (C) 2026

	License: GPL
*/

#ifndef __CC_PIN_INPUT_DIALOG_H__
#define __CC_PIN_INPUT_DIALOG_H__

#include "cc_input_dialog.h"

/**
 * Input dialog for a PIN: digits only, shown as stars, of a fixed length.
 *
 * The last digit saves and closes the dialog, as the PIN prompts always
 * did; OK saves a shorter entry. Back and the timeout leave with the value
 * as it was, without asking about the digits typed - a PIN is not worth a
 * second question. The timeout is 30 seconds, not the menu timeout: a
 * prompt raised while zapping must not stand forever when the menu
 * timeout is off.
 *
 * Up and down leave the dialog by default and are handed on to the screen
 * below, so a locked channel can be zapped past and a locked menu entry
 * skipped without typing anything.
 */
class CCPinInputDialog : public CCTextInputDialog
{
	private:
		size_t cpd_length;
		bool cpd_leave_on_updown;
		///the age of the protection that asks, NULL when no lock event is about it
		const int *cpd_lock_age;
		///the channel and the programme the PIN is asked for, 0 as long as no programme is known
		uint64_t cpd_lock_channel;
		uint64_t cpd_lock_programme;
		const std::string *cpd_expected;

		void initPin(size_t length);
		bool checkExpected(const std::string &text, std::string &reason);

	protected:
		int onDialogMsg(neutrino_msg_t msg, neutrino_msg_data_t data);
		bool stillAsked();
		int onAfterInsert();
		void onBeforeExec();

	public:
		CCPinInputDialog(const neutrino_locale_t title,
			std::string *value,
			size_t length,
			CChangeObserver *observ = NULL);
		CCPinInputDialog(const std::string &title,
			std::string *value,
			size_t length,
			CChangeObserver *observ = NULL);
		virtual ~CCPinInputDialog() {}

		///false shows the digits from the start, for an answer the asking side does not hide either
		void setMasked(bool masked);
		///false keeps up and down in the dialog instead of handing them on
		void setLeaveOnUpDown(bool leave);
		/**
		 * age is the one the protection that opened the prompt goes by.
		 * The application updates it from the program lock events that
		 * are about it, and the dialog closes once it needs no PIN any
		 * more. Any other age leaves the question as it is. Once another
		 * channel or programme than the one of this call is live, the
		 * dialog closes before it reads the next message, so that the
		 * new one gets a prompt of its own.
		 */
		void watchLockStatus(const int *age);
		/**
		 * Saves only this PIN, or an empty entry. A wrong one is
		 * refused in place: the field turns red, says so and empties
		 * for the next try. Closing on every wrong PIN and opening the
		 * same prompt again reads as a loop that never lets the user in.
		 */
		void setExpectedPin(const std::string *pin);
};

#endif
