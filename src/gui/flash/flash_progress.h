/*
 * flash_progress.h - what is on the screen while an image is flashed
 *
 * Copyright (C) 2027 Tuxbox-Project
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

#ifndef __flash_progress__
#define __flash_progress__

#include <gui/widget/progresswindow.h>
#include <system/localize.h>

#include <stdint.h>

#include <string>

/* A window with a line that says what is done right now, a bar for that and a
 * bar for the whole. While the bar does not move the line tells the seconds
 * that have passed, so that nobody takes the box for dead. Line and bar are
 * left alone once neutrino is known to be ended, as what they are painted
 * with may be gone soon. */
class CFlashProgress
{
public:
	explicit CFlashProgress(const std::string &text);
	~CFlashProgress();

	void show(const std::string &text);
	/* The last line: everything is done, no seconds are told. */
	void showEnd(const std::string &text);

	void setBar(int percent);
	void setWhole(int percent);

	/* To be called a few times each second. */
	void tick();

private:
	void writeLine();

	CProgressWindow window;
	std::string current;
	int bar;		/* -1 while it is not known */
	int whole;
	int seconds;		/* as the line tells them, 0 without */
	uint64_t since;		/* when line or bar last changed */
	bool ended;
};

#endif
