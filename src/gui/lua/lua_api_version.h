/*
 * this is only used in two code files, so put it into its own
 * header to reduce complete neutrino rebuilding all the time due
 * to luainstance.h changes
 */
#define LUA_API_VERSION_MAJOR 1
#define LUA_API_VERSION_MINOR 127

#include <string>

/* The Lua that neutrino runs its scripts with, as it calls itself:
 * "Lua 5.5.1", or the version of LuaJIT. */
std::string LuaInterpreterVersion(void);
