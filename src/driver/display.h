/* helper for different display CVFD implementations */
#if HAVE_CST_HARDWARE
#include <driver/display/vfd.h>
#elif defined(ENABLE_LCD)
#include <driver/display/lcdd.h>
#define CVFD CLCD
#else
#include <driver/display/simple_display.h>
#endif
#ifdef ENABLE_GRAPHLCD
#include <driver/glcd/glcd.h>
#endif


#ifndef __DISPLAY_H__
#define __DISPLAY_H__

#include <string>

class CDisplay
{
	public:
		CDisplay(){};
		virtual ~CDisplay(){};
};

#endif
