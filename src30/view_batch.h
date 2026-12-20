// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Convert or Resize task view (IW3_VIEW_TYPE_CONVERT). Originals are kept and new upright
// files carrying the source's colour profile (without EXIF/GPS) are written to a destination folder
// in JPEG, PNG, WebP, JPEG XL, or AVIF.

#ifndef IW3_VIEW_BATCH_H
#define IW3_VIEW_BATCH_H

#include "files.h"
#include "iw3_base.h"
#include "ui_view.h"
#include "view_list.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw3_convert_settings
{
	char destination[IW3_PATH_CAP];
	iw3_image_save_format format;
	int32_t quality;
	bool lossless;
	bool limit_enabled;
	int32_t maximum_dimension;
	iw3_collision_policy policy;
} iw3_convert_settings;

typedef enum iw3_convert_row_state
{
	IW3_CONVERT_ROW_PENDING = 0,
	IW3_CONVERT_ROW_READY,
	IW3_CONVERT_ROW_BLOCKED,
	IW3_CONVERT_ROW_RUNNING,
	IW3_CONVERT_ROW_SUCCESS,
	IW3_CONVERT_ROW_FAILED,
	IW3_CONVERT_ROW_SKIPPED,
	IW3_CONVERT_ROW_NOT_RUN
} iw3_convert_row_state;

typedef struct iw3_convert_row
{
	dd_string source;      /* interned */
	dd_string destination; /* interned */
	iw3_convert_row_state state;
	bool replace;
	int32_t width;
	int32_t height;
	dd_string parent; /* interned resolved parent */
	iw3_file_snapshot source_snapshot;
	bool source_known;
	iw3_file_snapshot destination_snapshot;
	bool destination_known;
	char change[IW3_LINE_CAP];
	char detail[IW3_LINE_CAP];
} iw3_convert_row;

/* View operations table for the Convert or Resize task view (IW3_VIEW_TYPE_CONVERT). */
extern const iw3_view_ops iw3_view_batch_ops;

/* Agent task_state / task_set operations for Convert or Resize. */
extern const iw3_task_ops iw3_view_batch_task_ops;

/* Preserves aspect ratio and only ever scales down: a photo already inside limit is returned unchanged.
   A limit <= 0 means no limit. Pure. */
ld_size iw3_limited_output_size(int32_t width, int32_t height, int32_t limit);

/* Sets the initial destination folder before activating the Convert view. UI thread. */
void iw3_view_batch_set_initial_destination(dd_string folder);

/* Validates settings; writes problem description into out (empty if valid). Returned view points into out. Pure. */
dd_string iw3_convert_settings_problem(const iw3_convert_settings* settings, dd_slice_u8 out);

/* Describes the planned changes for row under settings into out. Returned view points into out. Pure. */
dd_string iw3_convert_describe_changes(const iw3_convert_row* row, const iw3_convert_settings* settings,
                                       dd_slice_u8 out);

/* Triggers analysis of the current targets on IW3_QUEUE_TASK. UI thread. */
void iw3_view_batch_analyze(void);

/* Executes the reviewed Convert plan on IW3_QUEUE_TASK if iw3_view_batch_can_run() is true. UI thread. */
void iw3_view_batch_run(void);

/* Returns true when an analysis is current, at least one row is ready, and settings are valid. UI thread. */
bool iw3_view_batch_can_run(void);

/* Formats why Run is currently disabled into out (empty if Run is available). Returned view points into out. UI thread. */
dd_string iw3_view_batch_run_blocked_reason(dd_slice_u8 out);

/* Sets a panel control by its label and value (for the agent's task_set). UI thread. */
bool iw3_view_batch_set_control(dd_string label, dd_string value);

void iw3_convert_analyze(dd_view_string sources, const iw3_convert_settings* settings, iw3_task_plan* out_plan);
iw3_task_run_options iw3_convert_run_options(const iw3_convert_settings* settings, dd_view_string sources);
void iw3_convert_run_options_free_for_test(void);

#ifdef __cplusplus
}
#endif

#endif
