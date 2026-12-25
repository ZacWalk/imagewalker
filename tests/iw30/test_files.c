// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: UndoTests.h ported to C17: real filesystem fixtures for guarded undo, cancellation, rename cycles,
// bundle atomicity, directory merges, and retained recovery.

#include "test.h"

#include "app.h"
#include "app_undo.h"
#include "files.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/sys/transfer.h"
#include "test_fixtures.h"
#include "view_edit.h"
#include "view_list.h"
#include "view_rename.h"

#include <stdio.h>
#include <string.h>

static bool write_text_file(dd_string path, const char* text)
{
	return iw3_test_write_bytes(path, dd_view_of((const uint8_t*)text, strlen(text)));
}

static bool file_equals(dd_string path, const char* expected)
{
	iw3_array bytes;
	iw3_array_init(&bytes, sizeof(uint8_t));
	const bool ok = iw3_test_read_bytes(path, &bytes) &&
	                dd_string_eq(dd_string_make(bytes.p, bytes.count), iw3_cs(expected));
	iw3_array_free(&bytes);
	return ok;
}

static bool path_exists(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK;
}

static uint64_t get_mtime(dd_string path)
{
	sys_file_info info;
	if (sys_path_info(path, &info, NULL) != DD_OK)
	{
		return 0;
	}
	return (uint64_t)info.modified;
}

static void set_mtime(dd_string path, uint64_t mtime)
{
	(void)sys_path_set_times(path, SYS_TIME_UNSET, (int64_t)mtime, (int64_t)mtime, NULL);
}

static size_t count_dir_entries(dd_test* t, dd_string dir_path)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, t->alloc, 4096);
	dd_pack pack = dd_pack_alloc(t->alloc);
	const dd_block* listing = NULL;
	size_t n = 0;
	if (DD_EXPECT_OK(t, sys_listing_list(dir_path, true, &scratch, &pack, &listing, NULL)))
	{
		(void)sys_listing_entries(listing, &n);
		dd_block_free(listing, t->alloc);
	}
	dd_arena_free(&scratch);
	return n;
}

static void remove_dir_tree(dd_string path)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	sys_transfer_result tr = {0};
	(void)sys_delete_items((dd_view_string){&path, 1}, SYS_DELETE_PERMANENT, NULL, &scratch, &tr, NULL);
	dd_arena_free(&scratch);
}

static void move_item_no_overwrite(dd_string from, dd_string to)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	sys_transfer_result tr = {0};
	const sys_transfer_options opts = {.fail_if_exists = true};
	(void)sys_move_item(from, to, &opts, &scratch, &tr, NULL);
	dd_arena_free(&scratch);
}

static void join_path(dd_string root, const char* sub, char* out, size_t cap, dd_string* view)
{
	const int n = snprintf(out, cap, "%.*s/%s", (int)root.len, (const char*)root.p, sub);
	*view = n > 0 && (size_t)n < cap ? dd_string_make((const uint8_t*)out, (size_t)n) : iw3_string_empty();
}

static void replace_fixture(dd_test* t, iw3_undo_history* history, dd_string root, dd_string path, const char* bytes)
{
	char in_buf[IW3_PATH_CAP];
	dd_string input;
	join_path(root, "new-content.bin", in_buf, sizeof in_buf, &input);
	(void)write_text_file(input, bytes);

	uint8_t err_buf[IW3_LINE_CAP];
	iw3_undo_batch* batch = iw3_undo_history_begin(history, iw3_cs("Replace fixture"));
	const bool p_ok = batch != NULL &&
	                  iw3_undo_batch_protect(batch, (dd_view_string){&path, 1}, dd_slice_of(err_buf, sizeof err_buf));
	if (p_ok)
	{
		(void)iw3_copy_file_to(input, path, true, NULL, NULL, NULL);
		const bool c_ok = iw3_undo_batch_completed(batch, (dd_view_string){&path, 1},
		                                           dd_slice_of(err_buf, sizeof err_buf)) &&
		                  iw3_undo_batch_finish(batch, dd_slice_of(err_buf, sizeof err_buf));
		iw3_check(t, c_ok, "a successful replacement is recorded in the shared history");
	}
	else
	{
		iw3_check(t, false, "Undo fixture protection failed");
	}
	if (batch != NULL)
	{
		iw3_undo_batch_release(batch);
	}
}

typedef struct guard_false_ctx
{
	int dummy;
} guard_false_ctx;

static bool always_false_guard(void* ctx)
{
	(void)ctx;
	return false;
}

static void* refuse_alloc(void* ctx, size_t size)
{
	(void)ctx;
	(void)size;
	return NULL;
}

static void refuse_free(void* ctx, void* p, size_t size)
{
	dd_free((const dd_allocator*)ctx, p, size);
}

static void undo_row_dest_paths(void* ctx, const iw3_task_row* row, iw3_array* out_paths)
{
	(void)ctx;
	if (row != NULL && out_paths != NULL && row->destination.len > 0)
	{
		dd_string* p = (dd_string*)iw3_array_push(out_paths);
		if (p != NULL)
		{
			*p = iw3_intern(row->destination);
		}
	}
}

typedef struct partial_act_ctx
{
	dd_string input;
	iw3_cancel* cancel;
	int32_t acted;
} partial_act_ctx;

static void partial_act_cb(void* ctx, iw3_task_row* row)
{
	partial_act_ctx* c = (partial_act_ctx*)ctx;
	c->acted += 1;
	if (c->acted == 2)
	{
		if (c->cancel != NULL)
		{
			(void)iw3_cancel_begin(c->cancel);
		}
		row->state = IW3_ROW_FAILED;
		(void)iw3_text_copy(dd_slice_of((uint8_t*)row->detail, sizeof row->detail),
		                    iw3_cs("Injected independent row failure."));
		return;
	}
	if (iw3_copy_file_to(c->input, row->destination, true, NULL, NULL, NULL) != DD_OK)
	{
		row->state = IW3_ROW_FAILED;
		(void)iw3_text_copy(dd_slice_of((uint8_t*)row->detail, sizeof row->detail), iw3_cs("Fixture copy failed."));
		return;
	}
	row->state = IW3_ROW_SUCCESS;
}

static void scoped_act_cb(void* ctx, iw3_task_row* row)
{
	const dd_string* input = (const dd_string*)ctx;
	if (iw3_copy_file_to(*input, row->destination, true, NULL, NULL, NULL) != DD_OK)
	{
		row->state = IW3_ROW_FAILED;
		(void)iw3_text_copy(dd_slice_of((uint8_t*)row->detail, sizeof row->detail),
		                    iw3_cs("Scoped undo fixture copy failed."));
		return;
	}
	row->state = IW3_ROW_SUCCESS;
}

typedef struct edited_cycle_ctx
{
	dd_string copy_path;
	dd_string sidecar_path;
	int32_t injected;
} edited_cycle_ctx;

static void edited_cycle_progress_cb(void* ctx, size_t complete, size_t total)
{
	(void)total;
	edited_cycle_ctx* c = (edited_cycle_ctx*)ctx;
	if (complete != 1)
	{
		return;
	}
	c->injected += 1;
	const uint64_t t1 = get_mtime(c->copy_path);
	const uint64_t t2 = get_mtime(c->sidecar_path);
	(void)write_text_file(c->copy_path, "own");
	(void)write_text_file(c->sidecar_path, "own metadata");
	set_mtime(c->copy_path, t1);
	set_mtime(c->sidecar_path, t2);
}

static void cancel_on_first_progress_cb(void* ctx, size_t complete, size_t total)
{
	(void)total;
	iw3_cancel* cancel = (iw3_cancel*)ctx;
	if (complete == 1 && cancel != NULL)
	{
		(void)iw3_cancel_begin(cancel);
	}
}

static void test_undo_originals(dd_test* t, dd_string root, dd_string original, dd_string hist_dir,
                                iw3_undo_history* history)
{
	(void)write_text_file(original, "original");
	const uint64_t original_time = get_mtime(original);

	replace_fixture(t, history, root, original, "first edit");
	replace_fixture(t, history, root, original, "second edit");

	uint8_t desc_buf[IW3_LINE_CAP];
	iw3_check(t,
	          iw3_undo_history_can_undo(history) &&
	              dd_string_eq(iw3_undo_history_description(history, dd_slice_of(desc_buf, sizeof desc_buf)),
	                           iw3_cs("Replace fixture")),
	          "the application exposes the latest completed operation");

	iw3_undo_report report;
	iw3_undo_report_init(&report);
	iw3_undo_history_undo(history, &report);
	iw3_check(t, report.restored == 1 && report.failed == 0 && file_equals(original, "first edit"),
	          "Undo restores the most recent replacement from its secured original");
	iw3_undo_report_free(&report);

	iw3_undo_report_init(&report);
	iw3_undo_history_undo(history, &report);
	const uint64_t restored_time = get_mtime(original);
	const uint64_t diff = restored_time > original_time ? restored_time - original_time : original_time - restored_time;
	iw3_check(t, report.restored == 1 && report.failed == 0 && file_equals(original, "original") && diff < 1,
	          "repeated Undo safely rebases copied identities and restores the original timestamp");
	iw3_undo_report_free(&report);

	iw3_check(t, !iw3_undo_history_can_undo(history) && count_dir_entries(t, hist_dir) > 0,
	          "completed history leaves its recovery copies on disk rather than evicting them");

	/* Deletion undo */
	uint8_t err_buf[IW3_LINE_CAP];
	iw3_undo_batch* deletion = iw3_undo_history_begin(history, iw3_cs("Delete fixture"));
	iw3_check(t, iw3_undo_batch_protect(deletion, (dd_view_string){&original, 1}, dd_slice_of(err_buf, sizeof err_buf)),
	          "a deletion secures its original first");
	(void)sys_path_delete(original, NULL);
	iw3_check(t,
	          iw3_undo_batch_completed(deletion, (dd_view_string){&original, 1},
	                                   dd_slice_of(err_buf, sizeof err_buf)) &&
	              iw3_undo_batch_finish(deletion, dd_slice_of(err_buf, sizeof err_buf)),
	          "a successfully deleted path is recorded as absent");
	iw3_undo_batch_release(deletion);

	iw3_undo_report_init(&report);
	iw3_undo_history_undo(history, &report);
	iw3_check(t, report.restored == 1 && file_equals(original, "original"),
	          "Undo restores a permanently deleted original");
	iw3_undo_report_free(&report);

	/* Failed operation does not hide preceding Undo */
	replace_fixture(t, history, root, original, "successful");
	const size_t count_before_failed = count_dir_entries(t, hist_dir);
	iw3_undo_batch* failed_batch = iw3_undo_history_begin(history, iw3_cs("Failed operation"));
	iw3_check(t,
	          iw3_undo_batch_protect(failed_batch, (dd_view_string){&original, 1},
	                                 dd_slice_of(err_buf, sizeof err_buf)) &&
	              iw3_undo_batch_finish(failed_batch, dd_slice_of(err_buf, sizeof err_buf)),
	          "a refused operation can finish without publishing a successful row");
	iw3_undo_batch_release(failed_batch);
	iw3_check(t,
	          dd_string_eq(iw3_undo_history_description(history, dd_slice_of(desc_buf, sizeof desc_buf)),
	                       iw3_cs("Replace fixture")),
	          "a failed operation does not hide the preceding successful Undo entry");

	iw3_undo_report_init(&report);
	iw3_undo_history_undo(history, &report);
	iw3_check(t,
	          report.restored == 1 && file_equals(original, "original") &&
	              count_dir_entries(t, hist_dir) > count_before_failed,
	          "failed operation recovery data is retained without replacing the Undo history");
	iw3_undo_report_free(&report);

	/* Content conflict with equal size and timestamp */
	replace_fixture(t, history, root, original, "recorded");
	const uint64_t rec_time = get_mtime(original);
	(void)write_text_file(original, "modified");
	set_mtime(original, rec_time);
	iw3_undo_report_init(&report);
	iw3_undo_history_undo(history, &report);
	iw3_check(t,
	          report.conflicts == 1 && report.restored == 0 && file_equals(original, "modified") &&
	              iw3_undo_history_can_undo(history),
	          "equal size and timestamp do not disguise a content edit; conflicts remain retryable");
	iw3_undo_report_free(&report);

	/* Unrelated replacement with identical bytes */
	char id_hist_buf[256];
	char id_path_buf[256];
	char occ_buf[256];
	dd_string id_hist_dir;
	dd_string id_path;
	dd_string occupied;
	join_path(root, "identity-history", id_hist_buf, sizeof id_hist_buf, &id_hist_dir);
	join_path(root, "identity.bin", id_path_buf, sizeof id_path_buf, &id_path);
	join_path(root, "other-identity.bin", occ_buf, sizeof occ_buf, &occupied);

	iw3_undo_history* id_history = iw3_undo_history_create(id_hist_dir, NULL);
	(void)write_text_file(id_path, "before");
	replace_fixture(t, id_history, root, id_path, "after");
	(void)write_text_file(occupied, "after");
	const uint64_t id_time = get_mtime(id_path);
	iw3_check(t, iw3_move_file_to(occupied, id_path, true, NULL, NULL, NULL) == DD_OK,
	          "the identity fixture is replaced");
	set_mtime(id_path, id_time);
	iw3_undo_report_init(&report);
	iw3_undo_history_undo(id_history, &report);
	iw3_check(t, report.conflicts == 1 && report.restored == 0 && file_equals(id_path, "after"),
	          "an unrelated replacement with identical bytes is not overwritten by Undo");
	iw3_undo_report_free(&report);
	iw3_undo_history_destroy(id_history);

	/* Absent destination conflict */
	char abs_hist_buf[256];
	char abs_buf[256];
	dd_string abs_hist_dir;
	dd_string absent;
	join_path(root, "absent-history", abs_hist_buf, sizeof abs_hist_buf, &abs_hist_dir);
	join_path(root, "absent.bin", abs_buf, sizeof abs_buf, &absent);

	iw3_undo_history* abs_history = iw3_undo_history_create(abs_hist_dir, NULL);
	(void)write_text_file(absent, "deleted");
	iw3_undo_batch* rem = iw3_undo_history_begin(abs_history, iw3_cs("Delete"));
	iw3_check(t, iw3_undo_batch_protect(rem, (dd_view_string){&absent, 1}, dd_slice_of(err_buf, sizeof err_buf)),
	          "the absent-path fixture is protected");
	(void)sys_path_delete(absent, NULL);
	iw3_check(t,
	          iw3_undo_batch_completed(rem, (dd_view_string){&absent, 1}, dd_slice_of(err_buf, sizeof err_buf)) &&
	              iw3_undo_batch_finish(rem, dd_slice_of(err_buf, sizeof err_buf)),
	          "the absent-path fixture records its deletion");
	iw3_undo_batch_release(rem);
	(void)write_text_file(absent, "new arrival");
	iw3_undo_report_init(&report);
	iw3_undo_history_undo(abs_history, &report);
	iw3_check(t, report.conflicts == 1 && file_equals(absent, "new arrival"),
	          "a newly appeared destination always wins against deletion undo");
	iw3_undo_report_free(&report);
	iw3_undo_history_destroy(abs_history);

	/* Storage self-guard */
	char sg_buf[256];
	dd_string sg_dir;
	join_path(root, "storage-self-guard", sg_buf, sizeof sg_buf, &sg_dir);
	iw3_undo_history* sg_history = iw3_undo_history_create(sg_dir, NULL);
	iw3_undo_batch* sg_batch = iw3_undo_history_begin(sg_history, iw3_cs("Reject own storage"));
	const dd_string sg_root = iw3_undo_history_root(sg_history);
	iw3_check(t,
	          !iw3_undo_batch_protect(sg_batch, (dd_view_string){&sg_root, 1}, dd_slice_of(err_buf, sizeof err_buf)) &&
	              !iw3_undo_history_can_undo(sg_history),
	          "an extended-path alias cannot capture the undo storage itself");
	iw3_check(t, iw3_undo_batch_finish(sg_batch, dd_slice_of(err_buf, sizeof err_buf)),
	          "a refused storage operation releases the batch");
	iw3_undo_batch_release(sg_batch);
	iw3_undo_history_destroy(sg_history);
}

static void test_undo_transfers(dd_test* t, dd_string root, iw3_task_plan* plans)
{
	uint8_t err_buf[IW3_LINE_CAP];
	iw3_undo_report report;
	/* Partial transfer */
	char tr_hist_buf[256];
	char tr_src_buf[256];
	char tr_side_buf[256];
	char tr_dst_buf[256];
	char tr_dside_buf[256];
	dd_string tr_hist_dir;
	dd_string tr_src;
	dd_string tr_side;
	dd_string tr_dst;
	dd_string tr_dside;
	join_path(root, "partial-transfer-history", tr_hist_buf, sizeof tr_hist_buf, &tr_hist_dir);
	join_path(root, "transfer.bin", tr_src_buf, sizeof tr_src_buf, &tr_src);
	join_path(root, "transfer.bin.xmp", tr_side_buf, sizeof tr_side_buf, &tr_side);
	join_path(root, "transfer-copy.bin", tr_dst_buf, sizeof tr_dst_buf, &tr_dst);
	join_path(root, "transfer-copy.bin.xmp", tr_dside_buf, sizeof tr_dside_buf, &tr_dside);

	ui_drop drop = {.paths = {&tr_src, 1}, .effects = UI_EFFECT_COPY | UI_EFFECT_MOVE, .mods = UI_MOD_SHIFT};
	iw3_check(t, iw3_frame_drop_effect(&drop, tr_hist_dir) == UI_EFFECT_COPY,
	          "a folder drop from another window cannot promise an asynchronous move");
	drop.local = true;
	iw3_check(t, iw3_frame_drop_effect(&drop, tr_hist_dir) == UI_EFFECT_MOVE,
	          "Shift can move a same-window drag into a folder");
	iw3_check(t, iw3_frame_drop_effect(&drop, root) == UI_EFFECT_NONE, "a drop into the source folder is refused");
	drop.paths = (dd_view_string){&root, 1};
	iw3_check(t, iw3_frame_drop_effect(&drop, tr_hist_dir) == UI_EFFECT_NONE,
	          "a directory cannot be dropped into its own descendant");

	(void)write_text_file(tr_src, "source");
	(void)write_text_file(tr_side, "metadata");
	(void)write_text_file(tr_dst, "previous target");
	(void)write_text_file(tr_dside, "previous metadata");

	iw3_undo_history* tr_history = iw3_undo_history_create(tr_hist_dir, NULL);
	iw3_undo_batch* ptr_batch = iw3_undo_history_begin(tr_history, iw3_cs("Partial Copy"));
	const dd_string tr_targets[2] = {tr_dst, tr_dside};
	iw3_check(t,
	          iw3_undo_batch_protect(ptr_batch, (dd_view_string){tr_targets, 2}, dd_slice_of(err_buf, sizeof err_buf)),
	          "Copy protects all destination originals before transferring a sidecar bundle");
	const iw3_undo_transfer_result cp1 = iw3_undo_transfer_file(ptr_batch, tr_src, tr_dst, false, true, NULL, NULL,
	                                                            NULL, NULL);
	(void)write_text_file(tr_dside, "user sidecar edit");
	const iw3_undo_transfer_result cp2 = iw3_undo_transfer_file(ptr_batch, tr_side, tr_dside, false, true,
	                                                            always_false_guard, NULL, NULL, NULL);
	iw3_check(t, cp1.status == DD_OK && cp1.destination_completed && cp2.status != DD_OK && !cp2.destination_completed,
	          "partial Copy reports its committed primary and refused sidecar separately");
	const dd_string tr_recovery = iw3_undo_batch_recovery_folder(ptr_batch);
	iw3_check(t,
	          iw3_undo_batch_completed_mutated(ptr_batch, (dd_view_string){&tr_dst, 1}, (dd_view_string){NULL, 0},
	                                           dd_slice_of(err_buf, sizeof err_buf)) &&
	              iw3_undo_batch_finish(ptr_batch, dd_slice_of(err_buf, sizeof err_buf)),
	          "a partially transferred row connects only its successful paths without refreshing their fingerprints");
	iw3_undo_batch_release(ptr_batch);
	iw3_check(t, iw3_undo_history_matches_last(tr_history, tr_recovery),
	          "a transfer's recovery folder identifies the last undo entry");

	iw3_undo_report_init(&report);
	iw3_undo_history_undo(tr_history, &report);
	iw3_check(t, !iw3_undo_history_matches_last(tr_history, tr_recovery),
	          "a stale transfer result cannot undo a different entry");
	iw3_check(t,
	          report.restored == 1 && report.failed == 0 && file_equals(tr_dst, "previous target") &&
	              file_equals(tr_dside, "user sidecar edit") && file_equals(tr_src, "source"),
	          "Undo of partial Copy restores the replaced primary and never authorizes an untouched sidecar edit");
	iw3_undo_report_free(&report);
	iw3_undo_history_destroy(tr_history);

	/* Two-step Move with refused source removal */
	char ts_hist_buf[256];
	char ts_src_buf[256];
	char ts_dst_buf[256];
	dd_string ts_hist_dir;
	dd_string ts_src;
	dd_string ts_dst;
	join_path(root, "two-step-move-history", ts_hist_buf, sizeof ts_hist_buf, &ts_hist_dir);
	join_path(root, "two-step-source.bin", ts_src_buf, sizeof ts_src_buf, &ts_src);
	join_path(root, "two-step-target.bin", ts_dst_buf, sizeof ts_dst_buf, &ts_dst);
	(void)write_text_file(ts_src, "source retained");
	(void)write_text_file(ts_dst, "old destination");
	iw3_file_snapshot src_snap;
	(void)iw3_snapshot_file(ts_src, &src_snap);

	iw3_undo_history* ts_history = iw3_undo_history_create(ts_hist_dir, NULL);
	iw3_undo_batch* ts_batch = iw3_undo_history_begin(ts_history, iw3_cs("Move with refused source removal"));
	const iw3_undo_transfer_result pm = iw3_undo_transfer_file(ts_batch, ts_src, ts_dst, true, true, NULL, NULL,
	                                                           always_false_guard, NULL);
	iw3_check(t,
	          pm.status != DD_OK && pm.destination_completed && !pm.source_removed &&
	              file_equals(ts_src, "source retained") && file_equals(ts_dst, "source retained"),
	          "a two-step Move records a committed copy even when source deletion is refused");
	iw3_check(t, iw3_undo_batch_finish(ts_batch, dd_slice_of(err_buf, sizeof err_buf)),
	          "the partial Move is published to undo history");
	iw3_undo_batch_release(ts_batch);

	iw3_undo_report_init(&report);
	iw3_undo_history_undo(ts_history, &report);
	iw3_file_snapshot src_after;
	(void)iw3_snapshot_file(ts_src, &src_after);
	iw3_check(t,
	          report.restored == 1 && report.failed == 0 && file_equals(ts_dst, "old destination") &&
	              iw3_file_snapshot_eq(&src_snap, &src_after),
	          "partial Move undo restores only the destination and keeps the untouched source identity");
	iw3_undo_report_free(&report);
	iw3_undo_history_destroy(ts_history);

	/* Guard directory removal */
	char dr_hist_buf[256];
	char dr_dir_buf[256];
	char dr_arr_buf[256];
	char dr_ret_buf[256];
	dd_string dr_hist_dir;
	dd_string dr_dir;
	dd_string dr_arr;
	dd_string dr_ret;
	join_path(root, "directory-removal-history", dr_hist_buf, sizeof dr_hist_buf, &dr_hist_dir);
	join_path(root, "directory-removal", dr_dir_buf, sizeof dr_dir_buf, &dr_dir);
	join_path(dr_dir, "arrival.bin", dr_arr_buf, sizeof dr_arr_buf, &dr_arr);
	join_path(root, "retained-directory", dr_ret_buf, sizeof dr_ret_buf, &dr_ret);

	(void)sys_dir_create(dr_dir, NULL);
	iw3_undo_history* dr_history = iw3_undo_history_create(dr_hist_dir, NULL);
	iw3_undo_batch* dr_batch = iw3_undo_history_begin(dr_history, iw3_cs("Guard directory removal"));
	iw3_check(t, iw3_undo_batch_protect_directory(dr_batch, dr_dir, dd_slice_of(err_buf, sizeof err_buf)),
	          "a source directory node is protected before removal");
	(void)write_text_file(dr_arr, "new child");
	iw3_check(t,
	          !iw3_undo_batch_remove_directory(dr_batch, dr_dir, dd_slice_of(err_buf, sizeof err_buf)) &&
	              file_equals(dr_arr, "new child"),
	          "source directory removal atomically refuses a newly arrived child");
	move_item_no_overwrite(dr_dir, dr_ret);
	(void)write_text_file(dr_dir, "new file at the old directory name");
	iw3_check(t,
	          !iw3_undo_batch_remove_directory(dr_batch, dr_dir, dd_slice_of(err_buf, sizeof err_buf)) &&
	              file_equals(dr_dir, "new file at the old directory name"),
	          "source directory removal never deletes a replacement regular file at the same pathname");
	iw3_check(t,
	          iw3_undo_batch_finish(dr_batch, dd_slice_of(err_buf, sizeof err_buf)) &&
	              !iw3_undo_history_can_undo(dr_history),
	          "refused directory removals do not invent successful mutations");
	iw3_undo_batch_release(dr_batch);
	iw3_undo_history_destroy(dr_history);

	/* Cancellation, unavailable backup, and scoped default history */
	{
		char ph_buf[256];
		char pi_buf[256];
		dd_string p_hist_dir;
		dd_string p_input;
		join_path(root, "partial-history", ph_buf, sizeof ph_buf, &p_hist_dir);
		join_path(root, "partial-input.bin", pi_buf, sizeof pi_buf, &p_input);
		(void)write_text_file(p_input, "new");
		iw3_undo_history* p_hist = iw3_undo_history_create(p_hist_dir, NULL);

		iw3_task_plan* const partial = &plans[0];
		iw3_task_plan_init(partial);
		char pd_bufs[3][256];
		dd_string p_dests[3];
		for (int i = 0; i < 3; ++i)
		{
			char sub[32];
			(void)snprintf(sub, sizeof sub, "partial-%d.bin", i);
			join_path(root, sub, pd_bufs[i], sizeof pd_bufs[i], &p_dests[i]);
			(void)write_text_file(p_dests[i], "old");
			iw3_task_row* const row = iw3_array_push(&partial->rows);
			iw3_check(t, row != NULL, "the partial plan can hold another row");
			if (row == NULL)
			{
				iw3_task_plan_free(partial);
				iw3_undo_history_destroy(p_hist);
				return;
			}
			memset(row, 0, sizeof *row);
			iw3_array_init(&row->sidecars, sizeof(dd_string));
			row->destination = iw3_intern(p_dests[i]);
			row->state = IW3_ROW_READY;
		}
		iw3_cancel stop = {0};
		const uint32_t stop_gen = iw3_cancel_current(&stop);
		partial_act_ctx pact = {.input = p_input, .cancel = &stop, .acted = 0};
		iw3_task_run_options opts;
		memset(&opts, 0, sizeof opts);
		opts.undo_history = p_hist;
		(void)iw3_text_copy(dd_slice_of((uint8_t*)opts.undo_label, sizeof opts.undo_label), iw3_cs("Partial batch"));
		opts.undo_paths = undo_row_dest_paths;
		opts.act = partial_act_cb;
		opts.act_ctx = &pact;
		iw3_run_plan(partial, &stop, stop_gen, &opts);
		iw3_check(t,
		          iw3_task_plan_count(partial, IW3_ROW_SUCCESS) == 1 &&
		              iw3_task_plan_count(partial, IW3_ROW_FAILED) == 1 &&
		              iw3_task_plan_count(partial, IW3_ROW_NOT_RUN) == 1,
		          "cancellation keeps the completed, failed and unreached rows distinct");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(p_hist, &report);
		iw3_check(t,
		          report.restored == 1 && file_equals(p_dests[0], "old") && file_equals(p_dests[1], "old") &&
		              file_equals(p_dests[2], "old"),
		          "Undo changes only a cancelled batch's successful row");
		iw3_undo_report_free(&report);

		char blk_buf[256];
		dd_string blocked_root;
		join_path(root, "not-a-directory", blk_buf, sizeof blk_buf, &blocked_root);
		(void)write_text_file(blocked_root, "occupied");
		iw3_undo_history* unavailable = iw3_undo_history_create(blocked_root, NULL);
		for (size_t i = 0; i < partial->rows.count; ++i)
		{
			((iw3_task_row*)iw3_array_at(&partial->rows, i))->state = IW3_ROW_READY;
		}
		opts.undo_history = unavailable;
		pact.acted = 0;
		iw3_run_plan(partial, NULL, 0, &opts);
		iw3_check(t,
		          pact.acted == 0 && iw3_task_plan_count(partial, IW3_ROW_FAILED) == 3 &&
		              !iw3_undo_history_can_undo(unavailable),
		          "an unavailable backup location refuses every destructive action before it starts");
		iw3_undo_history_destroy(unavailable);

		/* A history that is present but cannot start a batch (its memory refused) must refuse the rows too. */
		{
			const dd_allocator* before = iw3_alloc();
			dd_allocator upstream = *before;
			const dd_allocator refuse = {refuse_alloc, refuse_free, &upstream};
			for (size_t i = 0; i < partial->rows.count; ++i)
			{
				((iw3_task_row*)iw3_array_at(&partial->rows, i))->state = IW3_ROW_READY;
			}
			opts.undo_history = p_hist;
			pact.acted = 0;
			iw3_alloc_use(&refuse);
			iw3_run_plan(partial, NULL, 0, &opts);
			iw3_alloc_use(before);
			iw3_check(t,
			          pact.acted == 0 && iw3_task_plan_count(partial, IW3_ROW_FAILED) == 3 &&
			              file_equals(p_dests[0], "old") && file_equals(p_dests[2], "old"),
			          "a batch Undo cannot start refuses its rows before they change a file");
		}

		char sh_buf[256];
		dd_string scoped_dir;
		join_path(root, "scoped-history", sh_buf, sizeof sh_buf, &scoped_dir);
		iw3_undo_history* scoped_hist = iw3_undo_history_create(scoped_dir, NULL);
		iw3_undo_history* prev_hist = iw3_undo_set_history(scoped_hist);
		iw3_task_plan* const scoped_plan = &plans[1];
		iw3_task_plan_init(scoped_plan);
		const iw3_task_row* const source_row = iw3_array_at(&partial->rows, 0);
		const bool copied = iw3_array_append(&scoped_plan->rows, dd_view_of(source_row, sizeof *source_row)) == DD_OK;
		iw3_check(t, copied, "the scoped plan can hold the partial row");
		if (!copied)
		{
			(void)iw3_undo_set_history(prev_hist);
			iw3_task_plan_free(scoped_plan);
			iw3_undo_history_destroy(scoped_hist);
			iw3_task_plan_free(partial);
			iw3_undo_history_destroy(p_hist);
			return;
		}
		((iw3_task_row*)iw3_array_at(&scoped_plan->rows, 0))->state = IW3_ROW_READY;
		iw3_task_run_options sopts = opts;
		sopts.undo_history = NULL;
		sopts.act = scoped_act_cb;
		sopts.act_ctx = &p_input;
		iw3_run_plan(scoped_plan, NULL, 0, &sopts);
		iw3_check(t,
		          iw3_task_plan_count(scoped_plan, IW3_ROW_SUCCESS) == 1 &&
		              dd_string_eq(iw3_undo_history_root(iw3_undo_history_instance()),
		                           iw3_undo_history_root(scoped_hist)) &&
		              iw3_undo_history_can_undo(scoped_hist),
		          "default task history is explicitly injected into a uniquely owned fixture, never live storage");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(scoped_hist, &report);
		iw3_check(t, report.restored == 1 && file_equals(p_dests[0], "old"),
		          "the fixture-injected default history is real undo, not a disabled test fallback");
		iw3_undo_report_free(&report);
		(void)iw3_undo_set_history(prev_hist);
		iw3_task_plan_free(scoped_plan);
		iw3_undo_history_destroy(scoped_hist);
		iw3_task_plan_free(partial);
		iw3_undo_history_destroy(p_hist);
	}
}

static void test_undo_renames(dd_test* t, dd_string root, iw3_task_plan* plans)
{
	uint8_t err_buf[IW3_LINE_CAP];
	iw3_undo_report report;
	/* Batch Rename, externally edited copy cycle, cancellation, case-only rename, bundle, folder rename */
	{
		char rh_buf[256], b1[256], b2[256], bs1[256], bs2[256], bc1[256], bcs1[256];
		dd_string r_hist_dir, one, two, one_sc, two_sc, copy1, copy1_sc;
		join_path(root, "rename-history", rh_buf, sizeof rh_buf, &r_hist_dir);
		join_path(root, "1.bin", b1, sizeof b1, &one);
		join_path(root, "2.bin", b2, sizeof b2, &two);
		join_path(root, "1.bin.xmp", bs1, sizeof bs1, &one_sc);
		join_path(root, "2.bin.xmp", bs2, sizeof bs2, &two_sc);
		join_path(root, "copy-1.bin", bc1, sizeof bc1, &copy1);
		join_path(root, "copy-1.bin.xmp", bcs1, sizeof bcs1, &copy1_sc);
		(void)write_text_file(one, "one");
		(void)write_text_file(two, "two");
		(void)write_text_file(one_sc, "one metadata");
		(void)write_text_file(two_sc, "two metadata");

		iw3_undo_history* r_hist = iw3_undo_history_create(r_hist_dir, NULL);
		const dd_string pair[2] = {two, one};
		iw3_task_plan_init(plans);
		iw3_rename_analyze((dd_view_string){pair, 2}, iw3_cs("copy-#"), 1, IW3_COLLISION_BLOCK, plans);
		iw3_task_run_options r_opts = iw3_rename_run_options(plans);
		r_opts.undo_history = r_hist;
		iw3_run_plan(plans, NULL, 0, &r_opts);
		iw3_check(t,
		          iw3_task_plan_count(plans, IW3_ROW_SUCCESS) == 2 && file_equals(one, "one") &&
		              file_equals(copy1, "two") && file_equals(copy1_sc, "two metadata"),
		          "Batch Rename writes a new bundle without moving the original");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(r_hist, &report);
		iw3_check(t,
		          report.restored == 4 && report.conflicts == 0 && report.failed == 0 && file_equals(one, "one") &&
		              file_equals(two, "two") && file_equals(one_sc, "one metadata") &&
		              file_equals(two_sc, "two metadata") && !path_exists(copy1),
		          "Undo removes the renamed copies without changing the original files");
		iw3_undo_report_free(&report);
		iw3_task_plan_free(plans);
		iw3_undo_history_destroy(r_hist);

		/* Externally edited copy cycle */
		char ecr_buf[256], ech_buf[256], e1[256], e2[256], es1[256], es2[256], ec1[256], ecs1[256];
		dd_string ec_root, ec_hist_dir, e_one, e_two, e_one_sc, e_two_sc, e_copy, e_copy_sc;
		join_path(root, "externally-edited-cycle", ecr_buf, sizeof ecr_buf, &ec_root);
		(void)sys_dir_create(ec_root, NULL);
		join_path(root, "externally-edited-cycle-history", ech_buf, sizeof ech_buf, &ec_hist_dir);
		join_path(ec_root, "1.bin", e1, sizeof e1, &e_one);
		join_path(ec_root, "2.bin", e2, sizeof e2, &e_two);
		join_path(ec_root, "1.bin.xmp", es1, sizeof es1, &e_one_sc);
		join_path(ec_root, "2.bin.xmp", es2, sizeof es2, &e_two_sc);
		join_path(ec_root, "copy-1.bin", ec1, sizeof ec1, &e_copy);
		join_path(ec_root, "copy-1.bin.xmp", ecs1, sizeof ecs1, &e_copy_sc);
		(void)write_text_file(e_one, "one");
		(void)write_text_file(e_two, "two");
		(void)write_text_file(e_one_sc, "one metadata");
		(void)write_text_file(e_two_sc, "two metadata");

		iw3_undo_history* ec_hist = iw3_undo_history_create(ec_hist_dir, NULL);
		const dd_string epair[2] = {e_two, e_one};
		iw3_task_plan_init(plans);
		iw3_rename_analyze((dd_view_string){epair, 2}, iw3_cs("copy-#"), 1, IW3_COLLISION_BLOCK, plans);
		iw3_task_run_options ec_opts = iw3_rename_run_options(plans);
		ec_opts.undo_history = ec_hist;
		edited_cycle_ctx ec_ctx = {.copy_path = e_copy, .sidecar_path = e_copy_sc, .injected = 0};
		ec_opts.progress = edited_cycle_progress_cb;
		ec_opts.progress_ctx = &ec_ctx;
		iw3_run_plan(plans, NULL, 0, &ec_opts);
		iw3_check(t,
		          ec_ctx.injected == 1 && iw3_task_plan_count(plans, IW3_ROW_SUCCESS) == 2 &&
		              file_equals(e_two, "two") && file_equals(e_copy_sc, "own metadata"),
		          "a subsequent copy leaves originals and the first row's edited output alone");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(ec_hist, &report);
		iw3_check(t,
		          report.conflicts == 1 && report.restored == 2 && report.failed == 0 && file_equals(e_copy, "own") &&
		              file_equals(e_copy_sc, "own metadata") && file_equals(e_two, "two") &&
		              file_equals(e_two_sc, "two metadata"),
		          "Undo never removes an externally changed copy bundle and still removes an independent bundle");
		iw3_undo_report_free(&report);
		iw3_task_plan_free(plans);
		iw3_undo_history_destroy(ec_hist);

		/* Cancelled rename */
		char crh_buf[256];
		dd_string cr_hist_dir;
		join_path(root, "cancelled-rename-history", crh_buf, sizeof crh_buf, &cr_hist_dir);
		iw3_undo_history* cr_hist = iw3_undo_history_create(cr_hist_dir, NULL);
		iw3_task_plan_init(plans);
		iw3_rename_analyze((dd_view_string){pair, 2}, iw3_cs("cancel-#"), 1, IW3_COLLISION_BLOCK, plans);
		iw3_task_run_options cr_opts = iw3_rename_run_options(plans);
		cr_opts.undo_history = cr_hist;
		iw3_cancel cr_cancel = {0};
		const uint32_t cr_gen = iw3_cancel_current(&cr_cancel);
		cr_opts.progress = cancel_on_first_progress_cb;
		cr_opts.progress_ctx = &cr_cancel;
		iw3_run_plan(plans, &cr_cancel, cr_gen, &cr_opts);
		iw3_check(t,
		          iw3_task_plan_count(plans, IW3_ROW_SUCCESS) == 1 && iw3_task_plan_count(plans, IW3_ROW_NOT_RUN) == 1,
		          "cancellation leaves the second copy unreached");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(cr_hist, &report);
		iw3_check(t,
		          report.restored == 2 && report.failed == 0 && report.conflicts == 0 && file_equals(one, "one") &&
		              file_equals(two, "two") && file_equals(one_sc, "one metadata") &&
		              file_equals(two_sc, "two metadata"),
		          "Undo removes only the completed bundle after cancellation");
		iw3_undo_report_free(&report);
		iw3_task_plan_free(plans);
		iw3_undo_history_destroy(cr_hist);

		/* Case-only rename */
		char ch_buf[256], cp_buf[256], sn_buf[256];
		dd_string c_hist_dir, c_path;
		join_path(root, "case-history", ch_buf, sizeof ch_buf, &c_hist_dir);
		join_path(root, "case.bin", cp_buf, sizeof cp_buf, &c_path);
		(void)write_text_file(c_path, "case content");
		iw3_undo_history* c_hist = iw3_undo_history_create(c_hist_dir, NULL);
		iw3_task_plan_init(plans);
		iw3_rename_direct_plan(c_path, iw3_cs("CASE.bin"), plans);
		iw3_task_run_options c_opts = iw3_rename_run_options(plans);
		c_opts.undo_history = c_hist;
		iw3_run_plan(plans, NULL, 0, &c_opts);
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(c_hist, &report);
		const size_t case_names = iw3_test_names_ignore_case() ? 1 : 2;
		const dd_string stored = iw3_test_stored_name(c_path, dd_slice_of((uint8_t*)sn_buf, sizeof sn_buf));
		iw3_check(t, report.restored == case_names && dd_string_eq(stored, iw3_cs("case.bin")),
		          "a case-only rename is not mistaken for an unchanged file and restores its original spelling");
		iw3_undo_report_free(&report);
		iw3_task_plan_free(plans);
		iw3_undo_history_destroy(c_hist);

		/* Atomic bundle */
		char bh_buf[256];
		dd_string b_hist_dir;
		join_path(root, "bundle-history", bh_buf, sizeof bh_buf, &b_hist_dir);
		iw3_undo_history* b_hist = iw3_undo_history_create(b_hist_dir, NULL);
		iw3_undo_batch* bundle = iw3_undo_history_begin(b_hist, iw3_cs("Atomic bundle"));
		const dd_string b_paths[2] = {one, one_sc};
		iw3_check(t, iw3_undo_batch_protect(bundle, (dd_view_string){b_paths, 2}, dd_slice_of(err_buf, sizeof err_buf)),
		          "both bundle members are protected");
		(void)write_text_file(one, "new one");
		(void)write_text_file(one_sc, "new metadata");
		iw3_check(t,
		          iw3_undo_batch_completed(bundle, (dd_view_string){b_paths, 2},
		                                   dd_slice_of(err_buf, sizeof err_buf)) &&
		              iw3_undo_batch_finish(bundle, dd_slice_of(err_buf, sizeof err_buf)),
		          "bundle completion is recorded together");
		iw3_undo_batch_release(bundle);
		(void)write_text_file(one_sc, "user metadata");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(b_hist, &report);
		iw3_check(t,
		          report.conflicts == 1 && report.restored == 0 && file_equals(one, "new one") &&
		              file_equals(one_sc, "user metadata"),
		          "a sidecar conflict refuses its entire bundle without partial undo");
		iw3_undo_report_free(&report);
		iw3_undo_history_destroy(b_hist);

		/* Folder rename */
		char fh_buf[256], fo_buf[256], fn_buf[256], fc_buf[256];
		dd_string f_hist_dir, old_f, new_f, f_child;
		join_path(root, "folder-history", fh_buf, sizeof fh_buf, &f_hist_dir);
		join_path(root, "folder-before", fo_buf, sizeof fo_buf, &old_f);
		join_path(root, "folder-after", fn_buf, sizeof fn_buf, &new_f);
		join_path(old_f, "child.bin", fc_buf, sizeof fc_buf, &f_child);
		(void)sys_dir_create(old_f, NULL);
		(void)write_text_file(f_child, "child");
		iw3_undo_history* f_hist = iw3_undo_history_create(f_hist_dir, NULL);
		iw3_undo_batch* f_batch = iw3_undo_history_begin(f_hist, iw3_cs("Rename folder"));
		const dd_string f_prot[2] = {old_f, new_f};
		if (iw3_undo_batch_protect(f_batch, (dd_view_string){f_prot, 2}, dd_slice_of(err_buf, sizeof err_buf)))
		{
			iw3_check(t, iw3_move_file_to(old_f, new_f, false, NULL, NULL, NULL) == DD_OK,
			          "the folder fixture is renamed");
			(void)iw3_undo_batch_completed(f_batch, (dd_view_string){f_prot, 2}, dd_slice_of(err_buf, sizeof err_buf));
			(void)iw3_undo_batch_finish(f_batch, dd_slice_of(err_buf, sizeof err_buf));
			iw3_undo_report_init(&report);
			iw3_undo_history_undo(f_hist, &report);
			iw3_undo_report_free(&report);
		}
		iw3_undo_batch_release(f_batch);
		iw3_undo_history_destroy(f_hist);
	}
}

static void test_undo_rename_descendants(dd_test* t, dd_string root, iw3_task_plan* plans)
{
	iw3_undo_report report;
	for (int edit_when = 0; edit_when < 4; ++edit_when)
	{
		char cr_buf[256], p_buf[256], q_buf[256], n_buf[256], oc_buf[256], nc_buf[256], on_buf[256], nn_buf[256],
			ch_buf[256];
		char sub[32];
		(void)snprintf(sub, sizeof sub, "descendant-chain-%d", edit_when);
		dd_string c_root, parent, ren_parent, nested, old_child, new_child, old_nested, new_nested, c_hist_dir;
		join_path(root, sub, cr_buf, sizeof cr_buf, &c_root);
		join_path(c_root, "P", p_buf, sizeof p_buf, &parent);
		join_path(c_root, "Q", q_buf, sizeof q_buf, &ren_parent);
		join_path(parent, "nested", n_buf, sizeof n_buf, &nested);
		join_path(parent, "a.bin", oc_buf, sizeof oc_buf, &old_child);
		join_path(parent, "b.bin", nc_buf, sizeof nc_buf, &new_child);
		join_path(nested, "a.bin", on_buf, sizeof on_buf, &old_nested);
		join_path(nested, "b.bin", nn_buf, sizeof nn_buf, &new_nested);
		join_path(c_root, "history", ch_buf, sizeof ch_buf, &c_hist_dir);
		(void)sys_dir_create(c_root, NULL);
		(void)sys_dir_create(parent, NULL);
		(void)sys_dir_create(nested, NULL);
		(void)write_text_file(old_child, "one");
		(void)write_text_file(old_nested, "nested");

		iw3_undo_history* c_hist = iw3_undo_history_create(c_hist_dir, NULL);
		const dd_string c_pair[2] = {old_child, old_nested};
		iw3_task_plan_init(plans);
		iw3_rename_analyze((dd_view_string){c_pair, 2}, iw3_cs("b"), 1, IW3_COLLISION_BLOCK, plans);
		iw3_task_run_options c_opts = iw3_rename_run_options(plans);
		c_opts.undo_history = c_hist;
		iw3_run_plan(plans, NULL, 0, &c_opts);
		iw3_check(t, iw3_task_plan_count(plans, IW3_ROW_SUCCESS) == 2,
		          "the chained fixture renames files in the parent and a nested folder");
		iw3_task_plan_free(plans);

		if (edit_when == 1)
		{
			const uint64_t tm = get_mtime(new_child);
			(void)write_text_file(new_child, "own");
			set_mtime(new_child, tm);
		}
		if (edit_when == 3)
		{
			const uint64_t tm = get_mtime(new_child);
			char rep_buf[256];
			dd_string rep;
			join_path(c_root, "other-identity.bin", rep_buf, sizeof rep_buf, &rep);
			(void)write_text_file(rep, "one");
			iw3_check(t, iw3_move_file_to(rep, new_child, true, NULL, NULL, NULL) == DD_OK,
			          "the descendant fixture replaces a completed file with an unrelated identical-content file");
			set_mtime(new_child, tm);
		}

		iw3_task_plan_init(plans);
		iw3_rename_direct_plan(parent, iw3_cs("Q"), plans);
		iw3_task_run_options p_opts = iw3_rename_run_options(plans);
		p_opts.undo_history = c_hist;
		iw3_run_plan(plans, NULL, 0, &p_opts);
		iw3_task_plan_free(plans);

		iw3_undo_report_init(&report);
		iw3_undo_history_undo(c_hist, &report);
		iw3_check(t, report.restored == 2 && report.failed == 0 && report.conflicts == 0 && !path_exists(ren_parent),
		          "Undo recreates the parent tree before attempting the earlier file renames");
		iw3_undo_report_free(&report);

		if (edit_when == 2)
		{
			const uint64_t tm = get_mtime(new_child);
			(void)write_text_file(new_child, "own");
			set_mtime(new_child, tm);
		}
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(c_hist, &report);
		if (edit_when == 0)
		{
			iw3_check(t,
			          report.restored == 2 && report.failed == 0 && report.conflicts == 0 &&
			              file_equals(old_child, "one") && file_equals(old_nested, "nested") &&
			              !path_exists(new_child) && !path_exists(new_nested),
			          "verified descendants and their immediate parents inherit restored identities for chained Undo");
		}
		else
		{
			iw3_check(
				t,
				report.restored == 1 && report.conflicts == 1 && report.failed == 0 && file_equals(old_child, "one") &&
					file_equals(new_child, edit_when == 3 ? "one" : "own") && file_equals(old_nested, "nested") &&
					!path_exists(new_nested),
				"descendant rebasing never blesses edits or unrelated replacements; independent rows still restore");
		}
		iw3_undo_report_free(&report);
		iw3_undo_history_destroy(c_hist);
	}
}

static void test_undo_direct_rename(dd_test* t, dd_string root, iw3_task_plan* plans)
{
	iw3_undo_report report;
	{
		char dh_buf[256], ds_buf[256], dsc_buf[256], dl_buf[256], dlsc_buf[256];
		dd_string d_hist_dir, d_src, d_sc, d_lit, d_lit_sc;
		join_path(root, "direct-rename-history", dh_buf, sizeof dh_buf, &d_hist_dir);
		join_path(root, "direct.bin", ds_buf, sizeof ds_buf, &d_src);
		join_path(root, "direct.bin.xmp", dsc_buf, sizeof dsc_buf, &d_sc);
		join_path(root, "literal# {name}.bin", dl_buf, sizeof dl_buf, &d_lit);
		join_path(root, "literal# {name}.bin.xmp", dlsc_buf, sizeof dlsc_buf, &d_lit_sc);
		(void)write_text_file(d_src, "direct");
		(void)write_text_file(d_sc, "direct metadata");

		iw3_undo_history* d_hist = iw3_undo_history_create(d_hist_dir, NULL);
		iw3_task_plan_init(plans);
		iw3_rename_direct_plan(d_src, iw3_cs("literal# {name}.bin"), plans);
		iw3_task_run_options d_opts = iw3_rename_run_options(plans);
		d_opts.undo_history = d_hist;
		iw3_run_plan(plans, NULL, 0, &d_opts);
		iw3_check(
			t,
			iw3_task_plan_count(plans, IW3_ROW_SUCCESS) == 1 && file_equals(d_lit, "direct") &&
				file_equals(d_lit_sc, "direct metadata"),
			"direct Rename treats the entered filename literally and moves companions through the reviewed runner");
		iw3_undo_report_init(&report);
		iw3_undo_history_undo(d_hist, &report);
		iw3_check(t,
		          report.restored == 4 && report.failed == 0 && file_equals(d_src, "direct") &&
		              file_equals(d_sc, "direct metadata"),
		          "direct Rename uses the same application-wide bundle undo");
		iw3_undo_report_free(&report);
		iw3_task_plan_free(plans);
		iw3_undo_history_destroy(d_hist);
	}
}

static void test_undo_directory_merges(dd_test* t, dd_string root)
{
	uint8_t err_buf[IW3_LINE_CAP];
	iw3_undo_report report;
	/* Directory merges */
	for (int arrival = 0; arrival < 2; ++arrival)
	{
		char mr_buf[IW3_PATH_CAP], fr_buf[IW3_PATH_CAP], to_buf[IW3_PATH_CAP];
		char fn_buf[IW3_PATH_CAP], tn_buf[IW3_PATH_CAP], mh_buf[IW3_PATH_CAP];
		dd_string m_root, from, to, from_n, to_n, m_hist_dir;
		join_path(root, arrival ? "merge-with-arrival" : "merge", mr_buf, sizeof mr_buf, &m_root);
		join_path(m_root, "source", fr_buf, sizeof fr_buf, &from);
		join_path(m_root, "destination", to_buf, sizeof to_buf, &to);
		join_path(from, "nested", fn_buf, sizeof fn_buf, &from_n);
		join_path(to, "nested", tn_buf, sizeof tn_buf, &to_n);
		join_path(m_root, "history", mh_buf, sizeof mh_buf, &m_hist_dir);
		(void)sys_dir_create(m_root, NULL);
		(void)sys_dir_create(from, NULL);
		(void)sys_dir_create(from_n, NULL);
		(void)sys_dir_create(to, NULL);

		char fp_buf[IW3_PATH_CAP], fpx_buf[IW3_PATH_CAP], fnc_buf[IW3_PATH_CAP], tp_buf[IW3_PATH_CAP];
		char tpx_buf[IW3_PATH_CAP], tnc_buf[IW3_PATH_CAP], tk_buf[IW3_PATH_CAP], ta_buf[IW3_PATH_CAP];
		dd_string f_photo, f_photox, f_child, t_photo, t_photox, t_child, t_keep, t_arr;
		join_path(from, "photo.bin", fp_buf, sizeof fp_buf, &f_photo);
		join_path(from, "photo.bin.xmp", fpx_buf, sizeof fpx_buf, &f_photox);
		join_path(from_n, "child.bin", fnc_buf, sizeof fnc_buf, &f_child);
		join_path(to, "photo.bin", tp_buf, sizeof tp_buf, &t_photo);
		join_path(to, "photo.bin.xmp", tpx_buf, sizeof tpx_buf, &t_photox);
		join_path(to_n, "child.bin", tnc_buf, sizeof tnc_buf, &t_child);
		join_path(to, "keep.bin", tk_buf, sizeof tk_buf, &t_keep);
		join_path(to_n, "arrival.bin", ta_buf, sizeof ta_buf, &t_arr);
		(void)write_text_file(f_photo, "photo");
		(void)write_text_file(f_photox, "photo metadata");
		(void)write_text_file(f_child, "child");
		(void)write_text_file(t_photo, "old photo");
		(void)write_text_file(t_keep, "unrelated original");

		iw3_undo_history* m_hist = iw3_undo_history_create(m_hist_dir, NULL);
		iw3_undo_batch* merge = iw3_undo_history_begin(m_hist, iw3_cs("Move into existing directory"));
		iw3_check(t,
		          iw3_undo_batch_protect_directory(merge, from, dd_slice_of(err_buf, sizeof err_buf)) &&
		              iw3_undo_batch_protect_directory(merge, from_n, dd_slice_of(err_buf, sizeof err_buf)) &&
		              iw3_undo_batch_protect_directory(merge, to_n, dd_slice_of(err_buf, sizeof err_buf)),
		          "directory merges protect source nodes and newly created nodes, not the existing destination tree");
		(void)sys_dir_create(to_n, NULL);
		iw3_check(t, iw3_undo_batch_completed(merge, (dd_view_string){&to_n, 1}, dd_slice_of(err_buf, sizeof err_buf)),
		          "a new empty destination node is recorded immediately");

		const dd_string f_rels[3] = {f_photo, f_photox, f_child};
		const dd_string t_rels[3] = {t_photo, t_photox, t_child};
		for (int i = 0; i < 3; ++i)
		{
			const iw3_undo_transfer_result tr = iw3_undo_transfer_file(merge, f_rels[i], t_rels[i], true,
			                                                           path_exists(t_rels[i]), NULL, NULL, NULL, NULL);
			const bool transfer_ok = tr.status == DD_OK && tr.destination_completed && tr.source_removed;
			char transfer_error[1024];
			(void)snprintf(transfer_error, sizeof transfer_error, "%.*s -> %.*s: %s", (int)f_rels[i].len,
			               (const char*)f_rels[i].p, (int)t_rels[i].len, (const char*)t_rels[i].p, tr.detail);
			iw3_check(t, transfer_ok, transfer_ok ? "each successful file mutation of a directory Move is recorded "
			                                      "independently"
			                                    : transfer_error);
		}
		(void)write_text_file(t_keep, "unrelated user edit");
		if (arrival)
		{
			(void)write_text_file(t_arr, "new user file");
		}
		(void)iw3_undo_batch_remove_directory(merge, from_n, dd_slice_of(err_buf, sizeof err_buf));
		(void)iw3_undo_batch_remove_directory(merge, from, dd_slice_of(err_buf, sizeof err_buf));
		const dd_string done_paths[6] = {f_photo, t_photo, f_photox, t_photox, f_child, t_child};
		const bool finished =
			iw3_undo_batch_completed_mutated(merge, (dd_view_string){done_paths, 6}, (dd_view_string){NULL, 0},
		                                    dd_slice_of(err_buf, sizeof err_buf)) &&
			iw3_undo_batch_finish(merge, dd_slice_of(err_buf, sizeof err_buf));
		iw3_check(t, finished, finished ? "finishing a merged transfer never captures untouched destination-tree contents"
		                                : (const char*)err_buf);
		iw3_undo_batch_release(merge);

		iw3_undo_report_init(&report);
		iw3_undo_history_undo(m_hist, &report);
		if (!arrival)
		{
			iw3_check(t, report.failed == 0 && !path_exists(to_n),
			          "created destination directories are removed only after their owned files have been undone");
		}
		iw3_undo_report_free(&report);
		iw3_undo_history_destroy(m_hist);
	}

	/* Copied directory + rename + undo */
	for (int user_arrival = 0; user_arrival < 2; ++user_arrival)
	{
		char cr_buf[256], src_buf[256], cf_buf[256], rf_buf[256], ch_buf[256], it_buf[256], ub_buf[256];
		dd_string c_root, src, c_folder, r_folder, c_hist_dir, item, u_bin;
		join_path(root, user_arrival ? "copy-rename-user-child" : "copy-rename", cr_buf, sizeof cr_buf, &c_root);
		(void)sys_dir_create(c_root, NULL);
		join_path(c_root, "source.bin", src_buf, sizeof src_buf, &src);
		join_path(c_root, "copied", cf_buf, sizeof cf_buf, &c_folder);
		join_path(c_root, "renamed", rf_buf, sizeof rf_buf, &r_folder);
		join_path(c_root, "history", ch_buf, sizeof ch_buf, &c_hist_dir);
		join_path(c_folder, "item.bin", it_buf, sizeof it_buf, &item);
		join_path(c_folder, "user.bin", ub_buf, sizeof ub_buf, &u_bin);
		(void)write_text_file(src, "copied bytes");

		iw3_undo_history* c_hist = iw3_undo_history_create(c_hist_dir, NULL);
		iw3_undo_batch* copy = iw3_undo_history_begin(c_hist, iw3_cs("Copy folder fixture"));
		const bool prot_node = iw3_undo_batch_protect_directory(copy, c_folder, dd_slice_of(err_buf, sizeof err_buf));
		iw3_check(t, prot_node, "the copied directory's absent node is protected");
		if (prot_node)
		{
			(void)sys_dir_create(c_folder, NULL);
			iw3_check(t,
			          iw3_undo_batch_completed(copy, (dd_view_string){&c_folder, 1},
			                                   dd_slice_of(err_buf, sizeof err_buf)),
			          "directory creation records only the node before files are added");
			const iw3_undo_transfer_result tr = iw3_undo_transfer_file(copy, src, item, false, false, NULL, NULL, NULL,
			                                                           NULL);
			iw3_check(t, tr.status == DD_OK && iw3_undo_batch_finish(copy, dd_slice_of(err_buf, sizeof err_buf)),
			          "a copied file and its created directory are recorded");
			iw3_undo_batch_release(copy);

			iw3_undo_batch* ren = iw3_undo_history_begin(c_hist, iw3_cs("Rename copied folder"));
			const dd_string ren_paths[2] = {c_folder, r_folder};
			const bool prot_ren = iw3_undo_batch_protect(ren, (dd_view_string){ren_paths, 2},
			                                             dd_slice_of(err_buf, sizeof err_buf));
			if (!prot_ren)
			{
				iw3_check(t, false, (const char*)err_buf);
			}
			iw3_check(t, prot_ren, "the copied directory can subsequently be renamed");
			if (prot_ren)
			{
				iw3_check(t,
				          iw3_move_file_to(c_folder, r_folder, false, NULL, NULL, NULL) == DD_OK &&
				              iw3_undo_batch_completed(ren, (dd_view_string){ren_paths, 2},
				                                       dd_slice_of(err_buf, sizeof err_buf)) &&
				              iw3_undo_batch_finish(ren, dd_slice_of(err_buf, sizeof err_buf)),
				          "the later folder rename is recorded");
				iw3_undo_batch_release(ren);

				iw3_undo_report_init(&report);
				iw3_undo_history_undo(c_hist, &report);
				iw3_check(t, report.failed == 0 && report.conflicts == 0 && file_equals(item, "copied bytes"),
				          "Undo Rename restores the copied directory and rebases its node identity");
				iw3_undo_report_free(&report);

				if (user_arrival)
				{
					(void)write_text_file(u_bin, "user bytes");
				}
				iw3_undo_report_init(&report);
				iw3_undo_history_undo(c_hist, &report);
				iw3_check(t, report.conflicts == 0 && !path_exists(item),
				          "Undo Copy can remove its files after the directory was restored by Undo Rename");
				if (user_arrival)
				{
					iw3_check(t, report.failed == 1 && file_equals(u_bin, "user bytes"),
					          "rebasing a created directory never grants ownership of a newly arrived child");
				}
				iw3_undo_report_free(&report);
			}
			else
			{
				iw3_undo_batch_release(ren);
			}
		}
		else
		{
			iw3_undo_batch_release(copy);
		}
		iw3_undo_history_destroy(c_hist);
	}
}

static void test_undo_photo_edit(dd_test* t, dd_string root)
{
	iw3_undo_report report;
	/* Real Photo Edit undo */
	{
		iw3_image* edit_img = iw3_image_create(DD_PIXEL_BGRA8, 4, 4);
		if (edit_img != NULL)
		{
			uint32_t* px = (uint32_t*)edit_img->pixels.pixels;
			for (size_t i = 0; i < 16; ++i)
			{
				px[i] = 0xff405060u;
			}
		}
		char es_buf[256], eh_buf[256], ec_buf[256];
		dd_string edit_src, edit_hist_dir, edit_copy;
		join_path(root, "undo-edit.png", es_buf, sizeof es_buf, &edit_src);
		join_path(root, "photo-edit-history", eh_buf, sizeof eh_buf, &edit_hist_dir);
		join_path(root, "undo-edit-copy.png", ec_buf, sizeof ec_buf, &edit_copy);

		const bool encoded_ok = edit_img != NULL && iw3_save_image(edit_img, edit_src, IW3_SAVE_PNG, NULL, false, NULL,
		                                                           NULL, NULL, dd_slice_u8_make(NULL, 0));
		iw3_check(t, encoded_ok, "the real Photo Edit undo fixture is encoded");

		iw3_array orig_edit_bytes;
		iw3_array_init(&orig_edit_bytes, sizeof(uint8_t));
		(void)iw3_test_read_bytes(edit_src, &orig_edit_bytes);

		iw3_undo_history* edit_hist = iw3_undo_history_create(edit_hist_dir, NULL);
		iw3_undo_history* prev_hist = iw3_undo_set_history(edit_hist);
		iw3_edit_view_prepare_for_tests(edit_src, edit_img);
		(void)iw3_edit_view_save_to(edit_src, true);
		iw3_edit_view_reset();
		(void)iw3_undo_set_history(prev_hist);

		iw3_undo_report_init(&report);
		iw3_undo_history_undo(edit_hist, &report);
		iw3_array after_edit_bytes;
		iw3_array_init(&after_edit_bytes, sizeof(uint8_t));
		(void)iw3_test_read_bytes(edit_src, &after_edit_bytes);
		iw3_check(t,
		          report.restored == 1 && report.failed == 0 &&
		              dd_string_eq(dd_string_make(after_edit_bytes.p, after_edit_bytes.count),
		                           dd_string_make(orig_edit_bytes.p, orig_edit_bytes.count)),
		          "application-wide Undo restores the exact original bytes after Photo Edit Save");
		iw3_array_free(&after_edit_bytes);
		iw3_undo_report_free(&report);

		prev_hist = iw3_undo_set_history(edit_hist);
		iw3_edit_view_prepare_for_tests(edit_src, edit_img);
		const bool save_as_ok = iw3_edit_view_save_to(edit_copy, false);
		iw3_check(t, save_as_ok && iw3_undo_history_can_undo(edit_hist),
		          "Photo Edit Save as records its new output without claiming the source");
		iw3_edit_view_lose_decode_for_tests();
		const bool failed_save = !iw3_edit_view_save_to(edit_copy, false);
		iw3_check(t, failed_save && iw3_undo_history_can_undo(edit_hist),
		          "a failed Photo Edit save does not replace the preceding successful history entry");
		iw3_edit_view_reset();
		(void)iw3_undo_set_history(prev_hist);

		iw3_undo_report_init(&report);
		iw3_undo_history_undo(edit_hist, &report);
		iw3_array final_edit_bytes;
		iw3_array_init(&final_edit_bytes, sizeof(uint8_t));
		(void)iw3_test_read_bytes(edit_src, &final_edit_bytes);
		iw3_check(t,
		          report.restored == 1 && report.failed == 0 && !path_exists(edit_copy) &&
		              dd_string_eq(dd_string_make(final_edit_bytes.p, final_edit_bytes.count),
		                           dd_string_make(orig_edit_bytes.p, orig_edit_bytes.count)),
		          "Undo of Photo Edit Save as removes only its verified output");
		iw3_array_free(&final_edit_bytes);
		iw3_array_free(&orig_edit_bytes);
		iw3_undo_report_free(&report);
		iw3_undo_history_destroy(edit_hist);
		iw3_image_release(edit_img);
	}
}

typedef struct undo_test_storage
{
	uint8_t root[IW3_PATH_CAP];
	iw3_task_plan plans[2];
} undo_test_storage;

void iw3_test_undo(dd_test* t)
{
	iw3_section(t, "Application-wide session undo and retained originals");
	if (!iw3_test_file_identities_known())
	{
		iw3_test_skip_without_identities(t, "Session undo");
		return;
	}
	if (!iw3_test_pinned_moves_known())
	{
		iw3_skip(t, "Session undo: libdesktop does not rename a file by its pinning handle on this system");
		return;
	}

	undo_test_storage* const storage = dd_alloc(t->alloc, sizeof *storage);
	iw3_check(t, storage != NULL, "undo fixture storage is available");
	if (storage == NULL)
	{
		return;
	}
	const dd_string root = iw3_test_fixture_folder("undo-test-fixture",
	                                               dd_slice_of(storage->root, sizeof storage->root));
	const bool owned = root.len != 0 && sys_dir_create(root, NULL) == DD_OK;
	iw3_check(t, owned, "the undo fixture is created in the run's own folder");
	if (!owned)
	{
		dd_free(t->alloc, storage, sizeof *storage);
		return;
	}

	char orig_buf[256];
	char hist_buf[256];
	dd_string original;
	dd_string hist_dir;
	join_path(root, "original.bin", orig_buf, sizeof orig_buf, &original);
	join_path(root, "history", hist_buf, sizeof hist_buf, &hist_dir);

	iw3_undo_history* const history = iw3_undo_history_create(hist_dir, NULL);
	iw3_check(t, history != NULL, "undo history is available");
	if (history == NULL)
	{
		remove_dir_tree(root);
		dd_free(t->alloc, storage, sizeof *storage);
		return;
	}
	test_undo_originals(t, root, original, hist_dir, history);
	test_undo_transfers(t, root, storage->plans);
	test_undo_renames(t, root, storage->plans);
	test_undo_rename_descendants(t, root, storage->plans);
	test_undo_direct_rename(t, root, storage->plans);
	test_undo_directory_merges(t, root);
	test_undo_photo_edit(t, root);

	/* Retained history across restart */
	char ret_buf[256];
	dd_string retained;
	join_path(root, "retained-history", ret_buf, sizeof ret_buf, &retained);
	iw3_undo_history* session = iw3_undo_history_create(retained, NULL);
	replace_fixture(t, session, root, original, "session edit");
	iw3_undo_history_destroy(session);
	iw3_undo_history* restarted = iw3_undo_history_create(retained, NULL);
	iw3_check(t, !iw3_undo_history_can_undo(restarted) && count_dir_entries(t, retained) > 0,
	          "restart never replays stale operations or deletes their retained recovery originals");
	iw3_undo_history_destroy(restarted);

	iw3_undo_history_destroy(history);
	remove_dir_tree(root);
	dd_free(t->alloc, storage, sizeof *storage);
}
