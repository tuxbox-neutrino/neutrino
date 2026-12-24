const CMenuOptionChooser::keyval OPTIONS_OFF0_ON1_OPTIONS[] =
{
	{ 0, LOCALE_OPTIONS_OFF },
	{ 1, LOCALE_OPTIONS_ON }
};
#define OPTIONS_OFF0_ON1_OPTION_COUNT (sizeof(OPTIONS_OFF0_ON1_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

const CMenuOptionChooser::keyval OPTIONS_OFF1_ON0_OPTIONS[] =
{
	{ 1, LOCALE_OPTIONS_OFF },
	{ 0, LOCALE_OPTIONS_ON }
};
#define OPTIONS_OFF1_ON0_OPTION_COUNT (sizeof(OPTIONS_OFF1_ON0_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

const CMenuOptionChooser::keyval MESSAGEBOX_NO_YES_OPTIONS[] =
{
	{ 0, LOCALE_MESSAGEBOX_NO },
	{ 1, LOCALE_MESSAGEBOX_YES }
};
#define MESSAGEBOX_NO_YES_OPTION_COUNT (sizeof(MESSAGEBOX_NO_YES_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

// streaming_tv_priority: which streams give way to the picture (src/zapit/picturetuner.h)
const CMenuOptionChooser::keyval STREAMING_TV_PRIORITY_OPTIONS[] =
{
	{ 0, LOCALE_OPTIONS_OFF },
	{ 1, LOCALE_STREAMING_TV_PRIORITY_LENDS },
	{ 2, LOCALE_STREAMING_TV_PRIORITY_STREAMS }
};
#define STREAMING_TV_PRIORITY_OPTION_COUNT (sizeof(STREAMING_TV_PRIORITY_OPTIONS)/sizeof(CMenuOptionChooser::keyval))

const CMenuOptionChooser::keyval OPTIONS_START0_STOP1_OPTIONS[] =
{
	{ 0, LOCALE_OPTIONS_START },
	{ 1, LOCALE_OPTIONS_STOP }
};
#define OPTIONS_START0_STOP1_OPTION_COUNT (sizeof(OPTIONS_START0_STOP1_OPTIONS)/sizeof(CMenuOptionChooser::keyval))
