// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application frame. Startup and shutdown, CLI parsing (/test, --test, -profile, -mcp, -tool:,
// --screenshot), settings load and save, the main window's slots and views, draining view invalidation in
// dependency order, keyboard routing, folder scanning, dimension probing, full screen, other screen, and dialogs.
// Startup and main-window behavior carry forward Main.cpp and MainWindow.cpp.

#include "app.h"

#include "app_commands.h"
#include "app_crash_report.h"
#include "app_diagnostics.h"
#include "app_internal.h"
#include "app_mcp.h"
#include "app_resources.h"
#include "app_screenshot.h"
#include "app_settings.h"
#include "app_text.h"
#include "app_theme.h"
#include "app_toolbar.h"
#include "app_tools.h"
#include "app_undo.h"
#include "app_updates.h"
#include "app_util.h"
#include "app_version.h"
#include "av_player.h"
#include "av_sid.h"
#include "files.h"
#include "iw3_async.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/platform/dialogs.h"
#include "libdesktop/platform/image.h"
#include "libdesktop/platform/input.h"
#include "libdesktop/platform/post.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/known.h"
#include "libdesktop/sys/launch.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/date.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/ui/agent.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/command.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/window.h"
#include "libdesktop/web/client.h"
#include "libdesktop/web/crash.h"
#include "model.h"
#include "model_items.h"
#include "ui_dialog.h"
#include "ui_elements.h"
#include "ui_view.h"
#include "view_batch.h"
#include "view_edit.h"
#include "view_folder_tree.h"
#include "view_items.h"
#include "view_media.h"
#include "view_mode_bar.h"
#include "view_rename.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum
{
	IW3_POST_TOKEN_INVALIDATE = 0x4957494E, /* "IWIN" */
	IW3_TIMER_TICK = 1,
	IW3_TICK_INTERVAL_MS = 50,
	/* --screenshot's, on the mailbox view: the window is saved this long after it opens, once its folder has loaded. */
	IW3_TIMER_SCREENSHOT = 0x4902,
	IW3_SCREENSHOT_DELAY_MS = 10000,
	IW3_MAX_MONITORS = 16
};

static iw3_app_state state = {
	.show_tree = true,
	.show_mode_bar = true,
	.fit_image = true,
	.thumbnail_size = 128,
	.folder_tree_width = 230,
	.saved_splitter_pos = -1,
	.progress_percent = 100,
};

/* The test program's runner, which iw3_app_config was given; NULL in the application. */
static iw3_app_test_fn* g_tests;
static ui_window* s_test_window;
static iw3_window_close_test_fn* s_test_window_close;
static void* s_test_window_ctx;

static const ui_slot main_slots[] = {
	{.slot = IW3_SLOT_TITLE, .dock = UI_TOP},
	{.slot = IW3_SLOT_STATUS, .dock = UI_BOTTOM},
	{.slot = IW3_SLOT_MODE_BAR, .dock = UI_LEFT},
	{.slot = IW3_SLOT_FOLDER_TREE, .dock = UI_LEFT, .split = {.initial = 230, .min = 140, .max = 1000}},
	{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL},
};

iw3_app_state* iw3_app_state_get(void)
{
	return &state;
}

/* ---- Accessors ----------------------------------------------------------------------------------------------- */

struct iw3_av_player* iw3_app_player(void)
{
	struct iw3_av_player* items_player = iw3_view_items_player();
	return items_player != NULL ? items_player : state.player;
}

struct iw3_tools_table* iw3_app_tools(void)
{
	return (struct iw3_tools_table*)&state.tools;
}

struct iw3_undo_history* iw3_app_undo_history(void)
{
	return state.undo_enabled ? state.undo_history : NULL;
}

static void atomic_or_u32(uint32_t* p, uint32_t bits)
{
	uint32_t cur = sys_atomic_load_u32(p);
	while (!sys_atomic_compare_exchange_u32(p, &cur, cur | bits))
	{
	}
}

static bool folder_exists(dd_string path)
{
	sys_path_state st = {0};
	return sys_path_state_get(path, &st, NULL) == DD_OK && st.presence == SYS_PRESENCE_FOUND &&
	       (st.flags & SYS_STATE_DIRECTORY) != 0;
}

static bool file_exists(dd_string path)
{
	sys_path_state st = {0};
	return sys_path_state_get(path, &st, NULL) == DD_OK && st.presence == SYS_PRESENCE_FOUND &&
	       (st.flags & SYS_STATE_DIRECTORY) == 0;
}

static void read_window_placement(const sys_settings* store, pf_placement* out)
{
	memset(out, 0, sizeof *out);
	if (store == NULL)
	{
		return;
	}
	int32_t left = 0;
	int32_t top = 0;
	int32_t right = 0;
	int32_t bottom = 0;
	bool maximised = false;
	const dd_string sec = iw3_cs("Placement");
	if (sys_settings_get_i32(store, sec, iw3_cs("window_left"), &left) &&
	    sys_settings_get_i32(store, sec, iw3_cs("window_top"), &top) &&
	    sys_settings_get_i32(store, sec, iw3_cs("window_right"), &right) &&
	    sys_settings_get_i32(store, sec, iw3_cs("window_bottom"), &bottom) && right > left && bottom > top)
	{
		(void)sys_settings_get_bool(store, sec, iw3_cs("window_maximised"), &maximised);
		out->bounds = (ld_rect){left, top, right, bottom};
		out->maximised = maximised;
		out->valid = true;
	}
}

static void save_window_placement(sys_settings* store)
{
	if (store == NULL || !iw3_frame_is_open())
	{
		return;
	}
	pf_window_info info;
	memset(&info, 0, sizeof info);
	if (pf_window_get(IW3_WINDOW_MAIN, &info) != DD_OK || !info.placement.valid)
	{
		return;
	}
	const dd_string sec = iw3_cs("Placement");
	(void)sys_settings_set_i32(store, sec, iw3_cs("window_left"), info.placement.bounds.left);
	(void)sys_settings_set_i32(store, sec, iw3_cs("window_top"), info.placement.bounds.top);
	(void)sys_settings_set_i32(store, sec, iw3_cs("window_right"), info.placement.bounds.right);
	(void)sys_settings_set_i32(store, sec, iw3_cs("window_bottom"), info.placement.bounds.bottom);
	(void)sys_settings_set_bool(store, sec, iw3_cs("window_maximised"), info.placement.maximised);
}

iw3_image_save_format iw3_app_paste_image_format(void)
{
	return state.paste_image_format;
}

bool iw3_app_is_closing(void)
{
	return sys_atomic_load_u32(&state.closing) != 0;
}

ui_window* iw3_frame_window(void)
{
	return s_test_window != NULL ? s_test_window : pf_window_ui(IW3_WINDOW_MAIN);
}

void iw3_frame_set_window_test_host(ui_window* window, iw3_window_close_test_fn* close, void* ctx)
{
	LD_CHECK(window == NULL || close != NULL);
	s_test_window = window;
	s_test_window_close = close;
	s_test_window_ctx = ctx;
}

bool iw3_frame_has_window_test_host(void)
{
	return s_test_window != NULL;
}

bool iw3_frame_is_open(void)
{
	return pf_window_exists(IW3_WINDOW_MAIN);
}

dd_string iw3_frame_folder(void)
{
	return state.folder;
}

iw3_collection_state* iw3_frame_collection(void)
{
	return &state.collection;
}

iw3_view_type iw3_frame_active_view(void)
{
	return state.active_view;
}

bool iw3_frame_is_full_screen(void)
{
	return state.fullscreen;
}

int32_t iw3_frame_thumbnail_size(void)
{
	return state.thumbnail_size;
}

uint32_t iw3_frame_detail_kinds(void)
{
	return state.detail_kinds;
}

bool iw3_frame_verbose_metadata(void)
{
	return state.verbose_metadata;
}

bool iw3_frame_folder_tree_shown(void)
{
	return !state.fullscreen && !state.zoom_mode && !iw3_frame_task_active() && state.show_tree;
}

bool iw3_frame_mode_bar_shown(void)
{
	return !state.fullscreen && !state.zoom_mode && !iw3_frame_task_active() && state.show_mode_bar;
}

bool iw3_frame_other_screen_shown(void)
{
	return state.other_screen_shown;
}

bool iw3_frame_other_screen_left(void)
{
	return state.other_screen_left;
}

bool iw3_frame_zoom_mode(void)
{
	return state.zoom_mode;
}

dd_string iw3_frame_available_version(void)
{
	return iw3_cs(state.available_version);
}

bool iw3_frame_file_operation_active(void)
{
	return state.file_operation_active;
}

bool iw3_frame_checking_for_updates(void)
{
	return state.checking_for_updates;
}

/* ---- View ops routing ---------------------------------------------------------------------------------------- */

const iw3_view_ops* iw3_frame_view_ops(iw3_view_type type)
{
	switch (type)
	{
	case IW3_VIEW_TYPE_NONE: return NULL;
	case IW3_VIEW_TYPE_ITEMS:
	case IW3_VIEW_TYPE_MEDIA: return &iw3_view_items_ops;
	case IW3_VIEW_TYPE_EDIT: return &iw3_view_edit_ops;
	case IW3_VIEW_TYPE_CONVERT: return &iw3_view_batch_ops;
	case IW3_VIEW_TYPE_RENAME: return &iw3_view_rename_ops;
	case IW3_VIEW_TYPE_MEDIA_EDIT:
	case IW3_VIEW_TYPE_OPTIONS: break;
	}
	return NULL;
}

void iw3_frame_view_changed(iw3_view_type view)
{
	if (view == state.active_view)
	{
		return;
	}
	iw3_view_state* const vs = iw3_view_state_instance();
	const iw3_view_ops* old_ops = iw3_frame_view_ops(state.active_view);
	const iw3_view_ops* new_ops = iw3_frame_view_ops(view);
	if (old_ops != new_ops && old_ops != NULL && old_ops->deactivate != NULL)
	{
		old_ops->deactivate(vs);
	}
	state.active_view = view;
	ui_window* w = iw3_frame_window();
	if (w != NULL && new_ops != NULL)
	{
		if (old_ops != new_ops)
		{
			(void)ui_window_set_view(w, IW3_SLOT_CLIENT, new_ops->view(), new_ops->fn, NULL);
			if (new_ops->activate != NULL)
			{
				pf_window_info info;
				ld_size ext = {1280, 800};
				if (pf_window_get(IW3_WINDOW_MAIN, &info) == DD_OK)
				{
					ext = info.size;
				}
				new_ops->activate(vs, ext);
			}
		}
		iw3_frame_focus_view();
	}
	iw3_frame_update_bars();
	iw3_commands_update_state();
}

/* ---- Status & errors ----------------------------------------------------------------------------------------- */

void iw3_frame_show_error(dd_string title, dd_string message)
{
	if (iw3_frame_is_open())
	{
		(void)iw3_dialog_message(IW3_ICON_ERROR, title, message, NULL, NULL);
	}
	else
	{
		iw3_log(title, message);
	}
}

void iw3_frame_show_status(void)
{
	iw3_toolbar_sync();
}

void iw3_frame_update_bars(void)
{
	iw3_toolbar_sync();
}

void iw3_frame_set_status(dd_string title, dd_string text)
{
	iw3_text_copy(dd_slice_of(state.status_title, sizeof state.status_title), title);
	iw3_text_copy(dd_slice_of(state.status_text, sizeof state.status_text), text);
	iw3_frame_show_status();
}

void iw3_frame_clear_status(void)
{
	state.status_title[0] = '\0';
	state.status_text[0] = '\0';
	iw3_frame_show_status();
}

void iw3_frame_work_progress(const void* source, int64_t done, int64_t total)
{
	(void)source;
	if (state.information_progress_active)
	{
		return;
	}
	state.progress_percent = total > 0 ? (int32_t)((done < total ? done : total) * 100 / total) : 100;
	iw3_frame_show_status();
}

void iw3_frame_work_finished(const void* source)
{
	(void)source;
	state.progress_percent = 100;
	iw3_frame_show_status();
}

void iw3_frame_update_title(void)
{
	if (!iw3_frame_is_open())
	{
		return;
	}
	const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
	char title_buf[IW3_LINE_CAP];
	if (iw3_frame_task_active() && ops != NULL && ops->title != NULL)
	{
		const dd_string t = ops->title(NULL);
		snprintf(title_buf, sizeof title_buf, "%.*s - ImageWalker 3.0", (int)t.len, (const char*)t.p);
	}
	else if (state.folder.len > 0)
	{
		const dd_string fname = sys_path_file_name(state.folder);
		if (fname.len > 0)
		{
			snprintf(title_buf, sizeof title_buf, "%.*s - ImageWalker 3.0", (int)fname.len, (const char*)fname.p);
		}
		else
		{
			snprintf(title_buf, sizeof title_buf, "%.*s - ImageWalker 3.0", (int)state.folder.len,
			         (const char*)state.folder.p);
		}
	}
	else
	{
		snprintf(title_buf, sizeof title_buf, "ImageWalker 3.0");
	}
	(void)pf_window_set_title(IW3_WINDOW_MAIN, iw3_cs(title_buf));
}

void iw3_frame_update_visibility(void)
{
	ui_window* w = iw3_frame_window();
	if (w == NULL)
	{
		return;
	}
	const bool task = iw3_frame_task_active();
	const bool show_bars = task || (!state.fullscreen && !state.zoom_mode);
	const bool show_modes = !state.fullscreen && !state.zoom_mode && !task && state.show_mode_bar;
	const bool show_tree = !state.fullscreen && !state.zoom_mode && !task && state.show_tree;

	state.show_bars = show_bars;
	ui_window_show_slot(w, IW3_SLOT_TITLE, show_bars);
	ui_window_show_slot(w, IW3_SLOT_STATUS, show_bars);
	ui_window_show_slot(w, IW3_SLOT_MODE_BAR, show_modes);
	ui_window_show_slot(w, IW3_SLOT_FOLDER_TREE, show_tree);
	iw3_commands_update_state();
	iw3_toolbar_sync();
}

void iw3_frame_update_selection_status(void)
{
	if (iw3_frame_task_active())
	{
		return;
	}
	if (state.collection.load_state == IW3_LOAD_FAILED)
	{
		snprintf(state.status_text, sizeof state.status_text, "Could not read %.*s", (int)state.folder.len,
		         (const char*)state.folder.p);
		iw3_frame_show_status();
		return;
	}
	iw3_frame_update_mode_bar();

	const size_t selected = iw3_view_items_selection_count();
	size_t images = 0;
	size_t videos = 0;
	size_t audio = 0;
	size_t folders = 0;
	const iw3_folder_item* vis = (const iw3_folder_item*)state.collection.visible_items.p;
	const size_t vis_count = state.collection.visible_items.count;
	for (size_t i = 0; i < vis_count; i++)
	{
		switch (vis[i].kind)
		{
		case IW3_ITEM_IMAGE: images++; break;
		case IW3_ITEM_VIDEO: videos++; break;
		case IW3_ITEM_AUDIO: audio++; break;
		case IW3_ITEM_FOLDER: folders++; break;
		case IW3_ITEM_DOCUMENT:
		case IW3_ITEM_OTHER: break;
		}
	}
	const size_t other = vis_count - images - videos - audio - folders;
	if (selected > 0)
	{
		(void)iw3_format_selection_count(selected, images, folders, other, videos, audio,
		                                 dd_slice_of(state.status_text, sizeof state.status_text));
	}
	else
	{
		(void)iw3_format_item_count(images, folders, other, videos, audio,
		                            dd_slice_of(state.status_text, sizeof state.status_text));
	}
	iw3_frame_show_status();
}

/* ---- Coalesced view invalidation ----------------------------------------------------------------------------- */

/* Read by any thread that invalidates, while the UI thread clears it as the window closes: read once, never twice. */
static ui_view* mailbox_view(void)
{
	return (ui_view*)sys_atomic_load_uptr(&state.mailbox_view);
}

static void set_mailbox_view(ui_view* view)
{
	sys_atomic_store_uptr(&state.mailbox_view, (uintptr_t)view);
}

void iw3_frame_invalidate_view(uint32_t invalid)
{
	if (invalid == 0)
	{
		return;
	}
	atomic_or_u32(&state.invalids, invalid);
	ui_view* const mailbox = mailbox_view();
	if (mailbox == NULL)
	{
		return;
	}
	if (sys_atomic_exchange_u32(&state.invalidate_posted, 1u) == 0u)
	{
		if (pf_post(mailbox, IW3_POST_TOKEN_INVALIDATE, 0, iw3_bytes_empty()) != DD_OK)
		{
			sys_atomic_store_u32(&state.invalidate_posted, 0u);
		}
	}
}

void iw3_frame_complete_pending_events(void)
{
	if (!iw3_is_ui_thread())
	{
		return;
	}
	if (sys_atomic_exchange_u32(&state.completing_events, 1u) != 0u)
	{
		sys_atomic_store_u32(&state.events_deferred, 1u);
		return;
	}

	for (;;)
	{
		const uint32_t bits = sys_atomic_exchange_u32(&state.invalids, 0u);
		sys_atomic_store_u32(&state.invalidate_posted, 0u);
		if (bits == 0)
		{
			if (sys_atomic_exchange_u32(&state.events_deferred, 0u) == 0u)
			{
				break;
			}
			continue;
		}

		if ((bits & IW3_VIEW_INVALID_OPTIONS) != 0)
		{
			iw3_theme_apply(iw3_theme_choice());
			iw3_frame_appearance_changed();
		}
		if ((bits & IW3_VIEW_INVALID_VISUAL_OPTIONS) != 0)
		{
			iw3_frame_update_other_screen();
		}
		if ((bits & IW3_VIEW_INVALID_COMMAND_STATE) != 0)
		{
			iw3_commands_update_state();
			iw3_toolbar_sync();
		}
		if ((bits & (IW3_VIEW_INVALID_APP_LAYOUT | IW3_VIEW_INVALID_VIEW_LAYOUT)) != 0)
		{
			iw3_frame_update_visibility();
		}
		if ((bits & IW3_VIEW_INVALID_VIEW_REDRAW) != 0)
		{
			const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
			if (ops != NULL && ops->refresh != NULL)
			{
				ops->refresh(iw3_view_state_instance());
			}
		}
	}

	sys_atomic_store_u32(&state.completing_events, 0u);
}

/* ---- Frame callbacks ----------------------------------------------------------------------------------------- */

void iw3_frame_item_focus_changed(uint64_t focus_key, uint64_t previous_key)
{
	(void)focus_key;
	(void)previous_key;
	iw3_frame_update_selection_status();
	iw3_commands_update_state();
}

void iw3_frame_make_visible(uint64_t item_key)
{
	iw3_view_items_make_visible(item_key);
}

void iw3_frame_display_changed(void)
{
	const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
	if (ops != NULL && ops->display_changed != NULL)
	{
		ops->display_changed(iw3_view_state_instance());
	}
	iw3_frame_update_other_screen();
	iw3_commands_update_state();
}

void iw3_frame_invoke(iw3_command id)
{
	if (iw3_commands_run(id, 0))
	{
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}
}

void iw3_frame_command_hover(iw3_command id, ld_rect window_bounds)
{
	state.hover_command = id;
	state.hover_command_bounds = window_bounds;
}

void iw3_frame_track_menu(ui_view* view, ld_pointf at, iw3_command_list commands)
{
	if (view == NULL)
	{
		return;
	}
	iw3_commands_set_track_list(commands);
	state.track_menu_count = 0;
	if (commands.p != NULL)
	{
		const size_t n = commands.len < IW3_TRACK_MENU_MAX ? commands.len : IW3_TRACK_MENU_MAX;
		for (size_t i = 0; i < n; i++)
		{
			state.track_menu_ids[state.track_menu_count++] = commands.p[i];
		}
	}
	(void)ui_menu_show(view, IW3_MENU_COMMANDS, 0, 0, at);
}

void iw3_frame_focus_view(void)
{
	ui_window* w = iw3_frame_window();
	const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
	if (w != NULL && ops != NULL)
	{
		ui_window_set_focus(w, ops->view());
	}
}

void iw3_frame_free_graphics_resources(bool items_only, bool offscreen_only)
{
	(void)items_only;
	(void)offscreen_only;
	/* A graphics reset can accompany a fullscreen transition; keep the live view and player. */
	iw3_view_items_drop_textures();
}

void iw3_frame_show_main_menu(void)
{
	ui_view* title = iw3_toolbar_title_view();
	if (title == NULL || !iw3_frame_is_open())
	{
		return;
	}
	pf_window_info info;
	ld_pointf at = {0, 40};
	if (pf_window_get(IW3_WINDOW_MAIN, &info) == DD_OK)
	{
		const float scale = info.scale > 0.0 ? (float)info.scale : 1.0f;
		at.x = (float)info.size.width / scale - 24.0f;
	}
	(void)ui_menu_show(title, IW3_MENU_MAIN, IW3_TITLE_MENU, 0, at);
}

/* ---- Fullscreen & Other screen ------------------------------------------------------------------------------- */

void iw3_frame_set_fullscreen(bool fullscreen)
{
	if (fullscreen == state.fullscreen)
	{
		return;
	}
	if (fullscreen && iw3_frame_task_active())
	{
		if (!iw3_frame_close_task())
		{
			return;
		}
	}
	state.fullscreen = fullscreen;
	iw3_view_items_set_fullscreen(fullscreen);
	if (fullscreen && state.active_view == IW3_VIEW_TYPE_ITEMS)
	{
		iw3_frame_view_changed(IW3_VIEW_TYPE_MEDIA);
	}
	else if (!fullscreen && state.active_view == IW3_VIEW_TYPE_MEDIA)
	{
		iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	}
	if (iw3_frame_is_open())
	{
		(void)pf_window_command(IW3_WINDOW_MAIN, PF_CMD_FULLSCREEN);
	}
	iw3_frame_update_mode_bar();
	iw3_frame_update_visibility();
	iw3_frame_update_other_screen();
}

void iw3_frame_toggle_full_screen(void)
{
	iw3_frame_set_fullscreen(!state.fullscreen);
}

static void update_other_screen_side_with_monitors(const pf_monitor* all, size_t count)
{
	if (!iw3_frame_is_open() || count < 2)
	{
		return;
	}
	pf_window_info winfo;
	if (pf_window_get(IW3_WINDOW_MAIN, &winfo) != DD_OK)
	{
		return;
	}
	const int32_t win_cx = (winfo.bounds.left + winfo.bounds.right) / 2;
	bool left = false;
	for (size_t i = 0; i < count; i++)
	{
		const ld_rect b = all[i].bounds;
		if (win_cx >= b.left && win_cx < b.right)
		{
			continue;
		}
		const int32_t mon_cx = (b.left + b.right) / 2;
		left = mon_cx < win_cx;
		break;
	}
	if (left != state.other_screen_left)
	{
		state.other_screen_left = left;
		iw3_commands_update_state();
	}
}

void iw3_frame_update_other_screen(void)
{
	if (iw3_frame_has_window_test_host())
	{
		return;
	}
	pf_monitor monitors[IW3_MAX_MONITORS];
	size_t mon_count = 0;
	(void)pf_monitors((pf_monitor_slice){monitors, IW3_MAX_MONITORS}, &mon_count);
	update_other_screen_side_with_monitors(monitors, mon_count);

	pf_window_info winfo;
	const bool open = pf_window_get(IW3_WINDOW_MAIN, &winfo) == DD_OK;
	const bool wanted = state.show_other_screen && open && !state.fullscreen && !winfo.minimised && mon_count > 1;

	if (!wanted)
	{
		if (state.other_screen_shown)
		{
			iw3_other_screen_hide();
			state.other_screen_shown = false;
		}
		return;
	}

	const int32_t win_cx = (winfo.bounds.left + winfo.bounds.right) / 2;
	ld_rect target = {0};
	bool found = false;
	for (size_t i = 0; i < mon_count; i++)
	{
		const ld_rect b = monitors[i].bounds;
		if (win_cx >= b.left && win_cx < b.right)
		{
			continue;
		}
		target = b;
		found = true;
		break;
	}
	if (!found)
	{
		return;
	}

	if (!state.other_screen_shown || memcmp(&state.other_screen_bounds, &target, sizeof target) != 0)
	{
		state.other_screen_bounds = target;
		if (iw3_other_screen_show(IW3_WINDOW_MAIN, target))
		{
			state.other_screen_shown = true;
		}
	}
}

void iw3_frame_toggle_other_screen(void)
{
	state.show_other_screen = !state.show_other_screen;
	iw3_frame_update_other_screen();
	iw3_commands_update_state();
}

/* ---- Visual & layout settings -------------------------------------------------------------------------------- */

void iw3_frame_set_thumbnail_size(int32_t size)
{
	const int32_t value = iw3_clamp_i32(size, 64, 256);
	if (state.thumbnail_size == value)
	{
		return;
	}
	state.thumbnail_size = value;
	iw3_view_items_set_thumbnail_size(iw3_view_state_instance(), value);
	iw3_toolbar_sync();
	iw3_commands_update_state();
}

void iw3_frame_set_detail_kinds(uint32_t kinds)
{
	state.detail_kinds = kinds & IW3_ALL_DETAIL_KINDS;
	iw3_view_items_set_detail_kinds(iw3_view_state_instance(), state.detail_kinds);
	iw3_commands_update_state();
}

void iw3_frame_toggle_details(bool focused_group)
{
	if (!focused_group)
	{
		iw3_frame_set_detail_kinds(state.detail_kinds == IW3_ALL_DETAIL_KINDS ? 0u : IW3_ALL_DETAIL_KINDS);
		return;
	}
	const int32_t focus = iw3_view_items_focused_index();
	if (focus < 0 || (size_t)focus >= state.collection.visible_items.count)
	{
		return;
	}
	const iw3_folder_item* vis = (const iw3_folder_item*)state.collection.visible_items.p;
	iw3_frame_set_detail_kinds(state.detail_kinds ^ (1u << (uint32_t)vis[focus].kind));
}

void iw3_frame_set_appearance(iw3_appearance appearance)
{
	sys_settings* store = iw3_settings_store();
	if (store != NULL)
	{
		sys_settings_set_u32(store, iw3_cs("ImageWalker30"), iw3_cs("Appearance"), (uint32_t)appearance);
	}
	iw3_theme_apply(appearance);
	iw3_frame_appearance_changed();
}

void iw3_frame_appearance_changed(void)
{
	ui_window* w = iw3_frame_window();
	if (w != NULL)
	{
		ui_window_set_theme(w, iw3_theme_current());
		(void)pf_window_set_dark_caption(IW3_WINDOW_MAIN, iw3_theme_dark());
	}
	iw3_commands_update_state();
	iw3_toolbar_sync();
}

void iw3_frame_set_verbose_metadata(bool visible)
{
	state.verbose_metadata = visible;
	iw3_view_items_set_verbose_metadata(iw3_view_state_instance(), visible);
	iw3_commands_update_state();
}

void iw3_frame_show_folder_tree(bool shown)
{
	state.show_tree = shown;
	iw3_frame_update_mode_bar();
	iw3_frame_update_visibility();
}

void iw3_frame_show_mode_bar(bool shown)
{
	state.show_mode_bar = shown;
	iw3_frame_update_visibility();
}

void iw3_frame_set_zoom_mode(bool zoomed)
{
	if (state.zoom_mode == zoomed)
	{
		return;
	}
	state.zoom_mode = zoomed;
	iw3_frame_update_visibility();
}

/* ---- Folder scanning & dimension probing --------------------------------------------------------------------- */

typedef struct iw3_scan_progress_msg
{
	uint32_t generation;
	size_t entries;
	size_t images;
} iw3_scan_progress_msg;

/* One folder scan, made on the UI thread so its answer needs no allocation and must arrive: the load it began
   is always settled, never left "Scanning". */
typedef struct iw3_scan_job
{
	uint32_t generation;
	dd_status error;
	dd_string folder;
	dd_string initial_item;
	iw3_array items; /* of iw3_folder_item */
	iw3_ui_parcel parcel;
} iw3_scan_job;

static void on_scan_progress_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_scan_progress_msg))
	{
		return;
	}
	iw3_scan_progress_msg message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_scan_progress_msg* const msg = &message;
	if (msg->generation != sys_atomic_load_u32(&state.folder_scan_gen) || iw3_frame_task_active())
	{
		return;
	}
	snprintf(state.status_text, sizeof state.status_text, "Scanning folder: %zu entries, %zu images", msg->entries,
	         msg->images);
	iw3_frame_show_status();
}

static bool open_pictures_folder(void);
static void probe_dimensions(void);

static void free_scan_job(void* block)
{
	iw3_scan_job* job = block;
	iw3_array_free(&job->items);
	dd_free(iw3_alloc(), job, sizeof *job);
}

static void on_scan_finish_ui(iw3_ui_parcel* parcel)
{
	iw3_scan_job* const msg = (iw3_scan_job*)((uint8_t*)parcel - offsetof(iw3_scan_job, parcel));
	const uint32_t cur_gen = sys_atomic_load_u32(&state.folder_scan_gen);
	if (msg->generation != cur_gen || !iw3_path_equal(msg->folder, state.folder))
	{
		free_scan_job(msg);
		return;
	}

	state.scanning = false;
	if (msg->error != DD_OK)
	{
		const dd_status error = msg->error;
		const bool remembered = state.remembered_scan == msg->generation;
		free_scan_job(msg);
		if (remembered)
		{
			state.remembered_scan = 0;
			iw3_history_state_free(&state.history);
			iw3_history_state_init(&state.history);
			iw3_log(iw3_cs("app"), iw3_cs("Could not read the last folder; trying Pictures."));
			if (open_pictures_folder())
			{
				return;
			}
		}
		iw3_collection_state_fail_load(&state.collection, error);
		state.progress_percent = 100;
		iw3_frame_update_selection_status();
		return;
	}

	state.remembered_scan = 0;
	state.last_folder = msg->folder;
	const dd_string initial_item = msg->initial_item;
	const dd_status set = iw3_collection_state_set_items(&state.collection, &msg->items);
	free_scan_job(msg);
	if (set != DD_OK)
	{
		iw3_collection_state_fail_load(&state.collection, set);
		state.progress_percent = 100;
		iw3_frame_update_selection_status();
		return;
	}
	if (!iw3_frame_apply_collection_view())
	{
		return;
	}

	if (initial_item.len > 0)
	{
		const iw3_folder_item* vis = (const iw3_folder_item*)state.collection.visible_items.p;
		const size_t vis_count = state.collection.visible_items.count;
		bool found_vis = false;
		for (size_t i = 0; i < vis_count; i++)
		{
			if (iw3_path_equal(vis[i].path, initial_item))
			{
				iw3_view_items_select_index((int32_t)i, false, false);
				iw3_view_items_load(initial_item);
				found_vis = true;
				break;
			}
		}
		if (!found_vis)
		{
			iw3_text_copy(dd_slice_of(state.status_text, sizeof state.status_text),
			              iw3_cs("The requested file is not in this view. Check the current filters."));
			iw3_frame_show_status();
		}
	}
	probe_dimensions();
}

static void scan_progress_cb(void* ctx, size_t entries, size_t images)
{
	const uint32_t gen = *(const uint32_t*)ctx;
	if (gen != sys_atomic_load_u32(&state.folder_scan_gen) || iw3_async_exiting())
	{
		return;
	}
	const iw3_scan_progress_msg msg = {.generation = gen, .entries = entries, .images = images};
	/* Unchecked: a lost report is superseded by the next one or by the finish. */
	(void)iw3_ui_post(on_scan_progress_ui, IW3_PAYLOAD(msg));
}

static void on_scan_worker(void* block)
{
	iw3_scan_job* job = block;
	uint32_t gen = job->generation;
	if (gen != sys_atomic_load_u32(&state.folder_scan_gen) || iw3_async_exiting())
	{
		/* A newer scan owns the load, or the run is ending: nothing waits for this one. */
		free_scan_job(job);
		return;
	}
	job->error = iw3_scan_folder_items(job->folder, NULL, 0, scan_progress_cb, &gen, &job->items, NULL);
	if (iw3_async_exiting())
	{
		free_scan_job(job);
		return;
	}
	iw3_ui_post_parcel(&job->parcel, on_scan_finish_ui);
}

bool iw3_frame_open_folder(dd_string path, bool add_history, bool synchronize_tree, dd_string initial_item)
{
	if (path.len == 0 || state.file_operation_active)
	{
		return false;
	}
	const dd_string requested = iw3_intern(path);
	const dd_string init_item = initial_item.len > 0 ? iw3_intern(initial_item) : iw3_string_empty();
	if (iw3_frame_task_active() && (add_history || !iw3_path_equal(requested, state.folder)) && !iw3_frame_close_task())
	{
		return false;
	}
	if (!folder_exists(requested))
	{
		return false;
	}

	const bool preserve_view = !add_history && iw3_path_equal(state.folder, requested);
	state.folder = requested;
	if (synchronize_tree)
	{
		iw3_folder_tree_reveal(requested);
	}
	if (!preserve_view)
	{
		iw3_collection_state_clear(&state.collection);
		iw3_view_items_clear_preview();
		iw3_view_items_set_items(NULL, 0);
	}
	iw3_collection_state_begin_load(&state.collection);
	if (add_history)
	{
		iw3_history_state_visit(&state.history, requested);
	}
	if (!iw3_frame_task_active())
	{
		iw3_text_copy(dd_slice_of(state.status_text, sizeof state.status_text), iw3_cs("Scanning folder..."));
		state.scanning = true;
	}
	iw3_frame_update_title();
	iw3_frame_update_mode_bar();
	iw3_frame_show_status();
	iw3_commands_update_state();

	const uint32_t gen = sys_atomic_add_u32(&state.folder_scan_gen, 1u) + 1u;
	state.remembered_scan = 0;

	iw3_scan_job* job = (iw3_scan_job*)dd_alloc(iw3_alloc(), sizeof *job);
	dd_status st = DD_NO_MEMORY;
	if (job != NULL)
	{
		memset(job, 0, sizeof *job);
		job->generation = gen;
		job->folder = requested;
		job->initial_item = init_item;
		iw3_array_init(&job->items, sizeof(iw3_folder_item));
		st = iw3_async_post_owned(IW3_QUEUE_FOLDER, on_scan_worker, job, free_scan_job);
	}
	if (st != DD_OK)
	{
		/* No scan will finish this load, so it fails here rather than show "Scanning" forever. */
		state.scanning = false;
		iw3_collection_state_fail_load(&state.collection, st);
		state.progress_percent = 100;
		iw3_frame_update_selection_status();
		return false;
	}
	return true;
}

static bool open_pictures_folder(void)
{
	static const sys_known_folder folders[] = {SYS_KNOWN_PICTURES, SYS_KNOWN_DESKTOP};
	char buf[IW3_PATH_CAP];
	for (size_t i = 0; i < sizeof folders / sizeof folders[0]; i++)
	{
		dd_string p = iw3_string_empty();
		if (sys_known_folder_path(folders[i], dd_slice_of(buf, sizeof buf), &p, NULL) == DD_OK && p.len > 0 &&
		    iw3_frame_open_folder(p, true, true, iw3_string_empty()))
		{
			return true;
		}
	}
	dd_string cwd = iw3_string_empty();
	if (sys_folder_path(SYS_FOLDER_CURRENT, dd_slice_of(buf, sizeof buf), &cwd, NULL) == DD_OK && cwd.len > 0)
	{
		return iw3_frame_open_folder(cwd, true, true, iw3_string_empty());
	}
	return false;
}

void iw3_frame_open_default_folder(void)
{
	if (state.initial_path[0] != '\0')
	{
		const dd_string init = iw3_cs(state.initial_path);
		if (iw3_frame_open_folder(init, true, true, iw3_string_empty()))
		{
			return;
		}
		if (file_exists(init))
		{
			const dd_string parent = sys_path_folder(init);
			if (parent.len > 0 && iw3_frame_open_folder(parent, true, true, init))
			{
				return;
			}
		}
		iw3_log(iw3_cs("app"), iw3_cs("Could not open the requested startup path."));
	}
	if (state.last_folder.len > 0 && iw3_frame_open_folder(state.last_folder, true, true, iw3_string_empty()))
	{
		state.remembered_scan = sys_atomic_load_u32(&state.folder_scan_gen);
		return;
	}
	if (!open_pictures_folder())
	{
		iw3_log(iw3_cs("app"), iw3_cs("Could not open the Pictures, Desktop or current folder at startup."));
	}
}

void iw3_frame_activate_item(dd_string path)
{
	const iw3_folder_item* items = (const iw3_folder_item*)state.collection.items.p;
	const size_t count = state.collection.items.count;
	for (size_t i = 0; i < count; i++)
	{
		if (iw3_path_equal(items[i].path, path) && items[i].kind == IW3_ITEM_FOLDER)
		{
			iw3_frame_open_folder(path, true, true, iw3_string_empty());
			return;
		}
	}
	iw3_view_state* const vs = iw3_view_state_instance();
	const iw3_item* item = iw3_listing_find_path(&vs->listing, path);
	if (item != NULL && (item->kind == IW3_ITEM_IMAGE || item->kind == IW3_ITEM_VIDEO || item->kind == IW3_ITEM_AUDIO))
	{
		if ((item->ui_state & UI_ITEM_SELECTED) == 0)
		{
			iw3_view_items_make_visible(item->key);
		}
		iw3_view_items_set_slideshow(vs, false);
		iw3_frame_set_fullscreen(true);
		return;
	}
	iw3_view_items_load(path);
	iw3_commands_update_state();
}

void iw3_frame_navigate_history(int32_t direction)
{
	dd_string target = iw3_string_empty();
	if (!iw3_history_state_go(&state.history, direction, &target) || target.len == 0)
	{
		return;
	}
	if (!iw3_frame_open_folder(target, false, true, iw3_string_empty()))
	{
		iw3_history_state_rollback(&state.history);
		iw3_history_state_forget(&state.history, target);
		iw3_commands_update_state();
	}
}

bool iw3_frame_apply_collection_view(void)
{
	iw3_view_items_set_sort(state.collection.sort_field, state.collection.sort_ascending);
	const dd_status st = iw3_view_items_set_items(&state.collection.visible_items, state.collection.items.count);
	if (st != DD_OK)
	{
		iw3_collection_state_fail_load(&state.collection, st);
		state.progress_percent = 100;
	}
	iw3_frame_update_selection_status();
	iw3_commands_update_state();
	return st == DD_OK;
}

void iw3_frame_set_sort_field(iw3_sort_field field)
{
	iw3_collection_state_set_sort_field(&state.collection, field);
	iw3_frame_apply_collection_view();
	probe_dimensions();
}

void iw3_frame_set_sort(iw3_sort_field field, bool ascending)
{
	iw3_collection_state_set_sort(&state.collection, field, ascending);
	iw3_frame_apply_collection_view();
	probe_dimensions();
}

/* ---- Dimension probing --------------------------------------------------------------------------------------- */

typedef struct iw3_dim_result
{
	dd_string path;
	int32_t width;
	int32_t height;
} iw3_dim_result;

typedef struct iw3_dim_batch_msg
{
	uint32_t generation;
	size_t offset;
	iw3_array* paths; /* heap-allocated iw3_array of dd_string */
	iw3_array* found; /* heap-allocated iw3_array of iw3_dim_result */
} iw3_dim_batch_msg;

static void pump_dimensions(uint32_t generation, iw3_array* paths, size_t offset);

static void discard_dim_batch(dd_view_u8 payload)
{
	iw3_dim_batch_msg msg;
	memcpy(&msg, payload.p, sizeof msg);
	iw3_array_free(msg.paths);
	dd_free(iw3_alloc(), msg.paths, sizeof(iw3_array));
	iw3_array_free(msg.found);
	dd_free(iw3_alloc(), msg.found, sizeof(iw3_array));
}

static void on_dim_batch_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_dim_batch_msg))
	{
		return;
	}
	iw3_dim_batch_msg message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_dim_batch_msg* const msg = &message;
	if (msg->generation != sys_atomic_load_u32(&state.folder_scan_gen))
	{
		discard_dim_batch(payload);
		return;
	}

	const iw3_dim_result* res = (const iw3_dim_result*)msg->found->p;
	bool gallery_changed = false;
	for (size_t i = 0; i < msg->found->count; i++)
	{
		iw3_collection_state_set_dimensions(&state.collection, res[i].path, res[i].width, res[i].height);
		if (iw3_view_items_set_item_dimensions(iw3_view_state_instance(), res[i].path, res[i].width, res[i].height))
		{
			gallery_changed = true;
		}
	}
	if (gallery_changed)
	{
		iw3_view_items_reflow_gallery();
	}
	iw3_array_free(msg->found);
	dd_free(iw3_alloc(), msg->found, sizeof(iw3_array));

	if (msg->offset < msg->paths->count)
	{
		pump_dimensions(msg->generation, msg->paths, msg->offset);
	}
	else
	{
		iw3_array_free(msg->paths);
		dd_free(iw3_alloc(), msg->paths, sizeof(iw3_array));
		if (state.collection.sort_field == IW3_SORT_DIMENSIONS)
		{
			iw3_collection_state_resort(&state.collection);
			iw3_frame_apply_collection_view();
		}
	}
}

static const iw3_disposable_task dim_batch_ui_task = {on_dim_batch_ui, discard_dim_batch};

static void on_dim_worker(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_dim_batch_msg))
	{
		return;
	}
	iw3_dim_batch_msg message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_dim_batch_msg* const msg = &message;
	const size_t chunk = 16;
	const size_t end = iw3_min_size(msg->offset + chunk, msg->paths->count);
	const dd_string* paths = (const dd_string*)msg->paths->p;

	for (size_t i = msg->offset; i < end; i++)
	{
		if (msg->generation != sys_atomic_load_u32(&state.folder_scan_gen) || iw3_async_exiting())
		{
			break;
		}
		int32_t w = 0;
		int32_t h = 0;
		if (iw3_read_dimensions(paths[i], &w, &h))
		{
			iw3_dim_result* r = (iw3_dim_result*)iw3_array_push(msg->found);
			if (r != NULL)
			{
				r->path = paths[i];
				r->width = w;
				r->height = h;
			}
		}
	}

	const iw3_dim_batch_msg reply = {
		.generation = msg->generation,
		.offset = end,
		.paths = msg->paths,
		.found = msg->found,
	};
	if (iw3_ui_post_disposable(&dim_batch_ui_task, IW3_PAYLOAD(reply)) != DD_OK)
	{
		discard_dim_batch(IW3_PAYLOAD(reply));
	}
}

static const iw3_disposable_task dim_batch_task = {on_dim_worker, discard_dim_batch};

static void pump_dimensions(uint32_t generation, iw3_array* paths, size_t offset)
{
	iw3_array* found = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (found == NULL)
	{
		iw3_array_free(paths);
		dd_free(iw3_alloc(), paths, sizeof(iw3_array));
		return;
	}
	iw3_array_init(found, sizeof(iw3_dim_result));
	const iw3_dim_batch_msg msg = {.generation = generation, .offset = offset, .paths = paths, .found = found};
	if (iw3_async_post_disposable(IW3_QUEUE_METADATA, &dim_batch_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		discard_dim_batch(IW3_PAYLOAD(msg));
	}
}

static void probe_dimensions(void)
{
	if (state.collection.load_state != IW3_LOAD_READY)
	{
		return;
	}
	const uint32_t gen = sys_atomic_load_u32(&state.folder_scan_gen);
	if (state.dimension_probe_gen == gen)
	{
		return;
	}
	state.dimension_probe_gen = gen;

	iw3_array* paths = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (paths == NULL)
	{
		return;
	}
	iw3_array_init(paths, sizeof(dd_string));
	const iw3_folder_item* items = (const iw3_folder_item*)state.collection.items.p;
	for (size_t i = 0; i < state.collection.items.count; i++)
	{
		if (items[i].kind == IW3_ITEM_IMAGE && (items[i].width <= 0 || items[i].height <= 0))
		{
			dd_string* slot = (dd_string*)iw3_array_push(paths);
			if (slot != NULL)
			{
				*slot = items[i].path;
			}
		}
	}
	if (paths->count > 0)
	{
		pump_dimensions(gen, paths, 0);
	}
	else
	{
		iw3_array_free(paths);
		dd_free(iw3_alloc(), paths, sizeof(iw3_array));
	}
}

/* ---- Keyboard & Enter / Escape ------------------------------------------------------------------------------- */

bool iw3_frame_escape_active_view(void)
{
	const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
	iw3_view_state* const vs = iw3_view_state_instance();
	if (!iw3_frame_task_active() && ops != NULL && ops->escape != NULL && ops->escape(vs))
	{
		return true;
	}
	if (state.fullscreen)
	{
		iw3_frame_set_fullscreen(false);
		return true;
	}
	if (iw3_frame_task_active() && ops != NULL && ops->escape != NULL)
	{
		if (ops->escape(vs))
		{
			if (vs->view_mode == IW3_VIEW_TYPE_ITEMS && iw3_frame_task_active())
			{
				(void)iw3_frame_close_task();
			}
			return true;
		}
	}
	return false;
}

bool iw3_frame_enter(void)
{
	if (iw3_frame_task_active())
	{
		return false;
	}
	const iw3_item_set* sel = iw3_view_items_selected_items();
	switch (iw3_display_enter_action(sel, state.fullscreen))
	{
	case IW3_DISPLAY_ENTER_NOTHING: return false;
	case IW3_DISPLAY_ENTER_OPEN_FOLDER:
		if (sel != NULL && !iw3_item_set_is_empty(sel))
		{
			(void)iw3_frame_open_folder(iw3_item_set_at(sel, 0)->path, true, true, iw3_string_empty());
		}
		return true;
	case IW3_DISPLAY_ENTER_FULLSCREEN: iw3_frame_set_fullscreen(true); return true;
	case IW3_DISPLAY_ENTER_SELECT_NEXT:
	case IW3_DISPLAY_ENTER_NEXT_ITEM: iw3_view_items_select_next(iw3_view_state_instance()); return true;
	case IW3_DISPLAY_ENTER_OPEN_WITH: iw3_frame_open_with_chooser(); return true;
	}
	return false;
}

static uint32_t handle_window_key(const ui_input* in)
{
	const bool plain = (in->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SHIFT)) == 0;
	if (!iw3_frame_task_active() && iw3_view_items_machine_key(in->key, in->mods))
	{
		return UI_DONE;
	}
	/* The active view's own keys come first: Edit's Escape ends a drag before it ends a preview. */
	const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
	if (ops != NULL && ops->key_down != NULL && ops->key_down(iw3_view_state_instance(), in->key, in->mods))
	{
		return UI_DONE;
	}
	const bool close = (in->mods & UI_MOD_CTRL) != 0 && (in->mods & (UI_MOD_SHIFT | UI_MOD_ALT)) == 0 &&
	                   in->key == (UI_KEY_F1 + 3);
	if ((in->key == UI_KEY_ESCAPE && plain) || close)
	{
		const bool task = iw3_frame_task_active();
		if (iw3_frame_escape_active_view())
		{
			return UI_DONE;
		}
		if (task)
		{
			/* The window's close query cannot call back into the app from this key callback. */
			(void)iw3_frame_close_task();
		}
		else if (!iw3_view_items_back_out())
		{
			if (!close)
			{
				return UI_DEFAULT;
			}
			iw3_frame_request_exit();
		}
		return UI_DONE;
	}
	if (!iw3_frame_task_active() && plain && in->key == UI_KEY_BACKSPACE)
	{
		iw3_frame_navigate_history(-1);
		return UI_DONE;
	}
	if (!iw3_frame_task_active() && plain && in->key == UI_KEY_ENTER)
	{
		if (iw3_frame_enter())
		{
			return UI_DONE;
		}
	}
	if (!iw3_frame_task_active() && state.fullscreen && (in->mods & UI_MOD_ALT) == 0 &&
	    (in->key == UI_KEY_LEFT || in->key == UI_KEY_RIGHT || in->key == UI_KEY_HOME || in->key == UI_KEY_END))
	{
		iw3_view_items_navigate_selection(iw3_view_state_instance(), in->key == UI_KEY_RIGHT || in->key == UI_KEY_END,
		                                  in->key == UI_KEY_HOME || in->key == UI_KEY_END,
		                                  (in->mods & UI_MOD_CTRL) != 0, (in->mods & UI_MOD_SHIFT) != 0);
		return UI_DONE;
	}
	return UI_DEFAULT;
}

/* ---- Common view event handler ------------------------------------------------------------------------------- */

dd_string iw3_single_picker_path(dd_view_u8 payload)
{
	const pf_paths_block* block = pf_paths_check(payload);
	if (block != NULL && (block->flags & PF_PATHS_CANCELLED) != 0)
	{
		return iw3_string_empty();
	}
	if (block != NULL && block->kind == PF_PATHS_FILES && pf_paths_count(block) == 1)
	{
		const dd_string path = pf_paths_at(block, 0);
		if (path.len > 0 && memchr(path.p, '\0', path.len) == NULL)
		{
			return path;
		}
	}
	iw3_log(iw3_cs("picker"), iw3_cs("Ignored an invalid single-path result."));
	return iw3_string_empty();
}

static iw3_picker_open_test_fn* s_picker_open_test_fn;
static void* s_picker_open_test_ctx;

void iw3_frame_set_picker_open_test_handler(iw3_picker_open_test_fn* fn, void* ctx)
{
	s_picker_open_test_fn = fn;
	s_picker_open_test_ctx = ctx;
}

static void open_picker_folder(dd_string folder, dd_string initial_item)
{
	if (s_picker_open_test_fn != NULL)
	{
		s_picker_open_test_fn(s_picker_open_test_ctx, folder, true, true, initial_item);
	}
	else
	{
		(void)iw3_frame_open_folder(folder, true, true, initial_item);
	}
}

static void tick(void)
{
	iw3_frame_update_other_screen();
	/* A backstop for an invalidation whose post was refused. */
	if (sys_atomic_load_u32(&state.invalids) != 0)
	{
		iw3_frame_complete_pending_events();
	}
	/* The completions whose posts the mailbox refused. */
	(void)iw3_ui_deliver_parked();
}

bool iw3_frame_task_event(ui_view* view, const ui_event* e, iw3_view_type type)
{
	if (e->type == UI_EV_PAINT)
	{
		const ui_def* d = ui_def_find(view, e->id);
		if (d == NULL || d->kind != UI_CANVAS || d->icon == 0)
		{
			return false;
		}
		const ui_paint_event* p = &e->in.paint;
		const draw_font_desc desc = {.family = DD_STR("FluentSystemIcons-Resizable"),
		                             .size = 30.0f * p->scale,
		                             .weight = 400};
		draw_font font = 0;
		if (p->text != NULL && draw_font_make(p->text, &desc, &font) == DD_OK)
		{
			const ui_theme* theme = iw3_theme_current();
			iw3_draw_icon(p, theme, font, d->icon, (ld_rectf){0, 0, d->width, d->height}, ui_color_draw(theme->text),
			              (draw_color){0});
		}
		return true;
	}
	if (e->type != UI_EV_OPENED && e->type != UI_EV_RESIZED && e->type != UI_EV_COMMIT)
	{
		return false;
	}
	if (e->type == UI_EV_COMMIT && e->id != view->def[0].id)
	{
		return false;
	}
	/* The split stores a leading fraction; remember the trailing width in dips, even across window resizes. */
	int32_t* saved = type == IW3_VIEW_TYPE_EDIT     ? &state.edit_tools_width
	                 : type == IW3_VIEW_TYPE_RENAME ? &state.rename_tools_width
	                                                : &state.convert_tools_width;
	const ui_theme* theme = iw3_theme_current();
	const float rail = (float)((view->def[1].flags & UI_SCROLL_SPLIT_RAIL) ? theme->metrics.scroll_bar
	                                                                       : theme->metrics.splitter);
	const float room = view->bounds.width - rail;
	if (e->type == UI_EV_COMMIT)
	{
		if (room > 0.0f)
		{
			*saved = (int32_t)lround((double)room * (1.0 - e->in.number));
		}
		return true;
	}
	ui_split_state* split = ui_state(view, view->def[0].id);
	if (room > 0.0f && split->dragging == 0)
	{
		const float width = *saved > 0 ? (float)*saved : 380.0f;
		const float least = fminf((float)view->def[0].min, room * 0.5f);
		split->position = 1.0f - iw3_clamp_f32(width, least, room - least) / room;
		ui_update(view, view->def[0].id);
	}
	return false;
}

uint32_t iw3_frame_common_event(ui_view* view, const ui_event* e, ui_reply* reply)
{
	switch (e->type)
	{
	case UI_EV_COMMAND:
		if (e->id != 0 && e->id < UI_CMD_FIRST && iw3_commands_run((iw3_command)e->id, e->item))
		{
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_Q_MENU:
		if (e->id == IW3_MENU_PLAYBACK && e->in.value == IW3_DYN_MENU_PLAYBACK &&
		    iw3_commands_query_menu(IW3_DYN_MENU_PLAYBACK, e->item, reply))
		{
			return UI_ANSWERED;
		}
		if (e->id == IW3_MENU_ZOOM && e->in.value == IW3_DYN_MENU_ZOOM &&
		    iw3_commands_query_menu(IW3_DYN_MENU_ZOOM, e->item, reply))
		{
			return UI_ANSWERED;
		}
		if (e->id == IW3_MENU_COMMANDS)
		{
			for (size_t i = 0; i < state.track_menu_count; i++)
			{
				const uint32_t cmd = state.track_menu_ids[i];
				if (cmd == 0)
				{
					ui_choice sep = {.flags = UI_CHOICE_SEPARATOR};
					(void)ui_reply_choice(reply, &sep);
				}
				else
				{
					ui_choice c = {
						.text = iw3_command_text((iw3_command)cmd),
						.icon = iw3_command_icon((iw3_command)cmd),
						.command = cmd,
					};
					(void)ui_reply_choice(reply, &c);
				}
			}
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_Q_WHY:
		if (iw3_commands_query_why((iw3_command)e->id, reply))
		{
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_Q_CLOSE:
		if (view != mailbox_view())
		{
			return UI_DEFAULT;
		}
		ui_reply_bool(reply, iw3_frame_can_exit());
		return UI_ANSWERED;

	case UI_EV_POSTED:
		if (e->in.posted.token == IW3_POST_TOKEN_CALL)
		{
			iw3_async_deliver(e->in.posted.payload);
			return UI_DONE;
		}
		if (e->in.posted.token == IW3_POST_TOKEN_INVALIDATE)
		{
			iw3_frame_complete_pending_events();
			return UI_DONE;
		}
		if (e->in.posted.token == IW3_POST_TOKEN_OPEN_FILE && e->in.posted.generation == view->generation)
		{
			const dd_string selected = iw3_single_picker_path(e->in.posted.payload);
			const dd_string parent = sys_path_folder(selected);
			if (parent.len > 0)
			{
				open_picker_folder(parent, selected);
			}
			else if (selected.len > 0)
			{
				iw3_log(iw3_cs("picker"), iw3_cs("Ignored an Open File result with no parent folder."));
			}
			return UI_DONE;
		}
		if (e->in.posted.token == IW3_POST_TOKEN_OPEN_FOLDER && e->in.posted.generation == view->generation)
		{
			const dd_string selected = iw3_single_picker_path(e->in.posted.payload);
			if (selected.len > 0)
			{
				open_picker_folder(selected, iw3_string_empty());
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_TIMER:
		if (e->id == IW3_TIMER_TICK)
		{
			tick();
			return UI_DONE;
		}
		if (e->id == IW3_TIMER_SCREENSHOT && view == mailbox_view())
		{
			(void)ui_view_timer(view, IW3_TIMER_SCREENSHOT, 0);
			iw3_screenshot_take();
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_CANCEL:
	{
		/* Entries consume Escape. A cancelled drag or inline rename must not close the task. */
		const ui_def* field = view != NULL ? ui_def_find(view, e->id) : NULL;
		if (field != NULL && (field->kind == UI_EDIT || field->kind == UI_NUMBER) && iw3_frame_task_active() &&
		    view->window != NULL && view == ui_window_view(view->window, IW3_SLOT_CLIENT))
		{
			return handle_window_key(&(ui_input){.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE});
		}
		return UI_DEFAULT;
	}

	case UI_EV_KEY:
		if (e->in.input.kind == UI_IN_KEY_DOWN)
		{
			ui_window* const w = view != NULL ? view->window : NULL;
			if (e->in.input.key == UI_KEY_ESCAPE &&
			    (e->in.input.mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SHIFT)) == 0 && w != NULL &&
			    ui_window_focus(w) == view)
			{
				ui_view* const client = ui_window_view(w, IW3_SLOT_CLIENT);
				if (client != NULL &&
				    (view == ui_window_view(w, IW3_SLOT_TITLE) || view == ui_window_view(w, IW3_SLOT_STATUS) ||
				     view == ui_window_view(w, IW3_SLOT_MODE_BAR) || view == ui_window_view(w, IW3_SLOT_FOLDER_TREE)))
				{
					ui_window_set_focus(w, client);
					return UI_DONE;
				}
			}
			return handle_window_key(&e->in.input);
		}
		return UI_DEFAULT;

	case UI_Q_DROP:
		if (e->in.drop.paths.len > 0)
		{
			ui_reply_effect(reply, UI_EFFECT_COPY);
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_EV_DROP:
		if (e->in.drop.paths.len > 0)
		{
			iw3_frame_import_dropped_files(e->in.drop.paths);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_CLOSED:
		if (view == mailbox_view())
		{
			set_mailbox_view(NULL);
			iw3_async_set_mailbox(NULL);
		}
		return UI_DEFAULT;

	default: return UI_DEFAULT;
	}
}

/* ---- Pickers & Dialogs --------------------------------------------------------------------------------------- */

void iw3_frame_open_file_picker(void)
{
	ui_view* const mailbox = mailbox_view();
	if (state.file_operation_active || !iw3_frame_is_open() || mailbox == NULL)
	{
		return;
	}
	static const pf_file_filter filters[] = {
		{.name = DD_STR("Images, video and audio"),
	     .patterns = DD_STR("*.avif;*.bmp;*.dib;*.gif;*.heic;*.heif;*.ico;*.j2k;*.jp2;*.jpg;*.jpeg;*.jxl;*.pcx;*.png;"
	                        "*.psd;*.svg;*.tga;*.tif;*.tiff;*.wdp;*.webp;*.arw;*.cr2;*.cr3;*.dng;*.nef;*.nrw;*.orf;"
	                        "*.pef;*.raf;*.rw2;*.srw;*.avi;*.m4v;*.mkv;*.mov;*.mp4;*.mpeg;*.mpg;*.wmv;*.webm;*.mts;"
	                        "*.m2ts;*.asf;*.3gp;*.3g2;*.ts;*.aac;*.flac;*.m4a;*.mp3;*.ogg;*.wav;*.wma;*.opus;*.aif;"
	                        "*.aiff;*.sid;*.mod;*.xm;*.s3m;*.it;*.d64;*.t64;*.tap;*.prg;*.crt")},
		{.name = DD_STR("All files"), .patterns = DD_STR("*.*")},
	};
	const pf_file_dialog dlg = {
		.kind = PF_DIALOG_OPEN,
		.window = IW3_WINDOW_MAIN,
		.view = mailbox,
		.token = IW3_POST_TOKEN_OPEN_FILE,
		.generation = mailbox->generation,
		.title = iw3_cs("Open"),
		.folder = state.folder,
		.filters = {filters, 2},
	};
	(void)pf_file_dialog_show(&dlg);
}

void iw3_frame_open_folder_picker(void)
{
	ui_view* const mailbox = mailbox_view();
	if (state.file_operation_active || !iw3_frame_is_open() || mailbox == NULL)
	{
		return;
	}
	const pf_file_dialog dlg = {
		.kind = PF_DIALOG_FOLDER,
		.window = IW3_WINDOW_MAIN,
		.view = mailbox,
		.token = IW3_POST_TOKEN_OPEN_FOLDER,
		.generation = mailbox->generation,
		.title = iw3_cs("Open folder"),
		.folder = state.folder,
	};
	(void)pf_file_dialog_show(&dlg);
}

static void about_dialog_fn(void* ctx, uint32_t button)
{
	(void)ctx;
	if (button == IW3_DIALOG_CUSTOM1)
	{
		(void)sys_open_url(iw3_cs("https://imagewalker.com/"), NULL);
	}
	else if (button == IW3_DIALOG_CUSTOM2)
	{
		(void)sys_open_url(iw3_cs("https://www.youtube.com/watch?v=u2ah9tWTkmk"), NULL);
	}
}

void iw3_about_dialog_spec(iw3_dialog_spec* out)
{
	if (out == NULL)
	{
		return;
	}
	memset(out, 0, sizeof *out);
	out->title = iw3_cs("About ImageWalker");
	out->about_version = iw3_app_version_text();
	out->text = iw3_cs("A lightweight photo browser and editor for Windows, Linux and macOS.\n\n"
	                   "Copyright (C) 2026 Zac Walker");
	out->buttons[0] = IW3_DIALOG_OK;
	out->button_text[0] = iw3_cs("Close");
	out->buttons[1] = IW3_DIALOG_CUSTOM1;
	out->button_text[1] = iw3_cs("&Visit https://imagewalker.com/");
	out->buttons[2] = IW3_DIALOG_CUSTOM2;
	out->button_text[2] = iw3_cs("&Theme song: \"Ordinary\" by Alex Warren");
	out->default_button = IW3_DIALOG_OK;
	out->width = 560.0f;
}

void iw3_frame_show_about(void)
{
	ui_window* const w = iw3_frame_window();
	if (w == NULL)
	{
		return;
	}
	iw3_dialog_spec spec;
	iw3_about_dialog_spec(&spec);
	draw_textures* const textures = pf_textures();
	const dd_allocator* const alloc = iw3_alloc();
	const pf_image_block* logo = NULL;
	if (textures != NULL)
	{
		dd_arena scratch;
		dd_arena_init_growable(&scratch, alloc, 0);
		dd_pack pack = dd_pack_alloc(alloc);
		const dd_status decoded = pf_image_app_icon(&pack, &scratch, &logo);
		dd_arena_free(&scratch);
		if (decoded == DD_OK)
		{
			spec.about_logo = pf_image_view(logo);
		}
		else
		{
			iw3_log(iw3_cs("About icon"), dd_status_name(decoded));
		}
	}
	const dd_status shown = iw3_dialog_show_ex(w, &spec, (iw3_dialog_extra_list){0}, textures, about_dialog_fn, NULL);
	if (logo != NULL)
	{
		dd_block_free(&logo->header, alloc);
	}
	if (shown != DD_OK)
	{
		iw3_log(iw3_cs("About"), dd_status_name(shown));
	}
}

void iw3_frame_show_tool_configuration(void)
{
	char buf[IW3_MESSAGE_CAP];
	const dd_string summary = iw3_tool_table_issue_summary(&state.tools, dd_slice_of(buf, sizeof buf));
	(void)iw3_dialog_message(IW3_ICON_TOOLS, iw3_cs("Tool configuration"), summary, NULL, NULL);
}

typedef struct iw3_options_form_data
{
	int32_t appearance;
	int32_t zoom_navigator;
	int32_t paste_format;
	bool check_for_updates;
	bool send_crash_reports;
} iw3_options_form_data;

static iw3_options_form_data options_form_data;

static const ui_form_choice appearance_choices[] = {
	{.value = IW3_APPEARANCE_SYSTEM, .text = DD_STR("Follow the system")},
	{.value = IW3_APPEARANCE_LIGHT, .text = DD_STR("Light")},
	{.value = IW3_APPEARANCE_DARK, .text = DD_STR("Dark")},
};

static const ui_form_choice navigator_choices[] = {
	{.value = IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE, .text = DD_STR("Auto-hide")},
	{.value = IW3_ZOOM_NAVIGATOR_MODE_OFF, .text = DD_STR("Off")},
};

static const ui_form_choice format_choices[] = {
	{.value = IW3_SAVE_PNG, .text = DD_STR("PNG")},   {.value = IW3_SAVE_JPEG, .text = DD_STR("JPEG")},
	{.value = IW3_SAVE_WEBP, .text = DD_STR("WebP")}, {.value = IW3_SAVE_JXL, .text = DD_STR("JPEG XL")},
	{.value = IW3_SAVE_AVIF, .text = DD_STR("AVIF")},
};

static const ui_form_field options_fields[] = {
	{.type = UI_TYPE_I32,
     .text = DD_STR("Appearance:"),
     .at = offsetof(iw3_options_form_data, appearance),
     .size = sizeof(int32_t),
     .choices = appearance_choices,
     .choice_count = 3},
	{.type = UI_TYPE_I32,
     .text = DD_STR("Zoom navigator:"),
     .at = offsetof(iw3_options_form_data, zoom_navigator),
     .size = sizeof(int32_t),
     .choices = navigator_choices,
     .choice_count = 2},
	{.type = UI_TYPE_I32,
     .text = DD_STR("Save pasted images as:"),
     .at = offsetof(iw3_options_form_data, paste_format),
     .size = sizeof(int32_t),
     .choices = format_choices,
     .choice_count = 5},
	{.type = UI_TYPE_BOOL,
     .text = DD_STR("Check for updates by connecting to the internet"),
     .at = offsetof(iw3_options_form_data, check_for_updates),
     .size = sizeof(bool)},
	{.type = UI_TYPE_BOOL,
     .text = DD_STR("Send crash reports to help fix them"),
     .at = offsetof(iw3_options_form_data, send_crash_reports),
     .size = sizeof(bool)},
};

static void on_options_dialog_done(void* ctx, uint32_t button)
{
	(void)ctx;
	if (button != IW3_DIALOG_OK)
	{
		return;
	}
	state.paste_image_format = (iw3_image_save_format)options_form_data.paste_format;
	state.check_for_updates = options_form_data.check_for_updates;
	state.send_crash_reports = options_form_data.send_crash_reports;
	const iw3_zoom_navigator_mode navigator = options_form_data.zoom_navigator == (int32_t)IW3_ZOOM_NAVIGATOR_MODE_OFF
	                                              ? IW3_ZOOM_NAVIGATOR_MODE_OFF
	                                              : IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE;
	const bool navigator_changed = navigator != iw3_setting()->zoom_navigator;
	iw3_setting()->zoom_navigator = navigator;
	const iw3_appearance chosen = (iw3_appearance)iw3_clamp_i32(options_form_data.appearance, 0, 2);
	if (chosen != iw3_theme_choice())
	{
		iw3_frame_set_appearance(chosen);
	}
	if (navigator_changed)
	{
		const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
		if (ops != NULL && ops->update_media_elements != NULL)
		{
			ops->update_media_elements(iw3_view_state_instance());
		}
		if (state.other_screen_shown)
		{
			iw3_view_presentation_ops.update_media_elements(iw3_view_state_instance());
		}
	}
	iw3_commands_update_state();
	iw3_frame_save_settings();
}

void iw3_frame_show_options(void)
{
	options_form_data.appearance = (int32_t)iw3_theme_choice();
	options_form_data.zoom_navigator = iw3_setting()->zoom_navigator == IW3_ZOOM_NAVIGATOR_MODE_OFF
	                                       ? (int32_t)IW3_ZOOM_NAVIGATOR_MODE_OFF
	                                       : (int32_t)IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE;
	options_form_data.paste_format = (int32_t)state.paste_image_format;
	options_form_data.check_for_updates = state.check_for_updates;
	options_form_data.send_crash_reports = state.send_crash_reports;

	const iw3_dialog_spec spec = {
		.title = iw3_cs("Options"),
		.icon = IW3_ICON_SETTINGS,
		.text = iw3_cs("Choose how ImageWalker looks, whether a zoomed photo's navigator shows, the file format a "
	                   "clipboard image is saved in when it is pasted into the current folder, whether ImageWalker "
	                   "checks for updates, and whether it sends a report of a crash so it can be fixed."),
		.form_fields = options_fields,
		.form_field_count = (uint32_t)(sizeof options_fields / sizeof options_fields[0]),
		.form_struct = &options_form_data,
		.buttons = {IW3_DIALOG_OK, IW3_DIALOG_CANCEL, 0},
		.default_button = IW3_DIALOG_OK,
	};
	(void)iw3_dialog_show(&spec, on_options_dialog_done, NULL);
}

/* ---- Updates & Crash reports --------------------------------------------------------------------------------- */

bool iw3_frame_new_version_available(void)
{
	if (iw3_frame_task_active() || !state.check_for_updates)
	{
		return false;
	}
	if (!iw3_updates_is_newer(iw3_cs(state.available_version), iw3_app_version_text()))
	{
		return false;
	}
	const int32_t today = (int32_t)(sys_utc_now() / (INT64_C(86400) * INT64_C(10000000)));
	return today >= state.min_show_update_day;
}

/* The UI can join a daily check while the worker owns this block. Only the UI decides whether to show the result. */
typedef struct iw3_update_msg
{
	iw3_ui_parcel parcel;
	iw3_update_fetch* fetch;
	bool first_run_ever;
	bool include_environment;
	iw3_update_check_result result;
} iw3_update_msg;

static void on_update_choice(void* ctx, uint32_t button)
{
	(void)ctx;
	if (button == IW3_DIALOG_CUSTOM1)
	{
		const int32_t today = (int32_t)(sys_utc_now() / (INT64_C(86400) * INT64_C(10000000)));
		state.min_show_update_day = today + 7;
		iw3_frame_save_settings();
	}
	else if (button == IW3_DIALOG_CUSTOM2)
	{
		if (sys_open_url(IW3_UPDATES_DOWNLOADS_URL, NULL) != DD_OK)
		{
			iw3_frame_show_error(iw3_cs("Updates"), iw3_cs("Could not open https://imagewalker.com/#downloads"));
		}
	}
}

static void update_msg_release(void* block)
{
	dd_free(iw3_alloc(), block, sizeof(iw3_update_msg));
}

static void on_update_check_ui(iw3_ui_parcel* parcel)
{
	const iw3_update_msg* message = (iw3_update_msg*)parcel;
	const iw3_update_check_result* result = &message->result;
	const bool interactive = state.checking_for_updates;
	state.update_pending = false;
	state.checking_for_updates = false;
	if (interactive)
	{
		iw3_dialog_status_close();
	}
	if (result->ok)
	{
		iw3_text_copy(dd_slice_of(state.available_version, sizeof state.available_version),
		              iw3_cs(result->current_version));
		state.first_run_ever = false;
		iw3_frame_save_settings();
		if (interactive)
		{
			const dd_string cur = iw3_app_version_text();
			if (!iw3_updates_is_newer(iw3_cs(state.available_version), cur))
			{
				char text[256];
				snprintf(text, sizeof text, "You are using the latest version (%.*s).", (int)cur.len,
				         (const char*)cur.p);
				(void)iw3_dialog_message(IW3_ICON_LIGHTBULB, iw3_cs("Updates"), iw3_cs(text), NULL, NULL);
			}
			else
			{
				char text[512];
				snprintf(text, sizeof text,
				         "Version %s of ImageWalker is available.\nYou are currently using version %.*s. "
				         "Visit imagewalker.com to download the new version.",
				         state.available_version, (int)cur.len, (const char*)cur.p);
				const iw3_dialog_spec spec = {
					.title = iw3_cs("Updates"),
					.icon = IW3_ICON_LIGHTBULB,
					.text = iw3_cs(text),
					.buttons = {IW3_DIALOG_CUSTOM2, IW3_DIALOG_CUSTOM1, 0},
					.button_text = {iw3_cs("Download page"), iw3_cs("Not now")},
					.default_button = IW3_DIALOG_CUSTOM2,
				};
				(void)iw3_dialog_show(&spec, on_update_choice, NULL);
			}
		}
	}
	else if (interactive)
	{
		iw3_frame_show_error(iw3_cs("Updates"),
		                     iw3_cs("Could not check for updates. Check your internet connection and try again."));
	}
	iw3_commands_update_state();
	update_msg_release(parcel);
}

static void on_update_worker(void* block)
{
	iw3_update_msg* msg = block;
	if (!iw3_async_exiting())
	{
		msg->result = msg->fetch(iw3_app_version_text(), true, msg->first_run_ever, msg->include_environment);
	}
	iw3_ui_post_parcel(&msg->parcel, on_update_check_ui);
}

dd_status iw3_frame_queue_update_check(iw3_update_fetch* fetch)
{
	if (state.update_pending) return DD_OK;
	iw3_update_msg* msg = dd_alloc(iw3_alloc(), sizeof *msg);
	if (msg == NULL) return DD_NO_MEMORY;
	*msg = (iw3_update_msg){.fetch = fetch,
	                        .first_run_ever = state.first_run_ever,
	                        .include_environment = !state.checking_for_updates};
	state.update_pending = true;
	const dd_status status = iw3_async_post_owned(IW3_QUEUE_WEB, on_update_worker, msg, update_msg_release);
	if (status != DD_OK) state.update_pending = false;
	return status;
}

void iw3_frame_show_update_dialog(void)
{
	if (state.checking_for_updates || state.file_operation_active)
	{
		return;
	}
	if (!state.network_allowed)
	{
		iw3_frame_show_error(iw3_cs("Updates"), iw3_cs("Network access is disabled in this session."));
		return;
	}
	if (iw3_dialog_status_show(IW3_ICON_LIGHTBULB, iw3_cs("Checking for updates..."), false, NULL, NULL) != DD_OK)
	{
		iw3_frame_show_error(iw3_cs("Updates"), iw3_cs("Could not check for updates. Try again later."));
		return;
	}
	iw3_view_items_stop_media(iw3_view_state_instance());
	state.checking_for_updates = true;
	iw3_commands_update_state();
	if (iw3_frame_queue_update_check(iw3_updates_check_online) != DD_OK)
	{
		state.checking_for_updates = false;
		iw3_dialog_status_close();
		iw3_commands_update_state();
		iw3_frame_show_error(iw3_cs("Updates"), iw3_cs("Could not check for updates. Try again later."));
	}
}

static void start_daily_update_check(void)
{
	if (!state.network_allowed || !state.check_for_updates || !state.first_run_today || !web_is_online())
	{
		return;
	}
	/* A refused daily check is not retried: the next start checks again. */
	(void)iw3_frame_queue_update_check(iw3_updates_check_online);
}

static void on_crash_send_worker(dd_view_u8 payload)
{
	if (iw3_async_exiting())
	{
		return;
	}
	web_crash_policy policy;
	LD_CHECK(payload.len == sizeof policy);
	memcpy(&policy, payload.p, sizeof policy);
	uint8_t storage[IW3_PATH_CAP];
	dd_string folder;
	dd_status status = pf_app_data_folder(dd_slice_of(storage, sizeof storage), &folder);
	if (status == DD_OK)
	{
		status = iw3_send_pending_crash_reports(folder, policy, NULL);
	}
	if (status != DD_OK)
	{
		iw3_log(iw3_cs("crash reports"), dd_status_name(status));
	}
}

/* ---- Undo ---------------------------------------------------------------------------------------------------- */

bool iw3_frame_can_undo_last_action(void)
{
	if (state.file_operation_active)
	{
		return false;
	}
	if (iw3_frame_task_active())
	{
		/* Only Edit's draft undoes inside a task; Convert's and Rename's undo once they close. */
		return (state.active_view == IW3_VIEW_TYPE_EDIT || state.active_view == IW3_VIEW_TYPE_MEDIA_EDIT) &&
		       iw3_edit_view_can_undo();
	}
	return state.undo_enabled && state.undo_history != NULL && iw3_undo_history_can_undo(state.undo_history);
}

static void on_undo_confirm(void* ctx, uint32_t button)
{
	(void)ctx;
	if (button != IW3_DIALOG_OK)
	{
		return;
	}
	iw3_view_items_stop_media(iw3_view_state_instance());
	state.file_operation_active = true;
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();

	iw3_undo_report rep;
	iw3_undo_report_init(&rep);
	iw3_undo_history_undo(state.undo_history, &rep);

	state.file_operation_active = false;
	iw3_view_items_invalidate_all_files(iw3_view_state_instance());
	if (state.folder.len > 0 && folder_exists(state.folder))
	{
		(void)iw3_frame_open_folder(state.folder, false, true, iw3_string_empty());
	}
	iw3_folder_tree_refresh();
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();

	snprintf(state.status_text, sizeof state.status_text, "Undo: %zu paths restored, %zu conflicts, %zu failures.",
	         rep.restored, rep.conflicts, rep.failed);
	iw3_undo_report_free(&rep);
	iw3_frame_show_status();
	(void)iw3_dialog_message(IW3_ICON_INFO, iw3_cs("Undo results"), iw3_cs(state.status_text), NULL, NULL);
}

void iw3_frame_undo_last_action(void)
{
	if (state.file_operation_active)
	{
		return;
	}
	if (iw3_frame_task_active())
	{
		if (!iw3_frame_can_undo_last_action())
		{
			iw3_text_copy(dd_slice_of(state.status_text, sizeof state.status_text),
			              iw3_cs("This task has no draft edit to undo. Close it to undo a completed file task."));
			iw3_frame_show_status();
		}
		else
		{
			iw3_edit_view_undo();
		}
		return;
	}
	if (!state.undo_enabled || state.undo_history == NULL || !iw3_undo_history_can_undo(state.undo_history))
	{
		iw3_text_copy(dd_slice_of(state.status_text, sizeof state.status_text),
		              iw3_cs("No completed file task is available to undo."));
		iw3_frame_show_status();
		return;
	}
	char title[256];
	char desc_buf[192];
	const dd_string desc = iw3_undo_history_description(state.undo_history, dd_slice_of(desc_buf, sizeof desc_buf));
	snprintf(title, sizeof title, "Undo %.*s?", (int)desc.len, (const char*)desc.p);
	(void)iw3_dialog_confirm(IW3_ICON_UNDO, iw3_cs(title),
	                         iw3_cs(
								 "Restore the previous file state for this task's completed changes. Files changed "
								 "outside ImageWalker are refused, not overwritten. Recovery copies remain on disk."),
	                         iw3_cs("Undo"), on_undo_confirm, NULL);
}

/* ---- Settings load / save ------------------------------------------------------------------------------------ */

static void load_options(const sys_settings* store)
{
	const dd_string sec = iw3_cs("ImageWalker30");
	state.show_tree = true;
	state.folder_tree_width = 230;
	state.fit_image = true;
	state.verbose_metadata = false;
	state.saved_splitter_pos = -1;
	state.edit_tools_width = 0;
	state.rename_tools_width = 0;
	state.convert_tools_width = 0;
	state.detail_kinds = 0;
	state.show_other_screen = false;
	state.thumbnail_size = 128;
	state.paste_image_format = IW3_SAVE_PNG;
	state.show_mode_bar = true;
	state.check_for_updates = true;
	state.send_crash_reports = true;
	iw3_text_copy(dd_slice_of(state.available_version, sizeof state.available_version), iw3_app_version_text());
	state.first_run_today = true;
	state.first_run_ever = true;

	iw3_playback_options pb = {
		.volume = 100,
		.muted = false,
		.auto_play = false,
		.auto_advance = false,
		.resume = true,
		.repeat = IW3_REPEAT_NONE,
	};

	if (store != NULL)
	{
		uint32_t u = 0;
		int32_t iv = 0;
		bool b = false;
		char str_buf[IW3_PATH_CAP];
		dd_string s = iw3_string_empty();

		if (sys_settings_get_bool(store, sec, iw3_cs("ShowFolderTree"), &b))
		{
			state.show_tree = b;
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("FolderTreeWidth"), &iv))
		{
			state.folder_tree_width = iw3_clamp_i32(iv, 140, 1000);
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("FitImage"), &b))
		{
			state.fit_image = b;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("VerboseMetadata"), &b))
		{
			state.verbose_metadata = b;
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("SplitterPosition"), &iv))
		{
			state.saved_splitter_pos = iv;
		}
		(void)sys_settings_get_i32(store, sec, iw3_cs("EditToolsWidth"), &state.edit_tools_width);
		(void)sys_settings_get_i32(store, sec, iw3_cs("RenameToolsWidth"), &state.rename_tools_width);
		(void)sys_settings_get_i32(store, sec, iw3_cs("ConvertToolsWidth"), &state.convert_tools_width);
		if (sys_settings_get_i32(store, sec, iw3_cs("DetailKinds"), &iv) && iv >= 0)
		{
			state.detail_kinds = (uint32_t)iv & IW3_ALL_DETAIL_KINDS;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("ShowOtherScreen"), &b))
		{
			state.show_other_screen = b;
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("ZoomNavigator"), &iv))
		{
			iw3_setting()->zoom_navigator = iv == (int32_t)IW3_ZOOM_NAVIGATOR_MODE_OFF
			                                    ? IW3_ZOOM_NAVIGATOR_MODE_OFF
			                                    : IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE;
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("ThumbnailSize"), &iv))
		{
			state.thumbnail_size = iw3_clamp_i32(iv, 64, 256);
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("PasteImageFormat"), &iv))
		{
			state.paste_image_format = (iw3_image_save_format)iw3_clamp_i32(iv, 0, (int32_t)IW3_SAVE_AVIF);
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("PhotosOnly"), &b))
		{
			iw3_collection_state_set_photos_only(&state.collection, b);
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("SortField"), &iv))
		{
			iw3_collection_state_set_sort_field(&state.collection, (iw3_sort_field)iw3_clamp_i32(iv, 0, 5));
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("ShowModeBar"), &b))
		{
			state.show_mode_bar = b;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("OpenDestinationAfterTransfer"), &b))
		{
			state.open_destination_after_transfer = b;
		}
		if (sys_settings_get_text(store, sec, iw3_cs("LastTransferFolder"), dd_slice_of(str_buf, sizeof str_buf), &s,
		                          NULL) == DD_OK &&
		    s.len > 0)
		{
			state.last_transfer_folder = iw3_intern(s);
		}
		if (sys_settings_get_text(store, sec, iw3_cs("LastFolder"), dd_slice_of(str_buf, sizeof str_buf), &s, NULL) ==
		        DD_OK &&
		    s.len > 0)
		{
			state.last_folder = iw3_intern(s);
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("CheckForUpdates"), &b))
		{
			state.check_for_updates = b;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("SendCrashReports"), &b))
		{
			state.send_crash_reports = b;
		}
		if (sys_settings_get_text(store, sec, iw3_cs("AvailableVersion"), dd_slice_of(str_buf, sizeof str_buf), &s,
		                          NULL) == DD_OK &&
		    s.len > 0)
		{
			iw3_text_copy(dd_slice_of(state.available_version, sizeof state.available_version), s);
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("MinShowUpdateDay"), &iv))
		{
			state.min_show_update_day = iv;
		}
		const int32_t today = (int32_t)(sys_utc_now() / (INT64_C(86400) * INT64_C(10000000)));
		if (sys_settings_get_i32(store, sec, iw3_cs("LastRunDay"), &iv))
		{
			state.first_run_today = iv != today;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("FirstRunEver"), &b))
		{
			state.first_run_ever = b;
		}
		if (sys_settings_get_u32(store, sec, iw3_cs("Appearance"), &u))
		{
			iw3_theme_apply((iw3_appearance)iw3_clamp_i32((int32_t)u, 0, 2));
		}
		else
		{
			iw3_theme_apply(IW3_APPEARANCE_SYSTEM);
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("MediaVolume"), &iv))
		{
			pb.volume = iw3_clamp_i32(iv, 0, 200);
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("MediaMuted"), &b))
		{
			pb.muted = b;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("AutoPlay"), &b))
		{
			pb.auto_play = b;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("AutoAdvance"), &b))
		{
			pb.auto_advance = b;
		}
		if (sys_settings_get_bool(store, sec, iw3_cs("ResumePlayback"), &b))
		{
			pb.resume = b;
		}
		if (sys_settings_get_i32(store, sec, iw3_cs("Repeat"), &iv))
		{
			pb.repeat = (iw3_media_repeat)iw3_clamp_i32(iv, 0, 2);
		}
		if (sys_settings_get_text(store, sec, iw3_cs("SoundDevice"), dd_slice_of(str_buf, sizeof str_buf), &s, NULL) ==
		    DD_OK)
		{
			iw3_text_copy(dd_slice_of(pb.audio_output, sizeof pb.audio_output), s);
		}

		for (size_t i = 0; i < IW3_MAX_RECENT_TRANSFER_FOLDERS; i++)
		{
			char key[32];
			snprintf(key, sizeof key, "Path%zu", i);
			if (sys_settings_get_text(store, iw3_cs("RecentTransferFolders"), iw3_cs(key),
			                          dd_slice_of(str_buf, sizeof str_buf), &s, NULL) == DD_OK &&
			    s.len > 0)
			{
				iw3_frame_record_recent_transfer_folder(s);
			}
		}
	}
	else
	{
		iw3_theme_apply(IW3_APPEARANCE_SYSTEM);
	}

	/* The options belong to the Items view, whose player plays the media; exit saves them from there. */
	iw3_view_items_set_playback(iw3_view_state_instance(), &pb);
	if (state.player != NULL)
	{
		iw3_av_player_set_playback_options(state.player, iw3_view_items_playback());
	}
}

void iw3_frame_save_settings(void)
{
	sys_settings* store = iw3_settings_store();
	if (store == NULL)
	{
		return;
	}
	const dd_string sec = iw3_cs("ImageWalker30");
	(void)sys_settings_set_bool(store, sec, iw3_cs("ShowFolderTree"), state.show_tree);
	(void)sys_settings_set_i32(store, sec, iw3_cs("FolderTreeWidth"), state.folder_tree_width);
	(void)sys_settings_set_bool(store, sec, iw3_cs("FitImage"), iw3_view_items_fit());
	(void)sys_settings_set_bool(store, sec, iw3_cs("VerboseMetadata"), state.verbose_metadata);
	(void)sys_settings_set_i32(store, sec, iw3_cs("DetailKinds"), (int32_t)state.detail_kinds);
	(void)sys_settings_set_bool(store, sec, iw3_cs("ShowOtherScreen"), state.show_other_screen);
	(void)sys_settings_set_i32(store, sec, iw3_cs("ZoomNavigator"),
	                           iw3_setting()->zoom_navigator == IW3_ZOOM_NAVIGATOR_MODE_OFF
	                               ? (int32_t)IW3_ZOOM_NAVIGATOR_MODE_OFF
	                               : (int32_t)IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE);
	(void)sys_settings_set_i32(store, sec, iw3_cs("ThumbnailSize"), state.thumbnail_size);
	(void)sys_settings_set_i32(store, sec, iw3_cs("PasteImageFormat"), (int32_t)state.paste_image_format);
	(void)sys_settings_set_bool(store, sec, iw3_cs("PhotosOnly"), state.collection.photos_only);
	(void)sys_settings_set_i32(store, sec, iw3_cs("SortField"), (int32_t)state.collection.sort_field);
	(void)sys_settings_set_i32(store, sec, iw3_cs("SplitterPosition"), iw3_view_items_splitter_position());
	(void)sys_settings_set_i32(store, sec, iw3_cs("EditToolsWidth"), state.edit_tools_width);
	(void)sys_settings_set_i32(store, sec, iw3_cs("RenameToolsWidth"), state.rename_tools_width);
	(void)sys_settings_set_i32(store, sec, iw3_cs("ConvertToolsWidth"), state.convert_tools_width);
	(void)sys_settings_set_bool(store, sec, iw3_cs("ShowModeBar"), state.show_mode_bar);
	(void)sys_settings_set_bool(store, sec, iw3_cs("OpenDestinationAfterTransfer"),
	                            state.open_destination_after_transfer);
	(void)sys_settings_set_u32(store, sec, iw3_cs("Appearance"), (uint32_t)iw3_theme_choice());
	(void)sys_settings_set_text(store, sec, iw3_cs("LastTransferFolder"), state.last_transfer_folder);
	(void)sys_settings_set_text(store, sec, iw3_cs("LastFolder"), state.last_folder);
	(void)sys_settings_set_bool(store, sec, iw3_cs("CheckForUpdates"), state.check_for_updates);
	(void)sys_settings_set_bool(store, sec, iw3_cs("SendCrashReports"), state.send_crash_reports);
	(void)sys_settings_set_text(store, sec, iw3_cs("AvailableVersion"), iw3_cs(state.available_version));
	(void)sys_settings_set_i32(store, sec, iw3_cs("MinShowUpdateDay"), state.min_show_update_day);
	const int32_t today = (int32_t)(sys_utc_now() / (INT64_C(86400) * INT64_C(10000000)));
	(void)sys_settings_set_i32(store, sec, iw3_cs("LastRunDay"), today);
	(void)sys_settings_set_bool(store, sec, iw3_cs("FirstRunEver"), state.first_run_ever);

	iw3_settings_clear_section(iw3_cs("RecentTransferFolders"));
	for (size_t i = 0; i < state.recent_transfer_count && i < IW3_MAX_RECENT_TRANSFER_FOLDERS; i++)
	{
		char key[32];
		snprintf(key, sizeof key, "Path%zu", i);
		(void)sys_settings_set_text(store, iw3_cs("RecentTransferFolders"), iw3_cs(key),
		                            state.recent_transfer_folders[i]);
	}

	const iw3_playback_options pb = *iw3_view_items_playback();
	(void)sys_settings_set_i32(store, sec, iw3_cs("MediaVolume"), pb.volume);
	(void)sys_settings_set_bool(store, sec, iw3_cs("MediaMuted"), pb.muted);
	(void)sys_settings_set_bool(store, sec, iw3_cs("AutoPlay"), pb.auto_play);
	(void)sys_settings_set_bool(store, sec, iw3_cs("AutoAdvance"), pb.auto_advance);
	(void)sys_settings_set_bool(store, sec, iw3_cs("ResumePlayback"), pb.resume);
	(void)sys_settings_set_i32(store, sec, iw3_cs("Repeat"), (int32_t)pb.repeat);
	(void)sys_settings_set_text(store, sec, iw3_cs("SoundDevice"), iw3_cs(pb.audio_output));

	save_window_placement(store);
}

bool iw3_frame_can_exit(void)
{
	if (state.file_operation_active || state.checking_for_updates)
	{
		return false;
	}
	if (iw3_frame_task_active())
	{
		(void)iw3_frame_close_task();
		return false;
	}
	if (state.fullscreen)
	{
		iw3_frame_set_fullscreen(false);
		return false;
	}
	iw3_frame_save_settings();
	return true;
}

void iw3_frame_request_exit(void)
{
	ui_window* w = iw3_frame_window();
	if (w != NULL && ui_window_may_close(w))
	{
		if (w == s_test_window)
		{
			s_test_window_close(s_test_window_ctx);
			return;
		}
		const dd_status st = pf_window_close(IW3_WINDOW_MAIN);
		if (st != DD_OK)
		{
			iw3_log(iw3_cs("Close ImageWalker"), dd_status_name(st));
		}
	}
}

void iw3_frame_record_recent_transfer_folder(dd_string folder)
{
	if (folder.len == 0)
	{
		return;
	}
	const dd_string interned = iw3_intern(folder);
	for (size_t i = 0; i < state.recent_transfer_count; i++)
	{
		if (iw3_path_equal(state.recent_transfer_folders[i], interned))
		{
			for (size_t j = i; j > 0; j--)
			{
				state.recent_transfer_folders[j] = state.recent_transfer_folders[j - 1];
			}
			state.recent_transfer_folders[0] = interned;
			return;
		}
	}
	const size_t limit = IW3_MAX_RECENT_TRANSFER_FOLDERS;
	const size_t move_count = state.recent_transfer_count < limit ? state.recent_transfer_count : limit - 1;
	for (size_t j = move_count; j > 0; j--)
	{
		state.recent_transfer_folders[j] = state.recent_transfer_folders[j - 1];
	}
	state.recent_transfer_folders[0] = interned;
	if (state.recent_transfer_count < limit)
	{
		state.recent_transfer_count++;
	}
}

/* ---- System events ------------------------------------------------------------------------------------------- */

static void on_system_event(void* ctx, pf_system_event ev)
{
	(void)ctx;
	switch (ev)
	{
	case PF_SYS_OPTIONS_CHANGED:
	case PF_SYS_APPEARANCE_CHANGED: iw3_frame_invalidate_view(IW3_VIEW_INVALID_OPTIONS); break;
	case PF_SYS_SCREENS_CHANGED: iw3_frame_invalidate_view(IW3_VIEW_INVALID_VISUAL_OPTIONS); break;
	case PF_SYS_GRAPHICS_DEVICE_LOST:
		iw3_frame_free_graphics_resources(false, false);
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_APP_LAYOUT | IW3_VIEW_INVALID_VIEW_LAYOUT |
		                          IW3_VIEW_INVALID_VIEW_REDRAW);
		break;
	case PF_SYS_SUSPENDING:
	case PF_SYS_SESSION_ENDING: iw3_frame_save_settings(); break;
	case PF_SYS_DEVICES_CHANGED:
	case PF_SYS_SCREEN_LOCKED:
	case PF_SYS_SCREEN_UNLOCKED:
	case PF_SYS_RESUMED:
	case PF_SYS_CLIPBOARD_CHANGED: break;
	}
}

/* ---- Tools discovery worker ---------------------------------------------------------------------------------- */

typedef struct iw3_tools_msg
{
	iw3_tool_table* table;
} iw3_tools_msg;

static void discard_tools(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_tools_msg))
	{
		return;
	}
	iw3_tools_msg msg;
	memcpy(&msg, payload.p, sizeof msg);
	if (msg.table != NULL)
	{
		iw3_tool_table_free(msg.table);
		dd_free(iw3_alloc(), msg.table, sizeof(iw3_tool_table));
	}
}

static void on_tools_ui(dd_view_u8 payload);
static const iw3_disposable_task tools_ui_task = {on_tools_ui, discard_tools};

static void on_tools_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_tools_msg))
	{
		return;
	}
	iw3_tools_msg message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_tools_msg* const msg = &message;
	if (msg->table != NULL)
	{
		state.tools = *msg->table;
		dd_free(iw3_alloc(), msg->table, sizeof(iw3_tool_table));
		if (state.tools.issues.count > 0)
		{
			iw3_text_copy(dd_slice_of(state.status_text, sizeof state.status_text),
			              iw3_cs("Tool configuration needs attention. Open Help > Tool configuration."));
			iw3_frame_show_status();
		}
	}
}

static void on_tools_worker(dd_view_u8 payload)
{
	(void)payload;
	if (iw3_async_exiting())
	{
		return;
	}
	iw3_tool_table* table = (iw3_tool_table*)dd_alloc(iw3_alloc(), sizeof(iw3_tool_table));
	if (table == NULL)
	{
		return;
	}
	iw3_tool_table_init(table);
	char mod_buf[IW3_PATH_CAP];
	dd_string mod = iw3_string_empty();
	if (pf_app_data_folder(dd_slice_of(mod_buf, sizeof mod_buf), &mod) == DD_OK && mod.len > 0)
	{
		char json_buf[IW3_PATH_CAP];
		const dd_string json_path = iw3_path_combine(mod, iw3_cs("imagewalker30-tools.json"),
		                                             dd_slice_of(json_buf, sizeof json_buf));
		if (json_path.len > 0)
		{
			iw3_tool_table_load(table, json_path, NULL, 0);
		}
	}
	if (iw3_async_exiting())
	{
		iw3_tool_table_free(table);
		dd_free(iw3_alloc(), table, sizeof(iw3_tool_table));
		return;
	}
	const iw3_tools_msg msg = {.table = table};
	if (iw3_ui_post_disposable(&tools_ui_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		iw3_tool_table_free(table);
		dd_free(iw3_alloc(), table, sizeof(iw3_tool_table));
	}
}

/* ---- Window startup ------------------------------------------------------------------------------------------ */

dd_status iw3_frame_start_window(bool offscreen, dd_error* error)
{
	if (state.window_started)
	{
		return DD_OK;
	}

	sys_settings* store = iw3_settings_store();
	load_options(store);
	iw3_commands_update_state();

	pf_window_desc desc;
	memset(&desc, 0, sizeof desc);
	desc.title = iw3_cs("ImageWalker 3.0");
	desc.kind = PF_WINDOW_APP;
	desc.size = (ld_size){1280, 800};
	desc.min_size = (ld_size){640, 480};
	desc.flags = PF_WINDOW_ACCEPTS_DROPS;
	if ((pf_capabilities() & PF_CAP_DRAWN_CAPTION) != 0)
	{
		desc.flags |= PF_WINDOW_DRAWN_CAPTION;
	}
	if (offscreen)
	{
		desc.flags |= PF_WINDOW_OFFSCREEN | PF_WINDOW_NO_FOCUS;
	}
	if (store != NULL)
	{
		read_window_placement(store, &desc.placement);
	}

	const dd_status st = pf_window_open(IW3_WINDOW_MAIN, &desc);
	if (st != DD_OK)
	{
		dd_fail(error, st, iw3_cs("ImageWalker 3.0 could not create its main window."));
		return st;
	}

	ui_window* w = iw3_frame_window();
	if (w == NULL)
	{
		return DD_NOT_FOUND;
	}

	state.window_started = true;
	state.active_view = IW3_VIEW_TYPE_ITEMS;
	state.progress_percent = 100;

	(void)pf_system_listen(on_system_event, NULL);
	(void)pf_window_set_dark_caption(IW3_WINDOW_MAIN, iw3_theme_dark());
	ui_window_set_theme(w, iw3_theme_current());

	ui_window_set_slots(w, (ui_slot_list){main_slots, sizeof main_slots / sizeof main_slots[0]});
	(void)ui_window_set_view(w, IW3_SLOT_TITLE, iw3_toolbar_title_view(), iw3_toolbar_title_fn, NULL);
	/* The mailbox opens before the other views are placed: a view placed may post work whose result comes back at once,
	   such as the folder tree's roots. */
	set_mailbox_view(iw3_toolbar_title_view());
	iw3_async_set_mailbox(mailbox_view());
	(void)ui_window_set_view(w, IW3_SLOT_STATUS, iw3_toolbar_status_view(), iw3_toolbar_status_fn, NULL);
	(void)ui_window_set_view(w, IW3_SLOT_MODE_BAR, iw3_mode_bar_view(), iw3_mode_bar_fn, NULL);
	iw3_folder_tree_init(NULL);
	(void)ui_window_set_view(w, IW3_SLOT_FOLDER_TREE, iw3_folder_tree_view(), iw3_folder_tree_fn, NULL);
	(void)ui_window_set_view(w, IW3_SLOT_CLIENT, iw3_view_items_ops.view(), iw3_view_items_ops.fn, NULL);

	iw3_frame_load_shortcuts();
	iw3_frame_update_mode_bar();

	iw3_view_state* const vs = iw3_view_state_instance();
	iw3_view_items_ops.activate(vs, desc.size);
	iw3_view_items_set_thumbnail_size(vs, state.thumbnail_size);
	iw3_view_items_set_detail_kinds(vs, state.detail_kinds);
	iw3_view_items_set_fit(vs, state.fit_image);
	iw3_view_items_set_verbose_metadata(vs, state.verbose_metadata);
	if (state.saved_splitter_pos >= 0)
	{
		iw3_view_items_set_splitter_position(vs, state.saved_splitter_pos);
	}

	iw3_frame_update_visibility();
	iw3_frame_focus_view();

	(void)ui_view_timer(mailbox_view(), IW3_TIMER_TICK, IW3_TICK_INTERVAL_MS);
	/* Unchecked: refused, the tool table stays empty. */
	(void)iw3_async_post(IW3_QUEUE_TOOLS, on_tools_worker, (dd_view_u8){0});
	start_daily_update_check();
	/* The drives are asked for first: the folder opened below is revealed in the tree once they arrive. */
	iw3_folder_tree_refresh();
	iw3_frame_open_default_folder();
	return DD_OK;
}

/* ---- CLI parsing & test thread ------------------------------------------------------------------------------- */

static bool is_switch_arg(dd_string arg)
{
	if (arg.len == 0)
	{
		return false;
	}
	const char c = (char)arg.p[0];
	return c == '-' || (c == '/' && iw3_path_separator() == '\\');
}

static dd_string strip_switch(dd_string arg)
{
	while (arg.len > 1 && is_switch_arg(arg))
	{
		arg.p++;
		arg.len--;
	}
	return arg;
}

static bool switch_is(dd_string arg, const char* name)
{
	const dd_string stripped = strip_switch(arg);
	return iw3_iequals(stripped, iw3_cs(name));
}

/* ---- Application lifecycle ----------------------------------------------------------------------------------- */

void iw3_app_config(pf_config* config, pf_app* app, iw3_app_test_fn* tests)
{
	memset(config, 0, sizeof *config);
	config->name = dd_string_cstr("ImageWalker 3.0");
	config->crash_reports = tests == NULL && !iw3_store_build();
	config->app_id = dd_string_cstr("com.imagewalker.ImageWalker30");
	config->alloc = iw3_alloc();
	config->ui = iw3_ui_app();
	config->agent = iw3_mcp_app();
	config->render = PF_RENDER_AUTO;
	config->data_place = PF_DATA_BESIDE_PROGRAM;
	config->fonts.icons = iw3_cs("FluentSystemIcons-Resizable");
	config->fonts.icon_font = iw3_resource_icon_font();

	memset(app, 0, sizeof *app);
	app->start = iw3_app_start;
	app->stop = iw3_app_stop;
	g_tests = tests;
}

dd_status iw3_app_start(void* ctx, const pf_start* start)
{
	(void)ctx;
	memset(&state, 0, sizeof state);
	iw3_collection_state_init(&state.collection);
	iw3_history_state_init(&state.history);
	state.network_allowed = true;
	state.progress_percent = 100;
	state.show_tree = true;
	state.show_mode_bar = true;
	state.active_view = IW3_VIEW_TYPE_ITEMS;
	state.fit_image = true;
	state.thumbnail_size = 128;
	state.folder_tree_width = 230;
	state.saved_splitter_pos = -1;

	bool run_tests = g_tests != NULL;
	bool skip_clipboard = false;
	dd_string test_filter = iw3_string_empty();
	bool profile_refused = false;
	const iw3_screenshot_request screenshot = iw3_screenshot_parse_args(start->args);
	if (screenshot.enabled && screenshot.output[0] == '\0')
	{
		iw3_screenshot_report_usage();
		pf_quit(2);
		return DD_OK;
	}
	if (screenshot.enabled && screenshot.input[0] != '\0')
	{
		iw3_text_copy(dd_slice_of(state.initial_path, sizeof state.initial_path), iw3_cs(screenshot.input));
	}

	ui_agent_command_line agent_cl;
	memset(&agent_cl, 0, sizeof agent_cl);
	for (size_t i = 1; i < start->args.len && !screenshot.enabled; i++)
	{
		const dd_string arg = start->args.p[i];
		const bool absolute_posix_path = arg.len > 0 && arg.p[0] == '/' && !is_switch_arg(arg);
		if (!absolute_posix_path && ui_agent_command_line_read(&agent_cl, arg))
		{
			continue;
		}
		if (switch_is(arg, "test"))
		{
			run_tests = true;
		}
		else if (switch_is(arg, "test-no-clipboard"))
		{
			run_tests = true;
			skip_clipboard = true;
		}
		else if (is_switch_arg(arg) && strip_switch(arg).len > 5 &&
		         iw3_iequals(dd_string_make(strip_switch(arg).p, 5), iw3_cs("test:")))
		{
			/* The test program runs the cases whose names match: /test:folder_tree, /test:task_*. */
			run_tests = true;
			const dd_string s = strip_switch(arg);
			test_filter = dd_string_make(s.p + 5, s.len - 5);
		}
		else if (is_switch_arg(arg))
		{
			const dd_string s = strip_switch(arg);
			if (iw3_iequals(s, iw3_cs("profile")))
			{
				profile_refused = true;
			}
			else if (s.len >= 8 && iw3_iequals(dd_string_make(s.p, 7), iw3_cs("profile")) &&
			         (s.p[7] == ':' || s.p[7] == '='))
			{
				const dd_string prof = {s.p + 8, s.len - 8};
				if (prof.len == 0 || prof.len >= sizeof state.profile_folder)
				{
					profile_refused = true;
				}
				else
				{
					iw3_text_copy(dd_slice_of(state.profile_folder, sizeof state.profile_folder), prof);
				}
			}
		}
		else if (state.initial_path[0] == '\0' && arg.len > 0)
		{
			iw3_text_copy(dd_slice_of(state.initial_path, sizeof state.initial_path), arg);
		}
	}

	if (profile_refused)
	{
		iw3_diagnostics_console_to_stderr(true);
		iw3_diagnostics_write(iw3_cs("ImageWalker: -profile names a folder: -profile:<folder>.\n"));
		state.console_mode = true;
		pf_quit(2);
		return DD_OK;
	}

	ui_agent_options agent_opts;
	memset(&agent_opts, 0, sizeof agent_opts);
	if (start->agent)
	{
		ui_agent_command_line_options(&agent_cl, &agent_opts);
		state.network_allowed = !screenshot.enabled && agent_opts.allow.network;
		iw3_diagnostics_console_to_stderr(true);
	}
	else
	{
		state.network_allowed = !screenshot.enabled;
	}

	state.reports_crashes = !run_tests && state.profile_folder[0] == '\0' && !screenshot.enabled &&
	                        (!start->agent || agent_opts.allow.network);
	iw3_keep_crash_report_text(state.reports_crashes);

	if (run_tests && !start->agent)
	{
		state.console_mode = true;
		if (g_tests == NULL)
		{
			iw3_diagnostics_write(iw3_cs("ImageWalker 3.0's tests are a program of their own: imagewalker30-tests.\n"));
			pf_quit(2);
			return DD_OK;
		}
		/* Even headless tests can call platform UI APIs once the platform has started. */
		const int exit_code = g_tests(skip_clipboard, test_filter);
		iw3_async_stop();
		pf_quit(exit_code);
		return DD_OK;
	}

	if (state.profile_folder[0] != '\0')
	{
		iw3_settings_use_folder(iw3_cs(state.profile_folder), start->agent);
		if (iw3_settings_store() == NULL)
		{
			iw3_diagnostics_console_to_stderr(true);
			iw3_diagnostics_write(iw3_cs("ImageWalker: could not open the -profile settings folder.\n"));
			state.console_mode = true;
			pf_quit(2);
			return DD_OK;
		}
	}

	if (!start->agent || agent_opts.allow.write)
	{
		if (iw3_undo_initialize_live_history(iw3_cs(state.profile_folder), NULL) == DD_OK)
		{
			state.undo_history = iw3_undo_history_instance();
			state.undo_enabled = true;
		}
	}

	if (!start->agent && pf_settings() != NULL && sys_guard_read(pf_settings(), SYS_GUARD_HW_VIDEO_DECODE))
	{
		sys_guard_suppress(SYS_GUARD_HW_VIDEO_DECODE, true);
		iw3_log(iw3_cs("video"), iw3_cs("previous run stopped during hardware playback - using software this run"));
	}
	const iw3_av_host av_host = {.invalidate_view = NULL, .ctx = NULL};
	state.player = iw3_av_player_create(av_host, NULL, NULL);

	dd_error err = {0};
	const dd_status async_st = iw3_async_start(&err);
	if (async_st != DD_OK)
	{
		iw3_log(iw3_cs("app"), iw3_cs(err.text));
		return async_st;
	}

	const bool offscreen = start->agent && agent_opts.presence != UI_AGENT_PRESENCE_VISIBLE;
	const dd_status window_st = iw3_frame_start_window(offscreen, NULL);
	if (window_st == DD_OK && !start->agent && state.reports_crashes && !iw3_store_build())
	{
		/* The window has loaded the user's options. Only the snapshot crosses to the worker. */
		const web_crash_policy policy = {.run_may_report = true, .user_allows = state.send_crash_reports};
		const dd_status posted = iw3_async_post(IW3_QUEUE_WEB, on_crash_send_worker, IW3_PAYLOAD(policy));
		if (posted != DD_OK)
		{
			iw3_log(iw3_cs("queue crash reports"), dd_status_name(posted));
		}
	}
	if (window_st == DD_OK && screenshot.enabled)
	{
		/* The timer saves the window and closes it; iw3_app_stop answers the exit code. */
		ui_view* const timer_view = mailbox_view();
		if (timer_view == NULL || !iw3_screenshot_arm(&screenshot, IW3_WINDOW_MAIN) ||
		    ui_view_timer(timer_view, IW3_TIMER_SCREENSHOT, IW3_SCREENSHOT_DELAY_MS) != DD_OK)
		{
			iw3_screenshot_report(iw3_cs("could not start the screenshot's timer."));
			pf_quit(1);
		}
	}
	return window_st;
}

void iw3_app_stop(void* ctx)
{
	(void)ctx;
	if (state.console_mode)
	{
		iw3_settings_use_folder(iw3_string_empty(), false);
		iw3_collection_state_free(&state.collection);
		iw3_history_state_free(&state.history);
		iw3_intern_shutdown();
		return;
	}

	sys_atomic_store_u32(&state.closing, 1u);
	/* A screenshot asked for and not saved fails the run, whichever way its window closed. */
	const int screenshot_code = iw3_screenshot_result(0);
	if (screenshot_code != 0)
	{
		pf_quit(screenshot_code);
	}
	(void)pf_system_listen(NULL, NULL);
	iw3_async_set_mailbox(NULL);

	if (state.other_screen_shown)
	{
		iw3_other_screen_hide();
		state.other_screen_shown = false;
	}

	if (state.window_started)
	{
		iw3_frame_save_settings();
		/* A save reopens playback in Edit. Join the view's player before the platform frees its audio output. */
		const iw3_view_ops* ops = iw3_frame_view_ops(state.active_view);
		if (ops != NULL && ops->deactivate != NULL)
		{
			ops->deactivate(iw3_view_state_instance());
		}
	}

	iw3_async_stop();
	/* After the workers stop, and before the paths its folders hold are freed with the interned strings. */
	iw3_folder_tree_reset();
	/* What the views, the shown tune and the shared view state still hold, so a restart in the same process, or an
	   allocator check at exit, finds nothing left over. */
	iw3_view_items_release();
	iw3_retro_forget_tune();
	iw3_view_state_release();

	if (state.player != NULL)
	{
		iw3_av_player_stop(state.player);
		iw3_av_player_destroy(state.player);
		state.player = NULL;
	}

	if (sys_guard_suppressed(SYS_GUARD_HW_VIDEO_DECODE))
	{
		if (pf_settings() != NULL && !sys_guard_set(pf_settings(), SYS_GUARD_HW_VIDEO_DECODE, false))
		{
			iw3_log(iw3_cs("video"), iw3_cs("could not clear the video recovery marker"));
		}
		sys_guard_suppress(SYS_GUARD_HW_VIDEO_DECODE, false);
	}

	if (state.undo_enabled)
	{
		iw3_undo_history_destroy(state.undo_history);
		state.undo_history = NULL;
		state.undo_enabled = false;
	}

	iw3_collection_state_free(&state.collection);
	iw3_history_state_free(&state.history);
	iw3_settings_use_folder(iw3_string_empty(), false);
	iw3_intern_shutdown();
}

static iw3_presentation_test_fn* s_pres_test_fn;
static void* s_pres_test_ctx;

void iw3_frame_set_presentation_test_handler(iw3_presentation_test_fn* fn, void* ctx)
{
	s_pres_test_fn = fn;
	s_pres_test_ctx = ctx;
}

void iw3_frame_presentation_changed(const iw3_image* image, bool is_photo)
{
	if (s_pres_test_fn != NULL)
	{
		s_pres_test_fn(s_pres_test_ctx, image, is_photo);
	}
	iw3_frame_sync_presentation(NULL);
}

void iw3_frame_sync_presentation(iw3_view_state* s)
{
	if (ui_view_shown(iw3_view_presentation_ops.view()))
	{
		iw3_view_presentation_ops.update_media_elements(s != NULL ? s : iw3_view_state_instance());
	}
}

void iw3_frame_shown_changed(ld_rectf shown, bool has_shown)
{
	if (state.other_screen_shown)
	{
		const iw3_rectd part = {(double)shown.x, (double)shown.y, (double)shown.width, (double)shown.height};
		iw3_view_presentation_window_shown(has_shown, part);
	}
}
