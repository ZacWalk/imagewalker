// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Session undo with durable, never automatically evicted recovery copies.
// Backs up before mutation and refuses undo when any completed state has changed.

#ifndef IW3_APP_UNDO_H
#define IW3_APP_UNDO_H

#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw3_undo_report
{
	size_t restored;
	size_t conflicts;
	size_t failed;
	iw3_array details; /* dd_string (interned) */
	iw3_array folders; /* dd_string (interned) */
} iw3_undo_report;

void iw3_undo_report_init(iw3_undo_report* report);
void iw3_undo_report_free(iw3_undo_report* report);

/* Formats a human-readable summary of report into out and returns a view of it. Any thread. */
dd_string iw3_undo_report_summary(const iw3_undo_report* report, dd_slice_u8 out);

typedef struct iw3_undo_history iw3_undo_history;
typedef struct iw3_undo_batch iw3_undo_batch;

/* Creates an undo history rooted at root (application-owned, not a temporary folder).
   Existing history is never removed. Caller frees with iw3_undo_history_destroy. */
iw3_undo_history* iw3_undo_history_create(dd_string root, dd_error* error);
void iw3_undo_history_destroy(iw3_undo_history* history);

/* Begins a new undo batch with description. Caller holds 1 reference; release with iw3_undo_batch_release. */
iw3_undo_batch* iw3_undo_history_begin(iw3_undo_history* history, dd_string description);

bool iw3_undo_history_can_undo(const iw3_undo_history* history);
bool iw3_undo_history_matches_last(const iw3_undo_history* history, dd_string recovery_folder);
dd_string iw3_undo_history_description(const iw3_undo_history* history, dd_slice_u8 out);
void iw3_undo_history_undo(iw3_undo_history* history, iw3_undo_report* out_report);
dd_string iw3_undo_history_root(const iw3_undo_history* history);

const iw3_undo_batch* iw3_undo_batch_retain(const iw3_undo_batch* batch);
void iw3_undo_batch_release(const iw3_undo_batch* batch);

/* Protect EVERY mutable path before the first mutation of an overlapping operation.
   Missing paths are recorded too. A false result forbids the operation (err_out may be empty). */
bool iw3_undo_batch_protect(iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out);

/* Records only an empty-directory creation/removal, never ownership of a merged tree. */
bool iw3_undo_batch_protect_directory(iw3_undo_batch* batch, dd_string path, dd_slice_u8 err_out);
bool iw3_undo_batch_remove_directory(iw3_undo_batch* batch, dd_string path, dd_slice_u8 err_out);

bool iw3_undo_batch_validate_before(const iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out);
bool iw3_undo_batch_validate_completed(const iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out);

/* Records a successful bundle whose paths were ALL mutated by this step. */
bool iw3_undo_batch_completed(iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out);

/* Staged/overlapping work must distinguish logical bundle membership from the paths
   actually changed by THIS step. Untouched paths retain their last recorded state. */
bool iw3_undo_batch_completed_mutated(iw3_undo_batch* batch, dd_view_string bundle_paths, dd_view_string mutated_paths,
                                      dd_slice_u8 err_out);

/* Called after cancellation/rollback/staging recovery. Failed/unreached bundles are omitted.
   A false result leaves recovery copies intact and writes an actionable error to err_out. */
bool iw3_undo_batch_finish(iw3_undo_batch* batch, dd_slice_u8 err_out);

dd_string iw3_undo_batch_recovery_folder(const iw3_undo_batch* batch);

typedef struct iw3_undo_transfer_result
{
	dd_status status;
	char detail[IW3_LINE_CAP];
	bool destination_completed;
	bool source_removed;
} iw3_undo_transfer_result;

typedef bool (*iw3_undo_guard_fn)(void* ctx);

/* Copies or moves source to destination with undo protection and optional pre-commit / pre-delete guards. */
iw3_undo_transfer_result iw3_undo_transfer_file(iw3_undo_batch* batch, dd_string source, dd_string destination,
                                                bool move, bool overwrite, iw3_undo_guard_fn before_commit,
                                                void* before_commit_ctx, iw3_undo_guard_fn before_source_delete,
                                                void* before_source_delete_ctx);

/* Automatic Undo is current-session only. Call once on interactive startup, AFTER handling /test.
   If folder is empty, uses the executable's folder + "/imagewalker30.undo". */
dd_status iw3_undo_initialize_live_history(dd_string folder, dd_error* error);

/* Returns the active undo history, or NULL if none was initialized or installed. */
iw3_undo_history* iw3_undo_history_instance(void);

/* Installs value as the active undo history (for tests) and returns the previous one. */
iw3_undo_history* iw3_undo_set_history(iw3_undo_history* value);

#ifdef __cplusplus
}
#endif

#endif
