// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Dialog management and layout over libdesktop's ui_dialog_show.

#include "ui_dialog.h"

#include "app.h"
#include "app_theme.h"
#include "app_util.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/paint.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/theme.h"

#include <stdio.h>
#include <string.h>

/* ---- Control IDs --------------------------------------------------------------------------------------------- */

enum
{
	IW3_DLG_ID_ICON = 1,
	IW3_DLG_ID_TITLE,
	IW3_DLG_ID_TOP_SEP,
	IW3_DLG_ID_BODY_SCROLL,
	IW3_DLG_ID_TEXT,
	IW3_DLG_ID_FORM,
	IW3_DLG_ID_EXTRA_CANVAS,
	IW3_DLG_ID_BOTTOM_SEP,
	IW3_DLG_ID_BTN_0,
	IW3_DLG_ID_BTN_1,
	IW3_DLG_ID_BTN_2,
	IW3_DLG_ID_BTN_3,
	IW3_DLG_ID_HEADER,
	IW3_DLG_ID_ABOUT_HEADER,
	IW3_DLG_ID_ABOUT_LOGO,
	IW3_DLG_ID_ABOUT_INFO,
	IW3_DLG_ID_ABOUT_LINKS,
	IW3_DLG_ID_ABOUT_TITLE,
	IW3_DLG_ID_ABOUT_VERSION,
	IW3_DLG_ID_ABOUT_INFO_LABEL,
	IW3_DLG_ID_ABOUT_LINKS_LABEL,
	IW3_DLG_ID_CAPTION_CLOSE,
	IW3_DLG_ID_CAPTION_ACK
};

enum
{
	IW3_STATUS_ID_ICON = 1,
	IW3_STATUS_ID_TEXT,
	IW3_STATUS_ID_PROGRESS,
	IW3_STATUS_ID_CANCEL,
	IW3_STATUS_ID_CAPTION_CLOSE
};

enum
{
	IW3_DIALOG_STACK_MAX = 8,
	IW3_DIALOG_EXTRA_MAX = 4,
	IW3_DIALOG_FORM_BUF_CAP = IW3_PATH_CAP
};

/* ---- View blocks --------------------------------------------------------------------------------------------- */

typedef struct iw3_generic_dialog_block
{
	ui_view view;
	ui_box_state caption;
	ui_button_state caption_close;
	ui_button_state caption_ack;
	ui_box_state header;
	ui_icon_state icon;
	ui_label_state title;
	char title_buf[IW3_LINE_CAP];
	ui_box_state about_header;
	ui_picture_state about_logo;
	ui_label_state about_title;
	ui_label_state about_version;
	char about_version_buf[IW3_NAME_CAP];
	ui_box_state about_info;
	ui_box_state about_links;
	ui_label_state about_info_label;
	ui_label_state about_links_label;
	ui_separator_state top_sep;
	ui_scroll_state body_scroll;
	ui_markdown_state text;
	char text_buf[IW3_MESSAGE_CAP];
	ui_form_state form;
	char form_edit_buf[IW3_DIALOG_FORM_BUF_CAP];
	char form_undo_buf[IW3_DIALOG_FORM_BUF_CAP];
	ui_canvas_state extra_canvas;
	ui_separator_state bottom_sep;
	ui_button_state btn[4];
	char btn_buf[4][IW3_NAME_CAP];
} iw3_generic_dialog_block;

typedef struct iw3_status_dialog_block
{
	ui_view view;
	ui_box_state caption;
	ui_button_state caption_close;
	ui_icon_state icon;
	ui_label_state text;
	char text_buf[IW3_MESSAGE_CAP];
	ui_progress_state progress;
	ui_button_state cancel_btn;
	char cancel_buf[IW3_NAME_CAP];
} iw3_status_dialog_block;

static const ui_def iw3_generic_dialog_def[] = {
	{.kind = UI_COLUMN, .children = 8, .pad = 20, .gap = 10},
	{.kind = UI_ROW, .children = 2, .flags = UI_CAPTION, .state = offsetof(iw3_generic_dialog_block, caption)},
	{.kind = UI_BUTTON,
     .id = IW3_DLG_ID_CAPTION_CLOSE,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .flags = UI_NO_FOCUS,
     .state = offsetof(iw3_generic_dialog_block, caption_close)},
	{.kind = UI_BUTTON,
     .id = IW3_DLG_ID_CAPTION_ACK,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .flags = UI_PRIMARY,
     .state = offsetof(iw3_generic_dialog_block, caption_ack)},
	{.kind = UI_ROW,
     .id = IW3_DLG_ID_HEADER,
     .children = 2,
     .gap = 10,
     .align = UI_ALIGN_CENTRE,
     .state = offsetof(iw3_generic_dialog_block, header)},
	{.kind = UI_ICON,
     .id = IW3_DLG_ID_ICON,
     .width = 24,
     .height = 24,
     .state = offsetof(iw3_generic_dialog_block, icon)},
	{.kind = UI_LABEL,
     .id = IW3_DLG_ID_TITLE,
     .grow = 1,
     .state = offsetof(iw3_generic_dialog_block, title),
     .buffer = offsetof(iw3_generic_dialog_block, title_buf),
     .capacity = sizeof(((iw3_generic_dialog_block*)0)->title_buf),
     .style = UI_TEXT_HEADING,
     .flags = UI_WRAP},
	{.kind = UI_ROW,
     .id = IW3_DLG_ID_ABOUT_HEADER,
     .children = 2,
     .gap = 10,
     .state = offsetof(iw3_generic_dialog_block, about_header)},
	{.kind = UI_PICTURE,
     .id = IW3_DLG_ID_ABOUT_LOGO,
     .width = 40,
     .height = 40,
     .state = offsetof(iw3_generic_dialog_block, about_logo)},
	{.kind = UI_COLUMN, .children = 2, .gap = 2, .grow = 1},
	{.kind = UI_LABEL,
     .id = IW3_DLG_ID_ABOUT_TITLE,
     .text = DD_STR("ImageWalker 3.0"),
     .style = UI_TEXT_MEGA,
     .state = offsetof(iw3_generic_dialog_block, about_title)},
	{.kind = UI_LABEL,
     .id = IW3_DLG_ID_ABOUT_VERSION,
     .style = UI_TEXT_SMALL,
     .state = offsetof(iw3_generic_dialog_block, about_version),
     .buffer = offsetof(iw3_generic_dialog_block, about_version_buf),
     .capacity = sizeof(((iw3_generic_dialog_block*)0)->about_version_buf)},
	{.kind = UI_SEPARATOR, .id = IW3_DLG_ID_TOP_SEP, .state = offsetof(iw3_generic_dialog_block, top_sep)},
	{.kind = UI_SCROLL,
     .id = IW3_DLG_ID_BODY_SCROLL,
     .children = 1,
     .max_height = 520,
     .grow = 1,
     .state = offsetof(iw3_generic_dialog_block, body_scroll)},
	{.kind = UI_COLUMN, .children = 4, .gap = 8},
	{.kind = UI_ROW,
     .id = IW3_DLG_ID_ABOUT_INFO,
     .children = 1,
     .align = UI_JUSTIFY_END,
     .state = offsetof(iw3_generic_dialog_block, about_info)},
	{.kind = UI_LABEL,
     .id = IW3_DLG_ID_ABOUT_INFO_LABEL,
     .text = DD_STR("About"),
     .style = UI_TEXT_HEADING,
     .state = offsetof(iw3_generic_dialog_block, about_info_label)},
	{.kind = UI_MARKDOWN,
     .id = IW3_DLG_ID_TEXT,
     .state = offsetof(iw3_generic_dialog_block, text),
     .buffer = offsetof(iw3_generic_dialog_block, text_buf),
     .capacity = sizeof(((iw3_generic_dialog_block*)0)->text_buf),
     .flags = UI_WRAP | UI_NO_FOCUS},
	{.kind = UI_FORM,
     .id = IW3_DLG_ID_FORM,
     .state = offsetof(iw3_generic_dialog_block, form),
     .buffer = offsetof(iw3_generic_dialog_block, form_edit_buf),
     .capacity = sizeof(((iw3_generic_dialog_block*)0)->form_edit_buf),
     .extra = offsetof(iw3_generic_dialog_block, form_undo_buf),
     .extra_capacity = sizeof(((iw3_generic_dialog_block*)0)->form_undo_buf)},
	{.kind = UI_CANVAS,
     .id = IW3_DLG_ID_EXTRA_CANVAS,
     .height = 90,
     .state = offsetof(iw3_generic_dialog_block, extra_canvas)},
	{.kind = UI_SEPARATOR, .id = IW3_DLG_ID_BOTTOM_SEP, .state = offsetof(iw3_generic_dialog_block, bottom_sep)},
	{.kind = UI_ROW,
     .id = IW3_DLG_ID_ABOUT_LINKS,
     .children = 1,
     .align = UI_JUSTIFY_END,
     .state = offsetof(iw3_generic_dialog_block, about_links)},
	{.kind = UI_LABEL,
     .id = IW3_DLG_ID_ABOUT_LINKS_LABEL,
     .text = DD_STR("Links"),
     .style = UI_TEXT_HEADING,
     .state = offsetof(iw3_generic_dialog_block, about_links_label)},
	{.kind = UI_ROW, .children = 4, .gap = 8, .align = UI_JUSTIFY_CENTRE},
	{.kind = UI_BUTTON,
     .id = IW3_DLG_ID_BTN_0,
     .min_width = 88,
     .state = (uint32_t)offsetof(iw3_generic_dialog_block, btn[0]),
     .buffer = (uint32_t)offsetof(iw3_generic_dialog_block, btn_buf[0]),
     .capacity = (uint32_t)sizeof(((iw3_generic_dialog_block*)0)->btn_buf[0]),
     .flags = UI_PRIMARY},
	{.kind = UI_BUTTON,
     .id = IW3_DLG_ID_BTN_1,
     .min_width = 88,
     .state = (uint32_t)offsetof(iw3_generic_dialog_block, btn[1]),
     .buffer = (uint32_t)offsetof(iw3_generic_dialog_block, btn_buf[1]),
     .capacity = (uint32_t)sizeof(((iw3_generic_dialog_block*)0)->btn_buf[1])},
	{.kind = UI_BUTTON,
     .id = IW3_DLG_ID_BTN_2,
     .min_width = 88,
     .state = (uint32_t)offsetof(iw3_generic_dialog_block, btn[2]),
     .buffer = (uint32_t)offsetof(iw3_generic_dialog_block, btn_buf[2]),
     .capacity = (uint32_t)sizeof(((iw3_generic_dialog_block*)0)->btn_buf[2])},
	{.kind = UI_BUTTON,
     .id = IW3_DLG_ID_BTN_3,
     .min_width = 88,
     .state = (uint32_t)offsetof(iw3_generic_dialog_block, btn[3]),
     .buffer = (uint32_t)offsetof(iw3_generic_dialog_block, btn_buf[3]),
     .capacity = (uint32_t)sizeof(((iw3_generic_dialog_block*)0)->btn_buf[3])},
};

static const ui_def iw3_status_dialog_def[] = {
	{.kind = UI_COLUMN, .children = 4, .pad = 20, .gap = 12},
	{.kind = UI_ROW, .children = 1, .flags = UI_CAPTION, .state = offsetof(iw3_status_dialog_block, caption)},
	{.kind = UI_BUTTON,
     .id = IW3_STATUS_ID_CAPTION_CLOSE,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .state = offsetof(iw3_status_dialog_block, caption_close)},
	{.kind = UI_ROW, .children = 2, .gap = 10, .align = UI_ALIGN_CENTRE},
	{.kind = UI_ICON,
     .id = IW3_STATUS_ID_ICON,
     .width = 24,
     .height = 24,
     .state = offsetof(iw3_status_dialog_block, icon)},
	{.kind = UI_LABEL,
     .id = IW3_STATUS_ID_TEXT,
     .grow = 1,
     .state = offsetof(iw3_status_dialog_block, text),
     .buffer = offsetof(iw3_status_dialog_block, text_buf),
     .capacity = (uint32_t)sizeof(((iw3_status_dialog_block*)0)->text_buf),
     .flags = UI_WRAP},
	{.kind = UI_PROGRESS,
     .id = IW3_STATUS_ID_PROGRESS,
     .height = 8,
     .state = offsetof(iw3_status_dialog_block, progress),
     .max = 1000.0},
	{.kind = UI_ROW, .children = 1, .align = UI_JUSTIFY_CENTRE},
	{.kind = UI_BUTTON,
     .id = IW3_STATUS_ID_CANCEL,
     .min_width = 88,
     .state = offsetof(iw3_status_dialog_block, cancel_btn),
     .buffer = offsetof(iw3_status_dialog_block, cancel_buf),
     .capacity = (uint32_t)sizeof(((iw3_status_dialog_block*)0)->cancel_buf),
     .flags = UI_CANCEL},
};

static const ui_view generic_view = {
	.def = iw3_generic_dialog_def,
	.count = (uint32_t)(sizeof iw3_generic_dialog_def / sizeof iw3_generic_dialog_def[0]),
	.size = (uint32_t)sizeof(iw3_generic_dialog_block),
	.name = DD_STR("dialog"),
};

static const ui_view status_view = {
	.def = iw3_status_dialog_def,
	.count = (uint32_t)(sizeof iw3_status_dialog_def / sizeof iw3_status_dialog_def[0]),
	.size = (uint32_t)sizeof(iw3_status_dialog_block),
	.name = DD_STR("status_dialog"),
};

/* ---- Module state -------------------------------------------------------------------------------------------- */

typedef struct iw3_tracked_dialog
{
	ui_view* view;
	bool shows_work;
} iw3_tracked_dialog;

typedef struct iw3_dialog_state
{
	iw3_generic_dialog_block generic;
	bool generic_open;
	bool generic_answered;
	bool generic_shows_work;
	draw_textures* about_textures;
	uint32_t generic_result;
	uint32_t generic_buttons[4];
	uint32_t generic_button_count;
	uint32_t generic_default_button;
	iw3_dialog_fn* generic_fn;
	void* generic_ctx;
	iw3_dialog_extra_row extras[IW3_DIALOG_EXTRA_MAX];
	iw3_preview_strip extra_previews[IW3_DIALOG_EXTRA_MAX];
	size_t extra_count;

	iw3_status_dialog_block status;
	bool status_open;
	bool status_can_cancel;
	bool status_cancelled;
	iw3_dialog_fn* status_fn;
	void* status_ctx;

	iw3_tracked_dialog stack[IW3_DIALOG_STACK_MAX];
	size_t stack_count;
} iw3_dialog_state;

static iw3_dialog_state state;

/* ---- Helpers ------------------------------------------------------------------------------------------------- */

static dd_string default_button_word(uint32_t button)
{
	switch ((iw3_dialog_button)button)
	{
	case IW3_DIALOG_OK: return iw3_cs("OK");
	case IW3_DIALOG_CANCEL: return iw3_cs("Cancel");
	case IW3_DIALOG_YES: return iw3_cs("Yes");
	case IW3_DIALOG_NO: return iw3_cs("No");
	case IW3_DIALOG_RETRY: return iw3_cs("Retry");
	case IW3_DIALOG_CUSTOM1:
	case IW3_DIALOG_CUSTOM2:
	case IW3_DIALOG_CUSTOM3: return iw3_cs("");
	}
	return iw3_cs("");
}

static dd_string strip_mnemonic(dd_string in, dd_slice_u8 scratch)
{
	size_t w = 0;
	for (size_t i = 0; i < in.len && w + 1 < scratch.len; ++i)
	{
		if (in.p[i] == '&')
		{
			if (i + 1 < in.len && in.p[i + 1] == '&')
			{
				scratch.p[w++] = '&';
				++i;
			}
			continue;
		}
		scratch.p[w++] = in.p[i];
	}
	if (scratch.len > 0)
	{
		scratch.p[w] = 0;
	}
	return (dd_string){scratch.p, w};
}

static bool words_match(dd_string a, dd_string b)
{
	uint8_t buf_a[IW3_NAME_CAP];
	uint8_t buf_b[IW3_NAME_CAP];
	const dd_string sa = strip_mnemonic(a, dd_slice_of(buf_a, sizeof buf_a));
	const dd_string sb = strip_mnemonic(b, dd_slice_of(buf_b, sizeof buf_b));
	return txt_icmp(sa, sb) == 0;
}

static size_t calc_form_data_size(const ui_form_field* fields, uint32_t count)
{
	size_t max_end = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		size_t field_size = fields[i].size;
		if (field_size == 0)
		{
			field_size = sizeof(double);
		}
		const size_t end = (size_t)fields[i].at + field_size;
		if (end > max_end)
		{
			max_end = end;
		}
	}
	return max_end > 0 ? max_end : sizeof(double);
}

static void stack_push(ui_view* view, bool shows_work)
{
	iw3_dialog_untrack(view);
	if (state.stack_count < IW3_DIALOG_STACK_MAX)
	{
		state.stack[state.stack_count].view = view;
		state.stack[state.stack_count].shows_work = shows_work;
		state.stack_count += 1;
	}
}

static void stack_remove(ui_view* view)
{
	for (size_t i = 0; i < state.stack_count; ++i)
	{
		if (state.stack[i].view == view)
		{
			for (size_t j = i + 1; j < state.stack_count; ++j)
			{
				state.stack[j - 1] = state.stack[j];
			}
			state.stack_count -= 1;
			return;
		}
	}
}

void iw3_preview_strip_publish(iw3_preview_strip* strip, draw_textures* table)
{
	if (table != NULL && strip->count != 0)
	{
		strip->table = table;
		for (size_t i = 0; i < strip->count; ++i)
		{
			if (strip->images[i] != NULL)
			{
				const dd_status status = draw_textures_borrow(table, iw3_image_view(strip->images[i]), &strip->refs[i]);
				if (status != DD_OK)
				{
					iw3_log_once(iw3_cs("dialog preview"), dd_status_name(status));
				}
			}
		}
	}
}

void iw3_preview_strip_clear(iw3_preview_strip* strip)
{
	for (size_t i = 0; i < strip->count; ++i)
	{
		if (strip->table != NULL)
		{
			draw_textures_remove(strip->table, strip->refs[i]);
		}
		iw3_image_release(strip->images[i]);
	}
	*strip = (iw3_preview_strip){0};
}

void iw3_preview_strip_draw(const iw3_preview_strip* strip, size_t at, draw_recorder* rec, ld_rect box)
{
	const draw_texture_ref ref = strip->refs[at];
	const dd_image_view* image = strip->table != NULL ? draw_textures_get(strip->table, ref) : NULL;
	if (image != NULL)
	{
		const ld_rect fitted = iw3_fit_centered((ld_size){image->width, image->height}, box);
		draw_list_image(rec, ref, fitted, (ld_rect){0}, 0, 1.0f, DRAW_SAMPLER_BILINEAR);
	}
}

static void clear_extra_previews(void)
{
	for (size_t i = 0; i < state.extra_count; ++i)
	{
		iw3_preview_strip_clear(&state.extra_previews[i]);
	}
	state.extra_count = 0;
}

static void clear_about_logo(void)
{
	if (state.about_textures != NULL)
	{
		draw_textures_remove(state.about_textures, state.generic.about_logo.texture);
		state.generic.about_logo.texture = (draw_texture_ref){0};
		state.about_textures = NULL;
	}
}

static float calc_extra_canvas_height(void)
{
	float total = 0.0f;
	for (size_t i = 0; i < state.extra_count; ++i)
	{
		switch (state.extras[i].kind)
		{
		case IW3_DIALOG_EXTRA_NONE: break;
		case IW3_DIALOG_EXTRA_BEFORE_AFTER: total += 180.0f; break;
		case IW3_DIALOG_EXTRA_THUMBNAILS: total += 76.0f; break;
		case IW3_DIALOG_EXTRA_WORD_CHIPS: total += 64.0f; break;
		case IW3_DIALOG_EXTRA_NUM_PAIR: total += 32.0f; break;
		case IW3_DIALOG_EXTRA_WALLPAPER: total += 160.0f; break;
		}
	}
	return total;
}

static void paint_extra_canvas(const ui_paint_event* p)
{
	const float s = p->scale > 0.0f ? p->scale : 1.0f;
	const ui_theme* theme = iw3_theme_current();
	const int32_t radius = (int32_t)(4.0f * s);

	draw_list_fill_rounded_rect(p->rec, p->pixels, radius, ui_color_draw(theme->panel));

	float y = (float)p->pixels.top + 6.0f * s;
	for (size_t i = 0; i < state.extra_count; ++i)
	{
		const iw3_dialog_extra_row* row = &state.extras[i];
		switch (row->kind)
		{
		case IW3_DIALOG_EXTRA_NONE: break;
		case IW3_DIALOG_EXTRA_BEFORE_AFTER:
		{
			const int32_t w = p->pixels.right - p->pixels.left;
			const int32_t half = w / 2;
			const int32_t top = (int32_t)y;
			const int32_t row_h = (int32_t)(170.0f * s);
			const ld_rect left_r = {p->pixels.left + (int32_t)(8.0f * s), top,
			                        p->pixels.left + half - (int32_t)(4.0f * s), top + row_h};
			const ld_rect right_r = {p->pixels.left + half + (int32_t)(4.0f * s), top,
			                         p->pixels.right - (int32_t)(8.0f * s), top + row_h};
			const draw_color raised = ui_color_draw(theme->raised);
			draw_list_fill_rounded_rect(p->rec, left_r, radius, raised);
			draw_list_fill_rounded_rect(p->rec, right_r, radius, raised);
			y += 180.0f * s;
			break;
		}
		case IW3_DIALOG_EXTRA_THUMBNAILS:
		{
			const iw3_preview_strip* strip = &state.extra_previews[i];
			const size_t n = strip->count;
			const int32_t thumb_s = (int32_t)(64.0f * s);
			const int32_t gap = (int32_t)(6.0f * s);
			int32_t x = p->pixels.left + (int32_t)(8.0f * s);
			const int32_t top = (int32_t)y;
			for (size_t t = 0; t < n; ++t)
			{
				const ld_rect box = {x, top, x + thumb_s, top + thumb_s};
				draw_list_fill_rounded_rect(p->rec, box, radius, ui_color_draw(theme->raised));
				iw3_preview_strip_draw(strip, t, p->rec, box);
				x += thumb_s + gap;
			}
			if (row->data.thumbnails.total_count > n)
			{
				draw_list_fill_rounded_rect(p->rec, (ld_rect){x, top, x + thumb_s, top + thumb_s}, radius,
				                            ui_color_draw(theme->badge));
			}
			y += 76.0f * s;
			break;
		}
		case IW3_DIALOG_EXTRA_WORD_CHIPS:
		{
			int32_t x = p->pixels.left + (int32_t)(8.0f * s);
			const int32_t top = (int32_t)y;
			const int32_t chip_h = (int32_t)(24.0f * s);
			for (size_t w = 0; w < row->data.word_chips.words.len; ++w)
			{
				const dd_string word = row->data.word_chips.words.p[w];
				const int32_t chip_w = (int32_t)((float)word.len * 8.0f * s + 16.0f * s);
				if (x + chip_w > p->pixels.right - (int32_t)(8.0f * s))
				{
					break;
				}
				const bool checked = row->data.word_chips.is_checked != NULL &&
				                     row->data.word_chips.is_checked(row->data.word_chips.ctx, word);
				draw_list_fill_rounded_rect(p->rec, (ld_rect){x, top, x + chip_w, top + chip_h}, radius,
				                            ui_color_draw(checked ? theme->accent : theme->button));
				x += chip_w + (int32_t)(6.0f * s);
			}
			y += 64.0f * s;
			break;
		}
		case IW3_DIALOG_EXTRA_NUM_PAIR: y += 32.0f * s; break;
		case IW3_DIALOG_EXTRA_WALLPAPER:
		{
			draw_list_fill_rounded_rect(p->rec,
			                            (ld_rect){p->pixels.left + (int32_t)(8.0f * s), (int32_t)y,
			                                      p->pixels.right - (int32_t)(8.0f * s), (int32_t)(y + 148.0f * s)},
			                            radius, ui_color_draw(theme->raised));
			y += 160.0f * s;
			break;
		}
		}
	}
}

/* ---- Callbacks ----------------------------------------------------------------------------------------------- */

static uint32_t generic_dialog_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;

	switch (e->type)
	{
	case UI_EV_PRESS:
	{
		if (e->id == IW3_DLG_ID_CAPTION_CLOSE)
		{
			ui_view_close(view);
			return UI_DONE;
		}
		if (e->id == IW3_DLG_ID_CAPTION_ACK || (e->id >= IW3_DLG_ID_BTN_0 && e->id <= IW3_DLG_ID_BTN_3))
		{
			const uint32_t idx = e->id == IW3_DLG_ID_CAPTION_ACK ? 0 : e->id - IW3_DLG_ID_BTN_0;
			if (idx < state.generic_button_count)
			{
				state.generic_result = state.generic_buttons[idx];
				state.generic_answered = true;
				ui_view_close(view);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;
	}
	case UI_EV_KEY:
	{
		if (e->in.input.kind == UI_IN_KEY_DOWN)
		{
			if (e->in.input.key == UI_KEY_ENTER && state.generic_default_button != 0)
			{
				state.generic_result = state.generic_default_button;
				state.generic_answered = true;
				ui_view_close(view);
				return UI_DONE;
			}
			if (e->in.input.key == UI_KEY_ESCAPE)
			{
				/* Button positions do not determine which actions cancel. */
				state.generic_result = IW3_DIALOG_CANCEL;
				state.generic_answered = true;
				ui_view_close(view);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;
	}
	case UI_EV_PAINT:
		if (e->id == IW3_DLG_ID_EXTRA_CANVAS)
		{
			paint_extra_canvas(&e->in.paint);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_CLOSED:
	{
		if (ui_view_shown(view))
		{
			/* The replaced showing's deferred close may arrive after the block has been shown again. */
			return UI_DONE;
		}
		iw3_dialog_fn* const fn = state.generic_fn;
		void* const ctx = state.generic_ctx;
		const uint32_t result = state.generic_answered ? state.generic_result : (uint32_t)IW3_DIALOG_CANCEL;
		stack_remove(view);
		state.generic_open = false;
		state.generic_answered = false;
		state.generic_shows_work = false;
		state.generic_fn = NULL;
		state.generic_ctx = NULL;
		clear_extra_previews();
		clear_about_logo();
		if (fn != NULL)
		{
			fn(ctx, result);
		}
		return UI_DONE;
	}
	default: return UI_DEFAULT;
	}
}

static uint32_t status_dialog_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;

	switch (e->type)
	{
	case UI_EV_PRESS:
		if (e->id == IW3_STATUS_ID_CAPTION_CLOSE)
		{
			ui_view_close(view);
			return UI_DONE;
		}
		if (e->id == IW3_STATUS_ID_CANCEL && state.status_can_cancel)
		{
			state.status_cancelled = true;
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_KEY:
		if (e->in.input.kind == UI_IN_KEY_DOWN && e->in.input.key == UI_KEY_ESCAPE && state.status_can_cancel)
		{
			state.status_cancelled = true;
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_CLOSED:
	{
		iw3_dialog_fn* const fn = state.status_fn;
		void* const ctx = state.status_ctx;
		const bool cancelled = state.status_cancelled;
		stack_remove(view);
		state.status_open = false;
		state.status_cancelled = false;
		state.status_fn = NULL;
		state.status_ctx = NULL;
		if (cancelled && fn != NULL)
		{
			fn(ctx, IW3_DIALOG_CANCEL);
		}
		return UI_DONE;
	}
	default: return UI_DEFAULT;
	}
}

/* ---- Public API ---------------------------------------------------------------------------------------------- */

dd_status iw3_dialog_show_ex(ui_window* w, const iw3_dialog_spec* spec, iw3_dialog_extra_list extras,
                             draw_textures* table, iw3_dialog_fn* fn, void* ctx)
{
	if (spec == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}

	if (w == NULL)
	{
		return DD_NOT_FOUND;
	}

	if (state.generic_open)
	{
		iw3_dialog_fn* const prev_fn = state.generic_fn;
		void* const prev_ctx = state.generic_ctx;
		state.generic_fn = NULL;
		state.generic_ctx = NULL;
		state.generic_open = false;
		stack_remove(&state.generic.view);
		clear_extra_previews();
		clear_about_logo();
		ui_view_close(&state.generic.view);
		if (prev_fn != NULL)
		{
			prev_fn(prev_ctx, IW3_DIALOG_CANCEL);
			if (state.generic_open)
			{
				return DD_REFUSED;
			}
		}
	}

	memset(&state.generic, 0, sizeof state.generic);
	state.generic.view = generic_view;

	state.generic.icon.icon = spec->icon;
	iw3_text_copy(dd_slice_of(state.generic.title_buf, sizeof state.generic.title_buf), spec->title);
	iw3_text_copy(dd_slice_of(state.generic.text_buf, sizeof state.generic.text_buf), spec->text);

	state.generic_button_count = 0;
	for (uint32_t i = 0; i < 4; ++i)
	{
		if (spec->buttons[i] == 0)
		{
			break;
		}
		state.generic_buttons[i] = spec->buttons[i];
		const dd_string word = spec->button_text[i].len > 0 ? spec->button_text[i]
		                                                    : default_button_word(spec->buttons[i]);
		iw3_text_copy(dd_slice_of(state.generic.btn_buf[i], sizeof state.generic.btn_buf[i]), word);
		state.generic_button_count += 1;
	}
	if (state.generic_button_count == 0)
	{
		state.generic_buttons[0] = IW3_DIALOG_OK;
		iw3_text_copy(dd_slice_of(state.generic.btn_buf[0], sizeof state.generic.btn_buf[0]), iw3_cs("OK"));
		state.generic_button_count = 1;
	}

	const bool move_close = dd_string_eq(iw3_cs(state.generic.btn_buf[0]), iw3_cs("Close"));

	state.generic_default_button = spec->default_button != 0 ? spec->default_button : state.generic_buttons[0];
	state.generic_shows_work = spec->shows_work;
	state.generic_answered = false;
	state.generic_result = IW3_DIALOG_CANCEL;
	state.generic_fn = fn;
	state.generic_ctx = ctx;

	state.extra_count = extras.len > IW3_DIALOG_EXTRA_MAX ? IW3_DIALOG_EXTRA_MAX : extras.len;
	for (size_t i = 0; i < state.extra_count; ++i)
	{
		state.extras[i] = extras.p[i];
	}

	const bool about = spec->about_version.len > 0;
	if (about)
	{
		iw3_text_copy(dd_slice_of(state.generic.about_version_buf, sizeof state.generic.about_version_buf),
		              spec->about_version);
		if (table != NULL && spec->about_logo.width != 0 && spec->about_logo.height != 0)
		{
			const dd_status logo_status = draw_textures_put(table, spec->about_logo, &state.generic.about_logo.texture);
			if (logo_status == DD_OK)
			{
				state.about_textures = table;
				state.generic.about_logo.size = (ld_size){spec->about_logo.width, spec->about_logo.height};
			}
			else
			{
				iw3_log(iw3_cs("About icon"), dd_status_name(logo_status));
			}
		}
	}

	const bool has_form = !about && spec->form_fields != NULL && spec->form_field_count > 0;
	const float form_height = has_form ? (240.0f + (float)spec->form_field_count * 52.0f) : 0.0f;
	const ui_dialog_desc desc = {
		.title = spec->title,
		.size = {spec->width > 0.0f ? spec->width : (has_form ? 520.0f : 420.0f),
	             form_height > 640.0f ? 640.0f : form_height},
		.flags = UI_DIALOG_MODAL | UI_DIALOG_DRAWN_CAPTION,
	};

	const dd_status st = ui_dialog_show(w, &state.generic.view, generic_dialog_fn, NULL, &desc);
	if (st != DD_OK)
	{
		state.generic_fn = NULL;
		state.generic_ctx = NULL;
		state.extra_count = 0;
		clear_about_logo();
		return st;
	}

	state.generic_open = true;
	stack_push(&state.generic.view, spec->shows_work);

	for (size_t i = 0; i < state.extra_count; ++i)
	{
		iw3_dialog_extra_row* row = &state.extras[i];
		if (row->kind == IW3_DIALOG_EXTRA_THUMBNAILS)
		{
			iw3_preview_strip* strip = &state.extra_previews[i];
			strip->count = row->data.thumbnails.image_count > IW3_PREVIEW_STRIP_MAX ? IW3_PREVIEW_STRIP_MAX
			                                                                        : row->data.thumbnails.image_count;
			if (row->data.thumbnails.images != NULL)
			{
				for (size_t j = 0; j < strip->count; ++j)
				{
					strip->images[j] = iw3_image_retain(row->data.thumbnails.images[j]);
				}
			}
			row->data.thumbnails.images = NULL;
			iw3_preview_strip_publish(strip, table);
		}
	}

	const bool has_bottom_buttons = !move_close || state.generic_button_count > 1 || about;
	ui_show(&state.generic.view, IW3_DLG_ID_CAPTION_CLOSE, !move_close);
	ui_show(&state.generic.view, IW3_DLG_ID_CAPTION_ACK, move_close);
	ui_show(&state.generic.view, IW3_DLG_ID_HEADER, !about);
	ui_show(&state.generic.view, IW3_DLG_ID_ABOUT_HEADER, about);
	ui_show(&state.generic.view, IW3_DLG_ID_ABOUT_LOGO, state.about_textures != NULL);
	ui_show(&state.generic.view, IW3_DLG_ID_ABOUT_INFO, about);
	ui_show(&state.generic.view, IW3_DLG_ID_ABOUT_LINKS, about);
	ui_show(&state.generic.view, IW3_DLG_ID_ICON, !about && spec->icon != 0);
	ui_show(&state.generic.view, IW3_DLG_ID_TEXT, spec->text.len > 0);
	ui_show(&state.generic.view, IW3_DLG_ID_FORM, has_form);
	ui_show(&state.generic.view, IW3_DLG_ID_EXTRA_CANVAS, !about && state.extra_count > 0);
	ui_show(&state.generic.view, IW3_DLG_ID_BOTTOM_SEP, has_bottom_buttons);

	if (!about && state.extra_count > 0)
	{
		state.generic.extra_canvas.wants = UI_CANVAS_POINTER;
		(void)calc_extra_canvas_height();
		ui_update(&state.generic.view, IW3_DLG_ID_EXTRA_CANVAS);
	}

	bool focus_input = false;
	if (has_form && spec->form_struct != NULL)
	{
		const size_t data_size = calc_form_data_size(spec->form_fields, spec->form_field_count);
		const ui_form form = {
			.fields = spec->form_fields,
			.field_count = spec->form_field_count,
			.generation = 1,
			.data = dd_slice_of(spec->form_struct, data_size),
		};
		const dd_status bind_st = ui_bind_form(&state.generic.view, IW3_DLG_ID_FORM, form);
		if (bind_st != DD_OK)
		{
			iw3_log(iw3_cs("dialog form binding"), dd_status_name(bind_st));
		}
		else
		{
			for (uint32_t i = 0; i < form.field_count; ++i)
			{
				const ui_form_field* field = &form.fields[i];
				if (field->type == UI_TYPE_CHARS && (field->flags & (UI_FORM_DISABLED | UI_FORM_READ_ONLY)) == 0)
				{
					state.generic.form.focus = i + 1;
					focus_input = true;
					break;
				}
			}
		}
	}

	uint32_t primary = move_close ? IW3_DLG_ID_CAPTION_ACK : IW3_DLG_ID_BTN_0;
	for (uint32_t i = 0; i < 4; ++i)
	{
		const bool show_btn = i < state.generic_button_count && (i != 0 || !move_close) && (!about || i < 3);
		if (show_btn && state.generic_buttons[i] == state.generic_default_button)
		{
			state.generic.btn[i].control.flags |= UI_PRIMARY;
			primary = IW3_DLG_ID_BTN_0 + i;
		}
		else
		{
			state.generic.btn[i].control.flags &= ~(uint32_t)UI_PRIMARY;
		}
		ui_show(&state.generic.view, IW3_DLG_ID_BTN_0 + i, show_btn);
	}
	if (primary != IW3_DLG_ID_CAPTION_ACK)
	{
		state.generic.caption_ack.control.flags &= ~(uint32_t)UI_PRIMARY;
	}
	ui_update_view(&state.generic.view);
	(void)ui_focus(&state.generic.view, focus_input ? IW3_DLG_ID_FORM : primary);
	return DD_OK;
}

dd_status iw3_dialog_show(const iw3_dialog_spec* spec, iw3_dialog_fn* fn, void* ctx)
{
	return iw3_dialog_show_ex(iw3_frame_window(), spec, (iw3_dialog_extra_list){0}, NULL, fn, ctx);
}

dd_status iw3_dialog_message(uint32_t icon, dd_string title, dd_string text, iw3_dialog_fn* fn, void* ctx)
{
	const iw3_dialog_spec spec = {
		.title = title,
		.icon = icon,
		.text = text,
		.buttons = {IW3_DIALOG_OK, 0, 0, 0},
		.button_text = {iw3_cs("Close")},
		.default_button = IW3_DIALOG_OK,
		.width = 420.0f,
	};
	return iw3_dialog_show(&spec, fn, ctx);
}

dd_status iw3_dialog_confirm(uint32_t icon, dd_string title, dd_string text, dd_string ok_text, iw3_dialog_fn* fn,
                             void* ctx)
{
	const iw3_dialog_spec spec = {
		.title = title,
		.icon = icon,
		.text = text,
		.buttons = {IW3_DIALOG_OK, IW3_DIALOG_CANCEL, 0, 0},
		.button_text = {ok_text.len > 0 ? ok_text : iw3_cs("OK"), iw3_cs("Cancel")},
		.default_button = IW3_DIALOG_OK,
		.width = 420.0f,
	};
	return iw3_dialog_show(&spec, fn, ctx);
}

dd_status iw3_dialog_status_show(uint32_t icon, dd_string text, bool can_cancel, iw3_dialog_fn* on_cancel, void* ctx)
{
	ui_window* const w = iw3_frame_window();
	if (w == NULL)
	{
		return DD_NOT_FOUND;
	}

	if (state.status_open)
	{
		state.status_fn = NULL;
		state.status_ctx = NULL;
		state.status_open = false;
		stack_remove(&state.status.view);
		ui_view_close(&state.status.view);
	}

	memset(&state.status, 0, sizeof state.status);
	state.status.view = status_view;

	state.status.icon.icon = icon;
	iw3_text_copy(dd_slice_of(state.status.text_buf, sizeof state.status.text_buf), text);
	state.status.progress.indeterminate = 1;
	iw3_text_copy(dd_slice_of(state.status.cancel_buf, sizeof state.status.cancel_buf), iw3_cs("Cancel"));

	state.status_can_cancel = can_cancel;
	state.status_cancelled = false;
	state.status_fn = on_cancel;
	state.status_ctx = ctx;

	const ui_dialog_desc desc = {
		.title = text,
		.size = {380.0f, 0.0f},
		.flags = UI_DIALOG_MODAL | UI_DIALOG_DRAWN_CAPTION,
	};

	const dd_status st = ui_dialog_show(w, &state.status.view, status_dialog_fn, NULL, &desc);
	if (st != DD_OK)
	{
		state.status_fn = NULL;
		state.status_ctx = NULL;
		return st;
	}

	state.status_open = true;
	stack_push(&state.status.view, true);

	ui_show(&state.status.view, IW3_STATUS_ID_ICON, icon != 0);
	ui_show(&state.status.view, IW3_STATUS_ID_CANCEL, can_cancel);
	ui_update_view(&state.status.view);
	(void)ui_focus(&state.status.view, can_cancel ? IW3_STATUS_ID_CANCEL : IW3_STATUS_ID_CAPTION_CLOSE);
	return DD_OK;
}

void iw3_dialog_status_update(dd_string text, int64_t done, int64_t total)
{
	if (!state.status_open)
	{
		return;
	}
	if (text.len > 0)
	{
		iw3_text_copy(dd_slice_of(state.status.text_buf, sizeof state.status.text_buf), text);
		ui_update(&state.status.view, IW3_STATUS_ID_TEXT);
	}
	if (total > 0)
	{
		state.status.progress.indeterminate = 0;
		const int64_t clamped = done < 0 ? 0 : (done > total ? total : done);
		state.status.progress.value = (double)((clamped * 1000) / total);
	}
	else
	{
		state.status.progress.indeterminate = 1;
		state.status.progress.value = 0.0;
	}
	ui_update(&state.status.view, IW3_STATUS_ID_PROGRESS);
}

void iw3_dialog_status_close(void)
{
	if (!state.status_open)
	{
		return;
	}
	state.status_fn = NULL;
	state.status_ctx = NULL;
	state.status_cancelled = false;
	state.status_open = false;
	stack_remove(&state.status.view);
	ui_view_close(&state.status.view);
}

/* ---- Agent and inspection helpers ---------------------------------------------------------------------------- */

bool iw3_dialog_is_open(void)
{
	return state.stack_count > 0;
}

ui_view* iw3_dialog_current(void)
{
	if (state.stack_count == 0)
	{
		return NULL;
	}
	return state.stack[state.stack_count - 1].view;
}

bool iw3_dialog_shows_work(void)
{
	if (state.stack_count == 0)
	{
		return false;
	}
	return state.stack[state.stack_count - 1].shows_work;
}

dd_string iw3_dialog_title(void)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == &state.generic.view && state.generic_open)
	{
		return iw3_text_of(dd_view_of(state.generic.title_buf, sizeof state.generic.title_buf));
	}
	if (cur == &state.status.view && state.status_open)
	{
		return iw3_text_of(dd_view_of(state.status.text_buf, sizeof state.status.text_buf));
	}
	return iw3_cs("");
}

dd_string iw3_dialog_text(void)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == &state.generic.view && state.generic_open)
	{
		return iw3_text_of(dd_view_of(state.generic.text_buf, sizeof state.generic.text_buf));
	}
	if (cur == &state.status.view && state.status_open)
	{
		return iw3_text_of(dd_view_of(state.status.text_buf, sizeof state.status.text_buf));
	}
	return iw3_cs("");
}

uint32_t iw3_dialog_button_count(void)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == &state.generic.view && state.generic_open)
	{
		return state.generic_button_count;
	}
	if (cur == &state.status.view && state.status_open)
	{
		return state.status_can_cancel ? 1u : 0u;
	}
	return 0;
}

dd_string iw3_dialog_button_text(uint32_t index)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == &state.generic.view && state.generic_open && index < state.generic_button_count)
	{
		return iw3_text_of(dd_view_of(state.generic.btn_buf[index], sizeof state.generic.btn_buf[index]));
	}
	if (cur == &state.status.view && state.status_open && state.status_can_cancel && index == 0)
	{
		return iw3_text_of(dd_view_of(state.status.cancel_buf, sizeof state.status.cancel_buf));
	}
	return iw3_cs("");
}

dd_status iw3_dialog_press_button(dd_string word)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == NULL)
	{
		return DD_NOT_FOUND;
	}

	if (cur == &state.generic.view && state.generic_open)
	{
		for (uint32_t i = 0; i < state.generic_button_count; ++i)
		{
			const dd_string btn_text = iw3_text_of(
				dd_view_of(state.generic.btn_buf[i], sizeof state.generic.btn_buf[i]));
			const dd_string std_text = default_button_word(state.generic_buttons[i]);
			if (words_match(btn_text, word) || (std_text.len > 0 && words_match(std_text, word)))
			{
				state.generic_result = state.generic_buttons[i];
				state.generic_answered = true;
				ui_view_close(cur);
				return DD_OK;
			}
		}
		return DD_NOT_FOUND;
	}

	if (cur == &state.status.view && state.status_open && state.status_can_cancel)
	{
		const dd_string cancel_text = iw3_text_of(dd_view_of(state.status.cancel_buf, sizeof state.status.cancel_buf));
		if (words_match(cancel_text, word) || words_match(iw3_cs("Cancel"), word))
		{
			state.status_cancelled = true;
			ui_view_close(cur);
			return DD_OK;
		}
		return DD_NOT_FOUND;
	}

	return DD_NOT_FOUND;
}

dd_status iw3_dialog_press_default(void)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == &state.generic.view && state.generic_open)
	{
		state.generic_result = state.generic_default_button;
		state.generic_answered = true;
		ui_view_close(cur);
		return DD_OK;
	}
	return DD_NOT_FOUND;
}

dd_status iw3_dialog_press_cancel(void)
{
	ui_view* const cur = iw3_dialog_current();
	if (cur == &state.generic.view && state.generic_open)
	{
		state.generic_result = IW3_DIALOG_CANCEL;
		state.generic_answered = true;
		ui_view_close(cur);
		return DD_OK;
	}
	if (cur == &state.status.view && state.status_open && state.status_can_cancel)
	{
		state.status_cancelled = true;
		ui_view_close(cur);
		return DD_OK;
	}
	return DD_NOT_FOUND;
}

void iw3_dialog_track(ui_view* view, bool shows_work)
{
	if (view != NULL)
	{
		stack_push(view, shows_work);
	}
}

void iw3_dialog_untrack(ui_view* view)
{
	if (view != NULL)
	{
		stack_remove(view);
	}
}

void iw3_dialog_test_views(iw3_dialog_test_view_fn* visit, void* ctx)
{
	visit(ctx, &state.generic.view, &generic_view);
	visit(ctx, &state.status.view, &status_view);
}

void iw3_dialog_reset(void)
{
	if (state.generic_open)
	{
		state.generic_fn = NULL;
		state.generic_ctx = NULL;
		state.generic_open = false;
		clear_extra_previews();
		clear_about_logo();
		ui_view_close(&state.generic.view);
	}
	if (state.status_open)
	{
		state.status_fn = NULL;
		state.status_ctx = NULL;
		state.status_open = false;
		ui_view_close(&state.status.view);
	}
	memset(&state, 0, sizeof state);
}
