// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Main-window file operations, dialogs, clipboard commands, and dropped-file UI handling
// (MainWindowFiles.cpp).

#include "app.h"
#include "app_commands.h"
#include "app_dialogs.h"
#include "app_internal.h"
#include "app_text.h"
#include "app_toolbar.h"
#include "app_tools.h"
#include "app_undo.h"
#include "app_util.h"
#include "files.h"
#include "iw3_async.h"
#include "libdesktop/platform/clipboard.h"
#include "libdesktop/platform/data.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/launch.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/sys/trash.h"
#include "libdesktop/text/compare.h"
#include "ui_dialog.h"
#include "view_items.h"

#include <stdio.h>
#include <string.h>

/* ---- Helpers ------------------------------------------------------------------------------------------------- */

static bool is_abs_path(dd_string path)
{
	if (path.len >= 2 && path.p[1] == ':')
	{
		return true;
	}
	if (path.len >= 1 && (path.p[0] == '/' || path.p[0] == '\\'))
	{
		return true;
	}
	return false;
}

static bool collect_selected_paths(iw3_array* out)
{
	iw3_array_init(out, sizeof(dd_string));
	const iw3_item_set* sel = iw3_view_items_selected_items();
	if (sel == NULL)
	{
		return false;
	}
	const size_t n = iw3_item_set_count(sel);
	for (size_t i = 0; i < n; i++)
	{
		const iw3_item* it = iw3_item_set_at(sel, i);
		if (it != NULL && it->path.len > 0)
		{
			dd_string* slot = (dd_string*)iw3_array_push(out);
			if (slot != NULL)
			{
				*slot = it->path;
			}
		}
	}
	return out->count > 0;
}

static bool path_in_array(const iw3_array* arr, dd_string path)
{
	const dd_string* p = (const dd_string*)arr->p;
	for (size_t i = 0; i < arr->count; i++)
	{
		if (iw3_path_equal(p[i], path))
		{
			return true;
		}
	}
	return false;
}

static bool transfer_simple(dd_view_string paths, dd_string folder, bool move)
{
	if (paths.len == 0 || folder.len == 0)
	{
		return false;
	}
	uint8_t scratch_buf[4096];
	dd_arena scratch = {0};
	dd_arena_init(&scratch, dd_slice_of(scratch_buf, sizeof scratch_buf));
	bool all_ok = true;
	for (size_t i = 0; i < paths.len; i++)
	{
		const dd_string src = paths.p[i];
		const dd_string name = sys_path_file_name(src);
		if (name.len == 0)
		{
			all_ok = false;
			continue;
		}
		char proposed_buf[IW3_PATH_CAP];
		const dd_string proposed = iw3_path_combine(folder, name, dd_slice_of(proposed_buf, sizeof proposed_buf));
		char dest_buf[IW3_PATH_CAP];
		const dd_string dest = iw3_unique_destination(proposed, NULL, NULL, dd_slice_of(dest_buf, sizeof dest_buf));
		if (dest.len == 0)
		{
			all_ok = false;
			continue;
		}
		const sys_transfer_options opts = {.fail_if_exists = true, .create_folders = false};
		sys_transfer_result res = {0};
		dd_status st = DD_OK;
		if (move)
		{
			st = sys_move_item(src, dest, &opts, &scratch, &res, NULL);
		}
		else
		{
			sys_file_info info;
			if (sys_path_info(src, &info, NULL) == DD_OK && info.kind == SYS_KIND_DIRECTORY)
			{
				st = sys_dir_create(dest, NULL);
			}
			else
			{
				st = sys_copy_file(src, dest, &opts, &scratch, &res, NULL);
			}
		}
		if (st != DD_OK)
		{
			all_ok = false;
		}
	}
	dd_arena_free(&scratch);
	return all_ok;
}

static bool recycle_paths(dd_view_string paths)
{
	if (paths.len == 0)
	{
		return false;
	}
	uint8_t scratch_buf[4096];
	dd_arena scratch = {0};
	dd_arena_init(&scratch, dd_slice_of(scratch_buf, sizeof scratch_buf));
	if (!sys_trash_can(paths, &scratch))
	{
		dd_arena_free(&scratch);
		return false;
	}
	const dd_status st = sys_trash_move(paths, &scratch, NULL);
	dd_arena_free(&scratch);
	return st == DD_OK;
}

/* ---- Copy / Cut / Paste / Drops / Reveal --------------------------------------------------------------------- */

bool iw3_clipboard_set_files(dd_view_string paths, bool cut)
{
	if (paths.len == 0)
	{
		return false;
	}
	const pf_clip_data data = {
		.files = paths,
		.move = cut,
	};
	return pf_clipboard_set(&data) == DD_OK;
}

void iw3_frame_copy_selected(bool cut)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->last_focus != IW3_FOCUS_TREE && iw3_view_items_text_selected())
	{
		if (!cut)
		{
			(void)iw3_view_items_copy_text_selection();
		}
		return;
	}

	iw3_array paths;
	if (!collect_selected_paths(&paths))
	{
		iw3_array_free(&paths);
		return;
	}

	if (!iw3_clipboard_set_files((dd_view_string){(const dd_string*)paths.p, paths.count}, cut))
	{
		iw3_frame_show_error(cut ? iw3_cs("Cut") : iw3_cs("Copy"), iw3_cs("The clipboard could not be set."));
	}
	iw3_array_free(&paths);
}

void iw3_frame_paste_files(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active || app->folder.len == 0)
	{
		return;
	}

	const uint32_t formats = pf_clipboard_formats();
	if ((formats & PF_CLIP_FILES) != 0)
	{
		uint8_t buf[8192];
		dd_pack pack = {
			.buffer = dd_slice_of(buf, sizeof buf),
			.alloc = iw3_alloc(),
		};
		const pf_paths_block* blk = NULL;
		if (pf_clipboard_files(&pack, &blk) == DD_OK && blk != NULL)
		{
			const size_t n = pf_paths_count(blk);
			iw3_array paths;
			iw3_array_init(&paths, sizeof(dd_string));
			for (size_t i = 0; i < n; i++)
			{
				const dd_string s = pf_paths_at(blk, i);
				if (s.len > 0)
				{
					dd_string* slot = (dd_string*)iw3_array_push(&paths);
					if (slot != NULL)
					{
						*slot = s;
					}
				}
			}
			const bool move = (blk->flags & PF_PATHS_MOVE) != 0;
			const bool ok = transfer_simple((dd_view_string){(const dd_string*)paths.p, paths.count}, app->folder,
			                                move);
			iw3_array_free(&paths);
			if (pack.allocated)
			{
				dd_block_free(&blk->header, pack.alloc);
			}
			if (ok)
			{
				(void)iw3_frame_open_folder(app->folder, false, true, iw3_string_empty());
			}
			else
			{
				iw3_frame_show_error(iw3_cs("Paste failed"), iw3_cs("The clipboard's files could not be pasted here."));
			}
		}
		return;
	}

	if ((formats & (PF_CLIP_IMAGE | PF_CLIP_PNG)) != 0)
	{
		ld_size sz = {0, 0};
		if (pf_clipboard_image_size(&sz) != DD_OK || sz.width <= 0 || sz.height <= 0)
		{
			return;
		}
		iw3_image* const img = iw3_image_create(DD_PIXEL_BGRA8, sz.width, sz.height);
		if (img == NULL)
		{
			return;
		}
		if (pf_clipboard_image(img->pixels) != DD_OK)
		{
			iw3_image_release(img);
			return;
		}
		char path_buf[IW3_PATH_CAP];
		const dd_string path = iw3_next_image_path(app->folder, app->paste_image_format,
		                                           dd_slice_of(path_buf, sizeof path_buf));
		const iw3_file_encode_params params = iw3_file_encode_params_default();
		const bool saved = path.len > 0 && iw3_save_image(img, path, app->paste_image_format, &params, false, NULL,
		                                                  NULL, NULL, (dd_slice_u8){NULL, 0});
		iw3_image_release(img);
		if (saved)
		{
			const dd_string interned = iw3_intern(path);
			(void)iw3_frame_open_folder(app->folder, false, true, interned);
		}
		else
		{
			iw3_frame_show_error(iw3_cs("Paste failed"), iw3_cs("The clipboard image could not be saved."));
		}
	}
}

void iw3_frame_import_dropped_files(dd_view_string paths)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active || paths.len == 0 || app->folder.len == 0)
	{
		return;
	}
	iw3_array imported;
	iw3_array_init(&imported, sizeof(dd_string));
	(void)iw3_outside_folder(paths, app->folder, &imported);
	if (imported.count == 0)
	{
		iw3_array_free(&imported);
		return;
	}
	if (iw3_frame_task_active())
	{
		iw3_array_free(&imported);
		iw3_frame_show_error(iw3_cs("Import files"), iw3_cs("Close the current task before importing dropped files."));
		return;
	}
	const bool ok = transfer_simple((dd_view_string){(const dd_string*)imported.p, imported.count}, app->folder, false);
	iw3_array_free(&imported);
	if (ok)
	{
		(void)iw3_frame_open_folder(app->folder, false, true, iw3_string_empty());
	}
	else
	{
		iw3_frame_show_error(iw3_cs("Import files"), iw3_cs("Not every dropped item could be copied here."));
	}
}

uint32_t iw3_frame_drop_effect(const ui_drop* drop, dd_string folder)
{
	if (iw3_app_state_get()->file_operation_active || iw3_frame_task_active() || folder.len == 0 ||
	    drop->paths.len == 0)
	{
		return UI_EFFECT_NONE;
	}
	for (size_t i = 0; i < drop->paths.len; ++i)
	{
		const dd_string path = drop->paths.p[i];
		if (iw3_path_equal(path, folder) || iw3_path_contains(path, folder) ||
		    iw3_path_equal(sys_path_folder(path), folder))
		{
			return UI_EFFECT_NONE;
		}
	}
	if (drop->local && (drop->mods & UI_MOD_SHIFT) != 0 && (drop->effects & UI_EFFECT_MOVE) != 0)
	{
		return UI_EFFECT_MOVE;
	}
	return drop->effects & UI_EFFECT_COPY;
}

void iw3_frame_show_in_file_browser(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	dd_string target = app->folder;
	iw3_array sel;
	if (collect_selected_paths(&sel))
	{
		target = ((const dd_string*)sel.p)[0];
	}
	iw3_array_free(&sel);
	if (target.len > 0)
	{
		(void)sys_reveal_path(target, NULL);
	}
}

/* ---- Rotate photo -------------------------------------------------------------------------------------------- */

typedef struct iw3_rotate_req
{
	dd_string path;
	bool clockwise;
} iw3_rotate_req;

typedef struct iw3_rotate_res
{
	dd_string path;
	bool ok;
	char error[IW3_LINE_CAP];
} iw3_rotate_res;

static void discard_rotate_res(dd_view_u8 payload)
{
	iw3_rotate_res* res = NULL;
	if (payload.len == sizeof res)
	{
		memcpy(&res, payload.p, sizeof res);
	}
	if (res != NULL)
	{
		dd_free(iw3_alloc(), res, sizeof *res);
	}
}

static void on_rotate_ui(dd_view_u8 payload);
static const iw3_disposable_task rotate_ui_task = {on_rotate_ui, discard_rotate_res};

static void on_rotate_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_rotate_res*))
	{
		return;
	}
	iw3_rotate_res* res = NULL;
	memcpy(&res, payload.p, sizeof res);
	iw3_app_state* const app = iw3_app_state_get();
	app->file_operation_active = false;
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();
	if (res == NULL)
	{
		iw3_frame_show_error(iw3_cs("Rotate photo"),
		                     iw3_cs("Not enough memory to rotate the photo. Nothing was changed."));
		return;
	}

	const bool ok = res->ok;
	const dd_string path = res->path;
	char err_copy[IW3_LINE_CAP];
	iw3_text_copy(dd_slice_of(err_copy, sizeof err_copy), iw3_cs(res->error));
	dd_free(iw3_alloc(), res, sizeof *res);

	if (!ok)
	{
		iw3_frame_show_error(iw3_cs("Rotate photo"),
		                     err_copy[0] != 0 ? iw3_cs(err_copy) : iw3_cs("The photo could not be rotated."));
		return;
	}
	iw3_view_items_invalidate_file(iw3_view_state_instance(), path);
	(void)iw3_frame_open_folder(app->folder, false, true, path);
}

static void on_rotate_worker(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_rotate_req))
	{
		return;
	}
	iw3_rotate_req message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_rotate_req* const req = &message;
	iw3_rotate_res* const res = (iw3_rotate_res*)dd_alloc(iw3_alloc(), sizeof *res);
	if (res != NULL)
	{
		memset(res, 0, sizeof *res);
		res->path = req->path;
		res->ok = iw3_rotate_image_file(req->path, req->clockwise, true, dd_slice_of(res->error, sizeof res->error));
	}
	/* A null result still ends the operation. A refused post means the run has ended. */
	if (iw3_ui_post_disposable(&rotate_ui_task, IW3_PAYLOAD(res)) != DD_OK && res != NULL)
	{
		dd_free(iw3_alloc(), res, sizeof *res);
	}
}

void iw3_frame_rotate_photo(dd_string path, bool clockwise)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active || path.len == 0)
	{
		return;
	}
	iw3_view_items_stop_media(iw3_view_state_instance());
	iw3_text_copy(dd_slice_of(app->status_text, sizeof app->status_text),
	              clockwise ? iw3_cs("Rotating clockwise...") : iw3_cs("Rotating counter-clockwise..."));
	iw3_frame_show_status();
	app->file_operation_active = true;
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();

	const iw3_rotate_req req = {.path = iw3_intern(path), .clockwise = clockwise};
	if (iw3_async_post(IW3_QUEUE_TASK, on_rotate_worker, IW3_PAYLOAD(req)) != DD_OK)
	{
		app->file_operation_active = false;
		iw3_frame_update_mode_bar();
		iw3_commands_update_state();
	}
}

/* ---- Delete -------------------------------------------------------------------------------------------------- */

typedef struct iw3_delete_op
{
	iw3_array paths; /* dd_string */
} iw3_delete_op;

static iw3_delete_op delete_op;

static void on_delete_confirmed(void* ctx, uint32_t button)
{
	(void)ctx;
	iw3_app_state* const app = iw3_app_state_get();
	if (button == IW3_DIALOG_OK && delete_op.paths.count > 0)
	{
		const dd_view_string view = {(const dd_string*)delete_op.paths.p, delete_op.paths.count};
		if (view.len == 1 && iw3_view_items_is_pinned(view.p[0]))
		{
			iw3_view_items_clear_pin(iw3_view_state_instance());
		}
		iw3_view_items_stop_media(iw3_view_state_instance());
		if (!recycle_paths(view))
		{
			const dd_string trash = sys_trash_name();
			char msg[IW3_LINE_CAP];
			snprintf(msg, sizeof msg,
			         view.len == 1 ? "The item could not be moved to the %.*s."
			                       : "Not every item could be moved to the %.*s. Check the folder and the %.*s.",
			         (int)trash.len, (const char*)trash.p, (int)trash.len, (const char*)trash.p);
			iw3_frame_show_error(trash, iw3_cs(msg));
		}
		(void)iw3_frame_open_folder(app->folder, false, true, iw3_string_empty());
	}
	iw3_array_free(&delete_op.paths);
}

void iw3_frame_delete_selected(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return;
	}
	iw3_array_free(&delete_op.paths);
	if (!collect_selected_paths(&delete_op.paths))
	{
		iw3_array_free(&delete_op.paths);
		return;
	}
	const dd_view_string view = {(const dd_string*)delete_op.paths.p, delete_op.paths.count};
	iw3_dialog_delete_confirm(view, on_delete_confirmed, NULL);
}

void iw3_frame_delete_path(dd_string path)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active || path.len == 0)
	{
		return;
	}
	iw3_array_free(&delete_op.paths);
	iw3_array_init(&delete_op.paths, sizeof(dd_string));
	dd_string* slot = (dd_string*)iw3_array_push(&delete_op.paths);
	if (slot != NULL)
	{
		*slot = iw3_intern(path);
	}
	const dd_view_string view = {(const dd_string*)delete_op.paths.p, delete_op.paths.count};
	iw3_dialog_delete_confirm(view, on_delete_confirmed, NULL);
}

/* ---- Rename single ------------------------------------------------------------------------------------------- */

typedef struct iw3_rename_op
{
	dd_string source;
	dd_string destination;
	bool was_displayed;
} iw3_rename_op;

static iw3_rename_op rename_op;

typedef struct iw3_rename_res
{
	dd_string source;
	dd_string destination;
	bool was_displayed;
	bool ok;
	char error[IW3_LINE_CAP];
} iw3_rename_res;

static void discard_rename_res(dd_view_u8 payload)
{
	iw3_rename_res* res = NULL;
	if (payload.len == sizeof res)
	{
		memcpy(&res, payload.p, sizeof res);
	}
	if (res != NULL)
	{
		dd_free(iw3_alloc(), res, sizeof *res);
	}
}

static void on_rename_ui(dd_view_u8 payload);
static const iw3_disposable_task rename_ui_task = {on_rename_ui, discard_rename_res};

static void on_rename_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_rename_res*))
	{
		return;
	}
	iw3_rename_res* res = NULL;
	memcpy(&res, payload.p, sizeof res);
	iw3_app_state* const app = iw3_app_state_get();
	app->file_operation_active = false;
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();
	if (res == NULL)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"),
		                     iw3_cs("Not enough memory to rename the file. Nothing was changed."));
		return;
	}

	const bool ok = res->ok;
	const dd_string dest = res->destination;
	const bool disp = res->was_displayed;
	char err_copy[IW3_LINE_CAP];
	iw3_text_copy(dd_slice_of(err_copy, sizeof err_copy), iw3_cs(res->error));
	dd_free(iw3_alloc(), res, sizeof *res);

	if (!ok)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"),
		                     err_copy[0] != 0 ? iw3_cs(err_copy) : iw3_cs("The file could not be renamed."));
		return;
	}
	(void)iw3_frame_open_folder(app->folder, false, true, disp ? dest : iw3_string_empty());
}

static void on_rename_worker(dd_view_u8 payload)
{
	(void)payload;
	iw3_rename_res* const res = (iw3_rename_res*)dd_alloc(iw3_alloc(), sizeof *res);
	if (res == NULL)
	{
		/* Unchecked: a null result still ends the operation; refused, the run has ended. */
		(void)iw3_ui_post(on_rename_ui, IW3_PAYLOAD(res));
		return;
	}
	memset(res, 0, sizeof *res);
	res->source = rename_op.source;
	res->destination = rename_op.destination;
	res->was_displayed = rename_op.was_displayed;

	iw3_app_state* const app = iw3_app_state_get();
	iw3_undo_history* const hist = app->undo_enabled ? app->undo_history : iw3_undo_history_instance();
	iw3_undo_batch* const batch = hist != NULL ? iw3_undo_history_begin(hist, iw3_cs("Rename")) : NULL;
	if (batch != NULL)
	{
		const iw3_undo_transfer_result tr = iw3_undo_transfer_file(batch, rename_op.source, rename_op.destination, true,
		                                                           false, NULL, NULL, NULL, NULL);
		res->ok = tr.status == DD_OK && tr.destination_completed;
		if (!res->ok)
		{
			iw3_text_copy(dd_slice_of(res->error, sizeof res->error), iw3_cs(tr.detail));
		}
		else
		{
			const dd_string completed[2] = {rename_op.destination, rename_op.source};
			(void)iw3_undo_batch_completed(batch, (dd_view_string){completed, 2}, (dd_slice_u8){NULL, 0});
		}
		(void)iw3_undo_batch_finish(batch, (dd_slice_u8){NULL, 0});
		iw3_undo_batch_release(batch);
	}
	else
	{
		dd_error err = {0};
		res->ok = sys_path_rename(rename_op.source, rename_op.destination, &err) == DD_OK;
		if (!res->ok)
		{
			iw3_text_copy(dd_slice_of(res->error, sizeof res->error), iw3_cs(err.text));
		}
	}

	if (iw3_ui_post_disposable(&rename_ui_task, IW3_PAYLOAD(res)) != DD_OK)
	{
		dd_free(iw3_alloc(), res, sizeof *res);
	}
}

void iw3_frame_rename_path(dd_string source, dd_string new_name)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return;
	}
	const iw3_name_problem problem = iw3_validate_file_name(new_name);
	if (problem != IW3_NAME_OK)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"), iw3_describe_name_problem(problem));
		return;
	}
	const dd_string parent = sys_path_folder(source);
	if (parent.len == 0)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"), iw3_cs("The parent folder could not be determined."));
		return;
	}
	char dest_buf[IW3_PATH_CAP];
	const dd_string dest = iw3_path_combine(parent, new_name, dd_slice_of(dest_buf, sizeof dest_buf));
	if (dest.len == 0)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"), iw3_cs("The destination path is too long."));
		return;
	}
	if (iw3_path_equal(dest, source))
	{
		return;
	}
	sys_file_info dest_info;
	if (sys_path_info(dest, &dest_info, NULL) == DD_OK)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"), iw3_cs("An item with that name already exists."));
		return;
	}

	const dd_string kept_source = iw3_intern(source);
	const dd_string kept_dest = iw3_intern(dest);
	if (kept_source.len == 0 || kept_dest.len == 0)
	{
		iw3_frame_show_error(iw3_cs("Rename failed"),
		                     iw3_cs("Not enough memory to rename the file. Nothing was changed."));
		return;
	}
	rename_op = (iw3_rename_op){kept_source, kept_dest, iw3_path_equal(iw3_view_items_path(), source)};

	iw3_view_items_stop_media(iw3_view_state_instance());
	iw3_text_copy(dd_slice_of(app->status_text, sizeof app->status_text), iw3_cs("Securing originals and renaming..."));
	iw3_frame_show_status();
	app->file_operation_active = true;
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();

	if (iw3_async_post(IW3_QUEUE_TASK, on_rename_worker, (dd_view_u8){NULL, 0}) != DD_OK)
	{
		app->file_operation_active = false;
		iw3_frame_update_mode_bar();
		iw3_commands_update_state();
		iw3_frame_show_error(iw3_cs("Rename failed"), iw3_cs("Could not start the rename. Nothing was changed."));
	}
}

static void on_rename_dialog_done(void* ctx, bool accepted, dd_string new_name)
{
	(void)ctx;
	if (accepted)
	{
		iw3_frame_rename_path(rename_op.source, new_name);
	}
}

void iw3_frame_rename_selected(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return;
	}
	iw3_array paths;
	if (!collect_selected_paths(&paths))
	{
		iw3_array_free(&paths);
		return;
	}
	if (paths.count > 1)
	{
		iw3_array_free(&paths);
		iw3_frame_open_rename_task();
		return;
	}
	rename_op.source = iw3_intern(((const dd_string*)paths.p)[0]);
	iw3_array_free(&paths);
	iw3_dialog_rename(rename_op.source, on_rename_dialog_done, NULL);
}

/* ---- Open with ----------------------------------------------------------------------------------------------- */

typedef struct iw3_ow_menu_item
{
	iw3_installed_tool tool;
	iw3_array selected; /* dd_string */
} iw3_ow_menu_item;

void iw3_frame_show_open_with_menu(ui_view* view, ld_pointf at)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return;
	}
	if (iw3_frame_task_active())
	{
		iw3_frame_show_error(iw3_cs("Open with"), iw3_cs("Close the current task before opening selected items."));
		return;
	}
	iw3_array sel;
	if (!collect_selected_paths(&sel))
	{
		iw3_array_free(&sel);
		iw3_frame_show_error(iw3_cs("Open with"), iw3_cs("Select a file first."));
		return;
	}
	iw3_array_free(&sel);
	if (view != NULL)
	{
		(void)ui_menu_show(view, IW3_MENU_OPEN_WITH, 0, 0, at);
	}
	else
	{
		iw3_frame_open_with_chooser();
	}
}

void iw3_frame_open_with_chooser(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (app->file_operation_active)
	{
		return;
	}
	if (iw3_frame_task_active())
	{
		iw3_frame_show_error(iw3_cs("Open with"), iw3_cs("Close the current task before opening selected items."));
		return;
	}
	iw3_array sel;
	if (!collect_selected_paths(&sel))
	{
		iw3_array_free(&sel);
		iw3_frame_show_error(iw3_cs("Open with"), iw3_cs("Select a file first."));
		return;
	}
	const dd_string* sp = (const dd_string*)sel.p;
	for (size_t i = 0; i < sel.count; i++)
	{
		sys_file_info sp_info;
		if (!is_abs_path(sp[i]) || sys_path_info(sp[i], &sp_info, NULL) != DD_OK || sp_info.kind != SYS_KIND_FILE)
		{
			iw3_array_free(&sel);
			iw3_frame_show_error(iw3_cs("Open with"),
			                     iw3_cs("Select local files to open with an application or configured tool."));
			return;
		}
	}
	const int32_t focus = iw3_view_items_focused_index();
	dd_string focused = iw3_string_empty();
	if (focus >= 0 && (size_t)focus < app->collection.visible_items.count)
	{
		const iw3_folder_item* vis = (const iw3_folder_item*)app->collection.visible_items.p;
		focused = vis[focus].path;
	}
	iw3_dialog_open_with_chooser((dd_view_string){sp, sel.count}, focused);
	iw3_array_free(&sel);
}

/* ---- Copy / Move to folder ----------------------------------------------------------------------------------- */

typedef struct iw3_transfer_part
{
	dd_string source;
	dd_string destination;
	iw3_file_snapshot source_stamp;
	iw3_file_snapshot dest_stamp;
} iw3_transfer_part;

typedef struct iw3_transfer_row
{
	dd_string source;
	dd_string destination;
	iw3_array sidecars; /* dd_string */
	iw3_array selected; /* dd_string */
	iw3_array parts;    /* iw3_transfer_part */
} iw3_transfer_row;

typedef struct iw3_transfer_parent
{
	dd_string path;
	iw3_file_snapshot stamp;
} iw3_transfer_parent;

typedef struct iw3_transfer_op
{
	bool active;
	bool move;
	bool replace_existing;
	bool open_destination;
	bool dropped;
	int32_t previous_focus;
	uint32_t scan_gen_before;
	dd_string source_folder;
	dd_string destination_folder;
	iw3_array selected;            /* dd_string */
	iw3_array rows;                /* iw3_transfer_row */
	iw3_array source_parents;      /* iw3_transfer_parent */
	iw3_array destination_parents; /* iw3_transfer_parent */
} iw3_transfer_op;

static iw3_transfer_op xfer_op;

static void transfer_op_clear(void)
{
	iw3_transfer_row* r = (iw3_transfer_row*)xfer_op.rows.p;
	for (size_t i = 0; i < xfer_op.rows.count; i++)
	{
		iw3_array_free(&r[i].sidecars);
		iw3_array_free(&r[i].selected);
		iw3_array_free(&r[i].parts);
	}
	iw3_array_free(&xfer_op.rows);
	iw3_array_free(&xfer_op.selected);
	iw3_array_free(&xfer_op.source_parents);
	iw3_array_free(&xfer_op.destination_parents);
	memset(&xfer_op, 0, sizeof xfer_op);
}

static bool transfer_stamp_of(dd_string path, iw3_file_snapshot* out, dd_status* err_status)
{
	*err_status = DD_OK;
	memset(out, 0, sizeof *out);
	sys_file_info info;
	const dd_status st = sys_path_info(path, &info, NULL);
	if (st == DD_NOT_FOUND)
	{
		return true;
	}
	if (st != DD_OK)
	{
		*err_status = st;
		return false;
	}
	const iw3_file_attributes attr = iw3_read_attributes(path);
	if (!attr.known || attr.reparse || (info.kind != SYS_KIND_DIRECTORY && info.kind != SYS_KIND_FILE))
	{
		*err_status = DD_UNSUPPORTED;
		return false;
	}
	if (!iw3_snapshot_file(path, out) || !out->exists)
	{
		*err_status = DD_IO;
		return false;
	}
	return true;
}

static bool transfer_parent_check(dd_string path)
{
	char buf[IW3_PATH_CAP];
	dd_string cur = iw3_text_copy(dd_slice_of(buf, sizeof buf), path);
	while (cur.len > 0)
	{
		iw3_file_snapshot snap;
		dd_status st = DD_OK;
		if (!transfer_stamp_of(cur, &snap, &st))
		{
			return false;
		}
		if (snap.exists && !snap.directory)
		{
			return false;
		}
		const dd_string parent = sys_path_folder(cur);
		if (parent.len == 0 || iw3_path_equal(parent, cur))
		{
			break;
		}
		cur = iw3_text_copy(dd_slice_of(buf, sizeof buf), parent);
	}
	return true;
}

static bool remember_parent_entry(iw3_array* parents, dd_string path, const iw3_file_snapshot* snap)
{
	const iw3_transfer_parent* p = (const iw3_transfer_parent*)parents->p;
	for (size_t i = 0; i < parents->count; i++)
	{
		if (iw3_path_equal(p[i].path, path))
		{
			return true;
		}
	}
	const dd_string interned = iw3_intern(path);
	iw3_transfer_parent* slot = interned.len > 0 ? (iw3_transfer_parent*)iw3_array_push(parents) : NULL;
	if (slot == NULL)
	{
		return false;
	}
	slot->path = interned;
	slot->stamp = *snap;
	return true;
}

static bool remember_transfer_parents(dd_string path, iw3_array* parents)
{
	char buf[IW3_PATH_CAP];
	dd_string cur = iw3_text_copy(dd_slice_of(buf, sizeof buf), path);
	while (cur.len > 0)
	{
		iw3_file_snapshot snap;
		dd_status st = DD_OK;
		if (!transfer_stamp_of(cur, &snap, &st) || (snap.exists && !snap.directory) ||
		    !remember_parent_entry(parents, cur, &snap))
		{
			return false;
		}
		const dd_string parent = sys_path_folder(cur);
		if (parent.len == 0 || iw3_path_equal(parent, cur))
		{
			break;
		}
		cur = iw3_text_copy(dd_slice_of(buf, sizeof buf), parent);
	}
	return true;
}

static dd_string companion_target(dd_string source, dd_string sidecar, dd_string destination, dd_slice_u8 out)
{
	const dd_string sname = sys_path_file_name(sidecar);
	const dd_string pname = sys_path_file_name(source);
	const bool full_name = sname.len > pname.len && iw3_iequals((dd_string){sname.p, pname.len}, pname) &&
	                       sname.p[pname.len] == '.';
	const dd_string base = full_name ? sys_path_file_name(destination) : iw3_path_stem(sys_path_file_name(destination));
	const dd_string ext = sys_path_extension(sname);
	const dd_string parent = sys_path_folder(destination);
	char name_buf[IW3_NAME_CAP];
	snprintf(name_buf, sizeof name_buf, "%.*s%.*s", (int)base.len, (const char*)base.p, (int)ext.len,
	         (const char*)ext.p);
	return iw3_path_combine(parent, iw3_cs(name_buf), out);
}

/* False when a destination could not be made, its path too long or memory out: the row is never to be transferred. */
static bool set_row_destinations(iw3_transfer_row* row, dd_string destination)
{
	row->destination = iw3_intern(destination);
	bool ok = row->destination.len > 0;
	iw3_transfer_part* parts = (iw3_transfer_part*)row->parts.p;
	for (size_t i = 0; i < row->parts.count; i++)
	{
		if (iw3_path_equal(parts[i].source, row->source))
		{
			parts[i].destination = row->destination;
		}
		else if (iw3_path_contains(row->source, parts[i].source))
		{
			const dd_string rel = {parts[i].source.p + row->source.len + 1,
			                       parts[i].source.len > row->source.len + 1
			                           ? parts[i].source.len - (row->source.len + 1)
			                           : 0};
			char tbuf[IW3_PATH_CAP];
			parts[i].destination = iw3_intern(iw3_path_combine(destination, rel, dd_slice_of(tbuf, sizeof tbuf)));
		}
		else
		{
			char tbuf[IW3_PATH_CAP];
			parts[i].destination = iw3_intern(
				companion_target(row->source, parts[i].source, destination, dd_slice_of(tbuf, sizeof tbuf)));
		}
		ok = ok && parts[i].destination.len > 0;
	}
	return ok;
}

typedef struct iw3_xfer_taken_ctx
{
	const iw3_array* claimed;
	const iw3_transfer_row* row;
} iw3_xfer_taken_ctx;

static bool is_xfer_dest_taken(void* ctx, dd_string candidate)
{
	const iw3_xfer_taken_ctx* tc = (const iw3_xfer_taken_ctx*)ctx;
	if (path_in_array(tc->claimed, candidate))
	{
		return true;
	}
	const dd_string* sc = (const dd_string*)tc->row->sidecars.p;
	for (size_t i = 0; i < tc->row->sidecars.count; i++)
	{
		char cbuf[IW3_PATH_CAP];
		const dd_string comp = companion_target(tc->row->source, sc[i], candidate, dd_slice_of(cbuf, sizeof cbuf));
		iw3_file_snapshot snap;
		dd_status st = DD_OK;
		if (!transfer_stamp_of(comp, &snap, &st) || snap.exists || path_in_array(tc->claimed, comp))
		{
			return true;
		}
	}
	return false;
}

typedef struct iw3_xfer_done_msg
{
	bool processed;
	size_t succeeded;
	dd_string recovery_folder;
	char first_failure[IW3_LINE_CAP];
	char prep_failure[IW3_LINE_CAP];
	iw3_array* results;     /* dd_string (interned) */
	iw3_array* transferred; /* dd_string (interned) */
} iw3_xfer_done_msg;

typedef struct iw3_xfer_select_msg
{
	uint32_t scan_gen;
	dd_string expected_folder;
	int32_t previous_focus;
	bool open_destination;
	bool move;
	bool dest_is_source;
	iw3_array* desired; /* dd_string (interned) */
} iw3_xfer_select_msg;

static void free_xfer_selection(iw3_xfer_select_msg* msg)
{
	iw3_array_free(msg->desired);
	dd_free(iw3_alloc(), msg->desired, sizeof(iw3_array));
	dd_free(iw3_alloc(), msg, sizeof *msg);
}

static void discard_xfer_selection(dd_view_u8 payload)
{
	iw3_xfer_select_msg* msg = NULL;
	memcpy(&msg, payload.p, sizeof msg);
	free_xfer_selection(msg);
}

static void discard_xfer_select_ui(dd_view_u8 payload)
{
	iw3_xfer_select_msg* msg = NULL;
	if (payload.len == sizeof msg)
	{
		memcpy(&msg, payload.p, sizeof msg);
	}
	if (msg != NULL)
	{
		free_xfer_selection(msg);
	}
}

static void on_xfer_select_ui(dd_view_u8 payload);
static const iw3_disposable_task xfer_select_ui_task = {on_xfer_select_ui, discard_xfer_select_ui};

static void on_xfer_select_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_xfer_select_msg*))
	{
		return;
	}
	iw3_xfer_select_msg* msg = NULL;
	memcpy(&msg, payload.p, sizeof msg);
	if (msg == NULL)
	{
		return;
	}
	iw3_app_state* const app = iw3_app_state_get();
	if (sys_atomic_load_u32(&app->folder_scan_gen) == msg->scan_gen &&
	    iw3_path_equal(app->folder, msg->expected_folder))
	{
		const iw3_folder_item* vis = (const iw3_folder_item*)app->collection.visible_items.p;
		const size_t vis_count = app->collection.visible_items.count;
		if (msg->open_destination || !msg->move || msg->dest_is_source)
		{
			iw3_view_items_clear_selection(iw3_view_state_instance());
			bool first = true;
			for (size_t i = 0; i < vis_count; i++)
			{
				if (path_in_array(msg->desired, vis[i].path))
				{
					iw3_view_items_select_index((int32_t)i, false, !first);
					first = false;
				}
			}
		}
		else if (vis_count > 0)
		{
			int32_t idx = msg->previous_focus;
			if (idx < 0)
			{
				idx = 0;
			}
			if ((size_t)idx >= vis_count)
			{
				idx = (int32_t)(vis_count - 1);
			}
			iw3_view_items_select_index(idx, false, false);
			iw3_view_items_load(vis[idx].path);
		}
	}
	free_xfer_selection(msg);
}

static void on_xfer_select_folder_worker(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_xfer_select_msg*))
	{
		return;
	}
	iw3_xfer_select_msg* msg = NULL;
	memcpy(&msg, payload.p, sizeof msg);
	if (msg == NULL)
	{
		return;
	}
	if (iw3_ui_post_disposable(&xfer_select_ui_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		free_xfer_selection(msg);
	}
}

static const iw3_disposable_task xfer_selection_task = {on_xfer_select_folder_worker, discard_xfer_selection};

static void on_xfer_done_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_xfer_done_msg*))
	{
		return;
	}
	iw3_xfer_done_msg* msg = NULL;
	memcpy(&msg, payload.p, sizeof msg);

	iw3_app_state* const app = iw3_app_state_get();
	app->file_operation_active = false;
	iw3_dialog_status_close();
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();

	const dd_string title = xfer_op.move ? iw3_cs("Move to folder") : iw3_cs("Copy to folder");
	if (msg == NULL)
	{
		/* The worker could not allocate its report, before it changed anything. */
		iw3_frame_show_error(title, iw3_cs("Not enough memory to start the transfer. Nothing was changed."));
		transfer_op_clear();
		return;
	}
	if (!msg->processed)
	{
		iw3_frame_show_error(title, msg->prep_failure[0] != 0
		                                ? iw3_cs(msg->prep_failure)
		                                : iw3_cs("The transfer could not start. No selected item was transferred."));
		iw3_array_free(msg->results);
		dd_free(iw3_alloc(), msg->results, sizeof(iw3_array));
		iw3_array_free(msg->transferred);
		dd_free(iw3_alloc(), msg->transferred, sizeof(iw3_array));
		dd_free(iw3_alloc(), msg, sizeof *msg);
		transfer_op_clear();
		return;
	}

	iw3_frame_record_recent_transfer_folder(xfer_op.destination_folder);
	app->open_destination_after_transfer = xfer_op.open_destination;
	iw3_frame_save_settings();

	if (msg->first_failure[0] == 0)
	{
		snprintf(app->status_text, sizeof app->status_text, "%zu of %zu item%s %s", msg->succeeded,
		         xfer_op.selected.count, xfer_op.selected.count == 1 ? "" : "s", xfer_op.move ? "moved" : "copied");
	}
	else
	{
		snprintf(app->status_text, sizeof app->status_text, "%zu of %zu transferred - %s", msg->succeeded,
		         xfer_op.selected.count, msg->first_failure);
	}
	iw3_frame_show_status();

	iw3_dialog_record_transfer_report(title, iw3_cs(app->status_text),
	                                  (dd_view_string){(const dd_string*)msg->results->p, msg->results->count});
	if (!xfer_op.dropped || msg->first_failure[0] != 0)
	{
		iw3_dialog_show_transfer_report();
	}

	const bool open_dest = xfer_op.open_destination;
	const bool dest_is_src = iw3_path_equal(xfer_op.destination_folder, xfer_op.source_folder);
	const bool stay_in_folder = xfer_op.dropped && !iw3_path_equal(app->folder, xfer_op.source_folder);
	const bool opened = !stay_in_folder &&
	                    (open_dest ? iw3_frame_open_folder(xfer_op.destination_folder, true, true, iw3_string_empty())
	                               : iw3_frame_open_folder(xfer_op.source_folder, false, true, iw3_string_empty()));

	if (opened)
	{
		iw3_xfer_select_msg* const sel_msg = (iw3_xfer_select_msg*)dd_alloc(iw3_alloc(), sizeof *sel_msg);
		if (sel_msg != NULL)
		{
			sel_msg->scan_gen = sys_atomic_load_u32(&app->folder_scan_gen);
			sel_msg->expected_folder = app->folder;
			sel_msg->previous_focus = xfer_op.previous_focus;
			sel_msg->open_destination = open_dest;
			sel_msg->move = xfer_op.move;
			sel_msg->dest_is_source = dest_is_src;
			sel_msg->desired = (open_dest || (xfer_op.move && dest_is_src)) ? msg->transferred : NULL;
			if (sel_msg->desired == NULL)
			{
				sel_msg->desired = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
				if (sel_msg->desired != NULL)
				{
					iw3_array_init(sel_msg->desired, sizeof(dd_string));
					(void)iw3_array_copy(sel_msg->desired, &xfer_op.selected);
				}
				iw3_array_free(msg->transferred);
				dd_free(iw3_alloc(), msg->transferred, sizeof(iw3_array));
			}
			msg->transferred = NULL;
			if (iw3_async_post_disposable(IW3_QUEUE_FOLDER, &xfer_selection_task, IW3_PAYLOAD(sel_msg)) != DD_OK)
			{
				free_xfer_selection(sel_msg);
			}
		}
	}

	if (msg->transferred != NULL)
	{
		iw3_array_free(msg->transferred);
		dd_free(iw3_alloc(), msg->transferred, sizeof(iw3_array));
	}
	if (xfer_op.dropped && msg->first_failure[0] == '\0' && msg->succeeded != 0)
	{
		const dd_string leaf = sys_path_file_name(xfer_op.destination_folder);
		const dd_string folder = leaf.len > 0 ? leaf : xfer_op.destination_folder;
		char text[IW3_LINE_CAP];
		snprintf(text, sizeof text, "%s %zu item%s to %.*s", xfer_op.move ? "Moved" : "Copied", msg->succeeded,
		         msg->succeeded == 1 ? "" : "s", (int)folder.len, (const char*)folder.p);
		iw3_toolbar_show_drop_result(iw3_cs(text), msg->recovery_folder);
	}
	iw3_array_free(msg->results);
	dd_free(iw3_alloc(), msg->results, sizeof(iw3_array));
	dd_free(iw3_alloc(), msg, sizeof *msg);
	transfer_op_clear();
}

static bool parents_unchanged(const iw3_array* parents, bool allow_content)
{
	const iw3_transfer_parent* p = (const iw3_transfer_parent*)parents->p;
	for (size_t i = 0; i < parents->count; i++)
	{
		iw3_file_snapshot cur;
		dd_status st = DD_OK;
		if (!transfer_stamp_of(p[i].path, &cur, &st))
		{
			return false;
		}
		if (allow_content)
		{
			cur.modified = p[i].stamp.modified;
			cur.size = p[i].stamp.size;
		}
		if (!iw3_file_snapshot_eq(&cur, &p[i].stamp))
		{
			return false;
		}
	}
	return true;
}

static void free_xfer_done(iw3_xfer_done_msg* msg)
{
	if (msg->results != NULL)
	{
		iw3_array_free(msg->results);
		dd_free(iw3_alloc(), msg->results, sizeof(iw3_array));
	}
	if (msg->transferred != NULL)
	{
		iw3_array_free(msg->transferred);
		dd_free(iw3_alloc(), msg->transferred, sizeof(iw3_array));
	}
	dd_free(iw3_alloc(), msg, sizeof *msg);
}

static void discard_xfer_done(dd_view_u8 payload)
{
	iw3_xfer_done_msg* msg = NULL;
	if (payload.len == sizeof msg)
	{
		memcpy(&msg, payload.p, sizeof msg);
	}
	if (msg != NULL)
	{
		free_xfer_done(msg);
	}
}

static const iw3_disposable_task xfer_done_ui_task = {on_xfer_done_ui, discard_xfer_done};

/* Hands the report, or a null one when it could not be allocated, to the UI, which frees it and ends the operation.
   A refused post leaves no window to tell, so the report is freed here, and one dropped unrun is freed by its discard. */
static void post_xfer_done(iw3_xfer_done_msg* msg)
{
	if (iw3_ui_post_disposable(&xfer_done_ui_task, IW3_PAYLOAD(msg)) != DD_OK && msg != NULL)
	{
		free_xfer_done(msg);
	}
}

static void on_xfer_worker(dd_view_u8 payload)
{
	(void)payload;
	iw3_xfer_done_msg* const msg = (iw3_xfer_done_msg*)dd_alloc(iw3_alloc(), sizeof *msg);
	if (msg == NULL)
	{
		post_xfer_done(NULL);
		return;
	}
	memset(msg, 0, sizeof *msg);
	msg->results = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	msg->transferred = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (msg->results == NULL || msg->transferred == NULL)
	{
		if (msg->results != NULL)
		{
			dd_free(iw3_alloc(), msg->results, sizeof(iw3_array));
		}
		if (msg->transferred != NULL)
		{
			dd_free(iw3_alloc(), msg->transferred, sizeof(iw3_array));
		}
		dd_free(iw3_alloc(), msg, sizeof *msg);
		post_xfer_done(NULL);
		return;
	}
	iw3_array_init(msg->results, sizeof(dd_string));
	iw3_array_init(msg->transferred, sizeof(dd_string));

	if (!parents_unchanged(&xfer_op.source_parents, true) || !parents_unchanged(&xfer_op.destination_parents, true))
	{
		iw3_text_copy(dd_slice_of(msg->prep_failure, sizeof msg->prep_failure),
		              iw3_cs("A source or destination folder changed. Review the transfer again."));
		post_xfer_done(msg);
		return;
	}

	iw3_app_state* const app = iw3_app_state_get();
	iw3_undo_history* const hist = app->undo_enabled ? app->undo_history : iw3_undo_history_instance();
	const dd_string title = xfer_op.move ? iw3_cs("Move to folder") : iw3_cs("Copy to folder");
	iw3_undo_batch* const batch = hist != NULL ? iw3_undo_history_begin(hist, title) : NULL;
	if (xfer_op.dropped && batch == NULL)
	{
		iw3_text_copy(dd_slice_of(msg->prep_failure, sizeof msg->prep_failure),
		              iw3_cs("Undo could not be prepared. Nothing was changed."));
		post_xfer_done(msg);
		return;
	}

	/* Create missing destination parents */
	iw3_transfer_parent* dparents = (iw3_transfer_parent*)xfer_op.destination_parents.p;
	for (size_t i = xfer_op.destination_parents.count; i > 0; i--)
	{
		iw3_transfer_parent* dp = &dparents[i - 1];
		if (!dp->stamp.exists)
		{
			if (batch != NULL &&
			    !iw3_undo_batch_protect_directory(batch, dp->path,
			                                      dd_slice_of(msg->prep_failure, sizeof msg->prep_failure)))
			{
				if (batch != NULL)
				{
					iw3_undo_batch_release(batch);
				}
				post_xfer_done(msg);
				return;
			}
			dd_error err = {0};
			if (sys_dir_create(dp->path, &err) != DD_OK)
			{
				iw3_text_copy(dd_slice_of(msg->prep_failure, sizeof msg->prep_failure), iw3_cs(err.text));
				if (batch != NULL)
				{
					iw3_undo_batch_release(batch);
				}
				post_xfer_done(msg);
				return;
			}
			dd_status st = DD_OK;
			(void)transfer_stamp_of(dp->path, &dp->stamp, &st);
			if (batch != NULL)
			{
				(void)iw3_undo_batch_completed(batch, (dd_view_string){&dp->path, 1}, (dd_slice_u8){NULL, 0});
			}
		}
	}

	iw3_transfer_row* rows = (iw3_transfer_row*)xfer_op.rows.p;
	for (size_t r = 0; r < xfer_op.rows.count; r++)
	{
		iw3_transfer_row* row = &rows[r];
		char failure[IW3_LINE_CAP];
		failure[0] = 0;

		iw3_array completed_files;
		iw3_array_init(&completed_files, sizeof(dd_string));
		iw3_array protected_files;
		iw3_array_init(&protected_files, sizeof(dd_string));

		const iw3_transfer_part* parts = (const iw3_transfer_part*)row->parts.p;
		bool prot_ok = true;
		for (size_t p = 0; p < row->parts.count && prot_ok; p++)
		{
			if (parts[p].source_stamp.directory)
			{
				if (xfer_op.move && batch != NULL &&
				    !iw3_undo_batch_protect_directory(batch, parts[p].source, dd_slice_of(failure, sizeof failure)))
				{
					prot_ok = false;
				}
				if (prot_ok && !parts[p].dest_stamp.exists && batch != NULL &&
				    !iw3_undo_batch_protect_directory(batch, parts[p].destination,
				                                      dd_slice_of(failure, sizeof failure)))
				{
					prot_ok = false;
				}
			}
			else
			{
				/* Every mutable path is protected, or the row is not transferred at all. */
				dd_string* s1 = (dd_string*)iw3_array_push(&protected_files);
				if (s1 != NULL)
				{
					*s1 = parts[p].destination;
				}
				dd_string* s2 = s1 != NULL && xfer_op.move ? (dd_string*)iw3_array_push(&protected_files) : NULL;
				if (s2 != NULL)
				{
					*s2 = parts[p].source;
				}
				if (s1 == NULL || (xfer_op.move && s2 == NULL))
				{
					iw3_text_copy(dd_slice_of(failure, sizeof failure), iw3_cs("Not enough memory."));
					prot_ok = false;
				}
			}
		}
		if (prot_ok && batch != NULL && protected_files.count > 0 &&
		    !iw3_undo_batch_protect(batch, (dd_view_string){(const dd_string*)protected_files.p, protected_files.count},
		                            dd_slice_of(failure, sizeof failure)))
		{
			prot_ok = false;
		}
		iw3_array_free(&protected_files);

		if (prot_ok)
		{
			for (size_t p = 0; p < row->parts.count && failure[0] == 0; p++)
			{
				const iw3_transfer_part* part = &parts[p];
				if (part->source_stamp.directory)
				{
					if (!part->dest_stamp.exists)
					{
						dd_error err = {0};
						if (sys_dir_create(part->destination, &err) != DD_OK)
						{
							iw3_text_copy(dd_slice_of(failure, sizeof failure), iw3_cs(err.text));
							break;
						}
						if (batch != NULL)
						{
							(void)iw3_undo_batch_completed(batch, (dd_view_string){&part->destination, 1},
							                               (dd_slice_u8){NULL, 0});
						}
					}
				}
				else if (batch != NULL)
				{
					const iw3_undo_transfer_result tr = iw3_undo_transfer_file(batch, part->source, part->destination,
					                                                           xfer_op.move, xfer_op.replace_existing,
					                                                           NULL, NULL, NULL, NULL);
					if (tr.detail[0] != 0)
					{
						iw3_text_copy(dd_slice_of(failure, sizeof failure), iw3_cs(tr.detail));
					}
					else if (tr.status != DD_OK)
					{
						iw3_text_copy(dd_slice_of(failure, sizeof failure), iw3_cs("Transfer failed."));
					}
					if (tr.destination_completed)
					{
						dd_string* cf = (dd_string*)iw3_array_push(&completed_files);
						if (cf != NULL)
						{
							*cf = part->destination;
						}
						const dd_string dparent = sys_path_folder(part->destination);
						if (dparent.len > 0 && iw3_path_equal(dparent, xfer_op.destination_folder) &&
						    !path_in_array(msg->transferred, part->destination))
						{
							dd_string* tf = (dd_string*)iw3_array_push(msg->transferred);
							if (tf != NULL)
							{
								*tf = part->destination;
							}
						}
					}
					if (tr.source_removed)
					{
						dd_string* cf = (dd_string*)iw3_array_push(&completed_files);
						if (cf != NULL)
						{
							*cf = part->source;
						}
					}
				}
				else
				{
					dd_arena scratch;
					dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
					const sys_transfer_options opts = {.fail_if_exists = !xfer_op.replace_existing};
					sys_transfer_result res = {0};
					dd_error err = {0};
					const dd_status st = xfer_op.move ? sys_move_item(part->source, part->destination, &opts, &scratch,
					                                                  &res, &err)
					                                  : sys_copy_file(part->source, part->destination, &opts, &scratch,
					                                                  &res, &err);
					dd_arena_free(&scratch);
					if (st != DD_OK)
					{
						iw3_text_copy(dd_slice_of(failure, sizeof failure), iw3_cs(err.text));
					}
					else if (!path_in_array(msg->transferred, part->destination))
					{
						dd_string* tf = (dd_string*)iw3_array_push(msg->transferred);
						if (tf != NULL)
						{
							*tf = part->destination;
						}
					}
				}
			}
			if (xfer_op.move && failure[0] == 0 && batch != NULL)
			{
				for (size_t p = row->parts.count; p > 0; p--)
				{
					if (parts[p - 1].source_stamp.directory)
					{
						(void)iw3_undo_batch_remove_directory(batch, parts[p - 1].source,
						                                      dd_slice_of(failure, sizeof failure));
					}
				}
			}
		}

		if (batch != NULL && completed_files.count > 0)
		{
			(void)iw3_undo_batch_completed(batch,
			                               (dd_view_string){(const dd_string*)completed_files.p, completed_files.count},
			                               (dd_slice_u8){NULL, 0});
		}
		iw3_array_free(&completed_files);

		if (failure[0] == 0)
		{
			msg->succeeded += row->selected.count;
		}
		else if (msg->first_failure[0] == 0)
		{
			const dd_string sname = sys_path_file_name(row->source);
			const int slen = sname.len > 255 ? 255 : (int)sname.len;
			snprintf(msg->first_failure, sizeof msg->first_failure, "%.*s: %.700s", slen, (const char*)sname.p,
			         failure);
		}

		const dd_string* sel = (const dd_string*)row->selected.p;
		for (size_t s = 0; s < row->selected.count; s++)
		{
			char tbuf[IW3_PATH_CAP];
			const dd_string target = iw3_path_equal(sel[s], row->source)
			                             ? row->destination
			                             : companion_target(row->source, sel[s], row->destination,
			                                                dd_slice_of(tbuf, sizeof tbuf));
			const dd_string sname = sys_path_file_name(sel[s]);
			char rbuf[IW3_PATH_CAP];
			if (failure[0] == 0)
			{
				snprintf(rbuf, sizeof rbuf, "%.*s: Success - %.*s", (int)sname.len, (const char*)sname.p,
				         (int)target.len, (const char*)target.p);
			}
			else
			{
				snprintf(rbuf, sizeof rbuf, "%.*s: Failed (may be partially transferred) - %s", (int)sname.len,
				         (const char*)sname.p, failure);
			}
			dd_string* slot = (dd_string*)iw3_array_push(msg->results);
			if (slot != NULL)
			{
				*slot = iw3_intern(iw3_cs(rbuf));
			}
		}
	}

	if (batch != NULL)
	{
		char jerr[IW3_LINE_CAP];
		msg->recovery_folder = iw3_undo_batch_recovery_folder(batch);
		if (!iw3_undo_batch_finish(batch, dd_slice_of(jerr, sizeof jerr)))
		{
			if (msg->first_failure[0] == 0)
			{
				iw3_text_copy(dd_slice_of(msg->first_failure, sizeof msg->first_failure), iw3_cs(jerr));
			}
		}
		iw3_undo_batch_release(batch);
	}

	msg->processed = true;
	post_xfer_done(msg);
}

static void start_transfer_execution(void)
{
	iw3_app_state* const app = iw3_app_state_get();
	const dd_string title = xfer_op.move ? iw3_cs("Move to folder") : iw3_cs("Copy to folder");

	iw3_array claimed;
	iw3_array_init(&claimed, sizeof(dd_string));
	iw3_transfer_row* rows = (iw3_transfer_row*)xfer_op.rows.p;
	for (size_t i = 0; i < xfer_op.rows.count; i++)
	{
		if (!xfer_op.replace_existing)
		{
			iw3_xfer_taken_ctx tc = {.claimed = &claimed, .row = &rows[i]};
			char ubuf[IW3_PATH_CAP];
			const dd_string target = iw3_unique_destination(rows[i].destination, is_xfer_dest_taken, &tc,
			                                                dd_slice_of(ubuf, sizeof ubuf));
			if (target.len == 0)
			{
				iw3_array_free(&claimed);
				iw3_frame_show_error(title, iw3_cs("No free name is available for destination."));
				transfer_op_clear();
				return;
			}
			if (!set_row_destinations(&rows[i], target))
			{
				iw3_array_free(&claimed);
				iw3_frame_show_error(title, iw3_cs("A destination path could not be made. Nothing was changed."));
				transfer_op_clear();
				return;
			}
			iw3_transfer_part* parts = (iw3_transfer_part*)rows[i].parts.p;
			for (size_t p = 0; p < rows[i].parts.count; p++)
			{
				memset(&parts[p].dest_stamp, 0, sizeof parts[p].dest_stamp);
			}
		}
		const iw3_transfer_part* parts = (const iw3_transfer_part*)rows[i].parts.p;
		for (size_t p = 0; p < rows[i].parts.count; p++)
		{
			/* A destination missed here could give two rows one free name. */
			dd_string* slot = (dd_string*)iw3_array_push(&claimed);
			if (slot == NULL)
			{
				iw3_array_free(&claimed);
				iw3_frame_show_error(title, iw3_cs("Not enough memory to name the destinations. Nothing was changed."));
				transfer_op_clear();
				return;
			}
			*slot = parts[p].destination;
		}
	}
	iw3_array_free(&claimed);

	if (xfer_op.move)
	{
		iw3_view_items_stop_media(iw3_view_state_instance());
	}
	const dd_string st_msg = xfer_op.move ? iw3_cs("Moving files...") : iw3_cs("Copying files...");
	iw3_text_copy(dd_slice_of(app->status_text, sizeof app->status_text), st_msg);
	iw3_frame_show_status();
	app->file_operation_active = true;
	iw3_frame_update_mode_bar();
	iw3_commands_update_state();
	if (!xfer_op.dropped)
	{
		(void)iw3_dialog_status_show(xfer_op.move ? IW3_ICON_MOVE_TO_FOLDER : IW3_ICON_COPY_TO_FOLDER, st_msg, false,
		                             NULL, NULL);
	}

	if (iw3_async_post(IW3_QUEUE_TASK, on_xfer_worker, (dd_view_u8){NULL, 0}) != DD_OK)
	{
		app->file_operation_active = false;
		iw3_dialog_status_close();
		iw3_frame_update_mode_bar();
		iw3_commands_update_state();
		transfer_op_clear();
		iw3_frame_set_status(title, iw3_cs("The transfer could not start. Nothing was changed."));
	}
}

static void on_collision_choice(void* ctx, uint32_t button)
{
	const bool can_replace = ctx != NULL;
	if (button == IW3_DIALOG_CUSTOM1)
	{
		xfer_op.replace_existing = false;
		start_transfer_execution();
	}
	else if (can_replace && button == IW3_DIALOG_CUSTOM2)
	{
		xfer_op.replace_existing = true;
		start_transfer_execution();
	}
	else
	{
		transfer_op_clear();
	}
}

static void on_folder_search_done(void* ctx, bool accepted, dd_string destination, bool open_destination)
{
	(void)ctx;
	if (!accepted || destination.len == 0)
	{
		transfer_op_clear();
		return;
	}
	const dd_string title = xfer_op.move ? iw3_cs("Move to folder") : iw3_cs("Copy to folder");
	xfer_op.destination_folder = iw3_intern(destination);
	xfer_op.open_destination = open_destination;

	if (!transfer_parent_check(destination))
	{
		iw3_frame_show_error(title, iw3_cs("The destination is not a usable folder."));
		transfer_op_clear();
		return;
	}

	iw3_transfer_row* rows = (iw3_transfer_row*)xfer_op.rows.p;
	for (size_t i = 0; i < xfer_op.rows.count; i++)
	{
		sys_file_info src_info;
		if (sys_path_info(rows[i].source, &src_info, NULL) == DD_OK && src_info.kind == SYS_KIND_DIRECTORY &&
		    (iw3_path_equal(rows[i].source, destination) || iw3_path_contains(rows[i].source, destination)))
		{
			iw3_frame_show_error(title, iw3_cs("A folder cannot be transferred into itself or one of its children."));
			transfer_op_clear();
			return;
		}
	}

	if (!remember_transfer_parents(destination, &xfer_op.destination_parents))
	{
		iw3_frame_show_error(title, iw3_cs("The destination folder could not be inspected. Nothing was changed."));
		transfer_op_clear();
		return;
	}

	size_t collision_count = 0;
	dd_string first_collision = iw3_cs("");
	bool can_replace = true;
	iw3_array claimed;
	iw3_array_init(&claimed, sizeof(dd_string));
	for (size_t i = 0; i < xfer_op.rows.count; i++)
	{
		char dbuf[IW3_PATH_CAP];
		const dd_string row_dest = iw3_path_combine(destination, sys_path_file_name(rows[i].source),
		                                            dd_slice_of(dbuf, sizeof dbuf));
		if (!set_row_destinations(&rows[i], row_dest))
		{
			iw3_array_free(&claimed);
			iw3_frame_show_error(title, iw3_cs("A destination path could not be made. Nothing was changed."));
			transfer_op_clear();
			return;
		}

		iw3_transfer_part* parts = (iw3_transfer_part*)rows[i].parts.p;
		for (size_t p = 0; p < rows[i].parts.count; p++)
		{
			dd_status st = DD_OK;
			if (!transfer_stamp_of(parts[p].destination, &parts[p].dest_stamp, &st))
			{
				iw3_array_free(&claimed);
				iw3_frame_show_error(title, iw3_cs("A destination path could not be inspected."));
				transfer_op_clear();
				return;
			}
			if (parts[p].source_stamp.directory || parts[p].dest_stamp.directory ||
			    path_in_array(&claimed, parts[p].destination) || iw3_path_equal(parts[p].source, parts[p].destination))
			{
				can_replace = false;
			}
			if (parts[p].dest_stamp.exists || path_in_array(&claimed, parts[p].destination))
			{
				if (first_collision.len == 0)
				{
					first_collision = parts[p].destination;
				}
				collision_count++;
			}
			/* A destination missed here could hide two parts that land on one path from Replace. */
			dd_string* slot = (dd_string*)iw3_array_push(&claimed);
			if (slot == NULL)
			{
				iw3_array_free(&claimed);
				iw3_frame_show_error(title, iw3_cs("Not enough memory to check the destination. Nothing was changed."));
				transfer_op_clear();
				return;
			}
			*slot = parts[p].destination;
		}
	}
	iw3_array_free(&claimed);

	if (collision_count > 0 && !xfer_op.dropped)
	{
		char msg[IW3_MESSAGE_CAP];
		const dd_string fname = sys_path_file_name(first_collision);
		if (collision_count == 1)
		{
			snprintf(msg, sizeof msg, "%.*s already exists in the destination.\n\n%s", (int)fname.len,
			         (const char*)fname.p,
			         can_replace
			             ? "Auto-rename gives incoming files new names and keeps what is there. Replace "
			               "overwrites the existing files (recoverable with Undo)."
			             : "Use new names for the incoming files and keep everything already in the destination.");
		}
		else
		{
			snprintf(msg, sizeof msg, "%zu items already exist in the destination.\n\n%s", collision_count,
			         can_replace
			             ? "Auto-rename gives incoming files new names and keeps what is there. Replace "
			               "overwrites the existing files (recoverable with Undo)."
			             : "Use new names for the incoming files and keep everything already in the destination.");
		}
		iw3_dialog_spec spec = {
			.title = title,
			.icon = IW3_ICON_INFO,
			.text = iw3_cs(msg),
			.default_button = IW3_DIALOG_CUSTOM1,
			.width = 480.0f,
		};
		spec.buttons[0] = IW3_DIALOG_CUSTOM1;
		spec.button_text[0] = iw3_cs("Auto-rename");
		if (can_replace)
		{
			spec.buttons[1] = IW3_DIALOG_CUSTOM2;
			spec.button_text[1] = iw3_cs("Replace");
			spec.buttons[2] = IW3_DIALOG_CANCEL;
			spec.button_text[2] = iw3_cs("Cancel");
		}
		else
		{
			spec.buttons[1] = IW3_DIALOG_CANCEL;
			spec.button_text[1] = iw3_cs("Cancel");
		}
		(void)iw3_dialog_show(&spec, on_collision_choice, can_replace ? (void*)&xfer_op : NULL);
		return;
	}

	xfer_op.replace_existing = false;
	start_transfer_execution();
}

static void abandon_transfer_plan(dd_string title, iw3_array* companions)
{
	iw3_array_free(companions);
	transfer_op_clear();
	iw3_frame_show_error(title, iw3_cs("Not enough memory to plan the transfer. Nothing was changed."));
}

/* Every row, part, sidecar and companion is planned, or nothing is: a plan made in part would leave a selected file, or
   a moved photo's sidecar, behind. */
static void plan_transfer(bool move, dd_string destination)
{
	iw3_app_state* const app = iw3_app_state_get();
	const dd_string title = move ? iw3_cs("Move to folder") : iw3_cs("Copy to folder");
	xfer_op.active = true;
	xfer_op.move = move;
	xfer_op.dropped = destination.len != 0;
	xfer_op.previous_focus = iw3_view_items_focused_index();
	xfer_op.source_folder = app->folder;
	iw3_array_init(&xfer_op.rows, sizeof(iw3_transfer_row));
	iw3_array_init(&xfer_op.source_parents, sizeof(iw3_transfer_parent));
	iw3_array_init(&xfer_op.destination_parents, sizeof(iw3_transfer_parent));

	iw3_array companions;
	iw3_array_init(&companions, sizeof(dd_string));
	const dd_string* sel = (const dd_string*)xfer_op.selected.p;

	for (size_t i = 0; i < xfer_op.selected.count; i++)
	{
		iw3_file_snapshot snap;
		dd_status st = DD_OK;
		const dd_string parent = sys_path_folder(sel[i]);
		if (!is_abs_path(sel[i]) || !transfer_stamp_of(sel[i], &snap, &st) || !snap.exists ||
		    !transfer_parent_check(parent) || !remember_transfer_parents(parent, &xfer_op.source_parents))
		{
			iw3_array_free(&companions);
			transfer_op_clear();
			iw3_frame_show_error(title, iw3_cs("A selected item cannot be transferred. Nothing was changed."));
			return;
		}
		if (snap.directory)
		{
			for (size_t j = 0; j < xfer_op.selected.count; j++)
			{
				if (i != j && iw3_path_contains(sel[i], sel[j]))
				{
					iw3_array_free(&companions);
					transfer_op_clear();
					iw3_frame_show_error(title,
					                     iw3_cs("Select a folder or its contents, not both. Nothing was changed."));
					return;
				}
			}
		}
		else
		{
			iw3_array sc;
			iw3_array_init(&sc, sizeof(dd_string));
			if (iw3_sidecar_paths(sel[i], &sc) != DD_OK)
			{
				iw3_array_free(&sc);
				abandon_transfer_plan(title, &companions);
				return;
			}
			const dd_string* scp = (const dd_string*)sc.p;
			for (size_t k = 0; k < sc.count; k++)
			{
				if (path_in_array(&companions, scp[k]))
				{
					iw3_array_free(&sc);
					iw3_array_free(&companions);
					transfer_op_clear();
					iw3_frame_show_error(title,
					                     iw3_cs("Two selected files share a sidecar. Transfer them separately."));
					return;
				}
				dd_string* cslot = (dd_string*)iw3_array_push(&companions);
				if (cslot == NULL)
				{
					iw3_array_free(&sc);
					abandon_transfer_plan(title, &companions);
					return;
				}
				*cslot = scp[k];
			}
			iw3_array_free(&sc);
		}
	}

	uint64_t total_size = 0;
	for (size_t i = 0; i < xfer_op.selected.count; i++)
	{
		if (path_in_array(&companions, sel[i]))
		{
			continue;
		}
		iw3_transfer_row* row = (iw3_transfer_row*)iw3_array_push(&xfer_op.rows);
		if (row == NULL)
		{
			abandon_transfer_plan(title, &companions);
			return;
		}
		memset(row, 0, sizeof *row);
		row->source = sel[i];
		iw3_array_init(&row->sidecars, sizeof(dd_string));
		iw3_array_init(&row->selected, sizeof(dd_string));
		iw3_array_init(&row->parts, sizeof(iw3_transfer_part));

		dd_string* s0 = (dd_string*)iw3_array_push(&row->selected);
		if (s0 == NULL)
		{
			abandon_transfer_plan(title, &companions);
			return;
		}
		*s0 = sel[i];

		sys_file_info sel_info;
		if (sys_path_info(sel[i], &sel_info, NULL) != DD_OK || sel_info.kind != SYS_KIND_DIRECTORY)
		{
			if (iw3_sidecar_paths(sel[i], &row->sidecars) != DD_OK)
			{
				abandon_transfer_plan(title, &companions);
				return;
			}
			const dd_string* scp = (const dd_string*)row->sidecars.p;
			for (size_t k = 0; k < row->sidecars.count; k++)
			{
				if (path_in_array(&xfer_op.selected, scp[k]))
				{
					dd_string* s1 = (dd_string*)iw3_array_push(&row->selected);
					if (s1 == NULL)
					{
						abandon_transfer_plan(title, &companions);
						return;
					}
					*s1 = scp[k];
				}
			}
		}

		iw3_file_snapshot snap;
		dd_status st = DD_OK;
		if (!transfer_stamp_of(row->source, &snap, &st) || !snap.exists || (move && snap.read_only && !snap.directory))
		{
			iw3_array_free(&companions);
			transfer_op_clear();
			iw3_frame_show_error(title, iw3_cs("A selected item cannot be transferred. Nothing was changed."));
			return;
		}
		iw3_transfer_part* part = (iw3_transfer_part*)iw3_array_push(&row->parts);
		if (part == NULL)
		{
			abandon_transfer_plan(title, &companions);
			return;
		}
		memset(part, 0, sizeof *part);
		part->source = row->source;
		part->source_stamp = snap;
		if (!snap.directory)
		{
			total_size += snap.size;
		}
		else if (!remember_parent_entry(&xfer_op.source_parents, row->source, &snap))
		{
			abandon_transfer_plan(title, &companions);
			return;
		}

		const dd_string* scp = (const dd_string*)row->sidecars.p;
		for (size_t k = 0; k < row->sidecars.count; k++)
		{
			iw3_file_snapshot ssnap;
			if (!transfer_stamp_of(scp[k], &ssnap, &st) || !ssnap.exists)
			{
				continue;
			}
			iw3_transfer_part* spart = (iw3_transfer_part*)iw3_array_push(&row->parts);
			if (spart == NULL)
			{
				abandon_transfer_plan(title, &companions);
				return;
			}
			memset(spart, 0, sizeof *spart);
			spart->source = scp[k];
			spart->source_stamp = ssnap;
			if (!ssnap.directory)
			{
				total_size += ssnap.size;
			}
		}
	}
	iw3_array_free(&companions);

	if (xfer_op.dropped)
	{
		on_folder_search_done(NULL, true, destination, false);
	}
	else
	{
		iw3_dialog_folder_search(move, (dd_view_string){(const dd_string*)xfer_op.selected.p, xfer_op.selected.count},
		                         total_size, on_folder_search_done, NULL);
	}
}

void iw3_frame_copy_or_move_to_folder(bool move)
{
	if (iw3_app_state_get()->file_operation_active || xfer_op.active)
	{
		return;
	}
	const dd_string title = move ? iw3_cs("Move to folder") : iw3_cs("Copy to folder");
	if (iw3_frame_task_active())
	{
		iw3_frame_show_error(title, iw3_cs("Close the current task before transferring items."));
		return;
	}
	transfer_op_clear();
	if (!collect_selected_paths(&xfer_op.selected))
	{
		transfer_op_clear();
		iw3_frame_show_error(title, iw3_cs("Select the items to transfer first."));
		return;
	}
	plan_transfer(move, iw3_string_empty());
}

bool iw3_frame_transfer_dropped_files(dd_view_string paths, dd_string folder, bool move)
{
	if (iw3_app_state_get()->file_operation_active || iw3_frame_task_active() || xfer_op.active || paths.len == 0 ||
	    folder.len == 0)
	{
		return false;
	}
	iw3_array_init(&xfer_op.selected, sizeof(dd_string));
	for (size_t i = 0; i < paths.len; ++i)
	{
		const dd_string path = iw3_intern(paths.p[i]);
		dd_string* slot = (dd_string*)iw3_array_push(&xfer_op.selected);
		if (slot == NULL || path.len == 0)
		{
			transfer_op_clear();
			iw3_frame_set_status(iw3_cs("Transfer"),
			                     iw3_cs("The dropped paths could not be saved. Nothing was changed."));
			return false;
		}
		*slot = path;
	}
	plan_transfer(move, folder);
	return iw3_app_state_get()->file_operation_active;
}
