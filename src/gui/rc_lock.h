/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Copyright (C) 2015 Sven Hoefer (svenhoefer)

	License: GPL

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/


#ifndef _rc_lock_
#define _rc_lock_

#include <gui/widget/menue.h>

#include <string>

class CRCLock: public CMenuTarget
{
private:
	bool locked;
	/* the message is on the screen after which the box locks by itself */
	bool announced;
	/* an unlock has come in since the lock was asked for */
	bool unlocked;
	CComponentsPicture *lockIcon;

	void lockRC();

public:
	CRCLock();
	~CRCLock();
	static CRCLock* getInstance();

	static const std::string NO_USER_INPUT;

	int isLocked() { return locked; }
	/* Notes that an unlock has come in. A lock that is on ends when the
	   window over it that has read the unlock is closed. One that is
	   announced does not come on when its message has run out. */
	void unlock() { unlocked = true; }
	int exec(CMenuTarget* parent, const std::string & actionKey);
};

#endif
