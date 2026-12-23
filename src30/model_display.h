// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: What one opened display shows: the item or items on screen, their textures and decoders, the player
// session, zoom views, comparison (Pin, A/B, split curtain, equality, video sync), and the subtitles and media
// controls drawn over them. Split from model.h so files that only need iw3_view_state do not pull in AV headers.

#ifndef IW3_MODEL_DISPLAY_H
#define IW3_MODEL_DISPLAY_H

#include "av_format.h"
#include "av_player.h"
#include "av_sid.h"
#include "av_tracker.h"
#include "av_visualizer.h"
#include "lib64/host/session.h"
#include "model.h"
#include "model_document.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_sid_monitor_motion;
struct iw3_tracker_monitor_motion;

enum
{
	IW3_SHARED_DISPLAY_STATE = IW3_SHARED_FIRST_MODULE + 18,
	IW3_DISPLAY_MAX_SURFACES = 24
};

typedef struct iw3_zoom_layout_state
{
	ld_sizef source_extent;
	ld_sizef viewport_extent;
	ld_pointf viewport_origin;
	ld_pointf pending_source_anchor;
	ld_pointf pending_client_anchor;
	bool pending_reanchor;
} iw3_zoom_layout_state;

typedef struct iw3_subtitle_texture_entry
{
	const iw3_image* surface; /* retained */
	draw_texture_ref tex;
} iw3_subtitle_texture_entry;

typedef struct iw3_display_state
{
	iw3_shared shared; /* kind IW3_SHARED_DISPLAY_STATE */
	iw3_common_display_state* common;

	bool comparing;
	iw3_comparison_zoom_state comparison_zoom;

	iw3_av_session* session; /* retained */
	uint32_t av_generation;
	bool has_position_override;
	double position_override;

	iw3_array selected_item_data; /* uint8_t */
	int32_t disk_first_row;
	int32_t disk_selection;
	iw3_document_state document;
	bool has_document;

	iw3_av_media_info player_media_info;
	bool full_metadata_loaded;
	bool media_info_scanned;
	int64_t media_info_version;
	uint32_t media_info_generation;
	bool av_open_failed;

	iw3_texture_state* selected_texture1; /* retained */
	iw3_texture_state* selected_texture2; /* retained */
	uint64_t item1_key;
	uint64_t item2_key;

	int32_t scrubber_width;
	int32_t hover_scrubber_pos;
	int32_t time_width;
	int32_t next_photo_tick;
	bool media_end_handled;

	draw_pixel_difference pixel_difference;
	int32_t last_scrubber_pos;
	int32_t last_duration;
	int32_t last_seconds;

	char duration[64];
	char time[64];

	double trim_start;
	double trim_end;
	bool trim_handles;
	bool mute_preview;

	const iw3_image* hover_surface; /* retained */

	iw3_av_visualizer_frame audio_vis_frame;
	ld_point audio_element_offset;
	ld_rect audio_element_bounds;
	float audio_element_alpha;
	ld_rect audio_panel_bounds;

	iw3_av_visualizer_frame other_audio_vis_frame;
	ld_point other_audio_element_offset;
	ld_rect other_audio_element_bounds;
	float other_audio_element_alpha;

	ld_rect present_bounds;
	bool present_whole;
	ld_rect invalid_bounds;
	bool invalid_whole;
	ld_rect scrubber_bounds;

	const iw3_av_sid_render* sid; /* retained */
	int32_t sid_song;
	c64_sid_voice_mix sid_mix;
	struct iw3_sid_monitor_motion* sid_motion;
	ld_rect sid_monitor_bounds;
	struct iw3_sid_monitor_motion* other_sid_motion;

	iw3_tracker_tune_render* tracker; /* retained */
	iw3_tracker_channel_mix tracker_mix;
	double tracker_drawn_time;
	double tracker_drawn_position;
	uint64_t tracker_drawn_revision;
	ld_rect tracker_panel_bounds;
	struct iw3_tracker_monitor_motion* tracker_motion;
	bool tracker_follow;
	int32_t tracker_top_row;
	int32_t tracker_first_channel;

	c64_session* c64;
	c64_host_keys c64_keyboard;
	draw_texture_ref c64_texture;
	uint64_t c64_frame_number;
	c64_session_status c64_drawn_status;
	ld_rect c64_picture_bounds;

	bool has_subtitle_choice;
	iw3_subtitle_choice subtitle_choice;
	iw3_array subtitle_textures; /* iw3_subtitle_texture_entry */
	uint64_t subtitles_drawn_key;
	uint64_t subtitles_requested_key;

	int32_t overlay_top;
	int32_t other_overlay_top;
	float other_overlay_alpha;

	int32_t compare_hover_loc;
	int32_t compare_video_pos;
	bool compare_video_synced;
	ld_size compare_pane_extents[2];
	bool temporary_zoom;
	uint64_t zoom_activity_generation;
	double zoom_activity_time;
	float zoom_overlay_alpha;
	ld_rect compare_control_bounds;
	ld_rect compare_bounds;
	ld_rect compare_limits;
	ld_rect compare_video_control_bounds;
	ld_rect compare_video_scrubber_bounds;
	ld_rect pane_marker_bounds[2];
	bool can_compare;
	bool is_compare_video;
	bool comparison_eligible;
	bool is_one;
	bool is_two;
	bool is_multi;
	bool can_zoom;

	iw3_zoom_layout_state zoom_layouts[2];
	iw3_zoom_layout_state other_zoom_layout;

	iw3_array surfaces;            /* const iw3_image* (retained) */
	iw3_array collage_source_keys; /* uint64_t */
	iw3_array textures;            /* draw_texture_ref */
	size_t selection_item_count;
	ld_point media_offset;

	float loading_alpha;
	float loading_alpha_target;
} iw3_display_state;

/* Creates a display_state (refs 1). Caller releases with iw3_display_state_release. UI thread. */
iw3_display_state* iw3_display_state_create(iw3_common_display_state* common);
const iw3_display_state* iw3_display_state_retain(const iw3_display_state* self);
void iw3_display_state_release(const iw3_display_state* self);

void iw3_display_state_populate(iw3_display_state* self, const iw3_view_state* state);

static inline bool iw3_display_state_is_one(const iw3_display_state* self)
{
	return self != NULL && self->is_one;
}

static inline bool iw3_display_state_is_two(const iw3_display_state* self)
{
	return self != NULL && self->is_two;
}

static inline bool iw3_display_state_is_comparison(const iw3_display_state* self)
{
	return self != NULL && self->is_two && self->comparison_eligible;
}

static inline bool iw3_display_state_is_multi(const iw3_display_state* self)
{
	return self != NULL && self->is_multi;
}

static inline bool iw3_display_state_player_has_video(const iw3_display_state* self)
{
	return self != NULL && self->player_media_info.has_video;
}

static inline bool iw3_display_state_can_play_media(const iw3_display_state* self)
{
	return self != NULL && (self->player_media_info.has_video || self->player_media_info.has_audio) &&
	       self->session != NULL;
}

static inline bool iw3_display_state_is_playing_media(const iw3_display_state* self)
{
	return self != NULL && (self->player_media_info.has_video || self->player_media_info.has_audio) &&
	       self->session != NULL && iw3_av_session_is_playing(self->session);
}

static inline bool iw3_display_state_is_slideshow(const iw3_display_state* self)
{
	return self != NULL && self->common != NULL && self->common->is_slideshow;
}

static inline bool iw3_display_state_is_playing(const iw3_display_state* self)
{
	return iw3_display_state_is_slideshow(self) || iw3_display_state_is_playing_media(self);
}

static inline double iw3_display_state_playback_position(const iw3_display_state* self, double time_now)
{
	if (self == NULL)
	{
		return 0.0;
	}
	if (self->has_position_override)
	{
		return self->position_override;
	}
	return self->session != NULL ? iw3_av_session_pos(self->session, time_now) : 0.0;
}

static inline double iw3_display_state_media_start(const iw3_display_state* self)
{
	return self != NULL ? self->player_media_info.start : 0.0;
}

double iw3_display_state_media_end(const iw3_display_state* self);
bool iw3_display_state_sid_has_ended(const iw3_display_state* self, double time_now);
bool iw3_display_state_can_seek_steps(const iw3_display_state* self);
double iw3_display_state_seek_steps_target(const iw3_display_state* self, int32_t steps, double time_now);
bool iw3_display_state_is_running_c64(const iw3_display_state* self);
void iw3_display_state_stop_slideshow(iw3_display_state* self);
void iw3_display_state_update_scrubber(iw3_display_state* self, bool controls_shown);
bool iw3_display_state_step(iw3_display_state* self, float part);
void iw3_display_state_calc_pixel_difference(iw3_display_state* self);

static inline iw3_zoom_pane iw3_display_state_active_zoom_pane(const iw3_display_state* self)
{
	return self->is_two ? self->comparison_zoom.active : IW3_ZOOM_PANE_PRIMARY;
}

static inline const iw3_zoom_view_state* iw3_display_state_current_zoom_state(const iw3_display_state* self)
{
	return self->is_two ? (self->comparison_zoom.active == IW3_ZOOM_PANE_PRIMARY ? &self->comparison_zoom.primary
	                                                                             : &self->comparison_zoom.secondary)
	                    : &self->common->zoom;
}

bool iw3_display_state_is_zoom_mode(const iw3_display_state* self);
bool iw3_display_state_zoom(const iw3_display_state* self);
void iw3_display_state_set_zoom(iw3_display_state* self, bool zoom);
void iw3_display_state_toggle_zoom(iw3_display_state* self);
void iw3_display_state_toggle_zoom_fit(iw3_display_state* self);
double iw3_display_state_zoom_fit_scale(const iw3_display_state* self, iw3_zoom_pane pane);
int32_t iw3_display_state_zoom_scale_percent(const iw3_display_state* self);
void iw3_display_state_zoom_layout(iw3_display_state* self, ld_sizef source, ld_sizef viewport, ld_pointf origin,
                                   iw3_zoom_pane pane);

void iw3_display_state_update_for_present(iw3_display_state* self, iw3_view_state* state, double time_now);

#ifdef __cplusplus
}
#endif

#endif
