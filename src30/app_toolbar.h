// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Title/navigation bar and status bar views (MainWindow.cpp). Owns their static ui_def
// definitions, blocks, callbacks, and sync from iw3_app_state and the active view's iw3_view_bars.

#ifndef IW3_APP_TOOLBAR_H
#define IW3_APP_TOOLBAR_H

#include "app_command_ids.h"
#include "iw3_base.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Control IDs in the title bar view. */
typedef enum iw3_title_control_id
{
	IW3_TITLE_BAR = 1,
	IW3_TITLE_NEW_VERSION,
	IW3_TITLE_BACK,
	IW3_TITLE_FORWARD,
	IW3_TITLE_PARENT,
	IW3_TITLE_REFRESH,
	IW3_TITLE_TASK_CLOSE,
	IW3_TITLE_VIEW_TITLE,
	IW3_TITLE_ADDRESS,
	IW3_TITLE_FAVORITE,
	IW3_TITLE_OPEN_FOLDER,
	IW3_TITLE_MENU,
	IW3_TITLE_MINIMISE,
	IW3_TITLE_MAXIMISE,
	IW3_TITLE_CLOSE = 16
} iw3_title_control_id;

/* Control IDs in the status bar view. */
typedef enum iw3_status_control_id
{
	IW3_STATUS_BAR = 1,
	IW3_STATUS_OTHER_SCREEN,
	IW3_STATUS_OPTIONS,
	IW3_STATUS_PLAYBACK,
	IW3_STATUS_TOOLS,
	IW3_STATUS_OPEN_WITH,
	IW3_STATUS_TEXT,
	IW3_STATUS_PROGRESS,
	IW3_STATUS_ZOOM_OUT,
	IW3_STATUS_FIT,
	IW3_STATUS_ZOOM_IN,
	IW3_STATUS_PHOTOS_ONLY,
	IW3_STATUS_FILTER_VIDEOS,
	IW3_STATUS_FILTER_AUDIO,
	IW3_STATUS_SORT,
	IW3_STATUS_VIEW_DETAILS,
	IW3_STATUS_VIEW_THUMBNAILS,
	IW3_STATUS_ITEM_SIZE,
	IW3_STATUS_TASK_REPEAT,
	IW3_STATUS_TASK_BUTTON,
	IW3_STATUS_EDIT_PREVIEW
} iw3_status_control_id;

/* Returns the title bar's view block (shown in IW3_SLOT_TITLE). UI thread. */
ui_view* iw3_toolbar_title_view(void);

/* Title bar view callback. UI thread. */
uint32_t iw3_toolbar_title_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

/* Returns the status bar's view block (shown in IW3_SLOT_STATUS). UI thread. */
ui_view* iw3_toolbar_status_view(void);

/* Status bar view callback. UI thread. */
uint32_t iw3_toolbar_status_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

/* Syncs both bars' blocks from iw3_app_state and the active view's iw3_view_bars, then calls ui_update. UI thread. */
void iw3_toolbar_sync(void);
void iw3_toolbar_show_drop_result(dd_string text, dd_string recovery_folder);

/* Focuses the address/breadcrumb bar for typing a path. UI thread. */
void iw3_toolbar_focus_address(void);

/* Reads or writes the address bar text. UI thread. */
dd_string iw3_toolbar_address_text(void);
void iw3_toolbar_set_address_text(dd_string text);

#ifdef __cplusplus
}
#endif

#endif
