// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Pointer and key input structs translated from libdesktop UI events (Input.h), plus canvas pointer gesture
// helpers (drags, rubber bands, selection move, handle move, hover dwell, and edge scrolling) mirroring Diffractor's
// ui_controllers.h.

#ifndef IW3_UI_CONTROLLERS_H
#define IW3_UI_CONTROLLERS_H

#include "iw3_base.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/types.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Pointer and key input (from Input.h) -------------------------------------------------------------------- */

typedef enum iw3_mouse_message
{
	IW3_MOUSE_LEFT_DOWN = 0,
	IW3_MOUSE_LEFT_DOUBLE_CLICK,
	IW3_MOUSE_RIGHT_DOWN,
	IW3_MOUSE_RIGHT_UP,
	IW3_MOUSE_LEFT_UP,
	IW3_MOUSE_MOVE,
	IW3_MOUSE_WHEEL,
	IW3_MOUSE_LEAVE,
	IW3_MOUSE_CONTEXT_MENU
} iw3_mouse_message;

typedef struct iw3_mouse_input
{
	ld_point point;
	ld_point screen_point;
	bool left_button;
	bool control;
	bool shift;
	int32_t wheel_delta;
} iw3_mouse_input;

typedef struct iw3_key_input
{
	uint16_t key; /* ui_key */
	bool control;
	bool shift;
	bool alt;
} iw3_key_input;

/* Translates a libdesktop ui_input key event to iw3_key_input. Pure. */
iw3_key_input iw3_key_input_from_ui(const ui_input* in);

/* Translates a libdesktop ui_input pointer event (with scale factor and window-to-screen offset) to iw3_mouse_input.
   Pure. */
iw3_mouse_input iw3_mouse_input_from_ui(const ui_input* in, float scale, ld_point screen_origin);

/* ---- Gesture phases ------------------------------------------------------------------------------------------ */

typedef enum iw3_gesture_phase
{
	IW3_GESTURE_NONE = 0,
	IW3_GESTURE_BEGAN,
	IW3_GESTURE_MOVED,
	IW3_GESTURE_ENDED,
	IW3_GESTURE_CANCELLED
} iw3_gesture_phase;

/* ---- General canvas drag gesture ----------------------------------------------------------------------------- */

typedef struct iw3_drag_gesture
{
	uint16_t button; /* ui_pointer_button */
	bool pressed;
	bool active;
	float threshold;
	ld_pointf start;
	ld_pointf last;
} iw3_drag_gesture;

/* Initializes a drag gesture for button (e.g. UI_POINTER_LEFT) and movement threshold in dips (0 for immediate).
   Writes g. UI thread. */
void iw3_drag_gesture_init(iw3_drag_gesture* g, uint16_t button, float threshold);

/* Feeds a UI_EV_POINTER input to g. Returns the resulting iw3_gesture_phase. Reads in, writes g. UI thread. */
iw3_gesture_phase iw3_drag_gesture_pointer(iw3_drag_gesture* g, const ui_input* in);

/* Feeds a UI_EV_KEY input to g; Escape cancels an active drag and returns IW3_GESTURE_CANCELLED. Reads in, writes g.
   UI thread. */
iw3_gesture_phase iw3_drag_gesture_key(iw3_drag_gesture* g, const ui_input* in);

/* Cancels any active or pending drag. Writes g. UI thread. */
void iw3_drag_gesture_cancel(iw3_drag_gesture* g);

/* Returns the total offset (last - start) in dips. Reads g. UI thread. */
ld_pointf iw3_drag_gesture_delta(const iw3_drag_gesture* g);

/* ---- Canvas rubber-band selection ---------------------------------------------------------------------------- */

typedef struct iw3_rubber_band
{
	iw3_drag_gesture drag;
	float min_extent; /* minimum width/height in dips for a completed band (default 8.0f) */
} iw3_rubber_band;

/* Initializes a rubber-band gesture with min_extent in dips (0 uses 8.0f). Writes rb. UI thread. */
void iw3_rubber_band_init(iw3_rubber_band* rb, float min_extent);

/* Feeds a UI_EV_POINTER input to rb. On IW3_GESTURE_ENDED, *out_valid is true if the rectangle meets min_extent.
   Writes rb, out_rect (may be NULL), out_valid (may be NULL). UI thread. */
iw3_gesture_phase iw3_rubber_band_pointer(iw3_rubber_band* rb, const ui_input* in, ld_rectf* out_rect, bool* out_valid);

/* Feeds a UI_EV_KEY input to rb (Escape cancels). Writes rb. UI thread. */
iw3_gesture_phase iw3_rubber_band_key(iw3_rubber_band* rb, const ui_input* in);

/* ---- Selection move and handle move controllers (for Edit canvas) -------------------------------------------- */

typedef struct iw3_rect_d
{
	double left;
	double top;
	double right;
	double bottom;
} iw3_rect_d;

typedef struct iw3_quad_d
{
	double x[4];
	double y[4];
} iw3_quad_d;

typedef struct iw3_selection_move_controller
{
	iw3_drag_gesture drag;
	iw3_rect_d device_start;
	iw3_quad_d existing_selection;
	bool tracking;
} iw3_selection_move_controller;

/* Initializes a selection-move controller. Writes c. UI thread. */
void iw3_selection_move_init(iw3_selection_move_controller* c);

/* Returns the cursor for the selection-move controller (UI_CURSOR_GRABBING while tracking, UI_CURSOR_GRAB otherwise).
   Reads c. UI thread. */
ui_cursor iw3_selection_move_cursor(const iw3_selection_move_controller* c);

/* Handles pointer input for moving a selection. On IW3_GESTURE_BEGAN, caller should populate c->device_start and
   c->existing_selection. On IW3_GESTURE_MOVED or IW3_GESTURE_ENDED, *out_rect receives the updated device selection.
   On IW3_GESTURE_CANCELLED, caller restores c->existing_selection. Writes c, out_rect. UI thread. */
iw3_gesture_phase iw3_selection_move_pointer(iw3_selection_move_controller* c, const ui_input* in,
                                             iw3_rect_d* out_rect);

/* Handles key input (Escape cancels and returns IW3_GESTURE_CANCELLED). Writes c. UI thread. */
iw3_gesture_phase iw3_selection_move_key(iw3_selection_move_controller* c, const ui_input* in);

typedef struct iw3_handle_move_controller
{
	iw3_drag_gesture drag;
	iw3_rect_d device_start;
	iw3_quad_d existing_selection;
	bool tracking;
	bool left;
	bool top;
	bool right;
	bool bottom;
} iw3_handle_move_controller;

/* Initializes a handle-move controller for the specified edges/corners. Writes c. UI thread. */
void iw3_handle_move_init(iw3_handle_move_controller* c, bool left, bool top, bool right, bool bottom);

/* Returns UI_CURSOR_MOVE. */
ui_cursor iw3_handle_move_cursor(void);

/* Handles pointer input for dragging a selection handle. On IW3_GESTURE_BEGAN, caller populates c->device_start and
   c->existing_selection. On IW3_GESTURE_MOVED or IW3_GESTURE_ENDED, *out_rect receives the clamped integer-rounded
   device rect and *out_active_point (may be NULL) receives 0..3 (TL, TR, BR, BL). Writes c, out_rect,
   out_active_point. UI thread. */
iw3_gesture_phase iw3_handle_move_pointer(iw3_handle_move_controller* c, const ui_input* in, iw3_rect_d* out_rect,
                                          int32_t* out_active_point);

/* Handles key input (Escape cancels and returns IW3_GESTURE_CANCELLED). Writes c. UI thread. */
iw3_gesture_phase iw3_handle_move_key(iw3_handle_move_controller* c, const ui_input* in);

/* ---- Hover dwell and edge scrolling (for canvases) ----------------------------------------------------------- */

typedef struct iw3_hover_dwell
{
	ld_pointf anchor;
	double entered_at;
	double delay_seconds;
	float tolerance;
	bool inside;
	bool fired;
} iw3_hover_dwell;

/* Initializes a hover dwell tracker with delay_seconds (e.g. 0.4) and move tolerance in dips (e.g. 4.0f). Writes d.
   UI thread. */
void iw3_hover_dwell_init(iw3_hover_dwell* d, double delay_seconds, float tolerance);

/* Updates hover dwell from a pointer input (move/leave). Resets timer if pointer moved beyond tolerance. Writes d.
   UI thread. */
void iw3_hover_dwell_pointer(iw3_hover_dwell* d, const ui_input* in, double now);

/* Returns true once when the pointer has remained inside within tolerance for delay_seconds. Writes d. UI thread. */
bool iw3_hover_dwell_ready(iw3_hover_dwell* d, double now);

/* Resets hover dwell state. Writes d. UI thread. */
void iw3_hover_dwell_reset(iw3_hover_dwell* d);

/* Computes scroll delta in dips for edge scrolling during a canvas drag when pointer is within margin of viewport
   edges. Returns {0, 0} when pointer is inside the inner region or dt <= 0. UI thread. */
ld_pointf iw3_edge_scroll_step(ld_rectf viewport, ld_pointf pointer, float margin, float max_speed, double dt);

#ifdef __cplusplus
}
#endif

#endif
