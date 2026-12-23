// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements the left-edge icon-only mode bar, places, and pinned folder shortcuts view (ModeBar.cpp).

#include "view_mode_bar.h"

#include "app.h"
#include "app_commands.h"
#include "app_icons.h"
#include "app_theme.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/ui/controls.h"

#include <stdio.h>
#include <string.h>

enum
{
	ID_MODE_COL = 1,
	ID_MODE_REPEAT,
	ID_MODE_BUTTON,
	ID_MODE_SEP,
	ID_SHORTCUT_REPEAT,
	ID_SHORTCUT_BUTTON,
	ID_SHORTCUT_OVERFLOW,
	ID_MODE_SPACER,
	ID_FOOTER_SEP,
	ID_FOOTER_REPEAT,
	ID_FOOTER_BUTTON,
	ID_SELECTION,

	MODE_SEPARATOR_HEIGHT = 11,
	FOOTER_SEPARATOR_HEIGHT = 7,

	IW3_MODE_MENU_OVERFLOW = IW3_MENU_MODE_OVERFLOW,
	IW3_MODE_MENU_CONTEXT = IW3_MENU_MODE_CONTEXT,
	IW3_MODE_CMD_SHORTCUT_BASE = 1000,
	IW3_MODE_CMD_REMOVE = 2000
};

typedef struct iw3_mode_bar_item
{
	iw3_mode_button data;
	ui_button_state button;
} iw3_mode_bar_item;

typedef struct iw3_mode_bar_view_state
{
	ui_view view;
	ui_box_state dock;
	ui_canvas_state selection;
	ui_box_state col;
	ui_repeat_state mode_repeat;
	iw3_mode_bar_item modes[IW3_MODE_BAR_MAX_MODES];
	ui_separator_state mode_sep;
	ui_repeat_state shortcut_repeat;
	iw3_mode_bar_item shortcuts[IW3_MODE_BAR_MAX_SHORTCUTS];
	ui_button_state overflow;
	ui_box_state spacer;
	ui_separator_state footer_sep;
	ui_repeat_state footer_repeat;
	iw3_mode_bar_item footer[IW3_MODE_BAR_MAX_FOOTER];
} iw3_mode_bar_view_state;

typedef struct iw3_mode_bar_module_state
{
	size_t mode_count;
	size_t shortcut_count;
	size_t footer_count;
	size_t overflow_index;
	bool has_overflow;
	iw3_mode_button_fn* command_fn;
	void* command_ctx;
	iw3_mode_button_fn* remove_fn;
	void* remove_ctx;
	int32_t context_shortcut_index;
} iw3_mode_bar_module_state;

// clang-format off
static const ui_def mode_bar_def[] = {
	{.kind = UI_DOCK, .children = 2, .width = IW3_MODE_BAR_WIDTH, .flags = UI_PANEL,
	 .state = offsetof(iw3_mode_bar_view_state, dock)},
	{.kind = UI_CANVAS, .id = ID_SELECTION, .dock = UI_FILL, .flags = UI_DECORATIVE,
	 .state = offsetof(iw3_mode_bar_view_state, selection)},
	{.kind = UI_COLUMN, .children = 7, .id = ID_MODE_COL, .dock = UI_OVER, .pad_y = 4, .gap = 2,
	 .align = UI_ALIGN_CENTRE, .state = offsetof(iw3_mode_bar_view_state, col)},
	{.kind = UI_REPEAT, .children = 1, .id = ID_MODE_REPEAT, .gap = 2,
	 .state = offsetof(iw3_mode_bar_view_state, mode_repeat), .extra = offsetof(iw3_mode_bar_view_state, modes),
	 .extra_capacity = (uint32_t)sizeof(((iw3_mode_bar_view_state*)0)->modes), .stride = sizeof(iw3_mode_bar_item),
	 .style = UI_REPEAT_COLUMN},
	{.kind = UI_BUTTON, .id = ID_MODE_BUTTON, .width = 34, .height = IW3_MODE_BAR_BUTTON_HEIGHT,
	 .state = (uint32_t)offsetof(iw3_mode_bar_view_state, modes[0].button), .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS | UI_TOOLTIP},
	{.kind = UI_SEPARATOR, .id = ID_MODE_SEP, .state = offsetof(iw3_mode_bar_view_state, mode_sep),
	 .width = 22, .height = MODE_SEPARATOR_HEIGHT, .flags = UI_HIDDEN},
	{.kind = UI_REPEAT, .children = 1, .id = ID_SHORTCUT_REPEAT, .gap = 2,
	 .state = offsetof(iw3_mode_bar_view_state, shortcut_repeat),
	 .extra = offsetof(iw3_mode_bar_view_state, shortcuts),
	 .extra_capacity = (uint32_t)sizeof(((iw3_mode_bar_view_state*)0)->shortcuts), .stride = sizeof(iw3_mode_bar_item),
	 .style = UI_REPEAT_COLUMN},
	{.kind = UI_BUTTON, .id = ID_SHORTCUT_BUTTON, .width = 34, .height = IW3_MODE_BAR_BUTTON_HEIGHT,
	 .state = (uint32_t)offsetof(iw3_mode_bar_view_state, shortcuts[0].button), .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS | UI_TOOLTIP},
	{.kind = UI_BUTTON, .id = ID_SHORTCUT_OVERFLOW, .width = 34, .height = IW3_MODE_BAR_BUTTON_HEIGHT,
	 .state = offsetof(iw3_mode_bar_view_state, overflow), .icon = IW3_ICON_MORE,
	 .group = IW3_MODE_MENU_OVERFLOW, .style = UI_BUTTON_MENU, .flags = UI_NO_FOCUS | UI_TOOLTIP | UI_HIDDEN | UI_BUTTON_ICON_ONLY},
	{.kind = UI_SPACER, .id = ID_MODE_SPACER, .grow = 1, .state = offsetof(iw3_mode_bar_view_state, spacer)},
	{.kind = UI_SEPARATOR, .id = ID_FOOTER_SEP, .state = offsetof(iw3_mode_bar_view_state, footer_sep),
	 .width = 22, .height = FOOTER_SEPARATOR_HEIGHT, .flags = UI_HIDDEN},
	{.kind = UI_REPEAT, .children = 1, .id = ID_FOOTER_REPEAT, .gap = 2,
	 .state = offsetof(iw3_mode_bar_view_state, footer_repeat), .extra = offsetof(iw3_mode_bar_view_state, footer),
	 .extra_capacity = (uint32_t)sizeof(((iw3_mode_bar_view_state*)0)->footer), .stride = sizeof(iw3_mode_bar_item),
	 .style = UI_REPEAT_COLUMN},
	{.kind = UI_BUTTON, .id = ID_FOOTER_BUTTON, .width = 34, .height = IW3_MODE_BAR_BUTTON_HEIGHT,
	 .state = (uint32_t)offsetof(iw3_mode_bar_view_state, footer[0].button), .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS | UI_TOOLTIP}
};
// clang-format on

static iw3_mode_bar_view_state bar_view = {.view = {.def = mode_bar_def,
                                                    .count = (uint32_t)(sizeof mode_bar_def / sizeof mode_bar_def[0]),
                                                    .size = sizeof bar_view,
                                                    .name = DD_STR("mode_bar")}};

static iw3_mode_bar_module_state state;

uint32_t iw3_mode_bar_glyph_icon(iw3_mode_glyph glyph)
{
	switch (glyph)
	{
	case IW3_MODE_GLYPH_BROWSE: return IW3_ICON_THUMBNAILS;
	case IW3_MODE_GLYPH_FOLDERS: return IW3_ICON_FOLDER_TREE;
	case IW3_MODE_GLYPH_CONVERT: return IW3_ICON_CONVERT;
	case IW3_MODE_GLYPH_RENAME: return IW3_ICON_RENAME;
	case IW3_MODE_GLYPH_EDIT: return IW3_ICON_EDIT;
	case IW3_MODE_GLYPH_FULLSCREEN: return IW3_ICON_FULLSCREEN;
	case IW3_MODE_GLYPH_FOLDER: return IW3_ICON_FOLDER;
	case IW3_MODE_GLYPH_MORE: return IW3_ICON_MORE;
	case IW3_MODE_GLYPH_PICTURES: return IW3_ICON_PHOTOS;
	case IW3_MODE_GLYPH_VIDEOS: return IW3_ICON_VIDEO;
	case IW3_MODE_GLYPH_MUSIC: return IW3_ICON_MUSIC;
	case IW3_MODE_GLYPH_DOCUMENTS: return IW3_ICON_DOCUMENT;
	case IW3_MODE_GLYPH_DESKTOP: return IW3_ICON_DESKTOP;
	case IW3_MODE_GLYPH_DOWNLOADS: return IW3_ICON_DOWNLOAD;
	}
	return IW3_ICON_NONE;
}

static bool is_toggle_glyph(iw3_mode_glyph glyph)
{
	return glyph == IW3_MODE_GLYPH_FOLDERS || glyph == IW3_MODE_GLYPH_FULLSCREEN;
}

static void intern_button_copy(iw3_mode_button* dst, const iw3_mode_button* src)
{
	*dst = *src;
	dst->caption = iw3_intern(src->caption);
	dst->path = iw3_intern(src->path);
	dst->tooltip = iw3_intern(src->tooltip);
	dst->detail = iw3_intern(src->detail);
}

static void sync_item_visuals(iw3_mode_bar_item* items, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		items[i].button.icon = iw3_mode_bar_glyph_icon(items[i].data.glyph);
		items[i].button.checked = items[i].data.checked ? 1u : 0u;
		if (items[i].data.enabled)
		{
			items[i].button.control.flags &= ~(uint32_t)UI_DISABLED;
		}
		else
		{
			items[i].button.control.flags |= UI_DISABLED;
		}
	}
}

static void relayout_bar(void)
{
	const int32_t step = IW3_MODE_BAR_BUTTON_HEIGHT + 2;
	const int32_t pad_y = 4;
	int32_t height = (int32_t)bar_view.view.bounds.height;
	if (height <= 0)
	{
		height = 600;
	}

	int32_t shortcut_bottom = height - pad_y;
	size_t footer_shown = 0;
	if (state.footer_count > 0)
	{
		int32_t total_footer = (int32_t)state.footer_count * step;
		if (height >= total_footer + pad_y * 2)
		{
			footer_shown = state.footer_count;
			shortcut_bottom -= total_footer + FOOTER_SEPARATOR_HEIGHT + 2;
		}
	}

	int32_t y = pad_y;
	size_t modes_shown = 0;
	for (size_t i = 0; i < state.mode_count; ++i)
	{
		if (y + step > shortcut_bottom)
		{
			break;
		}
		modes_shown++;
		y += step;
	}

	bool show_mode_sep = state.shortcut_count > 0 && modes_shown > 0;
	if (show_mode_sep)
	{
		y += MODE_SEPARATOR_HEIGHT + 2;
	}

	size_t shortcuts_shown = 0;
	state.overflow_index = state.shortcut_count;
	state.has_overflow = false;
	if (state.shortcut_count > 0)
	{
		int32_t available = shortcut_bottom - y;
		size_t capacity = available > 0 ? (size_t)(available / step) : 0;
		if (state.shortcut_count <= capacity)
		{
			shortcuts_shown = state.shortcut_count;
			state.overflow_index = state.shortcut_count;
		}
		else if (capacity >= 1)
		{
			shortcuts_shown = capacity - 1;
			state.overflow_index = shortcuts_shown;
			state.has_overflow = true;
		}
		else
		{
			shortcuts_shown = 0;
			state.overflow_index = 0;
			state.has_overflow = state.shortcut_count > 0;
		}
	}

	bar_view.mode_repeat.count = (uint32_t)modes_shown;
	bar_view.shortcut_repeat.count = (uint32_t)shortcuts_shown;
	bar_view.footer_repeat.count = (uint32_t)footer_shown;

	sync_item_visuals(bar_view.modes, state.mode_count);
	sync_item_visuals(bar_view.shortcuts, state.shortcut_count);
	sync_item_visuals(bar_view.footer, state.footer_count);

	if (ui_view_shown(&bar_view.view))
	{
		ui_show(&bar_view.view, ID_MODE_SEP, show_mode_sep);
		ui_show(&bar_view.view, ID_SHORTCUT_OVERFLOW, state.has_overflow);
		ui_show(&bar_view.view, ID_FOOTER_SEP, footer_shown > 0);
		ui_update_view(&bar_view.view);
	}
}

static dd_string escape_mnemonic_text(dd_string text, dd_slice_u8 storage)
{
	size_t out_len = 0;
	for (size_t i = 0; i < text.len && out_len + 1 < storage.len; ++i)
	{
		if (text.p[i] == '&')
		{
			if (out_len + 2 >= storage.len)
			{
				break;
			}
			storage.p[out_len++] = '&';
		}
		storage.p[out_len++] = text.p[i];
	}
	if (storage.len > 0)
	{
		storage.p[out_len < storage.len ? out_len : storage.len - 1] = 0;
	}
	return (dd_string){storage.p, out_len};
}

ui_view* iw3_mode_bar_view(void)
{
	return &bar_view.view;
}

static inline int32_t mode_bar_round_i32(double v)
{
	return (int32_t)(v >= 0.0 ? v + 0.5 : v - 0.5);
}

static void paint_selection(const ui_paint_event* p, const iw3_mode_bar_item* items, size_t count)
{
	const float scale = p->scale;
	const draw_color accent = iw3_theme_draw_color(IW3_ROLE_HIGHLIGHT);
	for (size_t i = 0; i < count; ++i)
	{
		if (!items[i].data.checked)
		{
			continue;
		}
		const ld_rectf b = items[i].button.control.bounds;
		const ld_rect face = {mode_bar_round_i32(b.x * scale), mode_bar_round_i32(b.y * scale),
		                      mode_bar_round_i32((b.x + b.width) * scale),
		                      mode_bar_round_i32((b.y + b.height) * scale)};
		const int32_t inset = mode_bar_round_i32(7.0f * scale);
		const ld_rect line = {0, face.top + inset, mode_bar_round_i32(3.0f * scale), face.bottom - inset};
		draw_list_fill_rounded_rect(p->rec, face, mode_bar_round_i32(iw3_theme_current()->metrics.radius * scale),
		                            draw_color_with_alpha(accent, 36));
		draw_list_fill_rounded_rect(p->rec, line, line.right / 2, accent);
	}
}

uint32_t iw3_mode_bar_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	if (e == NULL)
	{
		return UI_DEFAULT;
	}

	switch (e->type)
	{
	case UI_EV_OPENED:
	case UI_EV_RESIZED: relayout_bar(); return UI_DONE;

	case UI_EV_PAINT:
		paint_selection(&e->in.paint, bar_view.modes, bar_view.mode_repeat.count);
		paint_selection(&e->in.paint, bar_view.shortcuts, bar_view.shortcut_repeat.count);
		paint_selection(&e->in.paint, bar_view.footer, bar_view.footer_repeat.count);
		return UI_DONE;

	case UI_EV_PRESS:
	{
		const iw3_mode_button* btn = NULL;
		if (e->id == ID_MODE_BUTTON && (size_t)e->item < state.mode_count)
		{
			btn = &bar_view.modes[e->item].data;
		}
		else if (e->id == ID_SHORTCUT_BUTTON && (size_t)e->item < state.shortcut_count)
		{
			btn = &bar_view.shortcuts[e->item].data;
		}
		else if (e->id == ID_FOOTER_BUTTON && (size_t)e->item < state.footer_count)
		{
			btn = &bar_view.footer[e->item].data;
		}
		if (btn != NULL && btn->enabled && state.command_fn != NULL)
		{
			iw3_mode_button copy = *btn;
			state.command_fn(state.command_ctx, &copy);
			return UI_DONE;
		}
		return UI_DEFAULT;
	}

	case UI_EV_CONTEXT:
	{
		if (e->id == ID_SHORTCUT_BUTTON && (size_t)e->item < state.shortcut_count &&
		    bar_view.shortcuts[e->item].data.removable && state.remove_fn != NULL)
		{
			state.context_shortcut_index = (int32_t)e->item;
			(void)ui_menu_show(&bar_view.view, IW3_MODE_MENU_CONTEXT, ID_SHORTCUT_BUTTON, e->item, e->in.point);
			return UI_DONE;
		}
		return UI_DEFAULT;
	}

	case UI_Q_MENU:
	{
		if (e->id == IW3_MODE_MENU_OVERFLOW)
		{
			char text_buf[IW3_LINE_CAP];
			for (size_t i = state.overflow_index; i < state.shortcut_count; ++i)
			{
				const iw3_mode_button* item = &bar_view.shortcuts[i].data;
				dd_string raw = item->tooltip.len > 0 ? item->tooltip : item->caption;
				dd_string escaped = escape_mnemonic_text(raw, dd_slice_of(text_buf, sizeof text_buf));
				uint32_t flags = 0;
				if (!item->enabled)
				{
					flags |= UI_CHOICE_DISABLED;
				}
				if (item->checked)
				{
					flags |= UI_CHOICE_CHECKED;
				}
				ui_choice ch = {.text = escaped,
				                .item = (uint64_t)i,
				                .command = (uint32_t)(IW3_MODE_CMD_SHORTCUT_BASE + i),
				                .icon = iw3_mode_bar_glyph_icon(item->glyph),
				                .flags = flags};
				if (ui_reply_choice(reply, &ch) != DD_OK)
				{
					break;
				}
			}
			return UI_ANSWERED;
		}
		if (e->id == IW3_MODE_MENU_CONTEXT && state.context_shortcut_index >= 0 &&
		    (size_t)state.context_shortcut_index < state.shortcut_count)
		{
			const iw3_mode_button* item = &bar_view.shortcuts[state.context_shortcut_index].data;
			char esc_buf[IW3_NAME_CAP];
			dd_string escaped = escape_mnemonic_text(item->caption, dd_slice_of(esc_buf, sizeof esc_buf));
			char label_buf[IW3_LINE_CAP];
			int n = snprintf(label_buf, sizeof label_buf, "&Remove %.*s from the bar", (int)escaped.len,
			                 (const char*)escaped.p);
			dd_string label = n > 0 ? (dd_string){(const uint8_t*)label_buf,
			                                      (size_t)n < sizeof label_buf ? (size_t)n : sizeof label_buf - 1}
			                        : iw3_cs("&Remove from the bar");
			ui_choice ch = {.text = label,
			                .item = (uint64_t)state.context_shortcut_index,
			                .command = IW3_MODE_CMD_REMOVE,
			                .icon = IW3_ICON_DEL};
			(void)ui_reply_choice(reply, &ch);
			return UI_ANSWERED;
		}
		return UI_DEFAULT;
	}

	case UI_EV_COMMAND:
	{
		if (e->id == IW3_MODE_CMD_REMOVE && state.remove_fn != NULL && (size_t)e->item < state.shortcut_count)
		{
			iw3_mode_button copy = bar_view.shortcuts[e->item].data;
			state.remove_fn(state.remove_ctx, &copy);
			return UI_DONE;
		}
		if (e->id >= IW3_MODE_CMD_SHORTCUT_BASE &&
		    (size_t)(e->id - IW3_MODE_CMD_SHORTCUT_BASE) < state.shortcut_count &&
		    (size_t)(e->id - IW3_MODE_CMD_SHORTCUT_BASE) < IW3_MODE_BAR_MAX_SHORTCUTS)
		{
			size_t idx = (size_t)(e->id - IW3_MODE_CMD_SHORTCUT_BASE);
			const iw3_mode_button* btn = &bar_view.shortcuts[idx].data;
			if (btn->enabled && state.command_fn != NULL)
			{
				iw3_mode_button copy = *btn;
				state.command_fn(state.command_ctx, &copy);
			}
			return UI_DONE;
		}
		/* A command key pressed while a bar button has the focus arrives here. */
		return iw3_frame_common_event(view, e, reply);
	}

	case UI_EV_KEY: return iw3_frame_common_event(view, e, reply);

	case UI_Q_TOOLTIP:
	{
		if (e->id == ID_SHORTCUT_OVERFLOW)
		{
			(void)ui_reply_text(reply, iw3_cs("More places and pinned folders"));
			return UI_ANSWERED;
		}
		const iw3_mode_button* btn = NULL;
		if (e->id == ID_MODE_BUTTON && (size_t)e->item < state.mode_count)
		{
			btn = &bar_view.modes[e->item].data;
		}
		else if (e->id == ID_SHORTCUT_BUTTON && (size_t)e->item < state.shortcut_count)
		{
			btn = &bar_view.shortcuts[e->item].data;
		}
		else if (e->id == ID_FOOTER_BUTTON && (size_t)e->item < state.footer_count)
		{
			btn = &bar_view.footer[e->item].data;
		}
		if (btn != NULL)
		{
			dd_string heading = btn->tooltip.len > 0 ? btn->tooltip : btn->caption;
			(void)ui_reply_text(reply, heading);
			if (btn->detail.len > 0)
			{
				(void)ui_reply_detail(reply, btn->detail);
			}
			return UI_ANSWERED;
		}
		return UI_DEFAULT;
	}

	default: return UI_DEFAULT;
	}
}

void iw3_mode_bar_set_modes(iw3_mode_button_view modes)
{
	size_t count = modes.len < IW3_MODE_BAR_MAX_MODES ? modes.len : IW3_MODE_BAR_MAX_MODES;
	state.mode_count = count;
	for (size_t i = 0; i < count; ++i)
	{
		intern_button_copy(&bar_view.modes[i].data, &modes.p[i]);
	}
	relayout_bar();
}

void iw3_mode_bar_set_shortcuts(iw3_mode_button_view shortcuts)
{
	size_t count = shortcuts.len < IW3_MODE_BAR_MAX_SHORTCUTS ? shortcuts.len : IW3_MODE_BAR_MAX_SHORTCUTS;
	state.shortcut_count = count;
	for (size_t i = 0; i < count; ++i)
	{
		intern_button_copy(&bar_view.shortcuts[i].data, &shortcuts.p[i]);
	}
	relayout_bar();
}

void iw3_mode_bar_set_footer(iw3_mode_button_view footer)
{
	size_t count = footer.len < IW3_MODE_BAR_MAX_FOOTER ? footer.len : IW3_MODE_BAR_MAX_FOOTER;
	state.footer_count = count;
	for (size_t i = 0; i < count; ++i)
	{
		intern_button_copy(&bar_view.footer[i].data, &footer.p[i]);
	}
	relayout_bar();
}

void iw3_mode_bar_set_checked(int32_t id)
{
	bool changed = false;
	for (size_t i = 0; i < state.mode_count; ++i)
	{
		if (is_toggle_glyph(bar_view.modes[i].data.glyph))
		{
			continue;
		}
		bool checked = bar_view.modes[i].data.id == id;
		if (bar_view.modes[i].data.checked != checked)
		{
			bar_view.modes[i].data.checked = checked;
			changed = true;
		}
	}
	if (changed)
	{
		sync_item_visuals(bar_view.modes, state.mode_count);
		if (ui_view_shown(&bar_view.view))
		{
			ui_update(&bar_view.view, ID_SELECTION);
		}
	}
}

void iw3_mode_bar_set_enabled(int32_t id, bool enabled)
{
	for (size_t i = 0; i < state.mode_count; ++i)
	{
		if (bar_view.modes[i].data.id == id)
		{
			if (bar_view.modes[i].data.enabled != enabled)
			{
				bar_view.modes[i].data.enabled = enabled;
				sync_item_visuals(bar_view.modes, state.mode_count);
				if (ui_view_shown(&bar_view.view))
				{
					ui_update(&bar_view.view, ID_MODE_REPEAT);
				}
			}
			return;
		}
	}
	for (size_t i = 0; i < state.footer_count; ++i)
	{
		if (bar_view.footer[i].data.id == id)
		{
			if (bar_view.footer[i].data.enabled != enabled)
			{
				bar_view.footer[i].data.enabled = enabled;
				sync_item_visuals(bar_view.footer, state.footer_count);
				if (ui_view_shown(&bar_view.view))
				{
					ui_update(&bar_view.view, ID_FOOTER_REPEAT);
				}
			}
			return;
		}
	}
}

void iw3_mode_bar_set_command_handler(iw3_mode_button_fn* fn, void* ctx)
{
	state.command_fn = fn;
	state.command_ctx = ctx;
}

void iw3_mode_bar_set_remove_handler(iw3_mode_button_fn* fn, void* ctx)
{
	state.remove_fn = fn;
	state.remove_ctx = ctx;
}

int32_t iw3_mode_bar_width(void)
{
	return IW3_MODE_BAR_WIDTH;
}

bool iw3_mode_bar_has_overflow(void)
{
	return state.has_overflow;
}

size_t iw3_mode_bar_overflow_index(void)
{
	return state.overflow_index;
}

dd_string iw3_mode_bar_button_caption(uint32_t id, uint64_t key)
{
	if (id == ID_SHORTCUT_OVERFLOW)
	{
		return iw3_cs("More");
	}
	const iw3_mode_button* btn = NULL;
	if (id == ID_MODE_BUTTON && (size_t)key < state.mode_count)
	{
		btn = &bar_view.modes[key].data;
	}
	else if (id == ID_SHORTCUT_BUTTON && (size_t)key < state.shortcut_count)
	{
		btn = &bar_view.shortcuts[key].data;
	}
	else if (id == ID_FOOTER_BUTTON && (size_t)key < state.footer_count)
	{
		btn = &bar_view.footer[key].data;
	}
	if (btn == NULL)
	{
		return iw3_string_empty();
	}
	return btn->caption.len > 0 ? btn->caption : btn->tooltip;
}

void iw3_mode_bar_reset(void)
{
	memset(&state, 0, sizeof state);
	state.context_shortcut_index = -1;
	memset(&bar_view.modes, 0, sizeof bar_view.modes);
	memset(&bar_view.shortcuts, 0, sizeof bar_view.shortcuts);
	memset(&bar_view.footer, 0, sizeof bar_view.footer);
	bar_view.mode_repeat.count = 0;
	bar_view.shortcut_repeat.count = 0;
	bar_view.footer_repeat.count = 0;
}

static ld_rect rectf_to_rect(ld_rectf r)
{
	return (ld_rect){mode_bar_round_i32(r.x), mode_bar_round_i32(r.y), mode_bar_round_i32(r.x + r.width),
	                 mode_bar_round_i32(r.y + r.height)};
}

static bool point_in_rectf(ld_point pt, ld_rectf r)
{
	return (float)pt.x >= r.x && (float)pt.x < r.x + r.width && (float)pt.y >= r.y && (float)pt.y < r.y + r.height;
}

size_t iw3_mode_bar_mode_bounds(ld_rect* out, size_t cap)
{
	const size_t n = state.mode_count < cap ? state.mode_count : cap;
	if (out != NULL)
	{
		for (size_t i = 0; i < n; ++i)
		{
			out[i] = rectf_to_rect(bar_view.modes[i].button.control.bounds);
		}
	}
	return n;
}

size_t iw3_mode_bar_shortcut_bounds(ld_rect* out, size_t cap)
{
	const size_t visible = state.has_overflow ? state.overflow_index : state.shortcut_count;
	const size_t n = visible < cap ? visible : cap;
	if (out != NULL)
	{
		for (size_t i = 0; i < n; ++i)
		{
			out[i] = rectf_to_rect(bar_view.shortcuts[i].button.control.bounds);
		}
	}
	return n;
}

size_t iw3_mode_bar_footer_bounds(ld_rect* out, size_t cap)
{
	const size_t n = state.footer_count < cap ? state.footer_count : cap;
	if (out != NULL)
	{
		for (size_t i = 0; i < n; ++i)
		{
			out[i] = rectf_to_rect(bar_view.footer[i].button.control.bounds);
		}
	}
	return n;
}

void iw3_mode_bar_click_for_tests(ld_point pt)
{
	const iw3_mode_button* hit = NULL;
	for (size_t i = 0; i < state.mode_count; ++i)
	{
		if (point_in_rectf(pt, bar_view.modes[i].button.control.bounds))
		{
			hit = &bar_view.modes[i].data;
			break;
		}
	}
	if (hit == NULL)
	{
		const size_t visible_shortcuts = state.has_overflow ? state.overflow_index : state.shortcut_count;
		for (size_t i = 0; i < visible_shortcuts; ++i)
		{
			if (point_in_rectf(pt, bar_view.shortcuts[i].button.control.bounds))
			{
				hit = &bar_view.shortcuts[i].data;
				break;
			}
		}
	}
	if (hit == NULL)
	{
		for (size_t i = 0; i < state.footer_count; ++i)
		{
			if (point_in_rectf(pt, bar_view.footer[i].button.control.bounds))
			{
				hit = &bar_view.footer[i].data;
				break;
			}
		}
	}
	if (hit != NULL && hit->enabled && state.command_fn != NULL)
	{
		iw3_mode_button copy = *hit;
		state.command_fn(state.command_ctx, &copy);
	}
}
