// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: A SID monitor in ImageWalker's theme colours, drawn as panels of the media stack: the file's other tunes,
// each voice's waveform, note, envelope and ADSR, the chip's output, its filter and volume, and the registers the
// tune writes - with the tune selector and per-voice mute and solo as controls.

#ifndef IW3_UI_SID_H
#define IW3_UI_SID_H

#include "av_sid.h"
#include "iw3_base.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_display_state;

enum
{
	IW3_SID_MAX_TUNE_CHIPS = 128
};

/* Where the monitor puts each part in the canvas's pixel coordinates. Computed from the same inputs for drawing
   and for clicks, so the two cannot disagree. */
typedef struct iw3_sid_monitor_geometry
{
	ld_rect panel;
	ld_rect tunes;
	ld_rect tunes_label;
	ld_rect tune_chips[IW3_SID_MAX_TUNE_CHIPS];
	size_t tune_chip_count;
	ld_rect tune_scroll;
	int32_t tune_thumb_width;
	ld_rect voices[3];
	ld_rect mute[3];
	ld_rect solo[3];
	bool controls;
	bool compact;
	bool buttons_wrap;
	bool short_buttons;
	bool fits; /* False when the host should offer Expand instead of partial panels. */
	ld_rect output;
	ld_rect filter;
	bool filter_wraps;
	ld_rect registers;
	bool registers_by_voice;
	int32_t height;
} iw3_sid_monitor_geometry;

/* Interactive part ids for hit testing and hover/press tracking. */
typedef enum iw3_sid_part_kind
{
	IW3_SID_PART_NONE = 0,
	IW3_SID_PART_TUNE_CHIP,
	IW3_SID_PART_MUTE,
	IW3_SID_PART_SOLO
} iw3_sid_part_kind;

typedef struct iw3_sid_part
{
	iw3_sid_part_kind kind;
	int32_t index; /* song index (0-based) for TUNE_CHIP; voice (0..2) for MUTE/SOLO */
} iw3_sid_part;

typedef struct iw3_sid_activity
{
	float values[C64_SID_REGISTER_COUNT];
} iw3_sid_activity;

/* State embedded by the media view in its block for the SID monitor UI_CANVAS. */
typedef struct iw3_sid_monitor_state
{
	ui_canvas_state canvas;
	struct iw3_display_state* display; /* borrowed from media view */
	bool has_controls;
	bool other_screen;
	bool upright;

	/* Cached layout in pixels. */
	ld_rect layout_bounds;
	double layout_scale;
	double used_scale;
	int32_t layout_line_height;
	int32_t layout_button_width;
	int32_t layout_songs;
	int32_t first_tune;
	uint32_t selected_tune;
	bool scrolling_tunes;
	bool layout_upright;
	int32_t measured_songs;
	iw3_sid_monitor_geometry drawn;

	/* Pointer interaction state. */
	iw3_sid_part hot;
	iw3_sid_part tracked;
	bool pressed;

	/* Motion / refresh tracking. */
	c64_sid_frame_state text_state;
	double text_time;
	double built_position;
} iw3_sid_monitor_state;

/* Computes the layout of the SID monitor inside bounds at scale. UI thread. */
iw3_sid_monitor_geometry iw3_sid_layout_monitor(ld_rect bounds, double scale, int32_t songs, draw_text_cache* text,
                                                draw_font code_font, int32_t detail, int32_t button_text, bool controls,
                                                bool upright);

/* Fits both axes, centering the monitor at no more than native scale. Below native scale only spacing and graphics
   shrink (to 0.75*scale); labels keep their native font. Returns fits=false if even compact voices overflow.
   Writes the chosen scale to *out_used_scale if non-null. UI thread. */
iw3_sid_monitor_geometry iw3_sid_fit_monitor(ld_rect bounds, double scale, int32_t songs, draw_text_cache* text,
                                             draw_font code_font, int32_t button_text, double* out_used_scale,
                                             bool controls, bool upright);

/* Computes register highlight fade values in [0, 1] from frames (oldest first). */
iw3_sid_activity iw3_sid_register_activity(const c64_sid_frame_state* frames, size_t count);

/* Initializes *s for display. Does not allocate. UI thread. */
void iw3_sid_monitor_init(iw3_sid_monitor_state* s, struct iw3_display_state* display, bool has_controls,
                          bool other_screen);

/* Sets upright arrangement (used for vertical/short layouts). UI thread. */
void iw3_sid_monitor_set_upright(iw3_sid_monitor_state* s, bool upright);

/* Measures the natural height in pixels for width_limit and scale. UI thread. */
int32_t iw3_sid_monitor_measure_height(iw3_sid_monitor_state* s, draw_text_cache* text, float scale,
                                       int32_t width_limit);

/* Paints the SID monitor into p. UI thread (paint). */
void iw3_sid_monitor_paint(iw3_sid_monitor_state* s, ui_view* view, const ui_paint_event* p);

/* Handles UI_EV_POINTER for tune selection, voice mute/solo, and play/pause. UI thread. */
uint32_t iw3_sid_monitor_pointer(iw3_sid_monitor_state* s, ui_view* view, const ui_input* in);

/* Handles UI_EV_KEY for keyboard activation. UI thread. */
uint32_t iw3_sid_monitor_key(iw3_sid_monitor_state* s, ui_view* view, const ui_input* in);

/* Handles UI_EV_STEP to advance live waveforms, meters, and register highlights. UI thread. */
uint32_t iw3_sid_monitor_step(iw3_sid_monitor_state* s, ui_view* view, const ui_step* step);

/* Answers UI_Q_SNAPSHOT for the SID monitor canvas. UI thread. */
uint32_t iw3_sid_monitor_snapshot(const iw3_sid_monitor_state* s, ui_reply* reply);

/* Called by the media view when the playing SID tune or display changes. UI thread. */
void iw3_sid_monitor_tune_changed(iw3_sid_monitor_state* s, ui_view* view);

#ifdef __cplusplus
}
#endif

#endif
