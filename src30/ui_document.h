// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Presents decoded documents (model_document) as a libdesktop view or embedded canvas:
// UI_CODE bound with ui_bind_document for text, UI_MARKDOWN for Markdown, and a UI_CANVAS drawing
// model_document's layout for hex dumps and source-preserving views, with selection, copy and search.

#ifndef IW3_UI_DOCUMENT_H
#define IW3_UI_DOCUMENT_H

#include "iw3_base.h"
#include "libdesktop/text/buffer.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/theme.h"
#include "model_document.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_DOC_FIND_CAP = 256
};

enum
{
	IW3_CSV_COLUMNS = 16
};
typedef struct iw3_csv_preview
{
	iw3_array rows;
	iw3_array storage;
	ui_field fields[IW3_CSV_COLUMNS + 1];
	uint32_t columns;
} iw3_csv_preview;

void iw3_csv_clear(iw3_csv_preview* csv);
dd_status iw3_csv_build(iw3_csv_preview* csv, const iw3_document_text* text);
ui_binding iw3_csv_binding(iw3_csv_preview* csv);

typedef struct iw3_archive_row
{
	uint64_t key;
	dd_string path, label;
	uint64_t size, shown_size;
	char date[24], shown_date[24];
	uint8_t state;
} iw3_archive_row;

typedef struct iw3_archive_browser
{
	iw3_array rows, order;
	dd_string folder;
} iw3_archive_browser;

void iw3_archive_clear(iw3_archive_browser* browser);
dd_status iw3_archive_prepare(iw3_archive_browser* browser);
dd_status iw3_archive_bind(iw3_archive_browser* browser, ui_view* view, uint32_t id);
bool iw3_archive_enter(iw3_archive_browser* browser, uint64_t key);
void iw3_archive_up(iw3_archive_browser* browser);

/* ---- Canvas state for model_document layout (hex dumps & source-preserving text) ----------------------------- */

typedef struct iw3_document_canvas_state
{
	iw3_document_state* doc; /* borrowed, or owned when owns_doc is true */
	dd_view_u8 bytes;        /* borrowed bytes for hex dump */
	uint8_t* owned_bytes;    /* optional owned copy from iw3_alloc() */
	size_t owned_bytes_cap;
	const dd_allocator* alloc;
	bool owns_doc;

	float line_height_dip;
	double char_width_dip;
	float dump_width_dip;
	float layout_width_dip;
	float scroll_y;
	float viewport_h;
	bool tracking;
	bool allow_select;
	uint32_t generation;

	char find_query[IW3_DOC_FIND_CAP];
	iw3_document_position find_at;
} iw3_document_canvas_state;

void iw3_document_canvas_init(iw3_document_canvas_state* self, bool allow_select);
void iw3_document_canvas_free(iw3_document_canvas_state* self);

/* Binds a borrowed iw3_document_state and borrowed bytes to the canvas. */
void iw3_document_canvas_set_borrowed(iw3_document_canvas_state* self, iw3_document_state* doc, dd_view_u8 bytes);

/* Creates an owned binary dump iw3_document_state from a copy of bytes. */
dd_status iw3_document_canvas_set_dump_bytes(iw3_document_canvas_state* self, dd_view_u8 bytes);

/* Computes layout for width_dip and returns total content height in dips. */
float iw3_document_canvas_measure(iw3_document_canvas_state* self, draw_text_cache* text_cache, draw_font code_font,
                                  float scale, float width_dip);

/* Maps a point in canvas dips to a document position. */
iw3_document_position iw3_document_canvas_position_from_point(const iw3_document_canvas_state* self, ld_rectf bounds,
                                                              ld_pointf loc, bool character);

/* Paints the visible rows of self->doc inside bounds (canvas dips). */
void iw3_document_canvas_paint(iw3_document_canvas_state* self, const ui_paint_event* p, const ui_theme* theme,
                               draw_font code_font, ld_rectf bounds);

/* Handles pointer input (press, move, release, double-click, wheel) in canvas dips. Returns true if handled. */
bool iw3_document_canvas_pointer(iw3_document_canvas_state* self, ld_rectf bounds, const ui_input* in,
                                 bool* out_need_redraw);

/* Handles keyboard input (Ctrl+C copy, Ctrl+A select all, Escape) on the canvas. Returns true if handled. */
bool iw3_document_canvas_key(iw3_document_canvas_state* self, uint16_t key, uint16_t mods, bool* out_need_redraw);

/* Copies the current selection to the system clipboard. Returns DD_OK if copied, DD_NOT_FOUND if no selection. */
dd_status iw3_document_canvas_copy(const iw3_document_canvas_state* self);

/* Finds the next occurrence of query (UTF-8) from the current caret/find_at and selects it.
   Returns true if a match was found. */
bool iw3_document_canvas_find(iw3_document_canvas_state* self, dd_string query, bool forward);

/* Answers UI_Q_SNAPSHOT for the document canvas. */
dd_status iw3_document_canvas_snapshot(const iw3_document_canvas_state* self, ld_rectf bounds, ui_reply* reply);

/* ---- Self-contained document view (UI_SWITCH: UI_CODE / UI_MARKDOWN / UI_CANVAS) ----------------------------- */

enum
{
	IW3_DOC_ID_SWITCH = 1,
	IW3_DOC_ID_CODE = 2,
	IW3_DOC_ID_MARKDOWN = 3,
	IW3_DOC_ID_CANVAS = 4
};

typedef enum iw3_document_view_mode
{
	IW3_DOC_MODE_CODE = 0,
	IW3_DOC_MODE_MARKDOWN = 1,
	IW3_DOC_MODE_CANVAS = 2
} iw3_document_view_mode;

typedef struct iw3_document_view
{
	ui_view view;
	ui_switch_state switcher;
	ui_code_state code;
	char find_buf[IW3_DOC_FIND_CAP];
	ui_markdown_state markdown;
	ui_canvas_state canvas;

	txt_buffer* buffer;
	iw3_document_canvas_state canvas_state;
	uint32_t generation;
	draw_font code_font;
} iw3_document_view;

/* Initializes an iw3_document_view block (must be zeroed or uninitialized; sets view.def/count/size). */
dd_status iw3_document_view_init(iw3_document_view* self, dd_string name);

/* Frees owned txt_buffer and canvas resources. Call after UI_EV_CLOSED. */
void iw3_document_view_free(iw3_document_view* self);

/* Binds doc + bytes to the view, choosing UI_MARKDOWN, UI_CODE (with UI_DOC_WRAP | UI_DOC_NAVIGATE), or
   UI_CANVAS (for hex dumps / binary). Calls ui_update on the view if shown. */
dd_status iw3_document_view_bind(iw3_document_view* self, iw3_document_state* doc, dd_view_u8 bytes);

/* The view callback for iw3_document_view. */
uint32_t iw3_document_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

#ifdef __cplusplus
}
#endif

#endif
