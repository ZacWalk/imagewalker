// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Self-test runner (test_runner.h) and Reporter implementation (test.h). Mirrors Tests.cpp's run_suite
// and run_all over dd_test.h suites and tallies.

#include "test_runner.h"

#include "app_diagnostics.h"
#include "app_settings.h"
#include "app_undo.h"
#include "iw3_base.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/transfer.h"
#include "test.h"
#include "test_fixtures.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ---- Reporter operations (test.h) ---------------------------------------------------------------------------- */

void iw3_test_emit(dd_string text)
{
	iw3_diagnostics_write(text);
}

void iw3_test_emit_cstr(const char* text)
{
	if (text != NULL)
	{
		iw3_diagnostics_write(iw3_cs(text));
	}
}

void iw3_section(dd_test* t, const char* name)
{
	(void)t;
	char buf[IW3_LINE_CAP];
	const int n = snprintf(buf, sizeof buf, "[ RUN  ] %s\n", name != NULL ? name : "");
	if (n > 0)
	{
		iw3_test_emit(dd_string_make((const uint8_t*)buf, (size_t)n));
	}
}

void iw3_check(dd_test* t, bool condition, const char* message)
{
	t->checks += 1;
	if (condition)
	{
		return;
	}
	const char* msg = message != NULL ? message : "check failed";
	(void)dd_test_failed_at(t, __FILE__, __LINE__, msg);
	char buf[IW3_LINE_CAP];
	const int n = snprintf(buf, sizeof buf, "  FAIL: %s\n", msg);
	if (n > 0)
	{
		iw3_test_emit(dd_string_make((const uint8_t*)buf, (size_t)n));
	}
}

void iw3_skip(dd_test* t, const char* what)
{
	(void)t;
	char buf[IW3_LINE_CAP];
	const int n = snprintf(buf, sizeof buf, "[ SKIP ] %s\n", what != NULL ? what : "");
	if (n > 0)
	{
		iw3_test_emit(dd_string_make((const uint8_t*)buf, (size_t)n));
	}
}

/* ---- Suite table in Tests.cpp run_suite order ---------------------------------------------------------------- */

static const dd_test_case iw3_all_cases[] = {
	{"startup_dispatch", iw3_test_startup_dispatch},
	{"clipboard_file_operation", iw3_test_clipboard_file_operation},
	{"mode_bar", iw3_test_mode_bar},
	{"main_window_host", iw3_test_main_window_host},
	{"canvas_refresh", iw3_test_canvas_refresh},
	{"browser_keys", iw3_test_browser_keys},
	{"folder_scan_completion", iw3_test_folder_scan_completion},
	{"color", iw3_test_color},
	{"appearance", iw3_test_appearance},
	{"dpi_metrics", iw3_test_dpi_metrics},
	{"commands", iw3_test_commands},
	{"main_menu", iw3_test_main_menu},
	{"agent", iw3_test_agent},
	{"places", iw3_test_places},
	{"display_model", iw3_test_display_model},
	{"frame_view_definitions", iw3_test_frame_view_definitions},
	{"window_bars", iw3_test_window_bars},
	{"title_path_completions", iw3_test_title_path_completions},
	{"updates", iw3_test_updates},
	{"update_completion", iw3_test_update_completion},
	{"crash_reports", iw3_test_crash_reports},
	{"breadcrumbs", iw3_test_breadcrumbs},
	{"item_count", iw3_test_item_count},
	{"supported_images", iw3_test_supported_images},
	{"selection_model", iw3_test_selection_model},
	{"marquee", iw3_test_marquee},
	{"collection_state", iw3_test_collection_state},
	{"navigation_history", iw3_test_navigation_history},
	{"parent_folder", iw3_test_parent_folder},
	{"geometry", iw3_test_geometry},
	{"collage_layout", iw3_test_collage_layout},
	{"flex_layout", iw3_test_flex_layout},
	{"vertical_scroll", iw3_test_vertical_scroll},
	{"zoom_model", iw3_test_zoom_model},
	{"other_screen", iw3_test_other_screen},
	{"loading_model", iw3_test_loading_model},
	{"image_resampler", iw3_test_image_resampler},
	{"pixel_blending", iw3_test_pixel_blending},
	{"folder_scan", iw3_test_folder_scan},
	{"folder_items", iw3_test_folder_items},
	{"photo_metadata", iw3_test_photo_metadata},
	{"selection_stack_text", iw3_test_selection_stack_text},
	{"panel_text_keyboard", iw3_test_panel_text_keyboard},
	{"image_downsample", iw3_test_image_downsample},
	{"image_save_options", iw3_test_image_save_options},
	{"embedded_help", iw3_test_embedded_help},
	{"task_plan", iw3_test_task_plan},
	{"task_run_plan", iw3_test_task_run_plan},
	{"task_runner", iw3_test_task_runner},
	{"async_ownership", iw3_test_async_ownership},
	{"view_list_completion", iw3_test_view_list_completion},
	{"file_services", iw3_test_file_services},
	{"media", iw3_test_media},
	{"audio_visualizer", iw3_test_audio_visualizer},
	{"subtitle_sidecar_offers", iw3_test_subtitle_sidecar_offers},
	{"rename_tokens", iw3_test_rename_tokens},
	{"convert_sizing", iw3_test_convert_sizing},
	{"tools_configuration", iw3_test_tools_configuration},
	{"rename_staging", iw3_test_rename_staging},
	{"image_edits", iw3_test_image_edits},
	{"image_edit_pixels", iw3_test_image_edit_pixels},
	{"photo_geometry", iw3_test_photo_geometry},
	{"document_detection", iw3_test_document_detection},
	{"bundled_webp", iw3_test_bundled_webp},
	{"photo_orientation", iw3_test_photo_orientation},
	{"metadata_carry", iw3_test_metadata_carry},
	{"auto_adjustments", iw3_test_auto_adjustments},
	{"edit_naming", iw3_test_edit_naming},
	{"control_panel", iw3_test_control_panel},
	{"text_input", iw3_test_text_input},
	{"folder_tree", iw3_test_folder_tree},
	{"path_shortening", iw3_test_path_shortening},
	{"fullscreen_strip", iw3_test_fullscreen_strip},
	{"items_groups", iw3_test_items_groups},
	{"items_scrollbar_map", iw3_test_items_scrollbar_map},
	{"items_minimap_tooltip", iw3_test_items_minimap_tooltip},
	{"thumbnail_cache_bounds", iw3_test_thumbnail_cache_bounds},
	{"items_normal_media", iw3_test_items_normal_media},
	{"items_photo_compare_hold", iw3_test_items_photo_compare_hold},
	{"browse_playback", iw3_test_browse_playback},
	{"retro_previews", iw3_test_retro_previews},
	{"playback_options", iw3_test_playback_options},
	{"edit_panel", iw3_test_edit_panel},
	{"task_panels", iw3_test_task_panels},
	{"temp_base_scope", iw3_test_temp_base_scope},
	{"undo", iw3_test_undo},
	{"zoom_views", iw3_test_zoom_views},
	{"zoom_navigator", iw3_test_zoom_navigator},
};

static dd_status remove_dir_tree(dd_string path, dd_error* err)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	sys_transfer_result tr = {0};
	const dd_status s = sys_delete_items((dd_view_string){&path, 1}, SYS_DELETE_PERMANENT, NULL, &scratch, &tr, err);
	dd_arena_free(&scratch);
	return s;
}

/* Whether a case runs: every one without a filter, else those whose names it matches (dd_test.h's wildcards). */
static bool case_selected(dd_string filter, const char* name)
{
	if (filter.len == 0)
	{
		return true;
	}
	char pattern[256];
	(void)iw3_text_copy(dd_slice_of((uint8_t*)pattern, sizeof pattern), filter);
	return dd_test_matches(pattern, name);
}

static void tally_lock(void* ctx)
{
	sys_mutex_lock_exclusive((sys_mutex*)ctx);
}

static void tally_unlock(void* ctx)
{
	sys_mutex_unlock_exclusive((sys_mutex*)ctx);
}

static void run_case(dd_test* suite_tally, const dd_test_case* test)
{
	dd_test t = {.suite = "iw3", .name = test->name};
	dd_tally_init(&t.tally);
	/* Playback workers and the test thread share this case's allocator. */
	sys_mutex tally_mutex = {0};
	t.tally.lock = tally_lock;
	t.tally.unlock = tally_unlock;
	t.tally.lock_ctx = &tally_mutex;
	t.alloc = &t.tally.alloc;

	iw3_alloc_use(t.alloc);
	char full[256];
	(void)snprintf(full, sizeof full, "%s.%s", t.suite, t.name);
	dd_test_crash_case(full);
	test->run(&t);
	dd_test_crash_case(NULL);
	iw3_alloc_use(NULL);

	dd_test_release_fixtures(&t);
	if (t.failures == 0 && t.tally.live_count != 0)
	{
		char what[256];
		(void)snprintf(what, sizeof what, "%s: leaked %" PRIu64 " bytes in %" PRIu64 " allocations", t.name,
		               t.tally.live_bytes, t.tally.live_count);
		iw3_check(&t, false, what);
	}
	else if (t.failures == 0 && t.tally.bad_frees != 0)
	{
		char what[256];
		(void)snprintf(what, sizeof what, "%s: %" PRIu64 " frees of memory the tally did not give", t.name,
		               t.tally.bad_frees);
		iw3_check(&t, false, what);
	}

	suite_tally->checks += t.checks;
	suite_tally->failures += t.failures;
}

static void run_suite(dd_test* suite_tally, bool skip_clipboard, dd_string filter)
{
	uint8_t* suite_buf = (uint8_t*)dd_alloc(suite_tally->alloc, IW3_PATH_CAP * 4u);
	iw3_check(suite_tally, suite_buf != NULL, "the test suite allocates path storage");
	if (suite_buf == NULL)
	{
		return;
	}
	uint8_t* settings_buf = suite_buf;
	uint8_t* prev_settings_buf = suite_buf + IW3_PATH_CAP;
	uint8_t* root_buf = suite_buf + IW3_PATH_CAP * 2u;
	char* history_path_buf = (char*)(suite_buf + IW3_PATH_CAP * 3u);

	const dd_string settings_folder = iw3_test_fixture_folder("iw30-suite-settings",
	                                                          dd_slice_of(settings_buf, IW3_PATH_CAP));
	iw3_check(suite_tally, settings_folder.len != 0, "the test suite keeps its settings in a folder of its own");
	if (settings_folder.len == 0)
	{
		dd_free(suite_tally->alloc, suite_buf, IW3_PATH_CAP * 4u);
		return;
	}

	const dd_string prev_settings = iw3_settings_folder(dd_slice_of(prev_settings_buf, IW3_PATH_CAP));
	iw3_settings_use_folder(settings_folder, false);

	if (skip_clipboard)
	{
		iw3_test_emit_cstr("[ SKIP ] clipboard preferred file operation (manual validation requested)\n");
	}

	const dd_string root = iw3_test_fixture_folder("iw30-suite-history", dd_slice_of(root_buf, IW3_PATH_CAP));
	dd_error err = {0};
	const bool created = root.len != 0 && sys_dir_create(root, &err) == DD_OK;
	iw3_check(suite_tally, created, "the test suite reserves its own undo storage");
	if (!created)
	{
		iw3_settings_use_folder(prev_settings, false);
		(void)remove_dir_tree(settings_folder, NULL);
		dd_free(suite_tally->alloc, suite_buf, IW3_PATH_CAP * 4u);
		return;
	}

	const int hn = snprintf(history_path_buf, IW3_PATH_CAP, "%.*s/history", (int)root.len, (const char*)root.p);
	const dd_string history_path = hn > 0 ? dd_string_make((const uint8_t*)history_path_buf, (size_t)hn)
	                                      : iw3_string_empty();
	iw3_undo_history* fixture = iw3_undo_history_create(history_path, &err);
	iw3_undo_history* prev_history = iw3_undo_set_history(fixture);

	iw3_main_window_access no_file_history;
	iw3_main_window_access with_file_history;
	(void)iw3_main_window_access_init(&no_file_history, suite_tally, NULL, IW3_TEST_FRAME_RECORDING);
	(void)iw3_main_window_access_init(&with_file_history, suite_tally, fixture, IW3_TEST_FRAME_RECORDING);
	iw3_check(suite_tally,
	          !iw3_main_window_access_can_undo(&no_file_history) &&
	              iw3_main_window_access_can_undo(&with_file_history) == iw3_undo_history_can_undo(fixture),
	          "file Undo is an explicit window dependency rather than an uninitialized global lookup");
	iw3_main_window_access_fini(&with_file_history);
	iw3_main_window_access_fini(&no_file_history);

	const size_t all_count = sizeof iw3_all_cases / sizeof iw3_all_cases[0];
	dd_test_case* filtered = (dd_test_case*)dd_alloc(suite_tally->alloc, sizeof(dd_test_case) * all_count);
	if (filtered == NULL)
	{
		(void)iw3_undo_set_history(prev_history);
		iw3_undo_history_destroy(fixture);
		(void)remove_dir_tree(root, NULL);
		iw3_settings_use_folder(prev_settings, false);
		(void)remove_dir_tree(settings_folder, NULL);
		dd_free(suite_tally->alloc, suite_buf, IW3_PATH_CAP * 4u);
		return;
	}
	size_t case_count = 0;
	for (size_t i = 0; i < all_count; ++i)
	{
		if (!case_selected(filter, iw3_all_cases[i].name))
		{
			continue;
		}
		if (skip_clipboard && strcmp(iw3_all_cases[i].name, "clipboard_file_operation") == 0)
		{
			continue;
		}
		filtered[case_count++] = iw3_all_cases[i];
	}

	for (size_t i = 0; i < case_count; ++i)
	{
		run_case(suite_tally, &filtered[i]);
	}

	dd_free(suite_tally->alloc, filtered, sizeof(dd_test_case) * all_count);

	(void)iw3_undo_set_history(prev_history);
	iw3_undo_history_destroy(fixture);

	dd_error rm_err = {0};
	const dd_status rm_status = remove_dir_tree(root, &rm_err);
	iw3_check(suite_tally, rm_status == DD_OK, "all test-owned undo recovery data is removed after its history closes");

	iw3_settings_use_folder(prev_settings, false);
	(void)remove_dir_tree(settings_folder, NULL);
	dd_free(suite_tally->alloc, suite_buf, IW3_PATH_CAP * 4u);
}

static int report_result(const dd_test* tally)
{
	char done_buf[128];
	const int dn = snprintf(done_buf, sizeof done_buf, "[ DONE ] %" PRIu64 " checks, %" PRIu32 " failure(s)\n",
	                        tally->checks, tally->failures);
	if (dn > 0)
	{
		iw3_test_emit(dd_string_make((const uint8_t*)done_buf, (size_t)dn));
	}
	return (int)tally->failures;
}

int iw3_test_run_isolated(const char* name)
{
	static const dd_test_case allowed[] = {
		{"async_ownership", iw3_test_async_ownership},
		{"audio_visualizer", iw3_test_audio_visualizer},
		{"convert_sizing", iw3_test_convert_sizing},
		{"crash_delivery", iw3_test_crash_delivery},
		{"update_completion", iw3_test_update_completion},
		{"details_picture_fallback", iw3_test_details_picture_fallback},
		{"thumbnail_cache_bounds", iw3_test_thumbnail_cache_bounds},
		{"dialog_chooser_input", iw3_test_dialog_chooser_input},
		{"dialog_picker_results", iw3_test_dialog_picker_results},
		{"dialog_preview_strip", iw3_test_dialog_preview_strip},
		{"dialog_view_definitions", iw3_test_dialog_view_definitions},
		{"edit_command_preview", iw3_test_edit_command_preview},
		{"edit_panel", iw3_test_edit_panel},
		{"media_stage", iw3_test_media_stage},
		{"frame_keyboard_routing", iw3_test_frame_keyboard_routing},
		{"frame_view_definitions", iw3_test_frame_view_definitions},
		{"items_details_headers", iw3_test_items_details_headers},
		{"items_f2_rename", iw3_test_items_f2_rename},
		{"items_fullscreen_monitor", iw3_test_items_fullscreen_monitor},
		{"items_minimap_tooltip", iw3_test_items_minimap_tooltip},
		{"items_normal_media", iw3_test_items_normal_media},
		{"items_photo_compare_hold", iw3_test_items_photo_compare_hold},
		{"items_scrollbar_map", iw3_test_items_scrollbar_map},
		{"mode_bar", iw3_test_mode_bar},
		{"presentation_audio", iw3_test_presentation_audio},
		{"presentation_video", iw3_test_presentation_video},
		{"scheduler_disposal", iw3_test_scheduler_disposal},
		{"subtitle_sidecar_offers", iw3_test_subtitle_sidecar_offers},
		{"title_path_completions", iw3_test_title_path_completions},
		{"view_list_completion", iw3_test_view_list_completion},
		{"window_bars", iw3_test_window_bars},
	};
	for (size_t i = 0; i < sizeof allowed / sizeof allowed[0]; ++i)
	{
		if (strcmp(name, allowed[i].name) == 0)
		{
			dd_test tally = {0};
			run_case(&tally, &allowed[i]);
			iw3_intern_shutdown();
			return report_result(&tally);
		}
	}
	iw3_test_emit_cstr(
		"Use -test-isolated:<case> alone, with async_ownership, audio_visualizer, convert_sizing, crash_delivery, details_picture_fallback, thumbnail_cache_bounds, dialog_chooser_input, "
		"dialog_picker_results, dialog_preview_strip, dialog_view_definitions, edit_command_preview, edit_panel, media_stage, frame_keyboard_routing, "
		"frame_view_definitions, items_details_headers, items_f2_rename, items_fullscreen_monitor, "
		"items_minimap_tooltip, items_normal_media, items_photo_compare_hold, items_scrollbar_map, mode_bar, presentation_audio, "
		"presentation_video, "
		"scheduler_disposal, subtitle_sidecar_offers, title_path_completions, update_completion, view_list_completion, or window_bars.");
	return 2;
}

int iw3_test_run(bool skip_clipboard, dd_string filter)
{
	dd_test reporter;
	memset(&reporter, 0, sizeof reporter);
	reporter.suite = "iw3";
	reporter.name = "runner";
	dd_tally_init(&reporter.tally);
	reporter.alloc = &reporter.tally.alloc;

	iw3_test_emit_cstr("ImageWalker 3.0 self-tests\n");

	run_suite(&reporter, skip_clipboard, filter);

	iw3_array failures;
	iw3_array_init(&failures, sizeof(dd_string));
	iw3_test_delete_temps(&failures);
	for (size_t i = 0; i < failures.count; ++i)
	{
		const dd_string* f = (const dd_string*)iw3_array_at(&failures, i);
		char msg[512];
		(void)snprintf(msg, sizeof msg, "the run's own folder is removed: %.*s", (int)f->len, (const char*)f->p);
		iw3_check(&reporter, false, msg);
	}
	iw3_array_free(&failures);

	return report_result(&reporter);
}
