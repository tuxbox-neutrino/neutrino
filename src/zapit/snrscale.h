/*
 * snrscale.h - a signal to noise ratio in decibels as a share
 *
 * Copyright (C) 2026 Tuxbox-Project (signal to noise ratio in decibels)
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
 * A driver tells the signal to noise ratio as a part of 65535 or in
 * thousandths of a decibel. Whoever shows it or hands it on takes it as a
 * part of 65535.
 */

#ifndef __zapit_snrscale_h__
#define __zapit_snrscale_h__

#include <stdint.h>

#include <zapit/frontend_types.h>

namespace snrscale
{

/* The ratio that counts as full, in thousandths of a decibel. What is sent by
   satellite needs the least, what is sent by cable the most. */
inline int64_t full(delivery_system_t by)
{
	if (ZAPIT_DS_IS_CABLE(by))
		return 42000;
	if (ZAPIT_DS_IS_TERR(by))
		return 29000;
	return 16000;
}

/* A ratio in thousandths of a decibel as a part of 65535: 0 at 0 dB and
   below. */
inline uint16_t share(int64_t thousandths, delivery_system_t by)
{
	const int64_t most = full(by);
	if (thousandths <= 0)
		return 0;
	return (uint16_t) (thousandths >= most ? 65535 : thousandths * 65535 / most);
}

} // namespace snrscale

#endif
