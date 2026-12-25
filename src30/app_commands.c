// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Command table, state evaluation, menus, keyboard accelerators, and handlers for all
// ImageWalker 3.0 commands (Commands.cpp and MainWindow.cpp).

#include "app_commands.h"

#include "app.h"
#include "app_help.h"
#include "app_internal.h"
#include "app_theme.h"
#include "app_toolbar.h"
#include "app_updates.h"
#include "app_version.h"
#include "av_player.h"
#include "files.h"
#include "libdesktop/platform/audio.h"
#include "libdesktop/platform/clipboard.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/ui/agent.h"
#include "ui_view.h"
#include "view_edit.h"
#include "view_items.h"

#include <stdio.h>
#include <string.h>

enum
{
	IW3_MAX_TRACK_COMMANDS = 64
};

/* ---- Module state -------------------------------------------------------------------------------------------- */

static uint8_t cmd_states[IW3_COMMAND_COUNT];
static char cmd_disabled_reasons[IW3_COMMAND_COUNT][IW3_LINE_CAP];
static char cmd_toolbar_text[IW3_COMMAND_COUNT][IW3_LINE_CAP];
static bool cmd_has_toolbar_text[IW3_COMMAND_COUNT];
static uint32_t cmd_icons[IW3_COMMAND_COUNT];

static uint32_t track_commands_buf[IW3_MAX_TRACK_COMMANDS];
static size_t track_commands_len = 0;

static bool edit_view_active(void)
{
	const iw3_app_state* app = iw3_app_state_get();
	return app->active_view == IW3_VIEW_TYPE_EDIT || app->active_view == IW3_VIEW_TYPE_MEDIA_EDIT;
}

/* ---- Command table ------------------------------------------------------------------------------------------- */

// clang-format off
static const ui_command cmd_table[IW3_COMMAND_COUNT] = {
	[IW3_CMD_NONE] = {.id = IW3_CMD_NONE},
	[IW3_CMD_ABOUT] = {
		.id = IW3_CMD_ABOUT, .text = DD_STR("&About ImageWalker"), .name = DD_STR("about"),
		.icon = IW3_ICON_INFO, .tier = UI_AGENT_TIER_READ, .role = UI_COMMAND_ROLE_ABOUT
	},
	[IW3_CMD_BACK] = {
		.id = IW3_CMD_BACK, .text = DD_STR("&Back"), .name = DD_STR("back"),
		.icon = IW3_ICON_BACK, .tooltip = DD_STR("Back"), .keys = {UI_MOD_ALT | UI_KEY_LEFT},
		.group = IW3_GROUP_NAV1, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_BATCH_RENAME] = {
		.id = IW3_CMD_BATCH_RENAME, .text = DD_STR("&Batch rename..."), .name = DD_STR("batch_rename"),
		.icon = IW3_ICON_RENAME, .keys = {UI_MOD_CTRL | UI_MOD_SHIFT | 'R'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_CHECK_FOR_UPDATES] = {
		.id = IW3_CMD_CHECK_FOR_UPDATES, .text = DD_STR("Check for &updates..."), .name = DD_STR("check_for_updates"),
		.icon = IW3_ICON_LIGHTBULB, .tooltip = DD_STR("Check imagewalker.com for a newer version"),
		.tier = UI_AGENT_TIER_NETWORK
	},
	[IW3_CMD_CONVERT] = {
		.id = IW3_CMD_CONVERT, .text = DD_STR("&Convert or resize..."), .name = DD_STR("convert"),
		.icon = IW3_ICON_CONVERT, .keys = {UI_MOD_CTRL | (UI_KEY_F1 + 7)},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_COPY] = {
		.id = IW3_CMD_COPY, .text = DD_STR("&Copy"), .name = DD_STR("copy"),
		.icon = IW3_ICON_COPY, .keys = {UI_MOD_CTRL | 'C'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_COPY_TO_FOLDER] = {
		.id = IW3_CMD_COPY_TO_FOLDER, .text = DD_STR("Copy &to folder..."), .name = DD_STR("copy_to_folder"),
		.icon = IW3_ICON_COPY_TO_FOLDER, .keys = {UI_MOD_CTRL | UI_MOD_SHIFT | 'C'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_CUT] = {
		.id = IW3_CMD_CUT, .text = DD_STR("Cu&t"), .name = DD_STR("cut"),
		.icon = IW3_ICON_CUT, .keys = {UI_MOD_CTRL | 'X'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_DELETE] = {
		.id = IW3_CMD_DELETE, .text = DD_STR("&Delete"), .name = DD_STR("delete"),
		.icon = IW3_ICON_DEL, .keys = {UI_KEY_DELETE},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT] = {
		.id = IW3_CMD_EDIT, .text = DD_STR("&Edit image"), .name = DD_STR("edit"),
		.icon = IW3_ICON_EDIT, .tooltip = DD_STR("Edit the photo, video or audio file"), .keys = {'E'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT_COMPARE] = {
		.id = IW3_CMD_EDIT_COMPARE, .text = DD_STR("Compare"), .name = DD_STR("edit_compare"),
		.icon = IW3_ICON_COMPARE, .flags = UI_COMMAND_CHECKABLE | UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_EDIT_PREVIEW] = {
		.id = IW3_CMD_EDIT_PREVIEW, .text = DD_STR("Preview"), .name = DD_STR("edit_preview"),
		.icon = IW3_ICON_PREVIEW, .flags = UI_COMMAND_CHECKABLE | UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_EDIT_REDO] = {
		.id = IW3_CMD_EDIT_REDO, .text = DD_STR("Redo"), .name = DD_STR("edit_redo"),
		.icon = IW3_ICON_REDO, .keys = {UI_MOD_CTRL | 'Y'},
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_EDIT_SAVE] = {
		.id = IW3_CMD_EDIT_SAVE, .text = DD_STR("Save"), .name = DD_STR("edit_save"),
		.icon = IW3_ICON_SAVE, .flags = UI_COMMAND_HIGHLIGHT | UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT_SAVE_CLOSE] = {
		.id = IW3_CMD_EDIT_SAVE_CLOSE, .text = DD_STR("Save && close"), .name = DD_STR("edit_save_close"),
		.icon = IW3_ICON_SAVE, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT_SAVE_AS] = {
		.id = IW3_CMD_EDIT_SAVE_AS, .text = DD_STR("Save As..."), .name = DD_STR("edit_save_as"),
		.icon = IW3_ICON_SAVE_COPY, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT_SAVE_NEXT] = {
		.id = IW3_CMD_EDIT_SAVE_NEXT, .text = DD_STR("Save && Next"), .name = DD_STR("edit_save_next"),
		.icon = IW3_ICON_NEXT_IMAGE, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT_SAVE_PREVIOUS] = {
		.id = IW3_CMD_EDIT_SAVE_PREVIOUS, .text = DD_STR("Save && Back"), .name = DD_STR("edit_save_previous"),
		.icon = IW3_ICON_BACK_IMAGE, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_EDIT_UNDO] = {
		.id = IW3_CMD_EDIT_UNDO, .text = DD_STR("Undo"), .name = DD_STR("edit_undo"),
		.icon = IW3_ICON_UNDO,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_EXIT] = {
		.id = IW3_CMD_EXIT, .text = DD_STR("E&xit"), .name = DD_STR("exit"),
		.icon = IW3_ICON_EXIT, .tooltip = DD_STR("Close ImageWalker"),
		.tier = UI_AGENT_TIER_REFUSED, .role = UI_COMMAND_ROLE_QUIT
	},
	[IW3_CMD_FAVORITE] = {
		.id = IW3_CMD_FAVORITE, .text = DD_STR("&Favorite"), .name = DD_STR("favorite"),
		.icon = IW3_ICON_STAR, .tooltip = DD_STR("Favorite folder"),
		.group = IW3_GROUP_NAV2, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FILTER_AUDIO] = {
		.id = IW3_CMD_FILTER_AUDIO, .text = DD_STR("Show &audio only"), .name = DD_STR("filter_audio"),
		.icon = IW3_ICON_AUDIO, .tooltip = DD_STR("Show audio only"),
		.flags = UI_COMMAND_CHECKABLE | UI_COMMAND_TEXT, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FILTER_VIDEOS] = {
		.id = IW3_CMD_FILTER_VIDEOS, .text = DD_STR("Show &videos only"), .name = DD_STR("filter_videos"),
		.icon = IW3_ICON_VIDEO, .tooltip = DD_STR("Show videos only"),
		.flags = UI_COMMAND_CHECKABLE | UI_COMMAND_TEXT, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FIT] = {
		.id = IW3_CMD_FIT, .text = DD_STR("&Fit image"), .name = DD_STR("fit"),
		.icon = IW3_ICON_FIT, .tooltip = DD_STR("Fit the image to the window"),
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FOLDER_TREE] = {
		.id = IW3_CMD_FOLDER_TREE, .text = DD_STR("Folder &tree"), .name = DD_STR("folder_tree"),
		.icon = IW3_ICON_FOLDER_TREE, .tooltip = DD_STR("Show the folder tree"),
		.keys = {UI_MOD_SHIFT | (UI_KEY_F1 + 3)}, .flags = UI_COMMAND_CHECKABLE,
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FORWARD] = {
		.id = IW3_CMD_FORWARD, .text = DD_STR("&Forward"), .name = DD_STR("forward"),
		.icon = IW3_ICON_FORWARD, .tooltip = DD_STR("Forward"), .keys = {UI_MOD_ALT | UI_KEY_RIGHT},
		.group = IW3_GROUP_NAV1, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FULLSCREEN] = {
		.id = IW3_CMD_FULLSCREEN, .text = DD_STR("&Full screen"), .name = DD_STR("fullscreen"),
		.icon = IW3_ICON_FULLSCREEN, .keys = {UI_KEY_F1 + 10, UI_MOD_CTRL | UI_MOD_SHIFT | UI_KEY_SPACE},
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FULLSCREEN_PROPERTIES] = {
		.id = IW3_CMD_FULLSCREEN_PROPERTIES, .text = DD_STR("Full screen file &properties"),
		.name = DD_STR("fullscreen_properties"), .icon = IW3_ICON_INFO,
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_FULLSCREEN_THUMBNAILS] = {
		.id = IW3_CMD_FULLSCREEN_THUMBNAILS, .text = DD_STR("Full screen &filmstrip"),
		.name = DD_STR("fullscreen_thumbnails"), .icon = IW3_ICON_FILMSTRIP,
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_GUARDED] = {
		.id = IW3_CMD_GUARDED, .text = DD_STR("Guarded"), .name = DD_STR("guarded"),
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_HELP] = {
		.id = IW3_CMD_HELP, .text = DD_STR("&User guide"), .name = DD_STR("help"),
		.icon = IW3_ICON_GUIDE, .keys = {UI_KEY_F1}, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_MENU] = {
		.id = IW3_CMD_MENU, .text = DD_STR("Settings and more"), .name = DD_STR("menu"),
		.icon = IW3_ICON_MORE, .tooltip = DD_STR("Settings and more"), .keys = {UI_MOD_ALT | 'F'},
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_MENU_ZOOM] = {
		.id = IW3_CMD_MENU_ZOOM, .text = DD_STR("Zoom presets"), .name = DD_STR("menu_zoom"),
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_MODE_BAR] = {
		.id = IW3_CMD_MODE_BAR, .text = DD_STR("&Side bar"), .name = DD_STR("mode_bar"),
		.icon = IW3_ICON_MODE_BAR, .tooltip = DD_STR("Show the side bar of modes and places"),
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_MOVE_TO_FOLDER] = {
		.id = IW3_CMD_MOVE_TO_FOLDER, .text = DD_STR("&Move to folder..."), .name = DD_STR("move_to_folder"),
		.icon = IW3_ICON_MOVE_TO_FOLDER, .keys = {UI_MOD_CTRL | UI_MOD_SHIFT | 'X'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_MUTE] = {
		.id = IW3_CMD_MUTE, .text = DD_STR("&Mute"), .name = DD_STR("mute"),
		.icon = IW3_ICON_MUTE, .tooltip = DD_STR("Mute or unmute the sound"), .keys = {UI_KEY_F1 + 6},
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_NEW_VERSION] = {
		.id = IW3_CMD_NEW_VERSION, .text = DD_STR("New version available"), .name = DD_STR("new_version"),
		.icon = IW3_ICON_LIGHTBULB, .tooltip = DD_STR("New version available"),
		.flags = UI_COMMAND_HIGHLIGHT, .group = IW3_GROUP_NAV1, .tier = UI_AGENT_TIER_NETWORK
	},
	[IW3_CMD_OPEN_FILE] = {
		.id = IW3_CMD_OPEN_FILE, .text = DD_STR("Open &file..."), .name = DD_STR("open_file"),
		.icon = IW3_ICON_PHOTO, .tooltip = DD_STR("Open a photo, video or audio file"),
		.keys = {UI_MOD_CTRL | 'O'}, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_OPEN_FOLDER] = {
		.id = IW3_CMD_OPEN_FOLDER, .text = DD_STR("Open f&older..."), .name = DD_STR("open_folder"),
		.icon = IW3_ICON_FOLDER_OPEN, .tooltip = DD_STR("Open a folder"),
		.group = IW3_GROUP_NAV2, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_OPEN_WITH] = {
		.id = IW3_CMD_OPEN_WITH, .text = DD_STR("Open &with..."), .name = DD_STR("open_with"),
		.icon = IW3_ICON_OPEN_WITH, .tooltip = DD_STR("Open the selection with an app or a configured tool"),
		.keys = {UI_MOD_CTRL | UI_KEY_ENTER}, .tier = UI_AGENT_TIER_LAUNCH
	},
	[IW3_CMD_OPEN_WITH_MENU] = {
		.id = IW3_CMD_OPEN_WITH_MENU, .text = DD_STR("Open with"), .name = DD_STR("open_with_menu"),
		.icon = IW3_ICON_OPEN_WITH, .tooltip = DD_STR("Open the selection with an app or a configured tool"),
		.tier = UI_AGENT_TIER_LAUNCH
	},
	[IW3_CMD_OPTIONS] = {
		.id = IW3_CMD_OPTIONS, .text = DD_STR("&Options..."), .name = DD_STR("options"),
		.icon = IW3_ICON_SETTINGS, .tooltip = DD_STR("Options"), .keys = {UI_KEY_F1 + 5},
		.tier = UI_AGENT_TIER_READ, .role = UI_COMMAND_ROLE_SETTINGS
	},
	[IW3_CMD_OTHER_SCREEN] = {
		.id = IW3_CMD_OTHER_SCREEN, .text = DD_STR("Show on &another screen"), .name = DD_STR("other_screen"),
		.icon = IW3_ICON_OTHER_SCREEN, .tooltip = DD_STR("Show the selection full screen on another screen"),
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_PARENT] = {
		.id = IW3_CMD_PARENT, .text = DD_STR("&Parent folder"), .name = DD_STR("parent"),
		.icon = IW3_ICON_PARENT, .tooltip = DD_STR("Parent folder"), .keys = {UI_MOD_ALT | UI_KEY_UP},
		.group = IW3_GROUP_NAV1, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_PASTE] = {
		.id = IW3_CMD_PASTE, .text = DD_STR("&Paste"), .name = DD_STR("paste"),
		.icon = IW3_ICON_PASTE, .keys = {UI_MOD_CTRL | 'V'},
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_PHOTOS_ONLY] = {
		.id = IW3_CMD_PHOTOS_ONLY, .text = DD_STR("Show &photos only"), .name = DD_STR("photos_only"),
		.icon = IW3_ICON_PHOTO, .tooltip = DD_STR("Show photos only"),
		.flags = UI_COMMAND_CHECKABLE | UI_COMMAND_TEXT, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_PIN] = {
		.id = IW3_CMD_PIN, .text = DD_STR("&Pin item for comparison"), .name = DD_STR("pin"),
		.icon = IW3_ICON_PIN, .tooltip = DD_STR("Hold the focused item so selecting another compares them side by side"),
		.keys = {'P'}, .flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_PLAY] = {
		.id = IW3_CMD_PLAY, .text = DD_STR("Pla&y"), .name = DD_STR("play"),
		.icon = IW3_ICON_PLAY, .tooltip = DD_STR("Play or pause the video or sound"),
		.keys = {UI_KEY_SPACE}, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_PLAYBACK_MENU] = {
		.id = IW3_CMD_PLAYBACK_MENU, .text = DD_STR("Playback Options"), .name = DD_STR("playback_menu"),
		.icon = IW3_ICON_MEDIA_OPTIONS, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_PLAYBACK_VOLUME0] = {
		.id = IW3_CMD_PLAYBACK_VOLUME0, .text = DD_STR("Mute"), .name = DD_STR("playback_volume0"),
		.icon = IW3_ICON_MUTE, .flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_REFRESH] = {
		.id = IW3_CMD_REFRESH, .text = DD_STR("&Refresh"), .name = DD_STR("refresh"),
		.icon = IW3_ICON_REFRESH, .tooltip = DD_STR("Refresh"), .keys = {UI_KEY_F1 + 4},
		.group = IW3_GROUP_NAV1, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_RENAME] = {
		.id = IW3_CMD_RENAME, .text = DD_STR("&Rename..."), .name = DD_STR("rename"),
		.icon = IW3_ICON_RENAME, .keys = {UI_KEY_F1 + 1}, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_ROTATE_LEFT] = {
		.id = IW3_CMD_ROTATE_LEFT, .text = DD_STR("Rotate &left"), .name = DD_STR("rotate_left"),
		.icon = IW3_ICON_ROTATE_ANTICLOCKWISE,
		.tooltip = DD_STR("Rotate the selected photo 90 degrees counter-clockwise"),
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_ROTATE_RIGHT] = {
		.id = IW3_CMD_ROTATE_RIGHT, .text = DD_STR("Rotate &right"), .name = DD_STR("rotate_right"),
		.icon = IW3_ICON_ROTATE_CLOCKWISE,
		.tooltip = DD_STR("Rotate the selected photo 90 degrees clockwise"),
		.tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_SELECT_ALL] = {
		.id = IW3_CMD_SELECT_ALL, .text = DD_STR("Select &all"), .name = DD_STR("select_all"),
		.icon = IW3_ICON_SELECT_ALL, .keys = {UI_MOD_CTRL | 'A'},
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_SELECT_INVERT] = {
		.id = IW3_CMD_SELECT_INVERT, .text = DD_STR("&Invert selection"), .name = DD_STR("select_invert"),
		.icon = IW3_ICON_SELECTION, .keys = {UI_MOD_CTRL | 'D'}, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_SELECT_NOTHING] = {
		.id = IW3_CMD_SELECT_NOTHING, .text = DD_STR("Select &nothing"), .name = DD_STR("select_nothing"),
		.icon = IW3_ICON_CHECKBOX_OFF, .keys = {UI_MOD_CTRL | 'U'}, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_SHOW_IN_FOLDER] = {
		.id = IW3_CMD_SHOW_IN_FOLDER, .text = DD_STR("Show in file &browser"), .name = DD_STR("show_in_folder"),
		.icon = IW3_ICON_OPEN_FOLDER, .tooltip = DD_STR("Show the item in the system's file browser"),
		.keys = {UI_MOD_SHIFT | UI_KEY_ENTER}, .tier = UI_AGENT_TIER_LAUNCH
	},
	[IW3_CMD_SLIDESHOW] = {
		.id = IW3_CMD_SLIDESHOW, .text = DD_STR("&Slideshow"), .name = DD_STR("slideshow"),
		.icon = IW3_ICON_SLIDESHOW,
		.tooltip = DD_STR("Show the photos, videos and sounds one after another from the one selected"),
		.keys = {UI_MOD_SHIFT | UI_KEY_SPACE}, .flags = UI_COMMAND_CHECKABLE,
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_SORT] = {
		.id = IW3_CMD_SORT, .text = DD_STR("&Sort by"), .name = DD_STR("sort"),
		.icon = IW3_ICON_SORT, .tooltip = DD_STR("Sort the items"),
		.flags = UI_COMMAND_TEXT, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_SPLIT_COMPARE] = {
		.id = IW3_CMD_SPLIT_COMPARE, .text = DD_STR("&Split compare"), .name = DD_STR("split_compare"),
		.icon = IW3_ICON_COMPARE,
		.tooltip = DD_STR("Overlay the two compared photos behind a draggable vertical divider"),
		.keys = {'C'}, .flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_TASK_ANALYZE] = {
		.id = IW3_CMD_TASK_ANALYZE, .text = DD_STR("Refresh"), .name = DD_STR("task_analyze"),
		.icon = IW3_ICON_REFRESH, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_TASK_CANCEL] = {
		.id = IW3_CMD_TASK_CANCEL, .text = DD_STR("Cancel"), .name = DD_STR("task_cancel"),
		.icon = IW3_ICON_CANCEL, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_TASK_CLOSE] = {
		.id = IW3_CMD_TASK_CLOSE, .text = DD_STR("Close task"), .name = DD_STR("task_close"),
		.icon = IW3_ICON_CLOSE, .tooltip = DD_STR("Close the task and return to browsing"),
		.flags = UI_COMMAND_TEXT, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_TASK_RUN] = {
		.id = IW3_CMD_TASK_RUN, .text = DD_STR("Run"), .name = DD_STR("task_run"),
		.icon = IW3_ICON_PLAY, .flags = UI_COMMAND_TEXT,
		.group = IW3_GROUP_TASK, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_TOGGLE] = {
		.id = IW3_CMD_TOGGLE, .text = DD_STR("Toggle"), .name = DD_STR("toggle"),
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_TOOL_CONFIGURATION] = {
		.id = IW3_CMD_TOOL_CONFIGURATION, .text = DD_STR("&Tool configuration..."),
		.name = DD_STR("tool_configuration"), .icon = IW3_ICON_TOOLS,
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_TOOLS_MENU] = {
		.id = IW3_CMD_TOOLS_MENU, .text = DD_STR("Tools"), .name = DD_STR("tools_menu"),
		.icon = IW3_ICON_TOOLS, .tooltip = DD_STR("Tools for the selected items"),
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_UNDO] = {
		.id = IW3_CMD_UNDO, .text = DD_STR("&Undo"), .name = DD_STR("undo"),
		.icon = IW3_ICON_UNDO,
		.tooltip = DD_STR("Undo the current photo draft or the last completed file task"),
		.keys = {UI_MOD_CTRL | 'Z', UI_MOD_META | 'Z'}, .tier = UI_AGENT_TIER_WRITE
	},
	[IW3_CMD_VERBOSE_METADATA] = {
		.id = IW3_CMD_VERBOSE_METADATA, .text = DD_STR("Verbose &metadata"), .name = DD_STR("verbose_metadata"),
		.icon = IW3_ICON_INFO,
		.tooltip = DD_STR("Show or hide stream details and raw EXIF, XMP, IPTC and ICC blocks"),
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_VIEW_DETAILS] = {
		.id = IW3_CMD_VIEW_DETAILS, .text = DD_STR("&Details"), .name = DD_STR("view_details"),
		.icon = IW3_ICON_DETAILS, .tooltip = DD_STR("Details"),
		.keys = {'K', UI_MOD_SHIFT | 'K'}, .flags = UI_COMMAND_CHECKABLE,
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_VIEW_THUMBNAILS] = {
		.id = IW3_CMD_VIEW_THUMBNAILS, .text = DD_STR("&Thumbnails"), .name = DD_STR("view_thumbnails"),
		.icon = IW3_ICON_THUMBNAILS, .tooltip = DD_STR("Thumbnails"),
		.flags = UI_COMMAND_CHECKABLE, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_ZOOM_IN] = {
		.id = IW3_CMD_ZOOM_IN, .text = DD_STR("Zoom &in"), .name = DD_STR("zoom_in"),
		.icon = IW3_ICON_ZOOM_IN, .keys = {UI_MOD_CTRL | UI_KEY_ADD},
		.tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_ZOOM_LEVEL] = {
		.id = IW3_CMD_ZOOM_LEVEL, .text = DD_STR("100%"), .name = DD_STR("zoom_level"),
		.tooltip = DD_STR("Fit the picture, or show it at its actual size"),
		.keys = {UI_MOD_CTRL | '0', 'Z'}, .tier = UI_AGENT_TIER_READ
	},
	[IW3_CMD_ZOOM_OUT] = {
		.id = IW3_CMD_ZOOM_OUT, .text = DD_STR("Zoom &out"), .name = DD_STR("zoom_out"),
		.icon = IW3_ICON_ZOOM_OUT, .keys = {UI_MOD_CTRL | UI_KEY_SUBTRACT},
		.tier = UI_AGENT_TIER_READ
	},
};

/* ---- Menus --------------------------------------------------------------------------------------------------- */

static const ui_menu_entry menu_edit_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CUT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_COPY},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PASTE},
};

static const ui_menu_entry menu_zoom_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_OUT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_LEVEL},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_IN},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FULLSCREEN},
};

static const ui_menu_entry menu_organize_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_OPEN_WITH},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SHOW_IN_FOLDER},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_COPY_TO_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_MOVE_TO_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_RENAME},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_DELETE},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SELECT_ALL},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SELECT_INVERT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SELECT_NOTHING},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_UNDO},
};

static const ui_menu_entry menu_settings_entries[] = {
	{.kind = UI_MENU_HEADING, .text = DD_STR("Theme")},
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_THEME},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_HEADING, .text = DD_STR("Layout")},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FOLDER_TREE},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_MODE_BAR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_VERBOSE_METADATA},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FULLSCREEN_PROPERTIES},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FULLSCREEN_THUMBNAILS},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_OTHER_SCREEN},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_VIEW_DETAILS},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_VIEW_THUMBNAILS},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FIT},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_SORT, .text = DD_STR("Sort by")},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PHOTOS_ONLY},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FILTER_VIDEOS},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FILTER_AUDIO},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_OPTIONS},
};

static const ui_menu_entry menu_help_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_HELP},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_TOOL_CONFIGURATION},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_NEW_VERSION},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CHECK_FOR_UPDATES},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ABOUT},
};

static const ui_menu_entry menu_main_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_OPEN_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_OPEN_FILE},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FORWARD},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PARENT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_REFRESH},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FAVORITE},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_HEADING, .text = DD_STR("Edit")},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CUT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_COPY},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PASTE},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_HEADING, .text = DD_STR("Zoom")},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_OUT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_LEVEL},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_IN},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FULLSCREEN},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PLAY},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SLIDESHOW},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_MUTE},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_EDIT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CONVERT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_BATCH_RENAME},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_TOOLS, .text = DD_STR("Tools")},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_ORGANIZE, .text = DD_STR("O&rganize")},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_SETTINGS, .text = DD_STR("&Settings")},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_OPEN_WITH, .text = DD_STR("Open with")},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_PLAYBACK, .text = DD_STR("Playback options")},
	{.kind = UI_MENU_SUBMENU, .menu = IW3_MENU_HELP, .text = DD_STR("&Help")},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_EXIT},
};

static const ui_menu_entry menu_tools_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_EDIT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CONVERT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_BATCH_RENAME},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ROTATE_LEFT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ROTATE_RIGHT},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PIN},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SPLIT_COMPARE},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_VERBOSE_METADATA},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_COPY_TO_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_MOVE_TO_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_RENAME},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_DELETE},
};

static const ui_menu_entry menu_items_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_OPEN_WITH},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SHOW_IN_FOLDER},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_EDIT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CONVERT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_BATCH_RENAME},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ROTATE_LEFT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ROTATE_RIGHT},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_COPY_TO_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_MOVE_TO_FOLDER},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_CUT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_COPY},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_PASTE},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_RENAME},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_DELETE},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SELECT_ALL},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SELECT_INVERT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_SELECT_NOTHING},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_UNDO},
};

static const ui_menu_entry menu_sort_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_SORT},
};

static const ui_menu_entry menu_playback_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_PLAYBACK},
};

static const ui_menu_entry menu_open_with_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_OPEN_WITH},
};

static const ui_menu_entry menu_commands_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_COMMANDS},
};

static const ui_menu_entry menu_mode_overflow_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_MODE_OVERFLOW},
};

static const ui_menu_entry menu_mode_context_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_MODE_CONTEXT},
};

static const ui_menu_entry menu_task_more_entries[] = {
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_TASK_MORE},
};

static const ui_menu_entry menu_zoom_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_FIT},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_LEVEL},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_IN},
	{.kind = UI_MENU_COMMAND, .command = IW3_CMD_ZOOM_OUT},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_DYNAMIC, .command = IW3_DYN_MENU_ZOOM},
};

static const ui_menu menus_table[] = {
	{.id = IW3_MENU_MAIN, .text = DD_STR("Settings and more"),
	 .entries = menu_main_entries, .entry_count = (uint32_t)(sizeof menu_main_entries / sizeof menu_main_entries[0])},
	{.id = IW3_MENU_ITEMS, .text = DD_STR("Items"),
	 .entries = menu_items_entries, .entry_count = (uint32_t)(sizeof menu_items_entries / sizeof menu_items_entries[0])},
	{.id = IW3_MENU_SORT, .text = DD_STR("&Sort by"),
	 .entries = menu_sort_entries, .entry_count = (uint32_t)(sizeof menu_sort_entries / sizeof menu_sort_entries[0])},
	{.id = IW3_MENU_PLAYBACK, .text = DD_STR("Playback Options"),
	 .entries = menu_playback_entries, .entry_count = (uint32_t)(sizeof menu_playback_entries / sizeof menu_playback_entries[0])},
	{.id = IW3_MENU_TOOLS, .text = DD_STR("Tools"),
	 .entries = menu_tools_entries, .entry_count = (uint32_t)(sizeof menu_tools_entries / sizeof menu_tools_entries[0])},
	{.id = IW3_MENU_ORGANIZE, .text = DD_STR("O&rganize"),
	 .entries = menu_organize_entries, .entry_count = (uint32_t)(sizeof menu_organize_entries / sizeof menu_organize_entries[0])},
	{.id = IW3_MENU_SETTINGS, .text = DD_STR("&Settings"),
	 .entries = menu_settings_entries, .entry_count = (uint32_t)(sizeof menu_settings_entries / sizeof menu_settings_entries[0])},
	{.id = IW3_MENU_HELP, .text = DD_STR("&Help"),
	 .entries = menu_help_entries, .entry_count = (uint32_t)(sizeof menu_help_entries / sizeof menu_help_entries[0])},
	{.id = IW3_MENU_COMMANDS, .text = DD_STR("Commands"),
	 .entries = menu_commands_entries, .entry_count = (uint32_t)(sizeof menu_commands_entries / sizeof menu_commands_entries[0])},
	{.id = IW3_MENU_OPEN_WITH, .text = DD_STR("Open with"),
	 .entries = menu_open_with_entries, .entry_count = (uint32_t)(sizeof menu_open_with_entries / sizeof menu_open_with_entries[0])},
	{.id = IW3_MENU_EDIT_ROW, .text = DD_STR("Edit"),
	 .entries = menu_edit_row_entries, .entry_count = (uint32_t)(sizeof menu_edit_row_entries / sizeof menu_edit_row_entries[0])},
	{.id = IW3_MENU_ZOOM_ROW, .text = DD_STR("Zoom"),
	 .entries = menu_zoom_row_entries, .entry_count = (uint32_t)(sizeof menu_zoom_row_entries / sizeof menu_zoom_row_entries[0])},
	{.id = IW3_MENU_MODE_OVERFLOW, .text = DD_STR("More"),
	 .entries = menu_mode_overflow_entries, .entry_count = (uint32_t)(sizeof menu_mode_overflow_entries / sizeof menu_mode_overflow_entries[0])},
	{.id = IW3_MENU_MODE_CONTEXT, .text = DD_STR("Shortcut"),
	 .entries = menu_mode_context_entries, .entry_count = (uint32_t)(sizeof menu_mode_context_entries / sizeof menu_mode_context_entries[0])},
	{.id = IW3_MENU_TASK_MORE, .text = DD_STR("More task actions"),
	 .entries = menu_task_more_entries, .entry_count = 1},
	{.id = IW3_MENU_ZOOM, .text = DD_STR("Zoom"),
	 .entries = menu_zoom_entries, .entry_count = (uint32_t)(sizeof menu_zoom_entries / sizeof menu_zoom_entries[0])},
};

static ui_app_def app_def = {
	.name = DD_STR("ImageWalker 3.0"),
	.command_count = IW3_COMMAND_COUNT,
	.commands = cmd_table,
	.command_states = cmd_states,
	.menus = menus_table,
	.menu_count = (uint32_t)(sizeof menus_table / sizeof menus_table[0]),
};
// clang-format on

const ui_app_def* iw3_ui_app(void)
{
	app_def.theme = iw3_theme_current();
	return &app_def;
}

/* ---- State helpers and accessors ----------------------------------------------------------------------------- */

static void set_cmd_enable(iw3_command id, bool enable)
{
	if (enable)
	{
		cmd_states[id] &= (uint8_t)(~UI_COMMAND_DISABLED);
	}
	else
	{
		cmd_states[id] |= UI_COMMAND_DISABLED;
	}
}

static void set_cmd_checked(iw3_command id, bool checked)
{
	if (checked)
	{
		cmd_states[id] |= UI_COMMAND_CHECKED;
	}
	else
	{
		cmd_states[id] &= (uint8_t)(~UI_COMMAND_CHECKED);
	}
}

static void set_cmd_visible(iw3_command id, bool visible)
{
	if (visible)
	{
		cmd_states[id] &= (uint8_t)(~UI_COMMAND_HIDDEN);
	}
	else
	{
		cmd_states[id] |= UI_COMMAND_HIDDEN;
	}
}

static void set_cmd_why(iw3_command id, dd_string reason)
{
	iw3_text_copy(dd_slice_of(cmd_disabled_reasons[id], sizeof cmd_disabled_reasons[id]), reason);
}

static void set_cmd_toolbar_text(iw3_command id, dd_string text)
{
	iw3_text_copy(dd_slice_of(cmd_toolbar_text[id], sizeof cmd_toolbar_text[id]), text);
	cmd_has_toolbar_text[id] = true;
}

bool iw3_command_enabled(iw3_command id)
{
	if (id == IW3_CMD_NONE || (uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return false;
	}
	return (cmd_states[id] & UI_COMMAND_DISABLED) == 0;
}

bool iw3_command_checked(iw3_command id)
{
	if (id == IW3_CMD_NONE || (uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return false;
	}
	return (cmd_states[id] & UI_COMMAND_CHECKED) != 0;
}

bool iw3_command_visible(iw3_command id)
{
	if (id == IW3_CMD_NONE || (uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return false;
	}
	return (cmd_states[id] & UI_COMMAND_HIDDEN) == 0;
}

dd_string iw3_command_name(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return iw3_string_empty();
	}
	return cmd_table[id].name;
}

dd_string iw3_command_text(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return iw3_string_empty();
	}
	if (id == IW3_CMD_TASK_RUN && cmd_has_toolbar_text[id])
	{
		return iw3_text_of(dd_view_u8_make((const uint8_t*)cmd_toolbar_text[id], sizeof cmd_toolbar_text[id]));
	}
	return cmd_table[id].text;
}

dd_string iw3_command_toolbar_text(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return iw3_string_empty();
	}
	if (cmd_has_toolbar_text[id])
	{
		return iw3_text_of(dd_view_u8_make((const uint8_t*)cmd_toolbar_text[id], sizeof cmd_toolbar_text[id]));
	}
	return cmd_table[id].text;
}

dd_string iw3_command_disabled_reason(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT || iw3_command_enabled(id))
	{
		return iw3_string_empty();
	}
	return iw3_text_of(dd_view_u8_make((const uint8_t*)cmd_disabled_reasons[id], sizeof cmd_disabled_reasons[id]));
}

uint32_t iw3_command_icon(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return 0;
	}
	if (cmd_icons[id] != 0)
	{
		return cmd_icons[id];
	}
	return cmd_table[id].icon;
}

uint32_t iw3_command_flags(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return 0;
	}
	return cmd_table[id].flags;
}

iw3_command iw3_command_from_name(dd_string name)
{
	if (name.len == 0)
	{
		return IW3_CMD_NONE;
	}
	for (uint32_t i = 1; i < IW3_COMMAND_COUNT; i++)
	{
		if (dd_string_eq(cmd_table[i].name, name))
		{
			return (iw3_command)i;
		}
	}
	return IW3_CMD_NONE;
}

uint32_t iw3_command_group_of(iw3_command id)
{
	if ((uint32_t)id >= (uint32_t)IW3_COMMAND_COUNT)
	{
		return 0;
	}
	return cmd_table[id].group;
}

void iw3_commands_set_track_list(iw3_command_list commands)
{
	track_commands_len = 0;
	if (commands.p == NULL || commands.len == 0)
	{
		return;
	}
	const size_t n = commands.len < IW3_MAX_TRACK_COMMANDS ? commands.len : IW3_MAX_TRACK_COMMANDS;
	for (size_t i = 0; i < n; i++)
	{
		track_commands_buf[track_commands_len++] = commands.p[i];
	}
}

iw3_icon iw3_commands_sound_icon(void)
{
	const iw3_av_player* p = iw3_app_player();
	if (p == NULL)
	{
		return IW3_ICON_VOLUME;
	}
	const iw3_playback_options opts = iw3_av_player_playback_options(p);
	if (opts.muted || opts.volume == 0)
	{
		return IW3_ICON_MUTE;
	}
	if (opts.volume <= 25)
	{
		return IW3_ICON_VOLUME_LOWEST;
	}
	if (opts.volume <= 50)
	{
		return IW3_ICON_VOLUME_LOW;
	}
	return IW3_ICON_VOLUME;
}

/* ---- State evaluation ---------------------------------------------------------------------------------------- */

void iw3_commands_update_state(void)
{
	const iw3_app_state* app = iw3_app_state_get();
	const bool task = iw3_frame_task_active();
	const bool busy = app->file_operation_active;
	const bool browsing = !task && !busy;
	const bool has_folder = app->folder.len > 0;
	const size_t sel_count = task ? 0 : iw3_view_items_selection_count();
	const bool has_sel = sel_count > 0;
	const bool can_zoom = !task && iw3_view_items_can_zoom();
	const dd_string cur_path = iw3_view_items_path();
	const bool has_cur_path = cur_path.len > 0;

	const bool detached = iw3_frame_has_window_test_host();
	const uint32_t clip_fmts = detached ? 0 : pf_clipboard_formats();
	const bool has_clip = (clip_fmts & (PF_CLIP_FILES | PF_CLIP_IMAGE | PF_CLIP_PNG)) != 0;

	const dd_string close_task_msg = iw3_cs("Close the task first");
	const dd_string close_task_items_msg = iw3_cs("Close the task to work with the items");

	/* Default all commands to enabled, unchecked, visible, no reason */
	for (uint32_t i = 1; i < IW3_COMMAND_COUNT; i++)
	{
		set_cmd_enable((iw3_command)i, true);
		set_cmd_checked((iw3_command)i, false);
		set_cmd_visible((iw3_command)i, true);
		cmd_disabled_reasons[i][0] = '\0';
		cmd_has_toolbar_text[i] = false;
		cmd_icons[i] = 0;
	}

	/* File */
	set_cmd_enable(IW3_CMD_MENU, !task);
	set_cmd_why(IW3_CMD_MENU, close_task_msg);
	set_cmd_enable(IW3_CMD_EXIT, browsing && !app->fullscreen && !app->checking_for_updates);
	set_cmd_why(IW3_CMD_EXIT, task              ? close_task_msg
	                          : app->fullscreen ? iw3_cs("Leave fullscreen first")
	                                            : iw3_cs("Wait for the current operation to finish"));
	set_cmd_enable(IW3_CMD_OPEN_FILE, browsing);
	set_cmd_why(IW3_CMD_OPEN_FILE, close_task_msg);
	set_cmd_enable(IW3_CMD_OPEN_FOLDER, browsing);
	set_cmd_why(IW3_CMD_OPEN_FOLDER, close_task_msg);
	set_cmd_enable(IW3_CMD_OPEN_WITH, browsing && has_sel);
	set_cmd_why(IW3_CMD_OPEN_WITH, task ? close_task_items_msg : iw3_cs("Select files to open"));
	set_cmd_enable(IW3_CMD_OPEN_WITH_MENU, browsing && has_sel);
	set_cmd_why(IW3_CMD_OPEN_WITH_MENU, task ? close_task_items_msg : iw3_cs("Select files to open"));
	set_cmd_enable(IW3_CMD_SHOW_IN_FOLDER, browsing && has_sel);
	set_cmd_why(IW3_CMD_SHOW_IN_FOLDER, task ? close_task_items_msg : iw3_cs("Select an item to show"));
	set_cmd_enable(IW3_CMD_COPY_TO_FOLDER, browsing && has_sel);
	set_cmd_why(IW3_CMD_COPY_TO_FOLDER, task ? close_task_items_msg : iw3_cs("Select the items to copy"));
	set_cmd_enable(IW3_CMD_MOVE_TO_FOLDER, browsing && has_sel);
	set_cmd_why(IW3_CMD_MOVE_TO_FOLDER, task ? close_task_items_msg : iw3_cs("Select the items to move"));

	/* Edit */
	set_cmd_enable(IW3_CMD_UNDO, iw3_frame_can_undo_last_action());
	set_cmd_why(IW3_CMD_UNDO, iw3_cs("There is nothing to undo"));
	set_cmd_enable(IW3_CMD_COPY, (browsing && has_sel) || (!task && iw3_view_items_text_selected()));
	set_cmd_why(IW3_CMD_COPY, task ? close_task_items_msg : iw3_cs("Select the items to copy"));
	set_cmd_enable(IW3_CMD_CUT, browsing && has_sel);
	set_cmd_why(IW3_CMD_CUT, task ? close_task_items_msg : iw3_cs("Select the items to cut"));
	set_cmd_enable(IW3_CMD_PASTE, browsing && has_folder && has_clip);
	set_cmd_why(IW3_CMD_PASTE,
	            task ? iw3_cs("Close the task to paste into the folder")
	                 : (!has_folder ? iw3_cs("Open a folder to paste into") : iw3_cs("Copy files or a picture first")));
	set_cmd_enable(IW3_CMD_SELECT_ALL,
	               (!task && iw3_view_items_text_has_keyboard()) || (!task && has_folder && !app->fullscreen));
	set_cmd_why(IW3_CMD_SELECT_ALL, iw3_cs("There is nothing to select here"));
	set_cmd_enable(IW3_CMD_SELECT_INVERT, browsing && iw3_view_state_instance()->listing.order.count != 0);
	set_cmd_why(IW3_CMD_SELECT_INVERT, iw3_cs("There are no items to invert here"));
	set_cmd_enable(IW3_CMD_SELECT_NOTHING, browsing && (has_sel || iw3_view_state_instance()->focus_key != 0));
	set_cmd_why(IW3_CMD_SELECT_NOTHING, iw3_cs("There is no selection or item focus to clear"));
	set_cmd_enable(IW3_CMD_RENAME, browsing && has_sel);
	set_cmd_why(IW3_CMD_RENAME, task ? close_task_items_msg : iw3_cs("Select one or more items to rename"));
	iw3_items_sync_rename_capability();
	set_cmd_enable(IW3_CMD_DELETE, browsing && has_sel);
	set_cmd_why(IW3_CMD_DELETE, task ? close_task_items_msg : iw3_cs("Select the items to delete"));

	/* Navigation */
	set_cmd_enable(IW3_CMD_BACK, browsing && iw3_history_state_can_go_back(&app->history));
	set_cmd_why(IW3_CMD_BACK, task ? close_task_msg : iw3_cs("There is no folder to go back to"));
	set_cmd_enable(IW3_CMD_FORWARD, browsing && iw3_history_state_can_go_forward(&app->history));
	set_cmd_why(IW3_CMD_FORWARD, task ? close_task_msg : iw3_cs("There is no folder to go forward to"));

	const dd_string parent_str = has_folder ? sys_path_folder(app->folder) : iw3_string_empty();
	const bool has_parent = has_folder && parent_str.len > 0 && !dd_string_eq(parent_str, app->folder);
	set_cmd_enable(IW3_CMD_PARENT, browsing && has_parent);
	set_cmd_why(IW3_CMD_PARENT, task ? close_task_msg : iw3_cs("This folder has no parent"));
	set_cmd_enable(IW3_CMD_REFRESH, browsing && has_folder);
	set_cmd_why(IW3_CMD_REFRESH, task ? close_task_msg : iw3_cs("Open a folder first"));

	const bool is_place = has_folder && iw3_frame_is_place_folder(app->folder);
	const bool is_pinned = has_folder && iw3_frame_is_pinned_folder(app->folder);
	const bool is_fav = has_folder && iw3_frame_is_favorite_folder(app->folder);
	const bool can_add_fav = iw3_frame_can_add_favorite_folder();
	set_cmd_enable(IW3_CMD_FAVORITE, browsing && has_folder && !is_place && (is_pinned || can_add_fav));
	cmd_icons[IW3_CMD_FAVORITE] = is_fav ? IW3_ICON_STAR_FILLED : IW3_ICON_STAR;
	set_cmd_why(IW3_CMD_FAVORITE,
	            task ? close_task_msg
	                 : (!has_folder
	                        ? iw3_cs("Open a folder first")
	                        : (is_place ? iw3_cs("This folder is already on the side bar")
	                                    : (!can_add_fav ? iw3_cs("Remove a favorite folder before adding another")
	                                                    : iw3_cs("Wait for the current operation to finish")))));

	/* View & Media */
	set_cmd_enable(IW3_CMD_FULLSCREEN, browsing);
	set_cmd_checked(IW3_CMD_FULLSCREEN, app->fullscreen);
	set_cmd_why(IW3_CMD_FULLSCREEN, close_task_msg);

	set_cmd_enable(IW3_CMD_PLAY, !task && (iw3_view_items_can_play_media() || iw3_view_items_slideshow()));
	set_cmd_why(IW3_CMD_PLAY, iw3_cs("Select a video or a sound to play"));

	set_cmd_enable(IW3_CMD_SLIDESHOW, browsing && (iw3_view_items_slideshow() || iw3_view_items_can_slideshow()));
	set_cmd_checked(IW3_CMD_SLIDESHOW, iw3_view_items_slideshow());
	set_cmd_why(IW3_CMD_SLIDESHOW, iw3_cs("There are no photos, videos or sounds to show"));

	set_cmd_enable(IW3_CMD_MUTE, !task && iw3_view_items_can_play_media());
	set_cmd_checked(IW3_CMD_MUTE, iw3_view_items_muted());
	set_cmd_why(IW3_CMD_MUTE, iw3_cs("Select a video or a sound to hear"));

	set_cmd_checked(IW3_CMD_PLAYBACK_VOLUME0, iw3_view_items_playback()->muted);

	set_cmd_enable(IW3_CMD_VERBOSE_METADATA, browsing);
	set_cmd_checked(IW3_CMD_VERBOSE_METADATA, app->verbose_metadata);

	const iw3_view_state* viewer = iw3_view_state_instance();
	set_cmd_enable(IW3_CMD_PIN, !task && (viewer->pin_item_key != 0 || viewer->focus_key != 0));
	set_cmd_checked(IW3_CMD_PIN, iw3_view_items_pinned_path().len > 0);
	set_cmd_why(IW3_CMD_PIN, task ? close_task_items_msg : iw3_cs("Select an item to pin"));

	set_cmd_enable(IW3_CMD_SPLIT_COMPARE, !task && iw3_view_items_can_split_compare());
	set_cmd_checked(IW3_CMD_SPLIT_COMPARE, iw3_view_items_split_compare());
	set_cmd_why(IW3_CMD_SPLIT_COMPARE, task ? close_task_items_msg : iw3_cs("Show two items to compare"));

	const bool can_rotate = browsing && has_cur_path && iw3_is_editable_image(cur_path);
	const dd_string rotate_why = task ? close_task_items_msg : iw3_cs("Select an editable photo to rotate");
	set_cmd_enable(IW3_CMD_ROTATE_LEFT, can_rotate);
	set_cmd_enable(IW3_CMD_ROTATE_RIGHT, can_rotate);
	set_cmd_why(IW3_CMD_ROTATE_LEFT, rotate_why);
	set_cmd_why(IW3_CMD_ROTATE_RIGHT, rotate_why);

	const dd_string zoom_blocked = task ? iw3_cs("Close the task to zoom") : iw3_cs("Show a photo to zoom it");
	set_cmd_enable(IW3_CMD_FIT, can_zoom);
	set_cmd_checked(IW3_CMD_FIT, iw3_view_items_fit());
	set_cmd_why(IW3_CMD_FIT, zoom_blocked);
	set_cmd_enable(IW3_CMD_ZOOM_IN, can_zoom);
	set_cmd_why(IW3_CMD_ZOOM_IN, zoom_blocked);
	set_cmd_enable(IW3_CMD_ZOOM_OUT, can_zoom);
	set_cmd_why(IW3_CMD_ZOOM_OUT, zoom_blocked);
	set_cmd_enable(IW3_CMD_ZOOM_LEVEL, can_zoom);
	set_cmd_why(IW3_CMD_ZOOM_LEVEL, zoom_blocked);
	set_cmd_enable(IW3_CMD_MENU_ZOOM, can_zoom);
	set_cmd_why(IW3_CMD_MENU_ZOOM, zoom_blocked);
	{
		char zbuf[32];
		const int32_t pct = can_zoom ? iw3_view_items_zoom_percent() : 100;
		snprintf(zbuf, sizeof zbuf, "%d%%", (int)pct);
		set_cmd_toolbar_text(IW3_CMD_ZOOM_LEVEL, iw3_cs(zbuf));
	}

	set_cmd_enable(IW3_CMD_FOLDER_TREE, browsing);
	set_cmd_checked(IW3_CMD_FOLDER_TREE, app->show_tree);
	set_cmd_why(IW3_CMD_FOLDER_TREE, close_task_msg);

	set_cmd_checked(IW3_CMD_MODE_BAR, app->show_mode_bar);

	set_cmd_enable(IW3_CMD_VIEW_DETAILS, browsing);
	set_cmd_checked(IW3_CMD_VIEW_DETAILS, app->detail_kinds == IW3_ALL_DETAIL_KINDS);
	set_cmd_why(IW3_CMD_VIEW_DETAILS, close_task_msg);

	set_cmd_enable(IW3_CMD_VIEW_THUMBNAILS, browsing);
	set_cmd_checked(IW3_CMD_VIEW_THUMBNAILS, app->detail_kinds == 0);
	set_cmd_why(IW3_CMD_VIEW_THUMBNAILS, close_task_msg);

	pf_monitor monitors[16];
	size_t mon_count = 0;
	if (!detached)
	{
		(void)pf_monitors((pf_monitor_slice){monitors, 16}, &mon_count);
	}
	set_cmd_visible(IW3_CMD_OTHER_SCREEN, mon_count > 1);
	set_cmd_enable(IW3_CMD_OTHER_SCREEN, mon_count > 1);
	set_cmd_why(IW3_CMD_OTHER_SCREEN, iw3_cs("Connect another screen first"));
	set_cmd_checked(IW3_CMD_OTHER_SCREEN, app->show_other_screen);

	set_cmd_checked(IW3_CMD_FULLSCREEN_PROPERTIES, iw3_view_items_properties_visible());
	set_cmd_checked(IW3_CMD_FULLSCREEN_THUMBNAILS, iw3_view_items_thumbnail_selector_visible());

	set_cmd_enable(IW3_CMD_TOOLS_MENU, browsing);
	set_cmd_why(IW3_CMD_TOOLS_MENU, close_task_msg);

	/* Filters & Sort */
	set_cmd_enable(IW3_CMD_PHOTOS_ONLY, browsing);
	set_cmd_checked(IW3_CMD_PHOTOS_ONLY, app->collection.photos_only);
	set_cmd_why(IW3_CMD_PHOTOS_ONLY, close_task_msg);
	{
		char buf[64];
		snprintf(buf, sizeof buf, "%zu photos", app->collection.photo_count);
		set_cmd_toolbar_text(IW3_CMD_PHOTOS_ONLY, iw3_cs(buf));
	}

	set_cmd_enable(IW3_CMD_FILTER_VIDEOS, browsing);
	set_cmd_checked(IW3_CMD_FILTER_VIDEOS, app->collection.videos_only);
	set_cmd_visible(IW3_CMD_FILTER_VIDEOS, app->collection.video_count > 0 || app->collection.videos_only);
	set_cmd_why(IW3_CMD_FILTER_VIDEOS, close_task_msg);
	{
		char buf[64];
		snprintf(buf, sizeof buf, "%zu videos", app->collection.video_count);
		set_cmd_toolbar_text(IW3_CMD_FILTER_VIDEOS, iw3_cs(buf));
	}

	set_cmd_enable(IW3_CMD_FILTER_AUDIO, browsing);
	set_cmd_checked(IW3_CMD_FILTER_AUDIO, app->collection.audio_only);
	set_cmd_visible(IW3_CMD_FILTER_AUDIO, app->collection.audio_count > 0 || app->collection.audio_only);
	set_cmd_why(IW3_CMD_FILTER_AUDIO, close_task_msg);
	{
		char buf[64];
		snprintf(buf, sizeof buf, "%zu audio", app->collection.audio_count);
		set_cmd_toolbar_text(IW3_CMD_FILTER_AUDIO, iw3_cs(buf));
	}

	set_cmd_enable(IW3_CMD_SORT, browsing);
	{
		dd_string s = iw3_cs("By name");
		switch (app->collection.sort_field)
		{
		case IW3_SORT_NAME: s = iw3_cs("By name"); break;
		case IW3_SORT_MODIFIED: s = iw3_cs("By date"); break;
		case IW3_SORT_TYPE: s = iw3_cs("By type"); break;
		case IW3_SORT_SIZE: s = iw3_cs("By size"); break;
		case IW3_SORT_DURATION: s = iw3_cs("By duration"); break;
		case IW3_SORT_DIMENSIONS: s = iw3_cs("By dimensions"); break;
		}
		set_cmd_toolbar_text(IW3_CMD_SORT, s);
	}

	/* Tasks */
	set_cmd_enable(IW3_CMD_EDIT, browsing && iw3_frame_editable_item().len > 0);
	set_cmd_why(IW3_CMD_EDIT, iw3_cs("Select a photo, video or audio file to edit"));
	set_cmd_enable(IW3_CMD_CONVERT, browsing && iw3_frame_has_photo_selection());
	set_cmd_why(IW3_CMD_CONVERT, iw3_cs("Select photos to convert"));
	set_cmd_enable(IW3_CMD_BATCH_RENAME, browsing && has_sel);
	set_cmd_why(IW3_CMD_BATCH_RENAME, iw3_cs("Select the items to rename"));

	set_cmd_visible(IW3_CMD_TASK_CLOSE, task);
	{
		const iw3_task_ops* const tops = iw3_task_ops_for_view(app->active_view);
		if (tops != NULL)
		{
			const bool task_busy = tops->busy != NULL && tops->busy();
			const bool can_run = tops->can_run != NULL && tops->can_run();
			char reason_buf[IW3_LINE_CAP];
			dd_string reason = iw3_string_empty();
			if (!can_run && tops->block_reason != NULL)
			{
				reason = tops->block_reason(dd_slice_of(reason_buf, sizeof reason_buf));
			}
			set_cmd_enable(IW3_CMD_TASK_ANALYZE, !task_busy);
			set_cmd_why(IW3_CMD_TASK_ANALYZE, iw3_cs("Wait for the current operation to finish"));
			set_cmd_enable(IW3_CMD_TASK_RUN, can_run);
			set_cmd_why(IW3_CMD_TASK_RUN,
			            reason.len > 0 ? reason : iw3_cs("Review the plan and resolve any issues before running"));
			set_cmd_enable(IW3_CMD_TASK_CANCEL, task_busy);
			set_cmd_why(IW3_CMD_TASK_CANCEL, iw3_cs("There is no operation to cancel"));
		}
		else
		{
			set_cmd_enable(IW3_CMD_TASK_ANALYZE, task);
			set_cmd_enable(IW3_CMD_TASK_RUN, task);
			set_cmd_enable(IW3_CMD_TASK_CANCEL, task);
		}
	}
	if (app->active_view == IW3_VIEW_TYPE_CONVERT)
	{
		set_cmd_toolbar_text(IW3_CMD_TASK_RUN, iw3_cs("Convert"));
	}
	else if (app->active_view == IW3_VIEW_TYPE_RENAME)
	{
		set_cmd_toolbar_text(IW3_CMD_TASK_RUN, iw3_cs("Create copies"));
	}

	/* Edit's own commands: enabled only while Edit is open, as its queries allow. */
	{
		static const iw3_command edit_cmds[] = {
			IW3_CMD_EDIT_COMPARE, IW3_CMD_EDIT_PREVIEW,   IW3_CMD_EDIT_REDO,          IW3_CMD_EDIT_SAVE,
			IW3_CMD_EDIT_SAVE_AS, IW3_CMD_EDIT_SAVE_NEXT, IW3_CMD_EDIT_SAVE_PREVIOUS, IW3_CMD_EDIT_UNDO,
		};
		const bool edit = edit_view_active();
		const bool photo_edit = app->active_view == IW3_VIEW_TYPE_EDIT;
		set_cmd_visible(IW3_CMD_EDIT_SAVE_CLOSE, photo_edit);
		set_cmd_enable(IW3_CMD_EDIT_SAVE_CLOSE, photo_edit && iw3_edit_view_can_save());
		set_cmd_why(IW3_CMD_EDIT_SAVE_CLOSE, !photo_edit ? iw3_cs("Open a photo in Edit first")
		                                     : iw3_edit_view_is_saving() || iw3_edit_view_is_loading()
		                                         ? iw3_cs("Wait for the photo to load or the save to finish")
		                                         : iw3_cs("There are no changes to save"));
		for (size_t i = 0; i < sizeof edit_cmds / sizeof edit_cmds[0]; i++)
		{
			set_cmd_enable(edit_cmds[i], false);
			set_cmd_why(edit_cmds[i], iw3_cs("Open a photo, video or sound in Edit first"));
		}
		if (edit)
		{
			const dd_string busy_why = iw3_cs("Wait for the photo to load or the save to finish");
			set_cmd_enable(IW3_CMD_EDIT_UNDO, iw3_edit_view_can_undo());
			set_cmd_why(IW3_CMD_EDIT_UNDO, iw3_cs("There is nothing to undo"));
			set_cmd_enable(IW3_CMD_EDIT_REDO, iw3_edit_view_can_redo());
			set_cmd_why(IW3_CMD_EDIT_REDO, iw3_cs("There is nothing to redo"));
			set_cmd_enable(IW3_CMD_EDIT_COMPARE, iw3_edit_view_can_view());
			set_cmd_checked(IW3_CMD_EDIT_COMPARE, iw3_edit_view_comparing());
			set_cmd_why(IW3_CMD_EDIT_COMPARE, busy_why);
			set_cmd_enable(IW3_CMD_EDIT_PREVIEW, iw3_edit_view_can_view());
			set_cmd_checked(IW3_CMD_EDIT_PREVIEW, iw3_edit_view_previewing());
			set_cmd_why(IW3_CMD_EDIT_PREVIEW, busy_why);
			const bool can_step = iw3_edit_view_can_step();
			const dd_string step_why = iw3_edit_view_is_saving() || iw3_edit_view_is_loading()
			                               ? busy_why
			                               : iw3_cs("Edit opened one photo: there is no other to step to");
			set_cmd_enable(IW3_CMD_EDIT_SAVE_NEXT, can_step);
			set_cmd_why(IW3_CMD_EDIT_SAVE_NEXT, step_why);
			set_cmd_enable(IW3_CMD_EDIT_SAVE_PREVIOUS, can_step);
			set_cmd_why(IW3_CMD_EDIT_SAVE_PREVIOUS, step_why);
			set_cmd_enable(IW3_CMD_EDIT_SAVE_AS, iw3_edit_view_can_save_as());
			set_cmd_why(IW3_CMD_EDIT_SAVE_AS, busy_why);
			set_cmd_enable(IW3_CMD_EDIT_SAVE, iw3_edit_view_can_save());
			set_cmd_why(IW3_CMD_EDIT_SAVE, iw3_edit_view_is_saving() || iw3_edit_view_is_loading()
			                                   ? busy_why
			                                   : iw3_cs("There are no changes to save"));
			set_cmd_enable(IW3_CMD_TASK_CANCEL, iw3_edit_view_can_cancel_save());
			set_cmd_why(IW3_CMD_TASK_CANCEL, iw3_cs("There is no save to cancel"));
			set_cmd_enable(IW3_CMD_TASK_ANALYZE, false);
			set_cmd_enable(IW3_CMD_TASK_RUN, false);
			set_cmd_enable(IW3_CMD_PLAY, iw3_edit_view_can_play());
			set_cmd_why(IW3_CMD_PLAY, iw3_cs("Open a video or a sound to play"));
			set_cmd_enable(IW3_CMD_MUTE, iw3_edit_view_can_mute());
			set_cmd_checked(IW3_CMD_MUTE, iw3_edit_view_can_mute() && iw3_edit_view_muted());
			set_cmd_why(IW3_CMD_MUTE, iw3_cs("Open a video or a sound to hear"));
		}
	}

	/* Updates */
	set_cmd_visible(IW3_CMD_NEW_VERSION, iw3_frame_new_version_available());
	set_cmd_enable(IW3_CMD_NEW_VERSION, browsing && !app->checking_for_updates);
	set_cmd_why(IW3_CMD_NEW_VERSION, iw3_cs("Wait for the current operation to finish"));
	set_cmd_enable(IW3_CMD_CHECK_FOR_UPDATES, !app->checking_for_updates && !busy);
	set_cmd_why(IW3_CMD_CHECK_FOR_UPDATES, iw3_cs("Wait for the current operation to finish"));

	ui_window* w = iw3_frame_window();
	if (w != NULL)
	{
		ui_commands_changed(w);
	}
}

/* ---- Dynamic menus ------------------------------------------------------------------------------------------- */

static void add_command_list_choices(ui_reply* reply, const uint32_t* ids, size_t count)
{
	for (size_t i = 0; i < count; i++)
	{
		const uint32_t cmd = ids[i];
		if (cmd == 0)
		{
			ui_choice sep = {.flags = UI_CHOICE_SEPARATOR};
			(void)ui_reply_choice(reply, &sep);
			continue;
		}
		if (cmd >= IW3_COMMAND_COUNT || !iw3_command_visible((iw3_command)cmd))
		{
			continue;
		}
		ui_choice c = {
			.text = iw3_command_text((iw3_command)cmd),
			.icon = iw3_command_icon((iw3_command)cmd),
			.command = cmd,
			.flags = (uint32_t)((iw3_command_checked((iw3_command)cmd) ? UI_CHOICE_CHECKED : 0u) |
		                        (!iw3_command_enabled((iw3_command)cmd) ? UI_CHOICE_DISABLED : 0u)),
		};
		(void)ui_reply_choice(reply, &c);
	}
}

bool iw3_commands_query_menu(uint32_t section, uint64_t item, ui_reply* reply)
{
	(void)item;
	const iw3_app_state* app = iw3_app_state_get();

	switch (section)
	{
	case IW3_DYN_MENU_COMMANDS: add_command_list_choices(reply, track_commands_buf, track_commands_len); return true;

	case IW3_DYN_MENU_SORT:
	{
		static const struct
		{
			iw3_sort_field field;
			const char* text;
		} sorts[] = {
			{IW3_SORT_NAME, "&Name"}, {IW3_SORT_MODIFIED, "Date &modified"}, {IW3_SORT_TYPE, "&Type"},
			{IW3_SORT_SIZE, "&Size"}, {IW3_SORT_DIMENSIONS, "&Dimensions"},  {IW3_SORT_DURATION, "Duration"},
		};
		for (size_t i = 0; i < sizeof sorts / sizeof sorts[0]; i++)
		{
			ui_choice c = {
				.text = iw3_cs(sorts[i].text),
				.item = (uint64_t)sorts[i].field + 1u,
				.flags = app->collection.sort_field == sorts[i].field ? UI_CHOICE_CHECKED : 0u,
			};
			(void)ui_reply_choice(reply, &c);
		}
		return true;
	}

	case IW3_DYN_MENU_THEME:
	{
		static const struct
		{
			iw3_appearance app;
			uint32_t icon;
			const char* text;
		} themes[] = {
			{IW3_APPEARANCE_SYSTEM, IW3_ICON_THEME_SYSTEM, "&System"},
			{IW3_APPEARANCE_LIGHT, IW3_ICON_THEME_LIGHT, "&Light"},
			{IW3_APPEARANCE_DARK, IW3_ICON_THEME_DARK, "&Dark"},
		};
		const iw3_appearance cur = iw3_theme_choice();
		for (size_t i = 0; i < sizeof themes / sizeof themes[0]; i++)
		{
			ui_choice c = {
				.text = iw3_cs(themes[i].text),
				.icon = themes[i].icon,
				.item = (uint64_t)themes[i].app + 1u,
				.flags = cur == themes[i].app ? UI_CHOICE_CHECKED : 0u,
			};
			(void)ui_reply_choice(reply, &c);
		}
		return true;
	}

	case IW3_DYN_MENU_PLAYBACK:
	{
		const iw3_playback_options opts = *iw3_view_items_playback();
		static const struct
		{
			int32_t vol;
			uint32_t icon;
			const char* text;
		} vols[] = {
			{200, IW3_ICON_VOLUME, "Volume 200%"},      {100, IW3_ICON_VOLUME, "Volume 100%"},
			{75, IW3_ICON_VOLUME, "Volume 75%"},        {50, IW3_ICON_VOLUME_LOW, "Volume 50%"},
			{25, IW3_ICON_VOLUME_LOWEST, "Volume 25%"},
		};
		for (size_t i = 0; i < sizeof vols / sizeof vols[0]; i++)
		{
			ui_choice c = {
				.text = iw3_cs(vols[i].text),
				.icon = vols[i].icon,
				.command = IW3_CMD_PLAYBACK_MENU,
				.item = (uint64_t)vols[i].vol + 1u,
				.flags = (!opts.muted && opts.volume == vols[i].vol) ? UI_CHOICE_CHECKED : 0u,
			};
			(void)ui_reply_choice(reply, &c);
		}
		ui_choice mute_c = {
			.text = iw3_cs("Mute"),
			.icon = IW3_ICON_MUTE,
			.command = IW3_CMD_PLAYBACK_VOLUME0,
			.flags = opts.muted ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &mute_c);
		ui_choice sep1 = {.flags = UI_CHOICE_SEPARATOR};
		(void)ui_reply_choice(reply, &sep1);

		ui_choice ap = {
			.text = iw3_cs("Autoplay selected media"),
			.icon = IW3_ICON_PLAY,
			.command = IW3_CMD_PLAYBACK_MENU,
			.item = 1001u,
			.flags = opts.auto_play ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &ap);
		ui_choice aa = {
			.text = iw3_cs("Continue with the next item"),
			.icon = IW3_ICON_NEXT_ITEM,
			.command = IW3_CMD_PLAYBACK_MENU,
			.item = 1002u,
			.flags = opts.auto_advance ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &aa);
		ui_choice res = {
			.text = iw3_cs("Resume playing media from last position"),
			.command = IW3_CMD_PLAYBACK_MENU,
			.item = 1003u,
			.flags = opts.resume ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &res);

		ui_choice sep2 = {.flags = UI_CHOICE_SEPARATOR};
		(void)ui_reply_choice(reply, &sep2);

		ui_choice r_all = {
			.text = iw3_cs("Repeat play all media items"),
			.icon = IW3_ICON_REPEAT_ALL,
			.command = IW3_CMD_PLAYBACK_MENU,
			.item = 1010u,
			.flags = opts.repeat == IW3_REPEAT_ALL ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &r_all);
		ui_choice r_one = {
			.text = iw3_cs("Repeat play one item"),
			.icon = IW3_ICON_REPEAT_ONE,
			.command = IW3_CMD_PLAYBACK_MENU,
			.item = 1011u,
			.flags = opts.repeat == IW3_REPEAT_ONE ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &r_one);
		ui_choice r_none = {
			.text = iw3_cs("Don't repeat"),
			.icon = IW3_ICON_REPEAT_NONE,
			.command = IW3_CMD_PLAYBACK_MENU,
			.item = 1012u,
			.flags = opts.repeat == IW3_REPEAT_NONE ? UI_CHOICE_CHECKED : 0u,
		};
		(void)ui_reply_choice(reply, &r_none);

		pf_audio_device devs[16];
		size_t dev_count = 0;
		if (pf_audio_devices((pf_audio_device_slice){devs, 16}, &dev_count) == DD_OK && dev_count > 0)
		{
			ui_choice sep3 = {.flags = UI_CHOICE_SEPARATOR};
			(void)ui_reply_choice(reply, &sep3);
			ui_choice hdr = {.text = iw3_cs("Audio output"), .flags = UI_CHOICE_HEADING};
			(void)ui_reply_choice(reply, &hdr);
			for (size_t i = 0; i < dev_count && i < 16; i++)
			{
				ui_choice d = {
					.text = dd_string_cstr(devs[i].name),
					.command = IW3_CMD_PLAYBACK_MENU,
					.item = 2000u + (uint64_t)i,
					.flags = devs[i].current ? UI_CHOICE_CHECKED : 0u,
				};
				(void)ui_reply_choice(reply, &d);
			}
		}
		const iw3_playback_status* status = iw3_view_items_playback_status();
		if (status == NULL)
		{
			return true;
		}
		const iw3_stream_kind kinds[] = {IW3_STREAM_VIDEO, IW3_STREAM_AUDIO, IW3_STREAM_SUBTITLE};
		const char* const titles[] = {"Video tracks", "Audio tracks", "Subtitles"};
		for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; ++k)
		{
			size_t count = 0;
			bool selected = false;
			for (size_t i = 0; i < status->stream_count; ++i)
			{
				if (status->streams[i].kind == kinds[k])
				{
					++count;
					selected |= status->streams[i].selected;
				}
			}
			const bool subtitle = kinds[k] == IW3_STREAM_SUBTITLE;
			if (count < (subtitle ? 1u : 2u))
			{
				continue;
			}
			const ui_choice sep = {.flags = UI_CHOICE_SEPARATOR};
			const ui_choice heading = {.text = iw3_cs(titles[k]), .flags = UI_CHOICE_HEADING};
			(void)ui_reply_choice(reply, &sep);
			(void)ui_reply_choice(reply, &heading);
			if (subtitle)
			{
				const ui_choice off = {
					.text = DD_STR("Off"),
					.command = IW3_CMD_PLAYBACK_MENU,
					.item = 4096u,
					.flags = !selected ? UI_CHOICE_CHECKED : 0u,
				};
				(void)ui_reply_choice(reply, &off);
			}
			for (size_t i = 0; i < status->stream_count; ++i)
			{
				const iw3_playable_stream* stream = &status->streams[i];
				if (stream->kind == kinds[k])
				{
					const ui_choice row = {
						.text = iw3_cs(stream->name),
						.command = IW3_CMD_PLAYBACK_MENU,
						.item = 4097u + (uint64_t)stream->index,
						.flags = stream->selected ? UI_CHOICE_CHECKED : 0u,
					};
					(void)ui_reply_choice(reply, &row);
				}
			}
		}
		return true;
	}

	case IW3_DYN_MENU_OPEN_WITH:
	{
		ui_choice ow = {
			.text = iw3_command_text(IW3_CMD_OPEN_WITH),
			.icon = IW3_ICON_OPEN_WITH,
			.command = IW3_CMD_OPEN_WITH,
			.flags = !iw3_command_enabled(IW3_CMD_OPEN_WITH) ? UI_CHOICE_DISABLED : 0u,
		};
		(void)ui_reply_choice(reply, &ow);
		return true;
	}

	case IW3_DYN_MENU_ZOOM:
	{
		static const int32_t ladder[] = {25, 50, 75, 100, 150, 200, 300, 400};
		const bool can_zoom = !iw3_frame_task_active() && iw3_view_items_can_zoom();
		const int32_t current = can_zoom ? iw3_view_items_zoom_percent() : 0;
		for (size_t i = 0; i < sizeof ladder / sizeof ladder[0]; i++)
		{
			char text[32];
			(void)snprintf(text, sizeof text, "%d%%", (int)ladder[i]);
			ui_choice c = {
				.text = iw3_cs(text),
				.command = IW3_CMD_MENU_ZOOM,
				.item = (uint64_t)ladder[i],
				.flags = (uint32_t)((current == ladder[i] ? UI_CHOICE_CHECKED : 0u) |
			                        (!can_zoom ? UI_CHOICE_DISABLED : 0u)),
			};
			(void)ui_reply_choice(reply, &c);
		}
		return true;
	}

	default: return false;
	}
}

bool iw3_commands_query_why(iw3_command id, ui_reply* reply)
{
	const dd_string reason = iw3_command_disabled_reason(id);
	if (reason.len == 0)
	{
		return false;
	}
	(void)ui_reply_text(reply, reason);
	return true;
}

bool iw3_commands_run_dynamic(uint32_t section, uint64_t item)
{
	iw3_app_state* app = iw3_app_state_get();

	switch (section)
	{
	case IW3_DYN_MENU_SORT:
		if (item >= 1 && item <= 6)
		{
			iw3_frame_set_sort_field((iw3_sort_field)(item - 1));
			return true;
		}
		return false;

	case IW3_DYN_MENU_THEME:
		if (item >= 1 && item <= 3)
		{
			iw3_frame_set_appearance((iw3_appearance)(item - 1));
			return true;
		}
		return false;

	case IW3_DYN_MENU_PLAYBACK:
	{
		if (item >= 4096u && item - 4096u <= (uint64_t)INT32_MAX)
		{
			return iw3_view_items_select_playback_stream((int32_t)(item - 4096u) - 1);
		}
		iw3_playback_options opts = *iw3_view_items_playback();
		if (item >= 1 && item <= 201)
		{
			opts.volume = (int32_t)(item - 1);
			opts.muted = false;
		}
		else if (item == 1001u)
		{
			opts.auto_play = !opts.auto_play;
		}
		else if (item == 1002u)
		{
			opts.auto_advance = !opts.auto_advance;
		}
		else if (item == 1003u)
		{
			opts.resume = !opts.resume;
		}
		else if (item == 1010u)
		{
			opts.repeat = IW3_REPEAT_ALL;
		}
		else if (item == 1011u)
		{
			opts.repeat = IW3_REPEAT_ONE;
		}
		else if (item == 1012u)
		{
			opts.repeat = IW3_REPEAT_NONE;
		}
		else if (item >= 2000u && item < 2016u)
		{
			pf_audio_device devs[16];
			size_t dev_count = 0;
			if (pf_audio_devices((pf_audio_device_slice){devs, 16}, &dev_count) == DD_OK &&
			    (size_t)(item - 2000u) < dev_count)
			{
				iw3_text_copy(dd_slice_of(opts.audio_output, sizeof opts.audio_output),
				              dd_string_cstr(devs[item - 2000u].id));
			}
		}
		else
		{
			return false;
		}
		iw3_view_items_set_playback(iw3_view_state_instance(), &opts);
		if (app->player != NULL)
		{
			iw3_av_player_set_playback_options(app->player, &opts);
		}
		iw3_commands_update_state();
		return true;
	}

	case IW3_DYN_MENU_ZOOM:
		if (item == 0 || item > 6400u || !iw3_view_items_can_zoom())
		{
			return false;
		}
		iw3_view_items_zoom_scale(iw3_view_state_instance(), (double)item / 100.0);
		iw3_commands_update_state();
		return true;

	default: return false;
	}
}

/* ---- Command execution --------------------------------------------------------------------------------------- */

bool iw3_commands_run(iw3_command id, uint64_t item)
{
	iw3_app_state* app = iw3_app_state_get();
	if (id == IW3_CMD_PLAYBACK_MENU && item != 0)
	{
		return iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, item);
	}

	/* Edit's bar and keys: each function checks its own state, as a command can arrive disabled from an agent. */
	if (edit_view_active())
	{
		switch ((uint32_t)id)
		{
		case IW3_CMD_EDIT_UNDO: iw3_edit_view_undo(); return true;
		case IW3_CMD_EDIT_REDO: iw3_edit_view_redo(); return true;
		case IW3_CMD_EDIT_COMPARE: iw3_edit_view_toggle_compare(); return true;
		case IW3_CMD_EDIT_PREVIEW: iw3_edit_view_toggle_preview(); return true;
		case IW3_CMD_EDIT_SAVE: iw3_edit_view_save_current(); return true;
		case IW3_CMD_EDIT_SAVE_CLOSE: iw3_edit_view_save_and_close(); return true;
		case IW3_CMD_EDIT_SAVE_AS: iw3_edit_view_save_as(); return true;
		case IW3_CMD_EDIT_SAVE_NEXT: iw3_edit_view_save_and_next(true); return true;
		case IW3_CMD_EDIT_SAVE_PREVIOUS: iw3_edit_view_save_and_next(false); return true;
		case IW3_CMD_TASK_CANCEL: iw3_edit_view_cancel_save(); return true;
		case IW3_CMD_TASK_ANALYZE:
		case IW3_CMD_TASK_RUN: return false;
		case IW3_CMD_PLAY: iw3_edit_view_toggle_play(); return true;
		case IW3_CMD_MUTE: iw3_edit_view_toggle_mute(); return true;
		default: break;
		}
	}

	switch (id)
	{
	case IW3_CMD_NONE: return false;

	case IW3_CMD_ABOUT: iw3_frame_show_about(); return true;

	case IW3_CMD_BACK: iw3_frame_navigate_history(-1); return true;

	case IW3_CMD_FORWARD: iw3_frame_navigate_history(1); return true;

	case IW3_CMD_PARENT:
		if (app->folder.len > 0)
		{
			const dd_string parent = sys_path_folder(app->folder);
			if (parent.len > 0 && !dd_string_eq(parent, app->folder))
			{
				if (!iw3_frame_open_folder(parent, true, true, iw3_string_empty()))
				{
					iw3_frame_show_error(iw3_cs("ImageWalker 3.0"), iw3_cs("The parent folder could not be opened."));
				}
			}
		}
		return true;

	case IW3_CMD_REFRESH:
		if (app->folder.len > 0)
		{
			if (iw3_frame_open_folder(app->folder, false, true, iw3_string_empty()))
			{
				iw3_view_items_invalidate_all_files(iw3_view_state_instance());
			}
		}
		return true;

	case IW3_CMD_BATCH_RENAME: iw3_frame_open_rename_task(); return true;

	case IW3_CMD_CONVERT: iw3_frame_open_convert_task(); return true;

	case IW3_CMD_EDIT: iw3_frame_open_edit_task(); return true;

	case IW3_CMD_CHECK_FOR_UPDATES:
	case IW3_CMD_NEW_VERSION: iw3_frame_show_update_dialog(); return true;

	case IW3_CMD_COPY: iw3_frame_copy_selected(false); return true;

	case IW3_CMD_CUT: iw3_frame_copy_selected(true); return true;

	case IW3_CMD_PASTE: iw3_frame_paste_files(); return true;

	case IW3_CMD_COPY_TO_FOLDER: iw3_frame_copy_or_move_to_folder(false); return true;

	case IW3_CMD_MOVE_TO_FOLDER: iw3_frame_copy_or_move_to_folder(true); return true;

	case IW3_CMD_DELETE: iw3_frame_delete_selected(); return true;

	case IW3_CMD_RENAME: iw3_frame_rename_selected(); return true;

	case IW3_CMD_EXIT: iw3_frame_request_exit(); return true;

	case IW3_CMD_FAVORITE: iw3_frame_toggle_favorite_folder(); return true;

	case IW3_CMD_FILTER_AUDIO:
		iw3_collection_state_set_audio_only(&app->collection, !app->collection.audio_only);
		iw3_frame_apply_collection_view();
		return true;

	case IW3_CMD_FILTER_VIDEOS:
		iw3_collection_state_set_videos_only(&app->collection, !app->collection.videos_only);
		iw3_frame_apply_collection_view();
		return true;

	case IW3_CMD_PHOTOS_ONLY:
		iw3_collection_state_set_photos_only(&app->collection, !app->collection.photos_only);
		iw3_frame_apply_collection_view();
		return true;

	case IW3_CMD_FIT:
		iw3_view_items_set_fit(iw3_view_state_instance(), true);
		iw3_commands_update_state();
		return true;

	case IW3_CMD_ZOOM_IN:
		iw3_view_items_zoom(iw3_view_state_instance(), 1.25);
		iw3_commands_update_state();
		return true;

	case IW3_CMD_ZOOM_OUT:
		iw3_view_items_zoom(iw3_view_state_instance(), 0.8);
		iw3_commands_update_state();
		return true;

	case IW3_CMD_ZOOM_LEVEL:
		if (iw3_view_items_fit())
		{
			iw3_view_items_zoom_to_actual_size(iw3_view_state_instance());
		}
		else
		{
			iw3_view_items_set_fit(iw3_view_state_instance(), true);
		}
		iw3_commands_update_state();
		return true;

	case IW3_CMD_MENU_ZOOM:
		if (item == 0)
		{
			ui_view* status = iw3_toolbar_status_view();
			if (status != NULL && ui_view_shown(status))
			{
				(void)ui_menu_show(status, IW3_MENU_ZOOM, IW3_STATUS_FIT, 0, (ld_pointf){0});
				return true;
			}
			return false;
		}
		return iw3_commands_run_dynamic(IW3_DYN_MENU_ZOOM, item);

	case IW3_CMD_FOLDER_TREE: iw3_frame_show_folder_tree(!app->show_tree); return true;

	case IW3_CMD_MODE_BAR: iw3_frame_show_mode_bar(!app->show_mode_bar); return true;

	case IW3_CMD_FULLSCREEN: iw3_frame_toggle_full_screen(); return true;

	case IW3_CMD_FULLSCREEN_PROPERTIES:
		iw3_view_items_set_properties_visible(iw3_view_state_instance(), !iw3_view_items_properties_visible());
		iw3_commands_update_state();
		return true;

	case IW3_CMD_FULLSCREEN_THUMBNAILS:
		iw3_view_items_set_thumbnail_selector_visible(!iw3_view_items_thumbnail_selector_visible());
		iw3_commands_update_state();
		return true;

	case IW3_CMD_HELP: (void)iw3_help_show(NULL); return true;

	case IW3_CMD_MENU: iw3_frame_show_main_menu(); return true;

	case IW3_CMD_PLAYBACK_MENU: return iw3_view_items_show_playback_menu();

	case IW3_CMD_MUTE:
		iw3_view_items_toggle_mute(iw3_view_state_instance());
		iw3_commands_update_state();
		return true;

	case IW3_CMD_PLAYBACK_VOLUME0:
	{
		iw3_playback_options opts = *iw3_view_items_playback();
		opts.muted = !opts.muted;
		iw3_view_items_set_playback(iw3_view_state_instance(), &opts);
		if (app->player != NULL)
		{
			iw3_av_player_set_playback_options(app->player, &opts);
		}
		iw3_commands_update_state();
	}
		return true;

	case IW3_CMD_OPEN_FILE: iw3_frame_open_file_picker(); return true;

	case IW3_CMD_OPEN_FOLDER: iw3_frame_open_folder_picker(); return true;

	case IW3_CMD_OPEN_WITH: iw3_frame_open_with_chooser(); return true;

	case IW3_CMD_OPEN_WITH_MENU: iw3_frame_show_open_with_menu(NULL, (ld_pointf){0}); return true;

	case IW3_CMD_OPTIONS: iw3_frame_show_options(); return true;

	case IW3_CMD_OTHER_SCREEN: iw3_frame_toggle_other_screen(); return true;

	case IW3_CMD_PIN:
	{
		iw3_view_state* viewer = iw3_view_state_instance();
		if (viewer->pin_item_key != 0)
		{
			iw3_view_items_clear_pin(viewer);
		}
		else
		{
			const iw3_item* focused = iw3_listing_find(&viewer->listing, viewer->focus_key);
			if (focused != NULL)
			{
				iw3_view_items_toggle_pin(viewer, focused->path);
			}
		}
		iw3_commands_update_state();
		return true;
	}

	case IW3_CMD_SPLIT_COMPARE:
		iw3_view_items_toggle_split_compare(iw3_view_state_instance());
		iw3_commands_update_state();
		return true;

	case IW3_CMD_PLAY:
		iw3_view_items_play_pause(iw3_view_state_instance());
		iw3_commands_update_state();
		return true;

	case IW3_CMD_SLIDESHOW:
		iw3_view_items_set_slideshow(iw3_view_state_instance(), !iw3_view_items_slideshow());
		iw3_commands_update_state();
		return true;

	case IW3_CMD_ROTATE_LEFT:
		if (iw3_view_items_path().len > 0)
		{
			iw3_frame_rotate_photo(iw3_view_items_path(), false);
		}
		return true;

	case IW3_CMD_ROTATE_RIGHT:
		if (iw3_view_items_path().len > 0)
		{
			iw3_frame_rotate_photo(iw3_view_items_path(), true);
		}
		return true;

	case IW3_CMD_SELECT_ALL:
		if (!iw3_view_items_select_all_text())
		{
			iw3_view_items_select_all(iw3_view_state_instance());
		}
		return true;
	case IW3_CMD_SELECT_INVERT: iw3_view_items_invert_selection(iw3_view_state_instance()); return true;
	case IW3_CMD_SELECT_NOTHING: iw3_view_items_clear_selection(iw3_view_state_instance()); return true;

	case IW3_CMD_SHOW_IN_FOLDER: iw3_frame_show_in_file_browser(); return true;

	case IW3_CMD_TASK_CLOSE: (void)iw3_frame_close_task(); return true;

	case IW3_CMD_TOOL_CONFIGURATION: iw3_frame_show_tool_configuration(); return true;

	case IW3_CMD_UNDO: iw3_frame_undo_last_action(); return true;

	case IW3_CMD_VERBOSE_METADATA: iw3_frame_set_verbose_metadata(!app->verbose_metadata); return true;

	case IW3_CMD_VIEW_DETAILS: iw3_frame_toggle_details((pf_modifiers() & PF_MOD_SHIFT) != 0); return true;

	case IW3_CMD_VIEW_THUMBNAILS: iw3_frame_set_detail_kinds(0); return true;

	/* Edit's commands ran above; outside Edit there is nothing for them to do. */
	case IW3_CMD_EDIT_COMPARE:
	case IW3_CMD_EDIT_PREVIEW:
	case IW3_CMD_EDIT_REDO:
	case IW3_CMD_EDIT_SAVE:
	case IW3_CMD_EDIT_SAVE_CLOSE:
	case IW3_CMD_EDIT_SAVE_AS:
	case IW3_CMD_EDIT_SAVE_NEXT:
	case IW3_CMD_EDIT_SAVE_PREVIOUS:
	case IW3_CMD_EDIT_UNDO: return false;

	case IW3_CMD_SORT:
	{
		ui_view* status = iw3_toolbar_status_view();
		if (status != NULL && ui_view_shown(status))
		{
			(void)ui_menu_show(status, IW3_MENU_SORT, IW3_STATUS_SORT, 0, (ld_pointf){0});
			return true;
		}
		return false;
	}

	case IW3_CMD_TOOLS_MENU:
	{
		ui_view* status = iw3_toolbar_status_view();
		if (status != NULL && ui_view_shown(status))
		{
			(void)ui_menu_show(status, IW3_MENU_TOOLS, IW3_STATUS_TOOLS, 0, (ld_pointf){0});
			return true;
		}
		return false;
	}

	/* The active view's callback runs these. What it does not handle it hands to iw3_frame_common_event, which
	   brings it back here: the second visit declines rather than forwarding again, without end. */
	case IW3_CMD_GUARDED:
	case IW3_CMD_TASK_ANALYZE:
	case IW3_CMD_TASK_CANCEL:
	case IW3_CMD_TASK_RUN:
	{
		static bool forwarding = false;
		const iw3_view_ops* ops = iw3_frame_view_ops(iw3_frame_active_view());
		if (forwarding || ops == NULL || ops->fn == NULL || ops->view == NULL)
		{
			return false;
		}
		ui_event ev = {0};
		ev.type = UI_EV_COMMAND;
		ev.id = (uint32_t)id;
		ev.via = UI_VIA_AGENT;
		forwarding = true;
		const bool done = ops->fn(NULL, ops->view(), &ev, NULL) == UI_DONE;
		forwarding = false;
		return done;
	}
	case IW3_CMD_TOGGLE: return false;
	}

	return false;
}
