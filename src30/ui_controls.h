// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Bar controls, task-panel control blocks on libdesktop kinds, and shared control helpers (ratings,
// orientation, scrubber geometry/trim, collage layout). Mirrors Diffractor's ui_controls.h and ports ControlPanel.h.

#ifndef IW3_UI_CONTROLS_H
#define IW3_UI_CONTROLS_H

#include "app_icons.h"
#include "app_settings.h"
#include "iw3_base.h"
#include "libdesktop/draw/color.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "model.h"
#include "model_items.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Limits -------------------------------------------------------------------------------------------------- */

enum
{
	IW3_ITEM_SIZE_SLIDER_MIN = 0,
	IW3_ITEM_SIZE_SLIDER_MAX = 100,
	IW3_RATING_STAR_COUNT = 5,
	IW3_RATING_EDIT_CELL_COUNT = 6,
	IW3_SCRUBBER_MIN_KEPT_MS = 100
};

/* ---- Panel theme colours (ControlPanel) ---------------------------------------------------------------------- */

/* Returns the accent colour as text reads it (lightened on the dark theme). Any thread. */
draw_color iw3_accent_text(void);

/* Returns the background colour of a task's control panel (dialog background). Any thread. */
draw_color iw3_panel_background(void);

/* ---- Task-panel control blocks (libdesktop kinds) ------------------------------------------------------------ */

/* A task panel's opening card: symbol on a tinted square, title, and wrapped description inside a UI_PANEL. */
typedef struct iw3_panel_card_state
{
	ui_box_state panel;
	ui_icon_state icon;
	ui_label_state title;
	char title_text[IW3_LINE_CAP];
	ui_label_state body;
	char body_text[IW3_MESSAGE_CAP];
} iw3_panel_card_state;

/* Sets the card's icon, title, and description and updates the view if shown. Writes s, view. UI thread. */
void iw3_panel_card_set(iw3_panel_card_state* s, ui_view* view, uint32_t icon_id, uint32_t title_id, uint32_t body_id,
                        uint32_t icon, dd_string title, dd_string body);

/* A task panel's compact slider with an editable numeric readout. */
typedef struct iw3_panel_slider_state
{
	ui_label_state label;
	ui_slider_state slider;
	ui_number_state number;
	bool dragging;
} iw3_panel_slider_state;

/* Syncs both slider and number readout to value and updates view if shown. Writes s, view. UI thread. */
void iw3_panel_slider_set(iw3_panel_slider_state* s, ui_view* view, uint32_t slider_id, uint32_t number_id,
                          double value);

/* A task panel's folder picker row (read-only UI_EDIT + Browse UI_BUTTON). */
typedef struct iw3_panel_folder_state
{
	ui_label_state label;
	ui_edit_state edit;
	char path[IW3_PATH_CAP];
	ui_button_state browse;
} iw3_panel_folder_state;

/* Sets the folder path and updates the edit control if shown. Writes s, view. UI thread. */
void iw3_panel_folder_set(iw3_panel_folder_state* s, ui_view* view, uint32_t edit_id, dd_string path);

/* A task panel's text field with optional trailing action button. */
typedef struct iw3_panel_text_state
{
	ui_label_state label;
	ui_edit_state edit;
	char text[IW3_LINE_CAP];
	char undo[IW3_LINE_CAP];
	ui_button_state action;
} iw3_panel_text_state;

/* Sets the text field content and updates view if shown. Writes s, view. UI thread. */
void iw3_panel_text_set(iw3_panel_text_state* s, ui_view* view, uint32_t edit_id, dd_string text);

/* ---- Filter box (status bar: item filter) -------------------------------------------------------------------- */

typedef struct iw3_filter_box_state
{
	ui_edit_state edit;
	char text[IW3_LINE_CAP];
	char undo[IW3_LINE_CAP];
	char original_text[IW3_LINE_CAP];
	bool focused;
} iw3_filter_box_state;

/* Initializes a filter box state with initial_text. Writes s. UI thread. */
void iw3_filter_box_init(iw3_filter_box_state* s, dd_string initial_text);

/* Tracks focus gain/loss and snapshots current_filter on focus gain for Escape rollback. Writes s. UI thread. */
void iw3_filter_box_focus(iw3_filter_box_state* s, bool has_focus, dd_string current_filter);

/* Handles UI_EV_CHANGE: updates item filter and invalidates layout and redraw. Writes s, vs. UI thread. */
void iw3_filter_box_on_change(iw3_filter_box_state* s, iw3_view_state* vs, dd_string text);

/* Handles UI_EV_COMMIT (Enter): returns focus to the active view. Returns true. UI thread. */
bool iw3_filter_box_on_commit(iw3_filter_box_state* s);

/* Handles UI_EV_CANCEL (Escape): restores original_text, updates the filter and control id, and focuses the active view.
   Returns true. Writes s, vs, view. UI thread. */
bool iw3_filter_box_on_cancel(iw3_filter_box_state* s, iw3_view_state* vs, ui_view* view, uint32_t id);

/* Writes text into the filter box buffer and updates control id on view. Writes s, view. UI thread. */
void iw3_filter_box_set_text(iw3_filter_box_state* s, ui_view* view, uint32_t id, dd_string text);

/* ---- Item size slider (status bar) --------------------------------------------------------------------------- */

typedef struct iw3_item_size_slider_state
{
	ui_slider_state slider;
	bool dragging;
} iw3_item_size_slider_state;

/* Initializes the item size slider from iw3_setting(). Writes s. UI thread. */
void iw3_item_size_slider_init(iw3_item_size_slider_state* s);

/* Handles UI_EV_CHANGE (tracking == true) and UI_EV_COMMIT (tracking == false) for the item size slider. Updates
   iw3_setting(), invalidates view layout, and returns focus to the view when a drag ends. Writes s. UI thread. */
void iw3_item_size_slider_on_change(iw3_item_size_slider_state* s, double value, bool tracking);

/* Syncs the slider value from iw3_setting() when not currently dragging, updating control id on view if changed.
   Writes s, view. UI thread. */
void iw3_item_size_slider_sync(iw3_item_size_slider_state* s, ui_view* view, uint32_t id);

/* ---- Totals label (status bar) ------------------------------------------------------------------------------- */

/* ---- Title controls (title bar) ------------------------------------------------------------------------------ */

typedef struct iw3_title_controls_state
{
	ui_commands_state nav_left;
	ui_commands_state nav_right;
	ui_commands_state caption;
} iw3_title_controls_state;

/* Initializes the title controls state. Writes s. UI thread. */
void iw3_title_controls_init(iw3_title_controls_state* s);

/* Returns the speaker icon for media_volume (0..2000). Any thread. */
iw3_icon iw3_volume_icon(int32_t media_volume);

/* ---- Shared control helpers (ratings, orientation, scrubber, collage) ---------------------------------------- */

/* Returns the display string for orientation o, or empty for unknown. Any thread. */
dd_string iw3_orientation_to_string(dd_orientation o);

/* Maps a pointer x coordinate inside rating_bounds to a 1..5 star rating. Any thread. */
int32_t iw3_rating_from_point(ld_rectf rating_bounds, ld_pointf loc);

/* Maps a cell index (0..5) in the 6-cell rating editor (Reject + 5 stars) to -1 or 1..5. Any thread. */
int32_t iw3_rating_edit_cell_to_rating(int32_t cell);

/* Computes the scrubber track bounds inside logical_bounds, reserving time_width on each side when wide enough.
   Any thread. */
ld_rectf iw3_scrubber_track_bounds(ld_rectf logical_bounds, float time_width);

/* Maps timeline time t (seconds) within [media_start, media_end] to an x coordinate inside track. Any thread. */
float iw3_scrubber_x_of_time(ld_rectf track, double t, double media_start, double media_end);

/* Moves time t by horizontal pointer delta dx in dips at track_width scale, clamped to [media_start, media_end].
   Any thread. */
double iw3_scrubber_time_moved(double t, float dx, float track_width, double media_start, double media_end);

/* Computes the kept [start, end] trim range in seconds, clamped to [media_start, media_end]. Any thread. */
void iw3_scrubber_kept_range(double trim_start, double trim_end, double media_start, double media_end,
                             double* out_start, double* out_end);

#ifdef __cplusplus
}
#endif

#endif
