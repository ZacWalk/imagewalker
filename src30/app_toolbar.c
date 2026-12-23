// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Title/navigation bar and status bar views (MainWindow.cpp). Defines the static ui_def tables,
// state blocks, callbacks, and sync logic for IW3_SLOT_TITLE and IW3_SLOT_STATUS.

#include "app_toolbar.h"

#include "app.h"
#include "app_commands.h"
#include "app_icons.h"
#include "app_internal.h"
#include "app_text.h"
#include "app_undo.h"
#include "app_util.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/platform/image.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/ui/controls.h"
#include "ui_view.h"

#include <stdio.h>
#include <string.h>

enum
{
	IW3_TOOLBAR_MAX_ENTRIES = 16,
	IW3_CRUMB_MAX = 24,
	IW3_TITLE_BRAND = IW3_TITLE_CLOSE + 1,
	IW3_TITLE_BRAND_NAME,
	IW3_TITLE_NAVIGATION,
	IW3_STATUS_LEADING = IW3_STATUS_EDIT_PREVIEW + 1,
	IW3_STATUS_BROWSER,
	IW3_STATUS_TASK,
	IW3_STATUS_MORE,
	IW3_STATUS_CANCEL,
	IW3_STATUS_DROP_UNDO,
	IW3_STATUS_DROP_TIMER = 0x4901,
	IW3_TITLE_NAME_WIDTH = 148,
	IW3_TITLE_LOGO = 32,
	IW3_TITLE_PAD = 8,
	IW3_TITLE_GAP = 12,
	IW3_TITLE_GROUP_GAP = 8,
	IW3_TITLE_NAV_GAP = 4,
	IW3_TITLE_ADDRESS_ROOM = 160,
	IW3_CAPTION_GAP = 2,
	IW3_TITLE_HEIGHT = 36,
	IW3_TITLE_BUTTON = 32,
	IW3_CAPTION_BUTTON = 40,
	IW3_STATUS_PAD = 12,
	IW3_STATUS_GAP = 8,
	IW3_STATUS_BUTTON = 24,
	IW3_PROGRESS_WIDTH = 140,
	IW3_SIZE_WIDTH = 100,
	IW3_FILTER_WIDTH = 90,
	IW3_SORT_WIDTH = 122,
	IW3_TASK_WIDTH = 140,
	IW3_TASK_MAX_WIDTH = 320,
	IW3_TASK_FONT = 16,
	IW3_TASK_MORE_WIDTH = 32,
	IW3_TASK_GAP = 2
};

typedef struct iw3_toolbar_button_item
{
	ui_button_state button;
	char text[IW3_NAME_CAP];
	uint32_t command;
	uint32_t reserved;
} iw3_toolbar_button_item;

typedef struct iw3_title_view
{
	ui_view view;
	ui_box_state bar;
	ui_box_state brand;
	ui_box_state navigation;
	ui_picture_state brand_icon;
	ui_label_state brand_name;
	ui_button_state new_version;
	ui_button_state back;
	ui_button_state forward;
	ui_button_state parent;
	ui_button_state refresh;
	ui_button_state task_close;
	ui_label_state view_title;
	char view_title_text[IW3_LINE_CAP];
	ui_breadcrumb_state address;
	char address_text[IW3_PATH_CAP];
	ui_crumb_item crumbs[IW3_CRUMB_MAX];
	dd_string crumb_paths[IW3_CRUMB_MAX]; /* interned full paths per segment */
	ui_button_state favorite;
	ui_button_state open_folder;
	ui_button_state menu;
	ui_button_state minimise;
	ui_button_state maximise;
	ui_button_state close;
	dd_string last_folder;
	bool task;
} iw3_title_view;

typedef struct iw3_status_view
{
	ui_view view;
	ui_box_state bar;
	ui_box_state leading;
	ui_box_state browser;
	ui_box_state task;
	ui_button_state other_screen;
	ui_button_state options;
	ui_button_state playback;
	ui_button_state tools;
	ui_button_state open_with;
	ui_label_state status;
	char status_text[IW3_LINE_CAP];
	ui_button_state drop_undo;
	char drop_result[IW3_LINE_CAP];
	dd_string drop_recovery;
	ui_progress_state progress;
	ui_button_state zoom_out;
	ui_button_state fit;
	ui_button_state zoom_in;
	ui_button_state photos_only;
	char photos_only_text[IW3_NAME_CAP];
	ui_button_state filter_videos;
	char filter_videos_text[IW3_NAME_CAP];
	ui_button_state filter_audio;
	char filter_audio_text[IW3_NAME_CAP];
	ui_button_state sort;
	char sort_text[IW3_NAME_CAP];
	ui_button_state view_details;
	ui_button_state view_thumbnails;
	ui_slider_state item_size;
	ui_button_state more;
	ui_button_state edit_preview;
	ui_button_state cancel;
	ui_repeat_state task_repeat;
	iw3_toolbar_button_item task_items[IW3_TOOLBAR_MAX_ENTRIES];
	uint32_t task_commands[IW3_TOOLBAR_MAX_ENTRIES];
	uint32_t task_count;
	uint32_t overflow_commands[IW3_TOOLBAR_MAX_ENTRIES];
	uint32_t overflow_count;
	bool task_active;
	bool processing;
	bool item_size_dragging;
} iw3_status_view;

// clang-format off
static const ui_def title_def[] = {
	{.kind = UI_ROW, .children = 4, .id = IW3_TITLE_BAR, .height = 48, .pad_x = IW3_TITLE_PAD, .gap = IW3_TITLE_GAP,
	 .align = UI_ALIGN_CENTRE, .state = offsetof(iw3_title_view, bar), .flags = UI_CAPTION | UI_CHROME},
	{.kind = UI_ROW, .children = 2, .id = IW3_TITLE_BRAND, .gap = IW3_TITLE_GROUP_GAP, .align = UI_ALIGN_CENTRE,
	 .state = offsetof(iw3_title_view, brand)},
	{.kind = UI_PICTURE, .width = IW3_TITLE_LOGO, .height = IW3_TITLE_LOGO, .state = offsetof(iw3_title_view, brand_icon)},
	{.kind = UI_LABEL, .id = IW3_TITLE_BRAND_NAME, .text = DD_STR("ImageWalker"), .style = UI_TEXT_HEADING,
	 .max_width = IW3_TITLE_NAME_WIDTH, .state = offsetof(iw3_title_view, brand_name)},
	{.kind = UI_COLUMN, .children = 1, .id = IW3_TITLE_NAVIGATION, .grow = 1,
	 .state = offsetof(iw3_title_view, navigation)},
	{.kind = UI_ROW, .children = 3, .width = 1040, .height = IW3_TITLE_HEIGHT, .gap = IW3_TITLE_GROUP_GAP, .align = UI_ALIGN_CENTRE},
	{.kind = UI_ROW, .children = 5, .gap = IW3_TITLE_NAV_GAP},
	{.kind = UI_BUTTON, .id = IW3_TITLE_NEW_VERSION, .state = offsetof(iw3_title_view, new_version),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_LIGHTBULB, .command = IW3_CMD_NEW_VERSION, .style = UI_BUTTON_ICON,
	 .flags = UI_NO_FOCUS | UI_HIDDEN},
	{.kind = UI_BUTTON, .id = IW3_TITLE_BACK, .state = offsetof(iw3_title_view, back),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_BACK, .command = IW3_CMD_BACK, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_TITLE_FORWARD, .state = offsetof(iw3_title_view, forward),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_FORWARD, .command = IW3_CMD_FORWARD, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_TITLE_PARENT, .state = offsetof(iw3_title_view, parent),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_PARENT, .command = IW3_CMD_PARENT, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_TITLE_REFRESH, .state = offsetof(iw3_title_view, refresh),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_REFRESH, .command = IW3_CMD_REFRESH, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BREADCRUMB, .id = IW3_TITLE_ADDRESS, .grow = 1, .height = IW3_TITLE_HEIGHT,
	 .state = offsetof(iw3_title_view, address),
	 .buffer = offsetof(iw3_title_view, address_text), .capacity = sizeof(((iw3_title_view*)0)->address_text),
	 .extra = offsetof(iw3_title_view, crumbs), .extra_capacity = sizeof(((iw3_title_view*)0)->crumbs),
	 .stride = sizeof(ui_crumb_item), .text = DD_STR("Folder path")},
	{.kind = UI_ROW, .children = 3, .gap = IW3_TITLE_NAV_GAP},
	{.kind = UI_BUTTON, .id = IW3_TITLE_FAVORITE, .state = offsetof(iw3_title_view, favorite),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_STAR, .command = IW3_CMD_FAVORITE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_TITLE_OPEN_FOLDER, .state = offsetof(iw3_title_view, open_folder),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_OPEN_FOLDER, .command = IW3_CMD_OPEN_FOLDER, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_TITLE_MENU, .state = offsetof(iw3_title_view, menu),
	 .width = IW3_TITLE_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .text = DD_STR("Main menu"),
	 .icon = IW3_ICON_MORE, .group = IW3_MENU_MAIN, .style = UI_BUTTON_MENU,
	 .flags = UI_NO_FOCUS | UI_TOOLTIP | UI_BUTTON_ICON_ONLY},
	{.kind = UI_LABEL, .id = IW3_TITLE_VIEW_TITLE, .grow = 1, .state = offsetof(iw3_title_view, view_title),
	 .buffer = offsetof(iw3_title_view, view_title_text),
	 .capacity = sizeof(((iw3_title_view*)0)->view_title_text), .style = UI_TEXT_STRONG, .flags = UI_HIDDEN},
	{.kind = UI_ROW, .children = 4, .gap = IW3_CAPTION_GAP, .align = UI_JUSTIFY_END},
	{.kind = UI_BUTTON, .id = IW3_TITLE_MINIMISE, .state = offsetof(iw3_title_view, minimise),
	 .width = IW3_CAPTION_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_MINIMIZE, .command = UI_CMD_MINIMISE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_TITLE_MAXIMISE, .state = offsetof(iw3_title_view, maximise),
	 .width = IW3_CAPTION_BUTTON, .height = IW3_TITLE_HEIGHT,
	 .icon = IW3_ICON_MAXIMIZE, .command = UI_CMD_MAXIMISE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS,
	 .restore_icon = IW3_ICON_RESTORE},
	{.kind = UI_BUTTON, .id = IW3_TITLE_CLOSE, .state = offsetof(iw3_title_view, close),
	 .width = IW3_CAPTION_BUTTON, .height = IW3_TITLE_HEIGHT, .text = DD_STR("Close ImageWalker"),
	 .icon = IW3_ICON_CLOSE, .command = UI_CMD_CLOSE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS | UI_TOOLTIP},
	{.kind = UI_BUTTON, .id = IW3_TITLE_TASK_CLOSE, .state = offsetof(iw3_title_view, task_close),
	 .height = IW3_TITLE_HEIGHT, .text = DD_STR("Close"),
	 .icon = IW3_ICON_BACK, .command = IW3_CMD_TASK_CLOSE, .style = UI_BUTTON_FLAT,
	 .flags = UI_NO_FOCUS | UI_HIDDEN}
};

static const ui_def status_def[] = {
	{.kind = UI_ROW, .children = 7, .id = IW3_STATUS_BAR, .height = 36, .pad_x = IW3_STATUS_PAD, .gap = IW3_STATUS_GAP,
	 .align = UI_ALIGN_CENTRE, .state = offsetof(iw3_status_view, bar), .flags = UI_CHROME},
	{.kind = UI_ROW, .children = 5, .id = IW3_STATUS_LEADING, .gap = IW3_TASK_GAP,
	 .height = IW3_STATUS_BUTTON, .state = offsetof(iw3_status_view, leading)},
	{.kind = UI_BUTTON, .id = IW3_STATUS_OTHER_SCREEN, .state = offsetof(iw3_status_view, other_screen),
	 .icon = IW3_ICON_OTHER_SCREEN, .command = IW3_CMD_OTHER_SCREEN, .style = UI_BUTTON_ICON,
	 .flags = UI_NO_FOCUS | UI_HIDDEN},
	{.kind = UI_BUTTON, .id = IW3_STATUS_OPTIONS, .state = offsetof(iw3_status_view, options),
	 .icon = IW3_ICON_SETTINGS, .command = IW3_CMD_OPTIONS, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_PLAYBACK, .state = offsetof(iw3_status_view, playback),
	 .text = DD_STR("Playback options"),
	 .icon = IW3_ICON_MEDIA_OPTIONS, .group = IW3_MENU_PLAYBACK, .style = UI_BUTTON_MENU,
	 .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY | UI_TOOLTIP},
	{.kind = UI_BUTTON, .id = IW3_STATUS_TOOLS, .state = offsetof(iw3_status_view, tools),
	 .text = DD_STR("Tools"),
	 .icon = IW3_ICON_TOOLS, .group = IW3_MENU_TOOLS, .style = UI_BUTTON_MENU,
	 .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY | UI_TOOLTIP},
	{.kind = UI_BUTTON, .id = IW3_STATUS_OPEN_WITH, .state = offsetof(iw3_status_view, open_with),
	 .text = DD_STR("Open with"),
	 .icon = IW3_ICON_OPEN_WITH, .group = IW3_MENU_OPEN_WITH, .style = UI_BUTTON_MENU,
	 .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY | UI_TOOLTIP},
	{.kind = UI_LABEL, .id = IW3_STATUS_TEXT, .grow = 1, .state = offsetof(iw3_status_view, status),
	 .buffer = offsetof(iw3_status_view, status_text), .capacity = sizeof(((iw3_status_view*)0)->status_text),
	 .flags = UI_TOOLTIP},
	{.kind = UI_BUTTON, .id = IW3_STATUS_DROP_UNDO, .state = offsetof(iw3_status_view, drop_undo),
	 .text = DD_STR("Undo"), .icon = IW3_ICON_UNDO, .style = UI_BUTTON_FLAT, .flags = UI_HIDDEN},
	{.kind = UI_PROGRESS, .id = IW3_STATUS_PROGRESS, .width = IW3_PROGRESS_WIDTH, .state = offsetof(iw3_status_view, progress),
	 .flags = UI_HIDDEN, .max = 1.0},
	{.kind = UI_ROW, .children = 10, .id = IW3_STATUS_BROWSER, .gap = IW3_TASK_GAP,
	 .height = 28, .state = offsetof(iw3_status_view, browser)},
	{.kind = UI_BUTTON, .id = IW3_STATUS_ZOOM_OUT, .state = offsetof(iw3_status_view, zoom_out),
	 .icon = IW3_ICON_ZOOM_OUT, .command = IW3_CMD_ZOOM_OUT, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_FIT, .state = offsetof(iw3_status_view, fit),
	 .icon = IW3_ICON_FIT, .command = IW3_CMD_FIT, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_ZOOM_IN, .state = offsetof(iw3_status_view, zoom_in),
	 .icon = IW3_ICON_ZOOM_IN, .command = IW3_CMD_ZOOM_IN, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_PHOTOS_ONLY, .state = offsetof(iw3_status_view, photos_only),
	 .max_width = IW3_FILTER_WIDTH,
	 .buffer = offsetof(iw3_status_view, photos_only_text),
	 .capacity = sizeof(((iw3_status_view*)0)->photos_only_text),
	 .icon = IW3_ICON_PHOTO, .command = IW3_CMD_PHOTOS_ONLY, .style = UI_BUTTON_FLAT, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_FILTER_VIDEOS, .state = offsetof(iw3_status_view, filter_videos),
	 .max_width = IW3_FILTER_WIDTH,
	 .buffer = offsetof(iw3_status_view, filter_videos_text),
	 .capacity = sizeof(((iw3_status_view*)0)->filter_videos_text),
	 .icon = IW3_ICON_VIDEO, .command = IW3_CMD_FILTER_VIDEOS, .style = UI_BUTTON_FLAT,
	 .flags = UI_NO_FOCUS | UI_HIDDEN},
	{.kind = UI_BUTTON, .id = IW3_STATUS_FILTER_AUDIO, .state = offsetof(iw3_status_view, filter_audio),
	 .max_width = IW3_FILTER_WIDTH,
	 .buffer = offsetof(iw3_status_view, filter_audio_text),
	 .capacity = sizeof(((iw3_status_view*)0)->filter_audio_text),
	 .icon = IW3_ICON_AUDIO, .command = IW3_CMD_FILTER_AUDIO, .style = UI_BUTTON_FLAT,
	 .flags = UI_NO_FOCUS | UI_HIDDEN},
	{.kind = UI_BUTTON, .id = IW3_STATUS_SORT, .state = offsetof(iw3_status_view, sort),
	 .max_width = IW3_SORT_WIDTH,
	 .buffer = offsetof(iw3_status_view, sort_text), .capacity = sizeof(((iw3_status_view*)0)->sort_text),
	 .icon = IW3_ICON_SORT, .group = IW3_MENU_SORT, .style = UI_BUTTON_MENU, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_VIEW_DETAILS, .state = offsetof(iw3_status_view, view_details),
	 .icon = IW3_ICON_DETAILS, .command = IW3_CMD_VIEW_DETAILS, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_VIEW_THUMBNAILS, .state = offsetof(iw3_status_view, view_thumbnails),
	 .icon = IW3_ICON_THUMBNAILS, .command = IW3_CMD_VIEW_THUMBNAILS, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_SLIDER, .id = IW3_STATUS_ITEM_SIZE, .width = IW3_SIZE_WIDTH, .min_width = 56,
	 .text = DD_STR("Thumbnail size"),
	 .state = offsetof(iw3_status_view, item_size), .style = UI_SLIDER_HORIZONTAL,
	 .flags = UI_NO_FOCUS, .min = 64.0, .max = 256.0, .step = 1.0},
	{.kind = UI_ROW, .children = 3, .id = IW3_STATUS_TASK, .gap = IW3_TASK_GAP,
	 .state = offsetof(iw3_status_view, task), .flags = UI_HIDDEN},
	{.kind = UI_BUTTON, .id = IW3_STATUS_MORE, .width = IW3_TASK_MORE_WIDTH, .height = IW3_STATUS_BUTTON,
	 .state = offsetof(iw3_status_view, more), .group = IW3_MENU_TASK_MORE, .icon = IW3_ICON_MORE,
	 .text = DD_STR("More task actions"),
	 .style = UI_BUTTON_MENU, .flags = UI_BUTTON_ICON_ONLY | UI_NO_FOCUS | UI_TOOLTIP | UI_HIDDEN},
	{.kind = UI_BUTTON, .id = IW3_STATUS_EDIT_PREVIEW, .state = offsetof(iw3_status_view, edit_preview),
	 .command = IW3_CMD_EDIT_PREVIEW, .icon = IW3_ICON_PREVIEW, .max_width = IW3_TASK_MAX_WIDTH,
	 .height = IW3_STATUS_BUTTON, .style = UI_BUTTON_FLAT, .flags = UI_NO_FOCUS | UI_HIDDEN},
	{.kind = UI_REPEAT, .children = 1, .id = IW3_STATUS_TASK_REPEAT, .gap = IW3_TASK_GAP,
	 .state = offsetof(iw3_status_view, task_repeat), .extra = offsetof(iw3_status_view, task_items),
	 .extra_capacity = (uint32_t)sizeof(((iw3_status_view*)0)->task_items), .stride = sizeof(iw3_toolbar_button_item),
	 .style = UI_REPEAT_ROW},
	{.kind = UI_BUTTON, .id = IW3_STATUS_TASK_BUTTON, .state = (uint32_t)offsetof(iw3_status_view, task_items[0].button),
	 .buffer = (uint32_t)offsetof(iw3_status_view, task_items[0].text),
	 .capacity = (uint32_t)sizeof(((iw3_status_view*)0)->task_items[0].text),
	 .max_width = IW3_TASK_MAX_WIDTH, .height = IW3_STATUS_BUTTON, .style = UI_BUTTON_FLAT, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = IW3_STATUS_CANCEL, .state = offsetof(iw3_status_view, cancel),
	 .height = IW3_STATUS_BUTTON, .command = IW3_CMD_TASK_CANCEL, .icon = IW3_ICON_CANCEL,
	 .style = UI_BUTTON_FLAT, .flags = UI_NO_FOCUS | UI_HIDDEN}
};
// clang-format on

static iw3_title_view title_state = {
	.view = {.def = title_def,
             .count = (uint32_t)(sizeof title_def / sizeof title_def[0]),
             .size = (uint32_t)sizeof title_state,
             .name = DD_STR("title")},
};

static iw3_status_view status_state = {
	.view = {.def = status_def,
             .count = (uint32_t)(sizeof status_def / sizeof status_def[0]),
             .size = (uint32_t)sizeof status_state,
             .name = DD_STR("status")},
};

ui_view* iw3_toolbar_title_view(void)
{
	return &title_state.view;
}

ui_view* iw3_toolbar_status_view(void)
{
	return &status_state.view;
}

/* ---- Breadcrumb helpers -------------------------------------------------------------------------------------- */

static void rebuild_breadcrumbs(dd_string folder)
{
	if (dd_string_eq(title_state.last_folder, folder))
	{
		return;
	}
	title_state.last_folder = folder;
	title_state.address.count = 0;

	if (folder.len == 0)
	{
		title_state.address_text[0] = '\0';
		return;
	}

	iw3_text_copy(dd_slice_of(title_state.address_text, sizeof title_state.address_text), folder);

	/* Split folder into progressive path prefixes for each segment. */
	const char* p = (const char*)folder.p;
	size_t len = folder.len;
	size_t seg_count = 0;
	size_t i = 0;

	/* Handle root ("/" or "C:\" or "\\server\share") */
	if (len > 0 && (p[0] == '/' || p[0] == '\\'))
	{
		size_t root_end = 1;
		if (len > 1 && p[1] == '\\')
		{
			/* UNC prefix: \\server\share */
			size_t pos = 2;
			int slashes = 0;
			while (pos < len && slashes < 2)
			{
				if (p[pos] == '\\' || p[pos] == '/')
				{
					slashes++;
					if (slashes == 2)
					{
						break;
					}
				}
				pos++;
			}
			root_end = pos;
		}
		ui_crumb_item* c = &title_state.crumbs[seg_count];
		memset(c, 0, sizeof *c);
		c->key = (uint64_t)seg_count + 1u;
		c->icon = IW3_ICON_HARD_DRIVE;
		c->flags = UI_CRUMB_CHILDREN;
		const dd_string seg_path = iw3_intern((dd_string){(const uint8_t*)p, root_end});
		title_state.crumb_paths[seg_count] = seg_path;
		iw3_text_copy(dd_slice_of(c->text, sizeof c->text), seg_path);
		seg_count++;
		i = root_end;
		while (i < len && (p[i] == '/' || p[i] == '\\'))
		{
			i++;
		}
	}
	else if (len >= 2 && p[1] == ':')
	{
		size_t root_end = (len >= 3 && (p[2] == '\\' || p[2] == '/')) ? 3 : 2;
		ui_crumb_item* c = &title_state.crumbs[seg_count];
		memset(c, 0, sizeof *c);
		c->key = (uint64_t)seg_count + 1u;
		c->icon = IW3_ICON_HARD_DRIVE;
		c->flags = UI_CRUMB_CHILDREN;
		const dd_string seg_path = iw3_intern((dd_string){(const uint8_t*)p, root_end});
		title_state.crumb_paths[seg_count] = seg_path;
		const dd_string disp = (dd_string){(const uint8_t*)p, 2};
		iw3_text_copy(dd_slice_of(c->text, sizeof c->text), disp);
		seg_count++;
		i = root_end;
	}

	while (i < len && seg_count < IW3_CRUMB_MAX)
	{
		size_t start = i;
		while (i < len && p[i] != '/' && p[i] != '\\')
		{
			i++;
		}
		if (i > start)
		{
			ui_crumb_item* c = &title_state.crumbs[seg_count];
			memset(c, 0, sizeof *c);
			c->key = (uint64_t)seg_count + 1u;
			c->flags = UI_CRUMB_CHILDREN;
			const dd_string seg_path = iw3_intern((dd_string){(const uint8_t*)p, i});
			title_state.crumb_paths[seg_count] = seg_path;
			iw3_text_copy(dd_slice_of(c->text, sizeof c->text), (dd_string){(const uint8_t*)(p + start), i - start});
			seg_count++;
		}
		while (i < len && (p[i] == '/' || p[i] == '\\'))
		{
			i++;
		}
	}

	title_state.address.count = (uint32_t)seg_count;
}

static bool str_istarts_with(dd_string text, dd_string prefix)
{
	return text.len >= prefix.len && iw3_text_ieq(dd_string_make(text.p, prefix.len), prefix);
}

static void answer_crumb_children(dd_string folder, ui_reply* reply)
{
	sys_dir_iter it = {0};
	if (sys_dir_open(folder, &it, NULL) != DD_OK)
	{
		return;
	}
	sys_dir_entry entries[32];
	char names_buf[4096];
	size_t count = 0;
	uint32_t emitted = 0;
	while (emitted < 64 &&
	       sys_dir_next(&it, (sys_dir_entries){entries, 32}, dd_slice_of(names_buf, sizeof names_buf), &count, NULL) ==
	           DD_OK &&
	       count > 0)
	{
		for (size_t i = 0; i < count && emitted < 64; i++)
		{
			const sys_dir_entry* entry = &entries[i];
			if (entry->info.kind != SYS_KIND_DIRECTORY || (entry->info.attributes & SYS_ATTR_HIDDEN) != 0)
			{
				continue;
			}
			char full_buf[IW3_PATH_CAP];
			const dd_string full_path = iw3_path_combine(folder, entry->name, dd_slice_of(full_buf, sizeof full_buf));
			if (full_path.len > 0)
			{
				const dd_string interned = iw3_intern(full_path);
				const uint64_t key = iw3_item_key(interned);
				ui_choice c = {
					.text = entry->name,
					.icon = IW3_ICON_FOLDER,
					.item = key,
				};
				(void)ui_reply_choice(reply, &c);
				emitted++;
			}
		}
	}
	sys_dir_close(&it);
}

static void answer_path_completions(dd_string typed, ui_reply* reply)
{
	if (typed.len == 0)
	{
		return;
	}
	dd_string dir = iw3_string_empty();
	dd_string prefix = iw3_string_empty();
	const char* p = (const char*)typed.p;
	size_t last_sep = 0;
	for (size_t i = typed.len; i > 0; i--)
	{
		if (p[i - 1] == '/' || p[i - 1] == '\\')
		{
			last_sep = i;
			break;
		}
	}
	if (last_sep == 0)
	{
		return;
	}
	dir = (dd_string){typed.p, last_sep};
	prefix = (dd_string){typed.p + last_sep, typed.len - last_sep};

	sys_dir_iter it = {0};
	if (sys_dir_open(dir, &it, NULL) != DD_OK)
	{
		return;
	}
	sys_dir_entry entries[32];
	char names_buf[4096];
	size_t count = 0;
	uint32_t emitted = 0;
	while (emitted < 32 &&
	       sys_dir_next(&it, (sys_dir_entries){entries, 32}, dd_slice_of(names_buf, sizeof names_buf), &count, NULL) ==
	           DD_OK &&
	       count > 0)
	{
		for (size_t i = 0; i < count && emitted < 32; i++)
		{
			const sys_dir_entry* entry = &entries[i];
			if (entry->info.kind != SYS_KIND_DIRECTORY)
			{
				continue;
			}
			if (prefix.len > 0 && !str_istarts_with(entry->name, prefix))
			{
				continue;
			}
			char full_buf[IW3_PATH_CAP];
			const dd_string full_path = iw3_path_combine(dir, entry->name, dd_slice_of(full_buf, sizeof full_buf));
			if (full_path.len > 0)
			{
				ui_choice c = {
					.text = full_path,
					.icon = IW3_ICON_FOLDER,
					.item = (uint64_t)emitted + 1u,
				};
				(void)ui_reply_choice(reply, &c);
				emitted++;
			}
		}
	}
	sys_dir_close(&it);
}

/* ---- Sync ---------------------------------------------------------------------------------------------------- */

static void icon_only(ui_button_state* button, bool compact)
{
	if (compact)
	{
		button->control.flags |= UI_BUTTON_ICON_ONLY;
	}
	else
	{
		button->control.flags &= ~(uint64_t)UI_BUTTON_ICON_ONLY;
	}
}

/* Admit in priority order. A group that misses its budget also excludes lower priorities. */
static bool fits(int32_t* room, int32_t cost)
{
	*room -= cost;
	return *room >= 0;
}

static ui_metrics task_button_metrics(void)
{
	ui_window* w = iw3_frame_window();
	const ui_app_def* tables = w != NULL ? ui_window_tables(w) : NULL;
	ui_theme theme;
	if (tables != NULL && tables->theme != NULL)
	{
		ui_theme_resolve(tables->theme, &theme);
	}
	else
	{
		ui_theme_defaults(true, &theme);
	}
	return theme.metrics;
}

/* Budget for the flat button's label, glyph, gap and padding before deciding what goes into More. */
static int32_t task_button_width(dd_string label, uint32_t icon, const ui_metrics* metrics)
{
	if (label.len == 0)
	{
		return (int32_t)metrics->control;
	}
	const int32_t icon_width = icon != 0 ? (int32_t)metrics->icon + (int32_t)metrics->gap : 0;
	draw_text_cache* cache = pf_text_cache();
	draw_font font = 0;
	draw_font_desc desc;
	memset(&desc, 0, sizeof desc);
	desc.family = dd_string_cstr("sans-serif");
	desc.size = (float)IW3_TASK_FONT;
	desc.weight = 400;
	ld_size size = {0, 0};
	if (cache == NULL || draw_font_make(cache, &desc, &font) != DD_OK ||
	    draw_text_measure(cache, font, DRAW_TEXT_SINGLE_LINE, label, INT32_MAX, 0, &size) != DD_OK)
	{
		return IW3_TASK_WIDTH + icon_width;
	}
	const int32_t width = size.width + 2 * (int32_t)metrics->pad_x + icon_width;
	return width < IW3_TASK_MAX_WIDTH ? width : IW3_TASK_MAX_WIDTH;
}

static void title_layout(float width)
{
	static const struct
	{
		uint32_t id;
		iw3_command command;
	} shortcuts[] = {
		{IW3_TITLE_PARENT, IW3_CMD_PARENT},     {IW3_TITLE_OPEN_FOLDER, IW3_CMD_OPEN_FOLDER},
		{IW3_TITLE_FORWARD, IW3_CMD_FORWARD},   {IW3_TITLE_REFRESH, IW3_CMD_REFRESH},
		{IW3_TITLE_FAVORITE, IW3_CMD_FAVORITE}, {IW3_TITLE_NEW_VERSION, IW3_CMD_NEW_VERSION},
	};
	ui_view* view = &title_state.view;
	const bool browse = !title_state.task;
	const int32_t inner = (width > 0 ? (int32_t)width : INT32_MAX) - 2 * IW3_TITLE_PAD;
	int32_t room = inner - 2 * IW3_TITLE_GAP - IW3_TITLE_LOGO - 3 * IW3_CAPTION_BUTTON - 2 * IW3_CAPTION_GAP -
	               2 * (IW3_TITLE_BUTTON + IW3_TITLE_GROUP_GAP) - IW3_TITLE_ADDRESS_ROOM;
	for (size_t i = 0; i < sizeof shortcuts / sizeof shortcuts[0]; ++i)
	{
		ui_show(view, shortcuts[i].id,
		        browse && iw3_command_visible(shortcuts[i].command) &&
		            fits(&room, IW3_TITLE_BUTTON + IW3_TITLE_NAV_GAP));
	}
	ui_show(view, IW3_TITLE_BRAND, true);
	ui_show(view, IW3_TITLE_BRAND_NAME, browse && room >= IW3_TITLE_NAME_WIDTH + IW3_TITLE_GROUP_GAP);
	ui_show(view, IW3_TITLE_NAVIGATION, browse);
	ui_show(view, IW3_TITLE_BACK, browse);
	ui_show(view, IW3_TITLE_ADDRESS, browse);
	ui_show(view, IW3_TITLE_VIEW_TITLE, !browse);
	ui_show(view, IW3_TITLE_MENU, browse);
	ui_show(view, IW3_TITLE_MINIMISE, browse);
	ui_show(view, IW3_TITLE_CLOSE, browse);
	ui_show(view, IW3_TITLE_TASK_CLOSE, !browse);
	if (!browse)
	{
		const ui_metrics metrics = task_button_metrics();
		const int32_t close = task_button_width(iw3_cs("Close"), IW3_ICON_BACK, &metrics);
		icon_only(&title_state.task_close,
		          inner < 2 * IW3_TITLE_GAP + IW3_TITLE_LOGO + IW3_CAPTION_BUTTON + IW3_CAPTION_GAP + close);
	}
}

static void browser_layout(int32_t room, const ui_metrics* metrics)
{
	ui_view* view = &status_state.view;
	const bool browse = !status_state.task_active;
	const int32_t icon = metrics->control;
	const int32_t step = icon + IW3_TASK_GAP;
	/* Playback and a two-control span for the status text come before optional groups. */
	room -= 3 * icon;
	ui_show(view, IW3_STATUS_LEADING, browse);
	ui_show(view, IW3_STATUS_PLAYBACK, browse);
	const bool videos = iw3_command_visible(IW3_CMD_FILTER_VIDEOS);
	const bool audio = iw3_command_visible(IW3_CMD_FILTER_AUDIO);
	const struct
	{
		int32_t cost;
		uint32_t ids[3];
	} groups[] = {
		{3 * step - IW3_TASK_GAP, {IW3_STATUS_ZOOM_OUT, IW3_STATUS_FIT, IW3_STATUS_ZOOM_IN}},
		{step, {IW3_STATUS_SORT}},
		{2 * step, {IW3_STATUS_VIEW_DETAILS, IW3_STATUS_VIEW_THUMBNAILS}},
		{step * (1 + videos + audio), {IW3_STATUS_PHOTOS_ONLY, IW3_STATUS_FILTER_VIDEOS, IW3_STATUS_FILTER_AUDIO}},
		{IW3_SIZE_WIDTH + IW3_TASK_GAP, {IW3_STATUS_ITEM_SIZE}},
		{step, {IW3_STATUS_OPTIONS}},
		{step, {IW3_STATUS_OPEN_WITH}},
		{step, {IW3_STATUS_TOOLS}},
		{iw3_command_visible(IW3_CMD_OTHER_SCREEN) ? step : 0, {IW3_STATUS_OTHER_SCREEN}},
	};
	bool browser = false;
	for (size_t i = 0; i < sizeof groups / sizeof groups[0]; ++i)
	{
		const bool show = browse && groups[i].cost != 0 && fits(&room, groups[i].cost);
		for (size_t j = 0; j < sizeof groups[i].ids / sizeof groups[i].ids[0] && groups[i].ids[j] != 0; ++j)
		{
			const uint32_t id = groups[i].ids[j];
			ui_show(view, id,
			        show && (id != IW3_STATUS_FILTER_VIDEOS || videos) && (id != IW3_STATUS_FILTER_AUDIO || audio));
			browser |= show && id == IW3_STATUS_FIT;
		}
	}
	ui_show(view, IW3_STATUS_BROWSER, browser);
	const int32_t chevron = metrics->gap + (3 * metrics->icon + 3) / 4;
	const int32_t sort = task_button_width(iw3_cs(status_state.sort_text), IW3_ICON_SORT, metrics) + chevron;
	icon_only(&status_state.sort, !browse || !fits(&room, iw3_min_i32(sort, IW3_SORT_WIDTH) - icon));
	const bool labels = browse && fits(&room, (1 + videos + audio) * (IW3_FILTER_WIDTH - icon));
	icon_only(&status_state.photos_only, !labels);
	icon_only(&status_state.filter_videos, !labels);
	icon_only(&status_state.filter_audio, !labels);
}

static void status_layout(float width)
{
	ui_view* view = &status_state.view;
	int32_t room = (width > 0 ? (int32_t)width : INT32_MAX) - 2 * (IW3_STATUS_PAD + IW3_STATUS_GAP);
	const ui_metrics metrics = task_button_metrics();
	if ((status_state.progress.control.flags & UI_HIDDEN) == 0)
	{
		room -= IW3_PROGRESS_WIDTH + (status_state.processing ? 0 : IW3_STATUS_GAP);
	}
	if ((status_state.drop_undo.control.flags & UI_HIDDEN) == 0)
	{
		const int32_t undo = task_button_width(iw3_cs("Undo"), IW3_ICON_UNDO, &metrics);
		const bool compact = room < undo + IW3_STATUS_GAP + 3 * metrics.control;
		icon_only(&status_state.drop_undo, compact);
		room -= IW3_STATUS_GAP + (compact ? metrics.control : undo);
	}
	browser_layout(room, &metrics);
	icon_only(&status_state.cancel,
	          status_state.processing && room < task_button_width(iw3_cs("Cancel"), IW3_ICON_CANCEL, &metrics));
	uint32_t count = 0;
	uint32_t indices[IW3_TOOLBAR_MAX_ENTRIES];
	int32_t widths[IW3_TOOLBAR_MAX_ENTRIES];
	int32_t total = 0;
	bool has_preview = false;
	bool more_only = false;
	for (uint32_t i = 0; i < status_state.task_count; ++i)
	{
		const iw3_command cmd = (iw3_command)status_state.task_commands[i];
		if (cmd == IW3_CMD_EDIT_PREVIEW)
		{
			has_preview = true;
		}
		else if (cmd == IW3_CMD_EDIT_SAVE_CLOSE)
		{
			more_only = true;
		}
		else
		{
			indices[count] = i;
			widths[count] = task_button_width(iw3_command_toolbar_text(cmd), iw3_command_icon(cmd), &metrics);
			total += widths[count] + (count != 0 ? IW3_TASK_GAP : 0);
			++count;
		}
	}
	const int32_t preview_width = has_preview ? task_button_width(iw3_command_toolbar_text(IW3_CMD_EDIT_PREVIEW),
	                                                              IW3_ICON_PREVIEW, &metrics) +
	                                                (count != 0 ? IW3_TASK_GAP : 0)
	                                          : 0;
	const int32_t more_width = IW3_TASK_MORE_WIDTH + IW3_TASK_GAP;
	bool preview = has_preview;
	uint32_t keep = count;
	if (count + (has_preview ? 1u : 0u) > 1 && total + preview_width + (more_only ? more_width : 0) > room)
	{
		int32_t fit = room - more_width;
		if (has_preview && count != 0)
		{
			preview = preview_width + widths[count - 1] <= fit;
			fit -= preview ? preview_width : 0;
		}
		int32_t used = 0;
		keep = 0;
		for (uint32_t i = count; i > 0; --i)
		{
			const int32_t next = used + widths[i - 1] + (keep != 0 ? IW3_TASK_GAP : 0);
			if (keep != 0 && next > fit)
			{
				break;
			}
			used = next;
			++keep;
		}
	}
	const uint32_t drop = count - keep;
	const uint32_t first_kept = keep != 0 ? indices[drop] : status_state.task_count;
	status_state.overflow_count = 0;
	for (uint32_t i = 0; i < status_state.task_count; ++i)
	{
		const uint32_t cmd = status_state.task_commands[i];
		if (cmd == IW3_CMD_EDIT_SAVE_CLOSE || (cmd == IW3_CMD_EDIT_PREVIEW ? !preview : i < first_kept))
		{
			status_state.overflow_commands[status_state.overflow_count++] = cmd;
		}
	}
	const bool repeat_changed = status_state.task_repeat.count != keep;
	status_state.task_repeat.count = keep;
	for (uint32_t i = 0; i < keep; ++i)
	{
		const iw3_command cmd = (iw3_command)status_state.task_commands[indices[drop + i]];
		iw3_toolbar_button_item* item = &status_state.task_items[i];
		item->command = (uint32_t)cmd;
		item->button.icon = iw3_command_icon(cmd);
		iw3_text_copy(dd_slice_of(item->text, sizeof item->text), iw3_command_toolbar_text(cmd));
		item->button.control.flags &= ~((uint64_t)UI_DISABLED | UI_BUTTON_ICON_ONLY);
		if (!iw3_command_enabled(cmd))
		{
			item->button.control.flags |= UI_DISABLED;
		}
		if (i + 1 == keep && item->button.icon != 0 &&
		    widths[drop + i] + (status_state.overflow_count != 0 ? more_width : 0) > room)
		{
			icon_only(&item->button, true);
		}
	}
	if (repeat_changed)
	{
		ui_update(view, IW3_STATUS_TASK_REPEAT);
	}
	ui_show(view, IW3_STATUS_TASK, keep != 0 || preview || status_state.overflow_count != 0);
	ui_show(view, IW3_STATUS_EDIT_PREVIEW, preview);
	ui_show(view, IW3_STATUS_MORE, status_state.overflow_count != 0);
	ui_show(view, IW3_STATUS_CANCEL, status_state.processing);
}

void iw3_toolbar_sync(void)
{
	const iw3_app_state* app = iw3_app_state_get();
	const bool task_active = iw3_frame_task_active();
	const iw3_view_ops* ops = iw3_frame_view_ops(app->active_view);

	/* Title bar */
	title_state.task = task_active;
	title_layout(title_state.view.bounds.width);

	if (task_active && ops != NULL && ops->title != NULL)
	{
		const dd_string t = ops->operation_name != NULL ? ops->operation_name(NULL) : ops->title(NULL);
		iw3_text_copy(dd_slice_of(title_state.view_title_text, sizeof title_state.view_title_text), t);
	}
	else
	{
		rebuild_breadcrumbs(app->folder);
	}

	ui_update_view(&title_state.view);

	/* Status bar */
	status_state.task_active = task_active;
	const iw3_view_progress progress = task_active && ops != NULL && ops->progress != NULL ? ops->progress(NULL)
	                                                                                       : (iw3_view_progress){0};
	status_state.processing = progress.shown;

	const bool show_drop = !task_active && !app->file_operation_active && status_state.drop_result[0] != '\0' &&
	                       iw3_undo_history_matches_last(app->undo_history, status_state.drop_recovery);
	ui_show(&status_state.view, IW3_STATUS_DROP_UNDO, show_drop);
	if (show_drop)
	{
		iw3_text_copy(dd_slice_of(status_state.status_text, sizeof status_state.status_text),
		              iw3_cs(status_state.drop_result));
	}
	else if (task_active && ops != NULL && ops->status != NULL)
	{
		iw3_text_copy(dd_slice_of(status_state.status_text, sizeof status_state.status_text), ops->status(NULL));
	}
	else
	{
		iw3_text_copy(dd_slice_of(status_state.status_text, sizeof status_state.status_text), iw3_cs(app->status_text));
	}

	if (progress.shown)
	{
		status_state.progress.indeterminate = progress.total <= 0;
		status_state.progress.value = progress.total > 0 ? (double)progress.done / (double)progress.total : 0.0;
		ui_show(&status_state.view, IW3_STATUS_PROGRESS, true);
	}
	else if (!task_active && app->scanning)
	{
		status_state.progress.indeterminate = 1;
		status_state.progress.value = 0.0;
		ui_show(&status_state.view, IW3_STATUS_PROGRESS, true);
	}
	else if (!task_active && app->progress_percent < 100)
	{
		status_state.progress.indeterminate = 0;
		status_state.progress.value = (double)app->progress_percent / 100.0;
		ui_show(&status_state.view, IW3_STATUS_PROGRESS, true);
	}
	else
	{
		ui_show(&status_state.view, IW3_STATUS_PROGRESS, false);
	}

	snprintf(status_state.photos_only_text, sizeof status_state.photos_only_text, "%zu photos",
	         app->collection.photo_count);
	snprintf(status_state.filter_videos_text, sizeof status_state.filter_videos_text, "%zu videos",
	         app->collection.video_count);
	snprintf(status_state.filter_audio_text, sizeof status_state.filter_audio_text, "%zu audio",
	         app->collection.audio_count);
	iw3_text_copy(dd_slice_of(status_state.sort_text, sizeof status_state.sort_text),
	              iw3_command_toolbar_text(IW3_CMD_SORT));

	if (!status_state.item_size_dragging)
	{
		status_state.item_size.value = (double)app->thumbnail_size;
	}

	/* Task bar buttons from active task's iw3_view_bars */
	status_state.task_count = 0;
	if (task_active && !progress.shown && ops != NULL && ops->bars != NULL)
	{
		const iw3_view_bars* bars = ops->bars(NULL);
		if (bars != NULL)
		{
			for (uint32_t i = 0; i < bars->bottom_count && status_state.task_count < IW3_TOOLBAR_MAX_ENTRIES; ++i)
			{
				const uint32_t cmd = bars->bottom[i].command;
				if (cmd == 0 || !iw3_command_visible((iw3_command)cmd))
				{
					continue;
				}
				status_state.task_commands[status_state.task_count++] = cmd;
			}
		}
	}

	status_layout(status_state.view.bounds.width);
	ui_update_view(&status_state.view);
}

void iw3_toolbar_show_drop_result(dd_string text, dd_string recovery_folder)
{
	if (ui_view_timer(&status_state.view, IW3_STATUS_DROP_TIMER, 8000) != DD_OK)
	{
		iw3_frame_set_status(iw3_cs("Transfer"), text);
		return;
	}
	iw3_text_copy(dd_slice_of(status_state.drop_result, sizeof status_state.drop_result), text);
	status_state.drop_recovery = recovery_folder;
	iw3_toolbar_sync();
}

void iw3_toolbar_focus_address(void)
{
	if (iw3_frame_task_active())
	{
		return;
	}
	title_state.address.editing = 1;
	ui_update(&title_state.view, IW3_TITLE_ADDRESS);
	(void)ui_focus(&title_state.view, IW3_TITLE_ADDRESS);
}

dd_string iw3_toolbar_address_text(void)
{
	return iw3_text_of(dd_view_u8_make((const uint8_t*)title_state.address_text, sizeof title_state.address_text));
}

void iw3_toolbar_set_address_text(dd_string text)
{
	iw3_text_copy(dd_slice_of(title_state.address_text, sizeof title_state.address_text), text);
	ui_update(&title_state.view, IW3_TITLE_ADDRESS);
}

/* ---- View callbacks ------------------------------------------------------------------------------------------ */

static bool open_crumb_child(dd_string parent, uint64_t key)
{
	sys_dir_iter it = {0};
	if (sys_dir_open(parent, &it, NULL) != DD_OK)
	{
		return false;
	}

	sys_dir_entry entries[32];
	char names_buf[4096];
	char full_buf[IW3_PATH_CAP];
	size_t count = 0;
	while (sys_dir_next(&it, (sys_dir_entries){entries, 32}, dd_slice_of(names_buf, sizeof names_buf), &count, NULL) ==
	           DD_OK &&
	       count > 0)
	{
		for (size_t j = 0; j < count; j++)
		{
			const dd_string full_path = iw3_path_combine(parent, entries[j].name,
			                                             dd_slice_of(full_buf, sizeof full_buf));
			if (full_path.len > 0 && iw3_item_key(full_path) == key)
			{
				sys_dir_close(&it);
				iw3_frame_open_folder(full_path, true, true, iw3_string_empty());
				return true;
			}
		}
	}
	sys_dir_close(&it);
	return false;
}

static void load_brand_icon(void)
{
	draw_textures* textures = pf_textures();
	if (textures == NULL)
	{
		return;
	}
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const pf_image_block* image = NULL;
	dd_status st = pf_image_app_icon(&pack, &scratch, &image);
	dd_arena_free(&scratch);
	if (st == DD_OK)
	{
		const dd_image_view pixels = pf_image_view(image);
		st = draw_textures_put(textures, pixels, &title_state.brand_icon.texture);
		title_state.brand_icon.size = (ld_size){pixels.width, pixels.height};
		dd_block_free(&image->header, iw3_alloc());
	}
	if (st != DD_OK)
	{
		iw3_log(iw3_cs("title icon"), dd_status_name(st));
	}
}

uint32_t iw3_toolbar_title_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	switch (e->type)
	{
	case UI_EV_OPENED: load_brand_icon(); break;

	case UI_EV_RESIZED:
		title_layout(e->in.size.width);
		ui_update_view(view);
		return UI_DONE;

	case UI_EV_CLOSED:
		if (title_state.brand_icon.texture.generation != 0 && pf_textures() != NULL)
		{
			draw_textures_remove(pf_textures(), title_state.brand_icon.texture);
		}
		title_state.brand_icon.texture = (draw_texture_ref){0};
		break;

	case UI_EV_SELECT:
		if (e->id == IW3_TITLE_ADDRESS && e->item >= 1 && e->item < title_state.address.count)
		{
			const dd_string path = title_state.crumb_paths[e->item - 1];
			if (path.len > 0)
			{
				iw3_frame_open_folder(path, true, true, iw3_string_empty());
			}
			return UI_DONE;
		}
		if (e->id == IW3_TITLE_ADDRESS && e->item == title_state.address.count)
		{
			return UI_DONE;
		}
		break;

	case UI_EV_COMMIT:
		if (e->id == IW3_TITLE_ADDRESS)
		{
			const dd_string typed = e->in.text;
			title_state.address.editing = 0;
			ui_update(view, IW3_TITLE_ADDRESS);
			iw3_frame_focus_view();
			if (typed.len > 0)
			{
				sys_path_state st = {0};
				if (sys_path_state_get(typed, &st, NULL) == DD_OK && st.presence == SYS_PRESENCE_FOUND)
				{
					if ((st.flags & SYS_STATE_DIRECTORY) != 0)
					{
						iw3_frame_open_folder(typed, true, true, iw3_string_empty());
					}
					else
					{
						const dd_string parent = sys_path_folder(typed);
						if (parent.len > 0)
						{
							iw3_frame_open_folder(parent, true, true, typed);
						}
					}
				}
				else
				{
					char msg[IW3_MESSAGE_CAP];
					snprintf(msg, sizeof msg, "No folder or file is at %.*s", (int)typed.len, (const char*)typed.p);
					iw3_frame_show_error(iw3_cs("Go to folder"), iw3_cs(msg));
				}
			}
			return UI_DONE;
		}
		break;

	case UI_EV_OPEN:
		if (e->id == IW3_TITLE_ADDRESS && e->item != 0)
		{
			const uint32_t idx = (uint32_t)e->in.value;
			if (idx < title_state.address.count)
			{
				(void)open_crumb_child(title_state.crumb_paths[idx], e->item);
			}
			return UI_DONE;
		}
		break;

	case UI_EV_COMMAND:
		if (e->id != 0 && e->id < UI_CMD_FIRST)
		{
			if (iw3_commands_run((iw3_command)e->id, e->item))
			{
				iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
				return UI_DONE;
			}
		}
		else if (e->id == 0 && e->in.value == IW3_TITLE_ADDRESS && e->item != 0)
		{
			/* Subfolder chosen from breadcrumb chevron menu */
			for (uint32_t i = 0; i < title_state.address.count; i++)
			{
				if (open_crumb_child(title_state.crumb_paths[i], e->item))
				{
					return UI_DONE;
				}
			}
		}
		break;

	case UI_Q_MENU:
		if (e->id == IW3_TITLE_ADDRESS && e->item >= 1 && e->item <= title_state.address.count)
		{
			answer_crumb_children(title_state.crumb_paths[e->item - 1], reply);
			return UI_ANSWERED;
		}
		if (iw3_commands_query_menu((uint32_t)e->in.value, e->item, reply))
		{
			return UI_ANSWERED;
		}
		break;

	case UI_Q_COMPLETIONS:
		if (e->id == IW3_TITLE_ADDRESS)
		{
			answer_path_completions(e->in.text, reply);
			return UI_ANSWERED;
		}
		break;

	default: break;
	}

	return iw3_frame_common_event(view, e, reply);
}

uint32_t iw3_toolbar_status_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	switch (e->type)
	{
	case UI_EV_TIMER:
		if (e->id == IW3_STATUS_DROP_TIMER)
		{
			status_state.drop_result[0] = '\0';
			(void)ui_view_timer(view, IW3_STATUS_DROP_TIMER, 0);
			iw3_toolbar_sync();
			return UI_DONE;
		}
		break;

	case UI_EV_RESIZED:
		status_layout(e->in.size.width);
		ui_update_view(view);
		return UI_DONE;

	case UI_EV_PRESS:
		if (e->id == IW3_STATUS_DROP_UNDO)
		{
			const bool matches = iw3_undo_history_matches_last(iw3_app_state_get()->undo_history,
			                                                   status_state.drop_recovery);
			if (matches && iw3_commands_run(IW3_CMD_UNDO, 0))
			{
				status_state.drop_result[0] = '\0';
				iw3_toolbar_sync();
			}
			return UI_DONE;
		}
		if (e->id == IW3_STATUS_TASK_BUTTON && e->item < status_state.task_repeat.count)
		{
			const uint32_t cmd = status_state.task_items[e->item].command;
			if (cmd != 0)
			{
				iw3_commands_run((iw3_command)cmd, 0);
				iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
				return UI_DONE;
			}
		}
		break;

	case UI_EV_CHANGE:
		if (e->id == IW3_STATUS_ITEM_SIZE)
		{
			status_state.item_size_dragging = true;
			const int32_t pos = (int32_t)(e->in.number + 0.5);
			int32_t diff = pos - iw3_frame_thumbnail_size();
			if (diff < 0)
			{
				diff = -diff;
			}
			if (diff >= 8)
			{
				iw3_frame_set_thumbnail_size(pos);
			}
			return UI_DONE;
		}
		break;

	case UI_EV_COMMIT:
		if (e->id == IW3_STATUS_ITEM_SIZE)
		{
			status_state.item_size_dragging = false;
			iw3_frame_set_thumbnail_size((int32_t)(e->in.number + 0.5));
			return UI_DONE;
		}
		break;

	case UI_Q_MENU:
		if ((uint32_t)e->in.value == IW3_DYN_MENU_TASK_MORE)
		{
			for (uint32_t i = 0; i < status_state.overflow_count; ++i)
			{
				const iw3_command cmd = (iw3_command)status_state.overflow_commands[i];
				const ui_choice choice = {
					.text = cmd == IW3_CMD_EDIT_SAVE_CLOSE ? iw3_cs("Save && close") : iw3_command_toolbar_text(cmd),
					.command = (uint32_t)cmd,
					.icon = iw3_command_icon(cmd),
					.flags = (iw3_command_enabled(cmd) ? 0u : (uint32_t)UI_CHOICE_DISABLED) |
				             (iw3_command_checked(cmd) ? (uint32_t)UI_CHOICE_CHECKED : 0u),
				};
				(void)ui_reply_choice(reply, &choice);
			}
			return UI_ANSWERED;
		}
		if (iw3_commands_query_menu((uint32_t)e->in.value, e->item, reply))
		{
			return UI_ANSWERED;
		}
		break;

	case UI_EV_COMMAND:
		if (e->id == 0 && e->in.value != 0)
		{
			if (iw3_commands_run_dynamic((uint32_t)e->in.value, e->item))
			{
				iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
				return UI_DONE;
			}
		}
		break;

	default: break;
	}

	return iw3_frame_common_event(view, e, reply);
}
