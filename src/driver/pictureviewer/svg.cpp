/*
	Copyright (C) 2021 TangoCash

	License: GPLv2

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation;

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.

	Included Headers:

	Copyright (c) 2013-14 Mikko Mononen memon@inside.org

	This software is provided 'as-is', without any express or implied
	warranty.  In no event will the authors be held liable for any damages
	arising from the use of this software.

	Permission is granted to anyone to use this software for any purpose,
	including commercial applications, and to alter it and redistribute it
	freely, subject to the following restrictions:

	1. The origin of this software must not be misrepresented; you must not
	claim that you wrote the original software. If you use this software
	in a product, an acknowledgment in the product documentation would be
	appreciated but is not required.
	2. Altered source versions must be plainly marked as such, and must not be
	misrepresented as being the original software.
	3. This notice may not be removed or altered from any source distribution.

*/

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <float.h>
#define NANOSVG_ALL_COLOR_KEYWORDS	// Include full list of color keywords.
#define NANOSVG_IMPLEMENTATION		// Expands implementation
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"

#include <config.h>
#include "pv_config.h"
#include "pictureviewer.h"
#include "picsize.h"

int fh_svg_id(const char *name)
{
	std::string fn = name;
	if(fn.substr(fn.find_last_of(".") + 1) == "svg")
		return(1);
	else
		return(0);
}

/* The drawing in the file and its size in pixels. NULL without one, or for a
   size that is not decoded: the file can name any number, also one an int does
   not hold. The pixels it is drawn to take that many bytes. The drawing gets half
   of the memory left beside them, as the rest is needed to draw it and by the
   programs that go on meanwhile. */
static NSVGimage *svg_open(const char *name, int *w, int *h, size_t pixels)
{
	const size_t left = picFreeMemory();
	//printf("[SVG] parsing %s\n", name);
	NSVGimage *image = left > pixels ? nsvgParseFromFile(name, "px", 96.0f, (left - pixels) / 2) : NULL;
	if (image == NULL)
	{
		printf("[SVG] Could not open SVG image, or it takes too much time or memory.\n");
		return NULL;
	}
	*w = (image->width >= 1 && image->width <= picMaxSide) ? (int)image->width : 0;
	*h = (image->height >= 1 && image->height <= picMaxSide) ? (int)image->height : 0;
	if (!picSizeOk(*w, *h))
	{
		printf("[SVG] No size to draw: %g x %g\n", image->width, image->height);
		nsvgDelete(image);
		return NULL;
	}
	return image;
}

/* draws w x h pixels of RGBA */
static int svg_draw(NSVGimage *image, float scale_w, float scale_h, unsigned char *buffer, int w, int h)
{
	NSVGrasterizer *rast = nsvgCreateRasterizer();
	if (rast == NULL)
	{
		printf("[SVG] Could not init rasterizer.\n");
		return FH_ERROR_MALLOC;
	}
	//printf("[SVG] rasterizing image %d x %d\n", w, h);
	nsvgRasterizeFull(rast, image, 0, 0, scale_w, scale_h, buffer, w, h, w*4);
	const bool drawn = rast->steps > 0;
	nsvgDeleteRasterizer(rast);
	if (!drawn)
	{
		printf("[SVG] Gave up a drawing of %d x %d: it takes too much time or memory.\n", w, h);
		return FH_ERROR_MALLOC;
	}
	return FH_ERROR_OK;
}

int svg_load_ext(const char *name, unsigned char **buffer, int* xp, int* yp, int* bpp);

/* RGBA, for getImage and getIcon, which blend it. Drawn in the size the buffer
   was made for, whatever the size the file names. */
int svg_load_ext(const char *name, unsigned char **buffer, int* xp, int* yp, int* bpp)
{
	int w, h;
	NSVGimage *image = svg_open(name, &w, &h, (size_t) *xp * *yp * 4);
	if (image == NULL)
		return FH_ERROR_FORMAT;
	const int ret = svg_draw(image, (float)*xp/(float)w, (float)*yp/(float)h, *buffer, *xp, *yp);
	nsvgDelete(image);
	*bpp = 4;
	return ret;
}

int fh_svg_load(const char *name, unsigned char **buffer, int* xp, int* yp);

/* RGB on black, for the viewer */
int fh_svg_load(const char *name, unsigned char **buffer, int* xp, int* yp)
{
	int bpp;
	unsigned char *rgba = NULL;
	if (!picNewBuffer(&rgba, *xp, *yp, 4))
	{
		printf("[SVG] Could not alloc image buffer.\n");
		return FH_ERROR_MALLOC;
	}
	int ret = svg_load_ext(name, &rgba, xp, yp, &bpp);
	if (ret == FH_ERROR_OK)
	{
		const unsigned char *in = rgba;
		unsigned char *out = *buffer;
		for (int i = *xp * *yp; i > 0; i--, in += 4, out += 3)
		{
			out[0] = in[0] * in[3] / 255;
			out[1] = in[1] * in[3] / 255;
			out[2] = in[2] * in[3] / 255;
		}
	}
	free(rgba);
	return ret;
}

int fh_svg_getsize(const char *name,int *x,int *y, int /*wanted_width*/, int /*wanted_height*/)
{
	NSVGimage *image = svg_open(name, x, y, 0);
	if (image == NULL)
		return FH_ERROR_FORMAT;
	nsvgDelete(image);
	return FH_ERROR_OK;
}
