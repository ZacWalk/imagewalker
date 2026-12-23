// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's core item representation, folder collection state, listing, item sets, and
// Explorer-style selection model. Unlike Diffractor, ImageWalker has no database index: a folder's listing is owned
// by the UI thread and rebuilt from a folder's scan (files.h). Mirroring Diffractor's df_item, df_listing, and
// df_item_set, each iw3_item holds plain data for what ImageWalker's views show of a scanned file, with interned
// strings and the ui_state byte libdesktop's collections own.

#ifndef IW3_MODEL_ITEMS_H
#define IW3_MODEL_ITEMS_H

#include "app_icons.h"
#include "files.h"
#include "iw3_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Grouping and sorting ------------------------------------------------------------------------------------ */

/* Persisted as an integer: members are only ever appended. Mirrors Diffractor's df_group_by. */
typedef enum iw3_group_by
{
	IW3_GROUP_BY_FILE_TYPE = 0,
	IW3_GROUP_BY_SHUFFLE,
	IW3_GROUP_BY_SIZE,
	IW3_GROUP_BY_EXTENSION,
	IW3_GROUP_BY_LOCATION,
	IW3_GROUP_BY_RATING_LABEL,
	IW3_GROUP_BY_DATE_CREATED,
	IW3_GROUP_BY_DATE_MODIFIED,
	IW3_GROUP_BY_CAMERA,
	IW3_GROUP_BY_RESOLUTION,
	IW3_GROUP_BY_ALBUM_SHOW,
	IW3_GROUP_BY_FOLDER,
	IW3_GROUP_BY_ASPECT_RATIO,
	IW3_GROUP_BY_DATE_ORIGINAL,
	IW3_GROUP_BY_YEAR,
	IW3_GROUP_BY_ARTIST,
	IW3_GROUP_BY_GENRE
} iw3_group_by;

enum
{
	IW3_GROUP_BY_COUNT = 17
};

static inline bool iw3_is_date_group_order(iw3_group_by order)
{
	return order == IW3_GROUP_BY_DATE_CREATED || order == IW3_GROUP_BY_DATE_MODIFIED ||
	       order == IW3_GROUP_BY_DATE_ORIGINAL;
}

typedef enum iw3_sort_by
{
	IW3_SORT_BY_DEF = 0,
	IW3_SORT_BY_NAME,
	IW3_SORT_BY_SIZE,
	IW3_SORT_BY_DATE_MODIFIED,
	IW3_SORT_BY_DATE_CREATED,
	IW3_SORT_BY_DATE_ORIGINAL,
	IW3_SORT_BY_DURATION,
	IW3_SORT_BY_DIMENSIONS
} iw3_sort_by;

enum
{
	IW3_SORT_BY_COUNT = 8
};

typedef enum iw3_aspect_ratio_bucket
{
	IW3_ASPECT_RATIO_BUCKET_SQUARE = 0,
	IW3_ASPECT_RATIO_BUCKET_FIVE_FOUR,
	IW3_ASPECT_RATIO_BUCKET_FOUR_THREE,
	IW3_ASPECT_RATIO_BUCKET_THREE_TWO,
	IW3_ASPECT_RATIO_BUCKET_SIXTEEN_TEN,
	IW3_ASPECT_RATIO_BUCKET_SIXTEEN_NINE,
	IW3_ASPECT_RATIO_BUCKET_TWENTY_ONE_NINE,
	IW3_ASPECT_RATIO_BUCKET_OTHER
} iw3_aspect_ratio_bucket;

typedef struct iw3_aspect_ratio_group
{
	iw3_aspect_ratio_bucket bucket;
	bool is_portrait;
} iw3_aspect_ratio_group;

/* Computes the aspect-ratio bucket and orientation of dimensions. Pure. */
iw3_aspect_ratio_group iw3_calc_aspect_ratio_group(ld_size dimensions);

/* The scale that fits dimensions into limit: covering it where zoom, else inside it. Pure. */
double iw3_calc_thumb_scale(ld_sizef dimensions, ld_sizef limit, bool zoom);

typedef enum iw3_item_group_display
{
	IW3_ITEM_GROUP_DISPLAY_ICONS = 0,
	IW3_ITEM_GROUP_DISPLAY_DETAIL
} iw3_item_group_display;

typedef enum iw3_item_online_status
{
	IW3_ITEM_ONLINE_STATUS_DISK = 0,
	IW3_ITEM_ONLINE_STATUS_OFFLINE
} iw3_item_online_status;

/* ---- Thumbnails' progress (UI thread) ------------------------------------------------------------------------ */

enum
{
	IW3_THUMBNAIL_NONE = 0,
	IW3_THUMBNAIL_LOADING = 1 << 0,
	IW3_THUMBNAIL_LOAD_FAILED = 1 << 1,
	IW3_THUMBNAIL_SHELL_PENDING = 1 << 2,
	IW3_THUMBNAIL_SHELL_RETRY_PENDING = 1 << 3,
	IW3_THUMBNAIL_STAGING_SURFACE = 1 << 4,
	IW3_THUMBNAIL_STAGING_REQUESTED = 1 << 5,
	IW3_THUMBNAIL_SURFACE_CACHED = 1 << 6,
	IW3_THUMBNAIL_TEXTURE_IS_COVER_ART = 1 << 7,
	IW3_THUMBNAIL_FADE_PENDING = 1 << 8,
	IW3_THUMBNAIL_INVALIDATE_ON_STAGE = 1 << 9,
	IW3_THUMBNAIL_TOOLTIP_ON_STAGE = 1 << 10,
	IW3_THUMBNAIL_LOAD_BLOCKED = IW3_THUMBNAIL_LOADING | IW3_THUMBNAIL_LOAD_FAILED | IW3_THUMBNAIL_SHELL_PENDING,
	IW3_MAX_SHELL_THUMBNAIL_RETRIES = 8
};

/* ---- Item records and the listing ---------------------------------------------------------------------------- */

/* iw3_item.flags */
enum
{
	IW3_ITEM_IS_FOLDER = 1 << 0,
	IW3_ITEM_READ_ONLY = 1 << 1,
	IW3_ITEM_ERROR = 1 << 2,
	IW3_ITEM_VISIBLE = 1 << 3,
	IW3_ITEM_LAYOUT_ASPECT_KNOWN = 1 << 4,
	IW3_ITEM_ALT_BACKGROUND = 1 << 5,
	IW3_ITEM_RETAIN_THUMBNAIL_ON_MODIFY = 1 << 6,
	IW3_ITEM_MEDIA_POSITION_CHANGED = 1 << 7,
	IW3_ITEM_LINK = 1 << 8,
	IW3_ITEM_HAS_THUMBNAIL = 1 << 9,
	IW3_ITEM_HAS_COVER_ART = 1 << 10,
	IW3_ITEM_HAS_SIZE = 1 << 11,
	IW3_ITEM_HAS_MODIFIED = 1 << 12,
	IW3_ITEM_HAS_DURATION = 1 << 13
};

/* One record of what Items shows, rebuilt from a folder's scan (files.h). Plain data, copied by value into item sets.
   Strings are interned via iw3_intern so records own no per-item heap allocations. Owned by the UI thread. */
typedef struct iw3_item
{
	uint64_t key;        /* stable 64-bit identity from path (iw3_item_key); never 0 */
	dd_string path;      /* interned full UTF-8 path */
	dd_string name;      /* interned file or folder name */
	dd_string title;     /* interned display title (caption) */
	dd_string extension; /* interned lowercase extension without dot */
	dd_string label;     /* interned colour label if known */
	iw3_item_kind kind;  /* files.h: folder, image, video, audio, document, other */
	uint64_t size;
	int64_t file_created;  /* sys time, UTC (100ns since 1601) */
	int64_t modified;      /* sys time, UTC (100ns since 1601) */
	int64_t media_created; /* metadata taken/created time (seconds or sys time; 0 if unknown) */
	int64_t thumbnail_timestamp;
	uint64_t thumbnail_request_generation;
	uint64_t thumbnail_load_generation;
	double media_position;
	int64_t duration_ms;   /* milliseconds, for UI_TYPE_DURATION */
	uint32_t width;        /* picture width as laid out */
	uint32_t height;       /* picture height as laid out */
	uint32_t layout_width; /* aspect-known, orientation-adjusted dimensions bound to UI_USE_ASPECT */
	uint32_t layout_height;
	uint32_t gallery_color;
	uint32_t flags; /* IW3_ITEM_* */
	uint32_t thumbnail_state;
	uint32_t shell_retry_count;
	int32_t random; /* shuffle order */
	int32_t rating; /* -1 = rejected, 0 = none, 1..5 = stars */
	uint8_t online_status;
	uint8_t orientation; /* dd_orientation */
	uint8_t ui_state;    /* libdesktop collection state byte (UI_ITEM_*) */
} iw3_item;

/* The key of the item at path (case-insensitive on Windows, case-sensitive on POSIX via sys_path_key); never 0.
   Any thread. */
uint64_t iw3_item_key(dd_string path);

/* Initializes *item from a scanned iw3_folder_item (files.h). Interns strings. UI thread. */
void iw3_item_init_from_scan(iw3_item* item, const iw3_folder_item* scan);

/* Updates *item's dimensions, returning true if width or height changed. UI thread. */
bool iw3_item_set_dimensions(iw3_item* item, int32_t width, int32_t height);

static inline bool iw3_item_is_folder(const iw3_item* item)
{
	return item != NULL && (item->flags & IW3_ITEM_IS_FOLDER) != 0;
}

/* A group's identity and sort key, mirroring Diffractor's df_group_key. */
typedef struct iw3_group_key
{
	uint32_t type;
	iw3_icon icon;
	int32_t order1;
	int32_t order2;
	int32_t order3;
	dd_string text1; /* interned */
	dd_string text2; /* interned */
	dd_string text3; /* interned */
} iw3_group_key;

/* Compares two group keys: negative, 0, or positive. Pure. */
int32_t iw3_group_key_cmp(const iw3_group_key* a, const iw3_group_key* b);

/* A group of the listing: a contiguous run of listing->order under one heading. */
typedef struct iw3_item_group
{
	iw3_group_key key;
	uint32_t first;
	uint32_t count;
	uint32_t display;    /* iw3_item_group_display */
	uint32_t sort_order; /* iw3_sort_by */
	uint32_t icon;       /* iw3_icon */
	bool collapsed;
	dd_string title;       /* interned */
	dd_string scroll_text; /* interned */
	int32_t scroll_tooltip_rating;
} iw3_item_group;

/* What Items shows for the current folder: item records, order indexes, and groups.
   Owned and written by the UI thread; bound in place to libdesktop collections. Freed with iw3_listing_free. */
typedef struct iw3_listing
{
	iw3_array items;     /* iw3_item */
	iw3_hash by_key;     /* key -> index in items */
	iw3_array order;     /* uint32_t indexes into items */
	iw3_array groups;    /* iw3_item_group */
	uint64_t generation; /* incremented on every clear/rebuild */
} iw3_listing;

/* Initializes an empty listing. UI thread. */
void iw3_listing_init(iw3_listing* listing);

/* Frees all memory owned by listing. UI thread. */
void iw3_listing_free(iw3_listing* listing);

/* Empties the listing and increments generation, keeping array memory for reuse. UI thread. */
void iw3_listing_clear(iw3_listing* listing);

/* Adds a copy of item to listing (or returns existing record if key is already present).
   Returns pointer to listing's record, or NULL on OOM. Pointer valid until next add. UI thread. */
iw3_item* iw3_listing_add(iw3_listing* listing, const iw3_item* item);

/* Returns the record matching key, or NULL if not found. UI thread. */
iw3_item* iw3_listing_find(const iw3_listing* listing, uint64_t key);

/* Returns the record matching path (by iw3_item_key), or NULL if not found. UI thread. */
iw3_item* iw3_listing_find_path(const iw3_listing* listing, dd_string path);

/* Returns the record at order[position], or NULL if out of bounds. UI thread. */
iw3_item* iw3_listing_at_order(const iw3_listing* listing, size_t position);

static inline size_t iw3_listing_count(const iw3_listing* listing)
{
	return listing != NULL ? listing->items.count : 0;
}

/* ---- Item sets ----------------------------------------------------------------------------------------------- */

/* A snapshot set of items (selection, command target, task input). Plain data; freed with iw3_item_set_free. */
typedef struct iw3_item_set
{
	iw3_array items; /* iw3_item */
} iw3_item_set;

/* Initializes an empty item set. Any thread. */
void iw3_item_set_init(iw3_item_set* set);

/* Copies item into set. Returns DD_NO_MEMORY on allocation failure (set unchanged). Any thread. */
dd_status iw3_item_set_add(iw3_item_set* set, const iw3_item* item);

/* Appends copies of other's items into set. Any thread. */
dd_status iw3_item_set_append(iw3_item_set* set, const iw3_item_set* other);

/* Replaces dst's contents with a copy of src. dst must be initialized. Any thread. */
dd_status iw3_item_set_copy(iw3_item_set* dst, const iw3_item_set* src);

/* Empties set, keeping capacity. Any thread. */
void iw3_item_set_clear(iw3_item_set* set);

/* Frees set's memory. Any thread. */
void iw3_item_set_free(iw3_item_set* set);

static inline size_t iw3_item_set_count(const iw3_item_set* set)
{
	return set != NULL ? set->items.count : 0;
}

static inline bool iw3_item_set_is_empty(const iw3_item_set* set)
{
	return set == NULL || set->items.count == 0;
}

static inline const iw3_item* iw3_item_set_at(const iw3_item_set* set, size_t index)
{
	return (const iw3_item*)iw3_array_at(&set->items, index);
}

/* Returns true if a and b contain the same items by key in the same order. Pure. */
bool iw3_item_set_eq(const iw3_item_set* a, const iw3_item_set* b);

/* ---- Item display info --------------------------------------------------------------------------------------- */

typedef struct iw3_item_display_info
{
	char info[IW3_LINE_CAP];
	dd_string name;
	dd_string title;
	dd_string folder;
	dd_string label;
	iw3_icon icon;
	int32_t rating;
	int32_t duration_ms;
	ld_size dimensions;
	uint64_t size;
	int64_t created;
	int64_t modified;
	iw3_item_online_status online_status;
} iw3_item_display_info;

/* Populates display info for item. Pure. */
iw3_item_display_info iw3_item_populate_info(const iw3_item* item);

/* ---- CollectionState (from CollectionState.h) ---------------------------------------------------------------- */

typedef enum iw3_load_state
{
	IW3_LOAD_EMPTY = 0,
	IW3_LOAD_LOADING,
	IW3_LOAD_READY,
	IW3_LOAD_FAILED
} iw3_load_state;

/* Sortable and filterable folder contents, scan progress, and load failures.
   Owned by the UI thread; freed with iw3_collection_state_free. */
typedef struct iw3_collection_state
{
	iw3_array items;         /* iw3_folder_item */
	iw3_array visible_items; /* iw3_folder_item */
	size_t photo_count;
	size_t video_count;
	size_t audio_count;
	size_t folder_count;
	bool photos_only;
	bool videos_only;
	bool audio_only;
	bool sort_ascending;
	iw3_sort_field sort_field;
	iw3_load_state load_state;
	dd_status load_error;
} iw3_collection_state;

/* Initializes a collection state with default sort (name ascending) and empty state. UI thread. */
void iw3_collection_state_init(iw3_collection_state* self);

/* Frees arrays owned by self. UI thread. */
void iw3_collection_state_free(iw3_collection_state* self);

/* Clears items, visible items, counts, and resets load_state to IW3_LOAD_EMPTY. Keeps sort/filter settings. UI thread. */
void iw3_collection_state_clear(iw3_collection_state* self);

/* Sets load_state to IW3_LOAD_LOADING and clears load_error. UI thread. */
void iw3_collection_state_begin_load(iw3_collection_state* self);

/* Sets load_state to IW3_LOAD_FAILED and records error. UI thread. */
void iw3_collection_state_fail_load(iw3_collection_state* self, dd_status error);

/* Replaces items from scan_items (view of iw3_folder_item), sets IW3_LOAD_READY, sorts, and filters. UI thread. */
dd_status iw3_collection_state_set_items(iw3_collection_state* self, const iw3_array* scan_items);

/* Sets sort field keeping current direction, then sorts and filters. UI thread. */
void iw3_collection_state_set_sort_field(iw3_collection_state* self, iw3_sort_field field);

/* Sets sort field and direction; if changed, sorts and filters. UI thread. */
void iw3_collection_state_set_sort(iw3_collection_state* self, iw3_sort_field field, bool ascending);

/* Filter toggles (mutually exclusive: enabling one clears the other two), then re-filters. UI thread. */
void iw3_collection_state_set_photos_only(iw3_collection_state* self, bool photos_only);
void iw3_collection_state_set_videos_only(iw3_collection_state* self, bool videos_only);
void iw3_collection_state_set_audio_only(iw3_collection_state* self, bool audio_only);
void iw3_collection_state_clear_filters(iw3_collection_state* self);

/* Re-sorts and re-filters after deferred values (e.g., dimensions) arrive. UI thread. */
void iw3_collection_state_resort(iw3_collection_state* self);

/* Updates dimensions for path in items and visible_items. Returns true if found and changed. UI thread. */
bool iw3_collection_state_set_dimensions(iw3_collection_state* self, dd_string path, int32_t width, int32_t height);

/* ---- SelectionModel (from SelectionModel.h) ------------------------------------------------------------------ */

typedef struct iw3_layout_element_bound
{
	int32_t id;
	ld_rect bounds;
} iw3_layout_element_bound;

typedef struct iw3_layout_element_bound_view
{
	const iw3_layout_element_bound* p;
	size_t len;
} iw3_layout_element_bound_view;

typedef struct iw3_index_view
{
	const int32_t* p;
	size_t len;
} iw3_index_view;

/* Explorer-style focus, range, toggle, keyboard, and marquee selection semantics.
   Owned by the UI thread; freed with iw3_selection_model_free. */
typedef struct iw3_selection_model
{
	int32_t count;
	int32_t focus;
	int32_t anchor;
	size_t selected_count;
	iw3_array selected;     /* uint8_t (0 or 1) */
	iw3_array marquee_base; /* uint8_t (0 or 1) */
} iw3_selection_model;

typedef void iw3_selection_visit_fn(void* ctx, int32_t index);

/* Initializes an empty selection model. UI thread. */
void iw3_selection_model_init(iw3_selection_model* self);

/* Frees arrays owned by self. UI thread. */
void iw3_selection_model_free(iw3_selection_model* self);

/* Resets for count items, clearing selection and setting focus/anchor to 0 (or -1 if count == 0). UI thread. */
void iw3_selection_model_reset(iw3_selection_model* self, int32_t count);

/* Handles pointer click at index with control/shift modifiers. UI thread. */
void iw3_selection_model_click(iw3_selection_model* self, int32_t index, bool control, bool shift);

/* Starts a marquee drag. If additive, snapshots current selection; otherwise starts empty.
   If origin_index is valid, sets focus and anchor to origin_index. UI thread. */
void iw3_selection_model_begin_marquee(iw3_selection_model* self, bool additive, int32_t origin_index);

/* Updates marquee selection from hit_ids over marquee_base. UI thread. */
void iw3_selection_model_marquee(iw3_selection_model* self, iw3_index_view hit_ids);

/* Updates marquee selection by intersecting items' bounds with area. UI thread. */
void iw3_selection_model_marquee_rects(iw3_selection_model* self, iw3_layout_element_bound_view items, ld_rect area);

/* Handles keyboard navigation to index with control/shift modifiers. UI thread. */
void iw3_selection_model_navigate(iw3_selection_model* self, int32_t index, bool control, bool shift);

/* Clears selection while preserving focus and setting anchor = focus. UI thread. */
void iw3_selection_model_clear(iw3_selection_model* self);

/* Selects all items and sets focus/anchor = 0 if count > 0. UI thread. */
void iw3_selection_model_select_all(iw3_selection_model* self);

/* Resets to count, restores selected indexes, and sets focus (or clamped fallback_focus). UI thread. */
void iw3_selection_model_restore(iw3_selection_model* self, int32_t count, iw3_index_view selected, int32_t focus,
                                 int32_t fallback_focus);

/* Moves focus by delta (clamped to [0, count - 1]), selecting only the new focus. Returns new focus or -1. UI thread. */
int32_t iw3_selection_model_move_focus(iw3_selection_model* self, int32_t delta);

/* Selects index alone, or if secondary && focus >= 0, selects both focus and index. UI thread. */
void iw3_selection_model_compare_select(iw3_selection_model* self, int32_t index, bool secondary);

/* Returns the first selected index != focus, or -1 if none. Pure. */
int32_t iw3_selection_model_secondary(const iw3_selection_model* self);

/* Returns true if index is valid and selected. Pure. */
bool iw3_selection_model_contains(const iw3_selection_model* self, int32_t index);

/* Appends all selected int32_t indexes into out_indexes (iw3_array of int32_t). UI thread. */
dd_status iw3_selection_model_selected(const iw3_selection_model* self, iw3_array* out_indexes);

/* Calls fn(ctx, index) for each selected index in ascending order. UI thread. */
void iw3_selection_model_for_each(const iw3_selection_model* self, iw3_selection_visit_fn* fn, void* ctx);

static inline size_t iw3_selection_model_count(const iw3_selection_model* self)
{
	return self != NULL ? self->selected_count : 0;
}

static inline int32_t iw3_selection_model_focus(const iw3_selection_model* self)
{
	return self != NULL ? self->focus : -1;
}

#ifdef __cplusplus
}
#endif

#endif
