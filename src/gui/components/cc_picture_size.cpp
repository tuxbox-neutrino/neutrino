/*
 * cc_picture_size.cpp - the size a picture is drawn at
 *
 * Copyright (C) 2012-2021, Thilo Graf 'dbt'
 * Copyright (C) 2026 Tuxbox-Project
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

#include <algorithm>

#include "cc_picture_size.h"

void ccPictureSize(int dx_orig, int dy_orig, int w, int h, int *dx, int *dy)
{
	float dx_ratio = static_cast<float>(dx_orig) / static_cast<float>(std::max(1, w));
	float dy_ratio = static_cast<float>(dy_orig) / static_cast<float>(std::max(1, h));

	*dx = w;
	*dy = h;

	/* a picture with a side of 0 or less, as one whose size cannot be read,
	   has no aspect ratio: a side asked as 0 is derived only where both
	   sides of the picture are above 0, and stays 0 otherwise */
	if (w == 0 && h == 0)
	{
		*dx = dx_orig;
		*dy = dy_orig;
	}
	else if (dx_orig > 0 && dy_orig > 0)
	{
		if (w == 0)
			*dx = static_cast<int>(static_cast<float>(dx_orig) / dy_ratio);
		if (h == 0)
			*dy = static_cast<int>(static_cast<float>(dy_orig) / dx_ratio);
	}
}
