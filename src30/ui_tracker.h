// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The tracker monitor, drawn as panels of the media stack: where the module is - its order, pattern, row,
// tempo and speed - over the pattern under the playhead, centred in its panel and scrolling smoothly through a bar as
// it plays, with every channel that has anything in it, and its level, mute and solo, in a header that stays in view
// as the pattern scrolls; and the module's sample and instrument banks as bound tables.

#ifndef IW3_UI_TRACKER_H
#define IW3_UI_TRACKER_H

#include "av_tracker.h"
#include "iw3_base.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_display_state;

/* How much of a pattern cell the grid shows: all of it, then without its volume column, then its note and
   instrument, then its note alone - given up in that order, so every channel fits before any is scrolled away. */
typedef enum iw3_tracker_cell_detail
{
	IW3_TRACKER_CELL_NOTE = 0,
	IW3_TRACKER_CELL_INSTRUMENT,
	IW3_TRACKER_CELL_EFFECT,
	IW3_TRACKER_CELL_FULL
} iw3_tracker_cell_detail;

/* A cell as the decoder writes it - note, instrument, volume and effect, separated by spaces - cut to detail
   into out. Returns a view of out. */
dd_string iw3_tracker_cell_text(dd_string cell, iw3_tracker_cell_detail detail, dd_slice_u8 out);

/* How the pattern grid fits its width: the detail every channel is shown at, the characters a cell takes at
   it, and how many channels are shown at once. */
typedef struct iw3_tracker_grid_fit
{
	iw3_tracker_cell_detail detail;
	int32_t cell_chars;
	int32_t visible_channels;
} iw3_tracker_grid_fit;

/* Computes how many complete channels fit, up to the header limit. Zero if not even a note fits. */
iw3_tracker_grid_fit iw3_tracker_fit_grid(dd_string cell, int32_t channels, double width, double char_width);

/* Formats a note (1..128) as "C#5" into out. Empty for out-of-range. */
dd_string iw3_tracker_note_name(int32_t note, dd_slice_u8 out);

/* Formats the note range played by a sample/instrument ("C-4" or "C-4-G#5") into out. Empty if notes == 0. */
dd_string iw3_tracker_note_range(const iw3_tracker_bank_use* use, dd_slice_u8 out);

enum
{
	IW3_TRACKER_MAX_CHANNELS = 256,
	IW3_TRACKER_MAX_VISIBLE_CHANNELS = 64
};

typedef enum iw3_tracker_part_kind
{
	IW3_TRACKER_PART_NONE = 0,
	IW3_TRACKER_PART_FOLLOW,
	IW3_TRACKER_PART_PREV_CHANNELS,
	IW3_TRACKER_PART_NEXT_CHANNELS,
	IW3_TRACKER_PART_MUTE,
	IW3_TRACKER_PART_SOLO
} iw3_tracker_part_kind;

typedef struct iw3_tracker_part
{
	iw3_tracker_part_kind kind;
	int32_t index; /* visible channel index 0..visible_channels-1 for MUTE/SOLO */
} iw3_tracker_part;

/* State embedded by the media view in its block for the tracker monitor UI_CANVAS. */
typedef struct iw3_tracker_monitor_state
{
	ui_canvas_state canvas;
	struct iw3_display_state* display; /* borrowed from media view */
	bool has_controls;

	const iw3_tracker_tune_details* details; /* retained */
	const iw3_tracker_pattern* pattern;      /* retained */
	int32_t channels[IW3_TRACKER_MAX_CHANNELS];
	int32_t channel_count;

	/* Cached layout in pixels. */
	ld_rect bounds;
	ld_rect status;
	ld_rect follow;
	ld_rect previous_channels;
	ld_rect next_channels;
	ld_rect header;
	ld_rect grid;
	int32_t band_pad;
	int32_t numbers_width;
	int32_t line_height;
	int32_t row_height;
	double char_width;
	iw3_tracker_grid_fit fit;
	int32_t rows_visible;
	ld_rect headers[IW3_TRACKER_MAX_VISIBLE_CHANNELS];
	ld_rect mutes[IW3_TRACKER_MAX_VISIBLE_CHANNELS];
	ld_rect solos[IW3_TRACKER_MAX_VISIBLE_CHANNELS];
	int32_t visible_header_count;
	int32_t visible_toggle_count;
	float layout_scale;
	float font_scale;
	bool too_small; /* After paint: show Expand instead of a partial monitor. */

	/* Pointer interaction state. */
	iw3_tracker_part hot;
	iw3_tracker_part tracked;
	bool pressed;

	/* Motion tracking. */
	double drawn_time;
	double drawn_position;
	uint64_t drawn_revision;
} iw3_tracker_monitor_state;

/* Initializes *s for display. Does not allocate. UI thread. */
void iw3_tracker_monitor_init(iw3_tracker_monitor_state* s, struct iw3_display_state* display, bool has_controls);

/* Releases retained details and pattern. Safe on zeroed or already-destroyed state. UI thread. */
void iw3_tracker_monitor_destroy(iw3_tracker_monitor_state* s);

/* Measures the natural height in pixels for width_limit and scale. UI thread. */
int32_t iw3_tracker_monitor_measure_height(iw3_tracker_monitor_state* s, draw_text_cache* text, float scale,
                                           int32_t width_limit);

/* Paints the tracker monitor into p. UI thread (paint). */
void iw3_tracker_monitor_paint(iw3_tracker_monitor_state* s, ui_view* view, const ui_paint_event* p);

/* Handles UI_EV_POINTER (hover, click on Follow/arrows/mute/solo, and wheel row scrolling). UI thread. */
uint32_t iw3_tracker_monitor_pointer(iw3_tracker_monitor_state* s, ui_view* view, const ui_input* in);

/* Handles UI_EV_KEY (Left/Right page through channels when needed, Space plays). UI thread. */
uint32_t iw3_tracker_monitor_key(iw3_tracker_monitor_state* s, ui_view* view, const ui_input* in);

/* Handles UI_EV_STEP to drive smooth scrolling and level meter updates. UI thread. */
uint32_t iw3_tracker_monitor_step(iw3_tracker_monitor_state* s, ui_view* view, const ui_step* step);

/* Answers UI_Q_TOOLTIP for the tracker monitor's controls. UI thread. */
uint32_t iw3_tracker_monitor_tooltip(const iw3_tracker_monitor_state* s, float scale, ld_pointf at, ui_reply* reply);

/* Answers UI_Q_SNAPSHOT for the tracker monitor canvas. UI thread. */
uint32_t iw3_tracker_monitor_snapshot(const iw3_tracker_monitor_state* s, ui_reply* reply);

/* Called by the media view when the playing tracker module changes. UI thread. */
void iw3_tracker_monitor_tune_changed(iw3_tracker_monitor_state* s, ui_view* view);

/* ---- Tracker sample & instrument bank tables ----------------------------------------------------------------- */

typedef struct iw3_tracker_bank_row
{
	uint64_t key;
	char index_hex[8];
	dd_string name;
	char notes_text[16];
	char range_text[24];
	char channels_text[16];
	int32_t index;
	int32_t notes;
	int32_t lowest_note;
	int32_t channels;
	uint8_t ui_state;
	uint8_t reserved[3];
} iw3_tracker_bank_row;

enum
{
	IW3_TRACKER_BANK_FIELD_COUNT = 6
};

extern const ui_field iw3_tracker_bank_fields[IW3_TRACKER_BANK_FIELD_COUNT];

typedef struct iw3_tracker_bank_table
{
	ui_table_state table;
	iw3_array rows;  /* iw3_tracker_bank_row */
	iw3_array order; /* uint32_t */
	uint32_t sort_field;
	bool descending;
} iw3_tracker_bank_table;

typedef struct iw3_tracker_bank_state
{
	iw3_tracker_bank_table samples;
	iw3_tracker_bank_table instruments;
} iw3_tracker_bank_state;

/* Initializes *s. Does not allocate. UI thread. */
void iw3_tracker_bank_init(iw3_tracker_bank_state* s);

/* Frees arrays and unbinds if view != NULL. UI thread. */
void iw3_tracker_bank_free(iw3_tracker_bank_state* s, ui_view* view, uint32_t samples_id, uint32_t instruments_id);

/* Populates and binds the samples and instruments UI_TABLE controls from details. UI thread. */
void iw3_tracker_bank_bind(iw3_tracker_bank_state* s, ui_view* view, uint32_t samples_id, uint32_t instruments_id,
                           const iw3_tracker_tune_details* details);

/* Handles UI_EV_SORT for either bank table. UI thread. */
uint32_t iw3_tracker_bank_sort(iw3_tracker_bank_state* s, ui_view* view, uint32_t table_id, uint32_t samples_id,
                               uint32_t instruments_id, const ui_sort* sort);

#ifdef __cplusplus
}
#endif

#endif
