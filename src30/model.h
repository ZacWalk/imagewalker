// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's view state coordination, navigation history, image loading quality model,
// display form/facts model (Display.h), texture/panorama session state, and work progress reports.
// Reduced from Diffractor's model.h: drives a folder directly from files scan + iw3_collection_state
// with no database index or search queries.

#ifndef IW3_MODEL_H
#define IW3_MODEL_H

#include "app_command_ids.h"
#include "app_icons.h"
#include "app_settings.h"
#include "app_text.h"
#include "av_format.h"
#include "av_subtitle.h"
#include "files.h"
#include "iw3_async.h"
#include "iw3_base.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/surface.h"
#include "libdesktop/draw/textures.h"
#include "libdesktop/sys/settings.h"
#include "model_items.h"
#include "model_zoom.h"
#include "ui_view.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_av_player;
struct iw3_display_state;

/* ---- View types and invalidation flags ----------------------------------------------------------------------- */

/* ---- Grading vocabulary -------------------------------------------------------------------------------------- */

static const uint32_t IW3_COLOR_FOR_DELETE = UINT32_C(0xFF1122AA);
static const uint32_t IW3_COLOR_FOR_ACTION = UINT32_C(0xFF1166CC);
static const uint32_t IW3_COLOR_RATE_REJECTED = UINT32_C(0xFF2B1CE0);
static const uint32_t IW3_COLOR_LABEL_APPROVED = UINT32_C(0xFF58C96F);
static const uint32_t IW3_COLOR_LABEL_TO_DO = UINT32_C(0xFFE08CD0);
static const uint32_t IW3_COLOR_LABEL_SELECT = UINT32_C(0xFF6064FD);
static const uint32_t IW3_COLOR_LABEL_REVIEW = UINT32_C(0xFFF2B752);
static const uint32_t IW3_COLOR_LABEL_SECOND = UINT32_C(0xFF51CCF2);

typedef struct iw3_model_rate_label_def
{
	dd_string key;
	uint32_t clr;
	iw3_icon icon;
} iw3_model_rate_label_def;

enum
{
	IW3_MODEL_RATE_LABEL_DEF_COUNT = 6
};

extern const iw3_model_rate_label_def iw3_model_rate_label_defs[IW3_MODEL_RATE_LABEL_DEF_COUNT];

/* Finds the grading definition matching label (case-insensitive), or NULL. Any thread. */
const iw3_model_rate_label_def* iw3_model_find_rate_label_def(dd_string label);

/* ---- Texture and sampler helpers ----------------------------------------------------------------------------- */

/* Computes the draw shape for a photo or video texture. Pure. */
ld_size iw3_calc_draw_shape(ld_size oriented_texture_extent, ld_size display_dimensions, bool is_video);

/* Chooses the draw sampler for draw_extent from texture_extent. Pure. */
draw_sampler iw3_calc_sampler(ld_size draw_extent, ld_size texture_extent, dd_orientation orientation, bool interactive,
                              bool provisional);

/* Chooses the draw sampler for a video frame. Pure. */
draw_sampler iw3_calc_video_sampler(ld_size picture_extent, ld_size texture_extent, dd_orientation orientation,
                                    bool interactive);

/* ---- Work progress reports ----------------------------------------------------------------------------------- */

enum
{
	IW3_MAX_WORK_PROGRESS_REPORTS = 8
};

typedef struct iw3_work_progress_report
{
	const void* source;
	int64_t done;
	int64_t total;
} iw3_work_progress_report;

typedef struct iw3_work_progress_reports
{
	iw3_work_progress_report items[IW3_MAX_WORK_PROGRESS_REPORTS];
	size_t count;
} iw3_work_progress_reports;

void iw3_work_progress_reports_init(iw3_work_progress_reports* self);
void iw3_work_progress_reports_update(iw3_work_progress_reports* self, const void* source, int64_t done, int64_t total);
bool iw3_work_progress_reports_finish(iw3_work_progress_reports* self, const void* source);
bool iw3_work_progress_reports_latest(const iw3_work_progress_reports* self, iw3_work_progress_report* out);

/* ---- Recent state -------------------------------------------------------------------------------------------- */

enum
{
	IW3_RECENT_MAX_SIZE = 64
};

typedef struct iw3_recent_state
{
	dd_string items[IW3_RECENT_MAX_SIZE]; /* interned */
	size_t count;
} iw3_recent_state;

void iw3_recent_state_init(iw3_recent_state* self);
void iw3_recent_state_add(iw3_recent_state* self, dd_string v);
void iw3_recent_state_read(iw3_recent_state* self, dd_string section, dd_string key, const sys_settings* properties);
void iw3_recent_state_write(const iw3_recent_state* self, dd_string section, dd_string key, sys_settings* properties);

/* ---- NavigationHistory (from NavigationHistory.h) ------------------------------------------------------------ */

enum
{
	IW3_HISTORY_MAX_SIZE = 128
};

/* Models Back / Forward / Up folder navigation history independently of any window.
   Owned by the UI thread; freed with iw3_history_state_free. */
typedef struct iw3_history_state
{
	iw3_array entries; /* dd_string (interned folder paths) */
	size_t index;
	size_t previous;
} iw3_history_state;

/* Initializes an empty navigation history. UI thread. */
void iw3_history_state_init(iw3_history_state* self);

/* Frees the entries array. UI thread. */
void iw3_history_state_free(iw3_history_state* self);

/* Records a folder the user reached. Ignores empty or repeated current entry; discards forward branch; caps at
   IW3_HISTORY_MAX_SIZE. UI thread. */
void iw3_history_state_visit(iw3_history_state* self, dd_string folder);

static inline bool iw3_history_state_can_go_back(const iw3_history_state* self)
{
	return self != NULL && self->index > 0;
}

static inline bool iw3_history_state_can_go_forward(const iw3_history_state* self)
{
	return self != NULL && self->entries.count > 0 && self->index + 1 < self->entries.count;
}

/* Moves cursor by direction (<0 back, >0 forward) and writes the target folder to *out_folder.
   Returns false if unable to move. Call iw3_history_state_rollback if target is unreachable. UI thread. */
bool iw3_history_state_go(iw3_history_state* self, int32_t direction, dd_string* out_folder);

/* Restores cursor to the position before the last iw3_history_state_go. UI thread. */
void iw3_history_state_rollback(iw3_history_state* self);

/* Removes folder from history so it is not offered again. UI thread. */
void iw3_history_state_forget(iw3_history_state* self, dd_string folder);

/* Returns the current folder path, or empty string if history is empty. UI thread. */
dd_string iw3_history_state_current(const iw3_history_state* self);

static inline size_t iw3_history_state_size(const iw3_history_state* self)
{
	return self != NULL ? self->entries.count : 0;
}

/* Writes the parent folder of folder into out and returns true, or returns false if at root or empty.
   Excludes drive-relative paths like "C:" for "C:\". Pure. */
bool iw3_parent_folder(dd_string folder, dd_slice_u8 out, dd_string* out_parent);

/* ---- LoadingModel (from LoadingModel.h) ---------------------------------------------------------------------- */

typedef enum iw3_loading_phase
{
	IW3_LOADING_PHASE_NONE = 0,
	IW3_LOADING_PHASE_PLACEHOLDER,
	IW3_LOADING_PHASE_THUMBNAIL,
	IW3_LOADING_PHASE_SOURCE
} iw3_loading_phase;

typedef enum iw3_loading_failure
{
	IW3_LOADING_FAILURE_NONE = 0,
	IW3_LOADING_FAILURE_UNREADABLE,
	IW3_LOADING_FAILURE_UNSUPPORTED,
	IW3_LOADING_FAILURE_OFFLINE
} iw3_loading_failure;

/* Monotonic displayed-image quality, outstanding resolution need, and failure state. Pure value struct. */
typedef struct iw3_loading_model
{
	uint64_t generation;
	iw3_loading_phase phase;
	iw3_loading_failure failure;
	int32_t held_width;
	int32_t held_height;
	int32_t required_width;
	int32_t required_height;
} iw3_loading_model;

void iw3_loading_model_init(iw3_loading_model* self);
void iw3_loading_model_begin(iw3_loading_model* self, uint64_t generation, int32_t required_width,
                             int32_t required_height, bool shaped_placeholder);
void iw3_loading_model_seed_thumbnail(iw3_loading_model* self, int32_t width, int32_t height);
void iw3_loading_model_require(iw3_loading_model* self, int32_t width, int32_t height);
void iw3_loading_model_cap_need_to_source(iw3_loading_model* self, int32_t width, int32_t height);
bool iw3_loading_model_apply(iw3_loading_model* self, uint64_t generation, iw3_loading_phase phase, int32_t width,
                             int32_t height);
bool iw3_loading_model_fail(iw3_loading_model* self, uint64_t generation, iw3_loading_failure failure);

static inline bool iw3_loading_model_needs_more(const iw3_loading_model* self)
{
	return self->required_width > 0 || self->required_height > 0;
}

static inline bool iw3_loading_model_provisional(const iw3_loading_model* self)
{
	return self->failure == IW3_LOADING_FAILURE_NONE && iw3_loading_model_needs_more(self);
}

/* ---- Display form and facts (from Display.h / Display.cpp) --------------------------------------------------- */

typedef enum iw3_display_form
{
	IW3_DISPLAY_FORM_NONE = 0,
	IW3_DISPLAY_FORM_PHOTO,
	IW3_DISPLAY_FORM_MEDIA,
	IW3_DISPLAY_FORM_FILE,
	IW3_DISPLAY_FORM_FOLDER,
	IW3_DISPLAY_FORM_COMPARISON,
	IW3_DISPLAY_FORM_SUMMARY
} iw3_display_form;

typedef enum iw3_display_enter
{
	IW3_DISPLAY_ENTER_NOTHING = 0,
	IW3_DISPLAY_ENTER_OPEN_FOLDER,
	IW3_DISPLAY_ENTER_SELECT_NEXT,
	IW3_DISPLAY_ENTER_FULLSCREEN,
	IW3_DISPLAY_ENTER_NEXT_ITEM,
	IW3_DISPLAY_ENTER_OPEN_WITH
} iw3_display_enter;

typedef struct iw3_item_kind_view
{
	const iw3_item_kind* p;
	size_t len;
} iw3_item_kind_view;

typedef struct iw3_folder_item_view
{
	const iw3_folder_item* p;
	size_t len;
} iw3_folder_item_view;

typedef struct iw3_metadata_ptr_view
{
	const iw3_item_metadata* const* p;
	size_t len;
} iw3_metadata_ptr_view;

/* Two files compare when they are like with like: two photos, or two videos. Pure. */
bool iw3_display_comparable(iw3_item_kind first, iw3_item_kind second);

/* The symbol a kind of file goes by. Pure. */
iw3_icon iw3_display_kind_icon(iw3_item_kind kind);

/* Chooses the display form for selected kinds. Pure. */
iw3_display_form iw3_display_choose(iw3_item_kind_view selected);

/* Returns what Enter does for the complete selection and fullscreen state. Pure. */
iw3_display_enter iw3_display_enter_action(const iw3_item_set* selected, bool fullscreen);

enum
{
	IW3_DISPLAY_MAX_ROWS = 16,
	IW3_DISPLAY_MAX_COMPARE_LINES = 32
};

typedef struct iw3_display_row
{
	iw3_icon icon;
	char text[IW3_LINE_CAP];
} iw3_display_row;

typedef struct iw3_display_panel
{
	char title[IW3_LINE_CAP];
	bool has_rating;
	int32_t rating;
	iw3_display_row rows[IW3_DISPLAY_MAX_ROWS];
	size_t row_count;
} iw3_display_panel;

typedef struct iw3_display_compare_line
{
	char label[64];
	char first[IW3_LINE_CAP];
	char second[IW3_LINE_CAP];
} iw3_display_compare_line;

typedef struct iw3_display_comparison
{
	char names[2][IW3_LINE_CAP];
	iw3_display_compare_line lines[IW3_DISPLAY_MAX_COMPARE_LINES];
	size_t line_count;
} iw3_display_comparison;

/* Writes the display title of item (metadata title if non-empty, else filename, else full path) into out. Pure. */
dd_string iw3_display_title_of(const iw3_folder_item* item, const iw3_item_metadata* metadata, dd_slice_u8 out);

/* Formats rating as stars ("★★★☆☆"), "Rejected", or empty for 0. Pure. */
dd_string iw3_display_stars(int32_t rating, dd_slice_u8 out);

/* Formats taken timestamp (seconds since 1970) as "YYYY-MM-DD HH:MM", or empty if 0. Pure. */
dd_string iw3_display_taken_text(int64_t seconds, dd_slice_u8 out);

/* Formats exposure, aperture, ISO, and focal length joined with " · ". Pure. */
dd_string iw3_display_exposure_text(const iw3_item_metadata* metadata, dd_slice_u8 out);

/* Formats latitude/longitude as "DD.DDDD° N/S, DD.DDDD° E/W", or empty if non-finite. Pure. */
dd_string iw3_display_position_text(double latitude, double longitude, dd_slice_u8 out);

/* Builds the single-item display panel. compact drops file-level facts for fullscreen. Pure. */
void iw3_display_single(const iw3_folder_item* item, const iw3_item_metadata* metadata, bool compact,
                        iw3_display_panel* out);

/* Builds the 2-item comparison table. Pure. */
void iw3_display_compare(const iw3_folder_item* first, const iw3_item_metadata* first_metadata,
                         const iw3_folder_item* second, const iw3_item_metadata* second_metadata,
                         iw3_display_comparison* out);

/* Builds the multi-item summary panel. Pure. */
void iw3_display_summary(iw3_folder_item_view items, iw3_metadata_ptr_view metadata, size_t selected,
                         iw3_display_panel* out);

/* ---- Texture state & common display state -------------------------------------------------------------------- */

typedef enum iw3_display_problem
{
	IW3_DISPLAY_PROBLEM_NONE = 0,
	IW3_DISPLAY_PROBLEM_TOO_LARGE,
	IW3_DISPLAY_PROBLEM_FAILED
} iw3_display_problem;

enum
{
	IW3_SHARED_TEXTURE_STATE = IW3_SHARED_FIRST_MODULE + 9
};

typedef struct iw3_texture_state
{
	iw3_shared shared; /* kind IW3_SHARED_TEXTURE_STATE */
	draw_texture_ref tex;
	draw_texture_ref vid_tex;
	dd_string path;                    /* interned */
	const iw3_image* staged_surface;   /* retained */
	const iw3_image* retained_surface; /* retained */
	iw3_cancel decode_cancel;
	uint32_t decode_cancel_gen;
	iw3_loading_model loading;

	draw_texture_ref zoom_texture;
	const iw3_image* zoom_staged_surface; /* retained */

	ld_rect display_bounds;
	ld_rect last_picture_drawn;
	ld_size presentation_extent;
	dd_orientation display_orientation;
	ld_size display_dimensions;
	iw3_display_problem display_problem;

	float display_alpha;
	float display_alpha_start;
	float display_alpha_target;

	bool is_video_tex;
	bool tex_invalid;
	bool is_photo;
	bool photo_loaded;
	bool is_placeholder;
	bool display_geometry_known;
} iw3_texture_state;

enum
{
	IW3_MAX_RECENT_TEXTURES = 5
};

typedef struct iw3_recent_texture_entry
{
	dd_string path; /* interned */
	iw3_texture_state* texture;
} iw3_recent_texture_entry;

typedef struct iw3_common_display_state
{
	bool is_slideshow;
	iw3_zoom_view_state zoom;
	iw3_zoom_view_state other_zoom;
	iw3_recent_texture_entry recent_textures[IW3_MAX_RECENT_TEXTURES];
	size_t recent_texture_count;
} iw3_common_display_state;

void iw3_common_display_state_init(iw3_common_display_state* self);
void iw3_common_display_state_free(iw3_common_display_state* self);

/* ---- View state ---------------------------------------------------------------------------------------------- */

/* ImageWalker 3.0's reduced view_state: current folder, collection state, listing, selection, navigation history,
   and display state. Owned by the UI thread. */
typedef struct iw3_view_state
{
	struct iw3_av_player* player;
	draw_textures* textures;

	char current_folder[IW3_PATH_CAP];
	iw3_collection_state collection;
	iw3_listing listing;
	iw3_item_set display_items;
	iw3_item_set selected;
	uint32_t selection_generation;

	uint64_t focus_key;
	uint64_t selection_anchor_key;
	uint64_t hover_key;
	uint64_t pin_item_key;
	dd_string pinned_path; /* interned */

	iw3_common_display_state common_display_state;
	iw3_view_type view_mode;
	bool is_full_screen;
	bool verbose_metadata;

	iw3_history_state history;
	struct iw3_display_state* display;

	iw3_recent_state recent_folders;
	iw3_recent_state recent_apps;

	iw3_cancel open_cancel;
	iw3_work_progress_reports progress;
	char filter_text[IW3_LINE_CAP];
} iw3_view_state;

/* Returns the application's single static view_state instance. UI thread. */
iw3_view_state* iw3_view_state_instance(void);

/* Resets the static view_state instance for tests. UI thread. */
void iw3_view_state_reset(void);
/* Frees the shared view state at the end of a run; the next iw3_view_state_instance makes it afresh. UI thread. */
void iw3_view_state_release(void);

void iw3_view_state_init(iw3_view_state* self, struct iw3_av_player* player);
void iw3_view_state_free(iw3_view_state* self);
void iw3_view_state_set_view_mode(iw3_view_state* self, iw3_view_type mode);

void iw3_view_state_select_item(iw3_view_state* self, uint64_t item_key, bool toggle, bool extend, bool focus_only);
void iw3_view_state_update_selection(iw3_view_state* self);

dd_string iw3_other_screen_caption(const iw3_item* item, const iw3_item_metadata* metadata, dd_slice_u8 out);

static inline bool iw3_view_state_is_items_or_media_view(const iw3_view_state* self)
{
	return self->view_mode == IW3_VIEW_TYPE_ITEMS || self->view_mode == IW3_VIEW_TYPE_MEDIA;
}

struct c64_sid_voice_mix;
struct iw3_tracker_channel_mix;

void iw3_view_state_set_filter(iw3_view_state* self, dd_string text);
void iw3_view_state_start_c64(const iw3_view_state* self, size_t row);
void iw3_view_state_stop_c64(const iw3_view_state* self);
void iw3_view_state_c64_joystick_port(const iw3_view_state* self, int32_t port);
void iw3_view_state_select_sid_song(const iw3_view_state* self, int32_t song);
void iw3_view_state_mix_sid_voices(const iw3_view_state* self, const struct c64_sid_voice_mix* mix);
void iw3_view_state_mix_tracker_channels(const iw3_view_state* self, const struct iw3_tracker_channel_mix* mix);

#ifdef __cplusplus
}
#endif

#endif
