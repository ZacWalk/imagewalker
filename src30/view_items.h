// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Main browsing canvas (Items view). Displays a folder's items in grouped thumbnail rows or
// detail columns, its scroll bar a minimap of the list, beside the preview of the selection (photo,
// media player, comparison, multi-selection collage, or retro/document view) and its properties
// stack. Shares media presentation classification and second-screen presentation sync with the
// fullscreen media view.

#ifndef IW3_VIEW_ITEMS_H
#define IW3_VIEW_ITEMS_H

#include "iw3_base.h"
#include "model.h"
#include "model_items.h"
#include "ui_elements.h"
#include "ui_view.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Display mode and presentation --------------------------------------------------------------------------- */

typedef enum iw3_item_mode
{
	IW3_ITEM_MODE_ITEMS = 0, /* the folder's items, in groups, beside what the selection shows */
	IW3_ITEM_MODE_SINGLE     /* what the selection shows, alone */
} iw3_item_mode;

/* What one selection is shown as, classified once for both Items and Fullscreen so the two present
   it alike. */
typedef enum iw3_media_presentation_kind
{
	IW3_MEDIA_PRES_NONE = 0,
	IW3_MEDIA_PRES_PHOTO,
	IW3_MEDIA_PRES_VIDEO,
	IW3_MEDIA_PRES_COMPARISON,
	IW3_MEDIA_PRES_COLLAGE,
	IW3_MEDIA_PRES_SID,
	IW3_MEDIA_PRES_TRACKER,
	IW3_MEDIA_PRES_AUDIO,
	IW3_MEDIA_PRES_C64_RUNNING,
	IW3_MEDIA_PRES_C64_CARTRIDGE,
	IW3_MEDIA_PRES_C64_DISK,
	IW3_MEDIA_PRES_ARCHIVE,
	IW3_MEDIA_PRES_DOCUMENT
} iw3_media_presentation_kind;

typedef struct iw3_media_presentation
{
	iw3_media_presentation_kind kind;
	bool picture;
	bool scrolls;
	bool has_below_bank;
	bool has_below_listing;
	bool has_below_document;
	bool document_truncated;
} iw3_media_presentation;

/* Classifies the current display_state for presentation in Items or Fullscreen. Reads state and
   display. UI thread. */
iw3_media_presentation iw3_classify_media_presentation(const iw3_view_state* state,
                                                       const struct iw3_display_state* display, bool fullscreen);

/* ---- View operations ----------------------------------------------------------------------------------------- */

/* Operations table for the Items view (IW3_VIEW_TYPE_ITEMS). Defined in view_items.c. */
extern const iw3_view_ops iw3_view_items_ops;

/* Advances thumbnail retry polling, slideshow, visualizer, and retro machine ticks while Items is
   active. UI thread. */
void iw3_view_items_tick(iw3_view_state* state, double time_now);

/* Releases all cached thumbnail textures (e.g. on graphics device reset). UI thread. */
void iw3_view_items_free_graphics_resources(void);
void iw3_view_items_drop_textures(void);
void iw3_view_items_reset_for_test(void);

/* ---- Layout, display, and zoom control ----------------------------------------------------------------------- */

/* Sets whether the folder's items are shown beside the selection or the selection alone. UI thread. */
void iw3_view_items_set_mode(iw3_view_state* state, iw3_item_mode mode);
iw3_item_mode iw3_view_items_mode(void);

/* Sets or queries the bitmask of iw3_item_kind values shown as detail rows rather than thumbnails.
   UI thread. */
void iw3_view_items_set_detail_kinds(iw3_view_state* state, uint32_t kinds);
uint32_t iw3_view_items_detail_kinds(void);
void iw3_view_items_toggle_group_details(iw3_view_state* state, iw3_item_kind kind);

/* Sets or queries the thumbnail size in DIPs (clamped to [64, 256]). UI thread. */
void iw3_view_items_set_thumbnail_size(iw3_view_state* state, int32_t size);
int32_t iw3_view_items_thumbnail_size(void);

/* Restores or queries the divider in dips (-1 = half). Resizing keeps the pane ratio. UI thread. */
void iw3_view_items_set_splitter_position(iw3_view_state* state, int32_t position);
int32_t iw3_view_items_splitter_position(void);

/* Shows or hides the properties panel / verbose metadata tree. UI thread. */
void iw3_view_items_set_properties_visible(iw3_view_state* state, bool visible);
bool iw3_view_items_properties_visible(void);
void iw3_view_items_set_verbose_metadata(iw3_view_state* state, bool visible);
bool iw3_view_items_verbose_metadata(void);

/* Pinning an item for side-by-side comparison. UI thread. */
void iw3_view_items_toggle_pin(iw3_view_state* state, dd_string path);
void iw3_view_items_clear_pin(iw3_view_state* state);
dd_string iw3_view_items_pinned_path(void);
bool iw3_view_items_is_pinned(dd_string path);

/* Split / curtain comparison mode. UI thread. */
void iw3_view_items_set_split_compare(iw3_view_state* state, bool on);
void iw3_view_items_toggle_split_compare(iw3_view_state* state);
bool iw3_view_items_split_compare(void);

/* Zoom and fit control for the active image view. UI thread. */
void iw3_view_items_set_fit(iw3_view_state* state, bool fit);
bool iw3_view_items_fit(void);
void iw3_view_items_zoom(iw3_view_state* state, double factor);
void iw3_view_items_zoom_scale(iw3_view_state* state, double scale);
int32_t iw3_view_items_zoom_percent(void);
void iw3_view_items_zoom_to_actual_size(iw3_view_state* state);
bool iw3_view_items_zoomed_in(void);
bool iw3_view_items_can_zoom(void);

/* Whether a press is showing the photo at full size until it is released. UI thread. */
bool iw3_view_items_temporary_zoom(void);

/* A viewer's port in pixels: its bounds, or the view's while it has none yet, at the view's scale. */
ld_sizef iw3_view_viewer_port(const ui_view* view, const ui_control* ctl);

/* Takes the zoom a viewer settled on into z: Fit, or a scale and centre. False when it shows no picture. */
bool iw3_view_zoom_from_viewer(iw3_zoom_view_state* z, const ui_viewer_state* v);

/* ---- Zoom navigator ------------------------------------------------------------------------------------------ */

/* The zoom navigator over a viewer: its percentage, buttons and a miniature of the picture marking the part shown.
   It shows while a zoom is magnified or a press inspects, and fades while the pointer rests (Auto-hide). The viewer
   holds the navigator's region, so its pointer reaches the view as the viewer's UI_EV_POINTER. UI thread. */
typedef struct iw3_zoom_nav
{
	iw3_animate_alpha alpha;
	iw3_zoom_overlay_layout layout; /* viewer-local DIPs, from the last paint */
	float top;                      /* DIPs kept clear above it */
	uint8_t hover;                  /* iw3_zoom_part */
	uint8_t pressed;                /* iw3_zoom_part */
	bool shown;
	bool readout_only;
	bool inspect;
	bool other_screen;
} iw3_zoom_nav;

/* Shows or hides the navigator for the viewer's state: magnified is the zoom the navigator reports, inspect a press
   showing the picture at full size, and other_screen the presentation on the other screen. */
void iw3_zoom_nav_sync(iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, ui_viewer_state* v, bool can_zoom,
                       bool magnified, bool inspect, bool other_screen, float top);
void iw3_zoom_nav_clear(iw3_zoom_nav* nav, ui_viewer_state* v);
void iw3_zoom_nav_tick(iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, ui_viewer_state* v);
void iw3_zoom_nav_paint(iw3_zoom_nav* nav, const ui_paint_event* p, ui_viewer_state* v, int32_t percent);

/* A pointer event over the navigator: a press or drag on the miniature looks there, a button zooms. Returns whether
   the navigator took it. */
bool iw3_zoom_nav_pointer(iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, ui_viewer_state* v,
                          iw3_view_state* state, const ui_input* in);

const iw3_zoom_nav* iw3_view_items_zoom_nav_for_tests(void);

/* The viewer the zoomed photo and its navigator show in. */
const ui_viewer_state* iw3_view_items_zoom_viewer_for_tests(void);

/* The viewer the zoomed photo shows in, in canvas DIPs. */
ld_rectf iw3_view_items_viewer_bounds_for_tests(void);

/* The point of the photo the window's zoom centres on, as fractions of its width and height. */
ld_pointf iw3_view_items_zoom_center_for_tests(void);

/* Textures used where the platform has none (tests); NULL restores the platform's. */
void iw3_view_items_set_textures_for_test(draw_textures* textures);

/* The photo the other screen presents, uploaded on first use: false when none is shown. UI thread. */
bool iw3_view_items_presented_picture(dd_string source, draw_texture_ref* out_texture, ld_size* out_size,
                                      uint32_t* out_orientation);
void iw3_view_items_drop_presented_picture(void);

/* The single selected item that matches the displayed source (for a photo, after its image arrives). UI thread. */
const iw3_item* iw3_view_items_presentation_item(const iw3_view_state* state);

/* Formats the presented item's caption using the metadata Items has loaded for its path. UI thread. */
dd_string iw3_view_items_presentation_caption(const iw3_item* item, dd_slice_u8 out);

bool iw3_view_items_presentation_paused(dd_string source);

/* The selected clip's ready frame, borrowed until the next Items playback update. UI thread. */
const ui_picture_state* iw3_view_items_presented_video(const iw3_view_state* state);

/* Loading state queries. UI thread. */
bool iw3_view_items_loading(void);
bool iw3_view_items_thumbnails_loading(void);

/* ---- File and thumbnail invalidation ------------------------------------------------------------------------- */

/* Invalidates cached images/metadata/thumbnails for path and reloads if currently shown. UI thread. */
void iw3_view_items_invalidate_file(iw3_view_state* state, dd_string path);

/* Clears all retained images, metadata, and thumbnail caches. UI thread. */
void iw3_view_items_invalidate_all_files(iw3_view_state* state);

/* Records dimensions after a probe and reports whether they changed. Reflow once after the batch. UI thread. */
bool iw3_view_items_set_item_dimensions(iw3_view_state* state, dd_string path, int32_t width, int32_t height);
void iw3_view_items_reflow_gallery(void);

/* Returns a retained thumbnail image for path if cached, or NULL. Caller must release with
   iw3_image_release. UI thread. */
const iw3_image* iw3_view_items_cached_thumbnail(dd_string path);

/* ---- Selection and navigation -------------------------------------------------------------------------------- */

void iw3_view_items_select_next(iw3_view_state* state);
void iw3_view_items_navigate_selection(iw3_view_state* state, bool forward, bool end, bool toggle, bool extend);
void iw3_view_items_select_all(iw3_view_state* state);
void iw3_view_items_invert_selection(iw3_view_state* state);
void iw3_view_items_clear_selection(iw3_view_state* state);
void iw3_items_notify_selection(iw3_view_state* state);

/* ---- Second-screen presentation sync ------------------------------------------------------------------------- */

/* Sets what the secondary screen currently shows of the photo (normalized fractions [0,1]). UI thread. */
void iw3_view_items_other_shown_set(ld_rectf part, bool has_part);

/* Returns where the frame around what the other screen shows is drawn in canvas DIPs, or empty. UI thread. */
ld_rectf iw3_view_items_other_shown_frame(void);

/* ---- Media, retro, and text-selection APIs (implemented in view_items_media.c) ------------------------------- */

void iw3_view_items_play_media(iw3_view_state* state, dd_string path);
bool iw3_view_items_can_play_media(void);
struct iw3_av_player* iw3_view_items_player(void);
bool iw3_view_items_media_playing(void);
void iw3_view_items_play_pause(iw3_view_state* state);
bool iw3_view_items_can_seek_steps(void);
void iw3_view_items_seek_steps(iw3_view_state* state, int32_t steps);
bool iw3_view_items_show_playback_menu(void);
void iw3_view_items_toggle_mute(iw3_view_state* state);
bool iw3_view_items_muted(void);
void iw3_view_items_set_playback(iw3_view_state* state, const iw3_playback_options* options);
const iw3_playback_options* iw3_view_items_playback(void);
dd_string iw3_view_items_audio_output_played(void);
dd_string iw3_view_items_subtitle(void);
struct iw3_av_visualizer_frame;
/* The selected audio's current spectrum, idle until measured, or NULL for other selections. UI thread. */
const struct iw3_av_visualizer_frame* iw3_view_items_presented_audio(const iw3_view_state* state);
bool iw3_view_items_stop_media(iw3_view_state* state);

bool iw3_view_items_slideshow(void);
bool iw3_view_items_can_slideshow(void);
void iw3_view_items_set_slideshow(iw3_view_state* state, bool on);

bool iw3_view_items_machine_key(uint16_t key, uint16_t mods);
bool iw3_view_items_machine_running(void);
bool iw3_view_items_claims_key(uint16_t key, uint16_t mods);
void iw3_view_items_start_c64(size_t row);
void iw3_view_items_stop_c64(void);
void iw3_view_items_choose_sid_song(int32_t song);
bool iw3_view_items_holding_screen(void);
size_t iw3_view_items_retro_rows(void);
uint64_t iw3_view_items_retro_pictures(void);
bool iw3_view_items_retro_is_text(void);
bool iw3_view_items_retro_is_hex(void);

bool iw3_view_items_text_has_keyboard(void);
bool iw3_view_items_text_selected(void);
bool iw3_view_items_copy_text_selection(void);
bool iw3_view_items_select_all_text(void);
bool iw3_view_items_clear_text_selection(void);

size_t iw3_view_items_selection_count(void);
void iw3_items_sync_rename_capability(void);
dd_string iw3_view_items_path(void);
bool iw3_view_items_thumbnail_selector_visible(void);
void iw3_view_items_set_thumbnail_selector_visible(bool visible);
bool iw3_view_items_can_split_compare(void);
void iw3_view_items_make_visible(uint64_t item_key);
void iw3_view_items_set_fullscreen(bool fullscreen);
int32_t iw3_view_items_focused_index(void);
void iw3_view_items_select_index(int32_t index, bool extend, bool toggle);
void iw3_view_items_set_test_metadata(dd_string path, const iw3_item_metadata* md);
void iw3_view_items_load(dd_string path);
void iw3_view_items_clear_preview(void);
/* Releases everything the view holds - images, media, textures and arrays - for the end of a run or a test. Its
   window's views are unbound first. UI thread, after the workers have stopped. */
void iw3_view_items_release(void);
/* Shows visible_items (iw3_folder_item). DD_NO_MEMORY, the listing left empty, when it cannot be built. UI thread. */
dd_status iw3_view_items_set_items(const iw3_array* visible_items, size_t total_count);
void iw3_view_items_set_sort(iw3_sort_field field, bool ascending);
const iw3_item_set* iw3_view_items_selected_items(void);
bool iw3_view_items_back_out(void);
double iw3_view_items_compare_video_position(void);
void iw3_view_items_scrub_compared_videos(iw3_view_state* state, double position);
dd_string iw3_view_items_video_time_text(void);
void iw3_view_items_paint_subtitle(const ui_paint_event* paint);
const struct iw3_playback_status* iw3_view_items_playback_status(void);
bool iw3_view_items_select_playback_stream(int32_t index);
void iw3_view_items_scrub_for_tests(iw3_view_state* state, double fraction, bool scrubbing);

#ifdef __cplusplus
}
#endif

#endif
