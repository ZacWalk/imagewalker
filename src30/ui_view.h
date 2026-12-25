// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's view contract on libdesktop's views UI: the iw3_view_ops table each view module
// defines, the application's invalidation flags (iw3_view_invalid), what a view declares for the frame's
// title bar, status bar and context menu (iw3_view_bars, iw3_view_menu), shared task-agent state/set
// contracts (iw3_task_ops), and helpers for canvas keyboard parts and scrolling.

#ifndef IW3_UI_VIEW_H
#define IW3_UI_VIEW_H

#include "iw3_base.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/types.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw3_view_state iw3_view_state;

typedef enum iw3_stack_gap
{
	IW3_GAP_NOTE = 4,
	IW3_GAP_COMPACT = 6,
	IW3_GAP_CONTROL = 8,
	IW3_GAP_GROUP = 12
} iw3_stack_gap;

/* What the client slot shows: the browser, or one of the tasks (docs/layout.md). */
typedef enum iw3_view_type
{
	IW3_VIEW_TYPE_NONE = 0,
	IW3_VIEW_TYPE_ITEMS,
	IW3_VIEW_TYPE_MEDIA,
	IW3_VIEW_TYPE_CONVERT,
	IW3_VIEW_TYPE_RENAME,
	IW3_VIEW_TYPE_EDIT,
	IW3_VIEW_TYPE_MEDIA_EDIT,
	IW3_VIEW_TYPE_OPTIONS
} iw3_view_type;

/* ---- Radio groups and bubble delays -------------------------------------------------------------------------- */

enum
{
	/* The sets of radio buttons a panel shows side by side, each checking one of its own: where to scan,
	   what to write and what to do with a name that is taken. */
	IW3_RADIO_GROUP_SCOPE = 1,
	IW3_RADIO_GROUP_FORMAT = 2,
	IW3_RADIO_GROUP_COLLISION = 3,

	/* Hover / bubble delays in milliseconds. */
	IW3_BUBBLE_DELAY_IMMEDIATE_MS = 0,
	IW3_BUBBLE_DELAY_SCROLLBAR_ENTRY_MS = 50,
	IW3_BUBBLE_DELAY_SIDEBAR_ENTRY_MS = 150,
	IW3_BUBBLE_DELAY_HELP_MS = 500
};

static inline bool iw3_bubble_delay_follows_pointer(uint32_t delay_ms)
{
	return delay_ms == IW3_BUBBLE_DELAY_SCROLLBAR_ENTRY_MS || delay_ms == IW3_BUBBLE_DELAY_SIDEBAR_ENTRY_MS;
}

/* ---- View invalidation flags --------------------------------------------------------------------------------- */

typedef enum iw3_view_invalid
{
	IW3_VIEW_INVALID_NONE = 0,
	IW3_VIEW_INVALID_VIEW_LAYOUT = 1 << 1,
	IW3_VIEW_INVALID_GROUP_LAYOUT = 1 << 3,
	IW3_VIEW_INVALID_APP_LAYOUT = 1 << 4,
	IW3_VIEW_INVALID_VIEW_REDRAW = 1 << 5,
	IW3_VIEW_INVALID_ITEM_SCAN = 1 << 6,
	IW3_VIEW_INVALID_MEDIA_ELEMENTS = 1 << 7,
	IW3_VIEW_INVALID_TOOLTIP = 1 << 8,
	IW3_VIEW_INVALID_COMMAND_STATE = 1 << 9,
	IW3_VIEW_INVALID_SIDEBAR = 1 << 10,
	IW3_VIEW_INVALID_ADDRESS = 1 << 13,
	IW3_VIEW_INVALID_CONTROLLER = 1 << 14,
	IW3_VIEW_INVALID_REFRESH_ITEMS = 1 << 16,
	IW3_VIEW_INVALID_FOCUS_ITEM_VISIBLE = 1 << 17,
	IW3_VIEW_INVALID_SCREEN_SAVER = 1 << 18,
	IW3_VIEW_INVALID_OPTIONS_SAVE = 1 << 19,
	IW3_VIEW_INVALID_GROUP_LAYOUT_COMPLETE = 1 << 21,
	IW3_VIEW_INVALID_ANIMATIONS = 1 << 22,
	IW3_VIEW_INVALID_SELECTION_LIST = 1 << 23,
	IW3_VIEW_INVALID_FONT_SIZE = 1 << 24,
	IW3_VIEW_INVALID_IMAGE_COMPARE = 1 << 25,
	IW3_VIEW_INVALID_STATUS = 1 << 26
} iw3_view_invalid;

/* Bit 31 and composite masks kept as uint32_t constants to stay within C17 enum int range. */
static const uint32_t IW3_VIEW_INVALID_SCRUBBER = UINT32_C(0x80000000);

static const uint32_t IW3_VIEW_INVALID_VISUAL_OPTIONS = IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_GROUP_LAYOUT |
                                                        IW3_VIEW_INVALID_APP_LAYOUT | IW3_VIEW_INVALID_OPTIONS_SAVE |
                                                        IW3_VIEW_INVALID_COMMAND_STATE | IW3_VIEW_INVALID_TOOLTIP |
                                                        IW3_VIEW_INVALID_ADDRESS | IW3_VIEW_INVALID_FONT_SIZE |
                                                        IW3_VIEW_INVALID_MEDIA_ELEMENTS;

static const uint32_t IW3_VIEW_INVALID_OPTIONS = IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_GROUP_LAYOUT |
                                                 IW3_VIEW_INVALID_APP_LAYOUT | IW3_VIEW_INVALID_OPTIONS_SAVE |
                                                 IW3_VIEW_INVALID_SIDEBAR | IW3_VIEW_INVALID_COMMAND_STATE |
                                                 IW3_VIEW_INVALID_TOOLTIP | IW3_VIEW_INVALID_REFRESH_ITEMS |
                                                 IW3_VIEW_INVALID_ADDRESS | IW3_VIEW_INVALID_FONT_SIZE;

/* ---- Bars and menus ------------------------------------------------------------------------------------------ */

/* The controls a bar can carry that are not toolbar buttons. The frame owns one of each. */
typedef enum iw3_bar_control
{
	IW3_BAR_CONTROL_NONE = 0,
	IW3_BAR_CONTROL_ITEM_FILTER, /* the box that filters the items by name */
	IW3_BAR_CONTROL_ITEM_SIZE,   /* the thumbnail size slider */
	IW3_BAR_CONTROL_ITEM_TOTALS  /* the item count and size */
} iw3_bar_control;

/* A command, shown as a toolbar button, or one of the frame's own bar controls (one of the two non-zero). */
typedef struct iw3_bar_entry
{
	uint32_t command;
	uint32_t control;
} iw3_bar_entry;

typedef struct iw3_bar_entry_view
{
	const iw3_bar_entry* p;
	size_t len;
} iw3_bar_entry_view;

static inline iw3_bar_entry iw3_bar_cmd(uint32_t command)
{
	iw3_bar_entry e = {command, 0};
	return e;
}

static inline iw3_bar_entry iw3_bar_ctrl(uint32_t control)
{
	iw3_bar_entry e = {0, control};
	return e;
}

enum
{
	IW3_VIEW_BAR_CAP = 16,
	IW3_VIEW_MENU_ROW_CAP = 12,
	IW3_VIEW_MENU_LIST_CAP = 48
};

/* What a view shows in the frame's two bars. */
typedef struct iw3_view_bars
{
	bool navigation;
	iw3_bar_entry top[IW3_VIEW_BAR_CAP];
	uint32_t top_count;
	iw3_bar_entry bottom[IW3_VIEW_BAR_CAP];
	uint32_t bottom_count;
	iw3_bar_entry bottom_leading[IW3_VIEW_BAR_CAP];
	uint32_t bottom_leading_count;
} iw3_view_bars;

/* What a right-click on a view offers: row of icon buttons, then list of IW3_CMD_* ids (0 is a separator). */
typedef struct iw3_view_menu
{
	uint32_t row[IW3_VIEW_MENU_ROW_CAP];
	uint32_t row_count;
	uint32_t list[IW3_VIEW_MENU_LIST_CAP];
	uint32_t list_count;
} iw3_view_menu;

typedef struct iw3_view_progress
{
	int64_t done;
	int64_t total;
	bool shown;
} iw3_view_progress;

/* ---- View operations table ----------------------------------------------------------------------------------- */

/* Each view module defines one const iw3_view_ops table. Every member may be null except type, view and fn. */
typedef struct iw3_view_ops
{
	uint32_t type;          /* iw3_view_type */
	ui_view* (*view)(void); /* the view's block: shown in IW3_SLOT_CLIENT */
	ui_view_fn* fn;         /* its callback */
	void (*activate)(iw3_view_state* s, ld_size extent);
	void (*deactivate)(iw3_view_state* s);
	void (*refresh)(iw3_view_state* s);               /* write the block from the state, then ui_update */
	void (*refresh_from_source)(iw3_view_state* s);   /* null: refresh */
	void (*reload)(iw3_view_state* s);                /* null: nothing */
	void (*update_media_elements)(iw3_view_state* s); /* null: nothing */
	void (*items_changed)(iw3_view_state* s, bool path_changed);
	void (*display_changed)(iw3_view_state* s);
	bool (*can_exit)(iw3_view_state* s);     /* null: true */
	bool (*confirm_exit)(iw3_view_state* s); /* null: can_exit */
	bool (*escape)(iw3_view_state* s);       /* null: false */
	void (*exit)(iw3_view_state* s);
	void (*cancel_operation)(iw3_view_state* s);
	dd_string (*operation_name)(iw3_view_state* s);
	dd_string (*title)(iw3_view_state* s);
	dd_string (*status)(iw3_view_state* s);
	iw3_view_progress (*progress)(iw3_view_state* s);
	bool (*reviewing)(iw3_view_state* s);
	bool (*drop_paths)(iw3_view_state* s, dd_view_string paths, ld_pointf at);
	const iw3_view_bars* (*bars)(iw3_view_state* s);
	const iw3_view_menu* (*context_menu)(iw3_view_state* s, ld_pointf at);
	bool (*key_down)(iw3_view_state* s, uint16_t key, uint16_t mods);
} iw3_view_ops;

/* The bars every task view shows: Close task above, the task's own commands below. Reads bottom. */
iw3_view_bars iw3_task_view_bars(iw3_bar_entry_view bottom);

/* A task view's bars with Back at the start of the top bar. Reads bottom. */
iw3_view_bars iw3_history_view_bars(iw3_bar_entry_view bottom);

/* The menu on the item a view shows, as Items' media pane and the media view show it. Static lifetime. */
const iw3_view_menu* iw3_media_view_menu(void);

/* The menu on what Items' media pane shows about the item beside its picture. Static lifetime. */
const iw3_view_menu* iw3_media_details_menu(void);

/* Builds the default context menu from a view's declared bars: bottom_leading + bottom commands, then separator +
   IW3_CMD_TASK_CLOSE. Reads declared. */
iw3_view_menu iw3_view_default_context_menu(const iw3_view_bars* declared);

/* ---- Task agent interface (used by app_mcp_tools.c for task_state / task_set) ------------------------------- */

typedef struct iw3_task_panel_control
{
	dd_string label;
	dd_string kind; /* "checkbox", "radio", "slider", "choice", "text", "folder", "button", "link", "label" */
	bool enabled;
	bool checked;
	int32_t value;
	int32_t minimum;
	int32_t maximum;
	dd_string text;
	dd_view_string choices;
} iw3_task_panel_control;

typedef struct iw3_task_panel_control_slice
{
	iw3_task_panel_control* p;
	size_t len;
} iw3_task_panel_control_slice;

typedef struct iw3_task_plan_row_info
{
	dd_string source;
	dd_string destination;
	dd_string state; /* "pending", "ready", "blocked", "running", "success", "failed", "skipped", "not_run" */
	dd_string change;
	bool replace;
	dd_string detail;
} iw3_task_plan_row_info;

typedef struct iw3_task_plan_row_info_slice
{
	iw3_task_plan_row_info* p;
	size_t len;
} iw3_task_plan_row_info_slice;

typedef struct iw3_task_plan_counts
{
	size_t total;
	size_t collisions;
	size_t renames;
	size_t skips;
} iw3_task_plan_counts;

/* Per-task operations exposed to the agent's task_state and task_set tools. Every string returned into out or
   scratch lives until the caller restores scratch or the UI thread mutates the task. UI thread. */
typedef struct iw3_task_ops
{
	dd_string (*title)(void);
	dd_string (*status)(void);
	bool (*busy)(void);
	bool (*can_run)(void);
	dd_string (*block_reason)(dd_slice_u8 out);
	size_t (*panel_controls)(iw3_task_panel_control_slice out, dd_arena* scratch);
	size_t (*plan_rows)(size_t offset, iw3_task_plan_row_info_slice out, iw3_task_plan_counts* out_counts,
	                    dd_arena* scratch);
	bool (*set_control)(dd_string label, dd_string value);
} iw3_task_ops;

/* Returns the task operations table for view_type (IW3_VIEW_TYPE_CONVERT, IW3_VIEW_TYPE_RENAME, ...), or NULL if
   view_type is not a task view. Static lifetime. */
const iw3_task_ops* iw3_task_ops_for_view(uint32_t view_type);

/* Compares two control labels case-insensitively, ignoring '&' mnemonic markers. Pure. */
bool iw3_task_label_eq(dd_string a, dd_string b);

/* Parses "true"/"1"/"on"/"yes"/"checked" or "false"/"0"/"off"/"no"/"unchecked" (case-insensitive). Pure. */
bool iw3_task_parse_bool(dd_string value, bool* out);

/* ---- Link menu helpers --------------------------------------------------------------------------------------- */

enum
{
	IW3_LINK_CHOICE_OPEN = 1,
	IW3_LINK_CHOICE_COPY = 2
};

/* Appends "Open link" and "Copy link address" choices to reply for a UI_Q_MENU query. */
dd_status iw3_link_reply_menu(ui_reply* reply);

/* Performs the chosen link action (IW3_LINK_CHOICE_OPEN or IW3_LINK_CHOICE_COPY) on url. UI thread. */
void iw3_link_handle_choice(uint64_t choice_item, dd_string url);

/* ---- Canvas keyboard parts and scroll helpers ---------------------------------------------------------------- */

typedef struct iw3_keyboard_part
{
	uint64_t key;
	ld_rectf bounds; /* in canvas dips */
} iw3_keyboard_part;

typedef struct iw3_keyboard_part_view
{
	const iw3_keyboard_part* p;
	size_t len;
} iw3_keyboard_part_view;

/* Steps from `from` in the direction of `key` (UI_KEY_LEFT/RIGHT/UP/DOWN/HOME/END). Returns new index or -1. Pure. */
int32_t iw3_step_keyboard_part(iw3_keyboard_part_view parts, int32_t from, uint16_t key);

/* Scrolls `scroller` vertically so `bounds` (in content dips) is visible. */
void iw3_scroll_into_view(ui_scroller* scroller, ld_rectf bounds);

#ifdef __cplusplus
}
#endif

#endif
