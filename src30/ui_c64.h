// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The Commodore 64 in the media pane: the listing of a disk, a tape or a program file, whose rows run
// what they name; a cartridge, drawn as one with its title on its label; and the machine running either, with
// the way back. The machine itself is lib64's c64_session (lib64/host/session.h).

#ifndef IW3_UI_C64_H
#define IW3_UI_C64_H

#include "files.h"
#include "iw3_base.h"
#include "lib64/host/session.h"
#include "lib64/listing.h"
#include "libdesktop/draw/textures.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_display_state;

enum
{
	IW3_C64_DISK_NO_PART = -1,
	IW3_C64_DISK_START_PART = -2,
	IW3_C64_CARTRIDGE_TITLE_CAP = 128
};

/* Computes the size the C64's picture is drawn at in avail: as large as fits, keeping its aspect, and at a whole
   multiple of its pixels when that gives up at most a fifth of the size. Writes whether a whole multiple was chosen
   to *out_whole (may be NULL). */
ld_size iw3_fit_c64_picture(ld_size avail, bool* out_whole);

/* Returns true if type is a Commodore 64 cartridge (.crt). */
bool iw3_is_c64_cartridge(dd_string extension);

/* Extracts the cartridge label title into out (uppercase ASCII, falling back to file_name). Returns view of out. */
dd_string iw3_c64_cartridge_title(const c64_listing* listing, dd_string file_name, dd_slice_u8 out);

/* Draws Commodore's own cartridge for the C64 and VIC-20 into r. UI thread (paint). */
void iw3_draw_c64_cartridge(const ui_paint_event* p, ld_rect r, dd_string title, bool hot);

/* ---- Disk / Tape / PRG listing canvas ------------------------------------------------------------------------ */

typedef struct iw3_c64_disk_state
{
	ui_canvas_state canvas;
	struct iw3_display_state* display; /* borrowed from media view */

	const c64_listing* listing;
	bool listing_allocated;
	int32_t cols;
	int32_t rows;
	uint8_t runs[C64_LISTING_MAX_ROWS];
	int32_t start_row;

	ld_rect bounds;
	ld_rect listing_bounds;
	ld_rect start_bounds;
	double scale;
	float layout_scale;

	int32_t hot;
	int32_t tracked;
	bool pressed;

	draw_textures* textures; /* optional external table; if NULL, created on demand */
	bool owns_textures;
	draw_texture_ref texture;
	draw_texture_ref reversed;
	ld_size tex_extent;
} iw3_c64_disk_state;

/* Initializes *s for display and optional shared texture table (may be NULL). UI thread. */
void iw3_c64_disk_init(iw3_c64_disk_state* s, struct iw3_display_state* display, draw_textures* textures);

/* Frees listing block, textures (if owned), and resets *s. UI thread. */
void iw3_c64_disk_free(iw3_c64_disk_state* s);

/* Releases cached GPU/draw textures while keeping listing data. UI thread. */
void iw3_c64_disk_free_resources(iw3_c64_disk_state* s);

/* Reloads the listing from display->selected_item_data. UI thread. */
void iw3_c64_disk_reload(iw3_c64_disk_state* s, ui_view* view);

/* Measures the listing height in pixels for width_limit and scale. UI thread. */
int32_t iw3_c64_disk_measure_height(const iw3_c64_disk_state* s, draw_text_cache* text, float scale,
                                    int32_t width_limit);

/* Paints the C64 listing and optional Start button into p. UI thread (paint). */
void iw3_c64_disk_paint(iw3_c64_disk_state* s, const ui_paint_event* p);

/* Handles UI_EV_POINTER (hover, click on runnable row or Start). UI thread. */
uint32_t iw3_c64_disk_pointer(iw3_c64_disk_state* s, ui_view* view, const ui_input* in);

/* Answers UI_Q_TOOLTIP for runnable rows and Start. UI thread. */
uint32_t iw3_c64_disk_tooltip(const iw3_c64_disk_state* s, float scale, ld_pointf at, ui_reply* reply);

/* Answers UI_Q_SNAPSHOT for runnable rows and Start. UI thread. */
uint32_t iw3_c64_disk_snapshot(const iw3_c64_disk_state* s, ui_reply* reply);

/* ---- Cartridge canvas ---------------------------------------------------------------------------------------- */

typedef enum iw3_c64_cartridge_part
{
	IW3_C64_CART_PART_NONE = 0,
	IW3_C64_CART_PART_CARTRIDGE,
	IW3_C64_CART_PART_START
} iw3_c64_cartridge_part;

typedef struct iw3_c64_cartridge_state
{
	ui_canvas_state canvas;
	struct iw3_display_state* display; /* borrowed from media view */

	char title[IW3_C64_CARTRIDGE_TITLE_CAP];
	int32_t row;

	ld_rect bounds;
	ld_rect cartridge;
	ld_rect start;
	float layout_scale;

	iw3_c64_cartridge_part hot;
	iw3_c64_cartridge_part tracked;
	bool pressed;
} iw3_c64_cartridge_state;

/* Initializes *s for display. UI thread. */
void iw3_c64_cartridge_init(iw3_c64_cartridge_state* s, struct iw3_display_state* display);

/* Reloads cartridge title and runnable state from display->selected_item_data. UI thread. */
void iw3_c64_cartridge_reload(iw3_c64_cartridge_state* s, ui_view* view);

/* Measures the cartridge panel height in pixels for width_limit and scale. UI thread. */
int32_t iw3_c64_cartridge_measure_height(const iw3_c64_cartridge_state* s, draw_text_cache* text, float scale,
                                         int32_t width_limit);

/* Paints the cartridge and Start button into p. UI thread (paint). */
void iw3_c64_cartridge_paint(iw3_c64_cartridge_state* s, const ui_paint_event* p);

/* Handles UI_EV_POINTER (hover and click to start cartridge). UI thread. */
uint32_t iw3_c64_cartridge_pointer(iw3_c64_cartridge_state* s, ui_view* view, const ui_input* in);

/* Answers UI_Q_TOOLTIP for cartridge and Start. UI thread. */
uint32_t iw3_c64_cartridge_tooltip(const iw3_c64_cartridge_state* s, float scale, ld_pointf at, ui_reply* reply);

/* Answers UI_Q_SNAPSHOT for cartridge and Start. UI thread. */
uint32_t iw3_c64_cartridge_snapshot(const iw3_c64_cartridge_state* s, ui_reply* reply);

/* ---- Running C64 screen (framebuffer + controls canvas) ------------------------------------------------------ */

typedef enum iw3_c64_screen_part
{
	IW3_C64_SCREEN_PART_NONE = 0,
	IW3_C64_SCREEN_PART_BACK,
	IW3_C64_SCREEN_PART_PORT
} iw3_c64_screen_part;

typedef struct iw3_c64_screen_state
{
	ui_framebuffer_state fb;
	ui_canvas_state controls;
	struct iw3_display_state* display; /* borrowed from media view */
	bool other_screen;

	c64_host_keys keys;
	uint32_t pixels[C64_FRAME_WIDTH * C64_FRAME_HEIGHT];
	uint64_t frame_number;
	uint32_t pixel_generation;
	c64_session_status drawn_status;

	ld_rect controls_bounds;
	ld_rect back;
	ld_rect port;
	ld_rect hint;
	float layout_scale;

	iw3_c64_screen_part hot;
	iw3_c64_screen_part tracked;
	bool pressed;
} iw3_c64_screen_state;

/* Initializes *s for display. Does not allocate. UI thread. */
void iw3_c64_screen_init(iw3_c64_screen_state* s, struct iw3_display_state* display, bool other_screen);

/* Binds the initial black framebuffer to fb_id on view. UI thread. */
void iw3_c64_screen_bind(iw3_c64_screen_state* s, ui_view* view, uint32_t fb_id);

/* Polls the running c64_session for a new picture and uploads it to fb_id. Returns UI_DONE if updated. UI thread. */
uint32_t iw3_c64_screen_step(iw3_c64_screen_state* s, ui_view* view, uint32_t fb_id);

/* Paints the Back, Joystick Port, and Keys Help bar (or failure message) into p. UI thread (paint). */
void iw3_c64_screen_paint_controls(iw3_c64_screen_state* s, const ui_paint_event* p);

/* Handles UI_EV_POINTER on the controls bar. UI thread. */
uint32_t iw3_c64_screen_pointer(iw3_c64_screen_state* s, ui_view* view, const ui_input* in);

/* Handles UI_EV_KEY for the running C64 keyboard and joystick. UI thread. */
uint32_t iw3_c64_screen_key(iw3_c64_screen_state* s, const ui_input* in);

/* Syncs or releases all held C64 host keys (call on focus loss or frame tick). UI thread. */
void iw3_c64_screen_sync_keys(iw3_c64_screen_state* s);
void iw3_c64_screen_release_keys(iw3_c64_screen_state* s);

/* Answers UI_Q_SNAPSHOT for the C64 screen and controls. UI thread. */
uint32_t iw3_c64_screen_snapshot(const iw3_c64_screen_state* s, ui_reply* reply);

/* Called by the media view when the C64 session starts, stops, or changes. UI thread. */
void iw3_c64_screen_machine_changed(iw3_c64_screen_state* s, ui_view* view, uint32_t fb_id);

#ifdef __cplusplus
}
#endif

#endif
