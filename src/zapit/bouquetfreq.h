/*
 * bouquetfreq.h - the frequency of a bouquet entry as a frequency id
 *
 * Copyright (C) 2026 Tuxbox-Project (frequency of a bouquet entry)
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
 * Neutrino writes its own frequency id into a bouquet file. Channel list
 * editors write the frequency there, in the unit they found it in.
 */

#ifndef __zapit_bouquetfreq_h__
#define __zapit_bouquetfreq_h__

#include <zapit/types.h>

namespace bouquetfreq
{

/* The largest number taken as an id: that of a satellite counts in MHz and
   stays below it, a frequency in kHz does not. */
const unsigned int LARGEST_ID = 30 * 1000;

/* Above it a number is in Hz. A satellite frequency in kHz stays below it, a
   cable or terrestrial frequency in Hz does not. */
const unsigned int LARGEST_KHZ = 30 * 1000 * 1000;

/* The id for the number a bouquet file gives: an id, a frequency in kHz or a
   frequency in Hz. A cable id counts in steps of 100 kHz, any other in MHz. */
inline freq_id_t id(unsigned int given, bool cable)
{
	if (given <= LARGEST_ID)
		return (freq_id_t) given;
	if (given > LARGEST_KHZ)
		given /= 1000;
	return CREATE_FREQ_ID(given, cable);
}

} // namespace bouquetfreq

#endif
