// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Display state presentation updates for audio/video playback, SID, tracker, and live C64 frames.

#include "model_display.h"

#include "app.h"
#include "av_sid.h"
#include "av_tracker.h"
#include "lib64/host/session.h"

#include <math.h>
#include <string.h>

static void display_state_destroy(iw3_shared* shared)
{
	iw3_display_state* const self = (iw3_display_state*)shared;
	if (self == NULL)
	{
		return;
	}
	if (self->c64 != NULL)
	{
		c64_host_keys_release_all(&self->c64_keyboard, self->c64);
		c64_session_destroy(self->c64, iw3_alloc());
		self->c64 = NULL;
	}
	if (self->sid != NULL)
	{
		iw3_av_sid_render_release(self->sid);
		self->sid = NULL;
	}
	if (self->tracker != NULL)
	{
		iw3_tracker_tune_render_release(self->tracker);
		self->tracker = NULL;
	}
	iw3_tracker_channel_mix_free(&self->tracker_mix);
	iw3_array_free(&self->selected_item_data);
	iw3_array_free(&self->subtitle_textures);
	if (self->has_document)
	{
		iw3_document_state_free(&self->document);
		self->has_document = false;
	}
}

iw3_display_state* iw3_display_state_create(iw3_common_display_state* common)
{
	iw3_display_state* const self = (iw3_display_state*)iw3_shared_alloc(sizeof *self, IW3_SHARED_DISPLAY_STATE,
	                                                                     display_state_destroy);
	if (self == NULL)
	{
		return NULL;
	}
	self->common = common;
	self->sid_mix.solo = -1;
	self->tracker_follow = true;
	iw3_tracker_channel_mix_init(&self->tracker_mix);
	iw3_array_init(&self->selected_item_data, sizeof(uint8_t));
	return self;
}

const iw3_display_state* iw3_display_state_retain(const iw3_display_state* self)
{
	return self != NULL ? (const iw3_display_state*)iw3_shared_retain(&self->shared) : NULL;
}

void iw3_display_state_release(const iw3_display_state* self)
{
	iw3_shared_release(self != NULL ? &self->shared : NULL);
}

static void record_rect_union(ld_rect* dst, bool* whole, ld_rect r)
{
	if (!ld_rect_is_empty(r))
	{
		*dst = ld_rect_union(*dst, r);
	}
	(void)whole;
}

void iw3_display_state_update_for_present(iw3_display_state* self, iw3_view_state* state, double time_now)
{
	if (self == NULL || state == NULL)
	{
		return;
	}

	bool invalid = false;
	self->present_bounds = (ld_rect){0, 0, 0, 0};
	self->present_whole = false;
	self->invalid_bounds = (ld_rect){0, 0, 0, 0};
	self->invalid_whole = false;

	if (self->session != NULL)
	{
		const bool present_updated = iw3_av_session_update_for_present(self->session, time_now);
		if (self->item1_key != 0)
		{
			iw3_item* item1 = iw3_listing_find(&state->listing, self->item1_key);
			if (item1 != NULL)
			{
				item1->media_position = iw3_av_session_pos(self->session, time_now);
			}
		}

		if (present_updated)
		{
			if (!ld_rect_is_empty(self->audio_panel_bounds) &&
			    iw3_av_session_visualizer_step(self->session, time_now, &self->audio_vis_frame))
			{
				record_rect_union(&self->present_bounds, &self->present_whole, self->audio_panel_bounds);
			}

			if (!ld_rect_is_empty(self->other_audio_element_bounds))
			{
				(void)iw3_av_session_visualizer_step(self->session, time_now, &self->other_audio_vis_frame);
			}

			if (self->selected_texture1 != NULL && self->selected_texture1->vid_tex.generation != 0 &&
			    state->textures != NULL)
			{
				bool tex_invalid = false;
				if (iw3_av_session_update_texture(self->session, state->textures, &self->selected_texture1->vid_tex,
				                                  &tex_invalid))
				{
					if (!self->selected_texture1->is_video_tex)
					{
						self->selected_texture1->is_video_tex = true;
						self->selected_texture1->display_alpha = 1.0f;
						self->selected_texture1->display_alpha_start = 1.0f;
						self->selected_texture1->display_alpha_target = 1.0f;
					}

					if (self->selected_texture1->display_dimensions.width !=
					        self->player_media_info.display_dimensions.width ||
					    self->selected_texture1->display_dimensions.height !=
					        self->player_media_info.display_dimensions.height ||
					    self->selected_texture1->display_orientation != self->player_media_info.display_orientation)
					{
						self->selected_texture1->display_dimensions = self->player_media_info.display_dimensions;
						self->selected_texture1->display_orientation = self->player_media_info.display_orientation;
						iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT);
					}

					if (tex_invalid)
					{
						invalid = true;
						self->invalid_whole = true;
					}
					else
					{
						record_rect_union(&self->present_bounds, &self->present_whole,
						                  self->selected_texture1->last_picture_drawn);
					}
				}
			}
		}

		if (self->sid != NULL)
		{
			iw3_av_session_mark_presented(self->session, time_now);
		}

		if (self->tracker != NULL)
		{
			iw3_av_session_mark_presented(self->session, time_now);
			const double position = iw3_av_session_pos(self->session, time_now);
			const double interval = self->tracker_follow ? 0.014 : 0.05;
			if (time_now - self->tracker_drawn_time <= 2.0 && time_now - self->tracker_drawn_time >= interval &&
			    (fabs(position - self->tracker_drawn_position) > 0.001 ||
			     iw3_tracker_tune_render_revision(self->tracker) != self->tracker_drawn_revision))
			{
				invalid = true;
				record_rect_union(&self->invalid_bounds, &self->invalid_whole, self->tracker_panel_bounds);
			}
		}

		if (!invalid && self->player_media_info.has_video)
		{
			const uint64_t shown_key = iw3_av_session_subtitles_key(self->session, time_now);
			if (shown_key != self->subtitles_drawn_key && shown_key != self->subtitles_requested_key)
			{
				self->subtitles_requested_key = shown_key;
				self->invalid_whole = true;
			}
		}
	}

	if (self->c64 != NULL)
	{
		c64_host_keys_sync(&self->c64_keyboard, self->c64);

		const c64_session_status status = c64_session_state(self->c64);
		if (status != self->c64_drawn_status)
		{
			self->c64_drawn_status = status;
			self->invalid_whole = true;
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_SCREEN_SAVER);
		}

		if (self->c64_texture.generation != 0 && state->textures != NULL)
		{
			const uint64_t number = c64_session_picture_number(self->c64);
			if (number != self->c64_frame_number && number != 0)
			{
				const dd_image_view* view = draw_textures_get(state->textures, self->c64_texture);
				if (view != NULL)
				{
					uint64_t read_num = 0;
					const dd_image_slice dst = {.pixels = (uint8_t*)(uintptr_t)view->pixels,
					                            .width = view->width,
					                            .height = view->height,
					                            .stride = view->stride,
					                            .format = view->format};
					if (c64_session_read_picture(self->c64, dst, &read_num) == DD_OK)
					{
						const bool first = (self->c64_frame_number == 0);
						self->c64_frame_number = read_num;
						if (first)
						{
							self->invalid_whole = true;
						}
					}
				}
			}
		}
	}
}
