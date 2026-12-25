// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Application self-tests based on Tests.cpp, starting at test_file_services: file services, rename tokens,
// convert sizing, tools configuration, rename staging, image edits, auto adjustments, edit naming, window bars,
// updates, crash reports, breadcrumbs, fullscreen strip, panel text keyboard, items groups & scrollbar map,
// browse playback & options, edit & task panels, path shortening, text input, control panel, embedded help,
// TempBaseScope, and the zoom views and zoom navigator.

#include "test.h"

#include "app.h"
#include "app_breadcrumbs.h"
#include "app_commands.h"
#include "app_crash_report.h"
#include "app_diagnostics.h"
#include "app_dialogs.h"
#include "app_help.h"
#include "app_internal.h"
#include "app_settings.h"
#include "app_theme.h"
#include "app_toolbar.h"
#include "app_tools.h"
#include "app_updates.h"
#include "app_util.h"
#include "app_version.h"
#include "av_player.h"
#include "files.h"
#include "iw3_async.h"
#include "iw3_base.h"
#include "libdesktop/draw/grade.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/textures.h"
#include "libdesktop/platform/data.h"
#include "libdesktop/sys/app.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/crash.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/date.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/web/client.h"
#include "libdesktop/ui/command.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/snapshot.h"
#include "libdesktop/ui/window.h"
#include "libdesktop/web/crash.h"
#include "libfiles/encode.h"
#include "media_edit.h"
#include "model.h"
#include "model_items.h"
#include "model_property.h"
#include "test_fixtures.h"
#include "ui_document.h"
#include "ui_elements.h"
#include "ui_music.h"
#include "ui_sid.h"
#include "ui_tracker.h"
#include "ui_view.h"
#include "view_batch.h"
#include "view_edit.h"
#include "view_folder_tree.h"
#include "view_items.h"
#include "view_items_internal.h"
#include "view_list.h"
#include "view_media.h"
#include "view_mode_bar.h"
#include "view_rename.h"

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- Common static helpers ----------------------------------------------------------------------------------- */

static dd_status remove_dir_all(dd_string path, dd_error* err)
{
	uint8_t buf[4096];
	dd_arena scratch;
	dd_arena_init(&scratch, dd_slice_of(buf, sizeof buf));
	sys_transfer_result tr = {0};
	return sys_delete_items((dd_view_string){&path, 1}, SYS_DELETE_PERMANENT, NULL, &scratch, &tr, err);
}

static dd_status create_dir_all(dd_string path, dd_error* err)
{
	return sys_dir_create_chain(path, err);
}

static size_t str_find(dd_string hay, dd_string needle)
{
	if (needle.len == 0) return 0;
	if (needle.len > hay.len) return SIZE_MAX;
	for (size_t i = 0; i <= hay.len - needle.len; ++i)
	{
		if (memcmp(hay.p + i, needle.p, needle.len) == 0) return i;
	}
	return SIZE_MAX;
}

static dd_string join_sub(dd_string root, const char* name, char* buf, size_t cap)
{
	return iw3_path_combine(root, iw3_cs(name), dd_slice_of((uint8_t*)buf, cap));
}

static bool write_str_file(dd_string path, dd_string content)
{
	return iw3_test_write_bytes(path, dd_view_of(content.p, content.len));
}

static bool write_cstr_file(dd_string path, const char* content)
{
	return content != NULL && write_str_file(path, iw3_cs(content));
}

static bool file_text_equals(dd_string path, const char* expected)
{
	iw3_array bytes;
	iw3_array_init(&bytes, sizeof(uint8_t));
	const bool ok = iw3_test_read_bytes(path, &bytes) &&
	                dd_string_eq(dd_string_make(bytes.p, bytes.count), iw3_cs(expected));
	iw3_array_free(&bytes);
	return ok;
}

static bool path_exists_any(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK;
}

static bool path_is_regular(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK && info.kind == SYS_KIND_FILE;
}

static bool path_is_dir(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK && info.kind == SYS_KIND_DIRECTORY;
}

static uint64_t path_file_size(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK ? info.size : 0;
}

static int64_t path_mtime(dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK ? info.modified : 0;
}

static bool dir_has_prefix(dd_string folder, const char* prefix)
{
	sys_dir_iter it;
	if (sys_dir_open(folder, &it, NULL) != DD_OK)
	{
		return false;
	}
	const dd_string pfx = iw3_cs(prefix);
	bool found = false;
	sys_dir_entry entries[16];
	uint8_t names[4096];
	size_t count = 0;
	while (!found &&
	       sys_dir_next(&it, (sys_dir_entries){entries, 16}, dd_slice_of(names, sizeof names), &count, NULL) == DD_OK &&
	       count > 0)
	{
		for (size_t i = 0; i < count; ++i)
		{
			if (txt_str_starts(entries[i].name, pfx))
			{
				found = true;
				break;
			}
		}
	}
	sys_dir_close(&it);
	return found;
}

static bool dir_has_exact_name(dd_string folder, const char* name)
{
	sys_dir_iter it;
	if (sys_dir_open(folder, &it, NULL) != DD_OK)
	{
		return false;
	}
	const dd_string wanted = iw3_cs(name);
	bool found = false;
	sys_dir_entry entries[16];
	uint8_t names[4096];
	size_t count = 0;
	while (!found &&
	       sys_dir_next(&it, (sys_dir_entries){entries, 16}, dd_slice_of(names, sizeof names), &count, NULL) == DD_OK &&
	       count > 0)
	{
		for (size_t i = 0; i < count; ++i)
		{
			if (dd_string_eq(entries[i].name, wanted))
			{
				found = true;
				break;
			}
		}
	}
	sys_dir_close(&it);
	return found;
}

static bool array_has_filename(const iw3_array* paths, const char* name)
{
	const dd_string wanted = iw3_cs(name);
	for (size_t i = 0; i < paths->count; ++i)
	{
		const dd_string* p = (const dd_string*)iw3_array_at(paths, i);
		if (dd_string_eq(sys_path_file_name(*p), wanted))
		{
			return true;
		}
	}
	return false;
}

static bool always_taken_fn(void* ctx, dd_string candidate)
{
	(void)ctx;
	(void)candidate;
	return true;
}

/* Calls call once, which must succeed, counting its allocations; then once refusing each of them in turn, which must
   fail and leave nothing allocated. */
static bool fails_whole_on_each_refusal(dd_test* t, dd_status (*call)(void*), void* ctx)
{
	const uint64_t live = t->tally.live_count;
	const uint64_t start = t->tally.asked;
	if (call(ctx) != DD_OK || t->tally.live_count != live)
	{
		return false;
	}
	const uint64_t n = t->tally.asked - start;
	bool whole = n > 0;
	for (uint64_t i = 1; i <= n && whole; ++i)
	{
		const uint64_t refused = t->tally.refused;
		dd_tally_refuse_nth(&t->tally, i);
		const dd_status st = call(ctx);
		dd_tally_refuse_nth(&t->tally, 0);
		whole = st != DD_OK && t->tally.refused == refused + 1 && t->tally.live_count == live;
	}
	return whole;
}

typedef struct sidecar_probe
{
	dd_string primary;
	bool partial; /* a failed call left companions in its list */
} sidecar_probe;

static dd_status find_sidecars(void* ctx)
{
	sidecar_probe* probe = (sidecar_probe*)ctx;
	iw3_array sidecars;
	iw3_array_init(&sidecars, sizeof(dd_string));
	const dd_status st = iw3_sidecar_paths(probe->primary, &sidecars);
	probe->partial = probe->partial || (st != DD_OK && sidecars.count != 0);
	iw3_array_free(&sidecars);
	return st;
}

/* ---- test_file_services -------------------------------------------------------------------------------------- */

void iw3_test_file_services(dd_test* t)
{
	iw3_section(t, "files sidecars, unique names, and transfers");
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-task-tests", dd_slice_of(root_buf, sizeof root_buf));
	(void)remove_dir_all(root, NULL);
	(void)create_dir_all(root, NULL);

	char b1[256], b2[256], b3[256], b4[256], b5[256];
	const dd_string photo = join_sub(root, "photo.jpg", b1, sizeof b1);
	(void)write_cstr_file(photo, "primary");
	(void)write_cstr_file(join_sub(root, "photo.xmp", b2, sizeof b2), "sidecar");
	(void)write_cstr_file(join_sub(root, "photo.jpg.thm", b3, sizeof b3), "thumb");
	(void)write_cstr_file(join_sub(root, "other.xmp", b4, sizeof b4), "unrelated");

	iw3_array sidecars;
	iw3_array_init(&sidecars, sizeof(dd_string));
	iw3_check(t, iw3_sidecar_paths(photo, &sidecars) == DD_OK && sidecars.count == 2,
	          "sidecar_paths finds only companions that exist");
	iw3_check(t, array_has_filename(&sidecars, "photo.xmp") && array_has_filename(&sidecars, "photo.jpg.thm"),
	          "both the stem and the full-name sidecar conventions are recognised");
	iw3_array_clear(&sidecars);
	iw3_check(t,
	          iw3_sidecar_paths(join_sub(root, "missing.jpg", b2, sizeof b2), &sidecars) == DD_OK &&
	              sidecars.count == 0,
	          "a primary with no companions has no sidecars");
	iw3_array_free(&sidecars);
	sidecar_probe probe = {photo, false};
	iw3_check(t, fails_whole_on_each_refusal(t, find_sidecars, &probe) && !probe.partial,
	          "refused memory fails sidecar_paths whole: a file is never moved without its companions");

	uint8_t ubuf[256];
	const dd_string free_path = join_sub(root, "free.jpg", b2, sizeof b2);
	iw3_check(t, dd_string_eq(iw3_unique_destination(free_path, NULL, NULL, dd_slice_of(ubuf, sizeof ubuf)), free_path),
	          "unique_destination returns a free proposal unchanged");
	const dd_string renamed = iw3_unique_destination(photo, NULL, NULL, dd_slice_of(ubuf, sizeof ubuf));
	iw3_check(t, dd_string_eq(sys_path_file_name(renamed), iw3_cs("photo (2).jpg")) && !path_exists_any(renamed),
	          "unique_destination never returns an existing path");
	(void)write_cstr_file(join_sub(root, "photo (2).jpg", b3, sizeof b3), "taken");
	const dd_string renamed3 = iw3_unique_destination(photo, NULL, NULL, dd_slice_of(ubuf, sizeof ubuf));
	iw3_check(t, dd_string_eq(sys_path_file_name(renamed3), iw3_cs("photo (3).jpg")),
	          "unique_destination keeps counting past occupied names");
	iw3_check(t, iw3_unique_destination(free_path, always_taken_fn, NULL, dd_slice_of(ubuf, sizeof ubuf)).len == 0,
	          "unique_destination is bounded and gives up rather than looping");

	const dd_string sub = join_sub(root, "sub", b2, sizeof b2);
	const dd_string copied = join_sub(sub, "copied.jpg", b3, sizeof b3);
	iw3_check(t, iw3_copy_file_to(photo, copied, false, NULL, NULL, NULL) == DD_OK,
	          "copy creates a missing destination folder");
	iw3_check(t, path_exists_any(copied) && path_exists_any(photo), "copy keeps every source file");
	iw3_check(t, iw3_copy_file_to(photo, copied, false, NULL, NULL, NULL) == DD_EXISTS,
	          "copy refuses an existing destination unless overwrite was asked for");
	const dd_status replaced_copy = iw3_copy_file_to(photo, copied, true, NULL, NULL, NULL);
	if (iw3_test_file_identities_known())
	{
		char msg[128];
		(void)snprintf(msg, sizeof msg, "explicit copy replacement (status %d)", (int)replaced_copy);
		iw3_check(t, replaced_copy == DD_OK, msg);
	}
	else
	{
		iw3_test_skip_without_identities(t, "Explicit copy replacement");
	}
	const dd_string moved = join_sub(sub, "moved.jpg", b4, sizeof b4);
	iw3_check(t, iw3_move_file_to(copied, moved, false, NULL, NULL, NULL) == DD_OK && !path_exists_any(copied),
	          "move removes the source after a successful move");
	iw3_check(t, iw3_move_file_to(photo, moved, false, NULL, NULL, NULL) == DD_EXISTS,
	          "move refuses an existing destination unless overwrite was asked for");
	iw3_check(t, path_exists_any(photo), "a refused move leaves the source where it was");

	const dd_string blocked_source = join_sub(root, "blocked-read.txt", b2, sizeof b2);
	const dd_string blocked_dest = join_sub(root, "blocked-move.txt", b3, sizeof b3);
	(void)write_cstr_file(blocked_source, "blocked");
	sys_file blocked_handle = {0};
	const sys_open_mode read_mode = {.access = SYS_ACCESS_READ,
	                                 .disposition = SYS_OPEN_EXISTING,
	                                 .share = SYS_SHARE_READ};
	const bool handle_ok = sys_file_open(blocked_source, read_mode, &blocked_handle, NULL) == DD_OK;
	const dd_status blocked_move = iw3_move_file_to(blocked_source, blocked_dest, false, NULL, NULL, NULL);
	const bool blocked_published = path_exists_any(blocked_dest);
	if (iw3_test_held_files_are_exclusive())
	{
		iw3_check(t,
		          handle_ok && blocked_move != DD_OK && !blocked_published &&
		              file_text_equals(blocked_source, "blocked"),
		          "a move blocked by a live read handle fails without publishing a copied destination");
	}
	else
	{
		iw3_check(t,
		          handle_ok && blocked_move == DD_OK && blocked_published &&
		              file_text_equals(blocked_dest, "blocked") && !path_exists_any(blocked_source),
		          "a file another reader holds open moves whole, as the system allows");
	}
	if (handle_ok)
	{
		sys_file_close(&blocked_handle);
	}

	const dd_string replace_path = join_sub(root, "replace.txt", b2, sizeof b2);
	const dd_string missing_path = join_sub(root, "missing.txt", b3, sizeof b3);
	(void)write_cstr_file(replace_path, "unchanged");
	iw3_check(t,
	          iw3_copy_file_to(missing_path, replace_path, true, NULL, NULL, NULL) != DD_OK &&
	              file_text_equals(replace_path, "unchanged"),
	          "a failed replacement copy leaves the existing destination intact");
	iw3_check(t,
	          iw3_move_file_to(missing_path, replace_path, true, NULL, NULL, NULL) != DD_OK &&
	              file_text_equals(replace_path, "unchanged"),
	          "a failed replacement move leaves the existing destination intact");
	iw3_check(t, iw3_copy_file_to(photo, photo, true, NULL, NULL, NULL) != DD_OK && file_text_equals(photo, "primary"),
	          "copy cannot replace its own source");

	const dd_string folder = join_sub(root, "folder", b2, sizeof b2);
	const dd_string renamed_folder = join_sub(root, "renamed-folder", b3, sizeof b3);
	(void)sys_dir_create(folder, NULL);
	(void)write_cstr_file(join_sub(folder, "child.txt", b4, sizeof b4), "child");
	iw3_check(t,
	          iw3_move_file_to(folder, renamed_folder, false, NULL, NULL, NULL) == DD_OK &&
	              file_text_equals(join_sub(renamed_folder, "child.txt", b5, sizeof b5), "child"),
	          "directory renames retain their complete contents");
	iw3_check(t, !dir_has_prefix(root, ".libdesktop-"), "failed transfers remove their incomplete temporary output");

	(void)remove_dir_all(root, NULL);
}

/* ---- test_rename_tokens -------------------------------------------------------------------------------------- */

void iw3_test_rename_tokens(dd_test* t)
{
	iw3_section(t, "files::expand_tokens");
	iw3_item_metadata md = iw3_item_metadata_empty();
	md.date_taken = iw3_cs("2019:07:04 21:05:09");
	md.camera = iw3_cs("Canon EOS");
	uint8_t pbuf[IW3_PATH_CAP];
	const dd_string path = iw3_test_fixture_path("C:\\trip\\Italy\\DSC_0042.JPG", dd_slice_of(pbuf, sizeof pbuf));
	uint8_t out[IW3_LINE_CAP];

	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("file-###"), &md, path, 7, dd_slice_of(out, sizeof out)),
	                       iw3_cs("file-007")),
	          "a run of # is the zero-padded sequence at its own width");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("#"), &md, path, 12, dd_slice_of(out, sizeof out)), iw3_cs("12")),
	          "a sequence wider than its field is not truncated");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("{created}-##"), &md, path, 3, dd_slice_of(out, sizeof out)),
	                       iw3_cs("2019-07-04-03")),
	          "{created} expands the capture date");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("{year}-{month}-###"), &md, path, 1, dd_slice_of(out, sizeof out)),
	                       iw3_cs("2019-07-001")),
	          "{year} and {month} expand independently");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("{name}"), &md, path, 1, dd_slice_of(out, sizeof out)),
	                       iw3_cs("DSC_0042")),
	          "{name} is the original name without its extension");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("{folder}-{camera}"), &md, path, 1, dd_slice_of(out, sizeof out)),
	                       iw3_cs("Italy-Canon EOS")),
	          "folder and metadata tokens expand");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("{unknown}x"), &md, path, 1, dd_slice_of(out, sizeof out)),
	                       iw3_cs("x")),
	          "an unknown token expands to nothing rather than to itself");
	iw3_check(t,
	          dd_string_eq(iw3_expand_tokens(iw3_cs("a{b"), &md, path, 1, dd_slice_of(out, sizeof out)), iw3_cs("a{b")),
	          "an unterminated token is literal text");

	iw3_item_metadata undated = iw3_item_metadata_empty();
	iw3_check(t, iw3_expand_tokens(iw3_cs("{year}"), &undated, path, 1, dd_slice_of(out, sizeof out)).len == 0,
	          "a date token with no known date expands to nothing");
}

/* ---- test_convert_sizing ------------------------------------------------------------------------------------- */

static void convert_stop_progress(void* ctx, size_t complete, size_t total)
{
	(void)total;
	iw3_cancel* c = (iw3_cancel*)ctx;
	if (complete == 1)
	{
		(void)iw3_cancel_begin(c);
	}
}

void iw3_test_convert_sizing(dd_test* t)
{
	iw3_section(t, "Convert maximum dimension");
	iw3_check(t, iw3_limited_output_size(4000, 3000, 0).width == 4000, "no limit leaves the photo at its own size");
	const ld_size inside = iw3_limited_output_size(800, 600, 1920);
	iw3_check(t, inside.width == 800 && inside.height == 600, "a photo already inside the limit is never enlarged");
	const ld_size reduced = iw3_limited_output_size(4000, 3000, 1000);
	iw3_check(t, reduced.width == 1000 && reduced.height == 750,
	          "the longest side meets the limit and the aspect ratio is preserved");
	const ld_size portrait = iw3_limited_output_size(3000, 4000, 1000);
	iw3_check(t, portrait.width == 750 && portrait.height == 1000, "the limit applies to whichever side is longest");
	const ld_size extreme = iw3_limited_output_size(10000, 3, 100);
	iw3_check(t, extreme.width == 100 && extreme.height == 1,
	          "an extreme aspect ratio still yields at least one pixel");

	iw3_section(t, "Convert reviewed execution");
	if (!iw3_test_file_identities_known())
	{
		iw3_test_skip_without_identities(t, "Convert reviewed execution");
		return;
	}
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-convert-tests", dd_slice_of(root_buf, sizeof root_buf));
	const bool owned = root.len != 0 && sys_dir_create(root, NULL) == DD_OK;
	iw3_check(t, owned, "Convert tests create an isolated owned folder");
	if (!owned)
	{
		return;
	}

	char hist_buf[256];
	const dd_string hist_dir = join_sub(root, "undo-history", hist_buf, sizeof hist_buf);
	iw3_undo_history* const local_hist = iw3_undo_history_create(hist_dir, NULL);
	iw3_undo_history* const prev_hist = local_hist != NULL ? iw3_undo_set_history(local_hist) : NULL;

	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 4, 2);
	if (image != NULL)
	{
		uint32_t* px = (uint32_t*)image->pixels.pixels;
		for (size_t i = 0; i < 8; ++i)
		{
			px[i] = 0xff336699u;
		}
	}
	char b1[256], b2[256], b3[256];
	const dd_string source = join_sub(root, "photo.png", b1, sizeof b1);
	const dd_string second = join_sub(root, "second.png", b2, sizeof b2);
	iw3_check(t,
	          image != NULL &&
	              iw3_save_image(image, source, IW3_SAVE_PNG, NULL, false, NULL, NULL, NULL,
	                             dd_slice_u8_make(NULL, 0)) &&
	              iw3_save_image(image, second, IW3_SAVE_PNG, NULL, false, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)),
	          "Convert fixtures use a real decodable image");

	iw3_array orig_bytes;
	iw3_array_init(&orig_bytes, sizeof(uint8_t));
	(void)iw3_test_read_bytes(source, &orig_bytes);

	iw3_convert_settings* settings = (iw3_convert_settings*)dd_alloc(t->alloc, sizeof(iw3_convert_settings));
	iw3_task_plan* plan_ptr = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
	iw3_task_plan* aux_ptr = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
	if (settings == NULL || plan_ptr == NULL || aux_ptr == NULL)
	{
		if (aux_ptr != NULL) dd_free(t->alloc, aux_ptr, sizeof(iw3_task_plan));
		if (plan_ptr != NULL) dd_free(t->alloc, plan_ptr, sizeof(iw3_task_plan));
		if (settings != NULL) dd_free(t->alloc, settings, sizeof(iw3_convert_settings));
		iw3_array_free(&orig_bytes);
		iw3_image_release(image);
		if (local_hist != NULL)
		{
			(void)iw3_undo_set_history(prev_hist);
			iw3_undo_history_destroy(local_hist);
		}
		(void)remove_dir_all(root, NULL);
		return;
	}
	memset(settings, 0, sizeof *settings);
	settings->format = IW3_SAVE_PNG;

	iw3_task_plan_init(plan_ptr);
	const dd_view_string one_source = {&source, 1};
	const dd_string two_arr[2] = {source, second};
	const dd_view_string two_sources = {two_arr, 2};

	iw3_convert_analyze(one_source, settings, plan_ptr);
	iw3_check(t, !iw3_task_plan_can_run(plan_ptr), "a missing destination blocks conversion");

	const dd_string out_dir = join_sub(root, "output", b3, sizeof b3);
	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination), out_dir);
	settings->limit_enabled = true;
	settings->maximum_dimension = 0;
	uint8_t prob_buf[256];
	iw3_check(t, iw3_convert_settings_problem(settings, dd_slice_of(prob_buf, sizeof prob_buf)).len != 0,
	          "an enabled zero dimension has a Run blocker");

	settings->maximum_dimension = 2;
	iw3_task_plan_free(plan_ptr);
	iw3_task_plan_init(plan_ptr);
	iw3_convert_analyze(one_source, settings, plan_ptr);
	const iw3_task_row* r0 = (const iw3_task_row*)iw3_array_at(&plan_ptr->rows, 0);
	char orig_change[256];
	(void)iw3_text_copy(dd_slice_of((uint8_t*)orig_change, sizeof orig_change), iw3_cs(r0->change));
	const uint64_t generation = plan_ptr->generation;
	iw3_convert_row crow;
	memset(&crow, 0, sizeof crow);
	crow.source = r0->source;
	crow.destination = r0->destination;
	crow.width = 4;
	crow.height = 2;
	uint8_t prev_buf[256], prev2_buf[256];
	const dd_string preview = iw3_convert_describe_changes(&crow, settings, dd_slice_of(prev_buf, sizeof prev_buf));
	settings->maximum_dimension = 1;
	settings->quality = 42;
	const dd_string preview2 = iw3_convert_describe_changes(&crow, settings, dd_slice_of(prev2_buf, sizeof prev2_buf));
	iw3_check(t,
	          str_find(preview, iw3_cs("2 x 1")) != SIZE_MAX && str_find(preview2, iw3_cs("1 x 1")) != SIZE_MAX &&
	              plan_ptr->generation == generation && strcmp(r0->change, orig_change) == 0,
	          "dimension and quality previews preserve the immutable filesystem plan and its generation");

	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination), root);
	settings->policy = IW3_COLLISION_REPLACE;
	iw3_task_plan_free(plan_ptr);
	iw3_task_plan_init(plan_ptr);
	iw3_convert_analyze(one_source, settings, plan_ptr);
	iw3_check(t, !iw3_task_plan_can_run(plan_ptr), "Replace cannot overwrite the original photo in its own folder");

	settings->policy = IW3_COLLISION_SKIP;
	iw3_task_plan_free(plan_ptr);
	iw3_task_plan_init(plan_ptr);
	iw3_convert_analyze(one_source, settings, plan_ptr);
	iw3_check(t, !iw3_task_plan_can_run(plan_ptr), "an all-skipped conversion cannot run");

	settings->policy = IW3_COLLISION_AUTO_RENAME;
	iw3_task_plan_free(plan_ptr);
	iw3_task_plan_init(plan_ptr);
	iw3_convert_analyze(one_source, settings, plan_ptr);
	r0 = (const iw3_task_row*)iw3_array_at(&plan_ptr->rows, 0);
	iw3_check(t, iw3_task_plan_can_run(plan_ptr) && !iw3_path_equal(source, r0->destination),
	          "Auto-rename retains originals while converting into their own folder");
	iw3_task_plan_free(plan_ptr);

	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination), out_dir);
	settings->policy = IW3_COLLISION_BLOCK;
	iw3_task_plan_init(plan_ptr);
	iw3_convert_analyze(one_source, settings, plan_ptr);
	(void)sys_dir_create(out_dir, NULL);
	const dd_string appeared_dest = ((const iw3_task_row*)iw3_array_at(&plan_ptr->rows, 0))->destination;
	(void)write_cstr_file(appeared_dest, "arrived after Review");
	iw3_task_run_options opts = iw3_convert_run_options(settings, one_source);
	iw3_run_plan(plan_ptr, NULL, 0, &opts);
	uint8_t sum_buf[256];
	const dd_string sum = iw3_summarize_results(plan_ptr, dd_slice_of(sum_buf, sizeof sum_buf));
	char arrived_msg[320];
	(void)snprintf(arrived_msg, sizeof arrived_msg, "an unreviewed arrival is skipped without changing any bytes: %.*s",
	               (int)sum.len, (const char*)sum.p);
	iw3_array cur_src;
	iw3_array_init(&cur_src, sizeof(uint8_t));
	(void)iw3_test_read_bytes(source, &cur_src);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&plan_ptr->rows, 0))->state == IW3_ROW_SKIPPED &&
	              file_text_equals(appeared_dest, "arrived after Review") &&
	              dd_view_u8_eq(iw3_array_bytes(&cur_src), iw3_array_bytes(&orig_bytes)),
	          arrived_msg);
	iw3_task_plan_free(plan_ptr);

	settings->policy = IW3_COLLISION_REPLACE;
	iw3_task_plan_init(aux_ptr);
	iw3_convert_analyze(one_source, settings, aux_ptr);
	iw3_check(t, !iw3_task_plan_can_run(aux_ptr) && !((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0))->replace,
	          "the retired Replace setting does not authorize overwriting existing output");
	iw3_task_plan_free(aux_ptr);

	settings->policy = IW3_COLLISION_AUTO_RENAME;
	iw3_task_plan_init(aux_ptr);
	iw3_convert_analyze(one_source, settings, aux_ptr);
	opts = iw3_convert_run_options(settings, one_source);
	iw3_run_plan(aux_ptr, NULL, 0, &opts);
	const dd_string named_dest = ((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0))->destination;
	iw3_image* converted = iw3_load_image(named_dest);
	iw3_array_clear(&cur_src);
	(void)iw3_test_read_bytes(source, &cur_src);
	iw3_check(t,
	          iw3_task_plan_count(aux_ptr, IW3_ROW_SUCCESS) == 1 && converted != NULL && converted->pixels.width == 1 &&
	              converted->pixels.height == 1 &&
	              dd_view_u8_eq(iw3_array_bytes(&cur_src), iw3_array_bytes(&orig_bytes)) &&
	              file_text_equals(appeared_dest, "arrived after Review"),
	          "Auto-rename writes the requested transformation and retains the existing output and original");
	iw3_image_release(converted);
	iw3_task_plan_free(aux_ptr);

	/* Exercise each encoder offered by Convert, not just the sizing calculation. */
	const iw3_image_save_format_view formats = iw3_writable_image_formats();
	for (size_t i = 0; i < formats.len; ++i)
	{
		if (formats.p[i] == IW3_SAVE_BMP || formats.p[i] == IW3_SAVE_TIFF)
		{
			continue;
		}
		settings->format = formats.p[i];
		settings->maximum_dimension = 2;
		settings->quality = 85;
		iw3_task_plan_init(aux_ptr);
		iw3_convert_analyze(one_source, settings, aux_ptr);
		opts = iw3_convert_run_options(settings, one_source);
		iw3_run_plan(aux_ptr, NULL, 0, &opts);
		const iw3_task_row* output = (const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0);
		converted = output->state == IW3_ROW_SUCCESS ? iw3_load_image(output->destination) : NULL;
		const dd_string format = iw3_image_save_format_name(settings->format);
		char message[128];
		(void)snprintf(message, sizeof message, "%.*s copy decodes at the reviewed 2 x 1 size", (int)format.len,
		               (const char*)format.p);
		iw3_check(t, converted != NULL && converted->pixels.width == 2 && converted->pixels.height == 1, message);
		iw3_image_release(converted);
		iw3_task_plan_free(aux_ptr);
	}
	settings->format = IW3_SAVE_PNG;

	const dd_string cancel_dir = join_sub(root, "cancel", b3, sizeof b3);
	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination), cancel_dir);
	settings->policy = IW3_COLLISION_BLOCK;
	iw3_task_plan_init(aux_ptr);
	iw3_convert_analyze(two_sources, settings, aux_ptr);
	iw3_cancel stop = {0};
	const uint32_t stop_gen = iw3_cancel_begin(&stop);
	opts = iw3_convert_run_options(settings, two_sources);
	opts.progress = convert_stop_progress;
	opts.progress_ctx = &stop;
	iw3_run_plan(aux_ptr, &stop, stop_gen, &opts);
	const dd_string c_front = ((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0))->destination;
	const dd_string c_back = ((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 1))->destination;
	const dd_string c_sum = iw3_summarize_results(aux_ptr, dd_slice_of(sum_buf, sizeof sum_buf));
	char cancel_msg[320];
	(void)snprintf(cancel_msg, sizeof cancel_msg, "cancellation keeps completed output: %.*s", (int)c_sum.len,
	               (const char*)c_sum.p);
	iw3_check(t,
	          iw3_task_plan_count(aux_ptr, IW3_ROW_SUCCESS) == 1 &&
	              iw3_task_plan_count(aux_ptr, IW3_ROW_NOT_RUN) == 1 && path_exists_any(c_front) &&
	              !path_exists_any(c_back),
	          cancel_msg);
	iw3_task_plan_free(aux_ptr);

	const dd_string malformed = join_sub(root, "malformed.png", b3, sizeof b3);
	(void)write_cstr_file(malformed, "not an image");
	char b4[256];
	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination),
	                    join_sub(root, "continue", b4, sizeof b4));
	const dd_string cont_arr[2] = {malformed, second};
	const dd_view_string cont_sources = {cont_arr, 2};
	iw3_task_plan_init(aux_ptr);
	iw3_convert_analyze(cont_sources, settings, aux_ptr);
	opts = iw3_convert_run_options(settings, cont_sources);
	iw3_run_plan(aux_ptr, NULL, 0, &opts);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0))->state == IW3_ROW_FAILED &&
	              ((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 1))->state == IW3_ROW_SUCCESS,
	          "a decoding failure does not prevent a later conversion");
	iw3_task_plan_free(aux_ptr);

	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination),
	                    join_sub(root, "changed-source", b4, sizeof b4));
	iw3_task_plan_init(aux_ptr);
	iw3_convert_analyze(one_source, settings, aux_ptr);
	(void)write_cstr_file(source, "a replacement photo");
	opts = iw3_convert_run_options(settings, one_source);
	iw3_run_plan(aux_ptr, NULL, 0, &opts);
	iw3_check(t,
	          iw3_task_plan_count(aux_ptr, IW3_ROW_FAILED) == 1 &&
	              !path_exists_any(((const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0))->destination),
	          "conversion refuses a source changed since its dimensions were reviewed");
	iw3_task_plan_free(aux_ptr);

	const dd_string missing_source = join_sub(root, "missing-source.png", b3, sizeof b3);
	iw3_check(t,
	          image != NULL && iw3_save_image(image, missing_source, IW3_SAVE_PNG, NULL, false, NULL, NULL, NULL,
	                                          dd_slice_u8_make(NULL, 0)),
	          "the missing-source fixture is created");
	(void)iw3_text_copy(dd_slice_of((uint8_t*)settings->destination, sizeof settings->destination),
	                    join_sub(root, "missing-source-output", b4, sizeof b4));
	const dd_view_string miss_sources = {&missing_source, 1};
	iw3_task_plan_init(aux_ptr);
	iw3_convert_analyze(miss_sources, settings, aux_ptr);
	(void)sys_path_delete(missing_source, NULL);
	opts = iw3_convert_run_options(settings, miss_sources);
	iw3_run_plan(aux_ptr, NULL, 0, &opts);
	const iw3_task_row* mr0 = (const iw3_task_row*)iw3_array_at(&aux_ptr->rows, 0);
	iw3_check(t,
	          iw3_task_plan_count(aux_ptr, IW3_ROW_FAILED) == 1 &&
	              str_find(iw3_cs(mr0->detail), iw3_cs("Analyze again")) != SIZE_MAX,
	          "a source removed after Review fails with an actionable explanation");

	iw3_task_plan_free(aux_ptr);
	dd_free(t->alloc, aux_ptr, sizeof(iw3_task_plan));
	dd_free(t->alloc, plan_ptr, sizeof(iw3_task_plan));
	dd_free(t->alloc, settings, sizeof(iw3_convert_settings));
	iw3_convert_run_options_free_for_test();
	iw3_array_free(&cur_src);
	iw3_array_free(&orig_bytes);
	iw3_image_release(image);
	if (local_hist != NULL)
	{
		(void)iw3_undo_set_history(prev_hist);
		iw3_undo_history_destroy(local_hist);
	}
	(void)remove_dir_all(root, NULL);
}

/* ---- test_tools_configuration -------------------------------------------------------------------------------- */

typedef struct log_obs_ctx
{
	char lines[2][IW3_LINE_CAP];
	size_t count;
} log_obs_ctx;

static void observe_log_line(void* ctx, dd_string line)
{
	log_obs_ctx* obs = (log_obs_ctx*)ctx;
	if (obs != NULL)
	{
		if (obs->count < 2)
		{
			(void)iw3_text_copy(dd_slice_of((uint8_t*)obs->lines[obs->count], sizeof obs->lines[0]), line);
		}
		obs->count += 1;
	}
}

typedef struct tools_test_text
{
	log_obs_ctx log;
	char escaped_root[1024];
	char json[1536];
	uint8_t summary[IW3_MESSAGE_CAP];
} tools_test_text;

typedef struct tools_commit_ctx
{
	dd_string reviewed_path;
	bool write_blocked;
} tools_commit_ctx;

static bool tools_refuse_commit_and_write(void* ctx)
{
	tools_commit_ctx* c = (tools_commit_ctx*)ctx;
	sys_file f = {0};
	const sys_open_mode mode = {.access = SYS_ACCESS_WRITE, .disposition = SYS_OPEN_OR_CREATE, .share = SYS_SHARE_READ};
	if (sys_file_open(c->reviewed_path, mode, &f, NULL) != DD_OK)
	{
		c->write_blocked = true;
	}
	else
	{
		c->write_blocked = false;
		const dd_string msg = iw3_cs("unexpected write");
		size_t written = 0;
		(void)sys_file_write_at(&f, 0, dd_view_of(msg.p, msg.len), &written, NULL);
		sys_file_close(&f);
	}
	return false;
}

static bool always_false_commit(void* ctx)
{
	(void)ctx;
	return false;
}

static iw3_installed_tool make_installed_tool(const char* name, const char* exe, const char* invoke,
                                              const char* ext_csv, iw3_item_kind group, bool has_group)
{
	iw3_installed_tool tool;
	memset(&tool, 0, sizeof tool);
	tool.name = iw3_intern(iw3_cs(name));
	tool.executable = iw3_intern(iw3_cs(exe));
	tool.invoke = iw3_intern(iw3_cs(invoke));
	iw3_array_init(&tool.extensions, sizeof(dd_string));
	if (ext_csv != NULL && ext_csv[0] != '\0')
	{
		(void)iw3_tools_split_extensions(iw3_cs(ext_csv), &tool.extensions);
	}
	tool.group = group;
	tool.has_group = has_group;
	return tool;
}

static bool args_eq2(const iw3_array* args, dd_string a0, dd_string a1)
{
	return args->count == 2 && dd_string_eq(*(const dd_string*)iw3_array_at(args, 0), a0) &&
	       dd_string_eq(*(const dd_string*)iw3_array_at(args, 1), a1);
}

static bool args_eq3(const iw3_array* args, dd_string a0, dd_string a1, dd_string a2)
{
	return args->count == 3 && dd_string_eq(*(const dd_string*)iw3_array_at(args, 0), a0) &&
	       dd_string_eq(*(const dd_string*)iw3_array_at(args, 1), a1) &&
	       dd_string_eq(*(const dd_string*)iw3_array_at(args, 2), a2);
}

void iw3_test_tools_configuration(dd_test* t)
{
	iw3_section(t, "tools configuration");
	const char* doc =
		"{\"tools\":{\"folders\":[\"C:\\\\Apps\"],\"apps\":["
		"{\"exe\":\"paint.exe\",\"invoke\":\"{exe-path} {item-path}\",\"extensions\":\"jpg,PNG\",\"text\":\"Paint\"},"
		"{\"invoke\":\"{exe-path}\",\"text\":\"No executable\"},"
		"{\"exe\":\"only.exe\",\"text\":\"No template\"}]}}";
	iw3_tool_configuration cfg;
	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(iw3_cs(doc), &cfg);
	iw3_check(t, cfg.valid, "a well-formed document is accepted");
	iw3_check(t, cfg.folders.count == 1, "configured search roots are read");
	iw3_check(t, cfg.apps.count == 1, "a declaration without exe or invoke is rejected outright");
	iw3_check(t, cfg.issues.count == 2, "each unusable declaration produces a user-visible configuration issue");
	iw3_tool_configuration_free(&cfg);

	const iw3_tool_declaration d_no_exe = {.exe = iw3_string_empty(), .invoke = iw3_cs("{exe-path}")};
	const iw3_tool_declaration d_no_inv = {.exe = iw3_cs("a.exe"), .invoke = iw3_string_empty()};
	const iw3_tool_declaration d_ok = {.exe = iw3_cs("a.exe"), .invoke = iw3_cs("{exe-path}")};
	iw3_check(t,
	          !iw3_tools_declaration_usable(&d_no_exe) && !iw3_tools_declaration_usable(&d_no_inv) &&
	              iw3_tools_declaration_usable(&d_ok),
	          "both exe and invoke are required");

	iw3_array exts;
	iw3_array_init(&exts, sizeof(dd_string));
	(void)iw3_tools_split_extensions(iw3_cs("jpg, PNG;.tif"), &exts);
	iw3_check(t,
	          exts.count == 3 && dd_string_eq(*(const dd_string*)iw3_array_at(&exts, 0), iw3_cs(".jpg")) &&
	              dd_string_eq(*(const dd_string*)iw3_array_at(&exts, 1), iw3_cs(".png")) &&
	              dd_string_eq(*(const dd_string*)iw3_array_at(&exts, 2), iw3_cs(".tif")),
	          "extensions are normalised to lowercase with a leading dot");
	iw3_array_clear(&exts);
	(void)iw3_tools_split_extensions(iw3_cs("jpg,JPG"), &exts);
	iw3_check(t, exts.count == 1, "an extension repeated in one declaration is listed once");
	iw3_array_free(&exts);

	bool has_group = false;
	iw3_check(t, iw3_tools_parse_group(iw3_cs("photo"), &has_group) == IW3_ITEM_IMAGE && has_group,
	          "the photo media group is recognised");
	(void)iw3_tools_parse_group(iw3_cs("nonsense"), &has_group);
	iw3_check(t, !has_group, "an unknown media group leaves the tool without one");

	char nested[128];
	(void)iw3_text_copy(dd_slice_of((uint8_t*)nested, sizeof nested), iw3_cs("{\"tools\":{\"apps\":"));
	size_t npos = strlen(nested);
	for (int i = 0; i < 64 && npos + 1 < sizeof nested; ++i)
	{
		nested[npos++] = '[';
	}
	nested[npos] = '\0';
	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(iw3_cs(nested), &cfg);
	iw3_check(t, !cfg.valid, "a document nested past the limit is rejected without throwing");
	iw3_tool_configuration_free(&cfg);

	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(iw3_cs("not json at all"), &cfg);
	iw3_check(t, !cfg.valid, "a document that is not JSON is rejected");
	iw3_tool_configuration_free(&cfg);

	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(iw3_string_empty(), &cfg);
	iw3_check(t, !cfg.valid, "an empty document is rejected");
	iw3_tool_configuration_free(&cfg);

	iw3_array installed;
	iw3_array_init(&installed, sizeof(iw3_installed_tool));
	iw3_installed_tool t0 = make_installed_tool("Group tool", "C:\\Apps\\group.exe", "{exe-path} {item-path}", NULL,
	                                            IW3_ITEM_IMAGE, true);
	iw3_installed_tool t1 = make_installed_tool("Both", "C:\\Apps\\both.exe", "{exe-path} {item-path}", ".jpg",
	                                            IW3_ITEM_IMAGE, true);
	iw3_installed_tool t2 = make_installed_tool("Extension tool", "C:\\Apps\\ext.exe", "{exe-path} {item-path}", ".JPG",
	                                            IW3_ITEM_OTHER, false);
	(void)iw3_array_append(&installed, dd_view_of((const uint8_t*)&t0, sizeof t0));
	(void)iw3_array_append(&installed, dd_view_of((const uint8_t*)&t1, sizeof t1));
	(void)iw3_array_append(&installed, dd_view_of((const uint8_t*)&t2, sizeof t2));

	iw3_array matched;
	iw3_array_init(&matched, sizeof(const iw3_installed_tool*));
	const iw3_tool_target jpg_target = {.path = iw3_cs("C:\\photos\\a.jpg"), .kind = IW3_ITEM_IMAGE};
	(void)iw3_tools_for_target(&installed, jpg_target, &matched);
	iw3_check(t, matched.count == 3, "extension and media-group tools are both offered");
	if (matched.count == 3)
	{
		const iw3_installed_tool* m0 = *(const iw3_installed_tool* const*)iw3_array_at(&matched, 0);
		const iw3_installed_tool* m1 = *(const iw3_installed_tool* const*)iw3_array_at(&matched, 1);
		const iw3_installed_tool* m2 = *(const iw3_installed_tool* const*)iw3_array_at(&matched, 2);
		iw3_check(t,
		          dd_string_eq(m0->name, iw3_cs("Both")) && dd_string_eq(m1->name, iw3_cs("Extension tool")) &&
		              dd_string_eq(m2->name, iw3_cs("Group tool")),
		          "extension tools sort before group tools");
	}
	size_t both_count = 0;
	const iw3_installed_tool* both_ptr = (const iw3_installed_tool*)iw3_array_at(&installed, 1);
	for (size_t i = 0; i < matched.count; ++i)
	{
		if (*(const iw3_installed_tool* const*)iw3_array_at(&matched, i) == both_ptr)
		{
			both_count += 1;
		}
	}
	iw3_check(t, both_count == 1, "a tool matching by extension and by group is listed once");
	iw3_array_clear(&matched);
	const iw3_tool_target txt_target = {.path = iw3_cs("C:\\photos\\a.txt"), .kind = IW3_ITEM_OTHER};
	(void)iw3_tools_for_target(&installed, txt_target, &matched);
	iw3_check(t, matched.count == 0, "an unsupported extension offers no tool");

	uint8_t fp0[256], fp1[256], fp2[256], fp3[256], fp4[256];
	const dd_string sp_exe = iw3_test_fixture_path("C:\\Program Files\\App\\run.exe", dd_slice_of(fp0, sizeof fp0));
	const dd_string sp_item = iw3_test_fixture_path("C:\\my photos\\a b.jpg", dd_slice_of(fp1, sizeof fp1));
	const iw3_installed_tool spaced = {.name = iw3_cs("Spaced"),
	                                   .executable = sp_exe,
	                                   .invoke = iw3_cs("{exe-path} --open {item-path}")};
	iw3_array args;
	iw3_array_init(&args, sizeof(dd_string));
	(void)iw3_tools_build_arguments(&spaced, (dd_view_string){&sp_item, 1}, &args);
	iw3_check(t, args_eq2(&args, iw3_cs("--open"), sp_item),
	          "the template's own program token is dropped and a path with spaces is one argument");

	const dd_string pl_exe = iw3_test_fixture_path("C:\\Apps\\run.exe", dd_slice_of(fp2, sizeof fp2));
	const dd_string pl_item = iw3_test_fixture_path("C:\\a.jpg", dd_slice_of(fp3, sizeof fp3));
	const iw3_installed_tool plain = {.name = iw3_cs("Plain"),
	                                  .executable = pl_exe,
	                                  .invoke = iw3_cs("{exe-path} {item-path}")};
	iw3_array_clear(&args);
	(void)iw3_tools_build_arguments(&plain, (dd_view_string){&pl_item, 1}, &args);
	iw3_check(t, args.count == 1 && dd_string_eq(*(const dd_string*)iw3_array_at(&args, 0), pl_item),
	          "an item path is an argument of its own");

	const dd_string q_item = iw3_test_fixture_path("C:\\my photos\\a.jpg", dd_slice_of(fp4, sizeof fp4));
	const iw3_installed_tool quoted = {.name = iw3_cs("Quoted"),
	                                   .executable = pl_exe,
	                                   .invoke = iw3_cs("  \"{exe-path}\" --open \"{item-path}\"")};
	iw3_array_clear(&args);
	(void)iw3_tools_build_arguments(&quoted, (dd_view_string){&q_item, 1}, &args);
	iw3_check(t, args_eq2(&args, iw3_cs("--open"), q_item),
	          "templates which quote placeholders give the path as it is, without the quotes");

	uint8_t awk_buf[256];
	const dd_string awkward = iw3_test_fixture_path("C:\\photos\\\"a\" $b `c` d\\",
	                                                dd_slice_of(awk_buf, sizeof awk_buf));
	iw3_array_clear(&args);
	(void)iw3_tools_build_arguments(&plain, (dd_view_string){&awkward, 1}, &args);
	iw3_check(t, args.count == 1 && dd_string_eq(*(const dd_string*)iw3_array_at(&args, 0), awkward),
	          "quotes, dollar signs, backquotes and a trailing backslash reach the tool unescaped");

	uint8_t m0_buf[256], m1_buf[256];
	const dd_string multiple[2] = {iw3_test_fixture_path("C:\\my photos\\first.jpg",
	                                                     dd_slice_of(m0_buf, sizeof m0_buf)),
	                               iw3_test_fixture_path("C:\\my photos\\second \xc3\xa9.jpg",
	                                                     dd_slice_of(m1_buf, sizeof m1_buf))};
	const iw3_installed_tool multi = {.name = iw3_cs("Multi"),
	                                  .executable = pl_exe,
	                                  .invoke = iw3_cs("{exe-path} --open {item-paths}")};
	iw3_array_clear(&args);
	(void)iw3_tools_build_arguments(&multi, (dd_view_string){multiple, 2}, &args);
	iw3_check(t,
	          iw3_tools_accepts_multiple_items(&multi) && args_eq3(&args, iw3_cs("--open"), multiple[0], multiple[1]),
	          "an opted-in tool receives every selected path, each an argument of its own");

	const iw3_installed_tool multi_quoted = {.name = iw3_cs("Multi"),
	                                         .executable = pl_exe,
	                                         .invoke = iw3_cs("{exe-path} --open \"{item-paths}\"")};
	iw3_array args_q;
	iw3_array_init(&args_q, sizeof(dd_string));
	(void)iw3_tools_build_arguments(&multi_quoted, (dd_view_string){multiple, 2}, &args_q);
	iw3_check(t, args_eq3(&args_q, iw3_cs("--open"), multiple[0], multiple[1]),
	          "quoting the multi-item placeholder does not combine all paths into one argument");
	iw3_array_free(&args_q);

	iw3_array_clear(&args);
	(void)iw3_tools_build_arguments(&plain, (dd_view_string){multiple, 2}, &args);
	iw3_check(t, !iw3_tools_accepts_multiple_items(&plain) && args.count == 0,
	          "a single-file declaration cannot silently receive a multi-file invocation");
	iw3_array_free(&args);

	iw3_array mixed_tools;
	iw3_array_init(&mixed_tools, sizeof(iw3_installed_tool));
	iw3_installed_tool mt0 = make_installed_tool("Photo batch", "C:\\Apps\\photo.exe", "{exe-path} {item-paths}",
	                                             ".jpg", IW3_ITEM_IMAGE, true);
	iw3_installed_tool mt1 = make_installed_tool("JPEG batch", "C:\\Apps\\jpeg.exe", "{exe-path} {item-paths}", ".jpg",
	                                             IW3_ITEM_OTHER, false);
	iw3_installed_tool mt2 = make_installed_tool("Legacy", "C:\\Apps\\legacy.exe", "{exe-path} {item-path}", ".jpg",
	                                             IW3_ITEM_OTHER, false);
	(void)iw3_array_append(&mixed_tools, dd_view_of((const uint8_t*)&mt0, sizeof mt0));
	(void)iw3_array_append(&mixed_tools, dd_view_of((const uint8_t*)&mt1, sizeof mt1));
	(void)iw3_array_append(&mixed_tools, dd_view_of((const uint8_t*)&mt2, sizeof mt2));
	const iw3_tool_target mixed_files[2] = {{.path = iw3_cs("C:\\a.jpg"), .kind = IW3_ITEM_IMAGE},
	                                        {.path = iw3_cs("C:\\b.png"), .kind = IW3_ITEM_IMAGE}};
	iw3_array_clear(&matched);
	(void)iw3_tools_for_targets(&mixed_tools, (iw3_tool_target_view){mixed_files, 2}, &matched);
	iw3_check(
		t,
		matched.count == 2 &&
			dd_string_eq((*(const iw3_installed_tool* const*)iw3_array_at(&matched, 0))->name, iw3_cs("Photo batch")) &&
			dd_string_eq((*(const iw3_installed_tool* const*)iw3_array_at(&matched, 1))->name, iw3_cs("Legacy")),
		"mixed file types require a batch tool to accept every item while legacy tools retain first-item behavior");
	iw3_installed_tools_free(&mixed_tools);

	iw3_array aliases;
	iw3_array_init(&aliases, sizeof(iw3_installed_tool));
	iw3_installed_tool al0 = make_installed_tool("JPEG alias", "C:\\Apps\\photo.exe", "{exe-path} {item-paths}", ".jpg",
	                                             IW3_ITEM_OTHER, false);
	iw3_installed_tool al1 = make_installed_tool("PNG alias", "C:\\Apps\\photo.exe", "{exe-path} {item-paths}", ".png",
	                                             IW3_ITEM_OTHER, false);
	(void)iw3_array_append(&aliases, dd_view_of((const uint8_t*)&al0, sizeof al0));
	(void)iw3_array_append(&aliases, dd_view_of((const uint8_t*)&al1, sizeof al1));
	iw3_array_clear(&matched);
	(void)iw3_tools_for_targets(&aliases, (iw3_tool_target_view){mixed_files, 2}, &matched);
	iw3_check(
		t, matched.count == 1,
		"declarations of the same executable and template combine their accepted file types without duplicate entries");
	iw3_installed_tools_free(&aliases);

	const iw3_tool_declaration bad_path = {.exe = iw3_cs("C:\\Apps\\run.exe"),
	                                       .invoke = iw3_cs("{exe-path} {item-path}")};
	const iw3_tool_declaration bad_other = {.exe = iw3_cs("run.exe"), .invoke = iw3_cs("other.exe {item-path}")};
	const iw3_tool_declaration bad_suffix = {.exe = iw3_cs("run.exe"),
	                                         .invoke = iw3_cs("{exe-path}suffix {item-path}")};
	const iw3_tool_declaration good_base = {.exe = iw3_cs("run"), .invoke = iw3_cs("{exe-path} {item-path}")};
	iw3_check(t,
	          !iw3_tools_declaration_usable(&bad_path) && !iw3_tools_declaration_usable(&bad_other) &&
	              !iw3_tools_declaration_usable(&bad_suffix) && iw3_tools_declaration_usable(&good_base),
	          "tools require discovered executable base names rather than paths or arbitrary commands");

	iw3_test_check_program_names(t);

	static const char* const invalid_docs[] = {"{\"tools\":{\"folders\":[\"C:\\\\Apps\"},\"apps\":[]}}",
	                                           "{\"tools\":{}} trailing",
	                                           "{\"tools\":{\"folders\":false}}",
	                                           "{\"tools\":{},\"unknown\":banana}",
	                                           "{\"tools\":{},\"unknown\":01}",
	                                           "{\"tools\":{},\"unknown\":1.}",
	                                           "{\"tools\":{},\"unknown\":1e+}",
	                                           "{\"tools\":{},\"unknown\":\"\\q\"}",
	                                           "{\"tools\":{},\"unknown\":\"\\u12\"}",
	                                           "{\"tools\":{},\"unknown\":\"\\ud800\"}",
	                                           "{\"tools\":{},\"unknown\":\"\\udc00\"}",
	                                           "{\"tools\":{},\"unknown\":\"raw\nnewline\"}",
	                                           "{\"tools\":{},\"unknown\":[1,]}"};
	for (size_t i = 0; i < sizeof invalid_docs / sizeof invalid_docs[0]; ++i)
	{
		iw3_tool_configuration_init(&cfg);
		iw3_tools_parse_configuration(iw3_cs(invalid_docs[i]), &cfg);
		iw3_check(t, !cfg.valid, "malformed JSON is rejected completely");
		iw3_tool_configuration_free(&cfg);
	}

	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(
		iw3_cs("{\"tools\":{},\"maps\":{\"ignored\":[-0.5e+2,true,false,null,\"\\ud83d\\ude00\"]}}"), &cfg);
	iw3_check(t, cfg.valid, "empty tools and well-formed ignored JSON values, including Unicode pairs, are accepted");
	iw3_tool_configuration_free(&cfg);

	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(
		iw3_cs(
			"{\"tools\":{\"apps\":[{\"exe\":12,\"invoke\":\"{exe-path}\"},{\"exe\":\"ok.exe\",\"invoke\":\"{exe-path}\"}]}}"),
		&cfg);
	iw3_check(t, cfg.valid && cfg.apps.count == 1,
	          "a malformed app declaration is omitted without hiding the other valid declarations");
	iw3_tool_configuration_free(&cfg);

	char deep[256];
	(void)iw3_text_copy(dd_slice_of((uint8_t*)deep, sizeof deep), iw3_cs("{\"tools\":{},\"unknown\":"));
	size_t dpos = strlen(deep);
	for (int i = 0; i < 32; ++i)
	{
		deep[dpos++] = '[';
	}
	memcpy(deep + dpos, "null", 4);
	dpos += 4;
	for (int i = 0; i < 32; ++i)
	{
		deep[dpos++] = ']';
	}
	deep[dpos++] = '}';
	deep[dpos] = '\0';
	iw3_tool_configuration_init(&cfg);
	iw3_tools_parse_configuration(iw3_cs(deep), &cfg);
	iw3_check(t, !cfg.valid, "ignored values obey the JSON depth bound");
	iw3_tool_configuration_free(&cfg);

	const size_t big_len = (size_t)256 * 1024 + 1;
	uint8_t* big_buf = (uint8_t*)dd_alloc(iw3_alloc(), big_len);
	if (big_buf != NULL)
	{
		memset(big_buf, ' ', big_len);
		iw3_tool_configuration_init(&cfg);
		iw3_tools_parse_configuration(dd_string_make(big_buf, big_len), &cfg);
		iw3_check(t, !cfg.valid, "the in-memory JSON reader enforces its document size bound");
		iw3_tool_configuration_free(&cfg);
		dd_free(iw3_alloc(), big_buf, big_len);
	}

	iw3_installed_tool dup = make_installed_tool("Both", "C:\\Apps\\both.exe", "{exe-path} {item-path}", ".jpg",
	                                             IW3_ITEM_IMAGE, true);
	(void)iw3_array_append(&installed, dd_view_of((const uint8_t*)&dup, sizeof dup));
	iw3_array_clear(&matched);
	(void)iw3_tools_for_target(&installed, jpg_target, &matched);
	iw3_check(t, matched.count == 3, "duplicate declarations of the same executable and command are listed once");
	iw3_array_free(&matched);
	iw3_installed_tools_free(&installed);

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("tools-test-fixture", dd_slice_of(root_buf, sizeof root_buf));
	const bool created = root.len != 0 && sys_dir_create(root, NULL) == DD_OK;
	iw3_check(t, created, "an isolated discovery fixture can be created");
	if (!created)
	{
		return;
	}

	tools_test_text* const text = dd_alloc(t->alloc, sizeof *text);
	iw3_check(t, text != NULL, "tool configuration text storage is available");
	if (text == NULL)
	{
		(void)remove_dir_all(root, NULL);
		return;
	}

	iw3_section(t, "diagnostics reach the run's log");
	{
		log_obs_ctx* const obs = &text->log;
		memset(obs, 0, sizeof *obs);
		iw3_set_log_observer(observe_log_line, obs);
		iw3_diagnostics_write(iw3_cs("first line\nUnicode \xc3\xa9 \xe4\xb8\xad\r\n"));
		iw3_set_log_observer(NULL, NULL);
		iw3_check(t,
		          obs->count == 2 && str_find(iw3_cs(obs->lines[0]), iw3_cs("first line")) != SIZE_MAX &&
		              str_find(iw3_cs(obs->lines[1]), iw3_cs("Unicode \xc3\xa9 \xe4\xb8\xad")) != SIZE_MAX &&
		              str_find(iw3_cs(obs->lines[1]), iw3_cs("\r")) == SIZE_MAX,
		          "each line of a diagnostic is a UTF-8 line of the run's log");
	}

	iw3_section(t, "tools discovery and configuration diagnostics");
	char b1[256], b2[256], b3[256], b4[256];
	const dd_string fourth = join_sub(root, "one/two/three/four", b1, sizeof b1);
	const dd_string fifth = join_sub(fourth, "five", b2, sizeof b2);
	(void)create_dir_all(fifth, NULL);
	uint8_t pf0[IW3_NAME_CAP], pf1[IW3_NAME_CAP], pf2[IW3_NAME_CAP];
	const dd_string paint_fx = iw3_test_program_fixture("PaInT.EXE", dd_slice_of(pf0, sizeof pf0));
	const dd_string hidden_fx = iw3_test_program_fixture("hidden.exe", dd_slice_of(pf1, sizeof pf1));
	const dd_string paint_lower = iw3_test_program_fixture("paint.exe", dd_slice_of(pf2, sizeof pf2));
	(void)write_cstr_file(join_sub(fourth, (const char*)paint_fx.p, b3, sizeof b3), "fixture");
	(void)write_cstr_file(join_sub(fifth, (const char*)hidden_fx.p, b3, sizeof b3), "fixture");

	iw3_tool_configuration discovery;
	iw3_tool_configuration_init(&discovery);
	discovery.valid = true;
	const dd_string root_interned = iw3_intern(root);
	(void)iw3_array_append(&discovery.folders, dd_view_of((const uint8_t*)&root_interned, sizeof root_interned));
	const iw3_tool_declaration disc_apps[4] = {{.exe = iw3_intern(iw3_cs("paint")),
	                                            .invoke = iw3_intern(iw3_cs("{exe-path} {item-path}")),
	                                            .extensions = iw3_intern(iw3_cs("jpg"))},
	                                           {.exe = iw3_intern(hidden_fx),
	                                            .invoke = iw3_intern(iw3_cs("{exe-path} {item-path}")),
	                                            .extensions = iw3_intern(iw3_cs("jpg"))},
	                                           {.exe = iw3_intern(iw3_cs("missing.exe")),
	                                            .invoke = iw3_intern(iw3_cs("{exe-path} {item-path}")),
	                                            .extensions = iw3_intern(iw3_cs("jpg"))},
	                                           {.exe = iw3_intern(iw3_cs("paint.exe")),
	                                            .invoke = iw3_intern(iw3_cs("undiscovered.exe {item-path}")),
	                                            .extensions = iw3_intern(iw3_cs("jpg"))}};
	(void)iw3_array_append(&discovery.apps, dd_view_of((const uint8_t*)disc_apps, sizeof disc_apps));

	iw3_array found;
	iw3_array_init(&found, sizeof(iw3_installed_tool));
	(void)iw3_tools_discover(&discovery, 4, &found, NULL, NULL, 0);
	iw3_check(
		t,
		found.count == 1 &&
			iw3_iequals(sys_path_file_name(((const iw3_installed_tool*)iw3_array_at(&found, 0))->executable),
	                    paint_lower),
		"discovery includes depth four, ignores depth five, and matches executable base names without regard to case");
	iw3_installed_tools_free(&found);

	iw3_array_init(&found, sizeof(iw3_installed_tool));
	(void)iw3_tools_discover(&discovery, 0, &found, NULL, NULL, 0);
	iw3_check(t, found.count == 0, "zero search depth examines only the configured root");
	iw3_installed_tools_free(&found);

	iw3_cancel closing = {0};
	const uint32_t closing_gen = iw3_cancel_begin(&closing);
	(void)iw3_cancel_begin(&closing); /* advance generation so closing_gen is cancelled */
	iw3_array closing_issues;
	iw3_array_init(&closing_issues, sizeof(dd_string));
	iw3_array_init(&found, sizeof(iw3_installed_tool));
	(void)iw3_tools_discover(&discovery, 4, &found, &closing_issues, &closing, closing_gen);
	iw3_check(t, found.count == 0 && closing_issues.count == 0,
	          "a stopped discovery finds nothing and reports no tool missing");
	iw3_installed_tools_free(&found);
	iw3_array_free(&closing_issues);

	const dd_string not_here = iw3_intern(join_sub(root, "not-here", b3, sizeof b3));
	(void)iw3_array_append(&discovery.folders, dd_view_of((const uint8_t*)&not_here, sizeof not_here));
	iw3_array lacking_issues;
	iw3_array_init(&lacking_issues, sizeof(dd_string));
	iw3_array_init(&found, sizeof(iw3_installed_tool));
	(void)iw3_tools_discover(&discovery, 4, &found, &lacking_issues, NULL, 0);
	iw3_check(t, found.count == 1 && lacking_issues.count == 0,
	          "a tool or search folder this computer lacks is not a configuration problem");
	iw3_installed_tools_free(&found);
	iw3_array_free(&lacking_issues);

	const dd_string rel = iw3_intern(iw3_cs("relative"));
	(void)iw3_array_append(&discovery.folders, dd_view_of((const uint8_t*)&rel, sizeof rel));
	iw3_array rel_issues;
	iw3_array_init(&rel_issues, sizeof(dd_string));
	iw3_array_init(&found, sizeof(iw3_installed_tool));
	(void)iw3_tools_discover(&discovery, 4, &found, &rel_issues, NULL, 0);
	iw3_check(t, rel_issues.count == 1, "a relative search folder is a configuration problem");
	iw3_installed_tools_free(&found);
	iw3_array_free(&rel_issues);
	iw3_tool_configuration_free(&discovery);

	(void)write_cstr_file(join_sub(root, "paint.exe", b3, sizeof b3), "fixture");
	size_t epos = 0;
	for (size_t i = 0; i < root.len && epos + 2 < sizeof text->escaped_root; ++i)
	{
		if (root.p[i] == '\\')
		{
			text->escaped_root[epos++] = '\\';
		}
		text->escaped_root[epos++] = (char)root.p[i];
	}
	text->escaped_root[epos] = '\0';

	const dd_string cfg_path = join_sub(root, "tools.json", b3, sizeof b3);
	(void)snprintf(
		text->json, sizeof text->json,
		"\xef\xbb\xbf{\"tools\":{\"folders\":[\"%s\"],\"apps\":[{\"exe\":\"paint.exe\",\"invoke\":\"{exe-path} "
		"{item-path}\",\"extensions\":\"jpg\",\"text\":\"\xc3\x89"
		"diteur\"}]}}",
		text->escaped_root);
	(void)write_cstr_file(cfg_path, text->json);

	iw3_tool_table table;
	iw3_tool_table_init(&table);
	iw3_tool_table_load(&table, cfg_path, NULL, 0);
	iw3_check(t,
	          table.installed.count == 1 &&
	              dd_string_eq(((const iw3_installed_tool*)iw3_array_at(&table.installed, 0))->name, iw3_cs("\xc3\x89"
	                                                                                                        "diteur")),
	          "UTF-8 tool names and a UTF-8 BOM are decoded losslessly");

	iw3_tool_table_load(&table, cfg_path, &closing, closing_gen);
	iw3_check(t, table.installed.count == 0, "a tool table loaded as the app closes stays empty");

	(void)snprintf(text->json, sizeof text->json,
	               "{\"tools\":{\"folders\":[\"%s\"],\"apps\":[{\"exe\":\"paint.exe\",\"invoke\":\"{exe-path} "
	               "{item-path}\",\"text\":\"Paint\"},{\"exe\":\"absent.exe\",\"invoke\":\"{exe-path} "
	               "{item-path}\",\"text\":\"Absent\"}]}}",
	               text->escaped_root);
	(void)write_cstr_file(cfg_path, text->json);
	iw3_tool_table_load(&table, cfg_path, NULL, 0);
	const dd_slice_u8 summary_buffer = dd_slice_of(text->summary, sizeof text->summary);
	const dd_string summary = iw3_tool_table_issue_summary(&table, summary_buffer);
	iw3_check(t,
	          table.issues.count == 0 && table.installed.count == 1 &&
	              str_find(summary, iw3_cs("Found:\nPaint: ")) != SIZE_MAX &&
	              str_find(summary, iw3_cs("Not found on this computer:\nAbsent")) != SIZE_MAX,
	          "a tool this computer lacks is listed as not found, not as a problem");

	(void)write_cstr_file(cfg_path, "{\"tools\":{},\"text\":\"\xc0\xaf\"}");
	iw3_tool_table_load(&table, cfg_path, NULL, 0);
	iw3_check(t, table.installed.count == 0, "invalid UTF-8 clears the table instead of guessing Latin-1");
	iw3_check(t, table.issues.count != 0, "invalid tool files retain a visible diagnostic");

	iw3_tool_table_load(&table, join_sub(root, "missing-tools.json", b4, sizeof b4), NULL, 0);
	const dd_string miss_sum = iw3_tool_table_issue_summary(&table, summary_buffer);
	iw3_check(t,
	          table.installed.count == 0 && table.issues.count != 0 &&
	              str_find(miss_sum, iw3_cs("missing-tools.json")) != SIZE_MAX,
	          "a missing tool file identifies the configuration path rather than failing silently");
	iw3_tool_table_free(&table);
	dd_free(t->alloc, text, sizeof *text);

	const dd_string reviewed_path = join_sub(root, "reviewed.jpg", b3, sizeof b3);
	const dd_string replacement_path = join_sub(root, "replacement.jpg", b4, sizeof b4);
	(void)write_cstr_file(reviewed_path, "same data");
	(void)write_cstr_file(replacement_path, "same data");
	const int64_t mod_time = path_mtime(reviewed_path);
	const bool time_ok = mod_time != 0 &&
	                     sys_path_set_times(replacement_path, SYS_TIME_UNSET, mod_time, SYS_TIME_UNSET, NULL) == DD_OK;
	if (!iw3_test_file_identities_known())
	{
		iw3_test_skip_without_identities(t, "Transfer destination snapshots");
		(void)remove_dir_all(root, NULL);
		return;
	}
	iw3_file_snapshot reviewed;
	const bool rev_ok = iw3_snapshot_file(reviewed_path, &reviewed);
	iw3_check(t, time_ok && rev_ok && iw3_matches_snapshot(reviewed_path, &reviewed),
	          "a transfer destination snapshot recognizes the unchanged reviewed file");
	iw3_check(t, rev_ok && !iw3_matches_snapshot(replacement_path, &reviewed),
	          "file identity distinguishes different destinations with identical data and timestamps");
	const bool replaced_ok = sys_path_delete(reviewed_path, NULL) == DD_OK &&
	                         sys_path_rename(replacement_path, reviewed_path, NULL) == DD_OK;
	iw3_check(t, replaced_ok && rev_ok && !iw3_matches_snapshot(reviewed_path, &reviewed),
	          "an externally replaced transfer destination no longer matches Review");

	const dd_string absent_path = join_sub(root, "not-reviewed.jpg", b4, sizeof b4);
	iw3_file_snapshot absent;
	const bool abs_ok = iw3_snapshot_file(absent_path, &absent);
	(void)write_cstr_file(absent_path, "created after review");
	iw3_check(t, abs_ok && !absent.exists && !iw3_matches_snapshot(absent_path, &absent),
	          "a destination created after Review is not granted overwrite permission");

	char b5[256];
	const dd_string transfer_source = join_sub(root, "transfer-source.jpg", b5, sizeof b5);
	(void)write_cstr_file(transfer_source, "source bytes");
	tools_commit_ctx tcc = {.reviewed_path = reviewed_path, .write_blocked = false};
	const dd_status refused_copy = iw3_copy_file_to(transfer_source, reviewed_path, true, tools_refuse_commit_and_write,
	                                                &tcc, NULL);
	if (iw3_test_held_files_are_exclusive())
	{
		iw3_check(t, refused_copy == DD_CANCELLED && tcc.write_blocked && file_text_equals(reviewed_path, "same data"),
		          "the pinned destination denies a concurrent writer and survives a refused commit");
	}
	else
	{
		iw3_check(t, refused_copy == DD_CANCELLED && !tcc.write_blocked,
		          "a refused commit leaves the destination to the writer the system let in");
	}

	const dd_string move_target = join_sub(root, "move-target.jpg", b4, sizeof b4);
	const dd_status refused_move = iw3_move_file_to(transfer_source, move_target, false, always_false_commit, NULL,
	                                                NULL);
	iw3_check(t, refused_move == DD_CANCELLED && path_exists_any(transfer_source) && !path_exists_any(move_target),
	          "a refused move commit neither removes the source nor creates an unreviewed target");

	(void)remove_dir_all(root, NULL);
}

/* ---- test_rename_staging ------------------------------------------------------------------------------------- */

static void init_rename_row(iw3_task_row* row, dd_string source, dd_string destination)
{
	memset(row, 0, sizeof *row);
	row->source = iw3_intern(source);
	row->destination = iw3_intern(destination);
	row->state = IW3_ROW_READY;
	iw3_array_init(&row->sidecars, sizeof(dd_string));
}

static void add_rename_row(dd_test* t, iw3_task_plan* plan, dd_string source, dd_string destination)
{
	iw3_task_row* const row = iw3_array_push(&plan->rows);
	iw3_check(t, row != NULL, "the rename plan can hold another row");
	if (row != NULL)
	{
		init_rename_row(row, source, destination);
	}
}

static bool path_in_plan(void* ctx, dd_string path)
{
	const iw3_task_plan* plan = (const iw3_task_plan*)ctx;
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (iw3_path_equal(r->source, path))
		{
			return true;
		}
	}
	return false;
}

typedef struct rename_act_ctx
{
	iw3_rename_staging* staging;
	const iw3_task_plan* plan;
} rename_act_ctx;

static void rename_act_fn(void* ctx, iw3_task_row* row)
{
	rename_act_ctx* rc = (rename_act_ctx*)ctx;
	iw3_rename_row(row, rc->staging, path_in_plan, (void*)(uintptr_t)rc->plan);
}

typedef struct live_rename_ctx
{
	dd_string root;
} live_rename_ctx;

static void live_rename_progress(void* ctx, size_t complete, size_t total)
{
	(void)total;
	live_rename_ctx* lc = (live_rename_ctx*)ctx;
	if (complete == 1)
	{
		char b[IW3_PATH_CAP];
		(void)write_cstr_file(join_sub(lc->root, "live2.xmp", b, sizeof b), "unreviewed metadata");
	}
}

static void test_rename_sidecar_names(dd_test* t)
{
	uint8_t sbuf[256], xbuf[256], jbuf[256], nbuf[256], e1buf[256], tbuf[256], e2buf[256];
	const dd_string sc_xmp = iw3_test_fixture_path("C:\\a\\photo.xmp", dd_slice_of(xbuf, sizeof xbuf));
	const dd_string src_jpg = iw3_test_fixture_path("C:\\a\\photo.jpg", dd_slice_of(jbuf, sizeof jbuf));
	const dd_string dst_jpg = iw3_test_fixture_path("C:\\a\\new.jpg", dd_slice_of(nbuf, sizeof nbuf));
	const dd_string exp_xmp = iw3_test_fixture_path("C:\\a\\new.xmp", dd_slice_of(e1buf, sizeof e1buf));
	const dd_string sc_thm = iw3_test_fixture_path("C:\\a\\photo.jpg.thm", dd_slice_of(tbuf, sizeof tbuf));
	const dd_string exp_thm = iw3_test_fixture_path("C:\\a\\new.jpg.thm", dd_slice_of(e2buf, sizeof e2buf));
	iw3_check(t,
	          dd_string_eq(iw3_rename_sidecar_destination(sc_xmp, src_jpg, dst_jpg, dd_slice_of(sbuf, sizeof sbuf)),
	                       exp_xmp),
	          "a stem sidecar follows the primary's new stem");
	iw3_check(t,
	          dd_string_eq(iw3_rename_sidecar_destination(sc_thm, src_jpg, dst_jpg, dd_slice_of(sbuf, sizeof sbuf)),
	                       exp_thm),
	          "a full-name sidecar keeps the primary's whole new name");

	/* 1020 characters of stem: the primary's name fits, its companions' names do not. */
	char long_spelled[1040] = "C:\\a\\";
	memset(long_spelled + 5, 'x', 1020);
	memcpy(long_spelled + 1025, ".jpg", 5);
	uint8_t lbuf[1100], wbuf[2048], tiny[10];
	const dd_string long_jpg = iw3_test_fixture_path(long_spelled, dd_slice_of(lbuf, sizeof lbuf));
	iw3_check(t,
	          iw3_rename_sidecar_destination(sc_thm, src_jpg, long_jpg, dd_slice_of(wbuf, sizeof wbuf)).len == 0 &&
	              iw3_rename_sidecar_destination(sc_xmp, src_jpg, long_jpg, dd_slice_of(wbuf, sizeof wbuf)).len == 0,
	          "a sidecar name too long to hold goes nowhere rather than to a name cut short");
	iw3_check(t, iw3_rename_sidecar_destination(sc_xmp, src_jpg, dst_jpg, dd_slice_of(tiny, sizeof tiny)).len == 0,
	          "a sidecar path too long for its buffer goes nowhere rather than to the working folder");
}

typedef struct rename_plan_probe
{
	const iw3_item_set* items;
	dd_string template_name;
	iw3_collision_policy policy;
	iw3_array* keep; /* iw3_rename_item: takes the plan when not NULL */
} rename_plan_probe;

/* Snapshots and plans the items as the Batch Rename worker does. */
static dd_status plan_item_renames(void* ctx)
{
	const rename_plan_probe* probe = (const rename_plan_probe*)ctx;
	iw3_array sources;
	iw3_array_init(&sources, sizeof(iw3_rename_source));
	iw3_array renames;
	iw3_array_init(&renames, sizeof(iw3_rename_item));
	dd_status st = iw3_snapshot_rename_sources(probe->items, &sources);
	if (st == DD_OK)
	{
		const iw3_rename_source_view view = {(const iw3_rename_source*)sources.p, sources.count};
		st = iw3_calc_item_renames_from_sources(view, probe->template_name, 1, probe->policy, &renames);
	}
	iw3_rename_sources_free(&sources);
	if (st == DD_OK && probe->keep != NULL)
	{
		*probe->keep = renames;
		return st;
	}
	iw3_rename_items_free(&renames);
	return st;
}

static bool rename_sidecar_named(const iw3_rename_item* rename, const char* name)
{
	for (size_t s = 0; s < rename->sidecars.count; s++)
	{
		const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&rename->sidecars, s);
		if (dd_string_eq(sys_path_file_name(sc->destination), iw3_cs(name)))
		{
			return true;
		}
	}
	return false;
}

/* Batch Rename's planner: a companion goes where its file goes or the file stays, and refused memory fails the plan. */
static void test_rename_planner(dd_test* t)
{
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-rename-plan", dd_slice_of(root_buf, sizeof root_buf));
	const bool owned = root.len != 0 && sys_dir_create(root, NULL) == DD_OK;
	iw3_check(t, owned, "the planner tests create an isolated owned folder");
	if (!owned)
	{
		return;
	}

	char b1[256];
	const char* const files[] = {"a.txt", "a.xmp", "a.txt.thm", "b.txt", "trip-2.txt"};
	for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
	{
		(void)write_cstr_file(join_sub(root, files[i], b1, sizeof b1), files[i]);
	}
	iw3_item_set items;
	iw3_item_set_init(&items);
	const char* const primaries[] = {"a.txt", "b.txt"};
	bool added = true;
	for (size_t i = 0; i < 2; i++)
	{
		iw3_item item;
		memset(&item, 0, sizeof item);
		item.path = iw3_intern(join_sub(root, primaries[i], b1, sizeof b1));
		item.name = iw3_intern(iw3_cs(primaries[i]));
		item.kind = IW3_ITEM_DOCUMENT;
		added = added && iw3_item_set_add(&items, &item) == DD_OK;
	}

	iw3_array plan;
	iw3_array_init(&plan, sizeof(iw3_rename_item));
	rename_plan_probe probe = {&items, iw3_cs("trip-#"), IW3_COLLISION_AUTO_RENAME, &plan};
	const bool planned = added && plan_item_renames(&probe) == DD_OK && plan.count == 2;
	const iw3_rename_item* a = planned ? (const iw3_rename_item*)iw3_array_at(&plan, 0) : NULL;
	const iw3_rename_item* b = planned ? (const iw3_rename_item*)iw3_array_at(&plan, 1) : NULL;
	iw3_check(t,
	          planned && a->valid && a->sidecars.count == 2 && rename_sidecar_named(a, "trip-1.xmp") &&
	              rename_sidecar_named(a, "trip-1.txt.thm"),
	          "the planner moves both companion conventions with their file");
	iw3_check(t,
	          planned && b->valid && b->renamed_to_avoid_collision &&
	              dd_string_eq(sys_path_file_name(b->destination), iw3_cs("trip-2 (2).txt")),
	          "the planner renames around a name already taken");
	iw3_rename_items_free(&plan);

	/* 1018 characters: the file's new name fits, its full-name companion's does not. */
	char long_template[1024];
	memset(long_template, 'n', 1016);
	memcpy(long_template + 1016, "-#", 3);
	iw3_array_init(&plan, sizeof(iw3_rename_item));
	probe.template_name = iw3_cs(long_template);
	probe.policy = IW3_COLLISION_BLOCK;
	const bool long_planned = added && plan_item_renames(&probe) == DD_OK && plan.count == 2;
	a = long_planned ? (const iw3_rename_item*)iw3_array_at(&plan, 0) : NULL;
	const iw3_rename_item_view long_view = {(const iw3_rename_item*)plan.p, plan.count};
	iw3_check(t, long_planned && !a->valid && !iw3_can_rename_items(long_view),
	          "a file whose companion's new name cannot be held is not renamed without it");
	iw3_rename_items_free(&plan);

	probe.template_name = iw3_cs("trip-#");
	probe.keep = NULL;
	iw3_check(t, added && fails_whole_on_each_refusal(t, plan_item_renames, &probe),
	          "refused memory fails a plan that renames around a taken name");
	probe.policy = IW3_COLLISION_SKIP;
	iw3_check(t, added && fails_whole_on_each_refusal(t, plan_item_renames, &probe),
	          "refused memory fails a plan that skips a taken name");

	iw3_item_set_free(&items);
	(void)remove_dir_all(root, NULL);
}

void iw3_test_rename_staging(dd_test* t)
{
	iw3_section(t, "rename staging");
	test_rename_sidecar_names(t);
	test_rename_planner(t);

	if (!iw3_test_file_identities_known())
	{
		iw3_test_skip_without_identities(t, "Rename staging");
		return;
	}
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-rename-tests", dd_slice_of(root_buf, sizeof root_buf));
	const bool owned = root.len != 0 && sys_dir_create(root, NULL) == DD_OK;
	iw3_check(t, owned, "Rename tests create an isolated owned folder");
	if (!owned)
	{
		return;
	}

	char b1[256], b2[256], b3[256], b4[256];
	char undo_buf[256];
	iw3_undo_history* const local_undo = iw3_undo_history_create(join_sub(root, "undo", undo_buf, sizeof undo_buf),
	                                                             NULL);
	iw3_undo_history* const prev_undo = iw3_undo_set_history(local_undo);

	iw3_task_plan* p_plan = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
	iw3_task_plan* p_aux = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
	if (p_plan == NULL || p_aux == NULL)
	{
		iw3_check(t, false, "rename tests can allocate their plans");
		if (p_aux != NULL) dd_free(t->alloc, p_aux, sizeof(iw3_task_plan));
		if (p_plan != NULL) dd_free(t->alloc, p_plan, sizeof(iw3_task_plan));
		(void)iw3_undo_set_history(prev_undo);
		iw3_undo_history_destroy(local_undo);
		(void)remove_dir_all(root, NULL);
		return;
	}

	/* Two-file name swap */
	(void)write_cstr_file(join_sub(root, "a.txt", b1, sizeof b1), "first");
	(void)write_cstr_file(join_sub(root, "b.txt", b2, sizeof b2), "second");
	{
		iw3_task_plan_init(p_plan);
		add_rename_row(t, p_plan, join_sub(root, "a.txt", b1, sizeof b1), join_sub(root, "b.txt", b2, sizeof b2));
		add_rename_row(t, p_plan, join_sub(root, "b.txt", b2, sizeof b2), join_sub(root, "a.txt", b1, sizeof b1));
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		rename_act_ctx act_ctx = {.staging = &staging, .plan = p_plan};
		const iw3_task_run_options opts = {.act = rename_act_fn, .act_ctx = &act_ctx};
		iw3_run_plan(p_plan, NULL, 0, &opts);
		iw3_check(t, iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 2, "a two-file name swap completes");
		iw3_check(t, iw3_rename_staging_pending(&staging) == 0, "nothing is left under a temporary name");
		iw3_rename_staging_free(&staging);
		iw3_task_plan_free(p_plan);
	}
	iw3_check(t,
	          file_text_equals(join_sub(root, "a.txt", b1, sizeof b1), "second") &&
	              file_text_equals(join_sub(root, "b.txt", b2, sizeof b2), "first"),
	          "a swap exchanges the two files rather than destroying one");

	/* Three-file cycle */
	(void)write_cstr_file(join_sub(root, "c1.txt", b1, sizeof b1), "one");
	(void)write_cstr_file(join_sub(root, "c2.txt", b2, sizeof b2), "two");
	(void)write_cstr_file(join_sub(root, "c3.txt", b3, sizeof b3), "three");
	{
		iw3_task_plan_init(p_plan);
		add_rename_row(t, p_plan, join_sub(root, "c1.txt", b1, sizeof b1), join_sub(root, "c2.txt", b2, sizeof b2));
		add_rename_row(t, p_plan, join_sub(root, "c2.txt", b2, sizeof b2), join_sub(root, "c3.txt", b3, sizeof b3));
		add_rename_row(t, p_plan, join_sub(root, "c3.txt", b3, sizeof b3), join_sub(root, "c1.txt", b1, sizeof b1));
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		rename_act_ctx act_ctx = {.staging = &staging, .plan = p_plan};
		const iw3_task_run_options opts = {.act = rename_act_fn, .act_ctx = &act_ctx};
		iw3_run_plan(p_plan, NULL, 0, &opts);
		iw3_check(t, iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 3, "a three-file cycle completes");
		iw3_rename_staging_free(&staging);
		iw3_task_plan_free(p_plan);
	}
	iw3_check(t,
	          file_text_equals(join_sub(root, "c2.txt", b1, sizeof b1), "one") &&
	              file_text_equals(join_sub(root, "c3.txt", b2, sizeof b2), "two") &&
	              file_text_equals(join_sub(root, "c1.txt", b3, sizeof b3), "three"),
	          "every file in a cycle ends up with the right contents");

	/* Sidecars move with primary */
	iw3_task_row direct_row;
	const dd_string photo_p = join_sub(root, "photo.jpg", b1, sizeof b1);
	(void)write_cstr_file(photo_p, "pixels");
	(void)write_cstr_file(join_sub(root, "photo.xmp", b2, sizeof b2), "metadata");
	(void)write_cstr_file(join_sub(root, "photo.jpg.thm", b3, sizeof b3), "thumb");
	{
		init_rename_row(&direct_row, photo_p, join_sub(root, "holiday.jpg", b4, sizeof b4));
		const dd_status found = iw3_sidecar_paths(photo_p, &direct_row.sidecars);
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		iw3_rename_row(&direct_row, &staging, NULL, NULL);
		iw3_check(t, found == DD_OK && direct_row.sidecars.count == 2, "both companion conventions are collected");
		iw3_rename_staging_free(&staging);
		iw3_array_free(&direct_row.sidecars);
	}
	iw3_check(t,
	          path_exists_any(join_sub(root, "holiday.jpg", b1, sizeof b1)) &&
	              path_exists_any(join_sub(root, "holiday.xmp", b2, sizeof b2)) &&
	              path_exists_any(join_sub(root, "holiday.jpg.thm", b3, sizeof b3)) &&
	              !path_exists_any(join_sub(root, "photo.jpg", b4, sizeof b4)),
	          "sidecars are renamed with their primary");

	/* Occupied destination outside plan is skipped */
	const dd_string src_p = join_sub(root, "src.txt", b1, sizeof b1);
	const dd_string taken_p = join_sub(root, "taken.txt", b2, sizeof b2);
	(void)write_cstr_file(src_p, "source");
	(void)write_cstr_file(taken_p, "existing");
	{
		init_rename_row(&direct_row, src_p, taken_p);
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		iw3_rename_row(&direct_row, &staging, NULL, NULL);
		iw3_check(t, direct_row.state == IW3_ROW_SKIPPED,
		          "an occupied destination outside the plan is skipped, not overwritten");
		iw3_rename_staging_free(&staging);
		iw3_array_free(&direct_row.sidecars);
	}
	iw3_check(t, file_text_equals(taken_p, "existing") && path_exists_any(src_p),
	          "a skipped row leaves both files exactly where they were");

	/* Staging restores on free */
	const dd_string parked_p = join_sub(root, "parked.txt", b1, sizeof b1);
	(void)write_cstr_file(parked_p, "parked");
	{
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		iw3_check(t, iw3_rename_staging_stage(&staging, parked_p) && iw3_rename_staging_pending(&staging) == 1,
		          "staging moves a file to a temporary name");
		iw3_check(t, !path_exists_any(parked_p), "the original name is free while the file is staged");
		iw3_rename_staging_free(&staging);
	}
	iw3_check(t, path_exists_any(parked_p) && file_text_equals(parked_p, "parked"),
	          "a file left staged is restored by the destructor, not only on success");

	iw3_section(t, "Batch Rename copies and sidecars");
	const dd_string r2_p = join_sub(root, "r2.jpg", b1, sizeof b1);
	const dd_string r1_p = join_sub(root, "r1.jpg", b2, sizeof b2);
	(void)write_cstr_file(r2_p, "two");
	(void)write_cstr_file(r1_p, "one");
	(void)write_cstr_file(join_sub(root, "r2.xmp", b3, sizeof b3), "two metadata");
	(void)write_cstr_file(join_sub(root, "r1.xmp", b4, sizeof b4), "one metadata");
	const dd_string r_pair[2] = {r2_p, r1_p};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){r_pair, 2}, iw3_cs("r#"), 1, IW3_COLLISION_BLOCK, p_plan);
	iw3_check(t,
	          !iw3_task_plan_can_run(p_plan) && p_plan->rows.count == 2 && p_plan->collisions == 2 &&
	              file_text_equals(r1_p, "one") &&
	              file_text_equals(join_sub(root, "r2.xmp", b3, sizeof b3), "two metadata"),
	          "an apparent name exchange is treated as two collisions without touching the originals");
	iw3_task_plan_free(p_plan);

	char keep_buf[256];
	const dd_string keep_p = join_sub(root, "keep.txt", keep_buf, sizeof keep_buf);
	(void)write_cstr_file(keep_p, "keep");
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){&keep_p, 1}, iw3_cs("{name}"), 1, IW3_COLLISION_BLOCK, p_plan);
	const iw3_task_row* no_op_r = (const iw3_task_row*)iw3_array_at(&p_plan->rows, 0);
	iw3_check(t,
	          !iw3_task_plan_can_run(p_plan) && no_op_r->state == IW3_ROW_SKIPPED &&
	              dd_string_eq(no_op_r->source, no_op_r->destination),
	          "an all-no-op review has no writing row or direction arrow");
	iw3_task_plan_free(p_plan);

	const dd_string case_p = join_sub(root, "case.txt", b1, sizeof b1);
	(void)write_cstr_file(case_p, "case");
	iw3_task_plan_init(p_plan);
	iw3_rename_direct_plan(case_p, iw3_cs("CASE.txt"), p_plan);
	iw3_task_run_options ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	uint8_t sum_buf[256];
	const dd_string case_sum = iw3_summarize_results(p_plan, dd_slice_of(sum_buf, sizeof sum_buf));
	char case_msg[320];
	(void)snprintf(case_msg, sizeof case_msg, "case-only rename commits: %.*s", (int)case_sum.len,
	               (const char*)case_sum.p);
	iw3_check(t, iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 1 && dir_has_exact_name(root, "CASE.txt"), case_msg);
	iw3_task_plan_free(p_plan);

	const dd_string dotted_dir = join_sub(root, "folder.with.dots", b1, sizeof b1);
	(void)sys_dir_create(dotted_dir, NULL);
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){&dotted_dir, 1}, iw3_cs("{name}"), 1, IW3_COLLISION_BLOCK, p_plan);
	iw3_check(t,
	          !iw3_task_plan_can_run(p_plan) &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->state == IW3_ROW_BLOCKED,
	          "Batch Rename does not operate on folder trees");
	iw3_task_plan_free(p_plan);

	iw3_task_plan_init(p_plan);
	iw3_rename_direct_plan(dotted_dir, iw3_cs("new-folder"), p_plan);
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t,
	          iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 1 &&
	              path_exists_any(join_sub(root, "new-folder", b2, sizeof b2)),
	          "renaming a dotted folder does not append a spurious extension");
	iw3_task_plan_free(p_plan);

	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){&keep_p, 1}, iw3_cs("bad:name"), 1, IW3_COLLISION_BLOCK, p_plan);
	iw3_check(t, !iw3_task_plan_can_run(p_plan), "invalid generated names block the reviewed plan");
	iw3_task_plan_free(p_plan);

	const dd_string other_p = join_sub(root, "other.txt", b2, sizeof b2);
	(void)write_cstr_file(other_p, "other");
	const dd_string keep_other[2] = {keep_p, other_p};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){keep_other, 2}, iw3_cs("same"), 1, IW3_COLLISION_BLOCK, p_plan);
	iw3_check(t, !iw3_task_plan_can_run(p_plan), "two primary destinations cannot claim one name");
	iw3_task_plan_free(p_plan);

	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){keep_other, 2}, iw3_cs("same"), 1, IW3_COLLISION_AUTO_RENAME, p_plan);
	iw3_check(t,
	          iw3_task_plan_can_run(p_plan) &&
	              !iw3_path_equal(((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->destination,
	                              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 1))->destination),
	          "Auto-rename resolves duplicate destinations inside the plan");
	iw3_task_plan_free(p_plan);

	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){keep_other, 2}, iw3_cs("keep"), 1, IW3_COLLISION_REPLACE, p_plan);
	iw3_check(t, !iw3_task_plan_can_run(p_plan), "Replace cannot consume a selected original held by a no-op row");
	iw3_task_plan_free(p_plan);

	const dd_string ch1 = join_sub(root, "chain1.txt", b1, sizeof b1);
	const dd_string ch2 = join_sub(root, "chain2.txt", b2, sizeof b2);
	(void)write_cstr_file(ch1, "one");
	(void)write_cstr_file(ch2, "two");
	(void)write_cstr_file(join_sub(root, "chain3.txt", b3, sizeof b3), "three");
	const dd_string chain_pair[2] = {ch1, ch2};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){chain_pair, 2}, iw3_cs("chain#"), 2, IW3_COLLISION_SKIP, p_plan);
	iw3_check(t, !iw3_task_plan_can_run(p_plan) && iw3_task_plan_count(p_plan, IW3_ROW_SKIPPED) == 2,
	          "a skipped dependency is not advertised as a source that a preceding row can vacate");
	iw3_task_plan_free(p_plan);

	const dd_string sh_jpg = join_sub(root, "shared.jpg", b1, sizeof b1);
	const dd_string sh_png = join_sub(root, "shared.png", b2, sizeof b2);
	const dd_string sh_jxmp = join_sub(root, "shared.jpg.xmp", b4, sizeof b4);
	(void)write_cstr_file(sh_jpg, "jpeg");
	(void)write_cstr_file(sh_png, "png");
	(void)write_cstr_file(join_sub(root, "shared.xmp", b3, sizeof b3), "shared metadata");
	(void)write_cstr_file(sh_jxmp, "JPEG metadata");
	iw3_array sh_sc1, sh_sc2;
	iw3_array_init(&sh_sc1, sizeof(dd_string));
	iw3_array_init(&sh_sc2, sizeof(dd_string));
	const bool sh_found = iw3_sidecar_paths(sh_jpg, &sh_sc1) == DD_OK && iw3_sidecar_paths(sh_png, &sh_sc2) == DD_OK;
	iw3_check(t,
	          sh_found && sh_sc1.count == 1 && iw3_path_equal(*(const dd_string*)iw3_array_at(&sh_sc1, 0), sh_jxmp) &&
	              sh_sc2.count == 0,
	          "an ambiguous stem sidecar is left alone while a file-qualified companion is used");
	iw3_array_free(&sh_sc1);
	iw3_array_free(&sh_sc2);

	const dd_string comp_jpg = join_sub(root, "companion.jpg", b1, sizeof b1);
	const dd_string comp_xmp = join_sub(root, "companion.xmp", b2, sizeof b2);
	const dd_string next_xmp = join_sub(root, "next.xmp", b3, sizeof b3);
	(void)write_cstr_file(comp_jpg, "primary");
	(void)write_cstr_file(comp_xmp, "source metadata");
	(void)write_cstr_file(next_xmp, "destination metadata");
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){&comp_jpg, 1}, iw3_cs("next"), 1, IW3_COLLISION_BLOCK, p_plan);
	iw3_check(t, !iw3_task_plan_can_run(p_plan), "a sidecar-only collision blocks Rename before any primary is moved");
	iw3_task_plan_free(p_plan);

	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){&comp_jpg, 1}, iw3_cs("next"), 1, IW3_COLLISION_AUTO_RENAME, p_plan);
	iw3_check(t,
	          iw3_task_plan_can_run(p_plan) &&
	              !dd_string_eq(sys_path_file_name(((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->destination),
	                            iw3_cs("next.jpg")),
	          "Auto-rename chooses a name free for the entire companion bundle");

	iw3_task_plan_init(p_aux);
	iw3_rename_analyze((dd_view_string){&comp_jpg, 1}, iw3_cs("next"), 1, IW3_COLLISION_REPLACE, p_aux);
	iw3_check(t, !iw3_task_plan_can_run(p_aux) && !((const iw3_task_row*)iw3_array_at(&p_aux->rows, 0))->replace,
	          "the retired Replace policy cannot overwrite a companion");
	iw3_task_plan_free(p_aux);

	iw3_task_plan_init(p_aux);
	(void)iw3_task_plan_copy(p_aux, p_plan);
	((iw3_task_row*)iw3_array_at(&p_aux->rows, 0))->replace = true;
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_aux, NULL, 0, &ropts);
	iw3_check(t, iw3_task_plan_count(p_aux, IW3_ROW_FAILED) == 1 && file_text_equals(next_xmp, "destination metadata"),
	          "the copy runner refuses a forged replacement flag");
	iw3_task_plan_free(p_aux);

	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t,
	          iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 1 &&
	              file_text_equals(join_sub(root, "next (2).jpg", b4, sizeof b4), "primary") &&
	              file_text_equals(join_sub(root, "next (2).xmp", b4, sizeof b4), "source metadata") &&
	              file_text_equals(next_xmp, "destination metadata") && file_text_equals(comp_jpg, "primary") &&
	              file_text_equals(comp_xmp, "source metadata"),
	          "a renamed bundle is copied without touching the original or the occupied companion");
	iw3_task_plan_free(p_plan);

	const dd_string st1 = join_sub(root, "stale1.jpg", b1, sizeof b1);
	const dd_string st2 = join_sub(root, "stale2.jpg", b2, sizeof b2);
	(void)write_cstr_file(st1, "first");
	(void)write_cstr_file(st2, "second");
	const dd_string st_pair[2] = {st1, st2};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){st_pair, 2}, iw3_cs("fresh-#"), 1, IW3_COLLISION_BLOCK, p_plan);
	(void)write_cstr_file(join_sub(root, "stale2.xmp", b3, sizeof b3), "a new companion");
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	const dd_string st_sum = iw3_summarize_results(p_plan, dd_slice_of(sum_buf, sizeof sum_buf));
	char st_msg[320];
	(void)snprintf(st_msg, sizeof st_msg, "a changed companion refuses its row only: %.*s", (int)st_sum.len,
	               (const char*)st_sum.p);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->state == IW3_ROW_SUCCESS &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 1))->state == IW3_ROW_FAILED &&
	              file_text_equals(st1, "first") &&
	              file_text_equals(join_sub(root, "fresh-1.jpg", b3, sizeof b3), "first"),
	          st_msg);
	iw3_task_plan_free(p_plan);

	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){st_pair, 2}, iw3_cs("changed-#"), 1, IW3_COLLISION_BLOCK, p_plan);
	(void)write_cstr_file(st2, "different source contents");
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->state == IW3_ROW_SUCCESS &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 1))->state == IW3_ROW_FAILED &&
	              file_text_equals(st1, "first"),
	          "an earlier independent row is copied but a changed later source is refused");
	iw3_task_plan_free(p_plan);

	const dd_string id_p = join_sub(root, "identity.txt", b1, sizeof b1);
	(void)write_cstr_file(id_p, "same");
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){&id_p, 1}, iw3_cs("identity-new"), 1, IW3_COLLISION_BLOCK, p_plan);
	const int64_t id_ts = path_mtime(id_p);
	(void)sys_path_rename(id_p, join_sub(root, "identity-old.txt", b2, sizeof b2), NULL);
	(void)write_cstr_file(id_p, "same");
	(void)sys_path_set_times(id_p, SYS_TIME_UNSET, id_ts, SYS_TIME_UNSET, NULL);
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t, iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 0 && file_text_equals(id_p, "same"),
	          "a substituted file is stale even when its size and modification time are unchanged");
	iw3_task_plan_free(p_plan);

	const dd_string arr1 = join_sub(root, "arrival1.txt", b1, sizeof b1);
	const dd_string arr2 = join_sub(root, "arrival2.txt", b2, sizeof b2);
	(void)write_cstr_file(arr1, "first");
	(void)write_cstr_file(arr2, "second");
	const dd_string arr_pair[2] = {arr1, arr2};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){arr_pair, 2}, iw3_cs("arrival-new-#"), 1, IW3_COLLISION_BLOCK, p_plan);
	(void)write_cstr_file(join_sub(root, "arrival-new-1.txt", b3, sizeof b3), "arrived");
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->state == IW3_ROW_SKIPPED &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 1))->state == IW3_ROW_SUCCESS &&
	              file_text_equals(join_sub(root, "arrival-new-1.txt", b3, sizeof b3), "arrived") &&
	              file_text_equals(join_sub(root, "arrival-new-2.txt", b4, sizeof b4), "second"),
	          "a primary destination appearing after Review skips only that row and independent renames continue");
	iw3_task_plan_free(p_plan);

	const dd_string sa1 = join_sub(root, "sidecar-arrival1.jpg", b1, sizeof b1);
	const dd_string sa2 = join_sub(root, "sidecar-arrival2.jpg", b2, sizeof b2);
	(void)write_cstr_file(sa1, "first");
	(void)write_cstr_file(join_sub(root, "sidecar-arrival1.xmp", b3, sizeof b3), "first metadata");
	(void)write_cstr_file(sa2, "second");
	const dd_string sa_pair[2] = {sa1, sa2};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){sa_pair, 2}, iw3_cs("sidecar-new-#"), 1, IW3_COLLISION_BLOCK, p_plan);
	(void)write_cstr_file(join_sub(root, "sidecar-new-1.xmp", b3, sizeof b3), "arrived metadata");
	ropts = iw3_rename_run_options(p_plan);
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->state == IW3_ROW_FAILED &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 1))->state == IW3_ROW_SUCCESS &&
	              file_text_equals(sa1, "first") &&
	              file_text_equals(join_sub(root, "sidecar-new-1.xmp", b3, sizeof b3), "arrived metadata") &&
	              file_text_equals(join_sub(root, "sidecar-new-2.jpg", b4, sizeof b4), "second"),
	          "a sidecar destination appearing after Review fails only that row and independent renames continue");
	iw3_task_plan_free(p_plan);

	const dd_string l1 = join_sub(root, "live1.jpg", b1, sizeof b1);
	const dd_string l2 = join_sub(root, "live2.jpg", b2, sizeof b2);
	const dd_string l3 = join_sub(root, "live3.jpg", b3, sizeof b3);
	(void)write_cstr_file(l1, "one");
	(void)write_cstr_file(l2, "two");
	(void)write_cstr_file(l3, "three");
	const dd_string live_arr[3] = {l1, l2, l3};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){live_arr, 3}, iw3_cs("live-new-#"), 1, IW3_COLLISION_BLOCK, p_plan);
	live_rename_ctx lctx = {.root = root};
	ropts = iw3_rename_run_options(p_plan);
	ropts.progress = live_rename_progress;
	ropts.progress_ctx = &lctx;
	iw3_run_plan(p_plan, NULL, 0, &ropts);
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 0))->state == IW3_ROW_SUCCESS &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 1))->state == IW3_ROW_FAILED &&
	              ((const iw3_task_row*)iw3_array_at(&p_plan->rows, 2))->state == IW3_ROW_SUCCESS &&
	              file_text_equals(l2, "two") &&
	              file_text_equals(join_sub(root, "live2.xmp", b4, sizeof b4), "unreviewed metadata"),
	          "a new companion between rows refuses only its row and independent later rows still run");
	iw3_task_plan_free(p_plan);

	const dd_string fail_jpg = join_sub(root, "failure.jpg", b1, sizeof b1);
	const dd_string fail_xmp = join_sub(root, "failure.xmp", b2, sizeof b2);
	(void)write_cstr_file(fail_jpg, "pixels");
	(void)write_cstr_file(fail_xmp, "metadata");
	init_rename_row(&direct_row, fail_jpg, join_sub(root, "failed-out.jpg", b3, sizeof b3));
	const dd_string sc_miss[2] = {iw3_intern(fail_xmp), iw3_intern(join_sub(root, "failure.jpg.thm", b4, sizeof b4))};
	(void)iw3_array_append(&direct_row.sidecars, dd_view_of((const uint8_t*)sc_miss, sizeof sc_miss));
	{
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		iw3_rename_row(&direct_row, &staging, NULL, NULL);
		iw3_check(t,
		          direct_row.state == IW3_ROW_FAILED && file_text_equals(fail_jpg, "pixels") &&
		              file_text_equals(fail_xmp, "metadata") &&
		              !path_exists_any(join_sub(root, "failed-out.jpg", b3, sizeof b3)) &&
		              !path_exists_any(join_sub(root, "failed-out.xmp", b4, sizeof b4)),
		          "a late companion failure restores already-moved companions and primary");
		iw3_rename_staging_free(&staging);
		iw3_array_free(&direct_row.sidecars);
	}

	const dd_string c2 = join_sub(root, "cancel2.txt", b1, sizeof b1);
	const dd_string c1 = join_sub(root, "cancel1.txt", b2, sizeof b2);
	(void)write_cstr_file(c2, "two");
	(void)write_cstr_file(c1, "one");
	const dd_string cancel_pair[2] = {c2, c1};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){cancel_pair, 2}, iw3_cs("cancel#"), 1, IW3_COLLISION_AUTO_RENAME, p_plan);
	iw3_cancel stop = {0};
	uint32_t stop_gen = iw3_cancel_begin(&stop);
	ropts = iw3_rename_run_options(p_plan);
	ropts.progress = convert_stop_progress;
	ropts.progress_ctx = &stop;
	iw3_run_plan(p_plan, &stop, stop_gen, &ropts);
	iw3_check(t,
	          iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 1 && iw3_task_plan_count(p_plan, IW3_ROW_NOT_RUN) == 1 &&
	              file_text_equals(c1, "one") &&
	              file_text_equals(join_sub(root, "cancel1 (2).txt", b3, sizeof b3), "two") &&
	              file_text_equals(c2, "two"),
	          "cancellation leaves the completed copy, without moving either original");
	iw3_task_plan_free(p_plan);

	const dd_string bu2 = join_sub(root, "bundle2.jpg", b1, sizeof b1);
	const dd_string bu1 = join_sub(root, "bundle1.jpg", b2, sizeof b2);
	(void)write_cstr_file(bu2, "two");
	(void)write_cstr_file(bu1, "one");
	(void)write_cstr_file(join_sub(root, "bundle1.xmp", b3, sizeof b3), "one metadata");
	(void)write_cstr_file(join_sub(root, "bundle1 (2).jpg", b4, sizeof b4), "unrelated");
	const dd_string bu_pair[2] = {bu2, bu1};
	iw3_task_plan_init(p_plan);
	iw3_rename_analyze((dd_view_string){bu_pair, 2}, iw3_cs("bundle#"), 1, IW3_COLLISION_AUTO_RENAME, p_plan);
	stop_gen = iw3_cancel_begin(&stop);
	ropts = iw3_rename_run_options(p_plan);
	ropts.progress = convert_stop_progress;
	ropts.progress_ctx = &stop;
	iw3_run_plan(p_plan, &stop, stop_gen, &ropts);
	iw3_check(t,
	          iw3_task_plan_count(p_plan, IW3_ROW_SUCCESS) == 1 && file_text_equals(bu1, "one") &&
	              file_text_equals(join_sub(root, "bundle1 (2).jpg", b4, sizeof b4), "unrelated") &&
	              file_text_equals(join_sub(root, "bundle1 (3).jpg", b4, sizeof b4), "two") &&
	              file_text_equals(join_sub(root, "bundle1.xmp", b3, sizeof b3), "one metadata") &&
	              !path_exists_any(join_sub(root, "bundle2 (2).xmp", b4, sizeof b4)),
	          "cancellation keeps the original bundle untouched and leaves the completed independent copy");
	iw3_task_plan_free(p_plan);
	dd_free(t->alloc, p_aux, sizeof(iw3_task_plan));
	dd_free(t->alloc, p_plan, sizeof(iw3_task_plan));

	const dd_string guard_p = join_sub(root, "guard.txt", b1, sizeof b1);
	(void)write_cstr_file(guard_p, "guarded original");
	{
		iw3_rename_staging staging;
		iw3_rename_staging_init(&staging);
		iw3_check(t, iw3_rename_staging_stage(&staging, guard_p), "the recovery fixture is staged");
		(void)write_cstr_file(guard_p, "new arrival");
		iw3_array recovered;
		iw3_array_init(&recovered, sizeof(iw3_rename_recovery_result));
		iw3_rename_staging_restore(&staging, &recovered);
		iw3_check(t,
		          recovered.count == 1 && !((const iw3_rename_recovery_result*)iw3_array_at(&recovered, 0))->failed &&
		              iw3_rename_staging_pending(&staging) == 0 && file_text_equals(guard_p, "new arrival") &&
		              file_text_equals(join_sub(root, "guard (2).txt", b2, sizeof b2), "guarded original"),
		          "bounded restoration never overwrites an unrelated arrival");
		iw3_array_free(&recovered);
		iw3_rename_staging_free(&staging);
	}

	(void)iw3_undo_set_history(prev_undo);
	iw3_undo_history_destroy(local_undo);
	(void)remove_dir_all(root, NULL);
}

/* ---- test_image_edits ---------------------------------------------------------------------------------------- */

void iw3_test_image_edits(dd_test* t)
{
	iw3_section(t, "edits::ImageEdits geometry");
	const ld_size source = {400, 300};
	iw3_image_edits value;
	iw3_image_edits_init(&value);
	iw3_check(t, iw3_image_edits_is_empty(&value) && !iw3_image_edits_is_irreversible(&value),
	          "a default stack is the identity and needs no backup");
	const ld_size sz0 = iw3_transformed_size(source, &value);
	iw3_check(t, sz0.width == source.width && sz0.height == source.height, "no rotation keeps the frame it was given");
	value.rotation = 1;
	const ld_size sz1 = iw3_transformed_size(source, &value);
	iw3_check(t, sz1.width == 300 && sz1.height == 400, "a quarter turn swaps the sides");
	value.rotation = 2;
	const ld_size sz2 = iw3_transformed_size(source, &value);
	iw3_check(t, sz2.width == source.width && sz2.height == source.height, "a half turn keeps the sides");
	value.rotation = 3;
	const ld_size sz3 = iw3_transformed_size(source, &value);
	iw3_check(t, sz3.width == 300 && sz3.height == 400, "three quarter turns swap the sides");
	value.rotation = 4;
	const ld_size sz4 = iw3_transformed_size(source, &value);
	iw3_check(t, sz4.width == source.width && sz4.height == source.height && !iw3_image_edits_has_rotation(&value),
	          "four quarter turns are the identity");

	iw3_image_edits_init(&value);
	value.perspective_horizontal = 20;
	iw3_check(t, iw3_image_edits_has_geometry(&value) && !iw3_image_edits_is_empty(&value),
	          "a perspective slider belongs to the edit geometry");
	iw3_image_edits_reset_geometry(&value);
	iw3_check(t, iw3_image_edits_is_empty(&value), "reset geometry clears a perspective slider");

	iw3_image_edits_init(&value);
	ld_rect bounds = iw3_crop_bounds(source, &value);
	iw3_check(t, bounds.left == 0 && bounds.top == 0 && bounds.right == 400 && bounds.bottom == 300,
	          "an unstraightened photo crops to its whole frame");
	static const int32_t tenths_list[] = {-100, -55, -1, 1, 37, 100};
	for (size_t i = 0; i < sizeof tenths_list / sizeof tenths_list[0]; ++i)
	{
		value.straighten = tenths_list[i];
		bounds = iw3_crop_bounds(source, &value);
		iw3_check(t,
		          bounds.right > bounds.left && bounds.bottom > bounds.top && bounds.left >= 0 && bounds.top >= 0 &&
		              bounds.right <= 400 && bounds.bottom <= 300,
		          "a straightened crop stays inside the picture at every angle");
	}
	value.straighten = 100;
	const ld_rect tilted = iw3_crop_bounds(source, &value);
	iw3_check(t, (tilted.right - tilted.left) < 400 && (tilted.bottom - tilted.top) < 300,
	          "straightening shrinks the usable rectangle");
	const int32_t dx = tilted.left + tilted.right - 400;
	const int32_t dy = tilted.top + tilted.bottom - 300;
	iw3_check(t, (dx < 0 ? -dx : dx) <= 1 && (dy < 0 ? -dy : dy) <= 1,
	          "the usable rectangle stays centred in the frame");

	iw3_image_edits_init(&value);
	value.crop = (ld_rect){10, 10, 1010, 1010};
	const ld_rect clamped = iw3_effective_crop(source, &value);
	iw3_check(t, (clamped.right - clamped.left) == 400 && (clamped.bottom - clamped.top) == 300,
	          "a crop larger than the picture is pulled back inside it");

	static const ld_size test_sizes[4] = {{400, 300}, {301, 400}, {17, 129}, {4, 3}};
	bool corners_inside = true;
	for (size_t si = 0; si < 4; ++si)
	{
		const ld_size sz = test_sizes[si];
		for (size_t ai = 0; ai < sizeof tenths_list / sizeof tenths_list[0]; ++ai)
		{
			const int32_t angle = tenths_list[ai];
			for (int32_t turn = 0; turn < 4; ++turn)
			{
				iw3_image_edits geometry;
				iw3_image_edits_init(&geometry);
				geometry.straighten = angle;
				geometry.rotation = turn;
				const ld_size frame = iw3_transformed_size(sz, &geometry);
				const ld_rect crop = iw3_crop_bounds(sz, &geometry);
				const double cx = (frame.width - 1) * 0.5;
				const double cy = (frame.height - 1) * 0.5;
				const double radians = angle * 0.1 * 3.14159265358979323846 / 180.0;
				const int32_t ys[2] = {crop.top, crop.bottom - 1};
				const int32_t xs[2] = {crop.left, crop.right - 1};
				for (int yi = 0; yi < 2; ++yi)
				{
					for (int xi = 0; xi < 2; ++xi)
					{
						const int32_t y = ys[yi];
						const int32_t x = xs[xi];
						const double sx = cx + (x - cx) * cos(radians) + (y - cy) * sin(radians);
						const double sy = cy - (x - cx) * sin(radians) + (y - cy) * cos(radians);
						corners_inside = corners_inside && crop.right > crop.left && crop.bottom > crop.top &&
						                 sx >= -1e-8 && sy >= -1e-8 && sx <= frame.width - 1 + 1e-8 &&
						                 sy <= frame.height - 1 + 1e-8;
					}
				}
			}
		}
	}
	iw3_check(t, corners_inside,
	          "every crop corner inverse-maps between real pixel centres, including narrow and odd frames");

	iw3_image* preview_img = iw3_image_create(DD_PIXEL_BGRA8, 400, 300);
	if (preview_img != NULL)
	{
		uint32_t* px = (uint32_t*)preview_img->pixels.pixels;
		for (size_t i = 0; i < 400u * 300u; ++i)
		{
			px[i] = 0xff123456u;
		}
	}
	iw3_preview_source cache;
	iw3_preview_source_init(&cache);
	iw3_check(t,
	          preview_img != NULL && iw3_preview_source_update(&cache, preview_img, (ld_size){200, 150}) &&
	              cache.image != NULL && cache.image->pixels.width == 200,
	          "the preview scales pixels but retains full-resolution dimensions");
	const uint8_t* retained = cache.image != NULL ? cache.image->pixels.pixels : NULL;
	iw3_check(t,
	          !iw3_preview_source_update(&cache, preview_img, (ld_size){200, 150}) && cache.image != NULL &&
	              cache.image->pixels.pixels == retained,
	          "unchanged pane dimensions reuse the retained scaled source");
	iw3_check(t,
	          iw3_preview_source_update(&cache, preview_img, (ld_size){100, 100}) && cache.image != NULL &&
	              cache.image->pixels.width == 100 && cache.image->pixels.height == 75,
	          "a changed pane rebuilds the scaled source with its aspect ratio");
	iw3_preview_source_reset(&cache);
	iw3_check(t, iw3_preview_source_update(&cache, preview_img, (ld_size){100, 100}),
	          "loading a different photo invalidates the scaled source even at the same pane size");
	iw3_preview_source_free(&cache);
	iw3_image_release(preview_img);

	iw3_image_edits_init(&value);
	value.rotation = 1;
	value.crop = (ld_rect){30, 40, 120, 200};
	const iw3_image_edits scaled = iw3_scaled_edits(&value, (ld_size){400, 300}, (ld_size){100, 75});
	iw3_check(t, iw3_test_rect_equals(scaled.crop, (ld_rect){7, 10, 30, 50}),
	          "preview crop coordinates scale in the rotated frame, not the original orientation");
}

/* ---- test_image_edit_pixels ---------------------------------------------------------------------------------- */

static bool images_pixels_equal(const iw3_image* a, const iw3_image* b)
{
	if (a == NULL || b == NULL || a->pixels.width != b->pixels.width || a->pixels.height != b->pixels.height)
	{
		return false;
	}
	const size_t n = (size_t)a->pixels.width * (size_t)a->pixels.height;
	return memcmp(a->pixels.pixels, b->pixels.pixels, n * sizeof(uint32_t)) == 0;
}

static bool all_alpha_255(const iw3_image* img)
{
	if (img == NULL)
	{
		return false;
	}
	const uint32_t* px = (const uint32_t*)img->pixels.pixels;
	const size_t n = (size_t)img->pixels.width * (size_t)img->pixels.height;
	for (size_t i = 0; i < n; ++i)
	{
		if ((px[i] >> 24) != 255u)
		{
			return false;
		}
	}
	return true;
}

static bool all_no_red_bleed(const iw3_image* img)
{
	if (img == NULL)
	{
		return false;
	}
	const uint32_t* px = (const uint32_t*)img->pixels.pixels;
	const size_t n = (size_t)img->pixels.width * (size_t)img->pixels.height;
	for (size_t i = 0; i < n; ++i)
	{
		if ((px[i] >> 24) != 0u && (px[i] & 0x00ffffffu) != 0x000000ffu)
		{
			return false;
		}
	}
	return true;
}

void iw3_test_image_edit_pixels(dd_test* t)
{
	iw3_section(t, "edits::apply");
	iw3_image* photo = iw3_image_create(DD_PIXEL_BGRA8, 4, 3);
	if (photo == NULL)
	{
		iw3_check(t, false, "photo allocation");
		return;
	}
	uint32_t* ppx = (uint32_t*)photo->pixels.pixels;
	for (size_t i = 0; i < 12; ++i)
	{
		ppx[i] = 0xff000000u | ((uint32_t)i * 0x00010203u);
	}

	iw3_image_edits identity;
	iw3_image_edits_init(&identity);
	iw3_image* untouched = iw3_apply_image_edits(photo, &identity, true, NULL, iw3_bytes_empty());
	iw3_check(t, images_pixels_equal(untouched, photo), "an identity stack leaves every pixel bit-identical");
	iw3_image_release(untouched);

	iw3_image_edits quarter;
	iw3_image_edits_init(&quarter);
	quarter.rotation = 1;
	iw3_image* turned = iw3_image_copy(iw3_image_view(photo));
	for (int turn = 0; turn < 4 && turned != NULL; ++turn)
	{
		iw3_image* next_t = iw3_apply_image_edits(turned, &quarter, true, NULL, iw3_bytes_empty());
		iw3_image_release(turned);
		turned = next_t;
	}
	iw3_check(t, images_pixels_equal(turned, photo), "four quarter turns return the original pixels exactly");
	iw3_image_release(turned);

	iw3_image* once = iw3_apply_image_edits(photo, &quarter, true, NULL, iw3_bytes_empty());
	iw3_check(t, once != NULL && once->pixels.width == 3 && once->pixels.height == 4,
	          "one quarter turn transposes the picture");
	iw3_check(t, once != NULL && ((const uint32_t*)once->pixels.pixels)[0] == ppx[8],
	          "a clockwise turn puts the bottom-left pixel top-left");
	iw3_image_release(once);

	iw3_image_edits perspective;
	iw3_image_edits_init(&perspective);
	perspective.perspective_horizontal = 20;
	iw3_image* framed = iw3_apply_image_edits(photo, &perspective, false, NULL, iw3_bytes_empty());
	iw3_check(t,
	          framed != NULL && framed->pixels.width == photo->pixels.width &&
	              framed->pixels.height == photo->pixels.height && !images_pixels_equal(framed, photo),
	          "the horizontal perspective control renders inside its reviewed frame");
	iw3_image_release(framed);
	iw3_image* projected = iw3_apply_image_edits(photo, &perspective, true, NULL, iw3_bytes_empty());
	iw3_check(t,
	          projected != NULL && projected->pixels.width > 0 && projected->pixels.height > 0 &&
	              (projected->pixels.width < photo->pixels.width || projected->pixels.height < photo->pixels.height),
	          "the saved perspective crop removes the clamped edge rather than repeating it");
	iw3_image_release(projected);

	iw3_image_edits cropped;
	iw3_image_edits_init(&cropped);
	cropped.crop = (ld_rect){1, 1, 3, 3};
	iw3_image* cut = iw3_apply_image_edits(photo, &cropped, true, NULL, iw3_bytes_empty());
	iw3_check(t,
	          cut != NULL && cut->pixels.width == 2 && cut->pixels.height == 2 &&
	              ((const uint32_t*)cut->pixels.pixels)[0] == ppx[5],
	          "a crop takes exactly the reviewed rectangle");
	iw3_image_release(cut);

	const size_t ctrl_offsets[9] = {offsetof(iw3_image_edits, brightness), offsetof(iw3_image_edits, contrast),
	                                offsetof(iw3_image_edits, darks),      offsetof(iw3_image_edits, midtones),
	                                offsetof(iw3_image_edits, lights),     offsetof(iw3_image_edits, saturation),
	                                offsetof(iw3_image_edits, vibrance),   offsetof(iw3_image_edits, temperature),
	                                offsetof(iw3_image_edits, tint)};
	uint32_t work_px[12];
	for (size_t ci = 0; ci < 9; ++ci)
	{
		iw3_image_edits colour;
		iw3_image_edits_init(&colour);
		memcpy(work_px, ppx, sizeof work_px);
		iw3_apply_color((dd_slice_u32){work_px, 12}, &colour);
		iw3_check(t, memcmp(work_px, ppx, sizeof work_px) == 0, "every colour control at zero is a no-op");

		const int32_t extremes_vals[2] = {-100, 100};
		for (int ei = 0; ei < 2; ++ei)
		{
			memcpy(work_px, ppx, sizeof work_px);
			int32_t val = extremes_vals[ei];
			memcpy((uint8_t*)&colour + ctrl_offsets[ci], &val, sizeof val);
			iw3_apply_color((dd_slice_u32){work_px, 12}, &colour);
			bool keep_alpha = true;
			for (size_t i = 0; i < 12; ++i)
			{
				if ((work_px[i] & 0xff000000u) != 0xff000000u)
				{
					keep_alpha = false;
					break;
				}
			}
			iw3_check(t, keep_alpha, "a colour control at its extreme keeps the alpha channel");
		}
	}

	const int32_t dirs[2] = {-100, 100};
	for (int di = 0; di < 2; ++di)
	{
		const int32_t direction = dirs[di];
		iw3_image_edits colour;
		iw3_image_edits_init(&colour);
		colour.brightness = direction;
		memcpy(work_px, ppx, sizeof work_px);
		iw3_apply_color((dd_slice_u32){work_px, 12}, &colour);
		bool ordered = true;
		for (size_t i = 0; i < 12; ++i)
		{
			const uint32_t b0 = ppx[i] & 0xffu, b1 = (ppx[i] >> 8) & 0xffu, b2 = (ppx[i] >> 16) & 0xffu;
			const uint32_t a0 = work_px[i] & 0xffu, a1 = (work_px[i] >> 8) & 0xffu, a2 = (work_px[i] >> 16) & 0xffu;
			ordered = ordered &&
			          (direction > 0 ? (a0 >= b0 && a1 >= b1 && a2 >= b2) : (a0 <= b0 && a1 <= b1 && a2 <= b2));
		}
		iw3_check(t, ordered, "full brightness only ever moves a channel towards its own limit");

		uint32_t ends[2] = {0xff000000u, 0xffffffffu};
		iw3_apply_color((dd_slice_u32){ends, 2}, &colour);
		iw3_check(t, direction > 0 ? ends[1] == 0xffffffffu : ends[0] == 0xff000000u,
		          "a channel already at its limit stays there rather than wrapping");
	}

	iw3_image_edits straightened;
	iw3_image_edits_init(&straightened);
	straightened.straighten = 50;
	iw3_image* warped = iw3_apply_image_edits(photo, &straightened, false, NULL, iw3_bytes_empty());
	iw3_check(t, warped != NULL && warped->pixels.width == 4 && warped->pixels.height == 3,
	          "a warp keeps the frame it was given");
	iw3_image_release(warped);

	iw3_image* saved = iw3_apply_image_edits(photo, &straightened, true, NULL, iw3_bytes_empty());
	iw3_check(t, saved != NULL && saved->pixels.width <= 4 && saved->pixels.height <= 3 && saved->pixels.width > 0,
	          "saving a straightened photo crops the emptied corners away");
	iw3_check(t, all_alpha_255(saved), "the final straightened crop contains no partly transparent corner pixels");
	iw3_image_release(saved);

	iw3_image* wide = iw3_image_create(DD_PIXEL_RGBX16, 4, 3);
	iw3_check(t, wide != NULL, "sixteen-bit edit surface allocation");
	if (wide != NULL)
	{
		for (int32_t y = 0; y < 3; ++y)
		{
			uint16_t* row = (uint16_t*)(wide->pixels.pixels + (ptrdiff_t)y * wide->pixels.stride);
			for (int32_t x = 0; x < 4; ++x)
			{
				row[(size_t)x * 4u] = (uint16_t)(12000 + x * 9000);
				row[(size_t)x * 4u + 1u] = (uint16_t)(18000 + y * 7000);
				row[(size_t)x * 4u + 2u] = (uint16_t)(24000 + x * 4000 + y * 2000);
				row[(size_t)x * 4u + 3u] = 0;
			}
		}
		iw3_image* turned_wide = iw3_apply_image_edits(wide, &quarter, true, NULL, iw3_bytes_empty());
		const bool turned_wide_ok = turned_wide != NULL && turned_wide->pixels.format == DD_PIXEL_RGBX16 &&
		                            turned_wide->pixels.width == 3 && turned_wide->pixels.height == 4;
		const uint16_t* first_wide = turned_wide_ok ? (const uint16_t*)turned_wide->pixels.pixels : NULL;
		const uint16_t* source_wide = (const uint16_t*)(wide->pixels.pixels + (ptrdiff_t)2 * wide->pixels.stride);
		iw3_check(t,
		          turned_wide_ok && first_wide[0] == source_wide[0] && first_wide[1] == source_wide[1] &&
		              first_wide[2] == source_wide[2],
		          "a quarter turn keeps sixteen-bit channels without truncating the pixel");
		iw3_image_release(turned_wide);

		iw3_image_edits wide_colour;
		iw3_image_edits_init(&wide_colour);
		wide_colour.brightness = 20;
		iw3_image* graded_wide = iw3_apply_image_edits(wide, &wide_colour, true, NULL, iw3_bytes_empty());
		const uint16_t* graded_first = graded_wide != NULL ? (const uint16_t*)graded_wide->pixels.pixels : NULL;
		iw3_check(t,
		          graded_wide != NULL && graded_first[0] > ((const uint16_t*)wide->pixels.pixels)[0] &&
		              graded_first[1] > ((const uint16_t*)wide->pixels.pixels)[1] && graded_first[3] == 0,
		          "colour controls grade sixteen-bit source precision in place and preserve padding");
		iw3_image_release(graded_wide);

		iw3_image_edits wide_warp;
		iw3_image_edits_init(&wide_warp);
		wide_warp.perspective_horizontal = 20;
		wide_warp.straighten = 10;
		iw3_image* warped_wide = iw3_apply_image_edits(wide, &wide_warp, false, NULL, iw3_bytes_empty());
		iw3_check(t,
		          warped_wide != NULL && warped_wide->pixels.format == DD_PIXEL_RGBX16 &&
		              warped_wide->pixels.width == 4 && warped_wide->pixels.height == 3,
		          "perspective and straightening resample sixteen-bit pixels through the same cubic path");
		iw3_image_release(warped_wide);

		for (size_t i = 0; i < 12; ++i)
		{
			const double nits = 20.0 + (double)i * 80.0;
			const uint16_t signal = (uint16_t)llround(lf_pq_from_nits(nits) * 65535.0);
			uint16_t* pixel = (uint16_t*)wide->pixels.pixels + i * 4u;
			pixel[0] = signal;
			pixel[1] = signal;
			pixel[2] = signal;
		}
		const lf_hdr_description hdr = lf_hdr_description_default();
		iw3_image_edits hdr_colour;
		iw3_image_edits_init(&hdr_colour);
		hdr_colour.contrast = 20;
		iw3_image* graded_hdr = iw3_apply_image_edits(wide, &hdr_colour, true, &hdr, iw3_bytes_empty());
		iw3_check(t,
		          graded_hdr != NULL && graded_hdr->pixels.format == DD_PIXEL_RGBX16 &&
		              memcmp(graded_hdr->pixels.pixels, wide->pixels.pixels,
		                     (size_t)wide->pixels.width * (size_t)wide->pixels.height * 8u) != 0,
		          "an HDR colour edit is made in the SDR rendition and carried back into the PQ signal");
		iw3_image_release(graded_hdr);
		iw3_image_release(wide);
	}

	iw3_image* alpha = iw3_image_create(DD_PIXEL_BGRA8, 16, 16);
	if (alpha != NULL)
	{
		uint32_t* apx = (uint32_t*)alpha->pixels.pixels;
		for (size_t i = 0; i < 256; ++i)
		{
			apx[i] = 0x00ff0000u;
		}
		for (int32_t y = 0; y < 16; ++y)
		{
			for (int32_t x = 0; x < 8; ++x)
			{
				apx[(size_t)y * 16 + (size_t)x] = 0xff0000ffu;
			}
		}
		iw3_image* alpha_warp = iw3_apply_image_edits(alpha, &straightened, false, NULL, iw3_bytes_empty());
		iw3_check(t, all_no_red_bleed(alpha_warp),
		          "straightening interpolates alpha-weighted colour without bleeding invisible red pixels");
		iw3_image_release(alpha_warp);

		iw3_preview_source alpha_preview;
		iw3_preview_source_init(&alpha_preview);
		(void)iw3_preview_source_update(&alpha_preview, alpha, (ld_size){3, 3});
		iw3_check(t, all_no_red_bleed(alpha_preview.image),
		          "scaled previews do not bleed invisible colour into translucent pixels");
		iw3_preview_source_free(&alpha_preview);
		iw3_image_release(alpha);
	}

	iw3_image malformed = *photo;
	malformed.pixels.height = 100;
	iw3_check(t, iw3_apply_image_edits(&malformed, &quarter, true, NULL, iw3_bytes_empty()) == NULL,
	          "an incomplete pixel buffer is rejected before rotate or crop reads it");

	iw3_image_release(photo);
}

/* ---- test_auto_adjustments ----------------------------------------------------------------------------------- */

void iw3_test_auto_adjustments(dd_test* t)
{
	iw3_section(t, "edits::auto_straighten / auto_color");

	static const int32_t tilts[4] = {-30, -15, 15, 30};
	for (size_t ti = 0; ti < 4; ++ti)
	{
		const int32_t tenths = tilts[ti];
		iw3_image* banded = iw3_image_create(DD_PIXEL_BGRA8, 320, 240);
		if (banded == NULL)
		{
			iw3_check(t, false, "banded allocation");
			return;
		}
		uint32_t* px = (uint32_t*)banded->pixels.pixels;
		const double angle = tenths / 10.0 * 3.14159265358979323846 / 180.0;
		const double cosine = cos(angle);
		const double sine = sin(angle);
		for (int32_t y = 0; y < 240; ++y)
		{
			for (int32_t x = 0; x < 320; ++x)
			{
				const double distance = -(x - 160.0) * sine + (y - 120.0) * cosine;
				const int32_t band = (int32_t)floor(distance / 16.0);
				const uint32_t level = (band & 1) != 0 ? 230u : 25u;
				px[(size_t)y * 320 + (size_t)x] = 0xff000000u | (level << 16) | (level << 8) | level;
			}
		}
		iw3_image_edits recovered;
		iw3_image_edits_init(&recovered);
		iw3_check(t, iw3_auto_straighten(banded, &recovered),
		          "a picture full of straight edges can be straightened automatically");
		const int32_t diff = recovered.straighten + tenths;
		iw3_check(t, recovered.straighten != 0 && (diff < 0 ? -diff : diff) <= 3,
		          "auto straighten recovers a known tilt to within a third of a degree");
		iw3_image_release(banded);
	}

	iw3_image* flat = iw3_image_create(DD_PIXEL_BGRA8, 32, 32);
	if (flat != NULL)
	{
		uint32_t* fpx = (uint32_t*)flat->pixels.pixels;
		for (size_t i = 0; i < 32u * 32u; ++i)
		{
			fpx[i] = 0xff808080u;
		}
	}
	iw3_image_edits untouched;
	iw3_image_edits_init(&untouched);
	iw3_check(t, flat != NULL && !iw3_auto_straighten(flat, &untouched) && untouched.straighten == 0,
	          "a picture with no edges is refused rather than tilted at random");

	iw3_image* noise = iw3_image_create(DD_PIXEL_BGRA8, 96, 96);
	if (noise != NULL)
	{
		uint32_t state = UINT32_C(0x12345678);
		for (size_t i = 0; i < 96u * 96u; ++i)
		{
			state = state * UINT32_C(1664525) + UINT32_C(1013904223);
			const uint32_t level = (state >> 24) & 0xffu;
			((uint32_t*)noise->pixels.pixels)[i] = UINT32_C(0xff000000) | (level * UINT32_C(0x010101));
		}
		iw3_image_edits noisy;
		iw3_image_edits_init(&noisy);
		noisy.straighten = 12;
		iw3_check(t, !iw3_auto_straighten(noise, &noisy) && noisy.straighten == 12,
		          "random texture is too ambiguous for an automatic tilt");
		iw3_image_release(noise);
	}

	iw3_image* dim = iw3_image_create(DD_PIXEL_BGRA8, 64, 64);
	if (dim != NULL)
	{
		uint32_t* dpx = (uint32_t*)dim->pixels.pixels;
		for (int32_t y = 0; y < 64; ++y)
		{
			for (int32_t x = 0; x < 64; ++x)
			{
				const uint32_t level = (uint32_t)(10 + x * 145 / 63);
				dpx[(size_t)y * 64 + (size_t)x] = 0xff000000u | (level << 16) | (level << 8) | level;
			}
		}
		iw3_image_edits lifted;
		iw3_image_edits_init(&lifted);
		iw3_check(t, iw3_auto_color(dim, &lifted), "auto colour reads the picture's histogram");
		iw3_check(t, lifted.contrast > 0 && lifted.contrast < 100,
		          "an underexposed ramp asks for contrast the slider can actually give");
		iw3_check(t, lifted.brightness > 0, "an underexposed picture is asked to be brighter");

		uint32_t* corrected = (uint32_t*)dd_alloc(t->alloc, sizeof(uint32_t) * 64u * 64u);
		if (corrected != NULL)
		{
			memcpy(corrected, dpx, sizeof(uint32_t) * 64u * 64u);
			iw3_apply_color((dd_slice_u32){corrected, 64 * 64}, &lifted);
			double mean = 0.0;
			for (size_t i = 0; i < 64u * 64u; ++i)
			{
				mean += (double)((corrected[i] >> 8) & 0xffu);
			}
			mean /= (double)(64 * 64);
			iw3_check(t, mean > 112.0 && mean < 144.0, "auto colour carries an underexposed picture to mid grey");
			dd_free(t->alloc, corrected, sizeof(uint32_t) * 64u * 64u);
		}
	}

	iw3_image* cast = iw3_image_create(DD_PIXEL_BGRA8, 32, 32);
	if (cast != NULL)
	{
		uint32_t* cpx = (uint32_t*)cast->pixels.pixels;
		for (int32_t y = 0; y < 32; ++y)
		{
			for (int32_t x = 0; x < 32; ++x)
			{
				const double level = 40.0 + (double)(y * 32 + x) * 175.0 / 1023.0;
				const uint32_t blue = (uint32_t)llround(level * 1.12);
				const uint32_t green = (uint32_t)llround(level);
				const uint32_t red = (uint32_t)llround(level * 0.85);
				cpx[(size_t)y * 32u + (size_t)x] = UINT32_C(0xff000000) | (red << 16) | (green << 8) | blue;
			}
		}
		iw3_image_edits balanced;
		iw3_image_edits_init(&balanced);
		(void)iw3_auto_color(cast, &balanced);
		iw3_check(t, balanced.temperature > 0, "a blue cast asks for a warmer temperature");
		iw3_image_edits temp_only;
		iw3_image_edits_init(&temp_only);
		temp_only.temperature = balanced.temperature;
		uint32_t neutral[32 * 32];
		memcpy(neutral, cpx, sizeof neutral);
		iw3_apply_color((dd_slice_u32){neutral, 32 * 32}, &temp_only);
		const uint32_t before = cpx[0];
		const int32_t before_gap = (int32_t)(before & 0xffu) - (int32_t)((before >> 16) & 0xffu);
		const int32_t raw_gap = (int32_t)(neutral[0] & 0xffu) - (int32_t)((neutral[0] >> 16) & 0xffu);
		const int32_t after_gap = raw_gap < 0 ? -raw_gap : raw_gap;
		iw3_check(t, after_gap < before_gap, "the balance closes the cast rather than widening it");

		iw3_image* saturated = iw3_image_copy(iw3_image_view(cast));
		if (saturated != NULL)
		{
			uint32_t* spx = (uint32_t*)saturated->pixels.pixels;
			for (size_t i = 0; i < 32u * 32u; ++i)
			{
				spx[i] = UINT32_C(0xffc08020);
			}
			iw3_image_edits deliberate;
			iw3_image_edits_init(&deliberate);
			iw3_check(t, iw3_auto_color(saturated, &deliberate) && deliberate.temperature == 0 && deliberate.tint == 0,
			          "a deliberately saturated photo does not become white-balance evidence");
			iw3_image_release(saturated);
		}
		iw3_image_release(cast);
	}

	iw3_image_edits nothing;
	iw3_image_edits_init(&nothing);
	iw3_check(t, !iw3_auto_color(NULL, &nothing) && !iw3_auto_straighten(NULL, &nothing),
	          "an empty picture leaves every control alone");
	if (flat != NULL)
	{
		iw3_image malformed = *flat;
		malformed.pixels.height = 1000;
		iw3_check(t, !iw3_auto_color(&malformed, &nothing) && !iw3_auto_straighten(&malformed, &nothing),
		          "automatic adjustments reject truncated image buffers");
		iw3_image_release(flat);
	}

	if (dim != NULL)
	{
		iw3_image* invisible = iw3_image_copy(iw3_image_view(dim));
		if (invisible != NULL)
		{
			uint32_t* ipx = (uint32_t*)invisible->pixels.pixels;
			for (size_t i = 0; i < 64u * 64u; ++i)
			{
				ipx[i] &= 0x00ffffffu;
			}
			nothing.brightness = 17;
			nothing.straighten = 12;
			iw3_check(t,
			          !iw3_auto_color(invisible, &nothing) && nothing.brightness == 17 &&
			              !iw3_auto_straighten(invisible, &nothing) && nothing.straighten == 12,
			          "invisible colours neither bias the histogram nor manufacture straightening edges");
			iw3_image_release(invisible);
		}

		iw3_image* single = iw3_image_create(DD_PIXEL_BGRA8, 1, 1);
		if (single != NULL)
		{
			((uint32_t*)single->pixels.pixels)[0] = 0xff808080u;
			nothing.contrast = 60;
			nothing.darks = -40;
			nothing.midtones = 30;
			nothing.lights = 25;
			nothing.temperature = 20;
			iw3_check(t,
			          iw3_auto_color(single, &nothing) && nothing.contrast == 0 && nothing.brightness == 0 &&
			              nothing.darks == 0 && nothing.midtones == 0 && nothing.lights == 0 &&
			              nothing.temperature == 0 && nothing.tint == 0,
			          "a one-pixel neutral histogram has no invented zero percentile or stale contrast");
			iw3_image_release(single);
		}

		iw3_image* red_ramp = iw3_image_copy(iw3_image_view(dim));
		if (red_ramp != NULL)
		{
			uint32_t* rpx = (uint32_t*)red_ramp->pixels.pixels;
			for (size_t i = 0; i < 64u * 64u; ++i)
			{
				rpx[i] = 0xff005000u | ((uint32_t)(i % 256u) << 16);
			}
			iw3_image_edits luma_adj;
			iw3_image_edits_init(&luma_adj);
			iw3_check(t, iw3_auto_color(red_ramp, &luma_adj) && luma_adj.contrast > 0,
			          "auto colour measures luminance rather than mistaking a constant green channel for a flat image");
			iw3_image_release(red_ramp);
		}

		iw3_image_release(dim);
	}
}

/* ---- test_edit_naming ---------------------------------------------------------------------------------------- */

static bool edit_path_exists_cb(void* ctx, dd_string path)
{
	(void)ctx;
	return path_exists_any(path);
}

static bool work_return_true(void* ctx)
{
	(void)ctx;
	return true;
}

static bool work_return_false(void* ctx)
{
	(void)ctx;
	return false;
}

typedef struct edit_raced_ctx
{
	dd_string path;
} edit_raced_ctx;

static bool write_arrival_and_continue(void* ctx)
{
	const edit_raced_ctx* c = (const edit_raced_ctx*)ctx;
	(void)write_cstr_file(c->path, "new arrival");
	return true;
}

typedef struct edit_touch_ctx
{
	dd_string path;
	iw3_file_snapshot snapshot;
	int64_t new_mtime;
} edit_touch_ctx;

static bool touch_source_and_check(void* ctx)
{
	const edit_touch_ctx* c = (const edit_touch_ctx*)ctx;
	(void)sys_path_set_times(c->path, SYS_TIME_UNSET, c->new_mtime, SYS_TIME_UNSET, NULL);
	return iw3_matches_snapshot(c->path, &c->snapshot);
}

typedef struct commit_flag_ctx
{
	bool checked;
} commit_flag_ctx;

static bool record_commit_false(void* ctx)
{
	commit_flag_ctx* c = (commit_flag_ctx*)ctx;
	c->checked = true;
	return false;
}

static void edit_access_prepare(dd_string path, const iw3_image* image)
{
	iw3_edit_view_reset();
	const dd_string next_p = iw3_cs("next.png");
	const dd_string pair[2] = {path, next_p};
	iw3_edit_view_set_targets((dd_view_string){pair, 2});
	iw3_edit_view_set_photo(path);
	iw3_edit_view_set_source_for_tests(path, image);
}

static void test_multi_image_edit(dd_test* t, dd_string root, const char* name, dd_view_u8 bytes, bool identities)
{
	char b1[IW3_PATH_CAP], b2[IW3_PATH_CAP];
	const dd_string path = join_sub(root, name, b1, sizeof b1);
	(void)iw3_test_write_bytes(path, bytes);
	iw3_image* preview = iw3_load_image(path);
	if (preview == NULL)
	{
		iw3_check(t, false, "the multi-image fixture has a decodable first frame");
		return;
	}
	edit_access_prepare(path, preview);
	iw3_check(t, !iw3_edit_view_save_to(path, true) && iw3_edit_view_has_changes(),
	          "in-place Save refuses to discard additional pages or frames");

	const dd_string fname = sys_path_file_name(path);
	const dd_string ext = sys_path_extension(fname);
	const size_t stem_len = fname.len > ext.len ? fname.len - ext.len : fname.len;
	char copy_name[IW3_NAME_CAP];
	(void)snprintf(copy_name, sizeof copy_name, "%.*s-copy.png", (int)stem_len, (const char*)fname.p);
	const dd_string copy = join_sub(root, copy_name, b2, sizeof b2);
	if (identities)
	{
		iw3_image* loaded_copy = NULL;
		const bool saved_copy = iw3_edit_view_save_to(copy, false);
		if (saved_copy)
		{
			loaded_copy = iw3_load_image(copy);
		}
		iw3_check(t, saved_copy && loaded_copy != NULL, "Save as can write a single-frame copy");
		iw3_image_release(loaded_copy);
	}
	iw3_array untouched;
	iw3_array_init(&untouched, sizeof(uint8_t));
	(void)iw3_test_read_bytes(path, &untouched);
	iw3_check(t, dd_view_u8_eq(iw3_array_bytes(&untouched), bytes), "all frames remain in the byte-identical original");
	iw3_array_free(&untouched);
	iw3_edit_view_reset();
	iw3_image_release(preview);
}

void iw3_test_edit_naming(dd_test* t)
{
	iw3_section(t, "Save as naming");
	iw3_check(t, iw3_work_run_waiting(work_return_true, NULL),
	          "waiting for a save joins a successful worker without requiring a UI completion message");
	iw3_check(t, !iw3_work_run_waiting(work_return_false, NULL), "waiting for a save propagates a failed result");

	char loss_buf[256];
	iw3_check(t,
	          iw3_edit_save_loss(true, false, 12, iw3_cs("photo.avif"), dd_slice_of(loss_buf, sizeof loss_buf)).len ==
	              0,
	          "an AVIF save keeps an HDR signal and its source depth");
	iw3_check(t,
	          iw3_edit_save_loss(false, false, 16, iw3_cs("photo.avif"), dd_slice_of(loss_buf, sizeof loss_buf)).len >
	              0,
	          "AVIF warns before reducing a sixteen-bit source to its twelve-bit limit");
	iw3_check(t,
	          iw3_edit_save_loss(false, false, 16, iw3_cs("photo.jpg"), dd_slice_of(loss_buf, sizeof loss_buf)).len > 0,
	          "an SDR JPEG save warns before narrowing a high-depth photo");
	iw3_check(t,
	          iw3_edit_save_loss(false, true, 8, iw3_cs("photo.avif"), dd_slice_of(loss_buf, sizeof loss_buf)).len > 0,
	          "every format warns before dropping an HDR gain map");

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-edit-tests", dd_slice_of(root_buf, sizeof root_buf));
	if (root.len == 0)
	{
		iw3_check(t, false, "the edit fixture directory can be reserved");
		return;
	}
	if (create_dir_all(root, NULL) != DD_OK)
	{
		iw3_check(t, false, "the edit fixture directory can be created");
		return;
	}

	char hist_buf[256];
	const dd_string hist_dir = join_sub(root, "undo-history", hist_buf, sizeof hist_buf);
	iw3_undo_history* const local_hist = iw3_undo_history_create(hist_dir, NULL);
	iw3_undo_history* const prev_hist = local_hist != NULL ? iw3_undo_set_history(local_hist) : NULL;

	char b1[256], b2[256], b3[256];
	uint8_t out_buf[256];
	const dd_string photo_p = join_sub(root, "photo.jpg", b1, sizeof b1);
	(void)write_cstr_file(photo_p, "x");
	iw3_check(t,
	          dd_string_eq(sys_path_file_name(iw3_proposed_edit_path(photo_p, edit_path_exists_cb, NULL,
	                                                                 dd_slice_of(out_buf, sizeof out_buf))),
	                       iw3_cs("photo-edit.jpg")),
	          "Save as proposes a sibling ending in -edit");
	(void)write_cstr_file(join_sub(root, "photo-edit.jpg", b2, sizeof b2), "x");
	iw3_check(t,
	          dd_string_eq(sys_path_file_name(iw3_proposed_edit_path(photo_p, edit_path_exists_cb, NULL,
	                                                                 dd_slice_of(out_buf, sizeof out_buf))),
	                       iw3_cs("photo-edit 2.jpg")),
	          "an occupied -edit name moves on to -edit 2");
	(void)write_cstr_file(join_sub(root, "photo-edit 2.jpg", b2, sizeof b2), "x");
	iw3_check(t,
	          dd_string_eq(sys_path_file_name(iw3_proposed_edit_path(photo_p, edit_path_exists_cb, NULL,
	                                                                 dd_slice_of(out_buf, sizeof out_buf))),
	                       iw3_cs("photo-edit 3.jpg")),
	          "Save as never proposes an existing name");

	if (iw3_test_file_identities_known())
	{
		iw3_image* pixel = iw3_image_create(DD_PIXEL_BGRA8, 1, 1);
		if (pixel != NULL)
		{
			((uint32_t*)pixel->pixels.pixels)[0] = 0xff000000u;
			iw3_file_snapshot rev1, rev2, rev3;
			uint8_t k1[256], k2[256], k3[256];
			const bool ok1 = iw3_snapshot_file(photo_p, &rev1) &&
			                 iw3_save_image(pixel, photo_p, IW3_SAVE_PNG, NULL, true, NULL, NULL, &rev1,
			                                dd_slice_of(k1, sizeof k1));
			const bool ok2 = iw3_snapshot_file(photo_p, &rev2) &&
			                 iw3_save_image(pixel, photo_p, IW3_SAVE_PNG, NULL, true, NULL, NULL, &rev2,
			                                dd_slice_of(k2, sizeof k2));
			iw3_check(t,
			          ok1 && ok2 &&
			              dd_string_eq(sys_path_file_name(iw3_text_of(dd_view_of(k1, sizeof k1))),
			                           iw3_cs("photo-original.jpg")) &&
			              dd_string_eq(sys_path_file_name(iw3_text_of(dd_view_of(k2, sizeof k2))),
			                           iw3_cs("photo-original (2).jpg")),
			          "a save over a photo keeps it beside it, never over an original kept before");

			const dd_string hidden_p = join_sub(root, ".hidden", b2, sizeof b2);
			(void)write_cstr_file(hidden_p, "x");
			const bool ok3 = iw3_snapshot_file(hidden_p, &rev3) &&
			                 iw3_save_image(pixel, hidden_p, IW3_SAVE_PNG, NULL, true, NULL, NULL, &rev3,
			                                dd_slice_of(k3, sizeof k3));
			iw3_check(t,
			          ok3 && dd_string_eq(sys_path_file_name(iw3_text_of(dd_view_of(k3, sizeof k3))),
			                              iw3_cs(".hidden-original")),
			          "and keeps a hidden file under a hidden name");
			iw3_image_release(pixel);
		}
	}
	else
	{
		iw3_test_skip_without_identities(t, "Originals kept by a save");
	}

	iw3_check(t,
	          iw3_proposed_edit_path(iw3_string_empty(), edit_path_exists_cb, NULL,
	                                 dd_slice_of(out_buf, sizeof out_buf))
	                  .len == 0,
	          "an empty source never proposes an unrelated -edit file");
	(void)create_dir_all(join_sub(root, "folder-edit.png", b2, sizeof b2), NULL);
	iw3_check(t,
	          dd_string_eq(sys_path_file_name(iw3_proposed_edit_path(join_sub(root, "folder.png", b2, sizeof b2),
	                                                                 edit_path_exists_cb, NULL,
	                                                                 dd_slice_of(out_buf, sizeof out_buf))),
	                       iw3_cs("folder-edit 2.png")),
	          "Save as also skips directories with the proposed filename");

	const dd_string id_path = join_sub(root, "identity.dat", b2, sizeof b2);
	(void)write_cstr_file(id_path, "same");
	iw3_file_snapshot identity;
	const bool id_ok = iw3_snapshot_file(id_path, &identity);
	const int64_t id_ts = path_mtime(id_path);
	(void)sys_path_rename(id_path, join_sub(root, "old-identity.dat", b3, sizeof b3), NULL);
	(void)write_cstr_file(id_path, "same");
	(void)sys_path_set_times(id_path, SYS_TIME_UNSET, id_ts, SYS_TIME_UNSET, NULL);
	const bool identities = iw3_test_file_identities_known();
	if (identities)
	{
		iw3_check(t, id_ok && !iw3_matches_snapshot(id_path, &identity),
		          "a replacement source is detected even when its size and modification time are unchanged");
	}
	else
	{
		iw3_test_skip_without_identities(t, "Photo Edit saves over and beside a reviewed photo");
	}

	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 20, 12);
	if (image != NULL)
	{
		uint32_t* ipx = (uint32_t*)image->pixels.pixels;
		for (size_t i = 0; i < 20u * 12u; ++i)
		{
			ipx[i] = 0xff405060u;
		}
	}
	const dd_string source = join_sub(root, "source.png", b2, sizeof b2);
	const bool source_saved = image != NULL && iw3_save_image(image, source, IW3_SAVE_PNG, NULL, false, NULL, NULL,
	                                                          NULL, dd_slice_u8_make(NULL, 0));
	iw3_check(t, source_saved, "the edit save fixture can be encoded");
	if (source_saved)
	{
		iw3_image* changed = iw3_image_copy(iw3_image_view(image));
		if (changed != NULL)
		{
			uint32_t* cpx = (uint32_t*)changed->pixels.pixels;
			for (size_t i = 0; i < 20u * 12u; ++i)
			{
				cpx[i] = 0xffabcdefu;
			}
		}
		if (identities && changed != NULL)
		{
			commit_flag_ctx cfc = {.checked = false};
			const bool saved_rej = iw3_save_image(changed, source, IW3_SAVE_PNG, NULL, true, record_commit_false, &cfc,
			                                      NULL, dd_slice_u8_make(NULL, 0));
			iw3_image* reloaded = iw3_load_image(source);
			iw3_check(t, !saved_rej && cfc.checked && images_pixels_equal(reloaded, image),
			          "a rejected final commit leaves the previous encoded image intact");
			iw3_image_release(reloaded);
		}
		const dd_string raced_dest = join_sub(root, "arrived-during-save.png", b3, sizeof b3);
		edit_raced_ctx rctx = {.path = raced_dest};
		const bool raced_ok = iw3_save_image(image, raced_dest, IW3_SAVE_PNG, NULL, false, write_arrival_and_continue,
		                                     &rctx, NULL, dd_slice_u8_make(NULL, 0));
		iw3_check(t, !raced_ok && path_file_size(raced_dest) == 11,
		          "an unreviewed destination created during encoding is never replaced");

		iw3_file_snapshot before_change;
		const bool bc_ok = iw3_snapshot_file(source, &before_change);
		if (identities && bc_ok && changed != NULL)
		{
			edit_touch_ctx tc = {.path = source,
			                     .snapshot = before_change,
			                     .new_mtime = path_mtime(source) + (int64_t)5 * 10000000};
			const bool saved_tc = iw3_save_image(changed, source, IW3_SAVE_PNG, NULL, true, touch_source_and_check, &tc,
			                                     NULL, dd_slice_u8_make(NULL, 0));
			iw3_image* reloaded = iw3_load_image(source);
			iw3_check(t, !saved_tc && images_pixels_equal(reloaded, image),
			          "a source changed immediately before replacement refuses the encoded edit");
			iw3_image_release(reloaded);
		}
		iw3_image_release(changed);

		edit_access_prepare(source, image);
		const iw3_image_save_format_view formats = iw3_writable_image_formats();
		bool webp_available = false;
		for (size_t i = 0; i < formats.len; ++i)
		{
			if (formats.p[i] == IW3_SAVE_WEBP)
			{
				webp_available = true;
				break;
			}
		}
		iw3_check(t, iw3_edit_view_offers_webp_for_tests() == webp_available,
		          "WebP quality and lossless controls appear only when a runtime encoder is available");
		if (!webp_available)
		{
			const dd_string unavail_webp = join_sub(root, "unavailable.webp", b3, sizeof b3);
			iw3_check(
				t, !iw3_edit_view_save_to(unavail_webp, false) && !path_exists_any(unavail_webp),
				"an unavailable WebP encoder refuses the save without writing another format under its extension");
		}
		iw3_check(t,
		          !iw3_edit_view_save_to(source, false) && iw3_edit_view_has_changes() &&
		              iw3_path_equal(iw3_edit_view_path(), source),
		          "Save as cannot select the original file and leaves its draft and target intact");
		const dd_string wrong_gif = join_sub(root, "wrong.gif", b3, sizeof b3);
		iw3_check(t, !iw3_edit_view_save_to(wrong_gif, false) && !path_exists_any(wrong_gif),
		          "an unrecognised extension never receives silently encoded PNG pixels");

		const int64_t reviewed_time = path_mtime(source);
		const dd_string replaced_src = join_sub(root, "replaced-source.png", b3, sizeof b3);
		(void)sys_path_rename(source, replaced_src, NULL);
		const dd_status copied_src = iw3_copy_file_to(replaced_src, source, false, NULL, NULL, NULL);
		(void)sys_path_set_times(source, SYS_TIME_UNSET, reviewed_time, SYS_TIME_UNSET, NULL);
		const dd_string src_orig = join_sub(root, "source-original.png", b3, sizeof b3);
		iw3_check(
			t,
			copied_src == DD_OK && !iw3_edit_view_save_to(source, true) && iw3_edit_view_has_changes() &&
				iw3_path_equal(iw3_edit_view_path(), source) && !path_exists_any(src_orig),
			"replacing the source with identical bytes and time still vetoes Save without losing or navigating the draft");

		edit_access_prepare(source, image);
		(void)sys_path_set_times(source, SYS_TIME_UNSET, path_mtime(source) + (int64_t)5 * 10000000, SYS_TIME_UNSET,
		                         NULL);
		iw3_check(t, !iw3_edit_view_save_to(source, true) && iw3_edit_view_has_changes() && !path_exists_any(src_orig),
		          "a changed source refuses save before creating a backup and keeps the draft");

		edit_access_prepare(source, image);
		const bool ro_ok = sys_path_set_attributes(source, SYS_ATTR_READ_ONLY, NULL) == DD_OK;
		iw3_check(t, ro_ok && !iw3_edit_view_save_to(source, true) && iw3_edit_view_has_changes(),
		          "a read-only source cannot be replaced by an in-place edit");
		(void)sys_path_set_attributes(source, 0, NULL);

		edit_access_prepare(source, image);
		if (identities)
		{
			iw3_check(t, iw3_edit_view_save_to(source, true),
			          "a valid in-place edit writes with default backup protection");
			iw3_image* orig_loaded = iw3_load_image(src_orig);
			iw3_check(t,
			          orig_loaded != NULL && orig_loaded->pixels.width == 20 && orig_loaded->pixels.height == 12 &&
			              images_pixels_equal(orig_loaded, image),
			          "the original backup contains the unchanged full-resolution source pixels");
			iw3_image_release(orig_loaded);
		}

		iw3_image* preview = iw3_image_create(DD_PIXEL_BGRA8, 2, 2);
		if (preview != NULL)
		{
			edit_access_prepare(source, preview);
			const dd_string dest = join_sub(root, "full-edit.png", b3, sizeof b3);
			if (identities)
			{
				iw3_check(t, iw3_edit_view_save_to(dest, false),
				          "Save as renders from the source file rather than the small preview");
				iw3_image* full = iw3_load_image(dest);
				iw3_check(t, full != NULL && full->pixels.width == 20 && full->pixels.height == 12,
				          "saved output retains full resolution when the preview is only two pixels wide");
				iw3_image_release(full);
			}

			const dd_string invalid = join_sub(root, "invalid.png", b3, sizeof b3);
			(void)write_cstr_file(invalid, "not an image");
			edit_access_prepare(invalid, preview);
			char inv_out_buf[256];
			const dd_string inv_out = join_sub(root, "invalid-edit.png", inv_out_buf, sizeof inv_out_buf);
			iw3_check(t,
			          !iw3_edit_view_save_to(inv_out, false) && iw3_edit_view_has_changes() &&
			              !path_exists_any(inv_out),
			          "a failed full decode never saves the scaled preview or discards the draft");
			iw3_edit_view_lose_decode_for_tests();
			iw3_edit_view_save_and_next(true);
			iw3_check(t, iw3_edit_view_has_changes() && iw3_path_equal(iw3_edit_view_path(), invalid),
			          "Save and open next cannot advance when a dirty photo is not available to save");
			iw3_edit_view_set_photo(dest);
			iw3_check(t, iw3_path_equal(iw3_edit_view_path(), dest),
			          "a newly saved path cannot be replaced by the first old selector item");
			iw3_image_release(preview);
		}
		iw3_edit_view_reset();
	}
	iw3_image_release(image);

	/* Two-page TIFF fixture */
	const uint8_t frame0_px[16] = {0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255};
	const uint8_t frame1_px[16] = {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
	const lf_decoded_frame frames[2] = {{.width = 2,
	                                     .height = 2,
	                                     .stride = 8,
	                                     .storage = LF_DOCUMENT_STORAGE_BGRA32,
	                                     .pixels = dd_view_of(frame0_px, 16)},
	                                    {.width = 2,
	                                     .height = 2,
	                                     .stride = 8,
	                                     .storage = LF_DOCUMENT_STORAGE_BGRA32,
	                                     .pixels = dd_view_of(frame1_px, 16)}};
	const lf_decoded_document doc =
		{.info = {.width = 2, .height = 2, .storage = LF_DOCUMENT_STORAGE_BGRA32, .bits_per_pixel = 32, .frames = 2},
	     .frames = {frames, 2}};
	dd_arena tiff_arena;
	dd_arena_init_growable(&tiff_arena, iw3_alloc(), 4096);
	dd_memory_file tiff_mem;
	dd_memory_file_growable(&tiff_mem, &tiff_arena);
	const dd_file_writer tiff_writer = dd_memory_file_writer(&tiff_mem);
	const dd_status tiff_status = lf_encode_document(&doc, LF_IMAGE_FORMAT_TIFF, NULL, iw3_alloc(), NULL, &tiff_writer,
	                                                 NULL, NULL);
	const dd_view_u8 tiff_bytes = dd_memory_file_bytes(&tiff_mem);
	const bool tiff_encoded = tiff_status == DD_OK && tiff_bytes.len > 0;
	iw3_check(t, tiff_encoded, "the two-page TIFF fixture can be encoded");
	if (tiff_encoded)
	{
		test_multi_image_edit(t, root, "two-pages.tif", tiff_bytes, identities);
		test_multi_image_edit(t, root, "mislabeled.png", tiff_bytes, identities);
	}
	dd_arena_free(&tiff_arena);

	static const uint8_t apng[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
	                               0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
	                               0x00, 0x7b, 0x40, 0xe8, 0xdd, 0x00, 0x00, 0x00, 0x08, 0x61, 0x63, 0x54, 0x4c, 0x00,
	                               0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0xf3, 0x8d, 0x93, 0x70, 0x00, 0x00, 0x00,
	                               0x1a, 0x66, 0x63, 0x54, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
	                               0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
	                               0x03, 0x00, 0x00, 0xf6, 0xf8, 0x8d, 0xf6, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41,
	                               0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0x00, 0x44, 0x00, 0x08, 0xfe, 0x01, 0xff,
	                               0xc6, 0x9e, 0x79, 0xf7, 0x00, 0x00, 0x00, 0x1a, 0x66, 0x63, 0x54, 0x4c, 0x00, 0x00,
	                               0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
	                               0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x03, 0x00, 0x00, 0x6d, 0x8b, 0x67, 0x22,
	                               0x00, 0x00, 0x00, 0x11, 0x66, 0x64, 0x41, 0x54, 0x00, 0x00, 0x00, 0x02, 0x78, 0x9c,
	                               0x63, 0x60, 0xf8, 0xcf, 0x00, 0x44, 0x00, 0x07, 0x00, 0x01, 0xff, 0x73, 0xa7, 0xee,
	                               0xa8, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
	test_multi_image_edit(t, root, "animation.png", dd_view_of(apng, sizeof apng), identities);

	static const uint16_t pixels16[8] = {0xf123u, 0x4010u, 0x2050u, 0xffffu, 0x1050u, 0x2060u, 0xfff0u, 0xffffu};
	const dd_image_view high_depth = {.pixels = (const uint8_t*)pixels16,
	                                  .stride = (int32_t)sizeof pixels16,
	                                  .width = 2,
	                                  .height = 1,
	                                  .format = DD_PIXEL_RGBX16};
	const lf_embedded_metadata none_md = {0};
	dd_arena deep_arena;
	dd_arena_init_growable(&deep_arena, iw3_alloc(), 4096);
	dd_memory_file deep_mem;
	dd_memory_file_growable(&deep_mem, &deep_arena);
	const dd_file_writer deep_writer = dd_memory_file_writer(&deep_mem);
	const dd_status deep_status = lf_encode_png(&high_depth, &none_md, iw3_alloc(), NULL, &deep_writer, NULL, NULL);
	const dd_view_u8 deep_bytes = dd_memory_file_bytes(&deep_mem);
	iw3_check(t, deep_status == DD_OK && deep_bytes.len > 0, "the 16-bit PNG fixture can be encoded");
	if (deep_bytes.len > 0)
	{
		test_multi_image_edit(t, root, "16-bit.png", deep_bytes, identities);
	}
	dd_arena_free(&deep_arena);

	if (local_hist != NULL)
	{
		(void)iw3_undo_set_history(prev_hist);
		iw3_undo_history_destroy(local_hist);
	}
	(void)remove_dir_all(root, NULL);
}

/* ---- UI snapshot & path helpers ------------------------------------------------------------------------------- */

static dd_string shortened_tail(dd_string path, char* buf, size_t cap)
{
	size_t last_sep = SIZE_MAX;
	for (size_t i = 0; i < path.len; ++i)
	{
		if (path.p[i] == '\\' || path.p[i] == '/')
		{
			last_sep = i;
		}
	}
	if (last_sep == SIZE_MAX)
	{
		return iw3_text_copy(dd_slice_of((uint8_t*)buf, cap), path);
	}
	const int n = snprintf(buf, cap, "...%.*s", (int)(path.len - last_sep), (const char*)(path.p + last_sep));
	return n > 0 && (size_t)n < cap ? dd_string_make((const uint8_t*)buf, (size_t)n) : iw3_string_empty();
}

static const ui_snapshot* take_snapshot(ui_window* w, dd_pack* pack)
{
	memset(pack, 0, sizeof *pack);
	pack->alloc = iw3_alloc();
	const ui_snapshot* snap = NULL;
	if (w != NULL && ui_window_snapshot(w, pack, &snap) == DD_OK)
	{
		return snap;
	}
	return NULL;
}

static void free_snapshot(const ui_snapshot* snap, const dd_pack* pack)
{
	if (pack->allocated && snap != NULL)
	{
		dd_block_free(&snap->block, pack->alloc);
	}
}

static const ui_snapshot_node* snap_find_command(const ui_snapshot* snap, uint32_t cmd)
{
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		if (nodes.p[i].command == cmd)
		{
			return &nodes.p[i];
		}
	}
	return NULL;
}

static const ui_snapshot_node* snap_find_name(const ui_snapshot* snap, const char* name)
{
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	const dd_string wanted = iw3_cs(name);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		if (dd_string_eq(ui_snapshot_string(snap, nodes.p[i].name), wanted))
		{
			return &nodes.p[i];
		}
	}
	return NULL;
}

static const ui_snapshot_node* snap_find_kind(const ui_snapshot* snap, uint32_t kind)
{
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		if (nodes.p[i].kind == kind)
		{
			return &nodes.p[i];
		}
	}
	return NULL;
}

/* ---- test_window_bars ---------------------------------------------------------------------------------------- */

static ui_view* frame_view(iw3_view_type type)
{
	const iw3_view_ops* ops = iw3_frame_view_ops(type);
	return ops != NULL && ops->view != NULL ? ops->view() : NULL;
}

static bool bar_shown(ui_view* view, uint32_t id)
{
	const ui_control* control = ui_state(view, id);
	return (control->flags & UI_HIDDEN) == 0;
}

/* Resizing used to drop playback and the parent button while leaving lower-priority shortcuts. */
static void check_bar_resize(dd_test* t)
{
	ui_view* title = iw3_toolbar_title_view();
	ui_view* status = iw3_toolbar_status_view();
	ui_event resize = {.type = UI_EV_RESIZED};
	resize.in.size.width = 500;
	(void)iw3_toolbar_title_fn(NULL, title, &resize, NULL);
	iw3_check(t,
	          bar_shown(title, IW3_TITLE_PARENT) && !bar_shown(title, IW3_TITLE_FAVORITE) &&
	              !bar_shown(title, IW3_TITLE_FORWARD),
	          "the parent button outlasts Favorite and Forward");
	resize.in.size.width = 320;
	(void)iw3_toolbar_title_fn(NULL, title, &resize, NULL);
	(void)iw3_toolbar_status_fn(NULL, status, &resize, NULL);
	iw3_check(t,
	          bar_shown(title, IW3_TITLE_BACK) && bar_shown(title, IW3_TITLE_ADDRESS) &&
	              bar_shown(title, IW3_TITLE_MENU) && bar_shown(title, IW3_TITLE_CLOSE) &&
	              !bar_shown(title, IW3_TITLE_PARENT),
	          "navigation essentials survive the narrowest layout");
	iw3_check(t,
	          bar_shown(status, IW3_STATUS_PLAYBACK) && !bar_shown(status, IW3_STATUS_TOOLS) &&
	              !bar_shown(status, IW3_STATUS_ITEM_SIZE),
	          "playback outlasts secondary shortcuts");
	resize.in.size.width = 1600;
	(void)iw3_toolbar_title_fn(NULL, title, &resize, NULL);
	(void)iw3_toolbar_status_fn(NULL, status, &resize, NULL);
	iw3_check(t,
	          bar_shown(title, IW3_TITLE_FAVORITE) && bar_shown(title, IW3_TITLE_OPEN_FOLDER) &&
	              bar_shown(status, IW3_STATUS_TOOLS) && bar_shown(status, IW3_STATUS_ITEM_SIZE),
	          "expanding restores the shortcuts");
}

void iw3_test_frame_view_definitions(dd_test* t)
{
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "the frame view definitions have a synthetic window");
	if (fx == NULL)
	{
		return;
	}
	ui_window* w = fx->window.w;
	static const ui_slot slots[] = {
		{.slot = IW3_SLOT_TITLE, .dock = UI_FILL},    {.slot = IW3_SLOT_STATUS, .dock = UI_FILL},
		{.slot = IW3_SLOT_MODE_BAR, .dock = UI_FILL}, {.slot = IW3_SLOT_FOLDER_TREE, .dock = UI_FILL},
		{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL},
	};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});

	ui_view* items = frame_view(IW3_VIEW_TYPE_ITEMS);
	iw3_check(t, items != NULL && frame_view(IW3_VIEW_TYPE_MEDIA) == items, "Items and Media share one frame block");
	const struct
	{
		const char* name;
		uint32_t slot;
		ui_view* view;
	} blocks[] = {
		{"Title", IW3_SLOT_TITLE, iw3_toolbar_title_view()},
		{"Status", IW3_SLOT_STATUS, iw3_toolbar_status_view()},
		{"Mode bar", IW3_SLOT_MODE_BAR, iw3_mode_bar_view()},
		{"Folder tree", IW3_SLOT_FOLDER_TREE, iw3_folder_tree_view()},
		{"Items and Media", IW3_SLOT_CLIENT, items},
		{"Edit", IW3_SLOT_CLIENT, frame_view(IW3_VIEW_TYPE_EDIT)},
		{"Convert", IW3_SLOT_CLIENT, frame_view(IW3_VIEW_TYPE_CONVERT)},
		{"Rename", IW3_SLOT_CLIENT, frame_view(IW3_VIEW_TYPE_RENAME)},
		{"Presentation", IW3_SLOT_CLIENT, iw3_view_presentation_ops.view()},
	};
	for (size_t i = 0; i < sizeof blocks / sizeof blocks[0]; ++i)
	{
		iw3_section(t, blocks[i].name);
		ui_view* const view = blocks[i].view;
		const uint32_t slot = blocks[i].slot;
		const bool detached = view != NULL && !ui_view_shown(view);
		iw3_check(t, detached, "the block is detached so the first-show validator runs, not the move path");
		if (detached)
		{
			/* The core validates the real block before dispatching any application events. */
			iw3_check(t, ui_window_set_view(w, slot, view, NULL, NULL) == DD_OK && ui_view_shown(view),
			          "the view mounts through the core without invoking application callbacks");
			iw3_check(t, ui_window_set_view(w, slot, NULL, NULL, NULL) == DD_OK && !ui_view_shown(view),
			          "closing the slot detaches the original block");
		}
	}
	check_bar_resize(t);
	iw3_ui_test_end(fx);
}

static void check_dialog_view(void* ctx, ui_view* view, const ui_view* initial)
{
	iw3_ui_test_fixture* fx = ctx;
	iw3_section(fx->t, (const char*)initial->name.p);
	const bool detached = !ui_view_shown(view);
	iw3_check(fx->t, detached, "the actual dialog block is detached before its first show");
	if (!detached)
	{
		return;
	}
	*view = *initial;
	const uint32_t opens = fx->host.popup_opens;
	const uint32_t closes = fx->host.popup_closes;
	const ui_dialog_desc desc = {.title = initial->name, .size = {480.0f, 0.0f}, .flags = UI_DIALOG_MODAL};
	const dd_status shown = ui_dialog_show(fx->window.w, view, NULL, NULL, &desc);
	iw3_check(fx->t, shown == DD_OK && ui_view_shown(view) && fx->host.popup_opens == opens + 1u,
	          "the real dialog passes first-show validation through the synthetic popup host");
	ui_view_close(view);
	iw3_check(fx->t, !ui_view_shown(view) && fx->host.popup_closes == closes + 1u,
	          "closing the synthetic popup detaches the original block");
}

static bool check_caption_close(iw3_ui_test_fixture* fx, const ui_view* view, dd_string title, bool right,
                                ld_point* out)
{
	(void)iw3_ui_test_frame(&fx->window);
	const iw3_ui_test_popup* popup = NULL;
	for (size_t i = 0; i < IW3_TEST_UI_POPUPS; ++i)
	{
		const iw3_ui_test_popup* const p = &fx->host.popups[i];
		if (p->open && p->popup == view->surface)
		{
			popup = p;
			break;
		}
	}
	iw3_check(fx->t,
	          popup != NULL && popup->kind == UI_POPUP_DIALOG && (popup->flags & UI_POPUP_DRAWN_CAPTION) != 0 &&
	              (popup->flags & UI_POPUP_MODAL) != 0 && dd_string_eq(iw3_cs(popup->title), title),
	          "the app opts its modal into drawn chrome and keeps the title metadata");
	dd_pack pack;
	ui_window* const w = fx->window.w;
	const ui_snapshot* const snap = take_snapshot(w, &pack);
	const ui_snapshot_node* close = NULL;
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* const node = &nodes.p[i];
		if (node->kind == UI_BUTTON && node->surface == view->surface &&
		    dd_string_eq(ui_snapshot_string(snap, node->name), iw3_cs("Close")) &&
		    (close == NULL || node->y < close->y))
		{
			close = node;
		}
	}
	const bool usable = popup != NULL && close != NULL && close->surface == view->surface && close->kind == UI_BUTTON &&
	                    (close->actions & UI_CAN_PRESS) != 0 && close->width > 0 && close->height > 0 && close->x > 0 &&
	                    (right ? close->x + close->width >= popup->bounds.right - popup->bounds.left - 20
	                           : close->x <= 20) &&
	                    close->y > 0 && close->y <= 20;
	iw3_check(fx->t, usable, "Close is a visible, labelled button inset at the expected end of the caption");
	if (usable)
	{
		*out = (ld_point){close->x + close->width / 2, close->y + close->height / 2};
		if (right)
		{
			const ui_snapshot_node* heading = snap_find_kind(snap, UI_LABEL);
			const ui_snapshot_node* cancel = snap_find_name(snap, "Cancel");
			iw3_check(fx->t,
			          heading != NULL && heading->x <= 20 && heading->y <= out->y &&
			              heading->y + heading->height >= out->y && cancel != NULL &&
			              cancel->surface == view->surface && cancel->y > out->y,
			          "the title starts at the left of the Close row and the footer actions sit below it");
		}
		const ui_box_state* caption = NULL;
		for (size_t i = 0; i < view->count; ++i)
		{
			const ui_def* const def = &view->def[i];
			if (def->kind == UI_ROW && (def->flags & UI_CAPTION) != 0 && def->state != 0)
			{
				caption = (const ui_box_state*)((const uint8_t*)view + def->state);
				break;
			}
		}
		const ld_point blank = {(popup->bounds.right - popup->bounds.left) * 3 / 4, out->y};
		const float scale = view->scale;
		iw3_check(fx->t,
		          caption != NULL && scale > 0.0f && (right ? blank.x < close->x : blank.x > close->x + close->width) &&
		              ld_rectf_contains(caption->control.bounds, (ld_pointf){(float)blank.x / scale - view->bounds.x,
		                                                                     (float)blank.y / scale - view->bounds.y}),
		          "the marked caption row leaves an empty drag area beside Close");
		const ui_snapshot_node* const edit = snap_find_kind(snap, UI_EDIT);
		if (edit != NULL && edit->surface == view->surface)
		{
			iw3_check(fx->t, edit->y >= close->y + close->height && (edit->actions & UI_CAN_FOCUS) != 0,
			          "the chooser edit stays below the caption and can take focus");
		}
	}
	free_snapshot(snap, &pack);
	return usable;
}

static void press_dialog_button(ui_window* w, uint32_t surface, ld_point at)
{
	ui_input pointer = {.kind = UI_IN_POINTER_DOWN,
	                    .via = UI_VIA_POINTER,
	                    .surface = surface,
	                    .button = UI_POINTER_LEFT,
	                    .clicks = 1,
	                    .at = {(float)at.x, (float)at.y}};
	(void)ui_window_input(w, &pointer);
	pointer.kind = UI_IN_POINTER_UP;
	(void)ui_window_input(w, &pointer);
}

typedef struct dialog_cancel_result
{
	size_t calls;
	uint32_t button;
} dialog_cancel_result;

static void record_dialog_cancel(void* ctx, uint32_t button)
{
	dialog_cancel_result* const result = ctx;
	result->calls += 1;
	result->button = button;
}

static void check_dialog_cancel_semantics(dd_test* t, ui_window* w)
{
	iw3_section(t, "Generic Escape");
	iw3_dialog_spec about;
	iw3_about_dialog_spec(&about);
	const iw3_dialog_spec confirm = {
		.title = DD_STR("Save changes"),
		.buttons = {IW3_DIALOG_YES, IW3_DIALOG_NO, IW3_DIALOG_CANCEL},
	};
	const iw3_dialog_spec* const specs[] = {&about, &confirm, &confirm, &about};
	const char* const buttons[] = {NULL, NULL, "Cancel", "Visit https://imagewalker.com/"};
	const uint32_t expected[] = {IW3_DIALOG_CANCEL, IW3_DIALOG_CANCEL, IW3_DIALOG_CANCEL, IW3_DIALOG_CUSTOM1};
	const char* const checks[] = {
		"Escape dismisses About without selecting the website action",
		"Escape cancels a three-button confirmation rather than selecting No",
		"the explicit Cancel button still cancels",
		"the explicit website button still selects the website action",
	};
	for (size_t i = 0; i < sizeof specs / sizeof specs[0]; ++i)
	{
		dialog_cancel_result result = {0};
		const dd_status shown = iw3_dialog_show_ex(w, specs[i], (iw3_dialog_extra_list){0}, NULL, record_dialog_cancel,
		                                           &result);
		ui_view* const v = iw3_dialog_current();
		iw3_check(t, shown == DD_OK && v != NULL, "the real dialog opens with an intercepted result");
		if (shown != DD_OK || v == NULL)
		{
			return;
		}
		if (buttons[i] == NULL)
		{
			const ui_input esc = {.kind = UI_IN_KEY_DOWN,
			                      .via = UI_VIA_KEY,
			                      .surface = v->surface,
			                      .key = UI_KEY_ESCAPE};
			(void)ui_window_input(w, &esc);
		}
		else
		{
			dd_pack pack;
			const ui_snapshot* const snap = take_snapshot(w, &pack);
			const ui_snapshot_node* const button = snap_find_name(snap, buttons[i]);
			if (button != NULL)
			{
				const ui_action press = {.kind = UI_DO_PRESS,
				                         .via = UI_VIA_TEST,
				                         .view = button->view,
				                         .id = button->id};
				(void)ui_window_act(w, &press);
			}
			free_snapshot(snap, &pack);
		}
		iw3_check(t, result.calls == 1 && result.button == expected[i] && iw3_dialog_current() == NULL, checks[i]);
		if (ui_view_shown(v))
		{
			ui_view_close(v);
		}
	}
}

static void check_generic_caption(iw3_ui_test_fixture* fx)
{
	iw3_section(fx->t, "Generic caption");
	ui_window* const w = fx->window.w;
	const iw3_dialog_spec spec = {.title = DD_STR("Confirm action"),
	                              .text = DD_STR("Continue?"),
	                              .buttons = {IW3_DIALOG_OK, IW3_DIALOG_CANCEL},
	                              .default_button = IW3_DIALOG_OK};
	const uint16_t keys[] = {0, UI_KEY_ENTER, UI_KEY_ESCAPE, 0};
	const char* const checks[] = {
		"the caption Close returns Cancel",
		"Enter accepts the default OK",
		"Escape returns Cancel",
		"the explicit body Cancel returns Cancel",
	};
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i)
	{
		dialog_cancel_result result = {0};
		const dd_status shown = iw3_dialog_show_ex(w, &spec, (iw3_dialog_extra_list){0}, NULL, record_dialog_cancel,
		                                           &result);
		ui_view* const v = iw3_dialog_current();
		iw3_check(fx->t, shown == DD_OK && v != NULL, "the real confirmation opens for each dismissal route");
		if (shown != DD_OK || v == NULL)
		{
			return;
		}
		if (i == 0)
		{
			ld_point at = {0};
			if (check_caption_close(fx, v, spec.title, true, &at))
			{
				press_dialog_button(w, v->surface, at);
			}
		}
		else if (keys[i] == 0)
		{
			(void)iw3_ui_test_frame(&fx->window);
			dd_pack pack;
			const ui_snapshot* const snap = take_snapshot(w, &pack);
			const ui_snapshot_node* const ok = snap_find_name(snap, "OK");
			const ui_snapshot_node* const cancel = snap_find_name(snap, "Cancel");
			const ui_snapshot_node* const close = snap_find_name(snap, "Close");
			const ui_input tab = {.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .surface = v->surface, .key = UI_KEY_TAB};
			iw3_check(fx->t,
			          ok != NULL && cancel != NULL && v->focus == ok->id && ui_window_input(w, &tab) &&
			              v->focus == cancel->id && ui_window_input(w, &tab) && v->focus == ok->id,
			          "only OK and Cancel take Tab, starting on OK");
			const bool footer = cancel != NULL && close != NULL && cancel->surface == v->surface &&
			                    cancel->y >= close->y + close->height && (cancel->actions & UI_CAN_PRESS) != 0;
			iw3_check(fx->t, footer,
			          "the explicit Cancel remains a pressable body control below "
			          "the caption");
			if (footer)
			{
				press_dialog_button(w, v->surface,
				                    (ld_point){cancel->x + cancel->width / 2, cancel->y + cancel->height / 2});
			}
			free_snapshot(snap, &pack);
		}
		else
		{
			const ui_input key = {.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .surface = v->surface, .key = keys[i]};
			(void)ui_window_input(w, &key);
		}
		const uint32_t expected = keys[i] == UI_KEY_ENTER ? IW3_DIALOG_OK : IW3_DIALOG_CANCEL;
		iw3_check(fx->t,
		          !ui_view_shown(v) && iw3_dialog_current() == NULL && result.calls == 1 && result.button == expected,
		          checks[i]);
		if (ui_view_shown(v))
		{
			ui_view_close(v);
		}
	}
}

static void check_about_dialog(dd_test* t, iw3_ui_test_fixture* fx)
{
	iw3_section(t, "About");
	draw_textures* table = NULL;
	const dd_status tex_status = draw_textures_create(&(draw_textures_config){.slots = 1, .alloc = t->alloc}, t->alloc,
	                                                  &table);
	iw3_check(t, tex_status == DD_OK, "About has an isolated texture table");
	if (tex_status != DD_OK)
	{
		return;
	}
	static const uint8_t pixels[] = {0xb7, 0x60, 0x80, 0xff};
	iw3_dialog_spec spec;
	iw3_about_dialog_spec(&spec);
	spec.about_logo = (dd_image_view){.pixels = pixels, .width = 1, .height = 1, .stride = 4, .format = DD_PIXEL_BGRA8};
	ui_window* const w = fx->window.w;
	const dd_status shown = iw3_dialog_show_ex(w, &spec, (iw3_dialog_extra_list){0}, table, NULL, NULL);
	const ui_view* const dialog = iw3_dialog_current();
	iw3_check(t, shown == DD_OK && dialog != NULL && draw_textures_count(table) == 1,
	          "the real About dialog owns its logo texture");
	draw_texture_ref logo = {0};
	if (dialog != NULL && iw3_ui_test_frame(&fx->window))
	{
		for (size_t i = 0; i < fx->window.last.layer_count; ++i)
		{
			const ui_layer* const layer = &fx->window.last.layers[i];
			if (layer->key == dialog->layer && layer->surface == dialog->surface && layer->list != NULL)
			{
				const draw_cmd_view commands = draw_list_commands(layer->list);
				for (size_t j = 0; j < commands.len; ++j)
				{
					if (commands.p[j].op == DRAW_OP_IMAGE)
					{
						logo = commands.p[j].p.image.texture;
					}
				}
				break;
			}
		}
	}
	const dd_image_view* const drawn = draw_textures_get(table, logo);
	iw3_check(t, drawn != NULL && drawn->pixels != pixels && drawn->pixels[0] == pixels[0],
	          "About paints from its own copy of the logo");
	dd_pack pack;
	const ui_snapshot* const snap = take_snapshot(w, &pack);
	const ui_snapshot_node* const picture = snap_find_kind(snap, UI_PICTURE);
	const ui_snapshot_node* const title = snap_find_name(snap, "ImageWalker 3.0");
	const ui_snapshot_node* const version = snap_find_name(snap, (const char*)iw3_app_version_text().p);
	const ui_snapshot_node* const info = snap_find_name(snap, "About");
	const ui_snapshot_node* const links = snap_find_name(snap, "Links");
	iw3_check(t,
	          picture != NULL && picture->width > 0 && title != NULL && version != NULL &&
	              picture->x + picture->width <= title->x && title->x == version->x && title->y < version->y &&
	              picture->y < version->y + version->height && picture->y + picture->height > title->y,
	          "the logo is to the left of the title and version");
	iw3_check(t,
	          info != NULL && links != NULL && title != NULL && info->y > title->y && links->y > info->y &&
	              info->x > title->x && links->x > title->x && info->x + info->width == links->x + links->width,
	          "both section headings finish at the right edge");
	const ui_snapshot_node* caption_close = NULL;
	const ui_snapshot_node* action_close = NULL;
	size_t close_count = 0;
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* const node = &nodes.p[i];
		if (node->kind == UI_BUTTON && dd_string_eq(ui_snapshot_string(snap, node->name), iw3_cs("Close")))
		{
			++close_count;
			if (caption_close == NULL || node->y < caption_close->y)
			{
				caption_close = node;
			}
			if (action_close == NULL || node->y > action_close->y)
			{
				action_close = node;
			}
		}
	}
	iw3_check(t,
	          close_count == 2 && caption_close != NULL && action_close != NULL && picture != NULL &&
	              caption_close->y < picture->y && action_close->y > links->y && iw3_dialog_button_count() == 3 &&
	              dd_string_eq(iw3_dialog_button_text(1), spec.button_text[1]) &&
	              dd_string_eq(iw3_dialog_button_text(2), spec.button_text[2]),
	          "About keeps caption Close as window chrome and puts its semantic Close below the links");
	const dd_status pressed = action_close != NULL ? ui_window_act(w, &(ui_action){.kind = UI_DO_PRESS,
	                                                                               .via = UI_VIA_TEST,
	                                                                               .view = action_close->view,
	                                                                               .id = action_close->id})
	                                               : DD_NOT_FOUND;
	free_snapshot(snap, &pack);
	iw3_check(t,
	          pressed == DD_OK && iw3_dialog_current() == NULL && draw_textures_count(table) == 0 &&
	              draw_textures_get(table, logo) == NULL,
	          "the footer Close action detaches About and releases its logo");
	const iw3_dialog_spec next = {.title = DD_STR("Replacement")};
	const dd_status reopened = iw3_dialog_show_ex(w, &spec, (iw3_dialog_extra_list){0}, table, NULL, NULL);
	const dd_status replaced = iw3_dialog_show_ex(w, &next, (iw3_dialog_extra_list){0}, NULL, NULL, NULL);
	iw3_check(t,
	          reopened == DD_OK && replaced == DD_OK && draw_textures_count(table) == 0 &&
	              dd_string_eq(iw3_dialog_title(), next.title),
	          "replacing About also releases its logo without affecting ordinary "
	          "dialogs");
	if (iw3_dialog_current() != NULL)
	{
		ui_view_close(iw3_dialog_current());
	}
	draw_textures_destroy(table, t->alloc);
}

void iw3_test_dialog_view_definitions(dd_test* t)
{
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "the dialog definitions have a synthetic window");
	if (fx == NULL)
	{
		return;
	}
	iw3_app_dialogs_test_views(check_dialog_view, fx);
	iw3_dialog_test_views(check_dialog_view, fx);
	check_dialog_cancel_semantics(t, fx->window.w);
	check_generic_caption(fx);
	check_about_dialog(t, fx);

	iw3_section(t, "standalone_document");
	iw3_document_view* doc = dd_alloc(t->alloc, sizeof *doc);
	const bool initialized = doc != NULL && iw3_document_view_init(doc, iw3_cs("standalone_document")) == DD_OK;
	iw3_check(t, initialized, "the standalone document block initializes without loading a file");
	if (initialized)
	{
		iw3_check(t, !ui_view_shown(&doc->view), "the standalone document block starts detached");
		static const ui_slot slot = {.slot = IW3_SLOT_CLIENT, .dock = UI_FILL};
		ui_window* w = fx->window.w;
		ui_window_set_slots(w, (ui_slot_list){&slot, 1});
		iw3_check(t,
		          ui_window_set_view(w, IW3_SLOT_CLIENT, &doc->view, NULL, NULL) == DD_OK && ui_view_shown(&doc->view),
		          "the real document block passes first-show validation without a bound file");
		iw3_check(t, ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL) == DD_OK && !ui_view_shown(&doc->view),
		          "the standalone document block can be detached");
	}
	iw3_ui_test_end(fx);
	if (doc != NULL)
	{
		iw3_document_view_free(doc);
		dd_free(t->alloc, doc, sizeof *doc);
	}
}

typedef struct chooser_result
{
	size_t calls;
	bool accepted;
	bool detached;
	bool handed_off_selection;
	char value[IW3_PATH_CAP];
} chooser_result;

static void chooser_folder_picked(void* ctx, bool accepted, dd_string destination, bool open_destination)
{
	chooser_result* r = ctx;
	(void)open_destination;
	++r->calls;
	r->accepted = accepted;
	r->detached = iw3_dialog_current() == NULL;
	iw3_text_copy(dd_slice_of(r->value, sizeof r->value), destination);
}

static void chooser_program_picked(void* ctx, dd_string name, dd_view_string selected)
{
	chooser_result* r = ctx;
	++r->calls;
	r->detached = iw3_dialog_current() == NULL;
	r->handed_off_selection = selected.len == 1 && dd_string_eq(selected.p[0], iw3_cs("synthetic-selection.jpg"));
	iw3_text_copy(dd_slice_of(r->value, sizeof r->value), name);
}

static const ui_def* chooser_control(const ui_view* view, ui_kind kind, uint32_t flags)
{
	for (uint32_t i = 0; i < view->count; ++i)
	{
		const ui_def* d = &view->def[i];
		if (d->kind == kind && (d->flags & flags) == flags)
		{
			return d;
		}
	}
	return NULL;
}

static bool chooser_key(ui_window* w, const ui_view* view, uint16_t key, uint16_t mods)
{
	return ui_window_input(
		w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .surface = view->surface, .key = key, .mods = mods});
}

static bool chooser_text(ui_window* w, const ui_view* view, dd_string text)
{
	(void)chooser_key(w, view, 'A', UI_MOD_CTRL);
	return ui_window_input(w,
	                       &(ui_input){.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .surface = view->surface, .text = text});
}

static void test_folder_chooser_input(dd_test* t, ui_window* w)
{
	iw3_section(t, "Copy/Move folder search");
	char a[64], b[64], parent_buf[64], seed_buf[64];
	const dd_string paths[] = {iw3_test_fixture_path("C:\\DialogChoice\\Alpha", dd_slice_of(a, sizeof a)),
	                           iw3_test_fixture_path("C:\\DialogChoice\\Beta", dd_slice_of(b, sizeof b))};
	const dd_view_string candidates = {paths, 2};
	const dd_string parent = iw3_test_fixture_path("C:\\DialogChoice", dd_slice_of(parent_buf, sizeof parent_buf));
	const dd_string seed = iw3_test_fixture_path("C:\\Other", dd_slice_of(seed_buf, sizeof seed_buf));
	chooser_result result = {0};
	ui_view* v = iw3_dialog_test_folder_search(w, candidates, seed, chooser_folder_picked, &result);
	iw3_check(t, v != NULL, "the real folder dialog opens on the synthetic host");
	if (v == NULL)
	{
		return;
	}
	const ui_def* edit = chooser_control(v, UI_EDIT, 0);
	const ui_def* list = chooser_control(v, UI_LIST, 0);
	const ui_def* browse = chooser_control(v, UI_BUTTON, UI_TOOLTIP);
	const ui_def* accept = chooser_control(v, UI_BUTTON, UI_PRIMARY);
	const bool controls = edit != NULL && list != NULL && browse != NULL && accept != NULL;
	iw3_check(t, controls, "the folder dialog has an edit, list, Browse and a primary button");
	if (!controls)
	{
		ui_view_close(v);
		return;
	}
	const ui_list_state* rows = (const ui_list_state*)((const uint8_t*)v + list->state);
	const char* text = (const char*)v + edit->buffer;
	iw3_check(t, v->focus == edit->id && rows->items.focus == 1,
	          "fresh focus is in the edit with the first match highlighted");
	const ui_edit_state* search = (const ui_edit_state*)((const uint8_t*)v + edit->state);
	iw3_check(t,
	          search->line.anchor == 0 && search->line.caret == seed.len && (browse->flags & UI_BUTTON_ICON_ONLY) != 0,
	          "the seeded path is selected for replacement and Browse is icon-only");
	iw3_check(t,
	          chooser_key(w, v, UI_KEY_DOWN, 0) && v->focus == edit->id && rows->items.focus == 2 &&
	              iw3_path_equal(iw3_cs(text), paths[1]) && result.calls == 0,
	          "Down from the edit picks a folder without accepting");
	iw3_check(t, chooser_key(w, v, UI_KEY_UP, 0) && rows->items.focus == 1 && iw3_path_equal(iw3_cs(text), paths[0]),
	          "Up from the edit returns to the previous folder");

	iw3_check(t,
	          chooser_text(w, v, parent) && rows->items.focus == 1 &&
	              !iw3_path_equal(iw3_folder_search_row_path(rows->items.focus), parent),
	          "the explicitly typed destination differs from the focused matching row");
	iw3_check(t, chooser_key(w, v, UI_KEY_TAB, 0) && ui_view_shown(v) && v->focus != edit->id && result.calls == 0,
	          "Tab leaves the changed edit without transferring");
	const dd_status browsed = ui_window_act(w, &(ui_action){.kind = UI_DO_PRESS,
	                                                        .via = UI_VIA_TEST,
	                                                        .view = v->index,
	                                                        .id = browse->id});
	iw3_check(t, browsed == DD_OK && ui_view_shown(v) && result.calls == 0,
	          "Browse is intercepted and cannot transfer or open a native chooser");
	(void)ui_focus(v, edit->id);
	(void)chooser_key(w, v, UI_KEY_ENTER, 0);
	iw3_check(t,
	          result.calls == 1 && result.accepted && result.detached && iw3_path_equal(iw3_cs(result.value), parent),
	          "Enter accepts the typed path over the focused row, after closing");
	if (ui_view_shown(v))
	{
		ui_view_close(v);
	}

	result = (chooser_result){0};
	v = iw3_dialog_test_folder_search(w, candidates, seed, chooser_folder_picked, &result);
	iw3_check(t, v != NULL && v->focus == edit->id && rows->items.focus == 1, "reopening resets edit and list focus");
	if (v != NULL)
	{
		const dd_status opened = ui_window_act(
			w, &(ui_action){.kind = UI_DO_OPEN, .via = UI_VIA_AGENT, .view = v->index, .id = list->id, .key = 2});
		iw3_check(t,
		          opened == DD_OK && result.calls == 1 && result.accepted && result.detached &&
		              iw3_path_equal(iw3_cs(result.value), paths[1]),
		          "explicit row activation uses that row rather than the seeded path or focus");
		if (ui_view_shown(v))
		{
			ui_view_close(v);
		}
	}

	result = (chooser_result){0};
	v = iw3_dialog_test_folder_search(w, candidates, seed, chooser_folder_picked, &result);
	if (v != NULL)
	{
		const dd_status set = ui_window_act(w, &(ui_action){.kind = UI_DO_SET_TEXT,
		                                                    .via = UI_VIA_AGENT,
		                                                    .view = v->index,
		                                                    .id = edit->id,
		                                                    .text = parent});
		iw3_check(t, set == DD_OK && ui_view_shown(v) && result.calls == 0,
		          "setting the folder text programmatically does not transfer");
		const dd_status pressed = ui_window_act(w, &(ui_action){.kind = UI_DO_PRESS,
		                                                        .via = UI_VIA_AGENT,
		                                                        .view = v->index,
		                                                        .id = accept->id});
		iw3_check(t,
		          pressed == DD_OK && result.calls == 1 && result.accepted && result.detached &&
		              iw3_path_equal(iw3_cs(result.value), parent),
		          "the explicit primary button accepts the programmatically supplied path once");
		if (ui_view_shown(v))
		{
			ui_view_close(v);
		}
	}
	else
	{
		iw3_check(t, false, "the folder dialog reopens for explicit-button testing");
	}

	result = (chooser_result){0};
	v = iw3_dialog_test_folder_search(w, candidates, iw3_string_empty(), chooser_folder_picked, &result);
	if (v != NULL)
	{
		(void)chooser_text(w, v, iw3_cs("C:relative"));
		(void)chooser_key(w, v, UI_KEY_ENTER, 0);
	}
	iw3_check(t, v != NULL && result.calls == 0 && ui_view_shown(v),
	          "Enter does not accept a drive-relative destination");
	if (v != NULL && ui_view_shown(v))
	{
		(void)chooser_key(w, v, UI_KEY_ESCAPE, 0);
	}
	iw3_check(t, result.calls == 1 && !result.accepted && result.detached && result.value[0] == '\0',
	          "Escape in the edit cancels with no destination");
	if (v != NULL && ui_view_shown(v))
	{
		ui_view_close(v);
	}

	result = (chooser_result){0};
	v = iw3_dialog_test_folder_search(w, candidates, seed, chooser_folder_picked, &result);
	if (v != NULL)
	{
		(void)ui_window_input(w, &(ui_input){.kind = UI_IN_CLOSED, .surface = v->surface});
	}
	iw3_check(t, v != NULL && result.calls == 1 && !result.accepted && result.detached,
	          "closing the popup cancels without accepting its seeded path");
	if (v != NULL && ui_view_shown(v))
	{
		ui_view_close(v);
	}
}

static void test_open_with_input(dd_test* t, iw3_ui_test_fixture* fx)
{
	ui_window* const w = fx->window.w;
	iw3_section(t, "Open With");
	const dd_string names[] = {DD_STR("Alpha"), DD_STR("Beta"), DD_STR("Beta Viewer")};
	const dd_view_string choices = {names, 3};
	chooser_result result = {0};
	ui_view* v = iw3_dialog_test_open_with(w, choices, chooser_program_picked, &result);
	iw3_check(t, v != NULL, "the real Open With chooser opens on the synthetic host");
	if (v == NULL)
	{
		return;
	}
	const ui_def* edit = chooser_control(v, UI_EDIT, 0);
	const ui_def* list = chooser_control(v, UI_LIST, 0);
	const ui_def* accept = chooser_control(v, UI_BUTTON, UI_PRIMARY);
	const bool controls = edit != NULL && list != NULL && accept != NULL;
	iw3_check(t, controls, "the Open With chooser has an edit, list and primary button");
	if (!controls)
	{
		ui_view_close(v);
		return;
	}
	const ui_list_state* rows = (const ui_list_state*)((const uint8_t*)v + list->state);
	iw3_check(t, v->focus == edit->id && rows->items.focus == 1, "the filter starts focused above the first result");
	const dd_status set = ui_window_act(w, &(ui_action){.kind = UI_DO_SET_TEXT,
	                                                    .via = UI_VIA_AGENT,
	                                                    .view = v->index,
	                                                    .id = edit->id,
	                                                    .text = DD_STR("Beta")});
	iw3_check(t, set == DD_OK && ui_view_shown(v) && rows->items.binding.count == 2 && result.calls == 0,
	          "programmatic edit commit filters results but never launches");
	(void)chooser_text(w, v, iw3_cs("beta"));
	iw3_check(t, chooser_key(w, v, UI_KEY_TAB, 0) && ui_view_shown(v) && v->focus == list->id && result.calls == 0,
	          "leaving the changed filter moves focus without launching");
	(void)ui_focus(v, edit->id);
	iw3_check(t, chooser_key(w, v, UI_KEY_PAGE_DOWN, 0) && v->focus == edit->id && rows->items.focus == 2,
	          "Page Down steps to the last filtered result without leaving the edit");
	(void)chooser_key(w, v, UI_KEY_ENTER, 0);
	iw3_check(t,
	          result.calls == 1 && result.detached && result.handed_off_selection &&
	              strcmp(result.value, "Beta Viewer") == 0,
	          "Enter hands off the highlighted matching app and original selection after close");
	if (ui_view_shown(v))
	{
		ui_view_close(v);
	}

	result = (chooser_result){0};
	v = iw3_dialog_test_open_with(w, choices, chooser_program_picked, &result);
	iw3_check(t, v != NULL && v->focus == edit->id && rows->items.focus == 1 && rows->items.binding.count == 3,
	          "reopening resets the previous filter and both kinds of focus");
	if (v != NULL)
	{
		const dd_status opened = ui_window_act(
			w, &(ui_action){.kind = UI_DO_OPEN, .via = UI_VIA_AGENT, .view = v->index, .id = list->id, .key = 2});
		iw3_check(t, opened == DD_OK && result.calls == 1 && result.detached && strcmp(result.value, "Beta") == 0,
		          "opening a nonfocused row launches that row, not the former default");
		if (ui_view_shown(v))
		{
			ui_view_close(v);
		}
	}

	result = (chooser_result){0};
	v = iw3_dialog_test_open_with(w, choices, chooser_program_picked, &result);
	if (v != NULL)
	{
		(void)chooser_text(w, v, iw3_cs("qqqqqqqq"));
		(void)chooser_key(w, v, UI_KEY_ENTER, 0);
	}
	iw3_check(t, v != NULL && ui_view_shown(v) && result.calls == 0, "Enter cannot accept a filter with no results");
	if (v != NULL && ui_view_shown(v))
	{
		const dd_status pressed = ui_window_act(w, &(ui_action){.kind = UI_DO_PRESS,
		                                                        .via = UI_VIA_TEST,
		                                                        .view = v->index,
		                                                        .id = accept->id});
		iw3_check(t, pressed == DD_OK && ui_view_shown(v) && result.calls == 0,
		          "the primary button also cannot accept a filter with no results");
		(void)chooser_key(w, v, UI_KEY_ESCAPE, 0);
	}
	iw3_check(t, v != NULL && !ui_view_shown(v) && result.calls == 0,
	          "Escape from the filter closes without launching");
	if (v != NULL && ui_view_shown(v))
	{
		ui_view_close(v);
	}

	v = iw3_dialog_test_open_with(w, choices, chooser_program_picked, &result);
	if (v != NULL)
	{
		(void)ui_window_input(w, &(ui_input){.kind = UI_IN_CLOSED, .surface = v->surface});
	}
	iw3_check(t, v != NULL && !ui_view_shown(v) && result.calls == 0 && iw3_dialog_current() == NULL,
	          "closing the popup does not launch its default result");
	if (v != NULL && ui_view_shown(v))
	{
		ui_view_close(v);
	}

	v = iw3_dialog_test_open_with(w, choices, chooser_program_picked, &result);
	ld_point at = {0};
	const bool close = v != NULL && v->focus == edit->id && check_caption_close(fx, v, iw3_cs("Open with"), true, &at);
	if (close)
	{
		press_dialog_button(w, v->surface, at);
	}
	iw3_check(t, close && !ui_view_shown(v) && result.calls == 0 && iw3_dialog_current() == NULL,
	          "with the filter still focused, the drawn Close dismisses without launching a result");
	if (v != NULL && ui_view_shown(v))
	{
		ui_view_close(v);
	}
}

void iw3_test_dialog_chooser_input(dd_test* t)
{
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "the choosers have a detached synthetic host");
	if (fx != NULL)
	{
		test_folder_chooser_input(t, fx->window.w);
		test_open_with_input(t, fx);
		iw3_ui_test_end(fx);
	}
}

static draw_texture_ref check_preview_commands(dd_test* t, iw3_ui_test_window* host, const ui_view* view,
                                               draw_textures* table, int32_t cell_size, size_t expected_fills)
{
	(void)iw3_ui_test_frame(host);
	draw_cmd_view cmds = {0};
	for (size_t i = 0; i < host->last.layer_count; ++i)
	{
		const ui_layer* layer = &host->last.layers[i];
		if (layer->key == view->layer && layer->surface == view->surface && layer->list != NULL)
		{
			cmds = draw_list_commands(layer->list);
			break;
		}
	}
	const draw_cmd* picture = NULL;
	size_t pictures = 0;
	for (size_t i = 0; i < cmds.len; ++i)
	{
		if (cmds.p[i].op == DRAW_OP_IMAGE)
		{
			picture = &cmds.p[i];
			++pictures;
		}
	}
	iw3_check(t, pictures == 1, "the real dialog paint emits exactly one thumbnail image");
	if (picture == NULL)
	{
		return (draw_texture_ref){0};
	}

	const draw_texture_ref ref = picture->p.image.texture;
	const dd_image_view* image = draw_textures_get(table, ref);
	const ld_rect dst = picture->p.image.dst;
	iw3_check(t, image != NULL && image->width == 16 && image->height == 8 && image->pixels[0] == 0xb7,
	          "the recorded texture resolves to the dialog's original thumbnail pixels");
	iw3_check(t, dst.right - dst.left == cell_size && dst.bottom - dst.top == cell_size / 2,
	          "the thumbnail is fitted to the square cell without stretching");
	size_t fills = 0;
	for (size_t i = 0; i < cmds.len; ++i)
	{
		if (cmds.p[i].owner == picture->owner && cmds.p[i].op == DRAW_OP_FILL_ROUNDED_RECT)
		{
			++fills;
		}
	}
	iw3_check(t, fills == expected_fills, "the strip keeps its background, cells and any overflow badge");
	return ref;
}

typedef struct delete_preview_result
{
	draw_textures* table;
	const iw3_image* image;
	size_t calls;
	uint32_t button;
	bool released;
} delete_preview_result;

static void record_delete_preview_result(void* ctx, uint32_t button)
{
	delete_preview_result* const result = ctx;
	++result->calls;
	result->button = button;
	result->released = iw3_dialog_current() == NULL && draw_textures_count(result->table) == 0 &&
	                   sys_atomic_load_u32(&result->image->shared.refs) == 1;
}

static void check_delete_preview(dd_test* t, draw_textures* table, const iw3_image* image)
{
	iw3_ui_test_fixture* const fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "the Delete preview has a detached host");
	if (fx == NULL)
	{
		return;
	}
	const iw3_dialog_spec spec = {
		.title = DD_STR("Delete"),
		.buttons = {IW3_DIALOG_OK, IW3_DIALOG_CANCEL},
		.default_button = IW3_DIALOG_OK,
		.width = 460.0f,
	};
	for (size_t i = 0; i < 2; ++i)
	{
		delete_preview_result result = {.table = table, .image = image};
		dd_status st;
		{
			const iw3_image* const images[] = {image, image};
			const iw3_dialog_extra_row extra = {
				.kind = IW3_DIALOG_EXTRA_THUMBNAILS,
				.data.thumbnails = {.images = images, .image_count = 2, .total_count = 3},
			};
			st = iw3_dialog_show_ex(fx->window.w, &spec, (iw3_dialog_extra_list){&extra, 1}, table,
			                        record_delete_preview_result, &result);
		}
		ui_view* const v = iw3_dialog_current();
		iw3_check(t,
		          st == DD_OK && v != NULL && draw_textures_count(table) == 1 &&
		              sys_atomic_load_u32(&image->shared.refs) == 3,
		          "the dialog retains both inputs and publishes only the preview that fits the table");
		draw_texture_ref ref = {0};
		if (st == DD_OK && v != NULL)
		{
			ref = check_preview_commands(t, &fx->window, v, table, 64, 4);
		}
		if (i == 0)
		{
			dd_pack pack;
			const ui_snapshot* const snap = take_snapshot(fx->window.w, &pack);
			const ui_snapshot_node* const cancel = snap_find_name(snap, "Cancel");
			const bool pressed = cancel != NULL && ui_window_act(fx->window.w, &(ui_action){.kind = UI_DO_PRESS,
			                                                                                .via = UI_VIA_TEST,
			                                                                                .view = cancel->view,
			                                                                                .id = cancel->id}) == DD_OK;
			free_snapshot(snap, &pack);
			iw3_check(t, pressed, "the real Delete dialog Cancel button can be pressed");
			if (v != NULL && ui_view_shown(v))
			{
				ui_view_close(v);
			}
		}
		else
		{
			iw3_ui_test_end(fx);
		}
		iw3_check(t,
		          result.calls == 1 && result.button == IW3_DIALOG_CANCEL && result.released &&
		              draw_textures_get(table, ref) == NULL,
		          "Cancel and window close remove the texture and image holds before reporting cancellation");
	}
}

static void record_window_close(void* ctx)
{
	size_t* const closes = ctx;
	++*closes;
}

static dd_status large_chrome_font(void* ctx, uint32_t face, float scale, uint32_t zoom, draw_font* out)
{
	iw3_ui_test_host* const host = ctx;
	const float size = face == (uint32_t)UI_FACE_BODY ? 28.0f : 16.0f;
	const draw_font_desc desc = {.family = DD_STR("Test Sans"), .size = size * scale * (float)zoom / 100.0f};
	return draw_font_make(host->text, &desc, out);
}

static const ui_snapshot_node* title_button(const ui_snapshot* snap, uint32_t id)
{
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* node = &nodes.p[i];
		if (node->view == iw3_toolbar_title_view()->index && node->id == id && node->width > 0 && node->height > 0)
		{
			return node;
		}
	}
	return NULL;
}

static void check_navigation_resize(dd_test* t, iw3_ui_test_fixture* fx)
{
	iw3_section(t, "Navigation shortcuts");
	ui_window* w = fx->window.w;
	iw3_app_state* app = iw3_app_state_get();
	const bool checking = app->check_for_updates;
	const int32_t day = app->min_show_update_day;
	char version[sizeof app->available_version];
	memcpy(version, app->available_version, sizeof version);
	app->check_for_updates = true;
	(void)iw3_text_copy(dd_slice_of((uint8_t*)app->available_version, sizeof app->available_version),
	                    iw3_cs("99.0.0.0"));
	app->min_show_update_day = 0;
	iw3_commands_update_state();
	iw3_toolbar_sync();
	ui_window_resize(w, (ld_size){600, 400}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	dd_pack pack;
	const ui_snapshot* snap = take_snapshot(w, &pack);
	iw3_check(t,
	          title_button(snap, IW3_TITLE_BACK) != NULL && title_button(snap, IW3_TITLE_MENU) != NULL &&
	              snap_find_kind(snap, UI_BREADCRUMB) != NULL && title_button(snap, IW3_TITLE_PARENT) != NULL &&
	              title_button(snap, IW3_TITLE_OPEN_FOLDER) != NULL && title_button(snap, IW3_TITLE_FORWARD) != NULL &&
	              title_button(snap, IW3_TITLE_REFRESH) != NULL && title_button(snap, IW3_TITLE_FAVORITE) == NULL,
	          "the address and menu keep four navigation shortcuts at 600 dips, but not Favorite");
	iw3_check(t, iw3_command_visible(IW3_CMD_NEW_VERSION) && title_button(snap, IW3_TITLE_NEW_VERSION) == NULL,
	          "an available update remains in Help without taking space on the short title bar");
	free_snapshot(snap, &pack);
	ui_window_resize(w, (ld_size){1000, 700}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	snap = take_snapshot(w, &pack);
	iw3_check(t, title_button(snap, IW3_TITLE_NEW_VERSION) != NULL && title_button(snap, IW3_TITLE_FAVORITE) != NULL,
	          "expanding the title bar restores both the update lightbulb and Favorite");
	free_snapshot(snap, &pack);
	app->check_for_updates = checking;
	app->min_show_update_day = day;
	memcpy(app->available_version, version, sizeof version);
	iw3_commands_update_state();
	iw3_toolbar_sync();
}

static void check_narrow_task_chrome(dd_test* t, iw3_ui_test_fixture* fx, ui_app_def* tables, size_t* closes)
{
	iw3_section(t, "Narrow task chrome");
	ui_window* const w = fx->window.w;
	ui_view* const title = iw3_toolbar_title_view();
	ui_view* const status = iw3_toolbar_status_view();
	const dd_status mounted = ui_window_set_view(w, IW3_SLOT_STATUS, status, iw3_toolbar_status_fn, NULL);
	const bool opened = iw3_frame_open_task(IW3_VIEW_TYPE_CONVERT);
	iw3_check(t, mounted == DD_OK && opened, "the real Convert title and status are mounted");
	if (mounted != DD_OK || !opened)
	{
		return;
	}
	(void)iw3_async_drain(128);
	iw3_frame_complete_pending_events();
	dd_status (*const font_before)(void*, uint32_t, float, uint32_t, draw_font*) = fx->host.host.font;
	const ui_theme* const theme_before = tables->theme;
	ui_theme defaults;
	ui_theme_defaults(true, &defaults);
	ui_theme theme = defaults;
	if (theme_before != NULL)
	{
		ui_theme_resolve(theme_before, &theme);
	}
	theme.metrics.icon = 36;
	theme.metrics.gap = 24;
	theme.metrics.pad_x = 16;
	fx->host.host.font = large_chrome_font;
	tables->theme = &theme;
	ui_window_set_theme(w, &theme);
	const float scale = 1.75f;
	const ld_size size = {875, 700};
	ui_window_resize(w, size, scale);
	(void)iw3_ui_test_frame(&fx->window);

	dd_pack pack;
	const ui_snapshot* snap = take_snapshot(w, &pack);
	const ui_snapshot_node* const close = snap_find_command(snap, IW3_CMD_TASK_CLOSE);
	const ui_snapshot_node* const max = snap_find_command(snap, UI_CMD_MAXIMISE);
	const ui_def* const close_def = ui_def_find(title, IW3_TITLE_TASK_CLOSE);
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	size_t close_count = 0;
	const ui_snapshot_node* convert = NULL;
	for (size_t i = 0; i < nodes.len; ++i)
	{
		close_count += nodes.p[i].command == IW3_CMD_TASK_CLOSE ? 1u : 0u;
		if (nodes.p[i].view == status->index && nodes.p[i].id == IW3_STATUS_TASK_BUTTON &&
		    dd_string_eq(ui_snapshot_string(snap, nodes.p[i].name), iw3_cs("Convert")))
		{
			convert = &nodes.p[i];
		}
	}
	draw_font font = 0;
	ld_size label = {0};
	const bool measured = large_chrome_font(&fx->host, UI_FACE_BODY, scale, 100, &font) == DD_OK &&
	                      draw_text_measure(fx->host.text, font, DRAW_TEXT_SINGLE_LINE, iw3_cs("Close"), INT32_MAX, 0,
	                                        &label) == DD_OK;
	const int32_t measured_room = label.width +
	                              (int32_t)((float)(2 * theme.metrics.pad_x + theme.metrics.icon + theme.metrics.gap) *
	                                        scale);
	iw3_check(t,
	          measured && close_count == 1 && close != NULL && close_def != NULL && close_def->icon == IW3_ICON_BACK &&
	              dd_string_eq(ui_snapshot_string(snap, close->name), iw3_cs("Close")) &&
	              close->width >= measured_room - 1 && close->x + close->width <= size.width && max != NULL &&
	              close->x >= max->x + max->width && snap_find_command(snap, UI_CMD_CLOSE) == NULL,
	          "at 175% the narrow task keeps one full-width Back-glyph Close beyond the other caption controls");

	const ui_def* const repeat_def = ui_def_find(status, IW3_STATUS_TASK_REPEAT);
	const ui_def* const button_def = ui_def_find(status, IW3_STATUS_TASK_BUTTON);
	const ui_repeat_state* const repeat = repeat_def != NULL
	                                          ? (const ui_repeat_state*)((const uint8_t*)status + repeat_def->state)
	                                          : NULL;
	const ui_button_state* const final_button = repeat != NULL && repeat->count == 2 && button_def != NULL
	                                                ? (const ui_button_state*)((const uint8_t*)status +
	                                                                           button_def->state + repeat_def->stride)
	                                                : NULL;
	iw3_check(t,
	          snap_find_name(snap, "More task actions") != NULL && convert != NULL && convert->width > 0 &&
	              final_button != NULL && final_button->icon == IW3_ICON_PLAY,
	          "glyph and gap space sends earlier actions under More and leaves the labeled Convert action");

	const size_t prior_closes = *closes;
	if (close != NULL)
	{
		ui_input click = {.kind = UI_IN_POINTER_DOWN,
		                  .via = UI_VIA_POINTER,
		                  .button = UI_POINTER_LEFT,
		                  .clicks = 1,
		                  .at = {(float)close->x + (float)close->width * 0.5f,
		                         (float)close->y + (float)close->height * 0.5f}};
		(void)ui_window_input(w, &click);
		click.kind = UI_IN_POINTER_UP;
		(void)ui_window_input(w, &click);
	}
	free_snapshot(snap, &pack);
	iw3_check(t, !iw3_frame_task_active() && *closes == prior_closes,
	          "clicking the task Close returns to Items without closing the application");
	if (iw3_frame_task_active())
	{
		(void)iw3_frame_close_task();
	}
	snap = take_snapshot(w, &pack);
	iw3_check(t,
	          snap_find_command(snap, IW3_CMD_BACK) != NULL && snap_find_command(snap, UI_CMD_CLOSE) != NULL &&
	              snap_find_command(snap, IW3_CMD_TASK_CLOSE) == NULL,
	          "Items keeps its own history Back and application Close");
	free_snapshot(snap, &pack);
	fx->host.host.font = font_before;
	tables->theme = theme_before;
	ui_window_set_theme(w, theme_before != NULL ? theme_before : &defaults);
	ui_window_resize(w, fx->window.size, fx->window.scale);
}

static const ui_control* task_tools(dd_test* t, ui_view* task)
{
	const ui_control* panel = NULL;
	for (uint32_t i = 0; i < task->count; ++i)
	{
		const ui_def* d = &task->def[i];
		if (d->kind == UI_SCROLL)
		{
			panel = ui_state(task, d->id);
		}
		if (d->kind == UI_CANVAS && d->icon != 0 && i + 2 < task->count)
		{
			const ui_control* icon = ui_state(task, d->id);
			const ui_control* title = ui_state(task, task->def[i + 1].id);
			const ui_control* text = ui_state(task, task->def[i + 2].id);
			iw3_check(t,
			          icon != NULL && title != NULL && text != NULL &&
			              icon->bounds.x + icon->bounds.width <= title->bounds.x &&
			              text->bounds.y >= icon->bounds.y + icon->bounds.height && text->bounds.x == icon->bounds.x &&
			              text->bounds.width > title->bounds.width,
			          "the explanation spans the width below the icon and heading");
			return panel;
		}
	}
	return NULL;
}

void iw3_test_frame_keyboard_routing(dd_test* t)
{
	ui_app_def tables = *iw3_ui_app();
	iw3_ui_test_fixture* const fx = iw3_ui_test_begin(t, &tables, (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "keyboard events have a detached main window");
	if (fx == NULL)
	{
		return;
	}
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	ui_window* const w = fx->window.w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_TITLE, .dock = UI_TOP},
	                                {.slot = IW3_SLOT_STATUS, .dock = UI_BOTTOM},
	                                {.slot = IW3_SLOT_MODE_BAR, .dock = UI_LEFT},
	                                {.slot = IW3_SLOT_FOLDER_TREE, .dock = UI_LEFT},
	                                {.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	ui_view* const title = iw3_toolbar_title_view();
	const dd_status mounted = ui_window_set_view(w, IW3_SLOT_TITLE, title, iw3_toolbar_title_fn, NULL);
	iw3_check(t, mounted == DD_OK, "the real close-query view is mounted");
	iw3_app_state* const app = iw3_app_state_get();
	sys_atomic_store_uptr(&app->mailbox_view, (uintptr_t)title);
	const iw3_view_type previous_view = iw3_frame_active_view();
	iw3_view_state* const vs = iw3_view_state_instance();
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	ui_view* const items = iw3_view_items_ops.view();
	check_narrow_task_chrome(t, fx, &tables, &closes);
	const ui_input escape = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE, .via = UI_VIA_TEST};
	const ui_input ctrl_f4 = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_F1 + 3, .mods = UI_MOD_CTRL, .via = UI_VIA_TEST};
	const iw3_view_type tasks[] = {IW3_VIEW_TYPE_CONVERT, IW3_VIEW_TYPE_RENAME, IW3_VIEW_TYPE_EDIT};
	const char* const task_names[] = {"Convert", "Rename", "Edit"};
	const int32_t previous_width = app->rename_tools_width;
	app->rename_tools_width = 340;
	for (size_t i = 0; i < sizeof tasks / sizeof tasks[0]; ++i)
	{
		iw3_section(t, task_names[i]);
		const size_t before = closes;
		const bool opened = iw3_frame_open_task(tasks[i]);
		ui_view* const task = iw3_frame_view_ops(tasks[i])->view();
		iw3_check(t, opened && ui_window_focus(w) == task, "the live task takes keyboard focus");
		(void)iw3_ui_test_frame(&fx->window);
		const ui_control* panel = task_tools(t, task);
		iw3_check(t, panel != NULL && panel->bounds.y == 0.0f && panel->bounds.height == task->bounds.height,
		          "tools fill the task height even when the controls are short");
		if (tasks[i] == IW3_VIEW_TYPE_RENAME && panel != NULL)
		{
			iw3_check(t, fabsf(panel->bounds.width - 340.0f) < 0.1f, "Rename uses its own saved width");
			ui_input in = {.kind = UI_IN_POINTER_DOWN,
			               .via = UI_VIA_POINTER,
			               .button = UI_POINTER_LEFT,
			               .clicks = 1,
			               .at = {task->bounds.x + panel->bounds.x - 2.0f, task->bounds.y + 20.0f}};
			(void)ui_window_input(w, &in);
			in.kind = UI_IN_POINTER_MOVE;
			in.at.x -= 60.0f;
			(void)ui_window_input(w, &in);
			in.kind = UI_IN_POINTER_UP;
			(void)ui_window_input(w, &in);
			iw3_check(t, app->rename_tools_width == 400, "dragging the divider saves the new tools width");
		}
		(void)ui_window_input(w, &ctrl_f4);
		iw3_check(t, closes == before, "Ctrl+F4 does not quit while a task has focus");
		iw3_check(t, !iw3_frame_task_active() && !ui_view_shown(task) && ui_window_focus(w) == items,
		          "one Ctrl+F4 closes only the task and gives Items focus");
		iw3_check(t, iw3_frame_open_task(tasks[i]), "reopen the task for Escape");
		iw3_toolbar_sync();
		(void)iw3_ui_test_frame(&fx->window);
		if (tasks[i] == IW3_VIEW_TYPE_RENAME && panel != NULL)
		{
			iw3_check(t, fabsf(panel->bounds.width - 400.0f) < 0.1f, "Rename reopens at the dragged width");
		}
		iw3_check(t,
		          bar_shown(title, IW3_TITLE_VIEW_TITLE) && bar_shown(title, IW3_TITLE_TASK_CLOSE) &&
		              !bar_shown(title, IW3_TITLE_ADDRESS) && !bar_shown(title, IW3_TITLE_CLOSE) &&
		              !bar_shown(iw3_toolbar_status_view(), IW3_STATUS_PLAYBACK),
		          "the task replaces browser navigation and playback with its own title and Close");
		if (tasks[i] != IW3_VIEW_TYPE_EDIT)
		{
			bool focused = false;
			for (uint32_t j = 0; j < task->count && !focused; ++j)
			{
				focused = task->def[j].kind == UI_EDIT && ui_focus(task, task->def[j].id);
			}
			iw3_check(t, focused, "Escape starts in a task text field");
		}
		(void)ui_window_input(w, &escape);
		iw3_check(t,
		          closes == before && !iw3_frame_task_active() && !ui_view_shown(task) && ui_window_focus(w) == items,
		          "Escape closes an idle task and returns focus to Items without quitting");
		if (iw3_frame_task_active())
		{
			(void)iw3_frame_close_task();
		}
	}
	app->rename_tools_width = previous_width;
	iw3_section(t, "Windowed close");
	const size_t before_close = closes;
	(void)ui_window_input(w, &ctrl_f4);
	iw3_check(t, closes == before_close + 1 && ui_window_focus(w) == items,
	          "a separate Ctrl+F4 from windowed Items makes exactly one main-window close request");

	iw3_array scan;
	iw3_array_init(&scan, sizeof(iw3_folder_item));
	const dd_string paths[] = {DD_STR("first.png"), DD_STR("second.png"), DD_STR("third.png")};
	for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i)
	{
		iw3_folder_item* const it = iw3_array_push(&scan);
		if (it != NULL)
		{
			*it = (iw3_folder_item){.path = paths[i], .kind = IW3_ITEM_IMAGE};
		}
	}
	iw3_view_items_set_items(&scan, scan.count);
	iw3_frame_set_fullscreen(true);
	iw3_view_items_clear_selection(vs);
	iw3_check(t, iw3_view_items_selection_count() == 0 && ui_window_focus(w) == items && vs->listing.order.count == 3,
	          "the fullscreen Items view has focus, three candidates, and no selection");
	const ui_input enter = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ENTER, .via = UI_VIA_TEST};
	iw3_section(t, "Fullscreen Enter");
	const size_t closes_after_ctrl_f4 = closes;
	for (size_t i = 0; i < 2; ++i)
	{
		if (i != 0)
		{
			iw3_view_items_select_index(0, false, false);
		}
		const uint32_t before = vs->selection_generation;
		(void)ui_window_input(w, &enter);
		const iw3_item* const expected = iw3_listing_at_order(&vs->listing, i);
		iw3_check(t, expected != NULL && iw3_view_items_selection_count() == 1 && vs->focus_key == expected->key,
		          i == 0 ? "fullscreen Enter with no selection selects just the first item"
		                 : "fullscreen Enter with a selection advances exactly once");
		iw3_check(t,
		          vs->selection_generation == before + 1 && iw3_frame_is_full_screen() &&
		              closes == closes_after_ctrl_f4,
		          "one selection change occurs while still in fullscreen");
	}
	iw3_frame_set_fullscreen(false);
	iw3_view_items_clear_selection(vs);
	(void)ui_window_input(w, &enter);
	iw3_check(t,
	          !iw3_frame_is_full_screen() && iw3_view_items_selection_count() == 1 &&
	              vs->focus_key == iw3_listing_at_order(&vs->listing, 0)->key,
	          "the first Enter selects a photo for preview without opening it");
	const uint64_t selected = vs->focus_key;
	const ui_input space = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_SPACE, .via = UI_VIA_TEST};
	(void)ui_window_input(w, &space);
	(void)ui_window_input(w, &escape);
	iw3_check(t,
	          !iw3_frame_is_full_screen() && !iw3_view_items_slideshow() && iw3_view_items_selection_count() == 1 &&
	              vs->focus_key == selected,
	          "Space on a still and idle Escape keep the preview and selection");
	const uint32_t before_enter = vs->selection_generation;
	(void)ui_window_input(w, &enter);
	iw3_check(t,
	          iw3_frame_is_full_screen() && selected != 0 && vs->focus_key == selected &&
	              vs->selection_generation == before_enter && closes == closes_after_ctrl_f4,
	          "Enter from windowed Items shows the selected photo fullscreen without advancing or closing");
	iw3_frame_set_fullscreen(false);

	iw3_section(t, "Escape from chrome");
	iw3_view_items_set_fit(vs, false);
	iw3_toolbar_focus_address();
	(void)ui_window_input(w, &escape);
	iw3_check(t, ui_window_focus(w) == title && !iw3_view_items_fit(),
	          "the address edit takes Escape before the focused toolbar or photo");
	(void)ui_window_input(w, &escape);
	iw3_check(t, ui_window_focus(w) == items && !iw3_view_items_fit(),
	          "the next Escape gives Items focus without undoing zoom");
	const struct
	{
		uint32_t slot;
		ui_view* view;
		ui_view_fn* fn;
	} chrome[] = {{IW3_SLOT_STATUS, iw3_toolbar_status_view(), iw3_toolbar_status_fn},
	              {IW3_SLOT_MODE_BAR, iw3_mode_bar_view(), iw3_mode_bar_fn},
	              {IW3_SLOT_FOLDER_TREE, iw3_folder_tree_view(), iw3_folder_tree_fn}};
	for (size_t i = 0; i < sizeof chrome / sizeof chrome[0]; ++i)
	{
		iw3_check(t,
		          ui_view_shown(chrome[i].view) ||
		              ui_window_set_view(w, chrome[i].slot, chrome[i].view, chrome[i].fn, NULL) == DD_OK,
		          "the real chrome block mounts");
		ui_window_show_slot(w, chrome[i].slot, true);
		ui_window_set_focus(w, chrome[i].view);
		const bool focused = ui_window_focus(w) == chrome[i].view;
		(void)ui_window_input(w, &escape);
		iw3_check(t, focused && ui_window_focus(w) == items, "Escape from focused chrome gives Items focus");
	}

	iw3_section(t, "Repeated Escape");
	iw3_frame_set_fullscreen(true);
	iw3_view_items_set_slideshow(vs, true);
	iw3_view_items_set_fit(vs, false);
	iw3_check(t,
	          iw3_view_items_slideshow() && !iw3_view_items_fit() && iw3_frame_is_full_screen() &&
	              ui_window_focus(w) == items,
	          "Items has focus with a slideshow, zoom and fullscreen active");
	(void)ui_window_input(w, &escape);
	iw3_check(t, !iw3_view_items_slideshow() && !iw3_view_items_fit() && iw3_frame_is_full_screen(),
	          "the first Escape stops only the slideshow");
	(void)ui_window_input(w, &escape);
	iw3_check(t, iw3_view_items_fit() && iw3_frame_is_full_screen(), "the second Escape fits the photo");
	(void)ui_window_input(w, &escape);
	iw3_check(t, !iw3_frame_is_full_screen() && ui_window_focus(w) == items, "the third Escape leaves fullscreen");
	(void)ui_window_input(w, &escape);
	iw3_check(t, closes == closes_after_ctrl_f4 && ui_window_focus(w) == items, "idle Items does not quit on Escape");

	iw3_frame_set_fullscreen(false);
	iw3_frame_view_changed(previous_view);
	iw3_ui_test_end(fx);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
	iw3_async_set_mode(prev_mode);
	iw3_view_items_reset_for_test();
	iw3_view_state_reset();
	iw3_array_free(&scan);
}

static dd_string make_preview_fixture_folder(char* root_buf, size_t cap)
{
	uint8_t base_buf[IW3_PATH_CAP], suffix_buf[64];
	dd_string base = {0};
	const dd_string suffix = iw3_unique_suffix(dd_slice_of(suffix_buf, sizeof suffix_buf));
	if (suffix.len == 0 ||
	    sys_folder_path(SYS_FOLDER_TEMP, dd_slice_of(base_buf, sizeof base_buf), &base, NULL) != DD_OK)
	{
		return (dd_string){0};
	}
	const dd_string root = join_sub(base, (const char*)suffix.p, root_buf, cap);
	return root.len > 0 && sys_dir_create(root, NULL) == DD_OK ? root : (dd_string){0};
}

static bool write_sized_preview_photo_format(dd_string path, ld_size size, uint8_t top_blue, uint8_t bottom_blue,
                                             iw3_image_save_format format)
{
	iw3_image* const image = iw3_image_create(DD_PIXEL_BGRA8, size.width, size.height);
	if (image == NULL)
	{
		return false;
	}
	dd_image_slice pixels = image->pixels;
	for (int32_t y = 0; y < pixels.height; ++y)
	{
		uint8_t* const row = pixels.pixels + y * pixels.stride;
		for (int32_t x = 0; x < pixels.width; ++x)
		{
			row[4 * x] = y < pixels.height / 2 ? top_blue : bottom_blue;
			row[4 * x + 1] = 0x37;
			row[4 * x + 2] = 0x68;
			row[4 * x + 3] = 0xff;
		}
	}
	const bool saved = iw3_save_image(image, path, format, NULL, false, NULL, NULL, NULL, (dd_slice_u8){0});
	iw3_image_release(image);
	return saved;
}

static bool write_sized_preview_photo(dd_string path, ld_size size, uint8_t top_blue, uint8_t bottom_blue)
{
	return write_sized_preview_photo_format(path, size, top_blue, bottom_blue, IW3_SAVE_PNG);
}

static bool write_preview_photo(dd_string path, uint8_t top_blue, uint8_t bottom_blue)
{
	return write_sized_preview_photo(path, (ld_size){16, 8}, top_blue, bottom_blue);
}

static const dd_image_view* edit_canvas_preview(iw3_ui_test_window* host, const ui_view* edit, draw_textures* table)
{
	(void)iw3_ui_test_frame(host);
	for (size_t i = 0; i < host->last.layer_count; ++i)
	{
		const ui_layer* const layer = &host->last.layers[i];
		if (layer->key != edit->layer || layer->surface != edit->surface || layer->list == NULL)
		{
			continue;
		}
		const draw_cmd_view cmds = draw_list_commands(layer->list);
		for (size_t j = 0; j < cmds.len; ++j)
		{
			const draw_cmd* const cmd = &cmds.p[j];
			/* The full preview, not a filmstrip thumbnail. */
			if (cmd->op == DRAW_OP_IMAGE && cmd->p.image.dst.bottom - cmd->p.image.dst.top > 150)
			{
				return draw_textures_get(table, cmd->p.image.texture);
			}
		}
	}
	return NULL;
}

static void check_edit_preview_pixels(dd_test* t, const dd_image_view* image, uint8_t first, uint8_t other, bool turned,
                                      const char* message)
{
	iw3_check(t,
	          image != NULL && image->format == DD_PIXEL_BGRA8 && image->width == (turned ? 8 : 16) &&
	              image->height == (turned ? 16 : 8) && image->pixels[0] == first &&
	              image->pixels[turned ? 4 * (image->width - 1) : image->stride * (image->height - 1)] == other,
	          message);
}

typedef struct edit_picker_request
{
	ui_view* view;
	uint64_t token;
	uint64_t generation;
} edit_picker_request;

static dd_status capture_edit_picker(void* ctx, const pf_file_dialog* dialog)
{
	edit_picker_request* request = ctx;
	*request = (edit_picker_request){dialog->view, dialog->token, dialog->generation};
	return DD_OK;
}

static void check_edit_save_picker(dd_test* t, ui_window* w, ui_view* edit, const dd_string paths[2])
{
	static const struct
	{
		size_t count;
		uint32_t kind;
		uint32_t flags;
		bool stale;
		bool save;
		const char* check;
	} replies[] = {
		{0, PF_PATHS_FILES, PF_PATHS_CANCELLED, true, false,
	     "stale cancellation leaves the current save action pending"},
		{0, PF_PATHS_FILES, PF_PATHS_CANCELLED, false, false,
	     "current cancellation consumes the action without saving"},
		{1, PF_PATHS_TEXT, 0, false, false, "Save As rejects a path in the wrong result kind"},
		{2, PF_PATHS_FILES, 0, false, false, "Save As rejects multiple paths"},
		{1, PF_PATHS_FILES, 0, false, true, "a current single-file result reaches the save task"},
	};
	edit_picker_request request = {0};
	iw3_edit_view_set_save_picker_for_tests(capture_edit_picker, &request);
	for (size_t i = 0; i < sizeof replies / sizeof replies[0]; ++i)
	{
		request = (edit_picker_request){0};
		iw3_edit_view_save_as();
		iw3_check(t,
		          edit != NULL && request.view == edit && request.generation == edit->generation &&
		              iw3_edit_view_save_action_pending_for_tests(),
		          "Save As asks for a path on the current Edit view");
		_Alignas(8) uint8_t storage[2 * IW3_PATH_CAP];
		dd_pack pack = dd_pack_into(dd_slice_of(storage, sizeof storage));
		const pf_paths_block* block = NULL;
		const dd_status status = pf_paths_pack((dd_view_string){paths, replies[i].count}, replies[i].kind,
		                                       replies[i].flags, 0, 0, &pack, &block);
		iw3_check(t, status == DD_OK, "the synthetic Save As reply packs");
		if (status == DD_OK && request.view == edit)
		{
			const uint64_t refused = t->tally.refused;
			/* Refuse the save task before it can touch a file, including on the unfixed path. */
			dd_tally_refuse_nth(&t->tally, 1);
			ui_window_post(w, edit, request.token, dd_view_of(block, block->header.size),
			               request.generation - (replies[i].stale ? 1 : 0));
			dd_tally_refuse_nth(&t->tally, 0);
			iw3_check(t,
			          iw3_edit_view_save_action_pending_for_tests() == replies[i].stale &&
			              t->tally.refused - refused == (replies[i].save ? 1u : 0u),
			          replies[i].check);
		}
	}
	iw3_edit_view_set_save_picker_for_tests(NULL, NULL);
}

static const ui_layer* find_edit_test_layer(const iw3_ui_test_window* host, const ui_view* view)
{
	for (size_t i = 0; i < host->last.layer_count; ++i)
	{
		const ui_layer* layer = &host->last.layers[i];
		if (layer->key == view->layer && layer->surface == view->surface && layer->list != NULL)
		{
			return layer;
		}
	}
	return NULL;
}

static bool find_edit_compare_handle(const iw3_ui_test_window* host, const ui_view* edit, ld_pointf* point)
{
	const ui_layer* layer = find_edit_test_layer(host, edit);
	const draw_cmd_view cmds = layer != NULL ? draw_list_commands(layer->list) : (draw_cmd_view){0};
	for (size_t i = 0; i < cmds.len; ++i)
	{
		if (cmds.p[i].op == DRAW_OP_FILL_ELLIPSE)
		{
			const ld_rect r = cmds.p[i].p.rect.rect;
			if (r.right - r.left == 26)
			{
				*point = (ld_pointf){(float)(r.left + layer->bounds.left + 13),
				                     (float)(r.top + layer->bounds.top + 13)};
				return true;
			}
		}
	}
	return false;
}

static dd_status press_edit_test_node(ui_window* w, const ui_snapshot_node* node)
{
	return node != NULL ? ui_window_act(w, &(ui_action){.kind = UI_DO_PRESS,
	                                                    .via = UI_VIA_TEST,
	                                                    .view = node->view,
	                                                    .id = node->id,
	                                                    .key = node->key})
	                    : DD_NOT_FOUND;
}

static void check_edit_preview_button(dd_test* t, iw3_ui_test_window* host, ui_view* edit, draw_textures* table)
{
	ui_window* w = host->w;
	ui_view* status = iw3_toolbar_status_view();
	iw3_frame_complete_pending_events();
	(void)iw3_ui_test_frame(host);
	ld_pointf at = {0};
	const bool handle = find_edit_compare_handle(host, edit, &at);
	ui_input hold = {.kind = UI_IN_POINTER_DOWN,
	                 .via = UI_VIA_POINTER,
	                 .button = UI_POINTER_LEFT,
	                 .clicks = 1,
	                 .at = at};
	if (handle)
	{
		(void)ui_window_input(w, &hold);
	}
	iw3_check(t, handle && iw3_edit_view_dragging_for_tests(), "the resting handle starts a temporary comparison");
	if (handle)
	{
		ui_input release = hold;
		release.kind = UI_IN_POINTER_UP;
		(void)ui_window_input(w, &release);
	}
	iw3_check(t, !iw3_edit_view_dragging_for_tests() && !iw3_edit_view_previewing(),
	          "releasing the handle ends the temporary comparison");

	dd_pack pack;
	const ui_snapshot* snap = take_snapshot(w, &pack);
	const ui_snapshot_node* node = snap_find_command(snap, IW3_CMD_EDIT_PREVIEW);
	iw3_check(t, node != NULL && (node->state & UI_STATE_CHECKED) == 0 && press_edit_test_node(w, node) == DD_OK,
	          "the unchecked, command-bound Preview can be pressed from the status bar");
	free_snapshot(snap, &pack);
	if (handle)
	{
		(void)ui_window_input(w, &hold);
		hold.kind = UI_IN_POINTER_UP;
		iw3_check(t, !iw3_edit_view_dragging_for_tests(), "Preview rejects a press at the old handle location");
		(void)ui_window_input(w, &hold);
	}
	iw3_frame_complete_pending_events();
	ui_update_view(status);
	ui_update_view(edit);
	(void)iw3_ui_test_frame(host);
	snap = take_snapshot(w, &pack);
	node = snap_find_command(snap, IW3_CMD_EDIT_PREVIEW);
	const ui_layer* layer = find_edit_test_layer(host, status);
	const draw_cmd_view cmds = layer != NULL ? draw_list_commands(layer->list) : (draw_cmd_view){0};
	bool accent = false;
	ui_theme theme;
	ui_theme_resolve(ui_window_tables(w)->theme, &theme);
	const draw_color checked = ui_color_draw(theme.accent);
	if (node != NULL && layer != NULL)
	{
		const int32_t x = node->x - layer->bounds.left + node->width / 2;
		const int32_t y = node->y - layer->bounds.top + node->height / 2;
		for (size_t i = 0; i < cmds.len; ++i)
		{
			if (cmds.p[i].op == DRAW_OP_FILL_ROUNDED_RECT)
			{
				const ld_rect rect = cmds.p[i].p.rect.rect;
				const draw_color color = cmds.p[i].p.rect.colour;
				accent |= x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom &&
				          color.r == checked.r && color.g == checked.g && color.b == checked.b && color.a == checked.a;
			}
		}
	}
	iw3_check(t, node != NULL && (node->state & UI_STATE_CHECKED) != 0 && accent,
	          "active Preview is both checked in the snapshot and painted with the checked accent");
	iw3_check(t, !find_edit_compare_handle(host, edit, &at), "side-by-side Preview paints no comparison handle");

	const ui_layer* photo = find_edit_test_layer(host, edit);
	const draw_cmd_view draws = photo != NULL ? draw_list_commands(photo->list) : (draw_cmd_view){0};
	const dd_image_view* images[2] = {0};
	ld_rect rects[2] = {0};
	size_t count = 0;
	for (size_t i = 0; i < draws.len && count < 2; ++i)
	{
		if (draws.p[i].op == DRAW_OP_IMAGE && draws.p[i].p.image.dst.bottom - draws.p[i].p.image.dst.top > 140)
		{
			images[count] = draw_textures_get(table, draws.p[i].p.image.texture);
			rects[count++] = draws.p[i].p.image.dst;
		}
	}
	iw3_check(t, count == 2 && rects[0].right <= rects[1].left,
	          "Preview paints two nonoverlapping images from left to right");
	check_edit_preview_pixels(t, images[0], 0x81, 0xa1, false, "Preview's left image is B before the rotation");
	check_edit_preview_pixels(t, images[1], 0xa1, 0x81, true, "Preview's right image is the rotated B");
	iw3_check(t, press_edit_test_node(w, node) == DD_OK && !iw3_edit_view_previewing(),
	          "pressing the checked Preview returns to the edited photo");
	free_snapshot(snap, &pack);

	(void)iw3_ui_test_frame(host);
	snap = take_snapshot(w, &pack);
	const dd_status more = press_edit_test_node(w, snap_find_name(snap, "More task actions"));
	free_snapshot(snap, &pack);
	(void)iw3_ui_test_frame(host);
	snap = take_snapshot(w, &pack);
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	node = snap_find_command(snap, IW3_CMD_EDIT_SAVE_CLOSE);
	iw3_check(t, more == DD_OK, "the status bar's More task actions opens");
	iw3_check(t, node != NULL, "the More menu contains the separate Save & close command");
	iw3_check(t,
	          node != NULL && node->surface != 0 &&
	              (node + 1 == nodes.p + nodes.len || (node + 1)->parent != node->parent),
	          "Save & close is last in the open More menu");
	iw3_check(t, node != NULL && dd_string_eq(ui_snapshot_string(snap, node->name), iw3_cs("Save & close")),
	          "the menu publishes the complete Save & close label");
	free_snapshot(snap, &pack);
	const ui_input escape = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE, .via = UI_VIA_TEST};
	(void)ui_window_input(w, &escape);
	iw3_check(t, iw3_frame_task_active() && iw3_edit_view_has_changes(), "Escape dismisses More without losing edits");
	ui_window_set_focus(w, edit);
	iw3_edit_view_toggle_preview();
	iw3_check(t, iw3_edit_view_previewing(), "the edited photo can be previewed again");
	(void)ui_window_input(w, &escape);
	iw3_check(t, iw3_frame_task_active() && !iw3_edit_view_previewing() && iw3_edit_view_has_changes(),
	          "Escape ends Preview before asking to leave Edit");
}

static void post_edit_close_picker(dd_test* t, ui_window* w, edit_picker_request request, dd_string path)
{
	dd_pack pack = {.alloc = t->alloc};
	const pf_paths_block* block = NULL;
	const size_t n = path.len != 0 ? 1 : 0;
	const dd_status st = pf_paths_pack((dd_view_string){&path, n}, PF_PATHS_FILES, n != 0 ? 0 : PF_PATHS_CANCELLED, 0,
	                                   0, &pack, &block);
	if (st == DD_OK && request.view != NULL)
	{
		ui_window_post(w, request.view, request.token, dd_view_of(block, block->header.size), request.generation);
	}
	iw3_check(t, st == DD_OK && request.view != NULL, "the intercepted picker gets a packed reply");
	if (block != NULL && pack.allocated)
	{
		dd_block_free(&block->header, pack.alloc);
	}
}

static void check_edit_save_close_copy(dd_test* t, ui_window* w, dd_string source, dd_string out)
{
	iw3_edit_view_set_photo(source);
	(void)iw3_async_drain(128);
	iw3_edit_view_rotate_clockwise();
	iw3_check(t, iw3_edit_view_can_save(), "a real loaded BMP has a photo draft for Save & close");
	edit_picker_request request = {0};
	iw3_edit_view_set_save_picker_for_tests(capture_edit_picker, &request);
	const ui_input enter = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ENTER, .via = UI_VIA_TEST};
	const ui_input escape = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE, .via = UI_VIA_TEST};
	iw3_edit_view_save_as();
	post_edit_close_picker(t, w, request, out);
	(void)iw3_async_drain(128);
	iw3_check(t, iw3_path_equal(iw3_edit_view_path(), out) && !iw3_edit_view_has_changes() && path_is_regular(out),
	          "explicit Save As from BMP continues editing the converted copy");
	iw3_edit_view_set_photo(source);
	(void)iw3_async_drain(128);
	iw3_edit_view_rotate_clockwise();
	iw3_check(t, sys_path_delete(out, NULL) == DD_OK, "the explicit copy is removed from scratch");
	request = (edit_picker_request){0};
	iw3_edit_view_save_and_close();
	(void)ui_window_input(w, &escape);
	iw3_check(t,
	          request.view == NULL && iw3_frame_task_active() && iw3_edit_view_has_changes() &&
	              !iw3_edit_view_save_action_pending_for_tests(),
	          "cancelling the format confirmation leaves the draft open without asking for a filename");
	iw3_edit_view_save_and_close();
	(void)ui_window_input(w, &enter);
	const edit_picker_request stale = request;
	post_edit_close_picker(t, w, request, iw3_string_empty());
	iw3_check(t, !iw3_edit_view_is_saving() && iw3_frame_task_active() && !path_exists_any(out),
	          "cancelling the file picker leaves Edit open and writes nothing");

	iw3_edit_view_save_and_close();
	(void)ui_window_input(w, &enter);
	post_edit_close_picker(t, w, request, out);
	const bool new_file = write_preview_photo(out, 0x34, 0x56);
	(void)iw3_async_drain(128);
	const iw3_image* existing = new_file ? iw3_load_image(out) : NULL;
	iw3_check(t,
	          existing != NULL && existing->pixels.width == 16 && !iw3_edit_view_is_saving() &&
	              iw3_frame_task_active() && iw3_edit_view_has_changes(),
	          "a destination that appears before the worker fails safely, preserving the file and draft");
	iw3_image_release(existing);
	(void)ui_window_input(w, &escape);
	iw3_check(t, sys_path_delete(out, NULL) == DD_OK, "the racing copy destination is removed from scratch");

	iw3_edit_view_save_and_close();
	(void)ui_window_input(w, &enter);
	post_edit_close_picker(t, w, stale, out);
	iw3_check(t,
	          request.token != stale.token && iw3_edit_view_save_action_pending_for_tests() &&
	              !iw3_edit_view_is_saving() && !path_exists_any(out),
	          "the earlier picker token cannot consume the current request");
	post_edit_close_picker(t, w, request, out);
	iw3_check(t, iw3_edit_view_is_saving() && iw3_frame_task_active() && !path_exists_any(out),
	          "choosing a copy destination queues work without closing Edit");
	iw3_check(t, iw3_async_drain(1) == 1 && path_is_regular(out) && iw3_frame_task_active(),
	          "the worker writes the copy but only the current UI completion may close Edit");
	iw3_edit_view_rotate_clockwise();
	iw3_edit_view_rotate_anticlockwise();
	(void)iw3_async_drain(128);
	iw3_check(t, !iw3_edit_view_is_saving() && iw3_frame_task_active() && iw3_edit_view_has_changes(),
	          "an edited-then-restored draft invalidates the earlier successful completion");
	iw3_check(t, sys_path_delete(out, NULL) == DD_OK, "the stale copy is removed from scratch");

	iw3_edit_view_save_and_close();
	(void)ui_window_input(w, &enter);
	post_edit_close_picker(t, w, request, out);
	iw3_async_refuse_ui_for_tests(true);
	const size_t delivered = iw3_async_drain(1);
	iw3_async_refuse_ui_for_tests(false);
	iw3_check(t,
	          delivered == 2 && !iw3_edit_view_is_saving() && iw3_frame_task_active() && iw3_edit_view_has_changes() &&
	              path_is_regular(out),
	          "a refused completion settles the save without closing or losing the draft");
	iw3_check(t, sys_path_delete(out, NULL) == DD_OK, "the copy from the refused delivery is removed from scratch");

	iw3_edit_view_save_and_close();
	(void)ui_window_input(w, &enter);
	post_edit_close_picker(t, w, request, out);
	(void)iw3_async_drain(128);
	iw3_check(t, iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS && !iw3_edit_view_has_changes() && path_is_regular(out),
	          "the current successful copy returns to Items and clears the saved draft");
	iw3_edit_view_set_save_picker_for_tests(NULL, NULL);
}

static void check_edit_save_close_in_place(dd_test* t, dd_string path)
{
	const bool opened = iw3_frame_open_task(IW3_VIEW_TYPE_EDIT);
	iw3_edit_view_set_photo(path);
	(void)iw3_async_drain(128);
	iw3_edit_view_rotate_clockwise();
	iw3_check(t, opened && iw3_edit_view_can_save(), "a PNG draft is ready to save in place");
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, true);
	iw3_edit_view_save_and_close();
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, false);
	iw3_check(t, iw3_frame_task_active() && iw3_edit_view_has_changes() && !iw3_edit_view_is_saving(),
	          "the refused save request keeps the draft and lets the user retry");

	iw3_edit_view_save_and_close();
	iw3_check(t, iw3_edit_view_is_saving() && iw3_frame_task_active(), "an in-place save request never closes Edit");
	(void)iw3_async_drain(128);
	const iw3_image* image = iw3_load_image(path);
	iw3_check(t,
	          iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS && image != NULL && image->pixels.width == 8 &&
	              image->pixels.height == 16 && !iw3_edit_view_has_changes(),
	          "successful in-place Save & close returns to Items with the edited pixels published");
	iw3_image_release(image);
}

static void exercise_edit_preview(dd_test* t, iw3_ui_test_window* host, draw_textures* table, const dd_string paths[4])
{
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_THUMBNAIL, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_METADATA, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_SHELL, true);
	ui_window* const w = host->w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_STATUS, .dock = UI_BOTTOM},
	                                {.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	(void)ui_window_set_view(w, IW3_SLOT_STATUS, iw3_toolbar_status_view(), iw3_toolbar_status_fn, NULL);
	iw3_app_state* const app = iw3_app_state_get();
	iw3_collection_state_init(&app->collection);
	iw3_view_items_set_textures_for_test(table);
	const iw3_view_type previous_view = iw3_frame_active_view();
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	iw3_array scan;
	iw3_array_init(&scan, sizeof(iw3_folder_item));
	for (size_t i = 0; i < 2; ++i)
	{
		iw3_folder_item* const it = iw3_array_push(&scan);
		if (it != NULL)
		{
			*it = (iw3_folder_item){.path = paths[i], .kind = IW3_ITEM_IMAGE, .width = 16, .height = 8};
		}
	}
	iw3_check(t, scan.count == 2 && iw3_collection_state_set_items(&app->collection, &scan) == DD_OK,
	          "both fixture photos are in the real collection");
	iw3_frame_apply_collection_view();
	iw3_view_items_select_index(0, false, false);
	(void)iw3_async_drain(128);
	/* The detached host does not dispatch the main window's command-state invalidation. */
	iw3_commands_update_state();
	(void)iw3_ui_test_frame(host);

	ui_view* const edit = iw3_frame_view_ops(IW3_VIEW_TYPE_EDIT)->view();
	const ui_input enter_edit = {.kind = UI_IN_KEY_DOWN, .key = 'E', .via = UI_VIA_TEST};
	(void)ui_window_input(w, &enter_edit);
	iw3_check(t,
	          ui_window_focus(w) == edit && iw3_path_equal(iw3_edit_view_path(), paths[0]) &&
	              iw3_edit_view_is_loading(),
	          "E opens Edit on A and queues its photo decode");
	(void)iw3_async_drain(128);
	check_edit_preview_pixels(t, edit_canvas_preview(host, edit, table), 0x11, 0x41, false,
	                          "the A preview paints the unedited A pixels");
	iw3_edit_view_rotate_clockwise();
	check_edit_preview_pixels(t, edit_canvas_preview(host, edit, table), 0x41, 0x11, true,
	                          "the first rotation paints the transformed A pixels");
	iw3_edit_view_undo();
	iw3_check(t, iw3_frame_close_task(), "the unchanged task returns to Items");
	(void)iw3_async_drain(128);

	(void)ui_window_input(w, &enter_edit);
	iw3_check(t,
	          iw3_edit_view_is_loading() && iw3_async_drain(1) == 1 && iw3_edit_view_is_loading() &&
	              !iw3_edit_view_is_photo(),
	          "A's actual decode runs, leaving its UI completion queued");
	iw3_check(t, iw3_frame_close_task(), "Edit can close with a decode completion still queued");
	iw3_check(t, ui_window_focus(w) == iw3_view_items_ops.view(), "closing the loading task gives Items focus");

	iw3_view_items_select_index(1, false, false);
	iw3_check(t, ui_window_focus(w) == iw3_view_items_ops.view(), "changing the preview retains keyboard focus");
	(void)ui_window_input(w, &enter_edit);
	iw3_check(t,
	          ui_window_focus(w) == edit && iw3_path_equal(iw3_edit_view_path(), paths[1]) &&
	              iw3_edit_view_is_loading(),
	          "E immediately targets B without waiting for the Items preview");
	iw3_check(t,
	          iw3_async_drain(1) == 1 && iw3_edit_view_is_loading() && !iw3_edit_view_is_photo() &&
	              edit_canvas_preview(host, edit, table) == NULL,
	          "A's late completion cannot end B's loading state or paint A in B's canvas");
	(void)iw3_async_drain(128);
	check_edit_preview_pixels(t, edit_canvas_preview(host, edit, table), 0x81, 0xa1, false,
	                          "B's own completion paints the unedited B pixels");
	iw3_edit_view_rotate_clockwise();
	check_edit_preview_pixels(t, edit_canvas_preview(host, edit, table), 0xa1, 0x81, true,
	                          "the same rotation on the same-sized B paints transformed B pixels");
	check_edit_save_picker(t, w, edit, paths);
	check_edit_preview_button(t, host, edit, table);
	iw3_undo_history* const previous_undo = iw3_undo_set_history(NULL);
	check_edit_save_close_copy(t, w, paths[2], paths[3]);
	check_edit_save_close_in_place(t, paths[1]);
	(void)iw3_undo_set_history(previous_undo);
	iw3_check(t, closes == 0, "the preview and save exercise never closes the main window");
	(void)iw3_async_drain(128);
	iw3_frame_view_changed(previous_view);
	(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
	(void)ui_window_set_view(w, IW3_SLOT_STATUS, NULL, NULL, NULL);
	iw3_async_set_mode(prev_mode);
	iw3_edit_view_reset();
	iw3_view_items_reset_for_test();
	iw3_view_items_set_textures_for_test(NULL);
	iw3_view_state_reset();
	iw3_collection_state_free(&app->collection);
	iw3_array_free(&scan);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
}

static void check_edit_strip_allocation(dd_test* t)
{
	iw3_edit_view_reset();
	const dd_string paths[] = {iw3_intern(iw3_cs("strip-first.png")), iw3_intern(iw3_cs("strip-second.png"))};
	const dd_view_string targets = {paths, sizeof paths / sizeof paths[0]};
	for (uint64_t i = 1; i <= 2; ++i)
	{
		const uint64_t refused = t->tally.refused;
		dd_tally_refuse_nth(&t->tally, i);
		iw3_edit_view_set_targets(targets);
		dd_tally_refuse_nth(&t->tally, 0);
		iw3_check(t,
		          t->tally.refused == refused + 1 && !iw3_edit_view_can_step() &&
		              iw3_edit_view_test_strip_placeholders() == 0,
		          "a refused allocation leaves no partly populated Edit filmstrip");
		iw3_edit_view_reset();
	}
	iw3_edit_view_set_targets(targets);
	iw3_check(t, iw3_edit_view_can_step() && iw3_edit_view_test_strip_placeholders() == targets.len,
	          "a later filmstrip setup can navigate both targets and has a placeholder for each");
	iw3_edit_view_reset();
}

void iw3_test_edit_command_preview(dd_test* t)
{
	check_edit_strip_allocation(t);
	char path_buf[IW3_PATH_CAP];
	const dd_string scratch = make_preview_fixture_folder(path_buf, sizeof path_buf);
	const dd_string root = iw3_intern(scratch);
	if (scratch.len != 0 && root.len == 0)
	{
		iw3_check(t, sys_dir_remove(scratch, NULL) == DD_OK, "the unused scratch folder is cleaned up");
		iw3_check(t, false, "the scratch folder path can be retained");
		return;
	}
	const dd_string paths[] = {
		iw3_intern(join_sub(root, "A.png", path_buf, sizeof path_buf)),
		iw3_intern(join_sub(root, "B.png", path_buf, sizeof path_buf)),
		iw3_intern(join_sub(root, "C.bmp", path_buf, sizeof path_buf)),
		iw3_intern(join_sub(root, "copy.png", path_buf, sizeof path_buf)),
	};
	const dd_string backup = iw3_intern(join_sub(root, "B-original.png", path_buf, sizeof path_buf));
	const bool fixtures = root.len > 0 && paths[0].len > 0 && paths[1].len > 0 && paths[2].len > 0 &&
	                      paths[3].len > 0 && backup.len > 0 && write_preview_photo(paths[0], 0x11, 0x41) &&
	                      write_preview_photo(paths[1], 0x81, 0xa1) &&
	                      write_sized_preview_photo_format(paths[2], (ld_size){16, 8}, 0x20, 0x40, IW3_SAVE_BMP);
	iw3_ui_test_fixture* const fx = fixtures ? iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1280, 800}, 1.0f) : NULL;
	draw_textures* table = NULL;
	const bool ready = fx != NULL && draw_textures_create(&(draw_textures_config){.slots = 16, .alloc = t->alloc},
	                                                      t->alloc, &table) == DD_OK;
	iw3_check(t, ready, "two real scratch PNGs and a detached renderer are ready");
	if (ready)
	{
		exercise_edit_preview(t, &fx->window, table, paths);
		iw3_check(t, draw_textures_count(table) == 0, "closing Edit releases its preview textures");
	}
	iw3_ui_test_end(fx);
	draw_textures_destroy(table, t->alloc);
	if (root.len > 0)
	{
		bool removed = true;
		for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i)
		{
			if (paths[i].len > 0)
			{
				const dd_status result = sys_path_delete(paths[i], NULL);
				removed = removed && (result == DD_OK || (result == DD_NOT_FOUND && (!fixtures || i == 3)));
			}
		}
		const dd_status backup_removed = sys_path_delete(backup, NULL);
		iw3_check(t,
		          sys_dir_remove(root, NULL) == DD_OK && removed &&
		              (backup_removed == DD_OK || backup_removed == DD_NOT_FOUND),
		          "the scratch originals, copy and backup are cleaned up");
	}
}

typedef struct details_picture_draw
{
	uint32_t icon;
	draw_texture_ref texture;
} details_picture_draw;

static details_picture_draw gallery_picture_draw(const iw3_ui_test_window* host, const ui_view* items,
                                                 const ui_snapshot_node* row)
{
	details_picture_draw picture = {0};
	if (row == NULL)
	{
		return picture;
	}
	for (size_t i = 0; i < host->last.layer_count; ++i)
	{
		const ui_layer* const layer = &host->last.layers[i];
		if (layer->key != items->layer || layer->surface != items->surface || layer->list == NULL)
		{
			continue;
		}
		const draw_cmd_view cmds = draw_list_commands(layer->list);
		for (size_t j = 0; j < cmds.len; ++j)
		{
			const draw_cmd* const cmd = &cmds.p[j];
			if (cmd->op == DRAW_OP_TEXT && cmd->p.text.origin.y >= row->y &&
			    cmd->p.text.origin.y < row->y + row->height && cmd->p.text.origin.x >= row->x &&
			    cmd->p.text.origin.x < row->x + row->width)
			{
				const draw_text_layout* const layout = draw_list_layout(layer->list, cmd);
				/* The test font uses code points as glyph indices. Ignore ordinary row text. */
				if (layout != NULL && layout->glyphs.len == 1 && layout->glyphs.p[0].glyph >= 0xe000u)
				{
					picture.icon = layout->glyphs.p[0].glyph;
				}
			}
			else if (cmd->op == DRAW_OP_IMAGE && cmd->p.image.dst.top >= row->y &&
			         cmd->p.image.dst.bottom <= row->y + row->height && cmd->p.image.dst.left >= row->x &&
			         cmd->p.image.dst.right <= row->x + row->width)
			{
				picture.texture = cmd->p.image.texture;
			}
		}
	}
	return picture;
}

static bool read_gallery_pictures(iw3_ui_test_window* host, const ui_view* items, const char* folder_name,
                                  details_picture_draw* folder, details_picture_draw* photo)
{
	(void)iw3_ui_test_frame(host);
	dd_pack pack;
	const ui_snapshot* const snap = take_snapshot(host->w, &pack);
	const ui_snapshot_node* const folder_row = snap != NULL ? snap_find_name(snap, folder_name) : NULL;
	const ui_snapshot_node* const photo_row = snap != NULL ? snap_find_name(snap, "details.png") : NULL;
	*folder = gallery_picture_draw(host, items, folder_row);
	*photo = gallery_picture_draw(host, items, photo_row);
	const bool found = folder_row != NULL && photo_row != NULL;
	free_snapshot(snap, &pack);
	return found;
}

static void exercise_details_pictures(dd_test* t, iw3_ui_test_fixture* fx, draw_textures* table, dd_string folder_path,
                                      dd_string photo_path)
{
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_METADATA, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_SHELL, true);
	ui_window* const w = fx->window.w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	iw3_view_items_set_textures_for_test(table);
	iw3_view_state* const vs = iw3_view_state_instance();
	const iw3_view_type previous_view = iw3_frame_active_view();
	const uint32_t previous_details = iw3_view_items_detail_kinds();
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	ui_view* const items = iw3_view_items_ops.view();
	iw3_folder_item photos[] = {{.path = folder_path, .kind = IW3_ITEM_FOLDER},
	                            {.path = photo_path, .kind = IW3_ITEM_IMAGE, .width = 16, .height = 8}};
	iw3_array scan;
	iw3_array_init(&scan, sizeof(iw3_folder_item));
	for (size_t i = 0; i < sizeof photos / sizeof photos[0]; ++i)
	{
		iw3_folder_item* const it = iw3_array_push(&scan);
		if (it != NULL)
		{
			*it = photos[i];
		}
	}
	iw3_view_items_set_items(&scan, scan.count);
	const char* const folder_name = (const char*)sys_path_file_name(folder_path).p;
	iw3_view_items_set_detail_kinds(vs, 0);
	details_picture_draw folder, photo;
	const bool tiles_shown = read_gallery_pictures(&fx->window, items, folder_name, &folder, &photo);
	iw3_check(t, tiles_shown && folder.icon == 0 && photo.icon == 0 && photo.texture.generation == 0,
	          "tile images keep their existing placeholders before thumbnails arrive");

	iw3_view_items_set_detail_kinds(vs, (1u << IW3_ITEM_FOLDER) | (1u << IW3_ITEM_IMAGE));
	read_gallery_pictures(&fx->window, items, folder_name, &folder, &photo);
	iw3_check(t, folder.icon == IW3_ICON_FOLDER && folder.texture.generation == 0,
	          "the Details folder row draws its folder glyph without a thumbnail");
	iw3_check(t, photo.icon == IW3_ICON_PHOTO && photo.texture.generation == 0,
	          "the Details photo row draws its photo glyph while its thumbnail is pending");

	(void)iw3_async_drain(128);
	read_gallery_pictures(&fx->window, items, folder_name, &folder, &photo);
	const dd_image_view* const image = draw_textures_get(table, photo.texture);
	iw3_check(t, photo.icon == 0 && image != NULL && image->format == DD_PIXEL_BGRA8 && image->pixels[0] == 0xb7,
	          "the real thumbnail replaces only the photo row's glyph and draws its own pixels");
	iw3_check(t, folder.icon == IW3_ICON_FOLDER && folder.texture.generation == 0,
	          "the folder glyph remains after the photo thumbnail arrives");

	iw3_view_items_set_detail_kinds(vs, previous_details);
	iw3_frame_view_changed(previous_view);
	(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
	iw3_async_set_mode(prev_mode);
	iw3_view_items_reset_for_test();
	iw3_view_items_set_textures_for_test(NULL);
	iw3_view_state_reset();
	iw3_array_free(&scan);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
}

void iw3_test_details_picture_fallback(dd_test* t)
{
	char root_buf[IW3_PATH_CAP], photo_buf[IW3_PATH_CAP];
	const dd_string root = make_preview_fixture_folder(root_buf, sizeof root_buf);
	const dd_string photo = join_sub(root, "details.png", photo_buf, sizeof photo_buf);
	const bool saved = root.len > 0 && photo.len > 0 && write_preview_photo(photo, 0xb7, 0x27);
	iw3_ui_test_fixture* const fx = saved ? iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){950, 650}, 1.0f) : NULL;
	draw_textures* table = NULL;
	const bool ready = fx != NULL && draw_textures_create(&(draw_textures_config){.slots = 16, .alloc = t->alloc},
	                                                      t->alloc, &table) == DD_OK;
	iw3_check(t, ready, "a real scratch PNG and a detached Items renderer are ready");
	if (ready)
	{
		exercise_details_pictures(t, fx, table, root, photo);
		iw3_check(t, draw_textures_count(table) == 0, "the Items view releases the thumbnail on teardown");
	}
	iw3_ui_test_end(fx);
	draw_textures_destroy(table, t->alloc);
	if (root.len > 0)
	{
		const dd_status result = photo.len > 0 ? sys_path_delete(photo, NULL) : DD_NOT_FOUND;
		iw3_check(t, sys_dir_remove(root, NULL) == DD_OK && (result == DD_OK || (!saved && result == DD_NOT_FOUND)),
		          "the scratch thumbnail source is cleaned up");
	}
}

static void check_thumbnail_cache(dd_test* t, uint32_t photo_count, int32_t source_edge, ld_size extent, float scale,
                                  int32_t zoom)
{
	char root_buf[IW3_PATH_CAP], path_buf[IW3_PATH_CAP];
	const dd_string root = make_preview_fixture_folder(root_buf, sizeof root_buf);
	dd_string* const paths = dd_alloc(t->alloc, photo_count * sizeof *paths);
	draw_texture_ref* const textures = dd_alloc(t->alloc, photo_count * sizeof *textures);
	bool saved = root.len > 0 && paths != NULL && textures != NULL;
	if (paths != NULL)
	{
		memset(paths, 0, photo_count * sizeof *paths);
	}
	if (textures != NULL)
	{
		memset(textures, 0, photo_count * sizeof *textures);
	}
	for (size_t i = 0; i < photo_count && saved; ++i)
	{
		char name[32];
		(void)snprintf(name, sizeof name, "large-%zu.png", i);
		paths[i] = iw3_intern(join_sub(root, name, path_buf, sizeof path_buf));
		saved = paths[i].len > 0 &&
		        (i == 0 ? write_sized_preview_photo(paths[i], (ld_size){source_edge, source_edge}, 0xb7, 0x27)
		                : iw3_copy_file_to(paths[0], paths[i], false, NULL, NULL, NULL) == DD_OK);
	}
	iw3_ui_test_fixture* const fx = saved ? iw3_ui_test_begin(t, iw3_ui_app(), extent, scale) : NULL;
	draw_textures* table = NULL;
	const bool ready = fx != NULL &&
	                   draw_textures_create(&(draw_textures_config){.slots = photo_count + 16, .alloc = t->alloc},
	                                        t->alloc, &table) == DD_OK;
	iw3_check(t, ready, "scratch PNGs and a detached gallery renderer are ready");
	if (ready)
	{
		iw3_image* const fitted = iw3_load_thumbnail(paths[0], 96, 48);
		const int32_t fitted_edge = source_edge < 48 ? source_edge : 48;
		iw3_check(t, fitted != NULL && fitted->pixels.width == fitted_edge && fitted->pixels.height == fitted_edge,
		          "a thumbnail fits both requested bounds without changing its aspect ratio or enlarging");
		iw3_image_release(fitted);
		const iw3_async_mode prev_mode = iw3_async_mode_now();
		iw3_async_set_mode(IW3_ASYNC_DEFERRED);
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_METADATA, true);
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_SHELL, true);
		ui_window* const w = fx->window.w;
		size_t closes = 0;
		iw3_frame_set_window_test_host(w, record_window_close, &closes);
		static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
		ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
		iw3_view_items_set_textures_for_test(table);
		iw3_view_state* const vs = iw3_view_state_instance();
		const iw3_view_type previous_view = iw3_frame_active_view();
		const uint32_t previous_details = iw3_view_items_detail_kinds();
		const int32_t previous_zoom = iw3_view_items_thumbnail_size();
		/* An earlier case may leave Items active in a window it closed: reset it so this window mounts the view. */
		iw3_frame_view_changed(IW3_VIEW_TYPE_NONE);
		iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
		iw3_view_items_set_thumbnail_size(vs, zoom);
		iw3_array scan;
		iw3_array_init(&scan, sizeof(iw3_folder_item));
		for (size_t i = 0; i < photo_count; ++i)
		{
			iw3_folder_item* const item = iw3_array_push(&scan);
			if (item != NULL)
			{
				*item = (iw3_folder_item){.path = paths[i],
				                          .kind = IW3_ITEM_IMAGE,
				                          .width = source_edge,
				                          .height = source_edge};
			}
		}
		iw3_view_items_set_items(&scan, scan.count);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_async_refuse_ui_for_tests(true);
		(void)iw3_async_drain(photo_count * 4);
		iw3_async_refuse_ui_for_tests(false);
		(void)iw3_async_drain(photo_count * 4);
		char cache_report[160];
		(void)snprintf(cache_report, sizeof cache_report,
		               "Gallery: %" PRIu32 "/%" PRIu32 " records visible, %zu cached bytes in %zu slots",
		               iw3_items_state()->thumb_gallery_range.count, photo_count, iw3_items_state()->thumb_cache_bytes,
		               iw3_items_state()->thumb_cache.count);
		iw3_section(t, cache_report);
		iw3_check(t, iw3_items_state()->thumb_gallery_range.count == photo_count,
		          "the test screen actually shows every fixture thumbnail");
		bool cached = scan.count == photo_count;
		bool bounded = true;
		for (size_t i = 0; i < scan.count; ++i)
		{
			const iw3_item* const item = iw3_listing_at_order(&vs->listing, i);
			const iw3_thumb_cache_entry* const entry = iw3_items_thumb_lookup(item->key, item->thumbnail_timestamp);
			cached = cached && entry != NULL;
			if (entry != NULL)
			{
				textures[i] = entry->tex;
				bounded = bounded && entry->size.width <= 512 && entry->size.height <= 512;
			}
		}
		iw3_check(t, cached && bounded, "every visible PNG stays in the thumbnail cache as a bounded raster");
		size_t repeated_work = 0;
		for (size_t frame = 0; frame < 3; ++frame)
		{
			(void)iw3_ui_test_frame(&fx->window);
			repeated_work += iw3_async_drain(photo_count * 4);
		}
		bool retained = true;
		for (size_t i = 0; i < photo_count; ++i)
		{
			retained = retained && textures[i].generation != 0 && draw_textures_get(table, textures[i]) != NULL;
		}
		iw3_check(t, repeated_work == 0 && retained,
		          "repainting the loaded gallery neither evicts visible thumbnails nor queues another decode");
		if (photo_count > IW3_THUMB_CACHE_SLOTS)
		{
			iw3_check(t, iw3_items_state()->thumb_cache.count > IW3_THUMB_CACHE_SLOTS,
			          "the visible screenful can exceed the normal slot limit");
		}
		if (source_edge == 512)
		{
			iw3_check(t, iw3_items_state()->thumb_cache_bytes > IW3_THUMB_CACHE_BUDGET,
			          "the visible screenful can exceed the normal byte limit");
		}
		if (photo_count > 5)
		{
			ui_window_resize(w, (ld_size){950, 650}, 1.0f);
			(void)iw3_ui_test_frame(&fx->window);
			(void)iw3_async_drain(photo_count * 4);
			bool visible_retained = true;
			for (size_t i = 0; i < scan.count; ++i)
			{
				const iw3_item* const item = iw3_listing_at_order(&vs->listing, i);
				if ((item->flags & IW3_ITEM_VISIBLE) != 0)
				{
					visible_retained = visible_retained && draw_textures_get(table, textures[i]) != NULL;
				}
			}
			iw3_check(t,
			          iw3_items_state()->thumb_gallery_range.count < photo_count && visible_retained &&
			              iw3_items_state()->thumb_cache_bytes <= IW3_THUMB_CACHE_BUDGET &&
			              draw_textures_count(table) <= IW3_THUMB_CACHE_SLOTS,
			          "shrinking the viewport trims off-screen textures back to budget without evicting visible ones");
			const iw3_item* const last = iw3_listing_at_order(&vs->listing, scan.count - 1);
			ui_reveal(iw3_view_items_ops.view(), ID_ITEMS_TILES, last->key);
			(void)iw3_ui_test_frame(&fx->window);
			(void)iw3_async_drain(photo_count * 4);
			(void)iw3_ui_test_frame(&fx->window);
			iw3_check(t,
			          (last->flags & IW3_ITEM_VISIBLE) != 0 &&
			              iw3_items_thumb_lookup(last->key, last->thumbnail_timestamp) != NULL &&
			              iw3_async_drain(photo_count * 4) == 0,
			          "scrolling loads the newly visible end of the folder once and then settles");
		}
		iw3_view_items_set_thumbnail_size(vs, previous_zoom);
		iw3_view_items_set_detail_kinds(vs, previous_details);
		iw3_frame_view_changed(previous_view);
		(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
		iw3_async_set_mode(prev_mode);
		iw3_view_items_reset_for_test();
		iw3_view_items_set_textures_for_test(NULL);
		iw3_view_state_reset();
		iw3_array_free(&scan);
		iw3_frame_set_window_test_host(NULL, NULL, NULL);
		iw3_check(t, draw_textures_count(table) == 0, "gallery teardown releases all thumbnail textures");
	}
	iw3_ui_test_end(fx);
	draw_textures_destroy(table, t->alloc);
	if (root.len > 0)
	{
		bool removed = true;
		for (size_t i = 0; paths != NULL && i < photo_count; ++i)
		{
			if (paths[i].len > 0)
			{
				const dd_status result = sys_path_delete(paths[i], NULL);
				removed = removed && (result == DD_OK || (!saved && result == DD_NOT_FOUND));
			}
		}
		iw3_check(t, sys_dir_remove(root, NULL) == DD_OK && removed, "the large scratch PNGs are cleaned up");
	}
	dd_free(t->alloc, textures, photo_count * sizeof *textures);
	dd_free(t->alloc, paths, photo_count * sizeof *paths);
}

void iw3_test_thumbnail_cache_bounds(dd_test* t)
{
	check_thumbnail_cache(t, 5, 2048, (ld_size){1400, 900}, 1.0f, 128);
	iw3_section(t, "Visible thumbnails exceed the normal byte budget");
	check_thumbnail_cache(t, 129, 512, (ld_size){12000, 12000}, 2.0f, 256);
	iw3_section(t, "Visible thumbnails exceed the normal slot budget");
	check_thumbnail_cache(t, 513, 8, (ld_size){6000, 6000}, 1.0f, 128);
}

void iw3_test_dialog_preview_strip(dd_test* t)
{
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
	draw_textures* table = NULL;
	const dd_status tex_status = draw_textures_create(&(draw_textures_config){.slots = 1}, t->alloc, &table);
	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 16, 8);
	const bool ready = fx != NULL && tex_status == DD_OK && image != NULL;
	iw3_check(t, ready, "a detached host, one texture slot and a synthetic thumbnail are available");
	if (!ready)
	{
		iw3_image_release(image);
		iw3_ui_test_end(fx);
		draw_textures_destroy(table, t->alloc);
		return;
	}
	image->pixels.pixels[0] = 0xb7;
	ui_window* w = fx->window.w;
	chooser_result choice = {0};
	ui_view* v = iw3_dialog_test_folder_search(w, (dd_view_string){0}, iw3_string_empty(), chooser_folder_picked,
	                                           &choice);
	iw3_check(t, v != NULL, "Copy/Move opens without a platform or paths to decode");
	if (v != NULL)
	{
		const iw3_image* const previews[] = {image, image, image, image, image, image};
		const dd_status st = iw3_dialog_test_set_previews(v, previews, 6, 8, table);
		iw3_check(t, st == DD_OK && draw_textures_count(table) == 1,
		          "one slot publishes while the refused thumbnails fall back to their cells");
		const draw_texture_ref ref = check_preview_commands(t, &fx->window, v, table, 20, 8);
		(void)chooser_key(w, v, UI_KEY_ESCAPE, 0);
		iw3_check(t,
		          choice.calls == 1 && !choice.accepted && choice.detached && draw_textures_count(table) == 0 &&
		              draw_textures_get(table, ref) == NULL && sys_atomic_load_u32(&image->shared.refs) == 1,
		          "Escape removes the borrowed texture and releases every thumbnail hold before the callback");
		if (ui_view_shown(v))
		{
			ui_view_close(v);
		}
	}

	choice = (chooser_result){0};
	const dd_string program = DD_STR("Synthetic viewer");
	v = iw3_dialog_test_open_with(w, (dd_view_string){&program, 1}, chooser_program_picked, &choice);
	iw3_check(t, v != NULL, "Open With opens without looking for or starting programs");
	draw_texture_ref ref = {0};
	if (v != NULL)
	{
		const iw3_image* const preview = image;
		const dd_status st = iw3_dialog_test_set_previews(v, &preview, 1, 1, table);
		iw3_check(t, st == DD_OK, "Open With publishes its selected item's preview");
		ref = check_preview_commands(t, &fx->window, v, table, 56, 2);
	}
	iw3_ui_test_end(fx);
	iw3_check(t,
	          choice.calls == 0 && draw_textures_count(table) == 0 && draw_textures_get(table, ref) == NULL &&
	              sys_atomic_load_u32(&image->shared.refs) == 1,
	          "closing the host releases Open With's texture and image without launching anything");
	check_delete_preview(t, table, image);
	iw3_image_release(image);
	draw_textures_destroy(table, t->alloc);
}

typedef struct picker_navigation
{
	size_t calls;
	bool add_history;
	bool synchronize_tree;
	char folder[128];
	char initial_item[128];
} picker_navigation;

static void picker_opened(void* ctx, dd_string folder, bool add_history, bool synchronize_tree, dd_string initial_item)
{
	picker_navigation* result = ctx;
	++result->calls;
	result->add_history = add_history;
	result->synchronize_tree = synchronize_tree;
	iw3_text_copy(dd_slice_of(result->folder, sizeof result->folder), folder);
	iw3_text_copy(dd_slice_of(result->initial_item, sizeof result->initial_item), initial_item);
}

static uint32_t picker_mailbox_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	return iw3_frame_common_event(view, e, reply);
}

static void post_all_picker_results(ui_window* w, ui_view* browse, ui_view* mailbox, dd_view_u8 post)
{
	ui_window_post(w, browse, IW3_POST_TOKEN_BROWSE_FOLDER, post, browse->generation);
	ui_window_post(w, mailbox, IW3_POST_TOKEN_OPEN_FOLDER, post, mailbox->generation);
	ui_window_post(w, mailbox, IW3_POST_TOKEN_OPEN_FILE, post, mailbox->generation);
}

static void test_oversized_browse_path(dd_test* t, ui_window* w, ui_view* view, const char* text, dd_string seed)
{
	_Alignas(8) uint8_t storage[IW3_PATH_CAP + 128];
	char path[IW3_PATH_CAP];
	path[0] = '/';
	memset(path + 1, 'a', sizeof path - 1);
	const dd_string selected = dd_string_make((const uint8_t*)path, sizeof path);
	dd_pack pack = dd_pack_into(dd_slice_of(storage, sizeof storage));
	const pf_paths_block* block = NULL;
	const dd_status packed = pf_paths_pack((dd_view_string){&selected, 1}, PF_PATHS_FILES, 0, 0, 0, &pack, &block);
	iw3_check(t, packed == DD_OK, "the oversized Browse path packs");
	if (packed == DD_OK)
	{
		ui_window_post(w, view, IW3_POST_TOKEN_BROWSE_FOLDER, dd_view_of(block, block->header.size), view->generation);
		iw3_check(t, ui_view_shown(view) && dd_string_eq(iw3_cs(text), seed),
		          "Browse refuses an oversized path rather than inserting a different, truncated path");
	}
}

static void test_picker_posts(dd_test* t, ui_window* w, ui_view* mailbox, dd_string folder, dd_string file,
                              dd_string seed)
{
	chooser_result choice = {0};
	ui_view* v = iw3_dialog_test_folder_search(w, (dd_view_string){0}, seed, chooser_folder_picked, &choice);
	iw3_check(t, v != NULL, "the first Copy/Move folder chooser opens");
	if (v == NULL)
	{
		return;
	}
	const uint64_t old_generation = v->generation;
	ui_view_close(v);
	choice = (chooser_result){0};
	v = iw3_dialog_test_folder_search(w, (dd_view_string){0}, seed, chooser_folder_picked, &choice);
	const ui_def* edit = v != NULL ? chooser_control(v, UI_EDIT, 0) : NULL;
	iw3_check(t, edit != NULL, "the folder chooser reopens with a destination edit");
	if (edit == NULL)
	{
		if (v != NULL)
		{
			ui_view_close(v);
		}
		return;
	}
	const char* text = (const char*)v + edit->buffer;
	picker_navigation nav = {0};
	iw3_frame_set_picker_open_test_handler(picker_opened, &nav);

	const dd_string paths[] = {folder, file};
	static const struct
	{
		size_t count;
		uint32_t kind;
		uint32_t flags;
		const char* failure;
	} ignored[] = {
		{0, PF_PATHS_FILES, PF_PATHS_CANCELLED, "a cancelled picker leaves the destination and navigation unchanged"},
		{1, PF_PATHS_FILES, PF_PATHS_CANCELLED, "cancellation takes precedence over an unexpected path"},
		{0, PF_PATHS_FILES, 0, "an empty result does not act"},
		{1, PF_PATHS_TEXT, 0, "a path-looking string in an irrelevant result kind does not act"},
		{2, PF_PATHS_FILES, 0, "a single-select picker does not act on multiple paths"},
	};
	for (size_t i = 0; i < sizeof ignored / sizeof ignored[0]; ++i)
	{
		_Alignas(8) uint8_t storage[512];
		dd_pack pack = dd_pack_into(dd_slice_of(storage, sizeof storage));
		const pf_paths_block* block = NULL;
		const dd_status packed = pf_paths_pack((dd_view_string){paths, ignored[i].count}, ignored[i].kind,
		                                       ignored[i].flags, 0, 0, &pack, &block);
		iw3_check(t, packed == DD_OK, "the ignored picker result packs");
		if (packed == DD_OK)
		{
			post_all_picker_results(w, v, mailbox, dd_view_of(block, block->header.size));
			iw3_check(t, choice.calls == 0 && nav.calls == 0 && dd_string_eq(iw3_cs(text), seed), ignored[i].failure);
			nav.calls = 0;
			if (!dd_string_eq(iw3_cs(text), seed))
			{
				(void)ui_set_text(v, edit->id, seed);
			}
		}
	}

	_Alignas(8) uint8_t storage[512];
	dd_pack pack = dd_pack_into(dd_slice_of(storage, sizeof storage));
	const pf_paths_block* block = NULL;
	const dd_status packed = pf_paths_pack((dd_view_string){paths, 1}, PF_PATHS_FILES, 0, 0, 0, &pack, &block);
	iw3_check(t, packed == DD_OK, "a real single-folder result packs");
	if (packed == DD_OK)
	{
		const dd_view_u8 post = dd_view_of(block, block->header.size);
		post_all_picker_results(w, v, mailbox, dd_view_of(post.p, post.len - 1));
		iw3_check(t, choice.calls == 0 && nav.calls == 0 && dd_string_eq(iw3_cs(text), seed),
		          "a truncated block does not change the edit or open anything");

		dd_ref ref;
		memcpy(&ref, storage + block->items.off, sizeof ref);
		storage[ref.off + 1] = 0;
		post_all_picker_results(w, v, mailbox, post);
		iw3_check(t, choice.calls == 0 && nav.calls == 0 && dd_string_eq(iw3_cs(text), seed),
		          "an embedded NUL does not turn the selected path into a different one");

		const dd_ref empty_ref = {0};
		memcpy(storage + block->items.off, &empty_ref, sizeof empty_ref);
		post_all_picker_results(w, v, mailbox, post);
		iw3_check(t, choice.calls == 0 && nav.calls == 0 && dd_string_eq(iw3_cs(text), seed),
		          "a path entry with no valid text does not change the edit or open anything");
	}
	test_oversized_browse_path(t, w, v, text, seed);

	const dd_status repacked = pf_paths_pack((dd_view_string){paths, 1}, PF_PATHS_FILES, 0, 0, 0, &pack, &block);
	iw3_check(t, repacked == DD_OK, "the valid folder selection is restored");
	if (repacked == DD_OK)
	{
		const dd_view_u8 post = dd_view_of(block, block->header.size);
		ui_window_post(w, v, IW3_POST_TOKEN_OPEN_FOLDER, post, v->generation);
		ui_window_post(w, mailbox, IW3_POST_TOKEN_BROWSE_FOLDER, post, mailbox->generation);
		iw3_check(t, choice.calls == 0 && nav.calls == 0 && dd_string_eq(iw3_cs(text), seed),
		          "an unrelated result token is ignored by both handlers");
		ui_window_post(w, v, IW3_POST_TOKEN_BROWSE_FOLDER, post, old_generation);
		ui_window_post(w, mailbox, IW3_POST_TOKEN_OPEN_FOLDER, post, mailbox->generation - 1);
		ui_window_post(w, mailbox, IW3_POST_TOKEN_OPEN_FILE, post, mailbox->generation - 1);
		iw3_check(t, choice.calls == 0 && nav.calls == 0 && dd_string_eq(iw3_cs(text), seed),
		          "a result from before the chooser reopened or before the mailbox's generation is ignored");

		ui_window_post(w, v, IW3_POST_TOKEN_BROWSE_FOLDER, post, v->generation);
		iw3_check(t, ui_view_shown(v) && choice.calls == 0 && dd_string_eq(iw3_cs(text), folder),
		          "Browse fills the destination without accepting or transferring");
		ui_window_post(w, mailbox, IW3_POST_TOKEN_OPEN_FOLDER, post, mailbox->generation);
		iw3_check(t,
		          nav.calls == 1 && nav.add_history && nav.synchronize_tree &&
		              dd_string_eq(iw3_cs(nav.folder), folder) && nav.initial_item[0] == '\0',
		          "Open Folder navigates to the chosen folder with no selected item");
	}

	nav = (picker_navigation){0};
	const dd_status file_packed = pf_paths_pack((dd_view_string){&file, 1}, PF_PATHS_FILES, 0, 0, 0, &pack, &block);
	iw3_check(t, file_packed == DD_OK, "a real single-file result packs");
	if (file_packed == DD_OK)
	{
		ui_window_post(w, mailbox, IW3_POST_TOKEN_OPEN_FILE, dd_view_of(block, block->header.size),
		               mailbox->generation);
		iw3_check(t,
		          nav.calls == 1 && nav.add_history && nav.synchronize_tree &&
		              dd_string_eq(iw3_cs(nav.folder), folder) && dd_string_eq(iw3_cs(nav.initial_item), file),
		          "Open File navigates to the parent and preserves the selected item");
	}
	iw3_frame_set_picker_open_test_handler(NULL, NULL);

	(void)chooser_key(w, v, UI_KEY_ENTER, 0);
	iw3_check(t,
	          choice.calls == 1 && choice.accepted && choice.detached && iw3_path_equal(iw3_cs(choice.value), folder),
	          "only explicit acceptance hands the Browse destination to the transfer callback");
	if (ui_view_shown(v))
	{
		ui_view_close(v);
	}
}

void iw3_test_dialog_picker_results(dd_test* t)
{
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "picker results have a detached synthetic host");
	if (fx == NULL)
	{
		return;
	}
	ui_window* w = fx->window.w;
	static const ui_slot slot = {.slot = IW3_SLOT_TITLE, .dock = UI_FILL};
	ui_window_set_slots(w, (ui_slot_list){&slot, 1});
	static const ui_def definition[] = {{.kind = UI_COLUMN}};
	ui_view mailbox = {.def = definition, .count = 1, .size = sizeof mailbox};
	const dd_status shown = ui_window_set_view(w, IW3_SLOT_TITLE, &mailbox, picker_mailbox_fn, NULL);
	iw3_check(t, shown == DD_OK, "the synthetic mailbox uses the real common event handler");
	if (shown == DD_OK)
	{
		char folder_buf[64], file_buf[64], seed_buf[64];
		const dd_string folder = iw3_test_fixture_path("C:\\DialogChoice", dd_slice_of(folder_buf, sizeof folder_buf));
		const dd_string file = iw3_test_fixture_path("C:\\DialogChoice\\Photo.jpg",
		                                             dd_slice_of(file_buf, sizeof file_buf));
		const dd_string seed = iw3_test_fixture_path("C:\\Other", dd_slice_of(seed_buf, sizeof seed_buf));
		test_picker_posts(t, w, &mailbox, folder, file, seed);
	}
	iw3_ui_test_end(fx);
}

static bool title_completion_visible(iw3_ui_test_fixture* fx, dd_string path)
{
	(void)iw3_ui_test_frame(&fx->window);
	dd_pack pack;
	const ui_snapshot* const snapshot = take_snapshot(fx->window.w, &pack);
	bool found = false;
	if (snapshot != NULL)
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snapshot);
		for (size_t i = 0; i < nodes.len && !found; ++i)
		{
			const ui_snapshot_node* const node = &nodes.p[i];
			found = node->surface != 0 && iw3_path_equal(ui_snapshot_string(snapshot, node->name), path);
		}
	}
	free_snapshot(snapshot, &pack);
	return found;
}

static void exercise_title_completions(dd_test* t, iw3_ui_test_fixture* fx, dd_string parent, dd_string child_a,
                                       dd_string child_b)
{
	static const ui_slot slot = {.slot = IW3_SLOT_TITLE, .dock = UI_TOP};
	ui_window* const w = fx->window.w;
	ui_window_set_slots(w, (ui_slot_list){&slot, 1});
	ui_view* const title = iw3_toolbar_title_view();
	const dd_status mounted = ui_window_set_view(w, IW3_SLOT_TITLE, title, iw3_toolbar_title_fn, NULL);
	iw3_check(t, mounted == DD_OK, "the real address bar is mounted on a detached window");
	if (mounted != DD_OK)
	{
		return;
	}

	iw3_toolbar_set_address_text(iw3_string_empty());
	(void)iw3_ui_test_frame(&fx->window);
	(void)ui_focus(title, IW3_TITLE_ADDRESS);
	(void)ui_window_input(w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_F1 + 3});
	(void)ui_window_input(w, &(ui_input){.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .text = parent});
	(void)ui_window_input(w, &(ui_input){.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .text = DD_STR("/")});
	const bool shows_a = title_completion_visible(fx, child_a);
	iw3_check(t, shows_a && title_completion_visible(fx, child_b),
	          "typing the trailing separator offers both child folders immediately");
	(void)ui_window_input(w, &(ui_input){.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .text = DD_STR("alpha")});
	iw3_check(t, title_completion_visible(fx, child_a) && !title_completion_visible(fx, child_b),
	          "typing a leaf prefix narrows the actual completion popup");

	(void)ui_window_set_view(w, IW3_SLOT_TITLE, NULL, NULL, NULL);
	iw3_toolbar_set_address_text(iw3_string_empty());
}

void iw3_test_title_path_completions(dd_test* t)
{
	char path_buf[IW3_PATH_CAP];
	const dd_string root = iw3_intern(make_preview_fixture_folder(path_buf, sizeof path_buf));
	const dd_string alpha = iw3_intern(join_sub(root, "alpha", path_buf, sizeof path_buf));
	const dd_string beta = iw3_intern(join_sub(root, "beta", path_buf, sizeof path_buf));
	const bool made_alpha = root.len > 0 && alpha.len > 0 && sys_dir_create(alpha, NULL) == DD_OK;
	const bool made_beta = root.len > 0 && beta.len > 0 && sys_dir_create(beta, NULL) == DD_OK;
	iw3_ui_test_fixture* const fx = made_alpha && made_beta
	                                    ? iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){950, 350}, 1.0f)
	                                    : NULL;
	iw3_check(t, fx != NULL, "the detached address bar and two private child folders are ready");
	if (fx != NULL)
	{
		exercise_title_completions(t, fx, root, alpha, beta);
		iw3_ui_test_end(fx);
	}
	const bool removed_alpha = !made_alpha || sys_dir_remove(alpha, NULL) == DD_OK;
	const bool removed_beta = !made_beta || sys_dir_remove(beta, NULL) == DD_OK;
	const bool removed_root = root.len == 0 || sys_dir_remove(root, NULL) == DD_OK;
	iw3_check(t, removed_alpha && removed_beta && removed_root, "the private folder fixture is removed");
}

void iw3_test_window_bars(dd_test* t)
{
	iw3_section(t, "Title and status bars");
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "the bar test window is created");
	if (fx == NULL)
	{
		return;
	}

	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	ui_window* w = fx->window.w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_TITLE, .dock = UI_TOP},
	                                {.slot = IW3_SLOT_STATUS, .dock = UI_BOTTOM},
	                                {.slot = IW3_SLOT_MODE_BAR, .dock = UI_LEFT},
	                                {.slot = IW3_SLOT_FOLDER_TREE, .dock = UI_LEFT},
	                                {.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	const iw3_view_type previous_view = iw3_frame_active_view();
	const bool mounted = ui_window_set_view(w, IW3_SLOT_TITLE, iw3_toolbar_title_view(), iw3_toolbar_title_fn, NULL) ==
	                         DD_OK &&
	                     ui_window_set_view(w, IW3_SLOT_STATUS, iw3_toolbar_status_view(), iw3_toolbar_status_fn,
	                                        NULL) == DD_OK;
	iw3_check(t, mounted, "both bars mount on the synthetic window");
	if (mounted)
	{
		iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
		iw3_commands_update_state();
		iw3_toolbar_sync();
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t,
		          ui_window_slot_shown(w, IW3_SLOT_TITLE) && ui_window_slot_shown(w, IW3_SLOT_STATUS) &&
		              ui_window_slot_shown(w, IW3_SLOT_CLIENT),
		          "the title bar tops the window and the status bar ends it, the body between them");

		dd_pack pack;
		const ui_snapshot* snap = take_snapshot(w, &pack);
		const ui_snapshot_node* back_btn = snap_find_command(snap, IW3_CMD_BACK);
		const ui_snapshot_node* new_ver = title_button(snap, IW3_TITLE_NEW_VERSION);
		const ui_snapshot_node* fav_btn = snap_find_command(snap, IW3_CMD_FAVORITE);
		const ui_snapshot_node* open_btn = snap_find_command(snap, IW3_CMD_OPEN_FOLDER);
		const ui_snapshot_node* menu_btn = title_button(snap, IW3_TITLE_MENU);
		const ui_snapshot_node* crumb_node = snap_find_kind(snap, UI_BREADCRUMB);
		iw3_check(t,
		          back_btn != NULL && fav_btn != NULL && open_btn != NULL && crumb_node != NULL &&
		              ((new_ver != NULL) == iw3_command_visible(IW3_CMD_NEW_VERSION)),
		          "a wide window shows navigation and shows the update lightbulb only for an available update");
		const ui_snapshot_node* tree_btn = snap_find_command(snap, IW3_CMD_FOLDER_TREE);
		iw3_check(t, tree_btn == NULL || tree_btn->view != (back_btn != NULL ? back_btn->view : 0),
		          "the folder tree's button is the side bar's alone, not the title bar's");
		iw3_check(t,
		          menu_btn != NULL && iw3_command_icon(IW3_CMD_MENU) == IW3_ICON_MORE &&
		              dd_string_eq(iw3_command_text(IW3_CMD_MENU), iw3_cs("Settings and more")),
		          "\"...\" opens the main menu beside Open folder, near the address");
		iw3_check(t, crumb_node != NULL && crumb_node->width > 0 && crumb_node->height > 0,
		          "the breadcrumbs fill the address box in place of an edit");
		free_snapshot(snap, &pack);

		check_navigation_resize(t, fx);
		iw3_frame_set_fullscreen(true);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t,
		          iw3_frame_is_full_screen() && !ui_window_slot_shown(w, IW3_SLOT_TITLE) &&
		              !ui_window_slot_shown(w, IW3_SLOT_STATUS),
		          "full screen gives the whole window to the picture");
		iw3_frame_set_fullscreen(false);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t,
		          !iw3_frame_is_full_screen() && ui_window_slot_shown(w, IW3_SLOT_TITLE) &&
		              ui_window_slot_shown(w, IW3_SLOT_STATUS),
		          "leaving full screen brings the bars back");
	}
	iw3_frame_view_changed(previous_view);
	iw3_ui_test_end(fx);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
	iw3_async_set_mode(prev_mode);
	iw3_view_items_reset_for_test();
	iw3_view_state_reset();
}

/* ---- test_updates -------------------------------------------------------------------------------------------- */

static iw3_update_check_result offline_update(dd_string version, bool has_first_run, bool first_run, bool environment)
{
	(void)has_first_run;
	(void)first_run;
	(void)environment;
	return iw3_updates_parse_response(503, iw3_cs(""), version);
}

void iw3_test_update_completion(dd_test* t)
{
	iw3_section(t, "Joining a daily update check");
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1000, 700}, 1.0f);
	iw3_check(t, fx != NULL, "the update window is created");
	if (fx == NULL) return;
	size_t closes = 0;
	iw3_frame_set_window_test_host(fx->window.w, record_window_close, &closes);
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_app_state* app = iw3_app_state_get();
	const bool network = app->network_allowed;
	app->network_allowed = true;
	char saved[sizeof app->available_version];
	memcpy(saved, app->available_version, sizeof saved);
	iw3_check(t, iw3_frame_queue_update_check(offline_update) == DD_OK && !iw3_frame_checking_for_updates(),
	          "the daily check does not block exit");
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_WEB, true);
	iw3_frame_show_update_dialog();
	iw3_check(t, iw3_frame_checking_for_updates() && iw3_dialog_is_open(),
	          "the manual check joins without posting a second request");
	iw3_async_refuse_ui_for_tests(true);
	(void)iw3_async_drain(100);
	iw3_check(t,
	          !app->update_pending && !iw3_frame_checking_for_updates() && !iw3_dialog_shows_work() &&
	              memcmp(saved, app->available_version, sizeof saved) == 0,
	          "a refused UI post still ends the wait and preserves the cached offer on failure");
	if (iw3_dialog_is_open()) (void)iw3_dialog_press_default();
	iw3_async_refuse_ui_for_tests(false);
	iw3_frame_show_update_dialog();
	iw3_check(t, !app->update_pending && !iw3_frame_checking_for_updates() && !iw3_dialog_shows_work(),
	          "a refused retry leaves the window usable");
	if (iw3_dialog_is_open()) (void)iw3_dialog_press_default();
	app->network_allowed = network;
	iw3_async_set_mode(prev_mode);
	iw3_ui_test_end(fx);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
}

static void noop_busy_work(void* ctx)
{
	(void)ctx;
}

static void set_u32_busy_work(void* ctx)
{
	uint32_t* flag = (uint32_t*)ctx;
	if (flag != NULL)
	{
		sys_atomic_store_u32(flag, 1u);
	}
}

void iw3_test_updates(dd_test* t)
{
	iw3_section(t, "Update checks");
	iw3_app_version v_full = {0};
	iw3_app_version v_short = {0};
	iw3_app_version v_bad = {0};
	iw3_check(t,
	          iw3_app_version_parse(iw3_cs("3.0.0.8"), &v_full) && v_full.major == 3 && v_full.minor == 0 &&
	              v_full.patch == 0 && v_full.build == 8 && iw3_app_version_parse(iw3_cs(" v3.0.10 "), &v_short) &&
	              v_short.major == 3 && v_short.minor == 0 && v_short.patch == 10 && v_short.build == 0 &&
	              !iw3_app_version_parse(iw3_cs(""), &v_bad) && !iw3_app_version_parse(iw3_cs("3.0.bad"), &v_bad) &&
	              !iw3_app_version_parse(iw3_cs("1.2.3.4.5"), &v_bad),
	          "version parser accepts 1-4 dotted numbers and rejects malformed strings");
	iw3_check(t,
	          iw3_updates_is_newer(iw3_cs("3.0.0.10"), iw3_cs("3.0.0.9")) &&
	              iw3_updates_is_newer(iw3_cs("3.1.0.0"), iw3_cs("3.0.9.99")) &&
	              !iw3_updates_is_newer(iw3_cs("3.0.0.8"), iw3_cs("3.0.0.8")) &&
	              !iw3_updates_is_newer(iw3_cs("3.0.0.7"), iw3_cs("3.0.0.8")) &&
	              !iw3_updates_is_newer(iw3_cs("bad"), iw3_cs("3.0.0.8")),
	          "version comparison orders components numerically and never downgrades");

	iw3_check(t,
	          dd_string_eq(iw3_updates_setup_file_name(SYS_ARCH_X64), iw3_cs("imagewalker-3.0-setup.exe")) &&
	              dd_string_eq(iw3_updates_setup_file_name(SYS_ARCH_ARM64), iw3_cs("imagewalker-3.0-setup.exe")) &&
	              dd_string_eq(iw3_updates_setup_file_name(SYS_ARCH_X86), iw3_cs("imagewalker-3.0-setup-x86.exe")),
	          "an update fetches the setup for the Windows it runs on: the 32-bit one on 32-bit Windows");

	uint8_t pbuf[IW3_LINE_CAP];
	const dd_string daily = iw3_updates_build_path(iw3_cs("3.0.0.8"), iw3_cs("Windows 11"), true, true, true,
	                                               UINT64_C(0x104811), dd_slice_of(pbuf, sizeof pbuf));
	iw3_check(t,
	          txt_str_starts(daily, iw3_cs("/ver?")) && str_find(daily, iw3_cs("v=3.0.0.8")) != SIZE_MAX &&
	              str_find(daily, iw3_cs("f=1")) != SIZE_MAX && str_find(daily, iw3_cs("os=Windows")) != SIZE_MAX &&
	              str_find(daily, iw3_cs("s=104811")) != SIZE_MAX && str_find(daily, iw3_cs("ft=")) == SIZE_MAX,
	          "daily /ver request carries version, first-run, OS and environment without feature flags");

	const dd_string manual = iw3_updates_build_path(iw3_cs("3.0.0.8"), iw3_cs("Linux"), false, false, false, 0,
	                                                dd_slice_of(pbuf, sizeof pbuf));
	iw3_check(t,
	          txt_str_starts(manual, iw3_cs("/ver?")) && str_find(manual, iw3_cs("v=3.0.0.8")) != SIZE_MAX &&
	              str_find(manual, iw3_cs("os=Linux")) != SIZE_MAX && str_find(manual, iw3_cs("&f=")) == SIZE_MAX &&
	              str_find(manual, iw3_cs("?f=")) == SIZE_MAX && str_find(manual, iw3_cs("&s=")) == SIZE_MAX &&
	              str_find(manual, iw3_cs("?s=")) == SIZE_MAX && str_find(manual, iw3_cs("&ft=")) == SIZE_MAX &&
	              str_find(manual, iw3_cs("?ft=")) == SIZE_MAX,
	          "manual /ver request carries only version and OS");

	const iw3_update_check_result offered = iw3_updates_parse_response(
		200, iw3_cs("{\"current_version\":\"3.0.0.9\",\"action\":\"update\"}"), iw3_cs("3.0.0.8"));
	const iw3_update_check_result current = iw3_updates_parse_response(
		200, iw3_cs("{\"current_version\":\"3.0.0.8\",\"action\":\"none\"}"), iw3_cs("3.0.0.8"));
	const iw3_update_check_result failed_status = iw3_updates_parse_response(503,
	                                                                         iw3_cs(
																				 "{\"current_version\":\"3.0.0.9\"}"),
	                                                                         iw3_cs("3.0.0.8"));
	const iw3_update_check_result failed_body = iw3_updates_parse_response(200,
	                                                                       iw3_cs("{\"current_version\":\"invalid\"}"),
	                                                                       iw3_cs("3.0.0.8"));
	iw3_check(t,
	          offered.ok && dd_string_eq(iw3_cs(offered.current_version), iw3_cs("3.0.0.9")) &&
	              offered.update_available && current.ok && !current.update_available && !failed_status.ok &&
	              !failed_body.ok,
	          "/ver response parser recognises offers, up-to-date answers and errors");

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS),
	          "the update test window is created");
	iw3_check(t,
	          iw3_command_icon(IW3_CMD_NEW_VERSION) == IW3_ICON_LIGHTBULB && !iw3_command_visible(IW3_CMD_NEW_VERSION),
	          "new_version uses the highlighted lightbulb icon and stays hidden while up to date");

	iw3_app_state* app = iw3_app_state_get();
	app->check_for_updates = true;
	(void)iw3_text_copy(dd_slice_of((uint8_t*)app->available_version, sizeof app->available_version),
	                    iw3_cs("99.0.0.0"));
	app->min_show_update_day = 0;
	iw3_commands_update_state();
	uint8_t tip_buf[IW3_LINE_CAP];
	const dd_string tip = iw3_updates_tooltip(iw3_cs(app->available_version), iw3_app_version_text(),
	                                          dd_slice_of(tip_buf, sizeof tip_buf));
	iw3_check(t,
	          iw3_frame_new_version_available() && iw3_command_visible(IW3_CMD_NEW_VERSION) &&
	              str_find(tip, iw3_cs("99.0.0.0")) != SIZE_MAX,
	          "a newer available version shows the lightbulb button with the offered version in its tooltip");

	const int32_t next_week = (int32_t)(sys_utc_now() / (INT64_C(86400) * 10000000)) + 7;
	app->min_show_update_day = next_week;
	iw3_commands_update_state();
	iw3_check(t, !iw3_frame_new_version_available() && !iw3_command_visible(IW3_CMD_NEW_VERSION),
	          "snoozing an update hides the lightbulb until the reminder day");

	app->check_for_updates = false;
	app->min_show_update_day = 0;
	iw3_commands_update_state();
	iw3_check(t, !iw3_frame_new_version_available() && !iw3_command_visible(IW3_CMD_NEW_VERSION),
	          "disabling update checks in options hides the lightbulb button");

	iw3_settings* s = iw3_setting();
	s->check_for_updates = false;
	(void)iw3_text_copy(dd_slice_of((uint8_t*)s->available_version, sizeof s->available_version), iw3_cs("99.0.0.0"));
	s->first_run_ever = false;
	iw3_settings_write();
	iw3_settings_read();
	iw3_check(t,
	          !iw3_setting()->check_for_updates &&
	              dd_string_eq(iw3_cs(iw3_setting()->available_version), iw3_cs("99.0.0.0")) &&
	              !iw3_setting()->first_run_ever,
	          "update check preference and version state persist across restarts");

	iw3_main_window_access headless;
	iw3_check(t, iw3_main_window_access_init(&headless, t, NULL, IW3_TEST_FRAME_HEADLESS),
	          "headless window created for modal busy dialog test");
	iw3_check(t,
	          !iw3_updates_run_busy_dialog(iw3_frame_window(), IW3_ICON_LIGHTBULB, iw3_cs("Updates"),
	                                       iw3_cs("Checking for updates..."), noop_busy_work, NULL),
	          "busy dialog returns false cleanly when the frame has no native dialog host");

	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_INLINE);

	iw3_updates_busy_test_host busy_host;
	memset(&busy_host, 0, sizeof busy_host);
	busy_host.active = true;
	iw3_updates_set_busy_test_host(&busy_host);

	uint32_t ran = 0;
	const bool completed = iw3_updates_run_busy_dialog(headless.ui_fx->window.w, IW3_ICON_LIGHTBULB, iw3_cs("Updates"),
	                                                   iw3_cs("Checking for updates..."), set_u32_busy_work, &ran);
	iw3_check(t, completed && sys_atomic_load_u32(&ran) != 0 && busy_host.opened && busy_host.closed,
	          "modal busy dialog runs background work on the web queue and closes cleanly on completion");

	memset(&busy_host, 0, sizeof busy_host);
	busy_host.active = true;
	busy_host.cancel_immediately = true;
	uint32_t late_ran = 0;
	const bool cancelled = iw3_updates_run_busy_dialog(headless.ui_fx->window.w, IW3_ICON_DOWNLOAD, iw3_cs("Updates"),
	                                                   iw3_cs("Please wait while the update is downloaded..."),
	                                                   set_u32_busy_work, &late_ran);
	iw3_check(t, !cancelled && busy_host.cancelled, "cancelling the modal busy dialog returns false cleanly");

	iw3_updates_set_busy_test_host(NULL);
	iw3_async_set_mode(prev_mode);
	iw3_main_window_access_fini(&headless);
	iw3_main_window_access_fini(&host);
}

/* ---- test_crash_reports -------------------------------------------------------------------------------------- */

static int32_t crash_test_post(void* ctx, const web_request* request)
{
	int* posts = ctx;
	++*posts;
	return request->verb == WEB_POST && dd_string_eq(request->path, iw3_cs("/crash")) && *posts > 1 ? 200 : 503;
}

void iw3_test_crash_delivery(dd_test* t)
{
	pf_config config;
	pf_app app;
	iw3_app_config(&config, &app, NULL);
	uint8_t stem_buf[128];
	dd_string stem = {0};
	const web_crash_destination dest = iw3_crash_report_destination();
	iw3_check(t,
	          config.crash_reports &&
	              sys_app_stem(config.name, dd_slice_of(stem_buf, sizeof stem_buf), &stem) == DD_OK &&
	              dd_string_eq(stem, dest.app_stem) && dest.previous_log.len == 0,
	          "desktop capture and delivery agree on the file stem and keep logs local");

	uint8_t root_buf[IW3_PATH_CAP];
	const dd_string folder = iw3_test_fixture_folder("iw30-crash", dd_slice_of(root_buf, sizeof root_buf));
	if (!folder.len || sys_dir_create(folder, NULL) != DD_OK)
	{
		iw3_check(t, false, "create private crash folder");
		return;
	}
	char path_buf[IW3_PATH_CAP];
	const dd_string path = join_sub(folder, "imagewalker 3.0-crash-20260101-000200-42.txt", path_buf, sizeof path_buf);
	const char* report = "libdesktop crash report 1\napplication: ImageWalker 3.0\nthread: 77\n"
						 "-- text 25\nRelease: 3.0\nReports: yes\n-- end\n";
	int posts = 0;
	const web_crash_transport transport = {&posts, crash_test_post};
	web_crash_policy policy = {.run_may_report = true, .user_allows = true, .online = true};
	iw3_check(t,
	          write_cstr_file(path, report) && iw3_send_pending_crash_reports(folder, policy, &transport) == DD_OK &&
	              posts == 1 && path_exists_any(path),
	          "temporary failure keeps the report");
	iw3_check(t,
	          iw3_send_pending_crash_reports(folder, policy, &transport) == DD_OK && posts == 2 &&
	              !path_exists_any(path),
	          "the next start retries successfully and removes the report");
	policy.user_allows = false;
	iw3_check(t,
	          write_cstr_file(path, report) && iw3_send_pending_crash_reports(folder, policy, &transport) == DD_OK &&
	              posts == 2 && !path_exists_any(path),
	          "opt-out removes the report without posting");
	iw3_check(t, sys_dir_remove(folder, NULL) == DD_OK, "remove private crash folder");
}

void iw3_test_crash_reports(dd_test* t)
{
	iw3_section(t, "Crash reports");
	uint8_t rbuf1[SYS_CRASH_MAX_TEXT], rbuf2[SYS_CRASH_MAX_TEXT];
	const dd_string text_yes = iw3_crash_report_text(true, dd_slice_of(rbuf1, sizeof rbuf1));
	const web_crash_run run = web_crash_read_run(text_yes);
	iw3_check(t, dd_string_eq(run.release, iw3_app_version_text()) && run.build.len == 0 && run.reports,
	          "a report names the release that crashed, and that the run sends reports");

	const dd_string text_no = iw3_crash_report_text(false, dd_slice_of(rbuf2, sizeof rbuf2));
	iw3_check(t, !web_crash_read_run(text_no).reports && text_yes.len < SYS_CRASH_MAX_TEXT,
	          "or that it sends none, in the room a report has for it");

	const web_crash_destination to = iw3_crash_report_destination();
	iw3_check(t,
	          dd_string_eq(to.host, iw3_cs("diffractor.com")) && dd_string_eq(to.product, iw3_cs("ImageWalker")) &&
	              to.deflate.compress != NULL,
	          "reports go to diffractor.com as ImageWalker's, compressed");

	uint8_t sample[4128];
	memcpy(sample, "a minidump ", 11);
	memset(sample + 11, 0, 4096);
	memcpy(sample + 11 + 4096, " and repeats", 12);
	const size_t sample_len = 11 + 4096 + 12;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 8192);
	dd_view_u8 deflated = {0};
	const bool ok = iw3_deflate_raw(NULL, dd_view_of(sample, sample_len), &scratch, &deflated) && deflated.len > 0 &&
	                deflated.len < sample_len;
	iw3_check(t, ok, "a report's files are deflated as zlib inflates them");
	dd_arena_free(&scratch);

	iw3_settings_reset();
	iw3_check(t, iw3_setting()->send_crash_reports, "crash reports are sent unless the user turns them off");
	iw3_setting()->send_crash_reports = false;
	iw3_settings_write();
	iw3_settings_read();
	iw3_check(t, !iw3_setting()->send_crash_reports, "and that choice persists across restarts");
}

/* ---- test_breadcrumbs ---------------------------------------------------------------------------------------- */

typedef struct ta_crumb_view
{
	ui_view view;
	iw3_breadcrumbs_state crumbs;
	dd_string opened[8];
	size_t opened_count;
} ta_crumb_view;

static const ui_def ta_crumb_defs[] = {
	{.kind = UI_BREADCRUMB,
     .id = 1,
     .min_width = 80,
     .height = 30,
     .state = offsetof(ta_crumb_view, crumbs.breadcrumb),
     .buffer = offsetof(ta_crumb_view, crumbs.path_buf),
     .capacity = sizeof(((ta_crumb_view*)0)->crumbs.path_buf),
     .extra = offsetof(ta_crumb_view, crumbs.items),
     .extra_capacity = sizeof(((ta_crumb_view*)0)->crumbs.items),
     .stride = sizeof(ui_crumb_item)},
};

static uint32_t ta_crumb_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;
	ta_crumb_view* v = (ta_crumb_view*)view;
	if (e->type == UI_EV_SELECT && e->id == 1 && e->item >= 1 && e->item < v->crumbs.breadcrumb.count)
	{
		if (v->opened_count < 8)
		{
			v->opened[v->opened_count++] = iw3_breadcrumbs_path_for_key(&v->crumbs, e->item);
		}
		return UI_DONE;
	}
	if (e->type == UI_EV_SELECT && e->id == 1 && e->item == v->crumbs.breadcrumb.count)
	{
		return UI_DONE;
	}
	return UI_DEFAULT;
}

void iw3_test_breadcrumbs(dd_test* t)
{
	iw3_section(t, "Breadcrumbs");
	uint8_t fbuf[IW3_PATH_CAP], pbuf[IW3_PATH_CAP];
	const dd_string folder = iw3_test_fixture_path("C:\\test builds\\Flickr", dd_slice_of(fbuf, sizeof fbuf));
	const dd_string parent = iw3_test_fixture_path("C:\\test builds", dd_slice_of(pbuf, sizeof pbuf));

	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){600, 30}, 1.0f);
	static ta_crumb_view cv;
	memset(&cv, 0, sizeof cv);
	cv.view.def = ta_crumb_defs;
	cv.view.count = 1;
	cv.view.size = sizeof cv;
	cv.view.name = iw3_cs("crumbs_test");
	iw3_breadcrumbs_init(&cv.crumbs);
	static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(fx->window.w, (ui_slot_list){slots, 1});
	(void)ui_window_set_view(fx->window.w, 1, &cv.view, ta_crumb_view_fn, NULL);
	iw3_breadcrumbs_set_folder(&cv.crumbs, &cv.view, 1, folder);
	(void)iw3_ui_test_frame(&fx->window);

	iw3_breadcrumbs_state* crumbs = &cv.crumbs;
	iw3_check(t,
	          crumbs->breadcrumb.count >= 3 &&
	              iw3_path_equal(iw3_breadcrumbs_path_for_key(crumbs, crumbs->items[crumbs->breadcrumb.count - 1].key),
	                             folder) &&
	              dd_string_eq(iw3_cs(crumbs->items[crumbs->breadcrumb.count - 2].text), iw3_cs("test builds")),
	          "a wide address shows a part for each folder from the root down to the one shown");
	if (crumbs->breadcrumb.count >= 3)
	{
		const ui_snapshot* s = iw3_ui_test_snapshot(&fx->window);
		if (s != NULL)
		{
			const ui_snapshot_node_list nl = ui_snapshot_nodes(s);
			uint32_t view_idx = 0;
			int32_t prev_x = 0, prev_y = 0, last_x = 0, last_y = 0;
			bool found_prev = false, found_last = false;
			for (size_t i = 0; i < nl.len; ++i)
			{
				const dd_string nm = ui_snapshot_string(s, nl.p[i].name);
				if (nl.p[i].id == 1 && nl.p[i].role == UI_ROLE_BUTTON)
				{
					view_idx = nl.p[i].view;
					if (dd_string_eq(nm, iw3_cs("test builds")))
					{
						prev_x = nl.p[i].x + nl.p[i].width / 2;
						prev_y = nl.p[i].y + nl.p[i].height / 2;
						found_prev = true;
					}
					else if (dd_string_eq(nm, iw3_cs("Flickr")))
					{
						last_x = nl.p[i].x + nl.p[i].width / 2;
						last_y = nl.p[i].y + nl.p[i].height / 2;
						found_last = true;
					}
				}
			}
			(void)view_idx;
			dd_block_free(&s->block, t->alloc);
			if (found_prev)
			{
				ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
				                                          .via = UI_VIA_POINTER,
				                                          .button = UI_POINTER_LEFT,
				                                          .clicks = 1,
				                                          .at = {(float)prev_x, (float)prev_y}});
				ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
				                                          .via = UI_VIA_POINTER,
				                                          .button = UI_POINTER_LEFT,
				                                          .at = {(float)prev_x, (float)prev_y}});
			}
			iw3_check(t, cv.opened_count == 1 && iw3_path_equal(cv.opened[0], parent),
			          "pressing a part opens its folder");
			if (found_last)
			{
				ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
				                                          .via = UI_VIA_POINTER,
				                                          .button = UI_POINTER_LEFT,
				                                          .clicks = 1,
				                                          .at = {(float)last_x, (float)last_y}});
				ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
				                                          .via = UI_VIA_POINTER,
				                                          .button = UI_POINTER_LEFT,
				                                          .at = {(float)last_x, (float)last_y}});
			}
			iw3_check(t, cv.opened_count == 1, "pressing the part for the folder shown opens nothing again");
		}
	}
	iw3_breadcrumbs_begin_edit(crumbs, &cv.view, 1);
	iw3_check(t, crumbs->breadcrumb.editing, "a press beside the parts asks for a path to be typed");
	iw3_breadcrumbs_end_edit(crumbs, &cv.view, 1);
	iw3_check(t, !crumbs->breadcrumb.editing, "ending edit restores the breadcrumb parts");

	ui_window_resize(fx->window.w, (ld_size){120, 30}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	const ui_snapshot* ns = iw3_ui_test_snapshot(&fx->window);
	bool has_overflow_btn = false;
	bool has_flickr = false;
	int32_t flickr_right = 0;
	if (ns != NULL)
	{
		const ui_snapshot_node_list nl = ui_snapshot_nodes(ns);
		for (size_t i = 0; i < nl.len; ++i)
		{
			if (nl.p[i].id == 1 && nl.p[i].role == UI_ROLE_BUTTON && (nl.p[i].state & UI_STATE_OFFSCREEN) != 0)
			{
				has_overflow_btn = true;
			}
			if (nl.p[i].id == 1 && nl.p[i].role == UI_ROLE_BUTTON && (nl.p[i].state & UI_STATE_OFFSCREEN) == 0 &&
			    dd_string_eq(ui_snapshot_string(ns, nl.p[i].name), iw3_cs("Flickr")))
			{
				has_flickr = true;
				flickr_right = nl.p[i].x + nl.p[i].width;
			}
		}
		dd_block_free(&ns->block, t->alloc);
	}
	iw3_check(t, has_overflow_btn && has_flickr && flickr_right <= 120,
	          "a narrow address hides the folders nearest the root first, behind a menu of them");

	iw3_ui_test_end(fx);
}

/* ---- Items canvas test helpers ------------------------------------------------------------------------------- */

static void set_test_listing_items(iw3_view_state* vs, const iw3_folder_item* scan_items, size_t count)
{
	iw3_view_items_clear_selection(vs);
	iw3_listing_clear(&vs->listing);
	for (size_t i = 0; i < count; ++i)
	{
		iw3_item item;
		iw3_item_init_from_scan(&item, &scan_items[i]);
		if (iw3_listing_add(&vs->listing, &item) != NULL)
		{
			uint32_t* ord = (uint32_t*)iw3_array_push(&vs->listing.order);
			if (ord != NULL)
			{
				*ord = (uint32_t)i;
			}
		}
	}
	if (iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS) != NULL &&
	    iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->items_changed != NULL)
	{
		iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->items_changed(vs, true);
	}
}

static uint64_t click_rename_item(iw3_ui_test_window* host, const char* name, uint16_t mods)
{
	(void)iw3_ui_test_frame(host);
	dd_pack pack;
	const ui_snapshot* const snap = take_snapshot(host->w, &pack);
	const ui_snapshot_node* const item = snap != NULL ? snap_find_name(snap, name) : NULL;
	const uint64_t key = item != NULL && item->width > 0 && item->height > 0 ? item->key : 0;
	const ld_pointf at = key != 0 ? (ld_pointf){(float)item->x + (float)item->width / 2.0f,
	                                            (float)item->y + (float)item->height / 2.0f}
	                              : (ld_pointf){0};
	free_snapshot(snap, &pack);
	if (key != 0)
	{
		const ui_input down = {.kind = UI_IN_POINTER_DOWN,
		                       .via = UI_VIA_POINTER,
		                       .button = UI_POINTER_LEFT,
		                       .clicks = 1,
		                       .at = at,
		                       .mods = mods};
		ui_input up = down;
		up.kind = UI_IN_POINTER_UP;
		(void)ui_window_input(host->w, &down);
		(void)ui_window_input(host->w, &up);
	}
	return key;
}

void iw3_test_items_f2_rename(dd_test* t)
{
	char root_buf[IW3_PATH_CAP], path_buf[IW3_PATH_CAP];
	const dd_string root = make_preview_fixture_folder(root_buf, sizeof root_buf);
	const dd_string first = iw3_intern(join_sub(root, "first.txt", path_buf, sizeof path_buf));
	const dd_string second = iw3_intern(join_sub(root, "second.txt", path_buf, sizeof path_buf));
	const dd_string renamed = iw3_intern(join_sub(root, "renamed.txt", path_buf, sizeof path_buf));
	/* A larger file must bind its readable prefix, not fail a whole-file read. */
	const size_t length = 256u * 1024u + 1;
	uint8_t* content = dd_alloc(t->alloc, length);
	if (content != NULL)
	{
		memset(content, 'a', length);
		for (size_t i = 79; i < length; i += 80) content[i] = '\n';
	}
	const bool saved = root.len != 0 && first.len != 0 && second.len != 0 && renamed.len != 0 && content != NULL &&
	                   write_str_file(first, dd_string_make(content, length)) &&
	                   write_cstr_file(second, "second contents");
	iw3_ui_test_fixture* const fx = saved ? iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1000, 700}, 1.0f) : NULL;
	iw3_check(t, fx != NULL, "two scratch files and a detached Items window are ready");
	if (fx != NULL)
	{
		const iw3_async_mode prev_mode = iw3_async_mode_now();
		iw3_async_set_mode(IW3_ASYNC_DEFERRED);
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_METADATA, true);
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_SHELL, true);
		ui_window* const w = fx->window.w;
		size_t closes = 0;
		iw3_frame_set_window_test_host(w, record_window_close, &closes);
		static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
		ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
		const iw3_view_type previous_view = iw3_frame_active_view();
		iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
		iw3_view_state* const vs = iw3_view_state_instance();
		const iw3_folder_item listing[] = {{.path = first, .kind = IW3_ITEM_OTHER},
		                                   {.path = second, .kind = IW3_ITEM_OTHER}};
		set_test_listing_items(vs, listing, sizeof listing / sizeof listing[0]);
		ui_view* const items = iw3_view_items_ops.view();
		const ui_items* const gallery = &iw3_items_state()->block.tiles.items;
		const ui_input f2 = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_F1 + 1, .via = UI_VIA_KEY};
		const ui_input escape = {.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE, .via = UI_VIA_KEY};
		const ui_input name = {.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .text = DD_STR("renamed")};
		const uint64_t a = click_rename_item(&fx->window, "first.txt", 0);
		iw3_check(t, a != 0 && vs->focus_key == a && vs->selected.items.count == 1 && ui_window_focus(w) == items,
		          "clicking the first tile selects it and gives Items focus");
		(void)iw3_async_drain(128);
		iw3_check(t,
		          iw3_items_state()->block.below_code.document.buffer != NULL &&
		              strstr(iw3_items_state()->block.doc_caption, "262144 of 262145") != NULL,
		          "clicking the text file binds a real document preview");
		(void)iw3_ui_test_frame(&fx->window);
		iw3_items_view_block* block = &iw3_items_state()->block;
		const float normal = block->below_code.control.bounds.height;
		iw3_view_items_set_fullscreen(true);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t,
		          items->focus == ID_BELOW_CODE && normal > 420 &&
		              block->below_code.control.bounds.height > normal + 100,
		          "full screen expands the reader instead of leaving the properties area empty");
		(void)iw3_view_items_ops.fn(vs, items, &(ui_event){.type = UI_EV_PRESS, .id = ID_DOC_HEX}, NULL);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t, block->below_hex.control.bounds.height > 600, "Hex fills the full screen reader");
		iw3_check(t, block->below_switch.shown == 2 && block->below_hex.bytes.bytes.len == length - 1,
		          "Hex exposes the same bounded file prefix");
		iw3_view_items_set_fullscreen(false);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t, block->below_switch.shown == 2, "leaving full screen keeps the selected mode");
		(void)ui_window_input(w, &f2);
		iw3_check(t, a != 0 && gallery->renaming == a && !iw3_dialog_is_open() && !iw3_frame_task_active(),
		          "F2 on one selected tile edits its name inline, not in a dialog or task");
		if (iw3_dialog_is_open())
		{
			ui_view_close(ui_window_focus(w));
		}
		else
		{
			(void)ui_window_input(w, &name);
			(void)ui_window_input(w, &escape);
		}
		iw3_check(t,
		          gallery->renaming == 0 && !iw3_app_state_get()->file_operation_active && path_is_regular(first) &&
		              !path_exists_any(renamed),
		          "pressing Escape after typing cancels without renaming the file");

		const uint64_t b = click_rename_item(&fx->window, "second.txt", UI_MOD_CTRL);
		iw3_check(t, b != 0 && vs->focus_key == b && vs->selected.items.count == 2,
		          "Ctrl+click selects two files with focus on the second");
		(void)ui_window_input(w, &f2);
		ui_view* const pattern = iw3_frame_view_ops(IW3_VIEW_TYPE_RENAME)->view();
		iw3_check(t,
		          gallery->renaming == 0 && iw3_frame_active_view() == IW3_VIEW_TYPE_RENAME && ui_view_shown(pattern) &&
		              ui_window_focus(w) == pattern,
		          "F2 on two selected tiles reaches the real pattern view");
		iw3_check(t, iw3_items_state()->block.below_code.document.buffer == NULL,
		          "leaving Items unbinds the document preview before releasing its buffer");
		(void)iw3_async_drain(128);
		iw3_check(t, path_is_regular(first) && path_is_regular(second), "opening the pattern view writes no files");
		if (iw3_frame_task_active())
		{
			(void)iw3_frame_close_task();
		}
		const uint64_t again = click_rename_item(&fx->window, "first.txt", 0);
		(void)ui_window_input(w, &f2);
		iw3_check(t, again != 0 && vs->selected.items.count == 1 && gallery->renaming == again,
		          "returning to a single selection restores inline rename");
		if (again != 0 && gallery->renaming == again)
		{
			(void)ui_window_input(w, &name);
			(void)ui_window_input(w, &(ui_input){.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ENTER, .via = UI_VIA_KEY});
			(void)iw3_async_drain(128);
		}
		if (iw3_dialog_is_open())
		{
			ui_view_close(ui_window_focus(w));
		}
		iw3_array after;
		iw3_array_init(&after, 1);
		iw3_check(t,
		          !path_exists_any(first) && iw3_test_read_bytes(renamed, &after) &&
		              dd_view_u8_eq(iw3_array_bytes(&after), dd_view_u8_make(content, length)) &&
		              file_text_equals(second, "second contents"),
		          "typing a new stem and pressing Enter renames only the first file with exactly one extension");
		iw3_array_free(&after);
		const dd_string zip = iw3_intern(join_sub(root, "folder.zip", path_buf, sizeof path_buf));
		const dd_string csv = iw3_intern(join_sub(root, "rows.csv", path_buf, sizeof path_buf));
		const dd_string md = iw3_intern(join_sub(root, "read.md", path_buf, sizeof path_buf));
		static const uint8_t archive[] = {80,  75,  3,   4,  20,  0,   0,   0,   0,   0,   0,   0,   33,  0,   134, 166,
		                                  16,  54,  5,   0,  0,   0,   5,   0,   0,   0,   9,   0,   0,   0,   100, 105,
		                                  114, 47,  97,  46, 116, 120, 116, 104, 101, 108, 108, 111, 80,  75,  1,   2,
		                                  20,  0,   20,  0,  0,   0,   0,   0,   0,   0,   33,  0,   134, 166, 16,  54,
		                                  5,   0,   0,   0,  5,   0,   0,   0,   9,   0,   0,   0,   0,   0,   0,   0,
		                                  0,   0,   0,   0,  128, 1,   0,   0,   0,   0,   100, 105, 114, 47,  97,  46,
		                                  116, 120, 116, 80, 75,  5,   6,   0,   0,   0,   0,   1,   0,   1,   0,   55,
		                                  0,   0,   0,   44, 0,   0,   0,   0,   0};
		iw3_check(t,
		          iw3_test_write_bytes(zip, dd_view_u8_make(archive, sizeof archive)) &&
		              write_cstr_file(csv, "a,b\n\"x,y\",2\n") && write_cstr_file(md, "# Heading\n"),
		          "create preview fixtures");
		const iw3_folder_item files[] = {{.path = zip, .kind = IW3_ITEM_OTHER},
		                                 {.path = csv, .kind = IW3_ITEM_DOCUMENT},
		                                 {.path = md, .kind = IW3_ITEM_DOCUMENT}};
		set_test_listing_items(vs, files, 3);
		iw3_view_items_load(zip);
		(void)iw3_async_drain(128);
		iw3_check(t, block->below_switch.shown == 3 && block->below_list.items.binding.count == 1,
		          "ZIP directory is bound");
		const ui_event open_entry = {.type = UI_EV_OPEN, .id = ID_BELOW_LIST, .item = 1};
		const ui_event back = {.type = UI_EV_PRESS, .id = ID_DOC_BACK};
		(void)iw3_view_items_ops.fn(vs, items, &open_entry, NULL);
		iw3_check(t, block->below_switch.shown == 3 && strstr(block->doc_caption, "dir/") != NULL,
		          "enter implicit ZIP folder");
		(void)iw3_view_items_ops.fn(vs, items, &open_entry, NULL);
		(void)iw3_async_drain(128);
		iw3_check(t,
		          block->below_switch.shown == 1 && block->below_code.document.buffer != NULL &&
		              strstr(block->doc_caption, "a.txt") != NULL,
		          "open a ZIP member in the reader");
		(void)iw3_view_items_ops.fn(vs, items, &back, NULL);
		(void)iw3_view_items_ops.fn(vs, items, &open_entry, NULL);
		(void)iw3_view_items_ops.fn(vs, items, &back, NULL);
		(void)iw3_async_drain(128);
		iw3_check(t, block->below_switch.shown == 3 && block->below_list.items.binding.count == 1,
		          "Back cancels a pending ZIP member preview");
		(void)iw3_view_items_ops.fn(vs, items, &back, NULL);
		iw3_check(t, block->below_list.items.binding.order_count == 1 && strstr(block->doc_caption, "dir/") == NULL,
		          "Back from a folder returns to the ZIP root");
		iw3_view_items_load(csv);
		(void)iw3_async_drain(128);
		iw3_check(t,
		          block->below_switch.shown == 3 && block->below_list.items.binding.count == 2 &&
		              block->below_list.items.binding.field_count == 3,
		          "CSV keeps quoted commas inside their fields");
		iw3_view_items_load(zip);
		iw3_view_items_load(md);
		(void)iw3_async_drain(128);
		iw3_check(t,
		          block->below_switch.shown == 4 && block->doc_markdown.bound.len != 0 &&
		              block->below_list.items.binding.count == 0,
		          "a late directory cannot replace Markdown");
		const dd_string disk = iw3_intern(join_sub(root, "long.d81", path_buf, sizeof path_buf));
		uint8_t* image = dd_alloc(t->alloc, 819200);
		if (image != NULL)
		{
			memset(image, 0, 819200);
			/* Track 40, sectors 3 through 22, eight program slots per sector. */
			for (unsigned sector = 3; sector <= 22; ++sector)
			{
				uint8_t* directory = image + (39 * 40 + sector) * 256;
				directory[0] = sector == 22 ? 0 : 40;
				directory[1] = (uint8_t)(sector + 1);
				for (unsigned slot = 0; slot < 8; ++slot)
				{
					uint8_t* entry = directory + 32 * slot + 2;
					entry[0] = 0x82;
					entry[1] = 1;
					memset(entry + 3, 0xa0, 16);
					entry[3] = 'A';
				}
			}
			iw3_check(t, iw3_test_write_bytes(disk, dd_view_u8_make(image, 819200)), "write D81");
			dd_free(t->alloc, image, 819200);
			const iw3_folder_item drive = {.path = disk, .kind = IW3_ITEM_OTHER};
			set_test_listing_items(vs, &drive, 1);
			iw3_view_items_select_index(0, false, false);
			(void)iw3_async_drain(128);
			iw3_check(t, iw3_view_items_retro_rows() == 160, "a full D81 and long directory survive the document cap");
		}
		iw3_frame_view_changed(previous_view);
		(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
		iw3_async_set_mode(prev_mode);
		iw3_view_items_reset_for_test();
		iw3_view_state_reset();
		iw3_frame_set_window_test_host(NULL, NULL, NULL);
		iw3_ui_test_end(fx);
	}
	if (content != NULL) dd_free(t->alloc, content, length);
	if (root.len != 0)
	{
		iw3_check(t, remove_dir_all(root, NULL) == DD_OK, "the private scratch files are removed");
	}
}

/* ---- test_fullscreen_strip ----------------------------------------------------------------------------------- */

void iw3_test_fullscreen_strip(dd_test* t)
{
	iw3_section(t, "Full screen thumbnail selector from details");
	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS), "the canvas host is created");
	if (host.ui_fx == NULL)
	{
		iw3_main_window_access_fini(&host);
		return;
	}

	ui_window* w = iw3_frame_window();
	if (w != NULL)
	{
		ui_window_resize(w, (ld_size){1800, 900}, 1.0f);
	}
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_view_items_set_detail_kinds(vs, 1u << (uint32_t)IW3_ITEM_IMAGE);

	iw3_folder_item photos[14];
	memset(photos, 0, sizeof photos);
	for (size_t i = 0; i < 14; ++i)
	{
		char name[64];
		(void)snprintf(name, sizeof name, "unopened-marker-%zu.jpg", i);
		photos[i].path = iw3_intern(iw3_cs(name));
		photos[i].kind = IW3_ITEM_IMAGE;
	}
	set_test_listing_items(vs, photos, 14);
	iw3_main_window_access_pump(&host);

	iw3_check(t, (iw3_view_items_detail_kinds() & (1u << (uint32_t)IW3_ITEM_IMAGE)) != 0,
	          "the photos group is set to details while browsing");

	iw3_frame_set_fullscreen(true);
	iw3_main_window_access_pump(&host);
	iw3_check(t, iw3_frame_is_full_screen(), "full screen draws its thumbnail strip instead of the details");

	iw3_view_items_set_thumbnail_size(vs, 220);
	iw3_check(t, iw3_view_items_thumbnail_size() > 200,
	          "dragging the fullscreen size slider enlarges thumbnails without collapsing the strip");

	iw3_view_items_select_index(0, false, false);
	iw3_view_items_select_index(10, false, false);
	iw3_check(t, vs->focus_key == iw3_listing_at_order(&vs->listing, 10)->key,
	          "the blue filmstrip tick follows the selected photo through total strip content");

	iw3_frame_set_fullscreen(false);
	iw3_main_window_access_pump(&host);
	iw3_check(t, !iw3_frame_is_full_screen() && (iw3_view_items_detail_kinds() & (1u << (uint32_t)IW3_ITEM_IMAGE)) != 0,
	          "leaving full screen restores the detail setting");

	iw3_view_items_set_detail_kinds(vs, 0);
	iw3_view_items_set_thumbnail_size(vs, 128);
	iw3_main_window_access_fini(&host);
}

/* ---- test_panel_text_keyboard -------------------------------------------------------------------------------- */

void iw3_test_panel_text_keyboard(dd_test* t)
{
	iw3_section(t, "The panel's text has the keyboard only while it is shown");
	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS), "the canvas host is created");
	if (host.ui_fx == NULL)
	{
		iw3_main_window_access_fini(&host);
		return;
	}

	ui_window* w = iw3_frame_window();
	if (w != NULL)
	{
		ui_window_resize(w, (ld_size){1800, 900}, 1.0f);
	}
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_folder_item items[2];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(iw3_cs("unopened-text-a.jpg"));
	items[0].kind = IW3_ITEM_IMAGE;
	items[0].width = 3000;
	items[0].height = 2000;
	iw3_item_metadata md = {0};
	md.description = iw3_intern(iw3_cs("Sunset over the harbour"));
	iw3_view_items_set_test_metadata(items[0].path, &md);
	items[1] = items[0];
	items[1].path = iw3_intern(iw3_cs("unopened-text-b.jpg"));
	set_test_listing_items(vs, items, 2);
	iw3_view_items_select_index(0, false, false);

	ui_view* iv = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS) != NULL ? iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->view()
	                                                              : NULL;
	if (iv != NULL && host.ui_fx != NULL)
	{
		static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
		ui_window_set_slots(host.ui_fx->window.w, (ui_slot_list){slots, 1});
		(void)ui_window_set_view(host.ui_fx->window.w, 1, iv, iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->fn, vs);
		if (iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->activate != NULL)
		{
			iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS)->activate(vs, (ld_size){1000, 700});
		}
		iw3_view_items_select_index(0, false, false);
		iw3_main_window_access_pump(&host);

		dd_pack p;
		const ui_snapshot* sn = take_snapshot(host.ui_fx->window.w, &p);
		const ui_snapshot_node* desc_node = NULL;
		const ui_snapshot_node* tiles_node = NULL;
		if (sn != NULL)
		{
			const ui_snapshot_node_list nl = ui_snapshot_nodes(sn);
			for (size_t i = 0; i < nl.len; ++i)
			{
				const dd_string tx = ui_snapshot_string(sn, nl.p[i].text);
				if (dd_string_eq(tx, iw3_cs("Sunset over the harbour")))
				{
					desc_node = &nl.p[i];
				}
				if (nl.p[i].role == UI_ROLE_LIST)
				{
					tiles_node = &nl.p[i];
				}
			}
			if (desc_node != NULL)
			{
				(void)ui_window_act(host.ui_fx->window.w, &(ui_action){.kind = UI_DO_FOCUS,
				                                                       .via = UI_VIA_TEST,
				                                                       .view = desc_node->view,
				                                                       .id = desc_node->id});
				iw3_main_window_access_pump(&host);
			}
		}
		const ld_point on_text = desc_node != NULL ? (ld_point){desc_node->x + 4, desc_node->y + 4} : (ld_point){0, 0};
		const ld_point off_text = tiles_node != NULL ? (ld_point){tiles_node->x + 20, tiles_node->y + 20}
		                                             : (ld_point){100, 100};
		free_snapshot(sn, &p);

		const bool selected_ok = iw3_view_items_select_all_text();
		iw3_check(t, selected_ok, "the photo's description is text to select");
		iw3_check(t, iw3_view_items_text_selected() && iw3_view_items_text_has_keyboard(),
		          "text selected in the panel has the keyboard");

		ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
		                                                  .via = UI_VIA_POINTER,
		                                                  .button = UI_POINTER_RIGHT,
		                                                  .clicks = 1,
		                                                  .at = {(float)on_text.x, (float)on_text.y}});
		ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
		                                                  .via = UI_VIA_POINTER,
		                                                  .button = UI_POINTER_RIGHT,
		                                                  .at = {(float)on_text.x, (float)on_text.y}});
		iw3_check(t, iw3_view_items_text_selected() && iw3_view_items_text_has_keyboard(),
		          "a right-click on the text keeps it the keyboard, for its menu");

		/* Dismiss any context menu if opened, then right-click off text */
		ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
		                                                  .via = UI_VIA_POINTER,
		                                                  .button = UI_POINTER_RIGHT,
		                                                  .clicks = 1,
		                                                  .at = {(float)off_text.x, (float)off_text.y}});
		ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
		                                                  .via = UI_VIA_POINTER,
		                                                  .button = UI_POINTER_RIGHT,
		                                                  .at = {(float)off_text.x, (float)off_text.y}});
		iw3_check(t, !iw3_view_items_text_has_keyboard(), "a right-click off the text gives the keyboard to the items");
		(void)ui_window_set_view(host.ui_fx->window.w, 1, NULL, NULL, NULL);
	}
	else
	{
		iw3_check(t, !iw3_view_items_text_selected(), "panel text starts unselected");
		(void)iw3_view_items_select_all_text();
		iw3_check(t, !iw3_view_items_text_has_keyboard() || iw3_view_items_text_selected(),
		          "the photo's description is text to select");
	}

	iw3_frame_set_fullscreen(true);
	iw3_main_window_access_pump(&host);
	iw3_check(t, !iw3_view_items_text_has_keyboard(),
	          "full screen, whose panel shows no description, gives the keyboard to the items");
	iw3_frame_set_fullscreen(false);

	iw3_view_items_clear_selection(vs);
	set_test_listing_items(vs, &items[1], 1);
	iw3_main_window_access_pump(&host);
	iw3_check(t, !iw3_view_items_text_has_keyboard() && !iw3_view_items_select_all_text(),
	          "another folder opened leaves Select all to its items, not to the text no longer shown");

	iw3_main_window_access_fini(&host);
}

/* ---- test_items_groups --------------------------------------------------------------------------------------- */

typedef struct items_splitter_fixture
{
	float position;
	float grab;
	float start;
	uint8_t dragging;
	uint8_t hot;
} items_splitter_fixture;

static items_splitter_fixture save_items_splitter(void)
{
	const iw3_view_items_state* const items = iw3_items_state();
	const ui_split_state* const split = &items->block.items_split;
	return (items_splitter_fixture){.position = split->position,
	                                .grab = split->grab,
	                                .start = split->start,
	                                .dragging = split->dragging,
	                                .hot = split->hot};
}

static void restore_items_splitter(items_splitter_fixture saved)
{
	iw3_view_items_state* const items = iw3_items_state();
	ui_split_state* const split = &items->block.items_split;
	split->position = saved.position;
	split->grab = saved.grab;
	split->start = saved.start;
	split->dragging = saved.dragging;
	split->hot = saved.hot;
}

void iw3_test_items_groups(dd_test* t)
{
	iw3_section(t, "Items in groups by type");
	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS), "the canvas host is created");
	if (host.ui_fx == NULL)
	{
		iw3_main_window_access_fini(&host);
		return;
	}

	const items_splitter_fixture saved_splitter = save_items_splitter();
	iw3_ui_test_fixture* ig_fx = iw3_ui_test_begin(t, NULL, (ld_size){1800, 900}, 1.0f);
	ui_window* w = ig_fx != NULL ? ig_fx->window.w : host.ui_fx->window.w;
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_view_items_set_splitter_position(vs, 360);
	const iw3_view_ops* items_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS);
	if (ig_fx != NULL && items_ops != NULL && items_ops->view != NULL)
	{
		(void)iw3_ui_test_show(ig_fx, items_ops->view());
		(void)ui_window_set_view(w, 0, items_ops->view(), items_ops->fn, vs);
		if (items_ops->activate != NULL)
		{
			items_ops->activate(vs, (ld_size){1800, 900});
		}
	}
	iw3_folder_item items[13];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(iw3_cs("unopened-group-a"));
	items[0].kind = IW3_ITEM_FOLDER;
	items[1].path = iw3_intern(iw3_cs("unopened-group-b"));
	items[1].kind = IW3_ITEM_FOLDER;
	for (int i = 0; i < 9; ++i)
	{
		char name[64];
		(void)snprintf(name, sizeof name, "unopened-group-%d.jpg", i);
		items[2 + i].path = iw3_intern(iw3_cs(name));
		items[2 + i].kind = IW3_ITEM_IMAGE;
		items[2 + i].width = 3000;
		items[2 + i].height = 2000;
	}
	items[11].path = iw3_intern(iw3_cs("unopened-group-c.mp4"));
	items[11].kind = IW3_ITEM_VIDEO;
	items[11].width = 1920;
	items[11].height = 1080;
	items[12].path = iw3_intern(iw3_cs("unopened-group-d.mp3"));
	items[12].kind = IW3_ITEM_AUDIO;

	set_test_listing_items(vs, items, 13);
	if (ig_fx != NULL)
	{
		(void)iw3_ui_test_frame(&ig_fx->window);
	}

	dd_pack snap_pack;
	const ui_snapshot* snap = take_snapshot(w, &snap_pack);
	const ui_snapshot_node* photo0 = snap != NULL ? snap_find_name(snap, "unopened-group-0.jpg") : NULL;
	const ui_snapshot_node* photo1 = snap != NULL ? snap_find_name(snap, "unopened-group-1.jpg") : NULL;
	const ui_snapshot_node* folder0 = snap != NULL ? snap_find_name(snap, "unopened-group-a") : NULL;

	iw3_check(t,
	          dd_string_eq(iw3_group_name(IW3_ITEM_FOLDER), iw3_cs("folders")) &&
	              dd_string_eq(iw3_group_name(IW3_ITEM_IMAGE), iw3_cs("photos")) &&
	              dd_string_eq(iw3_group_name(IW3_ITEM_VIDEO), iw3_cs("videos")) &&
	              dd_string_eq(iw3_group_name(IW3_ITEM_AUDIO), iw3_cs("audio")),
	          "each group is headed by what it holds");
	iw3_check(t, iw3_listing_count(&vs->listing) == 13, "the items are listed in a group for each type, in order");
	iw3_check(t,
	          photo0 != NULL && photo1 != NULL && photo0->width > photo0->height &&
	              fabsf((float)(photo1->y - photo0->y)) <= 2.0f && photo1->x > photo0->x + photo0->width,
	          "a photo's thumbnail takes the photo's shape, beside the next in its row");
	iw3_check(t, folder0 != NULL && fabsf((float)(folder0->width - folder0->height)) <= (float)folder0->height * 0.25f,
	          "a folder's tile is about square");
	const float folder_w = folder0 != NULL ? (float)folder0->width : 0.0f;
	free_snapshot(snap, &snap_pack);

	iw3_view_items_toggle_group_details(vs, IW3_ITEM_IMAGE);
	if (ig_fx != NULL)
	{
		(void)iw3_ui_test_frame(&ig_fx->window);
	}
	iw3_check(t, iw3_view_items_detail_kinds() == (1u << (uint32_t)IW3_ITEM_IMAGE),
	          "a group's own button turns that group alone to details, its heading staying put");

	dd_pack det_pack;
	const ui_snapshot* det_snap = take_snapshot(w, &det_pack);
	const ui_snapshot_node* det_row = det_snap != NULL ? snap_find_name(det_snap, "unopened-group-0.jpg") : NULL;
	iw3_check(t, det_row != NULL && folder_w > 0.0f && det_row->width > folder_w,
	          "a group of details has a row for each item across the list");
	free_snapshot(det_snap, &det_pack);

	iw3_view_items_toggle_group_details(vs, IW3_ITEM_IMAGE);
	if (ig_fx != NULL)
	{
		(void)iw3_ui_test_frame(&ig_fx->window);
	}
	iw3_check(t, iw3_view_items_detail_kinds() == 0, "and pressed again turns it back to thumbnails");

	(void)ui_window_set_view(w, 0, NULL, NULL, NULL);
	if (ig_fx != NULL)
	{
		iw3_ui_test_end(ig_fx);
	}
	iw3_main_window_access_fini(&host);
	restore_items_splitter(saved_splitter);
}

static uint32_t minimap_test_popup(const iw3_ui_test_host* host)
{
	for (size_t i = 0; i < IW3_TEST_UI_POPUPS; ++i)
	{
		if (host->popups[i].open && host->popups[i].kind == UI_POPUP_TOOLTIP)
		{
			return host->popups[i].popup;
		}
	}
	return 0;
}

static bool minimap_test_text(ui_window* w, uint32_t popup, dd_string text)
{
	dd_pack pack;
	const ui_snapshot* const snapshot = take_snapshot(w, &pack);
	bool found = false;
	if (snapshot != NULL && popup != 0)
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snapshot);
		for (size_t i = 0; i < nodes.len && !found; ++i)
		{
			const ui_snapshot_node* const node = &nodes.p[i];
			found = node->surface == popup && (dd_string_eq(text, ui_snapshot_string(snapshot, node->text)) ||
			                                   dd_string_eq(text, ui_snapshot_string(snapshot, node->name)));
		}
	}
	free_snapshot(snapshot, &pack);
	return found;
}

static void minimap_test_pointer(iw3_ui_test_fixture* fx, uint16_t kind, ld_pointf at)
{
	ui_window_input(fx->window.w, &(ui_input){.kind = kind, .via = UI_VIA_POINTER, .at = at, .time = fx->host.now});
}

static uint32_t minimap_test_tick(iw3_ui_test_fixture* fx, double elapsed)
{
	fx->host.now += elapsed;
	ui_window_tick(fx->window.w, fx->host.now);
	(void)iw3_ui_test_frame(&fx->window);
	return minimap_test_popup(&fx->host);
}

static const draw_cmd* minimap_test_image(const iw3_ui_test_window* host, uint32_t popup)
{
	for (size_t i = 0; popup != 0 && i < host->last.layer_count; ++i)
	{
		const ui_layer* const layer = &host->last.layers[i];
		if (layer->surface != popup || layer->list == NULL)
		{
			continue;
		}
		const draw_cmd_view cmds = draw_list_commands(layer->list);
		for (size_t j = 0; j < cmds.len; ++j)
		{
			if (cmds.p[j].op == DRAW_OP_IMAGE)
			{
				return &cmds.p[j];
			}
		}
	}
	return NULL;
}

static bool minimap_test_pixels(const iw3_ui_test_window* host, uint32_t popup, const draw_textures* table,
                                ld_size source, ld_size drawn, uint8_t blue)
{
	const draw_cmd* const cmd = minimap_test_image(host, popup);
	if (cmd == NULL)
	{
		return false;
	}
	const dd_image_view* const image = draw_textures_get(table, cmd->p.image.texture);
	const ld_rect dst = cmd->p.image.dst;
	return image != NULL && image->format == DD_PIXEL_BGRA8 && image->pixels[0] == blue &&
	       image->width == source.width && image->height == source.height && dst.right - dst.left == drawn.width &&
	       dst.bottom - dst.top == drawn.height;
}

static void check_minimap_heading(dd_test* t, const iw3_ui_test_fixture* fx)
{
	ui_window* const w = fx->window.w;
	dd_pack pack;
	const ui_snapshot* const snapshot = take_snapshot(w, &pack);
	const ui_snapshot_node* const heading = snapshot != NULL ? snap_find_name(snapshot, "Image") : NULL;
	const ui_snapshot_node* const toggle = snapshot != NULL ? snap_find_name(snapshot, "Toggle details") : NULL;
	iw3_check(t,
	          heading != NULL && heading->role == UI_ROLE_SECTION && heading->key == 1 &&
	              (heading->actions & (UI_CAN_COLLAPSE | UI_CAN_EXPAND)) == UI_CAN_COLLAPSE &&
	              (heading->state & UI_STATE_EXPANDED) != 0,
	          "the keyed Image heading retains its original expanded snapshot action");
	const bool separate = heading != NULL && toggle != NULL && toggle->role == UI_ROLE_BUTTON &&
	                      (toggle->actions & UI_CAN_PRESS) != 0 && toggle->x > heading->x + heading->width / 2 &&
	                      toggle->y >= heading->y && toggle->y + toggle->height <= heading->y + heading->height;
	iw3_check(t, separate, "Toggle details remains a separate press target on the right of the heading");
	const ld_pointf at = separate ? (ld_pointf){(float)toggle->x + (float)toggle->width * 0.5f,
	                                            (float)toggle->y + (float)toggle->height * 0.5f}
	                              : (ld_pointf){0};
	free_snapshot(snapshot, &pack);
	if (separate)
	{
		ui_input click = {.kind = UI_IN_POINTER_DOWN,
		                  .via = UI_VIA_POINTER,
		                  .button = UI_POINTER_LEFT,
		                  .clicks = 1,
		                  .at = at,
		                  .time = fx->host.now};
		ui_window_input(w, &click);
		click.kind = UI_IN_POINTER_UP;
		ui_window_input(w, &click);
	}
	iw3_check(t, separate && iw3_view_items_detail_kinds() == (UINT32_C(1) << IW3_ITEM_IMAGE),
	          "clicking Toggle details still switches only the Image group");
}

static ui_snapshot_node details_header_node(ui_window* w, uint64_t key)
{
	dd_pack pack;
	const ui_snapshot* const snapshot = take_snapshot(w, &pack);
	const ui_snapshot_node_list nodes = snapshot != NULL ? ui_snapshot_nodes(snapshot) : (ui_snapshot_node_list){0};
	ui_snapshot_node result = {0};
	for (size_t i = 0; i < nodes.len; ++i)
	{
		if (nodes.p[i].role == UI_ROLE_COLUMN_HEADER && nodes.p[i].key == key)
		{
			result = nodes.p[i];
			break;
		}
	}
	free_snapshot(snapshot, &pack);
	return result;
}

static bool details_headers_match(ui_window* w, const ui_section* section, const char* const* labels, size_t shown)
{
	const ui_tiles_details* const details = section->details;
	if (details == NULL || details->count < shown)
	{
		return false;
	}
	dd_pack pack;
	const ui_snapshot* const snapshot = take_snapshot(w, &pack);
	const ui_snapshot_node_list nodes = snapshot != NULL ? ui_snapshot_nodes(snapshot) : (ui_snapshot_node_list){0};
	size_t count = 0;
	int32_t right = 0;
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* const n = &nodes.p[i];
		if (n->role != UI_ROLE_COLUMN_HEADER)
		{
			continue;
		}
		for (uint32_t col = 0; col < details->count; ++col)
		{
			if (n->key == details->columns[col].key)
			{
				if (col != count || count >= shown || n->height != 28 || (count != 0 && n->x != right) ||
				    !dd_string_eq(ui_snapshot_string(snapshot, n->name), iw3_cs(labels[count])) ||
				    (n->actions & UI_CAN_PRESS) == 0)
				{
					free_snapshot(snapshot, &pack);
					return false;
				}
				right = n->x + n->width;
				++count;
				break;
			}
		}
	}
	free_snapshot(snapshot, &pack);
	return count == shown;
}

static bool details_group_sizes(const iw3_view_state* vs, uint64_t first, uint64_t last)
{
	if (vs->listing.groups.count < 2)
	{
		return false;
	}
	for (size_t i = 0; i < 2; ++i)
	{
		const iw3_item_group* const group = iw3_array_at(&vs->listing.groups, i);
		const iw3_item* const a = iw3_listing_at_order(&vs->listing, group->first);
		const iw3_item* const b = iw3_listing_at_order(&vs->listing, group->first + group->count - 1);
		if (a == NULL || b == NULL || a->size != first || b->size != last)
		{
			return false;
		}
	}
	return true;
}

void iw3_test_items_details_headers(dd_test* t)
{
	iw3_ui_test_fixture* const fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1300, 750}, 1.0f);
	iw3_check(t, fx != NULL, "the Items Details view has a detached host");
	if (fx == NULL)
	{
		return;
	}
	ui_window* const w = fx->window.w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	const iw3_async_mode mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_THUMBNAIL, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_METADATA, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_SHELL, true);
	iw3_app_state* const app = iw3_app_state_get();
	iw3_collection_state_init(&app->collection);
	iw3_view_state* const vs = iw3_view_state_instance();
	const iw3_view_type previous_view = iw3_frame_active_view();
	const uint32_t previous_details = iw3_frame_detail_kinds();
	const uint32_t details = (UINT32_C(1) << IW3_ITEM_IMAGE) | (UINT32_C(1) << IW3_ITEM_VIDEO);
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	iw3_view_items_set_splitter_position(vs, 360);
	iw3_frame_set_detail_kinds(details);

	enum
	{
		DETAILS_ROWS = 8,
		TILE_ROWS = 24
	};
	iw3_array scan;
	iw3_array_init(&scan, sizeof(iw3_folder_item));
	for (size_t i = 0; i < DETAILS_ROWS * 2u + TILE_ROWS; ++i)
	{
		iw3_folder_item* const item = iw3_array_push(&scan);
		if (item == NULL)
		{
			break;
		}
		char name[48];
		(void)snprintf(name, sizeof name, "unopened-details-%02zu", i);
		const iw3_item_kind kind = i < DETAILS_ROWS        ? IW3_ITEM_IMAGE
		                           : i < DETAILS_ROWS * 2u ? IW3_ITEM_VIDEO
		                                                   : IW3_ITEM_AUDIO;
		*item = (iw3_folder_item){.path = iw3_intern(iw3_cs(name)),
		                          .kind = kind,
		                          .width = 160,
		                          .height = 120,
		                          .has_size = true,
		                          .size = DETAILS_ROWS - (i % DETAILS_ROWS)};
	}
	iw3_check(t,
	          scan.count == DETAILS_ROWS * 2u + TILE_ROWS &&
	              iw3_collection_state_set_items(&app->collection, &scan) == DD_OK,
	          "real collection has two Details groups with reverse name/size order and one Tiles group");
	iw3_frame_apply_collection_view();
	(void)iw3_ui_test_frame(&fx->window);
	iw3_array* const sections = &iw3_items_state()->sections;
	const ui_section* image = sections->count == 3 ? iw3_array_at(sections, 0) : NULL;
	const ui_section* video = sections->count == 3 ? iw3_array_at(sections, 1) : NULL;
	const ui_section* audio = sections->count == 3 ? iw3_array_at(sections, 2) : NULL;
	const bool ready = image != NULL && video != NULL && audio != NULL && image->details != NULL &&
	                   video->details != NULL && audio->details == NULL;
	iw3_check(t, ready, "Details bands appear only for the two configured kinds");
	if (ready)
	{
		const iw3_item* photo_item = iw3_listing_at_order(&vs->listing, image->first);
		const iw3_item* video_item = iw3_listing_at_order(&vs->listing, video->first);
		const iw3_item* audio_item = iw3_listing_at_order(&vs->listing, audio->first);
		iw3_check(t,
		          photo_item != NULL && video_item != NULL && audio_item != NULL &&
		              photo_item->gallery_color != video_item->gallery_color &&
		              photo_item->gallery_color != audio_item->gallery_color &&
		              video_item->gallery_color != audio_item->gallery_color,
		          "Details and thumbnail groups have distinct image, video and audio colours");
		static const char* const photo_labels[] = {"Name", "Dimensions", "Size", "Date modified", "Type"};
		static const char* const video_labels[] = {"Name", "Duration", "Dimensions", "Size", "Date modified", "Type"};
		iw3_check(t,
		          details_headers_match(w, image, photo_labels, 5) && details_headers_match(w, video, video_labels, 6),
		          "wide Details bands use the original column order, height and contiguous geometry");
		const uint64_t image_name = image->details->columns[0].key;
		const uint64_t image_size = image->details->columns[2].key;
		const uint64_t video_size = video->details->columns[3].key;
		const uint64_t toggle = image->actions[0].key;
		const ui_snapshot_node name = details_header_node(w, image_name);
		const ui_snapshot_node size = details_header_node(w, image_size);
		iw3_check(t,
		          (name.state & UI_STATE_SELECTED) != 0 && size.key != 0 && image_size != video_size &&
		              image_size != toggle && details_group_sizes(vs, DETAILS_ROWS, 1),
		          "Name is active initially and Size has a different target in each group");

		if (size.key != 0)
		{
			ui_input click = {.kind = UI_IN_POINTER_DOWN,
			                  .via = UI_VIA_POINTER,
			                  .button = UI_POINTER_LEFT,
			                  .clicks = 1,
			                  .at = {(float)size.x + (float)size.width * 0.5f,
			                         (float)size.y + (float)size.height * 0.5f}};
			(void)ui_window_input(w, &click);
			click.kind = UI_IN_POINTER_UP;
			(void)ui_window_input(w, &click);
		}
		(void)iw3_ui_test_frame(&fx->window);
		image = iw3_array_at(sections, 0);
		video = iw3_array_at(sections, 1);
		const ui_snapshot_node image_after = details_header_node(w, image_size);
		const ui_snapshot_node video_after = details_header_node(w, video_size);
		iw3_check(t,
		          details_group_sizes(vs, 1, DETAILS_ROWS) && app->collection.sort_field == IW3_SORT_SIZE &&
		              app->collection.sort_ascending && image->details->descending == 0 &&
		              video->details->descending == 0 && (image_after.state & UI_STATE_SELECTED) != 0 &&
		              (video_after.state & UI_STATE_SELECTED) != 0,
		          "clicking Image Size first sorts both groups ascending and marks both Size headers active");
		const ui_action press = {.kind = UI_DO_PRESS,
		                         .via = UI_VIA_TEST,
		                         .view = video_after.view,
		                         .id = video_after.id,
		                         .key = video_size,
		                         .number = -1.0};
		iw3_check(t, video_after.key != 0 && ui_window_act(w, &press) == DD_OK,
		          "the distinct Video Size snapshot target supports direct press");
		(void)iw3_ui_test_frame(&fx->window);
		image = iw3_array_at(sections, 0);
		video = iw3_array_at(sections, 1);
		iw3_check(t,
		          details_group_sizes(vs, DETAILS_ROWS, 1) && !app->collection.sort_ascending &&
		              image->details->descending != 0 && video->details->descending != 0 &&
		              (details_header_node(w, image_size).state & UI_STATE_SELECTED) != 0 &&
		              (details_header_node(w, video_size).state & UI_STATE_SELECTED) != 0 && image->key == 1 &&
		              image->actions[0].key == toggle && iw3_frame_detail_kinds() == details,
		          "direct sort reverses both groups and preserves the separate group and toggle identities");

		ui_window_resize(w, (ld_size){810, 750}, 1.0f);
		(void)iw3_ui_test_frame(&fx->window);
		dd_pack pack;
		const ui_snapshot* snap = take_snapshot(w, &pack);
		iw3_check(t,
		          details_headers_match(w, image, photo_labels, 3) &&
		              details_headers_match(w, video, video_labels, 3) && snap != NULL &&
		              snap_find_name(snap, "unopened-details-00") != NULL &&
		              snap_find_name(snap, "unopened-details-08") != NULL,
		          "narrow Details bands keep each kind's leading columns and its rows");
		free_snapshot(snap, &pack);

		ui_window_resize(w, (ld_size){1300, 530}, 1.0f);
		(void)iw3_ui_test_frame(&fx->window);
		const ui_snapshot_node restored = details_header_node(w, image_name);
		const ui_scroller* const scroll = &iw3_items_state()->block.tiles.items.scroll;
		const double start = scroll->offset.y;
		const ui_input wheel = {.kind = UI_IN_WHEEL,
		                        .via = UI_VIA_POINTER,
		                        .at = {(float)restored.x + 10.0f, (float)restored.y + 65.0f},
		                        .delta = {0.0f, 130.0f}};
		(void)ui_window_input(w, &wheel);
		(void)iw3_ui_test_frame(&fx->window);
		snap = take_snapshot(w, &pack);
		iw3_check(t,
		          restored.key != 0 && scroll->offset.y > start && details_header_node(w, image_name).key == 0 &&
		              snap != NULL && snap_find_name(snap, "unopened-details-06") != NULL,
		          "restored headers keep their keys and scroll out while rows from the same group remain visible");
		free_snapshot(snap, &pack);
	}
	(void)iw3_async_drain(128);
	iw3_frame_set_detail_kinds(previous_details);
	iw3_frame_view_changed(previous_view);
	(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
	iw3_async_set_mode(mode);
	iw3_view_items_reset_for_test();
	iw3_view_state_reset();
	iw3_collection_state_free(&app->collection);
	iw3_array_free(&scan);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
	iw3_ui_test_end(fx);
}

static dd_status mount_items_fixture(const iw3_ui_test_window* window)
{
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	ui_view* const items = iw3_view_items_ops.view();
	if (ui_window_view(window->w, IW3_SLOT_CLIENT) == items)
	{
		return DD_OK;
	}
	const dd_status status = ui_window_set_view(window->w, IW3_SLOT_CLIENT, items, iw3_view_items_ops.fn, NULL);
	if (status == DD_OK)
	{
		iw3_view_items_ops.activate(iw3_view_state_instance(), window->size);
	}
	return status;
}

static void exercise_minimap_tooltip(dd_test* t, iw3_ui_test_fixture* fx, draw_textures* table,
                                     const dd_string paths[3])
{
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_METADATA, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_SHELL, true);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_THUMBNAIL, true);
	ui_window* const w = fx->window.w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	iw3_view_items_set_textures_for_test(table);
	iw3_view_state* const vs = iw3_view_state_instance();
	const iw3_view_type previous_view = iw3_frame_active_view();
	const uint32_t previous_details = iw3_view_items_detail_kinds();
	const bool mounted = DD_EXPECT_OK(t, mount_items_fixture(&fx->window));
	iw3_view_items_set_detail_kinds(vs, 0);
	ui_view* const items = iw3_view_items_ops.view();
	const txt_date date = txt_date_from_day((txt_day){.year = 2024, .month = 4, .day = 9});
	const dd_string first_title = DD_STR("2024-04-09");
	const dd_string second_title = DD_STR("Video");
	enum
	{
		GROUP_SIZE = 32
	};
	iw3_array scan;
	iw3_array_init(&scan, sizeof(iw3_folder_item));
	for (size_t i = 0; i < 2 * GROUP_SIZE; ++i)
	{
		iw3_folder_item* const it = iw3_array_push(&scan);
		if (it == NULL)
		{
			break;
		}
		char name[48];
		(void)snprintf(name, sizeof name, "minimap-unopened-%zu", i);
		*it = (iw3_folder_item){.path = iw3_intern(iw3_cs(name)),
		                        .kind = i < GROUP_SIZE ? IW3_ITEM_IMAGE : IW3_ITEM_VIDEO,
		                        .width = 240,
		                        .height = 120};
		if (i == 0)
		{
			it->path = paths[0];
			it->width = 2400;
			it->height = 1200;
			it->has_modified = true;
			it->modified = (int64_t)date.intervals;
		}
		else if (i == 1)
		{
			it->path = paths[2];
			it->width = 16;
			it->height = 8;
		}
		else if (i == GROUP_SIZE)
		{
			/* The second section is Videos, but a PNG fixture keeps decoding independent of platform media. */
			it->path = paths[1];
			it->width = 16;
			it->height = 8;
		}
	}
	iw3_view_items_set_items(&scan, scan.count);
	for (size_t i = 1; i < scan.count; ++i)
	{
		iw3_item* const item = iw3_listing_at_order(&vs->listing, i);
		if (item != NULL && i != GROUP_SIZE)
		{
			item->thumbnail_state |= IW3_THUMBNAIL_LOAD_FAILED;
		}
	}
	(void)iw3_ui_test_frame(&fx->window);
	const ui_tiles_state* tiles = NULL;
	for (uint32_t i = 0; i < items->count; ++i)
	{
		if (items->def[i].kind == UI_TILES)
		{
			tiles = (const void*)((const uint8_t*)items + items->def[i].state);
			break;
		}
	}
	iw3_item* const a = iw3_listing_at_order(&vs->listing, 0);
	iw3_item* const b = iw3_listing_at_order(&vs->listing, GROUP_SIZE);
	iw3_item* const late = iw3_listing_at_order(&vs->listing, 1);
	const bool ready = mounted && a != NULL && b != NULL && late != NULL && tiles != NULL &&
	                   tiles->items.scroll.viewport.width < tiles->control.bounds.width;
	iw3_check(t, ready, "two populated groups create a real minimap");
	if (ready)
	{
		const ld_rectf r = tiles->control.bounds;
		const float x = r.x + (r.width + tiles->items.scroll.viewport.width) * 0.5f;
		const ld_pointf map_a = {x, r.y + r.height * 0.2f};
		const ld_pointf map_b = {x, r.y + r.height * 0.8f};
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_THUMBNAIL, false);
		iw3_items_request_thumbnail_stage(vs, a, (ld_size){240, 240});
		minimap_test_pointer(fx, UI_IN_POINTER_MOVE, map_a);
		iw3_check(t, minimap_test_tick(fx, 0.1) == 0, "entering the map does not skip tooltip dwell");
		uint32_t popup = minimap_test_tick(fx, 0.6);
		iw3_check(t, minimap_test_text(w, popup, first_title) && minimap_test_image(&fx->window, popup) == NULL,
		          "the first group shows its modified date without waiting for its thumbnail");

		minimap_test_pointer(fx, UI_IN_POINTER_MOVE, map_b);
		iw3_check(t, minimap_test_tick(fx, 0.1) == 0, "moving to another group starts a new dwell");
		popup = minimap_test_tick(fx, 0.6);
		iw3_check(t,
		          minimap_test_text(w, popup, second_title) && minimap_test_image(&fx->window, popup) == NULL &&
		              (b->thumbnail_state & IW3_THUMBNAIL_LOADING) != 0,
		          "the offscreen group falls back to its title and requests its representative thumbnail");
		/* Run the two workers and only the first UI completion. */
		(void)iw3_async_drain(3);
		iw3_check(t,
		          minimap_test_tick(fx, 0.0) == popup && (a->flags & IW3_ITEM_HAS_THUMBNAIL) != 0 &&
		              (b->thumbnail_state & IW3_THUMBNAIL_LOADING) != 0 && minimap_test_text(w, popup, second_title) &&
		              minimap_test_image(&fx->window, popup) == NULL,
		          "the first group's late thumbnail does not replace the visible second group");
		iw3_check(t, a->width == 2400 && a->height == 1200 && a->layout_width == 2400 && a->layout_height == 1200,
		          "a downscaled thumbnail does not replace the known file dimensions or gallery layout");
		(void)iw3_async_drain(128);
		iw3_check(t,
		          minimap_test_tick(fx, 0.0) == popup &&
		              minimap_test_pixels(&fx->window, popup, table, (ld_size){16, 8}, (ld_size){16, 8}, 0x82),
		          "the visible bubble draws the small thumbnail in place without enlarging it");

		minimap_test_pointer(fx, UI_IN_POINTER_MOVE, map_a);
		popup = minimap_test_tick(fx, 0.7);
		iw3_check(t,
		          minimap_test_text(w, popup, first_title) &&
		              minimap_test_pixels(&fx->window, popup, table, (ld_size){240, 120}, (ld_size){80, 40}, 0x31),
		          "revisiting the first group draws its cached thumbnail within 80 pixels at the original aspect");
		late->thumbnail_state &= ~(uint32_t)IW3_THUMBNAIL_LOAD_FAILED;
		iw3_items_request_thumbnail_stage(vs, late, (ld_size){80, 80});
		minimap_test_pointer(fx, UI_IN_POINTER_LEAVE, map_a);
		iw3_check(t, minimap_test_tick(fx, 0.7) == 0, "leaving the map dismisses the bubble");
		(void)iw3_async_drain(128);
		iw3_check(t, minimap_test_tick(fx, 0.7) == 0 && (late->flags & IW3_ITEM_HAS_THUMBNAIL) != 0,
		          "a real thumbnail completion after leaving cannot reopen the dismissed bubble");
		check_minimap_heading(t, fx);
	}

	iw3_view_items_set_detail_kinds(vs, previous_details);
	iw3_frame_view_changed(previous_view);
	(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
	iw3_async_set_mode(prev_mode);
	iw3_view_items_reset_for_test();
	iw3_view_items_set_textures_for_test(NULL);
	iw3_view_state_reset();
	iw3_array_free(&scan);
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
}

void iw3_test_items_minimap_tooltip(dd_test* t)
{
	char path_buf[IW3_PATH_CAP];
	const dd_string root = iw3_intern(make_preview_fixture_folder(path_buf, sizeof path_buf));
	const char* const names[] = {"map-a.png", "map-b.png", "map-late.png"};
	const ld_size sizes[] = {{240, 120}, {16, 8}, {16, 8}};
	const uint8_t blues[] = {0x31, 0x82, 0xb2};
	dd_string paths[sizeof names / sizeof names[0]] = {0};
	bool saved = root.len > 0;
	for (size_t i = 0; i < sizeof paths / sizeof paths[0] && saved; ++i)
	{
		paths[i] = iw3_intern(join_sub(root, names[i], path_buf, sizeof path_buf));
		saved = paths[i].len > 0 && write_sized_preview_photo(paths[i], sizes[i], blues[i], 0x27);
	}
	iw3_ui_test_fixture* const fx = saved ? iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){950, 530}, 1.0f) : NULL;
	draw_textures* table = NULL;
	const bool ready = fx != NULL && draw_textures_create(&(draw_textures_config){.slots = 16, .alloc = t->alloc},
	                                                      t->alloc, &table) == DD_OK;
	iw3_check(t, ready, "scratch PNGs and a detached Items renderer are ready");
	if (ready)
	{
		exercise_minimap_tooltip(t, fx, table, paths);
		iw3_check(t, draw_textures_count(table) == 0, "Items releases the minimap thumbnails on teardown");
	}
	iw3_ui_test_end(fx);
	draw_textures_destroy(table, t->alloc);
	if (root.len > 0)
	{
		bool removed = true;
		for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i)
		{
			if (paths[i].len > 0)
			{
				const dd_status result = sys_path_delete(paths[i], NULL);
				removed = removed && (result == DD_OK || (!saved && result == DD_NOT_FOUND));
			}
		}
		iw3_check(t, sys_dir_remove(root, NULL) == DD_OK && removed, "the scratch PNGs are cleaned up");
	}
}

/* ---- test_items_scrollbar_map -------------------------------------------------------------------------------- */

void iw3_test_items_scrollbar_map(dd_test* t)
{
	iw3_section(t, "Items scroll bar minimap");
	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS), "the canvas host is created");
	if (host.ui_fx == NULL)
	{
		iw3_main_window_access_fini(&host);
		return;
	}

	const items_splitter_fixture saved_splitter = save_items_splitter();
	iw3_ui_test_fixture* sm_fx = iw3_ui_test_begin(t, NULL, (ld_size){1180, 490}, 1.0f);
	ui_window* w = sm_fx != NULL ? sm_fx->window.w : host.ui_fx->window.w;
	iw3_view_state* vs = iw3_view_state_instance();
	const iw3_view_ops* items_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS);
	if (sm_fx != NULL && items_ops != NULL && items_ops->view != NULL)
	{
		(void)iw3_ui_test_show(sm_fx, items_ops->view());
		(void)ui_window_set_view(w, 0, items_ops->view(), items_ops->fn, vs);
		if (items_ops->activate != NULL)
		{
			items_ops->activate(vs, (ld_size){1180, 490});
		}
	}
	iw3_folder_item items[45];
	memset(items, 0, sizeof items);
	for (size_t i = 0; i < 45; ++i)
	{
		const bool video = i >= 24;
		char name[64];
		(void)snprintf(name, sizeof name, "unopened-scroll-map-%zu%s", i, video ? ".mp4" : ".jpg");
		items[i].path = iw3_intern(iw3_cs(name));
		items[i].kind = video ? IW3_ITEM_VIDEO : IW3_ITEM_IMAGE;
		items[i].width = video ? 1920 : 3000;
		items[i].height = video ? 1080 : 2000;
	}
	set_test_listing_items(vs, items, 45);
	iw3_view_items_select_index(0, false, false);
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}

	iw3_check(t, iw3_listing_count(&vs->listing) == 45, "the list's scroll bar is a map of it, at the canvas's edge");

	iw3_view_items_select_index(44, false, false);
	for (size_t i = 0; i < 24; ++i)
	{
		(void)iw3_view_items_set_item_dimensions(vs, items[i].path, 8000, 1000);
	}
	iw3_view_items_reflow_gallery();
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}

	dd_pack map_pack;
	const ui_snapshot* map_snap = take_snapshot(w, &map_pack);
	const ui_snapshot_node* last = map_snap != NULL ? snap_find_name(map_snap, "unopened-scroll-map-44.mp4") : NULL;
	iw3_check(t, last != NULL && (last->state & UI_STATE_OFFSCREEN) == 0,
	          "the selected last tile stays visible when aspect updates add rows ahead of it");
	float map_x = 1160.0f;
	float map_y = 20.0f;
	if (map_snap != NULL)
	{
		const ui_snapshot_node_list nl = ui_snapshot_nodes(map_snap);
		for (size_t i = 0; i < nl.len; ++i)
		{
			if (nl.p[i].role == UI_ROLE_LIST)
			{
				map_x = (float)nl.p[i].x + (float)nl.p[i].width - 10.0f;
				map_y = (float)nl.p[i].y + 4.0f;
				break;
			}
		}
	}
	free_snapshot(map_snap, &map_pack);
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .clicks = 1,
	                               .at = {map_x, map_y}});
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .at = {map_x, map_y}});
	(void)iw3_view_items_set_item_dimensions(vs, items[0].path, 3000, 2000);
	iw3_view_items_reflow_gallery();
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	const ui_snapshot* top = take_snapshot(w, &map_pack);
	const ui_snapshot_node* first = top != NULL ? snap_find_name(top, "unopened-scroll-map-0.jpg") : NULL;
	iw3_check(t,
	          first != NULL && (first->state & UI_STATE_OFFSCREEN) == 0 &&
	              vs->focus_key == iw3_listing_at_order(&vs->listing, 44)->key,
	          "another aspect update respects a scroll to the top without moving the focus");
	free_snapshot(top, &map_pack);

	const iw3_appearance saved_choice = iw3_theme_choice();
	iw3_theme_apply(IW3_APPEARANCE_LIGHT);
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	iw3_check(t, iw3_theme_look() == IW3_LOOK_LIGHT || iw3_theme_look() == IW3_LOOK_CONTRAST,
	          "the window over the part on screen takes the theme chosen since the window was made");
	iw3_theme_apply(saved_choice);

	iw3_view_items_set_splitter_position(vs, 400);
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	const int32_t start_pos = iw3_view_items_splitter_position();
	const float split_x = (float)start_pos + 2.0f;
	const float split_y = 100.0f;
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {split_x, split_y}});
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .clicks = 1,
	                               .at = {split_x, split_y}});
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_MOVE,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .at = {split_x - 120.0f, split_y}});
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	const int32_t dragged_pos = iw3_view_items_splitter_position();
	iw3_items_rebuild_layout(vs);
	iw3_check(t, iw3_view_items_splitter_position() == dragged_pos, "a layout refresh preserves the live drag");
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .at = {split_x - 120.0f, split_y}});
	iw3_check(t, dragged_pos < start_pos - 40,
	          "dragging the canvas splitter across the selection stack does not lose drag focus");

	iw3_items_rebuild_layout(vs);
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {split_x, split_y}});
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	iw3_check(t, iw3_view_items_splitter_position() == dragged_pos, "releasing the splitter ends the drag cleanly");

	const float split2_x = (float)dragged_pos + 2.0f;
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {split2_x, split_y}});
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .clicks = 1,
	                               .at = {split2_x, split_y}});
	ui_window_input(w, &(ui_input){.kind = UI_IN_POINTER_MOVE,
	                               .via = UI_VIA_POINTER,
	                               .button = UI_POINTER_LEFT,
	                               .at = {split2_x + 120.0f, split_y}});
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	iw3_check(t, iw3_view_items_splitter_position() > dragged_pos + 40,
	          "a second splitter drag moves smoothly rightward");

	ui_window_input(w, &(ui_input){.kind = UI_IN_CAPTURE_LOST});
	if (sm_fx != NULL)
	{
		(void)iw3_ui_test_frame(&sm_fx->window);
	}
	iw3_check(t, iw3_view_items_splitter_position() == dragged_pos,
	          "capture loss mid-drag cancels cleanly and restores the starting splitter position");

	(void)ui_window_set_view(w, 0, NULL, NULL, NULL);
	if (sm_fx != NULL)
	{
		iw3_ui_test_end(sm_fx);
	}
	iw3_main_window_access_fini(&host);
	restore_items_splitter(saved_splitter);
}

/* ---- AVI fixture builder ------------------------------------------------------------------------------------- */

static void avi_push_u16_le(iw3_array* b, uint16_t v)
{
	const uint8_t d[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
	(void)iw3_array_append(b, dd_view_of(d, 2));
}

static void avi_push_u32_le(iw3_array* b, uint32_t v)
{
	avi_push_u16_le(b, (uint16_t)v);
	avi_push_u16_le(b, (uint16_t)(v >> 16));
}

static void avi_push_tag(iw3_array* b, const char* tag)
{
	(void)iw3_array_append(b, dd_view_of((const uint8_t*)tag, strlen(tag)));
}

static void avi_push_chunk(iw3_array* b, const char* type, dd_view_u8 data)
{
	avi_push_tag(b, type);
	avi_push_u32_le(b, (uint32_t)data.len);
	(void)iw3_array_append(b, data);
	if ((data.len & 1u) != 0)
	{
		const uint8_t z = 0;
		(void)iw3_array_append(b, dd_view_of(&z, 1));
	}
}

static void build_numbered_avi(iw3_array* out, uint32_t frames)
{
	iw3_array header, stream, format, streams, headers, movies, index, contents;
	iw3_array_init(&header, sizeof(uint8_t));
	iw3_array_init(&stream, sizeof(uint8_t));
	iw3_array_init(&format, sizeof(uint8_t));
	iw3_array_init(&streams, sizeof(uint8_t));
	iw3_array_init(&headers, sizeof(uint8_t));
	iw3_array_init(&movies, sizeof(uint8_t));
	iw3_array_init(&index, sizeof(uint8_t));
	iw3_array_init(&contents, sizeof(uint8_t));

	const uint32_t hdr_vals[14] = {100000u, 10240u, 0u, 0x10u, frames, 0u, 1u, 1024u, 16u, 16u, 0u, 0u, 0u, 0u};
	for (size_t i = 0; i < 14; ++i)
	{
		avi_push_u32_le(&header, hdr_vals[i]);
	}
	avi_push_tag(&stream, "vids");
	avi_push_tag(&stream, "DIB ");
	avi_push_u32_le(&stream, 0);
	avi_push_u16_le(&stream, 0);
	avi_push_u16_le(&stream, 0);
	const uint32_t st_vals[8] = {0u, 1u, 10u, 0u, frames, 1024u, UINT32_C(0xFFFFFFFF), 0u};
	for (size_t i = 0; i < 8; ++i)
	{
		avi_push_u32_le(&stream, st_vals[i]);
	}
	avi_push_u16_le(&stream, 0);
	avi_push_u16_le(&stream, 0);
	avi_push_u16_le(&stream, 16);
	avi_push_u16_le(&stream, 16);

	avi_push_u32_le(&format, 40);
	avi_push_u32_le(&format, 16);
	avi_push_u32_le(&format, 16);
	avi_push_u16_le(&format, 1);
	avi_push_u16_le(&format, 32);
	static const uint32_t fmt_vals[6] = {0u, 1024u, 0u, 0u, 0u, 0u};
	for (size_t i = 0; i < 6; ++i)
	{
		avi_push_u32_le(&format, fmt_vals[i]);
	}

	avi_push_tag(&streams, "strl");
	avi_push_chunk(&streams, "strh", iw3_array_bytes(&stream));
	avi_push_chunk(&streams, "strf", iw3_array_bytes(&format));
	avi_push_tag(&headers, "hdrl");
	avi_push_chunk(&headers, "avih", iw3_array_bytes(&header));
	avi_push_chunk(&headers, "LIST", iw3_array_bytes(&streams));
	avi_push_tag(&movies, "movi");

	for (uint32_t number = 0; number < frames; ++number)
	{
		iw3_array frame;
		iw3_array_init(&frame, sizeof(uint8_t));
		for (int32_t y = 15; y >= 0; --y)
		{
			for (int32_t x = 0; x < 16; ++x)
			{
				const uint32_t px = (y < 8 ? UINT32_C(0x00224400) : UINT32_C(0x00884400)) | (number * 16u);
				avi_push_u32_le(&frame, px);
			}
		}
		avi_push_tag(&index, "00db");
		avi_push_u32_le(&index, 0x10);
		avi_push_u32_le(&index, (uint32_t)movies.count);
		avi_push_u32_le(&index, 1024);
		avi_push_chunk(&movies, "00db", iw3_array_bytes(&frame));
		iw3_array_free(&frame);
	}

	avi_push_tag(&contents, "AVI ");
	avi_push_chunk(&contents, "LIST", iw3_array_bytes(&headers));
	avi_push_chunk(&contents, "LIST", iw3_array_bytes(&movies));
	avi_push_chunk(&contents, "idx1", iw3_array_bytes(&index));
	iw3_array_clear(out);
	avi_push_chunk(out, "RIFF", iw3_array_bytes(&contents));

	iw3_array_free(&contents);
	iw3_array_free(&index);
	iw3_array_free(&movies);
	iw3_array_free(&headers);
	iw3_array_free(&streams);
	iw3_array_free(&format);
	iw3_array_free(&stream);
	iw3_array_free(&header);
}

/* ---- test_browse_playback ------------------------------------------------------------------------------------ */

static bool player_has_picture(void* ctx)
{
	(void)ctx;
	const iw3_av_player* p = iw3_app_player();
	if (p == NULL)
	{
		return false;
	}
	const iw3_image* pic = iw3_av_player_picture(p, NULL);
	const bool has = pic != NULL;
	iw3_image_release(pic);
	return has;
}

static bool player_is_playing(void* ctx)
{
	(void)ctx;
	const iw3_av_player* p = iw3_app_player();
	return p != NULL && iw3_av_player_status(p)->state == IW3_PLAYBACK_PLAYING;
}

static bool player_is_paused(void* ctx)
{
	(void)ctx;
	const iw3_av_player* p = iw3_app_player();
	return p != NULL && iw3_av_player_status(p)->state == IW3_PLAYBACK_PAUSED;
}

typedef struct pres_obs_ctx
{
	size_t count;
	const iw3_image* last_image;
	bool last_is_photo;
} pres_obs_ctx;

static void on_pres_test(void* ctx, const iw3_image* image, bool is_photo)
{
	pres_obs_ctx* obs = (pres_obs_ctx*)ctx;
	if (obs != NULL)
	{
		obs->count += 1;
		obs->last_image = image;
		obs->last_is_photo = is_photo;
	}
}

void iw3_test_browse_playback(dd_test* t)
{
	iw3_section(t, "Playback in Browse");
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-browse-playback", dd_slice_of(root_buf, sizeof root_buf));
	if (root.len == 0 || sys_dir_create(root, NULL) != DD_OK)
	{
		iw3_check(t, false, "the inline video fixture has a writable folder");
		return;
	}
	char vbuf[256], obuf[256];
	const dd_string video = join_sub(root, "numbered.avi", vbuf, sizeof vbuf);
	const dd_string other = join_sub(root, "other", obuf, sizeof obuf);
	iw3_array avi_bytes;
	iw3_array_init(&avi_bytes, sizeof(uint8_t));
	build_numbered_avi(&avi_bytes, 10);
	const bool ready = iw3_test_write_bytes(video, iw3_array_bytes(&avi_bytes));
	iw3_array_free(&avi_bytes);
	iw3_check(t, ready, "an inline video fixture is available");
	if (!ready)
	{
		(void)remove_dir_all(root, NULL);
		return;
	}

	iw3_main_window_access host;
	if (!iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS))
	{
		iw3_check(t, false, "the browse surface is available");
		(void)remove_dir_all(root, NULL);
		return;
	}

	iw3_view_state* vs = iw3_view_state_instance();
	iw3_folder_item items[2];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(video);
	items[0].kind = IW3_ITEM_VIDEO;
	items[1].path = iw3_intern(other);
	items[1].kind = IW3_ITEM_FOLDER;
	set_test_listing_items(vs, items, 2);

	pres_obs_ctx pres_obs;
	memset(&pres_obs, 0, sizeof pres_obs);
	iw3_frame_set_presentation_test_handler(on_pres_test, &pres_obs);

	iw3_view_items_select_index(0, false, false);
	const bool opened = iw3_test_wait_until(player_has_picture, NULL, 3000);
	const iw3_av_player* p = iw3_app_player();
	iw3_check(t, opened && p != NULL && iw3_av_player_status(p)->state != IW3_PLAYBACK_PLAYING,
	          "selecting a clip opens it in the player, paused on its first picture, its controls under it");
	if (opened && p != NULL)
	{
		iw3_check(t, pres_obs.count > 0 && pres_obs.last_image != NULL && !pres_obs.last_is_photo,
		          "another screen showing the selection is told the clip's picture as the player shows it, "
		          "which it does not zoom");
		const dd_string time_text = iw3_view_items_video_time_text();
		iw3_check(t,
		          iw3_command_icon(IW3_CMD_PLAY) == IW3_ICON_PLAY && str_find(time_text, iw3_cs("0:00")) != SIZE_MAX &&
		              str_find(time_text, iw3_cs("0:01")) != SIZE_MAX,
		          "the controls show a play button, the time played and the clip's length");

		iw3_view_items_play_pause(vs);
		const bool playing = iw3_test_wait_until(player_is_playing, NULL, 3000);
		iw3_check(t, playing && !iw3_frame_task_active() && iw3_view_items_media_playing(),
		          "Space plays it in the canvas without moving the selection");
		if (playing)
		{
			iw3_view_items_play_pause(vs);
			iw3_check(t, iw3_test_wait_until(player_is_paused, NULL, 2000),
			          "Space pauses it, and the button shows play again");
		}
		iw3_view_items_toggle_mute(vs);
		iw3_check(t, iw3_av_player_status(p)->muted && iw3_view_items_muted(),
		          "F7 mutes the player and its controls say so");
		iw3_view_items_toggle_mute(vs);

		iw3_view_items_scrub_for_tests(vs, 0.5, true);
		iw3_check(t, iw3_av_player_status(p)->scrubbing, "pressing the scrubber scrubs to where it was pressed");
		iw3_view_items_scrub_for_tests(vs, 0.75, false);

		iw3_view_items_seek_steps(vs, -1);
		iw3_check(t, iw3_av_player_status(p)->position == 0 && iw3_av_player_status(p)->state != IW3_PLAYBACK_PLAYING,
		          ", jumps back five seconds, here to the start, leaving the clip paused, as Diffractor's does");
		iw3_view_items_seek_steps(vs, 1);
		iw3_check(t, iw3_av_player_status(p)->position >= IW3_TICKS_PER_SECOND / 2, "and . jumps on through it");

		(void)iw3_view_items_stop_media(vs);
		iw3_view_items_select_index(1, false, false);
		iw3_check(t, !iw3_view_items_media_playing() && vs->focus_key == iw3_listing_at_order(&vs->listing, 1)->key,
		          "moving to another item stops and releases playback without closing Browse");
		iw3_check(t, !iw3_view_items_can_seek_steps(), "with nothing to play, . has nothing to jump through");
		iw3_check(t, pres_obs.count > 0 && pres_obs.last_image == NULL,
		          "and another screen is told there is no picture to show for a folder");
	}
	iw3_frame_set_presentation_test_handler(NULL, NULL);

	iw3_main_window_access_fini(&host);
	(void)sys_path_delete(video, NULL);
	(void)remove_dir_all(root, NULL);
}

/* ---- test_playback_options ----------------------------------------------------------------------------------- */

static bool player_has_subtitle_streams(void* ctx)
{
	(void)ctx;
	const iw3_av_player* p = iw3_app_player();
	if (p == NULL)
	{
		return false;
	}
	const iw3_playback_status* st = iw3_av_player_status(p);
	for (size_t i = 0; i < st->stream_count; ++i)
	{
		if (st->streams[i].kind == IW3_STREAM_SUBTITLE)
		{
			return true;
		}
	}
	return false;
}

void iw3_test_playback_options(dd_test* t)
{
	iw3_section(t, "Playback options in Browse");
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-playback-options", dd_slice_of(root_buf, sizeof root_buf));
	if (root.len == 0 || sys_dir_create(root, NULL) != DD_OK)
	{
		iw3_check(t, false, "the playback fixtures have a writable folder");
		return;
	}

	char fbuf[256], sbuf[256], b3[256], b4[256];
	const dd_string first = join_sub(root, "one.avi", fbuf, sizeof fbuf);
	const dd_string second = join_sub(root, "two.avi", sbuf, sizeof sbuf);
	iw3_array clip;
	iw3_array_init(&clip, sizeof(uint8_t));
	build_numbered_avi(&clip, 10);
	const bool ready = iw3_test_write_bytes(first, iw3_array_bytes(&clip)) &&
	                   iw3_test_write_bytes(second, iw3_array_bytes(&clip)) &&
	                   write_cstr_file(join_sub(root, "one.srt", b3, sizeof b3),
	                                   "1\r\n00:00:00,000 --> 00:00:01,000\r\nHello from <i>a file</i>\r\n") &&
	                   write_cstr_file(join_sub(root, "two.en.forced.srt", b4, sizeof b4),
	                                   "1\n00:00:00,000 --> 00:00:01,000\nA sign in English\n");
	iw3_array_free(&clip);
	iw3_check(t, ready, "two clips and their subtitle files are written");
	if (!ready)
	{
		(void)remove_dir_all(root, NULL);
		return;
	}

	iw3_main_window_access host;
	if (!iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS))
	{
		iw3_check(t, false, "the browse surface is available");
		(void)remove_dir_all(root, NULL);
		return;
	}

	const ui_menu* pb_menu = ui_app_menu(iw3_ui_app(), IW3_MENU_PLAYBACK);
	iw3_check(t,
	          pb_menu != NULL && pb_menu->entry_count >= 1 && pb_menu->entries[0].kind == UI_MENU_DYNAMIC &&
	              pb_menu->entries[0].command == IW3_DYN_MENU_PLAYBACK &&
	              iw3_command_text(IW3_CMD_PLAYBACK_MENU).len > 0,
	          "Playback Options, after Options on the status bar, drops down Diffractor's rows: the volumes, "
	          "Autoplay, Continue with the next item, Resume and Repeat");

	iw3_view_state* vs = iw3_view_state_instance();
	iw3_folder_item items[2];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(first);
	items[0].kind = IW3_ITEM_VIDEO;
	items[0].duration = IW3_TICKS_PER_SECOND;
	items[0].has_duration = true;
	items[1] = items[0];
	items[1].path = iw3_intern(second);
	set_test_listing_items(vs, items, 2);

	iw3_view_items_select_index(0, false, false);
	const bool opened = iw3_test_wait_until(player_has_picture, NULL, 3000);
	const iw3_av_player* p = iw3_app_player();
	iw3_check(t,
	          opened && p != NULL && iw3_av_player_status(p)->state != IW3_PLAYBACK_PLAYING &&
	              !iw3_view_items_playback()->auto_play,
	          "with Autoplay off, as it starts, a clip selected opens paused");

	if (opened && p != NULL)
	{
		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 51u);
		iw3_check(t,
		          iw3_view_items_playback()->volume == 50 && iw3_av_player_status(p)->volume == 0.5f &&
		              !iw3_view_items_playback()->muted,
		          "Volume 50% sets the player's volume, which the slider shows and the menu checks");

		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 201u);
		iw3_check(t, iw3_av_player_status(p)->volume == IW3_LOUDEST_VOLUME && iw3_view_items_playback()->volume == 200,
		          "Volume 200% plays louder than full volume, the slider at its end");

		(void)iw3_commands_run(IW3_CMD_PLAYBACK_VOLUME0, 0);
		iw3_check(t,
		          iw3_av_player_status(p)->muted && iw3_command_checked(IW3_CMD_PLAYBACK_VOLUME0) &&
		              iw3_view_items_playback()->muted,
		          "Mute mutes the player, and its controls say so");

		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 101u);
		iw3_check(t,
		          !iw3_av_player_status(p)->muted && iw3_av_player_status(p)->volume == 1.0f &&
		              iw3_view_items_playback()->volume == 100,
		          "choosing a volume sounds again");

		(void)iw3_test_wait_until(player_has_subtitle_streams, NULL, 2000);
		const iw3_playback_status* st_sub = iw3_av_player_status(p);
		bool sub_offered = false;
		for (size_t si = 0; si < st_sub->stream_count; ++si)
		{
			if (st_sub->streams[si].kind == IW3_STREAM_SUBTITLE && !st_sub->streams[si].selected &&
			    (txt_str_ends(st_sub->streams[si].file, iw3_cs("one.srt")) ||
			     dd_string_eq(iw3_cs(st_sub->streams[si].name), iw3_cs("one.srt"))))
			{
				sub_offered = true;
				break;
			}
		}
		uint8_t sub_buf[256];
		const dd_string cur_sub = iw3_av_player_subtitle(p, dd_slice_of(sub_buf, sizeof sub_buf));
		iw3_check(t, sub_offered && str_find(cur_sub, iw3_cs("Hello from a file")) == SIZE_MAX,
		          "a subtitle file beside the clip naming no language is offered in the controls' streams menu, "
		          "not shown by itself");

		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 1001u);
		iw3_check(t, iw3_view_items_playback()->auto_play,
		          "playing is remembered as Autoplay, as Diffractor remembers it");

		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 1002u);
		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 1010u);
		iw3_check(t, iw3_view_items_playback()->repeat == IW3_REPEAT_ALL,
		          "Repeat all goes round to the first clip after the last");
		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 1011u);
		iw3_check(t, iw3_view_items_playback()->repeat == IW3_REPEAT_ONE, "Repeat one plays the same clip again");
		(void)iw3_commands_run_dynamic(IW3_DYN_MENU_PLAYBACK, 1012u);
		(void)iw3_view_items_stop_media(vs);

		iw3_view_items_select_index(0, false, false);
		iw3_view_items_select_index(1, false, true);
		iw3_check(t, iw3_view_items_compare_video_position() == 0.0,
		          "two clips compared show their first frames, the scrubber under them at its start");
		iw3_view_items_scrub_compared_videos(vs, 0.6);
		const bool scrubbed = iw3_view_items_compare_video_position() > 0.5;
		iw3_view_items_select_index(0, false, false);
		iw3_view_items_select_index(1, false, true);
		iw3_check(t, scrubbed && iw3_view_items_compare_video_position() == 0.0,
		          "compared again after a scrub, both start again from their first frames");
		iw3_view_items_scrub_compared_videos(vs, 0.6);
		const bool scrubbed_again = iw3_view_items_compare_video_position() > 0.5;
		iw3_view_items_toggle_pin(vs, second);
		iw3_view_items_select_index(0, false, false);
		iw3_check(t, scrubbed_again && iw3_view_items_compare_video_position() == 0.0,
		          "and so do two others compared, here the clip pinned and the one selected");
		iw3_view_items_clear_pin(vs);
		iw3_view_items_select_index(0, false, false);
		(void)iw3_view_items_stop_media(vs);
	}

	iw3_frame_save_settings();
	iw3_settings_read();
	iw3_check(t, iw3_setting()->auto_advance == iw3_view_items_playback()->auto_advance,
	          "the playback options are saved with the window's settings, and read back");

	iw3_main_window_access_fini(&host);
	(void)remove_dir_all(root, NULL);
}

/* ---- test_edit_panel ----------------------------------------------------------------------------------------- */

void iw3_test_edit_panel(dd_test* t)
{
	iw3_section(t, "Photo editor controls");
	const iw3_async_mode previous_async_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_image* pixels = iw3_image_create(DD_PIXEL_BGRA8, 160, 120);
	if (pixels != NULL)
	{
		uint32_t* px = (uint32_t*)pixels->pixels.pixels;
		for (int32_t y = 0; y < 120; ++y)
		{
			for (int32_t x = 0; x < 160; ++x)
			{
				const uint32_t level = (uint32_t)(10 + x * 145 / 159);
				px[(size_t)y * 160u + (size_t)x] = UINT32_C(0xff000000) | (level * UINT32_C(0x010101));
			}
		}
	}
	edit_access_prepare(iw3_cs("edit-controls.png"), pixels);
	iw3_check(t, iw3_edit_view_is_photo() && iw3_edit_view_can_edit_pixels(),
	          "tools show an editable tone value and a histogram");

	iw3_main_window_access host;
	(void)iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS);
	const iw3_view_type previous_view = iw3_frame_active_view();
	iw3_frame_view_changed(IW3_VIEW_TYPE_EDIT);
	const iw3_view_ops* e_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_EDIT);
	ui_view* ev = e_ops != NULL && e_ops->view != NULL ? e_ops->view() : NULL;
	if (ev != NULL && host.ui_fx != NULL)
	{
		if (e_ops->activate != NULL)
		{
			e_ops->activate(iw3_view_state_instance(), (ld_size){1000, 700});
		}
		(void)iw3_ui_test_show(host.ui_fx, ev);
		(void)ui_window_set_view(host.ui_fx->window.w, 0, ev, e_ops->fn, NULL);
		(void)iw3_ui_test_frame(&host.ui_fx->window);
		dd_pack snap_pack;
		const ui_snapshot* snap = take_snapshot(host.ui_fx->window.w, &snap_pack);
		const ui_snapshot_node* lbl = snap != NULL ? snap_find_name(snap, "Darks") : NULL;
		const ui_snapshot_node* sld = NULL;
		const ui_snapshot_node* edt = NULL;
		const ui_snapshot_node* hist = snap != NULL ? snap_find_name(snap, "Histogram") : NULL;
		const ui_snapshot_node* auto_colour = snap != NULL ? snap_find_name(snap, "Auto colour") : NULL;
		if (lbl != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
			const size_t start = (size_t)(lbl - nodes.p);
			for (size_t i = start + 1; i < nodes.len; ++i)
			{
				if (sld == NULL && nodes.p[i].role == UI_ROLE_SLIDER)
				{
					sld = &nodes.p[i];
				}
				else if (sld != NULL && nodes.p[i].role == UI_ROLE_EDIT)
				{
					edt = &nodes.p[i];
					break;
				}
			}
		}
		iw3_check(t,
		          lbl != NULL && sld != NULL && edt != NULL && fabsf((float)(sld->y - lbl->y)) <= 6.0f &&
		              fabsf((float)(edt->y - lbl->y)) <= 6.0f && lbl->x + lbl->width <= sld->x &&
		              sld->x + sld->width <= edt->x,
		          "wide tools lay the adjustment label, slider and numeric value on one line");

		if (hist != NULL)
		{
			const float hx = (float)hist->x + (float)hist->width * 0.25f;
			const float hy = (float)hist->y + 10.0f;
			ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
			                                                  .via = UI_VIA_POINTER,
			                                                  .button = UI_POINTER_LEFT,
			                                                  .clicks = 1,
			                                                  .at = {hx, hy}});
			ui_window_input(host.ui_fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE,
			                                                  .via = UI_VIA_POINTER,
			                                                  .button = UI_POINTER_LEFT,
			                                                  .at = {hx + 4.0f, hy}});
			(void)iw3_ui_test_frame(&host.ui_fx->window);
		}
		dd_pack drag_pack;
		const ui_snapshot* drag_snap = take_snapshot(host.ui_fx->window.w, &drag_pack);
		const ui_snapshot_node* drag_lbl = drag_snap != NULL ? snap_find_name(drag_snap, "Darks") : NULL;
		const ui_snapshot_node* drag_sld = NULL;
		if (drag_lbl != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(drag_snap);
			const size_t start = (size_t)(drag_lbl - nodes.p);
			for (size_t i = start + 1; i < nodes.len; ++i)
			{
				if (nodes.p[i].role == UI_ROLE_SLIDER)
				{
					drag_sld = &nodes.p[i];
					break;
				}
			}
		}
		const iw3_image_edits* dragged = iw3_edit_view_photo_edits();
		iw3_check(t,
		          dragged != NULL && dragged->darks > 0 && drag_sld != NULL &&
		              (int32_t)drag_sld->value == dragged->darks,
		          "dragging a histogram handle updates the matching adjustment and draft together");
		if (drag_snap != NULL)
		{
			dd_block_free(&drag_snap->block, t->alloc);
		}

		iw3_edit_view_cancel_for_tests();
		(void)iw3_ui_test_frame(&host.ui_fx->window);
		dd_pack cancel_pack;
		const ui_snapshot* cancel_snap = take_snapshot(host.ui_fx->window.w, &cancel_pack);
		const ui_snapshot_node* cancel_lbl = cancel_snap != NULL ? snap_find_name(cancel_snap, "Darks") : NULL;
		const ui_snapshot_node* cancel_sld = NULL;
		if (cancel_lbl != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(cancel_snap);
			const size_t start = (size_t)(cancel_lbl - nodes.p);
			for (size_t i = start + 1; i < nodes.len; ++i)
			{
				if (nodes.p[i].role == UI_ROLE_SLIDER)
				{
					cancel_sld = &nodes.p[i];
					break;
				}
			}
		}
		const iw3_image_edits* cancelled = iw3_edit_view_photo_edits();
		iw3_check(t,
		          cancelled != NULL && cancelled->darks == 0 && cancel_sld != NULL && (int32_t)cancel_sld->value == 0,
		          "cancelling the histogram gesture restores both the tone and its control");
		if (cancel_snap != NULL)
		{
			dd_block_free(&cancel_snap->block, t->alloc);
		}

		const iw3_image_edits before_auto = *iw3_edit_view_photo_edits();
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_IMAGE, true);
		iw3_edit_view_auto_color();
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_IMAGE, false);
		iw3_check(t, iw3_image_edits_eq(&before_auto, iw3_edit_view_photo_edits()) && iw3_edit_view_is_photo(),
		          "a refused auto post releases its retained preview without changing the draft");
		iw3_edit_view_auto_color();
		const bool deferred = iw3_image_edits_eq(&before_auto, iw3_edit_view_photo_edits());
		const size_t auto_drained = iw3_async_drain(128);
		(void)iw3_ui_test_frame(&host.ui_fx->window);
		const iw3_image_edits* adjusted = iw3_edit_view_photo_edits();
		bool auto_found = false;
		bool auto_current = false;
		iw3_check(t, auto_drained >= 2, "auto work and its UI completion both run");
		iw3_check(t, iw3_edit_view_auto_result_for_tests(&auto_found, &auto_current),
		          "the auto worker's completion is delivered once");
		iw3_check(t, iw3_frame_active_view() == IW3_VIEW_TYPE_EDIT, "the auto result still owns the active edit view");
		iw3_check(t, auto_colour != NULL, "auto colour is reachable in the edit tools");
		iw3_check(t, deferred, "auto colour does not mutate the draft on the UI callback that starts it");
		iw3_check(t, auto_found && auto_current, "the auto result is useful and current");
		iw3_check(t, adjusted != NULL && adjusted->brightness != 0 && adjusted->contrast != 0,
		          "the worker's auto colour result reaches the draft");
		iw3_check(t, iw3_edit_view_can_undo(), "the auto colour result is one undoable draft change");
		iw3_edit_view_undo();
		(void)iw3_ui_test_frame(&host.ui_fx->window);
		iw3_check(t, iw3_image_edits_eq(&before_auto, iw3_edit_view_photo_edits()),
		          "Undo restores the complete pre-auto edit stack");

		iw3_edit_view_color_reset();
		iw3_edit_view_auto_color();
		iw3_edit_view_rotate_clockwise();
		(void)iw3_async_drain(128);
		iw3_check(t, iw3_edit_view_auto_result_for_tests(&auto_found, &auto_current),
		          "the superseded auto completion is still delivered");
		iw3_check(t, !auto_current, "a newer draft makes the older auto result stale");
		iw3_check(t, iw3_edit_view_photo_edits()->rotation == 1,
		          "the newer rotation remains after the stale auto completion");
		iw3_check(t, iw3_edit_view_photo_edits()->brightness == 0, "the stale auto colour controls are not applied");
		iw3_edit_view_undo();

		const iw3_image_edits before_refused_ui = *iw3_edit_view_photo_edits();
		iw3_async_refuse_ui_for_tests(true);
		iw3_edit_view_auto_color();
		(void)iw3_async_drain(128);
		iw3_async_refuse_ui_for_tests(false);
		iw3_check(t, iw3_image_edits_eq(&before_refused_ui, iw3_edit_view_photo_edits()) && iw3_edit_view_is_photo(),
		          "a refused UI completion releases the auto result without changing the draft");

		dd_pack quality_pack;
		const ui_snapshot* quality_snap = take_snapshot(host.ui_fx->window.w, &quality_pack);
		uint32_t quality_slider_id = 0;
		if (quality_snap != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(quality_snap);
			for (size_t i = 0; i < nodes.len; ++i)
			{
				if (nodes.p[i].role == UI_ROLE_SLIDER &&
				    dd_string_eq(ui_snapshot_string(quality_snap, nodes.p[i].name), iw3_cs("JPEG save quality")))
				{
					quality_slider_id = nodes.p[i].id;
					break;
				}
			}
			dd_block_free(&quality_snap->block, t->alloc);
			quality_snap = NULL;
		}
		if (quality_slider_id != 0)
		{
			ui_reveal(ev, quality_slider_id, 0);
			(void)iw3_ui_test_frame(&host.ui_fx->window);
			quality_snap = take_snapshot(host.ui_fx->window.w, &quality_pack);
		}
		const ui_snapshot_node* jpeg_quality_label = NULL;
		const ui_snapshot_node* jpeg_quality_slider = NULL;
		const ui_snapshot_node* jpeg_quality_number = NULL;
		if (quality_snap != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(quality_snap);
			for (size_t i = 0; i < nodes.len; ++i)
			{
				if (!dd_string_eq(ui_snapshot_string(quality_snap, nodes.p[i].name), iw3_cs("JPEG save quality")))
				{
					continue;
				}
				if (nodes.p[i].role == UI_ROLE_SLIDER)
				{
					jpeg_quality_slider = &nodes.p[i];
				}
				else if (nodes.p[i].role == UI_ROLE_SPIN_BOX)
				{
					jpeg_quality_number = &nodes.p[i];
				}
				else if (nodes.p[i].kind == UI_LABEL)
				{
					jpeg_quality_label = &nodes.p[i];
				}
			}
		}
		iw3_check(t,
		          jpeg_quality_label != NULL && jpeg_quality_slider != NULL && jpeg_quality_number != NULL &&
		              jpeg_quality_label->parent == jpeg_quality_slider->parent &&
		              jpeg_quality_slider->parent == jpeg_quality_number->parent && jpeg_quality_label->width > 0 &&
		              jpeg_quality_slider->width > 0 && jpeg_quality_number->width > 0 &&
		              jpeg_quality_label->x + jpeg_quality_label->width <= jpeg_quality_slider->x &&
		              jpeg_quality_slider->x + jpeg_quality_slider->width <= jpeg_quality_number->x &&
		              jpeg_quality_label->y < jpeg_quality_number->y + jpeg_quality_number->height &&
		              jpeg_quality_label->y + jpeg_quality_label->height > jpeg_quality_number->y &&
		              (jpeg_quality_number->actions & UI_CAN_SET_VALUE) != 0,
		          "JPEG save quality puts its label, slider and editable value on one row");
		if (jpeg_quality_label != NULL && (size_t)jpeg_quality_label->parent < ui_snapshot_nodes(quality_snap).len)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(quality_snap);
			const ui_snapshot_node* const quality_row = &nodes.p[jpeg_quality_label->parent];
			const size_t group_at = (size_t)quality_row->parent;
			const ui_snapshot_node* const quality_group = group_at < nodes.len ? &nodes.p[group_at] : NULL;
			iw3_check(t,
			          quality_group != NULL && quality_row->x == quality_group->x &&
			              quality_row->x + quality_row->width == quality_group->x + quality_group->width,
			          "the JPEG save-quality row fills the available quality-group width");
		}
		else
		{
			iw3_check(t, false, "the JPEG save-quality row fills the available quality-group width");
		}
		if (quality_snap != NULL)
		{
			dd_block_free(&quality_snap->block, t->alloc);
		}

		if (snap != NULL)
		{
			dd_block_free(&snap->block, t->alloc);
		}

		ui_window_resize(host.ui_fx->window.w, (ld_size){240, 1400}, 1.0f);
		(void)iw3_ui_test_frame(&host.ui_fx->window);
		dd_pack narrow_pack;
		const ui_snapshot* narrow_snap = take_snapshot(host.ui_fx->window.w, &narrow_pack);
		const ui_snapshot_node* narrow_lbl = narrow_snap != NULL ? snap_find_name(narrow_snap, "Darks") : NULL;
		const ui_snapshot_node* narrow_sld = NULL;
		if (narrow_lbl != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(narrow_snap);
			const size_t start = (size_t)(narrow_lbl - nodes.p);
			for (size_t i = start + 1; i < nodes.len; ++i)
			{
				if (nodes.p[i].role == UI_ROLE_SLIDER)
				{
					narrow_sld = &nodes.p[i];
					break;
				}
			}
		}
		iw3_check(t,
		          narrow_lbl != NULL && narrow_sld != NULL && narrow_sld->y > narrow_lbl->y &&
		              (int32_t)narrow_sld->value == 0,
		          "narrow tools stack the slider without changing its value");
		if (narrow_snap != NULL)
		{
			dd_block_free(&narrow_snap->block, t->alloc);
		}

		if (quality_slider_id != 0)
		{
			ui_reveal(ev, quality_slider_id, 0);
			(void)iw3_ui_test_frame(&host.ui_fx->window);
		}
		dd_pack narrow_quality_pack;
		const ui_snapshot* narrow_quality_snap = take_snapshot(host.ui_fx->window.w, &narrow_quality_pack);
		const ui_snapshot_node* narrow_quality_label = NULL;
		const ui_snapshot_node* narrow_quality_slider = NULL;
		const ui_snapshot_node* narrow_quality_number = NULL;
		if (narrow_quality_snap != NULL)
		{
			const ui_snapshot_node_list nodes = ui_snapshot_nodes(narrow_quality_snap);
			for (size_t i = 0; i < nodes.len; ++i)
			{
				if (!dd_string_eq(ui_snapshot_string(narrow_quality_snap, nodes.p[i].name),
				                  iw3_cs("JPEG save quality")))
				{
					continue;
				}
				if (nodes.p[i].role == UI_ROLE_SLIDER)
				{
					narrow_quality_slider = &nodes.p[i];
				}
				else if (nodes.p[i].role == UI_ROLE_SPIN_BOX)
				{
					narrow_quality_number = &nodes.p[i];
				}
				else if (nodes.p[i].kind == UI_LABEL)
				{
					narrow_quality_label = &nodes.p[i];
				}
			}
		}
		iw3_check(t,
		          narrow_quality_label != NULL && narrow_quality_slider != NULL && narrow_quality_number != NULL &&
		              narrow_quality_label->parent == narrow_quality_slider->parent &&
		              narrow_quality_slider->parent == narrow_quality_number->parent &&
		              narrow_quality_label->y + narrow_quality_label->height <= narrow_quality_slider->y &&
		              narrow_quality_slider->y == narrow_quality_number->y &&
		              narrow_quality_slider->x == narrow_quality_label->x && narrow_quality_label->height == 32,
		          "narrow tools move the JPEG quality slider and value below the two-line label");
		if (narrow_quality_snap != NULL)
		{
			dd_block_free(&narrow_quality_snap->block, t->alloc);
		}
	}
	iw3_frame_view_changed(previous_view);
	iw3_main_window_access_fini(&host);
	iw3_async_set_mode(previous_async_mode);

	iw3_edit_view_toggle_compare();
	iw3_check(t, iw3_edit_view_comparing(), "holding the on-photo compare handle shows the split");
	iw3_edit_view_toggle_compare();
	iw3_check(t, !iw3_edit_view_comparing(), "releasing the handle restores the crop workspace");

	iw3_edit_view_reset();
	iw3_image_release(pixels);
}

/* ---- test_task_panels ---------------------------------------------------------------------------------------- */

void iw3_test_task_panels(dd_test* t)
{
	iw3_section(t, "Task panels as Diffractor's");
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-task-panels", dd_slice_of(root_buf, sizeof root_buf));
	(void)remove_dir_all(root, NULL);
	(void)create_dir_all(root, NULL);
	char b1[256], b2[256], b3[256];
	(void)write_cstr_file(join_sub(root, "a.txt", b1, sizeof b1), "content");
	(void)write_cstr_file(join_sub(root, "b.txt", b2, sizeof b2), "content");
	(void)write_cstr_file(join_sub(root, "file-001.txt", b3, sizeof b3), "content");

	iw3_main_window_access host;
	(void)iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS);
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_folder_item items[2];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(join_sub(root, "a.txt", b1, sizeof b1));
	items[0].kind = IW3_ITEM_OTHER;
	items[1].path = iw3_intern(join_sub(root, "b.txt", b2, sizeof b2));
	items[1].kind = IW3_ITEM_OTHER;
	set_test_listing_items(vs, items, 2);
	iw3_view_items_select_all(vs);

	(void)iw3_frame_open_task(IW3_VIEW_TYPE_RENAME);
	iw3_view_rename_analyze();
	(void)iw3_async_drain(1000);

	const iw3_task_ops* r_ops = iw3_task_ops_for_view(IW3_VIEW_TYPE_RENAME);
	iw3_check(t, r_ops != NULL && dd_string_eq(r_ops->title(), iw3_cs("Batch Rename")),
	          "a task's panel opens with its card, the selection's thumbnails, what will happen to it and a divider");
	{
		const iw3_view_ops* r_view_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_RENAME);
		const ui_view* rv = r_view_ops != NULL && r_view_ops->view != NULL ? r_view_ops->view() : NULL;
		bool title_heading = false;
		if (rv != NULL)
		{
			for (uint32_t i = 0; i < rv->count; ++i)
			{
				if (rv->def[i].kind == UI_LABEL && dd_string_eq(rv->def[i].text, iw3_cs("Rename files")) &&
				    rv->def[i].style == UI_TEXT_HEADING)
				{
					title_heading = true;
					break;
				}
			}
		}
		iw3_check(t, title_heading, "the card names the task in the title font");
	}

	if (r_ops != NULL)
	{
		dd_arena scratch;
		dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
		iw3_task_panel_control ctrls[32];
		const size_t ctrl_count = r_ops->panel_controls((iw3_task_panel_control_slice){ctrls, 32}, &scratch);
		bool has_block = false, has_skip = false, has_auto = false, has_replace = false, no_choice = true;
		for (size_t i = 0; i < ctrl_count; ++i)
		{
			if (dd_string_eq(ctrls[i].kind, iw3_cs("choice")))
			{
				no_choice = false;
			}
			if (dd_string_eq(ctrls[i].label, iw3_cs("Block run")))
			{
				has_block = true;
			}
			if (dd_string_eq(ctrls[i].label, iw3_cs("Skip")))
			{
				has_skip = true;
			}
			if (dd_string_eq(ctrls[i].label, iw3_cs("Auto-rename")))
			{
				has_auto = ctrls[i].checked;
			}
			if (dd_string_eq(ctrls[i].label, iw3_cs("Replace")))
			{
				has_replace = true;
			}
		}
		iw3_check(
			t, has_block && has_skip && has_auto && !has_replace && no_choice,
			"a taken name is resolved by the Block run, Skip and Auto-rename radio buttons, Auto-rename chosen, and never Replace");

		iw3_task_plan_row_info rows[8];
		iw3_task_plan_counts counts = {0};
		const size_t rcount = r_ops->plan_rows(0, (iw3_task_plan_row_info_slice){rows, 8}, &counts, &scratch);
		iw3_check(t,
		          r_ops->can_run() && rcount >= 1 && dd_string_eq(rows[0].state, iw3_cs("ready")) &&
		              dd_string_eq(sys_path_file_name(rows[0].destination), iw3_cs("file-001 (2).txt")),
		          "Auto-rename gives a copy whose name is taken a free one");
		{
			uint32_t row_icon = 0;
			uint32_t row_color = 0;
			const bool styled = iw3_view_rename_test_row_style(1, &row_icon, &row_color);
			iw3_check(t, styled && row_icon == IW3_ICON_FORWARD && row_color == UINT32_C(0xFFD47800),
			          "the review shows each new name in the accent, after an arrow");
		}

		const bool skipped = r_ops->set_control(iw3_cs("Skip"), iw3_cs("true"));
		(void)iw3_async_drain(1000);
		(void)r_ops->plan_rows(0, (iw3_task_plan_row_info_slice){rows, 8}, &counts, &scratch);
		iw3_check(t, skipped && dd_string_eq(rows[0].state, iw3_cs("skipped")) && r_ops->can_run(),
		          "choosing Skip analyses again, skips the taken name and says so on the status bar");

		(void)r_ops->set_control(iw3_cs("Block run"), iw3_cs("true"));
		(void)iw3_async_drain(1000);
		(void)r_ops->plan_rows(0, (iw3_task_plan_row_info_slice){rows, 8}, &counts, &scratch);
		iw3_check(t, dd_string_eq(rows[0].state, iw3_cs("blocked")) && !r_ops->can_run(),
		          "choosing Block run blocks the run while a name is taken");

		const iw3_view_bars* bars = (iw3_view_rename_ops.bars != NULL) ? iw3_view_rename_ops.bars(NULL) : NULL;
		iw3_commands_update_state();
		iw3_check(t,
		          bars != NULL && bars->bottom_count == 3 && bars->bottom[0].command == IW3_CMD_TASK_ANALYZE &&
		              iw3_command_icon(IW3_CMD_TASK_ANALYZE) == IW3_ICON_REFRESH &&
		              dd_string_eq(iw3_command_text(IW3_CMD_TASK_ANALYZE), iw3_cs("Refresh")) &&
		              bars->bottom[2].command == IW3_CMD_TASK_RUN &&
		              iw3_command_icon(IW3_CMD_TASK_RUN) == IW3_ICON_PLAY &&
		              dd_string_eq(iw3_command_text(IW3_CMD_TASK_RUN), iw3_cs("Create copies")) &&
		              (iw3_command_flags(IW3_CMD_TASK_RUN) & UI_COMMAND_HIGHLIGHT) == 0,
		          "the status bar ends with Refresh, then the run command named for the copies it makes");

		dd_arena_free(&scratch);
	}
	(void)iw3_frame_close_task();

	(void)iw3_frame_open_task(IW3_VIEW_TYPE_CONVERT);
	const iw3_task_ops* c_ops = iw3_task_ops_for_view(IW3_VIEW_TYPE_CONVERT);
	iw3_check(t, c_ops != NULL && dd_string_eq(c_ops->title(), iw3_cs("Convert or Resize")),
	          "Convert's card and a single item's summary name what it does to that item");
	(void)iw3_frame_close_task();
	iw3_section(t, "Edit's tools and filmstrip");
	iw3_image* picture = iw3_image_create(DD_PIXEL_BGRA8, 48, 32);
	if (picture != NULL)
	{
		uint32_t* px = (uint32_t*)picture->pixels.pixels;
		for (size_t i = 0; i < 48u * 32u; ++i)
		{
			px[i] = 0xff3080c0u;
		}
	}
	const dd_string first_p = join_sub(root, "first.png", b1, sizeof b1);
	const dd_string second_p = join_sub(root, "second.png", b2, sizeof b2);
	const bool saved = picture != NULL &&
	                   iw3_save_image(picture, first_p, IW3_SAVE_PNG, NULL, false, NULL, NULL, NULL,
	                                  dd_slice_u8_make(NULL, 0)) &&
	                   iw3_save_image(picture, second_p, IW3_SAVE_PNG, NULL, false, NULL, NULL, NULL,
	                                  dd_slice_u8_make(NULL, 0));
	const dd_string edit_pair[2] = {first_p, second_p};
	iw3_edit_view_set_targets((dd_view_string){edit_pair, 2});
	iw3_edit_view_set_photo(first_p);
	{
		const iw3_view_ops* e_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_EDIT);
		ui_view* ev = e_ops != NULL && e_ops->view != NULL ? e_ops->view() : NULL;
		if (ev != NULL && host.ui_fx != NULL)
		{
			if (e_ops->activate != NULL)
			{
				e_ops->activate(iw3_view_state_instance(), (ld_size){1000, 700});
			}
			static const ui_slot fill_slot = {0, (uint16_t)UI_FILL, {0, 0, 0, 0}, 0, 0, 0};
			ui_window_set_slots(host.ui_fx->window.w, (ui_slot_list){&fill_slot, 1});
			const dd_status set_st = ui_window_set_view(host.ui_fx->window.w, 0, ev, e_ops->fn, NULL);
			const bool framed = iw3_ui_test_frame(&host.ui_fx->window);
			float row_y = 0.0f;
			bool symbol_only = set_st == DD_OK && framed;
			uint32_t row_idx = UINT32_MAX;
			for (uint32_t j = 0; j < ev->count; ++j)
			{
				if (ev->def[j].kind == UI_BUTTON && ev->def[j].icon == IW3_ICON_ROTATE_ANTICLOCKWISE &&
				    dd_string_eq(ev->def[j].text, iw3_cs("Rotate left")))
				{
					row_idx = j;
					break;
				}
			}
			if (row_idx == UINT32_MAX || row_idx + 8 > ev->count)
			{
				symbol_only = false;
			}
			for (uint32_t k = 0; k < 8 && symbol_only; ++k)
			{
				const ui_def* d = &ev->def[row_idx + k];
				const ui_control* ctrl = (const ui_control*)((const uint8_t*)ev + d->state);
				const bool is_symbol = d->style == UI_BUTTON_ICON || (d->style == UI_BUTTON_TOGGLE && d->text.len == 0);
				if (d->kind != UI_BUTTON || !is_symbol || ctrl->bounds.width <= 0.0f || ctrl->bounds.height <= 0.0f)
				{
					symbol_only = false;
					break;
				}
				if (k == 0)
				{
					row_y = ctrl->bounds.y;
				}
				else if (ctrl->bounds.y != row_y)
				{
					symbol_only = false;
				}
			}
			iw3_check(
				t, symbol_only,
				"the straighten tools, crop and corners among them, are one row of symbols named only in their bubbles");
			iw3_check(t, iw3_edit_view_test_strip_placeholders() == 2,
			          "the filmstrip names each photo under its tile, a placeholder standing in for its picture");
			(void)ui_window_set_view(host.ui_fx->window.w, 0, NULL, NULL, NULL);
		}
	}
	(void)iw3_async_drain(1000);
	iw3_check(t, saved && iw3_edit_view_is_photo(),
	          "Edit opens with its card, and Straighten and Colour are titled with their symbols");
	iw3_edit_view_reset();
	iw3_image_release(picture);

	iw3_main_window_access_fini(&host);
	iw3_async_set_mode(prev_mode);
	(void)remove_dir_all(root, NULL);
}

/* ---- test_path_shortening ------------------------------------------------------------------------------------ */

static int32_t measure_10px(void* ctx, dd_string text)
{
	(void)ctx;
	size_t units = 0;
	for (size_t i = 0; i < text.len; ++i)
	{
		const uint8_t b = text.p[i];
		if ((b & 0xC0u) != 0x80u)
		{
			units += (b >= 0xF0u) ? 2u : 1u;
		}
	}
	return (int32_t)units * 10;
}

void iw3_test_path_shortening(dd_test* t)
{
	iw3_section(t, "ui::path_ellipsis");
	const dd_string long_path = iw3_cs("C:\\Users\\zac\\Pictures\\Holiday\\IMG_0001.jpg");
	uint8_t out[IW3_PATH_CAP];
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(long_path, 420, measure_10px, NULL, dd_slice_of(out, sizeof out)),
	                       long_path),
	          "a path that fits is drawn whole");
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(long_path, 300, measure_10px, NULL, dd_slice_of(out, sizeof out)),
	                       iw3_cs("C:\\Users\\zac\\P...\\IMG_0001.jpg")),
	          "a long path loses the end of its folders rather than its file name");

	const dd_string kept = iw3_cs("...\\IMG_0001.jpg");
	bool names_kept = true;
	for (int32_t width = measure_10px(NULL, kept); width < measure_10px(NULL, long_path); width += 10)
	{
		const dd_string shown = iw3_path_ellipsis(long_path, width, measure_10px, NULL, dd_slice_of(out, sizeof out));
		names_kept = names_kept && txt_str_ends(shown, kept) && measure_10px(NULL, shown) <= width &&
		             shown.len >= kept.len && txt_str_starts(long_path, dd_string_make(shown.p, shown.len - kept.len));
	}
	iw3_check(t, names_kept,
	          "at every width that can hold it the whole file name stays, behind as much of the folder as fits");
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(long_path, 150, measure_10px, NULL, dd_slice_of(out, sizeof out)),
	                       iw3_cs("IMG_0001.jpg")),
	          "a file name with no room for the ellipsis before it is shown alone");
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(long_path, 100, measure_10px, NULL, dd_slice_of(out, sizeof out)),
	                       iw3_cs("IMG_000...")),
	          "a file name wider than its cell is shortened at its end");
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(iw3_cs("Holiday photo.jpg"), 100, measure_10px, NULL,
	                                         dd_slice_of(out, sizeof out)),
	                       iw3_cs("Holiday...")),
	          "text without a folder is shortened at its end");
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(iw3_cs("C:\\Photos\\Converted\\"), 160, measure_10px, NULL,
	                                         dd_slice_of(out, sizeof out)),
	                       iw3_cs("C:...\\Converted\\")),
	          "a trailing separator still keeps the last folder name");
	iw3_check(t,
	          dd_string_eq(iw3_path_ellipsis(iw3_cs("C:\\\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\\a.jpg"), 130,
	                                         measure_10px, NULL, dd_slice_of(out, sizeof out)),
	                       iw3_cs("C:\\...\\a.jpg")),
	          "shortening never separates the halves of a UTF-8/surrogate sequence");

	const dd_string long_folder = iw3_cs("C:\\Users\\zac\\Pictures\\Holiday\\2025\\Summer\\Converted for the web");
	const dd_string short_folder = iw3_path_ellipsis(long_folder, 300, measure_10px, NULL,
	                                                 dd_slice_of(out, sizeof out));
	iw3_check(t, short_folder.len < long_folder.len && txt_str_ends(short_folder, iw3_cs("Converted for the web")),
	          "a long folder path keeps the chosen folder's own name in view");

	iw3_section(t, "Convert review keeps file names visible");
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_main_window_access host;
	(void)iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS);
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_folder_item items[2];
	memset(items, 0, sizeof items);
	items[0].path = iw3_intern(
		iw3_cs("iw30-review-paths/a folder whose name is far too long for the Source column/first photo.jpg"));
	items[0].kind = IW3_ITEM_IMAGE;
	items[1].path = iw3_intern(
		iw3_cs("iw30-review-paths/a folder whose name is far too long for the Source column/second photo.jpg"));
	items[1].kind = IW3_ITEM_IMAGE;
	set_test_listing_items(vs, items, 2);
	iw3_view_items_select_all(vs);

	iw3_view_batch_set_initial_destination(
		iw3_cs("iw30-review-paths/a destination folder far too long for its column"));
	(void)iw3_frame_open_task(IW3_VIEW_TYPE_CONVERT);
	iw3_view_batch_analyze();
	(void)iw3_async_drain(1000);

	const iw3_task_ops* c_ops = iw3_task_ops_for_view(IW3_VIEW_TYPE_CONVERT);
	if (c_ops != NULL)
	{
		const iw3_view_ops* cv_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_CONVERT);
		const ui_view* cv = cv_ops != NULL && cv_ops->view != NULL ? cv_ops->view() : NULL;
		bool has_ro_dest = false;
		bool has_rw_edit = false;
		if (cv != NULL && cv->def != NULL)
		{
			for (uint32_t i = 0; i < cv->count; ++i)
			{
				if (cv->def[i].kind == UI_EDIT)
				{
					if ((cv->def[i].flags & UI_READ_ONLY) != 0)
					{
						has_ro_dest = true;
					}
					else
					{
						has_rw_edit = true;
					}
				}
			}
		}
		iw3_check(t, has_ro_dest && has_rw_edit,
		          "a folder field, which only Browse... changes, is drawn read-only unlike an editable field");

		dd_arena scratch;
		dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
		iw3_task_plan_row_info rows[4];
		iw3_task_plan_counts counts = {0};
		const size_t rcount = c_ops->plan_rows(0, (iw3_task_plan_row_info_slice){rows, 4}, &counts, &scratch);
		iw3_check(t, !c_ops->busy() && rcount == 2, "the review lists one row for each selected photo");
		char tbuf[IW3_PATH_CAP];
		iw3_check(t, rcount == 2 && txt_str_starts(shortened_tail(rows[0].source, tbuf, sizeof tbuf), iw3_cs("...")),
		          "Source and Destination cells too narrow for their paths still show each whole file name");
		uint8_t cbuf[IW3_PATH_CAP];
		const dd_string short_chg = rcount == 2 && rows[0].change.len > 0
		                                ? iw3_path_ellipsis(rows[0].change, 80, measure_10px, NULL,
		                                                    dd_slice_of(cbuf, sizeof cbuf))
		                                : iw3_string_empty();
		iw3_check(t, rcount == 2 && rows[0].change.len > 0 && txt_str_ends(short_chg, iw3_cs("...")),
		          "the Changes column, which holds no path, keeps its end ellipsis");
		dd_arena_free(&scratch);
	}
	(void)iw3_frame_close_task();
	iw3_main_window_access_fini(&host);
	iw3_async_set_mode(prev_mode);
}

/* ---- test_text_input ----------------------------------------------------------------------------------------- */

typedef struct test_edit_view_block
{
	ui_view view;
	ui_edit_state edit;
	char buf[128];
	char undo[128];
	int32_t changes;
	int32_t accepted;
	int32_t escaped;
	int32_t tab_forwards;
	int32_t tab_backwards;
	char last_text[128];
} test_edit_view_block;

static const ui_def test_edit_view_defs[] = {
	{.kind = UI_COLUMN, .children = 1},
	{.kind = UI_EDIT,
     .id = 1,
     .state = offsetof(test_edit_view_block, edit),
     .buffer = offsetof(test_edit_view_block, buf),
     .capacity = sizeof(((test_edit_view_block*)0)->buf),
     .extra = offsetof(test_edit_view_block, undo),
     .extra_capacity = sizeof(((test_edit_view_block*)0)->undo),
     .text = DD_STR("Name")},
};

static uint32_t test_edit_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;
	test_edit_view_block* b = (test_edit_view_block*)view;
	if (e->type == UI_EV_CHANGE && e->id == 1)
	{
		b->changes += 1;
		(void)iw3_text_copy(dd_slice_of((uint8_t*)b->last_text, sizeof b->last_text), e->in.text);
		return UI_DONE;
	}
	if (e->type == UI_EV_COMMIT && e->id == 1)
	{
		b->accepted += 1;
		return UI_DONE;
	}
	if (e->type == UI_EV_CANCEL && e->id == 1)
	{
		b->escaped += 1;
		return UI_DONE;
	}
	if (e->type == UI_EV_KEY && e->in.input.kind == UI_IN_KEY_DOWN && e->in.input.key == UI_KEY_TAB)
	{
		if ((e->in.input.mods & UI_MOD_SHIFT) != 0)
		{
			b->tab_backwards += 1;
		}
		else
		{
			b->tab_forwards += 1;
		}
		return UI_DONE;
	}
	return UI_DEFAULT;
}

void iw3_test_text_input(dd_test* t)
{
	iw3_section(t, "Drawn text field");
	test_edit_view_block b;
	memset(&b, 0, sizeof b);
	b.view.def = test_edit_view_defs;
	b.view.count = sizeof test_edit_view_defs / sizeof test_edit_view_defs[0];
	b.view.size = sizeof b;
	(void)iw3_text_copy(dd_slice_of((uint8_t*)b.buf, sizeof b.buf), iw3_cs("photo"));

	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){400, 120}, 1.0f);
	if (fx == NULL)
	{
		iw3_check(t, false, "text input test fixture");
		return;
	}
	static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(fx->window.w, (ui_slot_list){slots, 1});
	(void)ui_window_set_view(fx->window.w, 1, &b.view, test_edit_view_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);

	iw3_check(t, dd_string_eq(iw3_cs(b.buf), iw3_cs("photo")), "a text field starts with the text it is given");

	ui_set_text(&b.view, 1, iw3_cs("name"));
	iw3_check(t, dd_string_eq(iw3_cs(b.buf), iw3_cs("name")) && b.changes == 0,
	          "text the owner sets is its own, not a change to report");

	ui_focus(&b.view, 1);
	(void)iw3_ui_test_frame(&fx->window);
	dd_pack pack;
	const ui_snapshot* snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* edit_node = snap_find_name(snap, "Name");
	const uint32_t view_idx = edit_node != NULL ? edit_node->view : 0;
	iw3_check(t, edit_node != NULL && (edit_node->state & UI_STATE_FOCUSED) != 0,
	          "a text field takes the keyboard for typing");
	free_snapshot(snap, &pack);

	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_END});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .text = iw3_cs("s")});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_BACKSPACE});
	iw3_check(t, b.changes == 2 && dd_string_eq(iw3_cs(b.buf), iw3_cs("name")),
	          "typing and Backspace report each change");

	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_ENTER});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_ESCAPE});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB});
	ui_window_input(fx->window.w,
	                &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB, .mods = UI_MOD_SHIFT});
	iw3_check(t, b.accepted == 1 && b.escaped == 1 && ui_window_focus(fx->window.w) == &b.view,
	          "Return, Escape, Tab and Shift-Tab go to the field's owner, which keeps the keyboard");

	const ui_action set_act = {.kind = UI_DO_SET_TEXT,
	                           .via = UI_VIA_TEST,
	                           .view = view_idx,
	                           .id = 1,
	                           .text = iw3_cs("names")};
	(void)ui_window_act(fx->window.w, &set_act);
	iw3_check(t, b.changes >= 3 && b.accepted >= 2 && dd_string_eq(iw3_cs(b.buf), iw3_cs("names")),
	          "typing and commit report changes to the field's owner");

	ui_show(&b.view, 1, false);
	(void)iw3_ui_test_frame(&fx->window);
	snap = take_snapshot(fx->window.w, &pack);
	edit_node = snap_find_name(snap, "Name");
	iw3_check(t, edit_node == NULL || (edit_node->state & UI_STATE_FOCUSED) == 0,
	          "a hidden text field lets go of the keyboard");
	free_snapshot(snap, &pack);

	ui_show(&b.view, 1, true);
	ui_focus(&b.view, 1);
	(void)iw3_ui_test_frame(&fx->window);
	const int32_t accepted_before = b.accepted;
	const int32_t changes_before = b.changes;
	(void)ui_window_set_view(fx->window.w, 1, NULL, NULL, NULL);
	iw3_check(t, ui_window_focus(fx->window.w) == NULL,
	          "destroying a text field clears focus and unregisters its control");
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_ENTER});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_TEXT, .via = UI_VIA_KEY, .text = iw3_cs("x")});
	iw3_check(t, b.accepted == accepted_before && b.changes == changes_before,
	          "a text field's callbacks cannot reach its owner once it has gone");

	iw3_ui_test_end(fx);
}

/* ---- test_control_panel -------------------------------------------------------------------------------------- */

typedef struct test_panel_block
{
	ui_view view;
	ui_label_state lbl;
	char lbl_buf[128];
	ui_radio_state r1;
	ui_radio_state r4;
	ui_slider_state s3;
	ui_dropdown_state c5;
	ui_check_state k6;
	ui_button_state b7;
	int32_t changes;
	bool rebuilt;
} test_panel_block;

static const ui_def test_panel_defs[] = {
	{.kind = UI_COLUMN, .children = 7},
	{.kind = UI_LABEL,
     .id = 10,
     .flags = UI_WRAP,
     .state = offsetof(test_panel_block, lbl),
     .buffer = offsetof(test_panel_block, lbl_buf),
     .capacity = sizeof(((test_panel_block*)0)->lbl_buf)},
	{.kind = UI_RADIO, .children = 2, .id = 1, .state = offsetof(test_panel_block, r1)},
	{.kind = UI_LABEL, .id = 101, .text = DD_STR("First")},
	{.kind = UI_LABEL, .id = 102, .text = DD_STR("Second")},
	{.kind = UI_RADIO, .children = 1, .id = 4, .state = offsetof(test_panel_block, r4)},
	{.kind = UI_LABEL, .id = 104, .text = DD_STR("Other group")},
	{.kind = UI_SLIDER,
     .id = 3,
     .state = offsetof(test_panel_block, s3),
     .text = DD_STR("Quality"),
     .min = 0.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_DROPDOWN, .children = 3, .id = 5, .state = offsetof(test_panel_block, c5), .text = DD_STR("Choice")},
	{.kind = UI_LABEL, .id = 105, .text = DD_STR("First")},
	{.kind = UI_LABEL, .id = 106, .text = DD_STR("Second")},
	{.kind = UI_LABEL, .id = 107, .text = DD_STR("Third")},
	{.kind = UI_CHECK, .id = 6, .state = offsetof(test_panel_block, k6), .text = DD_STR("Rebuild")},
	{.kind = UI_BUTTON, .id = 7, .state = offsetof(test_panel_block, b7), .text = DD_STR("Replaced")},
};

static uint32_t test_panel_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;
	test_panel_block* b = (test_panel_block*)view;
	if (e->type == UI_EV_CHANGE || e->type == UI_EV_TOGGLE || e->type == UI_EV_SELECT)
	{
		b->changes += 1;
		if (e->id == 6)
		{
			b->rebuilt = true;
			ui_show(view, 7, true);
		}
		return UI_DONE;
	}
	return UI_DEFAULT;
}

static const ui_snapshot_node* snap_find_ctrl(const ui_snapshot* s, uint32_t id)
{
	if (s == NULL)
	{
		return NULL;
	}
	const ui_snapshot_node_list nl = ui_snapshot_nodes(s);
	for (size_t i = 0; i < nl.len; ++i)
	{
		if (nl.p[i].id == id)
		{
			return &nl.p[i];
		}
	}
	return NULL;
}

void iw3_test_control_panel(dd_test* t)
{
	iw3_section(t, "ui::ControlPanel");
	test_panel_block b;
	memset(&b, 0, sizeof b);
	b.view.def = test_panel_defs;
	b.view.count = sizeof test_panel_defs / sizeof test_panel_defs[0];
	b.view.size = sizeof b;
	b.r1.value = 101;
	b.r4.value = 104;
	b.s3.value = 50.0;
	(void)iw3_text_copy(dd_slice_of((uint8_t*)b.lbl_buf, sizeof b.lbl_buf),
	                    iw3_cs("Folders:\nC:\\A \xe2\x86\x92 Remote\\A\nC:\\B \xe2\x86\x92 Remote\\B"));

	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){400, 400}, 1.0f);
	if (fx == NULL)
	{
		iw3_check(t, false, "control panel test fixture");
		return;
	}
	static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(fx->window.w, (ui_slot_list){slots, 1});
	(void)ui_window_set_view(fx->window.w, 1, &b.view, test_panel_fn, NULL);
	ui_show(&b.view, 7, false);
	(void)iw3_ui_test_frame(&fx->window);

	dd_pack pack;
	const ui_snapshot* snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* n2 = snap_find_name(snap, "Quality");
	const uint32_t vidx = n2 != NULL ? n2->view : 0;
	free_snapshot(snap, &pack);

	const ui_action sel_r2 = {.kind = UI_DO_SELECT, .via = UI_VIA_TEST, .view = vidx, .id = 1, .number = 102.0};
	(void)ui_window_act(fx->window.w, &sel_r2);
	iw3_check(t, b.r1.value == 102, "choosing a radio clears the others in its group");
	iw3_check(t, b.r4.value == 104, "another radio group is left alone");

	const ui_action set_high = {.kind = UI_DO_SET_VALUE, .via = UI_VIA_TEST, .view = vidx, .id = 3, .number = 500.0};
	(void)ui_window_act(fx->window.w, &set_high);
	iw3_check(t, b.s3.value == 100.0, "a slider value is clamped to its range");

	const ui_action set_low = {.kind = UI_DO_SET_VALUE, .via = UI_VIA_TEST, .view = vidx, .id = 3, .number = -20.0};
	(void)ui_window_act(fx->window.w, &set_low);
	iw3_check(t, b.s3.value == 0.0, "a slider value is clamped at the minimum");

	ui_enable(&b.view, 3, false);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, ui_window_act(fx->window.w, &set_high) == DD_ACCESS_DENIED, "a control can be disabled");
	iw3_check(t,
	          ui_window_act(fx->window.w,
	                        &(ui_action){.kind = UI_DO_PRESS, .via = UI_VIA_TEST, .view = vidx, .id = 99}) ==
	              DD_NOT_FOUND,
	          "an unknown control id finds nothing");
	ui_enable(&b.view, 3, true);

	/* Label line breaks and narrow word wrapping */
	(void)iw3_ui_test_frame(&fx->window);
	const float wide_lbl_h = b.lbl.control.bounds.height;
	iw3_check(t, wide_lbl_h >= 30.0f, "a label starts a new line at every explicit line break");
	ui_window_resize(fx->window.w, (ld_size){80, 400}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	const float narrow_lbl_h = b.lbl.control.bounds.height;
	iw3_check(t, narrow_lbl_h > wide_lbl_h, "each explicit line still wraps at word boundaries when narrow");
	ui_window_resize(fx->window.w, (ld_size){400, 400}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);

	/* Pointer hit-testing on radio & slider */
	snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* r1_node = snap_find_name(snap, "First");
	const ui_snapshot_node* s3_node = snap_find_name(snap, "Quality");
	const ld_point r1_pt = r1_node != NULL ? (ld_point){r1_node->x + 10, r1_node->y + r1_node->height / 2}
	                                       : (ld_point){20, 80};
	const ld_rect s3_rect = s3_node != NULL ? (ld_rect){s3_node->x, s3_node->y, s3_node->x + s3_node->width,
	                                                    s3_node->y + s3_node->height}
	                                        : (ld_rect){0, 120, 380, 144};
	free_snapshot(snap, &pack);

	b.changes = 0;
	const bool handled_click = ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                                     .via = UI_VIA_POINTER,
	                                                                     .button = UI_POINTER_LEFT,
	                                                                     .clicks = 1,
	                                                                     .at = {(float)r1_pt.x, (float)r1_pt.y}});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {(float)r1_pt.x, (float)r1_pt.y}});
	iw3_check(t, handled_click, "a click inside a control is handled");
	iw3_check(t, b.r1.value == 101 && b.changes == 1, "clicking a radio selects it and reports one change");

	b.changes = 0;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .clicks = 1,
	                                                .at = {(float)r1_pt.x, (float)r1_pt.y}});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {(float)r1_pt.x, (float)r1_pt.y}});
	iw3_check(t, b.changes == 0, "clicking the radio that is already on reports no change");

	const bool outside_handled = ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                                       .via = UI_VIA_POINTER,
	                                                                       .button = UI_POINTER_LEFT,
	                                                                       .clicks = 1,
	                                                                       .at = {395.0f, 395.0f}});
	iw3_check(t, !outside_handled, "a click outside every control is not handled");

	const ld_point s3_right = {s3_rect.right - 8, (s3_rect.top + s3_rect.bottom) / 2};
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .clicks = 1,
	                                                .at = {(float)s3_right.x, (float)s3_right.y}});
	iw3_check(t, b.s3.value > 80.0 && b.s3.dragging != 0,
	          "pressing near the right of a slider sets a high value and starts a drag");
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {(float)s3_right.x, (float)s3_right.y}});
	iw3_check(t, b.s3.dragging == 0, "releasing the mouse ends the drag");

	/* Keyboard focus, Tab traversal, slider keys, radio keys */
	ui_focus(&b.view, 6);
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB});
	(void)iw3_ui_test_frame(&fx->window);
	snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* f1 = snap_find_ctrl(snap, 1);
	iw3_check(t, f1 != NULL && (f1->state & UI_STATE_FOCUSED) != 0,
	          "Tab focus begins with the first interactive control");
	free_snapshot(snap, &pack);

	ui_enable(&b.view, 4, false);
	(void)iw3_ui_test_frame(&fx->window);
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB});
	(void)iw3_ui_test_frame(&fx->window);
	snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* f3 = snap_find_ctrl(snap, 3);
	iw3_check(t, f3 != NULL && (f3->state & UI_STATE_FOCUSED) != 0, "Tab focus skips disabled controls");
	free_snapshot(snap, &pack);
	ui_enable(&b.view, 4, true);
	ui_focus(&b.view, 3);

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_HOME});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_RIGHT});
	iw3_check(t, b.s3.value == 1.0, "a focused slider supports Home and precise arrow-key adjustment");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_END});
	const bool consumed_bound = ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN,
	                                                                      .via = UI_VIA_KEY,
	                                                                      .key = UI_KEY_RIGHT});
	iw3_check(t, consumed_bound && b.s3.value == 100.0,
	          "a slider consumes arrow keys at its bound instead of scrolling the review");

	ui_focus(&b.view, 1);
	b.changes = 0;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_SPACE});
	iw3_check(t, b.changes == 0, "Space on the selected radio does not spuriously reanalyze");

	b.changes = 0;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_DOWN});
	iw3_check(t, b.r1.value == 102 && b.changes == 1,
	          "keyboard activation selects a radio exclusively and notifies once");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_LEFT});
	iw3_check(t, b.r1.value == 101 && b.r4.value == 104, "radio arrow navigation stays inside its exclusive group");

	const ui_action sel_choice = {.kind = UI_DO_SELECT, .via = UI_VIA_TEST, .view = vidx, .id = 5, .number = 107.0};
	(void)ui_window_act(fx->window.w, &sel_choice);
	iw3_check(t, b.c5.value == 107, "choices can be selected without opening a mouse popup");

	ui_focus(&b.view, 5);
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_UP});
	iw3_check(t, b.c5.value == 106, "Up selects the preceding choice in display order");

	ui_focus(&b.view, 6);
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB});
	(void)iw3_ui_test_frame(&fx->window);
	snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* f_first = snap_find_ctrl(snap, 1);
	iw3_check(t, f_first != NULL && (f_first->state & UI_STATE_FOCUSED) != 0,
	          "Tab past the final control releases focus to the review surface");
	free_snapshot(snap, &pack);

	ui_focus(&b.view, 0);
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN,
	                                                .via = UI_VIA_KEY,
	                                                .key = UI_KEY_TAB,
	                                                .mods = UI_MOD_SHIFT});
	(void)iw3_ui_test_frame(&fx->window);
	snap = take_snapshot(fx->window.w, &pack);
	const ui_snapshot_node* f_last = snap_find_ctrl(snap, 6);
	iw3_check(t, f_last != NULL && (f_last->state & UI_STATE_FOCUSED) != 0,
	          "Shift-Tab enters the controls at their last interactive row");
	free_snapshot(snap, &pack);

	/* Running task / disabling cancels drag and blocks changes */
	const ld_point s3_mid = {(s3_rect.left + s3_rect.right) / 2, (s3_rect.top + s3_rect.bottom) / 2};
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .clicks = 1,
	                                                .at = {(float)s3_mid.x, (float)s3_mid.y}});
	ui_enable(&b.view, 1, false);
	ui_enable(&b.view, 3, false);
	b.changes = 0;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .clicks = 1,
	                                                .at = {(float)r1_pt.x, (float)r1_pt.y}});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_RIGHT});
	iw3_check(t, b.s3.dragging == 0 && b.changes == 0,
	          "a running task disables keyboard and mouse changes and ends an active slider drag");
	ui_enable(&b.view, 1, true);
	ui_enable(&b.view, 3, true);

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .clicks = 1,
	                                                .at = {(float)s3_mid.x, (float)s3_mid.y}});
	ui_enable(&b.view, 3, false);
	iw3_check(t, b.s3.dragging == 0, "disabling the dragged control cancels its mouse state");
	ui_enable(&b.view, 3, true);

	const ui_action wide_act = {.kind = UI_DO_SET_VALUE,
	                            .via = UI_VIA_TEST,
	                            .view = vidx,
	                            .id = 3,
	                            .number = 2000000000.0};
	(void)ui_window_act(fx->window.w, &wide_act);
	iw3_check(t, b.s3.value == 100.0, "wide slider ranges do not overflow during pointer-value conversion");

	b.changes = 0;
	const ui_action toggle_k6 = {.kind = UI_DO_TOGGLE, .via = UI_VIA_TEST, .view = vidx, .id = 6, .number = 1.0};
	(void)ui_window_act(fx->window.w, &toggle_k6);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(
		t, b.changes >= 1 && b.rebuilt,
		"a change callback can rebuild the panel without destroying the executing callback or keeping stale focus");

	iw3_ui_test_end(fx);
}

/* ---- test_embedded_help -------------------------------------------------------------------------------------- */

static bool dir_has_tmp_recursive(dd_string folder)
{
	sys_dir_iter it;
	if (sys_dir_open(folder, &it, NULL) != DD_OK)
	{
		return false;
	}
	bool found = false;
	sys_dir_entry entries[16];
	uint8_t names[4096];
	size_t count = 0;
	while (!found &&
	       sys_dir_next(&it, (sys_dir_entries){entries, 16}, dd_slice_of(names, sizeof names), &count, NULL) == DD_OK &&
	       count > 0)
	{
		for (size_t i = 0; i < count; ++i)
		{
			char sub_buf[IW3_PATH_CAP];
			const int n = snprintf(sub_buf, sizeof sub_buf, "%.*s/%.*s", (int)folder.len, (const char*)folder.p,
			                       (int)entries[i].name.len, (const char*)entries[i].name.p);
			if (n <= 0 || (size_t)n >= sizeof sub_buf)
			{
				continue;
			}
			const dd_string sub = dd_string_make((const uint8_t*)sub_buf, (size_t)n);
			if (dd_string_eq(sys_path_extension(entries[i].name), iw3_cs(".tmp")))
			{
				found = true;
				break;
			}
			if (entries[i].info.kind == SYS_KIND_DIRECTORY && dir_has_tmp_recursive(sub))
			{
				found = true;
				break;
			}
		}
	}
	sys_dir_close(&it);
	return found;
}

void iw3_test_embedded_help(dd_test* t)
{
	iw3_section(t, "Embedded help pages are written out for the browser");
	uint8_t base_buf[256];
	const dd_string base = iw3_test_fixture_folder("iw30-help-tests", dd_slice_of(base_buf, sizeof base_buf));
	if (base.len == 0 || sys_dir_create(base, NULL) != DD_OK)
	{
		iw3_check(t, false, "the help fixture folder can be created");
		return;
	}

	uint8_t page_buf[256];
	dd_string page = iw3_string_empty();
	const dd_status st = iw3_help_prepare_pages_in(base, dd_slice_of(page_buf, sizeof page_buf), &page, NULL);
	char img_buf[256];
	const dd_string images_dir = join_sub(sys_path_folder(page), "images", img_buf, sizeof img_buf);
	iw3_check(t,
	          st == DD_OK && page.len != 0 && dd_string_eq(sys_path_file_name(page), iw3_cs("iw30.html")) &&
	              path_is_regular(page) && path_is_dir(images_dir),
	          "the executable carries the help pages and writes them out, with their pictures");
	if (page.len != 0)
	{
		const int64_t written = path_mtime(page);
		uint8_t page2_buf[256];
		dd_string page2 = iw3_string_empty();
		const dd_status st2 = iw3_help_prepare_pages_in(base, dd_slice_of(page2_buf, sizeof page2_buf), &page2, NULL);
		iw3_check(t, st2 == DD_OK && dd_string_eq(page2, page) && path_mtime(page) == written,
		          "an identical copy is reused rather than rewritten");

		const uint64_t size = path_file_size(page);
		(void)write_cstr_file(page, "tampered");
		const dd_status st3 = iw3_help_prepare_pages_in(base, dd_slice_of(page2_buf, sizeof page2_buf), &page2, NULL);
		iw3_check(t, st3 == DD_OK && dd_string_eq(page2, page) && path_file_size(page) == size,
		          "a page whose bytes differ is replaced");

		iw3_check(t, !dir_has_tmp_recursive(sys_path_folder(page)), "preparing help leaves no temporary files behind");
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, t->alloc, 4096);
	sys_transfer_result result = {0};
	const dd_status removed = sys_delete_items((dd_view_string){&base, 1}, SYS_DELETE_PERMANENT, NULL, &scratch,
	                                           &result, NULL);
	dd_arena_free(&scratch);
	iw3_check(t, removed == DD_OK && !result.cancelled, "the help fixture tree is removed");
	sys_path_state state = {0};
	iw3_check(t, sys_path_state_get(base, &state, NULL) == DD_OK && state.presence == SYS_PRESENCE_NOT_FOUND,
	          "the help fixture directory is gone");
}

/* ---- test_temp_base_scope ------------------------------------------------------------------------------------ */

void iw3_test_temp_base_scope(dd_test* t)
{
	uint8_t prev_copy_buf[256];
	const dd_string previous = iw3_text_copy(dd_slice_of(prev_copy_buf, sizeof prev_copy_buf),
	                                         iw3_test_temp_base_active());
	uint8_t alt_buf[256];
	const dd_string alternate = iw3_test_fixture_folder("iw30-temp-base", dd_slice_of(alt_buf, sizeof alt_buf));
	const bool created = alternate.len != 0 && sys_dir_create(alternate, NULL) == DD_OK;
	iw3_check(t, created, "TempBaseScope test reserves a scratch base folder");
	if (!created)
	{
		return;
	}

	uint8_t saved_buf[256];
	dd_string saved = iw3_string_empty();
	iw3_test_temp_base_begin(alternate, dd_slice_of(saved_buf, sizeof saved_buf), &saved);
	uint8_t fx_buf[256];
	const dd_string scoped = iw3_test_fixture_folder("scoped", dd_slice_of(fx_buf, sizeof fx_buf));
	const bool redirected = iw3_path_equal(iw3_test_temp_base_active(), alternate) && scoped.len != 0;
	iw3_check(t, redirected, "TempBaseScope redirects temp_files inside its scope");
	iw3_test_temp_base_end(saved);

	iw3_check(t, iw3_path_equal(iw3_test_temp_base_active(), previous),
	          "TempBaseScope restores the tracked base on scope exit");

	uint8_t run_buf[256];
	const dd_string run = iw3_test_run_folder(dd_slice_of(run_buf, sizeof run_buf));
	iw3_check(t, run.len != 0, "temp_files uses the restored previous base after TempBaseScope exits");

	(void)remove_dir_all(alternate, NULL);
}

/* ---- Zoom test helpers --------------------------------------------------------------------------------------- */

/* A 1600 by 1000 photo read from a scratch folder and selected in Items, bound to the headless window; the texture
   table the views draw from; and, once opened, the other screen's window. */
typedef struct zoom_rig
{
	dd_test* t;
	iw3_main_window_access mw;
	bool mw_init;
	bool bound;
	iw3_view_state* vs;
	const iw3_view_ops* ops;
	draw_textures* textures;
	iw3_ui_test_fixture* other;
	iw3_async_mode kept_mode;
	iw3_zoom_navigator_mode kept_navigator;
	uint8_t root_buf[256];
	char photo_buf[256];
	dd_string root;
	dd_string photo;
	double clock;
} zoom_rig;

static void zoom_send(iw3_ui_test_window* tw, ui_input in)
{
	(void)ui_window_input(tw->w, &in);
}

/* The left button pressed at at, a second after the last press, and the frame that shows what the press did. */
static void zoom_press(zoom_rig* r, iw3_ui_test_window* tw, ld_pointf at)
{
	r->clock += 1.0;
	zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = at, .time = r->clock});
	zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_DOWN,
	                         .via = UI_VIA_POINTER,
	                         .button = UI_POINTER_LEFT,
	                         .clicks = 1,
	                         .at = at,
	                         .time = r->clock});
	(void)iw3_ui_test_frame(tw);
}

static void zoom_release(zoom_rig* r, iw3_ui_test_window* tw, ld_pointf at, double after)
{
	zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_UP,
	                         .via = UI_VIA_POINTER,
	                         .button = UI_POINTER_LEFT,
	                         .at = at,
	                         .time = r->clock + after});
}

/* One notch of the wheel up - away from the user - at at. */
static void zoom_wheel(zoom_rig* r, iw3_ui_test_window* tw, ld_pointf at)
{
	r->clock += 1.0;
	zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = at, .time = r->clock});
	zoom_send(tw, (ui_input){.kind = UI_IN_WHEEL,
	                         .via = UI_VIA_POINTER,
	                         .at = at,
	                         .delta = {0.0f, -48.0f},
	                         .time = r->clock});
}

static ld_pointf zoom_centre_of(ld_rectf r)
{
	return (ld_pointf){r.x + r.width / 2.0f, r.y + r.height / 2.0f};
}

static bool zoom_fills(ld_rectf r, float width, float height)
{
	return fabsf(r.x) <= 1.0f && fabsf(r.y) <= 1.0f && fabsf(r.width - width) <= 1.0f &&
	       fabsf(r.height - height) <= 1.0f;
}

static bool zoom_rect_empty(ld_rectf r)
{
	return r.width <= 0.0f || r.height <= 0.0f;
}

/* The point across and down of the way over part, a part of the navigator in the dips of the viewer at viewer. */
static ld_pointf zoom_nav_point(ld_rectf viewer, ld_rectf part, float across, float down)
{
	return (ld_pointf){viewer.x + part.x + part.width * across, viewer.y + part.y + part.height * down};
}

enum
{
	ZOOM_PHOTO_WIDTH = 1600,
	ZOOM_PHOTO_HEIGHT = 1000,
	ZOOM_OTHER_WIDTH = 1280,
	ZOOM_OTHER_HEIGHT = 720
};

static bool zoom_write_photo(dd_string path)
{
	iw3_image* img = iw3_image_create(DD_PIXEL_BGRA8, ZOOM_PHOTO_WIDTH, ZOOM_PHOTO_HEIGHT);
	if (img == NULL)
	{
		return false;
	}
	for (int32_t y = 0; y < ZOOM_PHOTO_HEIGHT; ++y)
	{
		uint32_t* row = (uint32_t*)(img->pixels.pixels + (ptrdiff_t)y * img->pixels.stride);
		for (int32_t x = 0; x < ZOOM_PHOTO_WIDTH; ++x)
		{
			row[x] = 0xff000040u | ((uint32_t)(x * 255 / (ZOOM_PHOTO_WIDTH - 1)) << 16) |
			         ((uint32_t)(y * 255 / (ZOOM_PHOTO_HEIGHT - 1)) << 8);
		}
	}
	const bool saved = iw3_save_image(img, path, IW3_SAVE_PNG, NULL, false, NULL, NULL, NULL,
	                                  dd_slice_u8_make(NULL, 0));
	iw3_image_release(img);
	return saved;
}

/* What the app does once a zoom has moved: a layout gives the viewers their bounds, the views hear that the media
   changed, and another layout shows what they made of it. */
static void zoom_settle(zoom_rig* r)
{
	iw3_ui_test_window* win = &r->mw.ui_fx->window;
	(void)iw3_ui_test_frame(win);
	r->ops->update_media_elements(r->vs);
	(void)iw3_ui_test_frame(win);
	if (r->other != NULL)
	{
		(void)iw3_ui_test_frame(&r->other->window);
		iw3_view_presentation_ops.update_media_elements(r->vs);
		(void)iw3_ui_test_frame(&r->other->window);
	}
}

/* Runs the photo's reading until it is shown. */
static void zoom_load(zoom_rig* r)
{
	for (int32_t i = 0; i < 50; ++i)
	{
		(void)iw3_async_drain(64);
		zoom_settle(r);
		if (i >= 2 && !iw3_view_items_loading())
		{
			break;
		}
	}
}

/* The other screen: a second window, 1280 by 720, showing the presentation of the selected photo. */
static bool zoom_other_begin(zoom_rig* r)
{
	const ld_size extent = {ZOOM_OTHER_WIDTH, ZOOM_OTHER_HEIGHT};
	r->other = iw3_ui_test_begin(r->t, iw3_ui_app(), extent, 1.0f);
	if (r->other == NULL)
	{
		return false;
	}
	static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(r->other->window.w, (ui_slot_list){slots, 1});
	(void)ui_window_set_view(r->other->window.w, 1, iw3_view_presentation_ops.view(), iw3_view_presentation_ops.fn,
	                         r->vs);
	iw3_view_presentation_ops.activate(r->vs, extent);
	zoom_settle(r);
	return true;
}

static void zoom_other_end(zoom_rig* r)
{
	if (r->other == NULL)
	{
		return;
	}
	iw3_view_presentation_ops.deactivate(r->vs);
	(void)ui_window_set_view(r->other->window.w, 1, NULL, NULL, NULL);
	iw3_ui_test_end(r->other);
	r->other = NULL;
}

/* Pins the navigator on, so that it does not wait for the pointer, writes the photo, and shows it fitted in Items:
   false when any of it could not be done. zoom_rig_end undoes it either way. */
static bool zoom_rig_begin(zoom_rig* r, dd_test* t)
{
	memset(r, 0, sizeof *r);
	r->t = t;
	r->kept_mode = iw3_async_mode_now();
	r->kept_navigator = iw3_setting()->zoom_navigator;
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_setting()->zoom_navigator = IW3_ZOOM_NAVIGATOR_MODE_PINNED;

	r->root = iw3_test_fixture_folder("iw30-zoom", dd_slice_of(r->root_buf, sizeof r->root_buf));
	if (r->root.len == 0)
	{
		return false;
	}
	(void)remove_dir_all(r->root, NULL);
	if (create_dir_all(r->root, NULL) != DD_OK)
	{
		return false;
	}
	r->photo = join_sub(r->root, "photo.png", r->photo_buf, sizeof r->photo_buf);
	if (r->photo.len == 0 || !zoom_write_photo(r->photo))
	{
		return false;
	}
	if (draw_textures_create(&(draw_textures_config){.slots = 32, .alloc = iw3_alloc()}, iw3_alloc(), &r->textures) !=
	    DD_OK)
	{
		r->textures = NULL;
		return false;
	}
	iw3_view_items_set_textures_for_test(r->textures);

	r->mw_init = true;
	if (!iw3_main_window_access_init(&r->mw, t, NULL, IW3_TEST_FRAME_HEADLESS) || r->mw.ui_fx == NULL)
	{
		return false;
	}
	r->vs = iw3_view_state_instance();
	r->ops = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS);
	if (r->ops == NULL || r->ops->update_media_elements == NULL)
	{
		return false;
	}
	ui_window* w = r->mw.ui_fx->window.w;
	static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, 1});
	if (ui_window_set_view(w, 1, r->ops->view(), r->ops->fn, r->vs) != DD_OK)
	{
		return false;
	}
	r->bound = true;
	r->ops->activate(r->vs, (ld_size){1000, 700});
	iw3_main_window_access_pump(&r->mw);

	iw3_folder_item photo;
	memset(&photo, 0, sizeof photo);
	photo.path = iw3_intern(r->photo);
	photo.kind = IW3_ITEM_IMAGE;
	photo.width = ZOOM_PHOTO_WIDTH;
	photo.height = ZOOM_PHOTO_HEIGHT;
	set_test_listing_items(r->vs, &photo, 1);
	iw3_view_items_select_index(0, false, false);
	zoom_load(r);
	iw3_view_items_set_fit(r->vs, true);
	zoom_settle(r);
	return iw3_view_items_can_zoom();
}

/* Fits the photo and hides the navigator, so that no later test finds a viewer holding back its place; lets the
   views go, then the pictures while the texture table that holds them is there, then the table. */
static void zoom_rig_end(zoom_rig* r)
{
	if (r->bound)
	{
		iw3_frame_set_fullscreen(false);
		iw3_view_items_set_fit(r->vs, true);
		iw3_setting()->zoom_navigator = IW3_ZOOM_NAVIGATOR_MODE_OFF;
		zoom_settle(r);
		(void)iw3_async_drain(1024);
	}
	zoom_other_end(r);
	if (r->bound)
	{
		(void)ui_window_set_view(r->mw.ui_fx->window.w, 1, NULL, NULL, NULL);
		r->ops->deactivate(r->vs);
		r->bound = false;
	}
	iw3_other_screen_hide();
	iw3_view_items_reset_for_test();
	iw3_view_items_set_textures_for_test(NULL);
	if (r->textures != NULL)
	{
		draw_textures_destroy(r->textures, iw3_alloc());
		r->textures = NULL;
	}
	if (r->mw_init)
	{
		iw3_main_window_access_fini(&r->mw);
	}
	iw3_setting()->zoom_navigator = r->kept_navigator;
	iw3_async_set_mode(r->kept_mode);
	if (r->root.len != 0)
	{
		(void)remove_dir_all(r->root, NULL);
	}
}

static const draw_list* items_compare_draw_list(const iw3_ui_test_window* tw, const ui_view* view)
{
	for (size_t i = 0; i < tw->last.layer_count; ++i)
	{
		const ui_layer* const layer = &tw->last.layers[i];
		if (layer->key == view->layer && layer->surface == view->surface)
		{
			return layer->list;
		}
	}
	return NULL;
}

static bool items_compare_gap_drawn(const iw3_ui_test_window* tw, const ui_viewer_state* media, const ui_view* view)
{
	const draw_list* const list = items_compare_draw_list(tw, view);
	const draw_cmd_view cmds = list != NULL ? draw_list_commands(list) : (draw_cmd_view){0};
	const ld_pointf at = zoom_centre_of(media->control.bounds);
	size_t dots = 0;
	for (size_t i = 0; i < cmds.len; ++i)
	{
		const draw_cmd* const cmd = &cmds.p[i];
		if (cmd->op == DRAW_OP_FILL_ROUNDED_RECT)
		{
			const ld_rect r = cmd->p.rect.rect;
			if (r.right - r.left <= 6 && r.left <= at.x && at.x < r.right && r.top >= at.y - 10.0f &&
			    r.bottom <= at.y + 10.0f)
			{
				++dots;
			}
		}
	}
	return dots == 3;
}

static bool items_compare_draws_fit(const iw3_ui_test_window* tw, const ui_viewer_state* overlay, const ui_view* view,
                                    int32_t split, ld_size client)
{
	const draw_list* const list = items_compare_draw_list(tw, view);
	const draw_cmd_view cmds = list != NULL ? draw_list_commands(list) : (draw_cmd_view){0};
	ld_rect clip = {0};
	bool left = false;
	bool right = false;
	for (size_t i = 0; i < cmds.len; ++i)
	{
		const draw_cmd* const cmd = &cmds.p[i];
		if (cmd->op == DRAW_OP_CLIP_PUSH)
		{
			clip = cmd->p.clip.rect;
		}
		else if (cmd->op == DRAW_OP_IMAGE_QUAD)
		{
			const draw_quad* const q = draw_list_quad(list, cmd);
			if (q != NULL)
			{
				const float w = fabsf(q->c.x - q->a.x), h = fabsf(q->c.y - q->a.y);
				left |= cmd->p.quad.texture.index == overlay->texture.index && clip.left == 0 && clip.right == split &&
				        fabsf(w - (float)client.width) <= 1.0f && fabsf(h - (float)client.width * 0.625f) <= 1.0f;
				right |= cmd->p.quad.texture.index == overlay->other.index && clip.left == split &&
				         clip.right == client.width && fabsf(h - (float)client.height) <= 1.0f &&
				         fabsf(w - (float)client.height * 0.75f) <= 1.0f;
			}
		}
	}
	return left && right;
}

void iw3_test_items_photo_compare_hold(dd_test* t)
{
	zoom_rig* const r = dd_alloc(t->alloc, sizeof *r);
	if (!DD_EXPECT(t, r != NULL))
	{
		return;
	}
	if (DD_EXPECT(t, zoom_rig_begin(r, t)))
	{
		const iw3_items_view_block* const block = &iw3_items_state()->block;
		iw3_frame_set_fullscreen(true);
		zoom_settle(r);
		const ld_rectf photo = block->zoom_viewer.control.bounds;
		const ld_rectf strip = block->fullscreen_strip.control.bounds;
		iw3_check(t,
		          zoom_fills(photo, 1000.0f, 700.0f) && block->zoom_viewer.texture.generation != 0 &&
		              iw3_view_items_fit(),
		          "fullscreen keeps the loaded photo fitted within the whole client");
		iw3_check(t,
		          strip.x >= 700.0f && strip.width >= 280.0f && strip.height >= 50.0f && strip.height <= 75.0f &&
		              block->fullscreen_scrubber.control.bounds.width == 0.0f &&
		              block->fullscreen_desc.control.bounds.width == 0.0f,
		          "the fitted photo has the right-side strip but no video transport or empty description");
		iw3_ui_test_window* const tw = &r->mw.ui_fx->window;
		dd_pack pack;
		const ui_snapshot* const snap = take_snapshot(tw->w, &pack);
		const ui_snapshot_node* const title = snap != NULL ? snap_find_name(snap, "photo.png") : NULL;
		const ld_rectf centre = block->fullscreen_centre_ground.control.bounds;
		const ui_snapshot_node* const zoom = snap != NULL ? snap_find_name(snap, "Zoom presets") : NULL;
		iw3_check(t,
		          title != NULL && title->id == ID_FULLSCREEN_TITLE && title->role == UI_ROLE_HEADING &&
		              centre.x < 500 && centre.x + centre.width > 500 && (float)title->x >= centre.x &&
		              (float)(title->x + title->width) <= centre.x + centre.width,
		          "fullscreen uses the normal selection title in its centre panel");
		iw3_check(t, zoom != NULL && zoom->role == UI_ROLE_MENU_BUTTON && (zoom->state & UI_STATE_OFFSCREEN) == 0,
		          "a photo offers zoom presets");
		free_snapshot(snap, &pack);
		iw3_frame_set_fullscreen(false);
		zoom_settle(r);

		char other_buf[256];
		const dd_string other = join_sub(r->root, "second.png", other_buf, sizeof other_buf);
		iw3_check(t, write_sized_preview_photo(other, (ld_size){1200, 1600}, 42, 97),
		          "write a second photo of a different aspect ratio to scratch");
		const iw3_folder_item photos[] = {
			{.path = iw3_intern(r->photo), .kind = IW3_ITEM_IMAGE, .width = 1600, .height = 1000},
			{.path = iw3_intern(other), .kind = IW3_ITEM_IMAGE, .width = 1200, .height = 1600},
		};
		r->vs->is_full_screen = false;
		set_test_listing_items(r->vs, photos, sizeof photos / sizeof photos[0]);
		iw3_view_items_select_index(0, false, false);
		iw3_view_items_select_index(1, true, false);
		zoom_load(r);

		ui_view* const view = r->ops->view();
		const ui_viewer_state* const media = &block->media_viewer;
		const ui_viewer_state* const overlay = &block->zoom_viewer;
		iw3_check(t,
		          r->vs->selected.items.count == 2 && media->compare == UI_COMPARE_SIDE &&
		              media->texture.generation != 0 && media->other.generation != 0,
		          "the detached Items view shows the loaded pair side by side");
		const ld_pointf gap = zoom_centre_of(media->control.bounds);
		const ld_pointf beside = {gap.x + 14.0f, gap.y};
		const ld_pointf grip_edge = {gap.x - 10.0f, media->control.bounds.y + 3.0f};
		ui_update(view, ID_MEDIA_VIEWER);
		(void)iw3_ui_test_frame(tw);
		iw3_check(t, !media->hold_hot && items_compare_gap_drawn(tw, media, view),
		          "the three-dot grip is visible before hover");
		zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_MOVE, .at = grip_edge, .time = 0.2});
		(void)iw3_ui_test_frame(tw);
		iw3_check(t, r->mw.ui_fx->host.cursor == UI_CURSOR_SIZE_H && items_compare_gap_drawn(tw, media, view),
		          "the wider handle takes the pointer even near the top of the gap");
		zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_MOVE, .at = beside, .time = 0.3});
		(void)iw3_ui_test_frame(tw);
		iw3_check(t, r->mw.ui_fx->host.cursor != UI_CURSOR_SIZE_H && items_compare_gap_drawn(tw, media, view),
		          "the marker stays visible when the pointer returns to the adjoining photo");
		zoom_press(r, tw, beside);
		iw3_check(t, overlay->compare != UI_COMPARE_SPLIT, "pressing beside the gap does not start the split");
		zoom_send(tw, (ui_input){.kind = UI_IN_CAPTURE_LOST, .time = 1.1});
		zoom_settle(r);

		zoom_press(r, tw, gap);
		const uint32_t media_id = view->capture;
		iw3_check(t,
		          media_id != 0 && view->focus != 0 && view->focus != media_id && overlay->compare == UI_COMPARE_SPLIT,
		          "the fitted viewer keeps the pointer while focus moves to the full-client split");
		iw3_check(t, !iw3_view_items_split_compare() && !iw3_items_immersive_zoom(iw3_items_state()),
		          "holding the gap neither latches the command nor changes the zoom mode");
		const ld_size resized = {1100, 720};
		const ld_pointf split = {780.0f, 210.0f};
		iw3_check(t, items_compare_draws_fit(tw, overlay, view, (int32_t)lroundf(gap.x), (ld_size){1000, 700}),
		          "holding the gap fits both photos across the client at the original pointer");
		ui_window_resize(tw->w, resized, 1.0f);
		(void)iw3_ui_test_frame(tw);
		iw3_check(t, items_compare_draws_fit(tw, overlay, view, (int32_t)lroundf(gap.x), resized),
		          "resizing alone keeps the divider at the last pointer position");
		zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_MOVE, .at = split, .time = 2.1});
		(void)iw3_ui_test_frame(tw);
		iw3_check(t,
		          zoom_fills(overlay->control.bounds, (float)resized.width, (float)resized.height) &&
		              items_compare_draws_fit(tw, overlay, view, (int32_t)split.x, resized),
		          "both photos fit the resized client and the displayed divider follows the pointer");
		zoom_release(r, tw, split, 0.2);
		(void)iw3_ui_test_frame(tw);
		iw3_check(t,
		          view->capture == 0 && view->focus == media_id && block->root_switch.shown == 0 &&
		              media->compare == UI_COMPARE_SIDE,
		          "button release restores the side-by-side view and its focus");

		const ld_pointf new_gap = zoom_centre_of(media->control.bounds);
		zoom_press(r, tw, new_gap);
		iw3_check(t, view->capture == media_id && block->root_switch.shown == 1, "the resized gap can be held");
		zoom_send(tw, (ui_input){.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE, .time = 3.1});
		iw3_check(t, view->capture == 0 && view->focus == media_id && block->root_switch.shown == 0,
		          "Escape restores side by side and releases capture before button up");
		zoom_release(r, tw, new_gap, 0.2);
		zoom_press(r, tw, new_gap);
		iw3_check(t, view->capture == media_id && block->root_switch.shown == 1, "the next press starts a fresh hold");
		zoom_send(tw, (ui_input){.kind = UI_IN_CAPTURE_LOST, .time = 4.1});
		iw3_check(t, view->capture == 0 && view->focus == media_id && block->root_switch.shown == 0,
		          "capture loss also restores side-by-side focus");
		iw3_check(t,
		          r->vs->selected.items.count == 2 &&
		              dd_string_eq(iw3_item_set_at(&r->vs->selected, 0)->path, photos[0].path) &&
		              dd_string_eq(iw3_item_set_at(&r->vs->selected, 1)->path, photos[1].path),
		          "all three exits keep the same two selected photos");
		iw3_check(t,
		          block->selection_zoom.control.bounds.width > 0 && block->compare_actions.control.bounds.height > 0 &&
		              block->selection_panel.control.bounds.y >= media->control.bounds.y + media->control.bounds.height,
		          "the pair has zoom and comparison controls together below the pictures");
		iw3_view_items_zoom_scale(r->vs, 2.0);
		zoom_load(r);
		iw3_check(t,
		          overlay->compare == UI_COMPARE_SIDE && overlay->zoom == 2.0f && overlay->other_size.width == 1200 &&
		              overlay->other_size.height == 1600,
		          "zooming the pair uses the original second picture at the shared scale");
		iw3_view_items_set_fit(r->vs, true);
		zoom_settle(r);
		iw3_check(t, block->root_switch.shown == 0 && media->compare == UI_COMPARE_SIDE,
		          "Fit returns both pictures to the selection pane");
		iw3_view_items_select_index(0, false, false);
		zoom_load(r);
		const ui_input wheel = {.kind = UI_IN_WHEEL, .at = zoom_centre_of(media->control.bounds), .delta = {0, 24}};
		zoom_send(tw, wheel);
		iw3_check(t, r->vs->focus_key == iw3_listing_at_order(&r->vs->listing, 0)->key, "half a notch stays put");
		zoom_send(tw, wheel);
		zoom_load(r);
		iw3_check(t, r->vs->focus_key == iw3_listing_at_order(&r->vs->listing, 1)->key,
		          "one notch selects the portrait");
		const ld_rectf pane = block->media_scroll.control.bounds;
		const ld_rectf portrait = media->control.bounds;
		const ld_rectf panel = block->selection_panel.control.bounds;
		const float budget = fmaxf(pane.height * 0.5f, pane.height - panel.height - 24.0f);
		iw3_check(t,
		          portrait.height > pane.height * 0.5f &&
		              fabsf(portrait.height - fminf(budget, portrait.width * 4.0f / 3.0f)) < 1.0f &&
		              fabsf(panel.y - portrait.y - portrait.height - 8.0f) < 1.0f,
		          "the portrait takes all space left by the panel, padding and gap up to its aspect ratio");
		iw3_view_items_set_splitter_position(r->vs, 400);
		zoom_settle(r);
		const float rail = (float)iw3_theme_current()->metrics.scroll_bar;
		const float share = block->media_scroll.scroll.viewport.width / ((float)resized.width - rail);
		ui_window_resize(tw->w, (ld_size){1400, 1000}, 1.0f);
		zoom_settle(r);
		const ld_rectf fitted = media->control.bounds;
		const ld_rectf stack = block->verbose_section.control.bounds.height > 0 ? block->verbose_section.control.bounds
		                                                                        : block->selection_panel.control.bounds;
		const ld_rectf wide_pane = block->media_scroll.control.bounds;
		iw3_check(t,
		          fabsf(block->media_scroll.scroll.viewport.width / (1400.0f - rail) - share) < 0.002f &&
		              fabsf(fitted.width - block->media_scroll.scroll.viewport.width + 16.0f) < 1.0f &&
		              fabsf(fitted.y - wide_pane.y - (wide_pane.y + wide_pane.height - stack.y - stack.height)) < 1.0f,
		          "resizing retains the split ratio and centres the photo and selection panel as one block");
		zoom_send(tw, (ui_input){.kind = UI_IN_WHEEL,
		                         .at = zoom_centre_of(fitted),
		                         .mods = UI_MOD_CTRL,
		                         .delta = {0, -48}});
		zoom_load(r);
		iw3_check(t,
		          iw3_view_items_zoomed_in() && zoom_fills(overlay->control.bounds, 1400, 1000) &&
		              r->vs->focus_key == iw3_listing_at_order(&r->vs->listing, 1)->key,
		          "Ctrl+wheel zooms across the client without navigating");
		iw3_view_items_set_fit(r->vs, true);
		zoom_settle(r);
		zoom_send(tw, (ui_input){.kind = UI_IN_WHEEL,
		                         .at = zoom_centre_of(media->control.bounds),
		                         .mods = UI_MOD_SHIFT,
		                         .delta = {0, -48}});
		zoom_load(r);
		iw3_check(t, r->vs->selected.items.count == 2 && media->compare == UI_COMPARE_SIDE,
		          "Shift+wheel extends the selection into a comparison");
		iw3_view_items_set_splitter_position(r->vs, -1);
		const iw3_folder_item mixed[] = {photos[0],
		                                 photos[1],
		                                 {.path = DD_STR("notes.txt"), .kind = IW3_ITEM_DOCUMENT}};
		set_test_listing_items(r->vs, mixed, 3);
		iw3_view_items_select_index(0, false, false);
		iw3_view_items_select_index(2, true, false);
		iw3_view_items_toggle_pin(r->vs, photos[1].path);
		zoom_load(r);
		const iw3_view_items_state* const items = iw3_items_state();
		iw3_check(t,
		          block->media_switch.shown == 3 && !iw3_view_items_can_zoom() && items->collage_count == 2 &&
		              items->collage_overflow == 1 && items->collage_remainder.width > 0 &&
		              items->collage[0].bounds.width > 0 && items->collage[0].item_key == r->vs->pin_item_key &&
		              items->collage[1].item_key != r->vs->pin_item_key,
		          "the pinned photo leads once, the document joins the count, and the old photo cannot zoom");
		iw3_view_items_clear_pin(r->vs);
	}
	zoom_rig_end(r);
	dd_free(t->alloc, r, sizeof *r);
}

/* #43: mount the real Presentation before or after a frame, without opening a player or a native window. */
void iw3_test_presentation_video(dd_test* t)
{
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_view_items_state* items = iw3_items_state();
	const iw3_item clip = {.path = DD_STR("first.avi"), .kind = IW3_ITEM_VIDEO};
	const iw3_item next = {.path = DD_STR("next.avi"), .kind = IW3_ITEM_VIDEO};
	const iw3_item photo = {.path = DD_STR("photo.png"),
	                        .title = DD_STR("First still"),
	                        .kind = IW3_ITEM_IMAGE,
	                        .width = 80,
	                        .height = 40};
	const iw3_item next_photo = {.path = DD_STR("next.png"),
	                             .title = DD_STR("Next still"),
	                             .kind = IW3_ITEM_IMAGE,
	                             .width = 80,
	                             .height = 40};
	const ld_size extent = {640, 480};
	const iw3_view_ops* ops = &iw3_view_presentation_ops;
	ui_view* view = ops->view();
	const ui_picture_state* video = NULL;
	const ui_viewer_state* viewer = NULL;
	const ui_switch_state* panel = NULL;
	for (uint32_t i = 0; i < view->count; ++i)
	{
		const ui_def* def = &view->def[i];
		if (def->kind == UI_PICTURE && def->style == UI_PICTURE_VIDEO)
		{
			video = (const ui_picture_state*)((const uint8_t*)view + def->state);
		}
		else if (def->kind == UI_VIEWER)
		{
			viewer = (const ui_viewer_state*)((const uint8_t*)view + def->state);
		}
		else if (def->kind == UI_SWITCH)
		{
			panel = (const ui_switch_state*)((const uint8_t*)view + def->state);
		}
	}
	draw_textures* textures = NULL;
	const dd_status tex_status = draw_textures_create(&(draw_textures_config){.slots = 8, .alloc = iw3_alloc()},
	                                                  iw3_alloc(), &textures);
	iw3_image* first = iw3_image_create(DD_PIXEL_BGRA8, 16, 12);
	iw3_image* second = iw3_image_create(DD_PIXEL_P010, 20, 10);
	const iw3_image* still = iw3_image_create(DD_PIXEL_BGRA8, 80, 40);
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), extent, 1.0f);
	const bool ready = tex_status == DD_OK && fx != NULL && first != NULL && second != NULL && still != NULL &&
	                   video != NULL && viewer != NULL && panel != NULL;
	iw3_check(t, ready, "a synthetic window, texture table, and pictures are available");
	if (ready)
	{
		iw3_view_items_set_textures_for_test(textures);
		items->view_state = vs;
		items->displayed_kind = clip.kind;
		items->displayed_path = clip.path;
		iw3_check(t, iw3_item_set_add(&vs->selected, &clip) == DD_OK, "the first clip is selected");
		iw3_items_publish_video_frame(clip.path, first, 1);

		static const ui_slot slots[] = {{.slot = 1, .dock = UI_FILL}};
		ui_window_set_slots(fx->window.w, (ui_slot_list){slots, 1});
		const bool mounted = ui_window_set_view(fx->window.w, 1, view, ops->fn, vs) == DD_OK;
		iw3_check(t, mounted, "the real Presentation is mounted");
		if (mounted)
		{
			ops->activate(vs, extent);
			const draw_texture_ref initial = video->texture;
			const dd_image_view* held = draw_textures_get(textures, initial);
			iw3_check(t, held != NULL && held->pixels == first->pixels.pixels,
			          "Presentation keeps the player's picture without copying its pixels");
			iw3_check(
				t,
				panel->shown == 1u && draw_textures_get(textures, initial) != NULL && video->size.width == 16 &&
					video->size.height == 12 && video->pending == 0u && video->overlay,
				"opening Presentation on a paused clip shows its already published first frame and enables subtitles");

			const uint32_t updates = video->frames;
			second->matrix = DD_YUV_BT2020;
			second->siting = DD_CHROMA_LEFT;
			second->limited_range = true;
			iw3_items_publish_video_frame(clip.path, second, 2);
			const dd_image_view* planes = draw_textures_get(textures, video->texture);
			iw3_check(t,
			          planes != NULL && planes->chroma == second->pixels.chroma && planes->limited_range &&
			              planes->matrix == DD_YUV_BT2020 && planes->siting == DD_CHROMA_LEFT,
			          "the displayed planes keep their matrix, range and chroma position");
			iw3_check(t,
			          panel->shown == 1u && video->frames > updates && video->size.width == 20 &&
			              video->size.height == 10 && draw_textures_get(textures, video->texture) != NULL &&
			              draw_textures_get(textures, initial) == NULL,
			          "publishing again updates the visible frame and releases its old texture");

			iw3_item_set_clear(&vs->selected);
			iw3_check(t, iw3_item_set_add(&vs->selected, &next) == DD_OK, "another clip is selected");
			ops->update_media_elements(vs);
			iw3_check(t, panel->shown != 1u && video->texture.generation == 0,
			          "a selection that no longer matches playback drops the borrowed frame");

			items->displayed_path = next.path;
			iw3_items_publish_video_frame(next.path, first, 2);
			iw3_items_publish_video_frame(clip.path, second, 3);
			const draw_texture_ref current = video->texture;
			iw3_check(t, panel->shown == 1u && video->size.width == 16 && draw_textures_get(textures, current) != NULL,
			          "the new source's first frame wins even though the old source used that generation");
			(void)iw3_view_items_stop_media(vs);
			iw3_check(t,
			          panel->shown != 1u && video->texture.generation == 0 &&
			              draw_textures_get(textures, current) == NULL,
			          "stopping clears Presentation and releases the owned frame");

			iw3_item_set_clear(&vs->selected);
			iw3_check(t, iw3_item_set_add(&vs->selected, &photo) == DD_OK, "a photo is selected");
			items->displayed_kind = photo.kind;
			items->displayed_path = photo.path;
			items->full_image = iw3_image_retain(still);
			iw3_items_update_presentation(vs);
			iw3_zoom_view_state_set_explicit(&vs->common_display_state.other_zoom, 2.0, (ld_pointf){0.5f, 0.5f});
			ops->update_media_elements(vs);
			iw3_check(t,
			          panel->shown == 0u && video->texture.generation == 0 &&
			              draw_textures_get(textures, viewer->texture) != NULL &&
			              iw3_view_presentation_zoom_percent(vs) == 200 && iw3_view_presentation_zoomed_in(vs),
			          "returning to a photo uses its independent Presentation zoom, not the video control");
			dd_pack pack;
			const ui_snapshot* snap = take_snapshot(fx->window.w, &pack);
			iw3_check(t, snap != NULL && snap_find_name(snap, "First still") != NULL,
			          "the borrowed photo's own title appears with its pixels");
			free_snapshot(snap, &pack);

			iw3_item_set_clear(&vs->selected);
			iw3_check(t, iw3_item_set_add(&vs->selected, &next_photo) == DD_OK, "another photo is selected");
			ops->update_media_elements(vs);
			snap = take_snapshot(fx->window.w, &pack);
			iw3_check(t,
			          viewer->texture.generation == 0 && viewer->pending && snap != NULL &&
			              snap_find_name(snap, "First still") == NULL && snap_find_name(snap, "Next still") == NULL,
			          "a photo still loading shows neither its title over old pixels nor the old photo");
			free_snapshot(snap, &pack);
			iw3_item_set_clear(&vs->selected);
			ops->update_media_elements(vs);
			ops->deactivate(vs);
			(void)ui_window_set_view(fx->window.w, 1, NULL, NULL, NULL);
		}
		iw3_view_items_reset_for_test();
		items->view_state = NULL;
		items->displayed_path = iw3_string_empty();
		items->displayed_kind = IW3_ITEM_OTHER;
		iw3_view_items_set_textures_for_test(NULL);
		iw3_view_state_reset();
	}
	if (fx != NULL)
	{
		iw3_ui_test_end(fx);
	}
	iw3_image_release(still);
	iw3_image_release(second);
	iw3_image_release(first);
	if (textures != NULL)
	{
		draw_textures_destroy(textures, iw3_alloc());
	}
}

static float measure_items_monitor(iw3_ui_test_window* host, const iw3_items_view_block* block, ld_size extent)
{
	ui_window_resize(host->w, extent, 1.0f);
	(void)iw3_ui_test_frame(host);
	(void)iw3_ui_test_frame(host);
	return (block->media_monitor.control.live & UI_SHOWN) != 0 ? block->media_monitor.control.bounds.height : 0.0f;
}

static bool items_monitor_panel_drawn(const iw3_ui_test_window* tw, const iw3_items_view_block* block)
{
	const draw_list* const list = items_compare_draw_list(tw, &block->view);
	const draw_cmd_view cmds = list != NULL ? draw_list_commands(list) : (draw_cmd_view){0};
	const ld_rect r = block->media_monitor.control.drawn;
	for (size_t i = 0; i < cmds.len; ++i)
	{
		const draw_cmd* const cmd = &cmds.p[i];
		if (cmd->op == DRAW_OP_FILL_ROUNDED_RECT && iw3_test_rect_equals(cmd->p.rect.rect, r))
		{
			return true;
		}
	}
	return false;
}

static float measure_painted_items_monitor(iw3_ui_test_window* host, iw3_items_view_block* block, ld_size extent)
{
	const float height = measure_items_monitor(host, block, extent);
	ui_update(&block->view, ID_MEDIA_MONITOR);
	(void)iw3_ui_test_frame(host);
	return items_monitor_panel_drawn(host, block) ? height : 0.0f;
}

static bool items_timeline_between_clocks(const iw3_items_view_block* block, float min_width)
{
	const ld_rectf l = block->video_elapsed.control.bounds;
	const ld_rectf t = block->video_scrubber.control.bounds;
	const ld_rectf r = block->video_total.control.bounds;
	return l.width > 0.0f && r.width > 0.0f && t.width >= min_width && l.x + l.width <= t.x && t.x + t.width <= r.x &&
	       l.y < t.y + t.height && t.y < l.y + l.height && r.y == l.y;
}

static bool items_options_icon_drawn(const iw3_ui_test_window* tw, const iw3_items_view_block* block)
{
	const ld_rect b = block->video_options.control.drawn;
	const draw_list* const list = items_compare_draw_list(tw, &block->view);
	const draw_cmd_view cmds = list != NULL ? draw_list_commands(list) : (draw_cmd_view){0};
	bool icon = false;
	for (size_t i = 0; i < cmds.len; ++i)
	{
		const draw_cmd* const cmd = &cmds.p[i];
		if (cmd->op != DRAW_OP_TEXT || !ld_rect_contains(b, cmd->p.text.origin))
		{
			continue;
		}
		const draw_text_layout* const layout = draw_list_layout(list, cmd);
		if (layout == NULL || layout->glyphs.len != 1 || layout->glyphs.p[0].glyph != IW3_ICON_MEDIA_OPTIONS)
		{
			return false;
		}
		icon = true;
	}
	return icon;
}

static void items_media_button(iw3_ui_test_window* tw, ld_pointf at, double time)
{
	zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_DOWN, .button = UI_POINTER_LEFT, .at = at, .time = time});
	zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_UP, .button = UI_POINTER_LEFT, .at = at, .time = time + 0.1});
}

static bool items_test_popup_open(const iw3_ui_test_host* host, uint32_t kind)
{
	for (size_t i = 0; i < sizeof host->popups / sizeof host->popups[0]; ++i)
	{
		if (host->popups[i].open && host->popups[i].kind == kind)
		{
			return true;
		}
	}
	return false;
}

void iw3_test_items_normal_media(dd_test* t)
{
	uint8_t root_buf[256];
	char clip_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-items-media", dd_slice_of(root_buf, sizeof root_buf));
	if (!DD_EXPECT(t, root.len > 0 && sys_dir_create(root, NULL) == DD_OK))
	{
		return;
	}
	const dd_string clip = join_sub(root, "numbered.avi", clip_buf, sizeof clip_buf);
	iw3_array avi_bytes;
	iw3_array_init(&avi_bytes, sizeof(uint8_t));
	build_numbered_avi(&avi_bytes, 30);
	const bool written = iw3_test_write_bytes(clip, iw3_array_bytes(&avi_bytes));
	iw3_array_free(&avi_bytes);
	const ld_size wide = {1560, 700};
	iw3_ui_test_fixture* const fx = written ? iw3_ui_test_begin(t, iw3_ui_app(), wide, 1.0f) : NULL;
	draw_textures* table = NULL;
	const draw_textures_config textures = {.slots = 16, .alloc = t->alloc};
	const bool ready = DD_EXPECT(t, fx != NULL && draw_textures_create(&textures, t->alloc, &table) == DD_OK);
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	const iw3_view_type previous_view = iw3_frame_active_view();
	iw3_ui_test_window* const tw = fx != NULL ? &fx->window : NULL;
	ui_window* const w = tw != NULL ? tw->w : NULL;
	size_t closes = 0;
	bool mounted = false;
	if (ready)
	{
		iw3_async_set_mode(IW3_ASYNC_DEFERRED);
		iw3_view_items_set_textures_for_test(table);
		static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
		iw3_frame_set_window_test_host(w, record_window_close, &closes);
		ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
		mounted = DD_EXPECT_OK(t, mount_items_fixture(tw));
	}
	if (mounted)
	{
		iw3_view_state* const vs = iw3_view_state_instance();
		iw3_view_items_state* const items = iw3_items_state();
		iw3_items_view_block* const block = &items->block;
		const iw3_item sound = {.key = 1, .path = DD_STR("silent-selection.wav"), .kind = IW3_ITEM_AUDIO};
		iw3_check(t, iw3_item_set_add(&vs->selected, &sound) == DD_OK,
		          "a synthetic sound can be displayed without opening a player");
		items->displayed_kind = sound.kind;
		items->displayed_path = sound.path;
		iw3_items_show_retro(vs);
		iw3_items_update_transport(vs);
		iw3_items_rebuild_layout(vs);
		const float tall = measure_painted_items_monitor(tw, block, wide);
		iw3_check(t, tall >= 310.0f && tall <= 327.0f,
		          "the spectrum paints into the fitted photo slot on a roomy media pane");
		const float short_height = measure_painted_items_monitor(tw, block, (ld_size){1560, 440});
		iw3_check(t, short_height >= 186.0f && short_height <= 197.0f,
		          "the painted audio monitor respects the photo slot's shorter height budget");
		const float narrow = measure_items_monitor(tw, block, (ld_size){430, 700});
		iw3_check(t, narrow >= 120.0f && narrow < short_height, "narrow Items fits the monitor to the smaller width");

		const iw3_folder_item file = {.path = iw3_intern(clip), .kind = IW3_ITEM_VIDEO};
		iw3_item_set_clear(&vs->selected);
		set_test_listing_items(vs, &file, 1);
		iw3_view_items_select_index(0, false, false);
		if (DD_EXPECT(t, iw3_test_wait_until(player_has_picture, NULL, 3000)))
		{
			const iw3_av_player* const player = iw3_app_player();
			iw3_items_update_transport(vs);
			(void)iw3_ui_test_frame(tw);
			const float narrow_timeline = block->video_scrubber.control.bounds.width;
			iw3_check(t, items_timeline_between_clocks(block, 40.0f),
			          "even at a narrow width both clocks and a usable timeline fit in the media pane");
			ui_window_resize(w, wide, 1.0f);
			(void)iw3_ui_test_frame(tw);
			char geometry[196];
			snprintf(geometry, sizeof geometry,
			         "Normal audio monitor %.0f / %.0f / %.0f DIP; timeline %.0f / %.0f DIP; clocks %.24s / %.24s",
			         (double)tall, (double)short_height, (double)narrow, (double)narrow_timeline,
			         (double)block->video_scrubber.control.bounds.width, block->video_elapsed_buf,
			         block->video_total_buf);
			iw3_section(t, geometry);
			iw3_check(t,
			          items_timeline_between_clocks(block, 400.0f) && strcmp(block->video_elapsed_buf, "0:00") == 0 &&
			              strcmp(block->video_total_buf, "0:03") == 0,
			          "at wide sizes the timeline fills the space between the elapsed and total clocks");
			iw3_check(t,
			          block->selection_actions.control.bounds.height > 0 &&
			              block->selection_actions.control.bounds.x >=
			                  block->selection_form_title.control.bounds.x +
			                      block->selection_form_title.control.bounds.width &&
			              block->selection_actions.control.bounds.y <
			                  block->selection_form_title.control.bounds.y +
			                      block->selection_form_title.control.bounds.height,
			          "a single video offers its file actions beside the title when they fit");

			const ld_rectf options = block->video_options.control.bounds;
			dd_pack pack;
			const ui_snapshot* const snap = take_snapshot(w, &pack);
			const ui_snapshot_node* const node = snap_find_ctrl(snap, ID_VIDEO_OPTIONS);
			iw3_check(t,
			          options.width == options.height && items_options_icon_drawn(tw, block) && node != NULL &&
			              dd_string_eq(ui_snapshot_string(snap, node->name), iw3_cs("Playback options")),
			          "the square options button paints only its icon and keeps its accessible name");
			free_snapshot(snap, &pack);
			fx->host.now = 1.0;
			zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_MOVE, .at = zoom_centre_of(options), .time = fx->host.now});
			fx->host.now = 2.0;
			ui_window_tick(w, fx->host.now);
			(void)iw3_ui_test_frame(tw);
			const uint32_t tooltip = minimap_test_popup(&fx->host);
			iw3_check(t, tooltip != 0 && minimap_test_text(w, tooltip, iw3_cs("Playback options")),
			          "hover still shows the Playback options tooltip");
			items_media_button(tw, zoom_centre_of(options), 2.1);
			iw3_check(t, items_test_popup_open(&fx->host, UI_POPUP_MENU), "the options icon opens the playback menu");
			zoom_send(tw, (ui_input){.kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE, .time = 2.3});

			items_media_button(tw, zoom_centre_of(block->video_play_pause.control.bounds), 2.4);
			iw3_check(t, iw3_test_wait_until(player_is_playing, NULL, 1000), "clicking Play plays the scratch clip");
			zoom_send(tw, (ui_input){.kind = UI_IN_KEY_DOWN, .key = UI_KEY_SPACE, .time = 2.6});
			iw3_check(t, iw3_test_wait_until(player_is_paused, NULL, 1000), "Space on the focused button pauses it");

			const ld_rectf slider = block->video_scrubber.control.bounds;
			const ld_pointf middle = zoom_centre_of(slider);
			fx->host.now = 2.7;
			minimap_test_pointer(fx, UI_IN_POINTER_MOVE, middle);
			const uint32_t scrub_tip = minimap_test_tick(fx, 1.0);
			iw3_check(t, minimap_test_text(w, scrub_tip, iw3_cs("0:01")),
			          "hovering the real timeline shows the time at the pointer");
			(void)iw3_async_drain(128);
			const uint32_t preview = minimap_test_tick(fx, 0.01);
			iw3_check(t,
			          preview == scrub_tip && minimap_test_text(w, preview, iw3_cs("0:01")) &&
			              minimap_test_image(tw, preview) != NULL,
			          "the decoded scratch frame joins the time in the same tooltip");
			for (size_t i = 0; scrub_tip != 0 && i < IW3_TEST_UI_POPUPS; ++i)
			{
				const iw3_ui_test_popup* const popup = &fx->host.popups[i];
				if (popup->open && popup->popup == scrub_tip)
				{
					const ld_rect b = popup->bounds;
					snprintf(geometry, sizeof geometry, "Timeline tooltip: x %.2f, y %.2f, centre %.2f, bottom %d",
					         (double)middle.x, (double)slider.y, ((double)b.left + b.right) * 0.5, b.bottom);
					iw3_section(t, geometry);
					break;
				}
			}
			zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_DOWN, .button = UI_POINTER_LEFT, .at = middle, .time = 3.8});
			iw3_check(t, block->view.capture == ID_VIDEO_SCRUBBER && iw3_av_player_status(player)->scrubbing,
			          "pressing the real timeline begins a scrub with capture");
			zoom_send(tw, (ui_input){.kind = UI_IN_POINTER_UP, .button = UI_POINTER_LEFT, .at = middle, .time = 3.9});
			const int64_t position = iw3_av_player_status(player)->position;
			iw3_check(t,
			          block->view.capture == 0 && position >= IW3_TICKS_PER_SECOND &&
			              position <= 2 * IW3_TICKS_PER_SECOND,
			          "releasing commits the midpoint seek and releases capture");
			zoom_send(tw, (ui_input){.kind = UI_IN_KEY_DOWN, .key = UI_KEY_HOME, .time = 4.0});
			iw3_check(t, iw3_av_player_status(player)->position == 0,
			          "the focused timeline still seeks from the keyboard");
		}
		(void)iw3_view_items_stop_media(vs);
		const iw3_item comparisons[] = {
			{.key = 1, .path = DD_STR("one.avi"), .kind = IW3_ITEM_VIDEO, .duration_ms = 1000},
			{.key = 2, .path = DD_STR("two.avi"), .kind = IW3_ITEM_VIDEO, .duration_ms = 2000},
		};
		iw3_item_set_clear(&vs->selected);
		for (size_t i = 0; i < sizeof comparisons / sizeof comparisons[0]; ++i)
		{
			(void)DD_EXPECT_OK(t, iw3_item_set_add(&vs->selected, &comparisons[i]));
		}
		iw3_items_update_transport(vs);
		ui_window_resize(w, (ld_size){430, 700}, 1.0f);
		(void)iw3_ui_test_frame(tw);
		iw3_check(t,
		          items_timeline_between_clocks(block, 70.0f) && block->video_options.control.bounds.width == 0.0f &&
		              block->video_play_pause.control.bounds.width == 0.0f &&
		              strcmp(block->video_time_buf, "0:00 / 0:02") == 0 &&
		              block->video_scrubber.track_fraction[0] == 0.5f &&
		              block->video_scrubber.track_fraction[1] == 1.0f,
		          "narrow two-video comparison retains its clocks and both duration tracks");
		/* Playback used to remeasure both clocks and the timeline for every subsecond move. */
		items->compare_video_pos = 0.25;
		iw3_items_update_transport(vs);
		iw3_check(t,
		          block->video_scrubber.value == 250.0 &&
		              ((block->video_elapsed.control.live | block->video_total.control.live |
		                block->video_scrubber.control.live) &
		               UI_RELAYOUT) == 0,
		          "a subsecond tick moves the slider without requesting layout");
		items->compare_video_pos = 0.5;
		iw3_items_update_transport(vs);
		iw3_check(t, block->video_scrubber.value == 500.0 && strcmp(block->video_time_buf, "0:01 / 0:02") == 0,
		          "crossing a second updates the elapsed time");
		items->compare_video_pos = 0.0;
		iw3_items_update_transport(vs);
		const float before_frame = block->video_scrubber.control.bounds.y;
		block->media_viewer.size = (ld_size){720, 1280};
		ui_update(&block->view, ID_MEDIA_VIEWER);
		(void)iw3_ui_test_frame(tw);
		iw3_check(t,
		          block->media_viewer.control.bounds.height > 0.0f &&
		              block->video_scrubber.control.bounds.y == before_frame,
		          "a decoded frame with a different aspect ratio does not move the comparison timeline");
		iw3_item_set_clear(&vs->selected);
		iw3_view_items_clear_preview();
	}
	if (ready)
	{
		iw3_frame_view_changed(previous_view);
		(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
		(void)iw3_async_drain(128);
		iw3_async_set_mode(prev_mode);
		iw3_view_items_reset_for_test();
		iw3_view_items_set_textures_for_test(NULL);
		iw3_view_state_reset();
		iw3_frame_set_window_test_host(NULL, NULL, NULL);
	}
	iw3_ui_test_end(fx);
	draw_textures_destroy(table, t->alloc);
	(void)remove_dir_all(root, NULL);
}

void iw3_test_items_fullscreen_monitor(dd_test* t)
{
	const ld_size tall = {1280, 900}, narrow = {720, 900}, short_view = {1280, 260}, tiny = {1280, 100};
	iw3_ui_test_fixture* const fx = iw3_ui_test_begin(t, iw3_ui_app(), tall, 1.0f);
	iw3_check(t, fx != NULL, "the real Items view has a detached window");
	if (fx == NULL)
	{
		return;
	}
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	ui_window* const w = fx->window.w;
	size_t closes = 0;
	iw3_frame_set_window_test_host(w, record_window_close, &closes);
	static const ui_slot slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(w, (ui_slot_list){slots, sizeof slots / sizeof slots[0]});
	const iw3_view_type previous_view = iw3_frame_active_view();
	iw3_frame_view_changed(IW3_VIEW_TYPE_ITEMS);
	iw3_view_state* const vs = iw3_view_state_instance();
	iw3_view_items_state* const items = iw3_items_state();
	const iw3_folder_item sources[] = {
		{.path = DD_STR("monitor.mp3"), .kind = IW3_ITEM_AUDIO},
		{.path = DD_STR("monitor.sid"), .kind = IW3_ITEM_AUDIO},
		{.path = DD_STR("monitor.mod"), .kind = IW3_ITEM_AUDIO},
	};
	set_test_listing_items(vs, sources, sizeof sources / sizeof sources[0]);
	for (size_t i = 0; i < sizeof sources / sizeof sources[0]; ++i)
	{
		const iw3_item* const source = iw3_listing_at_order(&vs->listing, i);
		if (!DD_EXPECT(t, source != NULL)) break;
		vs->focus_key = source->key;
		iw3_item_set_clear(&vs->selected);
		iw3_check(t, iw3_item_set_add(&vs->selected, source) == DD_OK,
		          "the source is selected without starting playback");
		items->displayed_kind = source->kind;
		items->displayed_path = source->path;
		iw3_items_show_retro(vs);
		iw3_check(t, iw3_items_retro_in_place(items) == (i != 0),
		          "SID and tracker use the retro monitor, not the spectrum");
		iw3_items_update_transport(vs);
		iw3_items_rebuild_layout(vs);
		const float windowed = measure_items_monitor(&fx->window, &items->block, tall);
		iw3_frame_set_fullscreen(true);
		const float large = measure_items_monitor(&fx->window, &items->block, tall);
		// Widening the window must not make the clocks disappear when the side lanes return.
		const int widths[] = {320, 439, 440, 520, 600};
		for (size_t j = 0; j < sizeof widths / sizeof widths[0]; ++j)
		{
			(void)measure_items_monitor(&fx->window, &items->block, (ld_size){widths[j], 480});
			iw3_check(t,
			          items_timeline_between_clocks(&items->block, 36.0f) &&
			              (items->block.video_elapsed.control.live & UI_SHOWN) != 0 &&
			              (items->block.video_total.control.live & UI_SHOWN) != 0 &&
			              (items->block.video_options.control.live & UI_SHOWN) != 0,
			          "compact and three-column playback both keep the clocks and options");
		}
		const float narrow_height = measure_items_monitor(&fx->window, &items->block, narrow);
		const float small = measure_items_monitor(&fx->window, &items->block, short_view);
		const float minimum = measure_items_monitor(&fx->window, &items->block, tiny);
		const float grown = measure_items_monitor(&fx->window, &items->block, tall);
		char geometry[192];
		snprintf(
			geometry, sizeof geometry,
			"%.*s monitor height (DIP): windowed %.0f, large %.0f, narrow %.0f, short %.0f, tiny %.0f, regrown %.0f",
			(int)source->path.len, (const char*)source->path.p, (double)windowed, (double)large, (double)narrow_height,
			(double)small, (double)minimum, (double)grown);
		iw3_section(t, geometry);
		iw3_check(t, iw3_frame_is_full_screen() && large >= 780.0f && large <= (float)tall.height,
		          "fullscreen gives the monitor room when space is available");
		iw3_check(t, fabsf(narrow_height - large) < 1.0f, "a portrait screen keeps the same vertical budget for audio");
		fx->host.now += 6.0;
		ui_window_tick(w, fx->host.now);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t,
		          (items->block.fullscreen_scrubber.control.flags & UI_HIDDEN) == 0 &&
		              (items->block.fullscreen_strip.control.flags & UI_HIDDEN) == 0 &&
		              (items->block.fullscreen_title.control.flags & UI_HIDDEN) == 0,
		          "audio keeps its controls and filmstrip after the video inactivity interval");
		if (iw3_text_ieq(source->path, iw3_cs("monitor.sid")))
		{
			const ld_rect room = {8, 8, tall.width - 8,
			                      (int32_t)items->block.fullscreen_centre_ground.control.bounds.y};
			const draw_font font = iw3_monitor_font_code(fx->host.text, 1.0f);
			const iw3_sid_monitor_geometry sid = iw3_sid_fit_monitor(room, 1.0, 1, fx->host.text, font, 0, NULL, true,
			                                                         false);
			iw3_check(t,
			          sid.fits && sid.panel.top > room.top &&
			              abs((sid.panel.top - room.top) - (room.bottom - sid.panel.bottom)) <= 1,
			          "SID leaves equal margins above and below the panel in the space above playback");
			double scale = 0.0;
			const iw3_sid_monitor_geometry many = iw3_sid_fit_monitor((ld_rect){0, 0, 3000, 2000}, 1.0, 200,
			                                                          fx->host.text, font, 0, &scale, true, false);
			iw3_check(t,
			          many.fits && scale == 1.0 && many.panel.right - many.panel.left == 896 &&
			              many.tune_chip_count > 1 && many.tune_scroll.right > many.tune_scroll.left &&
			              sid.tune_chip_count == 0,
			          "SID stays at native size and scrolls numbered buttons only for overflowing track lists");
		}
		if (iw3_text_ieq(source->path, iw3_cs("monitor.mod")))
		{
			dd_arena frame;
			dd_arena_init_growable(&frame, t->alloc, 4096);
			draw_list list;
			draw_recorder rec = draw_list_begin(&list, &frame);
			const ui_paint_event paint = {.rec = &rec,
			                              .pixels = {0, 0, 2400, 1600},
			                              .scale = 1.0f,
			                              .text = fx->host.text,
			                              .scratch = &frame};
			iw3_tracker_monitor_state tracker;
			iw3_tracker_monitor_init(&tracker, NULL, true);
			iw3_tracker_monitor_paint(&tracker, NULL, &paint);
			iw3_check(t,
			          draw_list_end(&rec) == DD_OK && tracker.font_scale == 1.0f && tracker.rows_visible == 33 &&
			              tracker.status.left > 0 && tracker.status.top > 0,
			          "a large tracker preview centres 33 rows at native scale");
			iw3_tracker_monitor_destroy(&tracker);
			dd_arena_free(&frame);
		}
		const ld_rectf timeline = items->block.fullscreen_scrubber.control.bounds;
		const ld_rectf heading = items->block.fullscreen_title.control.bounds;
		iw3_check(t,
		          timeline.width >= 280 && heading.width > 0 && timeline.y + timeline.height <= heading.y &&
		              (items->block.video_transport.control.live & UI_SHOWN) == 0,
		          "audio uses the video timeline above the title without a second playback row");
		iw3_check(t,
		          items->block.fullscreen_strip.control.bounds.width >= 365 &&
		              items->block.fullscreen_strip.items.focus == source->key &&
		              items->block.fullscreen_zoom.control.bounds.width == 0,
		          "the filmstrip follows the selected sound without photo controls");
		iw3_check(t, small >= 120.0f && small <= (float)short_view.height && small < large,
		          "the real layout shrinks when the fullscreen window gets shorter");
		iw3_check(t, minimum >= 64.0f && minimum <= (float)tiny.height && minimum < small,
		          "a tiny viewport keeps a bounded monitor height instead of collapsing");
		iw3_check(t, fabsf(grown - large) < 1.0f, "the monitor recovers its large bounds on growing again");
		iw3_check(t,
		          (items->block.media_monitor.wants & UI_CANVAS_STEP) == 0 &&
		              items->block.fullscreen_info.control.bounds.width > 0 && !iw3_view_items_properties_visible(),
		          "audio offers details without requesting every animation step");
		iw3_view_items_set_properties_visible(vs, true);
		(void)iw3_ui_test_frame(&fx->window);
		iw3_check(t, iw3_view_items_properties_visible() && (items->block.media_switch.control.flags & UI_HIDDEN) != 0,
		          "details replace rather than cover the monitor");
		iw3_view_items_set_properties_visible(vs, false);
		iw3_check(t, fabsf(measure_items_monitor(&fx->window, &items->block, tall) - large) < 1.0f,
		          "closing details restores the full monitor");
		iw3_frame_set_fullscreen(false);
		const float restored = measure_items_monitor(&fx->window, &items->block, tall);
		iw3_check(t, windowed > 120.0f && windowed <= 426.0f && fabsf(restored - windowed) < 1.0f,
		          "leaving fullscreen restores the fitted windowed monitor height");
	}

	iw3_item_set_clear(&vs->selected);
	const iw3_folder_item sources_fullscreen[] = {
		{.path = DD_STR("monitor.mp4"), .kind = IW3_ITEM_VIDEO},
		{.path = DD_STR("second-video.mp4"), .kind = IW3_ITEM_VIDEO},
		{.path = DD_STR("first-photo.jpg"), .kind = IW3_ITEM_IMAGE},
		{.path = DD_STR("second-photo.jpg"), .kind = IW3_ITEM_IMAGE},
		{.path = DD_STR("third-photo.jpg"), .kind = IW3_ITEM_IMAGE},
	};
	set_test_listing_items(vs, sources_fullscreen, sizeof sources_fullscreen / sizeof sources_fullscreen[0]);
	const iw3_item* const video = iw3_listing_at_order(&vs->listing, 0);
	if (!DD_EXPECT(t, video != NULL))
	{
		iw3_frame_view_changed(previous_view);
		(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
		iw3_async_set_mode(prev_mode);
		iw3_view_items_reset_for_test();
		iw3_view_state_reset();
		iw3_frame_set_window_test_host(NULL, NULL, NULL);
		iw3_ui_test_end(fx);
		return;
	}
	iw3_check(t, iw3_item_set_add(&vs->selected, video) == DD_OK, "video is the only selected source");
	vs->focus_key = video->key;
	items->displayed_kind = video->kind;
	items->displayed_path = video->path;
	iw3_items_show_retro(vs);
	iw3_items_update_transport(vs);
	iw3_frame_set_fullscreen(true);
	const float video_monitor = measure_items_monitor(&fx->window, &items->block, tall);
	const iw3_items_view_block* const block = &items->block;
	const ld_rectf frame = block->fullscreen_video.control.bounds;
	const ld_rectf strip = block->fullscreen_strip.control.bounds;
	const ld_sizef small_tile = block->fullscreen_strip.tile;
	const uint32_t small_count = block->fullscreen_strip.items.shown;
	iw3_check(t, video_monitor == 0.0f && frame.x == 0 && frame.y == 0 && frame.width == 1280 && frame.height == 900,
	          "one video uses the full client instead of the normal preview or audio monitor");
	iw3_check(t,
	          strip.x >= 890 && strip.width >= 365 && strip.width <= 375 && strip.height >= 50 && strip.height <= 75 &&
	              strip.y + strip.height >= 880,
	          "the strip is one horizontal row across the right 30 percent at rest");
	iw3_check(t,
	          block->fullscreen_desc.control.bounds.width == 0 && block->fullscreen_scrubber.control.bounds.x >= 384 &&
	              block->fullscreen_scrubber.control.bounds.width >= 280 &&
	              block->fullscreen_time.control.bounds.x + block->fullscreen_time.control.bounds.width <=
	                  block->fullscreen_scrubber.control.bounds.x &&
	              block->fullscreen_scrubber.control.bounds.x + block->fullscreen_scrubber.control.bounds.width <=
	                  block->fullscreen_total.control.bounds.x &&
	              block->fullscreen_scrubber.control.bounds.y + block->fullscreen_scrubber.control.bounds.height <=
	                  block->fullscreen_title.control.bounds.y,
	          "without description only the center controls and the strip are shown");

	iw3_commands_update_state();
	const ld_rectf exit = block->fullscreen_exit.control.bounds;
	if (DD_EXPECT(t, exit.width > 0.0f && block->fullscreen_zoom.control.bounds.width == 0.0f))
	{
		items_media_button(&fx->window, zoom_centre_of(exit), fx->host.now);
		iw3_check(t, !iw3_frame_is_full_screen() && vs->selected.items.count == 1 && vs->focus_key == video->key,
		          "the exit button returns to Items without changing the selected video");
		iw3_frame_set_fullscreen(true);
		(void)iw3_ui_test_frame(&fx->window);
	}

	const ld_pointf rail = {strip.x + strip.width / 2.0f, strip.y - 2.0f};
	const double clock = fx->host.now;
	zoom_send(&fx->window, (ui_input){.kind = UI_IN_POINTER_DOWN,
	                                  .via = UI_VIA_POINTER,
	                                  .button = UI_POINTER_LEFT,
	                                  .at = rail,
	                                  .time = clock});
	iw3_check(t, block->view.capture == ID_FULLSCREEN_SPLIT, "the rail above the strip takes resize capture");
	fx->host.now = clock + 0.1;
	zoom_send(&fx->window, (ui_input){.kind = UI_IN_POINTER_MOVE,
	                                  .via = UI_VIA_POINTER,
	                                  .at = {rail.x, rail.y - 75},
	                                  .time = fx->host.now});
	zoom_send(&fx->window, (ui_input){.kind = UI_IN_POINTER_UP,
	                                  .via = UI_VIA_POINTER,
	                                  .button = UI_POINTER_LEFT,
	                                  .at = {rail.x, rail.y - 75},
	                                  .time = fx->host.now});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          block->fullscreen_strip.control.bounds.height > strip.height + 50 &&
	              block->fullscreen_video.control.bounds.height == frame.height &&
	              block->fullscreen_strip.tile.height > small_tile.height + 50 &&
	              block->fullscreen_strip.tile.width > small_tile.width &&
	              block->fullscreen_strip.items.shown < small_count,
	          "dragging the rail shows fewer, larger thumbnails without shrinking the video");

	fx->host.now = clock + 4.9;
	ui_window_tick(w, fx->host.now);
	iw3_check(t, (block->fullscreen_strip.control.flags & UI_HIDDEN) == 0,
	          "the strip is still shown before five seconds");
	fx->host.now = clock + 5.25;
	ui_window_tick(w, fx->host.now);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          (block->fullscreen_strip.control.flags & UI_HIDDEN) != 0 &&
	              block->fullscreen_video.control.bounds.height == frame.height,
	          "idle hides the controls for input without moving the media");
	fx->host.now = clock + 5.5;
	zoom_send(&fx->window,
	          (ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {100, 70}, .time = fx->host.now});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          (block->fullscreen_strip.control.live & UI_SHOWN) != 0 &&
	              block->fullscreen_strip.control.bounds.height > strip.height + 50,
	          "movement restores the same resized strip");

	ui_window_resize(w, (ld_size){480, 400}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          block->fullscreen_video.control.bounds.width == 480 &&
	              block->fullscreen_scrubber.control.bounds.width >= 40 &&
	              block->fullscreen_strip.control.bounds.width >= 129,
	          "narrow fullscreen keeps the video full-size, the scrubber usable and the strip inside its third");

	ui_window_resize(w, tall, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	dd_pack pack;
	const ui_snapshot* const snap = take_snapshot(w, &pack);
	const ui_snapshot_node* first = NULL;
	if (snap != NULL)
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
		for (size_t i = 0; i < nodes.len; ++i)
		{
			const ui_snapshot_node* const node = &nodes.p[i];
			if (node->id == ID_FULLSCREEN_STRIP && node->role == UI_ROLE_LIST_ITEM && node->key == video->key)
			{
				first = node;
				break;
			}
		}
	}
	const ui_snapshot_node* const next = snap != NULL ? snap_find_name(snap, "second-video.mp4") : NULL;
	if (DD_EXPECT(t, first != NULL && next != NULL && next->id == ID_FULLSCREEN_STRIP &&
	                     (next->state & UI_STATE_OFFSCREEN) == 0))
	{
		iw3_check(t, next->x > first->x && next->y == first->y, "adjacent thumbnails are laid out horizontally");
		const ld_rectf rail_bounds = block->fullscreen_strip.control.bounds;
		DD_EXPECT_NEAR(t, (double)rail_bounds.x + 0.5 * (double)rail_bounds.width, first->x + 0.5 * first->width, 1.0);
		const ld_pointf at = {(float)next->x + (float)next->width * 0.5f, (float)next->y + (float)next->height * 0.5f};
		zoom_send(&fx->window, (ui_input){.kind = UI_IN_POINTER_DOWN,
		                                  .via = UI_VIA_POINTER,
		                                  .button = UI_POINTER_LEFT,
		                                  .at = at,
		                                  .time = fx->host.now});
		zoom_send(&fx->window, (ui_input){.kind = UI_IN_POINTER_UP,
		                                  .via = UI_VIA_POINTER,
		                                  .button = UI_POINTER_LEFT,
		                                  .at = at,
		                                  .time = fx->host.now});
		iw3_check(t, vs->selected.items.count == 1 && vs->focus_key == next->key,
		          "clicking a strip thumbnail replaces the selection without opening a second item");
	}
	free_snapshot(snap, &pack);
	iw3_frame_set_fullscreen(false);
	iw3_item_set_clear(&vs->selected);
	iw3_view_items_clear_preview();
	iw3_frame_view_changed(previous_view);
	(void)ui_window_set_view(w, IW3_SLOT_CLIENT, NULL, NULL, NULL);
	iw3_async_set_mode(prev_mode);
	iw3_view_items_reset_for_test();
	iw3_view_state_reset();
	iw3_frame_set_window_test_host(NULL, NULL, NULL);
	iw3_ui_test_end(fx);
}

static bool presentation_has_peak(ui_window* window, const char* value)
{
	dd_pack pack;
	const ui_snapshot* snap = take_snapshot(window, &pack);
	const ui_snapshot_node* node = snap != NULL ? snap_find_name(snap, "Audio spectrum") : NULL;
	const bool match = value != NULL ? node != NULL && dd_string_eq(ui_snapshot_string(snap, node->text), iw3_cs(value))
	                                 : snap != NULL && node == NULL;
	free_snapshot(snap, &pack);
	return match;
}

void iw3_test_presentation_audio(dd_test* t)
{
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_view_items_state* items = iw3_items_state();
	const iw3_item song = {.key = 1, .path = DD_STR("first.wav"), .title = DD_STR("first.wav"), .kind = IW3_ITEM_AUDIO};
	const iw3_item next = {.key = 2,
	                       .path = DD_STR("next.flac"),
	                       .title = DD_STR("Next track"),
	                       .kind = IW3_ITEM_AUDIO};
	const ld_size extent = {640, 480};
	const iw3_view_ops* ops = &iw3_view_presentation_ops;
	ui_view* view = ops->view();
	const ui_canvas_state* monitor = NULL;
	const ui_label_state* caption = NULL;
	const char* caption_text = NULL;
	for (uint32_t i = 0; i < view->count; ++i)
	{
		const ui_def* def = &view->def[i];
		if (def->kind == UI_CANVAS)
		{
			monitor = (const ui_canvas_state*)((const uint8_t*)view + def->state);
		}
		else if (def->kind == UI_LABEL)
		{
			caption = (const ui_label_state*)((const uint8_t*)view + def->state);
			caption_text = (const char*)view + def->buffer;
		}
	}
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), extent, 1.0f);
	const bool ready = fx != NULL && monitor != NULL && caption != NULL;
	iw3_check(t, ready, "the synthetic window has the real view controls");
	if (!ready)
	{
		if (fx != NULL)
		{
			iw3_ui_test_end(fx);
		}
		return;
	}
	ui_window* window = fx->window.w;
	static const ui_slot slots[] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(window, (ui_slot_list){slots, 1});
	const bool mounted = ui_window_set_view(window, 1, view, ops->fn, vs) == DD_OK;
	iw3_check(t, mounted, "the real Presentation is mounted");
	if (mounted)
	{
		items->view_state = vs;
		items->displayed_kind = song.kind;
		items->displayed_path = song.path;
		iw3_check(t, iw3_item_set_add(&vs->selected, &song) == DD_OK, "the first sound is selected");
		ops->activate(vs, extent);
		iw3_view_presentation_tick(vs, 10.0, 4.99);
		iw3_check(t, presentation_has_peak(window, "32 bars, peak 0"),
		          "the ordinary sound shows a quiet spectrum before sampling");
		iw3_check(t, (caption->control.flags & UI_HIDDEN) == 0 && strcmp(caption_text, "first.wav") == 0,
		          "the selected filename is the caption while its metadata is loading");
		const txt_date date = txt_date_from_day((txt_day){.year = 2024, .month = 4, .day = 9});
		const iw3_item_metadata metadata = {.title = DD_STR("First track"),
		                                    .taken = (int64_t)((date.intervals - TXT_DATE_OFFSET_1970) /
		                                                       TXT_DATE_INTERVALS_PER_SECOND)};
		iw3_view_items_set_test_metadata(song.path, &metadata);
		iw3_view_presentation_tick(vs, 10.0, 4.99);
		iw3_check(t,
		          (caption->control.flags & UI_HIDDEN) == 0 &&
		              strcmp(caption_text, "9 April 2024 \xC2\xB7 First track") == 0,
		          "the shown sound gets the date and title when its metadata arrives");

		iw3_av_visualizer_frame frame = {0};
		frame.data[0][0] = 42;
		const uint32_t updates = monitor->updates;
		iw3_items_publish_spectrum(song.path, &frame);
		iw3_view_presentation_tick(vs, 10.1, 5.0);
		iw3_check(t, monitor->updates > updates && presentation_has_peak(window, "32 bars, peak 42"),
		          "Presentation's paint path is invalidated and its snapshot reads the latest Items sample");
		iw3_check(t, (caption->control.flags & UI_HIDDEN) != 0,
		          "at five seconds an idle caption hides when no playable session is paused");
		const uint32_t sampled = monitor->updates;
		frame.time += 0.1;
		iw3_items_publish_spectrum(song.path, &frame);
		iw3_view_presentation_tick(vs, 10.2, 0.0);
		iw3_check(t, monitor->updates == sampled, "a new timestamp alone does not repaint the spectrum");
		iw3_check(t, (caption->control.flags & UI_HIDDEN) == 0, "interaction makes the caption visible again");

		iw3_item_set_clear(&vs->selected);
		iw3_check(t, iw3_item_set_add(&vs->selected, &next) == DD_OK, "another sound is selected");
		ops->update_media_elements(vs);
		iw3_check(t, presentation_has_peak(window, NULL) && (caption->control.flags & UI_HIDDEN) != 0,
		          "neither monitor nor caption survives a selection that does not match Items");
		items->displayed_path = next.path;
		iw3_frame_sync_presentation(vs);
		iw3_items_publish_spectrum(song.path, &frame);
		iw3_check(t, presentation_has_peak(window, "32 bars, peak 0") && strcmp(caption_text, "Next track") == 0,
		          "the new source shows a title without a date and refuses a delayed old sample");
		frame.data[1][0] = 73;
		iw3_items_publish_spectrum(next.path, &frame);
		iw3_check(t, presentation_has_peak(window, "32 bars, peak 73"), "the current source supplies its own bars");
		(void)iw3_view_items_stop_media(vs);
		iw3_check(t, presentation_has_peak(window, "32 bars, peak 0"), "stopping clears the old spectrum");

		iw3_check(t, iw3_item_set_add(&vs->selected, &song) == DD_OK, "both sounds are selected");
		iw3_frame_sync_presentation(vs);
		iw3_check(t, presentation_has_peak(window, NULL) && (caption->control.flags & UI_HIDDEN) != 0,
		          "multiple selections never borrow a monitor or caption from one track");
		iw3_item_set_clear(&vs->selected);
		ops->update_media_elements(vs);
		ops->deactivate(vs);
		(void)ui_window_set_view(window, 1, NULL, NULL, NULL);
		iw3_view_items_reset_for_test();
		items->view_state = NULL;
		items->displayed_path = iw3_string_empty();
		items->displayed_kind = IW3_ITEM_OTHER;
		iw3_view_state_reset();
	}
	iw3_ui_test_end(fx);
}

/* ---- test_zoom_views ----------------------------------------------------------------------------------------- */

void iw3_test_zoom_views(dd_test* t)
{
	iw3_section(t, "A pressed photo shows at 100% across the whole view, and the other screen zooms apart");
	zoom_rig r;
	const bool ready = zoom_rig_begin(&r, t);
	iw3_check(t, ready, "a photo is listed, read and shown fitted");
	if (ready)
	{
		iw3_ui_test_window* win = &r.mw.ui_fx->window;
		const ld_rectf pane = iw3_view_items_viewer_bounds_for_tests();
		iw3_check(t, iw3_view_items_fit() && pane.width > 0.0f && pane.height > 0.0f && pane.width < 1000.0f,
		          "fitted, the photo is a pane beside the items");

		ld_pointf at = zoom_centre_of(pane);
		zoom_press(&r, win, at);
		iw3_check(t, iw3_view_items_temporary_zoom(), "a press on it zooms it");
		iw3_check(t, zoom_fills(iw3_view_items_viewer_bounds_for_tests(), 1000.0f, 700.0f),
		          "across the whole client area");
		zoom_release(&r, win, at, 0.1);
		zoom_settle(&r);
		iw3_check(t, !iw3_view_items_temporary_zoom() && iw3_view_items_zoomed_in(), "a click keeps it zoomed");
		iw3_check(t, iw3_view_items_zoom_percent() == 100, "at 100%");
		iw3_check(t, zoom_fills(iw3_view_items_viewer_bounds_for_tests(), 1000.0f, 700.0f),
		          "still across the whole client area");

		iw3_view_items_set_fit(r.vs, true);
		iw3_frame_set_fullscreen(true);
		zoom_settle(&r);
		at = zoom_centre_of(iw3_view_items_viewer_bounds_for_tests());
		zoom_press(&r, win, at);
		iw3_check(t,
		          iw3_frame_is_full_screen() && iw3_view_items_temporary_zoom() &&
		              zoom_fills(iw3_view_items_viewer_bounds_for_tests(), 1000.0f, 700.0f),
		          "in fullscreen a press shows the photo across the whole screen");
		iw3_check(t, iw3_view_items_fit(), "while the zoom waits for the press to end");
		zoom_release(&r, win, at, 0.1);
		zoom_settle(&r);
		iw3_check(t,
		          !iw3_view_items_temporary_zoom() && iw3_view_items_zoom_percent() == 100 &&
		              zoom_fills(iw3_view_items_viewer_bounds_for_tests(), 1000.0f, 700.0f),
		          "a click keeps it at 100%, filling the screen");

		iw3_frame_set_fullscreen(false);
		iw3_view_items_set_fit(r.vs, true);
		zoom_settle(&r);
		const bool other = zoom_other_begin(&r);
		const ld_rectf viewport = iw3_view_presentation_viewer_bounds_for_tests();
		const int32_t fit_percent = (int32_t)lround(
			100.0 * fmin((double)viewport.width / ZOOM_PHOTO_WIDTH, (double)viewport.height / ZOOM_PHOTO_HEIGHT));
		iw3_check(t,
		          other && viewport.width > 0.0f && viewport.height > 0.0f && viewport.height < ZOOM_OTHER_HEIGHT &&
		              iw3_view_presentation_zoom_percent(r.vs) == fit_percent,
		          "the other screen fits the photo in the viewport below the space reserved for its caption");
		if (other)
		{
			iw3_view_items_zoom_scale(r.vs, 2.0);
			zoom_settle(&r);
			iw3_check(t,
			          iw3_view_items_zoom_percent() == 200 && iw3_view_presentation_zoom_percent(r.vs) == fit_percent,
			          "zooming the window leaves the other screen fitted");
			iw3_view_items_set_fit(r.vs, true);
			zoom_settle(&r);

			iw3_ui_test_window* screen = &r.other->window;
			const ld_pointf on_screen = zoom_centre_of(iw3_view_presentation_viewer_bounds_for_tests());
			zoom_press(&r, screen, on_screen);
			zoom_release(&r, screen, on_screen, 0.1);
			zoom_settle(&r);
			iw3_check(t, iw3_view_presentation_zoom_percent(r.vs) == 100,
			          "a click on the other screen shows the photo at 100% there");
			iw3_check(t, iw3_view_items_fit(), "and leaves the window fitted");

			iw3_zoom_view_state_fit(&r.vs->common_display_state.other_zoom);
			zoom_settle(&r);
			zoom_wheel(&r, screen, on_screen);
			zoom_settle(&r);
			const int32_t first = iw3_view_presentation_zoom_percent(r.vs);
			iw3_check(t, iw3_view_presentation_zoomed_in(r.vs) && first > fit_percent,
			          "a notch of the wheel zooms it in");
			zoom_wheel(&r, screen, on_screen);
			zoom_settle(&r);
			iw3_check(t, iw3_view_presentation_zoom_percent(r.vs) > first, "and another further");
			iw3_check(t, iw3_view_items_fit(), "while the window stays fitted");
		}
	}
	zoom_rig_end(&r);
}

/* ---- test_zoom_navigator ------------------------------------------------------------------------------------- */

/* A click on the middle of part, and what the app does once the zoom has moved. */
static void zoom_nav_click(zoom_rig* r, iw3_ui_test_window* tw, ld_rectf viewer, ld_rectf part)
{
	const ld_pointf at = zoom_nav_point(viewer, part, 0.5f, 0.5f);
	zoom_press(r, tw, at);
	zoom_release(r, tw, at, 0.05);
	zoom_settle(r);
}

void iw3_test_zoom_navigator(dd_test* t)
{
	iw3_section(t, "The zoom navigator shows the scale and the part of the photo shown, at its top right");
	zoom_rig r;
	const bool ready = zoom_rig_begin(&r, t);
	iw3_check(t, ready, "a photo is listed, read and shown fitted");
	if (ready)
	{
		iw3_ui_test_window* win = &r.mw.ui_fx->window;
		const iw3_zoom_nav* nav = iw3_view_items_zoom_nav_for_tests();
		const ui_viewer_state* v = iw3_view_items_zoom_viewer_for_tests();
		iw3_check(t, !nav->shown && zoom_rect_empty(v->hold),
		          "a fitted photo shows no navigator, and the viewer holds nothing back");

		iw3_view_items_zoom_scale(r.vs, 1.0);
		zoom_settle(&r);
		const ld_rectf viewer = iw3_view_items_viewer_bounds_for_tests();
		const iw3_zoom_overlay_layout* lay = &nav->layout;
		iw3_check(t, nav->shown && !nav->readout_only, "a zoomed photo shows the navigator, with its buttons");
		iw3_check(t,
		          !zoom_rect_empty(lay->fit) && !zoom_rect_empty(lay->out) && !zoom_rect_empty(lay->actual) &&
		              !zoom_rect_empty(lay->in) && !zoom_rect_empty(lay->options),
		          "fit, out, 100%, in and the menu of scales");
		iw3_check(t, !zoom_rect_empty(lay->navigator) && lay->navigator.y >= lay->label.y + lay->label.height,
		          "and the photo small under them");
		iw3_check(t,
		          fabsf(viewer.width - 8.0f - (lay->label.x + lay->label.width)) <= 1.0f &&
		              fabsf(lay->label.y - 8.0f) <= 1.0f,
		          "at the photo's top right");
		iw3_check(t, !zoom_rect_empty(v->hold), "where the viewer leaves the pointer to it");

		iw3_setting()->zoom_navigator = IW3_ZOOM_NAVIGATOR_MODE_OFF;
		zoom_settle(&r);
		iw3_check(t, !nav->shown && zoom_rect_empty(v->hold),
		          "with the setting off it goes, and the viewer holds nothing back");
		iw3_setting()->zoom_navigator = IW3_ZOOM_NAVIGATOR_MODE_PINNED;
		zoom_settle(&r);

		iw3_section(t, "A press on the navigator's photo looks there");
		const ld_pointf look = zoom_nav_point(viewer, lay->navigator, 0.1f, 0.1f);
		zoom_press(&r, win, look);
		iw3_check(t, r.mw.ui_fx->host.cursor == (uint32_t)UI_CURSOR_MOVE,
		          "the pointer over the photo shows that it moves the view");
		iw3_check(t, !iw3_view_items_temporary_zoom(), "and a press there is not one on the photo");
		zoom_release(&r, win, look, 0.1);
		zoom_settle(&r);
		const ld_pointf centre = iw3_view_items_zoom_center_for_tests();
		iw3_check(t, centre.x < 0.45f && centre.y < 0.45f, "it looks towards the photo's top left");
		iw3_check(t, iw3_view_items_zoom_percent() == 100 && !iw3_view_items_temporary_zoom(), "at the same scale");

		iw3_section(t, "The navigator's buttons zoom");
		const ld_pointf over_in = zoom_nav_point(viewer, lay->in, 0.5f, 0.5f);
		zoom_send(win,
		          (ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = over_in, .time = r.clock + 0.5});
		zoom_send(win, (ui_input){.kind = UI_IN_POINTER_MOVE,
		                          .via = UI_VIA_POINTER,
		                          .at = {over_in.x + 1.0f, over_in.y},
		                          .time = r.clock + 0.6});
		iw3_check(t, r.mw.ui_fx->host.cursor == (uint32_t)UI_CURSOR_LINK, "the pointer over a button is a link");
		zoom_nav_click(&r, win, viewer, lay->in);
		const int32_t zoomed = iw3_view_items_zoom_percent();
		iw3_check(t, zoomed > 100, "in zooms in");
		zoom_nav_click(&r, win, viewer, lay->out);
		iw3_check(t, iw3_view_items_zoom_percent() < zoomed, "out zooms out");
		zoom_nav_click(&r, win, viewer, lay->in);
		zoom_nav_click(&r, win, viewer, lay->actual);
		iw3_check(t, iw3_view_items_zoom_percent() == 100, "100% shows the photo at full size");
		zoom_nav_click(&r, win, viewer, lay->fit);
		iw3_check(t, iw3_view_items_fit() && !iw3_view_items_zoomed_in(), "fit fits the photo");
		iw3_check(t, !nav->shown, "and the navigator goes");

		iw3_section(t, "A press on the photo shows its scale alone");
		const ld_pointf on_photo = zoom_centre_of(iw3_view_items_viewer_bounds_for_tests());
		zoom_press(&r, win, on_photo);
		(void)iw3_ui_test_frame(win);
		iw3_check(t, iw3_view_items_temporary_zoom() && nav->shown && nav->inspect && nav->readout_only,
		          "while a press shows the photo at 100%, the navigator shows its scale");
		iw3_check(t, zoom_rect_empty(lay->fit) && !zoom_rect_empty(lay->label), "without the buttons");
		zoom_release(&r, win, on_photo, 0.1);
		zoom_settle(&r);

		iw3_section(t, "The zoom menu's scales");
		iw3_check(t, iw3_commands_run(IW3_CMD_MENU_ZOOM, 200), "the menu's 200% runs");
		zoom_settle(&r);
		iw3_check(t, iw3_view_items_zoom_percent() == 200 && nav->shown,
		          "and shows the photo at 200%, with the navigator");

		iw3_section(t, "The other screen's navigator");
		iw3_view_items_set_fit(r.vs, true);
		zoom_settle(&r);
		const bool other = zoom_other_begin(&r);
		const iw3_zoom_nav* other_nav = iw3_view_presentation_zoom_nav_for_tests();
		iw3_check(t, other && !other_nav->shown, "fitted, the other screen shows no navigator");
		if (other)
		{
			iw3_ui_test_window* screen = &r.other->window;
			const ld_rectf shown = iw3_view_presentation_viewer_bounds_for_tests();
			zoom_wheel(&r, screen, zoom_centre_of(shown));
			zoom_settle(&r);
			const iw3_zoom_overlay_layout* other_lay = &other_nav->layout;
			iw3_check(t, other_nav->shown && other_nav->other_screen && other_nav->readout_only,
			          "zoomed, it shows the other screen's scale");
			iw3_check(t,
			          zoom_rect_empty(other_lay->fit) && zoom_rect_empty(other_lay->in) &&
			              !zoom_rect_empty(other_lay->navigator),
			          "and the photo small, without the buttons");

			bool close_shown = false;
			ld_rectf close = {0};
			iw3_view_presentation_close_for_tests(&close_shown, &close);
			const ld_rectf moved = iw3_view_presentation_viewer_bounds_for_tests();
			iw3_check(t, close_shown && fabsf(moved.y - shown.y) <= 0.5f && fabsf(moved.height - shown.height) <= 0.5f,
			          "the pointer showed Close over the photo, which stayed where it was");
			iw3_check(t, shown.y + other_lay->label.y >= close.y + close.height,
			          "the navigator's scale is below Close");

			const ld_pointf before = iw3_zoom_view_state_center(&r.vs->common_display_state.other_zoom);
			const ld_pointf there = zoom_nav_point(shown, other_lay->navigator, 0.1f, 0.1f);
			zoom_press(&r, screen, there);
			zoom_release(&r, screen, there, 0.1);
			zoom_settle(&r);
			const ld_pointf after = iw3_zoom_view_state_center(&r.vs->common_display_state.other_zoom);
			iw3_check(t, after.x <= before.x + 1e-6f && after.y < before.y - 1e-6f,
			          "a press on the photo's top left looks towards it");
			iw3_check(t, iw3_view_items_fit(), "and leaves the window fitted");
			iw3_view_presentation_ops.deactivate(r.vs);
			iw3_check(t, !other_nav->shown, "leaving the other screen hides it");
			zoom_other_end(&r);
		}
	}
	zoom_rig_end(&r);
}
