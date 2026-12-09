/*
 * picturepolicy.h - what a browser may do with a channel's picture
 *
 * Copyright (C) 2026 Thilo Graf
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
 * A channel's logo can be a drawing, and a browser that opens a drawing as
 * a page of its own takes it for a document of the server it came from: a
 * script in it runs with the session of whoever opened it. Every answer
 * that carries a logo file therefore states the policy below, whatever
 * kind of picture the file is. Text only, so that code built with and
 * without exceptions can state the same words.
 */

#ifndef __coreapi_picturepolicy_h__
#define __coreapi_picturepolicy_h__

namespace coreapi
{
namespace picturepolicy
{

/* The value of the Content-Security-Policy line. sandbox gives the document
   an origin of its own, which holds no session of this server, and runs no
   script in it. default-src 'none' loads nothing for it from anywhere.
   style-src 'unsafe-inline' leaves a drawing the styles written in it, which
   are part of how it looks. A picture shown through an img element is drawn
   as before: no document is made of it there. */
const char kPolicy[] = "sandbox; default-src 'none'; style-src 'unsafe-inline'";

} // namespace picturepolicy
} // namespace coreapi

#endif
