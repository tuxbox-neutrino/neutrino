/*
 * script video
 *
 * What a script does with the player and the live picture, written here for
 * both bindings. A binding reads its arguments, calls this, and answers in
 * its own language. The calls that are one call into the box - setBlank,
 * ShowPicture, StopPicture, getNeutrinoMode - stay in the bindings: a
 * function here would only forward them.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef _SCRIPTVIDEO_H
#define _SCRIPTVIDEO_H

#include <ctime>
#include <string>
#include <vector>

class ScriptVideo
{
	public:
		/* The way back into a binding while a play runs: the info function
		 * of a script is a thing of its language, so the binding switches
		 * it on before the play and off after it. */
		class PlayHook
		{
			public:
				virtual ~PlayHook() {}
				virtual void infoFunc(bool on) = 0;
		};

		/* v.setLive(): the plays that follow are of a live stream.
		 *
		 * A live stream has no length of its own: what the player reports
		 * as its duration is only what it has buffered so far, and its
		 * position is that in the stream, so a position, a rest and a
		 * progress made of them are nonsense ("97 / -95 min", a full bar).
		 * For a live stream the infobar, lcd4l and the front display leave
		 * them out, and show those of the programme on air instead, where
		 * the script gave its times. It stays a property of the video
		 * object, as setSinglePlay() does, until it is set again.
		 *
		 *   Lua                                  Python
		 *   v:setLive()                          v.setLive()
		 *   v:setLive(true)                      v.setLive(True)
		 *   v:setLive(true, start, end)          v.setLive(True, start=s, end=e)
		 *   v:setLive(true, schedule)            v.setLive(True, programmes=schedule)
		 *   v:setLive(false)                     v.setLive(False)
		 *
		 * Without more, the stream has no programme: no progress, no times.
		 * start and end are the times of the one programme the stream plays.
		 * A schedule is a list of programmes, each a list of three, by
		 * position, not by name:
		 *
		 *   [1] start: seconds since the epoch (UTC), a whole number, as
		 *       os.time() gives it (in Python int(time.time()))
		 *   [2] end:   the same, the start of the next programme as a rule
		 *   [3] title: a string, optional
		 *
		 *   Lua:    v:setLive(true, {
		 *               { 1797267760, 1797269015, "Guillemots" },
		 *               { 1797269015, 1797273046, "Pater Charlie" },
		 *               { 1797273046, 1797273223 },  -- without a title
		 *           })
		 *   Python: v.setLive(True, programmes=[
		 *               (1797267760, 1797269015, "Guillemots"),
		 *               (1797269015, 1797273046, "Pater Charlie"),
		 *               (1797273046, 1797273223, None),
		 *           ])
		 *
		 * While the stream plays, the programme on air is the one of the
		 * schedule whose start is now or before and whose end is after now;
		 * one whose start is not above 0, or whose end is not after its
		 * start, is never on air. Its progress, its minutes since the start
		 * and to the end, its start and its end are shown; when the next
		 * one begins, it takes over. In the infobar, the programme on air
		 * and the one after it in the schedule replace info1 and info2 of
		 * PlayFile(), as "HH:MM title" in local time, where the programme
		 * on air has a title; so the schedule goes in the order of time.
		 * Where nothing is on air - a gap, or the end of the schedule -
		 * there is no progress and there are no times: lcd4l and the front
		 * display show none at once, the infobar from the next time it
		 * opens; it keeps the titles it showed.
		 *
		 * Lua skips an entry that is not a table; Python raises an error
		 * for an entry that is not a sequence of two or three, the title a
		 * str or None. A schedule, start and end are dropped with
		 * setLive(false).
		 *
		 * Lua API 1.118 (start and end), 1.119 (a schedule); Python API
		 * 1.10, 1.11. A script that runs on older ones too asks first:
		 *
		 *   if v.setLive then  -- 1.118 and later
		 *       if APIVERSION.MAJOR > 1 or APIVERSION.MINOR >= 119 then
		 *           v:setLive(true, schedule)
		 *       else
		 *           v:setLive(true, start, stop)
		 *       end
		 *   end
		 *
		 * 1.118 takes a number where 1.119 takes a schedule, and stops the
		 * script with an error for a table there. In Python the version is
		 * in APIVERSION['MAJOR'] and APIVERSION['MINOR'] likewise; 1.10
		 * raises a TypeError for the keyword programmes. A script that
		 * needs a schedule may demand the version instead, with
		 * misc:checkVersion(1, 119) in Lua, misc.checkVersion(1, 11) in Python. */
		struct Programme
		{
			time_t start;	/* seconds since the epoch */
			time_t end;
			std::string title;	/* may be empty */
		};

		/* v.PlayFile(): plays the file and answers the key the play ended
		 * on. Unless the script asked for a single play, the player is
		 * marked as blocked from a plugin first, so that the box is not
		 * restored between two plays; restoreAfterScript() takes that back.
		 * The hook may be NULL. live and programmes are what v.setLive()
		 * set, see there. */
		static int playFile(bool singlePlay, const std::string &title, const std::string &file,
				    const std::string &info1, const std::string &info2,
				    const std::string &file2, PlayHook *hook,
				    bool live = false,
				    const std::vector<Programme> &programmes = std::vector<Programme>());

		/* What both bindings do when a script ends: where a play of it left
		 * the player blocked, the block is taken off and the box restored.
		 * Answers whether that was so. */
		static bool restoreAfterScript();

		/* v.zapitStopPlayBack(stop): stops the player and the live picture,
		 * or starts the live picture again. */
		static void stopPlayBack(bool stop);

		/* v.channelRezap(): back onto the channel, with the radio picture
		 * where the box is in radio mode. */
		static void channelRezap();

		/* v.createChannelIDfromUrl(url): the channel id of a url, as the
		 * hex digits a script gets. */
		static std::string channelIdOfUrl(const char *url);

		/* v.Screenshot(): writes /tmp/<name>.png. Answers false where it
		 * failed, where the box cannot take one at all, and for a name
		 * screenshotNameOk refuses, which takes no picture. */
		static bool screenshot(const std::string &name, bool osd, bool video);
};

#endif /* _SCRIPTVIDEO_H */
