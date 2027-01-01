/*
 * flash_progress.cpp - what is on the screen while an image is flashed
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <global.h>

#include "flash_progress.h"
#include "flash_rules.h"

#include <driver/abstime.h>
#include <system/helpers.h>
#include <system/stopsignal.h>

CFlashProgress::CFlashProgress(const std::string &text)
	: bar(-1), whole(-1), seconds(0), since(0), ended(false)
{
	window.showHeader(false);
	window.setTitle(LOCALE_FLASHMANAGER_HEAD);
	window.paint();
	show(text);
}

CFlashProgress::~CFlashProgress()
{
	window.hide();
}

void CFlashProgress::show(const std::string &text)
{
	if (text == current)
		return;
	current = text;
	bar = -1;
	seconds = 0;
	since = time_monotonic_us();
	writeLine();
}

void CFlashProgress::showEnd(const std::string &text)
{
	show(text);
	ended = true;
}

void CFlashProgress::setBar(int percent)
{
	if (percent == bar)
		return;
	bar = percent;
	since = time_monotonic_us();
	if (!stopsignal::ending())
		window.showLocalStatus(percent);
}

void CFlashProgress::setWhole(int percent)
{
	if (percent <= whole)
		return;
	whole = percent;
	if (!stopsignal::ending())
		window.showGlobalStatus(percent);
}

void CFlashProgress::tick()
{
	if (ended)
		return;

	const int passed = flash_rules::secondsToTell(bar, (int)((time_monotonic_us() - since) / (1000 * 1000)));
	if (passed == seconds)
		return;
	seconds = passed;
	writeLine();
}

void CFlashProgress::writeLine()
{
	if (stopsignal::ending())
		return;
	std::string line = current;
	if (seconds > 0)
		line += " " + to_string(seconds) + " s";
	window.showStatusMessageUTF(line);
}
