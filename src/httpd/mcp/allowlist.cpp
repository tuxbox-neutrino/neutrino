/*
 * allowlist.cpp - the plugins and settings sections the owner opens to AI clients
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * The table below is where a row of the settings becomes writable for an AI client.
 * A row is writable only where it changes nothing but what the screen and the panels
 * of the box show, or how its menus and players behave for the person in front of
 * them: no signal leaves the box differently, nothing is recorded, deleted, fetched or
 * started, no key of the remote control changes, and nothing the box needs to be
 * reached or used can be put out of reach. Every other row is denied with its reason,
 * and so is a row the table does not name. Whatever the table says, a row that is a
 * credential, a path, a key code, free text or a name chosen out of a list the box
 * reads is denied.
 */

#include "httpd/mcp/allowlist.h"

#include "httpd/credentials.h"
#include "httpd/webconfig.h"

#include "coreapi/base/errors.h"
#include "coreapi/base/settingswrites.h"
#include "coreapi/settings/settings.h"

#include <OpenThreads/Mutex>
#include <OpenThreads/ScopedLock>

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <time.h>
#include <unistd.h>

namespace httpd
{
namespace mcp
{

namespace
{

typedef std::vector<std::string> Names;

/* Why a row is denied, each worded to follow its key and "which". */
const char kPath[] = "names a folder or a file on the box";
const char kFromList[] = "chooses a file, a driver or a program out of a list the box reads";
const char kFreeText[] = "takes free text, which no rule holds to anything the box can check";
const char kTemplate[] = "names the files of recordings, and no rule holds what it may say";
const char kCredential[] = "is a credential";
const char kHostName[] = "names a host the box reaches over the network";
const char kKeyBinding[] = "binds a key of the remote control, and a change can take a function away from it";
const char kKeyUse[] = "changes what a key of the remote control does";
const char kRemoteInput[] = "changes how the box reads the remote control, and a wrong value can leave it without one";
const char kRecording[] = "decides whether, what, how long or where the box records, or what becomes of a recording";
const char kRecordingSign[] = "shows that a recording runs or has trouble, and turned off nothing at the box would say so";
const char kWakeSign[] = "carries the blink that shows in deep standby that a timer will wake the box, and turned off "
                         "nothing at the box would say so";
const char kTrackVolume[] = "can silence one kind of audio track while the volume shown stays as it is";
const char kLevelVolume[] = "sets the level the sound is held to, and a low one leaves it all but silent while the "
                            "volume shown stays as it is";
const char kCiModule[] = "changes how the CI module is reset or bound to a tuner, which can stop the decryption of a "
                         "channel or a recording";
const char kDisks[] = "changes how the box formats, spins down or quietens its disks";
const char kDiskWake[] = "decides when the box asks its disks for free space, which can wake a sleeping disk";
const char kVideoSignal[] = "changes the video signal the box sends, which a television may then not show";
const char kAudioSignal[] = "changes what the audio outputs carry, which a television or an amplifier may then leave "
                            "silent";
const char kDecoder[] = "changes how the decoder keeps sound and picture in step or reads an audio track";
const char kCec[] = "controls other devices over HDMI, such as switching the television or the amplifier on and off";
const char kCecWake[] = "lets the television wake the box over HDMI when it switches to the box's input or comes on";
const char kCecSleep[] = "lets the television put the box into standby over HDMI when it switches away or goes off";
const char kScreenEdges[] = "places the edges of the picture the menus are drawn in, and a wrong value can move them out "
                            "of sight";
const char kTextScale[] = "scales every text of the menus, and a wrong value can make them unreadable";
const char kStartsProgram[] = "starts or stops a program or a driver of the box";
const char kDriver[] = "chooses the driver or the kind of display the box writes to";
const char kCopiesScreen[] = "copies what the television shows to somewhere else";
const char kScreenshot[] = "decides what a screenshot captures and what it writes";
const char kNetwork[] = "decides what the box fetches over the network or asks a server for";
const char kOnStart[] = "decides what the box tunes to or plays on its own when it starts";
const char kBoxKeeps[] = "holds what the box writes itself as it is used, not a choice a person makes";
const char kPriority[] = "runs the audio player ahead of the rest of the box";
const char kMenuLanguage[] = "chooses the language of every menu, and one the person cannot read leaves them "
                             "without the menus";
const char kTimeZone[] = "sets the time zone the clock of the box runs in, by which timers and recordings start";
const char kFetchesLogo[] = "can make the box fetch a channel logo from an address a channel list names";
const char kEventLogo[] = "decides whether a logo the box has for an event ends the search for one before a logo is "
                          "fetched from an address a channel list names";
const char kPictureShape[] = "changes how the decoder shapes the picture for the television, which can cut off or "
                             "squeeze what is shown";
const char kPictureLevel[] = "sets a level the decoder gives the picture, and a wrong one can leave it dark, flat or "
                             "without colour";
const char kDecoderWork[] = "changes what the decoder makes of the picture or the sound";
const char kStartVolume[] = "sets the volume the box starts at, from silent to full";
const char kExplains[] = "tells the person why the remote control, the picture or the sound seems not to work, and "
                         "turned off nothing would say so";
const char kPipPlace[] = "places the small picture one edge or size at a time, which can put it where the setup of "
                         "the box would not, off the screen or too small to see";
const char kNotClassified[] = "is not among the rows judged harmless for AI clients";
const char kClosedSection[] = "belongs to a section that is never open to AI clients";

/* Every row of the sections that can be opened, in the order of the declaration, also
   those only some boxes and builds declare. NULL is writable. */
const RowRule kRules[] =
{
	// general, and one row of recording declared beside it
	{ "language", kMenuLanguage },
	{ "timezone", kTimeZone },
	{ "auto_lang", NULL },
	{ "auto_subs", NULL },
	{ "recording_audio_pids_default", kRecording },

	// audio
	{ "audio_AnalogMode", kAudioSignal },
	{ "ac3_pass", kAudioSignal }, // ARM and MIPS boxes only
	{ "dts_pass", kAudioSignal }, // ARM and MIPS boxes only
	{ "hdmi_dd", kAudioSignal }, // all but ARM and MIPS boxes
	{ "spdif_dd", kAudioSignal }, // all but ARM and MIPS boxes
	{ "audio_DolbyDigital", kAudioSignal },
	{ "avsync", kDecoder },
	{ "current_volume_step", kKeyUse },
	{ "start_volume", kStartVolume },
	{ "srs_enable", kDecoderWork },
	{ "srs_algo", kDecoderWork },
	{ "srs_nmgr_enable", kDecoderWork },
	{ "srs_ref_volume", kLevelVolume },
	{ "audio_volume_percent_ac3", kTrackVolume },
	{ "audio_volume_percent_pcm", kTrackVolume },
	{ "current_volume", kBoxKeeps },
	{ "analog_out", kAudioSignal },

	// cam
	{ "ci_standby_reset", kCiModule },
	{ "ci_check_live", kCiModule },
	{ "ci_rec_zapto", kCiModule },
	{ "ci_mode", kCiModule },
	{ "ci_tuner", kCiModule },
	{ "ci_delay", kCiModule }, // VU+ only

	// channel
	{ "uselastchannel", kOnStart },
	{ "channel_mode_initial", NULL },
	{ "channel_mode_initial_radio", NULL },
	{ "startchanneltv_id", kOnStart },
	{ "startchannelradio_id", kOnStart },
	{ "startchanneltv", kOnStart },
	{ "startchannelradio", kOnStart },
	{ "livestreamResolution", kNetwork },
	{ "webtv_stream_restart_attempts", kNetwork },
	{ "webtv_dns_diagnostics", kNetwork },
	{ "webtv_xml_auto", kNetwork },
	{ "webradio_xml_auto", kNetwork },
	{ "livestreamScriptPath", kPath },
	{ "channel_mode", kBoxKeeps },
	{ "channel_mode_radio", kBoxKeeps },
	{ "channellist_sort_mode", kBoxKeeps },
	{ "last_webtv_dir", kPath },
	{ "last_webradio_dir", kPath },

	// display
	{ "lcd_info_line", NULL },
	{ "lcd_notify_rclock", kExplains },
	{ "lcd_scroll", NULL },
	{ "lcd_dim_brightness", NULL },
	{ "lcd_dim_time", NULL },
	{ "led_tv_mode", NULL },
	{ "led_standby_mode", NULL },
	{ "led_deep_mode", kWakeSign },
	{ "led_rec_mode", kRecordingSign },
	{ "led_blink", kWakeSign },
	{ "backlight_tv", NULL },
	{ "backlight_standby", NULL },
	{ "backlight_deepstandby", NULL },
	{ "glcd_enable", kStartsProgram }, // GraphLCD builds only
	{ "glcd_selected_config", kDriver }, // GraphLCD builds only
	{ "glcd_logodir", kPath }, // GraphLCD builds only
	{ "glcd_brightness", NULL }, // GraphLCD builds only
	{ "glcd_brightness_standby", NULL }, // GraphLCD builds only
	{ "glcd_brightness_dim", NULL }, // GraphLCD builds only
	{ "glcd_brightness_dim_time", NULL }, // GraphLCD builds only
	{ "glcd_scroll", NULL }, // GraphLCD builds only
	{ "glcd_scroll_speed", NULL }, // GraphLCD builds only
	{ "glcd_mirror_osd", kCopiesScreen }, // GraphLCD builds only
	{ "glcd_mirror_video", kCopiesScreen }, // GraphLCD builds only
	{ "lcd4l_support", kStartsProgram }, // LCD4Linux builds only
	{ "lcd4l_logodir", kPath }, // LCD4Linux builds only
	{ "lcd4l_display_type", kDriver }, // LCD4Linux builds only
	{ "lcd4l_skin", NULL }, // LCD4Linux builds only
	{ "lcd4l_skin_radio", NULL }, // LCD4Linux builds only
	{ "lcd4l_brightness", NULL }, // LCD4Linux builds only
	{ "lcd4l_brightness_standby", NULL }, // LCD4Linux builds only
	{ "lcd4l_convert", NULL }, // LCD4Linux builds only
	{ "lcd4l_screenshots", kCopiesScreen }, // LCD4Linux builds only
	{ "glcd_theme_name", kFromList }, // GraphLCD builds only

	// hdd
	{ "hdd_fs", kDisks },
	{ "hdd_sleep", kDisks },
	{ "hdd_noise", kDisks },

	// keybindings
	{ "key_tvradio_mode", kKeyBinding },
	{ "key_power_off", kKeyBinding },
	{ "key_standby_off_add", kKeyBinding },
	{ "key_favorites", kKeyBinding },
	{ "key_channelList_pageup", kKeyBinding },
	{ "key_channelList_pagedown", kKeyBinding },
	{ "key_volumeup", kKeyBinding },
	{ "key_volumedown", kKeyBinding },
	{ "key_list_start", kKeyBinding },
	{ "key_list_end", kKeyBinding },
	{ "key_channelList_cancel", kKeyBinding },
	{ "key_channelList_sort", kKeyBinding },
	{ "key_channelList_addrecord", kKeyBinding },
	{ "key_channelList_addremind", kKeyBinding },
	{ "key_bouquet_up", kKeyBinding },
	{ "key_bouquet_down", kKeyBinding },
	{ "key_current_transponder", kKeyBinding },
	{ "key_quickzap_up", kKeyBinding },
	{ "key_quickzap_down", kKeyBinding },
	{ "key_subchannel_up", kKeyBinding },
	{ "key_subchannel_down", kKeyBinding },
	{ "key_zaphistory", kKeyBinding },
	{ "key_lastchannel", kKeyBinding },
	{ "mpkey.play", kKeyBinding },
	{ "mpkey.pause", kKeyBinding },
	{ "mpkey.stop", kKeyBinding },
	{ "mpkey.forward", kKeyBinding },
	{ "mpkey.rewind", kKeyBinding },
	{ "mpkey.audio", kKeyBinding },
	{ "mpkey.subtitle", kKeyBinding },
	{ "mpkey.time", kKeyBinding },
	{ "mpkey.bookmark", kKeyBinding },
	{ "mpkey.goto", kKeyBinding },
	{ "mpkey.next_repeat_mode", kKeyBinding },
	{ "mpkey.plugin", kKeyBinding },
	{ "key_timeshift", kKeyBinding },
	{ "key_unlock", kKeyBinding },
	{ "key_help", kKeyBinding },
	{ "key_next43mode", kKeyBinding },
	{ "key_switchformat", kKeyBinding },
	{ "key_screenshot", kKeyBinding },
	{ "key_sleep", kKeyBinding },
	{ "key_pip_close", kKeyBinding }, // picture in picture builds only
	{ "key_pip_close_avinput", kKeyBinding }, // picture in picture builds only
	{ "key_pip_rotate_cw", kKeyBinding }, // picture in picture builds only
	{ "key_pip_rotate_ccw", kKeyBinding }, // picture in picture builds only
	{ "key_pip_setup", kKeyBinding }, // picture in picture builds only
	{ "key_pip_swap", kKeyBinding }, // picture in picture builds only
	{ "key_format_mode_active", kKeyUse },
	{ "key_pic_mode_active", kKeyUse },
	{ "key_pic_size_active", kKeyUse },
	{ "key_record", kKeyBinding },
	{ "mbkey.copy_onefile", kKeyBinding },
	{ "mbkey.copy_several", kKeyBinding },
	{ "mbkey.cut", kKeyBinding },
	{ "mbkey.truncate", kKeyBinding },
	{ "mbkey.toggle_view_cw", kKeyBinding },
	{ "mbkey.toggle_view_ccw", kKeyBinding },
	{ "mbkey.cover", kKeyBinding },
	{ "bouquetlist_mode", kKeyUse },
	{ "remote_control_hardware", kRemoteInput },
	{ "repeat_genericblocker", kRemoteInput },
	{ "sms_channel", kKeyUse },
	{ "sms_movie", kKeyUse },
	{ "mode_left_right_key_tv", kKeyUse },
	{ "menu_left_exit", kKeyUse },
	{ "repeat_blocker", kRemoteInput },
	{ "longkeypress_duration", kRemoteInput },

	// osd
	{ "radiotext_enable", NULL },
	{ "scrambled_message", kExplains },
	{ "widget_fade", NULL },
	{ "window_width", NULL },
	{ "window_height", NULL },
	{ "infobar_subchan_disp_pos", NULL },
	{ "font_file", kPath },
	{ "font_file_monospace", kPath },
	{ "font_scaling_x", kTextScale },
	{ "font_scaling_y", kTextScale },
	{ "menu_pos", NULL },
	{ "show_menu_hints", NULL },
	{ "logo_hdd_dir", kPath },
	{ "channellist_show_channellogo", kFetchesLogo },
	{ "channellist_show_eventlogo", kEventLogo },
	{ "infobar_show", NULL },
	{ "infobar_buttons_usertitle", NULL },
	{ "infobar_show_channellogo", kFetchesLogo },
	{ "infobar_sat_display", NULL },
	{ "infobar_casystem_display", NULL },
	{ "infobar_casystem_dotmatrix", NULL },
	{ "infobar_casystem_frame", NULL },
	{ "infobar_show_sysfs_hdd", NULL },
	{ "hdd_statfs_mode", kDiskWake },
	{ "infobar_show_tuner", NULL },
	{ "infobar_show_res", NULL },
	{ "infobar_show_dd_available", NULL },
	{ "infobar_progressbar", NULL },
	{ "channellist_additional", NULL },
	{ "channellist_epgtext_alignment", NULL },
	{ "channellist_show_res_icon", NULL },
	{ "channellist_show_infobox", NULL },
	{ "channellist_foot", NULL },
	{ "channellist_show_numbers", NULL },
	{ "eventlist_additional", NULL },
	{ "eventlist_epgplus", kKeyUse },
	{ "volume_pos", NULL },
	{ "volume_size", NULL },
	{ "volume_digits", NULL },
	{ "show_mute_icon", kExplains },
	{ "mode_clock", NULL },
	{ "infoClockFontSize", NULL },
	{ "infoClockSeconds", NULL },
	{ "infoClockBackground", NULL },
	{ "screen_preset", kScreenEdges },
	{ "screenshot_dir", kPath },
	{ "screenshot_count", kScreenshot },
	{ "screenshot_format", kScreenshot },
	{ "screenshot_mode", kScreenshot },
	{ "screenshot_video", kScreenshot },
	{ "screenshot_scale", kScreenshot },
	{ "screenshot_cover", kScreenshot },
	{ "screensaver_delay", NULL },
	{ "screensaver_mode", NULL },
	{ "screensaver_timeout", NULL },
	{ "screensaver_dir", kPath },
	{ "screensaver_random", NULL },
	{ "screensaver_mode_text", NULL },
	{ "mode_icons_skin", NULL },
	{ "mode_icons", NULL },
	{ "osd_resolution", kVideoSignal },
	{ "screen_StartX_a_0", kScreenEdges },
	{ "screen_StartY_a_0", kScreenEdges },
	{ "screen_EndX_a_0", kScreenEdges },
	{ "screen_EndY_a_0", kScreenEdges },
	{ "screen_StartX_a_1", kScreenEdges },
	{ "screen_StartY_a_1", kScreenEdges },
	{ "screen_EndX_a_1", kScreenEdges },
	{ "screen_EndY_a_1", kScreenEdges },
	{ "screen_StartX_b_0", kScreenEdges },
	{ "screen_StartY_b_0", kScreenEdges },
	{ "screen_EndX_b_0", kScreenEdges },
	{ "screen_EndY_b_0", kScreenEdges },
	{ "screen_StartX_b_1", kScreenEdges },
	{ "screen_StartY_b_1", kScreenEdges },
	{ "screen_EndX_b_1", kScreenEdges },
	{ "screen_EndY_b_1", kScreenEdges },
	{ "infobar_show_channeldesc", NULL },
	{ "theme_name", kFromList },

	// player
	{ "audioplayer_display", NULL },
	{ "audioplayer_follow", NULL },
	{ "audioplayer_select_title_by_name", kKeyUse },
	{ "audioplayer_repeat_on", NULL },
	{ "audioplayer_show_playlist", NULL },
	{ "audioplayer_cover_as_screensaver", NULL },
	{ "audioplayer_highprio", kPriority },
	{ "spectrum", NULL },
	{ "network_nfs_audioplayerdir", kPath },
	{ "inetradio_autostart", kOnStart },
	{ "audioplayer_enable_sc_metadata", kNetwork },
	{ "network_nfs_streamripperdir", kPath },
	{ "movieplayer_display_playtime", NULL },
	{ "movieplayer_eof_cnt", NULL },
	{ "picviewer_scaling", NULL },
	{ "picviewer_slide_time", NULL },
	{ "network_nfs_picturedir", kPath },
	{ "subs_charset", kFromList },
	{ "movieplayer_repeat_on", kBoxKeeps },
	{ "movieplayer_select_ac3_atype0", kDecoder }, // Coolstream boxes only
	{ "movieplayer_spectrum", NULL }, // ARM and MIPS boxes only

	// recording
	{ "network_nfs_recordingdir", kPath },
	{ "recording_save_in_channeldir", kRecording },
	{ "record_hours", kRecording },
	{ "recording_epg_for_end", kRecording },
	{ "recording_already_found_check", kRecording },
	{ "recording_slow_warning", kRecordingSign },
	{ "recording_startstop_msg", kRecordingSign },
	{ "recordingmenu.filename_template", kTemplate },
	{ "auto_cover", kRecording },
	{ "recording_bufsize", kRecording }, // ARM and MIPS boxes only
	{ "recording_bufsize_dmx", kRecording }, // ARM and MIPS boxes only
	{ "recording_zap_on_announce", kRecording },
	{ "zapto_pre_time", kRecording },
	{ "timer_followscreenings", kRecording },
	{ "recordingmenu.stream_vtxt_pid", kRecording },
	{ "recordingmenu.stream_subtitle_pids", kRecording },
	{ "timeshiftdir", kPath },
	{ "timeshift_pause", kRecording },
	{ "timeshift_auto", kRecording },
	{ "timeshift_delete", kRecording },
	{ "timeshift_temp", kRecording },
	{ "timeshift_hours", kRecording },
	{ "network_nfs_moviedir", kPath },
	{ "recording_choose_direct_rec_dir", kRecording },
	{ "recording_type", kRecording },
	{ "shutdown_timer_record_type", kRecording },
	{ "recording_stopsectionsd", kRecording },
	{ "recordingmenu.stream_pmt_pid", kRecording },
	{ "record_safety_time_before", kRecording },
	{ "record_safety_time_after", kRecording },
	{ "recording_audio_pids_std", kRecording },
	{ "recording_audio_pids_alt", kRecording },
	{ "recording_audio_pids_ac3", kRecording },

	// video
	{ "video_Format", kPictureShape },
	{ "video_43mode", kPictureShape },
	{ "video_dbdr", kDecoderWork },
	{ "zappingmode", kDecoderWork }, // ARM and MIPS boxes only
	{ "hdmi_colorimetry", kVideoSignal }, // ARM and MIPS boxes only
	{ "video_psi_brightness", kPictureLevel }, // ARM and MIPS boxes only
	{ "video_psi_contrast", kPictureLevel }, // ARM and MIPS boxes only
	{ "video_psi_saturation", kPictureLevel }, // ARM and MIPS boxes only
	{ "video_psi_tint", kPictureLevel }, // ARM and MIPS boxes only
	{ "video_psi_step", kKeyUse }, // ARM and MIPS boxes only
	{ "hdmi_cec_mode", kCec },
	{ "hdmi_cec_view_on", kCec },
	{ "hdmi_cec_standby", kCec },
	{ "hdmi_cec_wakeup", kCecWake }, // ARM and MIPS boxes only
	{ "hdmi_cec_sleep", kCecSleep }, // ARM and MIPS boxes only
	{ "hdmi_cec_volume", kCec },
	{ "pip_x", kPipPlace }, // picture in picture builds only
	{ "pip_y", kPipPlace }, // picture in picture builds only
	{ "pip_width", kPipPlace }, // picture in picture builds only
	{ "pip_height", kPipPlace }, // picture in picture builds only
	{ "pip_radio_x", kPipPlace }, // picture in picture builds only
	{ "pip_radio_y", kPipPlace }, // picture in picture builds only
	{ "pip_radio_width", kPipPlace }, // picture in picture builds only
	{ "pip_radio_height", kPipPlace }, // picture in picture builds only
	{ "pip_rotate_lastpos", kBoxKeeps }, // picture in picture builds only
	{ "video_Mode", kVideoSignal },
	{ "analog_mode1", kVideoSignal },
	{ "analog_mode2", kVideoSignal },
	{ "brightness", kPictureLevel }, // HD2 only
	{ "contrast", kPictureLevel }, // HD2 only
	{ "saturation", kPictureLevel }, // HD2 only
	{ "enable_sd_osd", kVideoSignal }, // HD2 only
};

const size_t kRuleCount = sizeof(kRules) / sizeof(kRules[0]);

struct NeverOpen
{
	const char *section;
	const char *why;
};

/* The sections no AI client is ever let into, whatever the owner lists, each with the
   reason worded to follow its name and "which". */
const NeverOpen kNeverOpen[] =
{
	{ "network",  "holds the network settings, through which the box can be cut off from the network" },
	{ "parental", "holds the parental lock and its PIN" },
	{ "update",   "decides where the box fetches its software from" },
	{ "misc",     "holds the keys of online services, chooses the program a key starts and how plugins are "
	              "offered, and names the folders the box reads plugins and the guide from" },
	{ "weather",  "holds the key of the weather service" },
};

const char kHoldsCredential[] = "holds a credential";

/* Keys no AI client writes whatever section they are named in, before anything is asked
   about them. The flag that lets the box answer the PIN enquiry of a CI module from the
   PIN it saved stands for that PIN; set from outside, the module is unlocked without
   anyone asking. */
bool answersPinEnquiry(const std::string &key)
{
	return key.compare(0, 16, "ci_save_pincode_") == 0;
}

/* The flag files that switch a program on at boot: the services, through which a client
   could share the disks of the box or close its login, the softcams, which hold the keys
   that descramble, and the one that moves the screen corners for a scart output. */
bool switchesAProgram(const std::string &key)
{
	return key.compare(0, 12, "flag_daemon_") == 0 || key.compare(0, 10, "flag_camd_") == 0 ||
	       key == "flag_scart_osd_fix";
}

const char kPinEnquiry[] = "lets the box answer the PIN enquiry of a CI module by itself, as the PIN would";
const char kAtBoot[] = "switches a service or a softcam on at boot, or moves the screen of a scart output";

const char *deniedByName(const std::string &key)
{
	if (answersPinEnquiry(key))
		return kPinEnquiry;
	if (switchesAProgram(key))
		return kAtBoot;
	return NULL;
}

bool listed(const Names &list, const std::string &name)
{
	for (size_t i = 0; i < list.size(); ++i)
	{
		if (list[i] == name)
			return true;
	}
	return false;
}

std::string decimal(unsigned long long n)
{
	char out[32];
	std::snprintf(out, sizeof(out), "%llu", n);
	return std::string(out);
}

bool endsWithNoCase(const std::string &text, const char *ending)
{
	const size_t n = std::strlen(ending);
	if (text.size() < n)
		return false;
	for (size_t i = 0; i < n; ++i)
	{
		char c = text[text.size() - n + i];
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
		if (c != ending[i])
			return false;
	}
	return true;
}

const RowRule *ruleFor(const char *key)
{
	for (size_t i = 0; i < kRuleCount; ++i)
	{
		if (std::strcmp(kRules[i].key, key) == 0)
			return &kRules[i];
	}
	return NULL;
}

/* What a row is denied for whatever the table says: a credential, a path, a key code, and
   any text but digits held to a rule of their own, because free text can carry what no
   check of the box sees. NULL for none of them. */
const char *heldByRule(const coreapi::Descriptor &d)
{
	if (coreapi::settings::holdsCredential(d))
		return kCredential;
	if (coreapi::settings::holdsPath(d))
		return kPath;
	if (d.type == coreapi::ValueType::Key)
		return kKeyBinding;
	if (d.type != coreapi::ValueType::String)
		return NULL;
	if (d.text == NULL)
		return kFreeText;
	switch (d.text->kind)
	{
		case coreapi::TextKind::NumberAsText:
			return NULL;
		case coreapi::TextKind::Plain:
			return kFreeText;
		case coreapi::TextKind::Pin:
			return kCredential;
		case coreapi::TextKind::Host:
			return kHostName;
		case coreapi::TextKind::NameFromList:
			return kFromList;
		case coreapi::TextKind::Directory:
		case coreapi::TextKind::File:
		case coreapi::TextKind::PathList:
			break;
	}
	return kPath;
}

void say(std::string *why, const std::string &text)
{
	if (why != NULL)
		*why = text;
}

std::string joined(const Names &list)
{
	std::string out;
	for (size_t i = 0; i < list.size(); ++i)
	{
		if (i != 0)
			out += ',';
		out += list[i];
	}
	return out;
}

// The entries of a line, split at every comma; nothing for an empty line.
Names entriesOf(const std::string &value)
{
	Names out;
	if (value.empty())
		return out;
	size_t at = 0;
	for (;;)
	{
		const size_t comma = value.find(',', at);
		if (comma == std::string::npos)
		{
			out.push_back(value.substr(at));
			return out;
		}
		out.push_back(value.substr(at, comma - at));
		at = comma + 1;
	}
}

// What of was the new list still names, in the order of was.
Names keptOf(const Names &was, const Names &want)
{
	const std::set<std::string> wanted(want.begin(), want.end());
	Names out;
	for (size_t i = 0; i < was.size(); ++i)
	{
		if (wanted.count(was[i]) != 0)
			out.push_back(was[i]);
	}
	return out;
}

/* Both lists in effect, their generation, whether the access file holds them, and the
   lines of the lists the file held when the store last read or wrote it, which a write
   finds there again before it writes: file_read is false where no load read them whole.
   Held briefly, and nothing holding it takes AccountLock: a change takes AccountLock first
   and this inside it, a snapshot this alone. */
struct Lists
{
	Names              plugins;
	Names              sections;
	unsigned long long generation;
	bool               saved;
	bool               file_read;
	ListLine           file_plugins;
	ListLine           file_sections;

	Lists() : generation(0), saved(true), file_read(false) {}
};

OpenThreads::Mutex &stateLock()
{
	static OpenThreads::Mutex m;
	return m;
}

Lists &lists()
{
	static Lists l;
	return l;
}

/* Drawn once per start of the program, so that a revision handed out before a restart
   never matches one handed out after it, when the generation counts up from nought again.
   Where the random source cannot be read, the clock and the process stand in. */
std::string drawStart()
{
	const std::string drawn = randomToken(8);
	if (!drawn.empty())
		return drawn;
	struct timespec now;
	now.tv_sec = 0;
	now.tv_nsec = 0;
	(void) clock_gettime(CLOCK_REALTIME, &now);
	char out[64];
	std::snprintf(out, sizeof(out), "%lx%08lx%x", (unsigned long) now.tv_sec, (unsigned long) now.tv_nsec,
	              (unsigned) getpid());
	return std::string(out);
}

const std::string &startValue()
{
	static const std::string s = drawStart();
	return s;
}

/* Puts both lists in effect and moves the generation on; saved says whether the access file
   holds them as they now stand. */
void publish(const Names &plugins, const Names &sections, bool saved)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	lists().plugins = plugins;
	lists().sections = sections;
	lists().saved = saved;
	++lists().generation;
}

// The access file holds the lists in effect again, which leaves them and the generation as they are.
void markSaved()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	lists().saved = true;
}

// The access file no longer holds the lists in effect, which leaves them and the generation as they are.
void markUnsaved()
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	lists().saved = false;
}

// What the file holds under both keys of the lists now, as far as the store knows it.
void rememberFile(bool read, const ListLine &plugins, const ListLine &sections)
{
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	lists().file_read = read;
	lists().file_plugins = plugins;
	lists().file_sections = sections;
}

// A line as the writers of the access file write it, alone under its key.
ListLine lineWritten(const char *key, const std::string &value)
{
	ListLine l;
	l.named = 1;
	l.value = value;
	l.raw = std::string(key) + "=" + value + "\n";
	return l;
}

const char kRestoring[] = "settings put back from an archive wait for the restart that reads them, "
                          "and nothing is written until then";

/* What a refused write adds where it took something away all the same: out of effect at
   once, and the next load, which a start of the box or of its web server makes, reads back
   what the file still names. */
const char kTakenAwayAnyway[] = "; what was taken away counts no longer all the same, and a restart of the box or "
                                "of its web server would give it back where the access file still names it";

/* What a write refused for an edit by hand adds where it took something away all the same:
   out of effect at once, and once that restart has read the file, what the file names counts,
   which need not hold what was taken away. */
const char kTakenAwayTillRestart[] = "; what was taken away counts no longer all the same, and after that restart "
                                     "only where the file still names it";

// What a write of the lists that did not go through adds where it took something away.
const char *takenAwayAnyway(ListsWrite w)
{
	return w == ListsWrite::FileChanged ? kTakenAwayTillRestart : kTakenAwayAnyway;
}

// What to answer for a write of the access file that did not happen.
coreapi::Error notWritten()
{
	if (coreapi::SettingsWrite::frozen())
		return coreapi::Error(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured, kRestoring);
	const std::vector<std::string> said = configProblems();
	return coreapi::Error(coreapi::Status::Internal, coreapi::ErrorCode::WebserverNotConfigured,
	                      said.empty() ? std::string("the access file could not be written") : said.back());
}

/* Both lists as the two lines of the access file in use, where the file still holds under
   them what the store last read or wrote there. The caller holds AccountLock. */
ListsWrite writeLists(const Names &plugins, const Names &sections, coreapi::Error &why)
{
	ListLine plugins_was;
	ListLine sections_was;
	bool read = false;
	{
		OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
		read = lists().file_read;
		plugins_was = lists().file_plugins;
		sections_was = lists().file_sections;
	}
	const std::string plugins_line = joined(plugins);
	const std::string sections_line = joined(sections);
	const ListsWrite w = read ? writeListLines(configPath(), plugins_line, sections_line, plugins_was, sections_was)
	                          : ListsWrite::FileChanged;
	if (w == ListsWrite::Written)
		rememberFile(true, lineWritten(kMcpAllowedPluginsKey, plugins_line),
		             lineWritten(kMcpAllowedSectionsKey, sections_line));
	else if (w == ListsWrite::FileChanged)
	{
		// What the file holds under the keys is not what the store knows, so not the lists in effect either.
		markUnsaved();
		why = coreapi::Error(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured, kListsChangedByHand);
	}
	else
	{
		// A file nobody could read holds what nobody knows, so not the lists in effect for sure.
		if (w == ListsWrite::Unread)
			markUnsaved();
		why = notWritten();
	}
	return w;
}

// The outcome of a change whose write did not go through.
ChangeOutcome notWrittenAs(ListsWrite w)
{
	return w == ListsWrite::FileChanged ? ChangeOutcome::FileChanged : ChangeOutcome::NotWritten;
}

/* Whether every entry of the lists as sent can stand in its list, and the lists with an entry
   named twice counted once, in the order sent; why says which entry cannot, by its place in
   what was sent. Needs no lock: the declaration does not change, and nothing else is read.
   Bounded by the count of plugins before any one is looked at, and a section named again is
   not looked at again. */
bool entriesHold(const Names &plugins, const Names &sections, Names &want_plugins, Names &want_sections,
                 coreapi::Error &why)
{
	if (plugins.size() > kMaxListedPlugins)
	{
		why = coreapi::Error(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadString,
		                     "the list holds at most " + decimal(kMaxListedPlugins) + " plugins");
		return false;
	}
	std::set<std::string> seen;
	for (size_t i = 0; i < plugins.size(); ++i)
	{
		const char *fault = pluginIdFault(plugins[i]);
		if (fault != NULL)
		{
			why = coreapi::Error(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadString,
			                     "plugin " + decimal(i + 1) + " of the list " + fault);
			return false;
		}
		if (seen.insert(plugins[i]).second)
			want_plugins.push_back(plugins[i]);
	}
	seen.clear();
	for (size_t i = 0; i < sections.size(); ++i)
	{
		if (!seen.insert(sections[i]).second)
			continue;
		if (!sectionDeclared(sections[i]))
		{
			why = coreapi::Error(coreapi::Status::NotFound, coreapi::ErrorCode::NoSuchName,
			                     "section " + decimal(i + 1) + " of the list is not one the settings have");
			return false;
		}
		const char *never = sectionNeverAllowable(sections[i]);
		if (never != NULL)
		{
			why = coreapi::Error(coreapi::Status::InvalidArgument, coreapi::ErrorCode::BadString,
			                     sections[i] + ", which " + never + ", is never open to AI clients");
			return false;
		}
		want_sections.push_back(sections[i]);
	}
	return true;
}

} // namespace

AllowlistSnapshot::AllowlistSnapshot() : saved_(true)
{
}

AllowlistSnapshot::AllowlistSnapshot(const std::vector<std::string> &plugins, const std::vector<std::string> &sections,
                                     const std::string &revision, bool saved)
	: plugins_(plugins), sections_(sections), revision_(revision), saved_(saved)
{
}

bool AllowlistSnapshot::listsPlugin(const std::string &id) const
{
	return listed(plugins_, id);
}

bool AllowlistSnapshot::listsSection(const std::string &section) const
{
	return listed(sections_, section);
}

AllowlistSnapshot allowlistSnapshot()
{
	const std::string &start = startValue();
	OpenThreads::ScopedLock<OpenThreads::Mutex> held(stateLock());
	return AllowlistSnapshot(lists().plugins, lists().sections, start + "-" + decimal(lists().generation),
	                         lists().saved);
}

const char *sectionNeverAllowable(const std::string &section)
{
	for (size_t i = 0; i < sizeof(kNeverOpen) / sizeof(kNeverOpen[0]); ++i)
	{
		if (section == kNeverOpen[i].section)
			return kNeverOpen[i].why;
	}
	return coreapi::settings::sectionHoldsSecret(section) ? kHoldsCredential : NULL;
}

bool sectionDeclared(const std::string &section)
{
	const coreapi::Result<std::vector<std::string> > all = coreapi::settings::sections();
	return all.ok() && listed(all.value(), section);
}

SectionAdmission sectionAdmission(const AllowlistSnapshot &s, const std::string &section, std::string *why)
{
	if (!sectionDeclared(section))
	{
		say(why, "the settings have no section of that name");
		return SectionAdmission::NotDeclared;
	}
	const char *never = sectionNeverAllowable(section);
	if (never != NULL)
	{
		say(why, section + ", which " + never + ", is never open to AI clients");
		return SectionAdmission::NeverAllowable;
	}
	if (!s.listsSection(section))
	{
		say(why, "the owner has not opened " + section + " to AI clients");
		return SectionAdmission::NotListed;
	}
	return SectionAdmission::Admitted;
}

RowClass classifyRow(const coreapi::Descriptor &d)
{
	RowClass c = { false, kNotClassified };
	if (d.key == NULL || d.section == NULL)
		return c;
	if (sectionNeverAllowable(d.section) != NULL)
	{
		c.why = kClosedSection;
		return c;
	}
	// The table's own reason first, where it has one: it is the more telling.
	const RowRule *rule = ruleFor(d.key);
	if (rule != NULL && rule->denied != NULL)
	{
		c.why = rule->denied;
		return c;
	}
	const char *held = heldByRule(d);
	if (held != NULL)
	{
		c.why = held;
		return c;
	}
	if (rule == NULL)
		return c;
	c.writable = true;
	c.why = NULL;
	return c;
}

const RowRule *rowRules(size_t &count)
{
	count = kRuleCount;
	return kRules;
}

KeyAdmission keyAdmission(const AllowlistSnapshot &s, const std::string &section, const std::string &key,
                          std::string *why)
{
	if (sectionAdmission(s, section, why) != SectionAdmission::Admitted)
		return KeyAdmission::SectionNotAdmitted;
	/* Named in the spelling the settings give it, and only where they declare it: anything
	   else is the caller's text, which may carry a line break into whatever quotes the
	   reason. */
	const coreapi::Result<coreapi::Descriptor> d = coreapi::settings::describe(key);
	const std::string named = (d.ok() && d.value().key != NULL) ? std::string(d.value().key)
	                                                           : std::string("that setting");
	const char *by_name = deniedByName(key);
	if (by_name != NULL)
	{
		say(why, named + " " + by_name + ", and no AI client ever writes it");
		return KeyAdmission::DeniedByName;
	}
	// One answer for a key nothing declares and one declared elsewhere, as the route gives.
	if (!d.ok() || d.value().section == NULL || section != d.value().section)
	{
		say(why, "this section declares no setting under that key");
		return KeyAdmission::NotInSection;
	}
	const RowClass c = classifyRow(d.value());
	if (!c.writable)
	{
		say(why, named + ", which " + c.why + ", is not open to AI clients");
		return KeyAdmission::RowDenied;
	}
	return KeyAdmission::Admitted;
}

bool keyAdmitted(const AllowlistSnapshot &s, const std::string &section, const std::string &key, std::string *why)
{
	return keyAdmission(s, section, key, why) == KeyAdmission::Admitted;
}

const char *pluginIdFault(const std::string &id)
{
	if (id.empty())
		return "is empty";
	if (id.size() > kMaxPluginIdBytes)
		return "is longer than a plugin id may be";
	if (id[0] == '.')
		return "starts with a dot";
	for (size_t i = 0; i < id.size(); ++i)
	{
		const char c = id[i];
		const bool fine = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		                  c == '.' || c == '-' || c == '_';
		if (!fine)
			return "holds a character other than a letter, a digit, a dot, a hyphen or an underscore";
	}
	if (id.find("..") != std::string::npos)
		return "holds two dots in a row";
	if (endsWithNoCase(id, ".cfg"))
		return "ends in .cfg, which the box would take for the plugin of the name in front of it";
	return NULL;
}

PluginAdmission pluginAdmission(const AllowlistSnapshot &s, const std::string &id, const coreapi::PluginList &installed)
{
	if (pluginIdFault(id) != NULL)
		return PluginAdmission::BadId;
	if (!s.listsPlugin(id))
		return PluginAdmission::NotListed;
	for (size_t i = 0; i < installed.size(); ++i)
	{
		if (installed[i].name == id)
			return PluginAdmission::Admitted;
	}
	return PluginAdmission::NotInstalled;
}

AllowlistChange replaceAllowlists(const std::vector<std::string> &plugins, const std::vector<std::string> &sections,
                                  const std::string &revision)
{
	AllowlistChange out;
	/* What the lists as sent decide alone is judged before any lock is taken, so a long or a
	   broken list keeps no other writer of the access file waiting. */
	Names want_plugins;
	Names want_sections;
	if (!entriesHold(plugins, sections, want_plugins, want_sections, out.error))
	{
		out.outcome = ChangeOutcome::Refused;
		out.now = allowlistSnapshot();
		return out;
	}

	coreapi::SettingsWrite may;
	AccountLock account;
	const AllowlistSnapshot was = allowlistSnapshot();
	if (revision != was.revision())
	{
		out.outcome = ChangeOutcome::RevisionChanged;
		out.now = was;
		return out;
	}

	/* What the change takes away is out of effect before the file says so, and for good:
	   it does not wait for the file. What it adds is in effect only once the file says so. */
	const Names kept_plugins = keptOf(was.plugins(), want_plugins);
	const Names kept_sections = keptOf(was.sections(), want_sections);
	const bool narrows = kept_plugins.size() < was.plugins().size() || kept_sections.size() < was.sections().size();
	if (narrows)
		publish(kept_plugins, kept_sections, false);

	if (!may.allowed())
	{
		out.outcome = ChangeOutcome::NotWritten;
		out.error = coreapi::Error(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured,
		                           narrows ? std::string(kRestoring) + kTakenAwayAnyway : std::string(kRestoring));
		out.now = allowlistSnapshot();
		return out;
	}
	const ListsWrite w = writeLists(want_plugins, want_sections, out.error);
	if (w != ListsWrite::Written)
	{
		if (narrows)
			out.error.message += takenAwayAnyway(w);
		out.outcome = notWrittenAs(w);
		out.now = allowlistSnapshot();
		return out;
	}
	publish(want_plugins, want_sections, true);
	out.now = allowlistSnapshot();
	return out;
}

AllowlistChange removeFromAllowlist(AllowlistKind kind, const std::string &name)
{
	AllowlistChange out;
	coreapi::SettingsWrite may;
	AccountLock account;
	const AllowlistSnapshot was = allowlistSnapshot();
	Names plugins = was.plugins();
	Names sections = was.sections();
	Names &list = (kind == AllowlistKind::Plugins) ? plugins : sections;
	if (listed(list, name))
	{
		Names left;
		for (size_t i = 0; i < list.size(); ++i)
		{
			if (list[i] != name)
				left.push_back(list[i]);
		}
		list.swap(left);

		// Out of effect at once and for good, whatever the file does after.
		publish(plugins, sections, false);
	}
	else if (was.saved())
	{
		out.outcome = ChangeOutcome::NotListed;
		out.now = was;
		return out;
	}
	else
	{
		/* Out of effect already, by a change the file did not take: the lists are written as
		   they stand, which is what taking it out again comes to. */
		out.rewritten = true;
	}

	if (!may.allowed())
	{
		out.outcome = ChangeOutcome::NotWritten;
		out.error = coreapi::Error(coreapi::Status::Conflict, coreapi::ErrorCode::WebserverNotConfigured,
		                           std::string(kRestoring) + kTakenAwayAnyway);
		out.now = allowlistSnapshot();
		return out;
	}
	const ListsWrite w = writeLists(plugins, sections, out.error);
	if (w != ListsWrite::Written)
	{
		out.error.message += takenAwayAnyway(w);
		out.outcome = notWrittenAs(w);
		out.now = allowlistSnapshot();
		return out;
	}
	markSaved();
	out.now = allowlistSnapshot();
	return out;
}

std::vector<std::string> takeAllowlistLines(bool whole, const ListLine &plugins, const ListLine &sections)
{
	std::vector<std::string> said;
	const std::string pkey = kMcpAllowedPluginsKey;
	const std::string skey = kMcpAllowedSectionsKey;
	const char kNothingOpen[] = ", so no plugin and no settings section is open to AI clients";
	Names p;
	Names s;

	if (!whole)
		said.push_back(pkey + ", " + skey + ": the access file could not be read whole" + kNothingOpen +
		               " until it can");
	else if (plugins.named > 1 || sections.named > 1)
		said.push_back((plugins.named > 1 ? pkey : skey) + " is named on more than one line, which is a file "
		               "that can be read two ways" + kNothingOpen);
	else if (!plugins.readable || !sections.readable)
		said.push_back((!plugins.readable ? pkey : skey) + ": the line is cut short, by a number sign or by the "
		               "end of the file before the line ends, has no equals sign, is spelled otherwise than the "
		               "key, or carries a control byte or a space at one of its ends" + kNothingOpen);
	else
	{
		const Names ids = entriesOf(plugins.value);
		std::set<std::string> seen;
		for (size_t i = 0; i < ids.size(); ++i)
		{
			const std::string entry = pkey + ": entry " + decimal(i + 1);
			if (pluginIdFault(ids[i]) != NULL)
				said.push_back(entry + " is not a plugin id, and it is dropped");
			else if (!seen.insert(ids[i]).second)
				said.push_back(entry + " names a plugin named before it, and it is dropped");
			else if (p.size() >= kMaxListedPlugins)
			{
				said.push_back(entry + " and every entry after it are past the " + decimal(kMaxListedPlugins) +
				               " plugins a list holds, and they are dropped");
				break;
			}
			else
				p.push_back(ids[i]);
		}
		const Names names = entriesOf(sections.value);
		for (size_t i = 0; i < names.size(); ++i)
		{
			const std::string entry = skey + ": entry " + decimal(i + 1);
			const char *never = sectionDeclared(names[i]) ? sectionNeverAllowable(names[i]) : NULL;
			if (!sectionDeclared(names[i]))
				said.push_back(entry + " names no settings section, and it is dropped");
			else if (never != NULL)
				said.push_back(entry + ", " + names[i] + ", which " + never + ", is never open to AI clients, "
				               "and it is dropped");
			else if (listed(s, names[i]))
				said.push_back(entry + " names a section named before it, and it is dropped");
			else
				s.push_back(names[i]);
		}
	}
	/* What the file holds is what this read found, also where it left both lists empty; the
	   lists are saved where nothing was said about them, every fault being said. */
	rememberFile(whole, plugins, sections);
	publish(p, s, said.empty());
	return said;
}

std::string allowlistsUnreadable()
{
	rememberFile(false, ListLine(), ListLine());
	publish(Names(), Names(), false);
	return "no plugin and no settings section is open to AI clients until the access file can be read, which is "
	       "the least a file nobody can read can mean";
}

void forgetAllowlistsForTest()
{
	rememberFile(true, ListLine(), ListLine());
	publish(Names(), Names(), true);
}

} // namespace mcp
} // namespace httpd
