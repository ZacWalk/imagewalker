// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0 self-test contract over dd_test.h. Declares Reporter operations (iw3_section, iw3_check,
// iw3_skip) and iw3_test_<name> cases, carrying forward the Reporter and suite from Tests.cpp.

#ifndef IW3_TEST_H
#define IW3_TEST_H

#include "dd_test.h"
#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Writes text to the console and diagnostic log (where C++'s diagnostics::write sent it). Any thread. */
void iw3_test_emit(dd_string text);
void iw3_test_emit_cstr(const char* text);

/* Prints "[ RUN  ] name\n". */
void iw3_section(dd_test* t, const char* name);

/* Counts a check on t; on failure prints "  FAIL: message\n" and fails the case through dd_test.h. */
void iw3_check(dd_test* t, bool condition, const char* message);

/* Prints "[ SKIP ] what\n". */
void iw3_skip(dd_test* t, const char* what);

/* ---- Every test function in Tests.cpp run_suite order ------------------------------------------------------ */

void iw3_test_startup_dispatch(dd_test* t);
void iw3_test_clipboard_file_operation(dd_test* t);
void iw3_test_mode_bar(dd_test* t);
void iw3_test_main_window_host(dd_test* t);
void iw3_test_canvas_refresh(dd_test* t);
void iw3_test_browser_keys(dd_test* t);
void iw3_test_folder_scan_completion(dd_test* t);
void iw3_test_color(dd_test* t);
void iw3_test_appearance(dd_test* t);
void iw3_test_dpi_metrics(dd_test* t);
void iw3_test_commands(dd_test* t);
void iw3_test_main_menu(dd_test* t);
void iw3_test_agent(dd_test* t);
void iw3_test_places(dd_test* t);
void iw3_test_display_model(dd_test* t);
void iw3_test_frame_view_definitions(dd_test* t);
void iw3_test_frame_keyboard_routing(dd_test* t);
void iw3_test_items_f2_rename(dd_test* t);
void iw3_test_edit_command_preview(dd_test* t);
void iw3_test_details_picture_fallback(dd_test* t);
void iw3_test_thumbnail_cache_bounds(dd_test* t);
void iw3_test_dialog_picker_results(dd_test* t);
void iw3_test_dialog_chooser_input(dd_test* t);
void iw3_test_dialog_preview_strip(dd_test* t);
void iw3_test_dialog_view_definitions(dd_test* t);
void iw3_test_window_bars(dd_test* t);
void iw3_test_title_path_completions(dd_test* t);
void iw3_test_updates(dd_test* t);
void iw3_test_update_completion(dd_test* t);
void iw3_test_crash_reports(dd_test* t);
void iw3_test_crash_delivery(dd_test* t);
void iw3_test_breadcrumbs(dd_test* t);
void iw3_test_item_count(dd_test* t);
void iw3_test_supported_images(dd_test* t);
void iw3_test_selection_model(dd_test* t);
void iw3_test_marquee(dd_test* t);
void iw3_test_collection_state(dd_test* t);
void iw3_test_navigation_history(dd_test* t);
void iw3_test_parent_folder(dd_test* t);
void iw3_test_geometry(dd_test* t);
void iw3_test_collage_layout(dd_test* t);
void iw3_test_flex_layout(dd_test* t);
void iw3_test_vertical_scroll(dd_test* t);
void iw3_test_zoom_model(dd_test* t);
void iw3_test_other_screen(dd_test* t);
void iw3_test_presentation_audio(dd_test* t);
void iw3_test_items_fullscreen_monitor(dd_test* t);
void iw3_test_presentation_video(dd_test* t);
void iw3_test_loading_model(dd_test* t);
void iw3_test_image_resampler(dd_test* t);
void iw3_test_pixel_blending(dd_test* t);
void iw3_test_folder_scan(dd_test* t);
void iw3_test_folder_items(dd_test* t);
void iw3_test_photo_metadata(dd_test* t);
void iw3_test_selection_stack_text(dd_test* t);
void iw3_test_panel_text_keyboard(dd_test* t);
void iw3_test_image_downsample(dd_test* t);
void iw3_test_image_save_options(dd_test* t);
void iw3_test_embedded_help(dd_test* t);
void iw3_test_task_plan(dd_test* t);
void iw3_test_task_run_plan(dd_test* t);
void iw3_test_task_runner(dd_test* t);
void iw3_test_async_ownership(dd_test* t);
void iw3_test_scheduler_disposal(dd_test* t);
void iw3_test_view_list_completion(dd_test* t);
void iw3_test_file_services(dd_test* t);
void iw3_test_media(dd_test* t);
void iw3_test_audio_visualizer(dd_test* t);
void iw3_test_media_stage(dd_test* t);
void iw3_test_subtitle_sidecar_offers(dd_test* t);
void iw3_test_rename_tokens(dd_test* t);
void iw3_test_convert_sizing(dd_test* t);
void iw3_test_tools_configuration(dd_test* t);
void iw3_test_rename_staging(dd_test* t);
void iw3_test_image_edits(dd_test* t);
void iw3_test_image_edit_pixels(dd_test* t);
void iw3_test_photo_geometry(dd_test* t);
void iw3_test_document_detection(dd_test* t);
void iw3_test_bundled_webp(dd_test* t);
void iw3_test_photo_orientation(dd_test* t);
void iw3_test_metadata_carry(dd_test* t);
void iw3_test_auto_adjustments(dd_test* t);
void iw3_test_edit_naming(dd_test* t);
void iw3_test_control_panel(dd_test* t);
void iw3_test_text_input(dd_test* t);
void iw3_test_folder_tree(dd_test* t);
void iw3_test_path_shortening(dd_test* t);
void iw3_test_fullscreen_strip(dd_test* t);
void iw3_test_items_groups(dd_test* t);
void iw3_test_items_scrollbar_map(dd_test* t);
void iw3_test_items_minimap_tooltip(dd_test* t);
void iw3_test_items_details_headers(dd_test* t);
void iw3_test_browse_playback(dd_test* t);
void iw3_test_retro_previews(dd_test* t);
void iw3_test_playback_options(dd_test* t);
void iw3_test_edit_panel(dd_test* t);
void iw3_test_task_panels(dd_test* t);
void iw3_test_temp_base_scope(dd_test* t);
void iw3_test_undo(dd_test* t);
void iw3_test_zoom_views(dd_test* t);
void iw3_test_items_photo_compare_hold(dd_test* t);
void iw3_test_items_normal_media(dd_test* t);
void iw3_test_zoom_navigator(dd_test* t);

#ifdef __cplusplus
}
#endif

#endif
