
#ifndef __plugin_h__
#define __plugin_h__

// plugin type as defined in plugin's cfg
enum
{
	PLUGIN_TYPE_DISABLED	= 0,
	PLUGIN_TYPE_GAME	= 1,
	PLUGIN_TYPE_TOOL	= 2,
	PLUGIN_TYPE_SCRIPT	= 3,
	PLUGIN_TYPE_LUA		= 4,
	PLUGIN_TYPE_PYTHON	= 5
};

// plugin integration as defined in plugin's cfg: the menus a plugin stands
// in, one number or several with a comma between two of them
enum
{
	PLUGIN_INTEGRATION_DISABLED		= 0,
	PLUGIN_INTEGRATION_MAIN			= 1,
	PLUGIN_INTEGRATION_MULTIMEDIA		= 2,
	PLUGIN_INTEGRATION_SETTING		= 3,
	PLUGIN_INTEGRATION_SERVICE		= 4,
	PLUGIN_INTEGRATION_INFORMATION		= 5,
	PLUGIN_INTEGRATION_SOFTWARE_MANAGE	= 6,
	PLUGIN_INTEGRATION_POWER		= 7,
	PLUGIN_INTEGRATION_NETWORK		= 8,
	// 9 is left out: .cfg files have it for plugins that belong in no menu
	PLUGIN_INTEGRATION_SCAN			= 10,
	PLUGIN_INTEGRATION_DRIVES		= 11,
	PLUGIN_INTEGRATION_OSD			= 12,
	PLUGIN_INTEGRATION_DISPLAY		= 13
};

#endif // __plugin_h__
