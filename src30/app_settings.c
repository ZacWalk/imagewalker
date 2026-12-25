// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Application settings persistence over sys/settings.h and pf_settings().
// The main-window preferences come from MainWindow.cpp; section clearing comes from Settings.cpp.

#include "app_settings.h"

#include "app_util.h"
#include "app_version.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/sys/heap.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/date.h"

#include <stdio.h>

static iw3_settings g_settings;
static bool g_settings_initialized;
static char s_settings_folder_override[IW3_PATH_CAP];
static size_t s_settings_folder_override_len;
static sys_settings* s_override_store;
static void* s_override_store_block;
static void* s_override_overlay_block;
static size_t s_override_block_size;
static bool s_override_transient;

static void override_store_close(void)
{
	if (s_override_overlay_block != NULL)
	{
		dd_free(sys_heap_allocator(), s_override_overlay_block, s_override_block_size);
		s_override_overlay_block = NULL;
	}
	if (s_override_store_block != NULL)
	{
		dd_free(sys_heap_allocator(), s_override_store_block, s_override_block_size);
		s_override_store_block = NULL;
	}
	s_override_block_size = 0;
	s_override_store = NULL;
}

sys_settings* iw3_settings_store(void)
{
	if (s_settings_folder_override_len == 0)
	{
		return pf_settings();
	}
	if (s_override_store != NULL)
	{
		return s_override_store;
	}
	char path_buf[IW3_PATH_CAP];
	const dd_string folder = dd_string_make((const uint8_t*)s_settings_folder_override, s_settings_folder_override_len);
	const dd_string ini_path = iw3_path_combine(folder, iw3_cs("imagewalker30.ini"),
	                                            dd_slice_of(path_buf, sizeof path_buf));
	if (ini_path.len == 0)
	{
		iw3_log(iw3_cs("settings"), iw3_cs("The private settings path does not fit."));
		return NULL;
	}
	dd_error err = {0};
	if (sys_dir_create_chain(folder, &err) != DD_OK)
	{
		iw3_log(iw3_cs("settings"), iw3_cs(err.text));
		return NULL;
	}

	const sys_settings_config cfg = {.max_entries = 1024, .max_bytes = 64 * 1024, .alloc = sys_heap_allocator()};
	const size_t sz = sys_settings_size(&cfg);
	s_override_store_block = dd_alloc(sys_heap_allocator(), sz);
	if (s_override_store_block == NULL)
	{
		iw3_log(iw3_cs("settings"), iw3_cs("Could not allocate the private settings store."));
		return NULL;
	}
	s_override_block_size = sz;
	sys_settings* store = NULL;
	dd_status st = sys_settings_open_profile(dd_slice_u8_make(s_override_store_block, sz), &cfg, ini_path, &store,
	                                         &err);
	if (st == DD_UNSUPPORTED)
	{
		st = sys_settings_open_ini(dd_slice_u8_make(s_override_store_block, sz), &cfg, ini_path, &store, &err);
	}
	if (st != DD_OK)
	{
		iw3_log(iw3_cs("settings"), iw3_cs(err.text));
		override_store_close();
		return NULL;
	}
	if (!s_override_transient)
	{
		s_override_store = store;
		return store;
	}
	s_override_overlay_block = dd_alloc(sys_heap_allocator(), sz);
	if (s_override_overlay_block == NULL || sys_settings_open_overlay(dd_slice_u8_make(s_override_overlay_block, sz),
	                                                                  &cfg, store, &s_override_store) != DD_OK)
	{
		iw3_log(iw3_cs("settings"), iw3_cs("Could not allocate the transient private settings store."));
		override_store_close();
	}
	return s_override_store;
}

static const dd_string s_section_main = DD_STR("ImageWalker30");
static const dd_string s_section_recent = DD_STR("RecentTransferFolders");
static const dd_string s_section_shortcuts = DD_STR("Shortcuts");
static const dd_string s_section_convert = DD_STR("Convert");
static const dd_string s_section_edit = DD_STR("Edit");

static void settings_set_defaults(iw3_settings* s)
{
	iw3_array_free(&s->recent_transfer_folders);
	iw3_array_free(&s->pinned_folders);
	memset(s, 0, sizeof *s);

	iw3_array_init(&s->recent_transfer_folders, sizeof(dd_string));
	iw3_array_init(&s->pinned_folders, sizeof(dd_string));

	s->show_tree = true;
	s->folder_tree_width = 230;
	s->fit_image = true;
	s->verbose_metadata = false;
	s->splitter_position = -1;
	s->detail_kinds = 0u;
	s->show_other_screen = false;
	s->thumbnail_size = 128;
	s->paste_image_format = 0;
	s->photos_only = false;
	s->sort_field = 0;
	s->show_mode_bar = true;
	s->open_destination_after_transfer = false;
	s->appearance = IW3_APPEARANCE_SYSTEM;
	s->check_for_updates = true;
	s->send_crash_reports = true;
	(void)iw3_text_copy(dd_slice_of(s->available_version, sizeof s->available_version), iw3_app_version_text());
	s->min_show_update_day = 0;
	s->first_run_today = true;
	s->first_run_ever = true;
	s->media_volume = 100;
	s->media_muted = false;
	s->auto_play = false;
	s->auto_advance = false;
	s->resume_playback = true;
	s->repeat = 0;
	s->zoom_navigator = IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE;

	s->convert.jpeg_quality = 85;
	s->convert.webp_quality = 85;
	s->convert.webp_lossless = false;
	s->convert.jxl_quality = 85;
	s->convert.jxl_lossless = false;
	s->convert.avif_quality = 75;
	s->convert.avif_lossless = false;

	s->edit.jpeg_quality = 90;
	s->edit.webp_quality = 90;
	s->edit.webp_lossless = false;
	s->edit.jxl_quality = 90;
	s->edit.jxl_lossless = false;
	s->edit.avif_quality = 80;
	s->edit.avif_lossless = false;
	s->edit.media_index_first = true;
	s->edit.media_repair = false;
}

iw3_settings* iw3_setting(void)
{
	if (!g_settings_initialized)
	{
		settings_set_defaults(&g_settings);
		g_settings_initialized = true;
	}
	return &g_settings;
}

void iw3_settings_reset(void)
{
	settings_set_defaults(&g_settings);
	g_settings_initialized = true;
}

static bool read_bool(const sys_settings* store, dd_string section, const char* key, bool fallback)
{
	bool v = fallback;
	if (!sys_settings_get_bool(store, section, iw3_cs(key), &v))
	{
		return fallback;
	}
	return v;
}

static int32_t read_i32(const sys_settings* store, dd_string section, const char* key, int32_t fallback)
{
	int32_t v = fallback;
	if (!sys_settings_get_i32(store, section, iw3_cs(key), &v))
	{
		return fallback;
	}
	return v;
}

static void read_text(const sys_settings* store, dd_string section, const char* key, dd_slice_u8 out,
                      dd_string fallback)
{
	dd_string v = iw3_string_empty();
	const dd_status st = sys_settings_get_text(store, section, iw3_cs(key), out, &v, NULL);
	if (st == DD_OK)
	{
		if (v.len < out.len)
		{
			out.p[v.len] = 0;
		}
		else if (out.len > 0)
		{
			out.p[out.len - 1u] = 0;
		}
		return;
	}
	(void)iw3_text_copy(out, fallback);
}

static bool array_contains_path(const iw3_array* arr, dd_string path)
{
	for (size_t i = 0; i < arr->count; i++)
	{
		const dd_string* existing = (const dd_string*)iw3_array_at(arr, i);
		if (iw3_path_equal(*existing, path))
		{
			return true;
		}
	}
	return false;
}

void iw3_settings_read(void)
{
	iw3_settings* s = iw3_setting();
	const sys_settings* store = iw3_settings_store();
	if (store == NULL)
	{
		return;
	}

	s->show_tree = read_bool(store, s_section_main, "ShowFolderTree", true);
	s->folder_tree_width = iw3_clamp_i32(read_i32(store, s_section_main, "FolderTreeWidth", 230), 140, 1000);
	s->fit_image = read_bool(store, s_section_main, "FitImage", true);
	s->verbose_metadata = read_bool(store, s_section_main, "VerboseMetadata", false);
	s->splitter_position = read_i32(store, s_section_main, "SplitterPosition", -1);

	const int32_t saved_detail_kinds = read_i32(store, s_section_main, "DetailKinds", -1);
	if (saved_detail_kinds >= 0)
	{
		s->detail_kinds = (uint32_t)saved_detail_kinds & IW3_DETAIL_ALL_KINDS;
	}
	else
	{
		s->detail_kinds = (read_i32(store, s_section_main, "ViewMode", 1) == 0) ? IW3_DETAIL_ALL_KINDS : 0u;
	}

	s->show_other_screen = read_bool(store, s_section_main, "ShowOtherScreen", false);
	s->thumbnail_size = iw3_clamp_i32(read_i32(store, s_section_main, "ThumbnailSize", 128), 64, 256);
	s->paste_image_format = iw3_clamp_i32(read_i32(store, s_section_main, "PasteImageFormat", 0), 0, 4);
	s->photos_only = read_bool(store, s_section_main, "PhotosOnly", false);
	s->sort_field = iw3_clamp_i32(read_i32(store, s_section_main, "SortField", 0), 0, 5);
	s->show_mode_bar = read_bool(store, s_section_main, "ShowModeBar", true);
	s->open_destination_after_transfer = read_bool(store, s_section_main, "OpenDestinationAfterTransfer", false);
	s->appearance = (iw3_appearance)iw3_clamp_i32(read_i32(store, s_section_main, "Appearance", 0), 0, 2);

	read_text(store, s_section_main, "LastTransferFolder",
	          dd_slice_of(s->last_transfer_folder, sizeof s->last_transfer_folder), iw3_string_empty());
	read_text(store, s_section_main, "LastFolder", dd_slice_of(s->last_folder, sizeof s->last_folder),
	          iw3_string_empty());

	iw3_array_clear(&s->recent_transfer_folders);
	for (size_t i = 0; i < IW3_RECENT_TRANSFER_MAX; i++)
	{
		char key[32];
		(void)snprintf(key, sizeof key, "Path%zu", i);
		char path_buf[IW3_PATH_CAP];
		dd_string text = iw3_string_empty();
		if (sys_settings_get_text(store, s_section_recent, iw3_cs(key), dd_slice_of(path_buf, sizeof path_buf), &text,
		                          NULL) == DD_OK &&
		    text.len > 0)
		{
			if (!array_contains_path(&s->recent_transfer_folders, text))
			{
				const dd_string interned = iw3_intern(text);
				dd_string* slot = (dd_string*)iw3_array_push(&s->recent_transfer_folders);
				if (slot != NULL)
				{
					*slot = interned;
				}
			}
		}
	}
	if (s->recent_transfer_folders.count == 0 && s->last_transfer_folder[0] != 0)
	{
		const dd_string last = iw3_intern(
			iw3_text_of((dd_view_u8){(const uint8_t*)s->last_transfer_folder, sizeof s->last_transfer_folder}));
		dd_string* slot = (dd_string*)iw3_array_push(&s->recent_transfer_folders);
		if (slot != NULL)
		{
			*slot = last;
		}
	}

	iw3_array_clear(&s->pinned_folders);
	for (size_t i = 0; i < IW3_SHORTCUT_MAX; i++)
	{
		char key[32];
		(void)snprintf(key, sizeof key, "Path%zu", i);
		char path_buf[IW3_PATH_CAP];
		dd_string text = iw3_string_empty();
		if (sys_settings_get_text(store, s_section_shortcuts, iw3_cs(key), dd_slice_of(path_buf, sizeof path_buf),
		                          &text, NULL) == DD_OK &&
		    text.len > 0)
		{
			const dd_string interned = iw3_intern(text);
			dd_string* slot = (dd_string*)iw3_array_push(&s->pinned_folders);
			if (slot != NULL)
			{
				*slot = interned;
			}
		}
	}

	s->check_for_updates = read_bool(store, s_section_main, "CheckForUpdates", true);
	s->send_crash_reports = read_bool(store, s_section_main, "SendCrashReports", true);
	read_text(store, s_section_main, "AvailableVersion", dd_slice_of(s->available_version, sizeof s->available_version),
	          iw3_app_version_text());
	s->min_show_update_day = read_i32(store, s_section_main, "MinShowUpdateDay", 0);

	const int32_t last_run_day = read_i32(store, s_section_main, "LastRunDay", 0);
	const int64_t now = sys_utc_now();
	const int32_t today = now > 0 ? (int32_t)txt_date_to_days((txt_date){(uint64_t)now}) : 0;
	s->first_run_today = (last_run_day != today);
	s->first_run_ever = read_bool(store, s_section_main, "FirstRunEver", true);

	s->media_volume = iw3_clamp_i32(read_i32(store, s_section_main, "MediaVolume", 100), 0, 200);
	s->media_muted = read_bool(store, s_section_main, "MediaMuted", false);
	s->auto_play = read_bool(store, s_section_main, "AutoPlay", false);
	s->auto_advance = read_bool(store, s_section_main, "AutoAdvance", false);
	s->resume_playback = read_bool(store, s_section_main, "ResumePlayback", true);
	s->repeat = iw3_clamp_i32(read_i32(store, s_section_main, "Repeat", 0), 0, 2);
	read_text(store, s_section_main, "SoundDevice", dd_slice_of(s->sound_device, sizeof s->sound_device),
	          iw3_string_empty());
	s->zoom_navigator = read_i32(store, s_section_main, "ZoomNavigator", 0) == (int32_t)IW3_ZOOM_NAVIGATOR_MODE_OFF
	                        ? IW3_ZOOM_NAVIGATOR_MODE_OFF
	                        : IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE;

	s->convert.jpeg_quality = iw3_clamp_i32(read_i32(store, s_section_convert, "JpegQuality", 85), 1, 100);
	s->convert.webp_quality = iw3_clamp_i32(read_i32(store, s_section_convert, "WebpQuality", 85), 1, 100);
	s->convert.webp_lossless = read_bool(store, s_section_convert, "WebpLossless", false);
	s->convert.jxl_quality = iw3_clamp_i32(read_i32(store, s_section_convert, "JxlQuality", 85), 1, 100);
	s->convert.jxl_lossless = read_bool(store, s_section_convert, "JxlLossless", false);
	s->convert.avif_quality = iw3_clamp_i32(read_i32(store, s_section_convert, "AvifQuality", 75), 1, 100);
	s->convert.avif_lossless = read_bool(store, s_section_convert, "AvifLossless", false);

	s->edit.jpeg_quality = iw3_clamp_i32(read_i32(store, s_section_edit, "JpegQuality", 90), 1, 100);
	s->edit.webp_quality = iw3_clamp_i32(read_i32(store, s_section_edit, "WebpQuality", 90), 1, 100);
	s->edit.webp_lossless = read_bool(store, s_section_edit, "WebpLossless", false);
	s->edit.jxl_quality = iw3_clamp_i32(read_i32(store, s_section_edit, "JxlQuality", 90), 1, 100);
	s->edit.jxl_lossless = read_bool(store, s_section_edit, "JxlLossless", false);
	s->edit.avif_quality = iw3_clamp_i32(read_i32(store, s_section_edit, "AvifQuality", 80), 1, 100);
	s->edit.avif_lossless = read_bool(store, s_section_edit, "AvifLossless", false);
	s->edit.media_index_first = read_bool(store, s_section_edit, "MediaIndexFirst", true);
	s->edit.media_repair = read_bool(store, s_section_edit, "MediaRepair", false);
}

void iw3_settings_write(void)
{
	const iw3_settings* s = iw3_setting();
	sys_settings* store = iw3_settings_store();
	if (store == NULL)
	{
		return;
	}

	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("ShowFolderTree"), s->show_tree);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("FolderTreeWidth"), s->folder_tree_width);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("FitImage"), s->fit_image);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("VerboseMetadata"), s->verbose_metadata);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("DetailKinds"), (int32_t)s->detail_kinds);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("ShowOtherScreen"), s->show_other_screen);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("ThumbnailSize"), s->thumbnail_size);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("PasteImageFormat"), s->paste_image_format);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("PhotosOnly"), s->photos_only);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("SortField"), s->sort_field);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("SplitterPosition"), s->splitter_position);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("ShowModeBar"), s->show_mode_bar);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("OpenDestinationAfterTransfer"),
	                            s->open_destination_after_transfer);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("Appearance"), (int32_t)s->appearance);
	(void)sys_settings_set_text(store, s_section_main, iw3_cs("LastTransferFolder"),
	                            iw3_text_of((dd_view_u8){(const uint8_t*)s->last_transfer_folder,
	                                                     sizeof s->last_transfer_folder}));

	iw3_settings_clear_section(s_section_recent);
	const size_t recent_limit = iw3_min_size(s->recent_transfer_folders.count, IW3_RECENT_TRANSFER_MAX);
	for (size_t i = 0; i < recent_limit; i++)
	{
		char key[32];
		(void)snprintf(key, sizeof key, "Path%zu", i);
		const dd_string* path = (const dd_string*)iw3_array_at(&s->recent_transfer_folders, i);
		(void)sys_settings_set_text(store, s_section_recent, iw3_cs(key), *path);
	}

	iw3_settings_clear_section(s_section_shortcuts);
	const size_t shortcut_limit = iw3_min_size(s->pinned_folders.count, IW3_SHORTCUT_MAX);
	for (size_t i = 0; i < shortcut_limit; i++)
	{
		char key[32];
		(void)snprintf(key, sizeof key, "Path%zu", i);
		const dd_string* path = (const dd_string*)iw3_array_at(&s->pinned_folders, i);
		(void)sys_settings_set_text(store, s_section_shortcuts, iw3_cs(key), *path);
	}

	(void)sys_settings_set_text(store, s_section_main, iw3_cs("LastFolder"),
	                            iw3_text_of((dd_view_u8){(const uint8_t*)s->last_folder, sizeof s->last_folder}));
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("CheckForUpdates"), s->check_for_updates);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("SendCrashReports"), s->send_crash_reports);
	(void)sys_settings_set_text(store, s_section_main, iw3_cs("AvailableVersion"),
	                            iw3_text_of(
									(dd_view_u8){(const uint8_t*)s->available_version, sizeof s->available_version}));
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("MinShowUpdateDay"), s->min_show_update_day);

	const int64_t now = sys_utc_now();
	const int32_t today = now > 0 ? (int32_t)txt_date_to_days((txt_date){(uint64_t)now}) : 0;
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("LastRunDay"), today);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("FirstRunEver"), s->first_run_ever);

	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("MediaVolume"), s->media_volume);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("MediaMuted"), s->media_muted);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("AutoPlay"), s->auto_play);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("AutoAdvance"), s->auto_advance);
	(void)sys_settings_set_bool(store, s_section_main, iw3_cs("ResumePlayback"), s->resume_playback);
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("Repeat"), s->repeat);
	(void)sys_settings_set_text(store, s_section_main, iw3_cs("SoundDevice"),
	                            iw3_text_of((dd_view_u8){(const uint8_t*)s->sound_device, sizeof s->sound_device}));
	(void)sys_settings_set_i32(store, s_section_main, iw3_cs("ZoomNavigator"), (int32_t)s->zoom_navigator);

	(void)sys_settings_set_i32(store, s_section_convert, iw3_cs("JpegQuality"), s->convert.jpeg_quality);
	(void)sys_settings_set_i32(store, s_section_convert, iw3_cs("WebpQuality"), s->convert.webp_quality);
	(void)sys_settings_set_bool(store, s_section_convert, iw3_cs("WebpLossless"), s->convert.webp_lossless);
	(void)sys_settings_set_i32(store, s_section_convert, iw3_cs("JxlQuality"), s->convert.jxl_quality);
	(void)sys_settings_set_bool(store, s_section_convert, iw3_cs("JxlLossless"), s->convert.jxl_lossless);
	(void)sys_settings_set_i32(store, s_section_convert, iw3_cs("AvifQuality"), s->convert.avif_quality);
	(void)sys_settings_set_bool(store, s_section_convert, iw3_cs("AvifLossless"), s->convert.avif_lossless);

	(void)sys_settings_set_i32(store, s_section_edit, iw3_cs("JpegQuality"), s->edit.jpeg_quality);
	(void)sys_settings_set_i32(store, s_section_edit, iw3_cs("WebpQuality"), s->edit.webp_quality);
	(void)sys_settings_set_bool(store, s_section_edit, iw3_cs("WebpLossless"), s->edit.webp_lossless);
	(void)sys_settings_set_i32(store, s_section_edit, iw3_cs("JxlQuality"), s->edit.jxl_quality);
	(void)sys_settings_set_bool(store, s_section_edit, iw3_cs("JxlLossless"), s->edit.jxl_lossless);
	(void)sys_settings_set_i32(store, s_section_edit, iw3_cs("AvifQuality"), s->edit.avif_quality);
	(void)sys_settings_set_bool(store, s_section_edit, iw3_cs("AvifLossless"), s->edit.avif_lossless);
	(void)sys_settings_set_bool(store, s_section_edit, iw3_cs("MediaIndexFirst"), s->edit.media_index_first);
	(void)sys_settings_set_bool(store, s_section_edit, iw3_cs("MediaRepair"), s->edit.media_repair);
}

dd_string iw3_settings_folder(dd_slice_u8 out)
{
	if (s_settings_folder_override_len > 0)
	{
		return iw3_text_copy(out, dd_string_make((const uint8_t*)s_settings_folder_override,
		                                         s_settings_folder_override_len));
	}
	dd_string folder = iw3_string_empty();
	if (sys_folder_path(SYS_FOLDER_EXECUTABLE, out, &folder, NULL) == DD_OK && folder.len > 0)
	{
		return folder;
	}
	if (sys_folder_path(SYS_FOLDER_CURRENT, out, &folder, NULL) == DD_OK)
	{
		return folder;
	}
	return iw3_text_copy(out, iw3_string_empty());
}

void iw3_settings_use_folder(dd_string folder, bool transient)
{
	override_store_close();
	iw3_settings_reset();
	s_override_transient = transient;
	if (folder.len == 0)
	{
		s_settings_folder_override[0] = '\0';
		s_settings_folder_override_len = 0;
		return;
	}
	const dd_string copied = iw3_text_copy(dd_slice_of(s_settings_folder_override, sizeof s_settings_folder_override),
	                                       folder);
	s_settings_folder_override_len = copied.len;
}

static void clear_if_nonempty(sys_settings* store, dd_string section, dd_string key)
{
	char buf[256];
	dd_string val = iw3_string_empty();
	size_t needed = 0;
	const dd_status st = sys_settings_get_text(store, section, key, dd_slice_of(buf, sizeof buf), &val, &needed);
	if ((st == DD_OK && val.len > 0) || (st == DD_TOO_SMALL && needed > 0))
	{
		(void)sys_settings_set_text(store, section, key, iw3_string_empty());
	}
}

void iw3_settings_clear_section(dd_string section)
{
	sys_settings* store = iw3_settings_store();
	if (store == NULL)
	{
		return;
	}

	static const char* const fixed_keys[] = {"WholeCollection", "CollectionCount", "WindowLeft", "WindowTop",
	                                         "WindowWidth",     "WindowHeight",    "Maximized",  "ShowFolderTree",
	                                         "FolderTreeWidth", "ThumbnailSize",   "ViewMode",   "FitImage",
	                                         "PasteImageFormat"};

	for (int32_t i = 0; i < 256; i++)
	{
		char key[32];
		(void)snprintf(key, sizeof key, "Path%" PRId32, i);
		clear_if_nonempty(store, section, iw3_cs(key));
		(void)snprintf(key, sizeof key, "Collection%" PRId32, i);
		clear_if_nonempty(store, section, iw3_cs(key));
	}

	for (size_t i = 0; i < sizeof fixed_keys / sizeof fixed_keys[0]; i++)
	{
		clear_if_nonempty(store, section, iw3_cs(fixed_keys[i]));
	}
}

int32_t iw3_settings_item_scale_slider_position(const iw3_settings* self)
{
	const int32_t size = self != NULL ? iw3_clamp_i32(self->thumbnail_size, 64, 256) : 128;
	return ((size - 64) * 100 + 96) / 192;
}

void iw3_settings_set_item_scale_position(iw3_settings* self, int32_t position)
{
	if (self == NULL)
	{
		return;
	}
	const int32_t pos = iw3_clamp_i32(position, 0, 100);
	self->thumbnail_size = 64 + (pos * 192 + 50) / 100;
}
