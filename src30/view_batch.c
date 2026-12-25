// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Convert or Resize task view implementation. Keeps originals intact and writes converted
// copies (JPEG, PNG, WebP, JPEG XL, AVIF) to the chosen destination folder (TaskConvert.cpp).

#include "view_batch.h"

#include "app.h"
#include "app_command_ids.h"
#include "app_icons.h"
#include "app_settings.h"
#include "app_undo.h"
#include "app_util.h"
#include "iw3_async.h"
#include "media_edit.h"
#include "model.h"
#include "model_items.h"
#include "libdesktop/platform/dialogs.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/number.h"

#include <stdio.h>

/* ---- Control IDs --------------------------------------------------------------------------------------------- */

enum
{
	BATCH_ID_TABLE = 1,
	BATCH_ID_PANEL,
	BATCH_ID_INFO_ICON,
	BATCH_ID_INFO_TITLE,
	BATCH_ID_INFO_DESC,
	BATCH_ID_THUMBS_ROW,
	BATCH_ID_THUMBS_REPEAT,
	BATCH_ID_THUMB_PIC,
	BATCH_ID_THUMBS_OVERFLOW,
	BATCH_ID_SUMMARY,
	BATCH_ID_DEST_LABEL,
	BATCH_ID_DEST_EDIT,
	BATCH_ID_DEST_BROWSE,
	BATCH_ID_FORMAT_RADIO,
	BATCH_ID_FORMAT_JPEG = 101,
	BATCH_ID_FORMAT_PNG = 102,
	BATCH_ID_FORMAT_WEBP = 103,
	BATCH_ID_FORMAT_JXL = 104,
	BATCH_ID_FORMAT_AVIF = 105,
	BATCH_ID_LIMIT_CHECK = 20,
	BATCH_ID_LIMIT_ROW,
	BATCH_ID_LIMIT_LABEL,
	BATCH_ID_LIMIT_EDIT,
	BATCH_ID_LIMIT_SUFFIX,
	BATCH_ID_COLLISION_LABEL,
	BATCH_ID_COLLISION_RADIO,
	BATCH_ID_OPTIONS_DIVIDER,
	BATCH_ID_JPEG_QUALITY_LABEL,
	BATCH_ID_JPEG_QUALITY_SLIDER,
	BATCH_ID_JPEG_NOTE,
	BATCH_ID_PNG_NOTE,
	BATCH_ID_WEBP_QUALITY_LABEL,
	BATCH_ID_WEBP_QUALITY_SLIDER,
	BATCH_ID_WEBP_LOSSLESS,
	BATCH_ID_WEBP_NOTE,
	BATCH_ID_JXL_QUALITY_LABEL,
	BATCH_ID_JXL_QUALITY_SLIDER,
	BATCH_ID_JXL_LOSSLESS,
	BATCH_ID_JXL_NOTE,
	BATCH_ID_AVIF_QUALITY_LABEL,
	BATCH_ID_AVIF_QUALITY_SLIDER,
	BATCH_ID_AVIF_LOSSLESS,
	BATCH_ID_AVIF_NOTE,
	BATCH_ID_SPLIT,
	BATCH_ID_JPEG_QUALITY_ROW = 240,
	BATCH_ID_WEBP_QUALITY_ROW,
	BATCH_ID_JXL_QUALITY_ROW,
	BATCH_ID_AVIF_QUALITY_ROW,
	BATCH_ID_JPEG_QUALITY_NUMBER,
	BATCH_ID_WEBP_QUALITY_NUMBER,
	BATCH_ID_JXL_QUALITY_NUMBER,
	BATCH_ID_AVIF_QUALITY_NUMBER,
	IW3_BATCH_BROWSE_TOKEN = 0x42415431
};

enum
{
	BATCH_MAX_THUMBS = 7
};

typedef struct batch_thumb_slot
{
	ui_picture_state pic;
} batch_thumb_slot;

/* ---- Static module state ------------------------------------------------------------------------------------- */

typedef struct iw3_view_batch_state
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
	batch_thumb_slot thumbs[BATCH_MAX_THUMBS];
	ui_label_state thumbs_overflow;
	char thumbs_overflow_buf[32];
	ui_label_state summary_label;
	char summary_buf[IW3_LINE_CAP];
	ui_separator_state sep_summary;

	ui_label_state dest_label;
	ui_edit_state dest_edit;
	char dest_buf[IW3_PATH_CAP];
	ui_button_state dest_browse;

	ui_radio_state format_radio;
	ui_separator_state sep_format;
	ui_check_state limit_check;
	ui_label_state limit_label;
	ui_edit_state limit_edit;
	char limit_buf[32];
	char limit_undo[64];
	ui_label_state limit_suffix;
	ui_separator_state sep_limit;

	ui_label_state collision_label;
	ui_radio_state collision_radio;
	ui_separator_state options_divider;

	ui_label_state jpeg_quality_label;
	ui_box_state jpeg_quality_row;
	ui_slider_state jpeg_quality_slider;
	ui_number_state jpeg_quality_number;
	ui_label_state jpeg_note;
	ui_label_state png_note;

	ui_label_state webp_quality_label;
	ui_box_state webp_quality_row;
	ui_slider_state webp_quality_slider;
	ui_number_state webp_quality_number;
	ui_check_state webp_lossless;
	ui_label_state webp_note;

	ui_label_state jxl_quality_label;
	ui_box_state jxl_quality_row;
	ui_slider_state jxl_quality_slider;
	ui_number_state jxl_quality_number;
	ui_check_state jxl_lossless;
	ui_label_state jxl_note;

	ui_label_state avif_quality_label;
	ui_box_state avif_quality_row;
	ui_slider_state avif_quality_slider;
	ui_number_state avif_quality_number;
	ui_check_state avif_lossless;
	ui_label_state avif_note;

	iw3_view_list list;
	iw3_array rows;        /* iw3_convert_row */
	iw3_array thumb_paths; /* dd_string (interned) */
	iw3_image_save_format formats[5];
	size_t format_count;
	bool formats_loaded;

	uint64_t analysis_generation;
	bool analysis_valid;
	bool analyzing;
	bool finished;
	bool reviewing;
	bool options_changed_during_run;
	bool close_pending;
	char plan_block_reason[IW3_LINE_CAP];
	char title_buf[IW3_LINE_CAP];
} iw3_view_batch_state;

static uint32_t batch_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

static const ui_def batch_def[] = {
	{.kind = UI_SPLIT,
     .children = 2,
     .id = BATCH_ID_SPLIT,
     .state = offsetof(iw3_view_batch_state, split),
     .style = UI_SPLIT_ROW,
     .flags = UI_SPLIT_RATIO,
     .min = 260.0},
	{.kind = UI_TABLE,
     .id = BATCH_ID_TABLE,
     .flags = UI_SCROLL_SPLIT_RAIL,
     .state = offsetof(iw3_view_batch_state, table)},
	{.kind = UI_SCROLL,
     .id = BATCH_ID_PANEL,
     .pad = 12,
     .state = offsetof(iw3_view_batch_state, panel_scroll),
     .children = 1},
	{.kind = UI_COLUMN, .children = 26, .gap = IW3_GAP_CONTROL},
	/* Header card */
	{.kind = UI_COLUMN,
     .children = 2,
     .pad = 8,
     .gap = IW3_GAP_CONTROL,
     .flags = UI_PANEL,
     .state = offsetof(iw3_view_batch_state, header)},
	{.kind = UI_ROW, .children = 2, .gap = 8},
	{.kind = UI_CANVAS,
     .id = BATCH_ID_INFO_ICON,
     .width = 36,
     .height = 36,
     .icon = IW3_ICON_CONVERT,
     .state = offsetof(iw3_view_batch_state, info_icon)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_INFO_TITLE,
     .grow = 1,
     .style = UI_TEXT_HEADING,
     .flags = UI_WRAP,
     .text = DD_STR("Convert"),
     .state = offsetof(iw3_view_batch_state, info_title)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_INFO_DESC,
     .text = DD_STR("Convert the selected photos to another format and optionally limit their size. The originals are "
                    "kept and new files are written to the destination folder."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, info_desc)},
	/* Selection thumbnails + summary */
	{.kind = UI_ROW, .children = 2, .gap = 4, .align = UI_ALIGN_CENTRE},
	{.kind = UI_REPEAT,
     .id = BATCH_ID_THUMBS_REPEAT,
     .style = UI_REPEAT_ROW,
     .gap = 4,
     .extra = offsetof(iw3_view_batch_state, thumbs),
     .extra_capacity = sizeof(((iw3_view_batch_state*)0)->thumbs),
     .stride = sizeof(batch_thumb_slot),
     .state = offsetof(iw3_view_batch_state, thumbs_repeat),
     .children = 1},
	{.kind = UI_PICTURE,
     .id = BATCH_ID_THUMB_PIC,
     .width = 48,
     .height = 48,
     .state = (uint32_t)offsetof(iw3_view_batch_state, thumbs[0].pic)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_THUMBS_OVERFLOW,
     .state = offsetof(iw3_view_batch_state, thumbs_overflow),
     .buffer = offsetof(iw3_view_batch_state, thumbs_overflow_buf),
     .capacity = (uint32_t)sizeof(((iw3_view_batch_state*)0)->thumbs_overflow_buf)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_SUMMARY,
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, summary_label),
     .buffer = offsetof(iw3_view_batch_state, summary_buf),
     .capacity = sizeof(((iw3_view_batch_state*)0)->summary_buf)},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_view_batch_state, sep_summary)},
	/* Destination folder */
	{.kind = UI_LABEL,
     .id = BATCH_ID_DEST_LABEL,
     .text = DD_STR("Destination folder:"),
     .state = offsetof(iw3_view_batch_state, dest_label)},
	{.kind = UI_ROW, .children = 2, .gap = 4, .align = UI_ALIGN_CENTRE},
	{.kind = UI_EDIT,
     .id = BATCH_ID_DEST_EDIT,
     .text = DD_STR("Destination folder"),
     .grow = 1,
     .flags = UI_READ_ONLY,
     .state = offsetof(iw3_view_batch_state, dest_edit),
     .buffer = offsetof(iw3_view_batch_state, dest_buf),
     .capacity = sizeof(((iw3_view_batch_state*)0)->dest_buf)},
	{.kind = UI_BUTTON,
     .id = BATCH_ID_DEST_BROWSE,
     .style = UI_BUTTON_ICON,
     .icon = IW3_ICON_FOLDER_OPEN,
     .text = DD_STR("Choose folder"),
     .flags = UI_TOOLTIP,
     .state = offsetof(iw3_view_batch_state, dest_browse)},
	/* Output formats (5) */
	{.kind = UI_RADIO,
     .id = BATCH_ID_FORMAT_RADIO,
     .style = UI_RADIO_COLUMN,
     .children = 5,
     .state = offsetof(iw3_view_batch_state, format_radio)},
	{.kind = UI_LABEL, .id = BATCH_ID_FORMAT_JPEG, .text = DD_STR("JPEG - Best compression for photos")},
	{.kind = UI_LABEL, .id = BATCH_ID_FORMAT_PNG, .text = DD_STR("PNG - Best for non photos")},
	{.kind = UI_LABEL, .id = BATCH_ID_FORMAT_WEBP, .text = DD_STR("WEBP - Best for the web")},
	{.kind = UI_LABEL, .id = BATCH_ID_FORMAT_JXL, .text = DD_STR("JPEG XL - Smallest files for photos")},
	{.kind = UI_LABEL, .id = BATCH_ID_FORMAT_AVIF, .text = DD_STR("AVIF - Small files, widely supported")},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_view_batch_state, sep_format)},
	/* Maximum dimension */
	{.kind = UI_CHECK,
     .id = BATCH_ID_LIMIT_CHECK,
     .text = DD_STR("Limit output to a maximum dimension (in pixels)."),
     .state = offsetof(iw3_view_batch_state, limit_check)},
	{.kind = UI_ROW, .pad_x = 16, .children = 3, .gap = 6, .align = UI_ALIGN_CENTRE},
	{.kind = UI_LABEL,
     .id = BATCH_ID_LIMIT_LABEL,
     .text = DD_STR("Longest side:"),
     .state = offsetof(iw3_view_batch_state, limit_label)},
	{.kind = UI_EDIT,
     .id = BATCH_ID_LIMIT_EDIT,
     .text = DD_STR("Longest side"),
     .width = 88,
     .state = offsetof(iw3_view_batch_state, limit_edit),
     .buffer = offsetof(iw3_view_batch_state, limit_buf),
     .capacity = sizeof(((iw3_view_batch_state*)0)->limit_buf),
     .extra = offsetof(iw3_view_batch_state, limit_undo),
     .extra_capacity = sizeof(((iw3_view_batch_state*)0)->limit_undo)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_LIMIT_SUFFIX,
     .text = DD_STR("px"),
     .state = offsetof(iw3_view_batch_state, limit_suffix)},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_view_batch_state, sep_limit)},
	/* Collision policy */
	{.kind = UI_LABEL,
     .id = BATCH_ID_COLLISION_LABEL,
     .text = DD_STR("If the destination already exists:"),
     .state = offsetof(iw3_view_batch_state, collision_label)},
	{.kind = UI_RADIO,
     .id = BATCH_ID_COLLISION_RADIO,
     .style = UI_RADIO_COLUMN,
     .pad_x = 16,
     .children = 3,
     .state = offsetof(iw3_view_batch_state, collision_radio)},
	{.kind = UI_LABEL, .id = IW3_COLLISION_RADIO_BLOCK, .text = DD_STR("Block run")},
	{.kind = UI_LABEL, .id = IW3_COLLISION_RADIO_SKIP, .text = DD_STR("Skip")},
	{.kind = UI_LABEL, .id = IW3_COLLISION_RADIO_AUTO_RENAME, .text = DD_STR("Auto-rename")},
	{.kind = UI_SEPARATOR, .id = BATCH_ID_OPTIONS_DIVIDER, .state = offsetof(iw3_view_batch_state, options_divider)},
	/* Per-format options */
	{.kind = UI_ROW,
     .id = BATCH_ID_JPEG_QUALITY_ROW,
     .children = 2,
     .gap = 6,
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, jpeg_quality_row)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_JPEG_QUALITY_LABEL,
     .flags = UI_WRAP,
     .width = 128,
     .text = DD_STR("Quality"),
     .state = offsetof(iw3_view_batch_state, jpeg_quality_label)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = BATCH_ID_JPEG_QUALITY_SLIDER,
     .text = DD_STR("Quality"),
     .width = 48,
     .grow = 1,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, jpeg_quality_slider)},
	{.kind = UI_NUMBER,
     .id = BATCH_ID_JPEG_QUALITY_NUMBER,
     .text = DD_STR("Quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, jpeg_quality_number)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_JPEG_NOTE,
     .text = DD_STR("HDR photos are written in standard range; gain maps are not copied."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, jpeg_note)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_PNG_NOTE,
     .text = DD_STR("HDR photos are written in standard range; gain maps are left out."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, png_note)},
	{.kind = UI_ROW,
     .id = BATCH_ID_WEBP_QUALITY_ROW,
     .children = 2,
     .gap = 6,
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, webp_quality_row)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_WEBP_QUALITY_LABEL,
     .flags = UI_WRAP,
     .width = 128,
     .text = DD_STR("WebP quality"),
     .state = offsetof(iw3_view_batch_state, webp_quality_label)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = BATCH_ID_WEBP_QUALITY_SLIDER,
     .text = DD_STR("WebP quality"),
     .width = 48,
     .grow = 1,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, webp_quality_slider)},
	{.kind = UI_NUMBER,
     .id = BATCH_ID_WEBP_QUALITY_NUMBER,
     .text = DD_STR("WebP quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, webp_quality_number)},
	{.kind = UI_CHECK,
     .id = BATCH_ID_WEBP_LOSSLESS,
     .text = DD_STR("Lossless compression"),
     .state = offsetof(iw3_view_batch_state, webp_lossless)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_WEBP_NOTE,
     .text = DD_STR("HDR photos, and those with a gain map, are written in standard range."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, webp_note)},
	{.kind = UI_ROW,
     .id = BATCH_ID_JXL_QUALITY_ROW,
     .children = 2,
     .gap = 6,
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, jxl_quality_row)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_JXL_QUALITY_LABEL,
     .flags = UI_WRAP,
     .width = 128,
     .text = DD_STR("JPEG XL quality"),
     .state = offsetof(iw3_view_batch_state, jxl_quality_label)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = BATCH_ID_JXL_QUALITY_SLIDER,
     .text = DD_STR("JPEG XL quality"),
     .width = 48,
     .grow = 1,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, jxl_quality_slider)},
	{.kind = UI_NUMBER,
     .id = BATCH_ID_JXL_QUALITY_NUMBER,
     .text = DD_STR("JPEG XL quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, jxl_quality_number)},
	{.kind = UI_CHECK,
     .id = BATCH_ID_JXL_LOSSLESS,
     .text = DD_STR("Lossless compression"),
     .state = offsetof(iw3_view_batch_state, jxl_lossless)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_JXL_NOTE,
     .text = DD_STR("HDR photos are written in standard range; gain maps are left out."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, jxl_note)},
	{.kind = UI_ROW,
     .id = BATCH_ID_AVIF_QUALITY_ROW,
     .children = 2,
     .gap = 6,
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, avif_quality_row)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_AVIF_QUALITY_LABEL,
     .flags = UI_WRAP,
     .width = 128,
     .text = DD_STR("AVIF quality"),
     .state = offsetof(iw3_view_batch_state, avif_quality_label)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = BATCH_ID_AVIF_QUALITY_SLIDER,
     .text = DD_STR("AVIF quality"),
     .width = 48,
     .grow = 1,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, avif_quality_slider)},
	{.kind = UI_NUMBER,
     .id = BATCH_ID_AVIF_QUALITY_NUMBER,
     .text = DD_STR("AVIF quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .min = 1.0,
     .max = 100.0,
     .step = 1.0,
     .state = offsetof(iw3_view_batch_state, avif_quality_number)},
	{.kind = UI_CHECK,
     .id = BATCH_ID_AVIF_LOSSLESS,
     .text = DD_STR("Lossless compression"),
     .state = offsetof(iw3_view_batch_state, avif_lossless)},
	{.kind = UI_LABEL,
     .id = BATCH_ID_AVIF_NOTE,
     .text = DD_STR("AVIF outputs are written as standard-range copies, keeping originals intact."),
     .flags = UI_WRAP,
     .state = offsetof(iw3_view_batch_state, avif_note)},
};

static iw3_view_batch_state state = {
	.view = {.def = batch_def,
             .count = (uint32_t)(sizeof batch_def / sizeof batch_def[0]),
             .size = (uint32_t)sizeof(iw3_view_batch_state),
             .name = DD_STR("batch")},
};

static bool state_initialized = false;

static void load_formats(void)
{
	if (state.formats_loaded)
	{
		return;
	}
	state.formats_loaded = true;
	const iw3_image_save_format_view raw = iw3_writable_image_formats();
	state.format_count = 0;
	for (size_t i = 0; i < raw.len && state.format_count < 5; ++i)
	{
		if (raw.p[i] != IW3_SAVE_BMP && raw.p[i] != IW3_SAVE_TIFF)
		{
			state.formats[state.format_count++] = raw.p[i];
		}
	}
}

static bool has_format(iw3_image_save_format fmt)
{
	for (size_t i = 0; i < state.format_count; ++i)
	{
		if (state.formats[i] == fmt)
		{
			return true;
		}
	}
	return false;
}

static uint32_t format_to_radio(iw3_image_save_format fmt)
{
	switch (fmt)
	{
	case IW3_SAVE_JPEG: return BATCH_ID_FORMAT_JPEG;
	case IW3_SAVE_PNG: return BATCH_ID_FORMAT_PNG;
	case IW3_SAVE_WEBP: return BATCH_ID_FORMAT_WEBP;
	case IW3_SAVE_JXL: return BATCH_ID_FORMAT_JXL;
	case IW3_SAVE_AVIF: return BATCH_ID_FORMAT_AVIF;
	case IW3_SAVE_BMP:
	case IW3_SAVE_TIFF:
	default: return BATCH_ID_FORMAT_JPEG;
	}
}

static iw3_image_save_format radio_to_format(uint32_t id)
{
	switch (id)
	{
	case BATCH_ID_FORMAT_PNG: return IW3_SAVE_PNG;
	case BATCH_ID_FORMAT_WEBP: return IW3_SAVE_WEBP;
	case BATCH_ID_FORMAT_JXL: return IW3_SAVE_JXL;
	case BATCH_ID_FORMAT_AVIF: return IW3_SAVE_AVIF;
	case BATCH_ID_FORMAT_JPEG:
	default: return state.format_count > 0 ? state.formats[0] : IW3_SAVE_JPEG;
	}
}

static double codec_quality(const sys_settings* store, dd_string key, int64_t quality)
{
	if (store != NULL)
	{
		(void)sys_settings_get_i64(store, iw3_cs("Convert"), key, &quality);
	}
	return (double)iw3_clamp_i32((int32_t)quality, 1, 100);
}

static uint8_t codec_lossless(const sys_settings* store, dd_string key)
{
	bool lossless = false;
	return store != NULL && sys_settings_get_bool(store, iw3_cs("Convert"), key, &lossless) && lossless ? UI_CHECK_ON
	                                                                                                    : UI_CHECK_OFF;
}

static void ensure_init(void)
{
	if (state_initialized)
	{
		return;
	}
	state_initialized = true;
	load_formats();

	iw3_view_list_init(&state.list, &state.view, BATCH_ID_TABLE, 3);
	const dd_string titles[IW3_LIST_MAX_COLS] = {iw3_cs("Source"), iw3_cs("Destination"), iw3_cs("Changes"),
	                                             iw3_string_empty(), iw3_string_empty()};
	iw3_view_list_set_columns(&state.list, titles, NULL, iw3_cs("Nothing to review yet."));

	iw3_array_init(&state.rows, sizeof(iw3_convert_row));
	iw3_array_init(&state.thumb_paths, sizeof(dd_string));

	iw3_text_copy(dd_slice_of(state.limit_buf, sizeof state.limit_buf), iw3_cs("1920"));
	state.collision_radio.value = IW3_COLLISION_RADIO_AUTO_RENAME;
	state.format_radio.value = state.format_count > 0 ? format_to_radio(state.formats[0]) : BATCH_ID_FORMAT_JPEG;

	const sys_settings* store = iw3_settings_store();
	state.jpeg_quality_slider.value = codec_quality(store, iw3_cs("JpegQuality"), 85);
	state.jpeg_quality_number.value = state.jpeg_quality_slider.value;
	state.webp_quality_slider.value = codec_quality(store, iw3_cs("WebpQuality"), 85);
	state.webp_quality_number.value = state.webp_quality_slider.value;
	state.webp_lossless.value = codec_lossless(store, iw3_cs("WebpLossless"));
	state.jxl_quality_slider.value = codec_quality(store, iw3_cs("JxlQuality"), 85);
	state.jxl_quality_number.value = state.jxl_quality_slider.value;
	state.jxl_lossless.value = codec_lossless(store, iw3_cs("JxlLossless"));
	state.avif_quality_slider.value = codec_quality(store, iw3_cs("AvifQuality"), 80);
	state.avif_quality_number.value = state.avif_quality_slider.value;
	state.avif_lossless.value = codec_lossless(store, iw3_cs("AvifLossless"));
}

/* ---- Pure helpers -------------------------------------------------------------------------------------------- */

ld_size iw3_limited_output_size(int32_t width, int32_t height, int32_t limit)
{
	if (limit <= 0 || width <= 0 || height <= 0)
	{
		return (ld_size){width, height};
	}
	const int32_t longest = iw3_max_i32(width, height);
	if (longest <= limit)
	{
		return (ld_size){width, height};
	}
	const double scale = (double)limit / (double)longest;
	return (ld_size){iw3_max_i32(1, (int32_t)((double)width * scale + 0.5)),
	                 iw3_max_i32(1, (int32_t)((double)height * scale + 0.5))};
}

static bool is_lossy_lossless_format(iw3_image_save_format fmt)
{
	return fmt == IW3_SAVE_WEBP || fmt == IW3_SAVE_JXL || fmt == IW3_SAVE_AVIF;
}

dd_string iw3_convert_settings_problem(const iw3_convert_settings* settings, dd_slice_u8 out)
{
	if (settings == NULL || settings->destination[0] == '\0')
	{
		return iw3_text_copy(out, iw3_cs("Choose a destination folder."));
	}
	if (settings->limit_enabled && settings->maximum_dimension < 1)
	{
		return iw3_text_copy(out, iw3_cs("The maximum dimension must be at least one pixel."));
	}
	if (out.len > 0)
	{
		out.p[0] = '\0';
	}
	return iw3_string_empty();
}

dd_string iw3_convert_describe_changes(const iw3_convert_row* row, const iw3_convert_settings* settings,
                                       dd_slice_u8 out)
{
	if (row == NULL || settings == NULL)
	{
		return iw3_string_empty();
	}
	if (row->state == IW3_CONVERT_ROW_BLOCKED || row->state == IW3_CONVERT_ROW_SKIPPED)
	{
		return iw3_text_copy(out, dd_string_cstr(row->change));
	}

	const dd_string ext = iw3_image_save_extension(settings->format);
	char buf[IW3_LINE_CAP];
	if (row->width > 0 && row->height > 0)
	{
		const ld_size sz = iw3_limited_output_size(row->width, row->height,
		                                           settings->limit_enabled ? settings->maximum_dimension : 0);
		(void)snprintf(buf, sizeof buf, "%d x %d %.*s", sz.width, sz.height, (int)ext.len, (const char*)ext.p);
	}
	else
	{
		(void)snprintf(buf, sizeof buf, "Converted to %.*s", (int)ext.len, (const char*)ext.p);
	}

	iw3_text_copy(out, dd_string_cstr(buf));

	if (settings->format == IW3_SAVE_JPEG)
	{
		char qbuf[64];
		(void)snprintf(qbuf, sizeof qbuf, ", quality %d%%", settings->quality);
		iw3_text_append(out, dd_string_cstr(qbuf));
	}
	else if (is_lossy_lossless_format(settings->format))
	{
		if (settings->lossless)
		{
			iw3_text_append(out, iw3_cs(", lossless"));
		}
		else
		{
			char qbuf[64];
			(void)snprintf(qbuf, sizeof qbuf, ", quality %d%%", settings->quality);
			iw3_text_append(out, dd_string_cstr(qbuf));
		}
	}

	const dd_string row_change = dd_string_cstr(row->change);
	if (row->replace)
	{
		iw3_text_append(out, iw3_cs(" - Replace"));
	}
	else if (row_change.len >= 7 && memcmp(row_change.p, "Renamed", 7) == 0)
	{
		iw3_text_append(out, iw3_cs(" - "));
		iw3_text_append(out, row_change);
	}

	return iw3_text_of(dd_view_of(out.p, out.len));
}

static bool parse_i64(dd_string text, int64_t* out)
{
	if (text.len == 0 || text.p == NULL)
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

static iw3_convert_settings read_settings(void)
{
	iw3_convert_settings s;
	memset(&s, 0, sizeof s);
	iw3_text_copy(dd_slice_of(s.destination, sizeof s.destination), dd_string_cstr(state.dest_buf));
	s.format = radio_to_format(state.format_radio.value);
	s.quality = (int32_t)state.jpeg_quality_slider.value;

	if (s.format == IW3_SAVE_WEBP)
	{
		s.quality = (int32_t)state.webp_quality_slider.value;
		s.lossless = state.webp_lossless.value == UI_CHECK_ON;
	}
	else if (s.format == IW3_SAVE_JXL)
	{
		s.quality = (int32_t)state.jxl_quality_slider.value;
		s.lossless = state.jxl_lossless.value == UI_CHECK_ON;
	}
	else if (s.format == IW3_SAVE_AVIF)
	{
		s.quality = (int32_t)state.avif_quality_slider.value;
		s.lossless = state.avif_lossless.value == UI_CHECK_ON;
	}

	if (state.limit_check.value == UI_CHECK_ON)
	{
		s.limit_enabled = true;
		const dd_string lim = dd_string_cstr(state.limit_buf);
		int64_t parsed = 0;
		if (lim.len == 0 || !parse_i64(lim, &parsed) || parsed < 0 || parsed > INT32_MAX)
		{
			s.maximum_dimension = -1;
		}
		else
		{
			s.maximum_dimension = (int32_t)parsed;
		}
	}

	s.policy = iw3_collision_policy_from_radio(state.collision_radio.value, true);
	return s;
}

static void sync_panel_visibility(const iw3_convert_settings* s)
{
	if (!ui_view_shown(&state.view))
	{
		return;
	}

	const bool jpeg = s->format == IW3_SAVE_JPEG;
	const bool png = s->format == IW3_SAVE_PNG;
	const bool webp = s->format == IW3_SAVE_WEBP;
	const bool jxl = s->format == IW3_SAVE_JXL;
	const bool avif = s->format == IW3_SAVE_AVIF;

	ui_show(&state.view, BATCH_ID_JPEG_QUALITY_LABEL, jpeg);
	ui_show(&state.view, BATCH_ID_JPEG_QUALITY_ROW, jpeg);
	ui_show(&state.view, BATCH_ID_JPEG_NOTE, jpeg);
	ui_show(&state.view, BATCH_ID_PNG_NOTE, png);

	ui_show(&state.view, BATCH_ID_WEBP_QUALITY_LABEL, webp);
	ui_show(&state.view, BATCH_ID_WEBP_QUALITY_ROW, webp);
	ui_show(&state.view, BATCH_ID_WEBP_LOSSLESS, webp);
	ui_show(&state.view, BATCH_ID_WEBP_NOTE, webp);
	ui_enable(&state.view, BATCH_ID_WEBP_QUALITY_SLIDER, webp && !s->lossless);
	ui_enable(&state.view, BATCH_ID_WEBP_QUALITY_NUMBER, webp && !s->lossless);

	ui_show(&state.view, BATCH_ID_JXL_QUALITY_LABEL, jxl);
	ui_show(&state.view, BATCH_ID_JXL_QUALITY_ROW, jxl);
	ui_show(&state.view, BATCH_ID_JXL_LOSSLESS, jxl);
	ui_show(&state.view, BATCH_ID_JXL_NOTE, jxl);
	ui_enable(&state.view, BATCH_ID_JXL_QUALITY_SLIDER, jxl && !s->lossless);
	ui_enable(&state.view, BATCH_ID_JXL_QUALITY_NUMBER, jxl && !s->lossless);

	ui_show(&state.view, BATCH_ID_AVIF_QUALITY_LABEL, avif);
	ui_show(&state.view, BATCH_ID_AVIF_QUALITY_ROW, avif);
	ui_show(&state.view, BATCH_ID_AVIF_LOSSLESS, avif);
	ui_show(&state.view, BATCH_ID_AVIF_NOTE, avif);
	ui_enable(&state.view, BATCH_ID_AVIF_QUALITY_SLIDER, avif && !s->lossless);
	ui_enable(&state.view, BATCH_ID_AVIF_QUALITY_NUMBER, avif && !s->lossless);

	ui_show(&state.view, BATCH_ID_OPTIONS_DIVIDER, jpeg || png || webp || jxl || avif);
	ui_enable(&state.view, BATCH_ID_LIMIT_EDIT, s->limit_enabled);
}

static void sync_quality_pair(uint32_t slider_id, uint32_t number_id, ui_slider_state* slider, ui_number_state* number,
                              double value)
{
	slider->value = value;
	number->value = value;
	if (ui_view_shown(&state.view))
	{
		ui_update(&state.view, slider_id);
		ui_update(&state.view, number_id);
	}
}

static void save_format_settings(void)
{
	sys_settings* store = iw3_settings_store();
	sys_settings_set_i64(store, iw3_cs("Convert"), iw3_cs("JpegQuality"), (int64_t)state.jpeg_quality_slider.value);
	sys_settings_set_i64(store, iw3_cs("Convert"), iw3_cs("WebpQuality"), (int64_t)state.webp_quality_slider.value);
	sys_settings_set_bool(store, iw3_cs("Convert"), iw3_cs("WebpLossless"), state.webp_lossless.value == UI_CHECK_ON);
	sys_settings_set_i64(store, iw3_cs("Convert"), iw3_cs("JxlQuality"), (int64_t)state.jxl_quality_slider.value);
	sys_settings_set_bool(store, iw3_cs("Convert"), iw3_cs("JxlLossless"), state.jxl_lossless.value == UI_CHECK_ON);
	sys_settings_set_i64(store, iw3_cs("Convert"), iw3_cs("AvifQuality"), (int64_t)state.avif_quality_slider.value);
	sys_settings_set_bool(store, iw3_cs("Convert"), iw3_cs("AvifLossless"), state.avif_lossless.value == UI_CHECK_ON);
}

static void refresh_changes_in_place(void)
{
	const iw3_convert_settings s = read_settings();
	sync_panel_visibility(&s);
	save_format_settings();

	if (!state.finished && state.rows.count > 0)
	{
		const iw3_convert_row* crows = (const iw3_convert_row*)state.rows.p;
		iw3_list_row* lrows = (iw3_list_row*)state.list.rows.p;
		for (size_t i = 0; i < state.list.rows.count; ++i)
		{
			const int32_t wi = lrows[i].work_index;
			if (wi >= 0 && (size_t)wi < state.rows.count)
			{
				(void)iw3_convert_describe_changes(&crows[wi], &s, dd_slice_of(lrows[i].col[2], IW3_LINE_CAP));
			}
		}
		iw3_view_list_bind(&state.list);
	}

	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE | IW3_VIEW_INVALID_VIEW_REDRAW);
}

/* ---- Analysis worker ----------------------------------------------------------------------------------------- */

typedef struct batch_analyze_work
{
	iw3_array sources; /* dd_string (interned) */
	iw3_convert_settings settings;
	uint64_t generation;
} batch_analyze_work;

typedef struct batch_analyze_done
{
	iw3_array* rows; /* iw3_convert_row */
	char block_reason[IW3_LINE_CAP];
} batch_analyze_done;

/* The worker's answer, by value: an analysis that ran out of memory still ends, done null. */
typedef struct batch_analyze_msg
{
	batch_analyze_done* done;
	uint64_t generation;
} batch_analyze_msg;

static void batch_analyze_done_free(batch_analyze_done* done)
{
	if (done == NULL)
	{
		return;
	}
	if (done->rows != NULL)
	{
		iw3_array_free(done->rows);
		dd_free(iw3_alloc(), done->rows, sizeof(iw3_array));
	}
	dd_free(iw3_alloc(), done, sizeof(batch_analyze_done));
}

/* Ends an analysis that could not be made or shown. Run stays off until the user analyzes again. */
static void batch_analysis_failed(void)
{
	state.analyzing = false;
	state.reviewing = false;
	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status),
	              iw3_cs("Not enough memory to analyze. Analyze again before running."));
	iw3_frame_work_finished(&state);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);
}

static bool file_information(dd_string path, iw3_file_snapshot* out)
{
	iw3_file_snapshot snap;
	if (!iw3_snapshot_file(path, &snap))
	{
		return false;
	}
	if (!snap.exists || snap.directory || snap.reparse)
	{
		return false;
	}
	*out = snap;
	return true;
}

static bool unchanged_source(dd_string path, const iw3_convert_row* row)
{
	if (!row->source_known)
	{
		return false;
	}
	iw3_file_snapshot cur;
	if (!file_information(path, &cur))
	{
		return false;
	}
	return iw3_file_snapshot_eq(&cur, &row->source_snapshot);
}

static bool is_original_path(dd_string destination, dd_view_string originals)
{
	uint8_t arena_buf[2048];
	dd_arena scratch;
	dd_arena_init(&scratch, dd_slice_of(arena_buf, sizeof arena_buf));
	dd_string dst_key = iw3_string_empty();
	const bool have_dst_key = sys_path_key(destination, &scratch, &dst_key) == DD_OK;

	for (size_t i = 0; i < originals.len; ++i)
	{
		if (iw3_path_equal(originals.p[i], destination))
		{
			return true;
		}
		if (have_dst_key)
		{
			dd_string src_key = iw3_string_empty();
			if (sys_path_key(originals.p[i], &scratch, &src_key) == DD_OK && dd_string_eq(dst_key, src_key))
			{
				return true;
			}
		}
	}
	return false;
}

static bool claimed_taken(void* ctx, dd_string candidate)
{
	const iw3_hash* claimed = (const iw3_hash*)ctx;
	return iw3_hash_get(claimed, iw3_hash_string_nocase(candidate), NULL);
}

static bool path_exists_any(dd_string path)
{
	sys_file_info info;
	const dd_status st = sys_path_info(path, &info, NULL);
	return st == DD_OK;
}

static void discard_batch_analyze(dd_view_u8 payload)
{
	if (payload.len != sizeof(batch_analyze_msg))
	{
		return;
	}
	batch_analyze_msg msg;
	memcpy(&msg, payload.p, sizeof msg);
	batch_analyze_done_free(msg.done);
}

static void on_batch_analyze_ui(dd_view_u8 payload);
static const iw3_disposable_task batch_analyze_ui_task = {on_batch_analyze_ui, discard_batch_analyze};

static void on_batch_analyze_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(batch_analyze_msg))
	{
		return;
	}
	batch_analyze_msg msg;
	memcpy(&msg, payload.p, sizeof msg);
	batch_analyze_done* done = msg.done;

	if (msg.generation != state.analysis_generation)
	{
		batch_analyze_done_free(done);
		return;
	}
	if (done == NULL)
	{
		batch_analysis_failed();
		return;
	}

	static const uint32_t error_text_color = UINT32_C(0xFF2B1CE0);
	static const uint32_t muted_text_color = UINT32_C(0xFF888888);

	/* The review shows every row Run would act on, or none: a plan shown in part is not offered. */
	const iw3_convert_settings s = read_settings();
	const iw3_convert_row* crows = (const iw3_convert_row*)done->rows->p;
	const size_t row_count = done->rows->count;
	iw3_array lrows;
	iw3_array_init(&lrows, sizeof(iw3_list_row));
	dd_status status = iw3_array_reserve(&lrows, row_count);

	size_t ready_count = 0;
	size_t collision_count = 0;
	size_t rename_count = 0;
	size_t skip_count = 0;

	for (size_t i = 0; i < row_count && status == DD_OK; ++i)
	{
		iw3_list_row* lr = (iw3_list_row*)iw3_array_push(&lrows);
		if (lr == NULL)
		{
			status = DD_NO_MEMORY;
			break;
		}
		iw3_text_copy(dd_slice_of(lr->col[0], IW3_LINE_CAP), crows[i].source);
		iw3_text_copy(dd_slice_of(lr->col[1], IW3_LINE_CAP), crows[i].destination);
		(void)iw3_convert_describe_changes(&crows[i], &s, dd_slice_of(lr->col[2], IW3_LINE_CAP));
		lr->work_index = (int32_t)i;
		if (crows[i].state == IW3_CONVERT_ROW_BLOCKED)
		{
			lr->text_color[2] = error_text_color;
		}
		else if (crows[i].state == IW3_CONVERT_ROW_SKIPPED)
		{
			lr->text_color[2] = muted_text_color;
		}

		if (crows[i].state == IW3_CONVERT_ROW_READY)
		{
			++ready_count;
		}
		else if (crows[i].state == IW3_CONVERT_ROW_SKIPPED)
		{
			++skip_count;
		}
		const dd_string ch = dd_string_cstr(crows[i].change);
		if (ch.len >= 7 && memcmp(ch.p, "Renamed", 7) == 0)
		{
			++rename_count;
			++collision_count;
		}
	}
	if (status != DD_OK)
	{
		lrows.count = 0;
	}

	const dd_status reviewed = iw3_view_list_review_rows(&state.list, (iw3_list_row_view){(const iw3_list_row*)lrows.p,
	                                                                                      lrows.count});
	iw3_array_free(&lrows);
	if (status != DD_OK || reviewed != DD_OK)
	{
		batch_analyze_done_free(done);
		batch_analysis_failed();
		return;
	}

	state.analyzing = false;
	state.reviewing = false;
	state.finished = false;

	iw3_array_free(&state.rows);
	state.rows = *done->rows;
	dd_free(iw3_alloc(), done->rows, sizeof(iw3_array));
	done->rows = NULL;

	iw3_text_copy(dd_slice_of(state.plan_block_reason, sizeof state.plan_block_reason),
	              dd_string_cstr(done->block_reason));
	if (state.plan_block_reason[0] == '\0' && ready_count == 0)
	{
		iw3_text_copy(dd_slice_of(state.plan_block_reason, sizeof state.plan_block_reason),
		              state.rows.count == 0 ? iw3_cs("Nothing to convert.")
		                                    : iw3_cs("Every item is blocked or skipped."));
	}

	state.analysis_valid = true;

	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status), dd_string_cstr(state.summary_buf));
	if (state.plan_block_reason[0] != '\0')
	{
		iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("   "));
		iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status),
		                dd_string_cstr(state.plan_block_reason));
	}
	else if (collision_count > 0 || skip_count > 0)
	{
		char cbuf[IW3_LINE_CAP];
		if (rename_count > 0)
		{
			(void)snprintf(cbuf, sizeof cbuf, "   %zu item(s) will be given a new name to avoid a collision.",
			               rename_count);
			iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), dd_string_cstr(cbuf));
		}
		if (skip_count > 0)
		{
			(void)snprintf(cbuf, sizeof cbuf, "   %zu item(s) will be skipped because the destination exists.",
			               skip_count);
			iw3_text_append(dd_slice_of(state.list.status, sizeof state.list.status), dd_string_cstr(cbuf));
		}
	}
	iw3_text_copy(dd_slice_of(state.list.review_status, sizeof state.list.review_status),
	              dd_string_cstr(state.list.status));

	iw3_frame_work_finished(&state);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);
	batch_analyze_done_free(done);
}

static dd_string convert_destination(dd_string folder, dd_string source, dd_string ext, dd_slice_u8 out)
{
	const dd_string stem = iw3_path_stem(source);
	char name[IW3_NAME_CAP];
	const int n = snprintf(name, sizeof name, "%.*s%.*s", (int)stem.len, (const char*)stem.p, (int)ext.len,
	                       (const char*)ext.p);
	if (n <= 0 || (size_t)n >= sizeof name)
	{
		return iw3_string_empty();
	}
	return iw3_path_combine(folder, dd_string_cstr(name), out);
}

/* Plans a conversion for each source into done->rows. A plan the user must change is still a plan, its rows saying
   why, and DD_OK; any other status leaves no plan: DD_NO_MEMORY, or DD_CANCELLED when the app is closing. */
static dd_status plan_conversions(const batch_analyze_work* work, batch_analyze_done* done)
{
	const dd_slice_u8 reason = dd_slice_of(done->block_reason, sizeof done->block_reason);
	const dd_string dst_folder = dd_string_cstr(work->settings.destination);
	if (dst_folder.len == 0)
	{
		iw3_text_copy(reason, iw3_cs("Choose a destination folder."));
		return DD_OK;
	}
	sys_file_info pinfo;
	const dd_status folder_status = sys_path_info(dst_folder, &pinfo, NULL);
	if (folder_status != DD_OK && folder_status != DD_NOT_FOUND)
	{
		iw3_text_copy(reason, iw3_cs("The destination folder cannot be accessed."));
		return DD_OK;
	}
	if (folder_status == DD_OK && pinfo.kind != SYS_KIND_DIRECTORY)
	{
		iw3_text_copy(reason, iw3_cs("The destination must be a folder."));
		return DD_OK;
	}

	uint8_t pbuf[1024];
	dd_arena parena;
	dd_arena_init(&parena, dd_slice_of(pbuf, sizeof pbuf));
	dd_string parent_key = iw3_string_empty();
	if (sys_path_key(dst_folder, &parena, &parent_key) != DD_OK || parent_key.len == 0)
	{
		parent_key = dst_folder;
	}
	const dd_string parent = iw3_intern(parent_key);
	if (parent.len == 0)
	{
		return DD_NO_MEMORY;
	}

	const dd_string ext = iw3_image_save_extension(work->settings.format);
	const dd_string* srcs = (const dd_string*)work->sources.p;
	const size_t count = work->sources.count;
	const dd_view_string src_view = {srcs, count};

	iw3_hash claimed;
	iw3_hash_init(&claimed);
	dd_status status = iw3_array_reserve(done->rows, count);
	for (size_t i = 0; status == DD_OK && i < count; ++i)
	{
		if (iw3_async_exiting())
		{
			status = DD_CANCELLED;
			break;
		}
		iw3_convert_row* row = (iw3_convert_row*)iw3_array_push(done->rows);
		if (row == NULL)
		{
			status = DD_NO_MEMORY;
			break;
		}
		row->source = srcs[i];
		row->parent = parent;
		row->state = IW3_CONVERT_ROW_READY;

		char dpath[IW3_PATH_CAP];
		const dd_string dstr = convert_destination(dst_folder, srcs[i], ext, dd_slice_of(dpath, sizeof dpath));
		if (dstr.len == 0)
		{
			row->state = IW3_CONVERT_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("The destination path is too long."));
		}
		else
		{
			row->destination = iw3_intern(dstr);
			if (row->destination.len == 0)
			{
				status = DD_NO_MEMORY;
				break;
			}
		}

		sys_file_info sinfo;
		if (!iw3_is_supported_image(srcs[i]) || sys_path_info(srcs[i], &sinfo, NULL) != DD_OK ||
		    sinfo.kind == SYS_KIND_DIRECTORY)
		{
			row->state = IW3_CONVERT_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("Select only local photo files that can be read."));
		}
		row->source_known = file_information(srcs[i], &row->source_snapshot);
		if (!row->source_known)
		{
			row->state = IW3_CONVERT_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("The source photo cannot be read as a local regular file."));
		}
		(void)iw3_read_dimensions(srcs[i], &row->width, &row->height);
		if (row->source_known && !unchanged_source(srcs[i], row))
		{
			row->state = IW3_CONVERT_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("The source changed during analysis. Refresh to review it again."));
		}

		if (row->state == IW3_CONVERT_ROW_READY)
		{
			const uint64_t dkey = iw3_hash_string_nocase(row->destination);
			const bool exists_disk = path_exists_any(row->destination);
			const bool exists_plan = iw3_hash_get(&claimed, dkey, NULL);
			if (exists_disk || exists_plan)
			{
				if (work->settings.policy == IW3_COLLISION_AUTO_RENAME)
				{
					char ubuf[IW3_PATH_CAP];
					const dd_string uniq = iw3_unique_destination(row->destination, claimed_taken, &claimed,
					                                              dd_slice_of(ubuf, sizeof ubuf));
					if (uniq.len > 0)
					{
						row->destination = iw3_intern(uniq);
						if (row->destination.len == 0)
						{
							status = DD_NO_MEMORY;
							break;
						}
						iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
						              iw3_cs("Renamed to avoid a collision"));
					}
					else
					{
						row->state = IW3_CONVERT_ROW_BLOCKED;
						iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
						              iw3_cs("No free destination name was found."));
					}
				}
				else if (work->settings.policy == IW3_COLLISION_SKIP)
				{
					row->state = IW3_CONVERT_ROW_SKIPPED;
					iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("Skipped - destination exists"));
				}
				else
				{
					row->state = IW3_CONVERT_ROW_BLOCKED;
					iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
					              exists_plan ? iw3_cs("Two items claim this destination.")
					                          : iw3_cs("Destination already exists."));
				}
			}
		}

		if (row->state == IW3_CONVERT_ROW_READY)
		{
			/* An unrecorded claim would let a later row plan the same destination. */
			if (iw3_hash_put(&claimed, iw3_hash_string_nocase(row->destination), 1u) != DD_OK)
			{
				status = DD_NO_MEMORY;
				break;
			}
			row->destination_known = iw3_snapshot_file(row->destination, &row->destination_snapshot);
			if (!row->destination_known || row->destination_snapshot.exists)
			{
				row->state = IW3_CONVERT_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
				              iw3_cs("The destination changed during analysis or cannot be accessed. Refresh to "
				                     "review it again."));
				iw3_text_copy(reason, dd_string_cstr(row->change));
			}
			else if (is_original_path(row->destination, src_view))
			{
				row->state = IW3_CONVERT_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
				              iw3_cs("An original photo cannot be replaced. Choose another folder or Auto-rename."));
				iw3_text_copy(reason, dd_string_cstr(row->change));
			}
		}

		if (row->state == IW3_CONVERT_ROW_BLOCKED && done->block_reason[0] == '\0')
		{
			iw3_text_copy(reason, dd_string_cstr(row->change));
		}
	}
	iw3_hash_free(&claimed);
	return status;
}

static void free_batch_analysis(void* block)
{
	batch_analyze_work* work = block;
	iw3_array_free(&work->sources);
	dd_free(iw3_alloc(), work, sizeof *work);
}

static void on_batch_analyze_worker(void* block)
{
	batch_analyze_work* work = block;
	batch_analyze_msg msg = {NULL, work->generation};
	dd_status status = DD_NO_MEMORY;
	batch_analyze_done* done = (batch_analyze_done*)dd_alloc(iw3_alloc(), sizeof(batch_analyze_done));
	if (done != NULL)
	{
		memset(done, 0, sizeof *done);
		done->rows = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
		if (done->rows != NULL)
		{
			iw3_array_init(done->rows, sizeof(iw3_convert_row));
			status = plan_conversions(work, done);
		}
	}
	/* A partial plan is never offered: the view reports the analysis failed instead. */
	if (status == DD_OK)
	{
		msg.done = done;
		done = NULL;
	}
	batch_analyze_done_free(done);

	/* A closing app has no view left to answer. */
	if (status != DD_CANCELLED && iw3_ui_post_disposable(&batch_analyze_ui_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		/* Refused only when the run has ended or memory is out; the view is then gone or shows the stop. */
		batch_analyze_done_free(msg.done);
	}

	free_batch_analysis(work);
}

/* ---- Execution worker ---------------------------------------------------------------------------------------- */

static iw3_image* resize_image_bgra(const iw3_image* image, ld_size sz)
{
	if (image == NULL || (image->pixels.format != DD_PIXEL_BGRA8 && image->pixels.format != DD_PIXEL_BGRX8))
	{
		return NULL;
	}
	const int32_t sw = image->pixels.width;
	const int32_t sh = image->pixels.height;
	const size_t pixel_count = (size_t)sw * (size_t)sh;
	const ptrdiff_t tight_stride = (ptrdiff_t)sw * 4;

	iw3_array tight;
	iw3_array_init(&tight, sizeof(uint32_t));
	const uint32_t* src_ptr = (const uint32_t*)image->pixels.pixels;
	if (image->pixels.stride != tight_stride)
	{
		if (iw3_array_reserve(&tight, pixel_count) != DD_OK)
		{
			return NULL;
		}
		tight.count = pixel_count;
		for (int32_t y = 0; y < sh; ++y)
		{
			memcpy((uint8_t*)tight.p + (size_t)y * (size_t)tight_stride,
			       image->pixels.pixels + (ptrdiff_t)y * image->pixels.stride, (size_t)tight_stride);
		}
		src_ptr = (const uint32_t*)tight.p;
	}

	iw3_resample_workspace ws;
	iw3_resample_workspace_init(&ws);
	const dd_view_u32 resampled = iw3_resample_bgra(dd_view_u32_make(src_ptr, pixel_count), (ld_size){sw, sh},
	                                                (iw3_sample_rect){0.0, 0.0, (double)sw, (double)sh}, sz, &ws);
	iw3_array_free(&tight);

	iw3_image* scaled = NULL;
	if (resampled.len == (size_t)sz.width * (size_t)sz.height)
	{
		scaled = iw3_image_create(image->pixels.format, sz.width, sz.height);
		if (scaled != NULL)
		{
			const size_t dst_row = (size_t)sz.width * 4;
			for (int32_t y = 0; y < sz.height; ++y)
			{
				memcpy(scaled->pixels.pixels + (size_t)y * (size_t)scaled->pixels.stride,
				       (const uint8_t*)resampled.p + (size_t)y * dst_row, dst_row);
			}
			scaled->orientation = image->orientation;
		}
	}
	iw3_resample_workspace_free(&ws);
	return scaled;
}

typedef struct batch_run_work
{
	iw3_array rows;      /* iw3_convert_row */
	iw3_array originals; /* dd_string (interned) */
	iw3_convert_settings settings;
	iw3_view_command_status* status;
} batch_run_work;

static void free_batch_run(void* block)
{
	batch_run_work* work = block;
	iw3_view_command_status_release(work->status);
	iw3_array_free(&work->rows);
	iw3_array_free(&work->originals);
	dd_free(iw3_alloc(), work, sizeof *work);
}

static void on_batch_run_worker(void* block)
{
	batch_run_work* work = block;
	const iw3_status_sink sink = iw3_view_command_status_sink(work->status);
	iw3_convert_row* rows = (iw3_convert_row*)work->rows.p;
	const dd_view_string originals = {(const dd_string*)work->originals.p, work->originals.count};
	char first_error[IW3_LINE_CAP];
	first_error[0] = '\0';

	iw3_undo_history* const hist = iw3_undo_history_instance();
	iw3_undo_batch* const batch = hist != NULL ? iw3_undo_history_begin(hist, iw3_cs("Convert or Resize")) : NULL;
	bool any_created = false;

	for (size_t i = 0; i < work->rows.count; ++i)
	{
		iw3_convert_row* row = &rows[i];
		const dd_string name = sys_path_file_name(row->source);
		sink.start_item(sink.ctx, name);

		if (sink.is_canceled(sink.ctx))
		{
			row->state = IW3_CONVERT_ROW_NOT_RUN;
			sink.end_item(sink.ctx, name, IW3_ITEM_CANCEL);
			continue;
		}

		if (row->state == IW3_CONVERT_ROW_SKIPPED)
		{
			sink.end_item(sink.ctx, name, IW3_ITEM_IGNORE);
			continue;
		}
		if (row->state != IW3_CONVERT_ROW_READY)
		{
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}

		/* Revalidate before writing. */
		char prob_buf[IW3_LINE_CAP];
		const dd_string prob = iw3_convert_settings_problem(&work->settings, dd_slice_of(prob_buf, sizeof prob_buf));
		if (prob.len > 0)
		{
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), prob);
			row->state = IW3_CONVERT_ROW_FAILED;
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error), prob);
			}
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}
		if (is_original_path(row->destination, originals) || !unchanged_source(row->source, row) || row->replace)
		{
			const dd_string msg = iw3_cs("The source or destination changed after Review. Analyze again.");
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
			row->state = IW3_CONVERT_ROW_FAILED;
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
			}
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}

		if (path_exists_any(row->destination))
		{
			row->state = IW3_CONVERT_ROW_SKIPPED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("Skipped - the destination appeared after review"));
			sink.end_item(sink.ctx, name, IW3_ITEM_IGNORE);
			continue;
		}

		const dd_string dst_folder = sys_path_folder(row->destination);
		if (sys_dir_create_chain(dst_folder, NULL) != DD_OK)
		{
			const dd_string msg = iw3_cs("The destination folder could not be created.");
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
			row->state = IW3_CONVERT_ROW_FAILED;
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
			}
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}

		iw3_image* image = iw3_load_image(row->source);
		if (image == NULL || image->pixels.width <= 0 || image->pixels.height <= 0)
		{
			if (image != NULL)
			{
				iw3_image_release(image);
			}
			const dd_string msg = iw3_cs("The photo could not be decoded.");
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
			row->state = IW3_CONVERT_ROW_FAILED;
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
			}
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}

		const ld_size sz = iw3_limited_output_size(image->pixels.width, image->pixels.height,
		                                           work->settings.limit_enabled ? work->settings.maximum_dimension : 0);
		if (sz.width != image->pixels.width || sz.height != image->pixels.height)
		{
			iw3_image* scaled = resize_image_bgra(image, sz);
			iw3_image_release(image);
			image = scaled;
			if (image == NULL)
			{
				const dd_string msg = iw3_cs("The photo could not be resized.");
				iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
				row->state = IW3_CONVERT_ROW_FAILED;
				if (first_error[0] == '\0')
				{
					iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
				}
				sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
				continue;
			}
		}

		if (!unchanged_source(row->source, row))
		{
			iw3_image_release(image);
			const dd_string msg = iw3_cs("The source photo changed while it was being decoded. Analyze again.");
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
			row->state = IW3_CONVERT_ROW_FAILED;
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
			}
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}

		if (batch != NULL)
		{
			char undo_err[IW3_LINE_CAP];
			const dd_view_string dst_view = {&row->destination, 1};
			if (!iw3_undo_batch_protect(batch, dst_view, dd_slice_of(undo_err, sizeof undo_err)))
			{
				iw3_image_release(image);
				const dd_string msg = undo_err[0] != '\0' ? dd_string_cstr(undo_err)
				                                          : iw3_cs("Could not prepare Undo recovery.");
				iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
				row->state = IW3_CONVERT_ROW_FAILED;
				if (first_error[0] == '\0')
				{
					iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
				}
				sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
				continue;
			}
		}

		iw3_file_encode_params save_opts = iw3_file_encode_params_default();
		save_opts.quality = work->settings.quality;
		save_opts.lossless = work->settings.lossless;
		save_opts.metadata_source = row->source;
		save_opts.carry = IW3_CARRY_COLOR_PROFILE_ONLY;

		const bool saved = iw3_save_image(image, row->destination, work->settings.format, &save_opts, false, NULL, NULL,
		                                  NULL, dd_slice_u8_make(NULL, 0));
		iw3_image_release(image);

		if (!saved)
		{
			if (path_exists_any(row->destination))
			{
				row->state = IW3_CONVERT_ROW_SKIPPED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
				              iw3_cs("Skipped - the destination appeared after review"));
				sink.end_item(sink.ctx, name, IW3_ITEM_IGNORE);
				continue;
			}
			const dd_string msg = iw3_cs("The new file could not be written.");
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), msg);
			row->state = IW3_CONVERT_ROW_FAILED;
			if (first_error[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(first_error, sizeof first_error), msg);
			}
			sink.end_item(sink.ctx, name, IW3_ITEM_FAIL);
			continue;
		}

		row->state = IW3_CONVERT_ROW_SUCCESS;
		if (batch != NULL)
		{
			const dd_view_string dst_view = {&row->destination, 1};
			(void)iw3_undo_batch_completed(batch, dst_view, dd_slice_u8_make(NULL, 0));
		}
		any_created = true;
		sink.end_item(sink.ctx, name, IW3_ITEM_SUCCESS);
	}

	if (batch != NULL)
	{
		if (any_created)
		{
			(void)iw3_undo_batch_finish(batch, dd_slice_u8_make(NULL, 0));
		}
		iw3_undo_batch_release(batch);
	}

	sink.complete(sink.ctx, dd_string_cstr(first_error));

	free_batch_run(work);
}

/* ---- Public functions ---------------------------------------------------------------------------------------- */

void iw3_view_batch_set_initial_destination(dd_string folder)
{
	ensure_init();
	iw3_text_copy(dd_slice_of(state.dest_buf, sizeof state.dest_buf), folder);
}

bool iw3_view_batch_can_run(void)
{
	ensure_init();
	if (state.list.processing_active || state.analyzing || state.finished || !state.analysis_valid)
	{
		return false;
	}
	const iw3_convert_settings s = read_settings();
	char prob[IW3_LINE_CAP];
	if (state.format_count == 0 || iw3_convert_settings_problem(&s, dd_slice_of(prob, sizeof prob)).len > 0)
	{
		return false;
	}
	if (state.plan_block_reason[0] != '\0')
	{
		return false;
	}
	const iw3_convert_row* rows = (const iw3_convert_row*)state.rows.p;
	for (size_t i = 0; i < state.rows.count; ++i)
	{
		if (rows[i].state == IW3_CONVERT_ROW_READY)
		{
			return true;
		}
	}
	return false;
}

dd_string iw3_view_batch_run_blocked_reason(dd_slice_u8 out)
{
	ensure_init();
	if (state.format_count == 0)
	{
		return iw3_text_copy(out, iw3_cs("No supported output image encoder is installed."));
	}
	const iw3_convert_settings s = read_settings();
	const dd_string prob = iw3_convert_settings_problem(&s, out);
	if (prob.len > 0)
	{
		return prob;
	}
	if (state.finished)
	{
		return iw3_text_copy(out, iw3_cs("Analyze again before running."));
	}
	if (state.plan_block_reason[0] != '\0')
	{
		return iw3_text_copy(out, dd_string_cstr(state.plan_block_reason));
	}
	return iw3_string_empty();
}

void iw3_view_batch_analyze(void)
{
	ensure_init();
	if (state.list.processing_active || state.close_pending)
	{
		return;
	}

	const iw3_view_state* vs = iw3_view_state_instance();
	const iw3_item_set* items = &vs->selected;
	const size_t count = iw3_item_set_count(items);

	if (count == 1)
	{
		const iw3_item* first_item = iw3_item_set_at(items, 0);
		const dd_string first = first_item != NULL ? first_item->name : iw3_string_empty();
		(void)snprintf(state.summary_buf, sizeof state.summary_buf, "%.*s will be converted and copied to a folder.",
		               (int)first.len, (const char*)first.p);
	}
	else
	{
		(void)snprintf(state.summary_buf, sizeof state.summary_buf,
		               "%zu items will be converted and copied to a folder.", count);
	}

	iw3_array_clear(&state.thumb_paths);
	for (size_t i = 0; i < count && i < BATCH_MAX_THUMBS; ++i)
	{
		const iw3_item* it = iw3_item_set_at(items, i);
		dd_string* p = (dd_string*)iw3_array_push(&state.thumb_paths);
		if (p != NULL && it != NULL)
		{
			*p = it->path;
		}
	}
	state.thumbs_repeat.count = (uint32_t)state.thumb_paths.count;
	if (count > BATCH_MAX_THUMBS)
	{
		(void)snprintf(state.thumbs_overflow_buf, sizeof state.thumbs_overflow_buf, "+%zu", count - BATCH_MAX_THUMBS);
	}
	else
	{
		state.thumbs_overflow_buf[0] = '\0';
	}

	if (ui_view_shown(&state.view))
	{
		ui_update(&state.view, BATCH_ID_SUMMARY);
		ui_update(&state.view, BATCH_ID_DEST_EDIT);
		ui_update(&state.view, BATCH_ID_THUMBS_REPEAT);
		ui_update(&state.view, BATCH_ID_THUMBS_OVERFLOW);
		ui_show(&state.view, BATCH_ID_THUMBS_OVERFLOW, count > BATCH_MAX_THUMBS);
	}

	const iw3_convert_settings s = read_settings();
	sync_panel_visibility(&s);

	const uint64_t gen = ++state.analysis_generation;
	state.analysis_valid = false;
	state.analyzing = true;
	state.finished = false;
	state.reviewing = true;
	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("Analyzing..."));
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT | IW3_VIEW_INVALID_CONTROLLER |
	                          IW3_VIEW_INVALID_COMMAND_STATE);

	batch_analyze_work* work = (batch_analyze_work*)dd_alloc(iw3_alloc(), sizeof(batch_analyze_work));
	if (work == NULL)
	{
		batch_analysis_failed();
		return;
	}
	/* The worker plans the whole selection or nothing: a plan of part of it would convert only part. */
	iw3_array_init(&work->sources, sizeof(dd_string));
	dd_status st = iw3_array_reserve(&work->sources, count);
	for (size_t i = 0; st == DD_OK && i < count; ++i)
	{
		const iw3_item* it = iw3_item_set_at(items, i);
		if (it == NULL)
		{
			continue;
		}
		dd_string* p = (dd_string*)iw3_array_push(&work->sources);
		if (p == NULL)
		{
			st = DD_NO_MEMORY;
			break;
		}
		*p = it->path;
	}
	work->settings = s;
	work->generation = gen;

	if (st != DD_OK)
	{
		free_batch_analysis(work);
		batch_analysis_failed();
	}
	else if (iw3_async_post_owned(IW3_QUEUE_TASK, on_batch_analyze_worker, work, free_batch_analysis) != DD_OK)
	{
		batch_analysis_failed();
	}
}

void iw3_view_batch_run(void)
{
	ensure_init();
	if (!iw3_view_batch_can_run())
	{
		return;
	}

	state.analysis_valid = false;
	state.finished = true;
	iw3_view_list_begin_processing(&state.list, state.rows.count);
	const size_t proc_gen = state.list.processing_generation;
	iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status), iw3_cs("Processing..."));

	/* The worker gets the whole plan or none of it: a plan copied in part would convert some photos and not others,
	   and originals copied in part would leave some of them unguarded. */
	iw3_view_command_status* run_status = iw3_view_list_make_run_status(&state.list, proc_gen, NULL, NULL);
	batch_run_work* work = (batch_run_work*)dd_alloc(iw3_alloc(), sizeof(batch_run_work));
	dd_status st = work != NULL && run_status != NULL ? DD_OK : DD_NO_MEMORY;
	if (work != NULL)
	{
		iw3_array_init(&work->rows, sizeof(iw3_convert_row));
		iw3_array_init(&work->originals, sizeof(dd_string));
		work->status = NULL;
	}
	if (st == DD_OK)
	{
		st = iw3_array_copy(&work->rows, &state.rows);
	}
	const iw3_item_set* items = &iw3_view_state_instance()->selected;
	const size_t n = iw3_item_set_count(items);
	if (st == DD_OK)
	{
		st = iw3_array_reserve(&work->originals, n);
	}
	for (size_t i = 0; st == DD_OK && i < n; ++i)
	{
		const iw3_item* it = iw3_item_set_at(items, i);
		if (it == NULL)
		{
			continue;
		}
		dd_string* p = (dd_string*)iw3_array_push(&work->originals);
		if (p == NULL)
		{
			st = DD_NO_MEMORY;
			break;
		}
		*p = it->path;
	}
	if (st == DD_OK)
	{
		work->settings = read_settings();
		work->status = (iw3_view_command_status*)(uintptr_t)iw3_view_command_status_retain(run_status);
		st = iw3_async_post_owned(IW3_QUEUE_TASK, on_batch_run_worker, work, free_batch_run);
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
			free_batch_run(work);
		}
		iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status),
		              iw3_cs("The conversion could not start. Nothing was changed."));
		iw3_view_list_end_processing(&state.list);
	}
}

/* ---- Agent task_set / task_state ----------------------------------------------------------------------------- */

static void on_folder_chosen_ui(dd_string path)
{
	if (path.len == 0)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(state.dest_buf, sizeof state.dest_buf), path);
	if (ui_view_shown(&state.view))
	{
		ui_update(&state.view, BATCH_ID_DEST_EDIT);
	}
	iw3_view_batch_analyze();
}

bool iw3_view_batch_set_control(dd_string label, dd_string value)
{
	ensure_init();
	if (state.list.processing_active)
	{
		return false;
	}

	if (iw3_task_label_eq(label, iw3_cs("Destination folder:")) ||
	    iw3_task_label_eq(label, iw3_cs("Destination folder")))
	{
		iw3_text_copy(dd_slice_of(state.dest_buf, sizeof state.dest_buf), value);
		if (ui_view_shown(&state.view))
		{
			ui_update(&state.view, BATCH_ID_DEST_EDIT);
		}
		iw3_view_batch_analyze();
		return true;
	}

	const struct
	{
		const char* label;
		uint32_t radio_id;
		iw3_image_save_format fmt;
	} fmt_map[5] = {
		{"JPEG - Best compression for photos", BATCH_ID_FORMAT_JPEG, IW3_SAVE_JPEG},
		{"PNG - Best for non photos", BATCH_ID_FORMAT_PNG, IW3_SAVE_PNG},
		{"WEBP - Best for the web", BATCH_ID_FORMAT_WEBP, IW3_SAVE_WEBP},
		{"JPEG XL - Smallest files for photos", BATCH_ID_FORMAT_JXL, IW3_SAVE_JXL},
		{"AVIF - Small files, widely supported", BATCH_ID_FORMAT_AVIF, IW3_SAVE_AVIF},
	};
	for (size_t i = 0; i < 5; ++i)
	{
		if (iw3_task_label_eq(label, iw3_cs(fmt_map[i].label)) && has_format(fmt_map[i].fmt))
		{
			bool on = false;
			if (!iw3_task_parse_bool(value, &on) || !on)
			{
				return false;
			}
			state.format_radio.value = fmt_map[i].radio_id;
			if (ui_view_shown(&state.view))
			{
				ui_update(&state.view, BATCH_ID_FORMAT_RADIO);
			}
			refresh_changes_in_place();
			iw3_view_batch_analyze();
			return true;
		}
	}

	if (iw3_task_label_eq(label, iw3_cs("Limit output to a maximum dimension (in pixels).")))
	{
		bool on = false;
		if (!iw3_task_parse_bool(value, &on))
		{
			return false;
		}
		state.limit_check.value = on ? UI_CHECK_ON : UI_CHECK_OFF;
		if (ui_view_shown(&state.view))
		{
			ui_update(&state.view, BATCH_ID_LIMIT_CHECK);
		}
		refresh_changes_in_place();
		return true;
	}

	if (iw3_task_label_eq(label, iw3_cs("Longest side:")) || iw3_task_label_eq(label, iw3_cs("Longest side")))
	{
		if (state.limit_check.value != UI_CHECK_ON)
		{
			return false;
		}
		iw3_text_copy(dd_slice_of(state.limit_buf, sizeof state.limit_buf), value);
		if (ui_view_shown(&state.view))
		{
			ui_update(&state.view, BATCH_ID_LIMIT_EDIT);
		}
		refresh_changes_in_place();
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
				ui_update(&state.view, BATCH_ID_COLLISION_RADIO);
			}
			iw3_view_batch_analyze();
			return true;
		}
	}

	const iw3_image_save_format active = radio_to_format(state.format_radio.value);
	if (iw3_task_label_eq(label, iw3_cs("Quality")) && active == IW3_SAVE_JPEG)
	{
		int64_t q = 0;
		if (!parse_i64(value, &q))
		{
			return false;
		}
		sync_quality_pair(BATCH_ID_JPEG_QUALITY_SLIDER, BATCH_ID_JPEG_QUALITY_NUMBER, &state.jpeg_quality_slider,
		                  &state.jpeg_quality_number, (double)iw3_clamp_i32((int32_t)q, 1, 100));
		refresh_changes_in_place();
		return true;
	}

	if ((iw3_task_label_eq(label, iw3_cs("WebP quality")) && active == IW3_SAVE_WEBP) ||
	    (iw3_task_label_eq(label, iw3_cs("JPEG XL quality")) && active == IW3_SAVE_JXL) ||
	    (iw3_task_label_eq(label, iw3_cs("AVIF quality")) && active == IW3_SAVE_AVIF))
	{
		int64_t q = 0;
		if (!parse_i64(value, &q))
		{
			return false;
		}
		const double clamped = (double)iw3_clamp_i32((int32_t)q, 1, 100);
		if (active == IW3_SAVE_WEBP)
		{
			if (state.webp_lossless.value == UI_CHECK_ON)
			{
				return false;
			}
			sync_quality_pair(BATCH_ID_WEBP_QUALITY_SLIDER, BATCH_ID_WEBP_QUALITY_NUMBER, &state.webp_quality_slider,
			                  &state.webp_quality_number, clamped);
		}
		else if (active == IW3_SAVE_JXL)
		{
			if (state.jxl_lossless.value == UI_CHECK_ON)
			{
				return false;
			}
			sync_quality_pair(BATCH_ID_JXL_QUALITY_SLIDER, BATCH_ID_JXL_QUALITY_NUMBER, &state.jxl_quality_slider,
			                  &state.jxl_quality_number, clamped);
		}
		else
		{
			if (state.avif_lossless.value == UI_CHECK_ON)
			{
				return false;
			}
			sync_quality_pair(BATCH_ID_AVIF_QUALITY_SLIDER, BATCH_ID_AVIF_QUALITY_NUMBER, &state.avif_quality_slider,
			                  &state.avif_quality_number, clamped);
		}
		refresh_changes_in_place();
		return true;
	}

	if (iw3_task_label_eq(label, iw3_cs("Lossless compression")) && is_lossy_lossless_format(active))
	{
		bool on = false;
		if (!iw3_task_parse_bool(value, &on))
		{
			return false;
		}
		const uint8_t chk = on ? UI_CHECK_ON : UI_CHECK_OFF;
		if (active == IW3_SAVE_WEBP)
		{
			state.webp_lossless.value = chk;
			if (ui_view_shown(&state.view))
			{
				ui_update(&state.view, BATCH_ID_WEBP_LOSSLESS);
			}
		}
		else if (active == IW3_SAVE_JXL)
		{
			state.jxl_lossless.value = chk;
			if (ui_view_shown(&state.view))
			{
				ui_update(&state.view, BATCH_ID_JXL_LOSSLESS);
			}
		}
		else
		{
			state.avif_lossless.value = chk;
			if (ui_view_shown(&state.view))
			{
				ui_update(&state.view, BATCH_ID_AVIF_LOSSLESS);
			}
		}
		refresh_changes_in_place();
		return true;
	}

	return false;
}

static dd_string batch_task_title(void)
{
	return iw3_cs("Convert or Resize");
}

static dd_string batch_task_status(void)
{
	ensure_init();
	return dd_string_cstr(state.list.status);
}

static bool batch_task_busy(void)
{
	ensure_init();
	return state.list.processing_active || state.analyzing;
}

static size_t batch_task_panel_controls(iw3_task_panel_control_slice out, dd_arena* scratch)
{
	(void)scratch;
	ensure_init();
	const iw3_convert_settings s = read_settings();
	size_t n = 0;

	if (n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("Destination folder:"),
			.kind = iw3_cs("folder"),
			.enabled = !state.list.processing_active,
			.text = dd_string_cstr(state.dest_buf),
		};
	}

	const struct
	{
		const char* label;
		uint32_t radio_id;
		iw3_image_save_format fmt;
	} fmt_map[5] = {
		{"JPEG - Best compression for photos", BATCH_ID_FORMAT_JPEG, IW3_SAVE_JPEG},
		{"PNG - Best for non photos", BATCH_ID_FORMAT_PNG, IW3_SAVE_PNG},
		{"WEBP - Best for the web", BATCH_ID_FORMAT_WEBP, IW3_SAVE_WEBP},
		{"JPEG XL - Smallest files for photos", BATCH_ID_FORMAT_JXL, IW3_SAVE_JXL},
		{"AVIF - Small files, widely supported", BATCH_ID_FORMAT_AVIF, IW3_SAVE_AVIF},
	};
	for (size_t i = 0; i < 5 && n < out.len; ++i)
	{
		if (has_format(fmt_map[i].fmt))
		{
			out.p[n++] = (iw3_task_panel_control){
				.label = iw3_cs(fmt_map[i].label),
				.kind = iw3_cs("radio"),
				.enabled = !state.list.processing_active,
				.checked = state.format_radio.value == fmt_map[i].radio_id,
			};
		}
	}

	if (n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("Limit output to a maximum dimension (in pixels)."),
			.kind = iw3_cs("checkbox"),
			.enabled = !state.list.processing_active,
			.checked = s.limit_enabled,
		};
	}
	if (n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("Longest side:"),
			.kind = iw3_cs("text"),
			.enabled = !state.list.processing_active && s.limit_enabled,
			.text = dd_string_cstr(state.limit_buf),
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

	if (s.format == IW3_SAVE_JPEG && n < out.len)
	{
		out.p[n++] = (iw3_task_panel_control){
			.label = iw3_cs("Quality"),
			.kind = iw3_cs("slider"),
			.enabled = !state.list.processing_active,
			.value = (int32_t)state.jpeg_quality_slider.value,
			.minimum = 1,
			.maximum = 100,
		};
	}
	else if (is_lossy_lossless_format(s.format))
	{
		const char* qlabel = s.format == IW3_SAVE_WEBP  ? "WebP quality"
		                     : s.format == IW3_SAVE_JXL ? "JPEG XL quality"
		                                                : "AVIF quality";
		if (n < out.len)
		{
			out.p[n++] = (iw3_task_panel_control){
				.label = iw3_cs(qlabel),
				.kind = iw3_cs("slider"),
				.enabled = !state.list.processing_active && !s.lossless,
				.value = s.quality,
				.minimum = 1,
				.maximum = 100,
			};
		}
		if (n < out.len)
		{
			out.p[n++] = (iw3_task_panel_control){
				.label = iw3_cs("Lossless compression"),
				.kind = iw3_cs("checkbox"),
				.enabled = !state.list.processing_active,
				.checked = s.lossless,
			};
		}
	}

	return n;
}

static dd_string row_state_name(iw3_convert_row_state st)
{
	switch (st)
	{
	case IW3_CONVERT_ROW_PENDING: return iw3_cs("pending");
	case IW3_CONVERT_ROW_READY: return iw3_cs("ready");
	case IW3_CONVERT_ROW_BLOCKED: return iw3_cs("blocked");
	case IW3_CONVERT_ROW_RUNNING: return iw3_cs("running");
	case IW3_CONVERT_ROW_SUCCESS: return iw3_cs("success");
	case IW3_CONVERT_ROW_FAILED: return iw3_cs("failed");
	case IW3_CONVERT_ROW_SKIPPED: return iw3_cs("skipped");
	case IW3_CONVERT_ROW_NOT_RUN: return iw3_cs("not_run");
	}
	return iw3_cs("pending");
}

static size_t batch_task_plan_rows(size_t offset, iw3_task_plan_row_info_slice out, iw3_task_plan_counts* out_counts,
                                   dd_arena* scratch)
{
	(void)scratch;
	ensure_init();
	const iw3_convert_row* rows = (const iw3_convert_row*)state.rows.p;
	const size_t total = state.rows.count;

	if (out_counts != NULL)
	{
		memset(out_counts, 0, sizeof *out_counts);
		out_counts->total = total;
		for (size_t i = 0; i < total; ++i)
		{
			if (rows[i].state == IW3_CONVERT_ROW_SKIPPED)
			{
				++out_counts->skips;
			}
			const dd_string ch = dd_string_cstr(rows[i].change);
			if (ch.len >= 7 && memcmp(ch.p, "Renamed", 7) == 0)
			{
				++out_counts->renames;
				++out_counts->collisions;
			}
		}
	}

	size_t written = 0;
	for (size_t i = offset; i < total && written < out.len; ++i)
	{
		out.p[written++] = (iw3_task_plan_row_info){
			.source = rows[i].source,
			.destination = rows[i].destination,
			.state = row_state_name(rows[i].state),
			.change = dd_string_cstr(rows[i].change),
			.replace = rows[i].replace,
			.detail = dd_string_cstr(rows[i].detail),
		};
	}
	return written;
}

const iw3_task_ops iw3_view_batch_task_ops = {
	.title = batch_task_title,
	.status = batch_task_status,
	.busy = batch_task_busy,
	.can_run = iw3_view_batch_can_run,
	.block_reason = iw3_view_batch_run_blocked_reason,
	.panel_controls = batch_task_panel_controls,
	.plan_rows = batch_task_plan_rows,
	.set_control = iw3_view_batch_set_control,
};

/* ---- iw3_view_ops callbacks ---------------------------------------------------------------------------------- */

static ui_view* batch_view_ptr(void)
{
	ensure_init();
	return &state.view;
}

static void batch_refresh(iw3_view_state* s)
{
	(void)s;
	ensure_init();
	if (state.list.processing_active)
	{
		return;
	}
	state.list.showing_results = false;
	iw3_view_batch_analyze();
}

static void batch_activate(iw3_view_state* s, ld_size extent)
{
	(void)extent;
	ensure_init();
	iw3_view_list_activate(&state.list);
	batch_refresh(s);
}

static void batch_deactivate(iw3_view_state* s)
{
	(void)s;
	ensure_init();
	iw3_view_list_deactivate(&state.list);
	iw3_array_free(&state.rows);
	iw3_array_free(&state.thumb_paths);
	state.analysis_valid = false;
	state.analyzing = false;
	state.reviewing = false;
	++state.analysis_generation;
}

static void batch_refresh_from_source(iw3_view_state* s)
{
	if (iw3_view_list_should_refresh_from_source(&state.list))
	{
		batch_refresh(s);
	}
}

static void batch_reload(iw3_view_state* s)
{
	(void)s;
	iw3_view_list_reload(&state.list);
}

static bool batch_can_exit(iw3_view_state* s)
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

static bool batch_confirm_exit(iw3_view_state* s)
{
	(void)s;
	if (!state.list.processing_active && !state.analyzing)
	{
		return true;
	}
	iw3_view_list_confirm_exit_while_processing(&state.list, iw3_cs("Convert or Resize"), on_confirm_exit_done, NULL);
	return false;
}

static void batch_exit(iw3_view_state* s)
{
	if (!batch_confirm_exit(s))
	{
		return;
	}
	iw3_view_state_set_view_mode(s, IW3_VIEW_TYPE_ITEMS);
}

static bool batch_escape(iw3_view_state* s)
{
	if (iw3_view_list_escape(&state.list))
	{
		return true;
	}
	batch_exit(s);
	return true;
}

static void batch_cancel_operation(iw3_view_state* s)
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

static dd_string batch_operation_name(iw3_view_state* s)
{
	(void)s;
	return iw3_cs("Convert or Resize");
}

static dd_string batch_title(iw3_view_state* s)
{
	(void)s;
	(void)snprintf(state.title_buf, sizeof state.title_buf, "ImageWalker - Convert or Resize");
	return dd_string_cstr(state.title_buf);
}

static dd_string batch_status(iw3_view_state* s)
{
	(void)s;
	return dd_string_cstr(state.list.status);
}

static iw3_view_progress batch_progress(iw3_view_state* s)
{
	(void)s;
	return iw3_view_list_progress(&state.list);
}

static bool batch_reviewing(iw3_view_state* s)
{
	(void)s;
	return state.reviewing;
}

static const iw3_view_bars* batch_bars(iw3_view_state* s)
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

static uint32_t batch_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	if (iw3_frame_task_event(view, e, IW3_VIEW_TYPE_CONVERT))
	{
		return UI_DONE;
	}
	(void)app;

	const uint32_t list_ans = iw3_view_list_handle_event(&state.list, e, reply);
	if (list_ans != UI_DEFAULT)
	{
		return list_ans;
	}

	if (e->type == UI_EV_PRESS && e->id == BATCH_ID_DEST_BROWSE)
	{
		const pf_file_dialog dlg = {
			.kind = PF_DIALOG_FOLDER,
			.window = IW3_WINDOW_MAIN,
			.view = view,
			.token = IW3_BATCH_BROWSE_TOKEN,
			.generation = view->generation,
			.title = iw3_cs("Destination folder:"),
			.folder = dd_string_cstr(state.dest_buf),
		};
		if (pf_file_dialog_show(&dlg) != DD_OK)
		{
			iw3_text_copy(dd_slice_of(state.list.status, sizeof state.list.status),
			              iw3_cs("The folder dialog could not be shown. Type the destination folder instead."));
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
		}
		return UI_DONE;
	}
	if (e->type == UI_EV_POSTED && e->in.posted.token == IW3_BATCH_BROWSE_TOKEN)
	{
		const pf_paths_block* block = pf_paths_check(e->in.posted.payload);
		if (e->in.posted.generation == view->generation && block != NULL && pf_paths_count(block) > 0)
		{
			on_folder_chosen_ui(pf_paths_at(block, 0));
		}
		return UI_DONE;
	}
	if (e->type == UI_EV_SELECT)
	{
		if (e->id == BATCH_ID_FORMAT_RADIO)
		{
			refresh_changes_in_place();
			iw3_view_batch_analyze();
			return UI_DONE;
		}
		if (e->id == BATCH_ID_COLLISION_RADIO)
		{
			iw3_view_batch_analyze();
			return UI_DONE;
		}
	}
	if (e->type == UI_EV_TOGGLE)
	{
		if (e->id == BATCH_ID_LIMIT_CHECK || e->id == BATCH_ID_WEBP_LOSSLESS || e->id == BATCH_ID_JXL_LOSSLESS ||
		    e->id == BATCH_ID_AVIF_LOSSLESS)
		{
			refresh_changes_in_place();
			return UI_DONE;
		}
	}
	if (e->type == UI_EV_CHANGE || e->type == UI_EV_COMMIT)
	{
		if (e->id == BATCH_ID_JPEG_QUALITY_SLIDER || e->id == BATCH_ID_JPEG_QUALITY_NUMBER)
		{
			sync_quality_pair(BATCH_ID_JPEG_QUALITY_SLIDER, BATCH_ID_JPEG_QUALITY_NUMBER, &state.jpeg_quality_slider,
			                  &state.jpeg_quality_number, e->in.number);
			refresh_changes_in_place();
			return UI_DONE;
		}
		if (e->id == BATCH_ID_WEBP_QUALITY_SLIDER || e->id == BATCH_ID_WEBP_QUALITY_NUMBER)
		{
			sync_quality_pair(BATCH_ID_WEBP_QUALITY_SLIDER, BATCH_ID_WEBP_QUALITY_NUMBER, &state.webp_quality_slider,
			                  &state.webp_quality_number, e->in.number);
			refresh_changes_in_place();
			return UI_DONE;
		}
		if (e->id == BATCH_ID_JXL_QUALITY_SLIDER || e->id == BATCH_ID_JXL_QUALITY_NUMBER)
		{
			sync_quality_pair(BATCH_ID_JXL_QUALITY_SLIDER, BATCH_ID_JXL_QUALITY_NUMBER, &state.jxl_quality_slider,
			                  &state.jxl_quality_number, e->in.number);
			refresh_changes_in_place();
			return UI_DONE;
		}
		if (e->id == BATCH_ID_AVIF_QUALITY_SLIDER || e->id == BATCH_ID_AVIF_QUALITY_NUMBER)
		{
			sync_quality_pair(BATCH_ID_AVIF_QUALITY_SLIDER, BATCH_ID_AVIF_QUALITY_NUMBER, &state.avif_quality_slider,
			                  &state.avif_quality_number, e->in.number);
			refresh_changes_in_place();
			return UI_DONE;
		}
		if (e->id == BATCH_ID_LIMIT_EDIT)
		{
			refresh_changes_in_place();
			return UI_DONE;
		}
	}
	if (e->type == UI_EV_COMMAND)
	{
		if (e->id == IW3_CMD_TASK_ANALYZE)
		{
			iw3_view_batch_analyze();
			return UI_DONE;
		}
		if (e->id == IW3_CMD_TASK_CANCEL)
		{
			batch_cancel_operation(iw3_view_state_instance());
			return UI_DONE;
		}
		if (e->id == IW3_CMD_TASK_RUN)
		{
			iw3_view_batch_run();
			return UI_DONE;
		}
		if (e->id == IW3_CMD_TASK_CLOSE)
		{
			batch_exit(iw3_view_state_instance());
			return UI_DONE;
		}
	}
	if (e->type == UI_Q_PICTURE && e->id == BATCH_ID_THUMB_PIC)
	{
		return UI_DEFAULT;
	}

	/* The frame's keys, menus and commands: Escape, Ctrl+F4 and the toolbar's commands reach it from here. */
	return iw3_frame_common_event(view, e, reply);
}

const iw3_view_ops iw3_view_batch_ops = {
	.type = IW3_VIEW_TYPE_CONVERT,
	.view = batch_view_ptr,
	.fn = batch_view_fn,
	.activate = batch_activate,
	.deactivate = batch_deactivate,
	.refresh = batch_refresh,
	.refresh_from_source = batch_refresh_from_source,
	.reload = batch_reload,
	.can_exit = batch_can_exit,
	.confirm_exit = batch_confirm_exit,
	.escape = batch_escape,
	.exit = batch_exit,
	.cancel_operation = batch_cancel_operation,
	.operation_name = batch_operation_name,
	.title = batch_title,
	.status = batch_status,
	.progress = batch_progress,
	.reviewing = batch_reviewing,
	.bars = batch_bars,
};

/* ---- Headless convert plan and run options ------------------------------------------------------------------- */

enum
{
	IW3_SHARED_CONVERT_REVIEW = IW3_SHARED_FIRST_MODULE + 22
};

typedef struct convert_reviewed
{
	iw3_shared shared;
	dd_string parent; /* interned */
	iw3_file_snapshot source_snapshot;
	bool source_known;
	int32_t width;
	int32_t height;
} convert_reviewed;

static bool convert_path_occupied(void* ctx, dd_string path)
{
	(void)ctx;
	return path_exists_any(path);
}

static dd_string convert_unique_dest(void* ctx, dd_string proposed, iw3_occupied_fn also_taken, void* also_taken_ctx,
                                     dd_slice_u8 out)
{
	(void)ctx;
	const dd_string folder = sys_path_folder(proposed);
	const dd_string stem = iw3_path_stem(proposed);
	const dd_string ext = sys_path_extension(proposed);

	if (!path_exists_any(proposed) && (also_taken == NULL || !also_taken(also_taken_ctx, proposed)))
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
		if (cand.len > 0 && !path_exists_any(cand) && (also_taken == NULL || !also_taken(also_taken_ctx, cand)))
		{
			return iw3_text_copy(out, cand);
		}
	}
	return iw3_string_empty();
}

void iw3_convert_analyze(dd_view_string sources, const iw3_convert_settings* settings, iw3_task_plan* out_plan)
{
	if (out_plan == NULL || settings == NULL)
	{
		return;
	}
	const dd_string dst_folder = dd_string_cstr(settings->destination);
	if (dst_folder.len == 0)
	{
		(void)iw3_convert_settings_problem(settings,
		                                   dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason));
		return;
	}

	sys_file_info dinfo;
	const dd_status dst_st = sys_path_info(dst_folder, &dinfo, NULL);
	if (dst_st == DD_OK && dinfo.kind != SYS_KIND_DIRECTORY)
	{
		iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
		              iw3_cs("The destination must be a folder."));
		return;
	}
	if (dst_st != DD_OK && dst_st != DD_NOT_FOUND)
	{
		iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
		              iw3_cs("The destination folder cannot be accessed."));
		return;
	}

	const dd_string ext = iw3_image_save_extension(settings->format);

	for (size_t i = 0; i < sources.len; ++i)
	{
		const dd_string src = sources.p[i];
		iw3_task_row row;
		memset(&row, 0, sizeof row);
		row.source = iw3_intern(src);
		row.state = IW3_ROW_PENDING;
		row.context_kind = IW3_ROW_CTX_CONVERT;
		iw3_array_init(&row.sidecars, sizeof(dd_string));

		char dpath[IW3_PATH_CAP];
		row.destination = iw3_intern(convert_destination(dst_folder, src, ext, dd_slice_of(dpath, sizeof dpath)));
		if (row.destination.len == 0)
		{
			iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
			              iw3_cs("The destination path could not be prepared."));
			return;
		}

		convert_reviewed* rev = (convert_reviewed*)iw3_shared_alloc(sizeof(convert_reviewed), IW3_SHARED_CONVERT_REVIEW,
		                                                            NULL);
		if (rev != NULL)
		{
			rev->parent = iw3_intern(dst_folder);
			rev->source_known = file_information(src, &rev->source_snapshot);
			(void)iw3_read_dimensions(src, &rev->width, &rev->height);
			row.context = &rev->shared;
		}

		sys_file_info sinfo;
		if (!iw3_is_supported_image(src) || sys_path_info(src, &sinfo, NULL) != DD_OK || sinfo.kind != SYS_KIND_FILE)
		{
			row.state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
			              iw3_cs("Select only local photo files that can be read."));
		}
		else if (rev == NULL || !rev->source_known)
		{
			row.state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
			              iw3_cs("The source photo cannot be read as a local regular file."));
		}
		else
		{
			iw3_file_snapshot cur;
			if (!file_information(src, &cur) || !iw3_file_snapshot_eq(&cur, &rev->source_snapshot))
			{
				row.state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row.change, sizeof row.change),
				              iw3_cs("The source changed during analysis. Refresh to review it again."));
			}
		}

		iw3_task_row* const row_slot = (iw3_task_row*)iw3_array_push(&out_plan->rows);
		if (row_slot == NULL)
		{
			iw3_shared_release(row.context);
			iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
			              iw3_cs("The conversion plan could not be prepared."));
			return;
		}
		*row_slot = row;
	}

	const iw3_collision_policy policy = (settings->policy == IW3_COLLISION_REPLACE) ? IW3_COLLISION_BLOCK
	                                                                                : settings->policy;
	iw3_resolve_collisions(out_plan, policy, convert_path_occupied, NULL, convert_unique_dest, NULL);

	for (size_t i = 0; i < out_plan->rows.count; ++i)
	{
		iw3_task_row* row = (iw3_task_row*)iw3_array_at(&out_plan->rows, i);
		if (row->state != IW3_ROW_READY)
		{
			continue;
		}
		if (is_original_path(row->destination, sources))
		{
			row->state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("An original photo cannot be replaced. Choose another folder or Auto-rename."));
			iw3_text_copy(dd_slice_of(out_plan->block_reason, sizeof out_plan->block_reason),
			              dd_string_cstr(row->change));
		}
	}
}

typedef struct convert_run_ctx
{
	iw3_convert_settings settings;
	iw3_array originals; /* dd_string (interned) */
	bool initialized;
} convert_run_ctx;

static convert_run_ctx g_convert_run_ctx = {0};

static bool convert_row_unchanged(const iw3_task_row* row)
{
	const convert_reviewed* rev = (row->context != NULL && row->context->kind == IW3_SHARED_CONVERT_REVIEW)
	                                  ? (const convert_reviewed*)row->context
	                                  : NULL;
	if (rev == NULL || !rev->source_known)
	{
		return false;
	}
	iw3_file_snapshot cur;
	if (!file_information(row->source, &cur))
	{
		return false;
	}
	return iw3_file_snapshot_eq(&cur, &rev->source_snapshot);
}

static bool convert_revalidate_fn(void* ctx, iw3_task_row* row)
{
	const convert_run_ctx* rc = (const convert_run_ctx*)ctx;
	const dd_view_string originals = {(const dd_string*)rc->originals.p, rc->originals.count};
	if (iw3_convert_settings_problem(&rc->settings, dd_slice_of(row->detail, sizeof row->detail)).len > 0)
	{
		return false;
	}
	if (is_original_path(row->destination, originals))
	{
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs("An original photo cannot be replaced."));
		return false;
	}
	if (!convert_row_unchanged(row))
	{
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("The source photo changed after Review. Analyze again."));
		return false;
	}
	if (row->replace)
	{
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("Convert writes new files only. Analyze again and choose unused names."));
		return false;
	}
	sys_file_info sinfo;
	if (sys_path_info(row->source, &sinfo, NULL) != DD_OK || sinfo.kind != SYS_KIND_FILE)
	{
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("The source photo is no longer a readable local file. Analyze again."));
		return false;
	}
	return true;
}

static void convert_act_fn(void* ctx, iw3_task_row* row)
{
	const convert_run_ctx* rc = (const convert_run_ctx*)ctx;
	const dd_view_string originals = {(const dd_string*)rc->originals.p, rc->originals.count};

	if (row->replace)
	{
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs("Convert writes new files only."));
		return;
	}
	if (path_exists_any(row->destination))
	{
		row->state = IW3_ROW_SKIPPED;
		iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
		              iw3_cs("Skipped - the destination appeared after review"));
		return;
	}
	if (sys_dir_create_chain(sys_path_folder(row->destination), NULL) != DD_OK)
	{
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("The destination folder could not be created."));
		return;
	}
	iw3_image* image = iw3_load_image(row->source);
	if (image == NULL || image->pixels.width <= 0 || image->pixels.height <= 0)
	{
		if (image != NULL)
		{
			iw3_image_release(image);
		}
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs("The photo could not be decoded."));
		return;
	}
	if (!convert_row_unchanged(row))
	{
		iw3_image_release(image);
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("The source photo changed while it was being decoded. Analyze again."));
		return;
	}
	const ld_size sz = iw3_limited_output_size(image->pixels.width, image->pixels.height,
	                                           rc->settings.limit_enabled ? rc->settings.maximum_dimension : 0);
	if (sz.width != image->pixels.width || sz.height != image->pixels.height)
	{
		iw3_image* scaled = resize_image_bgra(image, sz);
		iw3_image_release(image);
		image = scaled;
		if (image == NULL)
		{
			row->state = IW3_ROW_FAILED;
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs("The photo could not be resized."));
			return;
		}
	}
	if (is_original_path(row->destination, originals))
	{
		iw3_image_release(image);
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
		              iw3_cs("The destination changed while preparing the output. Analyze again."));
		return;
	}

	iw3_file_encode_params save_opts = iw3_file_encode_params_default();
	save_opts.quality = rc->settings.quality;
	save_opts.lossless = rc->settings.lossless;
	save_opts.metadata_source = row->source;
	save_opts.carry = IW3_CARRY_COLOR_PROFILE_ONLY;

	const int32_t out_w = image->pixels.width;
	const int32_t out_h = image->pixels.height;
	const bool saved = iw3_save_image(image, row->destination, rc->settings.format, &save_opts, false, NULL, NULL, NULL,
	                                  dd_slice_u8_make(NULL, 0));
	iw3_image_release(image);

	if (!saved)
	{
		if (path_exists_any(row->destination))
		{
			row->state = IW3_ROW_SKIPPED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs("Skipped - the destination appeared after review"));
			return;
		}
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs("The new file could not be written."));
		return;
	}

	(void)snprintf(row->change, sizeof row->change, "%" PRId32 " x %" PRId32, out_w, out_h);
}

static void convert_undo_paths(void* ctx, const iw3_task_row* row, iw3_array* out_paths)
{
	(void)ctx;
	dd_string* slot = (dd_string*)iw3_array_push(out_paths);
	if (slot != NULL)
	{
		*slot = row->destination;
	}
}

iw3_task_run_options iw3_convert_run_options(const iw3_convert_settings* settings, dd_view_string sources)
{
	if (!g_convert_run_ctx.initialized)
	{
		iw3_array_init(&g_convert_run_ctx.originals, sizeof(dd_string));
		g_convert_run_ctx.initialized = true;
	}
	else
	{
		iw3_array_clear(&g_convert_run_ctx.originals);
	}
	if (settings != NULL)
	{
		g_convert_run_ctx.settings = *settings;
	}
	else
	{
		memset(&g_convert_run_ctx.settings, 0, sizeof g_convert_run_ctx.settings);
	}
	for (size_t i = 0; i < sources.len; ++i)
	{
		dd_string* slot = (dd_string*)iw3_array_push(&g_convert_run_ctx.originals);
		if (slot != NULL)
		{
			*slot = iw3_intern(sources.p[i]);
		}
	}

	iw3_task_run_options opts;
	memset(&opts, 0, sizeof opts);
	iw3_text_copy(dd_slice_of(opts.undo_label, sizeof opts.undo_label), iw3_cs("Convert or Resize"));
	opts.undo_paths = convert_undo_paths;
	opts.revalidate = convert_revalidate_fn;
	opts.revalidate_ctx = &g_convert_run_ctx;
	opts.act = convert_act_fn;
	opts.act_ctx = &g_convert_run_ctx;
	return opts;
}

void iw3_convert_run_options_free_for_test(void)
{
	if (g_convert_run_ctx.initialized)
	{
		iw3_array_free(&g_convert_run_ctx.originals);
		g_convert_run_ctx.initialized = false;
	}
}
