// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Dialog management and layout over libdesktop's ui_dialog_show. Provides the generic
// modal dialog (title, icon, Markdown text, optional UI_FORM, up to four buttons), the status
// dialog for background work with optional Cancel, extra row kinds for C++ controls that do not
// map onto UI_FORM, and agent inspection/button-press helpers.

#ifndef IW3_UI_DIALOG_H
#define IW3_UI_DIALOG_H

#include "app_icons.h"
#include "iw3_base.h"
#include "libdesktop/draw/textures.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/window.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Generic dialog contract (ui-architecture.md section 4) --------------------------------------------------- */

typedef enum iw3_dialog_button
{
	IW3_DIALOG_OK = 1,
	IW3_DIALOG_CANCEL,
	IW3_DIALOG_YES,
	IW3_DIALOG_NO,
	IW3_DIALOG_RETRY,
	IW3_DIALOG_CUSTOM1,
	IW3_DIALOG_CUSTOM2,
	IW3_DIALOG_CUSTOM3
} iw3_dialog_button;

/* Called on the UI thread after the dialog closes. button is the iw3_dialog_button pressed, or IW3_DIALOG_CANCEL when
   closed by Escape or the window's close button. */
typedef void iw3_dialog_fn(void* ctx, uint32_t button);

typedef struct iw3_dialog_spec
{
	dd_string title;
	uint32_t icon;                    /* iw3_icon */
	dd_string text;                   /* Markdown */
	const ui_form_field* form_fields; /* optional: a UI_FORM over form_struct (ui/bind.h's ui_form, ui_bind_form) */
	uint32_t form_field_count;
	void* form_struct;        /* the caller's, read and written by the form; lives until the callback */
	uint32_t buttons[4];      /* iw3_dialog_button; 0 ends */
	dd_string button_text[4]; /* empty: the button's own word */
	uint32_t default_button;
	float width;              /* dips; 0: the theme's */
	bool shows_work;          /* a status of work under way, not a question: the agent waits it out */
	dd_string about_version;  /* nonempty selects the About layout */
	dd_image_view about_logo; /* optional; copied into the supplied texture table when shown */
} iw3_dialog_spec;

/* Shows the generic dialog over iw3_frame_window(), replacing any already-open generic dialog (closing it with
   IW3_DIALOG_CANCEL). Never waits; calls fn(ctx, button) on the UI thread when closed. UI thread only. */
dd_status iw3_dialog_show(const iw3_dialog_spec* spec, iw3_dialog_fn* fn, void* ctx);

/* Shows an OK message dialog. fn and ctx may be NULL. UI thread only. */
dd_status iw3_dialog_message(uint32_t icon, dd_string title, dd_string text, iw3_dialog_fn* fn, void* ctx);

/* Shows an OK / Cancel confirmation dialog. ok_text empty uses the default OK word. UI thread only. */
dd_status iw3_dialog_confirm(uint32_t icon, dd_string title, dd_string text, dd_string ok_text, iw3_dialog_fn* fn,
                             void* ctx);

/* ---- Status dialog (work under way) -------------------------------------------------------------------------- */

/* Shows the status dialog with an indeterminate or determinate progress bar and optional Cancel button.
   on_cancel(ctx, IW3_DIALOG_CANCEL) is called if the user cancels. UI thread only. */
dd_status iw3_dialog_status_show(uint32_t icon, dd_string text, bool can_cancel, iw3_dialog_fn* on_cancel, void* ctx);

/* Updates the status dialog's text and progress (total == 0 for indeterminate). No-op if not open. UI thread only. */
void iw3_dialog_status_update(dd_string text, int64_t done, int64_t total);

/* Closes the status dialog without invoking on_cancel. No-op if not open. UI thread only. */
void iw3_dialog_status_close(void);

/* ---- Agent and inspection helpers ---------------------------------------------------------------------------- */

/* Whether any dialog (generic, status, or tracked custom view) is currently open. UI thread only. */
bool iw3_dialog_is_open(void);

/* The frontmost open dialog view, or NULL when none is open. UI thread only. */
ui_view* iw3_dialog_current(void);

/* Whether the frontmost open dialog shows background work under way (agent waits it out). UI thread only. */
bool iw3_dialog_shows_work(void);

/* Title and text of the frontmost generic/status dialog (empty for custom views or when none open). UI thread only. */
dd_string iw3_dialog_title(void);
dd_string iw3_dialog_text(void);

/* Buttons of the frontmost generic/status dialog. UI thread only. */
uint32_t iw3_dialog_button_count(void);
dd_string iw3_dialog_button_text(uint32_t index);

/* Presses a button on the frontmost dialog whose text matches word (case-insensitive, ignoring '&' mnemonics) or
   matches a standard button name. Returns DD_NOT_FOUND if no dialog is open or no button matches. UI thread only. */
dd_status iw3_dialog_press_button(dd_string word);

/* Presses the default button or Cancel on the frontmost dialog. UI thread only. */
dd_status iw3_dialog_press_default(void);
dd_status iw3_dialog_press_cancel(void);

/* Registers or unregisters a custom dialog view (shown via ui_dialog_show) so iw3_dialog_is_open() and
   iw3_dialog_current() see it. UI thread only. */
void iw3_dialog_track(ui_view* view, bool shows_work);
void iw3_dialog_untrack(ui_view* view);

/* ---- Extra row kinds for C++ dialog controls that do not map onto UI_FORM ------------------------------------ */

enum
{
	IW3_PREVIEW_STRIP_MAX = 7
};

typedef struct iw3_preview_strip
{
	const iw3_image* images[IW3_PREVIEW_STRIP_MAX];
	draw_texture_ref refs[IW3_PREVIEW_STRIP_MAX];
	draw_textures* table;
	size_t count;
} iw3_preview_strip;

/* Publish owned images; the table borrows their pixels until clear. UI thread only. */
void iw3_preview_strip_publish(iw3_preview_strip* strip, draw_textures* table);
void iw3_preview_strip_clear(iw3_preview_strip* strip);
/* Fit a published thumbnail in box. If no texture is available, leave the existing placeholder unchanged. */
void iw3_preview_strip_draw(const iw3_preview_strip* strip, size_t at, draw_recorder* rec, ld_rect box);

typedef enum iw3_dialog_extra_kind
{
	IW3_DIALOG_EXTRA_NONE = 0,
	/* Two images side by side with Before / After labels (or one image with after_orientation transform). */
	IW3_DIALOG_EXTRA_BEFORE_AFTER,
	/* Strip of up to 7 selection thumbnails + "+N" overflow badge. */
	IW3_DIALOG_EXTRA_THUMBNAILS,
	/* Wrapping row of clickable/checkable word chips. */
	IW3_DIALOG_EXTRA_WORD_CHIPS,
	/* Two integer numbers separated by "of" (e.g. track X of Y). */
	IW3_DIALOG_EXTRA_NUM_PAIR,
	/* Desktop-aspect wallpaper preview image with maximize toggle. */
	IW3_DIALOG_EXTRA_WALLPAPER
} iw3_dialog_extra_kind;

typedef void iw3_dialog_word_fn(void* ctx, dd_string word);
typedef bool iw3_dialog_word_checked_fn(void* ctx, dd_string word);

typedef struct iw3_dialog_extra_row
{
	iw3_dialog_extra_kind kind;
	dd_string label;
	union
	{
		struct
		{
			const iw3_image* before;
			const iw3_image* after;
			dd_orientation after_orientation;
		} before_after;
		struct
		{
			const iw3_image* const* images;
			size_t image_count;
			size_t total_count;
		} thumbnails;
		struct
		{
			dd_view_string words;
			iw3_dialog_word_fn* on_word;
			iw3_dialog_word_checked_fn* is_checked;
			void* ctx;
		} word_chips;
		struct
		{
			int32_t* first;
			int32_t* second;
		} num_pair;
		struct
		{
			const iw3_image* image;
			const bool* maximize;
		} wallpaper;
	} data;
} iw3_dialog_extra_row;

typedef struct iw3_dialog_extra_list
{
	const iw3_dialog_extra_row* p;
	size_t len;
} iw3_dialog_extra_list;

/* Shows a generic dialog with optional extra rows. It retains the thumbnail images on success; their array is only
   read during the call. The texture table (nullable) and pointers in other extras must outlive the dialog.
   UI thread only. */
dd_status iw3_dialog_show_ex(ui_window* w, const iw3_dialog_spec* spec, iw3_dialog_extra_list extras,
                             draw_textures* table, iw3_dialog_fn* fn, void* ctx);

/* Exposes the real blocks and their initial view headers for first-show tests without running dialog callbacks. */
typedef void iw3_dialog_test_view_fn(void* ctx, ui_view* view, const ui_view* initial);
void iw3_dialog_test_views(iw3_dialog_test_view_fn* visit, void* ctx);

/* Resets module state (for tests). UI thread only. */
void iw3_dialog_reset(void);

#ifdef __cplusplus
}
#endif

#endif
