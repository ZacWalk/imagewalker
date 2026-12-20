// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Batch Rename task view (IW3_VIEW_TYPE_RENAME). Implements template-based renaming with
// metadata token substitution, sequential numbering, collision handling, sidecar pairing, and
// staging helpers for in-place/direct rename.

#ifndef IW3_VIEW_RENAME_H
#define IW3_VIEW_RENAME_H

#include "app_util.h"
#include "iw3_base.h"
#include "ui_view.h"
#include "view_list.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* View operations table for the Batch Rename task view (IW3_VIEW_TYPE_RENAME). */
extern const iw3_view_ops iw3_view_rename_ops;

/* Agent task_state / task_set operations for Batch Rename. */
extern const iw3_task_ops iw3_view_rename_task_ops;

/* Computes the destination path for a sidecar file ("photo.jpg.xmp" keeps the whole name;
   "photo.xmp" keeps only the stem). Writes into out and returns a view of it, empty when the name or the path would
   not fit. Pure. */
dd_string iw3_rename_sidecar_destination(dd_string sidecar, dd_string source, dd_string destination, dd_slice_u8 out);

/* Triggers analysis of the current targets on IW3_QUEUE_TASK. UI thread. */
void iw3_view_rename_analyze(void);

/* Executes the reviewed Batch Rename plan on IW3_QUEUE_TASK if iw3_view_rename_can_run() is true. UI thread. */
void iw3_view_rename_run(void);

/* Returns true when an analysis is current and iw3_can_rename_items passes. UI thread. */
bool iw3_view_rename_can_run(void);

/* Formats why Run is currently disabled into out (empty if Run is available). Returned view points into out. UI thread. */
dd_string iw3_view_rename_run_blocked_reason(dd_slice_u8 out);

/* Sets a panel control by its label and value (for the agent's task_set). UI thread. */
bool iw3_view_rename_set_control(dd_string label, dd_string value);

/* Test hook called after each file/folder move during direct rename execution. NULL clears it. UI thread. */
void iw3_view_rename_set_after_move_for_test(void (*fn)(dd_string source, dd_string destination));

typedef struct iw3_rename_staging
{
	iw3_array entries;
	iw3_array bundles;
	bool restoration_attempted;
} iw3_rename_staging;

typedef struct iw3_rename_recovery_result
{
	dd_string original;
	dd_string target;
	bool failed;
} iw3_rename_recovery_result;

void iw3_rename_staging_init(iw3_rename_staging* staging);
void iw3_rename_staging_free(iw3_rename_staging* staging);
size_t iw3_rename_staging_pending(const iw3_rename_staging* staging);
bool iw3_rename_staging_stage(iw3_rename_staging* staging, dd_string path);
void iw3_rename_staging_restore(iw3_rename_staging* staging, iw3_array* out_recovered);
void iw3_rename_row(iw3_task_row* row, iw3_rename_staging* staging, iw3_occupied_fn in_plan, void* in_plan_ctx);
void iw3_rename_analyze(dd_view_string sources, dd_string pattern, int32_t start_number, iw3_collision_policy policy,
                        iw3_task_plan* out_plan);
void iw3_rename_direct_plan(dd_string source, dd_string new_name, iw3_task_plan* out_plan);
iw3_task_run_options iw3_rename_run_options(const iw3_task_plan* plan);
bool iw3_view_rename_test_row_style(size_t index, uint32_t* out_icon, uint32_t* out_color);

#ifdef __cplusplus
}
#endif

#endif
