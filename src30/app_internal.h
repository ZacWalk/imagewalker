// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Internal state shared between app.c (WP10a) and the MainWindowFiles/MainWindowTasks
// modules (WP10b), plus app_commands.c and app_toolbar.c.

#ifndef IW3_APP_INTERNAL_H
#define IW3_APP_INTERNAL_H

#include "app.h"
#include "app_tools.h"
#include "app_undo.h"
#include "app_updates.h"
#include "app_util.h"
#include "model.h"
#include "libdesktop/sys/sync.h"

typedef iw3_place iw3_known_place;

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_MAX_SHORTCUTS = 12,
	IW3_MAX_PLACES = 8,
	IW3_MAX_RECENT_TRANSFER_FOLDERS = 20,
	IW3_TRACK_MENU_MAX = 64,
	IW3_ALL_DETAIL_KINDS = (1u << 6) - 1u
};

enum
{
	IW3_POST_TOKEN_BROWSE_FOLDER = 0x49574252, /* "IWBR" */
	IW3_POST_TOKEN_OPEN_FILE = 0x49574F46,     /* "IWOF" */
	IW3_POST_TOKEN_OPEN_FOLDER = 0x49574F44    /* "IWOD" */
};

/* Views borrow the one selected path from the platform's posted result; empty on cancellation or invalid data. */
dd_string iw3_single_picker_path(dd_view_u8 payload);

typedef void iw3_picker_open_test_fn(void* ctx, dd_string folder, bool add_history, bool synchronize_tree,
                                     dd_string initial_item);
/* Replace only the Open picker result's navigation during detached tests. Clear with NULL. UI thread. */
void iw3_frame_set_picker_open_test_handler(iw3_picker_open_test_fn* fn, void* ctx);

typedef void iw3_window_close_test_fn(void* ctx);
/* Attach a detached window and record permitted closes instead of calling the platform. Clear with NULL. UI thread. */
void iw3_frame_set_window_test_host(ui_window* window, iw3_window_close_test_fn* close, void* ctx);
bool iw3_frame_has_window_test_host(void);

void iw3_frame_rename_path(dd_string source, dd_string new_name);

typedef enum iw3_focus_target
{
	IW3_FOCUS_NONE = 0,
	IW3_FOCUS_CANVAS,
	IW3_FOCUS_TREE
} iw3_focus_target;

typedef struct iw3_app_state
{
	uintptr_t mailbox_view; /* atomic ui_view*: the title view, which hears posts and ticks; 0 while no window */
	iw3_view_type active_view;
	bool window_started;
	bool console_mode;
	bool is_active;
	bool show_bars;

	uint32_t closing;           /* atomic */
	uint32_t invalids;          /* atomic */
	uint32_t invalidate_posted; /* atomic */
	uint32_t completing_events; /* atomic */
	uint32_t events_deferred;   /* atomic */

	/* Startup / session options */
	bool network_allowed;
	bool reports_crashes;
	bool check_for_updates;
	bool send_crash_reports;
	bool first_run_today;
	bool first_run_ever;
	bool update_pending;       /* Daily or interactive request in flight. */
	bool checking_for_updates; /* The user is waiting for its answer. */
	bool file_operation_active;
	int32_t min_show_update_day;
	char available_version[64];
	char profile_folder[IW3_PATH_CAP];
	char initial_path[IW3_PATH_CAP];

	/* Collection & navigation */
	iw3_collection_state collection;
	iw3_history_state history;
	dd_string folder;         /* interned */
	dd_string last_folder;    /* interned */
	uint32_t folder_scan_gen; /* atomic */
	uint32_t dimension_probe_gen;
	uint32_t remembered_scan;

	/* Services */
	struct iw3_av_player* player;
	iw3_tool_table tools;
	iw3_undo_history* undo_history;
	bool undo_enabled;

	/* Shortcuts & places */
	dd_string shortcuts[IW3_MAX_SHORTCUTS + IW3_MAX_PLACES]; /* interned */
	size_t shortcut_count;
	iw3_known_place places[IW3_MAX_PLACES];
	size_t place_count;

	/* Transfer folders & paste format */
	dd_string last_transfer_folder;                                     /* interned */
	dd_string recent_transfer_folders[IW3_MAX_RECENT_TRANSFER_FOLDERS]; /* interned */
	size_t recent_transfer_count;
	bool open_destination_after_transfer;
	iw3_image_save_format paste_image_format;

	/* Layout & visual settings */
	bool show_tree;
	int32_t folder_tree_width;
	bool fit_image;
	bool zoom_mode;
	bool fullscreen;
	bool verbose_metadata;
	int32_t thumbnail_size;
	bool show_mode_bar;
	uint32_t detail_kinds;
	int32_t saved_splitter_pos;
	int32_t edit_tools_width;
	int32_t rename_tools_width;
	int32_t convert_tools_width;

	/* Other screen */
	bool show_other_screen;
	bool other_screen_shown;
	bool other_screen_left;
	ld_rect other_screen_bounds;

	/* Status & progress */
	char status_title[IW3_LINE_CAP];
	char status_text[IW3_MESSAGE_CAP];
	int32_t progress_percent;
	bool scanning;
	bool information_progress_active;

	/* Focus tracking */
	iw3_focus_target last_focus;

	/* Dynamic track_menu command list */
	uint32_t track_menu_ids[IW3_TRACK_MENU_MAX];
	size_t track_menu_count;

	/* Hover command */
	iw3_command hover_command;
	ld_rect hover_command_bounds;
} iw3_app_state;

/* Returns the singleton app state. UI thread (atomic fields safe from any thread). */
iw3_app_state* iw3_app_state_get(void);

typedef iw3_update_check_result iw3_update_fetch(dd_string version, bool has_first_run, bool first_run_ever,
                                                 bool include_environment);
dd_status iw3_frame_queue_update_check(iw3_update_fetch* fetch);

/* Updates status bar text/progress immediately. UI thread. */
void iw3_frame_show_status(void);

/* Updates title/status bars for current view/task state. UI thread. */
void iw3_frame_update_bars(void);

/* Shows an error message box over the main window. UI thread. */
void iw3_frame_show_error(dd_string title, dd_string message);

/* Records a folder in recent transfer folders (deduped, MRU). UI thread. */
void iw3_frame_record_recent_transfer_folder(dd_string folder);

/* Saves/loads mode bar shortcuts. UI thread. */
void iw3_frame_load_shortcuts(void);
void iw3_frame_save_shortcuts(void);

void iw3_frame_presentation_changed(const iw3_image* image, bool is_photo);
void iw3_frame_sync_presentation(iw3_view_state* s);
void iw3_frame_shown_changed(ld_rectf shown, bool has_shown);

#ifdef __cplusplus
}
#endif

#endif
