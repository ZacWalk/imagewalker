// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Edit task view. Implements Photo Edit (live non-destructive draft over a scaled preview with crop,
// perspective corners, document detection, straighten, 9 colour adjustments, live RGB histogram with tone handles,
// before-and-after compare, side-by-side preview, filmstrip, and Save/Save as with 5 formats and HDR notices) and
// Media Edit / Play (transport, trim handles, mute, rotate, repair, and lossless FFmpeg packet-copy Save/Save as).

#ifndef IW3_VIEW_EDIT_H
#define IW3_VIEW_EDIT_H

#include "av_player.h"
#include "files.h"
#include "iw3_base.h"
#include "media_edit.h"
#include "model.h"
#include "ui_view.h"

#include "libdesktop/draw/grade.h"
#include "libdesktop/platform/dialogs.h"
#include "libdesktop/ui/event.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- View operations table ----------------------------------------------------------------------------------- */

/* The Edit view's operations table for IW3_VIEW_TYPE_EDIT (ui_view.h). */
extern const iw3_view_ops iw3_view_edit_ops;

/* ---- Pure path, formatting, histogram, and decision helpers -------------------------------------------------- */

/* Proposes a free Save as path beside source: "<stem>-edit.<ext>", then "<stem>-edit 2.<ext>", etc.
   Never returns an existing path. Writes into out and returns a view of it (empty on failure). Any thread. */
dd_string iw3_proposed_edit_path(dd_string source, bool (*exists)(void* ctx, dd_string path), void* exists_ctx,
                                 dd_slice_u8 out);

/* Formats an adjustment value to two decimal places (or unsigned 0.00 when -0.00). Writes into out. Pure. */
dd_string iw3_format_edit_adjustment(double value, dd_slice_u8 out);

/* Formats a trim point in seconds as m:ss.d or h:mm:ss.d. Writes into out. Pure. */
dd_string iw3_format_trim_time(double seconds, dd_slice_u8 out);

/* Formats the repair summary after copying a damaged media file. Writes into out. Pure. */
dd_string iw3_edit_repair_report(int32_t skipped, double ended_at, dd_slice_u8 out);

/* Returns the HDR / gain-map / bit-depth notice for the panel, or empty if 8-bit SDR. Static storage. */
dd_string iw3_edit_photo_note(bool is_hdr, bool has_gain_map, int32_t bit_depth, dd_slice_u8 out);

/* Returns the warning when saving would narrow HDR/depth or omit the source gain map, or empty. Writes into out. */
dd_string iw3_edit_save_loss(bool is_hdr, bool has_gain_map, int32_t bit_depth, dd_string destination, dd_slice_u8 out);

/* Returns true if an unsaveable source format (e.g., HEIF with HDR/gain-map/>8-bit) should fall back to AVIF. */
bool iw3_edit_offers_avif(dd_string source, bool is_hdr, bool has_gain_map, int32_t bit_depth);

/* Builds Save As file filters for a media file (its own format if muxable, and MP4 if offers_mp4).
   Returns count (0..2). pattern_bufs holds the pattern strings referenced by out[i].patterns. Pure. */
size_t iw3_edit_save_filters(dd_string source, bool offers_mp4, pf_file_filter out[2], char pattern_bufs[2][128]);

/* ---- Histogram ----------------------------------------------------------------------------------------------- */

enum
{
	IW3_EDIT_HISTOGRAM_LEVELS = 64
};

typedef struct iw3_edit_histogram
{
	uint32_t counts[3][IW3_EDIT_HISTOGRAM_LEVELS];
	uint32_t samples;
} iw3_edit_histogram;

/* Computes the 64-bin RGB histogram of image (packed BGRA8). Pure. */
iw3_edit_histogram iw3_edit_histogram_from_image(const iw3_image* image);

/* Returns the peak bin count across R, G, B (at least 1). Pure. */
uint32_t iw3_edit_histogram_peak(const iw3_edit_histogram* h);

/* Tone handle position (0..1 across histogram) for handle 0=Darks, 1=Midtones, 2=Lights and value (-100..100). Pure. */
double iw3_edit_tone_handle_position(int32_t handle, int32_t value);

/* Tone handle slider value (-100..100) for handle 0..2 dragged to normalized position (0..1). Pure. */
int32_t iw3_edit_tone_handle_value(int32_t handle, double position);

/* Compare rest x in dips: clear of picture_left where room allows, else inside edge_gap. Pure. */
int32_t iw3_edit_compare_rest_x(int32_t picture_left, int32_t knob_diameter, int32_t margin, int32_t edge_gap);

/* ---- Edit view setup, commands, and state queries (UI thread) ------------------------------------------------ */

/* Sets the target list of paths (copied as interned strings) for Photo Edit's filmstrip and prev/next stepping. */
void iw3_edit_view_set_targets(dd_view_string paths);

/* Opens Photo Edit on path (if in targets, selects its index). UI thread. */
void iw3_edit_view_set_photo(dd_string path);
size_t iw3_edit_view_test_strip_placeholders(void);

/* Opens Media Edit (edit=true) or Play Media (edit=false) on path. UI thread. */
void iw3_edit_view_open_media(dd_string path, bool edit);

/* Selects an item from the filmstrip or listing, prompting to save if the current draft has changes. UI thread. */
void iw3_edit_view_select_item(const iw3_item* item);

/* Photo & Media Edit commands. UI thread. */
void iw3_edit_view_save_current(void);
void iw3_edit_view_save_and_close(void);
void iw3_edit_view_save_and_next(bool forward);
/* Opens the next (forward) or previous photo, asking first when the draft has changes; false when there is none to
   open (one photo, Media Edit, or a save or load under way). */
bool iw3_edit_view_step(bool forward);
void iw3_edit_view_save_as(void);
void iw3_edit_view_cancel_save(void);
void iw3_edit_view_toggle_preview(void);
void iw3_edit_view_toggle_compare(void);
void iw3_edit_view_undo(void);
void iw3_edit_view_redo(void);
void iw3_edit_view_rotate_anticlockwise(void);
void iw3_edit_view_rotate_clockwise(void);
void iw3_edit_view_rotate_reset(void);
void iw3_edit_view_color_reset(void);
void iw3_edit_view_auto_color(void);
void iw3_edit_view_auto_straighten(void);
void iw3_edit_view_auto_document(void);

/* Media Edit trim & playback helpers. UI thread. */
void iw3_edit_view_trim(double start, double end);
void iw3_edit_view_trim_drag(bool active);
void iw3_edit_view_trim_start_here(void);
void iw3_edit_view_trim_end_here(void);
void iw3_edit_view_trim_clear(void);
void iw3_edit_view_toggle_play(void);
/* Mutes the player, or restores the volume it had; the slider follows. */
void iw3_edit_view_toggle_mute(void);

/* State queries for commands, agent task_state, and tests. UI thread. */
bool iw3_edit_view_is_photo(void);
bool iw3_edit_view_can_edit_pixels(void);
bool iw3_edit_view_edits_av(void);
bool iw3_edit_view_is_av_mode(void);
bool iw3_edit_view_has_changes(void);
bool iw3_edit_view_can_save(void);
bool iw3_edit_view_can_save_as(void);
bool iw3_edit_view_can_undo(void);
bool iw3_edit_view_can_redo(void);
bool iw3_edit_view_can_step(void);
bool iw3_edit_view_can_view(void);
bool iw3_edit_view_can_play(void);
bool iw3_edit_view_can_mute(void);
bool iw3_edit_view_muted(void);
bool iw3_edit_view_can_cancel_save(void);
bool iw3_edit_view_previewing(void);
bool iw3_edit_view_comparing(void);
bool iw3_edit_view_is_saving(void);
bool iw3_edit_view_is_loading(void);
const iw3_image_edits* iw3_edit_view_photo_edits(void);
iw3_av_edits iw3_edit_view_av_edits(void);

/* Test helpers. UI thread. */
void iw3_edit_view_set_av_plan_for_tests(const iw3_av_edit_plan* plan);
bool iw3_edit_view_save_media_copy_for_tests(dd_string path);
const iw3_playback_status* iw3_edit_view_playback_for_tests(void);
void iw3_edit_view_reset(void);
void iw3_edit_view_prepare_for_tests(dd_string path, const iw3_image* preview);
void iw3_edit_view_set_source_for_tests(dd_string path, const iw3_image* image);
typedef dd_status iw3_edit_test_save_picker_fn(void* ctx, const pf_file_dialog* dialog);
void iw3_edit_view_set_save_picker_for_tests(iw3_edit_test_save_picker_fn* fn, void* ctx);
bool iw3_edit_view_auto_result_for_tests(bool* found, bool* current);
bool iw3_edit_view_save_action_pending_for_tests(void);
bool iw3_edit_view_save_to(dd_string path, bool create_backup);
bool iw3_edit_view_offers_webp_for_tests(void);
dd_string iw3_edit_view_path(void);
void iw3_edit_view_lose_decode_for_tests(void);
void iw3_edit_view_mouse_for_tests(ui_input_kind kind, ld_point pt, bool dragging);
bool iw3_edit_view_dragging_for_tests(void);
void iw3_edit_view_cancel_for_tests(void);
void iw3_edit_view_corners_for_tests(void);

#ifdef __cplusplus
}
#endif

#endif
