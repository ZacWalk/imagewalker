// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Application command table, menus, state, keys, and handlers. Declares iw3_ui_app()
// for libdesktop's ui_app_def, command lookup/state/execution, and menu/why query helpers.

#ifndef IW3_APP_COMMANDS_H
#define IW3_APP_COMMANDS_H

#include "app_command_ids.h"
#include "app_icons.h"
#include "iw3_base.h"
#include "libdesktop/ui/command.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* A list of IW3_CMD_* ids (0 is a separator), passed to iw3_frame_track_menu. */
typedef struct iw3_command_list
{
	const uint32_t* p;
	size_t len;
} iw3_command_list;

/* Menu ids for ui_app_def.menus and ui_menu_show. */
typedef enum iw3_menu
{
	IW3_MENU_NONE = 0,
	IW3_MENU_MAIN = 1,
	IW3_MENU_ITEMS,
	IW3_MENU_SORT,
	IW3_MENU_PLAYBACK,
	IW3_MENU_TOOLS,
	IW3_MENU_ORGANIZE,
	IW3_MENU_SETTINGS,
	IW3_MENU_HELP,
	IW3_MENU_COMMANDS,
	IW3_MENU_OPEN_WITH,
	IW3_MENU_EDIT_ROW,
	IW3_MENU_ZOOM_ROW,
	IW3_MENU_MODE_OVERFLOW,
	IW3_MENU_MODE_CONTEXT,
	IW3_MENU_TASK_MORE,
	IW3_MENU_ZOOM
} iw3_menu;

/* Dynamic menu section ids passed in ui_menu_entry.command for UI_MENU_DYNAMIC and answered via UI_Q_MENU. */
enum
{
	IW3_DYN_MENU_COMMANDS = 1,
	IW3_DYN_MENU_SORT = 2,
	IW3_DYN_MENU_PLAYBACK = 3,
	IW3_DYN_MENU_OPEN_WITH = 4,
	IW3_DYN_MENU_THEME = 5,
	IW3_DYN_MENU_MODE_OVERFLOW = 6,
	IW3_DYN_MENU_MODE_CONTEXT = 7,
	IW3_DYN_MENU_TASK_MORE,
	IW3_DYN_MENU_ZOOM
};

/* Command group ids for UI_COMMANDS controls. */
enum
{
	IW3_GROUP_NAV1 = 100,
	IW3_GROUP_NAV2 = 101,
	IW3_GROUP_TASK = 102
};

/* Returns the static ui_app_def (commands, states, menus, strings, theme). Valid for the process. UI thread. */
const ui_app_def* iw3_ui_app(void);

/* Runs command id for item (0 for none). Returns true when handled. UI thread. */
bool iw3_commands_run(iw3_command id, uint64_t item);

/* Evaluates every command's enabled/checked/hidden state and disabled reason, writes the state bytes,
   and notifies ui_commands_changed(iw3_frame_window()) when a window is open. UI thread. */
void iw3_commands_update_state(void);

/* Command state and metadata accessors. UI thread. */
bool iw3_command_enabled(iw3_command id);
bool iw3_command_checked(iw3_command id);
bool iw3_command_visible(iw3_command id);
dd_string iw3_command_name(iw3_command id);
dd_string iw3_command_text(iw3_command id);
dd_string iw3_command_toolbar_text(iw3_command id);
dd_string iw3_command_disabled_reason(iw3_command id);
uint32_t iw3_command_icon(iw3_command id);
uint32_t iw3_command_flags(iw3_command id);
iw3_command iw3_command_from_name(dd_string name);
uint32_t iw3_command_group_of(iw3_command id);

/* Answers UI_Q_MENU for dynamic menu sections and UI_Q_WHY for disabled commands. Returns true if answered. UI thread. */
bool iw3_commands_query_menu(uint32_t section, uint64_t item, ui_reply* reply);
bool iw3_commands_query_why(iw3_command id, ui_reply* reply);

/* Stores the command list for IW3_MENU_COMMANDS / IW3_DYN_MENU_COMMANDS (called by iw3_frame_track_menu). UI thread. */
void iw3_commands_set_track_list(iw3_command_list commands);

/* Runs a dynamic menu choice's action when a dynamic UI_CHOICE item is invoked. Returns true if handled. UI thread. */
bool iw3_commands_run_dynamic(uint32_t section, uint64_t item);

/* Toolbar icon helpers. UI thread. */
iw3_icon iw3_commands_sound_icon(void);

#ifdef __cplusplus
}
#endif

#endif
