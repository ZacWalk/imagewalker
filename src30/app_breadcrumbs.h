// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Declares the title bar's UI_BREADCRUMB state, segment splitting, path editing, and subfolder chevron menu
// helpers.

#ifndef IW3_APP_BREADCRUMBS_H
#define IW3_APP_BREADCRUMBS_H

#include "iw3_base.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_BREADCRUMB_MAX_PARTS = 64,
	IW3_BREADCRUMB_MAX_MENU_ROWS = 200
};

/* State block for a UI_BREADCRUMB control in the title bar. */
typedef struct iw3_breadcrumbs_state
{
	ui_breadcrumb_state breadcrumb;
	char path_buf[IW3_PATH_CAP];
	char undo_buf[IW3_PATH_CAP];
	ui_crumb_item items[IW3_BREADCRUMB_MAX_PARTS];
	dd_string part_paths[IW3_BREADCRUMB_MAX_PARTS];
	dd_string folder; /* interned current folder */
} iw3_breadcrumbs_state;

/* Initializes s to empty. Writes s. UI thread. */
void iw3_breadcrumbs_init(iw3_breadcrumbs_state* s);

/* Splits path into root and component segments, updates s->items and s->path_buf, and calls ui_update on view.
   Writes s, view. UI thread. */
void iw3_breadcrumbs_set_folder(iw3_breadcrumbs_state* s, ui_view* view, uint32_t id, dd_string path);

/* Switches the breadcrumb into path-edit mode and focuses control id. Writes s, view. UI thread. */
void iw3_breadcrumbs_begin_edit(iw3_breadcrumbs_state* s, ui_view* view, uint32_t id);

/* Exits path-edit mode and updates control id. Writes s, view. UI thread. */
void iw3_breadcrumbs_end_edit(iw3_breadcrumbs_state* s, ui_view* view, uint32_t id);

/* Returns the interned full folder path for segment key, or empty string if not found. Reads s. Any thread. */
dd_string iw3_breadcrumbs_path_for_key(const iw3_breadcrumbs_state* s, uint64_t key);

/* Answers UI_Q_MENU for segment item_key by listing its subfolders (up to IW3_BREADCRUMB_MAX_MENU_ROWS). Reads s,
   writes reply. UI thread. */
dd_status iw3_breadcrumbs_fill_menu(const iw3_breadcrumbs_state* s, uint64_t item_key, uint32_t open_command,
                                    ui_reply* reply);

/* Answers UI_Q_COMPLETIONS for a typed path in text. Writes reply. UI thread. */
dd_status iw3_breadcrumbs_fill_completions(dd_string text, ui_reply* reply);

#ifdef __cplusplus
}
#endif

#endif
