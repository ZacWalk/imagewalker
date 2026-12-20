// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Path comparison, Explorer-style natural sorting, file-name validation, known folders, DPI scaling,
// and layout geometry helpers.

#ifndef IW3_APP_UTIL_H
#define IW3_APP_UTIL_H

#include "iw3_base.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/known.h"
#include "model_items.h"
#include "model_property.h"
#include "view_list.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- DPI scaling --------------------------------------------------------------------------------------------- */

enum
{
	IW3_DEFAULT_DPI = 96
};

static inline int32_t iw3_rounded_divide(int64_t numerator, int64_t denominator)
{
	if (denominator == 0)
	{
		return 0;
	}
	const int64_t half = numerator < 0 ? -denominator / 2 : denominator / 2;
	return (int32_t)((numerator + half) / denominator);
}

static inline int32_t iw3_scale_metric(int32_t logical_value, uint32_t dpi)
{
	const uint32_t d = dpi != 0 ? dpi : (uint32_t)IW3_DEFAULT_DPI;
	return iw3_rounded_divide((int64_t)logical_value * (int64_t)d, IW3_DEFAULT_DPI);
}

static inline int32_t iw3_unscale_metric(int32_t physical_value, uint32_t dpi)
{
	const uint32_t d = dpi != 0 ? dpi : (uint32_t)IW3_DEFAULT_DPI;
	return iw3_rounded_divide((int64_t)physical_value * IW3_DEFAULT_DPI, (int64_t)d);
}

/* ---- Layout geometry ----------------------------------------------------------------------------------------- */

typedef struct iw3_size_view
{
	const ld_size* p;
	size_t len;
} iw3_size_view;

typedef struct iw3_rect_slice
{
	ld_rect* p;
	size_t len;
} iw3_rect_slice;

ld_rect iw3_fit_centered(ld_size source, ld_rect bounds);

/* Computes up to 24 golden-ratio collage cells inside bounds. Returns number of cells written into out_rects. */
size_t iw3_layout_collage(ld_rect bounds, iw3_size_view dimensions, iw3_rect_slice out_rects);

/* ---- String and path comparison ------------------------------------------------------------------------------ */

int32_t iw3_icompare(dd_string left, dd_string right);
bool iw3_iequals(dd_string left, dd_string right);
int32_t iw3_natural_compare(dd_string left, dd_string right);

int32_t iw3_path_compare(dd_string left, dd_string right);
bool iw3_path_equal(dd_string left, dd_string right);
bool iw3_path_contains(dd_string folder, dd_string candidate);

/* Appends paths whose parent folder is not `folder` (interned dd_string) into out_paths. */
dd_status iw3_outside_folder(dd_view_string paths, dd_string folder, iw3_array* out_paths);

/* Writes the lowercase extension (with leading dot, e.g. ".jpg") into out and returns a view of it. */
dd_string iw3_lowercase_extension(dd_string path, dd_slice_u8 out);

/* ---- File-name validation ------------------------------------------------------------------------------------ */

typedef enum iw3_name_problem
{
	IW3_NAME_OK = 0,
	IW3_NAME_EMPTY,
	IW3_NAME_ILLEGAL_CHARACTER,
	IW3_NAME_RESERVED,
	IW3_NAME_TRAILING_DOT_OR_SPACE,
	IW3_NAME_SEPARATOR
} iw3_name_problem;

iw3_name_problem iw3_validate_file_name(dd_string name);
dd_string iw3_describe_name_problem(iw3_name_problem problem);

/* ---- Folders and places -------------------------------------------------------------------------------------- */

dd_string iw3_module_folder(dd_slice_u8 out);
dd_string iw3_known_folder(sys_known_folder folder, dd_slice_u8 out);

typedef struct iw3_place
{
	sys_known_folder folder;
	dd_string path; /* interned */
} iw3_place;

/* Populates out_places (initialized iw3_array of iw3_place) with existing, deduplicated user place folders:
   Pictures, Video, Music, Documents, Desktop, Downloads. */
dd_status iw3_places(iw3_array* out_places);

/* ---- Rename planning ----------------------------------------------------------------------------------------- */

typedef struct iw3_rename_sidecar
{
	dd_string source;      /* interned */
	dd_string destination; /* interned */
	bool destination_exists;
	sys_file_info source_attributes;
	sys_file_info destination_attributes;
} iw3_rename_sidecar;

typedef struct iw3_rename_item
{
	dd_string source;      /* interned */
	dd_string destination; /* interned */
	bool is_folder;
	bool destination_exists;
	iw3_array sidecars; /* iw3_rename_sidecar */
	sys_file_info source_attributes;
	sys_file_info destination_attributes;
	iw3_collision_policy policy;
	dd_string original_name; /* interned */
	dd_string new_name;      /* interned */
	bool valid;
	bool noop;
	bool collides;
	bool skipped;
	bool renamed_to_avoid_collision;
} iw3_rename_item;

typedef struct iw3_rename_item_view
{
	const iw3_rename_item* p;
	size_t len;
} iw3_rename_item_view;

typedef struct iw3_rename_source
{
	dd_string source;        /* interned */
	dd_string original_name; /* interned */
	iw3_item_metadata metadata;
	bool has_metadata;
	int64_t media_created;
	bool is_folder;
	iw3_array sidecars; /* dd_string (interned) */
} iw3_rename_source;

typedef struct iw3_rename_source_view
{
	const iw3_rename_source* p;
	size_t len;
} iw3_rename_source_view;

bool iw3_unchanged_since_analysis(dd_string path, int64_t modified, uint64_t size);
dd_string iw3_format_collision_summary(iw3_collision_policy policy, int32_t count, dd_slice_u8 out);
/* Snapshots items into out_sources. Any other status than DD_OK leaves a partial snapshot, never to be planned, which
   the caller still frees with iw3_rename_sources_free. */
dd_status iw3_snapshot_rename_sources(const iw3_item_set* items, iw3_array* out_sources);
void iw3_rename_sources_free(iw3_array* sources);
/* Plans the renames into out_renames, which starts empty. Any other status than DD_OK leaves a partial plan, never to
   be run, which the caller still frees with iw3_rename_items_free. */
dd_status iw3_calc_item_renames_from_sources(iw3_rename_source_view sources, dd_string template_name, int32_t start,
                                             iw3_collision_policy policy, iw3_array* out_renames);
void iw3_rename_items_free(iw3_array* renames);
bool iw3_can_rename_items(iw3_rename_item_view renames);
int32_t iw3_count_rename_collisions(iw3_rename_item_view renames, iw3_collision_policy policy);

#ifdef __cplusplus
}
#endif

#endif
