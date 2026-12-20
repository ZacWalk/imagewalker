// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Dialogs owned by MainWindowFiles.cpp: the Copy/Move folder search dialog, the Open with
// chooser, Rename, Delete confirmation, and the per-item transfer report dialog.

#ifndef IW3_APP_DIALOGS_H
#define IW3_APP_DIALOGS_H

#include "iw3_base.h"
#include "ui_dialog.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef void iw3_folder_pick_fn(void* ctx, bool accepted, dd_string destination, bool open_destination);
typedef void iw3_rename_pick_fn(void* ctx, bool accepted, dd_string new_name);

/* Shows the Copy/Move destination folder search dialog over the main window.
   Calls fn(ctx, accepted, destination, open_destination) on the UI thread when closed. UI thread only. */
void iw3_dialog_folder_search(bool move, dd_view_string selected, uint64_t total_size, iw3_folder_pick_fn* fn,
                              void* ctx);

/* Shows the Open with app or tool chooser dialog for selected files (focused item first). UI thread only. */
void iw3_dialog_open_with_chooser(dd_view_string selected, dd_string focused);

/* Shows the single-item Rename dialog for path. Calls fn(ctx, accepted, new_name) on the UI thread. UI thread only. */
void iw3_dialog_rename(dd_string path, iw3_rename_pick_fn* fn, void* ctx);

/* Shows the Recycle/Trash confirmation dialog for paths. Calls fn(ctx, button) on the UI thread. UI thread only. */
void iw3_dialog_delete_confirm(dd_view_string paths, iw3_dialog_fn* fn, void* ctx);

/* Records a copy/move transfer report for the main window and shows it. UI thread only. */
void iw3_dialog_record_transfer_report(dd_string title, dd_string summary, dd_view_string results);
bool iw3_dialog_has_transfer_report(void);
void iw3_dialog_show_transfer_report(void);

/* Helpers for ranking and recording Open with usage in [OpenWith] settings. UI thread only. */
dd_string iw3_open_with_key(dd_string identity, dd_slice_u8 out);
int32_t iw3_open_with_uses(dd_string key);
void iw3_open_with_record_use(dd_string key);

/* Returns the full path for a folder-search list row key (1-based), or empty if out of range. UI thread only. */
dd_string iw3_folder_search_row_path(uint64_t key);

/* Resets module state (for tests). UI thread only. */
void iw3_app_dialogs_reset(void);

void iw3_app_dialogs_test_views(iw3_dialog_test_view_fn* visit, void* ctx);

/* Show the real chooser callbacks with owned, synthetic inputs and no external actions. */
typedef void iw3_open_with_test_fn(void* ctx, dd_string choice, dd_view_string selected);
ui_view* iw3_dialog_test_folder_search(ui_window* w, dd_view_string candidates, dd_string seed, iw3_folder_pick_fn* fn,
                                       void* ctx);
ui_view* iw3_dialog_test_open_with(ui_window* w, dd_view_string names, iw3_open_with_test_fn* fn, void* ctx);
/* Give a synthetic chooser owned holds on these images and publish them into the test's texture table. */
dd_status iw3_dialog_test_set_previews(ui_view* view, const iw3_image* const* images, size_t count, size_t total,
                                       draw_textures* table);

#ifdef __cplusplus
}
#endif

#endif
