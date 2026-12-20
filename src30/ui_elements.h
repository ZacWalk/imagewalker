// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared UI drawing functions over ui_paint_event* (mirroring Diffractor's ui_elements.h and
// ImageWalker's CanvasRenderer.h), collage layout, zoom overlay, and the selection panel stack model
// (SelectionStack.h).

#ifndef IW3_UI_ELEMENTS_H
#define IW3_UI_ELEMENTS_H

#include "app_icons.h"
#include "app_util.h"
#include "files.h"
#include "iw3_base.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/theme.h"
#include "metadata.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Text formatting flags (from CanvasRenderer.h) ----------------------------------------------------------- */

enum
{
	IW3_TEXT_LEFT = 1u << 0,
	IW3_TEXT_CENTER = 1u << 1,
	IW3_TEXT_RIGHT = 1u << 2,
	IW3_TEXT_VCENTER = 1u << 3,
	IW3_TEXT_SINGLE_LINE = 1u << 4,
	IW3_TEXT_END_ELLIPSIS = 1u << 5,
	IW3_TEXT_PATH_ELLIPSIS = 1u << 6
};

/* ---- Rate / label definitions -------------------------------------------------------------------------------- */

enum
{
	IW3_RATE_LABEL_COUNT = 6
};

typedef struct iw3_rate_label_def
{
	uint32_t icon;    /* iw3_icon */
	uint32_t command; /* iw3_command (IW3_CMD_*) */
	ui_color color;   /* 0xAABBGGRR */
	dd_string key;    /* empty for rejected */
} iw3_rate_label_def;

extern const iw3_rate_label_def iw3_rate_label_defs[IW3_RATE_LABEL_COUNT];
extern const iw3_rate_label_def iw3_rate_label_reject;

/* Finds the label def matching label (case-insensitive), or null if none. Reads label. */
const iw3_rate_label_def* iw3_find_rate_label_def(dd_string label);

/* ---- CanvasRenderer primitives (from CanvasRenderer.h & ui_elements.h) --------------------------------------- */

typedef int32_t iw3_measure_text_fn(void* ctx, dd_string text);

/* Shortens path to fit within width_px using measure(ctx, ...), keeping the last component when possible
   ("C:\Users\zac...\photo.jpg"). Writes into out and returns a view of out. Pure. */
dd_string iw3_path_ellipsis(dd_string path, int32_t width_px, iw3_measure_text_fn* measure, void* ctx, dd_slice_u8 out);

/* Measures single-line text in pixels using p->text and p->scratch. UI thread. */
ld_size iw3_measure_text(const ui_paint_event* p, draw_font font, dd_string text);

/* Fills bounds (canvas dips) with colour. UI thread. */
void iw3_draw_fill(const ui_paint_event* p, ld_rectf bounds, draw_color colour);

/* Strokes a 1px/width-px outline around bounds (canvas dips). UI thread. */
void iw3_draw_outline(const ui_paint_event* p, ld_rectf bounds, draw_color colour, float width);

/* Draws a 1px focus outline using theme->text. UI thread. */
void iw3_draw_focus(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds);

/* Fills a rounded rectangle in bounds (canvas dips). UI thread. */
void iw3_draw_rounded(const ui_paint_event* p, ld_rectf bounds, draw_color colour, float radius);

/* Draws single-line text in bounds (canvas dips) with IW3_TEXT_* alignment and ellipsis flags. UI thread. */
void iw3_draw_text_boxed(const ui_paint_event* p, draw_font font, dd_string text, ld_rectf bounds, draw_color colour,
                         uint32_t format);

/* Draws a scrollbar track and thumb (canvas dips). UI thread. */
void iw3_draw_scrollbar(const ui_paint_event* p, const ui_theme* theme, ld_rectf track, ld_rectf thumb, bool vertical);

/* Draws a highlight mark on a scrollbar track at content_pos / content_extent. UI thread. */
void iw3_draw_scrollbar_mark(const ui_paint_event* p, const ui_theme* theme, ld_rectf track, int32_t thumb_len,
                             int32_t viewport_extent, int32_t content_extent, int32_t content_pos, bool vertical);

/* ---- Panel, icon, text and badge drawing --------------------------------------------------------------------- */

/* Draws the common stack panel background (theme->panel with theme->metrics.radius rounded corners). */
void iw3_draw_stack_panel(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds);

/* Draws a single Fluent icon glyph centred in bounds (in canvas dips). Optional bg if bg.a > 0. */
void iw3_draw_icon(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, uint32_t icon, ld_rectf bounds,
                   draw_color fg, draw_color bg);

/* Draws the 5 rating stars (or rejected state when rating < 0) into bounds (in canvas dips). */
void iw3_draw_rating(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, ld_rectf bounds,
                     int32_t rating, int32_t hover_rating, bool can_edit);

/* Returns the 1-based star (1..5) at point at within bounds (in canvas dips), or 0 if outside. */
int32_t iw3_rating_hit(ld_rectf bounds, ld_pointf at);

/* Draws the rate/label badge for an item's label and rating in bounds (in canvas dips) at alpha [0..1]. */
void iw3_draw_rate_label_badge(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, ld_rectf bounds,
                               dd_string label, int32_t rating, float alpha);

/* Draws the orange pin badge in bounds (in canvas dips) at alpha [0..1]. */
void iw3_draw_pin_badge(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, ld_rectf bounds,
                        float alpha);

/* Draws a rounded badge with optional icon and text in bounds (in canvas dips). */
void iw3_draw_badge(const ui_paint_event* p, const ui_theme* theme, draw_font text_font, draw_font icon_font,
                    ld_rectf bounds, dd_string text, uint32_t icon, ui_color bg_color, ui_color fg_color);

/* Draws a progress bar into bounds (in canvas dips) for fraction in [0, 1]. */
void iw3_draw_progress_bar(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds, double fraction,
                           bool paused, bool failed);

/* Draws a media scrubber track, filled progress, and thumb into bounds (in canvas dips). */
void iw3_draw_scrubber(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds, double position,
                       double duration, double hover_fraction, bool tracking);

/* Returns the fraction [0, 1] along bounds for point at (in canvas dips). */
double iw3_scrubber_fraction_at(ld_rectf bounds, ld_pointf at);

/* Draws text with syntax/highlight runs into bounds (in canvas dips). */
void iw3_draw_text_runs(const ui_paint_event* p, draw_font font, draw_text_style style, dd_string text, ld_rectf bounds,
                        draw_color base_colour, draw_highlight_view highlights);

/* Draws a link text run in theme->link with an underline when hovered (bounds in canvas dips). */
void iw3_draw_link_run(const ui_paint_event* p, const ui_theme* theme, draw_font font, dd_string text, ld_rectf bounds,
                       bool hovered);

/* Draws the view_info_element look (shaded panel, tinted icon badge, heading, detail) in bounds (canvas dips). */
void iw3_draw_view_info(const ui_paint_event* p, const ui_theme* theme, draw_font heading_font, draw_font body_font,
                        draw_font icon_font, ld_rectf bounds, uint32_t icon, dd_string heading, dd_string detail);

/* Draws the multi-ring frame around the region shown on another screen (bounds in canvas dips). */
void iw3_draw_shown_elsewhere(const ui_paint_event* p, ld_rectf bounds, float alpha);

/* ---- Zoom navigator ------------------------------------------------------------------------------------------ */

/* What of the navigator the pointer is over. */
typedef enum iw3_zoom_part
{
	IW3_ZOOM_PART_NONE = 0,
	IW3_ZOOM_PART_THUMB,
	IW3_ZOOM_PART_FIT,
	IW3_ZOOM_PART_OUT,
	IW3_ZOOM_PART_ACTUAL,
	IW3_ZOOM_PART_IN,
	IW3_ZOOM_PART_MORE
} iw3_zoom_part;

typedef struct iw3_zoom_overlay_params
{
	int32_t scale_percent;
	bool readout_only;                   /* an inspect, or the other screen: the scale without the buttons */
	float alpha;                         /* 0 draws nothing, though the layout is still written */
	ld_rectf shown_fraction;             /* what the viewer shows, as fractions of the picture as shown; empty: all */
	draw_texture_ref zoom_texture;       /* the picture; generation 0: no navigator */
	ld_size zoom_tex_dims;               /* its pixels, as stored */
	dd_orientation zoom_tex_orientation; /* how they are shown */
	int32_t navigator_dip;               /* the thumbnail's longer side; 0: IW3_ZOOM_NAVIGATOR_DIP */
	uint8_t hover;                       /* the iw3_zoom_part under the pointer */
	uint8_t pressed;                     /* the iw3_zoom_part a held press began on */
} iw3_zoom_overlay_params;

/* Where the navigator's parts are, in the dips of the bounds it was laid out in; all empty when it is not shown. */
typedef struct iw3_zoom_overlay_layout
{
	ld_rectf label;     /* the readout, and the buttons along it */
	ld_rectf panel;     /* under the label, holding the thumbnail */
	ld_rectf navigator; /* the thumbnail */
	ld_rectf fit;
	ld_rectf out;
	ld_rectf actual;
	ld_rectf in;
	ld_rectf options;
} iw3_zoom_overlay_layout;

/* Lays the navigator out at the top right of bounds (canvas dips) and draws it: the scale, the buttons unless
   readout_only, and the picture with what is shown outlined. Writes its parts into *out_layout. */
void iw3_draw_zoom_overlay(const ui_paint_event* p, const ui_theme* theme, draw_font text_font, draw_font icon_font,
                           ld_rectf bounds, const iw3_zoom_overlay_params* params, iw3_zoom_overlay_layout* out_layout);

/* The part of the navigator at `at`, in the layout's dips. Pure. */
iw3_zoom_part iw3_zoom_overlay_hit(const iw3_zoom_overlay_layout* layout, ld_pointf at);

/* An alpha easing toward its target, one step a frame. */
typedef struct iw3_animate_alpha
{
	float val;
	float target;
} iw3_animate_alpha;

void iw3_animate_alpha_reset(iw3_animate_alpha* self, float val, float target);
void iw3_animate_alpha_set_target(iw3_animate_alpha* self, float target);

/* Moves val a step toward target; returns whether it changed. */
bool iw3_animate_alpha_step(iw3_animate_alpha* self);

/* ---- SelectionStack (from SelectionStack.h / SelectionStack.cpp) --------------------------------------------- */

typedef enum iw3_compare_equality
{
	IW3_COMPARE_EQUALITY_UNKNOWN = 0,
	IW3_COMPARE_EQUALITY_IDENTICAL,
	IW3_COMPARE_EQUALITY_PIXELS_IDENTICAL,
	IW3_COMPARE_EQUALITY_DIFFERENT
} iw3_compare_equality;

typedef struct iw3_selection_stack_actions
{
	void* ctx;
	void (*toggle_pin)(void* ctx, dd_string path);
	bool (*is_pinned)(void* ctx, dd_string path);
	void (*toggle_fullscreen)(void* ctx);
	void (*toggle_slideshow)(void* ctx);
	bool (*is_slideshow)(void* ctx);
	void (*show_playback_menu)(void* ctx);
	void (*rotate)(void* ctx, dd_string path, bool clockwise);
	void (*open_edit)(void* ctx, dd_string path);
	void (*open_item)(void* ctx, dd_string path);
	void (*show_tools_menu)(void* ctx);
	void (*delete_item)(void* ctx, dd_string path);
	void (*unselect_item)(void* ctx, dd_string path);
	void (*toggle_split_compare)(void* ctx);
	bool (*is_split_compare)(void* ctx);
	void (*select_stream)(void* ctx, iw3_verbose_stream_kind kind, int32_t stream_id);
	void (*toggle_verbose_metadata)(void* ctx);
	void (*copy_text)(void* ctx, dd_string text);
	void (*open_url)(void* ctx, dd_string url);
	void (*open_in_browser)(void* ctx, dd_string path);
} iw3_selection_stack_actions;

typedef struct iw3_selection_stack_input
{
	const iw3_folder_item* items;
	size_t item_count;
	const iw3_item_metadata* const* metadata;
	size_t metadata_count;
	size_t total_selected;
	bool comparing;
	bool compact;
	bool verbose_metadata;
	const iw3_verbose_info* verbose;
	iw3_compare_equality equality;
	dd_string pinned_path;
} iw3_selection_stack_input;

typedef enum iw3_stack_row_kind
{
	IW3_STACK_ROW_BULLET = 0,
	IW3_STACK_ROW_COMPARE,
	IW3_STACK_ROW_PROSE,
	IW3_STACK_ROW_STREAM,
	IW3_STACK_ROW_LINK
} iw3_stack_row_kind;

typedef struct iw3_stack_row
{
	iw3_stack_row_kind kind;
	iw3_icon icon;
	char label[64];
	char value1[IW3_LINE_CAP];
	char value2[IW3_LINE_CAP];
	bool rank1;
	bool rank2;
	bool value2_same_as_first;
	uint32_t command; /* iw3_command or 0 */
} iw3_stack_row;

typedef struct iw3_stack_section
{
	char title[IW3_LINE_CAP];
	bool has_rating;
	int32_t rating;
	char label[64];
	char equality_banner[128];
	iw3_array rows; /* iw3_stack_row */
} iw3_stack_section;

typedef struct iw3_selection_stack
{
	iw3_array sections; /* iw3_stack_section */
} iw3_selection_stack;

/* Initializes an empty selection stack. UI thread. */
void iw3_selection_stack_init(iw3_selection_stack* stack);

/* Frees all sections and rows owned by stack. UI thread. */
void iw3_selection_stack_free(iw3_selection_stack* stack);

/* Builds the selection stack sections and rows from input. Returns DD_OK or DD_NO_MEMORY. UI thread. */
dd_status iw3_selection_stack_build(iw3_selection_stack* stack, const iw3_selection_stack_input* input);

#ifdef __cplusplus
}
#endif

#endif
