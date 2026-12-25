// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Photo edit geometry (crop handles, perspective homography, document quad detection),
// non-destructive photo edit stack and pixel pipeline (rotate, straighten, crop, colour grading,
// auto-colour, auto-straighten, edit history, preview source), bounded BGRA resampler and cache,
// and lossless FFmpeg packet-copy media edits (trim, audio removal, turn, repair, ISO BMFF index-first).

#ifndef IW3_MEDIA_EDIT_H
#define IW3_MEDIA_EDIT_H

#include "iw3_base.h"
#include "libfiles/hdr.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Crop handles and bounded drag --------------------------------------------------------------------------- */

typedef enum iw3_crop_handle
{
	IW3_CROP_HANDLE_NONE = 0,
	IW3_CROP_HANDLE_MOVE,
	IW3_CROP_HANDLE_LEFT,
	IW3_CROP_HANDLE_TOP,
	IW3_CROP_HANDLE_RIGHT,
	IW3_CROP_HANDLE_BOTTOM,
	IW3_CROP_HANDLE_TOP_LEFT,
	IW3_CROP_HANDLE_TOP_RIGHT,
	IW3_CROP_HANDLE_BOTTOM_RIGHT,
	IW3_CROP_HANDLE_BOTTOM_LEFT
} iw3_crop_handle;

/* Returns the crop handle at point within radius of crop's edges/corners, or MOVE inside, or NONE. Pure. */
iw3_crop_handle iw3_crop_handle_at(ld_rect crop, ld_point point, int32_t radius);

/* Returns the updated crop rectangle after dragging handle by delta, clamped within bounds. Pure. */
ld_rect iw3_drag_crop(ld_rect initial, ld_rect bounds, iw3_crop_handle handle, ld_point delta);

/* ---- Perspective geometry and document detection ------------------------------------------------------------- */

typedef struct iw3_corner
{
	double x;
	double y;
} iw3_corner;

/* Clockwise in image coordinates: top-left, top-right, bottom-right, bottom-left.
   Coordinates refer to the outer pixel centres, not the edges of the pixel cells. */
typedef struct iw3_quad
{
	iw3_corner corners[4];
} iw3_quad;

static const iw3_quad iw3_quad_whole_picture = {{{0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}}};

bool iw3_quad_eq(iw3_quad a, iw3_quad b);

/* True when all 4 corners lie in [0, 1] and form a strictly convex clockwise quadrilateral. Pure. */
bool iw3_quad_valid(iw3_quad corners);

/* Computes output dimensions for perspective correction; refuses > 128M pixels or > 4x source area.
   Returns {0, 0} on invalid geometry. Pure. */
ld_size iw3_perspective_size(ld_size source, iw3_quad corners);

/* Applies inverse projective sampling with straight-alpha output.
   Reads source; returns a newly retained iw3_image* (caller releases with iw3_image_release),
   or NULL on invalid geometry, non-packed format, or allocation failure. Safe from any thread. */
iw3_image* iw3_correct_perspective(const iw3_image* source, iw3_quad corners);

/* Conservative closed-page detector. Works with bright or dark pages against a contrasting background.
   Reads source; writes *out and returns true when a document quad is found, false otherwise. Safe from any thread. */
bool iw3_detect_document(const iw3_image* source, iw3_quad* out);

/* ---- Pixel helpers ------------------------------------------------------------------------------------------- */

static inline uint32_t iw3_unpack_bgr555(uint16_t value)
{
	return ((uint32_t)(value & 0x001fu) << 3) | ((uint32_t)(value & 0x03e0u) << 6) | ((uint32_t)(value & 0x7c00u) << 9);
}

bool iw3_valid_pixels(int32_t width, int32_t height, size_t count);
ld_point iw3_rotated_point(int32_t x, int32_t y, int32_t width, int32_t height, int32_t quarters);

/* Rotates source by quarters * 90 degrees clockwise. Caller releases returned iw3_image*. Safe from any thread. */
iw3_image* iw3_rotate_quarters(const iw3_image* source, int32_t quarters);

/* ---- Non-destructive photo edit stack ------------------------------------------------------------------------ */

/* Every value is neutral at zero, so a zero-initialized stack is the identity. */
typedef struct iw3_image_edits
{
	bool has_perspective;
	iw3_quad perspective; /* source-normalized, before rotate/straighten/crop */
	int32_t rotation;     /* quarter turns clockwise, 0..3 */
	int32_t straighten;   /* tenths of a degree, -449..449 */
	int32_t perspective_horizontal;
	int32_t perspective_vertical;
	ld_rect crop; /* in transformed pixels; an empty rect means the whole picture */

	int32_t brightness;
	int32_t contrast;
	int32_t darks;
	int32_t midtones;
	int32_t lights;
	int32_t saturation;
	int32_t vibrance;
	int32_t temperature;
	int32_t tint;
} iw3_image_edits;

void iw3_image_edits_init(iw3_image_edits* e);
bool iw3_image_edits_eq(const iw3_image_edits* a, const iw3_image_edits* b);

static inline bool iw3_image_edits_has_rotation(const iw3_image_edits* e)
{
	return (e->rotation % 4) != 0;
}

static inline bool iw3_image_edits_has_warp(const iw3_image_edits* e)
{
	return e->straighten != 0;
}

static inline bool iw3_image_edits_has_crop(const iw3_image_edits* e)
{
	return !ld_rect_is_empty(e->crop);
}

static inline bool iw3_image_edits_has_geometry(const iw3_image_edits* e)
{
	return e->has_perspective || iw3_image_edits_has_rotation(e) || iw3_image_edits_has_warp(e) ||
	       e->perspective_horizontal != 0 || e->perspective_vertical != 0 || iw3_image_edits_has_crop(e);
}

static inline bool iw3_image_edits_has_color(const iw3_image_edits* e)
{
	return e->brightness != 0 || e->contrast != 0 || e->darks != 0 || e->midtones != 0 || e->lights != 0 ||
	       e->saturation != 0 || e->vibrance != 0 || e->temperature != 0 || e->tint != 0;
}

static inline bool iw3_image_edits_is_empty(const iw3_image_edits* e)
{
	return !iw3_image_edits_has_geometry(e) && !iw3_image_edits_has_color(e);
}

/* True when saving over the source cannot be undone from the file itself. */
static inline bool iw3_image_edits_is_irreversible(const iw3_image_edits* e)
{
	return iw3_image_edits_has_geometry(e) || iw3_image_edits_has_color(e);
}

void iw3_image_edits_reset_geometry(iw3_image_edits* e);
void iw3_image_edits_reset_color(iw3_image_edits* e);

/* ---- Colour histogram ---------------------------------------------------------------------------------------- */

typedef struct iw3_color_histogram
{
	uint64_t blues[256];
	uint64_t luminance[256];
	uint64_t reds[256];
	uint64_t total;
	uint64_t neutral_total;
	double chroma_sum;
	double neutral_blue;
	double neutral_green;
	double neutral_red;
} iw3_color_histogram;

void iw3_color_histogram_init(iw3_color_histogram* h);
void iw3_color_histogram_add(iw3_color_histogram* h, dd_view_u32 pixels);
void iw3_color_histogram_add_image(iw3_color_histogram* h, dd_image_view view);

/* ---- Edit geometry and pixel pipeline ------------------------------------------------------------------------ */

/* Scales crop coordinates from full transformed image space to preview space. Pure. */
iw3_image_edits iw3_scaled_edits(const iw3_image_edits* value, ld_size source, ld_size preview);

/* The frame a warp keeps: quarter turns swap the sides, and straightening turns inside the frame. Pure. */
ld_size iw3_transformed_size(ld_size source, const iw3_image_edits* value);

/* Largest upright rectangle that still lands entirely on the perspective and straightened picture. Pure. */
ld_rect iw3_crop_bounds(ld_size source, const iw3_image_edits* value);

/* Reviewed crop pulled inside crop_bounds, or crop_bounds when no crop was set. Pure. */
ld_rect iw3_effective_crop(ld_size source, const iw3_image_edits* value);

/* Perspective, rotate, straighten, crop (if apply_crop), then colour. When profile describes a non-sRGB
   RGB picture, the colour edit is made to its sRGB rendition and carried back into the profile's colours.
   Returns a newly retained iw3_image* (caller releases with iw3_image_release), or NULL on failure.
   Safe from any thread. */
iw3_image* iw3_apply_image_edits(const iw3_image* source, const iw3_image_edits* value, bool apply_crop,
                                 const lf_hdr_description* hdr, dd_view_u8 profile);

void iw3_apply_color(dd_slice_u32 pixels, const iw3_image_edits* value);
void iw3_apply_color_image(dd_image_slice dst, const iw3_image_edits* value);

/* Sets tone and white balance from the picture's own histogram. Returns false if unusable.
   Saturated colours are not treated as neutral evidence. */
bool iw3_auto_color(const iw3_image* source, iw3_image_edits* value);
bool iw3_auto_color_from_histogram(const iw3_color_histogram* histogram, iw3_image_edits* value);

/* Recovers a tilt of up to five degrees from strong edge bands. Returns false if too few edges. */
bool iw3_auto_straighten(const iw3_image* source, iw3_image_edits* value);
bool iw3_auto_straighten_luma(dd_view_i32 luminance, ld_size size, iw3_image_edits* value);

/* Resizes source to fit pane (never enlarges) or to destination. Caller releases returned iw3_image*. */
iw3_image* iw3_make_preview(const iw3_image* source, ld_size pane);
iw3_image* iw3_resize_image(const iw3_image* source, ld_size destination);

/* ---- Edit history and preview source ------------------------------------------------------------------------- */

enum
{
	IW3_EDIT_HISTORY_CAP = 100
};

/* Draft snapshots only; saving establishes a new baseline and clears this history. Single-thread (UI). */
typedef struct iw3_edit_history
{
	iw3_array undo_stack; /* iw3_image_edits */
	iw3_array redo_stack; /* iw3_image_edits */
	int32_t group;
} iw3_edit_history;

void iw3_edit_history_init(iw3_edit_history* h);
void iw3_edit_history_free(iw3_edit_history* h);
void iw3_edit_history_clear(iw3_edit_history* h);
void iw3_edit_history_record(iw3_edit_history* h, const iw3_image_edits* before, const iw3_image_edits* after,
                             int32_t group);
bool iw3_edit_history_undo(iw3_edit_history* h, iw3_image_edits* current);
bool iw3_edit_history_redo(iw3_edit_history* h, iw3_image_edits* current);
bool iw3_edit_history_can_undo(const iw3_edit_history* h);
bool iw3_edit_history_can_redo(const iw3_edit_history* h);

/* Downscaled preview retained for interactive editing. Single-thread (UI). */
typedef struct iw3_preview_source
{
	const iw3_image* image; /* retained */
	ld_size pane;
} iw3_preview_source;

void iw3_preview_source_init(iw3_preview_source* p);
void iw3_preview_source_free(iw3_preview_source* p);
void iw3_preview_source_reset(iw3_preview_source* p);
bool iw3_preview_source_update(iw3_preview_source* p, const iw3_image* source, ld_size pane);

/* ---- Bounded BGRA resampler and cache ------------------------------------------------------------------------ */

typedef struct iw3_sample_rect
{
	double x;
	double y;
	double width;
	double height;
} iw3_sample_rect;

typedef struct iw3_resample_workspace
{
	iw3_array pixels;             /* uint32_t */
	iw3_array source_x;           /* int32_t */
	iw3_array source_x_right;     /* int32_t */
	iw3_array fraction_x;         /* uint16_t */
	iw3_array horizontal_rows[2]; /* uint32_t */
	int32_t horizontal_source_y[2];
} iw3_resample_workspace;

void iw3_resample_workspace_init(iw3_resample_workspace* ws);
void iw3_resample_workspace_free(iw3_resample_workspace* ws);

/* Resamples source_rect of source_pixels into destination_size using workspace.
   Returned view borrows from workspace->pixels until the next resample or free. */
dd_view_u32 iw3_resample_bgra(dd_view_u32 source_pixels, ld_size source_size, iw3_sample_rect source_rect,
                              ld_size destination_size, iw3_resample_workspace* workspace);

typedef struct iw3_resample_cache_entry
{
	const uint32_t* source;
	size_t source_count;
	ld_size source_size;
	iw3_sample_rect source_rect;
	ld_size destination_size;
	uint64_t cache_token;
	uint64_t last_use;
	bool valid;
	iw3_resample_workspace workspace;
} iw3_resample_cache_entry;

typedef struct iw3_resample_cache
{
	iw3_resample_cache_entry entries[2];
	iw3_resample_workspace transient;
	uint64_t clock;
	size_t hit_count;
} iw3_resample_cache;

void iw3_resample_cache_init(iw3_resample_cache* c);
void iw3_resample_cache_free(iw3_resample_cache* c);
dd_view_u32 iw3_resample_cache_resample(iw3_resample_cache* c, dd_view_u32 source_pixels, ld_size source_size,
                                        iw3_sample_rect source_rect, ld_size destination_size, uint64_t cache_token);
size_t iw3_resample_cache_hit_count(const iw3_resample_cache* c);

/* ---- Lossless media edits & remuxing ------------------------------------------------------------------------- */

typedef struct iw3_av_edits
{
	double start;
	double end;
	bool remove_audio;
	int32_t quarter_turns;
	bool index_first;
	bool repair;
} iw3_av_edits;

static inline bool iw3_av_edits_is_trimmed(const iw3_av_edits* e)
{
	return e->start > 0.0 || e->end > 0.0;
}

static inline bool iw3_av_edits_is_turned(const iw3_av_edits* e)
{
	return (e->quarter_turns % 4) != 0;
}

static inline bool iw3_av_edits_has_changes(const iw3_av_edits* e)
{
	return iw3_av_edits_is_trimmed(e) || e->remove_audio || iw3_av_edits_is_turned(e);
}

static inline bool iw3_av_edits_equal(const iw3_av_edits* a, const iw3_av_edits* b)
{
	return a->start == b->start && a->end == b->end && a->remove_audio == b->remove_audio &&
	       a->quarter_turns == b->quarter_turns && a->index_first == b->index_first && a->repair == b->repair;
}

typedef struct iw3_av_edit_plan
{
	bool readable;
	bool can_edit;
	bool has_video;
	bool has_audio;
	bool can_rotate;
	bool exact_start;
	bool can_index_first;
	double duration;
	iw3_array dropped; /* dd_string (interned) */
} iw3_av_edit_plan;

void iw3_av_edit_plan_init(iw3_av_edit_plan* plan);
void iw3_av_edit_plan_free(iw3_av_edit_plan* plan);

dd_string iw3_av_edit_muxer(dd_string extension);

typedef struct iw3_av_edit_format
{
	dd_string name;
	iw3_array extensions; /* dd_string */
} iw3_av_edit_format;

void iw3_av_edit_format_init(iw3_av_edit_format* fmt);
void iw3_av_edit_format_free(iw3_av_edit_format* fmt);
void iw3_av_edit_format_of(dd_string extension, iw3_av_edit_format* out);

/* Inspects path for lossless editing in extension (empty uses path's own extension or mp4). */
void iw3_av_plan_edits(dd_string path, dd_string extension, iw3_av_edit_plan* out);

typedef enum iw3_av_remux_status
{
	IW3_AV_REMUX_DONE = 0,
	IW3_AV_REMUX_CANCELLED,
	IW3_AV_REMUX_FAILED
} iw3_av_remux_status;

typedef struct iw3_av_remux_repairs
{
	int32_t skipped;
	double ended_at;
} iw3_av_remux_repairs;

typedef struct iw3_av_remux_result
{
	iw3_av_remux_status status;
	iw3_av_remux_repairs repairs;
	double actual_start;
	char error[IW3_LINE_CAP];
} iw3_av_remux_result;

/* On success the caller owns a new staged file beside destination, named in stage. */
iw3_av_remux_result iw3_av_remux_stage(dd_string source, dd_string destination, dd_slice_u8 stage,
                                       const iw3_av_edits* edits, const iw3_cancel* cancel, uint32_t cancel_gen);

typedef enum iw3_av_index_move
{
	IW3_AV_INDEX_UNCHANGED = 0,
	IW3_AV_INDEX_MOVED,
	IW3_AV_INDEX_CANCELLED,
	IW3_AV_INDEX_FAILED
} iw3_av_index_move;

/* True when path is an ISO BMFF file whose moov box already precedes its mdat box. */
bool iw3_av_index_first(dd_string path);

/* Relocates the moov box before mdat into moved, shifting stco/co64 chunk offsets. cancel may be NULL. */
iw3_av_index_move iw3_av_move_index_first(dd_string path, dd_string moved, const iw3_cancel* cancel,
                                          uint32_t cancel_gen);

/* Test hook for simulating read failures during remuxing. */
void iw3_av_set_test_remux_read_fails_hook(bool (*fn)(void* ctx, uint64_t pos), void* ctx);

#ifdef __cplusplus
}
#endif

#endif
