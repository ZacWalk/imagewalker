// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared review list for Convert and Rename, carrying forward the task review in TaskView.cpp.

#include "view_list.h"

#include "app.h"
#include "app_command_ids.h"
#include "libdesktop/platform/clipboard.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/ui/command.h"

#include <stdio.h>

/* ---- Collision policy helpers -------------------------------------------------------------------------------- */

iw3_collision_policy iw3_collision_policy_clamp(iw3_collision_policy value, bool allow_auto_rename,
                                                bool allow_block_and_skip)
{
	if (!allow_auto_rename && value == IW3_COLLISION_AUTO_RENAME)
	{
		value = IW3_COLLISION_SKIP;
	}
	if (!allow_block_and_skip && (value == IW3_COLLISION_BLOCK || value == IW3_COLLISION_SKIP))
	{
		value = allow_auto_rename ? IW3_COLLISION_AUTO_RENAME : IW3_COLLISION_REPLACE;
	}
	return value;
}

uint32_t iw3_collision_policy_to_radio(iw3_collision_policy policy)
{
	switch (policy)
	{
	case IW3_COLLISION_BLOCK: return IW3_COLLISION_RADIO_BLOCK;
	case IW3_COLLISION_SKIP: return IW3_COLLISION_RADIO_SKIP;
	case IW3_COLLISION_REPLACE: return IW3_COLLISION_RADIO_REPLACE;
	case IW3_COLLISION_AUTO_RENAME: return IW3_COLLISION_RADIO_AUTO_RENAME;
	}
	return IW3_COLLISION_RADIO_AUTO_RENAME;
}

iw3_collision_policy iw3_collision_policy_from_radio(uint32_t radio_id, bool allow_block_and_skip)
{
	switch (radio_id)
	{
	case IW3_COLLISION_RADIO_SKIP: return IW3_COLLISION_SKIP;
	case IW3_COLLISION_RADIO_REPLACE: return IW3_COLLISION_REPLACE;
	case IW3_COLLISION_RADIO_AUTO_RENAME: return IW3_COLLISION_AUTO_RENAME;
	case IW3_COLLISION_RADIO_BLOCK:
	default: return allow_block_and_skip ? IW3_COLLISION_BLOCK : IW3_COLLISION_AUTO_RENAME;
	}
}

/* ---- Field table setup --------------------------------------------------------------------------------------- */

static void rebuild_fields(iw3_view_list* list)
{
	memset(list->fields, 0, sizeof list->fields);

	list->fields[0].use = UI_USE_KEY;
	list->fields[0].type = UI_TYPE_U64;
	list->fields[0].at = (uint32_t)offsetof(iw3_list_row, key);

	list->fields[1].use = UI_USE_STATE;
	list->fields[1].type = UI_TYPE_U8;
	list->fields[1].at = (uint32_t)offsetof(iw3_list_row, ui_state);

	const uint32_t shown_cols = iw3_view_list_column_count(list);

	for (uint32_t c = 0; c < IW3_LIST_MAX_COLS; ++c)
	{
		ui_field* f = &list->fields[2 + c];
		f->use = UI_USE_COLUMN;
		f->type = UI_TYPE_CHARS;
		f->at = (uint32_t)(offsetof(iw3_list_row, col) + c * IW3_LINE_CAP);
		f->size = IW3_LINE_CAP;

		if (c < list->col_count)
		{
			f->text = list->col_titles[c];
			f->width = c == 0 ? 180u : 220u;
			if (list->col_titles[c].len > 0)
			{
				f->flags |= UI_FIELD_SORT;
			}
		}
		else if (c == list->col_count && list->showing_results)
		{
			f->text = iw3_cs("Status");
			f->width = 120u;
			f->flags |= UI_FIELD_SORT;
		}

		if (c >= shown_cols)
		{
			f->flags |= UI_FIELD_HIDDEN;
		}
	}
}

/* ---- Lifecycle ----------------------------------------------------------------------------------------------- */

void iw3_view_list_init(iw3_view_list* list, ui_view* view, uint32_t table_id, uint32_t col_count)
{
	memset(list, 0, sizeof *list);
	list->view = view;
	list->table_id = table_id;
	list->col_count = (col_count > 0 && col_count < IW3_LIST_MAX_COLS) ? col_count : 3u;
	list->sort_col = -1;
	list->active_work_index = -1;

	for (uint32_t i = 0; i < IW3_LIST_MAX_COLS; ++i)
	{
		list->col_first_ascending[i] = true;
	}

	iw3_array_init(&list->rows, sizeof(iw3_list_row));
	iw3_array_init(&list->order, sizeof(uint32_t));
	rebuild_fields(list);
}

void iw3_view_list_free(iw3_view_list* list)
{
	iw3_array_free(&list->rows);
	iw3_array_free(&list->order);
}

void iw3_view_list_set_columns(iw3_view_list* list, const dd_string titles[IW3_LIST_MAX_COLS],
                               const bool first_ascending[IW3_LIST_MAX_COLS], dd_string empty_message)
{
	for (uint32_t i = 0; i < IW3_LIST_MAX_COLS; ++i)
	{
		list->col_titles[i] = titles != NULL ? titles[i] : iw3_string_empty();
		list->col_first_ascending[i] = first_ascending != NULL ? first_ascending[i] : true;
	}
	list->empty_message = empty_message;
	rebuild_fields(list);
}

void iw3_view_list_activate(iw3_view_list* list)
{
	list->sort_col = -1;
	list->sort_descending = false;
	list->showing_results = false;
	list->refresh_requested = false;
	list->active_work_index = -1;
	rebuild_fields(list);
}

void iw3_view_list_deactivate(iw3_view_list* list)
{
	iw3_view_list_abandon_processing(list);
	iw3_array_free(&list->rows);
	iw3_array_free(&list->order);
	list->status[0] = '\0';
	list->review_status[0] = '\0';
	list->showing_results = false;
	list->refresh_requested = false;
	if (list->view != NULL)
	{
		ui_unbind(list->view, list->table_id);
	}
}

uint32_t iw3_view_list_column_count(const iw3_view_list* list)
{
	const uint32_t total = list->col_count + (list->showing_results ? 1u : 0u);
	return total <= IW3_LIST_MAX_COLS ? total : IW3_LIST_MAX_COLS;
}

/* ---- Sorting & binding --------------------------------------------------------------------------------------- */

typedef struct list_sort_ctx
{
	int32_t col;
	bool descending;
	bool keyed;
} list_sort_ctx;

static int32_t compare_rows(void* ctx_ptr, const void* a_ptr, const void* b_ptr)
{
	const list_sort_ctx* ctx = (const list_sort_ctx*)ctx_ptr;
	const iw3_list_row* a = (const iw3_list_row*)a_ptr;
	const iw3_list_row* b = (const iw3_list_row*)b_ptr;

	if (ctx->col < 0 || (uint32_t)ctx->col >= IW3_LIST_MAX_COLS)
	{
		if (a->result_index < b->result_index)
		{
			return -1;
		}
		if (a->result_index > b->result_index)
		{
			return 1;
		}
		return 0;
	}

	const uint32_t c = (uint32_t)ctx->col;

	if (ctx->keyed)
	{
		const bool has_a = a->has_sort_key[c];
		const bool has_b = b->has_sort_key[c];
		if (!has_a && !has_b)
		{
			return 0;
		}
		if (!has_a)
		{
			return 1;
		}
		if (!has_b)
		{
			return -1;
		}
		int32_t cmp = 0;
		if (a->sort_keys[c] < b->sort_keys[c])
		{
			cmp = -1;
		}
		else if (a->sort_keys[c] > b->sort_keys[c])
		{
			cmp = 1;
		}
		return ctx->descending ? -cmp : cmp;
	}

	const dd_string ta = dd_string_cstr(a->col[c]);
	const dd_string tb = dd_string_cstr(b->col[c]);
	if (ta.len == 0 && tb.len == 0)
	{
		return 0;
	}
	if (ta.len == 0)
	{
		return 1;
	}
	if (tb.len == 0)
	{
		return -1;
	}

	const int32_t cmp = txt_icmp(ta, tb);
	return ctx->descending ? -cmp : cmp;
}

void iw3_view_list_apply_sort(iw3_view_list* list)
{
	const size_t n = list->rows.count;
	if (iw3_array_reserve(&list->order, n) != DD_OK)
	{
		return;
	}
	list->order.count = n;
	uint32_t* ord = (uint32_t*)list->order.p;
	for (size_t i = 0; i < n; ++i)
	{
		ord[i] = (uint32_t)i;
	}

	if (n == 0)
	{
		return;
	}

	const uint32_t shown = iw3_view_list_column_count(list);
	if (list->sort_col < 0 || (uint32_t)list->sort_col >= shown)
	{
		list->sort_col = -1;
		list->sort_descending = false;
	}

	list_sort_ctx ctx;
	ctx.col = list->sort_col;
	ctx.descending = list->sort_descending;
	ctx.keyed = false;

	if (ctx.col >= 0)
	{
		const iw3_list_row* rows = (const iw3_list_row*)list->rows.p;
		for (size_t i = 0; i < n; ++i)
		{
			if (rows[i].has_sort_key[ctx.col])
			{
				ctx.keyed = true;
				break;
			}
		}
	}

	(void)iw3_sort_indexes(dd_slice_u32_make(ord, n), iw3_array_bytes(&list->rows), sizeof(iw3_list_row), compare_rows,
	                       &ctx);
}

void iw3_view_list_bind(iw3_view_list* list)
{
	if (list->view == NULL || !ui_view_shown(list->view))
	{
		return;
	}

	rebuild_fields(list);

	ui_table_state* ts = (ui_table_state*)ui_state(list->view, list->table_id);
	if (ts != NULL)
	{
		ts->sorted_by = list->sort_col >= 0 ? list->fields[2 + list->sort_col].at + 1u : 0u;
		ts->descending = list->sort_descending ? 1u : 0u;
	}

	ui_binding b;
	memset(&b, 0, sizeof b);
	b.fields = list->fields;
	b.field_count = IW3_LIST_MAX_COLS + 2;
	b.records = list->rows.p;
	b.count = (uint32_t)list->rows.count;
	b.stride = (uint32_t)sizeof(iw3_list_row);
	b.order = (const uint32_t*)list->order.p;
	b.order_count = (uint32_t)list->order.count;
	(void)ui_bind(list->view, list->table_id, b);
}

dd_status iw3_view_list_review_rows(iw3_view_list* list, iw3_list_row_view rows)
{
	iw3_array_clear(&list->rows);
	dd_status st = DD_OK;
	if (rows.len > 0)
	{
		st = iw3_array_append(&list->rows, (dd_view_u8){(const uint8_t*)rows.p, rows.len * sizeof(iw3_list_row)});
	}
	iw3_list_row* dst = (iw3_list_row*)list->rows.p;
	for (size_t i = 0; i < list->rows.count; ++i)
	{
		dst[i].result_index = (int32_t)i;
		if (dst[i].key == 0)
		{
			dst[i].key = (uint64_t)(i + 1);
		}
		dst[i].ui_state = 0;
	}

	/* Bound when memory ran out too: the table never keeps rows the list no longer holds. */
	iw3_view_list_apply_sort(list);
	iw3_view_list_bind(list);
	return st;
}

void iw3_view_list_sort(iw3_view_list* list, int32_t col, bool descending)
{
	list->sort_col = col;
	list->sort_descending = descending;
	iw3_view_list_apply_sort(list);
	iw3_view_list_bind(list);
}

void iw3_view_list_click_heading(iw3_view_list* list, uint32_t field_index)
{
	if (field_index < 2)
	{
		return;
	}
	const int32_t col = (int32_t)(field_index - 2);
	if ((uint32_t)col >= iw3_view_list_column_count(list))
	{
		return;
	}

	const bool first_asc = (uint32_t)col < list->col_count ? list->col_first_ascending[col] : true;

	if (list->sort_col != col)
	{
		iw3_view_list_sort(list, col, !first_asc);
	}
	else if (list->sort_descending == !first_asc)
	{
		iw3_view_list_sort(list, col, first_asc);
	}
	else
	{
		iw3_view_list_sort(list, -1, false);
	}
}

/* ---- Processing & progress ----------------------------------------------------------------------------------- */

void iw3_view_list_begin_processing(iw3_view_list* list, size_t total)
{
	iw3_cancel_begin(&list->processing_cancel);
	list->processing_cancel_gen = iw3_cancel_current(&list->processing_cancel);
	++list->processing_generation;
	list->processing_active = true;
	list->progress_done = 0;
	list->progress_total = (int64_t)total;
	list->active_work_index = -1;
	list->showing_results = false;
	iw3_frame_work_progress(list, 0, (int64_t)total);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_REDRAW | IW3_VIEW_INVALID_COMMAND_STATE |
	                          IW3_VIEW_INVALID_APP_LAYOUT);
}

int32_t iw3_view_list_row_for_work_index(const iw3_view_list* list, size_t work_index)
{
	if (work_index > (size_t)INT32_MAX)
	{
		return -1;
	}
	const int32_t wanted = (int32_t)work_index;
	const iw3_list_row* rows = (const iw3_list_row*)list->rows.p;
	if (work_index < list->rows.count && rows[work_index].work_index == wanted)
	{
		return (int32_t)work_index;
	}
	for (size_t i = 0; i < list->rows.count; ++i)
	{
		if (rows[i].work_index == wanted)
		{
			return (int32_t)i;
		}
	}
	return -1;
}

void iw3_view_list_processing_work_item(iw3_view_list* list, size_t work_index, size_t work_position)
{
	if (!list->processing_active)
	{
		return;
	}
	const int32_t row_index = iw3_view_list_row_for_work_index(list, work_index);
	if (row_index < 0 || (size_t)row_index >= list->rows.count)
	{
		return;
	}

	list->active_work_index = (int32_t)work_index;
	list->progress_done = (int64_t)work_position;
	iw3_frame_work_progress(list, list->progress_done, list->progress_total);

	if (list->view != NULL && ui_view_shown(list->view))
	{
		const iw3_list_row* row = (const iw3_list_row*)iw3_array_at(&list->rows, (size_t)row_index);
		ui_reveal(list->view, list->table_id, row->key);
		ui_changed(list->view, list->table_id, row->key);
	}

	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_REDRAW);
}

void iw3_view_list_end_processing(iw3_view_list* list)
{
	list->processing_active = false;
	list->progress_done = 0;
	list->progress_total = 0;
	list->active_work_index = -1;
	iw3_frame_work_finished(list);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_REDRAW | IW3_VIEW_INVALID_COMMAND_STATE |
	                          IW3_VIEW_INVALID_APP_LAYOUT);
}

bool iw3_view_list_cancel_processing(iw3_view_list* list)
{
	if (!list->processing_active)
	{
		return false;
	}
	iw3_cancel_begin(&list->processing_cancel);
	return true;
}

void iw3_view_list_abandon_processing(iw3_view_list* list)
{
	++list->processing_generation;
	iw3_cancel_begin(&list->processing_cancel);
	list->processing_active = false;
	list->progress_done = 0;
	list->progress_total = 0;
	list->active_work_index = -1;
	iw3_frame_work_finished(list);
}

iw3_view_progress iw3_view_list_progress(const iw3_view_list* list)
{
	iw3_view_progress p;
	p.done = list->progress_done;
	p.total = list->progress_total;
	p.shown = list->processing_active;
	return p;
}

void iw3_view_list_reload(iw3_view_list* list)
{
	list->refresh_requested = true;
}

bool iw3_view_list_should_refresh_from_source(iw3_view_list* list)
{
	const bool requested = list->refresh_requested;
	list->refresh_requested = false;
	return requested || !list->showing_results;
}

/* ---- Results & summaries ------------------------------------------------------------------------------------- */

dd_string iw3_view_list_format_operation_summary(iw3_view_operation_result_view results, dd_slice_u8 out)
{
	size_t succeeded = 0;
	size_t failed = 0;
	size_t skipped = 0;
	size_t canceled = 0;

	for (size_t i = 0; i < results.len; ++i)
	{
		switch (results.p[i].status)
		{
		case IW3_ITEM_SUCCESS: ++succeeded; break;
		case IW3_ITEM_FAIL: ++failed; break;
		case IW3_ITEM_IGNORE: ++skipped; break;
		case IW3_ITEM_CANCEL: ++canceled; break;
		}
	}

	if (out.len > 0)
	{
		out.p[0] = '\0';
	}

	char part[IW3_LINE_CAP];
	bool first_part = true;

	const struct
	{
		size_t count;
		const char* label;
	} parts[4] = {
		{succeeded, "succeeded"},
		{failed, "failed"},
		{skipped, "skipped"},
		{canceled, "not run"},
	};

	for (size_t i = 0; i < 4; ++i)
	{
		if (parts[i].count == 0)
		{
			continue;
		}
		const int n = snprintf(part, sizeof part, "%zu %s", parts[i].count, parts[i].label);
		if (n > 0)
		{
			if (!first_part)
			{
				iw3_text_append(out, iw3_cs(", "));
			}
			iw3_text_append(out, dd_string_make((const uint8_t*)part, (size_t)n));
			first_part = false;
		}
	}

	return iw3_text_of(dd_view_of(out.p, out.len));
}

dd_string iw3_view_list_conclude_run(dd_string summary, dd_string message, dd_string review_status, dd_slice_u8 out)
{
	if (summary.len == 0)
	{
		return iw3_text_copy(out, message.len > 0 ? message : review_status);
	}
	if (message.len == 0)
	{
		return iw3_text_copy(out, summary);
	}
	iw3_text_copy(out, summary);
	iw3_text_append(out, iw3_cs(" - "));
	return iw3_text_append(out, message);
}

void iw3_view_list_show_statuses(iw3_view_list* list, iw3_item_status_view statuses)
{
	static const uint32_t color_success = UINT32_C(0xFF58C96F);
	static const uint32_t color_fail = UINT32_C(0xFF2B1CE0);
	static const uint32_t color_muted = UINT32_C(0xFF888888);

	const uint32_t status_col = list->col_count;
	iw3_list_row* rows = (iw3_list_row*)list->rows.p;

	for (size_t i = 0; i < list->rows.count; ++i)
	{
		iw3_list_row* row = &rows[i];
		const int32_t idx = row->result_index;
		const iw3_item_status st = (idx >= 0 && (size_t)idx < statuses.len) ? statuses.p[(size_t)idx] : IW3_ITEM_CANCEL;

		row->icons[status_col] = IW3_ICON_NONE;
		switch (st)
		{
		case IW3_ITEM_SUCCESS:
			iw3_text_copy(dd_slice_of(row->col[status_col], IW3_LINE_CAP), iw3_cs("Success"));
			row->text_color[status_col] = color_success;
			break;
		case IW3_ITEM_FAIL:
			iw3_text_copy(dd_slice_of(row->col[status_col], IW3_LINE_CAP), iw3_cs("Failed"));
			row->text_color[status_col] = color_fail;
			break;
		case IW3_ITEM_IGNORE:
			iw3_text_copy(dd_slice_of(row->col[status_col], IW3_LINE_CAP), iw3_cs("Skipped"));
			row->text_color[status_col] = color_muted;
			break;
		case IW3_ITEM_CANCEL:
			iw3_text_copy(dd_slice_of(row->col[status_col], IW3_LINE_CAP), iw3_cs("Not run"));
			row->text_color[status_col] = color_muted;
			break;
		}

		if (st == IW3_ITEM_IGNORE || st == IW3_ITEM_CANCEL)
		{
			for (uint32_t c = 0; c < list->col_count; ++c)
			{
				row->text_color[c] = color_muted;
			}
		}
	}

	list->showing_results = true;
	iw3_view_list_bind(list);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);
}

dd_string iw3_view_list_show_results(iw3_view_list* list, iw3_view_operation_result_view results,
                                     dd_slice_u8 out_summary)
{
	iw3_array statuses;
	iw3_array_init(&statuses, sizeof(iw3_item_status));
	if (iw3_array_reserve(&statuses, results.len) == DD_OK)
	{
		for (size_t i = 0; i < results.len; ++i)
		{
			iw3_item_status* s = (iw3_item_status*)iw3_array_push(&statuses);
			if (s != NULL)
			{
				*s = results.p[i].status;
			}
		}
	}
	iw3_view_list_show_statuses(list, (iw3_item_status_view){(const iw3_item_status*)statuses.p, statuses.count});
	iw3_array_free(&statuses);
	return iw3_view_list_format_operation_summary(results, out_summary);
}

/* ---- Clipboard copy & escape & shared events ----------------------------------------------------------------- */

bool iw3_view_list_copy_rows(const iw3_view_list* list)
{
	if (list->rows.count == 0)
	{
		return false;
	}

	const iw3_list_row* rows = (const iw3_list_row*)list->rows.p;
	const uint32_t* ord = (const uint32_t*)list->order.p;
	const size_t ord_count = list->order.count;

	bool any_selected = false;
	for (size_t pos = 0; pos < ord_count; ++pos)
	{
		if ((rows[ord[pos]].ui_state & UI_ITEM_SELECTED) != 0)
		{
			any_selected = true;
			break;
		}
	}

	iw3_array text;
	iw3_array_init(&text, sizeof(uint8_t));
	const uint32_t columns = iw3_view_list_column_count(list);

	for (size_t pos = 0; pos < ord_count; ++pos)
	{
		const iw3_list_row* row = &rows[ord[pos]];
		if (any_selected && (row->ui_state & UI_ITEM_SELECTED) == 0)
		{
			continue;
		}

		if (text.count > 0)
		{
			const uint8_t crlf[2] = {'\r', '\n'};
			(void)iw3_array_append(&text, (dd_view_u8){crlf, 2});
		}

		bool first = true;
		for (uint32_t c = 0; c < columns; ++c)
		{
			if (c < list->col_count && list->col_titles[c].len == 0)
			{
				continue;
			}
			if (!first)
			{
				const uint8_t tab = '\t';
				(void)iw3_array_append(&text, (dd_view_u8){&tab, 1});
			}
			const dd_string s = dd_string_cstr(row->col[c]);
			if (s.len > 0)
			{
				(void)iw3_array_append(&text, (dd_view_u8){s.p, s.len});
			}
			first = false;
		}
	}

	const bool copied = text.count > 0;
	if (copied)
	{
		pf_clip_data clip;
		memset(&clip, 0, sizeof clip);
		clip.text = (dd_string){text.p, text.count};
		(void)pf_clipboard_set(&clip);
	}
	iw3_array_free(&text);
	return copied;
}

bool iw3_view_list_escape(iw3_view_list* list)
{
	bool any = false;
	iw3_list_row* rows = (iw3_list_row*)list->rows.p;
	for (size_t i = 0; i < list->rows.count; ++i)
	{
		if ((rows[i].ui_state & (UI_ITEM_SELECTED | UI_ITEM_FOCUSED)) != 0)
		{
			rows[i].ui_state &= (uint8_t)~(UI_ITEM_SELECTED | UI_ITEM_FOCUSED);
			any = true;
		}
	}
	if (any)
	{
		iw3_view_list_bind(list);
	}
	return any;
}

uint32_t iw3_view_list_handle_event(iw3_view_list* list, const ui_event* e, ui_reply* reply)
{
	(void)reply;
	if (e->type == UI_EV_SORT && e->id == list->table_id)
	{
		iw3_view_list_click_heading(list, e->in.sort.field);
		return UI_DONE;
	}
	if (e->type == UI_EV_COMMAND && (e->id == UI_CMD_COPY || e->id == IW3_CMD_COPY))
	{
		if (iw3_view_list_copy_rows(list))
		{
			return UI_DONE;
		}
	}
	return UI_DEFAULT;
}

void iw3_view_list_confirm_exit_while_processing(iw3_view_list* list, dd_string operation_title, iw3_dialog_fn* on_done,
                                                 void* ctx)
{
	if (!list->processing_active)
	{
		if (on_done != NULL)
		{
			on_done(ctx, IW3_DIALOG_OK);
		}
		return;
	}

	char msg[IW3_LINE_CAP];
	const int n = snprintf(msg, sizeof msg,
	                       "Closing now stops %.*s work that has not been done yet. Work already completed stays.",
	                       (int)operation_title.len, (const char*)operation_title.p);
	const dd_string text =
		n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n)
			  : iw3_cs("Closing now stops work that has not been done yet. Work already completed stays.");
	(void)iw3_dialog_confirm(IW3_ICON_HELP, iw3_cs("This operation is still running."), text,
	                         iw3_cs("Cancel operation"), on_done, ctx);
}

/* ---- iw3_view_command_status --------------------------------------------------------------------------------- */

enum
{
	IW3_SHARED_VIEW_COMMAND_STATUS = IW3_SHARED_FIRST_MODULE + 40
};

struct iw3_view_command_status
{
	iw3_shared shared;
	iw3_view_list* list;
	size_t generation;
	const iw3_cancel* cancel;
	uint32_t cancel_gen;

	sys_mutex progress_lock;
	size_t pending_position;
	uint32_t callback_pending;

	uint32_t position;
	uint32_t has_failures;

	sys_mutex results_lock;
	iw3_array results; /* iw3_view_operation_result */

	iw3_ui_parcel completion;
	char completion_message[IW3_LINE_CAP];

	void* hold;
	void (*release_hold)(void* hold);
};

typedef struct status_progress_post
{
	const iw3_view_command_status* status;
} status_progress_post;

static void status_release(iw3_shared* s)
{
	iw3_view_command_status* st = (iw3_view_command_status*)s;
	if (st->hold != NULL && st->release_hold != NULL)
	{
		st->release_hold(st->hold);
		st->hold = NULL;
	}
	iw3_array_free(&st->results);
}

static void discard_status_progress(dd_view_u8 payload)
{
	if (payload.len != sizeof(status_progress_post))
	{
		return;
	}
	status_progress_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	iw3_view_command_status_release(msg.status);
}

static void on_status_progress_ui(dd_view_u8 payload);
static const iw3_disposable_task status_progress_ui_task = {on_status_progress_ui, discard_status_progress};

static void on_status_progress_ui(dd_view_u8 payload)
{
	if (payload.len < sizeof(status_progress_post))
	{
		return;
	}
	status_progress_post post;
	memcpy(&post, payload.p, sizeof post);
	iw3_view_command_status* st = (iw3_view_command_status*)(uintptr_t)post.status;

	sys_mutex_lock_exclusive(&st->progress_lock);
	const size_t pos = st->pending_position;
	st->callback_pending = 0;
	sys_mutex_unlock_exclusive(&st->progress_lock);

	if (st->list != NULL && st->list->processing_generation == st->generation)
	{
		iw3_view_list_processing_work_item(st->list, pos, pos + 1);
	}
	iw3_view_command_status_release(st);
}

static void on_status_complete_ui(iw3_ui_parcel* parcel)
{
	iw3_view_command_status* st = (iw3_view_command_status*)(void*)((uint8_t*)parcel -
	                                                                offsetof(iw3_view_command_status, completion));

	if (st->list != NULL && st->list->processing_generation == st->generation)
	{
		iw3_view_list_end_processing(st->list);

		sys_mutex_lock_exclusive(&st->results_lock);
		const iw3_view_operation_result_view rv = {(const iw3_view_operation_result*)st->results.p, st->results.count};
		char summary_buf[IW3_LINE_CAP];
		const dd_string summary = iw3_view_list_show_results(st->list, rv,
		                                                     dd_slice_of(summary_buf, sizeof summary_buf));
		sys_mutex_unlock_exclusive(&st->results_lock);

		(void)iw3_view_list_conclude_run(summary, dd_string_cstr(st->completion_message),
		                                 dd_string_cstr(st->list->review_status),
		                                 dd_slice_of(st->list->status, sizeof st->list->status));
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}

	iw3_view_command_status_release(st);
}

static void sink_start_item(void* ctx, dd_string name)
{
	(void)name;
	iw3_view_command_status* st = (iw3_view_command_status*)ctx;
	const uint32_t pos = sys_atomic_add_u32(&st->position, 1u);

	sys_mutex_lock_exclusive(&st->progress_lock);
	st->pending_position = (size_t)pos;
	const bool should_post = st->callback_pending == 0;
	if (should_post)
	{
		st->callback_pending = 1u;
	}
	sys_mutex_unlock_exclusive(&st->progress_lock);

	if (should_post)
	{
		status_progress_post post;
		post.status = iw3_view_command_status_retain(st);
		if (iw3_ui_post_disposable(&status_progress_ui_task, IW3_PAYLOAD(post)) != DD_OK)
		{
			sys_mutex_lock_exclusive(&st->progress_lock);
			st->callback_pending = 0;
			sys_mutex_unlock_exclusive(&st->progress_lock);
			iw3_view_command_status_release(st);
		}
	}
}

static void sink_end_item(void* ctx, dd_string name, iw3_item_status status)
{
	iw3_view_command_status* st = (iw3_view_command_status*)ctx;
	if (status == IW3_ITEM_FAIL)
	{
		sys_atomic_store_u32(&st->has_failures, 1u);
	}

	sys_mutex_lock_exclusive(&st->results_lock);
	iw3_view_operation_result* r = (iw3_view_operation_result*)iw3_array_push(&st->results);
	if (r != NULL)
	{
		r->name = iw3_intern(name);
		r->status = status;
	}
	sys_mutex_unlock_exclusive(&st->results_lock);
}

static bool sink_is_canceled(void* ctx)
{
	iw3_view_command_status* st = (iw3_view_command_status*)ctx;
	return iw3_async_exiting() || (st->cancel != NULL && iw3_cancelled(st->cancel, st->cancel_gen));
}

static void sink_complete(void* ctx, dd_string message)
{
	iw3_view_command_status* st = (iw3_view_command_status*)ctx;
	(void)iw3_text_copy(dd_slice_of(st->completion_message, sizeof st->completion_message), message);
	/* The parcel keeps the run alive until the UI receives it, even if the mailbox refuses the post. */
	(void)iw3_view_command_status_retain(st);
	iw3_ui_post_parcel(&st->completion, on_status_complete_ui);
}

iw3_view_command_status* iw3_view_list_make_run_status(iw3_view_list* list, size_t generation, void* hold,
                                                       void (*release_hold)(void* hold))
{
	iw3_view_command_status* st = (iw3_view_command_status*)iw3_shared_alloc(sizeof *st, IW3_SHARED_VIEW_COMMAND_STATUS,
	                                                                         status_release);
	if (st == NULL)
	{
		return NULL;
	}

	st->list = list;
	st->generation = generation;
	st->cancel = &list->processing_cancel;
	st->cancel_gen = list->processing_cancel_gen;
	iw3_array_init(&st->results, sizeof(iw3_view_operation_result));
	st->hold = hold;
	st->release_hold = release_hold;
	return st;
}

iw3_status_sink iw3_view_command_status_sink(iw3_view_command_status* status)
{
	iw3_status_sink s;
	s.ctx = status;
	s.start_item = sink_start_item;
	s.end_item = sink_end_item;
	s.is_canceled = sink_is_canceled;
	s.complete = sink_complete;
	return s;
}

const iw3_view_command_status* iw3_view_command_status_retain(const iw3_view_command_status* status)
{
	if (status == NULL)
	{
		return NULL;
	}
	return (const iw3_view_command_status*)iw3_shared_retain(&status->shared);
}

void iw3_view_command_status_release(const iw3_view_command_status* status)
{
	if (status == NULL)
	{
		return;
	}
	iw3_shared_release(&status->shared);
}
