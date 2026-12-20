// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Fullscreen media viewing and playback, and the secondary-screen presentation view (OtherScreen).
// A photo, a video, or a running Commodore 64 has the screen; a monitor or visualizer is centred in its panel.
// The secondary-screen presentation shows the selection full screen on black on another monitor, with independent
// zoom and its navigator, subtitles over video, mutual framing of what each screen shows of a photo, and a fade-in
// Close button.

#ifndef IW3_VIEW_MEDIA_H
#define IW3_VIEW_MEDIA_H

#include "iw3_base.h"
#include "model.h"
#include "ui_view.h"

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_zoom_nav;

enum
{
	IW3_MEDIA_STACK_MAX_WIDTH = 1120,
	IW3_STACK_DESCRIPTION_MAX_HEIGHT = 240
};

static inline int32_t iw3_calc_media_overlay_height(int32_t measured, int32_t media_height, int32_t min_height,
                                                    bool panel_is_the_presentation)
{
	const int32_t limit = panel_is_the_presentation ? media_height / 2 : media_height / 4;
	const int32_t floor_limit = iw3_max_i32(min_height, limit);
	return iw3_min_i32(measured, floor_limit);
}

/* Draws the white frame edged in black around what the other screen or main window shows of a zoomed photo.
   UI thread (paint). */
void iw3_draw_shown_frame(const ui_paint_event* p, ld_rect bounds);

/* Operations table for the Fullscreen media view (IW3_VIEW_TYPE_MEDIA). Defined in view_media.c (WP8). */
extern const iw3_view_ops iw3_view_media_ops;

/* Operations table for the secondary-screen presentation view (OtherScreen). Defined in view_media.c. */
extern const iw3_view_ops iw3_view_presentation_ops;

/* Advances secondary-screen presentation timers (close button fade-out and caption visibility). UI thread. */
void iw3_view_presentation_tick(iw3_view_state* state, double time_now, double idle_seconds);

/* Sets what the main window shows of the current photo (as fractions 0..1 of the photo), or clears it. UI thread. */
void iw3_view_presentation_window_shown(bool has_part, iw3_rectd part);

/* Pans the presentation's zoomed photo by delta (fractions of the photo) from where it was at drag begin.
   UI thread. */
void iw3_view_presentation_move_shown(iw3_view_state* state, iw3_pointd delta, bool begin);

/* Returns the presentation's zoom percentage (0 if not zooming a still photo), and whether it is zoomed past fit. */
int32_t iw3_view_presentation_zoom_percent(const iw3_view_state* state);
bool iw3_view_presentation_zoomed_in(const iw3_view_state* state);

/* Returns true if the presentation is currently framing what the main window shows of a still photo. */
bool iw3_view_presentation_frames_window(const iw3_view_state* state);

/* Writes Close's centre as fractions (0..1) of the presentation screen into *out_at; returns false if not laid out. */
bool iw3_view_presentation_close_at(iw3_pointd* out_at);

/* Test hooks: the presentation's zoom navigator, its viewer's bounds in dips, and whether Close shows and where.
   UI thread. */
const struct iw3_zoom_nav* iw3_view_presentation_zoom_nav_for_tests(void);
ld_rectf iw3_view_presentation_viewer_bounds_for_tests(void);
void iw3_view_presentation_close_for_tests(bool* out_shown, ld_rectf* out_bounds);

void iw3_other_screen_hide(void);
bool iw3_other_screen_show(uint32_t main_window_id, ld_rect bounds);

#ifdef __cplusplus
}
#endif

#endif
