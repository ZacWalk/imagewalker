// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Declares the lazily listed folder tree model and the UI_LIST (UI_LIST_TREE) view shown in ImageWalker's left slot.

#ifndef IW3_VIEW_FOLDER_TREE_H
#define IW3_VIEW_FOLDER_TREE_H

#include "iw3_base.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Folder tree model --------------------------------------------------------------------------------------- */

/* A folder the tree shows: a drive at the top, or a subfolder listed when its parent first opens. */
typedef struct iw3_folder
{
	dd_string path;  /* interned UTF-8 path */
	dd_string label; /* interned display label */
	bool drive;
	uint8_t reserved[7];
} iw3_folder;

typedef struct iw3_folder_view
{
	const iw3_folder* p;
	size_t len;
} iw3_folder_view;

typedef enum iw3_folder_listing_state
{
	IW3_FOLDER_LISTING_UNKNOWN = 0,
	IW3_FOLDER_LISTING_PENDING,
	IW3_FOLDER_LISTING_LISTED
} iw3_folder_listing_state;

/* A visible row of the folder tree model. */
typedef struct iw3_folder_row
{
	iw3_folder folder;
	int32_t depth;
	bool expandable;
	bool expanded;
	bool listing;
	uint8_t reserved[1];
} iw3_folder_row;

/* One record bound to UI_LIST (UI_LIST_TREE). */
typedef struct iw3_folder_tree_record
{
	uint64_t key;
	dd_string label;
	dd_string path;
	uint32_t icon;
	uint32_t parent_row;
	uint32_t depth;
	uint32_t node_index;
	uint8_t ui_state;
	uint8_t has_children;
	uint8_t reserved[6];
} iw3_folder_tree_record;

typedef enum iw3_folder_move
{
	IW3_FOLDER_MOVE_UP = 0,
	IW3_FOLDER_MOVE_DOWN,
	IW3_FOLDER_MOVE_LEFT,
	IW3_FOLDER_MOVE_RIGHT,
	IW3_FOLDER_MOVE_HOME,
	IW3_FOLDER_MOVE_END,
	IW3_FOLDER_MOVE_PAGE_UP,
	IW3_FOLDER_MOVE_PAGE_DOWN
} iw3_folder_move;

/* Callback invoked when the model needs a folder's subfolders listed. False when the request could not be made: the
   folder is closed again, and the next expand asks again. */
typedef bool iw3_folder_list_request_fn(void* ctx, dd_string folder);

/* The folders a tree shows and which of them is selected. Nothing here touches the file system. */
typedef struct iw3_folder_tree_model
{
	iw3_folder_list_request_fn* request;
	void* request_ctx;
	iw3_array nodes;        /* iw3_folder_node */
	iw3_array roots;        /* uint32_t node indices */
	iw3_array rows;         /* iw3_folder_row */
	iw3_array row_nodes;    /* uint32_t node indices */
	iw3_array tree_records; /* iw3_folder_tree_record */
	uint32_t selected_node; /* UINT32_MAX: none */
	dd_string reveal_path;  /* interned path being revealed; empty: none */
} iw3_folder_tree_model;

/* Initializes model with optional list request callback. Writes self. Any thread. */
void iw3_folder_tree_model_init(iw3_folder_tree_model* self, iw3_folder_list_request_fn* request, void* ctx);

/* Frees all arrays held by model. Writes self. Any thread. */
void iw3_folder_tree_model_free(iw3_folder_tree_model* self);

/* Replaces the top level and collapses everything; reveals the previously selected or revealing folder. Writes self. */
void iw3_folder_tree_model_set_roots(iw3_folder_tree_model* self, iw3_folder_view roots);

/* Applies listed subfolders for folder and continues any active reveal. When memory for them is refused, the folder is
   taken back as iw3_folder_tree_model_list_failed takes it. Writes self. */
void iw3_folder_tree_model_listed(iw3_folder_tree_model* self, dd_string folder, iw3_folder_view subfolders);

/* Takes back folder's listing that could not be made: the folder is closed again with its expander, the next expand
   asks again, and a reveal through it stops with nothing selected. Writes self. */
void iw3_folder_tree_model_list_failed(iw3_folder_tree_model* self, dd_string folder);

/* Returns the currently selected row index, or false if nothing is selected. Reads self, writes *out_row. */
bool iw3_folder_tree_model_selected_row(const iw3_folder_tree_model* self, size_t* out_row);

/* Returns the currently selected folder path, or empty string if none. Reads self. */
dd_string iw3_folder_tree_model_selected_path(const iw3_folder_tree_model* self);

/* User actions. Each stops a reveal in progress; select and move return whether selection changed; expand, collapse,
   and toggle return whether rows changed. Writes self. */
bool iw3_folder_tree_model_select(iw3_folder_tree_model* self, size_t row);
bool iw3_folder_tree_model_expand(iw3_folder_tree_model* self, size_t row);
bool iw3_folder_tree_model_collapse(iw3_folder_tree_model* self, size_t row);
bool iw3_folder_tree_model_toggle(iw3_folder_tree_model* self, size_t row);
bool iw3_folder_tree_model_move(iw3_folder_tree_model* self, iw3_folder_move move, size_t page);

/* Opens folders above path, listing as needed, and selects it once shown. A listing that cannot be asked for stops the
   reveal with nothing selected. Writes self. */
void iw3_folder_tree_model_reveal(iw3_folder_tree_model* self, dd_string path);

/* Whether a reveal is currently in progress. Reads self. */
bool iw3_folder_tree_model_revealing(const iw3_folder_tree_model* self);

/* ---- File system enumeration helpers ------------------------------------------------------------------------- */

/* Appends root folders (drives on Windows; Home, mounts, and File System on POSIX) into out (iw3_folder elements).
   Returns DD_OK, DD_NO_MEMORY when memory is refused, or a sys error status. Any thread. */
dd_status iw3_folder_roots(iw3_array* out);

/* Lists non-hidden subfolders of folder into out (iw3_folder elements), joined with the platform's separator and
   sorted case-insensitively. Returns DD_OK on success, DD_CANCELLED if cancelled, DD_NO_MEMORY when memory is refused,
   or a sys error status. Any thread. */
dd_status iw3_list_subfolders(dd_string folder, const iw3_cancel* cancel, uint64_t cancel_gen, iw3_array* out);

/* ---- Folder tree view (IW3_SLOT_FOLDER_TREE) ----------------------------------------------------------------- */

typedef struct iw3_folder_tree_events
{
	void (*selected)(void* ctx, dd_string path);
	void (*dropped)(void* ctx, dd_view_string files, dd_string folder, bool move);
	void* ctx;
} iw3_folder_tree_events;

/* Returns the singleton folder tree view block for IW3_SLOT_FOLDER_TREE. UI thread. */
ui_view* iw3_folder_tree_view(void);

/* The folder tree view's callback (ui_view_fn). What the tree does not handle goes to iw3_frame_common_event. UI
   thread. */
uint32_t iw3_folder_tree_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply);

/* Initializes the folder tree view with events, or with NULL to open and fill folders through the frame. UI thread. */
void iw3_folder_tree_init(const iw3_folder_tree_events* events);

/* Frees all state held by the folder tree view; listings still running are cancelled and their answers dropped. Call
   on shutdown or between tests. UI thread. */
void iw3_folder_tree_reset(void);

/* Selects path once it is shown, opening ancestor folders as needed. UI thread. */
void iw3_folder_tree_reveal(dd_string path);

/* Lists the drives again on IW3_QUEUE_TREE; the selected folder is revealed again under them. UI thread. */
void iw3_folder_tree_refresh(void);

/* Returns whether the folder tree currently has keyboard focus. UI thread. */
bool iw3_folder_tree_has_focus(void);

/* Gives keyboard focus to the folder tree control. UI thread. */
void iw3_folder_tree_focus(void);

/* Returns a read-only pointer to the view's model (for tests). UI thread. */
const iw3_folder_tree_model* iw3_folder_tree_model_get(void);

/* Test hooks: inject roots as a drive listing sets them, subfolder listings, the request callback, and read
   folder-tree UI_LIST state. UI thread. */
void iw3_folder_tree_set_roots_for_tests(iw3_folder_view roots);
void iw3_folder_tree_listed_for_tests(dd_string folder, iw3_folder_view subfolders);
void iw3_folder_tree_set_request_for_tests(iw3_folder_list_request_fn* fn, void* ctx);
const ui_list_state* iw3_folder_tree_ui_state_for_tests(void);

#ifdef __cplusplus
}
#endif

#endif
