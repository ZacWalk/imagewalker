// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Non-UI file enumeration, metadata extraction, image decoding/saving, sidecars, and atomic
// file publication over libfiles and libdesktop.

#ifndef IW3_FILES_H
#define IW3_FILES_H

#include "iw3_base.h"
#include "model_dates.h"
#include "model_location.h"
#include "model_property.h"

#include "libdesktop/draw/surface.h"
#include "libdesktop/sys/file.h"

#include "libfiles/base.h"
#include "libfiles/decode.h"
#include "libfiles/encode.h"
#include "libfiles/exif.h"
#include "libfiles/hdr.h"
#include "libfiles/identify.h"
#include "libfiles/media.h"
#include "libfiles/pixels.h"
#include "libfiles/properties.h"
#include "libfiles/scan.h"
#include "libfiles/types.h"
#include "libfiles/xmp.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Classification, sorting, and save formats --------------------------------------------------------------- */

typedef enum iw3_item_kind
{
	IW3_ITEM_FOLDER = 0,
	IW3_ITEM_IMAGE,
	IW3_ITEM_DOCUMENT,
	IW3_ITEM_VIDEO,
	IW3_ITEM_AUDIO,
	IW3_ITEM_OTHER
} iw3_item_kind;

typedef enum iw3_sort_field
{
	IW3_SORT_NAME = 0,
	IW3_SORT_MODIFIED,
	IW3_SORT_TYPE,
	IW3_SORT_SIZE,
	IW3_SORT_DIMENSIONS,
	IW3_SORT_DURATION
} iw3_sort_field;

/* ImageWalker 3.0's output formats (preserving historical numeric values for saved PasteImageFormat). */
typedef enum iw3_image_save_format
{
	IW3_SAVE_PNG = 0,
	IW3_SAVE_JPEG = 1,
	IW3_SAVE_BMP = 2,
	IW3_SAVE_TIFF = 3,
	IW3_SAVE_WEBP = 4,
	IW3_SAVE_JXL = 5,
	IW3_SAVE_AVIF = 6
} iw3_image_save_format;

typedef struct iw3_image_save_format_view
{
	const iw3_image_save_format* p;
	size_t len;
} iw3_image_save_format_view;

typedef enum iw3_image_format
{
	IW3_IMAGE_FORMAT_UNKNOWN = 0,
	IW3_IMAGE_FORMAT_JPEG,
	IW3_IMAGE_FORMAT_PNG,
	IW3_IMAGE_FORMAT_WEBP,
	IW3_IMAGE_FORMAT_JXL,
	IW3_IMAGE_FORMAT_AVIF
} iw3_image_format;

enum
{
	IW3_SHARED_ENCODED_IMAGE = IW3_SHARED_FIRST_MODULE + 1,
	IW3_MAX_IMAGE_DIMENSION = 65535
};

/* ---- Encoded image ------------------------------------------------------------------------------------------- */

typedef struct iw3_encoded_image
{
	iw3_shared shared; /* kind IW3_SHARED_ENCODED_IMAGE */
	size_t len;
	ld_size dimensions;
	iw3_image_format format;
	dd_orientation orientation;
	/* len bytes follow */
} iw3_encoded_image;

iw3_encoded_image* iw3_encoded_image_make(dd_view_u8 data, ld_size dimensions, iw3_image_format format,
                                          dd_orientation orientation);
const iw3_encoded_image* iw3_encoded_image_retain(const iw3_encoded_image* image);
void iw3_encoded_image_release(const iw3_encoded_image* image);
dd_view_u8 iw3_encoded_image_data(const iw3_encoded_image* image);

static inline bool iw3_encoded_image_is_empty(const iw3_encoded_image* i)
{
	return i == NULL || i->format == IW3_IMAGE_FORMAT_UNKNOWN || i->len == 0 || i->dimensions.width == 0 ||
	       i->dimensions.height == 0;
}

static inline bool iw3_encoded_image_is_valid(const iw3_encoded_image* i)
{
	return !iw3_encoded_image_is_empty(i);
}

/* ---- Folder items, snapshots, and attributes ----------------------------------------------------------------- */

typedef struct iw3_folder_item
{
	dd_string path; /* interned */
	iw3_item_kind kind;
	uint64_t size;
	int64_t modified; /* sys time (UTC 100ns since 1601) */
	int32_t width;
	int32_t height;
	bool has_size;
	bool has_modified;
	int64_t duration; /* 100ns units */
	bool has_duration;
} iw3_folder_item;

typedef struct iw3_file_snapshot
{
	bool exists;
	bool directory;
	bool read_only;
	bool reparse;
	uint64_t volume;
	uint64_t identity;
	uint64_t size;
	uint64_t modified;
	uint64_t created;
} iw3_file_snapshot;

static inline bool iw3_file_snapshot_eq(const iw3_file_snapshot* a, const iw3_file_snapshot* b)
{
	return a->exists == b->exists && a->directory == b->directory && a->read_only == b->read_only &&
	       a->reparse == b->reparse && a->volume == b->volume && a->identity == b->identity && a->size == b->size &&
	       a->modified == b->modified;
}

typedef struct iw3_file_attributes
{
	bool known;
	bool hidden;
	bool directory;
	bool reparse;
} iw3_file_attributes;

/* ---- Decode intent, signal, gain map, load result ------------------------------------------------------------ */

typedef enum iw3_decode_intent
{
	IW3_DECODE_INTENT_DISPLAY = 0,
	IW3_DECODE_INTENT_THUMBNAIL,
	IW3_DECODE_INTENT_EDIT
} iw3_decode_intent;

typedef struct iw3_picture_signal
{
	bool has_hdr;
	lf_hdr_description hdr;
	bool narrowed;
	bool tone_mapped;
	bool gain_map;
	iw3_array profile; /* uint8_t */
} iw3_picture_signal;

void iw3_picture_signal_init(iw3_picture_signal* s);
void iw3_picture_signal_free(iw3_picture_signal* s);

typedef struct iw3_gain_map_surface
{
	const iw3_image* pixels; /* retained */
	lf_gain_map_metadata metadata;
} iw3_gain_map_surface;

void iw3_gain_map_surface_init(iw3_gain_map_surface* g);
void iw3_gain_map_surface_free(iw3_gain_map_surface* g);

typedef enum iw3_file_load_failure
{
	IW3_LOAD_FAILURE_NONE = 0,
	IW3_LOAD_FAILURE_UNREADABLE,
	IW3_LOAD_FAILURE_TOO_LARGE
} iw3_file_load_failure;

typedef struct iw3_file_load_result
{
	bool success;
	bool is_preview;
	iw3_file_load_failure reason;
	ld_size source_dimensions;
	const iw3_image* s;         /* retained */
	const iw3_encoded_image* i; /* retained */
	iw3_picture_signal signal;
} iw3_file_load_result;

void iw3_file_load_result_init(iw3_file_load_result* r);
void iw3_file_load_result_free(iw3_file_load_result* r);

typedef struct iw3_load_diagnostic
{
	ld_size source_dimensions;
	bool over_budget;
} iw3_load_diagnostic;

bool iw3_reject_over_budget_source(iw3_load_diagnostic* diagnostic, ld_size source_dimensions, dd_string format,
                                   int32_t bytes_per_pixel);

/* ---- Encode & save options ----------------------------------------------------------------------------------- */

typedef enum iw3_carry_metadata
{
	IW3_CARRY_NONE = 0,
	IW3_CARRY_COLOR_PROFILE_ONLY,
	IW3_CARRY_ALL
} iw3_carry_metadata;

typedef struct iw3_file_encode_params
{
	int32_t quality;
	int32_t bit_depth;
	bool lossless;
	iw3_carry_metadata carry;
	dd_string metadata_source; /* path to source file for metadata carry */
	bool has_hdr;
	lf_hdr_description hdr;
	bool has_gain_map;
	iw3_gain_map_surface gain_map;
	dd_view_u8 jpeg_source;
} iw3_file_encode_params;

iw3_file_encode_params iw3_file_encode_params_default(void);

typedef bool iw3_before_commit_fn(void* ctx);
typedef bool iw3_file_taken_fn(void* ctx, dd_string candidate);
typedef void iw3_scan_progress_fn(void* ctx, size_t entries, size_t images);

typedef struct iw3_staged_stream
{
	void* ctx;
	int64_t (*size)(void* ctx);
	bool (*read)(void* ctx, int64_t offset, dd_slice_u8 out);
	bool (*write)(void* ctx, int64_t offset, dd_view_u8 data);
} iw3_staged_stream;

typedef bool iw3_staged_writer_fn(void* ctx, const iw3_staged_stream* stream);

/* ---- Signatures ---------------------------------------------------------------------------------------------- */

extern const uint8_t IW3_XMP_SIGNATURE[29];
extern const uint8_t IW3_ICC_SIGNATURE[12];
extern const uint8_t IW3_EXIF_SIGNATURE[6];

bool iw3_is_exif_signature(dd_view_u8 block);

/* ---- Classification & enumeration ---------------------------------------------------------------------------- */

void iw3_set_show_hidden(bool show_hidden);
bool iw3_show_hidden(void);

bool iw3_is_raw_extension(dd_string extension);
bool iw3_is_supported_image(dd_string path);
bool iw3_is_editable_image(dd_string path);
iw3_item_kind iw3_classify(dd_string path, bool directory);

int32_t iw3_group_rank(iw3_item_kind kind);
dd_string iw3_group_name(iw3_item_kind kind);

/* Scans folder into out (initialized iw3_array of iw3_folder_item). progress may be NULL. */
dd_status iw3_scan_folder_items(dd_string folder, const iw3_cancel* cancel, uint32_t cancel_gen,
                                iw3_scan_progress_fn* progress, void* progress_ctx, iw3_array* out, dd_error* error);

/* Scans folder for supported images into out (initialized iw3_array of interned dd_string). */
dd_status iw3_scan_folder(dd_string folder, const iw3_cancel* cancel, uint32_t cancel_gen,
                          iw3_scan_progress_fn* progress, void* progress_ctx, iw3_array* out);

/* Sorts an iw3_array of iw3_folder_item by group_rank then field. DD_NO_MEMORY, the order unchanged, when the sort's
   scratch is refused. */
dd_status iw3_sort_items(iw3_array* items, iw3_sort_field field, bool ascending);

/* ---- Snapshots, attributes, digests -------------------------------------------------------------------------- */

bool iw3_snapshot_file(dd_string path, iw3_file_snapshot* out);
bool iw3_matches_snapshot(dd_string path, const iw3_file_snapshot* snapshot);
iw3_file_attributes iw3_read_attributes(dd_string path);
bool iw3_file_digest(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen, uint8_t out_sha256[32]);
uint32_t iw3_file_crc32c(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen);

/* ---- Metadata & dimensions ----------------------------------------------------------------------------------- */

iw3_item_metadata iw3_read_metadata(dd_string path);
dd_string iw3_read_colour_profile(dd_string path, dd_slice_u8 out);
/* Copies the embedded RGB ICC profile into out, or leaves it empty when none exists. */
dd_status iw3_read_colour_profile_bytes(dd_string path, iw3_array* out);
bool iw3_read_dimensions(dd_string path, int32_t* width, int32_t* height);
dd_orientation iw3_read_orientation(dd_string path);

/* ---- Image decoding & surface operations --------------------------------------------------------------------- */

/* Turns image upright according to orientation; returns a new retained iw3_image* (or retains image if already upright). */
const iw3_image* iw3_orient_upright(const iw3_image* image, dd_orientation orientation);

/* Downsamples a BGRA8/BGRX8 image by 2x into a new iw3_image* (refs 1), or NULL. */
iw3_image* iw3_downsample_bgra_2x(const iw3_image* image);

/* Decodes image at path into a new retained iw3_image* (refs 1), or NULL. */
iw3_image* iw3_load_image(dd_string path);
iw3_image* iw3_load_image_for_area(dd_string path, int32_t max_width, int32_t max_height);
iw3_image* iw3_load_image_for_edit(dd_string path, iw3_picture_signal* signal);
iw3_image* iw3_load_shown_image(dd_string path, int32_t max_width, int32_t max_height);
/* Fits within positive bounds after decoding, preserving aspect ratio and never enlarging. */
iw3_image* iw3_load_thumbnail(dd_string path, int32_t max_width, int32_t max_height);

/* Loads an embedded 32-bit BMP resource by name into a new iw3_image* (refs 1), or NULL. */
iw3_image* iw3_embedded_bitmap(dd_string name, bool* has_alpha);

/* Individual codec loaders. */
iw3_file_load_result iw3_load_raw(dd_string path, bool can_load_preview, bool wide);
iw3_image* iw3_load_heif(dd_view_u8 data, iw3_load_diagnostic* diagnostic, iw3_picture_signal* edit, bool map_to_srgb);
iw3_image* iw3_load_jxl(dd_view_u8 data, iw3_load_diagnostic* diagnostic, iw3_picture_signal* edit);
iw3_image* iw3_load_png(dd_view_u8 data, bool wide, iw3_picture_signal* edit, bool map_to_srgb);
iw3_image* iw3_load_webp(dd_view_u8 data, bool can_use_yuv, ld_size target_extent, bool map_to_srgb);
iw3_image* iw3_load_psd(dd_view_u8 data, iw3_load_diagnostic* diagnostic, bool map_to_srgb);

/* ---- Saving, rotating, and atomic file operations ------------------------------------------------------------ */

iw3_image_save_format_view iw3_writable_image_formats(void);
dd_string iw3_image_save_format_name(iw3_image_save_format format);
dd_string iw3_image_save_extension(iw3_image_save_format format);

/* Returns empty string if in-place edit is allowed, or a static/buffered reason string in out. */
dd_string iw3_in_place_edit_block_reason(dd_string path, iw3_image_save_format output_format, dd_slice_u8 out);

const iw3_encoded_image* iw3_save_surface(iw3_image_save_format format, const iw3_image* surface,
                                          const lf_embedded_metadata* metadata, const iw3_file_encode_params* params,
                                          dd_error* error);

bool iw3_save_image(const iw3_image* image, dd_string path, iw3_image_save_format format,
                    const iw3_file_encode_params* params, bool overwrite, iw3_before_commit_fn* before_commit,
                    void* before_ctx, const iw3_file_snapshot* expected, dd_slice_u8 original_location_out);

dd_status iw3_turn_jpeg_losslessly(lf_jpeg_transformer* transformer, lf_jpeg_encoder* encoder, dd_view_u8 src,
                                   draw_simple_transform transform, iw3_array* out_bytes, bool* over_budget,
                                   dd_error* error);

bool iw3_rotate_image_file(dd_string path, bool clockwise, bool keep_backup, dd_slice_u8 error_out);

dd_string iw3_next_image_path(dd_string folder, iw3_image_save_format format, dd_slice_u8 out);

/* Replaces out (an initialized iw3_array of dd_string) with primary's existing sidecar paths, interned. Any other
   status than DD_OK leaves out empty: a sidecar list made in part would part a file from its companions. */
dd_status iw3_sidecar_paths(dd_string primary, iw3_array* out);

dd_string iw3_unique_destination(dd_string proposed, iw3_file_taken_fn* also_taken, void* taken_ctx, dd_slice_u8 out);

dd_status iw3_copy_file_to(dd_string source, dd_string destination, bool overwrite, iw3_before_commit_fn* before_commit,
                           void* before_ctx, dd_error* error);

dd_status iw3_move_file_to(dd_string source, dd_string destination, bool overwrite, iw3_before_commit_fn* before_commit,
                           void* before_ctx, dd_error* error);

dd_status iw3_write_staged_file(dd_string path, const iw3_file_snapshot* expected, iw3_staged_writer_fn* writer,
                                void* writer_ctx, iw3_before_commit_fn* before_commit, void* before_ctx,
                                dd_slice_u8 original_location_out, dd_error* error);

/* Writes 32 random hex digits into out and returns a view. */
dd_string iw3_unique_suffix(dd_slice_u8 out);

/* Converts libfiles structure rows into iw3_metadata_kv_list. */
dd_status iw3_to_metadata_kv(const dd_block* block, lf_structure_row_list rows, iw3_metadata_kv_list* out);

/* ---- Media & decode helpers ---------------------------------------------------------------------------------- */

struct iw3_av_media_info;

int64_t iw3_render_max_decode_bytes(void);
const iw3_image* iw3_load_image_file_bytes(dd_view_u8 data);
const lf_media_scan_result* iw3_scan_media_reader(dd_file_reader reader, lf_scan_intent intent, bool inspect_structure);
void iw3_overlay_media_scan(const lf_media_scan_result* scan, struct iw3_av_media_info* info, dd_view_u64 stream_ids);
bool iw3_has_media_header_rule(dd_string extension);
bool iw3_media_header_matches(dd_string extension, dd_view_u8 header);
bool iw3_is_cover_art_picture_type(int32_t id3_type);

/* ---- External hooks from WP4 (av_format.c / av_sid.c / av_tracker.c) ----------------------------------------- */

bool iw3_retro_is_rendered(dd_string path);
void iw3_retro_describe(dd_string path, iw3_item_metadata* md);
void iw3_files_scan_sid_to_info(dd_view_u8 data, struct iw3_av_media_info* out);

#ifdef __cplusplus
}
#endif

#endif
