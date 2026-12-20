// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Declares the left-edge icon-only mode strip, places, and pinned folder shortcuts view (IW3_SLOT_MODE_BAR).

#ifndef IW3_VIEW_MODE_BAR_H
#define IW3_VIEW_MODE_BAR_H

#include "iw3_base.h"
#include "libdesktop/ui/command.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum iw3_mode_glyph
{
	IW3_MODE_GLYPH_BROWSE = 0,
	IW3_MODE_GLYPH_FOLDERS,
	IW3_MODE_GLYPH_CONVERT,
	IW3_MODE_GLYPH_RENAME,
	IW3_MODE_GLYPH_EDIT,
	IW3_MODE_GLYPH_FULLSCREEN,
	IW3_MODE_GLYPH_FOLDER,
	IW3_MODE_GLYPH_MORE,
	IW3_MODE_GLYPH_PICTURES,
	IW3_MODE_GLYPH_VIDEOS,
	IW3_MODE_GLYPH_MUSIC,
	IW3_MODE_GLYPH_DOCUMENTS,
	IW3_MODE_GLYPH_DESKTOP,
	IW3_MODE_GLYPH_DOWNLOADS
} iw3_mode_glyph;

enum
{
	IW3_MODE_BAR_WIDTH = 42,
	IW3_MODE_BAR_BUTTON_HEIGHT = 34,
	IW3_MODE_BAR_MAX_MODES = 16,
	IW3_MODE_BAR_MAX_SHORTCUTS = 32,
	IW3_MODE_BAR_MAX_FOOTER = 8
};

typedef struct iw3_mode_button
{
	int32_t id;
	iw3_mode_glyph glyph;
	dd_string caption;
	dd_string path; /* interned; shortcuts only */
	bool checked;
	bool enabled;
	bool removable;
	bool separator_after;
	dd_string tooltip;
	dd_string detail;
	uint16_t keys[UI_COMMAND_KEYS];
} iw3_mode_button;

typedef struct iw3_mode_button_view
{
	const iw3_mode_button* p;
	size_t len;
} iw3_mode_button_view;

typedef void iw3_mode_button_fn(void* ctx, const iw3_mode_button* button);

/* Returns the singleton mode bar view block for IW3_SLOT_MODE_BAR. UI thread. */
ui_view* iw3_mode_bar_view(void);

/* The mode bar view's callback (ui_view_fn). UI thread. */
uint32_t iw3_mode_bar_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

/* Replaces the top mode buttons and updates layout. UI thread. */
void iw3_mode_bar_set_modes(iw3_mode_button_view modes);

/* Replaces the places and pinned folder shortcuts and updates layout. UI thread. */
void iw3_mode_bar_set_shortcuts(iw3_mode_button_view shortcuts);

/* Replaces the bottom-anchored footer buttons and updates layout. UI thread. */
void iw3_mode_bar_set_footer(iw3_mode_button_view footer);

/* Updates the checked state among non-toggle mode buttons. UI thread. */
void iw3_mode_bar_set_checked(int32_t id);

/* Updates the enabled state of button id in modes or footer. UI thread. */
void iw3_mode_bar_set_enabled(int32_t id, bool enabled);

/* Registers the handler invoked when a mode, shortcut, or footer button is pressed. UI thread. */
void iw3_mode_bar_set_command_handler(iw3_mode_button_fn* fn, void* ctx);

/* Registers the handler invoked when a removable shortcut is removed via context menu. UI thread. */
void iw3_mode_bar_set_remove_handler(iw3_mode_button_fn* fn, void* ctx);

/* Returns the fixed width of the mode bar in dips. Any thread. */
int32_t iw3_mode_bar_width(void);

/* Returns whether shortcuts currently overflow into the More menu. UI thread. */
bool iw3_mode_bar_has_overflow(void);

/* Returns the index of the first overflowed shortcut. UI thread. */
size_t iw3_mode_bar_overflow_index(void);

/* Returns the caption for a mode bar repeat button by its ui_def id and snapshot key. UI thread. */
dd_string iw3_mode_bar_button_caption(uint32_t id, uint64_t key);

/* Maps a mode glyph to its Fluent icon code point. Any thread. */
uint32_t iw3_mode_bar_glyph_icon(iw3_mode_glyph glyph);

/* Resets all mode bar state. Call on shutdown or between tests. */
void iw3_mode_bar_reset(void);

size_t iw3_mode_bar_mode_bounds(ld_rect* out, size_t cap);
size_t iw3_mode_bar_shortcut_bounds(ld_rect* out, size_t cap);
void iw3_mode_bar_click_for_tests(ld_point pt);
size_t iw3_mode_bar_footer_bounds(ld_rect* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
