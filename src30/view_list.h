// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The reviewed task plan (TaskModel), the cancellable analyse-and-run engine (TaskRunner),
// and the shared review list (iw3_view_list) that task views (Convert, Rename) bind to UI_TABLE.

#ifndef IW3_VIEW_LIST_H
#define IW3_VIEW_LIST_H

#include "app_icons.h"
#include "app_undo.h"
#include "iw3_async.h"
#include "iw3_base.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "ui_dialog.h"
#include "ui_view.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_LIST_MAX_COLS = 5
};

/* ---- Collision policy & TaskModel ---------------------------------------------------------------------------- */

typedef enum iw3_collision_policy
{
	IW3_COLLISION_BLOCK = 0,
	IW3_COLLISION_SKIP,
	IW3_COLLISION_AUTO_RENAME,
	IW3_COLLISION_REPLACE
} iw3_collision_policy;

typedef enum iw3_row_state
{
	IW3_ROW_PENDING = 0,
	IW3_ROW_READY,
	IW3_ROW_BLOCKED,
	IW3_ROW_RUNNING,
	IW3_ROW_SUCCESS,
	IW3_ROW_FAILED,
	IW3_ROW_SKIPPED,
	IW3_ROW_NOT_RUN
} iw3_row_state;

typedef enum iw3_row_context_kind
{
	IW3_ROW_CTX_NONE = 0,
	IW3_ROW_CTX_CONVERT,
	IW3_ROW_CTX_RENAME
} iw3_row_context_kind;

typedef struct iw3_task_row
{
	dd_string source;      /* interned */
	dd_string destination; /* interned */
	iw3_array sidecars;    /* dd_string (interned) */
	char change[IW3_LINE_CAP];
	char detail[IW3_LINE_CAP];
	iw3_row_state state;
	bool replace;
	int32_t tag;
	iw3_row_context_kind context_kind;
	const iw3_shared* context; /* retained immutable workflow snapshot, or NULL */
} iw3_task_row;

typedef struct iw3_task_plan
{
	uint64_t generation;
	iw3_array rows; /* iw3_task_row */
	char block_reason[IW3_LINE_CAP];
	size_t collisions;
	size_t replacements;
	size_t skips;
	char completion_error[IW3_LINE_CAP];
	size_t collision_skips;
	size_t renames;
} iw3_task_plan;

void iw3_task_plan_init(iw3_task_plan* plan);
void iw3_task_plan_free(iw3_task_plan* plan);
dd_status iw3_task_plan_copy(iw3_task_plan* dst, const iw3_task_plan* src);
size_t iw3_task_plan_count(const iw3_task_plan* plan, iw3_row_state state);

static inline bool iw3_task_plan_can_run(const iw3_task_plan* plan)
{
	return plan != NULL && plan->block_reason[0] == '\0';
}

static inline bool iw3_row_writes(const iw3_task_row* row)
{
	return row != NULL && row->destination.len > 0 && row->state != IW3_ROW_SKIPPED && row->state != IW3_ROW_BLOCKED &&
	       row->state != IW3_ROW_NOT_RUN;
}

/* Returns the first destination claimed by two writing rows, or empty string. */
dd_string iw3_duplicate_destination(const iw3_task_plan* plan);

/* Sets plan->block_reason and returns true if two rows claim the same destination. */
bool iw3_block_duplicate_destinations(iw3_task_plan* plan);

typedef bool (*iw3_occupied_fn)(void* ctx, dd_string path);
typedef dd_string (*iw3_unique_fn)(void* ctx, dd_string proposed, iw3_occupied_fn also_taken, void* also_taken_ctx,
                                   dd_slice_u8 out);

/* Applies policy to every pending row and leaves each one ready, skipped, or blocked. */
void iw3_resolve_collisions(iw3_task_plan* plan, iw3_collision_policy policy, iw3_occupied_fn occupied,
                            void* occupied_ctx, iw3_unique_fn unique, void* unique_ctx);

/* Formats a description of resolved collisions into out and returns a view of it. */
dd_string iw3_describe_collisions(const iw3_task_plan* plan, dd_slice_u8 out);

/* Formats a finished run summary into out and returns a view of it. */
dd_string iw3_summarize_results(const iw3_task_plan* plan, dd_slice_u8 out);

/* ---- TaskRunner ---------------------------------------------------------------------------------------------- */

typedef void (*iw3_task_progress_fn)(void* ctx, size_t complete, size_t total);
typedef void (*iw3_task_row_progress_fn)(void* ctx, size_t index, const iw3_task_row* row);
typedef bool (*iw3_task_revalidate_fn)(void* ctx, iw3_task_row* row);
typedef void (*iw3_task_act_fn)(void* ctx, iw3_task_row* row);
typedef void (*iw3_task_finish_fn)(void* ctx, iw3_task_plan* plan);
typedef void (*iw3_task_undo_paths_fn)(void* ctx, const iw3_task_row* row, iw3_array* out_paths);

typedef struct iw3_task_run_options
{
	iw3_task_revalidate_fn revalidate;
	void* revalidate_ctx;
	iw3_task_act_fn act;
	void* act_ctx;
	iw3_task_progress_fn progress;
	void* progress_ctx;
	iw3_task_row_progress_fn row_progress;
	void* row_progress_ctx;
	iw3_task_finish_fn finish;
	void* finish_ctx;

	char undo_label[IW3_LINE_CAP];
	iw3_task_undo_paths_fn undo_paths;
	void* undo_paths_ctx;
	iw3_task_undo_paths_fn undo_mutated_paths;
	void* undo_mutated_paths_ctx;
	bool undo_all_before_run;
	bool undo_partial;
	iw3_undo_history* undo_history; /* NULL uses iw3_undo_history_instance() */
} iw3_task_run_options;

/* Acts on every ready row in order. Rows not reached before cancellation are left IW3_ROW_NOT_RUN. */
void iw3_run_plan(iw3_task_plan* plan, const iw3_cancel* cancel, uint32_t cancel_gen,
                  const iw3_task_run_options* options);

typedef enum iw3_task_runner_phase
{
	IW3_RUNNER_IDLE = 0,
	IW3_RUNNER_ANALYZING,
	IW3_RUNNER_RUNNING
} iw3_task_runner_phase;

typedef struct iw3_task_runner iw3_task_runner;

typedef void (*iw3_task_analyze_fn)(void* ctx, const iw3_cancel* cancel, uint32_t cancel_gen,
                                    iw3_task_progress_fn progress, void* progress_ctx, iw3_task_plan* out_plan);
typedef void (*iw3_task_runner_progress_fn)(void* ctx, iw3_task_runner_phase phase, size_t complete, size_t total);
typedef void (*iw3_task_runner_plan_fn)(void* ctx, iw3_task_plan* plan);

/* Creates a task runner that posts work to IW3_QUEUE_TASK and reports on the UI thread. UI thread. */
iw3_task_runner* iw3_task_runner_create(void);
void iw3_task_runner_destroy(iw3_task_runner* runner);

void iw3_task_runner_set_callbacks(iw3_task_runner* runner, iw3_task_runner_progress_fn on_progress,
                                   void* on_progress_ctx, iw3_task_row_progress_fn on_row_progress,
                                   void* on_row_progress_ctx, iw3_task_runner_plan_fn on_analyzed,
                                   void* on_analyzed_ctx, iw3_task_runner_plan_fn on_finished, void* on_finished_ctx);

/* Discards whatever is in flight and returns the generation later work must carry. UI thread. */
uint64_t iw3_task_runner_invalidate(iw3_task_runner* runner);

bool iw3_task_runner_analyze(iw3_task_runner* runner, iw3_task_analyze_fn work, void* work_ctx);
bool iw3_task_runner_run(iw3_task_runner* runner, const iw3_task_plan* plan, const iw3_task_run_options* options);

/* Stops future work without discarding the result, so the partial outcome is still reported. UI thread. */
void iw3_task_runner_cancel(iw3_task_runner* runner);

iw3_task_runner_phase iw3_task_runner_phase_now(const iw3_task_runner* runner);
bool iw3_task_runner_busy(const iw3_task_runner* runner);
uint64_t iw3_task_runner_generation(const iw3_task_runner* runner);

/* ---- Shared review list (mirrors Diffractor's view_list.h) --------------------------------------------------- */

enum
{
	IW3_COLLISION_RADIO_BLOCK = 201,
	IW3_COLLISION_RADIO_SKIP = 202,
	IW3_COLLISION_RADIO_AUTO_RENAME = 203,
	IW3_COLLISION_RADIO_REPLACE = 204
};

iw3_collision_policy iw3_collision_policy_clamp(iw3_collision_policy value, bool allow_auto_rename,
                                                bool allow_block_and_skip);
uint32_t iw3_collision_policy_to_radio(iw3_collision_policy policy);
iw3_collision_policy iw3_collision_policy_from_radio(uint32_t radio_id, bool allow_block_and_skip);

typedef struct iw3_list_row
{
	uint64_t key;     /* 1-based stable key for UI_TABLE; never 0 */
	uint8_t ui_state; /* UI_USE_STATE: UI_ITEM_* */
	uint8_t reserved[7];
	char col[IW3_LIST_MAX_COLS][IW3_LINE_CAP];
	int64_t sort_keys[IW3_LIST_MAX_COLS];
	bool has_sort_key[IW3_LIST_MAX_COLS];
	iw3_icon icons[IW3_LIST_MAX_COLS];
	uint32_t text_color[IW3_LIST_MAX_COLS];
	int32_t work_index;
	int32_t result_index;
} iw3_list_row;

typedef struct iw3_list_row_view
{
	const iw3_list_row* p;
	size_t len;
} iw3_list_row_view;

typedef struct iw3_view_list
{
	ui_view* view;
	uint32_t table_id;
	uint32_t col_count;
	dd_string col_titles[IW3_LIST_MAX_COLS];
	bool col_first_ascending[IW3_LIST_MAX_COLS];
	dd_string empty_message;

	iw3_array rows;  /* iw3_list_row */
	iw3_array order; /* uint32_t indexes into rows */
	ui_field fields[IW3_LIST_MAX_COLS + 2];

	int32_t sort_col; /* -1: review order */
	bool sort_descending;
	bool showing_results;
	bool refresh_requested;

	bool processing_active;
	int64_t progress_done;
	int64_t progress_total;
	size_t processing_generation;
	iw3_cancel processing_cancel;
	uint32_t processing_cancel_gen;
	int32_t active_work_index;

	char status[IW3_LINE_CAP];
	char review_status[IW3_LINE_CAP];
} iw3_view_list;

void iw3_view_list_init(iw3_view_list* list, ui_view* view, uint32_t table_id, uint32_t col_count);
void iw3_view_list_free(iw3_view_list* list);
void iw3_view_list_set_columns(iw3_view_list* list, const dd_string titles[IW3_LIST_MAX_COLS],
                               const bool first_ascending[IW3_LIST_MAX_COLS], dd_string empty_message);
void iw3_view_list_activate(iw3_view_list* list);
void iw3_view_list_deactivate(iw3_view_list* list);
uint32_t iw3_view_list_column_count(const iw3_view_list* list);
dd_status iw3_view_list_review_rows(iw3_view_list* list, iw3_list_row_view rows);
void iw3_view_list_bind(iw3_view_list* list);
void iw3_view_list_sort(iw3_view_list* list, int32_t col, bool descending);
void iw3_view_list_click_heading(iw3_view_list* list, uint32_t field_index);
void iw3_view_list_apply_sort(iw3_view_list* list);
void iw3_view_list_begin_processing(iw3_view_list* list, size_t total);
void iw3_view_list_processing_work_item(iw3_view_list* list, size_t work_index, size_t work_position);
int32_t iw3_view_list_row_for_work_index(const iw3_view_list* list, size_t work_index);
void iw3_view_list_end_processing(iw3_view_list* list);
bool iw3_view_list_cancel_processing(iw3_view_list* list);
void iw3_view_list_abandon_processing(iw3_view_list* list);
bool iw3_view_list_copy_rows(const iw3_view_list* list);
bool iw3_view_list_escape(iw3_view_list* list);
uint32_t iw3_view_list_handle_event(iw3_view_list* list, const ui_event* e, ui_reply* reply);

typedef enum iw3_item_status
{
	IW3_ITEM_SUCCESS = 0,
	IW3_ITEM_FAIL,
	IW3_ITEM_IGNORE,
	IW3_ITEM_CANCEL
} iw3_item_status;

typedef struct iw3_view_operation_result
{
	dd_string name; /* interned */
	iw3_item_status status;
} iw3_view_operation_result;

typedef struct iw3_view_operation_result_view
{
	const iw3_view_operation_result* p;
	size_t len;
} iw3_view_operation_result_view;

typedef struct iw3_item_status_view
{
	const iw3_item_status* p;
	size_t len;
} iw3_item_status_view;

typedef struct iw3_status_sink
{
	void* ctx;
	void (*start_item)(void* ctx, dd_string name);
	void (*end_item)(void* ctx, dd_string name, iw3_item_status status);
	bool (*is_canceled)(void* ctx);
	void (*complete)(void* ctx, dd_string message);
} iw3_status_sink;

iw3_view_progress iw3_view_list_progress(const iw3_view_list* list);
void iw3_view_list_reload(iw3_view_list* list);
bool iw3_view_list_should_refresh_from_source(iw3_view_list* list);
void iw3_view_list_show_statuses(iw3_view_list* list, iw3_item_status_view statuses);
dd_string iw3_view_list_show_results(iw3_view_list* list, iw3_view_operation_result_view results,
                                     dd_slice_u8 out_summary);
dd_string iw3_view_list_format_operation_summary(iw3_view_operation_result_view results, dd_slice_u8 out);
dd_string iw3_view_list_conclude_run(dd_string summary, dd_string message, dd_string review_status, dd_slice_u8 out);
void iw3_view_list_confirm_exit_while_processing(iw3_view_list* list, dd_string operation_title, iw3_dialog_fn* on_done,
                                                 void* ctx);

typedef struct iw3_view_command_status iw3_view_command_status;

iw3_view_command_status* iw3_view_list_make_run_status(iw3_view_list* list, size_t generation, void* hold,
                                                       void (*release_hold)(void* hold));
iw3_status_sink iw3_view_command_status_sink(iw3_view_command_status* status);
const iw3_view_command_status* iw3_view_command_status_retain(const iw3_view_command_status* status);
void iw3_view_command_status_release(const iw3_view_command_status* status);

#ifdef __cplusplus
}
#endif

#endif
