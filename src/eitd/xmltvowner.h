/*
 * xmltvowner.h - channels that share the events of an XMLTV ID
 *
 * Copyright (C) 2027 Tuxbox-Project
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#ifndef __eitd_xmltvowner_h__
#define __eitd_xmltvowner_h__

#include <set>

#include <zapit/channel.h>

/* Points a channel that carries an XMLTV ID to the owner of the ID, the
   channel its events are kept under. carriers are the channels with the ID,
   and like the owner without the satellite position, as the events are kept.
   A channel that was mapped to another one (epgid=, epgmap.xml) keeps that. A
   mapping to one of the carriers leads to the same guide, so it goes to the
   owner as well: there are no events under any other of them. */
static inline void linkToXMLTVOwner(CZapitChannel *channel, t_channel_id owner, const std::set<t_channel_id> &carriers)
{
	const t_channel_id own = channel->getUnsharedEpgID() & 0xFFFFFFFFFFFFULL;
	if (own != owner && carriers.find(own) != carriers.end())
		channel->shareEPG(owner);
	else
		channel->unshareEPG();
}

#endif /* __eitd_xmltvowner_h__ */
