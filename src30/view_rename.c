// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Batch Rename task view implementation. Provides template-based copy renaming with preview,
// sequential numbering, metadata-driven naming patterns, and grouped sidecar handling (TaskRename.cpp).

#include "view_rename.h"

#include "app.h"
#include "app_command_ids.h"
#include "app_icons.h"
#include "app_settings.h"
#include "app_undo.h"
#include "files.h"
#include "iw3_async.h"
#include "model.h"
#include "model_items.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/number.h"

#include <stdio.h>

/* ---- Control IDs --------------------------------------------------------------------------------------------- */

enum
{
	RENAME_ID_TABLE = 1,
	RENAME_ID_PANEL,
	RENAME_ID_INFO_ICON,
	RENAME_ID_INFO_TITLE,
	RENAME_ID_INFO_DESC,
	RENAME_ID_THUMBS_ROW,
	RENAME_ID_THUMBS_REPEAT,
	RENAME_ID_THUMB_PIC,
	RENAME_ID_THUMBS_OVERFLOW,
	RENAME_ID_SUMMARY,
	RENAME_ID_TEMPLATE_LABEL,
	RENAME_ID_TEMPLATE_EDIT,
	RENAME_ID_TEMPLATE_PRESETS,
	RENAME_ID_START_LABEL,
	RENAME_ID_START_EDIT,
	RENAME_ID_COLLISION_LABEL,
	RENAME_ID_COLLISION_RADIO,
	RENAME_ID_HELP_1,
	RENAME_ID_HELP_2,
	RENAME_ID_HELP_3,
	RENAME_ID_EXAMPLE_TITLE,
	RENAME_ID_EXAMPLE_1,
	RENAME_ID_EXAMPLE_2,
	RENAME_ID_EXAMPLE_3,
	RENAME_ID_MORE_LINK,
	RENAME_ID_SPLIT
};

enum
{
	RENAME_MAX_THUMBS = 7,
	RENAME_MENU_PRESETS = 1001
};

typedef struct rename_thumb_slot
{
	ui_picture_state pic;
} rename_thumb_slot;

/* ---- Static module state ------------------------------------------------------------------------------------- */

typedef struct iw3_view_rename_state
{
	ui_view view;
	ui_table_state table;
	ui_scroll_state panel_scroll;
	ui_split_state split;
	ui_box_state header;
	ui_canvas_state info_icon;
	ui_label_state info_title;
	ui_label_state info_desc;
	ui_repeat_state thumbs_repeat;
	rename_thumb_slot thumbs[RENAME_MAX_THUMBS];
	ui_label_state thumbs_overflow;
	char thumbs_overflow_buf[32];
	ui_label_state summary_label;
	char summary_buf[IW3_LINE_CAP];
	ui_separator_state sep_summary;

	ui_label_state template_label;
	ui_edit_state template_edit;
	char template_buf[IW3_LINE_CAP];
	char template_undo[IW3_LINE_CAP];
	ui_button_state template_presets;

	ui_label_state start_label;
	ui_edit_state start_edit;
	char start_buf[32];
	char start_undo[64];

	ui_label_state collision_label;
	ui_radio_state collision_radio;
	ui_separator_state sep_help;

	ui_label_state help_1;
	ui_label_state help_2;
	ui_label_state help_3;
	ui_label_state example_title;
	ui_label_state example_1;
	ui_label_state example_2;
	ui_label_state example_3;
	ui_button_state more_link;

	iw3_view_list list;
	iw3_array renames;     /* iw3_rename_item */
	iw3_array thumb_paths; /* dd_string (interned) */
	uint64_t analysis_generation;
	bool analysis_valid;
	bool analyzing;
	bool finished;
	bool reviewing;
	char block_reason[IW3_LINE_CAP];
	char title_buf[IW3_LINE_CAP];
	void (*after_move_for_test)(dd_string source, dd_string destination);
} iw3_view_rename_state;

static uint32_t rename_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

static const ui_def rename_def[] = {
	{.kind = UI_SPLIT,
     .children = 2,
     .id = RENAME_ID_SPLIT,
     .state = offsetof(iw3_view_rename_state, split),
     .style = UI_SPLIT_ROW,
     .flags = UI_SPLIT_RATIO,
     .min = 260.0},
	{.kind = UI_TABLE,
     .id = RENAME_ID_TABLE,
     .flags = UI_SCROLL_SPLIT_RAIL,
     .state = offsetof(iw3_view_rename_state, table)},
	{.kind = UI_SCROLL,
     .id = RENAME_ID_PANEL,
     .pad = 12,
     .state = offsetof(iw3_view_rename_state, panel_scroll),
     .children = 1},
	{.kind = UI_COLUMN, .children = 18, .gap = IW3_GAP_CONTROL},
	/* Header card */
	{.kind = UI_COLUMN,
     .children = 2,
     .pad = 8,
     .gap = IW3_GAP_CONTROL,
     .flags = UI_PANEL,
     .state = offsetof(iw3_view_rename_state, header)},
	{.kind = UI_ROW, .children = 2, .gap = 8},
	{.kind = UI_CANVAS,
     .id = RENAME_ID_INFO_ICON,
     .width = 36,
     .height = 36,
     .icon = IW3_ICON_RENAME,
     .state = offsetof(iw3_view_rename_state, info_icon)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_INFO_TITLE,
     .grow = 1,
     .flags = UI_WRAP,
     .style = UI_TEXT_HEADING,
     .text = DD_STR("Rename files"),
     .state = offsetof(iw3_view_rename_state, info_title)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_INFO_DESC,
     .text = DD_STR("Copy the selected files under new names made from a template that can combine text, an "
                    "incrementing number, and metadata properties. The originals stay where they are. Review the new "
                    "names before you run."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_rename_state, info_desc)},
	/* Selection thumbnails + summary */
	{.kind = UI_ROW, .children = 2, .gap = 4, .align = UI_ALIGN_CENTRE},
	{.kind = UI_REPEAT,
     .id = RENAME_ID_THUMBS_REPEAT,
     .style = UI_REPEAT_ROW,
     .gap = 4,
     .extra = offsetof(iw3_view_rename_state, thumbs),
     .extra_capacity = sizeof(((iw3_view_rename_state*)0)->thumbs),
     .stride = sizeof(rename_thumb_slot),
     .state = offsetof(iw3_view_rename_state, thumbs_repeat),
     .children = 1},
	{.kind = UI_PICTURE,
     .id = RENAME_ID_THUMB_PIC,
     .width = 48,
     .height = 48,
     .state = (uint32_t)offsetof(iw3_view_rename_state, thumbs[0].pic)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_THUMBS_OVERFLOW,
     .state = offsetof(iw3_view_rename_state, thumbs_overflow),
     .buffer = offsetof(iw3_view_rename_state, thumbs_overflow_buf),
     .capacity = (uint32_t)sizeof(((iw3_view_rename_state*)0)->thumbs_overflow_buf)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_SUMMARY,
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_rename_state, summary_label),
     .buffer = offsetof(iw3_view_rename_state, summary_buf),
     .capacity = sizeof(((iw3_view_rename_state*)0)->summary_buf)},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_view_rename_state, sep_summary)},
	/* Template */
	{.kind = UI_LABEL,
     .id = RENAME_ID_TEMPLATE_LABEL,
     .text = DD_STR("Template:"),
     .state = offsetof(iw3_view_rename_state, template_label)},
	{.kind = UI_ROW, .children = 2, .gap = 4, .align = UI_ALIGN_CENTRE},
	{.kind = UI_EDIT,
     .id = RENAME_ID_TEMPLATE_EDIT,
     .text = DD_STR("Template"),
     .style = UI_EDIT_PATH,
     .grow = 1,
     .state = offsetof(iw3_view_rename_state, template_edit),
     .buffer = offsetof(iw3_view_rename_state, template_buf),
     .capacity = sizeof(((iw3_view_rename_state*)0)->template_buf),
     .extra = offsetof(iw3_view_rename_state, template_undo),
     .extra_capacity = sizeof(((iw3_view_rename_state*)0)->template_undo)},
	{.kind = UI_BUTTON,
     .id = RENAME_ID_TEMPLATE_PRESETS,
     .style = UI_BUTTON_MENU,
     .icon = IW3_ICON_ADD,
     .group = RENAME_MENU_PRESETS,
     .text = DD_STR("Templates"),
     .flags = UI_TOOLTIP,
     .state = offsetof(iw3_view_rename_state, template_presets)},
	/* Start at */
	{.kind = UI_ROW, .children = 2, .gap = 8, .align = UI_ALIGN_CENTRE},
	{.kind = UI_LABEL,
     .id = RENAME_ID_START_LABEL,
     .text = DD_STR("Start at:"),
     .state = offsetof(iw3_view_rename_state, start_label)},
	{.kind = UI_EDIT,
     .id = RENAME_ID_START_EDIT,
     .text = DD_STR("Start at"),
     .width = 88,
     .state = offsetof(iw3_view_rename_state, start_edit),
     .buffer = offsetof(iw3_view_rename_state, start_buf),
     .capacity = sizeof(((iw3_view_rename_state*)0)->start_buf),
     .extra = offsetof(iw3_view_rename_state, start_undo),
     .extra_capacity = sizeof(((iw3_view_rename_state*)0)->start_undo)},
	/* Collision policy */
	{.kind = UI_LABEL,
     .id = RENAME_ID_COLLISION_LABEL,
     .text = DD_STR("If the destination already exists:"),
     .state = offsetof(iw3_view_rename_state, collision_label)},
	{.kind = UI_RADIO,
     .id = RENAME_ID_COLLISION_RADIO,
     .style = UI_RADIO_COLUMN,
     .pad_x = 16,
     .children = 3,
     .state = offsetof(iw3_view_rename_state, collision_radio)},
	{.kind = UI_LABEL, .id = IW3_COLLISION_RADIO_BLOCK, .text = DD_STR("Block run")},
	{.kind = UI_LABEL, .id = IW3_COLLISION_RADIO_SKIP, .text = DD_STR("Skip")},
	{.kind = UI_LABEL, .id = IW3_COLLISION_RADIO_AUTO_RENAME, .text = DD_STR("Auto-rename")},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_view_rename_state, sep_help)},
	/* Template help */
	{.kind = UI_LABEL,
     .id = RENAME_ID_HELP_1,
     .text = DD_STR("When specifying a template:"),
     .state = offsetof(iw3_view_rename_state, help_1)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_HELP_2,
     .text = DD_STR("  Use '#' to place the sequence number; ### pads it to three digits."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_rename_state, help_2)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_HELP_3,
     .text = DD_STR("  Use metadata tokens such as {name}, {year} or {camera} to include file properties in the name."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_rename_state, help_3)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_EXAMPLE_TITLE,
     .text = DD_STR("For example:"),
     .state = offsetof(iw3_view_rename_state, example_title)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_EXAMPLE_1,
     .text = DD_STR("  photo-###"),
     .state = offsetof(iw3_view_rename_state, example_1)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_EXAMPLE_2,
     .text = DD_STR("  {year}-{month}-###"),
     .state = offsetof(iw3_view_rename_state, example_2)},
	{.kind = UI_LABEL,
     .id = RENAME_ID_EXAMPLE_3,
     .text = DD_STR("  {name}-###"),
     .state = offsetof(iw3_view_rename_state, example_3)},
	{.kind = UI_BUTTON,
     .id = RENAME_ID_MORE_LINK,
     .style = UI_BUTTON_LINK,
     .text = DD_STR("More about name templates"),
     .state = offsetof(iw3_view_rename_state, more_link)},
};

static iw3_view_rename_state state = {
	.view = {.def = rename_def,
             .count = (uint32_t)(sizeof rename_def / sizeof rename_def[0]),
             .size = (uint32_t)sizeof(iw3_view_rename_state),
             .name = DD_STR("rename")},
};

static bool state_initialized = false;

static const char* const template_presets[] = {
	"file-###", "{created}-###", "{year}-{month}-###", "{name}-###", "{camera}-###",
};

static void ensure_init(void)
{
	if (state_initialized)
	{
		return;
	}
	state_initialized = true;
	iw3_view_list_init(&state.list, &state.view, RENAME_ID_TABLE, 3);
	const dd_string titles[IW3_LIST_MAX_COLS] = {iw3_cs("Old name"), iw3_string_empty(), iw3_cs("New name"),
	                                             iw3_string_empty(), iw3_string_empty()};
	iw3_view_list_set_columns(&state.list, titles, NULL, iw3_cs("Nothing to review yet."));
	iw3_array_init(&state.renames, sizeof(iw3_rename_item));
	iw3_array_init(&state.thumb_paths, sizeof(dd_string));

	iw3_text_copy(dd_slice_of(state.template_buf, sizeof state.template_buf), iw3_cs("file-###"));
	iw3_text_copy(dd_slice_of(state.start_buf, sizeof state.start_buf), iw3_cs("1"));
	state.collision_radio.value = IW3_COLLISION_RADIO_AUTO_RENAME;
}

/* ---- Sidecar destination helper ------------------------------------------------------------------------------ */

dd_string iw3_rename_sidecar_destination(dd_string sidecar, dd_string source, dd_string destination, dd_slice_u8 out)
{
	const dd_string sc_name = sys_path_file_name(sidecar);
	const dd_string src_name = sys_path_file_name(source);
	const dd_string dst_folder = sys_path_folder(destination);

	char combined_name[IW3_NAME_CAP];
	int n;
	if (sc_name.len > src_name.len && iw3_text_ieq((dd_string){sc_name.p, src_name.len}, src_name))
	{
		const dd_string dst_name = sys_path_file_name(destination);
		const dd_string tail = {sc_name.p + src_name.len, sc_name.len - src_name.len};
		n = snprintf(combined_name, sizeof combined_name, "%.*s%.*s", (int)dst_name.len, (const char*)dst_name.p,
		             (int)tail.len, (const char*)tail.p);
	}
	else
	{
		const dd_string dst_stem = iw3_path_stem(destination);
		const dd_string sc_ext = sys_path_extension(sidecar);
		n = snprintf(combined_name, sizeof combined_name, "%.*s%.*s", (int)dst_stem.len, (const char*)dst_stem.p,
		             (int)sc_ext.len, (const char*)sc_ext.p);
	}

	/* A name cut to fit would be some other file's, and a bare name a file in the working folder. */
	if (n <= 0 || (size_t)n >= sizeof combined_name)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	return iw3_path_combine(dst_folder, dd_string_make((const uint8_t*)combined_name, (size_t)n), out);
}

/* ---- Analysis worker ----------------------------------------------------------------------------------------- */

typedef struct rename_analyze_work
{
	iw3_array sources; /* iw3_rename_source */
	char name_template[IW3_LINE_CAP];
	int32_t start_seq;
	iw3_collision_policy policy;
	uint64_t generation;
	char completion_status[IW3_LINE_CAP];
} rename_analyze_work;

typedef struct rename_analyze_done
{
	iw3_array* renames; /* iw3_rename_item */
	char completion_status[IW3_LINE_CAP];
	char block_reason[IW3_LINE_CAP];
} rename_analyze_done;

/* The worker's answer, by value: an analysis that ran out of memory still ends, done null. */
typedef struct rename_analyze_msg
{
	rename_analyze_done* done;
	uint64_t generation;
} rename_analyze_msg;

static void rename_analyze_done_free(rename_analyze_done* done)
{
	if (done == NULL)
	{
		return;
	}
	if (done->renames != NULL)
	{
		iw3_rename_items_free(done->renames);
		dd_free(iw3_alloc(), done->renames, sizeof(iw3_array));
	}
	dd_free(iw3_alloc(), done, sizeof(rename_analyze_done));
}

/* Ends an analysis that could not be made or shown. Run stays off until the user analyzes again. */
static void rename_analysis_failed(void)
{
	state.analyzing = false;
	state.reviewing = false;
	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status),
	              iw3_cs("Not enough memory to analyze. Analyze again before running."));
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);
}

static void discard_rename_analyze(dd_view_u8 payload)
{
	if (payload.len != sizeof(rename_analyze_msg))
	{
		return;
	}
	rename_analyze_msg msg;
	memcpy(&msg, payload.p, sizeof msg);
	rename_analyze_done_free(msg.done);
}

static void on_analyze_ui(dd_view_u8 payload);
static const iw3_disposable_task rename_analyze_ui_task = {on_analyze_ui, discard_rename_analyze};

static void on_analyze_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(rename_analyze_msg))
	{
		return;
	}
	rename_analyze_msg msg;
	memcpy(&msg, payload.p, sizeof msg);
	rename_analyze_done* done = msg.done;

	if (msg.generation != state.analysis_generation)
	{
		rename_analyze_done_free(done);
		return;
	}
	if (done == NULL)
	{
		rename_analysis_failed();
		return;
	}

	static const uint32_t error_text_color = UINT32_C(0xFF2B1CE0);
	static const uint32_t rename_text_color = UINT32_C(0xFFD47800);
	static const uint32_t muted_text_color = UINT32_C(0xFF888888);

	/* The review shows every row Run would act on, or none: a plan shown in part is not offered. */
	iw3_array rows;
	iw3_array_init(&rows, sizeof(iw3_list_row));
	dd_status status = iw3_array_reserve(&rows, done->renames->count);

	const iw3_rename_item* items = (const iw3_rename_item*)done->renames->p;
	for (size_t i = 0; i < done->renames->count && status == DD_OK; ++i)
	{
		iw3_list_row* r = (iw3_list_row*)iw3_array_push(&rows);
		if (r == NULL)
		{
			status = DD_NO_MEMORY;
			break;
		}
		iw3_text_copy(dd_slice_of(r->col[0], IW3_LINE_CAP), items[i].original_name);
		iw3_text_copy(dd_slice_of(r->col[2], IW3_LINE_CAP), items[i].new_name);
		if (!items[i].valid)
		{
			r->text_color[2] = error_text_color;
		}
		else if (items[i].skipped || items[i].noop)
		{
			r->text_color[2] = muted_text_color;
		}
		else
		{
			r->text_color[2] = rename_text_color;
		}
		if (items[i].valid && !items[i].noop)
		{
			r->icons[1] = IW3_ICON_FORWARD;
		}
		r->work_index = (int32_t)i;
	}
	if (status != DD_OK)
	{
		rows.count = 0;
	}

	const dd_status reviewed = iw3_view_list_review_rows(&state.list,
	                                                     (iw3_list_row_view){(const iw3_list_row*)rows.p, rows.count});
	iw3_array_free(&rows);
	if (status != DD_OK || reviewed != DD_OK)
	{
		rename_analyze_done_free(done);
		rename_analysis_failed();
		return;
	}

	state.analyzing = false;
	state.reviewing = false;
	state.finished = false;

	iw3_rename_items_free(&state.renames);
	state.renames = *done->renames;
	dd_free(iw3_alloc(), done->renames, sizeof(iw3_array));
	done->renames = NULL;

	iw3_text_copy(dd_slice_of(state.block_reason, sizeof state.block_reason), dd_string_cstr(done->block_reason));
	state.analysis_valid = true;

	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status), dd_string_cstr(done->completion_status));

	const iw3_rename_item_view rv = {(const iw3_rename_item*)state.renames.p, state.renames.count};
	const iw3_collision_policy policy = iw3_collision_policy_from_radio(state.collision_radio.value, true);
	const int32_t collisions = iw3_count_rename_collisions(rv, policy);
	char sum_buf[IW3_LINE_CAP];
	const dd_string summary = iw3_format_collision_summary(policy, collisions, dd_slice_of(sum_buf, sizeof sum_buf));
	if (summary.len > 0)
	{
		iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("   "));
		iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), summary);
	}
	else
	{
		char blk_buf[IW3_LINE_CAP];
		const dd_string blocked = iw3_view_rename_run_blocked_reason(dd_slice_of(blk_buf, sizeof blk_buf));
		if (blocked.len > 0)
		{
			iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("   "));
			iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), blocked);
		}
	}

	iw3_text_copy(dd_slice_of(state.list.review_status, sizeof state.list.review_status),
	              dd_string_cstr(state.list.status));
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);
	rename_analyze_done_free(done);
}

static void free_rename_analysis(void* block)
{
	rename_analyze_work* work = block;
	iw3_rename_sources_free(&work->sources);
	dd_free(iw3_alloc(), work, sizeof *work);
}

static void on_analyze_worker(void* block)
{
	rename_analyze_work* work = block;
	rename_analyze_msg msg = {NULL, work->generation};
	rename_analyze_done* done = (rename_analyze_done*)dd_alloc(iw3_alloc(), sizeof(rename_analyze_done));
	if (done != NULL)
	{
		memset(done, 0, sizeof *done);
	}
	iw3_array* renames = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (done != NULL && renames != NULL)
	{
		iw3_array_init(renames, sizeof(iw3_rename_item));
		done->renames = renames;
		renames = NULL;

		dd_status status = DD_OK;
		const dd_string tmpl = dd_string_cstr(work->name_template);
		if (tmpl.len == 0)
		{
			iw3_text_copy(dd_slice_of(done->block_reason, sizeof done->block_reason), iw3_cs("Enter a name template."));
		}
		else if (work->start_seq < 0)
		{
			iw3_text_copy(dd_slice_of(done->block_reason, sizeof done->block_reason),
			              iw3_cs("The sequence is outside the supported range."));
		}
		else
		{
			status = iw3_calc_item_renames_from_sources((iw3_rename_source_view){(const iw3_rename_source*)
			                                                                         work->sources.p,
			                                                                     work->sources.count},
			                                            tmpl, work->start_seq, work->policy, done->renames);
		}
		iw3_text_copy(dd_slice_of(done->completion_status, sizeof done->completion_status),
		              dd_string_cstr(work->completion_status));

		/* A partial plan is never offered: the view reports the analysis failed instead. */
		if (status == DD_OK)
		{
			msg.done = done;
			done = NULL;
		}
	}
	rename_analyze_done_free(done);
	if (renames != NULL)
	{
		dd_free(iw3_alloc(), renames, sizeof(iw3_array));
	}

	if (iw3_ui_post_disposable(&rename_analyze_ui_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		/* Refused only when the run has ended or memory is out; the view is then gone or shows the stop. */
		rename_analyze_done_free(msg.done);
	}

	free_rename_analysis(work);
}

/* ---- Execution worker (Batch Rename creates copies, keeping originals) --------------------------------------- */

typedef struct rename_run_work
{
	iw3_array renames; /* iw3_rename_item */
	iw3_view_command_status* status;
} rename_run_work;

static bool path_exists_file(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK;
}

static bool copy_file_op(dd_string from, dd_string to, dd_error* err)
{
	sys_transfer_options opts;
	memset(&opts, 0, sizeof opts);
	opts.fail_if_exists = true;
	sys_transfer_result tr;
	memset(&tr, 0, sizeof tr);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	const dd_status st = sys_copy_file(from, to, &opts, &scratch, &tr, err);
	dd_arena_free(&scratch);
	return st == DD_OK;
}

static void free_rename_run(void* block)
{
	rename_run_work* work = block;
	iw3_view_command_status_release(work->status);
	iw3_rename_items_free(&work->renames);
	dd_free(iw3_alloc(), work, sizeof *work);
}

static void on_rename_worker(void* block)
{
	rename_run_work* work = block;
	const iw3_status_sink sink = iw3_view_command_status_sink(work->status);
	const iw3_rename_item* renames = (const iw3_rename_item*)work->renames.p;
	const size_t rename_count = work->renames.count;

	char first_error[IW3_LINE_CAP];
	first_error[0] = '\0';

	iw3_undo_history* const hist = iw3_undo_history_instance();
	iw3_undo_batch* const batch = hist != NULL ? iw3_undo_history_begin(hist, iw3_cs("Batch Rename copies")) : NULL;
	bool any_created = false;
	iw3_array bundle_paths;
	iw3_array_init(&bundle_paths, sizeof(dd_string));

	for (size_t i = 0; i < rename_count; ++i)
	{
		const iw3_rename_item* r = &renames[i];
		sink.start_item(sink.ctx, r->original_name);

		if (sink.is_canceled(sink.ctx))
		{
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_CANCEL);
			continue;
		}
		if (r->noop || r->skipped)
		{
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_IGNORE);
			continue;
		}
		if (!r->valid || r->is_folder)
		{
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_FAIL);
			continue;
		}

		/* Revalidate source against reviewed snapshot. */
		if (!iw3_unchanged_since_analysis(r->source, r->source_attributes.modified, r->source_attributes.size))
		{
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error),
				              iw3_cs("A photo or companion changed after Review. Analyze again."));
			}
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_FAIL);
			continue;
		}

		/* Verify primary and sidecar destinations are still free. */
		if (path_exists_file(r->destination))
		{
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_IGNORE);
			continue;
		}

		bool sidecar_taken = false;
		const iw3_rename_sidecar* scs = (const iw3_rename_sidecar*)r->sidecars.p;
		for (size_t si = 0; si < r->sidecars.count; ++si)
		{
			if (path_exists_file(scs[si].destination))
			{
				sidecar_taken = true;
				break;
			}
		}
		if (sidecar_taken)
		{
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error),
				              iw3_cs("A companion destination is occupied. All originals were kept."));
			}
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_FAIL);
			continue;
		}

		iw3_array_clear(&bundle_paths);
		if (batch != NULL)
		{
			dd_string* bp = (dd_string*)iw3_array_push(&bundle_paths);
			if (bp != NULL)
			{
				*bp = r->destination;
			}
			for (size_t si = 0; si < r->sidecars.count; ++si)
			{
				dd_string* sp = (dd_string*)iw3_array_push(&bundle_paths);
				if (sp != NULL)
				{
					*sp = scs[si].destination;
				}
			}
			char undo_err[IW3_LINE_CAP];
			if (!iw3_undo_batch_protect(batch, (dd_view_string){(const dd_string*)bundle_paths.p, bundle_paths.count},
			                            dd_slice_of(undo_err, sizeof undo_err)))
			{
				if (first_error[0] == '\0')
				{
					iw3_text_copy(dd_slice_of(first_error, sizeof first_error),
					              undo_err[0] != '\0' ? dd_string_cstr(undo_err)
					                                  : iw3_cs("Could not prepare Undo recovery."));
				}
				sink.end_item(sink.ctx, r->original_name, IW3_ITEM_FAIL);
				continue;
			}
		}

		dd_error err;
		memset(&err, 0, sizeof err);
		if (!copy_file_op(r->source, r->destination, &err))
		{
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error),
				              err.text[0] != '\0' ? dd_string_cstr(err.text)
				                                  : iw3_cs("Could not copy file. Originals were kept."));
			}
			sink.end_item(sink.ctx, r->original_name, IW3_ITEM_FAIL);
			continue;
		}

		iw3_array_clear(&bundle_paths);
		dd_string* cp = (dd_string*)iw3_array_push(&bundle_paths);
		if (cp != NULL)
		{
			*cp = r->destination;
		}

		bool sc_failed = false;
		for (size_t si = 0; si < r->sidecars.count; ++si)
		{
			memset(&err, 0, sizeof err);
			if (!copy_file_op(scs[si].source, scs[si].destination, &err))
			{
				sc_failed = true;
				if (first_error[0] == '\0')
				{
					iw3_text_copy(dd_slice_of(first_error, sizeof first_error),
					              iw3_cs("Could not copy companion file. Originals and completed copies were kept."));
				}
				break;
			}
			dd_string* scp = (dd_string*)iw3_array_push(&bundle_paths);
			if (scp != NULL)
			{
				*scp = scs[si].destination;
			}
		}

		if (batch != NULL && bundle_paths.count > 0)
		{
			(void)iw3_undo_batch_completed(batch,
			                               (dd_view_string){(const dd_string*)bundle_paths.p, bundle_paths.count},
			                               dd_slice_u8_make(NULL, 0));
		}
		any_created = true;
		sink.end_item(sink.ctx, r->original_name, sc_failed ? IW3_ITEM_FAIL : IW3_ITEM_SUCCESS);
	}

	if (batch != NULL)
	{
		if (any_created)
		{
			(void)iw3_undo_batch_finish(batch, dd_slice_u8_make(NULL, 0));
		}
		iw3_undo_batch_release(batch);
	}
	iw3_array_free(&bundle_paths);

	sink.complete(sink.ctx, dd_string_cstr(first_error));

	free_rename_run(work);
}

/* ---- Public functions ---------------------------------------------------------------------------------------- */

bool iw3_view_rename_can_run(void)
{
	ensure_init();
	if (state.list.processing_active || state.analyzing || state.finished || !state.analysis_valid ||
	    state.block_reason[0] != '\0')
	{
		return false;
	}
	return iw3_can_rename_items((iw3_rename_item_view){(const iw3_rename_item*)state.renames.p, state.renames.count});
}

dd_string iw3_view_rename_run_blocked_reason(dd_slice_u8 out)
{
	ensure_init();
	if (state.block_reason[0] != '\0')
	{
		return iw3_text_copy(out, dd_string_cstr(state.block_reason));
	}
	if (state.finished)
	{
		return iw3_text_copy(out, iw3_cs("Analyze again before running."));
	}
	if (state.list.processing_active || !state.analysis_valid || state.renames.count == 0)
	{
		return iw3_string_empty();
	}

	const iw3_rename_item* items = (const iw3_rename_item*)state.renames.p;
	for (size_t i = 0; i < state.renames.count; ++i)
	{
		if (!items[i].valid && !items[i].collides)
		{
			(void)snprintf((char*)out.p, out.len, "Invalid name: %.*s", (int)items[i].new_name.len,
			               (const char*)items[i].new_name.p);
			return dd_string_cstr((const char*)out.p);
		}
	}

	const iw3_rename_item_view rv = {items, state.renames.count};
	const int32_t unresolved = iw3_count_rename_collisions(rv, IW3_COLLISION_BLOCK);
	if (unresolved > 0 && !iw3_can_rename_items(rv))
	{
		return iw3_format_collision_summary(IW3_COLLISION_BLOCK, unresolved, out);
	}

	return iw3_string_empty();
}

static bool parse_i64(dd_string text, int64_t* out)
{
	if (text.len == 0)
	{
		return false;
	}
	size_t i = 0;
	bool neg = false;
	if (text.p[0] == '-')
	{
		neg = true;
		i = 1;
	}
	else if (text.p[0] == '+')
	{
		i = 1;
	}
	if (i >= text.len)
	{
		return false;
	}
	uint64_t acc = 0;
	const uint64_t limit = neg ? ((uint64_t)INT64_MAX + 1u) : (uint64_t)INT64_MAX;
	for (; i < text.len; ++i)
	{
		const uint8_t ch = text.p[i];
		if (ch < '0' || ch > '9')
		{
			return false;
		}
		const uint64_t digit = (uint64_t)(ch - '0');
		if (acc > (limit - digit) / 10u)
		{
			return false;
		}
		acc = acc * 10u + digit;
	}
	*out = neg ? (acc == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)acc) : (int64_t)acc;
	return true;
}

void iw3_view_rename_analyze(void)
{
	ensure_init();
	if (state.list.processing_active)
	{
		return;
	}
	state.list.showing_results = false;

	const iw3_item_set* items = &iw3_view_state_instance()->selected;
	const size_t count = iw3_item_set_count(items);

	if (count == 1)
	{
		const dd_string first = iw3_item_set_at(items, 0)->name;
		(void)snprintf(state.summary_buf, sizeof state.summary_buf, "%.*s will be copied with a new name.",
		               (int)first.len, (const char*)first.p);
	}
	else
	{
		(void)snprintf(state.summary_buf, sizeof state.summary_buf, "%zu items will be copied with new names.", count);
	}

	iw3_array_clear(&state.thumb_paths);
	for (size_t i = 0; i < count && i < RENAME_MAX_THUMBS; ++i)
	{
		dd_string* p = (dd_string*)iw3_array_push(&state.thumb_paths);
		if (p != NULL)
		{
			*p = iw3_item_set_at(items, i)->path;
		}
	}
	state.thumbs_repeat.count = (uint32_t)state.thumb_paths.count;
	if (count > RENAME_MAX_THUMBS)
	{
		(void)snprintf(state.thumbs_overflow_buf, sizeof state.thumbs_overflow_buf, "+%zu", count - RENAME_MAX_THUMBS);
	}
	else
	{
		state.thumbs_overflow_buf[0] = '\0';
	}

	if (ui_view_shown(&state.view))
	{
		ui_update(&state.view, RENAME_ID_SUMMARY);
		ui_update(&state.view, RENAME_ID_TEMPLATE_EDIT);
		ui_update(&state.view, RENAME_ID_START_EDIT);
		ui_update(&state.view, RENAME_ID_COLLISION_RADIO);
		ui_update(&state.view, RENAME_ID_THUMBS_REPEAT);
		ui_update(&state.view, RENAME_ID_THUMBS_OVERFLOW);
		ui_show(&state.view, RENAME_ID_THUMBS_OVERFLOW, count > RENAME_MAX_THUMBS);
	}

	int64_t parsed_seq = -1;
	const dd_string start_str = dd_string_cstr(state.start_buf);
	if (start_str.len > 0 && parse_i64(start_str, &parsed_seq) && parsed_seq >= 0 && parsed_seq <= 999999999)
	{
		/* valid */
	}
	else
	{
		parsed_seq = -1;
	}

	const uint64_t gen = ++state.analysis_generation;
	state.analysis_valid = false;
	state.analyzing = true;
	state.finished = false;
	state.reviewing = true;
	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("Analyzing..."));
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);

	rename_analyze_work* work = (rename_analyze_work*)dd_alloc(iw3_alloc(), sizeof(rename_analyze_work));
	if (work == NULL)
	{
		rename_analysis_failed();
		return;
	}
	iw3_array_init(&work->sources, sizeof(iw3_rename_source));
	if (iw3_snapshot_rename_sources(items, &work->sources) != DD_OK)
	{
		free_rename_analysis(work);
		rename_analysis_failed();
		return;
	}
	iw3_text_copy(dd_slice_of(work->name_template, sizeof work->name_template), dd_string_cstr(state.template_buf));
	work->start_seq = (int32_t)parsed_seq;
	work->policy = iw3_collision_policy_from_radio(state.collision_radio.value, true);
	work->generation = gen;
	iw3_text_copy(dd_slice_of(work->completion_status, sizeof work->completion_status),
	              dd_string_cstr(state.summary_buf));

	if (iw3_async_post_owned(IW3_QUEUE_TASK, on_analyze_worker, work, free_rename_analysis) != DD_OK)
	{
		rename_analysis_failed();
	}
}

void iw3_view_rename_run(void)
{
	ensure_init();
	if (!iw3_view_rename_can_run())
	{
		return;
	}

	state.analysis_valid = false;
	state.finished = true;
	iw3_view_list_begin_processing(&state.list, state.renames.count);
	const size_t proc_gen = state.list.processing_generation;
	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("Processing..."));

	/* The worker gets the whole plan or none of it: a plan copied in part would rename some files and not others. */
	iw3_view_command_status* run_status = iw3_view_list_make_run_status(&state.list, proc_gen, NULL, NULL);
	rename_run_work* work = (rename_run_work*)dd_alloc(iw3_alloc(), sizeof(rename_run_work));
	dd_status st = work != NULL && run_status != NULL ? DD_OK : DD_NO_MEMORY;
	if (work != NULL)
	{
		iw3_array_init(&work->renames, sizeof(iw3_rename_item));
		work->status = NULL;
	}
	if (st == DD_OK)
	{
		st = iw3_array_reserve(&work->renames, state.renames.count);
	}
	const iw3_rename_item* src = (const iw3_rename_item*)state.renames.p;
	for (size_t i = 0; st == DD_OK && i < state.renames.count; ++i)
	{
		iw3_rename_item* dst = (iw3_rename_item*)iw3_array_push(&work->renames);
		if (dst == NULL)
		{
			st = DD_NO_MEMORY;
			break;
		}
		*dst = src[i];
		iw3_array_init(&dst->sidecars, sizeof(iw3_rename_sidecar));
		st = iw3_array_copy(&dst->sidecars, &src[i].sidecars);
	}
	if (st == DD_OK)
	{
		work->status = (iw3_view_command_status*)(uintptr_t)iw3_view_command_status_retain(run_status);
		st = iw3_async_post_owned(IW3_QUEUE_TASK, on_rename_worker, work, free_rename_run);
		work = NULL;
	}
	if (run_status != NULL)
	{
		iw3_view_command_status_release(run_status);
	}
	if (st != DD_OK)
	{
		if (work != NULL)
		{
			free_rename_run(work);
		}
		iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status),
		              iw3_cs("The rename could not start. Nothing was changed."));
		iw3_view_list_end_processing(&state.list);
	}
}

void iw3_view_rename_set_after_move_for_test(void (*fn)(dd_string source, dd_string destination))
{
	state.after_move_for_test = fn;
}

/* ---- Agent task_set / task_state ----------------------------------------------------------------------------- */

static void show_template_help_dialog(void)
{
	(void)iw3_dialog_message(
		IW3_ICON_INFO, iw3_cs("Build a name from text, numbers, and metadata"),
		iw3_cs("Use # for a sequence number; ### pads it to at least three digits.\n\n"
	           "{name} keeps the old name without its file extension. File extensions are kept automatically; "
	           "a folder's dots remain part of its name.\n\n"
	           "Date tokens: {created}, {year}, {month}, {day}, {time}.\n"
	           "Other tokens: {folder}, {camera}, {iso}, {aperture}, {exposure}, {focal-length}.\n\n"
	           "Missing metadata and unknown tokens expand to empty text. Always review the exact names before "
	           "Create copies."),
		NULL, NULL);
}

bool iw3_view_rename_set_control(dd_string label, dd_string value)
{
	ensure_init();
	if (state.list.processing_active)
	{
		return false;
	}

	if (iw3_task_label_eq(label, iw3_cs("Template:")) || iw3_task_label_eq(label, iw3_cs("Template")))
	{
		iw3_text_copy(dd_slice_of(state.template_buf, sizeof state.template_buf), value);
		if (ui_view_shown(&state.view))
		{
			ui_update(&state.view, RENAME_ID_TEMPLATE_EDIT);
		}
		iw3_view_rename_analyze();
		return true;
	}

	if (iw3_task_label_eq(label, iw3_cs("Start at:")) || iw3_task_label_eq(label, iw3_cs("Start at")))
	{
		iw3_text_copy(dd_slice_of(state.start_buf, sizeof state.start_buf), value);
		if (ui_view_shown(&state.view))
		{
			ui_update(&state.view, RENAME_ID_START_EDIT);
		}
		iw3_view_rename_analyze();
		return true;
	}

	const struct
	{
		const char* label;
		uint32_t radio_id;
	} col_map[3] = {
		{"Block run", IW3_COLLISION_RADIO_BLOCK},
		{"Skip", IW3_COLLISION_RADIO_SKIP},
		{"Auto-rename", IW3_COLLISION_RADIO_AUTO_RENAME},
	};
	for (size_t i = 0; i < 3; ++i)
	{
		if (iw3_task_label_eq(label, iw3_cs(col_map[i].label)))
		{
			bool on = false;
			if (!iw3_task_parse_bool(value, &on) || !on)
			{
				return false;
			}
			state.collision_radio.value = col_map[i].radio_id;
			if (ui_view_shown(&state.view))
			{
				ui_update(&state.view, RENAME_ID_COLLISION_RADIO);
			}
			iw3_view_rename_analyze();
			return true;
		}
	}

	if (iw3_task_label_eq(label, iw3_cs("More about name templates")))
	{
		show_template_help_dialog();
		return true;
	}

	return false;
}

static dd_string rename_task_title(void)
{
	return iw3_cs("Batch Rename");
}

static dd_string rename_task_status(void)
{
	ensure_init();
	return dd_string_cstr(state.list.status);
}

static bool rename_task_busy(void)
{
	ensure_init();
	return state.list.processing_active || state.analyzing;
}

static size_t rename_task_panel_controls(iw3_task_panel_control_slice out, dd_arena* scratch)
{
	(void)scratch;
	ensure_init();
	size_t n = 0;

	if (n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("Template:"),
			.kind = iw3_cs("text"),
			.enabled = !state.list.processing_active,
			.text = dd_string_cstr(state.template_buf),
		};
	}
	if (n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("Start at:"),
			.kind = iw3_cs("text"),
			.enabled = !state.list.processing_active,
			.text = dd_string_cstr(state.start_buf),
		};
	}

	const struct
	{
		const char* label;
		uint32_t radio_id;
	} col_map[3] = {
		{"Block run", IW3_COLLISION_RADIO_BLOCK},
		{"Skip", IW3_COLLISION_RADIO_SKIP},
		{"Auto-rename", IW3_COLLISION_RADIO_AUTO_RENAME},
	};
	for (size_t i = 0; i < 3 && n < out.len; ++i)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs(col_map[i].label),
			.kind = iw3_cs("radio"),
			.enabled = !state.list.processing_active,
			.checked = state.collision_radio.value == col_map[i].radio_id,
		};
	}

	if (n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("More about name templates"),
			.kind = iw3_cs("link"),
			.enabled = !state.list.processing_active,
		};
	}

	return n;
}

static size_t rename_task_plan_rows(size_t offset, iw3_task_plan_row_info_slice out, iw3_task_plan_counts* out_counts,
                                    dd_arena* scratch)
{
	(void)scratch;
	ensure_init();
	const iw3_rename_item* items = (const iw3_rename_item*)state.renames.p;
	const size_t total = state.renames.count;

	if (out_counts != NULL)
	{
		memset(out_counts, 0, sizeof *out_counts);
		out_counts->total = total;
		for (size_t i = 0; i < total; ++i)
		{
			if (items[i].collides)
			{
				++out_counts->collisions;
			}
			if (items[i].renamed_to_avoid_collision)
			{
				++out_counts->renames;
			}
			if (items[i].skipped || items[i].noop)
			{
				++out_counts->skips;
			}
		}
	}

	size_t written = 0;
	for (size_t i = offset; i < total && written < out.len; ++i)
	{
		const dd_string st = !items[i].valid                       ? iw3_cs("blocked")
		                     : (items[i].skipped || items[i].noop) ? iw3_cs("skipped")
		                                                           : iw3_cs("ready");
		const dd_string ch = items[i].renamed_to_avoid_collision ? iw3_cs("Auto-renamed")
		                     : items[i].skipped                  ? iw3_cs("Skipped")
		                     : items[i].noop                     ? iw3_cs("Unchanged")
		                                                         : items[i].new_name;
		out.p[written++] = (iw3_task_plan_row_info){
			.source = items[i].source,
			.destination = items[i].destination,
			.state = st,
			.change = ch,
			.replace = false,
			.detail = iw3_string_empty(),
		};
	}
	return written;
}

const iw3_task_ops iw3_view_rename_task_ops = {
	.title = rename_task_title,
	.status = rename_task_status,
	.busy = rename_task_busy,
	.can_run = iw3_view_rename_can_run,
	.block_reason = iw3_view_rename_run_blocked_reason,
	.panel_controls = rename_task_panel_controls,
	.plan_rows = rename_task_plan_rows,
	.set_control = iw3_view_rename_set_control,
};

/* ---- iw3_view_ops callbacks ---------------------------------------------------------------------------------- */

static ui_view* rename_view_ptr(void)
{
	ensure_init();
	return &state.view;
}

static void rename_refresh(iw3_view_state* s)
{
	(void)s;
	iw3_view_rename_analyze();
}

static void rename_activate(iw3_view_state* s, ld_size extent)
{
	(void)extent;
	ensure_init();
	iw3_view_list_activate(&state.list);
	rename_refresh(s);
	if (ui_view_shown(&state.view))
	{
		(void)ui_focus(&state.view, RENAME_ID_TEMPLATE_EDIT);
	}
}

static void rename_deactivate(iw3_view_state* s)
{
	(void)s;
	ensure_init();
	iw3_view_list_deactivate(&state.list);
	iw3_rename_items_free(&state.renames);
	iw3_array_free(&state.thumb_paths);
	state.analysis_valid = false;
	state.analyzing = false;
	state.reviewing = false;
	++state.analysis_generation;
}

static void rename_refresh_from_source(iw3_view_state* s)
{
	if (iw3_view_list_should_refresh_from_source(&state.list))
	{
		rename_refresh(s);
	}
}

static void rename_reload(iw3_view_state* s)
{
	(void)s;
	iw3_view_list_reload(&state.list);
}

static bool rename_can_exit(iw3_view_state* s)
{
	(void)s;
	return !state.list.processing_active && !state.analyzing;
}

static void on_confirm_exit_done(void* ctx, uint32_t button)
{
	(void)ctx;
	if (button == IW3_DIALOG_OK)
	{
		(void)iw3_view_list_cancel_processing(&state.list);
		++state.analysis_generation;
		state.analyzing = false;
		iw3_view_state_set_view_mode(iw3_view_state_instance(), IW3_VIEW_TYPE_ITEMS);
	}
}

static bool rename_confirm_exit(iw3_view_state* s)
{
	(void)s;
	if (!state.list.processing_active && !state.analyzing)
	{
		return true;
	}
	iw3_view_list_confirm_exit_while_processing(&state.list, iw3_cs("Batch Rename"), on_confirm_exit_done, NULL);
	return false;
}

static void rename_exit(iw3_view_state* s)
{
	if (!rename_confirm_exit(s))
	{
		return;
	}
	iw3_view_state_set_view_mode(s, IW3_VIEW_TYPE_ITEMS);
}

static bool rename_escape(iw3_view_state* s)
{
	if (iw3_view_list_escape(&state.list))
	{
		return true;
	}
	rename_exit(s);
	return true;
}

static void rename_cancel_operation(iw3_view_state* s)
{
	(void)s;
	if (state.analyzing)
	{
		++state.analysis_generation;
		state.analyzing = false;
		state.reviewing = false;
		iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status),
		              iw3_cs("Analysis cancelled. Analyze again before running."));
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}
	(void)iw3_view_list_cancel_processing(&state.list);
}

static dd_string rename_operation_name(iw3_view_state* s)
{
	(void)s;
	return iw3_cs("Batch Rename");
}

static dd_string rename_title(iw3_view_state* s)
{
	(void)s;
	(void)snprintf(state.title_buf, sizeof state.title_buf, "ImageWalker - Batch Rename");
	return dd_string_cstr(state.title_buf);
}

static dd_string rename_status(iw3_view_state* s)
{
	(void)s;
	return dd_string_cstr(state.list.status);
}

static iw3_view_progress rename_progress(iw3_view_state* s)
{
	(void)s;
	return iw3_view_list_progress(&state.list);
}

static bool rename_reviewing(iw3_view_state* s)
{
	(void)s;
	return state.reviewing;
}

static const iw3_view_bars* rename_bars(iw3_view_state* s)
{
	(void)s;
	static iw3_view_bars bars;
	static const iw3_bar_entry bottom[] = {
		{IW3_CMD_TASK_ANALYZE, 0},
		{IW3_CMD_TASK_CANCEL, 0},
		{IW3_CMD_TASK_RUN, 0},
	};
	bars = iw3_task_view_bars((iw3_bar_entry_view){bottom, sizeof bottom / sizeof bottom[0]});
	return &bars;
}

static uint32_t rename_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	if (iw3_frame_task_event(view, e, IW3_VIEW_TYPE_RENAME))
	{
		return UI_DONE;
	}
	(void)app;

	const uint32_t list_ans = iw3_view_list_handle_event(&state.list, e, reply);
	if (list_ans != UI_DEFAULT)
	{
		return list_ans;
	}

	if (e->type == UI_EV_CHANGE)
	{
		if (e->id == RENAME_ID_TEMPLATE_EDIT || e->id == RENAME_ID_START_EDIT)
		{
			iw3_view_rename_analyze();
			return UI_DONE;
		}
	}
	else if (e->type == UI_EV_SELECT && e->id == RENAME_ID_COLLISION_RADIO)
	{
		iw3_view_rename_analyze();
		return UI_DONE;
	}
	else if (e->type == UI_EV_PRESS && e->id == RENAME_ID_MORE_LINK)
	{
		show_template_help_dialog();
		return UI_DONE;
	}
	else if (e->type == UI_Q_MENU && e->id == RENAME_MENU_PRESETS)
	{
		for (size_t i = 0; i < sizeof template_presets / sizeof template_presets[0]; ++i)
		{
			ui_choice ch;
			memset(&ch, 0, sizeof ch);
			ch.text = iw3_cs(template_presets[i]);
			ch.item = (uint64_t)(i + 1);
			(void)ui_reply_choice(reply, &ch);
		}
		return UI_ANSWERED;
	}
	else if (e->type == UI_EV_COMMAND && e->in.value == RENAME_ID_TEMPLATE_PRESETS)
	{
		const size_t idx = (size_t)e->item;
		if (idx >= 1 && idx <= sizeof template_presets / sizeof template_presets[0])
		{
			iw3_text_copy(dd_slice_of(state.template_buf, sizeof state.template_buf),
			              iw3_cs(template_presets[idx - 1]));
			if (ui_view_shown(&state.view))
			{
				ui_update(&state.view, RENAME_ID_TEMPLATE_EDIT);
			}
			iw3_view_rename_analyze();
			return UI_DONE;
		}
	}
	else if (e->type == UI_EV_COMMAND)
	{
		if (e->id == IW3_CMD_TASK_ANALYZE)
		{
			iw3_view_rename_analyze();
			return UI_DONE;
		}
		if (e->id == IW3_CMD_TASK_CANCEL)
		{
			rename_cancel_operation(iw3_view_state_instance());
			return UI_DONE;
		}
		if (e->id == IW3_CMD_TASK_RUN)
		{
			iw3_view_rename_run();
			return UI_DONE;
		}
		if (e->id == IW3_CMD_TASK_CLOSE)
		{
			rename_exit(iw3_view_state_instance());
			return UI_DONE;
		}
	}
	else if (e->type == UI_Q_COMPLETIONS && e->id == RENAME_ID_TEMPLATE_EDIT)
	{
		for (size_t i = 0; i < sizeof template_presets / sizeof template_presets[0]; ++i)
		{
			ui_choice ch;
			memset(&ch, 0, sizeof ch);
			ch.text = iw3_cs(template_presets[i]);
			ch.flags = UI_CHOICE_WHOLE;
			(void)ui_reply_choice(reply, &ch);
		}
		return UI_ANSWERED;
	}

	/* The frame's keys, menus and commands: Escape, Ctrl+F4 and the toolbar's commands reach it from here. */
	return iw3_frame_common_event(view, e, reply);
}

const iw3_view_ops iw3_view_rename_ops = {
	.type = IW3_VIEW_TYPE_RENAME,
	.view = rename_view_ptr,
	.fn = rename_view_fn,
	.activate = rename_activate,
	.deactivate = rename_deactivate,
	.refresh = rename_refresh,
	.refresh_from_source = rename_refresh_from_source,
	.reload = rename_reload,
	.can_exit = rename_can_exit,
	.confirm_exit = rename_confirm_exit,
	.escape = rename_escape,
	.exit = rename_exit,
	.cancel_operation = rename_cancel_operation,
	.operation_name = rename_operation_name,
	.title = rename_title,
	.status = rename_status,
	.progress = rename_progress,
	.reviewing = rename_reviewing,
	.bars = rename_bars,
};

/* ---- Headless/direct rename staging, planning, and run options ----------------------------------------------- */

enum
{
	IW3_SHARED_RENAME_REVIEW = IW3_SHARED_FIRST_MODULE + 20,
	IW3_SHARED_RENAME_RUN_STATE = IW3_SHARED_FIRST_MODULE + 21
};

typedef struct rename_stage_entry
{
	dd_string temporary; /* interned */
	dd_string original;  /* interned */
} rename_stage_entry;

typedef struct rename_stage_bundle
{
	iw3_array members; /* dd_string (interned) */
} rename_stage_bundle;

typedef struct rename_snapshot
{
	bool valid;
	bool exists;
	bool directory;
	bool reparse;
	bool writable;
	iw3_file_snapshot file;
} rename_snapshot;

typedef struct rename_reviewed
{
	iw3_shared shared;
	bool direct;
	dd_string parent; /* interned */
	bool has_parent_state;
	iw3_file_snapshot parent_state;
	iw3_array sources;            /* dd_string (interned) */
	iw3_array destinations;       /* dd_string (interned) */
	iw3_array source_states;      /* rename_snapshot */
	iw3_array destination_states; /* rename_snapshot */
} rename_reviewed;

static void rename_reviewed_release(iw3_shared* s)
{
	rename_reviewed* r = (rename_reviewed*)s;
	iw3_array_free(&r->sources);
	iw3_array_free(&r->destinations);
	iw3_array_free(&r->source_states);
	iw3_array_free(&r->destination_states);
}

static rename_snapshot read_rename_snapshot(dd_string path)
{
	rename_snapshot snap;
	memset(&snap, 0, sizeof snap);
	sys_file_info info;
	const dd_status st = sys_path_info(path, &info, NULL);
	if (st == DD_NOT_FOUND)
	{
		snap.valid = true;
		snap.exists = false;
		return snap;
	}
	if (st != DD_OK)
	{
		snap.valid = false;
		return snap;
	}
	snap.valid = true;
	snap.exists = true;
	snap.directory = (info.kind == SYS_KIND_DIRECTORY);
	snap.reparse = false;
	snap.writable = (info.attributes & SYS_ATTR_READ_ONLY) == 0;
	if (!iw3_snapshot_file(path, &snap.file))
	{
		snap.file.size = (uint64_t)info.size;
		snap.file.modified = (uint64_t)info.modified;
		snap.file.reparse = false;
	}
	snap.reparse = snap.file.reparse;
	return snap;
}

static bool rename_snapshot_same(const rename_snapshot* a, const rename_snapshot* b)
{
	if (!a->valid || !b->valid || a->exists != b->exists)
	{
		return false;
	}
	if (!a->exists)
	{
		return true;
	}
	return a->directory == b->directory && iw3_file_snapshot_eq(&a->file, &b->file);
}

static dd_string make_unique_path(dd_string proposed, iw3_occupied_fn also_taken, void* also_taken_ctx, dd_slice_u8 out)
{
	const dd_string folder = sys_path_folder(proposed);
	const dd_string stem = iw3_path_stem(proposed);
	const dd_string ext = sys_path_extension(proposed);

	if (!path_exists_file(proposed) && (also_taken == NULL || !also_taken(also_taken_ctx, proposed)))
	{
		return iw3_text_copy(out, proposed);
	}

	for (int32_t suffix = 2; suffix <= 10000; ++suffix)
	{
		char name_buf[IW3_NAME_CAP];
		const int n = snprintf(name_buf, sizeof name_buf, "%.*s (%d)%.*s", (int)stem.len, (const char*)stem.p, suffix,
		                       (int)ext.len, (const char*)ext.p);
		if (n <= 0 || (size_t)n >= sizeof name_buf)
		{
			break;
		}
		char cand_buf[IW3_PATH_CAP];
		const dd_string cand = iw3_path_combine(folder, dd_string_make((const uint8_t*)name_buf, (size_t)n),
		                                        dd_slice_of(cand_buf, sizeof cand_buf));
		if (cand.len > 0 && !path_exists_file(cand) && (also_taken == NULL || !also_taken(also_taken_ctx, cand)))
		{
			return iw3_text_copy(out, cand);
		}
	}
	return iw3_string_empty();
}

static bool move_path_exact(dd_string from, dd_string to)
{
	if (dd_string_eq(from, to))
	{
		return true;
	}
	if (!iw3_path_equal(from, to) && path_exists_file(to))
	{
		return false;
	}
	return sys_path_rename(from, to, NULL) == DD_OK;
}

static dd_string staging_actual(const iw3_rename_staging* staging, dd_string source)
{
	const rename_stage_entry* entries = (const rename_stage_entry*)staging->entries.p;
	for (size_t i = 0; i < staging->entries.count; ++i)
	{
		if (iw3_path_equal(entries[i].original, source))
		{
			return entries[i].temporary;
		}
	}
	return source;
}

static void staging_settled(iw3_rename_staging* staging, dd_string temporary)
{
	for (size_t i = staging->entries.count; i > 0; --i)
	{
		const rename_stage_entry* e = (const rename_stage_entry*)iw3_array_at(&staging->entries, i - 1u);
		if (iw3_path_equal(e->temporary, temporary))
		{
			iw3_array_remove(&staging->entries, i - 1u);
		}
	}
}

static bool staging_stage_one(iw3_rename_staging* staging, dd_string path)
{
	if (!iw3_path_equal(staging_actual(staging, path), path))
	{
		return false;
	}
	const dd_string folder = sys_path_folder(path);
	char base_buf[IW3_PATH_CAP];
	const dd_string base = iw3_path_combine(folder, iw3_cs(".iw30-rename-stage"),
	                                        dd_slice_of(base_buf, sizeof base_buf));
	char tmp_buf[IW3_PATH_CAP];
	const dd_string temporary = make_unique_path(base, NULL, NULL, dd_slice_of(tmp_buf, sizeof tmp_buf));
	if (temporary.len == 0)
	{
		return false;
	}
	staging->restoration_attempted = false;
	rename_stage_entry* entry = (rename_stage_entry*)iw3_array_push(&staging->entries);
	if (entry == NULL)
	{
		return false;
	}
	entry->temporary = iw3_intern(temporary);
	entry->original = iw3_intern(path);
	if (!move_path_exact(path, entry->temporary))
	{
		iw3_array_remove(&staging->entries, staging->entries.count - 1u);
		return false;
	}
	return true;
}

void iw3_rename_staging_init(iw3_rename_staging* staging)
{
	memset(staging, 0, sizeof *staging);
	iw3_array_init(&staging->entries, sizeof(rename_stage_entry));
	iw3_array_init(&staging->bundles, sizeof(rename_stage_bundle));
}

void iw3_rename_staging_free(iw3_rename_staging* staging)
{
	if (staging == NULL)
	{
		return;
	}
	if (!staging->restoration_attempted)
	{
		iw3_rename_staging_restore(staging, NULL);
	}
	for (size_t i = 0; i < staging->bundles.count; ++i)
	{
		rename_stage_bundle* b = (rename_stage_bundle*)iw3_array_at(&staging->bundles, i);
		iw3_array_free(&b->members);
	}
	iw3_array_free(&staging->bundles);
	iw3_array_free(&staging->entries);
}

size_t iw3_rename_staging_pending(const iw3_rename_staging* staging)
{
	return staging != NULL ? staging->entries.count : 0;
}

bool iw3_rename_staging_stage(iw3_rename_staging* staging, dd_string path)
{
	if (staging == NULL || !iw3_path_equal(staging_actual(staging, path), path))
	{
		return false;
	}
	for (size_t b = 0; b < staging->bundles.count; ++b)
	{
		const rename_stage_bundle* group = (const rename_stage_bundle*)iw3_array_at(&staging->bundles, b);
		bool in_group = false;
		for (size_t m = 0; m < group->members.count; ++m)
		{
			const dd_string member = *(const dd_string*)iw3_array_at(&group->members, m);
			if (iw3_path_equal(member, path))
			{
				in_group = true;
				break;
			}
		}
		if (!in_group)
		{
			continue;
		}
		for (size_t m = 0; m < group->members.count; ++m)
		{
			const dd_string member = *(const dd_string*)iw3_array_at(&group->members, m);
			if (iw3_path_equal(staging_actual(staging, member), member) && !staging_stage_one(staging, member))
			{
				return false;
			}
		}
		return true;
	}
	return staging_stage_one(staging, path);
}

static bool free_bundle_candidate(const iw3_rename_staging* staging, const rename_stage_bundle* group,
                                  dd_string primary, dd_string candidate)
{
	for (size_t i = 0; i < group->members.count; ++i)
	{
		const dd_string member = *(const dd_string*)iw3_array_at(&group->members, i);
		if (iw3_path_equal(staging_actual(staging, member), member))
		{
			continue;
		}
		char dest_buf[IW3_PATH_CAP];
		const dd_string dest = i > 0 ? iw3_rename_sidecar_destination(member, primary, candidate,
		                                                              dd_slice_of(dest_buf, sizeof dest_buf))
		                             : candidate;
		const rename_snapshot snap = read_rename_snapshot(dest);
		if (!snap.valid || snap.exists)
		{
			return false;
		}
	}
	return true;
}

void iw3_rename_staging_restore(iw3_rename_staging* staging, iw3_array* out_recovered)
{
	if (staging == NULL)
	{
		return;
	}
	staging->restoration_attempted = true;

	for (size_t b = 0; b < staging->bundles.count; ++b)
	{
		const rename_stage_bundle* group = (const rename_stage_bundle*)iw3_array_at(&staging->bundles, b);
		if (group->members.count == 0)
		{
			continue;
		}
		const dd_string primary = *(const dd_string*)iw3_array_at(&group->members, 0);
		if (iw3_path_equal(staging_actual(staging, primary), primary))
		{
			continue;
		}
		char cand_buf[IW3_PATH_CAP];
		dd_string candidate = iw3_text_copy(dd_slice_of(cand_buf, sizeof cand_buf), primary);
		const dd_string folder = sys_path_folder(primary);
		const dd_string stem = iw3_path_stem(primary);
		const dd_string ext = sys_path_extension(primary);

		for (int32_t number = 2; !free_bundle_candidate(staging, group, primary, candidate) && number <= 10000;
		     ++number)
		{
			char name_buf[IW3_NAME_CAP];
			const int n = snprintf(name_buf, sizeof name_buf, "%.*s (%d)%.*s", (int)stem.len, (const char*)stem.p,
			                       number, (int)ext.len, (const char*)ext.p);
			if (n <= 0 || (size_t)n >= sizeof name_buf)
			{
				break;
			}
			candidate = iw3_path_combine(folder, dd_string_make((const uint8_t*)name_buf, (size_t)n),
			                             dd_slice_of(cand_buf, sizeof cand_buf));
		}
		if (!free_bundle_candidate(staging, group, primary, candidate))
		{
			continue;
		}
		for (size_t i = 0; i < group->members.count; ++i)
		{
			const dd_string member = *(const dd_string*)iw3_array_at(&group->members, i);
			size_t entry_idx = SIZE_MAX;
			for (size_t e = 0; e < staging->entries.count; ++e)
			{
				const rename_stage_entry* se = (const rename_stage_entry*)iw3_array_at(&staging->entries, e);
				if (iw3_path_equal(se->original, member))
				{
					entry_idx = e;
					break;
				}
			}
			if (entry_idx == SIZE_MAX)
			{
				continue;
			}
			const rename_stage_entry se = *(const rename_stage_entry*)iw3_array_at(&staging->entries, entry_idx);
			char dest_buf[IW3_PATH_CAP];
			const dd_string dest = i > 0 ? iw3_rename_sidecar_destination(member, primary, candidate,
			                                                              dd_slice_of(dest_buf, sizeof dest_buf))
			                             : candidate;
			if (move_path_exact(se.temporary, dest))
			{
				if (out_recovered != NULL)
				{
					iw3_rename_recovery_result* rec = (iw3_rename_recovery_result*)iw3_array_push(out_recovered);
					if (rec != NULL)
					{
						rec->original = se.original;
						rec->target = iw3_intern(dest);
						rec->failed = false;
					}
				}
				iw3_array_remove(&staging->entries, entry_idx);
			}
		}
	}

	for (size_t i = 0; i < staging->entries.count;)
	{
		const rename_stage_entry se = *(const rename_stage_entry*)iw3_array_at(&staging->entries, i);
		const rename_snapshot snap = read_rename_snapshot(se.temporary);
		if (snap.valid && !snap.exists)
		{
			iw3_array_remove(&staging->entries, i);
			continue;
		}
		char target_buf[IW3_PATH_CAP];
		dd_string target = iw3_string_empty();
		bool restored = false;
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			target = make_unique_path(se.original, NULL, NULL, dd_slice_of(target_buf, sizeof target_buf));
			if (target.len == 0)
			{
				break;
			}
			if (move_path_exact(se.temporary, target))
			{
				restored = true;
				break;
			}
			if (!read_rename_snapshot(target).exists)
			{
				break;
			}
		}
		if (out_recovered != NULL)
		{
			iw3_rename_recovery_result* rec = (iw3_rename_recovery_result*)iw3_array_push(out_recovered);
			if (rec != NULL)
			{
				rec->original = se.original;
				rec->target = iw3_intern(restored ? target : se.temporary);
				rec->failed = !restored;
			}
		}
		if (restored)
		{
			iw3_array_remove(&staging->entries, i);
		}
		else
		{
			++i;
		}
	}
}

static void collect_bundle(const iw3_task_row* row, dd_string primary, iw3_array* out_paths)
{
	iw3_array_init(out_paths, sizeof(dd_string));
	dd_string* p0 = (dd_string*)iw3_array_push(out_paths);
	if (p0 != NULL)
	{
		*p0 = iw3_intern(primary);
	}
	const dd_string* scs = (const dd_string*)row->sidecars.p;
	char buf[IW3_PATH_CAP];
	for (size_t i = 0; i < row->sidecars.count; ++i)
	{
		const dd_string sc_dst = iw3_rename_sidecar_destination(scs[i], row->source, primary,
		                                                        dd_slice_of(buf, sizeof buf));
		dd_string* slot = (dd_string*)iw3_array_push(out_paths);
		if (slot != NULL)
		{
			*slot = iw3_intern(sc_dst);
		}
	}
}

static bool row_unchanged(const iw3_task_row* row)
{
	return dd_string_eq(row->source, row->destination);
}

void iw3_rename_row(iw3_task_row* row, iw3_rename_staging* staging, iw3_occupied_fn in_plan, void* in_plan_ctx)
{
	if (row == NULL || staging == NULL)
	{
		return;
	}
	if (row_unchanged(row))
	{
		row->state = IW3_ROW_SKIPPED;
		iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("Unchanged"));
		return;
	}

	iw3_array sources;
	iw3_array_init(&sources, sizeof(dd_string));
	dd_string* s0 = (dd_string*)iw3_array_push(&sources);
	if (s0 != NULL)
	{
		*s0 = row->source;
	}
	for (size_t i = 0; i < row->sidecars.count; ++i)
	{
		dd_string* slot = (dd_string*)iw3_array_push(&sources);
		if (slot != NULL)
		{
			*slot = *(const dd_string*)iw3_array_at(&row->sidecars, i);
		}
	}

	iw3_array destinations;
	collect_bundle(row, row->destination, &destinations);

	const rename_reviewed* reviewed = (row->context != NULL && row->context->kind == IW3_SHARED_RENAME_REVIEW)
	                                      ? (const rename_reviewed*)row->context
	                                      : NULL;

	bool failed = false;
	bool skipped = false;
	char err_msg[IW3_LINE_CAP];
	err_msg[0] = '\0';

	for (size_t i = 0; i < sources.count; ++i)
	{
		const dd_string src = *(const dd_string*)iw3_array_at(&sources, i);
		const dd_string target = *(const dd_string*)iw3_array_at(&destinations, i);
		const rename_snapshot current = read_rename_snapshot(target);
		if (!current.valid)
		{
			failed = true;
			iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg), iw3_cs("A destination cannot be accessed."));
			break;
		}
		if (!current.exists)
		{
			continue;
		}
		if (iw3_path_equal(staging_actual(staging, src), target))
		{
			if (dd_string_eq(src, target))
			{
				continue;
			}
			if (!iw3_rename_staging_stage(staging, src))
			{
				failed = true;
				iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg),
				              iw3_cs("The case-only rename could not be staged."));
				break;
			}
			continue;
		}
		if (in_plan != NULL && in_plan(in_plan_ctx, target) && iw3_path_equal(staging_actual(staging, target), target))
		{
			if (!iw3_rename_staging_stage(staging, target))
			{
				failed = true;
				iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg), iw3_cs("A name exchange could not be staged."));
				break;
			}
			continue;
		}
		if (i == 0)
		{
			skipped = true;
			row->state = IW3_ROW_SKIPPED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("Skipped - the name was taken after review"));
			break;
		}
		failed = true;
		iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg), iw3_cs("A companion destination was taken after review."));
		break;
	}

	iw3_array moved_from;
	iw3_array moved_to;
	iw3_array_init(&moved_from, sizeof(dd_string));
	iw3_array_init(&moved_to, sizeof(dd_string));

	if (!failed && !skipped)
	{
		for (size_t i = 0; i < sources.count; ++i)
		{
			const dd_string orig_src = *(const dd_string*)iw3_array_at(&sources, i);
			const dd_string actual_src = staging_actual(staging, orig_src);
			const dd_string dst = *(const dd_string*)iw3_array_at(&destinations, i);
			if (dd_string_eq(actual_src, dst))
			{
				continue;
			}
			const rename_snapshot expected = read_rename_snapshot(actual_src);
			if (!expected.valid || !expected.exists)
			{
				failed = true;
				iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg),
				              i > 0 ? iw3_cs("A companion file could not be renamed.")
				                    : iw3_cs("The source file could not be found."));
				break;
			}
			if (reviewed != NULL && i < reviewed->source_states.count)
			{
				const rename_snapshot* rs = (const rename_snapshot*)iw3_array_at(&reviewed->source_states, i);
				if (expected.file.volume != rs->file.volume || expected.file.identity != rs->file.identity)
				{
					failed = true;
					iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg),
					              iw3_cs("A source or companion changed before it could be renamed."));
					break;
				}
			}
			if (!move_path_exact(actual_src, dst))
			{
				failed = true;
				iw3_text_copy(dd_slice_of(err_msg, sizeof err_msg),
				              i > 0 ? iw3_cs("A companion file could not be renamed.")
				                    : iw3_cs("The file could not be renamed."));
				break;
			}
			if (state.after_move_for_test != NULL)
			{
				state.after_move_for_test(actual_src, dst);
			}
			dd_string* mf = (dd_string*)iw3_array_push(&moved_from);
			dd_string* mt = (dd_string*)iw3_array_push(&moved_to);
			if (mf != NULL && mt != NULL)
			{
				*mf = dst;
				*mt = actual_src;
			}
		}
	}

	if (failed)
	{
		for (size_t i = moved_from.count; i > 0; --i)
		{
			const dd_string mf = *(const dd_string*)iw3_array_at(&moved_from, i - 1u);
			const dd_string mt = *(const dd_string*)iw3_array_at(&moved_to, i - 1u);
			(void)move_path_exact(mf, mt);
		}
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), dd_string_cstr(err_msg));
	}
	else if (!skipped)
	{
		for (size_t i = 0; i < moved_to.count; ++i)
		{
			const dd_string mt = *(const dd_string*)iw3_array_at(&moved_to, i);
			staging_settled(staging, mt);
		}
		iw3_text_copy(dd_slice_of(row->change, sizeof row->change), sys_path_file_name(row->destination));
	}

	iw3_array_free(&moved_from);
	iw3_array_free(&moved_to);
	iw3_array_free(&destinations);
	iw3_array_free(&sources);
}

static void make_rename_plan_impl(dd_view_string sources, dd_string pattern, int32_t start_number,
                                  iw3_collision_policy policy, bool direct, iw3_task_plan* out_plan)
{
	if (out_plan == NULL)
	{
		return;
	}
	if (pattern.len == 0)
	{
		iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
		              iw3_cs("Enter a name template."));
		return;
	}
	if (start_number < 0 || start_number > 999999999)
	{
		iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
		              iw3_cs("The sequence is outside the supported range."));
		return;
	}

	iw3_hash all_sources;
	iw3_hash_init(&all_sources);
	iw3_array proposed;
	iw3_array_init(&proposed, sizeof(dd_string));
	char path_buf[IW3_PATH_CAP];
	const dd_slice_u8 path_scratch = dd_slice_of(path_buf, sizeof path_buf);

	for (size_t i = 0; i < sources.len; ++i)
	{
		const dd_string source = sources.p[i];
		iw3_task_row row;
		memset(&row, 0, sizeof row);
		row.source = iw3_intern(source);
		row.state = IW3_ROW_PENDING;
		row.context_kind = IW3_ROW_CTX_RENAME;
		iw3_array_init(&row.sidecars, sizeof(dd_string));

		const rename_snapshot source_state = read_rename_snapshot(source);
		const bool is_dir = source_state.directory;
		if (!is_dir && iw3_sidecar_paths(source, &row.sidecars) != DD_OK)
		{
			row.state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
			              iw3_cs("Not enough memory to find the companions."));
		}

		rename_reviewed* review = (rename_reviewed*)iw3_shared_alloc(sizeof(rename_reviewed), IW3_SHARED_RENAME_REVIEW,
		                                                             rename_reviewed_release);
		if (review == NULL)
		{
			iw3_array_free(&row.sidecars);
			continue;
		}
		review->direct = direct;
		review->parent = iw3_intern(sys_path_folder(source));
		review->has_parent_state = iw3_snapshot_file(review->parent, &review->parent_state);
		iw3_array_init(&review->sources, sizeof(dd_string));
		iw3_array_init(&review->destinations, sizeof(dd_string));
		iw3_array_init(&review->source_states, sizeof(rename_snapshot));
		iw3_array_init(&review->destination_states, sizeof(rename_snapshot));

		dd_string* rs0 = (dd_string*)iw3_array_push(&review->sources);
		if (rs0 != NULL)
		{
			*rs0 = row.source;
		}
		for (size_t s = 0; s < row.sidecars.count; ++s)
		{
			dd_string* rss = (dd_string*)iw3_array_push(&review->sources);
			if (rss != NULL)
			{
				*rss = *(const dd_string*)iw3_array_at(&row.sidecars, s);
			}
		}
		for (size_t s = 0; s < review->sources.count; ++s)
		{
			const dd_string m = *(const dd_string*)iw3_array_at(&review->sources, s);
			(void)iw3_hash_put(&all_sources, iw3_hash_string_nocase(m), 1);
			const rename_snapshot msnap = (s == 0) ? source_state : read_rename_snapshot(m);
			rename_snapshot* slot = (rename_snapshot*)iw3_array_push(&review->source_states);
			if (slot != NULL)
			{
				*slot = msnap;
			}
			if (!msnap.valid || !msnap.exists || msnap.reparse || (direct && !msnap.writable) ||
			    !review->has_parent_state || review->parent_state.reparse)
			{
				row.state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
				              iw3_cs("The file or companion cannot be renamed here."));
			}
		}

		if (is_dir && !direct)
		{
			row.state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
			              iw3_cs("Batch Rename does not operate on folder trees."));
		}

		char name_buf[IW3_NAME_CAP];
		dd_string name = iw3_string_empty();
		if (is_dir)
		{
			name = sys_path_file_name(source);
		}
		else
		{
			const iw3_item_metadata md = iw3_read_metadata(source);
			name = iw3_expand_tokens(pattern, &md, source, start_number + (int32_t)i,
			                         dd_slice_of(name_buf, sizeof name_buf));
		}

		char final_name_buf[IW3_NAME_CAP];
		const dd_string ext = is_dir ? iw3_string_empty() : sys_path_extension(source);
		const int fn_len = snprintf(final_name_buf, sizeof final_name_buf, "%.*s%.*s", (int)name.len,
		                            (const char*)name.p, (int)ext.len, (const char*)ext.p);
		const dd_string final_name = fn_len > 0 && (size_t)fn_len < sizeof final_name_buf
		                                 ? dd_string_make((const uint8_t*)final_name_buf, (size_t)fn_len)
		                                 : iw3_string_empty();

		if (row.state != IW3_ROW_BLOCKED)
		{
			const iw3_name_problem prob = iw3_validate_file_name(final_name);
			if (name.len == 0 || prob != IW3_NAME_OK || final_name.len > 255u)
			{
				row.state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
				              name.len == 0 ? iw3_cs("The template produces an empty name.")
				                            : (final_name.len > 255u ? iw3_cs("The new name exceeds 255 characters.")
				                                                     : iw3_describe_name_problem(prob)));
			}
			else
			{
				const dd_string dst = iw3_path_combine(sys_path_folder(source), final_name, path_scratch);
				row.destination = iw3_intern(dst);
			}
		}

		if (row.state != IW3_ROW_BLOCKED && row_unchanged(&row))
		{
			row.state = IW3_ROW_SKIPPED;
			iw3_text_copy(dd_slice_of(row.change, sizeof row.change), iw3_cs("Unchanged"));
		}

		row.context = &review->shared;
		dd_string* prop_slot = (dd_string*)iw3_array_push(&proposed);
		if (prop_slot != NULL)
		{
			*prop_slot = row.destination;
		}
		iw3_task_row* const row_slot = (iw3_task_row*)iw3_array_push(&out_plan->rows);
		if (row_slot != NULL)
		{
			*row_slot = row;
		}
	}

	const iw3_collision_policy effective_policy = (policy == IW3_COLLISION_REPLACE) ? IW3_COLLISION_BLOCK : policy;

	iw3_hash claimed;
	iw3_hash_init(&claimed);

	for (size_t i = 0; i < out_plan->rows.count; ++i)
	{
		iw3_task_row* row = (iw3_task_row*)iw3_array_at(&out_plan->rows, i);
		if (row->state == IW3_ROW_BLOCKED || row->state == IW3_ROW_SKIPPED)
		{
			continue;
		}

		bool disk = false;
		bool duplicate = false;
		bool inaccessible = false;

		iw3_array cand_bundle;
		collect_bundle(row, row->destination, &cand_bundle);
		iw3_hash members;
		iw3_hash_init(&members);
		for (size_t m = 0; m < cand_bundle.count; ++m)
		{
			const dd_string t = *(const dd_string*)iw3_array_at(&cand_bundle, m);
			const uint64_t hk = iw3_hash_string_nocase(t);
			const rename_snapshot sn = read_rename_snapshot(t);
			if (!sn.valid)
			{
				inaccessible = true;
			}
			if (iw3_hash_get(&claimed, hk, NULL) || iw3_hash_get(&members, hk, NULL))
			{
				duplicate = true;
			}
			(void)iw3_hash_put(&members, hk, 1);
			if (sn.exists || (!direct && iw3_hash_get(&all_sources, hk, NULL)))
			{
				disk = true;
			}
		}
		iw3_hash_free(&members);
		iw3_array_free(&cand_bundle);

		if (disk || duplicate || inaccessible)
		{
			if (effective_policy == IW3_COLLISION_AUTO_RENAME)
			{
				const dd_string base_prop = *(const dd_string*)iw3_array_at(&proposed, i);
				const dd_string folder = sys_path_folder(base_prop);
				const dd_string stem = iw3_path_stem(base_prop);
				const dd_string ext = sys_path_extension(base_prop);
				bool found = false;

				for (int32_t suffix = 2; suffix <= 10000; ++suffix)
				{
					char cname[IW3_NAME_CAP];
					const int cn = snprintf(cname, sizeof cname, "%.*s (%d)%.*s", (int)stem.len, (const char*)stem.p,
					                        suffix, (int)ext.len, (const char*)ext.p);
					if (cn <= 0 || (size_t)cn >= sizeof cname || (size_t)cn > 255u)
					{
						break;
					}
					const dd_string cpath = iw3_path_combine(folder, dd_string_make((const uint8_t*)cname, (size_t)cn),
					                                         path_scratch);

					bool c_coll = false;
					iw3_array cb;
					collect_bundle(row, cpath, &cb);
					iw3_hash cm;
					iw3_hash_init(&cm);
					for (size_t m = 0; m < cb.count; ++m)
					{
						const dd_string t = *(const dd_string*)iw3_array_at(&cb, m);
						const uint64_t hk = iw3_hash_string_nocase(t);
						const rename_snapshot sn = read_rename_snapshot(t);
						if (!sn.valid || iw3_hash_get(&claimed, hk, NULL) || iw3_hash_get(&cm, hk, NULL) || sn.exists ||
						    (!direct && iw3_hash_get(&all_sources, hk, NULL)))
						{
							c_coll = true;
							break;
						}
						(void)iw3_hash_put(&cm, hk, 1);
					}
					iw3_hash_free(&cm);
					iw3_array_free(&cb);

					if (!c_coll)
					{
						row->destination = iw3_intern(cpath);
						iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("Auto-renamed"));
						found = true;
						break;
					}
				}
				if (!found)
				{
					row->state = IW3_ROW_BLOCKED;
					iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
					              iw3_cs("No free name for this item and all its companions."));
					continue;
				}
			}
			else if (effective_policy == IW3_COLLISION_SKIP)
			{
				row->state = IW3_ROW_SKIPPED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
				              iw3_cs("Skip - the item or a companion destination is occupied."));
				continue;
			}
			else
			{
				row->state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
				              duplicate ? iw3_cs("Two items or companions claim this name.")
				                        : (inaccessible ? iw3_cs("A destination could not be inspected.")
				                                        : iw3_cs("File or companion exists.")));
				continue;
			}
		}

		row->state = IW3_ROW_READY;
		iw3_array cb;
		collect_bundle(row, row->destination, &cb);
		for (size_t m = 0; m < cb.count; ++m)
		{
			const dd_string t = *(const dd_string*)iw3_array_at(&cb, m);
			(void)iw3_hash_put(&claimed, iw3_hash_string_nocase(t), 1);
		}
		iw3_array_free(&cb);
	}

	iw3_hash_free(&claimed);

	for (size_t i = 0; i < out_plan->rows.count; ++i)
	{
		iw3_task_row* row = (iw3_task_row*)iw3_array_at(&out_plan->rows, i);
		rename_reviewed* review = (rename_reviewed*)(uintptr_t)row->context;
		if (review != NULL && row->destination.len > 0)
		{
			iw3_array dests;
			collect_bundle(row, row->destination, &dests);
			for (size_t m = 0; m < dests.count; ++m)
			{
				const dd_string d = *(const dd_string*)iw3_array_at(&dests, m);
				dd_string* dslot = (dd_string*)iw3_array_push(&review->destinations);
				if (dslot != NULL)
				{
					*dslot = d;
				}
				rename_snapshot* sn = (rename_snapshot*)iw3_array_push(&review->destination_states);
				if (sn != NULL)
				{
					*sn = read_rename_snapshot(d);
				}
			}
			iw3_array_free(&dests);
		}
		if (row->state == IW3_ROW_BLOCKED && out_plan->block_reason[0] == '\0')
		{
			iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
			              dd_string_cstr(row->change));
		}
		if (row->state == IW3_ROW_SKIPPED)
		{
			out_plan->skips += 1u;
		}
		const dd_string ch = dd_string_cstr(row->change);
		const bool is_auto = txt_str_starts(ch, iw3_cs("Auto-renamed"));
		const bool is_skip = txt_str_starts(ch, iw3_cs("Skip -"));
		if (is_auto)
		{
			out_plan->renames += 1u;
		}
		if (is_skip)
		{
			out_plan->collision_skips += 1u;
		}
		if (is_auto || is_skip || (row->state == IW3_ROW_BLOCKED && row->destination.len > 0))
		{
			out_plan->collisions += 1u;
		}
	}

	if (out_plan->block_reason[0] == '\0' && iw3_task_plan_count(out_plan, IW3_ROW_READY) == 0)
	{
		iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
		              out_plan->rows.count == 0 ? iw3_cs("Nothing to rename.")
		                                        : iw3_cs("Every item is unchanged or would be skipped."));
	}

	iw3_array_free(&proposed);
	iw3_hash_free(&all_sources);
}

void iw3_rename_analyze(dd_view_string sources, dd_string pattern, int32_t start_number, iw3_collision_policy policy,
                        iw3_task_plan* out_plan)
{
	make_rename_plan_impl(sources, pattern, start_number, policy, false, out_plan);
}

void iw3_rename_direct_plan(dd_string source, dd_string new_name, iw3_task_plan* out_plan)
{
	if (out_plan == NULL)
	{
		return;
	}
	const dd_view_string one = {&source, 1};
	make_rename_plan_impl(one, iw3_cs("{name}"), 1, IW3_COLLISION_BLOCK, true, out_plan);
	if (out_plan->rows.count != 1)
	{
		return;
	}
	iw3_task_row* row = (iw3_task_row*)iw3_array_at(&out_plan->rows, 0);
	if (row->context == NULL)
	{
		return;
	}
	const iw3_name_problem prob = iw3_validate_file_name(new_name);
	if (prob != IW3_NAME_OK || new_name.len > 255u)
	{
		iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
		              prob == IW3_NAME_OK ? iw3_cs("The new name exceeds 255 characters.")
		                                  : iw3_describe_name_problem(prob));
		row->state = IW3_ROW_BLOCKED;
		return;
	}

	char dst_buf[IW3_PATH_CAP];
	row->destination = iw3_intern(
		iw3_path_combine(sys_path_folder(row->source), new_name, dd_slice_of(dst_buf, sizeof dst_buf)));
	out_plan->block_reason[0] = '\0';
	row->state = row_unchanged(row) ? IW3_ROW_SKIPPED : IW3_ROW_READY;
	iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
	              row->state == IW3_ROW_SKIPPED ? iw3_cs("Unchanged") : sys_path_file_name(row->destination));

	rename_reviewed* review = (rename_reviewed*)(uintptr_t)row->context;
	if (review != NULL)
	{
		iw3_array_clear(&review->destinations);
		iw3_array_clear(&review->destination_states);
		iw3_array dests;
		collect_bundle(row, row->destination, &dests);
		iw3_hash claimed;
		iw3_hash_init(&claimed);
		for (size_t i = 0; i < dests.count; ++i)
		{
			const dd_string target = *(const dd_string*)iw3_array_at(&dests, i);
			dd_string* dslot = (dd_string*)iw3_array_push(&review->destinations);
			if (dslot != NULL)
			{
				*dslot = target;
			}
			const rename_snapshot cur = read_rename_snapshot(target);
			rename_snapshot* sslot = (rename_snapshot*)iw3_array_push(&review->destination_states);
			if (sslot != NULL)
			{
				*sslot = cur;
			}
			const uint64_t hk = iw3_hash_string_nocase(target);
			const dd_string rsrc = *(const dd_string*)iw3_array_at(&review->sources, i);
			if (!cur.valid || iw3_hash_get(&claimed, hk, NULL) || (cur.exists && !iw3_path_equal(target, rsrc)))
			{
				row->state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
				              iw3_cs(
								  "The new filename or a companion destination is occupied or cannot be inspected."));
			}
			(void)iw3_hash_put(&claimed, hk, 1);
		}
		iw3_hash_free(&claimed);
		iw3_array_free(&dests);
	}
}

static bool same_parent_folder(const rename_reviewed* review)
{
	iw3_file_snapshot cur;
	if (!review->has_parent_state || !iw3_snapshot_file(review->parent, &cur))
	{
		return false;
	}
	return !cur.reparse && cur.volume == review->parent_state.volume && cur.identity == review->parent_state.identity;
}

static bool string_arrays_equal(const iw3_array* a, const iw3_array* b)
{
	if (a->count != b->count)
	{
		return false;
	}
	for (size_t i = 0; i < a->count; ++i)
	{
		const dd_string sa = *(const dd_string*)iw3_array_at(a, i);
		const dd_string sb = *(const dd_string*)iw3_array_at(b, i);
		if (!iw3_path_equal(sa, sb))
		{
			return false;
		}
	}
	return true;
}

static bool rename_copy_revalidate(void* ctx, iw3_task_row* row)
{
	(void)ctx;
	const rename_reviewed* review = (row->context != NULL && row->context->kind == IW3_SHARED_RENAME_REVIEW)
	                                    ? (const rename_reviewed*)row->context
	                                    : NULL;
	if (review != NULL && !review->direct && !row->replace && review->sources.count > 0 &&
	    dd_string_eq(row->source, *(const dd_string*)iw3_array_at(&review->sources, 0)) && same_parent_folder(review))
	{
		iw3_array cur_src_bundle;
		collect_bundle(row, row->source, &cur_src_bundle);
		iw3_array cur_dst_bundle;
		collect_bundle(row, row->destination, &cur_dst_bundle);
		iw3_array cur_sidecars;
		iw3_array_init(&cur_sidecars, sizeof(dd_string));
		const bool listed = iw3_sidecar_paths(row->source, &cur_sidecars) == DD_OK;

		const bool match = listed && string_arrays_equal(&cur_src_bundle, &review->sources) &&
		                   string_arrays_equal(&cur_dst_bundle, &review->destinations) &&
		                   string_arrays_equal(&cur_sidecars, &row->sidecars);

		iw3_array_free(&cur_sidecars);
		iw3_array_free(&cur_dst_bundle);
		iw3_array_free(&cur_src_bundle);

		if (match)
		{
			for (size_t i = 0; i < review->sources.count; ++i)
			{
				const dd_string s = *(const dd_string*)iw3_array_at(&review->sources, i);
				const rename_snapshot* rs = (const rename_snapshot*)iw3_array_at(&review->source_states, i);
				const rename_snapshot cur = read_rename_snapshot(s);
				if (rs->directory || !rename_snapshot_same(rs, &cur))
				{
					iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
					              iw3_cs("A photo or companion changed after Review. Analyze again."));
					return false;
				}
			}
			return true;
		}
	}
	iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
	              iw3_cs("The files or folder changed after Review. Analyze again."));
	return false;
}

static void rename_copy_act(void* ctx, iw3_task_row* row)
{
	const bool ready = ctx != NULL;
	if (!ready || !rename_copy_revalidate(NULL, row))
	{
		row->state = IW3_ROW_FAILED;
		return;
	}
	const rename_reviewed* review = (const rename_reviewed*)row->context;
	for (size_t i = 0; i < review->destinations.count; ++i)
	{
		const dd_string d = *(const dd_string*)iw3_array_at(&review->destinations, i);
		const rename_snapshot target = read_rename_snapshot(d);
		if (target.valid && !target.exists)
		{
			continue;
		}
		row->state = (i > 0 || !target.valid) ? IW3_ROW_FAILED : IW3_ROW_SKIPPED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("A destination is occupied or cannot be inspected. All originals were kept."));
		return;
	}
	for (size_t i = 0; i < review->sources.count; ++i)
	{
		const dd_string src = *(const dd_string*)iw3_array_at(&review->sources, i);
		const dd_string dst = *(const dd_string*)iw3_array_at(&review->destinations, i);
		const rename_snapshot* rs = (const rename_snapshot*)iw3_array_at(&review->source_states, i);
		const rename_snapshot cur = read_rename_snapshot(src);
		if (!same_parent_folder(review) || !rename_snapshot_same(rs, &cur) || !copy_file_op(src, dst, NULL))
		{
			row->state = IW3_ROW_FAILED;
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
			              i == 0 ? iw3_cs("Could not copy file. Originals were kept.")
			                     : iw3_cs("Could not copy companion file. Originals and completed copies were kept."));
			return;
		}
	}
	iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("Copied"));
}

static void rename_copy_undo_paths(void* ctx, const iw3_task_row* row, iw3_array* out_paths)
{
	(void)ctx;
	iw3_array dests;
	collect_bundle(row, row->destination, &dests);
	for (size_t i = 0; i < dests.count; ++i)
	{
		dd_string* slot = (dd_string*)iw3_array_push(out_paths);
		if (slot != NULL)
		{
			*slot = *(const dd_string*)iw3_array_at(&dests, i);
		}
	}
	iw3_array_free(&dests);
}

typedef struct rename_direct_run_ctx
{
	iw3_rename_staging staging;
	iw3_task_plan plan_copy;
	bool aborted;
} rename_direct_run_ctx;

static rename_direct_run_ctx g_direct_run_ctx = {0};
static bool g_direct_run_ctx_init = false;

static bool direct_in_plan(void* ctx, dd_string path)
{
	const iw3_task_plan* plan = (const iw3_task_plan*)ctx;
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (r->state == IW3_ROW_READY && iw3_path_equal(r->source, path))
		{
			return true;
		}
	}
	return false;
}

static bool rename_direct_revalidate(void* ctx, iw3_task_row* row)
{
	(void)ctx;
	const rename_reviewed* review = (row->context != NULL && row->context->kind == IW3_SHARED_RENAME_REVIEW)
	                                    ? (const rename_reviewed*)row->context
	                                    : NULL;
	if (review != NULL && review->direct && !row->replace && review->sources.count > 0 && same_parent_folder(review))
	{
		const rename_snapshot* rs = (const rename_snapshot*)iw3_array_at(&review->source_states, 0);
		const rename_snapshot cur = read_rename_snapshot(row->source);
		if (rename_snapshot_same(rs, &cur))
		{
			return true;
		}
	}
	iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
	              iw3_cs("The file or folder changed after Review. Analyze again."));
	return false;
}

static void rename_direct_act(void* ctx, iw3_task_row* row)
{
	rename_direct_run_ctx* dc = (rename_direct_run_ctx*)ctx;
	if (dc->aborted)
	{
		row->state = IW3_ROW_FAILED;
		return;
	}
	iw3_rename_row(row, &dc->staging, direct_in_plan, &dc->plan_copy);
}

static void rename_direct_finish(void* ctx, iw3_task_plan* plan)
{
	(void)plan;
	rename_direct_run_ctx* dc = (rename_direct_run_ctx*)ctx;
	iw3_rename_staging_restore(&dc->staging, NULL);
	iw3_rename_staging_free(&dc->staging);
	iw3_task_plan_free(&dc->plan_copy);
	g_direct_run_ctx_init = false;
}

static void rename_direct_undo_paths(void* ctx, const iw3_task_row* row, iw3_array* out_paths)
{
	(void)ctx;
	const rename_reviewed* review = (row != NULL && row->context != NULL &&
	                                 row->context->kind == IW3_SHARED_RENAME_REVIEW)
	                                    ? (const rename_reviewed*)row->context
	                                    : NULL;
	if (review == NULL)
	{
		return;
	}
	for (size_t i = 0; i < review->sources.count; ++i)
	{
		dd_string* slot = (dd_string*)iw3_array_push(out_paths);
		if (slot != NULL)
		{
			*slot = *(const dd_string*)iw3_array_at(&review->sources, i);
		}
	}
	for (size_t i = 0; i < review->destinations.count; ++i)
	{
		dd_string* slot = (dd_string*)iw3_array_push(out_paths);
		if (slot != NULL)
		{
			*slot = *(const dd_string*)iw3_array_at(&review->destinations, i);
		}
	}
}

/* The batch copy's context is a token: its act refuses a run without one. */
static uint8_t rename_copy_ready_token;

iw3_task_run_options iw3_rename_run_options(const iw3_task_plan* plan)
{
	iw3_task_run_options opts;
	memset(&opts, 0, sizeof opts);

	const rename_reviewed* first_review =
		(plan != NULL && plan->rows.count == 1)
			? (const rename_reviewed*)((const iw3_task_row*)iw3_array_at(&plan->rows, 0))->context
			: NULL;
	const bool is_direct = first_review != NULL && first_review->shared.kind == IW3_SHARED_RENAME_REVIEW &&
	                       first_review->direct;

	if (!is_direct)
	{
		iw3_text_copy(dd_slice_of(opts.undo_label, sizeof opts.undo_label), iw3_cs("Batch Rename copies"));
		opts.undo_partial = true;
		opts.undo_paths = rename_copy_undo_paths;
		opts.revalidate = rename_copy_revalidate;
		opts.act = rename_copy_act;
		opts.act_ctx = iw3_task_plan_can_run(plan) ? &rename_copy_ready_token : NULL;
		return opts;
	}

	if (g_direct_run_ctx_init)
	{
		iw3_rename_staging_free(&g_direct_run_ctx.staging);
		iw3_task_plan_free(&g_direct_run_ctx.plan_copy);
	}
	iw3_rename_staging_init(&g_direct_run_ctx.staging);
	iw3_task_plan_init(&g_direct_run_ctx.plan_copy);
	(void)iw3_task_plan_copy(&g_direct_run_ctx.plan_copy, plan);
	g_direct_run_ctx.aborted = !iw3_task_plan_can_run(plan);
	g_direct_run_ctx_init = true;

	iw3_text_copy(dd_slice_of(opts.undo_label, sizeof opts.undo_label), iw3_cs("Rename"));
	opts.undo_all_before_run = true;
	opts.undo_paths = rename_direct_undo_paths;
	opts.revalidate = rename_direct_revalidate;
	opts.act = rename_direct_act;
	opts.act_ctx = &g_direct_run_ctx;
	opts.finish = rename_direct_finish;
	opts.finish_ctx = &g_direct_run_ctx;
	return opts;
}

bool iw3_view_rename_test_row_style(size_t index, uint32_t* out_icon, uint32_t* out_color)
{
	if (index >= state.list.rows.count)
	{
		return false;
	}
	const iw3_list_row* r = (const iw3_list_row*)iw3_array_at(&state.list.rows, index);
	if (out_icon != NULL)
	{
		*out_icon = r->icons[1];
	}
	if (out_color != NULL)
	{
		*out_color = r->text_color[2];
	}
	return true;
}
