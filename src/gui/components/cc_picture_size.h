/*
 * cc_picture_size.h - the size a picture is drawn at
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

#ifndef __cc_picture_size_h__
#define __cc_picture_size_h__

/* The size a picture of dx_orig x dy_orig pixels takes when it is asked for
   at w x h: with both asked as 0 the picture keeps its own size; where both
   of its sides are above 0, a side asked as 0 follows its aspect ratio from
   the other side, and otherwise stays 0. */
void ccPictureSize(int dx_orig, int dy_orig, int w, int h, int *dx, int *dy);

#endif
