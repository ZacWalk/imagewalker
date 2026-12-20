// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Mode-bar presentation, places and pinned folder shortcuts, and hosting of the active
// task views (MainWindowTasks.cpp).

#include "app.h"
#include "app_commands.h"
#include "app_internal.h"
#include "app_settings.h"
#include "app_util.h"
#include "files.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/known.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/ui/command.h"
#include "view_batch.h"
#include "view_edit.h"
#include "view_items.h"
#include "view_mode_bar.h"
#include "view_rename.h"

#include <stdio.h>
#include <string.h>

/* ---- Mode IDs (matching MainWindow.h::ModeId) ---------------------------------------------------------------- */

enum
{
	IW3_MODE_BROWSE = 1,
	IW3_MODE_FOLDERS = 2,
	IW3_MODE_CONVERT = 3,
	IW3_MODE_RENAME = 4,
	IW3_MODE_EDIT = 5,
	IW3_MODE_FULLSCREEN = 6,
	IW3_MODE_SHORTCUT_FIRST = 100
};

static bool handlers_registered;

static dd_string shortcut_caption(dd_string path)
{
	const dd_string name = sys_path_file_name(path);
	return name.len > 0 ? name : path;
}

static iw3_mode_glyph place_glyph(sys_known_folder folder)
{
	switch (folder)
	{
	case SYS_KNOWN_PICTURES:
	case SYS_KNOWN_ONEDRIVE_PICTURES:
	case SYS_KNOWN_ONEDRIVE_CAMERA_ROLL: return IW3_MODE_GLYPH_PICTURES;
	case SYS_KNOWN_VIDEO:
	case SYS_KNOWN_ONEDRIVE_VIDEO: return IW3_MODE_GLYPH_VIDEOS;
	case SYS_KNOWN_MUSIC:
	case SYS_KNOWN_ONEDRIVE_MUSIC: return IW3_MODE_GLYPH_MUSIC;
	case SYS_KNOWN_DOCUMENTS: return IW3_MODE_GLYPH_DOCUMENTS;
	case SYS_KNOWN_DESKTOP: return IW3_MODE_GLYPH_DESKTOP;
	case SYS_KNOWN_DOWNLOADS: return IW3_MODE_GLYPH_DOWNLOADS;
	case SYS_KNOWN_HOME:
	case SYS_KNOWN_ROAMING_APP_DATA: return IW3_MODE_GLYPH_FOLDER;
	}
	return IW3_MODE_GLYPH_FOLDER;
}

static void on_mode_bar_command(void* ctx, const iw3_mode_button* button)
{
	(void)ctx;
	if (button != NULL)
	{
		iw3_frame_mode_bar_command((uint32_t)button->id, button->path);
	}
}

static void on_mode_bar_remove(void* ctx, const iw3_mode_button* button)
{
	(void)ctx;
	if (button != NULL)
	{
		iw3_frame_remove_shortcut(button->path);
	}
}

static void ensure_mode_bar_handlers(void)
{
	if (!handlers_registered)
	{
		handlers_registered = true;
		iw3_mode_bar_set_command_handler(on_mode_bar_command, NULL);
		iw3_mode_bar_set_remove_handler(on_mode_bar_remove, NULL);
	}
}

/* ---- Shortcuts & places -------------------------------------------------------------------------------------- */

void iw3_frame_load_shortcuts(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	iw3_array places_arr;
	iw3_array_init(&places_arr, sizeof(iw3_place));
	(void)iw3_places(&places_arr);

	app->place_count = places_arr.count < IW3_MAX_PLACES ? places_arr.count : IW3_MAX_PLACES;
	app->shortcut_count = 0;
	const iw3_place* pl = (const iw3_place*)places_arr.p;
	for (size_t i = 0; i < app->place_count; i++)
	{
		app->places[i] = pl[i];
		app->shortcuts[app->shortcut_count++] = pl[i].path;
	}
	iw3_array_free(&places_arr);

	const sys_settings* store = iw3_settings_store();
	if (store == NULL)
	{
		return;
	}
	for (size_t i = 0; i < IW3_MAX_SHORTCUTS; i++)
	{
		char key[32];
		snprintf(key, sizeof key, "Path%zu", i);
		char buf[IW3_PATH_CAP];
		dd_string s = iw3_string_empty();
		if (sys_settings_get_text(store, iw3_cs("Shortcuts"), iw3_cs(key), dd_slice_of(buf, sizeof buf), &s, NULL) !=
		        DD_OK ||
		    s.len == 0)
		{
			continue;
		}
		sys_path_state st = {0};
		if (sys_path_state_get(s, &st, NULL) != DD_OK || st.presence != SYS_PRESENCE_FOUND ||
		    (st.flags & SYS_STATE_DIRECTORY) == 0)
		{
			continue;
		}
		bool dup = false;
		for (size_t j = 0; j < app->shortcut_count; j++)
		{
			if (iw3_path_equal(app->shortcuts[j], s))
			{
				dup = true;
				break;
			}
		}
		if (!dup && app->shortcut_count < IW3_MAX_SHORTCUTS + IW3_MAX_PLACES)
		{
			app->shortcuts[app->shortcut_count++] = iw3_intern(s);
		}
	}
}

void iw3_frame_save_shortcuts(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	dd_string pinned[IW3_MAX_SHORTCUTS];
	size_t pinned_count = 0;
	for (size_t i = 0; i < app->shortcut_count && pinned_count < IW3_MAX_SHORTCUTS; i++)
	{
		if (!iw3_frame_is_place_folder(app->shortcuts[i]))
		{
			pinned[pinned_count++] = app->shortcuts[i];
		}
	}
	iw3_settings_clear_section(iw3_cs("Shortcuts"));
	sys_settings* store = iw3_settings_store();
	if (store == NULL)
	{
		return;
	}
	for (size_t i = 0; i < pinned_count; i++)
	{
		char key[32];
		snprintf(key, sizeof key, "Path%zu", i);
		(void)sys_settings_set_text(store, iw3_cs("Shortcuts"), iw3_cs(key), pinned[i]);
	}
}

bool iw3_frame_is_place_folder(dd_string path)
{
	if (path.len == 0)
	{
		return false;
	}
	const iw3_app_state* const app = iw3_app_state_get();
	for (size_t i = 0; i < app->place_count; i++)
	{
		if (iw3_path_equal(app->places[i].path, path))
		{
			return true;
		}
	}
	return false;
}

bool iw3_frame_is_favorite_folder(dd_string path)
{
	if (path.len == 0)
	{
		return false;
	}
	const iw3_app_state* const app = iw3_app_state_get();
	for (size_t i = 0; i < app->shortcut_count; i++)
	{
		if (iw3_path_equal(app->shortcuts[i], path))
		{
			return true;
		}
	}
	return false;
}

bool iw3_frame_is_pinned_folder(dd_string path)
{
	return iw3_frame_is_favorite_folder(path) && !iw3_frame_is_place_folder(path);
}

bool iw3_frame_can_add_favorite_folder(void)
{
	const iw3_app_state* const app = iw3_app_state_get();
	size_t pinned_count = 0;
	for (size_t i = 0; i < app->shortcut_count; i++)
	{
		if (!iw3_frame_is_place_folder(app->shortcuts[i]))
		{
			pinned_count++;
		}
	}
	return pinned_count < IW3_MAX_SHORTCUTS;
}

void iw3_frame_toggle_favorite_folder(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active || iw3_frame_task_active() || app->folder.len == 0 ||
	    iw3_frame_is_place_folder(app->folder))
	{
		return;
	}
	if (iw3_frame_is_pinned_folder(app->folder))
	{
		size_t w = 0;
		for (size_t i = 0; i < app->shortcut_count; i++)
		{
			if (!iw3_path_equal(app->shortcuts[i], app->folder))
			{
				app->shortcuts[w++] = app->shortcuts[i];
			}
		}
		app->shortcut_count = w;
	}
	else if (iw3_frame_can_add_favorite_folder())
	{
		if (app->shortcut_count < IW3_MAX_SHORTCUTS + IW3_MAX_PLACES)
		{
			app->shortcuts[app->shortcut_count++] = app->folder;
		}
	}
	else
	{
		return;
	}
	iw3_frame_save_shortcuts();
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();
}

void iw3_frame_remove_shortcut(dd_string path)
{
	if (path.len == 0)
	{
		return;
	}
	iw3_app_state* const app = iw3_app_state_get();
	size_t w = 0;
	bool removed = false;
	for (size_t i = 0; i < app->shortcut_count; i++)
	{
		if (iw3_path_equal(app->shortcuts[i], path))
		{
			removed = true;
		}
		else
		{
			app->shortcuts[w++] = app->shortcuts[i];
		}
	}
	if (!removed)
	{
		return;
	}
	app->shortcut_count = w;
	iw3_frame_save_shortcuts();
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();
}

/* ---- Mode bar presentation ----------------------------------------------------------------------------------- */

void iw3_frame_update_mode_bar(void)
{
	ensure_mode_bar_handlers();
	const iw3_app_state* const app = iw3_app_state_get();
	const bool task = iw3_frame_task_active();
	const bool busy = app->file_operation_active || task;
	const bool has_selection = !busy && iw3_view_items_selection_count() > 0;
	const bool has_photos = !busy && iw3_frame_has_photo_selection();
	const bool has_editable = !busy && iw3_frame_editable_item().len > 0;

	const iw3_mode_button modes[5] = {
		{.id = IW3_MODE_FOLDERS,
	     .glyph = IW3_MODE_GLYPH_FOLDERS,
	     .caption = iw3_cs("Folders"),
	     .checked = app->show_tree,
	     .enabled = !busy,
	     .separator_after = true,
	     .tooltip = iw3_cs("Folder tree"),
	     .keys = {(UI_KEY_F1 + 3) | UI_MOD_ALT}},
		{.id = IW3_MODE_EDIT,
	     .glyph = IW3_MODE_GLYPH_EDIT,
	     .caption = iw3_cs("Edit"),
	     .checked = app->active_view == IW3_VIEW_TYPE_EDIT || app->active_view == IW3_VIEW_TYPE_MEDIA_EDIT,
	     .enabled = has_editable,
	     .tooltip = iw3_cs("Edit image"),
	     .detail = has_editable ? iw3_cs("") : iw3_cs("Select a photo, video or audio file to edit"),
	     .keys = {'E'}},
		{.id = IW3_MODE_CONVERT,
	     .glyph = IW3_MODE_GLYPH_CONVERT,
	     .caption = iw3_cs("Convert"),
	     .checked = app->active_view == IW3_VIEW_TYPE_CONVERT,
	     .enabled = has_photos,
	     .tooltip = iw3_cs("Convert or resize"),
	     .detail = has_photos ? iw3_cs("") : iw3_cs("Select photos to convert"),
	     .keys = {(UI_KEY_F1 + 7) | UI_MOD_CTRL}},
		{.id = IW3_MODE_RENAME,
	     .glyph = IW3_MODE_GLYPH_RENAME,
	     .caption = iw3_cs("Rename"),
	     .checked = app->active_view == IW3_VIEW_TYPE_RENAME,
	     .enabled = has_selection,
	     .tooltip = iw3_cs("Batch rename"),
	     .detail = has_selection ? iw3_cs("") : iw3_cs("Select the items to rename"),
	     .keys = {'R' | UI_MOD_CTRL | UI_MOD_ALT}},
		{.id = IW3_MODE_FULLSCREEN,
	     .glyph = IW3_MODE_GLYPH_FULLSCREEN,
	     .caption = iw3_cs("Full screen"),
	     .checked = app->fullscreen,
	     .enabled = !busy,
	     .tooltip = iw3_cs("Full screen"),
	     .keys = {UI_KEY_F1 + 10}},
	};
	iw3_mode_bar_set_modes((iw3_mode_button_view){modes, 5});

	iw3_mode_button shortcuts[IW3_MAX_SHORTCUTS + IW3_MAX_PLACES];
	memset(shortcuts, 0, sizeof shortcuts);
	size_t sc_count = 0;
	int32_t id = IW3_MODE_SHORTCUT_FIRST;
	for (size_t i = 0; i < app->shortcut_count && sc_count < IW3_MAX_SHORTCUTS + IW3_MAX_PLACES; i++)
	{
		const dd_string path = app->shortcuts[i];
		iw3_mode_button* btn = &shortcuts[sc_count++];
		btn->id = id++;
		btn->glyph = IW3_MODE_GLYPH_FOLDER;
		bool is_place = false;
		for (size_t p = 0; p < app->place_count; p++)
		{
			if (iw3_path_equal(app->places[p].path, path))
			{
				btn->glyph = place_glyph(app->places[p].folder);
				is_place = true;
				break;
			}
		}
		btn->caption = shortcut_caption(path);
		btn->path = path;
		btn->checked = iw3_path_equal(path, app->folder);
		btn->enabled = !busy;
		btn->removable = !is_place;
		btn->tooltip = btn->caption;
		btn->detail = path;
	}
	iw3_mode_bar_set_shortcuts((iw3_mode_button_view){shortcuts, sc_count});
}

void iw3_frame_mode_bar_command(uint32_t id, dd_string path)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return;
	}
	switch (id)
	{
	case IW3_MODE_BROWSE: (void)iw3_frame_close_task(); return;
	case IW3_MODE_FOLDERS: iw3_frame_show_folder_tree(!app->show_tree); return;
	case IW3_MODE_CONVERT:
		if (app->active_view == IW3_VIEW_TYPE_CONVERT)
		{
			(void)iw3_frame_close_task();
		}
		else
		{
			iw3_frame_open_convert_task();
		}
		return;
	case IW3_MODE_RENAME:
		if (app->active_view == IW3_VIEW_TYPE_RENAME)
		{
			(void)iw3_frame_close_task();
		}
		else
		{
			iw3_frame_open_rename_task();
		}
		return;
	case IW3_MODE_EDIT:
		if (app->active_view == IW3_VIEW_TYPE_EDIT || app->active_view == IW3_VIEW_TYPE_MEDIA_EDIT)
		{
			(void)iw3_frame_close_task();
		}
		else
		{
			iw3_frame_open_edit_task();
		}
		return;
	case IW3_MODE_FULLSCREEN:
		if (!iw3_frame_close_task())
		{
			return;
		}
		iw3_frame_set_fullscreen(!app->fullscreen);
		return;
	default: break;
	}
	if (path.len > 0 && iw3_frame_close_task())
	{
		(void)iw3_frame_open_folder(path, true, true, iw3_string_empty());
	}
}

/* ---- Selection helpers --------------------------------------------------------------------------------------- */

bool iw3_frame_has_photo_selection(void)
{
	const iw3_item_set* sel = iw3_view_items_selected_items();
	if (sel == NULL)
	{
		return false;
	}
	const size_t n = iw3_item_set_count(sel);
	if (n == 0)
	{
		return false;
	}
	for (size_t i = 0; i < n; i++)
	{
		const iw3_item* it = iw3_item_set_at(sel, i);
		if (it == NULL || !iw3_is_supported_image(it->path))
		{
			return false;
		}
	}
	return true;
}

static bool is_editable_path(dd_string path)
{
	if (path.len == 0)
	{
		return false;
	}
	const iw3_item_kind kind = iw3_classify(path, false);
	if (kind != IW3_ITEM_AUDIO && kind != IW3_ITEM_VIDEO)
	{
		return iw3_is_editable_image(path);
	}
	if (iw3_retro_is_rendered(path))
	{
		return false;
	}
	sys_path_state st = {0};
	return sys_path_state_get(path, &st, NULL) == DD_OK && st.presence == SYS_PRESENCE_FOUND &&
	       (st.flags & SYS_STATE_DIRECTORY) == 0;
}

dd_string iw3_frame_editable_item(void)
{
	const iw3_app_state* const app = iw3_app_state_get();
	const int32_t focused = iw3_view_items_focused_index();
	if (focused >= 0 && (size_t)focused < app->collection.visible_items.count)
	{
		const iw3_folder_item* vis = (const iw3_folder_item*)app->collection.visible_items.p;
		if (is_editable_path(vis[focused].path))
		{
			return vis[focused].path;
		}
	}
	const iw3_item_set* sel = iw3_view_items_selected_items();
	if (sel != NULL && iw3_item_set_count(sel) == 1)
	{
		const iw3_item* it = iw3_item_set_at(sel, 0);
		if (it != NULL && is_editable_path(it->path))
		{
			return it->path;
		}
	}
	return iw3_string_empty();
}

/* ---- Task hosting -------------------------------------------------------------------------------------------- */

bool iw3_frame_task_active(void)
{
	const iw3_app_state* const app = iw3_app_state_get();
	return app->active_view == IW3_VIEW_TYPE_CONVERT || app->active_view == IW3_VIEW_TYPE_RENAME ||
	       app->active_view == IW3_VIEW_TYPE_EDIT || app->active_view == IW3_VIEW_TYPE_MEDIA_EDIT;
}

bool iw3_frame_open_task(iw3_view_type type)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return false;
	}
	if (!iw3_frame_close_task())
	{
		return false;
	}
	if (iw3_frame_view_ops(type) == NULL)
	{
		return false;
	}
	iw3_view_items_stop_media(iw3_view_state_instance());
	app->information_progress_active = false;
	app->scanning = false;
	app->progress_percent = 100;
	iw3_frame_view_changed(type);
	iw3_frame_update_title();
	iw3_frame_update_mode_bar();
	iw3_frame_update_visibility();
	iw3_commands_update_state();
	return true;
}

bool iw3_frame_close_task(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (!iw3_frame_task_active())
	{
		return true;
	}
	const iw3_view_ops* ops = iw3_frame_view_ops(app->active_view);
	if (ops != NULL && ops->can_exit != NULL && !ops->can_exit(NULL))
	{
		if (ops->confirm_exit != NULL && !ops->confirm_exit(NULL))
		{
			return false;
		}
		if (ops->confirm_exit == NULL)
		{
			return false;
		}
	}
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	app->progress_percent = 100;
	iw3_frame_update_title();
	iw3_frame_update_selection_status();
	iw3_frame_update_mode_bar();
	iw3_frame_update_visibility();
	iw3_commands_update_state();
	return true;
}

void iw3_frame_open_convert_task(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	const iw3_item_set* sel = iw3_view_items_selected_items();
	const size_t n = sel != NULL ? iw3_item_set_count(sel) : 0;
	if (n == 0)
	{
		iw3_frame_show_error(iw3_cs("Convert or Resize"), iw3_cs("Select one or more photos before converting."));
		return;
	}
	for (size_t i = 0; i < n; i++)
	{
		const iw3_item* it = iw3_item_set_at(sel, i);
		sys_path_state st = {0};
		const bool exists_file = it != NULL && sys_path_state_get(it->path, &st, NULL) == DD_OK &&
		                         st.presence == SYS_PRESENCE_FOUND && (st.flags & SYS_STATE_DIRECTORY) == 0;
		if (it == NULL || !iw3_is_supported_image(it->path) || !exists_file)
		{
			iw3_frame_show_error(iw3_cs("Convert or Resize"),
			                     iw3_cs("The selection contains a folder, non-photo, missing file, or unreadable file. "
			                            "Select only local photo files before converting."));
			return;
		}
	}
	iw3_view_batch_set_initial_destination(app->folder);
	(void)iw3_frame_open_task(IW3_VIEW_TYPE_CONVERT);
}

void iw3_frame_open_rename_task(void)
{
	if (iw3_view_items_selection_count() == 0)
	{
		iw3_frame_show_error(iw3_cs("Batch Rename"), iw3_cs("Select one or more items before renaming."));
		return;
	}
	(void)iw3_frame_open_task(IW3_VIEW_TYPE_RENAME);
}

void iw3_frame_open_edit_task(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	const dd_string photo = iw3_frame_editable_item();
	if (photo.len == 0)
	{
		iw3_frame_show_error(iw3_cs("Edit"), iw3_cs("Select a photo, video or audio file to edit."));
		return;
	}
	const iw3_item_kind kind = iw3_classify(photo, false);
	if (kind == IW3_ITEM_VIDEO || kind == IW3_ITEM_AUDIO)
	{
		if (iw3_frame_open_task(IW3_VIEW_TYPE_EDIT))
		{
			iw3_edit_view_open_media(photo, true);
		}
		return;
	}

	iw3_array editable;
	iw3_array_init(&editable, sizeof(dd_string));
	const iw3_folder_item* vis = (const iw3_folder_item*)app->collection.visible_items.p;
	for (size_t i = 0; i < app->collection.visible_items.count; i++)
	{
		if (iw3_is_editable_image(vis[i].path))
		{
			dd_string* slot = (dd_string*)iw3_array_push(&editable);
			if (slot != NULL)
			{
				*slot = vis[i].path;
			}
		}
	}
	if (editable.count == 0)
	{
		dd_string* slot = (dd_string*)iw3_array_push(&editable);
		if (slot != NULL)
		{
			*slot = photo;
		}
	}
	if (iw3_frame_open_task(IW3_VIEW_TYPE_EDIT))
	{
		iw3_edit_view_set_targets((dd_view_string){(const dd_string*)editable.p, editable.count});
		iw3_edit_view_set_photo(photo);
	}
	iw3_array_free(&editable);
}
