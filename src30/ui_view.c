// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared view bars, shared media context menus, task agent dispatch, link menu actions,
// and canvas keyboard-part navigation helpers.

#include "ui_view.h"

#include "app_command_ids.h"
#include "app_icons.h"
#include "model.h"
#include "view_batch.h"
#include "view_rename.h"
#include "libdesktop/platform/clipboard.h"
#include "libdesktop/sys/launch.h"

#include <float.h>
#include <math.h>
#include <string.h>

iw3_view_bars iw3_task_view_bars(iw3_bar_entry_view bottom)
{
	iw3_view_bars result;
	memset(&result, 0, sizeof result);

	result.top[0] = iw3_bar_cmd(IW3_CMD_TASK_CLOSE);
	result.top_count = 1;

	const size_t n = bottom.len < IW3_VIEW_BAR_CAP ? bottom.len : IW3_VIEW_BAR_CAP;
	for (size_t i = 0; i < n; ++i)
	{
		result.bottom[i] = bottom.p[i];
	}
	result.bottom_count = (uint32_t)n;
	return result;
}

iw3_view_bars iw3_history_view_bars(iw3_bar_entry_view bottom)
{
	iw3_view_bars result = iw3_task_view_bars(bottom);

	for (uint32_t i = result.top_count; i > 0; --i)
	{
		result.top[i] = result.top[i - 1];
	}
	result.top[0] = iw3_bar_cmd(IW3_CMD_BACK);
	result.top_count += 1;
	return result;
}

const iw3_view_menu* iw3_media_view_menu(void)
{
	static const iw3_view_menu menu = {
		.row = {IW3_CMD_CUT, IW3_CMD_COPY, IW3_CMD_RENAME, IW3_CMD_DELETE},
		.row_count = 4,
		.list =
			{
				IW3_CMD_PLAY,           IW3_CMD_SLIDESHOW,      IW3_CMD_FULLSCREEN,     IW3_CMD_OTHER_SCREEN,
				IW3_CMD_NONE,           IW3_CMD_EDIT,           IW3_CMD_CONVERT,        IW3_CMD_BATCH_RENAME,
				IW3_CMD_NONE,           IW3_CMD_ZOOM_IN,        IW3_CMD_ZOOM_OUT,       IW3_CMD_FIT,
				IW3_CMD_OPEN_WITH_MENU, IW3_CMD_TOOLS_MENU,     IW3_CMD_PLAYBACK_MENU,  IW3_CMD_NONE,
				IW3_CMD_COPY_TO_FOLDER, IW3_CMD_MOVE_TO_FOLDER, IW3_CMD_SHOW_IN_FOLDER,
			},
		.list_count = 19,
	};
	return &menu;
}

const iw3_view_menu* iw3_media_details_menu(void)
{
	static const iw3_view_menu menu = {
		.row = {IW3_CMD_CUT, IW3_CMD_COPY, IW3_CMD_RENAME, IW3_CMD_DELETE},
		.row_count = 4,
		.list =
			{
				IW3_CMD_VERBOSE_METADATA,
				IW3_CMD_NONE,
				IW3_CMD_OPEN_WITH_MENU,
				IW3_CMD_TOOLS_MENU,
				IW3_CMD_NONE,
				IW3_CMD_COPY_TO_FOLDER,
				IW3_CMD_MOVE_TO_FOLDER,
				IW3_CMD_SHOW_IN_FOLDER,
			},
		.list_count = 8,
	};
	return &menu;
}

static void append_bar_commands(iw3_view_menu* menu, const iw3_bar_entry* entries, uint32_t count)
{
	for (uint32_t i = 0; i < count; ++i)
	{
		if (entries[i].command != 0 && menu->list_count < IW3_VIEW_MENU_LIST_CAP)
		{
			menu->list[menu->list_count++] = entries[i].command;
		}
	}
}

iw3_view_menu iw3_view_default_context_menu(const iw3_view_bars* declared)
{
	iw3_view_menu result;
	memset(&result, 0, sizeof result);

	if (declared != NULL)
	{
		append_bar_commands(&result, declared->bottom_leading, declared->bottom_leading_count);
		append_bar_commands(&result, declared->bottom, declared->bottom_count);
	}

	if (result.list_count > 0 && result.list_count < IW3_VIEW_MENU_LIST_CAP)
	{
		result.list[result.list_count++] = IW3_CMD_NONE;
	}
	if (result.list_count < IW3_VIEW_MENU_LIST_CAP)
	{
		result.list[result.list_count++] = IW3_CMD_TASK_CLOSE;
	}
	return result;
}

const iw3_task_ops* iw3_task_ops_for_view(uint32_t view_type)
{
	if (view_type == (uint32_t)IW3_VIEW_TYPE_CONVERT)
	{
		return &iw3_view_batch_task_ops;
	}
	if (view_type == (uint32_t)IW3_VIEW_TYPE_RENAME)
	{
		return &iw3_view_rename_task_ops;
	}
	return NULL;
}

static uint8_t ascii_lower(uint8_t c)
{
	if (c >= 'A' && c <= 'Z')
	{
		return (uint8_t)(c + ('a' - 'A'));
	}
	return c;
}

bool iw3_task_label_eq(dd_string a, dd_string b)
{
	size_t ia = 0;
	size_t ib = 0;
	for (;;)
	{
		while (ia < a.len && a.p[ia] == '&')
		{
			++ia;
		}
		while (ib < b.len && b.p[ib] == '&')
		{
			++ib;
		}
		if (ia >= a.len || ib >= b.len)
		{
			return ia >= a.len && ib >= b.len;
		}
		if (ascii_lower(a.p[ia]) != ascii_lower(b.p[ib]))
		{
			return false;
		}
		++ia;
		++ib;
	}
}

bool iw3_task_parse_bool(dd_string value, bool* out)
{
	if (out == NULL)
	{
		return false;
	}
	if (iw3_text_ieq(value, iw3_cs("true")) || iw3_text_ieq(value, iw3_cs("1")) || iw3_text_ieq(value, iw3_cs("on")) ||
	    iw3_text_ieq(value, iw3_cs("yes")) || iw3_text_ieq(value, iw3_cs("checked")))
	{
		*out = true;
		return true;
	}
	if (iw3_text_ieq(value, iw3_cs("false")) || iw3_text_ieq(value, iw3_cs("0")) ||
	    iw3_text_ieq(value, iw3_cs("off")) || iw3_text_ieq(value, iw3_cs("no")) ||
	    iw3_text_ieq(value, iw3_cs("unchecked")))
	{
		*out = false;
		return true;
	}
	return false;
}

dd_status iw3_link_reply_menu(ui_reply* reply)
{
	ui_choice open_choice;
	memset(&open_choice, 0, sizeof open_choice);
	open_choice.text = iw3_cs("Open link");
	open_choice.icon = IW3_ICON_LINK;
	open_choice.item = IW3_LINK_CHOICE_OPEN;
	dd_status st = ui_reply_choice(reply, &open_choice);
	if (st != DD_OK)
	{
		return st;
	}

	ui_choice copy_choice;
	memset(&copy_choice, 0, sizeof copy_choice);
	copy_choice.text = iw3_cs("Copy link address");
	copy_choice.icon = IW3_ICON_COPY;
	copy_choice.item = IW3_LINK_CHOICE_COPY;
	return ui_reply_choice(reply, &copy_choice);
}

void iw3_link_handle_choice(uint64_t choice_item, dd_string url)
{
	if (url.len == 0)
	{
		return;
	}
	if (choice_item == IW3_LINK_CHOICE_OPEN)
	{
		dd_status st = sys_open_url(url, NULL);
		(void)st; /* best-effort external launch */
	}
	else if (choice_item == IW3_LINK_CHOICE_COPY)
	{
		pf_clip_data clip;
		memset(&clip, 0, sizeof clip);
		clip.text = url;
		dd_status st = pf_clipboard_set(&clip);
		(void)st; /* best-effort clipboard write */
	}
}

int32_t iw3_step_keyboard_part(iw3_keyboard_part_view parts, int32_t from, uint16_t key)
{
	if (parts.len == 0)
	{
		return -1;
	}
	const int32_t count = (int32_t)parts.len;

	if (key == UI_KEY_HOME)
	{
		return 0;
	}
	if (key == UI_KEY_END)
	{
		return count - 1;
	}

	const bool vertical = key == UI_KEY_UP || key == UI_KEY_DOWN;
	if (!vertical && key != UI_KEY_LEFT && key != UI_KEY_RIGHT)
	{
		return -1;
	}
	if (from < 0 || from >= count)
	{
		return 0;
	}
	if (key == UI_KEY_LEFT)
	{
		return from > 0 ? from - 1 : 0;
	}
	if (key == UI_KEY_RIGHT)
	{
		return from + 1 < count ? from + 1 : count - 1;
	}

	const bool down = key == UI_KEY_DOWN;
	const ld_rectf here = parts.p[from].bounds;
	const float here_h = here.height;
	const float here_cx = here.x + here.width * 0.5f;

	float nearest_gap = FLT_MAX;
	for (int32_t i = 0; i < count; ++i)
	{
		const ld_rectf there = parts.p[i].bounds;
		const float gap = down ? (there.y - (here.y + here.height)) : (here.y - (there.y + there.height));
		if (gap >= 0.0f && gap < nearest_gap)
		{
			nearest_gap = gap;
		}
	}

	if (nearest_gap == FLT_MAX)
	{
		return from;
	}

	int32_t result = from;
	float nearest_across = FLT_MAX;

	for (int32_t i = 0; i < count; ++i)
	{
		const ld_rectf there = parts.p[i].bounds;
		const float gap = down ? (there.y - (here.y + here.height)) : (here.y - (there.y + there.height));
		if (gap < 0.0f || gap > nearest_gap + here_h * 0.5f)
		{
			continue;
		}

		const float there_cx = there.x + there.width * 0.5f;
		const float across = fabsf(there_cx - here_cx);
		if (across < nearest_across)
		{
			nearest_across = across;
			result = i;
		}
	}

	return result;
}

void iw3_scroll_into_view(ui_scroller* scroller, ld_rectf bounds)
{
	if (scroller == NULL)
	{
		return;
	}

	const float view_top = (float)scroller->offset.y;
	const float view_bottom = view_top + scroller->viewport.height;
	float y = view_top;

	if (bounds.y < view_top)
	{
		y -= view_top - bounds.y;
	}
	else if (bounds.y + bounds.height > view_bottom)
	{
		const float delta_bottom = (bounds.y + bounds.height) - view_bottom;
		const float delta_top = bounds.y - view_top;
		y += delta_bottom < delta_top ? delta_bottom : delta_top;
	}

	const float max_y = scroller->content.height > (double)scroller->viewport.height
	                        ? (float)(scroller->content.height - (double)scroller->viewport.height)
	                        : 0.0f;
	if (y < 0.0f)
	{
		y = 0.0f;
	}
	if (y > max_y)
	{
		y = max_y;
	}
	scroller->offset.y = y;
}
