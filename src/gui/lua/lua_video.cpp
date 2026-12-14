/*
 * lua video functions
 *
 * (C) 2014 [CST ]Focus
 * (C) 2014-2015 M. Liebmann (micha-bbg)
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

#include <config.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include <global.h>
#include <system/debug.h>
#include <gui/movieplayer.h>
#include <gui/widget/msgbox.h>
#include <video_hal.h>
#include <neutrino.h>

#include <scriptapi/script_video.h>

#include "luainstance.h"
#include "lua_video.h"

extern cVideo * videoDecoder;

CLuaInstVideo* CLuaInstVideo::getInstance()
{
	static CLuaInstVideo* LuaInstVideo = NULL;

	if(!LuaInstVideo)
		LuaInstVideo = new CLuaInstVideo();
	return LuaInstVideo;
}

CLuaVideo *CLuaInstVideo::VideoCheckData(lua_State *L, int n)
{
	void* ret = luaL_testudata(L, n, LUA_VIDEO_CLASSNAME);
	if (ret == NULL)
		return NULL;
	else
		return *(CLuaVideo **) ret;
}

void CLuaInstVideo::LuaVideoRegister(lua_State *L)
{
	luaL_Reg meth[] = {
		{ "new",                    CLuaInstVideo::VideoNew },
		{ "setBlank",               CLuaInstVideo::setBlank },
		{ "ShowPicture",            CLuaInstVideo::ShowPicture },
		{ "StopPicture",            CLuaInstVideo::StopPicture },
		{ "PlayFile",               CLuaInstVideo::PlayFile },
		{ "setInfoFunc",            CLuaInstVideo::setInfoFunc },
		{ "zapitStopPlayBack",      CLuaInstVideo::zapitStopPlayBack },
		{ "channelRezap",           CLuaInstVideo::channelRezap },
		{ "createChannelIDfromUrl", CLuaInstVideo::createChannelIDfromUrl },
		{ "getNeutrinoMode",        CLuaInstVideo::getNeutrinoMode },
		{ "setSinglePlay",          CLuaInstVideo::setSinglePlay },
		{ "setLive",                CLuaInstVideo::setLive },
		{ "__gc",                   CLuaInstVideo::VideoDelete },
#ifdef SCREENSHOT
		{ "Screenshot",				CLuaInstVideo::Screenshot },
#endif
		{ NULL, NULL }
	};

	luaL_newmetatable(L, LUA_VIDEO_CLASSNAME);
	luaL_setfuncs(L, meth, 0);
	lua_pushvalue(L, -1);
	lua_setfield(L, -1, "__index");
	lua_setglobal(L, LUA_VIDEO_CLASSNAME);
}

int CLuaInstVideo::VideoNew(lua_State *L)
{
	CLuaVideo **udata = (CLuaVideo **) lua_newuserdata(L, sizeof(CLuaVideo *));
	*udata = new CLuaVideo();
	luaL_getmetatable(L, LUA_VIDEO_CLASSNAME);
	lua_setmetatable(L, -2);
	return 1;
}

int CLuaInstVideo::setBlank(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	bool enable = true;
	int numargs = lua_gettop(L);
	if (numargs > 1)
		enable = _luaL_checkbool(L, 2);
	videoDecoder->setBlank(enable);
	return 0;
}

int CLuaInstVideo::ShowPicture(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	const char *fname = luaL_checkstring(L, 2);
	CFrameBuffer::getInstance()->showFrame(fname);
	return 0;
}

int CLuaInstVideo::StopPicture(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	CFrameBuffer::getInstance()->stopFrame();
	return 0;
}

/* The info function of a script is a name in its lua_State, so the player is
 * told here; the play itself stands in the script API. */
class CLuaPlayHook : public ScriptVideo::PlayHook
{
	public:
		lua_State *L;
		bool haveFunc;
		CLuaPlayHook(lua_State *_L, bool _haveFunc) : L(_L), haveFunc(_haveFunc) {}
		void infoFunc(bool on)
		{
			if (on) {
				if (haveFunc)
					CMoviePlayerGui::getInstance().setLuaInfoFunc(L, true);
			} else
				CMoviePlayerGui::getInstance().setLuaInfoFunc(L, false);
		}
};

int CLuaInstVideo::PlayFile(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D = NULL;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	LUA_DEBUG("CLuaInstVideo::%s %d\n", __func__, lua_gettop(L));
	int numargs = lua_gettop(L);

	if (numargs < 3) {
		printf("CLuaInstVideo::%s: not enough arguments (%d, expected 3)\n", __func__, numargs);
		return 0;
	}
	const char *errmsg = "is not a string.";
	if(!lua_isstring(L,2)){
		printf("CLuaInstVideo::%s: argument 1 %s\n", __func__, errmsg);
			return 0;
	}
	if(!lua_isstring(L,3)){
		printf("CLuaInstVideo::%s: argument 2 %s\n", __func__, errmsg);
			return 0;
	}
	if(numargs > 3 && !lua_isstring(L,4)){
		printf("CLuaInstVideo::%s: argument 3 %s\n", __func__, errmsg);
			return 0;
	}
	if(numargs > 4 && !lua_isstring(L,5)){
		printf("CLuaInstVideo::%s: argument 4 %s\n", __func__, errmsg);
			return 0;
	}

	bool sp = false;
	bool live = false;
	std::vector<ScriptVideo::Programme> programmes;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL)
		if (D) {
			sp = D->singlePlay;
			live = D->live;
			programmes = D->programmes;
		}
	const char *title;
	const char *info1 = "";
	const char *info2 = "";
	const char *fname;
	const char *fname2 = "";

	title = luaL_checkstring(L, 2);
	fname = luaL_checkstring(L, 3);
	if (numargs > 3)
		info1 = luaL_checkstring(L, 4);
	if (numargs > 4)
		info2 = luaL_checkstring(L, 5);
	if (numargs > 5)
		fname2 = luaL_checkstring(L, 6);
	printf("CLuaInstVideo::%s: title %s file %s\n", __func__, title, fname);
	CLuaPlayHook hook(L, D != NULL && !D->infoFunc.empty());
	int ret = ScriptVideo::playFile(sp, title, fname, info1, info2, fname2, &hook, live, programmes);
	if (D != NULL && !D->infoFunc.empty())
		D->infoFunc = "";
	lua_pushinteger(L, ret);
	return 1;
}

int CLuaInstVideo::setInfoFunc(lua_State *L)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0;

	int numargs = lua_gettop(L);
	if (numargs < 2) {
		printf("CLuaInstVideo::%s: not enough arguments (%d, expected 1)\n", __func__, numargs-1);
		return 0;
	}

	D->infoFunc = luaL_checkstring(L, 2);
	return 0;
}

bool CLuaInstVideo::execLuaInfoFunc(lua_State *L, int xres, int yres, int aspectRatio, int framerate)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return false;

	lua_getglobal(L, D->infoFunc.c_str());
	lua_pushinteger(L, (lua_Integer)xres);
	lua_pushinteger(L, (lua_Integer)yres);
	lua_pushinteger(L, (lua_Integer)aspectRatio);
	lua_pushinteger(L, (lua_Integer)framerate);
	int status = lua_pcall(L, 4, 0, 0);
	if (status) {
		char msg[1024];
		lua_Debug ar;
		lua_getstack(L, 1, &ar);
		lua_getinfo(L, "Sl", &ar);
		memset(msg, '\0', sizeof(msg));
		bool isString = lua_isstring(L,-1);
		const char *null = "NULL";
		snprintf(msg, sizeof(msg)-1, "[%s:%d] error running function '%s': %s", ar.short_src, ar.currentline, D->infoFunc.c_str(), isString ? lua_tostring(L, -1):null);
		fprintf(stderr, "[CLuaInstVideo::%s:%d] %s\n", __func__, __LINE__, msg);
		DisplayErrorMessage(msg);
		return false;
	}
	return true;
}

int CLuaInstVideo::zapitStopPlayBack(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	bool stop = true;
	int numargs = lua_gettop(L);
	if (numargs > 1)
		stop = _luaL_checkbool(L, 2);
	ScriptVideo::stopPlayBack(stop);
	return 0;
}

int CLuaInstVideo::channelRezap(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	ScriptVideo::channelRezap();
	return 0;
}

int CLuaInstVideo::createChannelIDfromUrl(lua_State *L)
{
	/* workaround for deprecated functions */
	CLuaVideo *D;
	if (luaL_testudata(L, 1, LUA_CLASSNAME) == NULL) {
		D = VideoCheckData(L, 1);
		if (!D) return 0;
	}
	/* CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0; */
	int numargs = lua_gettop(L);
	if (numargs < 2) {
		printf("CLuaInstVideo::%s: no arguments\n", __func__);
		lua_pushnil(L);
		return 1;
	}

	const char *url = luaL_checkstring(L, 2);
	if (strlen(url) < 1 ) {
		lua_pushnil(L);
		return 1;
	}

	lua_pushstring(L, ScriptVideo::channelIdOfUrl(url).c_str());
	return 1;
}

int CLuaInstVideo::getNeutrinoMode(lua_State *L)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0;
	lua_pushinteger(L, (lua_Integer)CNeutrinoApp::getInstance()->getMode());
	return 1;
}

int CLuaInstVideo::setSinglePlay(lua_State *L)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0;
	bool mode = true;
	int numargs = lua_gettop(L);
	if (numargs > 1)
		mode = _luaL_checkbool(L, 2);

	D->singlePlay = mode;
	return 0;
}

/* v:setLive(mode=true), v:setLive(true, start, end), v:setLive(true,
   schedule): the plays that follow are of a live stream, with the times
   of its programme or a schedule { {start, end, title}, ... }; see
   ScriptVideo in scriptapi/script_video.h for all of it */
int CLuaInstVideo::setLive(lua_State *L)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0;
	bool mode = true;
	int numargs = lua_gettop(L);
	if (numargs > 1)
		mode = _luaL_checkbool(L, 2);

	D->live = mode;
	D->programmes.clear();
	if (!mode)
		return 0;

	if (numargs > 2 && lua_istable(L, 3))
	{
		int n = (int)lua_rawlen(L, 3);
		for (int i = 1; i <= n; i++)
		{
			lua_rawgeti(L, 3, i);
			if (lua_istable(L, -1))
			{
				ScriptVideo::Programme p;
				lua_rawgeti(L, -1, 1);
				p.start = (time_t)lua_tointeger(L, -1);
				lua_rawgeti(L, -2, 2);
				p.end = (time_t)lua_tointeger(L, -1);
				lua_rawgeti(L, -3, 3);
				if (lua_isstring(L, -1))
					p.title = lua_tostring(L, -1);
				lua_pop(L, 3);
				D->programmes.push_back(p);
			}
			lua_pop(L, 1);
		}
	}
	else
	{
		ScriptVideo::Programme p;
		p.start = (numargs > 2 && !lua_isnil(L, 3)) ? (time_t)luaL_checkinteger(L, 3) : 0;
		p.end = (numargs > 3 && !lua_isnil(L, 4)) ? (time_t)luaL_checkinteger(L, 4) : 0;
		if (p.start > 0 && p.end > p.start)
			D->programmes.push_back(p);
	}
	return 0;
}

int CLuaInstVideo::VideoDelete(lua_State *L)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0;
	delete D;
	return 0;
}

#ifdef SCREENSHOT
int CLuaInstVideo::Screenshot(lua_State *L)
{
	CLuaVideo *D = VideoCheckData(L, 1);
	if (!D) return 0;

	int numargs = lua_gettop(L);
	if (numargs < 2) {
		printf("CLuaInstVideo::%s: not enough arguments (%d, expected 1)\n", __func__, numargs-1);
		return 0;
	}

	bool enableOSD = true;
	bool enableVideo = true;
	std::string filename = "screenshot";
	tableLookup(L, "name", filename);
	tableLookup(L, "osd", enableOSD);
	tableLookup(L, "video", enableVideo);
	if (!ScriptVideo::screenshot(filename, enableOSD, enableVideo))
		printf("CLuaInstVideo::%s: Error\n", __func__);
	return 0;
}
#endif

/* --------------------------------------------------------------
  deprecated functions
  --------------------------------------------------------------- */

#define VIDEO_FUNC_DEPRECATED videoFunctionDeprecated

void CLuaInstVideo::videoFunctionDeprecated(lua_State *L, std::string oldFunc)
{
	std::string of = std::string("n:") + oldFunc + "()";
	std::string nf = std::string("video = video.new(); video:") + oldFunc + "()";
	functionDeprecated(L, of.c_str(), nf.c_str());
	printf("  [see also] \33[33m%s\33[0m\n", LUA_WIKI "/Kategorie:Lua:Neutrino-API:Videofunktionen:de");
}

int CLuaInstVideo::setBlank_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "setBlank");
	return setBlank(L);
}

int CLuaInstVideo::ShowPicture_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "ShowPicture");
	return ShowPicture(L);
}

int CLuaInstVideo::StopPicture_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "StopPicture");
	return StopPicture(L);
}

int CLuaInstVideo::PlayFile_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "PlayFile");
	return PlayFile(L);
}

int CLuaInstVideo::zapitStopPlayBack_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "zapitStopPlayBack");
	return zapitStopPlayBack(L);
}

int CLuaInstVideo::channelRezap_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "channelRezap");
	return channelRezap(L);
}

int CLuaInstVideo::createChannelIDfromUrl_old(lua_State *L)
{
	VIDEO_FUNC_DEPRECATED(L, "createChannelIDfromUrl");
	return createChannelIDfromUrl(L);
}

/* --------------------------------------------------------------- */
