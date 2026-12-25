// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared internal state, control IDs, detail-column layout helpers, and cross-unit declarations
// between view_items.c (WP8a: core, layout, thumbnails, collage, zoom) and view_items_media.c (WP8b:
// input, media transport, properties stack, retro).

#ifndef IW3_VIEW_ITEMS_INTERNAL_H
#define IW3_VIEW_ITEMS_INTERNAL_H

#include "view_items.h"

#include "app_command_ids.h"
#include "app_icons.h"
#include "files.h"
#include "iw3_async.h"
#include "libdesktop/draw/textures.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "model_zoom.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Control IDs --------------------------------------------------------------------------------------------- */

enum
{
	ID_ROOT_SWITCH = 1,
	ID_ITEMS_SPLIT,
	ID_MEDIA_SCROLL,
	ID_MEDIA_COLUMN,
	ID_MEDIA_SWITCH,
	ID_MEDIA_NONE,
	ID_MEDIA_VIEWER,
	ID_MEDIA_VIDEO,
	ID_MEDIA_COLLAGE,
	ID_MEDIA_MONITOR,
	ID_VIDEO_TRANSPORT,
	ID_VIDEO_PLAY_PAUSE,
	ID_VIDEO_OPTIONS,
	ID_FULLSCREEN_TOTAL,
	ID_VIDEO_SCRUBBER,
	ID_SELECTION_FORM_TITLE,
	ID_SELECTION_ACTIONS,
	ID_SELECTION_EDIT,
	ID_SELECTION_OPEN_WITH,
	ID_SELECTION_TOOLS,
	ID_SELECTION_PROPS,
	ID_COMPARISON_TABLE,
	ID_COMPARE_ACTIONS,
	ID_COMPARE_PIN_A,
	ID_COMPARE_PIN_B,
	ID_COMPARE_DELETE_A,
	ID_COMPARE_DELETE_B,
	ID_COMPARE_UNSELECT_A,
	ID_COMPARE_UNSELECT_B,
	ID_COMPARE_FLIP,
	ID_COMPARE_SPLIT,
	ID_COMPARE_EQUALITY,
	ID_DESC_SECTION,
	ID_DESC_TITLE,
	ID_DESC_URLS,
	ID_DESC_COPY,
	ID_DESC_EDIT,
	ID_DESC_BODY,
	ID_BELOW_SECTION,
	ID_BELOW_SWITCH,
	ID_BELOW_NONE,
	ID_BELOW_CODE,
	ID_BELOW_HEX,
	ID_BELOW_LIST,
	ID_DOC_TITLE,
	ID_DOC_BACK,
	ID_DOC_TEXT,
	ID_DOC_HEX,
	ID_DOC_WRAP,
	ID_DOC_RENDER,
	ID_DOC_EXPAND,
	ID_DOC_SCROLL,
	ID_DOC_MARKDOWN,
	ID_VERBOSE_SECTION,
	ID_VERBOSE_PANEL,
	ID_VERBOSE_COPY,
	ID_VERBOSE_TREE,
	ID_VERBOSE_TOGGLE,
	ID_ITEMS_PANE,
	ID_ITEMS_TILES,
	ID_ITEMS_EMPTY_LABEL,
	ID_FOOTER_COL,
	ID_FOOTER_SEP,
	ID_FOOTER_STATUS,
	ID_FOOTER_ACTIONS,
	ID_FOOTER_ACTION_BTN,
	ID_ZOOM_VIEWER,
	ID_VIDEO_ELAPSED,
	ID_VIDEO_TOTAL,
	ID_FULLSCREEN_MEDIA,
	ID_FULLSCREEN_VIDEO,
	ID_FULLSCREEN_LEFT_GROUND,
	ID_FULLSCREEN_CENTRE_GROUND,
	ID_FULLSCREEN_DESC,
	ID_FULLSCREEN_TITLE,
	ID_FULLSCREEN_ZOOM,
	ID_FULLSCREEN_INFO,
	ID_FULLSCREEN_SLIDESHOW,
	ID_FULLSCREEN_EXIT,
	ID_FULLSCREEN_PROPS,
	ID_FULLSCREEN_PLAY,
	ID_FULLSCREEN_TIME,
	ID_FULLSCREEN_SCRUBBER,
	ID_FULLSCREEN_OPTIONS,
	ID_FULLSCREEN_SPLIT,
	ID_FULLSCREEN_STRIP,
	ID_AUDIO_INFO,
	ID_TRANSPORT_ROW,
	ID_AUDIO_LEFT,
	ID_AUDIO_RIGHT,
	ID_VIDEO_PAIR_SPACE,
	ID_AUDIO_COMPACT_INFO,
	ID_FULLSCREEN_ROTATE_LEFT,
	ID_FULLSCREEN_ROTATE_RIGHT,
	ID_SELECTION_PANEL,
	ID_SELECTION_VIEWING,
	ID_SELECTION_ZOOM,
	ID_SELECTION_SLIDESHOW,
	ID_SELECTION_PIN,
	ID_SELECTION_FULLSCREEN,
	ID_SELECTION_ROTATE_LEFT,
	ID_SELECTION_ROTATE_RIGHT,
	ID_SELECTION_RULE,
	ID_FILE_HEADING,
	ID_FILE_TITLE,
	ID_FILE_PIN
};

enum
{
	IW3_TIMER_THUMBNAIL_RETRY = 1,
	IW3_TIMER_PLAYBACK_TICK = 2,
	IW3_TIMER_SLIDESHOW = 3,
	IW3_TIMER_FULLSCREEN_REST = 4,
	IW3_TIMER_FULLSCREEN_RAIL = 5,
	IW3_FULLSCREEN_FADE_MS = 160,
	IW3_FULLSCREEN_REST_MS = 5000,
	IW3_MAX_COLLAGE_CELLS = 24,
	IW3_MAX_FOOTER_ACTIONS = 8,
	IW3_THUMB_CACHE_SLOTS = 512,
	IW3_THUMB_CACHE_BUDGET = 64 * 1024 * 1024,
	IW3_RETAINED_IMAGE_LIMIT = 16,
	IW3_RETAINED_PIXEL_BUDGET = 64 * 1024 * 1024,
	IW3_MAX_METADATA_CACHE = 256,
	IW3_MAX_VERBOSE_CACHE = 64,
	IW3_TYPE_ICON_COUNT = 6
};

/* ---- Detail columns (from ImageCanvasInternal.h) ------------------------------------------------------------- */

typedef enum iw3_detail_column
{
	IW3_DETAIL_COL_NAME = 0,
	IW3_DETAIL_COL_MODIFIED,
	IW3_DETAIL_COL_TYPE,
	IW3_DETAIL_COL_SIZE,
	IW3_DETAIL_COL_DIMENSIONS,
	IW3_DETAIL_COL_DURATION
} iw3_detail_column;

enum
{
	IW3_DETAIL_COL_COUNT = 6
};

typedef struct iw3_detail_column_list
{
	const iw3_detail_column* p;
	size_t len;
} iw3_detail_column_list;

/* ---- Thumbnail texture cache --------------------------------------------------------------------------------- */

typedef struct iw3_thumb_cache_entry
{
	uint64_t key;
	int64_t timestamp;
	draw_texture_ref tex;
	ld_size size;
	size_t bytes;
	uint64_t last_used;
	bool occupied;
} iw3_thumb_cache_entry;

typedef struct iw3_thumb_stage_task
{
	uint64_t item_key;
	uint64_t listing_generation;
	uint64_t view_generation;
	dd_string path; /* interned */
	int64_t timestamp;
	ld_size wanted;
	const iw3_image* image; /* retained by worker, released by UI thread */
	iw3_ui_parcel parcel;
} iw3_thumb_stage_task;

/* ---- Image decoding, retention, and collage ------------------------------------------------------------------ */

typedef struct iw3_image_request
{
	dd_string path; /* interned */
	uint64_t generation;
	int32_t width;
	int32_t height;
	bool full_size;
	bool comparison;
} iw3_image_request;

typedef struct iw3_image_result
{
	dd_string path; /* interned */
	uint64_t generation;
	int32_t width;
	int32_t height;
	bool full_size;
	bool comparison;
	const iw3_image* image;   /* retained by worker, released by UI thread */
	const iw3_image* half;    /* retained by worker, released by UI thread */
	const iw3_image* quarter; /* retained by worker, released by UI thread */
	iw3_ui_parcel parcel;     /* made on the UI thread, so the worker's answer needs no allocation and must arrive */
} iw3_image_result;

typedef struct iw3_retained_image
{
	dd_string path; /* interned */
	const iw3_image* initial;
	const iw3_image* full;
	const iw3_image* half;
	const iw3_image* quarter;
} iw3_retained_image;

typedef struct iw3_canvas_image_view
{
	ld_rect bounds;
	ld_rect normal_bounds;
	iw3_zoom_view_state zoom;
	int32_t source_width;
	int32_t source_height;
} iw3_canvas_image_view;

typedef enum iw3_thumb_state
{
	IW3_THUMB_STATE_NONE = 0,
	IW3_THUMB_STATE_QUEUED,
	IW3_THUMB_STATE_RESIDENT,
	IW3_THUMB_STATE_SKIPPED,
	IW3_THUMB_STATE_EVICTED
} iw3_thumb_state;

typedef struct iw3_collage_cell
{
	dd_string path; /* interned */
	uint64_t item_key;
	ld_size source;
	ld_rectf bounds;
	const iw3_image* image;
	iw3_thumb_state state;
} iw3_collage_cell;

typedef struct iw3_collage_task
{
	uint64_t generation;
	uint64_t view_generation;
	size_t cell_index;
	dd_string path; /* interned */
	int32_t request_size;
	const iw3_image* image; /* retained by worker, released by UI thread */
	iw3_ui_parcel parcel;   /* the task's answer, which needs no allocation and must arrive */
} iw3_collage_task;

/* ---- Selection property record for UI_PROPERTIES ------------------------------------------------------------- */

typedef struct iw3_selection_prop_record
{
	uint64_t key;
	dd_string label;
	dd_string value;
	dd_string other_value;
	uint32_t icon;
	uint32_t command;
	uint8_t ui_state;
	uint8_t important;
	uint8_t reserved[2];
} iw3_selection_prop_record;

typedef struct iw3_footer_action_item
{
	ui_button_state btn;
	char text[128];
	uint32_t command;
} iw3_footer_action_item;

/* ---- View block & module state ------------------------------------------------------------------------------- */

typedef struct iw3_items_view_block
{
	ui_view view;
	ui_box_state root_dock;
	ui_switch_state root_switch;
	ui_split_state items_split;
	ui_scroll_state media_scroll;
	ui_box_state selection_panel;
	ui_separator_state selection_rule;
	ui_box_state file_heading;
	ui_label_state file_title;
	ui_button_state file_pin;
	ui_box_state selection_viewing;
	ui_button_state selection_zoom;
	ui_button_state selection_slideshow;
	ui_button_state selection_pin;
	ui_button_state selection_fullscreen;
	ui_button_state selection_rotate_left;
	ui_button_state selection_rotate_right;
	ui_switch_state media_switch;
	ui_spacer_state video_pair_space;
	ui_viewer_state media_viewer;
	ui_picture_state media_video;
	ui_canvas_state media_collage;
	ui_canvas_state media_monitor;

	ui_box_state video_transport;
	ui_box_state transport_row;
	ui_spacer_state audio_left;
	ui_box_state audio_right;
	ui_button_state audio_info;
	ui_button_state audio_compact_info;
	ui_button_state video_play_pause;
	ui_button_state video_options;
	char video_time_buf[64];
	ui_label_state video_elapsed;
	char video_elapsed_buf[32];
	ui_label_state video_total;
	char video_total_buf[32];
	ui_slider_state video_scrubber;

	ui_label_state selection_form_title;
	char selection_form_title_buf[128];
	ui_box_state selection_actions;
	ui_button_state selection_edit;
	ui_button_state selection_open_with;
	ui_button_state selection_tools;
	ui_properties_state selection_props;
	ui_table_state comparison_table;

	ui_box_state compare_actions;
	ui_button_state compare_pin_a;
	ui_button_state compare_pin_b;
	ui_button_state compare_delete_a;
	ui_button_state compare_delete_b;
	ui_button_state compare_unselect_a;
	ui_button_state compare_unselect_b;
	ui_button_state compare_flip;
	ui_button_state compare_split;
	ui_label_state compare_equality;
	char compare_equality_buf[128];

	ui_box_state desc_section;
	ui_label_state desc_title;
	ui_label_state desc_urls;
	char desc_urls_buf[IW3_LINE_CAP];
	ui_button_state desc_copy;
	ui_button_state desc_edit;
	ui_label_state desc_body;
	char desc_body_buf[IW3_MESSAGE_CAP];

	ui_box_state below_section;
	ui_switch_state below_switch;
	ui_code_state below_code;
	ui_hex_state below_hex;
	ui_table_state below_list;
	ui_label_state doc_title;
	char doc_caption[512];
	char doc_find[256];
	ui_button_state doc_text, doc_hex, doc_wrap, doc_render, doc_expand;
	ui_button_state doc_back;
	ui_scroll_state doc_scroll;
	ui_markdown_state doc_markdown;

	ui_box_state verbose_section;
	ui_box_state verbose_panel;
	ui_label_state verbose_title;
	ui_button_state verbose_copy;
	ui_list_state verbose_tree;
	ui_button_state verbose_toggle;
	char verbose_toggle_buf[64];

	ui_box_state items_pane;
	ui_tiles_state tiles;
	char rename_buf[IW3_NAME_CAP];
	char rename_undo[IW3_NAME_CAP];
	ui_label_state items_empty_label;
	char items_empty_buf[256];

	ui_box_state footer_col;
	ui_separator_state footer_sep;
	ui_label_state footer_status;
	char footer_status_buf[IW3_LINE_CAP];
	ui_repeat_state footer_actions;
	iw3_footer_action_item footer_action_items[IW3_MAX_FOOTER_ACTIONS];

	ui_viewer_state zoom_viewer;
	ui_switch_state fullscreen_media;
	ui_picture_state fullscreen_video;
	ui_canvas_state fullscreen_left_ground;
	ui_canvas_state fullscreen_centre_ground;
	ui_label_state fullscreen_desc;
	ui_label_state fullscreen_title;
	ui_button_state fullscreen_zoom;
	ui_button_state fullscreen_info;
	ui_button_state fullscreen_slideshow;
	ui_button_state fullscreen_exit;
	ui_button_state fullscreen_rotate_left;
	ui_button_state fullscreen_rotate_right;
	ui_properties_state fullscreen_props;
	ui_button_state fullscreen_play;
	ui_label_state fullscreen_time;
	ui_label_state fullscreen_total;
	ui_slider_state fullscreen_scrubber;
	ui_button_state fullscreen_options;
	ui_split_state fullscreen_split;
	ui_tiles_state fullscreen_strip;
} iw3_items_view_block;

typedef struct iw3_view_items_state
{
	iw3_items_view_block block;
	iw3_view_state* view_state;

	/* Layout & display mode */
	iw3_item_mode mode;
	uint32_t detail_kinds;
	int32_t thumbnail_size;
	bool properties_expanded;
	bool comparison_properties_expanded;
	bool verbose_metadata;
	bool fullscreen_thumbnails_expanded;
	bool fullscreen_overlay;
	bool fullscreen_transport;
	bool fullscreen_overlay_visible;
	bool audio_details;
	uint64_t fullscreen_audio_key;
	bool fullscreen_properties_bound;
	bool fullscreen_strip_bound;
	bool fullscreen_strip_hidden;
	uint64_t fullscreen_key;
	uint64_t fullscreen_image_generation;
	uint64_t fullscreen_listing_generation;
	iw3_sort_field sort_field;
	bool sort_ascending;

	iw3_array sections; /* ui_section */
	uint64_t gallery_reveal_key;
	uint64_t panel_selection_generation;
	double gallery_reveal_offset;

	/* Type icons (6 file kinds) */
	const iw3_image* type_icons[IW3_TYPE_ICON_COUNT];
	bool type_icon_alpha[IW3_TYPE_ICON_COUNT];
	bool type_icons_loaded;

	/* Thumbnail texture cache */
	iw3_array thumb_cache; /* iw3_thumb_cache_entry; visible tiles may exceed the normal budgets */
	ui_range thumb_gallery_range;
	ui_range thumb_strip_range;
	size_t thumb_cache_bytes;
	uint64_t thumb_use_clock;
	double next_thumbnail_retry;

	/* Displayed images & retained cache */
	dd_string displayed_path; /* interned */
	iw3_item_kind displayed_kind;
	const iw3_image* initial_image;
	const iw3_image* full_image;
	const iw3_image* half_image;
	const iw3_image* quarter_image;
	const iw3_image* comparison_image;
	dd_string comparison_path; /* interned */
	uint64_t fullscreen_auto_selected;
	draw_texture_ref primary_tex;
	const iw3_image* primary_tex_image;
	draw_texture_ref comparison_tex;
	const iw3_image* comparison_tex_image;
	iw3_retained_image retained[IW3_RETAINED_IMAGE_LIMIT];
	size_t retained_count;

	/* Image views & loading models */
	iw3_canvas_image_view primary_view;
	iw3_canvas_image_view comparison_view;
	iw3_loading_model primary_loading;
	iw3_loading_model comparison_loading;
	bool active_comparison;
	bool full_size_pending;
	bool decode_pending;
	bool decode_failed;

	/* Async image pipeline */
	bool has_pending_image;
	iw3_image_request pending_image;
	bool has_pending_comparison;
	iw3_image_request pending_comparison;
	bool image_in_flight;
	uint64_t image_generation;
	uint64_t comparison_generation;

	/* A press inspecting the photo: zoom mode while it lasts, in the zoom viewer it was handed over to */
	bool temporary_zoom;
	float picture_wheel;
	int32_t pending_splitter_width;
	iw3_zoom_nav zoom_nav; /* over the zoom viewer */

	/* Multi-selection collage */
	iw3_collage_cell collage[IW3_MAX_COLLAGE_CELLS];
	size_t collage_count;
	size_t collage_overflow;
	ld_rectf collage_remainder;
	draw_texture_ref collage_tex[IW3_MAX_COLLAGE_CELLS];
	bool collage_in_flight;
	uint64_t collage_generation;
	int32_t collage_decode_size;

	/* Comparison & video pair scrubbing */
	dd_string pinned_path; /* interned */
	bool split_compare;
	bool comparison_full;
	double split_compare_pos;
	bool dragging_split_compare;
	bool holding_photo_compare;
	ld_pointf photo_compare_pointer;
	iw3_compare_equality compare_equality;
	uint64_t compare_equality_gen;
	double compare_video_pos;
	int64_t compare_video_duration[2];
	int64_t timeline_duration;
	int64_t timeline_elapsed_seconds;

	/* Second-screen presentation sync */
	const iw3_image* presented_image; /* the photo the other screen shows, retained */
	dd_string presented_photo_path;   /* interned, the source of presented_image */
	draw_texture_ref presented_tex;   /* its texture, when it is not the primary's */
	const iw3_image* presented_tex_image;
	uint64_t presented_key;
	bool has_shown_told;
	ld_rectf shown_told;
	bool has_other_shown;
	ld_rectf other_shown;

	/* Selection properties & below-fold data */
	iw3_array sel_props;    /* iw3_selection_prop_record */
	iw3_array verbose_rows; /* iw3_verbose_row */
	uint64_t metadata_generation;
	uint64_t verbose_generation;

	/* Media playback & slideshow state (owned by view_items_media.c) */
	bool media_has_poster;
	bool slideshow;
	bool stepping_slideshow;
	bool holding_screen;
	bool end_followed;
	bool play_next;
	double slide_shown_at;
	iw3_playback_options playback;
	char played_output[128];
	char shown_subtitle[IW3_LINE_CAP];
} iw3_view_items_state;

/* ---- Shared helpers in view_items.c -------------------------------------------------------------------------- */

iw3_view_items_state* iw3_items_state(void);
draw_textures* iw3_items_textures(void);
/* A video frame into tex: the texture's pixels replaced while the picture keeps its size and format, so playback
   neither allocates nor moves its texture from frame to frame; else a new texture in place of tex's. */
dd_status iw3_items_put_video_frame(draw_texture_ref* tex, const iw3_image* picture);
iw3_canvas_image_view* iw3_items_active_view(iw3_view_items_state* st);
const iw3_image* iw3_items_displayed_image(const iw3_view_items_state* st);
bool iw3_items_comparison_active(const iw3_view_state* s);
bool iw3_items_active_pair(const iw3_view_state* s, const iw3_item** out_a, const iw3_item** out_b);
bool iw3_items_comparing_videos(const iw3_view_state* s);
bool iw3_items_collage_active(const iw3_view_state* s);
bool iw3_items_immersive_zoom(const iw3_view_items_state* st);

void iw3_items_rebuild_layout(iw3_view_state* s);
void iw3_items_fullscreen_properties_changed(bool bound);
void iw3_items_show_selection(iw3_view_state* s);
void iw3_items_notify_selection(iw3_view_state* s);
void iw3_items_update_presentation(iw3_view_state* s);
void iw3_items_note_media_presentation(const iw3_image* image);
void iw3_items_update_shown(iw3_view_state* s);

void iw3_items_paint_collage(const ui_paint_event* p, const iw3_view_items_state* st);
void iw3_items_paint_compare_chrome(const ui_paint_event* p, const iw3_view_state* s);

void iw3_items_request_full_image(iw3_view_state* s);
void iw3_items_request_comparison_image(iw3_view_state* s, uint64_t key);
void iw3_items_restart_compared_videos(iw3_view_state* s);
void iw3_items_request_compare_video_frames(iw3_view_state* s, double position);
bool iw3_items_load(iw3_view_state* s, dd_string path);

void iw3_items_step_zoom(iw3_view_state* s, int32_t direction, ld_pointf focus);
void iw3_items_tick_zoom_nav(void);

const iw3_thumb_cache_entry* iw3_items_thumb_lookup(uint64_t key, int64_t timestamp);
void iw3_items_request_thumbnail_stage(iw3_view_state* s, iw3_item* item, ld_size wanted);

/* ---- Shared helpers in view_items_media.c (WP8b) ------------------------------------------------------------- */

bool iw3_items_media_preview(const iw3_view_items_state* st);
bool iw3_items_retro_in_place(const iw3_view_items_state* st);

static inline uint32_t iw3_preview_hex_row(float width)
{
	return width >= 2560.0f ? 64u : width >= 1280.0f ? 32u : width >= 680.0f ? 16u : 8u;
}

bool iw3_items_plays_on_open(const iw3_view_items_state* st);
void iw3_items_open_player(iw3_view_state* s, bool play);
void iw3_items_publish_video_frame(dd_string source, const iw3_image* picture, uint32_t generation);
void iw3_items_publish_spectrum(dd_string source, const struct iw3_av_visualizer_frame* frame);
void iw3_items_update_transport(iw3_view_state* s);
void iw3_items_update_screen_saver(iw3_view_items_state* st);
void iw3_items_show_retro(iw3_view_state* s);
void iw3_items_tick_retro(iw3_view_state* s);
void iw3_items_step_slideshow(iw3_view_state* s);
void iw3_items_rebuild_properties(iw3_view_state* s);
void iw3_items_rebuild_selection_stack(iw3_view_state* s);
void iw3_items_update_compare_pixel_equality(iw3_view_state* s);
void iw3_items_paint_media_preview(const ui_paint_event* p, const iw3_view_state* s);
void iw3_items_paint_retro(const ui_paint_event* p, const iw3_view_items_state* st, ld_rectf bounds);
uint32_t iw3_items_handle_canvas_pointer(iw3_view_state* s, uint32_t id, const ui_input* in);
uint32_t iw3_items_handle_canvas_key(iw3_view_state* s, uint32_t id, const ui_input* in);
uint32_t iw3_items_handle_view_event(iw3_view_state* s, const ui_event* e, ui_reply* reply);
bool iw3_items_clear_text_selection(void);
void iw3_items_media_reset(void);

#ifdef __cplusplus
}
#endif

#endif
